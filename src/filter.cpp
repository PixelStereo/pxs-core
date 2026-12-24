#include <pxs/core/filter/filter.h>

#include <algorithm>
#include <cmath>

namespace pxs::core::filter {

namespace {

struct KindInfo {
    const char *key, *name, *group, *about;
};
// In the order of Kind
const KindInfo kKinds[kKindCount] = {
    {"average", "Average", "Smoothing", "The mean of what was set over a window of time: a steadier value."},
    {"weighted_average", "Weighted Average", "Smoothing", "Follows what is set with a soft lag: the smoothing is the time to get there."},
    {"pulse_detection", "Pulse Detection", "Trigger", "A sudden rise gives a pulse that fades."},
    {"attack_release", "Attack Release", "Smoothing", "Rises in the attack time and falls in the release time."},
    {"damper", "Damper", "Smoothing", "A spring: follows with a little life; damping 1 does not overshoot."},
    {"curve", "Curve", "Shape", "Reshapes the value with a curve (the presets are the usual ones)."},
    {"math", "Math", "Shape", "An operation on the value: add, multiply, power, round, invert…"},
    {"clamp", "Clamp", "Shape", "Keeps the value between two limits."},
    {"steps", "Steps", "Shape", "Rounds the value to a number of steps."},
    {"threshold", "Threshold", "Shape", "On above the threshold, off below, with a margin so that it does not flicker."},
    {"delay", "Delay", "Timing", "What is set arrives later."},
    {"speed", "Speed", "Timing", "The speed of the value (how fast it moves) instead of the value."},
    {"remap", "Remap", "Shape", "Takes a part of the range (In) and spreads it over another (Out)."},
    {"toggle", "Toggle", "Trigger", "Each time the value goes over the threshold, it flips between on and off."},
    {"envelope", "Envelope", "Trigger", "A trigger gives an ADSR: attack, decay, sustain, release."},
    {"hold", "Hold", "Timing", "A fall is held for a time before it follows."},
    {"debounce", "Debounce", "Timing", "Follows once the value has stopped changing for a time: a flicker is ignored."},
    {"return", "Auto Return", "Timing", "Leaves its rest value for a time, then goes back to it."},
    {"physics", "Physics", "Smoothing",
     "A mass on a spring, in 0 to 1: pulled to the value while it comes; when the source goes quiet it goes on by itself and bounces on 0 and 1."},
};

struct OpInfo {
    const char *key, *name;
};
const OpInfo kOps[kMathOpCount] = {
    {"add", "x + a"},
    {"subtract", "x − a"},
    {"multiply", "x × a"},
    {"divide", "x ÷ a"},
    {"modulo", "x modulo a"},
    {"power", "x to the power a"},
    {"min", "smaller of x and a"},
    {"max", "larger of x and a"},
    {"abs", "absolute x"},
    {"floor", "x down to a step of a"},
    {"ceil", "x up to a step of a"},
    {"round", "x rounded to a step of a"},
    {"one_minus", "1 − x (invert)"},
};

const KindInfo &info(Kind k) { return kKinds[std::clamp(int(k), 0, kKindCount - 1)]; }
const OpInfo &info(MathOp op) { return kOps[std::clamp(int(op), 0, kMathOpCount - 1)]; }

constexpr double kPi = 3.14159265358979323846;

} // namespace

const char *key(Kind k) { return info(k).key; }
const char *name(Kind k) { return info(k).name; }
const char *group(Kind k) { return info(k).group; }
const char *about(Kind k) { return info(k).about; }

std::optional<Kind> kindFromKey(std::string_view key)
{
    for (int i = 0; i < kKindCount; ++i)
        if (key == kKinds[i].key) return Kind(i);
    return std::nullopt;
}

const char *key(MathOp op) { return info(op).key; }
const char *name(MathOp op) { return info(op).name; }

std::optional<MathOp> mathOpFromKey(std::string_view key)
{
    for (int i = 0; i < kMathOpCount; ++i)
        if (key == kOps[i].key) return MathOp(i);
    return std::nullopt;
}

bool usesValue(MathOp op) { return op != MathOp::Abs && op != MathOp::OneMinus; }

double apply(MathOp op, double x, double a)
{
    switch (op) {
    case MathOp::Add: return x + a;
    case MathOp::Subtract: return x - a;
    case MathOp::Multiply: return x * a;
    case MathOp::Divide: return std::abs(a) < 1e-12 ? x : x / a; // ÷ 0: left as it is
    case MathOp::Modulo: return std::abs(a) < 1e-12 ? x : x - a * std::floor(x / a); // always ≥ 0 for a > 0
    case MathOp::Power: {
        const double p = std::pow(std::abs(x), a);
        return std::isfinite(p) ? std::copysign(p, x) : x;
    }
    case MathOp::Min: return std::min(x, a);
    case MathOp::Max: return std::max(x, a);
    case MathOp::Abs: return std::abs(x);
    case MathOp::Floor: return a > 1e-12 ? std::floor(x / a) * a : std::floor(x);
    case MathOp::Ceil: return a > 1e-12 ? std::ceil(x / a) * a : std::ceil(x);
    case MathOp::Round: return a > 1e-12 ? std::round(x / a) * a : std::round(x);
    case MathOp::OneMinus: return 1.0 - x;
    }
    return x;
}

Setting setting(Kind k, int which)
{
    const char *s = " s";
    auto two = [which](Setting a, Setting b = Setting{}) { return which == 0 ? a : which == 1 ? b : Setting{}; };
    switch (k) {
    case Kind::Average: return two({"Window", s, 0.01, 5, 0.2});
    case Kind::WeightedAverage: return two({"Smoothing", s, 0.01, 5, 0.2});
    case Kind::PulseDetection: return two({"Threshold", "", 0.01, 1, 0.2}, {"Decay", s, 0.01, 5, 0.3});
    case Kind::AttackRelease: return two({"Attack", s, 0.001, 5, 0.05}, {"Release", s, 0.001, 5, 0.5});
    case Kind::Damper: return two({"Response", s, 0.02, 5, 0.4}, {"Damping", "", 0.05, 2, 0.4});
    case Kind::Curve: return Setting{};
    case Kind::Math: return two({"Value", "", -100, 100, 1});
    case Kind::Clamp: return two({"Min", "", 0, 1, 0}, {"Max", "", 0, 1, 1});
    case Kind::Steps: return two({"Steps", "", 2, 64, 4});
    case Kind::Threshold: return two({"Threshold", "", 0, 1, 0.5}, {"Margin", "", 0, 0.5, 0.05});
    case Kind::Delay: return two({"Delay", s, 0, 10, 0.5});
    case Kind::Speed: return two({"Full scale", " /s", 0.01, 100, 1}, {"Smoothing", s, 0.001, 5, 0.1});
    case Kind::Toggle: return two({"Threshold", "", 0, 1, 0.5});
    case Kind::Hold: return two({"Hold", s, 0, 10, 0.5});
    case Kind::Debounce: return two({"Settle", s, 0, 10, 0.1});
    case Kind::AutoReturn: return two({"After", s, 0.01, 60, 1}, {"Back to", "", -1000, 1000, 0});
    case Kind::Physics: {
        const Setting settings[4] = {{"Friction", " /s", 0, physics::kFrictionMax, 5}, {"Attraction", "", 0, physics::kAttractionMax, 120},
                                     {"Tension", "", 0, physics::kTensionMax, 0}, {"Bounce", "", 0, physics::kWallMax, 0.6}};
        return which >= 0 && which < 4 ? settings[which] : Setting{};
    }
    case Kind::Envelope: {
        // The defaults are an impact: a hit at once, gone in a third of a second. Sustain above 0 holds while the trigger is held
        const Setting e[] = {{"Attack", s, 0.001, 5, 0.005}, {"Decay", s, 0.001, 10, 0.3}, {"Sustain", "", 0, 1, 0}, {"Release", s, 0.001, 10, 0.3}};
        return which >= 0 && which < 4 ? e[which] : Setting{};
    }
    case Kind::Remap: {
        const Setting r[] = {{"In Min", "", 0, 1, 0}, {"In Max", "", 0, 1, 1}, {"Out Min", "", 0, 1, 0}, {"Out Max", "", 0, 1, 1}};
        return which >= 0 && which < 4 ? r[which] : Setting{};
    }
    }
    return Setting{};
}

std::vector<timeline::Key> straightCurve()
{
    timeline::Key a, b;
    a.t = 0;
    a.v = 0;
    b.t = 1;
    b.v = 1;
    return {a, b};
}

Stage Stage::made(Kind kind)
{
    Stage s;
    s.kind = kind;
    for (int w = 0; w < kSettingCount; ++w) s.value(w) = setting(kind, w).def;
    if (kind == Kind::Curve) s.curve = straightCurve();
    return s;
}

Stage Stage::remap(double inMin, double inMax, double outMin, double outMax)
{
    Stage s = made(Kind::Remap);
    s.a = inMin;
    s.b = inMax;
    s.c = outMin;
    s.d = outMax;
    return s;
}

// ---- the chain

void Chain::input(double raw)
{
    if (!std::isfinite(raw)) return;
    m_level = raw;
    m_fresh = true;
}

std::optional<double> Chain::step(const std::vector<Stage> &stages, double dt)
{
    m_views.resize(stages.size());
    for (std::size_t i = 0; i < stages.size(); ++i) m_views[i] = StageView::of(stages[i]);
    return step(m_views.data(), m_views.size(), dt);
}

// ---- one frame of one stage

namespace {

using detail::StageState;

// The frame as every stage sees it
struct Tick {
    double dt;    // seconds since the last frame, already made sane
    double time;  // the chain's clock, this frame included
    bool fresh;   // a value came in since the last frame
    double toward(double from, double to, double tau) const { return from + (to - from) * (1.0 - std::exp(-dt / tau)); }
};

// A stage's first frame: it starts where its input is (not from 0)
void begin(StageState &st, const StageView &f, double x)
{
    st.y = f.kind == Kind::PulseDetection || f.kind == Kind::Speed || f.kind == Kind::Envelope ? 0.0 : x;
    st.slow = st.prev = x;
    st.v = 0;
    if (f.kind == Kind::Physics) {
        st.body = physics::Body{};
        st.body.pos = st.body.target = {std::clamp(x, 0.0, 1.0)};
        st.body.vel = {0.0};
    }
    // a Toggle: off, its first press turns it on; an Envelope: a trigger held at the start fires it
    st.high = f.kind != Kind::Toggle && f.kind != Kind::Envelope && f.kind != Kind::AutoReturn && x >= f.a;
    st.started = true;
}

double average(StageState &st, double a, double x, const Tick &t)
{
    st.window.push_back({t.time, x});
    while (!st.window.empty() && st.window.front().first < t.time - a) st.window.pop_front();
    double sum = 0;
    for (const auto &[when, v] : st.window) sum += v;
    return st.window.empty() ? x : sum / double(st.window.size());
}

// A rise above the slow average by more than the threshold: a pulse, decaying in `b`
double pulseDetection(StageState &st, double a, double b, double x, const Tick &t)
{
    if (t.fresh && x - st.slow > a) st.y = 1.0;
    else st.y = std::max(0.0, st.y - t.dt / b);
    st.slow = t.toward(st.slow, x, 0.25);
    return st.y;
}

// A spring of period `a`, damped by `b` (1: no overshoot), in steps small enough for it: a stiff or a heavily damped one diverges in
// steps that suit a slow one
double damper(StageState &st, double a, double b, double x, const Tick &t)
{
    const double w = 2.0 * kPi / std::max(a, 0.005);
    b = std::min(b, 10.0);
    const int n = std::max(1, int(std::ceil(t.dt * std::max(500.0, 2.0 * w * (1.0 + b)))));
    const double h = t.dt / n;
    for (int k = 0; k < n; ++k) {
        st.v += (w * w * (x - st.y) - 2.0 * b * w * st.v) * h;
        st.y += st.v * h;
    }
    return st.y;
}

double curve(const StageView &f, double x, double y)
{
    if (f.curve && !f.curve->empty()) {
        const double c = timeline::curveAt(*f.curve, std::clamp(x, 0.0, 1.0));
        if (std::isfinite(c)) return c;
    }
    return y;
}

// On above the threshold plus half the margin, off below it minus half: no flicker around it
double threshold(StageState &st, const StageView &f, double x)
{
    const double half = std::max(0.0, f.b) / 2;
    if (x >= f.a + half) st.high = true;
    else if (x < f.a - half) st.high = false;
    return st.high ? 1.0 : 0.0;
}

// The value of `a` seconds ago (the first one until then)
double delay(StageState &st, const StageView &f, double x, const Tick &t)
{
    st.window.push_back({t.time, x});
    const double then = t.time - std::max(0.0, f.a);
    while (st.window.size() > 1 && st.window[1].first <= then) st.window.pop_front();
    return st.window.front().second;
}

// In Min..In Max to Out Min..Out Max, held within Out at its ends (either way round)
double remap(const StageView &f, double x)
{
    const double span = f.b - f.a;
    const double n = std::abs(span) < 1e-12 ? (x >= f.b ? 1.0 : 0.0) : std::clamp((x - f.a) / span, 0.0, 1.0);
    return f.c + n * (f.d - f.c);
}

// A rise from 0 is a trigger, at the level it comes in (its velocity); falling back to 0 releases. Attack is a ramp from where the
// envelope is (a retrigger does not jump: a softer one decays from there), decay and release fall exponentially (the shape of a hit) and
// end exactly on their target. A sustain of 0 makes a pulse that ends by itself, held or not.
double envelope(StageState &st, const StageView &f, double x, const Tick &t)
{
    const double attack = std::max(1e-3, f.a), decay = std::max(1e-3, f.b), release = std::max(1e-3, f.d);
    const double sustain = std::clamp(f.c, 0.0, 1.0);
    const bool gate = x > 1e-3;
    if (gate && !st.high) {
        st.peak = std::clamp(x, 0.0, 1.0);
        st.phase = st.y > st.peak ? 2 : 1;
    } else if (!gate && st.high && st.phase != 0) {
        st.phase = 4;
    }
    st.high = gate;
    auto fall = [&](double to, double time) {
        st.y += (to - st.y) * (1.0 - std::exp(-t.dt * 4.6 / time)); // within 1% in `time`
        if (std::abs(st.y - to) < 1e-3 * st.peak) st.y = to;
    };
    const double held = sustain * st.peak;
    switch (st.phase) {
    case 1:
        st.y += t.dt / attack * st.peak;
        if (st.y >= st.peak) {
            st.y = st.peak;
            st.phase = 2;
        }
        break;
    case 2:
        fall(held, decay);
        if (st.y == held) st.phase = held > 0 ? 3 : 0;
        break;
    case 3: st.y = held; break;
    case 4:
        fall(0.0, release);
        if (st.y == 0.0) st.phase = 0;
        break;
    default: break;
    }
    return st.y;
}

// The highest value of the last `a` seconds: a rise goes through, a fall follows that much later (a fade stays a fade)
double hold(StageState &st, const StageView &f, double x, const Tick &t)
{
    auto &window = st.window; // falling values, each at the last time it was there
    while (!window.empty() && window.back().second <= x) window.pop_back();
    window.push_back({t.time, x});
    while (window.size() > 1 && t.time - window.front().first >= f.a - 1e-9) window.pop_front();
    return window.front().second;
}

// The value it had when it last changed, once it stayed `a` seconds: until then, the one it settled on before
double debounce(StageState &st, const StageView &f, double x, const Tick &t)
{
    if (std::abs(x - st.prev) > 1e-9) {
        st.prev = x;
        st.v = 0;
    } else {
        st.v += t.dt;
    }
    if (st.v >= f.a) st.y = x;
    return st.y;
}

// Away from its rest (`b`), it follows for `a` seconds, then goes back to rest and stays there until the value is at rest again
double autoReturn(StageState &st, const StageView &f, double x, const Tick &t)
{
    if (std::abs(x - f.b) <= 1e-9) {
        st.high = false; // at rest: ready
        st.v = 0;
        return x;
    }
    if (!st.high) st.v += t.dt;
    if (st.v >= f.a) st.high = true;
    return st.high ? f.b : x;
}

// Each time it goes up past its threshold: the other state (0, 1, 0…)
double toggle(StageState &st, const StageView &f, double x)
{
    const bool above = x > f.a;
    if (above && !st.high) st.v = st.v > 0.5 ? 0.0 : 1.0;
    st.high = above;
    return st.v;
}

// Held to the value while values come (the spring of Attraction), then let go: pulled back to where it last was by Tension (0: thrown,
// free), slowed by Friction, bouncing on 0 and 1 with what Bounce keeps of its speed
double physicsStage(StageState &st, const StageView &f, double x, const Tick &t)
{
    st.quiet = t.fresh ? 0.0 : st.quiet + t.dt;
    st.body.held = st.quiet < kPhysicsQuiet;
    if (st.body.held) st.body.target.assign(1, std::clamp(x, 0.0, 1.0));
    physics::Settings p;
    p.mode = physics::Settings::MassSpring;
    p.friction = f.a;
    p.attraction = f.b;
    p.tension = f.c;
    p.wall = f.d;
    physics::step(st.body, p.clamped(), t.dt);
    return st.body.pos.empty() ? x : st.body.pos[0];
}

// How fast it moves (either way), `a` per second being 1, smoothed over `b`
double speed(StageState &st, double a, double b, double x, const Tick &t)
{
    const double rate = t.dt > 0 ? std::abs(x - st.prev) / t.dt : 0.0;
    st.prev = x;
    st.y = t.toward(st.y, std::clamp(rate / a, 0.0, 1.0), b);
    return st.y;
}

// The stage's output for its input x (y: what the stage leaves as it was, should it give no number)
double run(StageState &st, const StageView &f, double x, const Tick &t)
{
    const double a = std::max(1e-3, f.a), b = std::max(1e-3, f.b);
    double y = x;
    switch (f.kind) {
    case Kind::Average: y = average(st, a, x, t); break;
    case Kind::WeightedAverage: y = st.y = t.toward(st.y, x, a / 3.0); break; // ~95% of the way in `a`
    case Kind::PulseDetection: y = pulseDetection(st, a, b, x, t); break;
    case Kind::AttackRelease: y = st.y = t.toward(st.y, x, (x > st.y ? a : b) / 3.0); break;
    case Kind::Damper: y = damper(st, a, b, x, t); break;
    case Kind::Curve: y = curve(f, x, y); break;
    case Kind::Math: {
        const double r = apply(f.op, x, f.a);
        if (std::isfinite(r)) y = r;
        break;
    }
    case Kind::Clamp: y = std::clamp(x, std::min(f.a, f.b), std::max(f.a, f.b)); break;
    case Kind::Steps: {
        const int n = std::clamp(int(std::lround(f.a)), 2, 1024); // levels, 0 and 1 included
        y = std::round(std::clamp(x, 0.0, 1.0) * (n - 1)) / (n - 1);
        break;
    }
    case Kind::Threshold: y = threshold(st, f, x); break;
    case Kind::Delay: y = delay(st, f, x, t); break;
    case Kind::Remap: y = remap(f, x); break;
    case Kind::Envelope: y = envelope(st, f, x, t); break;
    case Kind::Hold: y = hold(st, f, x, t); break;
    case Kind::Debounce: y = debounce(st, f, x, t); break;
    case Kind::AutoReturn: y = autoReturn(st, f, x, t); break;
    case Kind::Toggle: y = toggle(st, f, x); break;
    case Kind::Physics: y = physicsStage(st, f, x, t); break;
    case Kind::Speed: y = speed(st, a, b, x, t); break;
    }
    return std::isfinite(y) ? y : x;
}

} // namespace

std::optional<double> Chain::step(const StageView *stages, std::size_t count, double dt)
{
    if (!m_level) return std::nullopt;
    dt = std::isfinite(dt) ? std::clamp(dt, 0.0, 0.25) : 0.0; // a long stall is not a long smoothing
    m_time += dt;
    const Tick tick{dt, m_time, m_fresh};
    double y = *m_level;
    m_curveIn.reset();
    m_states.resize(count);
    m_stageOut.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        const StageView &f = stages[i];
        State &st = m_states[i];
        if (st.kind != f.kind) st = State{f.kind}; // another kind of filter: from scratch
        if (f.enabled) {
            if (!st.started) begin(st, f, y);
            if (f.kind == Kind::Curve && !m_curveIn) m_curveIn = y; // the first curve's (shown on its lane)
            y = run(st, f, y, tick);
        } else if (f.kind != Kind::Toggle) {
            st = State{f.kind}; // on again, it starts from the value of then, not from what it held (a Toggle keeps its side)
        }
        m_stageOut[i] = y; // a stage that is off lets it through
    }
    m_fresh = false;
    m_out = y;
    return y;
}

} // namespace pxs::core::filter
