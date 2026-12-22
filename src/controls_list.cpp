#include <pxs/core/controls/list.h>

#include "controls_text.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>

namespace pxs::core::controls {

using Kind = Control::Kind;

namespace {

// A number the value holds as a number (a switch or a text is not one: it is only what it says)
std::optional<double> numeric(const Value &v)
{
    if (const auto *i = v.get<std::int32_t>()) return static_cast<double>(*i);
    if (const auto *i = v.get<std::int64_t>()) return static_cast<double>(*i);
    if (const auto *f = v.get<float>()) return static_cast<double>(*f);
    if (const auto *d = v.get<double>()) return *d;
    return std::nullopt;
}

bool onOff(const Value &v)
{
    if (const auto *b = v.get<bool>()) return *b;
    return v.truthy();
}

std::string wordOf(const Value &v)
{
    const auto *s = v.get<std::string>();
    return s ? *s : std::string();
}

std::ptrdiff_t indexOf(const std::vector<std::string> &list, const std::string &word)
{
    const auto it = std::find(list.begin(), list.end(), word);
    return it == list.end() ? -1 : it - list.begin();
}

std::string upperFirst(std::string s)
{
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 'a' + 'A');
    return s;
}

// What a color channel's address ends in: "<color>/r"
std::string channel(const std::string &color, int k)
{
    return color + '/' + "rgb"[k];
}

std::string unitOf(const std::string &label)
{
    const std::size_t open = label.rfind('(');
    const std::string tail = open == std::string::npos ? label : label.substr(open + 1);
    if (!label.empty() && label.back() == ')' && text::characters(tail) < 8)
        return ' ' + tail.substr(0, tail.size() - 1); // "Rotation (°)" -> " °"
    return {};
}

// The name of a color's channel's label: "Spatial › Tint R" -> "Tint"
std::string colorName(const std::string &label)
{
    static const std::string sep = " › "; // " › "
    const std::size_t at = label.rfind(sep);
    const std::string last = at == std::string::npos ? label : label.substr(at + sep.size());
    const std::size_t space = last.rfind(' ');
    return space == std::string::npos ? std::string() : text::trimmed(last.substr(0, space));
}

} // namespace

const Control *find(const std::vector<Control> &list, std::uint64_t id)
{
    for (const Control &c : list)
        if (c.id == id) return &c;
    return nullptr;
}

Control *find(std::vector<Control> &list, std::uint64_t id)
{
    for (Control &c : list)
        if (c.id == id) return &c;
    return nullptr;
}

void keyAll(std::vector<Control> &list, const KeyFn &key)
{
    std::vector<std::string> taken;
    for (const Control &c : list)
        if (!c.key.empty()) taken.push_back(c.key);
    int index = 0;
    for (Control &c : list) {
        ++index;
        if (!c.key.empty()) continue;
        c.key = key(c.name, taken, index);
        taken.push_back(c.key);
    }
}

// A control's group must be a Group of the list that is not itself nor inside it
void tidyGroups(std::vector<Control> &list)
{
    for (Control &c : list) {
        c.span = std::clamp(c.span, 1, 4);
        c.columns = std::clamp(c.columns, 1, 4);
        const Control *g = c.group ? find(list, c.group) : nullptr;
        bool ok = g && g->kind == Kind::Group && g->id != c.id;
        for (int depth = 0; ok && g && g->group && depth < 64; ++depth) { // up the chain: it must not come back to this one
            if (g->group == c.id) ok = false;
            g = find(list, g->group);
        }
        if (!ok) c.group = 0;
    }
}

