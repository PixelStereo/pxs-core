#include <pxs/core/controls/hub.h>

#include <pxs/core/controls/list.h>
#include <pxs/core/controls/motion.h>
#include <pxs/core/websocket/frame.h>

#include "detail/text.h"
#include "controls_text.h"
#include "detail/http_head.h"
#include "json_bounded.h"
#include "json_read.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <map>
#include <random>
#include <set>

namespace pxs::core::controls {
namespace {

constexpr std::int64_t kHandMs = 4000; // a hand that has not been heard of for as long is gone: a connection may be lost without a word

using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

std::string statusText(int status)
{
    switch (status) {
    case 200: return "OK";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 429: return "Too Many Requests";
    default: return "Error";
    }
}

Bytes bytesOf(const std::string &s)
{
    return Bytes(s.begin(), s.end());
}

// An HTTP answer; the connection closes after it
Bytes response(int status, const std::string &body, const std::string &type, const std::string &extra = std::string(),
               bool frameable = false)
{
    std::string r = "HTTP/1.1 " + std::to_string(status) + ' ' + statusText(status) + "\r\n";
    r += "Content-Type: " + type + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n";
    r += "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n";
    r += frameable ? "X-Frame-Options: SAMEORIGIN\r\n" : "X-Frame-Options: DENY\r\n"; // framed by a page of the same site only
    r += extra + "Connection: close\r\n\r\n" + body;
    return bytesOf(r);
}

// Same time whatever the digits: a wrong PIN says nothing of how close it was
bool sameBytes(const std::string &a, const std::string &b)
{
    std::size_t diff = a.size() ^ b.size();
    for (std::size_t i = 0; i < std::max(a.size(), b.size()); ++i)
        diff |= static_cast<std::size_t>((i < a.size() ? static_cast<unsigned char>(a[i]) : 0) ^
                                         (i < b.size() ? static_cast<unsigned char>(b[i]) : 0));
    return diff == 0;
}

struct UrlTarget {
    std::string path, query;
};

UrlTarget splitTarget(const std::string &target)
{
    std::string t = target.substr(0, target.find('#'));
    UrlTarget out;
    const std::size_t q = t.find('?');
    out.path = detail::percentDecode(t.substr(0, q));
    if (q != std::string::npos) out.query = t.substr(q + 1);
    return out;
}

std::string queryValue(const std::string &query, const std::string &key)
{
    std::size_t at = 0;
    while (at <= query.size()) {
        const std::size_t end = std::min(query.find('&', at), query.size());
        const std::string item = query.substr(at, end - at);
        const std::size_t eq = item.find('=');
        if (detail::percentDecode(item.substr(0, eq)) == key) return eq == std::string::npos ? std::string() : detail::percentDecode(item.substr(eq + 1));
        at = end + 1;
    }
    return {};
}

// "http://host:port/path" -> "host:port"
std::string authorityOf(const std::string &origin)
{
    std::size_t from = origin.find("://");
    from = from == std::string::npos ? 0 : from + 3;
    const std::size_t end = std::min(origin.find('/', from), origin.size());
    return detail::asciiLower(origin.substr(from, end - from));
}

// Whether no name server of the Internet can point this "host[:port]" here: an address, a name of this network's own (one word, .local,
// .localhost). Any other name can be pointed at this machine by whoever owns it (DNS rebinding), and its page is then "of the same origin"
bool cannotBeRebound(const std::string &authority)
{
    if (!authority.empty() && authority.front() == '[') return true; // an IPv6 address
    const std::string host = authority.substr(0, authority.find(':'));
    if (host.empty()) return false;
    const auto endsWith = [&host](std::string_view end) {
        return host.size() > end.size() && host.compare(host.size() - end.size(), end.size(), end) == 0;
    };
    return detail::isIpv4(host) || host.find('.') == std::string::npos || endsWith(".local") || endsWith(".localhost");
}

std::uint64_t idIn(const Json &o, const char *k)
{
    return text::parseId(jsonread::text(o, k));
}

Json numbersOf(const std::vector<double> &v)
{
    if (v.size() > 1) {
        Json a = Json::array();
        for (const double x : v) a.push_back(x);
        return a;
    }
    return v.empty() ? 0.0 : v.front();
}

// The numbers of an array member, a word that is not a number as `def`; at most `most`
std::vector<double> numbersAt(const Json &o, const char *k, std::size_t most, double def)
{
    std::vector<double> out;
    const auto it = o.find(k);
    if (it == o.end() || !it->is_array()) return out;
    for (const Json &v : *it) {
        if (out.size() >= most) break;
        out.push_back(jsonread::numberOf(v, def));
    }
    return out;
}

Bytes textFrame(const std::string &json)
{
    return websocket::encode(websocket::Text, Bytes(json.begin(), json.end()));
}

// What a hand sets on the page
bool setsAValue(const std::string &type)
{
    return type == "set" || type == "color" || type == "point" || type == "adsr" || type == "multi" || type == "points" || type == "text";
}

} // namespace

struct Hub::Impl {
    struct Late {
        std::uint64_t id = 0;
        std::string type, text;
        std::string points; // the points of a pad the hand moves ("h"): each finger has a last word of its own
    };
    struct Client {
        ClientId id = 0;
        std::string peer;
        Bytes buffer;
        bool websocket = false, closing = false;
        bool ownPages = false; // see leaveControls
        std::uint64_t controlsSeen = ~0ull;
        std::unordered_map<std::uint64_t, std::vector<double>> sent; // the values the client has
        double budget = 300;                                         // messages it may still send this second
        std::uint64_t watching = 0;                                  // the tile whose filters it watches (its inspector is open)
        std::string traceSeen;
        std::int64_t openedAt = 0, heardAt = 0;
        bool asked = false; // whether it is there, since it was last heard
        websocket::Reader reader;
        std::map<std::uint64_t, std::int64_t> held; // what it has set and not let go ("rel") since, and when it last said so
        std::vector<Late> late;       // the last word on each control past the budget: taken as soon as it allows
    };
    struct Attempts {
        int failures = 0;
        std::int64_t until = 0, last = 0; // refused until, the last wrong code
    };
    void wrongCode(const std::string &peer);

