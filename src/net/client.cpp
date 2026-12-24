#include <pxs/core/net/client.h>

#include "socket.h"

#include <pxs/core/websocket/frame.h>

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <map>
#include <set>
#include <random>
#include <thread>

namespace pxs::core::net {

namespace {

constexpr int kRequestMs = 5000;
constexpr int kLookupMs = 4000;
constexpr std::size_t kMaxBacklog = 1 << 20;
constexpr std::size_t kMaxRequests = 8; // connections at once: a device refuses those past its own limit, and other clients want some

// A discovery burst must not create one parser thread per server. The queue holds
// weak references so closing a client also releases its queued HTTP response.
class NamespaceReader {
public:
    using Task = std::function<void()>;
    static void submit(const std::shared_ptr<Task> &task)
    {
        static NamespaceReader reader;
        {
            std::lock_guard lock(reader.mutex);
            reader.pending.emplace_back(task);
        }
        reader.changed.notify_one();
    }

private:
    std::mutex mutex;
    std::condition_variable changed;
    std::deque<std::weak_ptr<Task>> pending;
    bool stopping = false;
    std::thread worker;

    NamespaceReader() : worker([this] {
        std::unique_lock lock(mutex);
        for (;;) {
            changed.wait(lock, [this] { return stopping || !pending.empty(); });
            if (stopping) return;
            auto task = pending.front().lock();
            pending.pop_front();
            lock.unlock();
            if (task) (*task)();
            task.reset();
            lock.lock();
        }
    }) {}
    ~NamespaceReader()
    {
        {
            std::lock_guard lock(mutex);
            stopping = true;
        }
        changed.notify_one();
        worker.join();
    }
};

// A path and its query as a request line writes them
std::string encodeTarget(const std::string &path, const std::string &query)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : path) {
        const auto u = static_cast<unsigned char>(c);
        if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || std::strchr("/-._~!$&'()+,;=:@", c)) {
            out += c;
        } else {
            out += '%';
            out += hex[u >> 4];
            out += hex[u & 15];
        }
    }
    if (out.empty()) out = "/";
    if (!query.empty()) out += '?' + query;
    return out;
}

// A non-blocking connection begun; empty when it cannot even start
Fd connectTo(Address address, std::uint16_t port)
{
    address.port = port;
    Fd fd = makeSocket(address.v6 ? AF_INET6 : AF_INET, SOCK_STREAM);
    if (!fd) return {};
    const bool begun = withSocketAddress(address, [&](const auto &a) { return ::connect(fd.get(), generic(a), sizeof a) == 0 || connectPending(lastError()); });
    return begun ? std::move(fd) : Fd();
}

// As a request's Host header says it: an IPv6 address between brackets, without the name of our network card
std::string hostHeader(std::string host, std::uint16_t port)
{
    if (host.find(':') != std::string::npos) {
        if (host.front() == '[') host = host.substr(1, host.find(']') - 1);
        host = '[' + host.substr(0, host.find('%')) + ']';
    }
    return host + ':' + std::to_string(port);
}

// The address of a name: the IPv4 one when it has both. Blocks
std::optional<Address> lookUp(const std::string &name)
{
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (::getaddrinfo(name.c_str(), nullptr, &hints, &found) != 0) return std::nullopt;
    std::optional<Address> v4, v6;
    for (const addrinfo *a = found; a; a = a->ai_next) {
        if (a->ai_family == AF_INET && !v4) v4 = addressOf(*reinterpret_cast<const sockaddr_in *>(a->ai_addr));
        if (a->ai_family == AF_INET6 && !v6) v6 = addressOf(*reinterpret_cast<const sockaddr_in6 *>(a->ai_addr));
    }
    if (found) ::freeaddrinfo(found);
    return v4 ? v4 : v6;
}

std::string connectError(Handle fd)
{
    int error = 0;
    Length n = sizeof error;
    ::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &n);
    return error ? systemError(error) : "Connection closed";
}

void put(std::vector<std::uint8_t> &out, const std::string &text) { out.insert(out.end(), text.begin(), text.end()); }

} // namespace