// The points and the bars: their count, and each within the range
static void tidyArrays(Control &c)
{
    if (c.kind == Kind::Points) {
        c.count = std::clamp(c.count, 1, Control::kPointsMax);
        if (!(c.max > c.min)) c.max = c.min + 1;
        c.def = std::clamp(c.def, c.min, c.max);
        if (!c.balls.empty()) {
            const std::size_t had = c.balls.size();
            c.balls.resize(static_cast<std::size_t>(c.count), c.balls.back());
            for (std::size_t i = had; i < c.balls.size(); ++i) c.balls[i].px.clear(), c.balls[i].py.clear(), c.balls[i].name.clear();
        }
        const std::size_t had = c.points.size();
        c.points.resize(static_cast<std::size_t>(c.count), {c.def, c.def});
        for (std::size_t i = 0; i < c.points.size(); ++i) {
            const auto r = c.pointRange(i);
            if (i >= had) c.points[i] = {(r[0] + r[1]) / 2, (r[2] + r[3]) / 2};
            c.points[i] = {std::clamp(c.points[i][0], r[0], r[1]), std::clamp(c.points[i][1], r[2], r[3])};
        }
    }
    if (c.kind == Kind::Multi) {
        c.count = std::clamp(c.count, 2, Control::kMultiMax);
        if (!(c.max > c.min)) c.max = c.min + 1;
        c.def = std::clamp(c.def, c.min, c.max);
        c.multi.resize(static_cast<std::size_t>(c.count), c.def);
        for (double &v : c.multi) v = std::clamp(v, c.min, c.max);
    }
}

void sanitizeNew(Control &c)
{
    if (text::trimmed(c.name).empty()) c.name = Control::kindName(c.kind);
    if (c.kind == Kind::Slider || c.kind == Kind::Pad) { // as a change does: a range that has a width, a default inside it
        if (!(c.max > c.min)) c.max = c.min + 1;
        c.def = std::clamp(c.def, c.min, c.max);
    }
    c.value = c.kind == Kind::Slider ? std::clamp(c.value, std::min(c.min, c.max), std::max(c.min, c.max)) : c.clamped(c.value);
    if (c.kind == Kind::Pad) c.value2 = c.clamped(c.value2);
    if (c.kind == Kind::Choice && c.choices.empty()) c.choices = {"A", "B"};
    if (c.kind == Kind::Adsr) {
        c.min = 0;
        c.max = std::clamp(c.max > 1 ? c.max : 2.0, 0.1, 60.0); // the longest of its times
    }
    tidyArrays(c);
}

void sanitizeChange(Control &c, const Control &old)
{
    if (c.kind == Kind::Slider || c.kind == Kind::Pad) {
        if (!(c.max > c.min)) c.max = c.min + 1;
        c.def = std::clamp(c.def, c.min, c.max);
    }
    if (c.kind == Kind::Choice && c.choices.empty()) c.choices = old.choices;
    c.value = c.kind == old.kind ? c.clamped(c.value) : (c.kind == Kind::Slider || c.kind == Kind::Pad ? c.def : 0.0);
    c.value2 = c.kind == Kind::Pad ? (c.kind == old.kind ? c.clamped(c.value2) : c.def) : 0.0;
    tidyArrays(c);
    if (c.kind == Kind::Adsr) {
        c.min = 0;
        c.max = std::clamp(c.max, 0.1, 60.0);
        for (std::size_t i = 0; i < 4; ++i) c.adsr[i] = std::clamp(c.adsr[i], 0.0, i == 2 ? 1.0 : c.max);
    }
}

std::uint64_t add(std::vector<Control> &list, std::uint64_t &nextId, const Control &control, const KeyFn &key)
{
    if (static_cast<int>(list.size()) >= kMaxControls) return 0;
    Control c = control;
    c.id = nextId++;
    c.key.clear();
    sanitizeNew(c);
    const std::uint64_t id = c.id;
    list.push_back(std::move(c));
    keyAll(list, key);
    tidyGroups(list);
    return id;
}

Updated update(std::vector<Control> &list, std::uint64_t id, const Control &change, const KeyFn &key)
{
    Updated out;
    auto it = std::find_if(list.begin(), list.end(), [id](const Control &c) { return c.id == id; });
    if (it == list.end()) return out;
    out.found = true;
    Control c = change;
    c.id = id;
    c.key = it->key;
    c.name = text::trimmed(c.name);
    if (c.name.empty()) c.name = it->name;
    if (c.name != it->name) {
        std::vector<std::string> taken;
        for (const Control &other : list)
            if (other.id != id) taken.push_back(other.key);
        c.key = key(c.name, taken, static_cast<int>(it - list.begin()) + 1);
        out.keyChanged = c.key != it->key;
        out.oldKey = it->key;
        out.newKey = c.key;
    }
    sanitizeChange(c, *it);
    *it = c;
    tidyGroups(list);
    return out;
}