    Hub &hub;
    Backend *backend;
    Delegate *delegate;
    std::map<ClientId, Client> clients;
    ClientId nextId = 1;
    std::map<std::string, Attempts> attempts; // by address
    std::vector<Out> out;
    std::string name = "Remote", pin, pageHtml, pageCsp;
    Json sizes = Json::object();
    std::string inspector = "always", physicsWidget = "knob";
    bool frameable = false, sharedPage = false;
    int nameParts = 2, idleMs = 10000, maxClients = kMaxClients, pingMs = 0;
    std::uint64_t currentPage = 0, maxFrame = 4096;
    std::int64_t now = 0;
    std::unordered_map<std::uint64_t, motion::Body> bodies;
    std::vector<std::vector<Control>> undoStack, redoStack;
    std::string lastWhat;
    std::int64_t lastAt = 0;
    std::vector<Control> clipboard; // copied or cut tiles (with what a section holds), for every client

    Impl(Hub &h, Backend *b, Delegate *d) : hub(h), backend(b), delegate(d) {}

    void say(ClientId client, Bytes bytes, bool close = false)
    {
        out.push_back({client, std::move(bytes), close});
        if (close) {
            const auto it = clients.find(client);
            if (it != clients.end()) it->second.closing = true;
        }
    }
    void send(Client &c, const std::string &json) { say(c.id, textFrame(json)); }
    void refuse(Client &c, Bytes answer) { say(c.id, std::move(answer), true); }
    void invalidateAll()
    {
        for (auto &entry : clients) entry.second.controlsSeen = ~0ull;
    }
    int websocketCount() const
    {
        int n = 0;
        for (const auto &entry : clients) n += entry.second.websocket;
        return n;
    }
    bool authorized(const std::string &presented) const { return pin.empty() || sameBytes(presented, pin); }
    void changedClients() const
    {
        if (delegate) delegate->clientsChanged(websocketCount());
    }
    void layoutEdited() const
    {
        if (delegate) delegate->layoutEdited();
    }
    void controlMoved() const
    {
        if (delegate) delegate->controlMoved();
    }

    // ---- HTTP
    void httpRequest(Client &c, const std::string &headText);
    void frames(Client &c);
    void onText(Client &c, const std::string &text);
    void keepLate(Client &c, const std::string &text);
    void takeLate(Client &c);
    void take(Client &c, const std::string &text);

