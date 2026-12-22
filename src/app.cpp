#include <pxs/core/app/app.h>

#include "json_bounded.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <sstream>
#include <utility>

namespace pxs::core::app {

using Json = nlohmann::json;

namespace {

constexpr int kProjectVersion = 2;

// A document of ours, or one from outside: within the size and the nesting every document is held to
std::optional<Json> parse(std::string_view text)
{
    if (text.size() > interaction::kMaxDocumentBytes) return {};
    Json value = jsonbound::parseBounded(text);
    return value.is_discarded() ? std::nullopt : std::optional<Json>(std::move(value));
}

Json objectFrom(const std::string &text) { return parse(text).value_or(Json::object()); }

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
    : m_options(options), m_tree(), m_sink(m_tree, &m_playback), m_host(m_tree, &m_playback), m_interactions(m_host),
      m_service(m_loop, m_tree, std::move(name)), m_out(m_loop)
{
    // The frame: the clock the animations and the fades move on. It runs only while something moves (an animation plays, a fade runs), so
    // that an application at rest sleeps until a packet or a timer of its own: nothing wakes it sixty times a second for nothing.
    m_animations.onActivity([this] { wakeFrame(); });
    m_interactions.onActivity([this] { wakeFrameFromAnyThread(); });
    m_host.onSend = [this](const std::string &destination, const osc::Message &message) { sendOsc(destination, message); };
    m_service.addReceiver([this](const osc::Message &message, int) {
        if (!m_interactions.learning() && !m_interactions.oscAddressClaimed(message.address)) return;
        for (const auto &event : interaction::eventsOf(message)) m_interactions.feed(event);
    });
}

// The frames are the loop's: another thread (a MIDI port's) asks once, whatever it feeds until they run
void App::wakeFrameFromAnyThread()
{
    if (m_loop.onThread()) return wakeFrame();
    if (m_waking.exchange(true)) return;
    const bool asked = m_loop.post([this] {
        m_waking = false;
        wakeFrame();
    });
    if (!asked) m_waking = false; // the queue is full: the next value asks again
}

void App::wakeFrame()
{
    if (m_frame) return;
    m_clock.start();
    m_frame = m_loop.atRate(m_options.frameRate, [this] {
        // The time that really went by, so that a late frame is caught up
        step(m_clock.tick());
        if (!m_playback.active() && !m_animations.playing() && !m_interactions.needsFrames()) {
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

// ---- interactions

std::uint64_t App::map(interaction::Interaction source, const std::string &path)
{
    if (!m_tree.find(path)) return 0;
    m_interactions.configureTarget(source, 0, path);
    return m_interactions.addInteraction(source);
}

void App::midi(const std::string &port, const std::uint8_t *message, std::size_t size)
{
    midi::Message read;
    if (!midi::parse(message, size, read)) return;
    for (const auto &event : interaction::eventsOf(read, port)) m_interactions.feed(event);
}

void App::sendOsc(const std::string &destination, const osc::Message &message)
{
    const auto fail = [&](const std::string &why) {
        if (m_service.log) m_service.log("OSC to " + destination + ": " + why);
    };
    const auto colon = destination.rfind(':');
    const std::string host = destination.substr(0, colon);
    unsigned port = 0;
    if (colon != std::string::npos) std::from_chars(destination.data() + colon + 1, destination.data() + destination.size(), port);
    net::Address to;
    if (!port || port > 65535 || !net::Address::parse(host == "localhost" ? "127.0.0.1" : host, std::uint16_t(port), to))
        return fail("not an IPv4 address and a port");
    std::string error;
    if (!m_out.isOpen() && !m_out.open({}, &error)) return fail(error);
    if (!m_out.send(osc::encode(message), to, &error)) fail(error);
}

// ---- presets

namespace {

std::size_t indexOfName(const tree::PresetLibrary &library, const std::string &name)
{
    const auto &all = library.presets();
    const auto it = std::find_if(all.begin(), all.end(), [&](const tree::Preset &p) { return p.name == name; });
    return std::size_t(it - all.begin());
}

} // namespace

bool App::store(const std::string &name, const std::vector<std::string> &only)
{
    tree::Preset p = tree::capture(m_tree, only, {}, &m_animations);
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
    p.fade = std::max(fade, 0.0);
    recallNow(std::move(p), fade > 0);
    return true;
}

void App::recall(tree::Preset preset)
{
    const bool fades = preset.duration() > 0;
    recallNow(std::move(preset), fades);
}

void App::recallNow(tree::Preset preset, bool fades)
{
    m_edits.later([this, p = std::move(preset), fades] {
        const Deferred::Pass pass(m_edits);
        if (fades) {
            m_playback.start(m_tree, p, &m_animations);
            if (m_playback.active()) wakeFrame();
        } else {
            m_playback.replace(m_tree, p, &m_animations);
        }
    });
}

void App::finishFades()
{
    m_edits.later([this] {
        const Deferred::Pass pass(m_edits);
        m_playback.finish(m_tree);
    });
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
    const auto captured = tree::capture(m_tree, {}, {}, &m_animations);
    // Include parameters supplied by an adapter as well as native App handles.
    Json ranges = Json::object();
    for (const auto &entry : captured.values) {
        const auto *node = m_tree.find(entry.first);
        if (!node || node->range.size() != 1) continue;
        const auto &r = node->range.front();
        if (!r.min || !r.max) continue;
        const auto low = r.min->number(), high = r.max->number();
        if (low && high) ranges[entry.first] = Json::array({*low, *high});
    }
    return jsonbound::dump(Json{{"version", kProjectVersion},
                                {"ranges", std::move(ranges)},
                                {"state", objectFrom(captured.toJson())},
                                {"presets", objectFrom(m_library.toJson())},
                                {"interactions", objectFrom(m_interactions.toJson())}});
}

bool App::load(std::string_view json)
{
    const auto parsed = parse(json);
    if (!parsed || !parsed->is_object() || !parsed->contains("version") || parsed->at("version") != kProjectVersion) return false;
    tree::PresetLibrary library;
    const auto given = parsed->find("presets");
    if (given != parsed->end() && given->is_object() && !library.fromJson(jsonbound::dump(*given))) return false;
    const auto state = parsed->find("state");
    if (state == parsed->end() || !state->is_object()) return false;
    std::string interactions;
    if (const auto kept = parsed->find("interactions"); kept != parsed->end()) {
        interactions = jsonbound::dump(*kept);
        if (!interaction::Runner(m_host).load(interactions)) return false; // read on the side: nothing is changed yet
    }
    // Everything was read: now it is made
    m_edits.later([this, library = std::move(library), preset = tree::Preset::fromJson(jsonbound::dump(*state)), interactions]() mutable {
        const Deferred::Pass pass(m_edits);
        m_playback.clear();
        for (const auto &address : m_animations.addresses()) m_animations.remove(address);
        if (m_frame) {
            m_loop.cancel(m_frame);
            m_frame = 0;
        }
        m_library = std::move(library);
        tree::recall(m_tree, preset, &m_animations);
        if (!interactions.empty()) m_interactions.load(interactions);
        if (m_interactions.needsFrames()) wakeFrame();
    });
    return true;
}

std::unique_ptr<App> App::fromProject(const std::string &file, std::string name, Options options)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) return {};
    std::ostringstream data;
    data << in.rdbuf();
    const auto json = parse(data.str());
    if (!json || !json->is_object() || !json->contains("state")) return {};
    const auto &state = json->at("state");
    if (!state.is_object() || !state.contains("values") || !state.at("values").is_object()) return {};
    const auto ranges = json->find("ranges");
    if (ranges != json->end() && !ranges->is_object()) return {};
    auto result = std::make_unique<App>(std::move(name), options);
    for (const auto &[path, args] : state.at("values").items()) {
        if (path.size() < 2 || path.front() != '/' || path.back() == '/' || path.find("//") != std::string::npos ||
            !args.is_array() || args.size() != 1) return {};
        const auto &v = args.front();
        if (v.is_boolean()) result->toggle(path, v.get<bool>());
        else if (v.is_string()) result->text(path, v.get<std::string>());
        else if (v.is_number()) {
            // Legacy v2 files have no limits. Do not clamp their values to an arbitrary 0..1 range.
            double low = -std::numeric_limits<float>::max(), high = std::numeric_limits<float>::max();
            if (ranges != json->end() && ranges->contains(path)) {
                const auto &range = ranges->at(path);
                if (!range.is_array() || range.size() != 2 || !range[0].is_number() || !range[1].is_number()) return {};
                low = range[0].get<double>();
                high = range[1].get<double>();
            }
            result->number(path, v.get<double>(), low, high);
        } else return {};
        if (!result->tree().find(path)) return {};
    }
    if (!result->load(data.str())) return {};
    return result;
}

bool App::save(const std::string &file) const
{
    const std::string text = toJson();
    const auto write = [&text](const std::filesystem::path &to) {
        std::ofstream out(to, std::ios::binary | std::ios::trunc);
        out.write(text.data(), std::streamsize(text.size()));
        out.close(); // what the buffer still held may not fit on the disk
        return bool(out);
    };
    std::error_code error;
    const std::filesystem::path named(file);
    std::filesystem::path target = std::filesystem::canonical(named, error); // a link stays a link: what it points to is replaced
    if (error) target = named;
    const auto status = std::filesystem::status(target, error);
    if (std::filesystem::exists(status) && !std::filesystem::is_regular_file(status)) return write(target);
    // Beside it, then in its place: a full disk or a crash leaves the project as it was
    std::filesystem::path part = target;
    part += ".part";
    if (!std::ofstream(part, std::ios::binary)) return write(target); // a folder that takes no new file (a sandbox grants one file)
    bool saved = write(part);
    if (saved && std::filesystem::exists(status)) {
        std::filesystem::permissions(part, status.permissions(), error); // as good as the disk allows
    }
    if (saved) {
        std::filesystem::rename(part, target, error);
        saved = !error;
    }
    if (!saved) std::filesystem::remove(part, error);
    return saved;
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
    if (!(seconds > 0) || m_edits.running()) return;
    const Deferred::Pass pass(m_edits);
    m_playback.advance(m_tree, seconds);
    m_animations.step(seconds, m_sink);
    m_interactions.step(seconds); // last: one that follows a parameter sees where this frame put it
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
