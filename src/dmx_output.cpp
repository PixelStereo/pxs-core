#include <pxs/core/dmx/output.h>

#include "json_bounded.h"
#include "json_read.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>

namespace pxs::core::dmx {

using Json = nlohmann::json;

namespace {

bool isIpv4(const std::string &text)
{
    int parts = 0;
    std::size_t at = 0;
    while (parts < 4) {
        const std::size_t from = at;
        int n = 0;
        while (at < text.size() && at - from < 3 && text[at] >= '0' && text[at] <= '9') n = n * 10 + (text[at++] - '0');
        if (at == from || n > 255 || (at - from > 1 && text[from] == '0')) return false;
        ++parts;
        if (parts == 4) break;
        if (at >= text.size() || text[at] != '.') return false;
        ++at;
    }
    return at == text.size();
}

} // namespace

std::optional<int> Output::wireUniverse(int universe) const
{
    if (universe < 1 || universe > (sacn() ? 63999 : 32768)) return {};
    return sacn() ? universe : universe - 1;
}

std::string Output::validate() const
{
    if (!(rate >= 1 && rate <= maxRate())) return "The rate is 1 to " + std::to_string(int(maxRate())) + " frames a second";
    if (priority < 0 || priority > 200) return "The sACN priority is 0 to 200";
    if (port < 0 || port > 65535) return "The port is 0 to 65535";
    if (!interfaceAddress.empty() && !isIpv4(interfaceAddress)) return "The network card is an IPv4 address";
    if (delivery == Delivery::Unicast) {
        if (destinations.empty()) return "Unicast needs at least one IPv4 address";
        if (destinations.size() > kMaxDestinations) return "Too many addresses";
        for (const auto &d : destinations)
            if (!isIpv4(d)) return "Not an IPv4 address: " + d;
    }
    return {};
}

std::string toJson(const Output &o)
{
    return jsonbound::dump(Json{{"id", std::to_string(o.id)}, // as text: a 64-bit id does not survive a JSON number everywhere
                                {"name", o.name},
                                {"enabled", o.enabled},
                                {"protocol", o.sacn() ? "sacn" : "artnet"},
                                {"delivery", o.delivery == Delivery::Unicast ? "unicast" : "group"},
                                {"destinations", o.destinations},
                                {"interface", o.interfaceAddress},
                                {"port", o.port},
                                {"rate", o.rate},
                                {"priority", o.priority},
                                {"sourceName", o.sourceName},
                                {"transmission", o.transmission == Transmission::Partial ? "partial" : "full"}});
}

std::optional<Output> outputFromJson(std::string_view text)
{
    namespace read = jsonread;
    const Json j = jsonbound::parseBounded(text);
    if (!j.is_object()) return {};
    const auto number = [&](const char *key, double def, double low, double high) {
        return std::clamp(read::finite(read::number(j, key, def), def), low, high);
    };
    const auto string = [&](const char *key, const std::string &def) {
        return read::member(j, key).is_string() ? read::text(j, key) : def;
    };
    Output o;
    const std::string id = read::text(j, "id");
    std::from_chars(id.data(), id.data() + id.size(), o.id);
    o.name = read::text(j, "name");
    o.enabled = read::boolean(j, "enabled", o.enabled);
    o.protocol = read::text(j, "protocol") == "sacn" ? Protocol::Sacn : Protocol::ArtNet;
    o.delivery = read::text(j, "delivery") == "unicast" ? Delivery::Unicast : Delivery::Group;
    for (const Json &d : read::arrayOf(j, "destinations"))
        if (d.is_string() && o.destinations.size() < Output::kMaxDestinations) o.destinations.push_back(d.get<std::string>());
    o.interfaceAddress = read::text(j, "interface");
    o.port = int(number("port", 0, 0, 65535));
    o.rate = number("rate", o.rate, 1, o.maxRate());
    o.priority = int(number("priority", o.priority, 0, 200));
    o.sourceName = string("sourceName", o.sourceName);
    o.transmission = read::text(j, "transmission") == "partial" ? Transmission::Partial : Transmission::Full;
    return o;
}

} // namespace pxs::core::dmx