    // ---- the controls
    std::string controlsMessage(const std::vector<Control> &controls) const;
    void push();
    void checkpoint(const std::string &what);
    bool undo();
    bool redo();
    void pasteClipboard(std::uint64_t page);
    void setCurrentPage(std::uint64_t id);
    bool intercept(std::uint64_t id, const std::string &type, const Json &o);
    void released(std::uint64_t id, int ball);
    void letGo(const std::set<std::uint64_t> &held);
    void letGoOfTheSilent();
    void stillHeld(Client &c, const Json &o);
};

// ---- the controls the page is told of

std::string Hub::Impl::controlsMessage(const std::vector<Control> &controls) const
{
    static const Json catalog = jsonbound::parseObject(filterCatalog()); // what the filter editor of a tile offers
    Json list = Json::array();
    for (const Control &c : controls) list.push_back(jsonbound::parseObject(c.wireJson()));
    const std::string title = backend->title();
    Json m = {{"t", "controls"},
              {"title", title.empty() ? name : title},
              {"show", delegate && delegate->hasShowPage()},
              {"sizes", sizes},
              {"inspector", inspector},
              {"nameParts", nameParts},
              {"sharedPage", sharedPage},
              {"page", std::to_string(currentPage)},
              {"filters", catalog},
              {"list", list}};
    return jsonbound::dump(m);
}

// Every 50 ms: the list to a client that has not got its latest form, then the values that changed
void Hub::Impl::push()
{
    if (websocketCount() == 0 || !backend) return;
    if (delegate) delegate->tick();
    for (auto &entry : clients) {
        Client &c = entry.second;
        if (!c.websocket || c.closing) continue;
        c.budget = std::min(300.0, c.budget + 15); // 300 a second
        takeLate(c);
    }
    const std::vector<Control> controls = backend->controls();
    const std::uint64_t revision = backend->revision();
    std::string list;
    for (auto &entry : clients) {
        Client &c = entry.second;
        if (!c.websocket || c.closing) continue;
        if (c.ownPages) continue;
        if (c.controlsSeen != revision) {
            if (list.empty()) list = controlsMessage(controls);
            send(c, list);
            c.controlsSeen = revision;
            c.sent.clear();
            for (const Control &control : controls) c.sent[control.id] = control.numbers();
            continue;
        }
        Json changed = Json::object();
        for (const Control &control : controls) {
            const std::vector<double> numbers = control.numbers();
            const auto found = c.sent.find(control.id);
            if (found != c.sent.end() && found->second == numbers) continue;
            c.sent[control.id] = numbers;
            changed[std::to_string(control.id)] =
                control.kind == Control::Kind::Text ? Json(control.text) : numbersOf(numbers); // words go as they are
        }
        if (!changed.empty()) send(c, jsonbound::dump(Json{{"t", "values"}, {"v", changed}}));
        if (c.watching) { // the filters of the tile whose inspector is open: what each one made of the last value
            const std::optional<FilterTrace> trace = backend->filterTrace(c.watching);
            if (trace) {
                Json v = Json::array();
                for (const double x : trace->stages) v.push_back(x);
                const std::string json = jsonbound::dump(Json{{"t", "stages"}, {"id", std::to_string(c.watching)}, {"in", trace->in}, {"v", v}});
                if (json != c.traceSeen) {
                    c.traceSeen = json;
                    send(c, json);
                }
            }
        }
    }
}

// Undo goes back over what changes the page (its controls, their places and settings), not over the values played
void Hub::Impl::checkpoint(const std::string &what)
{
    if (!backend) return;
    if (!what.empty() && what == lastWhat && now - lastAt < 1500) {
        lastAt = now; // the same thing again (a name typed, a tile dragged): one step
        return;
    }
    lastWhat = what;
    lastAt = now;
    undoStack.push_back(backend->controls());
    if (undoStack.size() > 50) undoStack.erase(undoStack.begin());
    redoStack.clear();
}

bool Hub::Impl::undo()
{
    if (undoStack.empty() || !backend) return false;
    std::vector<Control> before = backend->controls();
    if (!backend->restore(undoStack.back())) return false;
    undoStack.pop_back();
    redoStack.push_back(std::move(before));
    lastWhat.clear();
    return true;
}

bool Hub::Impl::redo()
{
    if (redoStack.empty() || !backend) return false;
    std::vector<Control> before = backend->controls();
    if (!backend->restore(redoStack.back())) return false;
    redoStack.pop_back();
    undoStack.push_back(std::move(before));
    lastWhat.clear();
    return true;
}

void Hub::Impl::setCurrentPage(std::uint64_t id)
{
    if (id == currentPage) return;
    currentPage = id;
    if (sharedPage) {
        const std::string frame = jsonbound::dump(Json{{"t", "page"}, {"id", std::to_string(id)}});
        for (auto &entry : clients)
            if (entry.second.websocket && !entry.second.closing && !entry.second.ownPages) send(entry.second, frame);
    }
    if (delegate) delegate->pageShown(id);
}

// The clipboard: copies of the tiles (and what a section holds), made when they were copied, so a cut tile can still be pasted
void Hub::Impl::pasteClipboard(std::uint64_t page)
{
    if (clipboard.empty() || !backend) return;
    checkpoint(std::string());
    std::unordered_map<std::uint64_t, std::uint64_t> made; // the old id -> the new one
    int below = 0, top = 1 << 20;
    for (const Control &c : clipboard)
        if (c.gw > 0) top = std::min(top, c.gy);
    for (const Control &c : backend->controls())
        if (c.gw > 0 && c.group == page && c.kind != Control::Kind::Group) below = std::max(below, c.gy + c.gh);
    below = top == (1 << 20) ? 0 : std::max(0, below - top);
    bool added = false;
    // The sections first, so what they hold has a group to go to
    for (int pass = 0; pass < 2; ++pass)
        for (const Control &c : clipboard) {
            if ((c.kind == Control::Kind::Group) != (pass == 0)) continue;
            Control n = c;
            n.id = 0;
            n.group = c.group && made.count(c.group) ? made[c.group] : page;
            if (n.gw > 0) n.gy += below; // placed: the block lands under what the page already holds, as it was laid out
            if (const std::uint64_t id = backend->add(n)) {
                made[c.id] = id;
                added = true;
            }
        }
    // A widget of a physics setting follows its control when that one was pasted with it
    for (const Control &c : clipboard) {
        if (!c.physTarget || !made.count(c.id)) continue;
        std::optional<Control> n = backend->control(made[c.id]);
        if (!n) continue;
        const auto target = made.find(c.physTarget);
        n->physTarget = target == made.end() ? 0 : target->second;
        if (n->physTarget) backend->update(n->id, *n);
    }
    if (added) layoutEdited();
}

// A control with a physics: what the hand sets is where the number should go, and the physics brings it there (and goes on once the hand lets go)
bool Hub::Impl::intercept(std::uint64_t id, const std::string &type, const Json &o)
{
    if (type != "set" && type != "point" && type != "points" && type != "multi") return false;
    const std::optional<Control> c = backend->control(id);
    if (!c || !c->moving()) {
        bodies.erase(id);
        return false;
    }
    const double none = std::nan("");
    std::vector<double> want;
    if (type == "set") {
        const auto v = o.find("v");
        want = {v == o.end() ? none : jsonread::numberOf(*v, none)};
    } else {
        want = numbersAt(o, type == "point" ? "xy" : "v", std::size_t{64}, none);
    }
    if (want.empty()) return false;
    const std::vector<double> current = c->numbers();
    if (want.size() > current.size()) want.resize(current.size());
    auto found = bodies.find(id);
    if (found == bodies.end() || found->second.pos.size() != current.size()) {
        motion::Body b;
        b.pos = b.target = motion::toUnits(*c, current);
        b.vel.assign(current.size(), 0.0);
        found = bodies.insert_or_assign(id, std::move(b)).first;
    }
    motion::Body &b = found->second;
    const std::vector<double> units = motion::toUnits(*c, want);
    // A pad's message names the balls the hand moves ("h"): the others keep going (their numbers in it are only where they were)
    std::vector<char> mine(units.size(), 1);
    if (c->kind == Control::Kind::Points && o.contains("h") && o["h"].is_array()) {
        std::fill(mine.begin(), mine.end(), 0);
        for (const Json &k : o["h"]) {
            const int ball = jsonread::integer(k, -1);
            for (int j = 2 * ball; ball >= 0 && j < 2 * ball + 2 && j < static_cast<int>(mine.size()); ++j)
                mine[static_cast<std::size_t>(j)] = 1;
        }
    }
    if (b.hand.size() != units.size()) b.hand.assign(units.size(), b.held ? 1 : 0);
    if (!b.held) std::fill(b.hand.begin(), b.hand.end(), 0);
    for (std::size_t i = 0; i < units.size() && i < want.size(); ++i)
        if (mine[i] && std::isfinite(want[i])) {
            b.target[i] = units[i];
            b.hand[i] = 1;
        }
    b.held = true;
    b.moving = true;
    b.movedAt = now;
    return true;
}

void Hub::Impl::released(std::uint64_t id, int ball)
{
    const auto found = bodies.find(id);
    if (found == bodies.end()) return;
    motion::Body &b = found->second;
    if (ball >= 0 && !b.hand.empty()) { // one finger up: that ball is thrown, the others are still held
        for (int j = 2 * ball; j < 2 * ball + 2 && j < static_cast<int>(b.hand.size()); ++j) b.hand[static_cast<std::size_t>(j)] = 0;
        b.held = std::any_of(b.hand.begin(), b.hand.end(), [](char h) { return h != 0; });
    } else {
        b.held = false;
    }
    b.moving = true;
}

// The buttons a client that is gone, or silent, was pressing: nobody else will ever let them go. One that another client presses too stays on
void Hub::Impl::letGo(const std::set<std::uint64_t> &held)
{
    if (held.empty() || !backend) return;
    bool moved = false;
    for (const Control &control : backend->controls()) {
        if (control.kind != Control::Kind::Button || control.value < 0.5 || !held.count(control.id)) continue;
        if (std::any_of(clients.begin(), clients.end(), [&](const auto &c) { return c.second.held.count(control.id) != 0; })) continue;
        moved |= backend->setValue(control.id, 0);
    }
    if (moved) controlMoved();
}

// A phone that lost its network says nothing more, and its connection may stay for minutes
void Hub::Impl::letGoOfTheSilent()
{
    std::set<std::uint64_t> silent;
    for (auto &entry : clients)
        for (auto h = entry.second.held.begin(); h != entry.second.held.end();) {
            if (now - h->second <= kHandMs) {
                ++h;
                continue;
            }
            silent.insert(h->first);
            h = entry.second.held.erase(h);
        }
    letGo(silent);
}

// A hand that rests on a control moves nothing: it is there all the same
void Hub::Impl::stillHeld(Client &c, const Json &o)
{
    const auto ids = o.find("ids");
    if (ids == o.end() || !ids->is_array()) return;
    for (std::size_t i = 0; i < ids->size() && i < 64; ++i) {
        if (!(*ids)[i].is_string()) continue;
        const std::uint64_t id = text::parseId((*ids)[i].get<std::string>());
        const auto body = bodies.find(id);
        if (body != bodies.end() && body->second.held) body->second.movedAt = now;
        const auto held = c.held.find(id);
        if (held != c.held.end()) held->second = now;
    }
}

// ---- what a client sends

void Hub::Impl::onText(Client &c, const std::string &text)
{
    if (c.budget < 1) return keepLate(c, text); // faster than any hand, or a network that gives at once what it had kept
    --c.budget;
    take(c, text);
}

// Past the budget: a control ends where the hand left it and a button is let go; the values in between, and anything else, are dropped
void Hub::Impl::keepLate(Client &c, const std::string &text)
{
    const Json o = jsonbound::parseObject(text);
    const std::string type = jsonread::text(o, "t");
    if (type == "hb") return stillHeld(c, o); // it moves nothing, and a hand that moves fast is no hand that is gone
    const std::uint64_t id = idIn(o, "id");
    const bool release = type == "rel"; // one for each finger
    if (!id || (!release && !setsAValue(type))) return;
    const auto hand = o.find("h");
    const std::string points = type == "points" && hand != o.end() ? jsonbound::dump(*hand) : std::string();
    std::erase_if(c.late,
                  [&](const Late &l) { return l.id == id && l.type == type && l.points == points && (!release || l.text == text); });
    if (c.late.size() < 256) c.late.push_back({id, type, text, points});
}

void Hub::Impl::takeLate(Client &c)
{
    std::size_t n = 0;
    for (; n < c.late.size() && c.budget >= 1; ++n) {
        --c.budget;
        take(c, c.late[n].text);
    }
    c.late.erase(c.late.begin(), c.late.begin() + static_cast<std::ptrdiff_t>(n));
}

void Hub::Impl::take(Client &c, const std::string &text)
{
    const Json o = jsonbound::parseObject(text);
    const std::string type = jsonread::text(o, "t");
    if (delegate && delegate->takes(c.id, type, text)) return;
    if (type == "layout") { // the page laid out again: where each control is, for every device
        std::unordered_map<std::uint64_t, std::array<int, 4>> places;
        const auto items = o.find("items");
        if (items != o.end() && items->is_object())
            for (auto it = items->begin(); it != items->end() && places.size() < 512; ++it) {
                if (!it->is_object()) continue;
                places[text::parseId(it.key())] = {jsonread::integer(*it, "x", 0), jsonread::integer(*it, "y", 0),
                                                   jsonread::integer(*it, "w", 1), jsonread::integer(*it, "h", 1)};
            }
        bool changed = false;
        for (const Control &control : backend->controls()) {
            const auto place = places.find(control.id);
            changed |= place != places.end() && place->second != std::array<int, 4>{control.gx, control.gy, control.gw, control.gh};
        }
        if (changed) checkpoint("layout");
        if (backend->setLayouts(places)) layoutEdited();
        return;
    }
    if (type == "showPage") {
        if (sharedPage) setCurrentPage(idIn(o, "id"));
        return;
    }
    if (type == "copy" || type == "cut" || type == "paste" || (type == "remove" && o.contains("ids"))) {
        if (type == "paste") return pasteClipboard(idIn(o, "page"));
        std::vector<std::uint64_t> ids;
        const auto given = o.find("ids");
        if (given != o.end() && given->is_array())
            for (const Json &v : *given)
                if (ids.size() < 256) ids.push_back(v.is_string() ? text::parseId(v.get<std::string>()) : 0);
        if (ids.empty()) return;
        const auto chosen = [&ids](std::uint64_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); };
        if (type == "copy" || type == "cut") {
            std::vector<Control> clip;
            for (const Control &each : backend->controls())
                if ((chosen(each.id) || (each.group && chosen(each.group))) && clip.size() < 512) clip.push_back(each);
            if (clip.empty()) return;
            clipboard = clip;
            if (type == "cut")
                for (const Control &each : clip)
                    if (!chosen(each.id)) ids.push_back(each.id); // what a cut section held goes with it
            if (type == "copy") return;
        }
        checkpoint(std::string()); // cut or remove several: one step of undo
        bool changed = false;
        for (const std::uint64_t id : ids) changed |= backend->remove(id);
        if (changed) layoutEdited();
        return;
    }
    if (type == "edit" || type == "remove") { // a tile's settings changed on the page, or the control removed
        const std::uint64_t target = idIn(o, "id");
        if (!target) return;
        if (type == "remove") {
            checkpoint(std::string());
            if (backend->remove(target)) layoutEdited();
            return;
        }
        std::optional<Control> found = backend->control(target);
        if (!found) return;
        const auto props = o.find("props");
        found->applyProps(props != o.end() && props->is_object() ? jsonbound::dump(*props) : std::string("{}"));
        checkpoint("edit" + std::to_string(target));
        if (backend->update(target, *found)) layoutEdited();
        return;
    }
    if (type == "physicsWidget") {
        const std::optional<Control> target = backend->control(idIn(o, "id"));
        std::optional<Control> made = target ? forPhysics(*target, jsonread::text(o, "key")) : std::nullopt;
        if (made) {
            made->widget = physicsWidget;
            checkpoint(std::string());
            if (backend->add(*made)) layoutEdited();
        }
        return;
    }
    if (type == "reset") {
        if (backend->reset(idIn(o, "id"))) controlMoved();
        return;
    }
    if (type == "undo" || type == "redo") {
        if (type == "undo" ? undo() : redo()) layoutEdited();
        return;
    }
    if (type == "watch") {
        c.watching = idIn(o, "id");
        c.traceSeen.clear();
        return;
    }
    if (type == "rel") {
        c.held.erase(idIn(o, "id"));
        released(idIn(o, "id"), jsonread::integer(o, "i", -1));
        return;
    }
    if (type == "hb") return stillHeld(c, o);
    if (!setsAValue(type)) {
        if (delegate) delegate->message(c.id, type, text);
        return;
    }
    const std::uint64_t id = idIn(o, "id");
    if (!id) return;
    if (intercept(id, type, o)) {
        controlMoved();
        return;
    }
    bool moved = false;
    const auto value = o.find("v");
    if (type == "set" && value != o.end() && value->is_number()) {
        moved = backend->setValue(id, jsonread::numberOf(*value, 0.0));
        if (moved) c.held[id] = now;
    } else if (type == "point") {
        const std::vector<double> xy = numbersAt(o, "xy", std::size_t{3}, 0.0);
        moved = xy.size() == 2 && backend->setPoint(id, xy[0], xy[1]);
    } else if (type == "points") {
        const std::vector<double> v = numbersAt(o, "v", static_cast<std::size_t>(Control::kPointsMax) * 2, 0.0);
        moved = !v.empty() && backend->setPoints(id, v);
    } else if (type == "multi") {
        const std::vector<double> v = numbersAt(o, "v", static_cast<std::size_t>(Control::kMultiMax), 0.0);
        moved = !v.empty() && backend->setMulti(id, v);
    } else if (type == "adsr") {
        const std::vector<double> v = numbersAt(o, "v", std::size_t{5}, 0.0);
        moved = v.size() == 4 && backend->setAdsr(id, {v[0], v[1], v[2], v[3]});
    } else if (type == "color") {
        const std::vector<double> rgb = numbersAt(o, "rgb", std::size_t{4}, 0.0);
        moved = rgb.size() == 3 && backend->setColor(id, rgb[0], rgb[1], rgb[2]);
    } else if (type == "text" && value != o.end() && value->is_string()) {
        moved = backend->setText(id, text::left(value->get<std::string>(), static_cast<std::size_t>(Control::kTextMax)));
    }
    if (moved) controlMoved();
}

