#include <pxs/core/tree/bind.h>
#include <pxs/core/tree/preset_library.h>

#include "check.h"

#include <map>
#include <set>

using namespace pxs::core;
using namespace pxs::core::tree;
using Type = ParamInfo::Type;

namespace {

struct Cell {
    Value value;
};

std::unique_ptr<Parameter> make(Cell &cell, const std::string &path, Type type)
{
    auto p = std::make_unique<Parameter>(path, path, type);
    p->bind([&cell] { return cell.value; }, [&cell](const Value &v) { cell.value = v; });
    return p;
}

struct Show {
    Tree tree;
    Cell level, mode, on, lamp;
    Show()
    {
        level.value = Value(0.25);
        mode.value = Value("a");
        on.value = Value(true);
        lamp.value = Value(0.5);
        tree.add("/level", make(level, "level", Type::Float));
        auto m = make(mode, "mode", Type::Choice);
        m->choices({"a", "b"});
        tree.add("/mode", std::move(m));
        tree.add("/on", make(on, "on", Type::Bool));
        tree.add("/lights/lamp", make(lamp, "lamp", Type::Float));
    }
};

void captureAScope()
{
    Show s;
    PresetLibrary lib;
    lib.setDefaultFade(2);
    const auto all = lib.capture(s.tree, "/", {}, "All");
    CHECK(all.result == PresetLibrary::Capture::Done);
    CHECK(lib.size() == 1);
    CHECK(lib.presets()[0].name == "Preset 1 (All)");
    CHECK(lib.presets()[0].fade == 2);
    CHECK(lib.presets()[0].scope == "/");
    CHECK(lib.presets()[0].values.size() == 4);
    CHECK(!lib.presets()[0].id.empty());

    const auto lights = lib.capture(s.tree, "/lights", "Lights");
    CHECK(lights.index == 1);
    CHECK(lib.presets()[1].name == "Lights");
    CHECK(lib.presets()[1].values.size() == 1);

    CHECK(lib.capture(s.tree, "/nothing").result == PresetLibrary::Capture::NoParameters);
    CHECK(lib.size() == 2); // a refused capture adds nothing

    const auto empty = lib.capture(s.tree, "");
    CHECK(empty.result == PresetLibrary::Capture::Done);
    CHECK(lib.presets()[empty.index].isEmpty());
    CHECK(lib.presets()[empty.index].name == "Preset 3");
}

void idsAreUnique()
{
    std::set<std::string> seen;
    for (int i = 0; i < 200; ++i) {
        const auto id = PresetLibrary::newId();
        CHECK(seen.insert(id).second);
        CHECK(std::stoull(id) >> 63 == 1);
    }
}

void duplicateAndRemove()
{
    Show s;
    PresetLibrary lib;
    lib.capture(s.tree, "/", "A");
    lib.capture(s.tree, "/lights", "B");
    const auto copy = lib.duplicate(0);
    CHECK(copy == 1);
    CHECK(lib.presets()[1].name == "A (Copy)");
    CHECK(lib.presets()[1].id != lib.presets()[0].id);
    CHECK(lib.presets()[1].values == lib.presets()[0].values);
    CHECK(lib.presets()[2].name == "B");
    CHECK(lib.duplicate(9) == lib.size());

    CHECK(lib.remove(1));
    CHECK(lib.size() == 2);
    CHECK(!lib.remove(7));
}

void locks()
{
    Show s;
    PresetLibrary lib;
    lib.capture(s.tree, "/", "A");
    lib.capture(s.tree, "/lights", "B");
    CHECK(!lib.isLocked(0));
    CHECK(lib.setLocked(0, true));
    CHECK(lib.isLocked(0) && !lib.isLocked(1));
    CHECK(!lib.setLocked(5, true));

    // a locked preset is not edited: not removed, not updated, not changed in its parameters
    s.level.value = Value(0.9);
    CHECK(!lib.remove(0));
    CHECK(!lib.updateFromLive(s.tree, 0));
    CHECK(!lib.removeParameter(0, "/level"));
    CHECK(!lib.addParameter(s.tree, 0, "/level"));
    CHECK(lib.presets()[0].values.size() == 4);
    CHECK(lib.presets()[0].scope == "/");

    // the lock follows the id through a reorder-like change, and the lock of all covers every preset
    const auto ids = lib.lockedIds();
    CHECK(ids.size() == 1 && ids[0] == lib.presets()[0].id);
    lib.setAllLocked(true);
    CHECK(lib.isLocked(1));
    CHECK(!lib.remove(1));
    lib.setAllLocked(false);
    CHECK(lib.remove(1));

    // setting the presets forgets the locks of those that are gone
    auto kept = lib.presets();
    lib.setPresets({});
    CHECK(lib.lockedIds().empty());
    lib.setPresets(kept);
    lib.setLockedIds({kept[0].id, "gone"});
    lib.setPresets(kept);
    CHECK(lib.lockedIds().size() == 1);
    CHECK(lib.isLocked(0));
}

void updateFromLive()
{
    Show s;
    PresetLibrary lib;
    lib.capture(s.tree, "/lights", "B");
    s.lamp.value = Value(0.75);
    CHECK(lib.updateFromLive(s.tree, 0));
    const auto before = lib.presets()[0].values.at("/lights/lamp");
    CHECK(before == lib.presets()[0].values.at("/lights/lamp"));
    s.lamp.value = Value(0.1);
    CHECK(lib.updateFromLive(s.tree, 0));
    CHECK(lib.presets()[0].values.at("/lights/lamp") != before);

    lib.capture(s.tree, "");
    CHECK(!lib.updateFromLive(s.tree, 1)); // nothing held: nothing to take again
    CHECK(!lib.updateFromLive(s.tree, 9));
}

void animationsFromLive()
{
    struct Store : AnimationStore { // the animations of the show, by address
        std::map<std::string, std::string> live;
        std::optional<std::string> animationJson(const std::string &address) const override
        {
            const auto it = live.find(address);
            return it == live.end() ? std::nullopt : std::optional(it->second);
        }
        bool setAnimationJson(const std::string &, const std::string &, bool) override { return true; }
        void rewindAnimation(const std::string &) override {}
    } store;
    Show s;
    PresetLibrary lib;
    store.live["/lights/lamp"] = "{}";
    lib.capture(s.tree, "/lights", "B", {}, &store);
    CHECK(lib.presets()[0].animations.size() == 1);
    store.live.clear();
    CHECK(lib.updateFromLive(s.tree, 0)); // from a host that does not say its animations: what it had
    CHECK(lib.presets()[0].animations.size() == 1);
    CHECK(lib.updateFromLive(s.tree, 0, &store));
    CHECK(lib.presets()[0].animations.empty()); // it is not animated any more
}

void parametersByHand()
{
    Show s;
    PresetLibrary lib;
    lib.capture(s.tree, "/lights", "B");
    CHECK(lib.presets()[0].scope == "/lights");
    CHECK(lib.addParameter(s.tree, 0, "/level"));
    CHECK(lib.presets()[0].scope.empty()); // it no longer follows a scope
    CHECK(lib.presets()[0].values.size() == 2);
    CHECK(!lib.addParameter(s.tree, 0, "/nothing"));
    CHECK(!lib.addParameter(s.tree, 0, ""));
    CHECK(lib.removeParameter(0, "/lights/lamp"));
    CHECK(lib.presets()[0].values.size() == 1);
    CHECK(lib.presets()[0].values.count("/level") == 1);
}

void customScopes()
{
    Show s;
    PresetLibrary lib;
    CustomScope scope{"", "Mood", {"/level", "/mode", "/gone"}};
    CHECK(!lib.setCustomScope({"", "", {"/level"}}));
    CHECK(!lib.setCustomScope({"", "No paths", {}}));
    CHECK(lib.setCustomScope(scope));
    CHECK(lib.customScopes().size() == 1);
    const auto id = lib.customScopes()[0].id;
    CHECK(id.rfind("/@scope/", 0) == 0);

    // the paths that are not (or no longer) presettable parameters are left out
    CHECK(lib.pathsInScope(s.tree, id).size() == 2);
    const auto got = lib.capture(s.tree, id, {}, "Mood");
    CHECK(got.result == PresetLibrary::Capture::Done);
    CHECK(lib.presets()[0].name == "Preset 1 (Mood)");
    CHECK(lib.presets()[0].scope == id);
    CHECK(lib.presets()[0].values.size() == 2);

    // the same id replaces
    CustomScope renamed{id, "Calm", {"/level"}};
    CHECK(lib.setCustomScope(renamed));
    CHECK(lib.customScopes().size() == 1 && lib.customScopes()[0].name == "Calm");
    CHECK(lib.pathsInScope(s.tree, id).size() == 1);

    CHECK(lib.removeCustomScope(id));
    CHECK(lib.presets()[0].scope.empty() && lib.presets()[0].values.size() == 2); // unlinked, not emptied
    CHECK(!lib.removeCustomScope(id));
    CHECK(lib.pathsInScope(s.tree, id).empty()); // an id that is nobody's is read as an address prefix: nothing there
    CHECK(lib.capture(s.tree, id).result == PresetLibrary::Capture::NoParameters);

    // built-in scopes are address prefixes
    CHECK(lib.pathsInScope(s.tree, "/lights").size() == 1);
}

void json()
{
    Show s;
    PresetLibrary lib;
    lib.setDefaultFade(1.5);
    lib.capture(s.tree, "/", "A");
    lib.capture(s.tree, "/lights", "B");
    lib.setCustomScope({"", "Mood", {"/level", "/mode"}});
    lib.setLocked(1, true);
    lib.setAllLocked(true);

    PresetLibrary back;
    CHECK(back.fromJson(lib.toJson()));
    CHECK(back.size() == 2 && back.presets()[0].name == "A" && back.presets()[1].name == "B");
    CHECK(back.presets()[0].id == lib.presets()[0].id && back.presets()[1].values == lib.presets()[1].values);
    CHECK(back.customScopes().size() == 1 && back.customScopes()[0].paths.size() == 2);
    CHECK(back.lockedIds() == lib.lockedIds() && back.allLocked() && back.defaultFade() == 1.5);

    // not a document: nothing changes
    CHECK(!back.fromJson("not json") && !back.fromJson("[1]"));
    CHECK(back.size() == 2);

    // tolerant: wrong members are left out, ids are made unique, locks on ids that are not here are dropped
    PresetLibrary odd;
    CHECK(odd.fromJson(R"({"presets":[{"name":"x","id":"7"},{"name":"y","id":"7"},{"name":"z"},3,"s"],
        "scopes":[{"id":"/@scope/a","name":"A","paths":["/level",4]},{"name":"no id"},5],
        "locked":["7","gone",9],"allLocked":"yes","defaultFade":"fast"})"));
    CHECK(odd.size() == 3);
    std::set<std::string> ids;
    for (const auto &p : odd.presets()) CHECK(!p.id.empty() && ids.insert(p.id).second);
    CHECK(odd.lockedIds() == std::vector<std::string>{"7"} && !odd.allLocked() && odd.defaultFade() == 0);
    CHECK(odd.customScopes().size() == 1 && odd.customScopes()[0].paths == std::vector<std::string>{"/level"});
}

} // namespace

// What was saved comes back whole: nothing is cut at some count, to be lost at the next save
void aLargeLibraryComesBackWhole()
{
    PresetLibrary lib;
    std::vector<Preset> presets(10001);
    for (std::size_t i = 0; i < presets.size(); ++i) presets[i].id = std::to_string(i + 1);
    lib.setPresets(presets);
    for (int i = 0; i < 1001; ++i) lib.setCustomScope({"/@scope/" + std::to_string(i), "s", {"/a"}});
    lib.setCustomScope({"/@scope/large", "s", std::vector<std::string>(10001, "/a")});
    PresetLibrary read;
    CHECK(read.fromJson(lib.toJson()));
    CHECK(read.presets().size() == 10001 && read.toJson() == lib.toJson());
}

int main()
{
    captureAScope();
    idsAreUnique();
    duplicateAndRemove();
    locks();
    updateFromLive();
    animationsFromLive();
    parametersByHand();
    customScopes();
    json();
    aLargeLibraryComesBackWhole();
    return pxs_test::finish("preset_library");
}