struct OscQueryClient::Impl {
    struct Request {
        Fd fd;
        std::vector<std::uint8_t> out;
        oscquery::HttpResponse response;
        int timeout = 0;
        std::function<void(const std::string &)> done;
        std::function<void()> missing;
    };
    struct Socket {
        Fd fd;
        std::vector<std::uint8_t> out;
        websocket::Bytes in;
        oscquery::HttpResponse handshake;
        std::string accept;
        bool open = false;
    };

    Impl(OscQueryClient &s, Loop &l) : self(s), loop(l), random(std::random_device{}()) {}

    OscQueryClient &self;
    Loop &loop;
    State state = State::Idle;
    oscquery::RemoteTree tree;
    std::string namespaceSignature;
    std::shared_ptr<NamespaceReader::Task> reading;
    oscquery::Follow follow;
    std::string host, name;
    std::uint16_t httpPort = 0, oscPort = 0;
    Address address;
    bool pushes = false, refreshing = false;
    std::shared_ptr<int> open; // reset by close(): answers of an earlier open() are dropped
    struct Wanted {
        std::string path, query;
        std::function<void(const std::string &)> done;
        std::function<void()> missing;
    };
    std::map<int, std::unique_ptr<Request>> requests;
    std::deque<Wanted> waiting; // for one of the requests to end
    std::set<std::string> polling; // the values a poll is waiting for: not asked again until it has answered (or the client failed)
    int nextRequest = 1;
    std::unique_ptr<Socket> socket;
    Fd udp;
    int poll = 0, lookup = 0;
    std::mt19937 random;

    void closeAll()
    {
        open.reset();
        reading.reset();
        loop.cancel(poll);
        loop.cancel(lookup);
        poll = lookup = 0;
        waiting.clear();
        while (!requests.empty()) endRequest(requests.begin()->first);
        polling.clear();
        closeSocket();
        udp.reset();
        follow.clear();
        refreshing = pushes = false;
        tree.clear();
        namespaceSignature.clear();
        state = State::Idle;
    }

    void fail(const std::string &reason)
    {
        if (state == State::Failed) return;
        closeAll();
        state = State::Failed;
        if (const auto told = self.failed) told(reason);
    }

    // -- HTTP -------------------------------------------------------------
    void endRequest(int id)
    {
        const auto it = requests.find(id);
        if (it == requests.end()) return;
        loop.cancel(it->second->timeout);
        loop.unwatch(it->second->fd.get());
        requests.erase(it);
    }

    void get(const std::string &path, const std::string &query, std::function<void(const std::string &)> done,
             std::function<void()> missing = {})
    {
        if (requests.size() >= kMaxRequests) {
            waiting.push_back({path, query, std::move(done), std::move(missing)});
            return;
        }
        auto r = std::make_unique<Request>();
        r->fd = connectTo(address, httpPort);
        if (!r->fd) {
            // Told from the loop, as every other failure: never from inside the call that asked
            loop.after(0, [this, run = std::weak_ptr<int>(open), reason = systemError()] {
                if (run.lock()) fail(reason);
            });
            return;
        }
        put(r->out, "GET " + encodeTarget(path, query) + " HTTP/1.1\r\nHost: " + hostHeader(host, httpPort) +
                        "\r\nConnection: close\r\n\r\n");
        r->done = std::move(done);
        r->missing = std::move(missing);
        const int id = nextRequest++;
        const Handle fd = r->fd.get();
        r->timeout = loop.after(kRequestMs, [this, id] { finish(id, "No answer"); });
        requests[id] = std::move(r);
        loop.watch(fd, [this, id](bool readable, bool writable) {
            const auto it = requests.find(id);
            if (it == requests.end()) return;
            Request &q = *it->second;
            if (writable) {
                if (!drain(q.fd.get(), q.out)) return finish(id, connectError(q.fd.get()));
                loop.wantWrite(q.fd.get(), !q.out.empty());
            }
            if (!readable) return;
            std::uint8_t data[16384];
            for (;;) {
                const long n = receiveSome(q.fd.get(), data, sizeof data);
                if (n < 0 && wouldBlock(lastError())) return;
                if (n < 0) return finish(id, systemError());
                const auto state_ = n == 0 ? q.response.end() : q.response.add(data, static_cast<std::size_t>(n));
                if (state_ == oscquery::HttpResponse::State::Done) return finish(id, {});
                if (state_ == oscquery::HttpResponse::State::Failed) return finish(id, "Not an HTTP answer");
                if (n == 0) return;
            }
        });
        loop.wantWrite(fd, true);
    }