void Hub::Impl::frames(Client &c)
{
    while (c.websocket && !c.closing) {
        websocket::Frame frame;
        const websocket::DecodeStatus status = c.reader.next(c.buffer, maxFrame, frame);
        if (status == websocket::DecodeStatus::NeedMore) return;
        if (status == websocket::DecodeStatus::Drop) {
            say(c.id, {}, true);
            return;
        }
        switch (frame.opcode) {
        case websocket::Text:
            if (backend) onText(c, std::string(frame.payload.begin(), frame.payload.end()));
            break;
        case websocket::Close: say(c.id, websocket::encode(websocket::Close, Bytes()), true); return;
        case websocket::Ping:
            frame.payload.resize(std::min<std::size_t>(frame.payload.size(), 125));
            say(c.id, websocket::encode(websocket::Pong, frame.payload));
            break;
        default: break;
        }
    }
}

// Too many in a row: the address waits. One that has been quiet for as long is forgotten, so that the list does not grow for ever
void Hub::Impl::wrongCode(const std::string &peer)
{
    for (auto it = attempts.begin(); it != attempts.end();)
        it = it->second.until <= now && now - it->second.last > Hub::kLockMs ? attempts.erase(it) : std::next(it);
    Attempts &a = attempts[peer];
    a.last = now;
    if (++a.failures < Hub::kMaxFailures) return;
    a.failures = 0;
    a.until = now + Hub::kLockMs;
}

