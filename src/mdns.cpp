#include <pxs/core/mdns/mdns.h>

#include "detail/text.h"

#include <algorithm>

namespace pxs::core::mdns {

namespace {

constexpr std::uint16_t ClassIN = 1, CacheFlush = 0x8000;
constexpr std::size_t kMaxNameChars = 255; // what DNS allows
constexpr int kMaxJumps = 16;
constexpr int kMaxQuestions = 64;
constexpr std::size_t kMaxRecords = 256;
constexpr std::size_t kMaxLabel = 63;
constexpr std::string_view kHostPrefix = "pxs-";

std::vector<Record> parseRecords(const std::uint8_t *p, std::size_t size);

// A name and what is added to it as one label, the name cut (between two characters) when both do not fit
std::string fitted(const std::string &name, const std::string &added)
{
    return std::string(detail::cutUtf8(name, kMaxLabel - std::min(kMaxLabel, added.size()))) + added;
}

void put16(Bytes &b, std::uint16_t v)
{
    b.push_back(std::uint8_t(v >> 8));
    b.push_back(std::uint8_t(v & 0xff));
}

void put32(Bytes &b, std::uint32_t v)
{
    put16(b, std::uint16_t(v >> 16));
    put16(b, std::uint16_t(v & 0xffff));
}

std::uint16_t u16(const std::uint8_t *p) { return std::uint16_t((p[0] << 8) | p[1]); }
std::uint32_t u32(const std::uint8_t *p) { return (std::uint32_t(u16(p)) << 16) | u16(p + 2); }

void appendLabel(Bytes &b, std::string_view label)
{
    const std::size_t n = std::min(label.size(), kMaxLabel);
    b.push_back(std::uint8_t(n));
    b.insert(b.end(), label.begin(), label.begin() + std::ptrdiff_t(n));
}

// A name already in its wire form, then type, class, ttl, and the data with its length
void putRecord(Bytes &b, const Bytes &name, std::uint16_t type, std::uint16_t cls, std::uint32_t ttl, const Bytes &data)
{
    detail::append(b, name);
    put16(b, type);
    put16(b, cls);
    put32(b, ttl);
    put16(b, std::uint16_t(data.size()));
    detail::append(b, data);
}

bool endsWith(const std::string &s, const std::string &end) { return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0; }

// A name at `at`, with its compression pointers; `next`: where what follows starts. False when malformed
bool readName(const std::uint8_t *p, std::size_t size, std::size_t at, std::string &out, std::size_t &next)
{
    std::string name;
    std::size_t pos = at, end = 0;
    int jumps = 0;
    for (;;) {
        if (pos >= size) return false;
        const std::uint8_t len = p[pos];
        if (len == 0) {
            if (!end) end = pos + 1;
            break;
        }
        if ((len & 0xC0) == 0xC0) {
            if (pos + 1 >= size || ++jumps > kMaxJumps) return false;
            if (!end) end = pos + 2;
            pos = std::size_t((len & 0x3F) << 8) | p[pos + 1];
            continue;
        }
        if (len > 63 || pos + 1 + len > size || name.size() + len + 1 > kMaxNameChars) return false;
        if (!name.empty()) name += '.';
        name.append(reinterpret_cast<const char *>(p) + pos + 1, len);
        pos += std::size_t(1) + len;
    }
    out = std::move(name);
    next = end;
    return true;
}

} // namespace

std::string ipv4Text(std::uint32_t a)
{
    return std::to_string(a >> 24) + '.' + std::to_string((a >> 16) & 0xff) + '.' + std::to_string((a >> 8) & 0xff) + '.' + std::to_string(a & 0xff);
}

Bytes encodeName(std::string_view dottedName)
{
    Bytes out;
    std::size_t from = 0;
    while (from <= dottedName.size()) {
        const std::size_t at = std::min(dottedName.find('.', from), dottedName.size());
        if (at > from) appendLabel(out, dottedName.substr(from, at - from));
        from = at + 1;
    }
    out.push_back(0);
    return out;
}

namespace {

// What an SRV record says: where a service is
Bytes serviceData(std::uint16_t port, const std::string &host)
{
    Bytes data;
    put16(data, 0); // priority
    put16(data, 0); // weight
    put16(data, port);
    detail::append(data, encodeName(host + ".local"));
    return data;
}

} // namespace

Bytes buildResponse(const std::string &instance, const std::string &host, const std::vector<Service> &services,
                    const std::vector<std::uint32_t> &addresses, std::uint32_t ttl)
{
    Bytes records;
    std::uint16_t count = 0;
    const Bytes hostName = encodeName(host + ".local");

    for (const Service &s : services) {
        const Bytes type = encodeName(s.type + ".local");
        Bytes full;
        appendLabel(full, instance); // one label whatever it holds (a dot, a version "1.2")
        detail::append(full, type);

        putRecord(records, type, TypePTR, ClassIN, ttl, full); // service type -> instance
        putRecord(records, full, TypeSRV, ClassIN | CacheFlush, ttl, serviceData(s.port, host));
        putRecord(records, full, TypeTXT, ClassIN | CacheFlush, ttl, Bytes(1, 0)); // empty TXT
        count = std::uint16_t(count + 3);
    }
    for (std::uint32_t a : addresses) {
        Bytes ip;
        put32(ip, a);
        putRecord(records, hostName, TypeA, ClassIN | CacheFlush, ttl, ip);
        ++count;
    }

    Bytes packet;
    put16(packet, 0);      // id
    put16(packet, 0x8400); // response, authoritative
    put16(packet, 0);      // questions
    put16(packet, count);
    put16(packet, 0);
    put16(packet, 0);
    detail::append(packet, records);
    return packet;
}

Responder::Responder(std::string instance, std::string host, std::vector<Service> services)
    : m_name(std::move(instance)), m_instance(fitted(m_name, {})), m_host(std::move(host)), m_services(std::move(services))
{
}

std::string Responder::fullName(const Service &service) const
{
    return detail::asciiLower(m_instance + '.' + service.type) + ".local";
}

void Responder::rename()
{
    const std::string machine = m_host.rfind(kHostPrefix, 0) == 0 ? m_host.substr(kHostPrefix.size()) : m_host;
    const bool said = detail::asciiLower(m_name).find(machine) != std::string::npos; // the application's own name has the machine's
    const int number = ++m_renamed + (said ? 1 : 0);
    m_instance =
        fitted(m_name, (said ? std::string() : " (" + machine + ")") + (number > 1 ? ' ' + std::to_string(number) : std::string()));
}

Bytes Responder::probe() const
{
    Bytes packet, questions, proposed;
    for (const Service &s : m_services) {
        Bytes full;
        appendLabel(full, m_instance);
        detail::append(full, encodeName(s.type + ".local"));
        detail::append(questions, full);
        put16(questions, TypeANY);
        put16(questions, ClassIN); // answered to the group: a unicast answer would reach one only of those that share the port
        putRecord(proposed, full, TypeSRV, ClassIN, 120, serviceData(s.port, m_host));
    }
    const auto count = std::uint16_t(m_services.size());
    for (const std::uint16_t field : {std::uint16_t(0), std::uint16_t(0), count, std::uint16_t(0), count, std::uint16_t(0)})
        put16(packet, field);
    detail::append(packet, questions);
    detail::append(packet, proposed);
    return packet;
}

bool Responder::contradicted(const std::uint8_t *packet, std::size_t size) const
{
    const std::string host = detail::asciiLower(m_host) + ".local";
    for (const Record &r : parseResponse(packet, size))
        if (r.type == TypeSRV && r.ttl > 0)
            for (const Service &s : m_services)
                if (detail::asciiLower(r.name) == fullName(s) && (r.port != s.port || detail::asciiLower(r.target) != host)) return true;
    return false;
}

bool Responder::yields(const std::uint8_t *packet, std::size_t size) const
{
    if (size < 12 || (packet[2] & 0x80)) return false; // an answer
    const std::vector<Record> proposed = parseRecords(packet, size);
    for (const Service &s : m_services)
        for (const Record &r : proposed)
            if (r.type == TypeSRV &&
                detail::asciiLower(r.name) == fullName(s)) // the larger record goes first; the first service decides for all
                return std::pair(r.port, encodeName(r.target)) > std::pair(s.port, encodeName(m_host + ".local"));
    return false;
}

std::vector<std::string> parseQuestions(const std::uint8_t *p, std::size_t size, std::size_t *end)
{
    std::vector<std::string> names;
    if (size < 12 || (u16(p + 2) & 0x8000)) return names; // a response
    const int questions = u16(p + 4);
    if (questions > kMaxQuestions) return names;
    std::size_t pos = 12;
    for (int q = 0; q < questions; ++q) {
        std::string name;
        std::size_t next = 0;
        if (!readName(p, size, pos, name, next) || next + 4 > size) return {};
        pos = next + 4; // type, class
        names.push_back(detail::asciiLower(std::move(name)));
    }
    if (end) *end = pos;
    return names;
}

std::string hostLabel(std::string_view localHostName)
{
    std::string h = detail::asciiLower(std::string(localHostName));
    if (endsWith(h, ".local")) h.resize(h.size() - 6);
    h.erase(std::remove_if(h.begin(), h.end(), [](char c) { return !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'); }), h.end());
    if (h.empty()) h = "host";
    return std::string(kHostPrefix) + h.substr(0, 40);
}

bool Responder::asked(const std::uint8_t *packet, std::size_t size, std::size_t *questionEnd) const
{
    *questionEnd = 12;
    const std::string host = detail::asciiLower(m_host) + ".local";
    for (const std::string &name : parseQuestions(packet, size, questionEnd)) {
        if (name == host) return true;
        for (const Service &s : m_services)
            if (name == detail::asciiLower(s.type) + ".local" || name == fullName(s)) return true;
    }
    return false;
}

bool Responder::asks(const std::uint8_t *packet, std::size_t size) const
{
    std::size_t end = 0;
    return asked(packet, size, &end);
}

std::optional<Responder::Answer> Responder::answer(const std::uint8_t *packet, std::size_t size, std::uint16_t senderPort,
                                                   const std::vector<std::uint32_t> &addresses, std::int64_t nowMs)
{
    std::size_t questionEnd = 12;
    if (!asked(packet, size, &questionEnd)) return std::nullopt;
    if (senderPort != kPort) {
        if (m_lastLegacyMs && nowMs - *m_lastLegacyMs < kLegacyIntervalMs) return std::nullopt;
        m_lastLegacyMs = nowMs;
        // A legacy unicast reply repeats the transaction ID and the question
        const Bytes response = announcement(addresses, 10);
        Answer a;
        a.unicast = true;
        a.packet.assign(response.begin(), response.begin() + 12);
        a.packet[0] = packet[0];
        a.packet[1] = packet[1];
        a.packet[4] = packet[4];
        a.packet[5] = packet[5];
        a.packet.insert(a.packet.end(), packet + 12, packet + questionEnd);
        a.packet.insert(a.packet.end(), response.begin() + 12, response.end());
        return a;
    }
    if (m_lastAnswerMs && nowMs - *m_lastAnswerMs <= 250) return std::nullopt;
    m_lastAnswerMs = nowMs;
    return Answer{false, announcement(addresses, 120)};
}

std::vector<Record> parseResponse(const std::uint8_t *p, std::size_t size)
{
    return size < 12 || !(p[2] & 0x80) ? std::vector<Record>{} : parseRecords(p, size); // only the answers
}

namespace {

// The records of a packet of 12 bytes or more, a query's (what a probe proposes) as an answer's
std::vector<Record> parseRecords(const std::uint8_t *p, std::size_t size)
{
    std::vector<Record> out;
    const int questions = u16(p + 4);
    const int records = u16(p + 6) + u16(p + 8) + u16(p + 10);
    if (questions > kMaxQuestions) return out;
    std::size_t at = 12;
    for (int i = 0; i < questions; ++i) {
        std::string name;
        std::size_t next = 0;
        if (!readName(p, size, at, name, next) || next + 4 > size) return out;
        at = next + 4;
    }
    for (int i = 0; i < records && out.size() < kMaxRecords; ++i) {
        Record r;
        std::size_t next = 0;
        if (!readName(p, size, at, r.name, next) || next + 10 > size) return out;
        r.type = u16(p + next);
        r.ttl = u32(p + next + 4);
        const std::size_t len = u16(p + next + 8);
        const std::size_t data = next + 10;
        if (data + len > size) return out;
        at = data + len;
        std::size_t n = 0;
        if (r.type == TypePTR) {
            if (!readName(p, size, data, r.target, n)) continue;
        } else if (r.type == TypeSRV) {
            if (len < 7 || !readName(p, size, data + 6, r.target, n)) continue;
            r.port = u16(p + data + 4);
        } else if (r.type == TypeA) {
            if (len != 4) continue;
            r.address = u32(p + data);
        } else {
            continue;
        }
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace

Bytes buildQuery(const std::string &serviceType, std::uint16_t id)
{
    Bytes q;
    put16(q, id);
    put16(q, 0);
    put16(q, 1); // one question
    put16(q, 0);
    put16(q, 0);
    put16(q, 0);
    detail::append(q, encodeName(serviceType + ".local"));
    put16(q, TypePTR);
    put16(q, ClassIN);
    return q;
}

Browser::Browser(const std::string &serviceType) : m_type(detail::asciiLower(serviceType) + ".local") {}

void Browser::forget(const std::string &instance, std::vector<Event> &out)
{
    m_srv.erase(instance);
    m_names.erase(instance);
    m_expirations.erase(instance);
    const auto it = m_devices.find(instance);
    if (it == m_devices.end()) return;
    out.push_back({false, it->second});
    m_devices.erase(it);
}

std::vector<Browser::Event> Browser::expire(std::int64_t nowMs)
{
    std::vector<Event> out;
    std::vector<std::string> gone;
    for (const auto &[instance, at] : m_expirations)
        if (nowMs >= at) gone.push_back(instance);
    for (const std::string &instance : gone) forget(instance, out);
    return out;
}

std::vector<Device> Browser::devices() const
{
    std::vector<Device> out;
    out.reserve(m_devices.size());
    for (const auto &d : m_devices) out.push_back(d.second);
    return out;
}

void Browser::clear()
{
    m_devices.clear();
    m_srv.clear();
    m_expirations.clear();
    m_hosts.clear();
    m_names.clear();
}

std::vector<Browser::Event> Browser::handle(const std::uint8_t *packet, std::size_t size, std::int64_t nowMs)
{
    std::vector<Event> out;
    const std::string suffix = '.' + m_type;
    const auto full = [](const std::map<std::string, std::string> &names, const std::string &key) {
        return names.size() >= kMaxInstances && !names.count(key);
    };
    // An address a host no longer says is forgotten with its TTL (a new DHCP lease), which also gives its place back
    for (auto host = m_hosts.begin(); host != m_hosts.end();) { // not std::erase_if: the one of GCC 12 shows the hosts as const
        std::erase_if(host->second, [nowMs](const Address &a) { return nowMs >= a.until; });
        host = host->second.empty() ? m_hosts.erase(host) : std::next(host);
    }
    for (const Record &r : parseResponse(packet, size)) {
        if (r.type == TypePTR && detail::asciiLower(r.name) == m_type) {
            const std::string key = detail::asciiLower(r.target);
            if (r.ttl == 0) { // goodbye
                forget(key, out);
                continue;
            }
            if (!endsWith(key, suffix) || full(m_names, key)) continue;
            m_names[key] = r.target;
            const auto srv = m_srv.find(key);
            // A name whose service record never comes is forgotten with the pointer, which gives its place back
            const std::uint32_t ttl = srv == m_srv.end() ? r.ttl : std::min(r.ttl, srv->second.ttl);
            m_expirations[key] = nowMs + std::int64_t(ttl) * 1000;
        } else if (r.type == TypeSRV && endsWith(detail::asciiLower(r.name), suffix)) {
            const std::string key = detail::asciiLower(r.name);
            if (r.ttl == 0) {
                forget(key, out);
                continue;
            }
            if (full(m_names, key)) continue;
            m_srv[key] = r;
            m_names[key] = r.name;
            m_expirations[key] = nowMs + std::int64_t(r.ttl) * 1000;
        } else if (r.type == TypeA && r.ttl > 0) {
            // A host answers on each interface with that interface's address (a phone plugged in by USB adds a 169.254.x.x one):
            // all are kept, the best is chosen below, so the device does not flip between them as the answers come.
            const std::string host = detail::asciiLower(r.name);
            if (m_hosts.size() >= kMaxHosts && !m_hosts.count(host)) continue;
            std::vector<Address> &heard = m_hosts[host];
            const std::int64_t until = nowMs + std::int64_t(r.ttl) * 1000;
            const auto known = std::find_if(heard.begin(), heard.end(), [&r](const Address &a) { return a.ip == r.address; });
            if (known != heard.end()) known->until = until;
            else if (heard.size() < kMaxAddressesPerHost) heard.push_back({r.address, until});
        }
    }
    for (Event &e : expire(nowMs)) out.push_back(std::move(e));
    resolve(out);
    return out;
}

std::vector<Browser::Event> Browser::setLinks(std::vector<Link> links)
{
    m_links = std::move(links);
    std::vector<Event> out;
    resolve(out);
    return out;
}

// Of the addresses of a host, the one to reach it at: on a network of ours if there is one, and last an address that an interface with no
// network gave itself (169.254.0.0/16: USB links, an unplugged cable). The current one stays while there is none better
std::uint32_t Browser::best(const std::vector<Address> &heard, std::uint32_t current) const
{
    const auto rank = [this](std::uint32_t ip) {
        const bool here = std::any_of(m_links.begin(), m_links.end(), [ip](const Link &l) { return onLink(ip, l.address, l.netmask); });
        return (here ? 2 : 0) + (isLinkLocal(ip) || isLoopback(ip) ? 0 : 1);
    };
    std::uint32_t chosen = heard.front().ip;
    for (const Address &a : heard)
        if (rank(a.ip) > rank(chosen) || (a.ip == current && rank(a.ip) == rank(chosen))) chosen = a.ip;
    return chosen;
}

// The devices whose service and host are both known, told when they are new or not where they were
void Browser::resolve(std::vector<Event> &out)
{
    const std::string suffix = '.' + m_type;
    for (const auto &[key, srv] : m_srv) {
        const auto host = m_hosts.find(detail::asciiLower(srv.target));
        if (host == m_hosts.end() || host->second.empty()) continue;
        Device d;
        const auto name = m_names.find(key);
        const std::string instance = name != m_names.end() ? name->second : key;
        d.name = instance.substr(0, instance.size() - std::min(instance.size(), suffix.size()));
        d.host = srv.target;
        const auto known = m_devices.find(key);
        d.address = best(host->second, known != m_devices.end() ? known->second.address : 0);
        d.port = srv.port;
        if (known != m_devices.end() && known->second == d) continue;
        m_devices[key] = d;
        out.push_back({true, d});
    }
}

} // namespace pxs::core::mdns