bool remove(std::vector<Control> &list, std::uint64_t id)
{
    auto it = std::find_if(list.begin(), list.end(), [id](const Control &c) { return c.id == id; });
    if (it == list.end()) return false;
    const std::uint64_t parent = it->group;
    list.erase(it);
    for (Control &c : list)
        if (c.group == id) c.group = parent;
    return true;
}

bool move(std::vector<Control> &list, std::uint64_t id, int to)
{
    auto it = std::find_if(list.begin(), list.end(), [id](const Control &c) { return c.id == id; });
    if (it == list.end()) return false;
    const int from = static_cast<int>(it - list.begin());
    to = std::clamp(to, 0, static_cast<int>(list.size()) - 1);
    if (from == to) return true;
    Control c = *it;
    list.erase(it);
    list.insert(list.begin() + to, std::move(c));
    return true;
}

bool setLayouts(std::vector<Control> &list, const std::unordered_map<std::uint64_t, std::array<int, 4>> &places)
{
    bool changed = false;
    for (Control &c : list) {
        const auto it = places.find(c.id);
        if (it == places.end()) continue;
        const auto &p = it->second;
        const int w = std::clamp(p[2], 1, Control::kGridColumns), h = std::clamp(p[3], 1, Control::kGridRowsMax);
        const int x = std::clamp(p[0], 0, Control::kGridColumns - w), y = std::clamp(p[1], 0, Control::kGridRowsMax);
        if (c.gx == x && c.gy == y && c.gw == w && c.gh == h) continue;
        c.gx = x;
        c.gy = y;
        c.gw = w;
        c.gh = h;
        changed = true;
    }
    return changed;
}

bool setValue(std::vector<Control> &list, std::uint64_t id, double value, const Feed &feed)
{
    Control *c = find(list, id);
    if (!c || c->kind == Kind::Color || c->kind == Kind::Group || !std::isfinite(value)) return false;
    const double next = c->clamped(value);
    if (c->value != next) {
        c->value = next;
        if (feed) feed(c->kind == Kind::Pad ? "x" : "", next);
    }
    return true;
}

bool setPoint(std::vector<Control> &list, std::uint64_t id, double x, double y, const Feed &feed)
{
    Control *c = find(list, id);
    if (!c || c->kind != Kind::Pad) return false;
    const double v[2] = {x, y};
    for (int axis = 0; axis < 2; ++axis) {
        if (!std::isfinite(v[axis])) continue;
        const double next = c->clamped(v[axis]);
        double &field = axis == 0 ? c->value : c->value2;
        if (field == next) continue;
        field = next;
        if (feed) feed(axis == 0 ? "x" : "y", next);
    }
    return true;
}

bool setPoints(std::vector<Control> &list, std::uint64_t id, const std::vector<double> &xy, const Feed &feed)
{
    Control *c = find(list, id);
    if (!c || c->kind != Kind::Points) return false;
    if (static_cast<int>(c->points.size()) != c->count) c->points.resize(static_cast<std::size_t>(c->count), {c->def, c->def});
    for (std::size_t i = 0; i < xy.size() && i < c->points.size() * 2; ++i) {
        if (!std::isfinite(xy[i])) continue;
        const auto r = c->pointRange(i / 2);
        const double next = i % 2 == 0 ? std::clamp(xy[i], r[0], r[1]) : std::clamp(xy[i], r[2], r[3]);
        double &field = c->points[i / 2][i % 2];
        if (field == next) continue;
        field = next;
        if (feed) feed("p" + std::to_string(i / 2 + 1) + (i % 2 == 0 ? "/x" : "/y"), next);
    }
    return true;
}

