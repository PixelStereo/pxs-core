// Interactions (pxs/core/interaction/interaction.h): the model, the chain of one interaction and the pick-up of its target.
#include <pxs/core/interaction/interaction.h>

#include <algorithm>
#include <cmath>

namespace pxs::core::interaction {

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------
const char *key(Source s)
{
    switch (s) {
    case Source::Keyboard: return "keyboard";
    case Source::Midi: return "midi";
    case Source::Osc: return "osc";
    case Source::Internal: return "internal";
    case Source::Audio: return "audio";
    case Source::Device: return "device";
    }
    return "keyboard";
}

const char *key(MidiKind k)
{
    switch (k) {
    case MidiKind::ControlChange: return "cc";
    case MidiKind::Note: return "note";
    case MidiKind::PitchBend: return "pitch_bend";
    case MidiKind::ProgramChange: return "program";
    }
    return "cc";
}

const char *key(ConditionOp o)
{
    switch (o) {
    case ConditionOp::Equal: return "eq";
    case ConditionOp::NotEqual: return "ne";
    case ConditionOp::Greater: return "gt";
    case ConditionOp::GreaterOrEqual: return "ge";
    case ConditionOp::Less: return "lt";
    case ConditionOp::LessOrEqual: return "le";
    case ConditionOp::InRange: return "in";
    case ConditionOp::OutOfRange: return "out";
    }
    return "ge";
}

// ---------------------------------------------------------------------------
// Model
// ---------------------------------------------------------------------------
bool Condition::test(double x) const
{
    const bool same = std::abs(x - a) <= 1e-6 * std::max(1.0, std::abs(a));
    const double lo = std::min(a, b), hi = std::max(a, b);
    switch (op) {
    case ConditionOp::Equal: return same;
    case ConditionOp::NotEqual: return !same;
    case ConditionOp::Greater: return x > a && !same;
    case ConditionOp::GreaterOrEqual: return x >= a || same;
    case ConditionOp::Less: return x < a && !same;
    case ConditionOp::LessOrEqual: return x <= a || same;
    case ConditionOp::InRange: return x >= lo && x <= hi;
    case ConditionOp::OutOfRange: return x < lo || x > hi;
    }
    return false;
}

bool Consequence::operator==(const Consequence &o) const
{
    return holder == o.holder && path == o.path && value == o.value && time == o.time && curve == o.curve &&
           oscDestination == o.oscDestination && oscAddress == o.oscAddress && oscArguments == o.oscArguments;
}

Stage Stage::made(filter::Kind kind)
{
    Stage s;
    static_cast<filter::Stage &>(s) = filter::Stage::made(kind);
    return s;
}

Stage Stage::remap(double inMin, double inMax, double outMin, double outMax)
{
    Stage s;
    static_cast<filter::Stage &>(s) = filter::Stage::remap(inMin, inMax, outMin, outMax);
    return s;
}

bool Stage::operator==(const Stage &o) const
{
    if (kind != o.kind || name != o.name || enabled != o.enabled || a != o.a || b != o.b || c != o.c || d != o.d || op != o.op ||
        adsrControl != o.adsrControl || curve.size() != o.curve.size())
        return false;
    for (std::size_t k = 0; k < curve.size(); ++k) {
        const timeline::Key &x = curve[k], &y = o.curve[k];
        if (x.t != y.t || x.v != y.v || x.curve != y.curve || x.inDt != y.inDt || x.inDv != y.inDv || x.outDt != y.outDt ||
            x.outDv != y.outDv)
            return false;
    }
    return true;
}

namespace {
void addHolders(const Interaction &it, std::set<std::uint64_t> &out)
{
    for (const std::uint64_t id : {it.holder, it.sourceHolder})
        if (id) out.insert(id);
    for (const std::vector<Consequence> *list : {&it.onTrue, &it.onFalse})
        for (const Consequence &c : *list)
            if (c.holder) out.insert(c.holder);
    for (const Interaction &input : it.xyInputs) addHolders(input, out);
}
} // namespace

std::set<std::uint64_t> referencedHolders(const std::vector<Interaction> &interactions)
{
    std::set<std::uint64_t> out;
    for (const Interaction &it : interactions) addHolders(it, out);
    return out;
}

bool Interaction::drives(const std::string &p) const
{
    if (p == path) return true;
    if (!xyInputs.empty()) return p == path + "/x" || (xyInputs.front().enabled && p == path + "/y");
    return p == path + "/r" || p == path + "/g" || p == path + "/b" || (colorMapAlpha && p == path + "/a");
}

bool Interaction::conditionsMet(double x) const
{
    if (conditions.empty()) return true;
    if (conditionsAll) return std::all_of(conditions.begin(), conditions.end(), [x](const Condition &c) { return c.test(x); });
    return std::any_of(conditions.begin(), conditions.end(), [x](const Condition &c) { return c.test(x); });
}

bool movesOverTime(const std::vector<Stage> &filters)
{
    return std::any_of(filters.begin(), filters.end(), [](const Stage &f) {
        if (!f.enabled) return false;
        switch (f.kind) {
        case filter::Kind::Toggle:
        case filter::Kind::Curve:
        case filter::Kind::Remap:
        case filter::Kind::Math:
        case filter::Kind::Clamp:
        case filter::Kind::Steps:
        case filter::Kind::Threshold: return false;
        default: return true;
        }
    });
}

bool Interaction::movesOverTime() const
{
    return interaction::movesOverTime(filters) ||
           std::any_of(filters.begin(), filters.end(), [](const Stage &f) { return f.enabled && f.kind == filter::Kind::Toggle; });
}

bool Interaction::matches(const Event &e) const
{
    if (e.source != source) return false;
    switch (source) {
    case Source::Keyboard: {
        if (key.empty() || e.address.size() != key.size()) return false;
        // Case-insensitive, as a key's name is typed ("space", "Space")
        for (std::size_t i = 0; i < key.size(); ++i) {
            const auto lower = [](char ch) { return ch >= 'A' && ch <= 'Z' ? char(ch - 'A' + 'a') : ch; };
            if (lower(key[i]) != lower(e.address[i])) return false;
        }
        return true;
    }
    case Source::Midi:
        if (!midiPort.empty() && e.port != midiPort) return false;
        if (midiChannel && e.channel != midiChannel) return false;
        if (e.message != midiMessage) return false;
        return midiMessage == MidiKind::PitchBend || e.number == midiNumber;
    case Source::Osc: return !oscAddress.empty() && e.address == oscAddress && e.argument == oscArgument;
    case Source::Device: return sourceHolder && e.holder == sourceHolder && !sourcePath.empty() && e.address == sourcePath;
    case Source::Audio:
    case Source::Internal: return false; // read each frame, not sent
    }
    return false;
}

Interaction Interaction::made(Source s)
{
    Interaction it;
    it.source = s;
    // A fader or a knob: it waits to meet the value (pick-up); a key, a link: it sets it
    it.takeover = s == Source::Midi || s == Source::Osc ? Takeover::PickUp : Takeover::Jump;
    return it;
}

// ---------------------------------------------------------------------------
// The chain
// ---------------------------------------------------------------------------
std::optional<double> Processor::step(const std::vector<Stage> &filters, double master, double dt)
{
    m_views.resize(filters.size());
    for (std::size_t i = 0; i < filters.size(); ++i) m_views[i] = filter::StageView::of(filters[i]);
    const std::optional<double> y = m_chain.step(m_views, dt);
    if (!y) return std::nullopt;
    m_out = *y * std::clamp(master, 0.0, 1.0);
    return m_out;
}

std::optional<double> Processor::stepChannel(const Interaction &it, double master, double dt)
{
    m_views.clear();
    for (const std::vector<Stage> *list : {&it.sharedFilters, &it.filters})
        for (const Stage &stage : *list)
            if (stage.kind != filter::Kind::Toggle) m_views.push_back(filter::StageView::of(stage));
    const std::optional<double> y = m_chain.step(m_views, dt);
    if (!y) return std::nullopt;
    m_out = *y * std::clamp(master, 0.0, 1.0);
    return m_out;
}

std::optional<double> SharedChain::input(const std::vector<Stage> &filters, double value)
{
    m_processor.input(value);
    m_last = filters.empty() ? std::optional<double>{value} : m_processor.step(filters, 1, 0);
    return m_last;
}

std::optional<double> SharedChain::advance(const std::vector<Stage> &filters, double dt)
{
    const auto previous = m_last;
    m_last = m_processor.step(filters, 1, dt);
    return m_last != previous ? m_last : std::nullopt;
}

std::optional<double> SharedChain::sample(const std::vector<Stage> &filters, double value, double dt)
{
    m_processor.input(value);
    m_last = m_processor.step(filters, 1, dt);
    return m_last;
}

std::optional<double> TargetState::numberToWrite(const Interaction &it, double out, double current, double tolerance)
{
    const double v = out;
    if (it.takeover == Takeover::Jump) {
        caught = true;
    } else {
        // Moved by something else since it was written: let go until met again
        if (caught && written && std::abs(current - *written) > tolerance) caught = false;
        if (!caught) {
            const bool met = std::abs(v - current) <= tolerance || (prevOut && (*prevOut - current) * (v - current) <= 0);
            prevOut = v;
            if (!met) return std::nullopt;
            caught = true;
        }
    }
    prevOut = v;
    if (written && std::abs(*written - v) < 1e-12 && std::abs(current - v) < 1e-12) return std::nullopt; // already there
    written = v;
    return v;
}

std::optional<std::array<double, 4>> ColorTargetState::toWrite(const Interaction &it, const std::array<double, 4> &v,
                                                               const std::array<double, 4> &current, int channels, double tolerance)
{
    const std::size_t n = std::size_t(std::clamp(channels, 1, 4));
    auto farFrom = [&](const std::array<double, 4> &a, const std::array<double, 4> &b) {
        for (std::size_t c = 0; c < n; ++c)
            if (std::abs(a[c] - b[c]) > tolerance) return true;
        return false;
    };
    if (it.takeover == Takeover::Jump) {
        caught = true;
    } else {
        // Moved by something else since it was written: let go, every channel has to meet it again
        if (caught && written && farFrom(current, *written)) {
            caught = false;
            met = {{false, false, false, false}};
        }
        if (!caught) {
            bool all = true;
            for (std::size_t k = 0; k < n; ++k) {
                const bool crossed = prevOut && ((*prevOut)[k] - current[k]) * (v[k] - current[k]) <= 0;
                met[k] = met[k] || std::abs(v[k] - current[k]) <= tolerance || crossed;
                all = all && met[k];
            }
            prevOut = v;
            if (!all) return std::nullopt;
            caught = true;
        }
    }
    prevOut = v;
    if (written && !farFrom(*written, v) && !farFrom(current, v)) {
        bool same = true; // within a hair: nothing to write
        for (std::size_t c = 0; c < n; ++c)
            same = same && std::abs((*written)[c] - v[c]) < 1e-9 && std::abs(current[c] - v[c]) < 1e-9;
        if (same) return std::nullopt;
    }
    written = v;
    return v;
}

} // namespace pxs::core::interaction
