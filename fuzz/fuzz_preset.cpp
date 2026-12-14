#include <pxs/core/oscquery/description.h>
#include <pxs/core/tree/preset.h>
#include <pxs/core/tree/preset_library.h>

#include <cstdlib>

// Whatever text arrives as a preset, an attribute or a HOST_INFO member: nothing may crash, and a preset read from text writes
// out as text that reads back as the same preset.
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    using namespace pxs::core;
    using namespace pxs::core::tree;
    const std::string text(reinterpret_cast<const char *>(data), size);

    const Preset p = Preset::fromJson(text);
    const Preset q = Preset::fromJson(p.toJson());
    if (q.name != p.name || q.values.size() != p.values.size() || q.actions.size() != p.actions.size()) std::abort();

    // The library: any text is read or refused, and what is read writes out as text that reads back as the same library (ids are unique,
    // locks are on presets that are there)
    PresetLibrary library;
    if (library.fromJson(text)) {
        PresetLibrary again;
        if (!again.fromJson(library.toJson()) || again.size() != library.size() || again.lockedIds() != library.lockedIds()
            || again.customScopes().size() != library.customScopes().size())
            std::abort();
        for (std::size_t i = 0; i < library.size(); ++i)
            if (again.presets()[i].id != library.presets()[i].id || library.indexOf(library.presets()[i].id) > i) std::abort();
    }

    Tree tree;
    struct Cell { Value value; } cell;
    auto param = std::make_unique<Parameter>("x", "x", ParamInfo::Type::Float);
    param->range(-1, 1).bind([&cell] { return cell.value; }, [&cell](const Value &v) { cell.value = v; });
    Node &node = tree.add("/x", std::move(param));
    node.attributes["PXS_A"] = [text] { return std::optional<std::string>(text); };
    tree.addAction("/act", "[ff]i", [](const ValueList &) { return true; });
    Preset recalled = p;
    recalled.values["/x"] = text;
    recalled.actions.push_back({"/act", text});
    recall(tree, recalled);
    if (const auto *d = cell.value.get<double>(); d && !(*d >= -1.0 && *d <= 1.0)) std::abort();

    std::string out;
    oscquery::attributeJson(tree, "/x", "PXS_A", out);
    (void)oscquery::describeJson(tree, "/");
    (void)oscquery::hostInfoJson(text, 1, text, text);
    return 0;
}