bool setMulti(std::vector<Control> &list, std::uint64_t id, const std::vector<double> &values, const Feed &feed)
{
    Control *c = find(list, id);
    if (!c || c->kind != Kind::Multi) return false;
    if (static_cast<int>(c->multi.size()) != c->count) c->multi.resize(static_cast<std::size_t>(c->count), c->def);
    for (std::size_t i = 0; i < values.size() && i < c->multi.size(); ++i) {
        if (!std::isfinite(values[i])) continue;
        const double next = std::clamp(values[i], std::min(c->min, c->max), std::max(c->min, c->max));
        if (c->multi[i] == next) continue;
        c->multi[i] = next;
        if (feed) feed(std::to_string(i + 1), next);
    }
    return true;
}

bool setAdsr(std::vector<Control> &list, std::uint64_t id, const std::array<double, 4> &adsr, const Feed &feed)
{
    Control *c = find(list, id);
    if (!c || c->kind != Kind::Adsr) return false;
    for (std::size_t i = 0; i < 4; ++i) {
        if (!std::isfinite(adsr[i])) continue;
        const double next = std::clamp(adsr[i], 0.0, i == 2 ? 1.0 : std::max(0.1, c->max));
        double &field = c->adsr[i];
        if (field == next) continue;
        field = next;
        if (feed) feed(Control::kAdsrKeys[i], next);
    }
    return true;
}

bool setColor(Control &c, double r, double g, double b, const Feed &feed)
{
    const double v[3] = {r, g, b};
    for (std::size_t i = 0; i < 3; ++i) {
        if (!std::isfinite(v[i])) continue;
        const double next = std::clamp(v[i], 0.0, 1.0);
        if (c.rgb[i] == next) continue;
        c.rgb[i] = next;
        if (feed) feed(std::string(1, "rgb"[i]), next);
    }
    return true;
}

namespace {

// A physics setting of a control by its key, with its range: null when there is none
double *physicsField(Control &c, const std::string &key, double *lo, double *hi, std::string *label)
{
    std::string name = key;
    Physics *p = &c.physics;
    std::string who;
    const std::size_t dot = key.find('.');
    if (dot != std::string::npos && dot > 0) {
        int number = 0;
        const auto parsed = std::from_chars(key.data(), key.data() + dot, number);
        const int ball = number - 1;
        if (parsed.ec != std::errc() || parsed.ptr != key.data() + dot || c.kind != Kind::Points || ball < 0 ||
            static_cast<std::size_t>(ball) >= c.balls.size())
            return nullptr;
        p = &c.balls[static_cast<std::size_t>(ball)].physics;
        name = key.substr(dot + 1);
        who = " ball " + std::to_string(ball + 1);
    }
    struct Field {
        const char *key, *label;
        double physics::Settings::*member;
        double lo, hi;
    };
    static const Field fields[] = {{"friction", "friction", &physics::Settings::friction, 0, physics::kFrictionMax},
                                   {"attraction", "attraction", &physics::Settings::attraction, 0, physics::kAttractionMax},
                                   {"tension", "tension", &physics::Settings::tension, 0, physics::kTensionMax},
                                   {"wall", "wall bounce", &physics::Settings::wall, 0, physics::kWallMax},
                                   {"rate", "speed", &physics::Settings::rate, physics::kRateMin, physics::kRateMax}};
    for (const Field &f : fields)
        if (name == f.key) {
            *lo = f.lo, *hi = f.hi;
            if (label) *label = std::string(f.label) + who;
            return &(p->*f.member);
        }
    return nullptr;
}

} // namespace

std::optional<Control> forPhysics(const Control &target, const std::string &key)
{
    Control t = target;
    double lo = 0, hi = 0;
    std::string label;
    const double *field = physicsField(t, key, &lo, &hi, &label);
    if (!field || !target.physical()) return std::nullopt;
    Control c;
    c.kind = Kind::Slider;
    c.group = target.group;
    c.name = upperFirst(label); // the physics parameter only; a wire to its control shows in edit mode
    c.min = lo, c.max = hi, c.step = hi > 50 ? 1 : 0.01, c.def = *field, c.value = *field;
    c.physTarget = target.id;
    c.physKey = key;
    c.boundLabel = "Physics: " + target.name;
    return c;
}

