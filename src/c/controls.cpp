#include "../json_bounded.h"
#include "internal.h"

#include <pxs/core/controls/hub.h>
#include <pxs/core/controls/list.h>

#include <array>
#include <cmath>
#include <deque>
#include <optional>
#include <unordered_map>
#include <utility>

namespace controls = pxs::core::controls;
using Json = nlohmann::json;

namespace {

// The numbers of a control as the page shows them: what the application says, whatever the range it was saved with
void assign(controls::Control &c, const double *v, std::size_t n)
{
    using Kind = controls::Control::Kind;
    const auto at = [&](std::size_t i, double def) { return i < n ? v[i] : def; };
    switch (c.kind) {
    case Kind::Color:
        for (std::size_t i = 0; i < 3; ++i) c.rgb[i] = at(i, c.rgb[i]);
        break;
    case Kind::Adsr:
        for (std::size_t i = 0; i < 4; ++i) c.adsr[i] = at(i, c.adsr[i]);
        break;
    case Kind::Multi: c.multi.assign(v, v + n); break;
    case Kind::Points:
        c.points.clear();
        for (std::size_t i = 0; i + 1 < n; i += 2) c.points.push_back({v[i], v[i + 1]});
        break;
    case Kind::Group:
    case Kind::Text: break;
    case Kind::Pad: c.value2 = at(1, c.value2); [[fallthrough]];
    default: c.value = at(0, c.value); break;
    }
}

Json parsed(const char *json)
{
    return pxs::core::jsonbound::parseBounded(json); // from outside: its nesting is bounded
}

// A control of an application's list: as it is saved, and what is derived and not kept
controls::Control read(const Json &o)
{
    controls::Control c = controls::Control::fromJson(pxs::core::jsonbound::dump(o));
    if (const auto reset = o.find("reset"); reset != o.end() && reset->is_boolean()) c.canReset = reset->get<bool>();
    const auto targets = o.find("targets");
    if (targets == o.end() || !targets->is_array() || targets->size() != c.targets.size()) return c;
    for (std::size_t i = 0; i < c.targets.size(); ++i)
        if (const Json &t = (*targets)[i]; t.is_object() && t.contains("label") && t["label"].is_string())
            c.targets[i].label = t["label"].get<std::string>();
    return c;
}

} // namespace

// The application's side of the hub: it keeps what the application said last, and what the clients asked until the application takes it.
// Nothing of a client is applied here
struct pxs_control_hub final : controls::Backend, controls::Delegate {
    struct Page {
        std::string html, csp;
    };
    struct Message {
        controls::ClientId client;
        std::string json;
    };
    std::vector<controls::Control> list;
    std::unordered_map<std::uint64_t, std::size_t> at; // id -> its place in the list
    std::uint64_t rev = 1;
    std::unordered_map<std::uint64_t, controls::FilterTrace> traces;
    std::optional<Page> front;
    std::deque<Message> messages;
    std::vector<controls::Out> out;
    std::size_t outNext = 0;
    controls::Hub hub{this, this};

    std::vector<controls::Control> controls() const override { return list; }
    controls::Control *find(std::uint64_t id)
    {
        const auto i = at.find(id);
        return i == at.end() ? nullptr : &list[i->second];
    }
    std::optional<controls::Control> control(std::uint64_t id) const override
    {
        const auto i = at.find(id);
        return i == at.end() ? std::nullopt : std::optional(list[i->second]);
    }
    std::uint64_t revision() const override { return rev; }
    std::string title() const override { return {}; } // the hub's name
    bool setValue(std::uint64_t, double) override { return false; }
    bool setPoint(std::uint64_t, double, double) override { return false; }
    bool setPoints(std::uint64_t, const std::vector<double> &) override { return false; }
    bool setMulti(std::uint64_t, const std::vector<double> &) override { return false; }
    bool setAdsr(std::uint64_t, const std::array<double, 4> &) override { return false; }
    bool setColor(std::uint64_t, double, double, double) override { return false; }
    bool setLayouts(const std::unordered_map<std::uint64_t, std::array<int, 4>> &) override { return false; }
    bool update(std::uint64_t, const controls::Control &) override { return false; }
    bool remove(std::uint64_t) override { return false; }
    std::optional<controls::FilterTrace> filterTrace(std::uint64_t id) const override
    {
        const auto i = traces.find(id);
        return i == traces.end() ? std::nullopt : std::optional(i->second);
    }