void Hub::Impl::httpRequest(Client &c, const std::string &headText)
{
    const detail::HttpHead head = detail::parseHttpHead(headText);
    if (head.method() != "GET" || head.request.size() < 2) return refuse(c, response(400, {}, "text/plain"));
    const UrlTarget target = splitTarget(head.request[1]);
    const std::string &path = target.path;
    if (detail::asciiLower(head.header("upgrade")) == "websocket") {
        const auto known = attempts.find(c.peer);
        if (known != attempts.end() && known->second.until > now) return refuse(c, response(429, {}, "text/plain", "Retry-After: 60\r\n"));
        // Only the page this hub served opens it: a page of another site must not reach the application from a phone's browser
        const std::string origin = head.header("origin");
        const std::string host = detail::asciiLower(head.header("host"));
        // With a code, a rebound page has still to know it; with none, the name it was reached by is all that tells it apart
        const bool sameOrigin = origin.empty() || (authorityOf(origin) == host && (!pin.empty() || cannotBeRebound(host)));
        if (path != "/ws" || !sameOrigin || !authorized(queryValue(target.query, "pin"))) {
            if (path == "/ws" && sameOrigin) wrongCode(c.peer);
            return refuse(c, response(403, {}, "text/plain"));
        }
        if (websocketCount() >= maxClients) return refuse(c, response(429, {}, "text/plain"));
        attempts.erase(c.peer);
        say(c.id, bytesOf("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
                          websocket::acceptKey(head.header("sec-websocket-key")) + "\r\n\r\n"));
        c.websocket = true;
        changedClients();
        push(); // its first picture of the controls
        return;
    }
    if (path == "/info")
        return refuse(c, response(200, pin.empty() ? "{\"pin\":false}" : "{\"pin\":true}", "application/json")); // whether it asks a code
    std::string html, csp;
    if (path == "/") {
        if (delegate && delegate->servePage(path, &html, &csp)) // an application's own front page
            return refuse(c, response(200, html, "text/html; charset=utf-8", "Content-Security-Policy: " + csp + "\r\n"));
        return refuse(c, response(302, {}, "text/plain", "Location: /control\r\n"));
    }
    if (path == "/control" && !pageHtml.empty())
        return refuse(c, response(200, pageHtml, "text/html; charset=utf-8", "Content-Security-Policy: " + pageCsp + "\r\n", frameable));
    if (delegate && delegate->servePage(path, &html, &csp))
        return refuse(c, response(200, html, "text/html; charset=utf-8", "Content-Security-Policy: " + csp + "\r\n"));
    return refuse(c, response(404, {}, "text/plain"));
}