void fillPhysics(std::vector<Control> &list)
{
    for (Control &c : list) {
        if (!c.physTarget) continue;
        Control *target = find(list, c.physTarget);
        double lo = 0, hi = 0;
        const double *field = target ? physicsField(*target, c.physKey, &lo, &hi, nullptr) : nullptr;
        if (field) c.value = std::clamp(*field, c.min, c.max);
    }
}

bool setPhysics(std::vector<Control> &list, std::uint64_t id, double value)
{
    const Control *view = find(list, id);
    if (!view || !view->physTarget || !std::isfinite(value)) return false;
    Control *target = find(list, view->physTarget);
    double lo = 0, hi = 0;
    double *field = target ? physicsField(*target, view->physKey, &lo, &hi, nullptr) : nullptr;
    if (!field) return false;
    *field = std::clamp(value, lo, hi);
    return true;
}

std::optional<Control> forParameter(const ParameterSource &source, std::uint64_t scope, const std::string &path, std::uint64_t group)
{
    ParamInfo info;
    if (!source.info(scope, path, &info)) return std::nullopt;
    const bool writable = info.access & ParamInfo::Write;
    // What cannot be set can be seen: a number, a switch, a choice or words that are read only are a view (a meter, a lamp, a readout), and a
    // message with no value that is only read (a signal "N") is a lamp that flashes as each one comes
    if (!writable && info.colorComponent >= 0) return std::nullopt;
    std::string target = path; // what the control drives: the parameter, or a whole color
    Control c;
    c.group = group;
    c.name = info.name();
    const Value now = source.value(scope, path);
    if (info.colorComponent >= 0 && path.size() > 2 && path[path.size() - 2] == '/') { // a color's channel: the color
        target = path.substr(0, path.size() - 2);
        c.kind = Kind::Color;
        c.name = colorName(info.label);
        for (int k = 0; k < 3; ++k) {
            const auto v = numeric(source.value(scope, channel(target, k)));
            if (v) c.rgb[static_cast<std::size_t>(k)] = std::clamp(*v, 0.0, 1.0);
        }
    } else if (info.type == ParamInfo::Type::Bool) {
        c.kind = Kind::Toggle;
        c.value = onOff(now) ? 1 : 0;
    } else if (info.type == ParamInfo::Type::Choice) {
        c.kind = Kind::Choice;
        c.choices = info.choices;
        c.value = static_cast<double>(std::max<std::ptrdiff_t>(0, indexOf(c.choices, wordOf(now))));
    } else if (info.type == ParamInfo::Type::Trigger) {
        c.kind = Kind::Button;
        if (!writable) c.value = static_cast<double>(source.received(scope, path));
    } else if (info.type == ParamInfo::Type::Text) {
        c.kind = Kind::Text;
        c.text = text::left(wordOf(now), static_cast<std::size_t>(Control::kTextMax));
    } else {
        c.kind = Kind::Slider;
        c.min = info.min;
        c.max = info.max > info.min ? info.max : info.min + 1;
        c.step = info.type == ParamInfo::Type::Int ? std::max(1.0, info.step) : std::max(1e-6, info.step);
        c.def = std::clamp(info.defaultValue.isNil() ? c.min : info.defaultValue.number().value_or(0.0), c.min, c.max);
        c.value = std::clamp(numeric(now).value_or(c.def), c.min, c.max);
        c.unit = unitOf(info.label);
    }
    if (c.name.empty()) c.name = info.name();
    c.boundScope = scope;
    c.boundParam = target;
    c.signal = info.signal;
    c.readOnly = !writable;
    if (!writable) c.widget = c.kind == Kind::Slider ? "meter" : c.kind == Kind::Toggle || c.kind == Kind::Button ? "led" : "readout";
    return c;
}

namespace {

// A number of a pad's axis, 0..1 over its parameter's range
bool axis(const ParameterSource &source, std::uint64_t scope, const std::string &path, ParamInfo *info, double *lo, double *hi)
{
    if (!source.info(scope, path, info) || !info->isNumber()) return false;
    *lo = info->min;
    *hi = info->max > info->min ? info->max : info->min + 1;
    return true;
}

} // namespace