    bool servePage(const std::string &path, std::string *html, std::string *csp) override
    {
        if (path != "/" || !front) return false;
        *html = front->html;
        *csp = front->csp;
        return true;
    }
    bool takes(controls::ClientId client, const std::string &type, const std::string &json) override
    {
        messages.push_back({client, json});
        return type != "watch"; // the hub sends the trace of the tile to the client that watches it
    }
};

extern "C" {

char *pxs_control_read(const char *json)
{
    if (!json) return nullptr;
    PXS_TRY(nullptr, {
        const Json o = parsed(json);
        return o.is_object() ? duplicate(controls::Control::fromJson(json).toJson()) : nullptr;
    })
}

char *pxs_control_edit(const char *json, const char *props)
{
    if (!json || !props) return nullptr;
    PXS_TRY(nullptr, {
        if (!parsed(json).is_object() || !parsed(props).is_object()) return nullptr;
        controls::Control c = controls::Control::fromJson(json);
        c.applyProps(props);
        return duplicate(
            controls::Control::fromJson(c.toJson()).toJson()); // read again: as many bars or points as it now has, each in range
    })
}

char *pxs_controls_tidy(const char *json)
{
    if (!json) return nullptr;
    PXS_TRY(nullptr, {
        const Json array = parsed(json);
        if (!array.is_array()) return nullptr;
        std::vector<controls::Control> list;
        for (const Json &o : array)
            if (o.is_object()) list.push_back(read(o));
        controls::tidyGroups(list);
        std::string out = "[";
        for (const controls::Control &c : list) out += (out.size() > 1 ? "," : "") + c.toJson();
        return duplicate(out + "]");
    })
}

char *pxs_control_filter_catalog(void)
{
    PXS_TRY(nullptr, return duplicate(controls::filterCatalog());)
}

pxs_control_hub *pxs_control_hub_new(void)
{
    PXS_TRY(nullptr, return new pxs_control_hub;)
}

void pxs_control_hub_free(pxs_control_hub *hub)
{
    delete hub;
}

int pxs_control_pin_valid(const char *pin)
{
    PXS_TRY(0, return pin && controls::Hub::pinValid(pin) ? 1 : 0;)
}

int pxs_control_hub_set_pin(pxs_control_hub *hub, const char *pin)
{
    if (!hub || !pin) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, return hub->hub.setPin(pin) ? PXS_OK : PXS_ERR_REFUSED;)
}

int pxs_control_hub_set_page(pxs_control_hub *hub, const char *html, const char *csp, int frameable)
{
    if (!hub || !html || !csp) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.setPage(html, csp, frameable != 0);
        return PXS_OK;
    })
}

int pxs_control_hub_set_front_page(pxs_control_hub *hub, const char *html, const char *csp)
{
    if (!hub || (html && !csp)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (html) hub->front = pxs_control_hub::Page{html, csp};
        else hub->front.reset();
        return PXS_OK;
    })
}

int pxs_control_hub_set_options(pxs_control_hub *hub, const char *json)
{
    if (!hub || !json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const Json o = parsed(json);
        if (!o.is_object()) return PXS_ERR_MALFORMED;
        const auto integer = [&o](const char *key, int least, int most) -> std::optional<int> {
            const auto it = o.find(key);
            if (it == o.end() || !it->is_number()) return std::nullopt;
            const double v = it->get<double>();
            return std::isfinite(v) ? std::optional(static_cast<int>(std::clamp<double>(v, least, most))) : std::nullopt;
        };
        controls::Hub &h = hub->hub;
        if (const auto it = o.find("name"); it != o.end() && it->is_string()) h.setName(it->get<std::string>());
        if (const auto it = o.find("sizes"); it != o.end() && it->is_object()) h.setDefaultSizes(pxs::core::jsonbound::dump(*it));
        if (const auto it = o.find("inspector"); it != o.end() && it->is_string()) h.setPageOptions(it->get<std::string>(), "knob");
        if (const auto it = o.find("sharedPage"); it != o.end() && it->is_boolean()) h.setSharedPage(it->get<bool>());
        if (const auto v = integer("nameParts", 1, 4)) h.setNameParts(*v);
        if (const auto v = integer("maxFrame", 1024, 1 << 26)) h.setMaxFrame(static_cast<std::uint64_t>(*v));
        if (const auto v = integer("maxClients", 1, 1024)) h.setMaxClients(*v);
        if (const auto v = integer("pingInterval", 0, 3600000)) h.setPingInterval(*v);
        return PXS_OK;
    })
}

