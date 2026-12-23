#pragma once
// The animations of the parameters of a tree: one per address, kept together, stepped with the application's clock, saved with its project
// and carried by its presets (tree::AnimationStore). Asking a preset for a parameter gives everything of it: its value and its animation.
//
// Who wins on a parameter, from the weakest to the strongest, as the application steps one frame:
//   1. a value written by hand;
//   2. a preset's fade (PresetPlayback): while it runs on an address, the animation of that address waits, so the fade is not fought;
//   3. the animation of the parameter (Registry::step);
//   4. an interaction (interaction::Runner::step, after the registry in the frame): it writes last, so it wins.
// A locked node is written by none of them. The order of the frame is the application's: registry, then runner.
#include <pxs/core/animation/animation.h>
#include <pxs/core/feed/deferred.h>
#include <pxs/core/tree/preset.h>
#include <pxs/core/tree/model.h>

#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::core::animation {

// Writes into a tree: a number at its address, a colour at its /r, /g, /b (or the node itself when it takes three), a point at its /x, /y,
// a key as the node takes it (an action with its arguments, or a value). The holder of an address is ignored: it is the tree's.
class TreeSink : public Sink
{
public:
    // `playback`: a fade running on an address keeps its animation from writing there
    explicit TreeSink(tree::Tree &tree, const tree::PresetPlayback *playback = nullptr) : m_tree(tree), m_playback(playback) {}
    bool setNumber(std::uint64_t holder, const std::string &path, double value) override;
    bool setColor(std::uint64_t holder, const std::string &path, const std::array<double, 3> &rgb) override;
    bool setPoint(std::uint64_t holder, const std::string &path, double x, double y) override;
    bool setEvent(std::uint64_t holder, const std::string &path, const timeline::Key &key) override;
    // A number, a colour or an axis of a point (path/x, path/y), whether the tree has a node for each number or one for all of them
    bool currentNumber(std::uint64_t holder, const std::string &path, double *value) const override;
    bool currentColor(std::uint64_t holder, const std::string &path, std::array<double, 3> *rgb) const override;

private:
    bool write(const std::string &path, const ValueList &args);
    tree::Tree &m_tree;
    const tree::PresetPlayback *m_playback;
};

class Registry : public tree::AnimationStore
{
public:
    // The animation of that address (its single track drives it); replaces the one it had. Its ids are the registry's own. False: more
    // than one track, or kMaxAnimations
    static constexpr std::size_t kMaxAnimations = 4096;
    bool set(const std::string &address, Animation animation);
    bool remove(const std::string &address);
    const Animation *find(const std::string &address) const;
    std::vector<std::string> addresses() const;
    // An animation that is on plays from the moment it is made; off, it leaves its number where it is
    void control(const std::string &address, timeline::Action action, double time, timeline::Loop loop, int repeat, Sink &sink);
    // One frame: every animation that is playing moves on by dt and writes its value. Those just made start first (their first values now)
    void step(double dt, Sink &sink);

    // Is one playing (or about to start)? A host that steps the registry only while something moves asks this after each step
    bool playing() const;
    // Told, from where it was asked, each time an animation may have begun to play (set, control, load, rewind, a preset's recall): a host
    // that stopped stepping while nothing moved starts again. Not told of one that stops: playing() says so after the step.
    void onActivity(std::function<void()> woken) { m_woken = std::move(woken); }

    // Every animation, as the project keeps them: {"animations": {"<address>": {…}, …}}. All or nothing on load
    std::string toJson() const;
    bool load(std::string_view json);

    // tree::AnimationStore: the animation of an address as a snapshot (the definition and where it is), so that a preset brings it back
    // playing or paused where it was
    std::optional<std::string> animationJson(const std::string &address) const override;
    bool setAnimationJson(const std::string &address, const std::string &json, bool rewind) override;
    void rewindAnimation(const std::string &address) override;

private:
    bool acceptable(const std::string &address, const Animation &animation) const;
    bool take(const std::string &address, Animation animation, bool rewind);
    void put(const std::string &address, Animation animation, bool rewind);
    void start(Animation &animation, Sink &sink); // its first frame: the current values read, its values and the keys where it is
    // What the calls above ask while a step runs (the application, written to, may ask from where it is called) is made when it ends
    Deferred m_deferred;
    std::function<void()> m_woken;
    void wake() const
    {
        if (m_woken) m_woken();
    }
    std::map<std::string, Animation> m_animations;
    std::set<std::string> m_starting; // made or rewound since the last step: to start with the next one
    Player m_player;
    std::uint64_t m_nextId = 1;
};

} // namespace pxs::core::animation