std::optional<Control> forParameters(const ParameterSource &source, std::uint64_t scope, const std::string &pathX, const std::string &pathY,
                                     std::uint64_t group)
{
    ParamInfo x, y;
    double xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    if (!axis(source, scope, pathX, &x, &xlo, &xhi) || !axis(source, scope, pathY, &y, &ylo, &yhi)) return std::nullopt;
    if (!(x.access & ParamInfo::Write) || !(y.access & ParamInfo::Write) || pathX == pathY) return std::nullopt;
    Control c;
    c.physics.tension = 0; // its balls are thrown
    c.kind = Kind::Points; // a pad of one ball, bound to the two parameters; balls can be added to it
    c.group = group;
    c.name = x.name() + " / " + y.name();
    c.count = 1;
    c.min = 0;
    c.max = 1;
    c.step = 0.001;
    c.def = 0.5;
    c.boundScope = scope;
    Ball ball;
    ball.px = pathX;
    ball.py = pathY;
    ball.minX = xlo, ball.maxX = xhi, ball.minY = ylo, ball.maxY = yhi;
    c.balls.push_back(ball);
    c.points = {{(xlo + xhi) / 2, (ylo + yhi) / 2}};
    fillBound(c, source);
    return c;
}

// A Points control that is bound: each ball's two addresses are set from its point, in the ball's own range
bool setBoundPoints(const Control &c, ParameterSource &source, const std::vector<double> &xy)
{
    bool any = false;
    for (std::size_t i = 0; i < c.balls.size() && i * 2 + 1 < xy.size(); ++i) {
        const Ball &b = c.balls[i];
        const auto r = c.pointRange(i);
        const double v[2] = {std::clamp(xy[i * 2], r[0], r[1]), std::clamp(xy[i * 2 + 1], r[2], r[3])};
        const std::string *paths[2] = {&b.px, &b.py};
        for (int k = 0; k < 2; ++k) {
            if (paths[k]->empty() || !std::isfinite(v[k])) continue;
            ParamInfo info;
            if (!source.info(c.boundScope, *paths[k], &info) || !(info.access & ParamInfo::Write)) continue;
            any |= source.setNumber(c.boundScope, *paths[k], v[k]);
            source.touched(c.boundScope, *paths[k]);
        }
    }
    return any;
}

bool setBoundPoint(const Control &c, ParameterSource &source, double x, double y)
{
    ParamInfo ix, iy;
    double xlo = 0, xhi = 0, ylo = 0, yhi = 0;
    if (c.kind != Kind::Pad || c.boundParam2.empty() || !axis(source, c.boundScope, c.boundParam, &ix, &xlo, &xhi) ||
        !axis(source, c.boundScope, c.boundParam2, &iy, &ylo, &yhi))
        return false;
    bool any = false;
    if (std::isfinite(x) && (ix.access & ParamInfo::Write)) {
        any |= source.setNumber(c.boundScope, c.boundParam, xlo + std::clamp(x, 0.0, 1.0) * (xhi - xlo));
        source.touched(c.boundScope, c.boundParam);
    }
    if (std::isfinite(y) && (iy.access & ParamInfo::Write)) {
        any |= source.setNumber(c.boundScope, c.boundParam2, ylo + std::clamp(y, 0.0, 1.0) * (yhi - ylo));
        source.touched(c.boundScope, c.boundParam2);
    }
    return any;
}

void fillFeedback(Control &c, const ParameterSource &source)
{
    if (c.feedback < 0 || static_cast<std::size_t>(c.feedback) >= c.targets.size()) return;
    const Target &t = c.targets[static_cast<std::size_t>(c.feedback)];
    ParamInfo info;
    const Value v = source.value(t.scope, t.path);
    if (v.isNil() || !source.info(t.scope, t.path, &info)) return;
    double out = 0;
    if (const auto *b = v.get<bool>()) out = *b ? 1.0 : 0.0;
    else if (const auto n = numeric(v)) out = *n;
    else return; // a choice or a text: no number to show
    const double range = t.outMax - t.outMin;
    const double shaped = std::clamp(std::abs(range) > 1e-12 ? (out - t.outMin) / range : 0.0, 0.0, 1.0);
    const double n = std::pow(shaped, 1.0 / (t.curve > 0 ? t.curve : 1.0)); // the way back of what setTargets does
    const double span = c.max - c.min;
    const double shown = c.min + n * span;
    if (c.kind == Kind::Pad && t.axis == 1) c.value2 = std::clamp(shown, std::min(c.min, c.max), std::max(c.min, c.max));
    else if (c.kind == Kind::Toggle || c.kind == Kind::Button) c.value = n >= 0.5 ? 1.0 : 0.0;
    else c.value = std::clamp(shown, std::min(c.min, c.max), std::max(c.min, c.max));
}