// ---- Hub

Hub::Hub(Backend *backend, Delegate *delegate) : m_impl(std::make_unique<Impl>(*this, backend, delegate))
{
}
Hub::~Hub() = default;

void Hub::setBackend(Backend *backend)
{
    m_impl->backend = backend;
}

bool Hub::pinValid(const std::string &pin)
{
    if (pin.size() < 4 || pin.size() > 32) return false;
    return std::all_of(pin.begin(), pin.end(), [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
    }); // it travels in an address
}

std::string Hub::makePin(int digits)
{
    std::random_device random;
    std::uniform_int_distribution<int> digit(0, 9);
    std::string pin;
    for (int i = 0; i < std::clamp(digits, 5, 12); ++i) pin += static_cast<char>('0' + digit(random));
    return pin;
}

bool Hub::setPin(const std::string &pin)
{
    if (!pin.empty() && !pinValid(pin)) return false;
    m_impl->pin = pin;
    return true;
}

void Hub::setPage(std::string html, std::string csp, bool frameable)
{
    m_impl->pageHtml = std::move(html);
    m_impl->pageCsp = std::move(csp);
    m_impl->frameable = frameable;
}

void Hub::setDefaultSizes(const std::string &json)
{
    const Json given = jsonbound::parseObject(json);
    Json clean = Json::object();
    for (auto it = given.begin(); it != given.end() && clean.size() < 64; ++it) {
        if (!it->is_array() || it->size() != 2 || it.key().size() >= 24) continue;
        clean[it.key()] =
            Json::array({std::clamp(jsonread::integer((*it)[0], 1), 1, 12), std::clamp(jsonread::integer((*it)[1], 1), 1, 40)});
    }
    if (clean == m_impl->sizes) return;
    m_impl->sizes = clean;
    m_impl->invalidateAll(); // each page is sent the list again, with the sizes
}

