// The chains of the interactions, stepped each frame: an Action tests its values, a point writes X and Y, a Mapping writes its target.
#include "interaction_runner_detail.h"

#include "interaction_json.h"

namespace pxs::core::interaction {

// An Envelope filter that takes its four numbers from an ADSR control (its Attack, Decay, Sustain, Release follow it)
void Runner::followAdsrControls()
{
    const auto follow = [this](std::vector<Stage> &stages) {
        for (Stage &stage : stages) {
            if (stage.kind != filter::Kind::Envelope || stage.adsrControl.empty()) continue;
            std::array<double, 4> adsr{};
            if (!m_host.adsr(stage.adsrControl, &adsr)) continue;
            stage.a = std::max(0.001, adsr[0]);
            stage.b = std::max(0.001, adsr[1]);
            stage.c = adsr[2];
            stage.d = std::max(0.001, adsr[3]);
        }
    };
    for (Interaction &linked : m_interactions) {
        follow(linked.filters);
        follow(linked.sharedFilters);
        for (Interaction &child : linked.xyInputs) follow(child.filters);
    }
}

void Runner::step(double dt)
{
    if (m_stepping) return; // asked from the application's own code, called by this step
    struct Scope {
        bool &flag;
        explicit Scope(bool &f) : flag(f) { flag = true; }
        ~Scope() { flag = false; }
    } scope(m_stepping);
    std::vector<Event> events;
    {
        std::lock_guard<std::mutex> lock(m_eventsMutex);
        events.swap(m_events);
        if (!m_learned.empty() && std::isfinite(dt) && dt > 0) m_learnElapsed += dt;
    }
    Audio audio{m_host};
    if (m_interactions.empty()) {
        if (!m_graph.nodes.empty()) stepGraph(dt, events, audio);
        return;
    }
    followAdsrControls();
    std::vector<double> values; // reused from one Action to the next: no allocation each frame
    for (const Interaction &it : m_interactions) {
        if (!it.enabled) continue;
        if (it.isAction() && it.xyInputs.empty()) {
            stepAction(it, m_run[it.id], events, audio, dt, values);
        } else if (!it.xyInputs.empty()) {
            if (!it.path.empty()) stepPoint(it, m_run[it.id], events, audio, dt);
        } else {
            stepMapping(it, m_run[it.id], events, audio, dt);
        }
    }
    if (!m_graph.nodes.empty()) stepGraph(dt, events, audio);
}

// ---- an Action: the values its source gives, each one tested

// Each value the source gives, in order (a key pressed then let go in one frame: both), in its own units
void Runner::actionValues(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, std::vector<double> &values)
{
    values.clear();
    if (it.source == Source::Audio) {
        values.push_back(audio.value(it, run.proc, dt));
    } else if (it.source == Source::Internal) {
        const bool control = it.sourceHolder == 0 && startsWith(it.sourcePath, "control/");
        if (control) {
            for (const Event &event : events) {
                if (event.source == Source::Internal && event.address == it.sourcePath) {
                    run.lastInternal = event.value;
                    values.push_back(event.value);
                }
            }
        }
        double x = 0;
        if (m_host.read(it.sourceHolder, it.sourcePath, &x) && std::isfinite(x) && !(x == run.lastInternal)) {
            const auto oscOnly = [](const std::vector<Consequence> &actions) {
                return std::all_of(actions.begin(), actions.end(), [](const Consequence &action) { return action.sendsOsc(); });
            };
            const bool initialOsc = control && !std::isfinite(run.lastInternal) && oscOnly(it.onTrue) && oscOnly(it.onFalse);
            run.lastInternal = x;
            if (!initialOsc) values.push_back(x);
        }
    } else {
        for (const Event &e : events)
            if (it.matches(e)) values.push_back(e.value);
    }
}

void Runner::stepAction(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, std::vector<double> &values)
{
    actionValues(it, run, events, audio, dt, values);
    for (const double x : values) {
        if (!std::isfinite(x)) continue;
        run.proc.input(it, x); // shown (In)
        if (it.conditions.empty()) { // no test: each value the source gives does the "if true" actions
            run.actionMet = true;
            for (const Consequence &c : it.onTrue) m_host.runConsequence(c, x);
            m_host.fired(it.id, true);
            continue;
        }
        const bool met = it.conditionsMet(x);
        const bool first = !run.actionMet;
        if (!first && *run.actionMet == met) continue; // only when the answer changes
        run.actionMet = met;
        if (first && !met) continue; // nothing was true before: nothing to undo
        for (const Consequence &c : met ? it.onTrue : it.onFalse) m_host.runConsequence(c, x);
        m_host.fired(it.id, met);
    }
}

// ---- a point: X and Y, each from its own source, written together or not at all

void Runner::stepPoint(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt)
{
    std::array<Info, 2> axes{};
    bool valid = true;
    for (std::size_t axis = 0; axis < 2; ++axis) {
        Info &info = axes[axis];
        valid = valid && m_host.info(it.holder, it.path + (axis ? "/y" : "/x"), &info) && info.pointComponent == int(axis) && info.isNumber() &&
                (info.access & Info::Write);
    }
    if (!valid) return; // no partial write to a replaced source or FX
    const auto evaluate = [&](const Interaction &input, Processor &proc, TargetState &targetState, std::optional<double> &lastOut,
                              double &lastInternal, std::size_t axis) -> std::optional<double> {
        if (!input.enabled) return std::nullopt;
        bool freshInput = false;
        if (input.source == Source::Audio) {
            proc.input(input, audio.value(input, proc, dt));
            freshInput = true;
        } else if (input.source == Source::Internal) {
            double raw = 0;
            if (m_host.read(input.sourceHolder, input.sourcePath, &raw) && std::isfinite(raw) && raw != lastInternal) {
                lastInternal = raw;
                proc.input(input, raw);
                freshInput = true;
            }
        } else
            for (const Event &event : events)
                if (input.matches(event) && event.colorComponents == 0) {
                    proc.input(input, event.value); // raw XY units; never an RGB byte conversion
                    freshInput = true;
                }
        const auto output = proc.step(input, dt);
        if (!output) return std::nullopt;
        const bool changed = freshInput || !lastOut || std::abs(*lastOut - *output) > 1e-9;
        lastOut = output;
        if (!changed) return std::nullopt;
        double current = 0;
        m_host.read(it.holder, it.path + (axis ? "/y" : "/x"), &current);
        return targetState.numberToWrite(input, *output, current, tolerance(axes[axis]));
    };
    const auto x = evaluate(it, run.proc, run.target, run.lastOut, run.lastInternal, 0);
    const auto y = evaluate(it.xyInputs.front(), run.xyY, run.xyYTarget, run.xyYLastOut, run.xyYLastInternal, 1);
    if (it.holder && !m_host.writable(it.holder)) return;
    for (std::size_t axis = 0; axis < 2; ++axis) {
        const auto &value = axis ? y : x;
        const std::string path = it.path + (axis ? "/y" : "/x");
        if (value && std::isfinite(*value) && m_host.write(it.holder, path, Value(*value)) && it.holder) m_host.written(it.holder, path);
    }
}

// ---- a Mapping: its source's values through the chain to its target

// A whole colour: each channel through the chain, but a Toggle (a channel is not pressed)
static Interaction colorChain(const Interaction &from)
{
    Interaction chain = from;
    chain.filters.insert(chain.filters.begin(), from.sharedFilters.begin(), from.sharedFilters.end());
    chain.filters.erase(std::remove_if(chain.filters.begin(), chain.filters.end(), [](const Stage &f) { return f.kind == filter::Kind::Toggle; }),
                        chain.filters.end());
    return chain;
}

// What the source gave this frame: into the chain, and whether anything came (fresh), and the rising edges of a Trigger target
Runner::Arrival Runner::readSource(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt, const Info *target)
{
    Arrival got;
    // Stateless trigger mappings keep every edge of a batch. Continuous values and filters still advance once a frame with the full dt
    const bool eventTrigger = !it.movesOverTime() && target && target->type == Info::Type::Trigger;
    // A Toggle counts each press, even several in a frame: the chain takes each value as it comes
    const bool eachValue = eventTrigger || std::any_of(it.filters.begin(), it.filters.end(), [](const Stage &f) {
                               return f.enabled && f.kind == filter::Kind::Toggle;
                           });
    Interaction shared;
    shared.filters = it.sharedFilters;
    const auto feedValue = [&](double value) {
        if (const auto common = run.shared.input(shared, value)) run.proc.input(it, *common);
    };
    if (it.source == Source::Audio) {
        feedValue(audio.value(it, run.proc, dt));
        got.fresh = true;
    } else if (it.source == Source::Internal) {
        double x = 0;
        if (m_host.read(it.sourceHolder, it.sourcePath, &x)) {
            if (std::isfinite(x) && !(x == run.lastInternal)) {
                run.lastInternal = x;
                feedValue(x);
                got.fresh = true;
            }
        } else {
            // A whole colour followed (its address without /r /g /b, with an /a): as an OSC colour, each channel goes through its own
            // chain, one interaction for the three of them
            if (run.colorPathsFor != it.sourcePath) { // the addresses of its channels, made once
                run.colorPathsFor = it.sourcePath;
                for (std::size_t c = 0; c < 4; ++c) run.colorPaths[c] = channelPath(it.sourcePath, c);
            }
            std::array<double, 4> now{{0, 0, 0, 1}};
            bool whole = true;
            for (std::size_t c = 0; c < 3; ++c) {
                Info info;
                whole = whole && m_host.info(it.sourceHolder, run.colorPaths[c], &info) && info.isNumber() && (info.access & Info::Read) &&
                        m_host.read(it.sourceHolder, run.colorPaths[c], &now[c]);
            }
            if (whole) {
                Info alpha;
                const int n = m_host.info(it.sourceHolder, run.colorPaths[3], &alpha) && alpha.isNumber() &&
                                      m_host.read(it.sourceHolder, run.colorPaths[3], &now[3])
                                  ? 4
                                  : 3;
                for (std::size_t c = 0; c < std::size_t(n); ++c) now[c] = std::clamp(now[c], 0.0, 1.0);
                if (!run.lastColorValid || now != run.lastColor) {
                    run.lastColorValid = true;
                    run.lastColor = now;
                    feedValue(now[0]); // what the scalar chain shows, as an OSC colour gives its first channel
                    run.color = now;
                    run.colorComponents = n;
                    const Interaction chain = colorChain(it);
                    for (std::size_t c = 0; c < 4; ++c) run.channels[c].input(chain, now[c]);
                    got.fresh = true;
                }
            }
        }
    } else {
        for (const Event &e : events)
            if (it.matches(e)) {
                feedValue(e.value);
                if (eachValue) {
                    const auto value = run.proc.step(it, 0);
                    if (eventTrigger) {
                        const bool above = value && *value > 0.5;
                        if (above && !run.target.above) ++got.rises;
                        run.target.above = above;
                    }
                }
                run.color = e.color;
                run.colorComponents = e.colorComponents;
                if (e.colorComponents >= 3) { // a whole colour: each channel through its own chain (no toggle)
                    const Interaction chain = colorChain(it);
                    for (std::size_t c = 0; c < 4; ++c) run.channels[c].input(chain, e.color[c]);
                }
                got.fresh = true;
            }
    }
    // The shared filters move on with the frame
    if (const auto value = run.shared.advance(shared, dt)) run.proc.input(it, *value);
    return got;
}

// A colour has four scalar entries, but OSC and the colour pickers expose the group's address: the group is resolved here
void Runner::writeColor(const Interaction &it, Run &run, const std::optional<double> &out)
{
    std::array<Info, 4> channels{};
    std::array<bool, 4> present{};
    for (std::size_t c = 0; c < 4; ++c) present[c] = m_host.info(it.holder, channelPath(it.path, c), &channels[c]);
    bool valid = true;
    for (std::size_t c = 0; c < 3; ++c) valid = valid && present[c] && (channels[c].access & Info::Write) && channels[c].isNumber();
    if (!valid) return;
    // A whole colour (OSC 'r', three / four numbers): each channel through its own chain, then the target, with a pick-up on the whole
    // colour. Alpha only with Map alpha and a fourth channel (some senders fill an unused alpha with zero). A single number: a grey,
    // through the usual chain.
    const bool whole = run.colorComponents >= 3;
    const int n = whole && it.colorMapAlpha && run.colorComponents >= 4 && present[3] && (channels[3].access & Info::Write) ? 4 : 3;
    std::array<double, 4> want{{0, 0, 0, 1}}, current{{0, 0, 0, 1}};
    bool ready = true;
    for (std::size_t c = 0; c < std::size_t(n); ++c) {
        const std::optional<double> o = whole ? run.channelOut[c] : out;
        if (!o) ready = false;
        want[c] = std::clamp(o.value_or(0), 0.0, 1.0);
        m_host.read(it.holder, channelPath(it.path, c), &current[c]);
    }
    if (!ready) return;
    const std::optional<std::array<double, 4>> w = run.colorTarget.toWrite(it, want, current, n, 0.004);
    if (!w) return;
    for (std::size_t c = 0; c < std::size_t(n); ++c) {
        const std::string path = channelPath(it.path, c);
        if (std::abs(current[c] - (*w)[c]) > 1e-6 && m_host.write(it.holder, path, Value((*w)[c])) && it.holder) m_host.written(it.holder, path);
    }
}

// The result at its target, by what the target is
void Runner::writeTarget(const Interaction &it, Run &run, const Info &target, double out, unsigned rises)
{
    bool wrote = false;
    double current = 0;
    switch (target.type) {
    case Info::Type::Float:
    case Info::Type::Int:
        m_host.read(it.holder, it.path, &current);
        if (const std::optional<double> v = run.target.numberToWrite(it, target.within(out), current, tolerance(target)))
            wrote = m_host.write(it.holder, it.path, Value(*v));
        break;
    case Info::Type::Bool: {
        const bool on = out >= 0.5;
        m_host.read(it.holder, it.path, &current);
        if (on != (current >= 0.5)) wrote = m_host.write(it.holder, it.path, Value(on));
        break;
    }
    case Info::Type::Choice: {
        if (target.choices.empty()) break;
        const int n = int(target.choices.size());
        const int k = std::clamp(int(std::lround(out)), 0, n - 1); // the one of that index
        if (!run.choiceSet || k != run.lastChoice) {
            run.choiceSet = true;
            run.lastChoice = k;
            wrote = m_host.write(it.holder, it.path, Value(target.choices[std::size_t(k)]));
        }
        break;
    }
    case Info::Type::Trigger: {
        const bool above = out > 0.5;
        if (above && !run.target.above) ++rises;
        run.target.above = above;
        // An action may reload its source: its address is resolved again for each edge
        for (unsigned edge = 0; edge < rises; ++edge) wrote = m_host.write(it.holder, it.path, Value()) || wrote;
        break;
    }
    case Info::Type::Text: break;
    }
    if (wrote && it.holder) m_host.written(it.holder, it.path); // a fade running on it lets go
}

void Runner::stepMapping(const Interaction &it, Run &run, const std::vector<Event> &events, Audio &audio, double dt)
{
    Info targetInfo;
    const bool hasTarget = m_host.info(it.holder, it.path, &targetInfo);
    const Arrival got = readSource(it, run, events, audio, dt, hasTarget ? &targetInfo : nullptr);
    const std::optional<double> out = run.proc.step(it, dt);
    if (!out) return;
    // A whole colour: its channels move on too (a filter keeps moving them after the last message); the alpha without the master
    bool colorMoved = false;
    if (run.colorComponents >= 3) {
        Interaction chain = colorChain(it);
        for (std::size_t c = 0; c < 4; ++c) {
            if (c == 3) chain.master = 1;
            const std::optional<double> o = run.channels[c].step(chain, dt);
            if (o && (!run.channelOut[c] || std::abs(*run.channelOut[c] - *o) > 1e-9)) colorMoved = true;
            run.channelOut[c] = o;
        }
    }
    const bool changed = got.fresh || colorMoved || !run.lastOut || std::abs(*run.lastOut - *out) > 1e-9;
    run.lastOut = out;
    const bool eachFrame = !it.holder && m_host.rewritesEachFrame(it.path);
    if (!changed && !eachFrame) return; // nothing new: the target is left to whatever else moves it
    if (!it.holder && m_host.writeOutput(it.path, *out, false)) return;
    if (it.path.empty()) return; // no target yet: its source and its filters still shown moving
    if (it.holder && !m_host.writable(it.holder)) return; // a locked holder is left alone
    if (!hasTarget) writeColor(it, run, out);
    else if (targetInfo.access & Info::Write) writeTarget(it, run, targetInfo, *out, got.rises);
}

} // namespace pxs::core::interaction