int pxs_control_hub_set_controls(pxs_control_hub *hub, const char *json)
{
    if (!hub || !json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const Json array = parsed(json);
        if (!array.is_array()) return PXS_ERR_MALFORMED;
        std::vector<controls::Control> list;
        std::unordered_map<std::uint64_t, std::size_t> at;
        for (const Json &o : array) {
            if (!o.is_object()) return PXS_ERR_MALFORMED;
            controls::Control c = read(o);
            if (c.id == 0 || !at.emplace(c.id, list.size()).second) return PXS_ERR_ARGUMENT;
            list.push_back(std::move(c));
        }
        hub->list = std::move(list);
        hub->at = std::move(at);
        ++hub->rev;
        return PXS_OK;
    })
}

int pxs_control_hub_set_numbers(pxs_control_hub *hub, uint64_t id, const double *numbers, size_t count)
{
    if (!hub || (count && !numbers)) return PXS_ERR_ARGUMENT;
    if (count > 64 || !std::all_of(numbers, numbers + count, [](double v) { return std::isfinite(v); })) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        controls::Control *c = hub->find(id);
        if (!c) return PXS_ERR_NOT_FOUND;
        assign(*c, numbers, count);
        return PXS_OK;
    })
}

int pxs_control_hub_set_text(pxs_control_hub *hub, uint64_t id, const char *text)
{
    if (!hub || !text) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        controls::Control *c = hub->find(id);
        if (!c) return PXS_ERR_NOT_FOUND;
        c->text = text;
        return PXS_OK;
    })
}

int pxs_control_hub_set_trace(pxs_control_hub *hub, uint64_t id, double in, const double *stages, size_t count)
{
    if (!hub || (count && !stages)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (count == 0) hub->traces.erase(id);
        else hub->traces[id] = controls::FilterTrace{in, std::vector<double>(stages, stages + count)};
        return PXS_OK;
    })
}

int pxs_control_hub_set_current_page(pxs_control_hub *hub, uint64_t id)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.setCurrentPage(id);
        return PXS_OK;
    })
}

uint64_t pxs_control_hub_open(pxs_control_hub *hub, const char *peer, int64_t now_ms)
{
    if (!hub || !peer) return 0;
    PXS_TRY(0, return hub->hub.open(peer, now_ms);)
}

int pxs_control_hub_receive(pxs_control_hub *hub, uint64_t client, const uint8_t *data, size_t size, int64_t now_ms)
{
    if (!hub || (size && !data)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.receive(client, data, size, now_ms);
        return PXS_OK;
    })
}

int pxs_control_hub_closed(pxs_control_hub *hub, uint64_t client)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::erase_if(hub->messages, [client](const auto &m) { return m.client == client; });
        hub->hub.closed(client);
        return PXS_OK;
    })
}

int pxs_control_hub_reset(pxs_control_hub *hub)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.reset();
        hub->messages.clear();
        hub->out.clear();
        hub->outNext = 0;
        return PXS_OK;
    })
}

int pxs_control_hub_tick(pxs_control_hub *hub, int64_t now_ms)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.tick(now_ms);
        return PXS_OK;
    })
}

int pxs_control_hub_clients(const pxs_control_hub *hub)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, return hub->hub.clientCount();)
}

int pxs_control_hub_drain(pxs_control_hub *hub, pxs_control_hub_out *out)
{
    if (!hub || !out) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (hub->outNext >= hub->out.size()) {
            hub->out = hub->hub.drain();
            hub->outNext = 0;
            if (hub->out.empty()) return 0;
        }
        const controls::Out &o = hub->out[hub->outNext++];
        *out = pxs_control_hub_out{o.client, o.bytes.data(), o.bytes.size(), o.close ? 1 : 0};
        return 1;
    })
}

char *pxs_control_hub_message(pxs_control_hub *hub, uint64_t *client)
{
    if (!hub || !client || hub->messages.empty()) return nullptr;
    PXS_TRY(nullptr, {
        char *text = duplicate(hub->messages.front().json);
        if (!text) return nullptr;
        *client = hub->messages.front().client;
        hub->messages.pop_front();
        return text;
    })
}

int pxs_control_hub_send(pxs_control_hub *hub, uint64_t client, const char *json)
{
    if (!hub || !json) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.sendText(client, json);
        return PXS_OK;
    })
}

int pxs_control_hub_leave_controls(pxs_control_hub *hub, uint64_t client)
{
    if (!hub) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        hub->hub.leaveControls(client);
        return PXS_OK;
    })
}

} // extern "C"