void Hub::setNameParts(int parts)
{
    parts = std::clamp(parts, 1, 4);
    if (parts == m_impl->nameParts) return;
    m_impl->nameParts = parts;
    m_impl->invalidateAll();
}

void Hub::setPageOptions(const std::string &inspector, const std::string &physicsWidget)
{
    const std::string i = inspector == "onDemand" ? inspector : "always";
    const std::string w = Control::cleanWidget(physicsWidget);
    if (i == m_impl->inspector && w == m_impl->physicsWidget) return;
    m_impl->inspector = i;
    m_impl->physicsWidget = w;
    m_impl->invalidateAll();
}

void Hub::setName(std::string name)
{
    m_impl->name = std::move(name);
}
void Hub::setMaxFrame(std::uint64_t bytes)
{
    m_impl->maxFrame = bytes;
}
void Hub::setIdleTimeout(int ms)
{
    m_impl->idleMs = ms;
}
void Hub::setMaxClients(int count)
{
    m_impl->maxClients = std::clamp(count, 1, 1024);
}
void Hub::setPingInterval(int ms)
{
    m_impl->pingMs = std::max(0, ms);
}

void Hub::setSharedPage(bool on)
{
    if (on == m_impl->sharedPage) return;
    m_impl->sharedPage = on;
    m_impl->invalidateAll();
}
bool Hub::sharedPage() const
{
    return m_impl->sharedPage;
}
std::uint64_t Hub::currentPage() const
{
    return m_impl->currentPage;
}
void Hub::setCurrentPage(std::uint64_t id)
{
    m_impl->setCurrentPage(id);
}

ClientId Hub::open(const std::string &peer, std::int64_t nowMs)
{
    Impl &s = *m_impl;
    s.now = nowMs;
    if (s.clients.size() >= static_cast<std::size_t>(s.maxClients) * 2) return 0; // a flood: no more room
    Impl::Client c;
    c.id = s.nextId++;
    c.peer = peer;
    c.openedAt = c.heardAt = nowMs;
    const ClientId id = c.id;
    s.clients.emplace(id, std::move(c));
    return id;
}

