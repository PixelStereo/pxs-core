#pragma once
// The library of presets of a show: what an editor lists, captures, duplicates and locks. The presets themselves are `tree::Preset`;
// this keeps them in order, with the custom scopes (a name and a list of addresses) and the locks, and does what a person does with
// them: capture a scope of a tree, update a preset from the live values, add or take away a parameter.
//
// A lock takes the editing away from a preset (its deletion, its update from the live values, its parameters); recalling it is not
// editing. A preset is locked on its own, or by the lock of all of them. The ids are what the locks hold on to, so they survive a
// reorder and a duplicate (which gets an id of its own).
//
// One thread: the one that owns the tree.
#include <pxs/core/tree/preset.h>

#include <cstddef>
#include <set>
#include <string>
#include <vector>

namespace pxs::core::tree {

// A scope of the user's own: a name and the addresses it holds. `id` is what a preset keeps as its `scope`.
struct CustomScope {
    std::string id, name;
    std::vector<std::string> paths;
};

class PresetLibrary {
public:
    // ---- the presets
    const std::vector<Preset> &presets() const { return m_presets; }
    // Edits of a preset that are not about its parameters (name, fade, timing) go through this; the library does not check the lock there
    // (see isLocked): whoever edits asks it first
    Preset *at(std::size_t index) { return index < m_presets.size() ? &m_presets[index] : nullptr; }
    const Preset *at(std::size_t index) const { return index < m_presets.size() ? &m_presets[index] : nullptr; }
    std::size_t size() const { return m_presets.size(); }
    // Replaces them all (a project loaded). The locks of ids that are no longer here are forgotten.
    void setPresets(std::vector<Preset> presets);
    // The index of the preset with this id, or size() when there is none
    std::size_t indexOf(const std::string &id) const;

    // The fade a new preset gets
    void setDefaultFade(double seconds) { m_defaultFade = seconds < 0 ? 0 : seconds; }
    double defaultFade() const { return m_defaultFade; }

    // What a capture did
    enum class Capture { Done, NoParameters, NoValues };
    struct Captured {
        Capture result = Capture::Done;
        std::size_t index = 0; // of the new preset, when Done
    };
    // Keeps the parameters in `scope` as a new preset at the end: a built-in scope is an address prefix (see presetParameters), a custom
    // one is its id. The empty scope makes an empty preset (a preset of actions). `name`: when empty, "Preset N" and, for a scope, " (label)".
    Captured capture(const Tree &tree, const std::string &scope, const std::string &name = {}, const std::string &scopeLabel = {},
                     const AnimationStore *animations = nullptr);
    // Adds a preset made elsewhere (a new id, the default fade and a name when it has none). Returns its index.
    std::size_t add(Preset preset, const std::string &name = {}, const std::string &scopeLabel = {});
    // A copy just after it, named "... (Copy)", with an id of its own. size() when there is no such preset.
    std::size_t duplicate(std::size_t index);
    // False: no such preset, or it is locked
    bool remove(std::size_t index);
    // Takes the values of the parameters it holds again from the tree. False: no such preset, locked, or nothing to take.
    bool updateFromLive(const Tree &tree, std::size_t index, const AnimationStore *animations = nullptr);
    // A parameter by hand. The preset no longer follows a scope (its scope is cleared). False: no such preset, locked, no such
    // parameter, or (for add) nothing to hold at that address.
    bool addParameter(const Tree &tree, std::size_t index, const std::string &path);
    bool removeParameter(std::size_t index, const std::string &path);

    // ---- scopes
    // The addresses a scope holds in this tree: a custom scope's own that still are presettable parameters, else a built-in scope's
    std::vector<std::string> pathsInScope(const Tree &tree, const std::string &scope) const;
    const std::vector<CustomScope> &customScopes() const { return m_scopes; }
    void setCustomScopes(std::vector<CustomScope> scopes) { m_scopes = std::move(scopes); }
    // An id for a scope that is new: "/@scope/<number>"
    static std::string newScopeId();
    // Adds it, or replaces the one with the same id. False: no name or no address.
    bool setCustomScope(CustomScope scope);
    // The presets that followed it keep their parameters and become unlinked (no scope).
    bool removeCustomScope(const std::string &id);

    // ---- locks
    bool isLocked(std::size_t index) const;
    bool setLocked(std::size_t index, bool locked); // false: no such preset
    bool allLocked() const { return m_allLocked; }
    void setAllLocked(bool locked) { m_allLocked = locked; }
    std::vector<std::string> lockedIds() const { return {m_locked.begin(), m_locked.end()}; }
    void setLockedIds(const std::vector<std::string> &ids) { m_locked = {ids.begin(), ids.end()}; }

    // ---- JSON: presets, scopes, locks and the default fade, as one text. A text that is not a JSON object changes nothing (false); members of
    // another type are left out; a preset with no id (or one that repeats) gets a new one, and a lock on an id that is not here is dropped.
    std::string toJson() const;
    bool fromJson(const std::string &json);

    // A new preset id: a random number with its top bit set (never 0, never a small index)
    static std::string newId();

private:
    std::vector<Preset> m_presets;
    std::vector<CustomScope> m_scopes;
    std::set<std::string> m_locked;
    bool m_allLocked = false;
    double m_defaultFade = 0;
};

} // namespace pxs::core::tree
