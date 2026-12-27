#include <pxs/core/net/client.h>

#include "socket.h"

#include <pxs/core/websocket/frame.h>

#include <algorithm>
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
constexpr int kRestMs = 30000;   // a value that did not come is left alone for as long
constexpr int kReopenTicks = 12; // a WebSocket that closed is tried again every three seconds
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
Fd connectTo(std::uint32_t address, std::uint16_t port)
{
    Fd fd = makeSocket(AF_INET, SOCK_STREAM);
    if (!fd) return {};
    const sockaddr_in a = ipv4(address, port);
    if (::connect(fd.get(), generic(a), sizeof a) != 0 && !connectPending(lastError())) return {};
    return fd;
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
    struct Wanted {
        std::string path, query;
        std::function<void(const std::string &)> done;
        std::function<void()> missing; // the device answers that it does not have it; without it, that is a failure
        std::function<void()> lost;    // no answer, or none that can be read; without it, the device is gone
    };
    struct Request {
        Fd fd;
        std::vector<std::uint8_t> out;
        oscquery::HttpResponse response;
        int timeout = 0;
        Wanted wanted;
    };
    struct Socket {
        Fd fd;
        std::vector<std::uint8_t> out;
        websocket::Bytes in;
        oscquery::HttpResponse handshake;
        std::string accept;
        bool open = false;
        int timeout = 0; // of the handshake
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
    std::uint16_t pushPort = 0; // of the WebSocket; 0: the device does not push
    std::uint32_t address = 0;
    bool pushes = false, refreshing = false, checking = false;
    std::shared_ptr<int> open; // reset by close(): answers of an earlier open() are dropped
    std::map<int, std::unique_ptr<Request>> requests;
    std::deque<Wanted> waiting; // for one of the requests to end
    std::set<std::string> polling;               // the values that are waited for: not polled again until they have come, or were given up
    std::map<std::string, std::int64_t> resting; // the values that did not come, and when they may be asked for again
    int ticksWithoutSocket = 0;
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
        resting.clear();
        closeSocket();
        pushPort = 0;
        ticksWithoutSocket = 0;
        udp.reset();
        follow.clear();
        refreshing = pushes = checking = false;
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

    void get(Wanted wanted)
    {
        if (requests.size() >= kMaxRequests) waiting.push_back(std::move(wanted));
        else ask(std::move(wanted));
    }

    // One of those that wait, for each that ends
    void askNext()
    {
        if (waiting.empty() || requests.size() >= kMaxRequests) return;
        Wanted next = std::move(waiting.front());
        waiting.pop_front();
        ask(std::move(next));
    }

    void ask(Wanted wanted)
    {
        auto r = std::make_unique<Request>();
        r->fd = connectTo(address, httpPort);
        if (!r->fd) {
            // Told from the loop, as every other failure: never from inside the call that asked
            loop.after(0, [this, run = std::weak_ptr<int>(open), wanted = std::move(wanted), reason = systemError()] {
                if (run.lock()) lost(wanted, reason);
            });
            return;
        }
        put(r->out, "GET " + encodeTarget(wanted.path, wanted.query) + " HTTP/1.1\r\nHost: " + host + ':' + std::to_string(httpPort) +
                        "\r\nConnection: close\r\n\r\n");
        r->wanted = std::move(wanted);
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
        if (!error.empty()) return lost(r->wanted, error);
        askNext(); // before the answer is told: the client may be closed by it
        const int status = r->response.status();
        if (status != 200) {
            if (r->wanted.missing) return r->wanted.missing();
            return fail("HTTP " + std::to_string(status));
        }
        r->wanted.done(r->response.body());
    }

    void lost(const Wanted &wanted, const std::string &reason)
    {
        if (!wanted.lost) return fail(reason);
        askNext();
        wanted.lost();
    }

    // Something did not come from a device that is ready: asked once more who it is, it answers, whatever it says, or it is gone. Beside the
    // other requests, which may all be waiting for what does not come
    void check()
    {
        if (checking) return;
        checking = true;
        const auto there = [this] { checking = false; };
        ask({"/", "HOST_INFO", [there](const std::string &) { there(); }, there, {}});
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
                for (const std::string &path : follow.listening())
                    if (!resting.contains(path)) askValue(path, false);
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
        get({"/",
             "HOST_INFO",
             [this](const std::string &body) {
                 const auto info = oscquery::parseHostInfo(body, httpPort);
                 if (!info) return fail("Not OSCQuery");
                 name = info->name;
                 oscPort = static_cast<std::uint16_t>(info->oscPort);
                 pushPort = static_cast<std::uint16_t>(info->listen ? info->wsPort : 0);
                 if (pushPort) openSocket();
                 get({"/", "", [this](const std::string &json) { readTree(json, true); }, {}, {}});
             },
             {},
             {}});
    }

    void resolve()
    {
        in_addr literal{};
        if (::inet_pton(AF_INET, host.c_str(), &literal) == 1) {
            address = ntohl(literal.s_addr);
            return start();
        }
        lookup = loop.after(kLookupMs, [this] { fail("Cannot find " + host); }); // a lookup that never answers is a failure
        // getaddrinfo blocks: on a thread of its own, which answers through the loop (or to nobody, if the client is gone)
        std::thread([post = loop.poster(), run = std::weak_ptr<int>(open), self_ = this, wanted = host] {
            addrinfo hints{};
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            addrinfo *found = nullptr;
            std::uint32_t got = 0;
            bool ok = false;
            if (::getaddrinfo(wanted.c_str(), nullptr, &hints, &found) == 0 && found) {
                got = ntohl(reinterpret_cast<const sockaddr_in *>(found->ai_addr)->sin_addr.s_addr);
                ok = true;
            }
            if (found) ::freeaddrinfo(found);
            post([run, self_, got, ok] {
                if (!run.lock() || self_->state != State::Connecting) return;
                self_->loop.cancel(self_->lookup);
                if (!ok) return self_->fail("Unknown host " + self_->host);
                self_->address = got;
                self_->start();
            });
        }).detach();
    }

    // -- WebSocket --------------------------------------------------------
    void closeSocket()
    {
        pushes = false;
        if (!socket) return;
        loop.cancel(socket->timeout);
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

    void openSocket()
    {
        ticksWithoutSocket = 0;
        auto s = std::make_unique<Socket>();
        s->fd = connectTo(address, pushPort);
        if (!s->fd) return;
        s->timeout = loop.after(kRequestMs, [this] { closeSocket(); }); // one that never answers must not keep the next try from being made
        std::uint8_t nonce[16];
        for (auto &b : nonce) b = static_cast<std::uint8_t>(random());
        const std::string key = websocket::makeKey(nonce);
        s->accept = websocket::acceptKey(key);
        put(s->out, "GET / HTTP/1.1\r\nHost: " + host + ':' + std::to_string(pushPort) +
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
            if (n <= 0) return closeSocket(); // the values are polled until it is open again
            if (!socket->open) {
                const auto got = socket->handshake.add(data, static_cast<std::size_t>(n));
                if (got == oscquery::HttpResponse::State::Reading) continue;
                if (got != oscquery::HttpResponse::State::Done || socket->handshake.status() != 101 ||
                    socket->handshake.header("sec-websocket-accept") != socket->accept)
                    return closeSocket();
                loop.cancel(socket->timeout);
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
        polling.insert(path);
        const auto answered = [this, path] {
            polling.erase(path);
            resting.erase(path);
        };
        get({path, "VALUE",
             [this, path, onlyChanges, answered](const std::string &body) {
                 answered();
                 const auto value = oscquery::valueAnswer(body);
                 const oscquery::RemoteNode *n = tree.find(path);
                 if (!value || !n || (onlyChanges && n->value == *value)) return;
                 tell(path, *value);
             },
             answered, [this, path] { // one value that does not come says nothing of the others
                 polling.erase(path);
                 if (follow.listening().contains(path)) resting[path] = Loop::nowMs() + kRestMs;
                 check();
             }});
    }

    void refresh()
    {
        if (state != State::Ready || refreshing) return;
        refreshing = true;
        get({"/", "", [this](const std::string &json) { readTree(json, false); }, [this] { refreshing = false; }, {}});
    }

    void tick()
    {
        // A signal has no value to poll: without the WebSocket it is not heard
        if (pushPort && !socket && ++ticksWithoutSocket >= kReopenTicks) openSocket();
        const auto t = follow.tick(pushes);
        if (t.refresh) refresh();
        // A device that stops answering would otherwise collect a socket per value per tick, for the 5 s an unanswered request lives
        for (const std::string &path : t.values)
            if (!polling.contains(path) && !resting.contains(path)) askValue(path, true);
        askAgain();
    }

    // The values that did not come, one at a time, the one that waited longest first: they must not hold the connections the others need
    void askAgain()
    {
        const auto asked = [this](const auto &r) { return polling.contains(r.first); };
        if (resting.empty() || std::any_of(resting.begin(), resting.end(), asked)) return;
        const auto next =
            std::min_element(resting.begin(), resting.end(), [](const auto &a, const auto &b) { return a.second < b.second; });
        if (next->second <= Loop::nowMs()) askValue(next->first, true);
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
    m->resting.erase(path);
    m->send(websocket::Text, oscquery::commandJson("IGNORE", path));
}

bool OscQueryClient::write(const std::string &path, const ValueList &values)
{
    const oscquery::RemoteNode *n = m->tree.find(path);
    if (m->state != State::Ready || !n || !m->oscPort) return false;
    const auto w = oscquery::planWrite(*n, values);
    if (!w) return false;
    if (!m->udp) m->udp = makeSocket(AF_INET, SOCK_DGRAM);
    const osc::Bytes packet = osc::encode(w->message);
    const sockaddr_in to = ipv4(m->address, m->oscPort);
    const bool sent = sendDatagram(m->udp.get(), packet.data(), packet.size(), to);
    if (sent && !w->action && (n->access & 1)) m->tree.setValue(path, w->told);
    return sent;
}

void OscQueryClient::refresh() { m->refresh(); }

} // namespace pxs::core::net
