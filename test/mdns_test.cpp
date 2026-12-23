#include <pxs/core/mdns/mdns.h>

#include "check.h"

#include <algorithm>

using namespace pxs::core::mdns;

static void exchange()
{
    Responder responder("My App 1.2", "pxs-mac", {{"_oscjson._tcp", 5678}, {"_osc._udp", 9000}});
    const std::vector<std::uint32_t> addresses = {0xA9FE0001, 0xC0A80102}; // link-local first
    Browser browser;

    const Bytes query = buildQuery("_oscjson._tcp");
    const auto asked = parseQuestions(query);
    CHECK_EQ(asked.size(), 1u);
    CHECK(!asked.empty() && asked[0] == "_oscjson._tcp.local");
    CHECK(parseResponse(query.data(), query.size()).empty());

    const auto multicast = responder.answer(query.data(), query.size(), kPort, addresses, 1000);
    CHECK(multicast && !multicast->unicast);
    CHECK(!responder.answer(query.data(), query.size(), kPort, addresses, 1100)); // a burst is answered once
    const Bytes legacyQuery = buildQuery("_oscjson._tcp", 7);
    const auto legacy = responder.answer(legacyQuery.data(), legacyQuery.size(), 40000, addresses, 1100);
    CHECK(legacy && legacy->unicast && legacy->packet[1] == 7);
    CHECK(parseQuestions(multicast->packet).empty());
    const Bytes other = buildQuery("_http._tcp");
    CHECK(!responder.answer(other.data(), other.size(), kPort, addresses, 9000));
    CHECK(responder.asks(query.data(), query.size()) && !responder.asks(other.data(), other.size()));
    // legacy unicast answers are spaced: a flood of small queries (from a spoofed address) is not reflected as larger answers
    int answered = 0;
    for (int i = 0; i < 1000; ++i) answered += responder.answer(legacyQuery.data(), legacyQuery.size(), 40000, addresses, 5000 + i % 50).has_value();
    CHECK(answered <= 1);
    CHECK(responder.answer(legacyQuery.data(), legacyQuery.size(), 40000, addresses, 5000 + 49 + Responder::kLegacyIntervalMs));

    for (const Bytes *packet : {&multicast->packet, &legacy->packet}) {
        browser.clear();
        const auto events = browser.handle(packet->data(), packet->size(), 0);
        CHECK_EQ(events.size(), 1u);
        if (events.empty()) continue;
        CHECK(events[0].found);
        CHECK_EQ(events[0].device.name, std::string("My App 1.2"));
        CHECK_EQ(events[0].device.host, std::string("pxs-mac.local"));
        CHECK_EQ(events[0].device.port, 5678);
        CHECK_EQ(ipv4Text(events[0].device.address), std::string("192.168.1.2"));
    }
    CHECK(browser.handle(legacy->packet.data(), legacy->packet.size(), 100).empty()); // nothing new
    CHECK(browser.expire(5000).empty());
    const auto expired = browser.expire(11000); // the legacy reply's 10 s
    CHECK(expired.size() == 1 && !expired[0].found);

    browser.handle(multicast->packet.data(), multicast->packet.size(), 0);
    const Bytes goodbye = responder.announcement(addresses, 0);
    const auto gone = browser.handle(goodbye.data(), goodbye.size(), 1);
    CHECK(gone.size() == 1 && !gone[0].found);
    CHECK(browser.devices().empty());
}

