#pragma once
// What a show keeps while it runs, apart from the application that sends its values: where its variables are, which timeline drives an
// address, and how a preset's entries fade. The caller has the clock, the lists and the values.
#include <pxs/core/scenario/document.h>

#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pxs::core::scenario {

// The variables that follow a source: when each was last heard, and the value it is on its way to
class VariableInputs
{
public:
    static constexpr Time kHeartbeat = 750; // a source not heard for that long is lost
    // A value of the source at `now`. `lasting`: put in by hand or replayed, it has no heartbeat to lose. `known`: the variable has a value
    // already. The value it takes at once; none: it is not a number, or the variable goes there in advance()
    std::optional<double> input(Id id, const Reading &reading, double value, Time now, bool lasting, bool known);
    bool fresh(Id id, Time now) const; // heard, and not lost since
    bool moving(Id id) const { return m_targets.count(id) != 0; }
    // Its value `seconds` later; none: it is not on its way. `last`: where it is; none: it has no value
    std::optional<double> advance(Id id, const Reading &reading, std::optional<double> last, double seconds);
    void stop(Id id) { m_targets.erase(id); } // written by something else: it stays where it is put
    void stopAll() { m_targets.clear(); }
    void forget(Id id);
    void clear();

private:
    struct Reception {
        Time time = 0;
        bool lasting = false;
    };
    std::map<Id, Reception> m_received;
    std::map<Id, double> m_targets;
};

// The timeline that drives an address: of those playing, the last one. Kept between the changes of the timelines, as every value written
// asks for it
class Drivers
{
public:
    void changed() { m_stale = true; } // a timeline started, stopped, was edited or went
    // `timelines`: animations by id. 0: none
    template <class Timelines> Id of(const Address &address, const Timelines &timelines)
    {
        if (m_stale) {
            m_drivers.clear();
            for (const auto &entry : timelines) add(Id(entry.first), entry.second);
            m_stale = false;
        }
        const auto found = m_drivers.find({address.device, address.path});
        return found == m_drivers.end() ? 0 : found->second;
    }

private:
    void add(Id id, const animation::Animation &animation);
    std::map<std::pair<Id, std::string>, Id> m_drivers;
    bool m_stale = true;
};

// The timelines a cue holds: what each depends on, the values it wrote last, and its fade to zero once it is let go. Another cue may take
// any of these values over: the fade then leaves it alone
class Holds
{
public:
    void control(Id timeline, const sequence::CueControl &control); // the cue that plays it; one that depends on nothing: none
    const sequence::CueControl *controlOf(Id timeline) const;       // null: none
    template <class Permits> std::vector<Id> lost(Permits permits) const // those whose cue may not go on
    {
        std::vector<Id> ids;
        for (const auto &[id, control] : m_controls)
            if (!permits(control)) ids.push_back(id);
        return ids;
    }
    // Lets it go: the values it wrote last go to zero, as its release says. `read`: a value now (an optional)
    template <class Read> void fade(Id timeline, double now, Read read)
    {
        const auto *control = controlOf(timeline);
        if (!control) return;
        Fade fade{now, control->release, {}};
        for (const auto &[key, owner] : m_owners)
            if (owner == timeline)
                if (const auto value = read(Address{key.first, key.second})) fade.values.emplace(key, *value);
        m_controls.erase(timeline);
        m_fades.insert_or_assign(timeline, std::move(fade));
    }
    bool fading(Id timeline) const { return m_fades.count(timeline) != 0; }
    std::optional<double> gain(Id timeline, double now) const; // 1 to 0; none: it does not fade
    // Writes the values of the fades (write(timeline, address, value)), which may change anything here. The timelines that are at zero
    template <class Write> std::vector<Id> advance(double now, Write write)
    {
        std::vector<Id> ids, ended;
        for (const auto &entry : m_fades) ids.push_back(entry.first);
        for (const Id id : ids) {
            const auto found = m_fades.find(id);
            if (found == m_fades.end()) continue;
            const Fade fade = found->second;
            const bool done = fade.advance(now, [&](const Key &key, double value) {
                const auto owner = m_owners.find(key);
                if (owner != m_owners.end() && owner->second == id) write(id, Address{key.first, key.second}, value);
            });
            if (done) ended.push_back(id);
        }
        return ended;
    }
    void wrote(const Address &address, Id timeline); // the last to write there; 0, or one that no cue holds: nobody's
    void forget(Id timeline);                        // it stopped, or went
    void clear();

private:
    using Key = std::pair<Id, std::string>;
    using Fade = sequence::ReleaseFade<Key>;
    std::map<Id, sequence::CueControl> m_controls;
    std::map<Id, Fade> m_fades;
    std::map<Key, Id> m_owners;
};

// The address of an entry in a preset's times, delays and curves: "/<device>/<path>"
std::string presetKey(const Address &address);
// A timeline's transport (play, stop…): an event, which keeps its delay but never fades
bool isCommand(const Address &address);
// How an entry goes to its value. `plan`: the preset's timing resolved with `overrides`, whose values replace the preset's.
// None: the override is not a number
std::optional<tree::PresetRamp> presetRamp(const CaptureScope::Entry &entry, const tree::Preset &plan, const tree::Preset &overrides);

} // namespace pxs::core::scenario