    void finish(int id, const std::string &error)
    {
        const auto it = requests.find(id);
        if (it == requests.end()) return;
        const std::unique_ptr<Request> r = std::move(it->second);
        loop.cancel(r->timeout);
        loop.unwatch(r->fd.get());
        requests.erase(it);
        if (!error.empty()) return fail(error);
        if (!waiting.empty()) { // before the answer is told: the client may be closed by it
            Wanted next = std::move(waiting.front());
            waiting.pop_front();
            get(next.path, next.query, std::move(next.done), std::move(next.missing));
        }
        const int status = r->response.status();
        if (status != 200) {
            if (r->missing) return r->missing();
            return fail("HTTP " + std::to_string(status));
        }
        r->done(r->response.body());
    }

    // -- Opening ----------------------------------------------------------
    // Parsing the namespace includes a bounded JSON parse and building the typed tree.
    // Only the owning loop can publish it. A reconnect invalidates outstanding work.
    void readTree(const std::string &json, bool initial)
    {
        auto publish = [run = std::weak_ptr<int>(open), this, initial](oscquery::RemoteTree fresh, std::string signature) {
            if (!run.lock()) return;
            reading.reset();
            refreshing = false;
            if (!fresh.loaded()) {
                if (initial) fail("Not an OSCQuery tree");
                return;
            }
            if (!initial && signature == namespaceSignature) return;
            namespaceSignature = std::move(signature);
            tree = std::move(fresh);
            if (initial) {
                state = State::Ready;
                poll = loop.every(oscquery::kPollMs, [this] { tick(); });
                if (const auto told = self.ready) told();
            } else {
                for (const std::string &path : follow.listening()) askValue(path, false);
                if (const auto told = self.treeChanged) told();
            }
        };
        if (json.size() < decltype(json.size()){64} * 1024) {
            oscquery::RemoteTree fresh;
            fresh.load(json);
            auto signature = fresh.signature();
            publish(std::move(fresh), std::move(signature));
            return;
        }
        reading = std::make_shared<NamespaceReader::Task>([post = loop.poster(), run = std::weak_ptr<int>(open), publish, json] {
            if (run.expired()) return;
            auto fresh = std::make_shared<oscquery::RemoteTree>();
            fresh->load(json);
            auto signature = fresh->signature();
            if (run.expired()) return;
            auto result = std::make_shared<std::string>(std::move(signature));
            const auto deliver = [publish, fresh, result] { publish(std::move(*fresh), std::move(*result)); };
            while (!run.expired() && !post(deliver)) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        });
        NamespaceReader::submit(reading);
    }

    void start()
    {
        get("/", "HOST_INFO", [this](const std::string &body) {
            const auto info = oscquery::parseHostInfo(body, httpPort);
            if (!info) return fail("Not OSCQuery");
            name = info->name;
            oscPort = static_cast<std::uint16_t>(info->oscPort);
            if (info->listen && info->wsPort) openSocket(static_cast<std::uint16_t>(info->wsPort));
            get("/", "", [this](const std::string &json) {
                readTree(json, true);
            });
        });
    }

