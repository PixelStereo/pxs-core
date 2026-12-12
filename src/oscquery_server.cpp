#include <pxs/core/oscquery/server.h>

#include <pxs/core/tree/osc_bridge.h>
#include <pxs/core/tree/oscquery.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <set>

namespace pxs::core::oscquery {

namespace {

using Json = nlohmann::json;

std::string statusLine(int status)
{
    switch (status) {
    case 200: return "200 OK";
    case 204: return "204 No Content";
    case 400: return "400 Bad Request";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 405: return "405 Method Not Allowed";
    case 503: return "503 Service Unavailable";
    default: return std::to_string(status);
    }
}

std::string trimmed(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return std::string(s);
}

std::string lower(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

void append(Bytes &to, std::string_view text) { to.insert(to.end(), text.begin(), text.end()); }
void append(Bytes &to, const Bytes &more) { to.insert(to.end(), more.begin(), more.end()); }

std::string refusal(int status) { return "HTTP/1.1 " + statusLine(status) + "\r\nConnection: close\r\nContent-Length: 0\r\n\r\n"; }

} // namespace

std::string serviceExtensionsJson()
{
    Json e = Json::parse(tree::defaultExtensionsJson(), nullptr, false);
    if (!e.is_object()) e = Json::object();
    e["LISTEN"] = true; // the WebSocket of the same port (IGNORE comes with it)
    e["PATH_CHANGED"] = true;
    e["PATH_ADDED"] = true;
    e["PATH_REMOVED"] = true;
    return e.dump();
}

tree::HttpAnswer answer(const tree::Tree &t, const ServerSettings &settings, std::string_view method, std::string_view target)
{
    if (settings.beforeAnswer && (method == "GET" || method == "HEAD")) settings.beforeAnswer();
    return tree::answerRequest(t, settings.info, method, target);
}

std::string httpResponse(const tree::HttpAnswer &a, bool cors, bool head)
{
    std::string out = "HTTP/1.1 " + statusLine(a.status) + "\r\nConnection: close\r\n";
    if (cors) out += "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, HEAD, OPTIONS\r\n";
    if (!a.body.empty()) out += "Content-Type: application/json; charset=utf-8\r\n";
    out += "Content-Length: " + std::to_string(a.body.size()) + "\r\n\r\n";
    if (!head) out += a.body;
    return out;
}

void ServerConnection::command(std::string_view json)
{
    const tree::Command parsed = tree::parseCommand(json);
    if (parsed.command == "LISTEN" && !parsed.data.empty() && (m_listening.count(parsed.data) || m_listening.size() < kMaxListening))
        m_listening[parsed.data] = {};
    else if (parsed.command == "IGNORE")
        m_listening.erase(parsed.data);
}

ServerConnection::Input ServerConnection::receive(const std::uint8_t *data, std::size_t size, const tree::Tree &t,
                                                  const ServerSettings &settings, bool mayUpgrade)
{
    Input out;
    const auto close = [&] {
        out.close = m_closed = true;
        m_buffer.clear();
    };
    if (m_closed) {
        out.close = true;
        return out;
    }
    m_buffer.insert(m_buffer.end(), data, data + size);
    if (!m_websocket) {
        static constexpr std::string_view kEnd = "\r\n\r\n";
        const auto found = std::search(m_buffer.begin(), m_buffer.end(), kEnd.begin(), kEnd.end());
        if (found == m_buffer.end()) { // headers not complete yet
            if (m_buffer.size() > kMaxRequestBytes) close();
            return out;
        }
        const std::string head(m_buffer.begin(), found);
        m_buffer.erase(m_buffer.begin(), found + 4); // what follows is the client's first WebSocket frames, if it upgrades
        std::vector<std::string> request;
        std::map<std::string, std::string> headers;
        std::size_t from = 0;
        for (bool first = true; from <= head.size(); first = false) {
            const std::size_t eol = std::min(head.find('\n', from), head.size());
            const std::string line = head.substr(from, eol - from);
            from = eol + 1;
            if (first) {
                const std::string r = trimmed(line);
                std::size_t at = 0;
                while (at <= r.size() && request.size() < 3) {
                    const std::size_t space = std::min(r.find(' ', at), r.size());
                    request.push_back(r.substr(at, space - at));
                    at = space + 1;
                }
                continue;
            }
            const std::size_t colon = line.find(':');
            if (colon != std::string::npos && colon > 0)
                headers[lower(trimmed(std::string_view(line).substr(0, colon)))] = trimmed(std::string_view(line).substr(colon + 1));
        }
        const auto header = [&headers](const char *name) {
            const auto it = headers.find(name);
            return it == headers.end() ? std::string() : it->second;
        };
        const std::string method = request.empty() ? std::string() : request[0];
        if (lower(header("upgrade")) == "websocket") {
            const std::string key = header("sec-websocket-key");
            const std::vector<std::string> own = settings.ownAddresses ? settings.ownAddresses() : std::vector<std::string>();
            const int status = method != "GET" || key.empty()                        ? 400
                               : !tree::originAllowed(header("origin"), own)         ? 403
                               : !mayUpgrade                                          ? 503
                                                                                      : 101;
            if (status != 101) {
                append(out.send, refusal(status));
                close();
                return out;
            }
            append(out.send, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                                 websocket::acceptKey(key) + "\r\n\r\n");
            m_websocket = out.upgraded = true;
        } else {
            tree::HttpAnswer a;
            if (request.size() < 2) a.status = 400;
            else a = answer(t, settings, method, request[1]);
            append(out.send, httpResponse(a, settings.cors, method == "HEAD"));
            close();
            return out;
        }
    }
    for (;;) {
        websocket::Frame frame;
        const websocket::DecodeStatus status = websocket::decode(m_buffer, kMaxFrame, frame);
        if (status == websocket::DecodeStatus::NeedMore) return out;
        if (status == websocket::DecodeStatus::Drop) {
            close();
            return out;
        }
        switch (frame.opcode) {
        case websocket::Text: command(std::string_view(reinterpret_cast<const char *>(frame.payload.data()), frame.payload.size())); break;
        case websocket::Binary: out.packets.push_back(std::move(frame.payload)); break;
        case websocket::Ping: append(out.send, websocket::encode(websocket::Pong, frame.payload)); break;
        case websocket::Close:
            append(out.send, websocket::encode(websocket::Close, Bytes()));
            close();
            return out;
        default: break;
        }
    }
}

struct Subscriptions {
    static std::vector<std::string> poll(const tree::Tree &t, std::vector<Peer> &peers)
    {
        std::map<std::string, Bytes> sampled;
        std::set<std::string> sent;
        for (Peer &peer : peers) {
            if (!peer.connection || !peer.connection->websocket()) continue;
            for (auto &[address, last] : peer.connection->m_listening) {
                if (peer.backlog() > kMaxBacklog) break;
                auto frame = sampled.find(address);
                if (frame == sampled.end()) {
                    Bytes encoded;
                    const tree::Node *node = t.find(address);
                    if (node && !node->type.empty() && (node->access & 1) && node->get) {
                        const osc::Bytes bytes = osc::encode(tree::Tree::message(*node));
                        if (!bytes.empty()) encoded = websocket::encode(websocket::Binary, bytes);
                    }
                    frame = sampled.emplace(address, std::move(encoded)).first;
                }
                if (frame->second.empty()) {
                    last.clear();
                } else if (last != frame->second && peer.write(frame->second)) {
                    last = frame->second;
                    sent.insert(address);
                }
            }
        }
        return std::vector<std::string>(sent.begin(), sent.end());
    }
};

std::vector<std::string> pollSubscriptions(const tree::Tree &t, std::vector<Peer> &peers) { return Subscriptions::poll(t, peers); }

std::optional<osc::Message> changeMessage(const tree::Node &node, const ValueList &args)
{
    if (node.isContainer()) return std::nullopt;
    if (node.kind() == tree::Kind::Parameter) return tree::Tree::message(node);
    if (node.kind() != tree::Kind::Signal) return std::nullopt; // an action is received, it does not say anything
    osc::Message m;
    m.address = node.path();
    if (node.type != "N") {
        m.types = node.type;
        m.args = tree::toOscArguments(node.type, args);
    }
    return m;
}

namespace {

std::vector<std::string> segments(const std::string &path)
{
    std::vector<std::string> out;
    std::size_t from = 0;
    while (from < path.size()) {
        const std::size_t at = std::min(path.find('/', from), path.size());
        if (at > from) out.push_back(path.substr(from, at - from));
        from = at + 1;
    }
    return out;
}

std::string commonPath(const std::string &a, const std::string &b)
{
    if (a.empty()) return b;
    const std::vector<std::string> x = segments(a), y = segments(b);
    std::string out;
    for (std::size_t k = 0; k < x.size() && k < y.size() && x[k] == y[k]; ++k) out += '/' + x[k];
    return out.empty() ? "/" : out;
}

bool isUnder(const std::string &path, const std::string &parent)
{
    const std::string prefix = parent == "/" ? parent : parent + '/';
    return path.rfind(prefix, 0) == 0;
}

} // namespace

std::vector<std::string> PathChanges::take(const tree::Tree &t)
{
    const auto pending = std::move(m_pending);
    m_pending.clear();
    bool all = pending.size() > kMostMessages;
    std::string common;
    for (const auto &c : pending) {
        all |= c.second == tree::Tree::Change::Cleared;
        common = commonPath(common, c.first);
    }
    std::vector<std::string> out;
    const auto dump = [](const Json &j) { return j.dump(-1, ' ', false, Json::error_handler_t::replace); };
    if (all) {
        if (!pending.empty()) out.push_back(dump(Json{{"COMMAND", "PATH_CHANGED"}, {"DATA", common}}));
        return out;
    }
    for (std::size_t k = 0; k < pending.size(); ++k) {
        const std::string &path = pending[k].first;
        bool covered = false; // a node inside one made (or removed) in the same moment is said with it
        for (std::size_t j = 0; j < pending.size() && !covered; ++j)
            covered = j != k && pending[j].second == pending[k].second && isUnder(path, pending[j].first);
        if (covered) continue;
        if (pending[k].second == tree::Tree::Change::Updated) {
            out.push_back(dump(Json{{"COMMAND", "PATH_CHANGED"}, {"DATA", path}}));
        } else if (pending[k].second == tree::Tree::Change::Added) {
            Json node = Json::parse(tree::describeJson(t, path), nullptr, false);
            if (!node.is_object() || node.empty()) continue; // gone again before it was said
            node["COMMAND"] = "PATH_ADDED";
            node["DATA"] = path;
            out.push_back(dump(node));
        } else {
            out.push_back(dump(Json{{"COMMAND", "PATH_REMOVED"}, {"DATA", path}}));
        }
    }
    return out;
}

} // namespace pxs::core::oscquery