void fillBound(Control &c, const ParameterSource &source)
{
    if (c.kind == Kind::Points && c.boundScope) { // the points are where the parameters are
        for (std::size_t i = 0; i < c.balls.size() && i < c.points.size(); ++i) {
            const Ball &b = c.balls[i];
            const auto r = c.pointRange(i);
            const auto vx = b.px.empty() ? std::nullopt : numeric(source.value(c.boundScope, b.px));
            const auto vy = b.py.empty() ? std::nullopt : numeric(source.value(c.boundScope, b.py));
            if (vx) c.points[i][0] = std::clamp(*vx, r[0], r[1]);
            if (vy) c.points[i][1] = std::clamp(*vy, r[2], r[3]);
        }
        return;
    }
    if (c.kind == Kind::Pad && !c.boundParam2.empty()) {
        ParamInfo ix, iy;
        double xlo = 0, xhi = 0, ylo = 0, yhi = 0;
        if (!axis(source, c.boundScope, c.boundParam, &ix, &xlo, &xhi) || !axis(source, c.boundScope, c.boundParam2, &iy, &ylo, &yhi))
            return;
        c.min = 0;
        c.max = 1;
        const auto vx = numeric(source.value(c.boundScope, c.boundParam)), vy = numeric(source.value(c.boundScope, c.boundParam2));
        if (vx) c.value = std::clamp((*vx - xlo) / (xhi - xlo), 0.0, 1.0);
        if (vy) c.value2 = std::clamp((*vy - ylo) / (yhi - ylo), 0.0, 1.0);
        return;
    }
    if (c.kind == Kind::Color) {
        for (int k = 0; k < 3; ++k) {
            const auto v = numeric(source.value(c.boundScope, channel(c.boundParam, k)));
            if (v) c.rgb[static_cast<std::size_t>(k)] = std::clamp(*v, 0.0, 1.0);
        }
        return;
    }
    ParamInfo info;
    if (!source.info(c.boundScope, c.boundParam, &info)) return;
    const Value now = source.value(c.boundScope, c.boundParam);
    switch (c.kind) {
    case Kind::Slider:
        if (!info.isNumber()) return;
        if (!c.ownRange) { // the parameter's range, unless the operator gave the tile its own
            c.min = info.min;
            c.max = info.max > info.min ? info.max : info.min + 1;
            c.step = info.type == ParamInfo::Type::Int ? std::max(1.0, info.step) : std::max(1e-6, info.step);
        } else if (!(c.max > c.min)) {
            c.max = c.min + 1;
        }
        c.value = std::clamp(numeric(now).value_or(0.0), std::min(c.min, c.max), std::max(c.min, c.max));
        break;
    case Kind::Toggle: c.value = onOff(now) ? 1.0 : 0.0; break;
    case Kind::Choice:
        if (!info.choices.empty()) c.choices = info.choices;
        c.value = static_cast<double>(std::max<std::ptrdiff_t>(0, indexOf(c.choices, wordOf(now))));
        break;
    case Kind::Text:
        if (now.is<std::string>()) c.text = text::left(wordOf(now), static_cast<std::size_t>(Control::kTextMax));
        break;
    case Kind::Button:
        // a signal: how many came, the lamp flashes when it changes
        if (!(info.access & ParamInfo::Write)) c.value = static_cast<double>(source.received(c.boundScope, c.boundParam));
        break;
    default: break;
    }
}

