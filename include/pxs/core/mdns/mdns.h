#pragma once
// DNS-SD over multicast DNS, as far as OSCQuery needs it: announcing services ("_oscjson._tcp", "_osc._udp") and finding the
// devices of the network. The packets and what to do with them; the socket (UDP 5353, the group 224.0.0.251) is the
// application's (pxs-core::net, or a toolkit's). Everything read from the network is bounded and checked.
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::mdns {

using Bytes = std::vector<std::uint8_t>;

constexpr std::uint16_t kPort = 5353;
constexpr const char *kGroupAddress = "224.0.0.251";
constexpr std::uint16_t TypeA = 1, TypePTR = 12, TypeTXT = 16, TypeSRV = 33, TypeANY = 255;

// IPv4 addresses are the 32 bits in host order (127.0.0.1 is 0x7F000001)
std::string ipv4Text(std::uint32_t address);
inline bool isLinkLocal(std::uint32_t a) { return (a >> 16) == 0xA9FE; } // 169.254.0.0/16
inline bool isLoopback(std::uint32_t a) { return (a >> 24) == 127; }
// Whether a packet's source is on the link of an interface (its address and netmask). RFC 6762 section 11: what comes from elsewhere
// is not mDNS from this link, and is not answered or believed.
inline bool onLink(std::uint32_t source, std::uint32_t address, std::uint32_t netmask)
{
    return netmask != 0 && (source & netmask) == (address & netmask);
}
// A network this machine is on: its address there, and the netmask
struct Link {
    std::uint32_t address = 0, netmask = 0;
};

struct Service {
    std::string type; // "_oscjson._tcp"
    std::uint16_t port = 0;
};

// "a.b.local" as DNS writes it (labels of at most 63 bytes)
Bytes encodeName(std::string_view dottedName);
// An announcement (ttl 0: a goodbye). The instance name is one label whatever it holds.
Bytes buildResponse(const std::string &instance, const std::string &host, const std::vector<Service> &services,
                    const std::vector<std::uint32_t> &addresses, std::uint32_t ttl);
// The names asked in a query packet, in lower case (empty for responses and malformed packets). `end`: where the questions end.
std::vector<std::string> parseQuestions(const std::uint8_t *packet, std::size_t size, std::size_t *end = nullptr);
inline std::vector<std::string> parseQuestions(const Bytes &p, std::size_t *end = nullptr) { return parseQuestions(p.data(), p.size(), end); }
// The host label an application announces itself under, from the machine's name: "pxs-studio-mac" (not the operating
// system's own name: that one is answered by it)
std::string hostLabel(std::string_view localHostName);

// What announces: answers the queries that concern it. Its name is its own on the network (RFC 6762, sections 8 and 9): it is asked for
// before it is announced (probe), and the one who comes second takes another (rename)
class Responder {
public:
    Responder() = default;
    Responder(std::string instance, std::string host, std::vector<Service> services);

    const std::string &instance() const { return m_instance; }
    // "Is this name taken?", with what this one would answer
    Bytes probe() const;
    // An answer that gives this name to another service (a goodbye is none)
    bool contradicted(const std::uint8_t *packet, std::size_t size) const;
    // Another one asks for this name at the same moment, and goes first
    bool yields(const std::uint8_t *packet, std::size_t size) const;
    // "Show control", then "Show control (studio-mac)", then "Show control (studio-mac) 2"…
    void rename();

    Bytes announcement(const std::vector<std::uint32_t> &addresses, std::uint32_t ttl = 120) const
    {
        return buildResponse(m_instance, m_host, m_services, addresses, ttl);
    }
    struct Answer {
        bool unicast = false; // to the sender (a legacy query); else to the group
        Bytes packet;
    };
    // Whether a packet is a query for this host or one of its services: cheap, to be asked before the addresses are looked up
    bool asks(const std::uint8_t *packet, std::size_t size) const;
    // What to send for a received packet; `nowMs`: a monotonic clock. A burst of identical queries is answered once, and the legacy unicast
    // answers (a query from a port other than 5353, whose sender may be spoofed) are at most kLegacyIntervalMs apart: they must not
    // reflect a flood of small queries as larger answers
    std::optional<Answer> answer(const std::uint8_t *packet, std::size_t size, std::uint16_t senderPort,
                                 const std::vector<std::uint32_t> &addresses, std::int64_t nowMs);
    static constexpr std::int64_t kLegacyIntervalMs = 100;

private:
    std::string m_name, m_instance, m_host; // the name asked for, the one it has
    int m_renamed = 0;
    std::vector<Service> m_services;
    std::optional<std::int64_t> m_lastAnswerMs, m_lastLegacyMs;
    std::string fullName(const Service &service) const; // in lower case
    bool asked(const std::uint8_t *packet, std::size_t size, std::size_t *questionEnd) const;
};

// One record of a DNS packet
struct Record {
    std::string name;
    std::uint16_t type = 0;
    std::uint32_t ttl = 0;
    std::string target;        // PTR: the instance; SRV: the host
    std::uint16_t port = 0;    // SRV
    std::uint32_t address = 0; // A
};
std::vector<Record> parseResponse(const std::uint8_t *packet, std::size_t size); // empty for queries
// The question "who offers this service" ("_oscjson._tcp"); `id` is not 0 for a query sent from another port than 5353
Bytes buildQuery(const std::string &serviceType, std::uint16_t id = 0);

struct Device {
    std::string name;          // the instance: "Show control (studio-mac)"
    std::string host;          // its host name ("studio-mac.local")
    std::uint32_t address = 0; // where to reach it
    std::uint16_t port = 0;
    bool own = false; // announced by this very program, whatever name it was left with: net::Discovery knows it, a Browser does not
    bool operator==(const Device &o) const { return name == o.name && address == o.address && port == o.port; }
};

// What finds: keeps the devices heard of until they say goodbye or their announcement expires
class Browser {
public:
    struct Event {
        bool found = true; // else lost
        Device device;
    };
    explicit Browser(const std::string &serviceType = "_oscjson._tcp");

    std::vector<Event> handle(const std::uint8_t *packet, std::size_t size, std::int64_t nowMs);
    std::vector<Event> expire(std::int64_t nowMs);
    // The networks this machine is on, given at the start and each time they change: a device with several cards may say the addresses of
    // all of them, and is reached at one that is on a network of ours. The devices that get another address by it are found again
    std::vector<Event> setLinks(std::vector<Link> links);
    std::vector<Device> devices() const;
    void clear();

    static constexpr std::size_t kMaxInstances = 256, kMaxHosts = 256, kMaxAddressesPerHost = 16;

private:
    void forget(const std::string &instance, std::vector<Event> &out);
    void resolve(std::vector<Event> &out);
    std::vector<Link> m_links;
    std::string m_type; // "_oscjson._tcp.local"
    std::map<std::string, Device> m_devices; // by instance name (lower case)
    std::map<std::string, Record> m_srv;     // instance -> its SRV
    std::map<std::string, std::int64_t> m_expirations;
    struct Address {
        std::uint32_t ip = 0;
        std::int64_t until = 0; // its record is not believed past its TTL
    };
    std::uint32_t best(const std::vector<Address> &heard, std::uint32_t current) const;
    std::map<std::string, std::vector<Address>> m_hosts;       // host -> every address heard, in the order they came
    std::map<std::string, std::string> m_names;                // instance (lower case) -> the name as announced
};

} // namespace pxs::core::mdns