    void resolve()
    {
        if (Address::parse(host, httpPort, address)) return start();
        lookup = loop.after(kLookupMs, [this] { fail("Cannot find " + host); }); // a lookup that never answers is a failure
        // getaddrinfo blocks: on a thread of its own, which answers through the loop (or to nobody, if the client is gone)
        std::thread([post = loop.poster(), run = std::weak_ptr<int>(open), self_ = this, wanted = host] {
            const auto got = lookUp(wanted);
            post([run, self_, got] {
                if (!run.lock() || self_->state != State::Connecting) return;
                self_->loop.cancel(self_->lookup);
                if (!got) return self_->fail("Unknown host " + self_->host);
                self_->address = *got;
                self_->start();
            });
        }).detach();
    }

    // -- WebSocket --------------------------------------------------------
    void closeSocket()
    {
        pushes = false;
        if (!socket) return;
        loop.unwatch(socket->fd.get());
        socket.reset();
    }

    void send(int opcode, const std::string &text)
    {
        if (!socket || !socket->open || socket->out.size() > kMaxBacklog) return;
        const auto frame = websocket::encodeMasked(opcode, reinterpret_cast<const std::uint8_t *>(text.data()), text.size(),
                                                   static_cast<std::uint32_t>(random()));
        socket->out.insert(socket->out.end(), frame.begin(), frame.end());
        flushSocket();
    }

    void flushSocket()
    {
        if (!socket) return;
        if (!drain(socket->fd.get(), socket->out)) return closeSocket();
        loop.wantWrite(socket->fd.get(), !socket->out.empty());
    }

    void openSocket(std::uint16_t port)
    {
        auto s = std::make_unique<Socket>();
        s->fd = connectTo(address, port);
        if (!s->fd) return;
        std::uint8_t nonce[16];
        for (auto &b : nonce) b = static_cast<std::uint8_t>(random());
        const std::string key = websocket::makeKey(nonce);
        s->accept = websocket::acceptKey(key);
        put(s->out, "GET / HTTP/1.1\r\nHost: " + hostHeader(host, port) +
                        "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " + key +
                        "\r\n\r\n");
        const Handle fd = s->fd.get();
        socket = std::move(s);
        loop.watch(fd, [this](bool readable, bool writable) {
            if (writable) flushSocket();
            if (readable && socket) readSocket();
        });
        loop.wantWrite(fd, true);
    }

    void readSocket()
    {
        const std::weak_ptr<int> run = open;
        std::uint8_t data[16384];
        for (int i = 0; i < 64 && socket; ++i) {
            const long n = receiveSome(socket->fd.get(), data, sizeof data);
            if (n < 0 && wouldBlock(lastError())) return;
            if (n <= 0) return closeSocket(); // the values are polled from now on
            if (!socket->open) {
                const auto got = socket->handshake.add(data, static_cast<std::size_t>(n));
                if (got == oscquery::HttpResponse::State::Reading) continue;
                if (got != oscquery::HttpResponse::State::Done || socket->handshake.status() != 101 ||
                    socket->handshake.header("sec-websocket-accept") != socket->accept)
                    return closeSocket();
                socket->open = pushes = true;
                socket->in.assign(socket->handshake.rest().begin(), socket->handshake.rest().end());
                for (const std::string &path : follow.listening()) send(websocket::Text, oscquery::commandJson("LISTEN", path));
            } else {
                socket->in.insert(socket->in.end(), data, data + n);
            }
            while (socket) {
                websocket::Frame frame;
                const auto status = websocket::decodeFromServer(socket->in, oscquery::kMaxReply, frame);
                if (status == websocket::DecodeStatus::NeedMore) break;
                if (status == websocket::DecodeStatus::Drop || frame.opcode == websocket::Close) return closeSocket();
                if (frame.opcode == websocket::Binary) onPacket(frame.payload);
                else if (frame.opcode == websocket::Ping)
                    send(websocket::Pong, std::string(frame.payload.begin(), frame.payload.end()));
                else if (frame.opcode == websocket::Text &&
                         oscquery::saysTreeChanged(std::string(frame.payload.begin(), frame.payload.end())))
                    refresh();
                if (run.expired()) return;
            }
        }
    }

    // -- Values -----------------------------------------------------------
    void tell(const std::string &path, const ValueList &value)
    {
        if (!tree.setValue(path, value)) return;
        if (const auto told = self.valueChanged) told(path, value);
    }

