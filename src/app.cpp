#include <pxs/core/app/app.h>

#include "interaction_json.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <utility>

namespace pxs::core::app {

namespace ij = interaction::json;
using ij::Json;

namespace {

constexpr int kProjectVersion = 2;

std::string nameOf(const std::string &path)
{
    const auto slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

Value valueOf(double v) { return Value(v); }
Value valueOf(bool v) { return Value(v); }
Value valueOf(const std::string &v) { return Value(v); }

bool read(const Value &v, double *out)
{
    const auto n = v.number();
    if (n) *out = *n;
    return n.has_value();
}
bool read(const Value &v, bool *out)
{
    *out = v.truthy();
    return true;
}
bool read(const Value &v, std::string *out)
{
    *out = v.text();
    return true;
}

} // namespace

// ---- Handle

template<class T>
bool Handle<T>::set(const T &v)
{
    return m_app.write(m_path, valueOf(v));
}

template<class T>
void Handle<T>::store(const T &v)
{
    if (v == m_value) return;
    m_value = v;
    // A callback may declare, write or run anything: it is told from a copy of the list and of the value
    const auto callbacks = m_changed;
    const T now = m_value;
    for (const auto &f : callbacks) f(now);
}

template class Handle<double>;
template class Handle<bool>;
template class Handle<std::string>;

// ---- App

App::App(std::string name, Options options)
    : m_options(options), m_tree(), m_sink(m_tree, &m_playback), m_service(m_loop, m_tree, std::move(name))
{
    // The frame: the clock the animations and the fades move on. It runs only while something moves (an animation plays, a fade runs), so
    // that an application at rest sleeps until a packet or a timer of its own: nothing wakes it sixty times a second for nothing.
    m_animations.onActivity([this] { wakeFrame(); });
}

void App::wakeFrame()
{
    if (m_frame) return;
    m_last = net::Loop::nowMs();
    const int every = std::max(1, int(std::lround(1000.0 / std::clamp(m_options.frameRate, 1.0, 1000.0))));
    m_frame = m_loop.every(every, [this] {
        // The time that really went by, so that a late frame is caught up
        const std::int64_t now = net::Loop::nowMs();
        const double dt = double(now - m_last) / 1000.0;
        m_last = now;
        step(dt);
        if (!m_playback.active() && !m_animations.playing()) {
            m_loop.cancel(m_frame);
            m_frame = 0;
        }
    });
}

App::~App() = default;

bool App::write(const std::string &path, const Value &v) { return m_tree.write(path, {v}) != tree::WriteResult::Rejected; }

Number &App::number(const std::string &path, double value, double min, double max)
{
    value = std::clamp(value, std::min(min, max), std::max(min, max));
    m_numbers.push_back(Number(*this, path, value));
    Number &handle = m_numbers.back();
    auto p = std::make_unique<tree::Parameter>(nameOf(path), nameOf(path), tree::Parameter::Type::Float);
    p->range(min, max).byDefault(Value(value)).animatable().bind([&handle] { return Value(handle.m_value); },
                                                                  [&handle](const Value &v) {
                                                                      double n = 0;
                                                                      if (read(v, &n)) handle.store(n);
                                                                  });
    m_tree.add(path, std::move(p));
    return handle;
}

Switch &App::toggle(const std::string &path, bool value)
{
    m_switches.push_back(Switch(*this, path, value));
    Switch &handle = m_switches.back();
    auto p = std::make_unique<tree::Parameter>(nameOf(path), nameOf(path), tree::Parameter::Type::Bool);
    p->byDefault(Value(value)).bind([&handle] { return Value(handle.m_value); },
                                    [&handle](const Value &v) {
                                        bool b = false;
                                        if (read(v, &b)) handle.store(b);
                                    });
    m_tree.add(path, std::move(p));
    return handle;
}

Text &App::text(const std::string &path, const std::string &value)
{
    m_texts.push_back(Text(*this, path, value));
    Text &handle = m_texts.back();
    auto p = std::make_unique<tree::Parameter>(nameOf(path), nameOf(path), tree::Parameter::Type::Text);
    p->byDefault(Value(value)).bind([&handle] { return Value(handle.m_value); },
                                    [&handle](const Value &v) {
                                        std::string s;
                                        if (read(v, &s)) handle.store(s);
                                    });
    m_tree.add(path, std::move(p));
    return handle;
}

void App::action(const std::string &path, std::function<void()> run)
{
    m_tree.addAction(path, "N", [run = std::move(run)](const ValueList &) {
        if (run) run();
        return true;
    });
}

// ---- animate

namespace {

animation::Animation playing(double seconds, timeline::Loop loop)
{
    animation::Animation a;
    a.duration = std::max(seconds, timeline::Transport::kMinDuration);
    a.loop = loop;
    a.state = timeline::State::Playing;
    return a;
}

} // namespace

bool App::oscillate(const std::string &path, double seconds, double low, double high, timeline::Wave wave)
{
    if (!m_tree.find(path) || !(seconds > 0) || !std::isfinite(low) || !std::isfinite(high)) return false;
    animation::Animation a = playing(seconds, timeline::Loop::Loop);
    animation::Track t;
    t.oscillating = true;
    t.oscillator.wave = wave;
    t.oscillator.period = seconds;
    t.oscillator.center = (low + high) / 2;
    t.oscillator.amplitude = (high - low) / 2;
    a.tracks.push_back(std::move(t));
    return animate(path, std::move(a));
}

bool App::ramp(const std::string &path, double from, double to, double seconds, bool loop)
{
    if (!m_tree.find(path) || !(seconds > 0) || !std::isfinite(from) || !std::isfinite(to)) return false;
    animation::Animation a = playing(seconds, loop ? timeline::Loop::Loop : timeline::Loop::Once);
    animation::Track t;
    timeline::Key start, end;
    start.t = 0;
    start.v = from;
    end.t = a.duration;
    end.v = to;
    t.keys = {start, end};
    a.tracks.push_back(std::move(t));
    return animate(path, std::move(a));
}

bool App::animate(const std::string &path, animation::Animation animation)
{
    const tree::Node *node = m_tree.find(path);
    if (!node) return false;
    return m_animations.set(path, std::move(animation));
}

bool App::stopAnimation(const std::string &path) { return m_animations.remove(path); }

// ---- presets

namespace {

std::size_t indexOfName(const tree::PresetLibrary &library, const std::string &name)
{
    const auto &all = library.presets();
    const auto it = std::find_if(all.begin(), all.end(), [&](const tree::Preset &p) { return p.name == name; });
    return std::size_t(it - all.begin());
}

} // namespace

bool App::store(const std::string &name)
{
    tree::Preset p = tree::capture(m_tree, {}, {}, &m_animations);
    p.name = name;
    const auto at = indexOfName(m_library, name);
    if (at >= m_library.size()) {
        m_library.add(std::move(p));
        return true;
    }
    if (m_library.isLocked(at)) return false;
    auto *kept = m_library.at(at);
    p.id = kept->id;
    p.fade = kept->fade;
    *kept = std::move(p);
    return true;
}

bool App::recall(const std::string &name, double fade)
{
    const auto at = indexOfName(m_library, name);
    if (at >= m_library.size()) return false;
    tree::Preset p = m_library.presets()[at];
    if (fade > 0) {
        p.fade = fade;
        m_playback.start(m_tree, p, &m_animations);
        wakeFrame();
    } else {
        tree::recall(m_tree, p, &m_animations);
    }
    return true;
}

bool App::forget(const std::string &name)
{
    const auto at = indexOfName(m_library, name);
    return at < m_library.size() && m_library.remove(at);
}

std::vector<std::string> App::presets() const
{
    std::vector<std::string> names;
    for (const auto &preset : m_library.presets()) names.push_back(preset.name);
    return names;
}

// ---- the project

std::string App::toJson() const
{
    const auto presets = ij::parse(m_library.toJson());
    const auto state = ij::parse(tree::capture(m_tree, {}, {}, &m_animations).toJson());
    return ij::dump(Json{{"version", kProjectVersion}, {"state", state ? *state : Json::object()}, {"presets", presets ? *presets : Json::object()}});
}

bool App::load(std::string_view json)
{
    const auto parsed = ij::parse(json);
    if (!parsed || !parsed->is_object() || parsed->value("version", 0) != kProjectVersion) return false;
    tree::PresetLibrary library;
    const auto given = parsed->find("presets");
    if (given != parsed->end() && given->is_object() && !library.fromJson(ij::dump(*given))) return false;
    const auto state = parsed->find("state");
    if (state == parsed->end() || !state->is_object()) return false;
    // Everything was read: now it is made
    m_library = std::move(library);
    tree::recall(m_tree, tree::Preset::fromJson(ij::dump(*state)), &m_animations);
    return true;
}

bool App::save(const std::string &file) const
{
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string text = toJson();
    out.write(text.data(), std::streamsize(text.size()));
    return bool(out);
}

bool App::open(const std::string &file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return false;
    std::ostringstream text;
    text << in.rdbuf();
    return load(text.str());
}

// ---- run

void App::step(double seconds)
{
    if (!(seconds > 0)) return;
    m_playback.advance(m_tree, seconds);
    m_animations.step(seconds, m_sink);
}

bool App::start()
{
    net::ServiceOptions options;
    options.oscPort = m_options.oscPort;
    options.httpPort = m_options.httpPort;
    options.announce = m_options.announce && !m_options.localOnly;
    options.localOnly = m_options.localOnly;
    return m_service.start(options);
}

void App::pump(int maxWaitMs) { m_loop.runOnce(maxWaitMs); }

void App::shutdown() { m_service.stop(); }

int App::run()
{
    if (!start()) return 1;
    m_loop.run();
    shutdown();
    return 0;
}

void App::stop() { m_loop.stop(); }

bool App::post(std::function<void()> task) { return m_loop.post(std::move(task)); }

} // namespace pxs::core::app
