#include <pxs/core/tree/preset.h>
#include <pxs/core/timeline/timeline.h>

#include "tree_value_json.h"
#include "json_bounded.h"

#include <algorithm>
#include <cmath>

namespace pxs::core::tree {

namespace {

using Json = nlohmann::json;

// Used by the presets: the VALUE of a node as a JSON array ("" when it has none)
std::string nodeValueJson(const Node &n)
{
    if (n.type.empty() || !(n.access & 1) || !n.get) return {};
    const ValueList v = n.get();
    if (v.empty()) return {};
    return json_detail::valuesJsonOf(n.type, v).dump(-1, ' ', false, Json::error_handler_t::replace);
}

// An OSCQuery value as the arguments of an OSC message: nested arrays flattened, as the type tags have them. Every number is a
// double (JSON has one number type).
void flatten(const Json &v, ValueList &out)
{
    if (v.is_array()) {
        for (const Json &e : v) flatten(e, out);
    } else if (v.is_boolean()) {
        out.emplace_back(v.get<bool>());
    } else if (v.is_string()) {
        out.emplace_back(v.get<std::string>());
    } else if (v.is_number()) {
        out.emplace_back(v.get<double>());
    } else {
        out.emplace_back(); // null, an object
    }
}

ValueList arguments(const std::string &arrayJson, std::vector<double> *numbers = nullptr)
{
    ValueList out;
    if (arrayJson.empty()) return out;
    const Json a = jsonbound::parseBounded(arrayJson);
    if (!a.is_array()) return out; // anything but an array is no arguments
    for (const Json &v : a) flatten(v, out);
    if (numbers && std::all_of(a.begin(), a.end(), [](const Json &v) { return v.is_number(); }))
        for (const Json &v : a) numbers->push_back(v.get<double>());
    return out;
}

void collect(const Node &n, std::vector<std::string> &out)
{
    if (isPresetParameter(n)) out.push_back(n.path());
    for (const auto &c : n.children()) collect(*c.second, out);
}

} // namespace

AnimationStore::~AnimationStore() = default;

std::string Preset::toJson() const
{
    Json list = Json::array();
    for (const Action &a : actions) {
        Json o = Json::object();
        o["address"] = a.address;
        if (!a.args.empty()) {
            const Json args = jsonbound::parseBounded(a.args);
            if (args.is_array() && !args.empty()) o["args"] = args;
        }
        list.push_back(o);
    }
    Json v = Json::object();
    for (const auto &entry : values) {
        const Json value = jsonbound::parseBounded(entry.second);
        v[entry.first] = value.is_discarded() ? Json::array() : value;
    }
    Json o = Json::object();
    o["values"] = v;
    if (!id.empty()) o["id"] = id;
    if (!scope.empty()) o["scope"] = scope;
    if (fade > 0) o["fade"] = fade;
    if (!times.empty()) o["times"] = times;
    if (!delays.empty()) o["delays"] = delays;
    if (!curves.empty()) o["curves"] = curves;
    if (!name.empty()) o["name"] = name;
    if (!list.empty()) o["actions"] = list;
    if (!animations.empty()) {
        Json animated = Json::object();
        for (const auto &entry : animations) {
            const Json value = jsonbound::parseBounded(entry.second);
            if (value.is_object()) animated[entry.first] = value;
        }
        if (!animated.empty()) o["animations"] = animated;
    }
    if (!rewind.empty()) o["rewind"] = Json(rewind);
    return o.dump(-1, ' ', false, Json::error_handler_t::replace);
}

Preset Preset::fromJson(const std::string &text)
{
    Preset p;
    const Json o = jsonbound::parseBounded(text);
    if (!o.is_object()) return p;
    if (o.contains("id") && o["id"].is_string()) p.id = o["id"].get<std::string>();
    const auto seconds = [](const Json &v) { return v.is_number() ? std::clamp(v.get<double>(), 0.0, 3600.0) : 0.0; };
    if (o.contains("fade")) p.fade = seconds(o["fade"]);
    for (auto entry : {std::pair{"times", &p.times}, std::pair{"delays", &p.delays}}) {
        const auto fields = o.find(entry.first);
        if (fields != o.end() && fields->is_object())
            for (auto field = fields->begin(); field != fields->end(); ++field)
                if (field.value().is_number()) (*entry.second)[field.key()] = seconds(field.value());
    }
    if (const auto it = o.find("curves"); it != o.end() && it->is_object())
        for (auto field = it->begin(); field != it->end(); ++field)
            if (field.value().is_number())
                p.curves[field.key()] = int(std::clamp(field.value().get<double>(), 0.0, double(timeline::kEaseCount - 1)));
    if (const auto it = o.find("name"); it != o.end() && it->is_string()) p.name = it->get<std::string>();
    if (const auto it = o.find("scope"); it != o.end() && it->is_string()) p.scope = it->get<std::string>();
    if (const auto it = o.find("values"); it != o.end() && it->is_object())
        for (auto e = it->begin(); e != it->end(); ++e) p.values[e.key()] = e.value().dump(-1, ' ', false, Json::error_handler_t::replace);
    if (const auto it = o.find("animations"); it != o.end() && it->is_object())
        for (auto e = it->begin(); e != it->end(); ++e)
            if (e.value().is_object()) p.animations[e.key()] = e.value().dump(-1, ' ', false, Json::error_handler_t::replace);
    if (const auto it = o.find("rewind"); it != o.end() && it->is_array())
        for (const Json &address : *it)
            if (address.is_string() && !address.get<std::string>().empty()) p.rewind.insert(address.get<std::string>());
    if (const auto it = o.find("actions"); it != o.end() && it->is_array()) {
        for (const Json &a : *it) {
            if (!a.is_object()) continue;
            const auto address = a.find("address");
            if (address == a.end() || !address->is_string() || address->get<std::string>().empty()) continue;
            Action action;
            action.address = address->get<std::string>();
            if (const auto args = a.find("args"); args != a.end() && args->is_array()) action.args = args->dump();
            p.actions.push_back(std::move(action));
        }
    }
    return p;
}

bool isPresetParameter(const Node &node)
{
    return node.capturable && node.kind() == Kind::Parameter && node.access == 3 && node.get && node.set
        && (!node.parameter() || node.parameter()->isPresetValue());
}

bool isInPresetScope(const std::string &address, const std::string &scope)
{
    return scope.empty() || scope == "/" || address == scope || address.rfind(scope + "/", 0) == 0;
}

std::vector<std::string> presetParameters(const Tree &tree, const std::string &scope)
{
    std::vector<std::string> paths;
    if (const auto *root = scope.empty() ? &tree.root() : tree.find(scope)) collect(*root, paths);
    return paths;
}

void Preset::removeParameter(const std::string &path)
{
    values.erase(path);
    animations.erase(path);
    rewind.erase(path);
    times.erase(path);
    delays.erase(path);
    curves.erase(path);
}

Preset capture(const Tree &tree, const std::vector<std::string> &only, const std::vector<Preset::Action> &actions,
               const AnimationStore *animations)
{
    Preset p;
    std::vector<std::string> paths = only;
    if (paths.empty()) collect(tree.root(), paths);
    for (const std::string &path : paths) {
        const Node *n = tree.find(path);
        if (!n || !isPresetParameter(*n)) continue;
        const std::string value = nodeValueJson(*n);
        if (!value.empty() && value != "[]") p.values[n->path()] = value;
        if (animations)
            if (const auto animation = animations->animationJson(n->path())) p.animations[n->path()] = *animation;
    }
    p.actions = actions;
    return p;
}

RecallResult recall(Tree &tree, const Preset &preset, AnimationStore *animations)
{
    RecallResult r;
    for (const auto &entry : preset.values) {
        const Node *n = tree.find(entry.first);
        if (!n || !isPresetParameter(*n)) {
            ++r.missing;
            continue;
        }
        if (n->locked) {
            ++r.locked;
            continue;
        }
        if (tree.write(n->path(), arguments(entry.second)) != WriteResult::Rejected) ++r.applied;
        else ++r.missing; // refused: a value that does not fit
    }
    if (animations) {
        for (const auto &entry : preset.animations) {
            const Node *n = tree.find(entry.first);
            if (!n || !isPresetParameter(*n)) {
                ++r.missing;
                continue;
            }
            if (n->locked) {
                ++r.locked;
                continue;
            }
            if (animations->setAnimationJson(entry.first, entry.second, preset.rewind.count(entry.first) > 0)) ++r.animations;
            else ++r.missing;
        }
        for (const std::string &address : preset.rewind) {
            const Node *n = tree.find(address);
            if (n && !n->locked && !preset.animations.count(address)) animations->rewindAnimation(address);
        }
    }
    for (const Preset::Action &a : preset.actions) {
        const Node *n = tree.find(a.address);
        if (!n || n->kind() != Kind::Action) {
            ++r.missing;
            continue;
        }
        if (n->locked) {
            ++r.locked;
            continue;
        }
        if (tree.write(n->path(), arguments(a.args)) != WriteResult::Rejected) ++r.actions;
        else ++r.missing;
    }
    return r;
}

namespace {
template <class T>
T timing(const std::map<std::string, T> &fields, std::string path, T fallback)
{
    for (;;) {
        if (auto it = fields.find(path); it != fields.end()) return it->second;
        if (path.empty()) {
            const auto root = fields.find("/");
            return root == fields.end() ? fallback : root->second;
        }
        path.resize(path.rfind('/') == std::string::npos ? 0 : path.rfind('/'));
    }
}
}

Preset Preset::resolved(const Preset &overrides, double fadeOverride, int curveOverride) const
{
    Preset result = *this;
    if (fadeOverride >= 0) result.fade = fadeOverride;
    for (auto &[path, value] : result.values) {
        if (auto it = overrides.values.find(path); it != overrides.values.end()) value = it->second;
        result.times[path] = timing(overrides.times, path, timing(times, path, result.fade));
        result.delays[path] = timing(overrides.delays, path, delayAt(path));
        result.curves[path] = timing(overrides.curves, path, curveOverride >= 0 ? curveOverride : curveAt(path));
    }
    return result;
}

double Preset::timeAt(const std::string &path, double fadeOverride) const { return timing(times, path, fadeOverride >= 0 ? fadeOverride : fade); }
double Preset::delayAt(const std::string &path) const { return timing(delays, path, 0.0); }
int Preset::curveAt(const std::string &path) const { return timing(curves, path, 0); }

std::optional<double> Preset::scalar(const std::string &path) const
{
    const auto it = values.find(path);
    if (it == values.end()) return {};
    const auto args = jsonbound::parseBounded(it->second);
    if (!args.is_array() || args.size() != 1 || !args[0].is_number()) return {};
    return args[0].get<double>();
}

double Preset::duration() const
{
    double result = 0;
    for (const auto &[path, value] : values)
        result = std::max(result, timeAt(path) + delayAt(path));
    return result;
}

std::optional<double> PresetRamp::sample(double elapsed, std::optional<double> current)
{
    if (complete(elapsed)) return target;
    if (elapsed < delay) return {};
    if (!started) {
        started = true;
        if (current && std::isfinite(*current)) origin = current;
    }
    if (!origin) return {};
    return std::lerp(*origin, target, timeline::ease((elapsed - delay) / duration, curve));
}

RecallResult PresetPlayback::replace(Tree &tree, const Preset &preset, AnimationStore *animations)
{
    const auto takes = [&tree](const std::string &path) {
        const Node *node = tree.find(path);
        return node && !node->locked && isPresetParameter(*node);
    };
    for (const auto &entry : preset.values)
        if (takes(entry.first)) m_jobs.erase(entry.first);
    if (animations)
        for (const auto &entry : preset.animations)
            if (takes(entry.first)) m_jobs.erase(entry.first);
    return recall(tree, preset, animations);
}

void PresetPlayback::start(Tree &tree, const Preset &preset, AnimationStore *animations)
{
    Preset immediate = preset;
    immediate.values.clear();
    for (const auto &[path, value] : preset.values) {
        const Node *node = tree.find(path);
        if (!node || node->locked || !isPresetParameter(*node)) continue; // not replaced: what runs on it goes on
        m_jobs.erase(path);
        const double delay = preset.delayAt(path), time = preset.timeAt(path);
        if (delay + time <= 0) immediate.values[path] = value;
        else {
            Job job{};
            job.delay = delay;
            job.time = time;
            job.curve = preset.curveAt(path);
            job.target = arguments(value, &job.to);
            job.current.resize(job.to.size());
            if (delay == 0) {
                arguments(nodeValueJson(*node), &job.from);
                job.started = true;
            }
            m_jobs.emplace(path, std::move(job));
        }
    }
    recall(tree, immediate, animations);
}

void PresetPlayback::advance(Tree &tree, double seconds)
{
    // A write can call back into this (an observer that recalls a preset, stops or starts a fade): the jobs are looked up again for each
    // address, and a job is not touched after its write
    std::vector<std::string> paths;
    paths.reserve(m_jobs.size());
    for (const auto &entry : m_jobs) paths.push_back(entry.first);
    for (const std::string &path : paths) {
        auto it = m_jobs.find(path);
        if (it == m_jobs.end()) continue; // cancelled by the write of an earlier address
        auto &job = it->second;
        job.elapsed += seconds;
        const Node *node = tree.find(path);
        if (!node || node->locked || !isPresetParameter(*node)) {
            m_jobs.erase(it);
            continue;
        }
        if (job.elapsed >= job.delay + job.time) {
            const ValueList target = std::move(job.target);
            m_jobs.erase(it);
            tree.write(path, target);
            continue;
        }
        if (job.elapsed >= job.delay) {
            // Sample delayed cues once when the delay expires, not when scheduled.
            if (!job.started) {
                arguments(nodeValueJson(*node), &job.from);
                job.started = true;
            }
            if (!job.to.empty() && job.from.size() == job.to.size()) {
                const double fraction = timeline::ease((job.elapsed - job.delay) / job.time, job.curve);
                for (size_t i = 0; i < job.to.size(); ++i)
                    job.current[i] = Value(job.from[i] + (job.to[i] - job.from[i]) * fraction);
                const ValueList current = job.current;
                tree.write(path, current);
            }
        }
    }
}

void PresetPlayback::finish(Tree &tree)
{
    advance(tree, 7200);
}

} // namespace pxs::core::tree
