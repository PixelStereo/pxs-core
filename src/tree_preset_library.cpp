#include <pxs/core/tree/preset_library.h>

#include <algorithm>
#include <random>

namespace pxs::core::tree {

namespace {

std::uint64_t random64()
{
    // One generator for the process, seeded from the system: ids must not repeat from one run to the next
    static std::mt19937_64 generator{std::random_device{}()};
    return generator();
}

} // namespace

std::string PresetLibrary::newId()
{
    return std::to_string(random64() | (std::uint64_t{1} << 63));
}

std::string PresetLibrary::newScopeId()
{
    return "/@scope/" + newId();
}

void PresetLibrary::setPresets(std::vector<Preset> presets)
{
    m_presets = std::move(presets);
    for (auto it = m_locked.begin(); it != m_locked.end();)
        it = indexOf(*it) == m_presets.size() ? m_locked.erase(it) : std::next(it);
}

std::size_t PresetLibrary::indexOf(const std::string &id) const
{
    const auto it = std::find_if(m_presets.begin(), m_presets.end(), [&](const Preset &p) { return p.id == id; });
    return std::size_t(it - m_presets.begin());
}

std::vector<std::string> PresetLibrary::pathsInScope(const Tree &tree, const std::string &scope) const
{
    const auto custom = std::find_if(m_scopes.begin(), m_scopes.end(), [&](const CustomScope &s) { return s.id == scope; });
    if (custom == m_scopes.end()) return presetParameters(tree, scope);
    std::vector<std::string> paths;
    for (const auto &path : custom->paths)
        if (const auto *node = tree.find(path); node && isPresetParameter(*node)) paths.push_back(path);
    return paths;
}

PresetLibrary::Captured PresetLibrary::capture(const Tree &tree, const std::string &scope, const std::string &name,
                                               const std::string &scopeLabel, const AnimationStore *animations)
{
    if (scope.empty()) return {Capture::Done, add({}, name)};
    const auto paths = pathsInScope(tree, scope);
    if (paths.empty()) return {Capture::NoParameters, 0};
    auto preset = tree::capture(tree, paths, {}, animations);
    if (preset.isEmpty()) return {Capture::NoValues, 0};
    preset.scope = scope;
    return {Capture::Done, add(std::move(preset), name, scopeLabel)};
}

std::size_t PresetLibrary::add(Preset preset, const std::string &name, const std::string &scopeLabel)
{
    std::string label = name;
    if (label.empty()) {
        label = preset.name;
        if (label.empty()) {
            label = "Preset " + std::to_string(m_presets.size() + 1);
            if (!preset.scope.empty() && !scopeLabel.empty()) label += " (" + scopeLabel + ")";
        }
    }
    preset.name = std::move(label);
    preset.fade = m_defaultFade;
    preset.id = newId();
    m_presets.push_back(std::move(preset));
    return m_presets.size() - 1;
}

std::size_t PresetLibrary::duplicate(std::size_t index)
{
    if (index >= m_presets.size()) return m_presets.size();
    Preset copy = m_presets[index];
    copy.id = newId();
    copy.name += " (Copy)";
    m_presets.insert(m_presets.begin() + std::ptrdiff_t(index) + 1, std::move(copy));
    return index + 1;
}

bool PresetLibrary::remove(std::size_t index)
{
    if (index >= m_presets.size() || isLocked(index)) return false;
    m_locked.erase(m_presets[index].id);
    m_presets.erase(m_presets.begin() + std::ptrdiff_t(index));
    return true;
}

bool PresetLibrary::updateFromLive(const Tree &tree, std::size_t index, const AnimationStore *animations)
{
    if (index >= m_presets.size() || isLocked(index)) return false;
    auto &preset = m_presets[index];
    std::vector<std::string> paths;
    for (const auto &entry : preset.values) paths.push_back(entry.first);
    if (paths.empty()) return false;
    const auto captured = tree::capture(tree, paths, {}, animations);
    if (captured.values.empty()) return false;
    for (const auto &[path, value] : captured.values) preset.values[path] = value;
    for (const auto &[path, animation] : captured.animations) preset.animations[path] = animation;
    return true;
}

bool PresetLibrary::addParameter(const Tree &tree, std::size_t index, const std::string &path)
{
    if (index >= m_presets.size() || isLocked(index) || path.empty()) return false;
    const auto held = tree::capture(tree, {path});
    if (held.values.empty()) return false;
    auto &preset = m_presets[index];
    preset.scope.clear();
    preset.values.insert(held.values.begin(), held.values.end());
    return true;
}

bool PresetLibrary::removeParameter(std::size_t index, const std::string &path)
{
    if (index >= m_presets.size() || isLocked(index) || path.empty()) return false;
    auto &preset = m_presets[index];
    preset.scope.clear();
    preset.removeParameter(path);
    return true;
}

bool PresetLibrary::setCustomScope(CustomScope scope)
{
    if (scope.name.empty() || scope.paths.empty()) return false;
    if (scope.id.empty()) scope.id = newScopeId();
    const auto it = std::find_if(m_scopes.begin(), m_scopes.end(), [&](const CustomScope &s) { return s.id == scope.id; });
    if (it == m_scopes.end()) m_scopes.push_back(std::move(scope));
    else *it = std::move(scope);
    return true;
}

bool PresetLibrary::removeCustomScope(const std::string &id)
{
    const auto it = std::find_if(m_scopes.begin(), m_scopes.end(), [&](const CustomScope &s) { return s.id == id; });
    if (it == m_scopes.end()) return false;
    m_scopes.erase(it);
    for (auto &preset : m_presets)
        if (preset.scope == id) preset.scope.clear(); // they keep their parameters and follow no scope
    return true;
}

bool PresetLibrary::isLocked(std::size_t index) const
{
    if (index >= m_presets.size()) return false;
    return m_allLocked || m_locked.count(m_presets[index].id) > 0;
}

bool PresetLibrary::setLocked(std::size_t index, bool locked)
{
    if (index >= m_presets.size()) return false;
    if (locked) m_locked.insert(m_presets[index].id);
    else m_locked.erase(m_presets[index].id);
    return true;
}

} // namespace pxs::core::tree