// A host that comes back with another address (a new DHCP lease) is found there once the old one is past its TTL
static void addressesAge()
{
    Browser browser;
    const auto says = [&browser](std::uint32_t ip, std::int64_t at) {
        const Bytes p = buildResponse("Dev", "host", {{"_oscjson._tcp", 1000}}, {ip}, 120);
        browser.handle(p.data(), p.size(), at);
        const auto devices = browser.devices();
        return devices.size() == 1 ? devices[0].address : 0u;
    };
    CHECK_EQ(says(0xC0A8010A, 0), 0xC0A8010Au);
    CHECK_EQ(says(0xC0A80114, 60000), 0xC0A8010Au); // two interfaces of one host: it does not flip
    CHECK_EQ(says(0xC0A80114, 121000), 0xC0A80114u);
    // Hosts that come and go do not fill the list for ever
    for (int i = 0; i < 2000; ++i) {
        const Bytes p = buildResponse("d" + std::to_string(i), "h" + std::to_string(i), {{"_oscjson._tcp", 1}}, {0xC0A80001}, 1);
        browser.handle(p.data(), p.size(), 1000000 + i * 1000);
    }
    CHECK_EQ(says(0xC0A80114, 9000000), 0xC0A80114u);
    // Nor do names said by a pointer alone, whose service record never comes
    browser.clear();
    for (int i = 0; i < 2000; ++i) {
        Bytes p = {0, 0, 0x84, 0, 0, 0, 0, 1, 0, 0, 0, 0};
        const Bytes type = encodeName("_oscjson._tcp.local");
        const Bytes target = encodeName("ghost" + std::to_string(i) + "._oscjson._tcp.local");
        p.insert(p.end(), type.begin(), type.end());
        const std::uint8_t fixed[] = {0, TypePTR, 0, 1, 0, 0, 0, 1, 0, std::uint8_t(target.size())}; // TTL 1 s
        p.insert(p.end(), std::begin(fixed), std::end(fixed));
        p.insert(p.end(), target.begin(), target.end());
        browser.handle(p.data(), p.size(), 10000000 + i);
    }
    browser.expire(20000000); // as a discovery does every second
    CHECK_EQ(says(0xC0A80114, 20000000), 0xC0A80114u);
}

static void hostile()
{
    const Bytes good = buildResponse("x", "h", {{"_oscjson._tcp", 1}}, {0x7F000001}, 120);
    Browser browser;
    Responder responder("x", "h", {{"_oscjson._tcp", 1}});
    for (std::size_t n = 0; n < good.size(); ++n) {
        parseResponse(good.data(), n);
        browser.handle(good.data(), n, 0);
    }
    unsigned seed = 1;
    for (int i = 0; i < 20000; ++i) {
        Bytes p = i % 2 ? good : buildQuery("_oscjson._tcp");
        for (int k = 0; k < 4; ++k) {
            seed = seed * 1103515245u + 12345u;
            p[(seed >> 16) % p.size()] = std::uint8_t(seed >> 8);
        }
        parseResponse(p.data(), p.size());
        parseQuestions(p);
        responder.answer(p.data(), p.size(), 1234, {}, i);
        browser.handle(p.data(), p.size(), i);
    }
    Bytes loop = {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0xC0, 12, 0, 12, 0, 1}; // a pointer to itself
    CHECK(parseQuestions(loop).empty());
    CHECK_EQ(hostLabel("Studio Mac!.local"), std::string("pxs-studiomac"));
    CHECK_EQ(hostLabel(""), std::string("pxs-host"));
}

// A packet is believed only from the link of one of our interfaces (RFC 6762 section 11)
void sourceOnTheLink()
{
    const std::uint32_t me = 0xC0A80105, mask = 0xFFFFFF00; // 192.168.1.5/24
    CHECK(onLink(0xC0A80142, me, mask));                    // 192.168.1.66
    CHECK(onLink(me, me, mask));
    CHECK(!onLink(0xC0A80201, me, mask)); // 192.168.2.1
    CHECK(!onLink(0x08080808, me, mask)); // 8.8.8.8
    CHECK(!onLink(0x08080808, me, 0));    // an interface without a netmask matches nothing
    CHECK(onLink(0x0A000002, 0x0A000001, 0xFFFFFFFF) == false); // a /32 is only itself
    CHECK(onLink(0x0A000001, 0x0A000001, 0xFFFFFFFF));
}

int main()
{
    sourceOnTheLink();
    exchange();
    addressesAge();
    hostile();
    return pxs_test::finish("mdns");
}
