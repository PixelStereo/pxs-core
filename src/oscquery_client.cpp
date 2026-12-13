#include <pxs/core/oscquery/client.h>

#include "json_bounded.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace pxs::core::oscquery {

namespace {

using Json = nlohmann::json;

constexpr std::size_t kMaxHeaderBytes = 32 * 1024;

double number(const Value &v) { return v.is<std::string>() || v.is<bool>() ? 0.0 : v.number().value_or(0.0); }

std::string text(const Value &v) { return v.is<std::string>() ? *v.get<std::string>() : std::string(); }

// A whole number, saturating: the conversion must be defined whatever came
std::int64_t whole(double d)
{
    if (std::isnan(d)) return 0;
    if (d >= 9.2e18) return std::numeric_limits<std::int64_t>::max();
    if (d <= -9.2e18) return std::numeric_limits<std::int64_t>::min();
    return std::int64_t(std::llround(d));
}

int hexDigit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

Blob fromHex(const std::string &s)
{
    Blob out;
    int high = -1;
    for (char c : s) {
        const int d = hexDigit(c);
        if (d < 0) continue;
        if (high < 0) {
            high = d;
        } else {
            out.push_back(std::uint8_t(high * 16 + d));
            high = -1;
        }
    }
    return out;
}

std::string toHex(const Blob &b)
{
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (std::uint8_t c : b) {
        out += digits[c >> 4];
        out += digits[c & 15];
    }
    return out;
}

std::string lower(std::string s)
{
    for (char &c : s)
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

// A character (tag 'c') as its UTF-8 text, and the first code point of a text
std::string utf8Of(std::uint32_t c)
{
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = c ? 0xFFFD : 0;
    std::string out;
    const auto put = [&out](std::uint32_t b) { out += static_cast<char>(b); };
    if (c < 0x80) {
        put(c);
    } else if (c < 0x800) {
        put(0xC0 | (c >> 6));
        put(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        put(0xE0 | (c >> 12));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    } else {
        put(0xF0 | (c >> 18));
        put(0x80 | ((c >> 12) & 0x3F));
        put(0x80 | ((c >> 6) & 0x3F));
        put(0x80 | (c & 0x3F));
    }
    return out;
}

std::uint32_t firstCodePoint(const std::string &s)
{
    if (s.empty()) return 0;
    const auto byte = [&s](std::size_t i) { return i < s.size() ? std::uint32_t(static_cast<unsigned char>(s[i])) : 0u; };
    const std::uint32_t a = byte(0);
    const int more = a >= 0xF0 ? 3 : a >= 0xE0 ? 2 : a >= 0xC0 ? 1 : 0;
    std::uint32_t c = more ? a & (0x3Fu >> more) : a;
    for (int i = 1; i <= more; ++i) c = (c << 6) | (byte(std::size_t(i)) & 0x3F);
    return c;
}

bool isBracket(char tag) { return tag == '[' || tag == ']'; }

} // namespace

std::optional<HostInfo> parseHostInfo(std::string_view json, int httpPort)
{
    const Json o = jsonbound::parseBounded(json);
    if (!o.is_object()) return std::nullopt;
    HostInfo info;
    const auto port = [&o](const char *key, int otherwise) {
        const auto it = o.find(key);
        if (it == o.end() || !it->is_number()) return otherwise;
        const double d = it->get<double>();
        return d >= 0 && d <= 65535 && d == std::floor(d) ? int(d) : 0;
    };
    const auto name = o.find("NAME");
    if (name != o.end() && name->is_string()) info.name = name->get<std::string>();
    info.oscPort = port("OSC_PORT", 0);
    info.wsPort = port("WS_PORT", httpPort);
    const auto extensions = o.find("EXTENSIONS");
    if (extensions != o.end() && extensions->is_object()) {
        const auto listen = extensions->find("LISTEN");
        info.listen = listen != extensions->end() && listen->is_boolean() && listen->get<bool>();
    }
    return info;
}

std::string commandJson(std::string_view command, std::string_view path)
{
    return Json{{"COMMAND", std::string(command)}, {"DATA", std::string(path)}}.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool saysTreeChanged(std::string_view json)
{
    const Json o = jsonbound::parseBounded(json);
    if (!o.is_object()) return false;
    const auto c = o.find("COMMAND");
    if (c == o.end() || !c->is_string()) return false;
    const std::string command = c->get<std::string>();
    return command == "PATH_ADDED" || command == "PATH_REMOVED" || command == "PATH_RENAMED" || command == "PATH_CHANGED";
}

bool isMomentaryAction(const tree::RemoteNode &node)
{
    // A writable node with no TYPE and nothing under it takes no arguments either (Millumin's /millumin/action/launchNextColumn)
    if (node.type.empty()) return (node.access & 2) && node.children.empty();
    return tree::isMomentaryAction(node.type, node.access);
}

ValueList fromMessage(const osc::Message &m)
{
    ValueList out;
    for (std::size_t k = 0; k < m.types.size(); ++k) {
        const char tag = m.types[k];
        if (isBracket(tag)) continue;
        const osc::Value *a = k < m.args.size() ? &m.args[k] : nullptr;
        if (tag == 'T') out.emplace_back(true);
        else if (tag == 'F') out.emplace_back(false);
        else if (!a || tag == 'N' || tag == 'I') out.emplace_back();
        else if (tag == 'c' && std::holds_alternative<std::uint32_t>(*a)) out.emplace_back(utf8Of(std::get<std::uint32_t>(*a)));
        else if (const auto *s = std::get_if<std::string>(a)) out.emplace_back(*s);
        else if (const auto *i = std::get_if<std::int32_t>(a)) out.emplace_back(std::int64_t(*i));
        else if (const auto *h = std::get_if<std::int64_t>(a)) out.emplace_back(*h);
        else if (const auto *u = std::get_if<std::uint32_t>(a)) out.emplace_back(double(*u));
        else if (const auto *f = std::get_if<float>(a)) out.emplace_back(*f);
        else if (const auto *d = std::get_if<double>(a)) out.emplace_back(*d);
        else if (const auto *b = std::get_if<osc::Blob>(a)) out.emplace_back(toHex(Blob(b->begin(), b->end()))); // binary data is told in hexadecimal
        else out.emplace_back();
    }
    return out;
}

osc::Message toMessage(const tree::RemoteNode &node, const ValueList &values)
{
    osc::Message m;
    m.address = node.path;
    m.types = node.type;
    if (isMomentaryAction(node)) {
        m.args.resize(m.types.size());
        return m;
    }
    for (std::size_t k = 0; k < node.type.size(); ++k) {
        const char tag = node.type[k];
        const Value v = k < values.size() ? values[k] : Value();
        if (tag == 'N' || tag == 'I' || isBracket(tag)) {
            m.args.emplace_back(std::monostate{}); // no data: the tag alone, but its place is kept
        } else if (tag == 'T' || tag == 'F') {
            const bool on = v.is<bool>() ? *v.get<bool>() : number(v) != 0;
            m.types[k] = on ? 'T' : 'F';
            m.args.emplace_back(on);
        } else if (tag == 's' || tag == 'S') {
            m.args.emplace_back(text(v));
        } else if (tag == 'c') {
            m.args.emplace_back(firstCodePoint(text(v)));
        } else if (tag == 'i') {
            m.args.emplace_back(std::int32_t(std::clamp<std::int64_t>(whole(number(v)), INT32_MIN, INT32_MAX)));
        } else if (tag == 'h' || tag == 't') {
            m.args.emplace_back(v.is<std::int64_t>() ? *v.get<std::int64_t>() : whole(number(v)));
        } else if (tag == 'b') {
            const Blob b = fromHex(text(v));
            m.args.emplace_back(osc::Blob(b.begin(), b.end()));
        } else if (tag == 'r' && v.is<std::string>()) {
            std::string hex = text(v);
            hex.erase(std::remove(hex.begin(), hex.end(), '#'), hex.end());
            if (hex.size() == 6) hex += "FF";
            std::uint64_t colour = 0;
            bool ok = !hex.empty() && hex.size() <= 8;
            for (char c : hex) {
                ok = ok && hexDigit(c) >= 0;
                colour = colour * 16 + std::uint64_t(std::max(0, hexDigit(c)));
            }
            m.args.emplace_back(std::uint32_t(ok ? colour : 0));
        } else if (tag == 'r' || tag == 'm') {
            m.args.emplace_back(std::uint32_t(std::clamp<std::int64_t>(whole(number(v)), 0, 0xFFFFFFFFLL)));
        } else if (tag == 'd') {
            m.args.emplace_back(number(v));
        } else {
            m.args.emplace_back(float(number(v)));
        }
    }
    return m;
}

std::optional<Write> planWrite(const tree::RemoteNode &node, const ValueList &values)
{
    if (values.size() == 1 && (node.type == "ff" || node.type == "fff" || node.type == "ffff")) {
        const auto expanded = argumentsOf(values.front());
        if (expanded.size() != node.type.size()) return std::nullopt;
        return planWrite(node, expanded);
    }
    const bool action = isMomentaryAction(node);
    if ((node.type.empty() && !action) || !(node.access & 2)) return std::nullopt;
    // One value for each tag; an array's brackets may be left out, or be given a place each
    std::string tags = node.type;
    tags.erase(std::remove_if(tags.begin(), tags.end(), isBracket), tags.end());
    Write w;
    w.action = action;
    ValueList placed;
    if (!action) {
        if (values.size() != node.type.size() && values.size() != tags.size()) return std::nullopt;
        const bool withPlaces = values.size() == node.type.size();
        std::size_t at = 0;
        for (const char tag : node.type) {
            if (isBracket(tag)) {
                placed.emplace_back();
                at += withPlaces ? 1u : 0u;
            } else {
                const Value v = at < values.size() ? values[at] : Value();
                ++at;
                placed.push_back(v);
                w.told.push_back(v);
            }
        }
    }
    w.message = toMessage(node, placed);
    return w;
}

bool Follow::listen(const std::string &path)
{
    if (m_listening.size() >= kMaxListened) return false;
    return m_listening.insert(path).second;
}

Follow::Tick Follow::tick(bool pushes)
{
    Tick t;
    t.refresh = ++m_ticks % 12 == 0;
    if (pushes && ++m_slow % 4 != 0) return t;
    t.values.assign(m_listening.begin(), m_listening.end());
    return t;
}

void Follow::clear()
{
    m_listening.clear();
    m_ticks = m_slow = 0;
}

std::string HttpResponse::header(const std::string &name) const
{
    const auto it = m_headers.find(name);
    return it == m_headers.end() ? std::string() : it->second;
}

HttpResponse::State HttpResponse::add(const std::uint8_t *data, std::size_t size)
{
    if (m_state != State::Reading) return m_state;
    if (m_raw.size() + size > kMaxReply + kMaxHeaderBytes) return m_state = State::Failed;
    m_raw.append(reinterpret_cast<const char *>(data), size);
    return m_state = parse(false);
}

HttpResponse::State HttpResponse::end()
{
    if (m_state != State::Reading) return m_state;
    return m_state = parse(true);
}

HttpResponse::State HttpResponse::parse(bool closed)
{
    if (!m_headed) {
        const std::size_t end = m_raw.find("\r\n\r\n");
        if (end == std::string::npos) return closed || m_raw.size() > kMaxHeaderBytes ? State::Failed : State::Reading;
        const std::string head = m_raw.substr(0, end);
        m_raw.erase(0, end + 4);
        std::size_t from = 0;
        for (bool first = true; from <= head.size(); first = false) {
            const std::size_t eol = std::min(head.find("\r\n", from), head.size());
            const std::string line = head.substr(from, eol - from);
            from = eol + 2;
            if (first) {
                // "HTTP/1.1 200 OK"
                const std::size_t space = line.find(' ');
                if (line.rfind("HTTP/", 0) != 0 || space == std::string::npos || space + 3 >= line.size() + 0u) return State::Failed;
                for (std::size_t i = space + 1; i < space + 4; ++i) {
                    if (line[i] < '0' || line[i] > '9') return State::Failed;
                    m_status = m_status * 10 + (line[i] - '0');
                }
                continue;
            }
            const std::size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            std::size_t v = colon + 1;
            while (v < line.size() && line[v] == ' ') ++v;
            m_headers[lower(line.substr(0, colon))] = line.substr(v);
        }
        m_headed = true;
    }
    if (m_status == 101 || m_status == 204 || m_status == 304) return State::Done;
    if (lower(header("transfer-encoding")).find("chunked") != std::string::npos) {
        // Each chunk is decoded once, as it completes: reading from the start at every packet is quadratic, and a server that drips a large
        // answer would keep the loop busy for seconds
        for (;;) {
            const std::size_t eol = m_raw.find("\r\n", m_chunkAt);
            if (eol == std::string::npos) return closed ? State::Failed : State::Reading;
            std::size_t length = 0;
            std::size_t digits = 0;
            for (std::size_t i = m_chunkAt; i < eol && hexDigit(m_raw[i]) >= 0; ++i, ++digits) {
                length = length * 16 + std::size_t(hexDigit(m_raw[i]));
                if (length > kMaxReply) return State::Failed;
            }
            if (!digits) return State::Failed;
            const std::size_t at = eol + 2;
            if (length == 0) {
                m_body = std::move(m_chunks);
                return State::Done;
            }
            if (m_raw.size() < at + length + 2) return closed ? State::Failed : State::Reading;
            m_chunks.append(m_raw, at, length);
            if (m_chunks.size() > kMaxReply) return State::Failed;
            m_chunkAt = at + length + 2;
        }
    }
    const std::string length = header("content-length");
    if (!length.empty()) {
        std::size_t n = 0;
        for (char c : length) {
            if (c < '0' || c > '9') return State::Failed;
            n = n * 10 + std::size_t(c - '0');
            if (n > kMaxReply) return State::Failed;
        }
        if (m_raw.size() < n) return closed ? State::Failed : State::Reading;
        m_body = m_raw.substr(0, n);
        return State::Done;
    }
    if (m_raw.size() > kMaxReply) return State::Failed;
    if (!closed) return State::Reading;
    m_body = m_raw;
    return State::Done;
}

} // namespace pxs::core::oscquery