    void onPacket(const websocket::Bytes &packet)
    {
        std::vector<osc::Message> messages;
        if (!osc::decode(packet.data(), packet.size(), messages)) return;
        const std::weak_ptr<int> run = open;
        for (const osc::Message &message : messages) {
            tell(message.address, oscquery::fromMessage(message));
            if (run.expired()) return;
        }
    }

    void askValue(const std::string &path, bool onlyChanges)
    {
        get(path, "VALUE", [this, path, onlyChanges](const std::string &body) {
            polling.erase(path);
            const auto value = oscquery::valueAnswer(body);
            const oscquery::RemoteNode *n = tree.find(path);
            if (!value || !n || (onlyChanges && n->value == *value)) return;
            tell(path, *value);
        }, [this, path] { polling.erase(path); });
    }

    void refresh()
    {
        if (state != State::Ready || refreshing) return;
        refreshing = true;
        get("/", "", [this](const std::string &json) {
            readTree(json, false);
        }, [this] { refreshing = false; });
    }

    void tick()
    {
        const auto t = follow.tick(pushes);
        if (t.refresh) refresh();
        // A device that stops answering would otherwise collect a socket per value per tick, for the 5 s an unanswered request lives
        for (const std::string &path : t.values)
            if (polling.insert(path).second) askValue(path, true);
    }
};

OscQueryClient::OscQueryClient(Loop &runner) : m(std::make_unique<Impl>(*this, runner)) {}
OscQueryClient::~OscQueryClient() { m->closeAll(); }

void OscQueryClient::close() { m->closeAll(); }
OscQueryClient::State OscQueryClient::state() const { return m->state; }
const oscquery::RemoteTree &OscQueryClient::tree() const { return m->tree; }
std::string OscQueryClient::name() const { return m->name; }
std::uint16_t OscQueryClient::oscPort() const { return m->oscPort; }
bool OscQueryClient::pushes() const { return m->pushes; }

void OscQueryClient::open(const std::string &host, std::uint16_t httpPort)
{
    m->closeAll();
    m->open = std::make_shared<int>(0);
    m->host = host;
    m->httpPort = httpPort;
    m->state = State::Connecting;
    m->name.clear();
    m->oscPort = 0;
    // A name or an address goes into a request line's header: nothing that could end it
    if (host.find_first_of("\r\n ") != std::string::npos) {
        m->loop.after(0, [this, run = std::weak_ptr<int>(m->open)] {
            if (run.lock()) m->fail("Not a host name");
        });
        return;
    }
    m->resolve();
}

void OscQueryClient::listen(const std::string &path)
{
    if (!m->open || !m->follow.listen(path)) return;
    m->send(websocket::Text, oscquery::commandJson("LISTEN", path));
    if (m->state == State::Ready) m->askValue(path, false); // its value now (a listener only hears the changes)
}

void OscQueryClient::ignore(const std::string &path)
{
    if (!m->follow.ignore(path)) return;
    m->send(websocket::Text, oscquery::commandJson("IGNORE", path));
}

bool OscQueryClient::write(const std::string &path, const ValueList &values)
{
    const oscquery::RemoteNode *n = m->tree.find(path);
    if (m->state != State::Ready || !n || !m->oscPort) return false;
    const auto w = oscquery::planWrite(*n, values);
    if (!w) return false;
    if (!m->udp) m->udp = makeSocket(m->address.v6 ? AF_INET6 : AF_INET, SOCK_DGRAM);
    if (!m->udp) return false;
    const osc::Bytes packet = osc::encode(w->message);
    Address to = m->address;
    to.port = m->oscPort;
    const bool sent = withSocketAddress(to, [&](const auto &a) { return sendDatagram(m->udp.get(), packet.data(), packet.size(), a); });
    if (sent && !w->action && (n->access & 1)) m->tree.setValue(path, w->told);
    return sent;
}

void OscQueryClient::refresh() { m->refresh(); }

} // namespace pxs::core::net