void Hub::receive(ClientId client, const std::uint8_t *data, std::size_t size, std::int64_t nowMs)
{
    Impl &s = *m_impl;
    s.now = nowMs;
    const auto it = s.clients.find(client);
    if (it == s.clients.end() || it->second.closing) return;
    Impl::Client &c = it->second;
    c.heardAt = nowMs;
    c.asked = false;
    c.buffer.insert(c.buffer.end(), data, data + size);
    if (!c.websocket) {
        static constexpr std::string_view kEnd = "\r\n\r\n";
        const auto end = std::search(c.buffer.begin(), c.buffer.end(), kEnd.begin(), kEnd.end());
        if (end == c.buffer.end()) {
            if (c.buffer.size() > kMaxHeader) s.say(c.id, {}, true);
            return;
        }
        const std::string head(c.buffer.begin(), end);
        c.buffer.erase(c.buffer.begin(), end + 4); // what follows is the client's first WebSocket frames, if it upgrades
        s.httpRequest(c, head);
    }
    s.frames(c);
}

void Hub::closed(ClientId client)
{
    Impl &s = *m_impl;
    const auto it = s.clients.find(client);
    if (it == s.clients.end()) return;
    const bool was = it->second.websocket;
    if (s.delegate) s.delegate->clientGone(client);
    std::set<std::uint64_t> held;
    for (const auto &h : it->second.held) held.insert(h.first);
    s.clients.erase(it);
    s.letGo(held);
    if (was) s.changedClients();
}

void Hub::reset()
{
    Impl &s = *m_impl;
    std::vector<ClientId> ids;
    ids.reserve(s.clients.size());
    for (const auto &entry : s.clients) ids.push_back(entry.first);
    for (const ClientId id : ids) closed(id);
    s.clients.clear();
    s.attempts.clear();
    s.bodies.clear();
    s.out.clear();
}

std::vector<Out> Hub::drain()
{
    std::vector<Out> out;
    out.swap(m_impl->out);
    return out;
}

void Hub::tick(std::int64_t nowMs)
{
    Impl &s = *m_impl;
    s.now = nowMs;
    for (auto &entry : s.clients) { // a connection that never says what it wants would hold one of the places for ever
        Impl::Client &c = entry.second;
        if (!c.websocket && !c.closing && nowMs - c.openedAt >= s.idleMs) s.say(c.id, {}, true);
        if (!c.websocket || c.closing || s.pingMs == 0 || nowMs - c.heardAt < s.pingMs) continue;
        if (nowMs - c.heardAt >= std::int64_t{2} * s.pingMs && c.asked) {
            s.say(c.id, {}, true);
        } else if (!c.asked) {
            c.asked = true;
            s.say(c.id, websocket::encode(websocket::Ping, Bytes()));
        }
    }
    s.letGoOfTheSilent();
    s.push();
}

bool Hub::physicsActive() const
{
    return !m_impl->bodies.empty();
}

void Hub::stepPhysics(std::int64_t nowMs)
{
    Impl &s = *m_impl;
    s.now = nowMs;
    constexpr double dt = 0.016;
    for (auto it = s.bodies.begin(); it != s.bodies.end();) {
        motion::Body &b = it->second;
        const std::optional<Control> c = s.backend ? s.backend->control(it->first) : std::nullopt;
        if (!c || !c->moving()) {
            it = s.bodies.erase(it);
            continue;
        }
        if (b.held && nowMs - b.movedAt > kHandMs) b.held = false; // the hand is gone without a word (a lost connection)
        const std::vector<double> before = b.pos;
        b.moving = motion::step(*c, b, dt);
        if (b.pos != before) {
            const std::vector<double> x = motion::fromUnits(*c, b.pos);
            switch (c->kind) {
            case Control::Kind::Slider: s.backend->setValue(c->id, x[0]); break;
            case Control::Kind::Pad:
                if (x.size() == 2) s.backend->setPoint(c->id, x[0], x[1]);
                break;
            case Control::Kind::Multi: s.backend->setMulti(c->id, x); break;
            case Control::Kind::Points: s.backend->setPoints(c->id, x); break;
            default: break;
            }
        }
        if (!b.moving && !b.held) {
            it = s.bodies.erase(it);
            continue;
        }
        ++it;
    }
}

int Hub::clientCount() const
{
    return m_impl->websocketCount();
}

std::vector<ClientId> Hub::websockets() const
{
    std::vector<ClientId> out;
    for (const auto &entry : m_impl->clients)
        if (entry.second.websocket && !entry.second.closing) out.push_back(entry.first);
    return out;
}

void Hub::sendText(ClientId client, const std::string &json)
{
    const auto it = m_impl->clients.find(client);
    if (it != m_impl->clients.end() && it->second.websocket && !it->second.closing) m_impl->send(it->second, json);
}

void Hub::leaveControls(ClientId client)
{
    const auto it = m_impl->clients.find(client);
    if (it != m_impl->clients.end()) it->second.ownPages = true;
}

void Hub::checkpoint(const std::string &what)
{
    m_impl->checkpoint(what);
}
bool Hub::undo()
{
    return m_impl->undo();
}
bool Hub::redo()
{
    return m_impl->redo();
}

} // namespace pxs::core::controls