bool setBoundText(const Control &c, ParameterSource &source, const std::string &words)
{
    ParamInfo info;
    if (c.kind != Kind::Text || !source.info(c.boundScope, c.boundParam, &info) || !(info.access & ParamInfo::Write) ||
        info.type != ParamInfo::Type::Text)
        return false;
    const bool ok = source.setValue(c.boundScope, c.boundParam, Value(text::left(words, static_cast<std::size_t>(Control::kTextMax))));
    if (ok) source.touched(c.boundScope, c.boundParam);
    return ok;
}

bool setBound(const Control &c, ParameterSource &source, double value)
{
    ParamInfo info;
    if (!source.info(c.boundScope, c.boundParam, &info) || !(info.access & ParamInfo::Write)) return false;
    bool ok = false;
    switch (c.kind) {
    case Kind::Slider: {
        double v = value;
        if (c.ownRange && !info.unbounded && info.max > info.min)
            v = std::clamp(v, info.min, info.max); // the tile's own range is within what the parameter takes
        ok = info.isNumber() && source.setNumber(c.boundScope, c.boundParam, v);
        break;
    }
    case Kind::Toggle: ok = source.setValue(c.boundScope, c.boundParam, Value(value >= 0.5)); break;
    case Kind::Choice: {
        const std::vector<std::string> &keys = info.choices;
        if (keys.empty()) break; // nothing to pick from, and no range to clamp to
        const int k = std::clamp(static_cast<int>(std::lround(value)), 0, static_cast<int>(keys.size()) - 1);
        ok = source.setValue(c.boundScope, c.boundParam, Value(keys[static_cast<std::size_t>(k)]));
        break;
    }
    case Kind::Button: ok = value >= 0.5 && source.setValue(c.boundScope, c.boundParam, Value(true)); break; // a trigger: sent when pressed
    default: break;
    }
    if (ok) source.touched(c.boundScope, c.boundParam);
    return ok;
}

bool setTargets(const Control &c, ParameterSource &source, double value, int axisOf, bool onRelease)
{
    if (!std::isfinite(value)) return false;
    const double span = c.max - c.min;
    const double n = std::clamp(span > 0 ? (value - c.min) / span : value, 0.0, 1.0);
    if (c.kind == Kind::Button && n < 0.5 && !onRelease) return false;
    bool any = false;
    for (const Target &t : c.targets) {
        if (t.axis != axisOf) continue;
        ParamInfo info;
        if (!source.info(t.scope, t.path, &info) || !(info.access & ParamInfo::Write)) continue;
        const double shaped = std::pow(n, t.curve > 0 ? t.curve : 1.0);
        const double out = t.outMin + shaped * (t.outMax - t.outMin);
        bool ok = false;
        switch (info.type) {
        case ParamInfo::Type::Float:
        case ParamInfo::Type::Int: ok = source.setNumber(t.scope, t.path, out); break;
        case ParamInfo::Type::Bool: ok = source.setValue(t.scope, t.path, Value(out >= 0.5)); break;
        case ParamInfo::Type::Choice: {
            if (info.choices.empty()) break; // nothing to pick from, and no range to clamp to
            const int k = std::clamp(static_cast<int>(std::lround(out)), 0, static_cast<int>(info.choices.size()) - 1);
            ok = source.setValue(t.scope, t.path, Value(info.choices[static_cast<std::size_t>(k)]));
            break;
        }
        case ParamInfo::Type::Trigger:
            ok = info.action && out >= 0.5 && n >= 0.5 && source.setValue(t.scope, t.path, Value(true));
            break; // sent when pressed
        default: break;
        }
        if (ok) source.touched(t.scope, t.path);
        any |= ok;
    }
    return any;
}

bool setBoundColor(const Control &c, ParameterSource &source, double r, double g, double b)
{
    const double v[3] = {r, g, b};
    bool any = false;
    for (int k = 0; k < 3; ++k) {
        const std::string path = channel(c.boundParam, k);
        if (!std::isfinite(v[k]) || !source.setNumber(c.boundScope, path, std::clamp(v[k], 0.0, 1.0))) continue;
        any = true;
        source.touched(c.boundScope, path);
    }
    return any;
}

} // namespace pxs::core::controls
