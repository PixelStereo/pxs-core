#pragma once
// A cue list: looks recorded from the network and played by GO, or by a timecode (made here, or MTC).
//
//   /channel/<n>   f  read/write  0..1, what the cues hold; what they drive is the listener's (OSC, OSCQuery) or the application's
//   /cue/go, /cue/back, /cue/stop   N   action
//   /cue/goto      s  action      plays the cue of that name
//   /cue/record    s  action      keeps the channels as the last cue, under that name, with /cue/fade; at the time, while the timecode runs
//   /cue/fade      f  read/write  seconds, of the cues recorded from now on
//   /cue/current, /cue/next   s   read
//   /timecode…     as the timecode server's
#include "timecode_server/timecode_server.h"

#include <pxs/core/frame_clock.h>
#include <pxs/core/sequence/clock_follower.h>
#include <pxs/core/sequence/sequencer.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace pxs::apps {

class CuePlayer final : private core::sequence::Host {
public:
    struct Cue {
        std::string name;    // also its look's: the preset recorded for it
        double fade = 0;     // seconds
        double wait = 0;     // seconds between its GO and its fade
        double at = -1;      // the timecode that plays it, in seconds; < 0: only GO does
        bool follow = false; // the next cue goes by itself when this one is there
    };

    CuePlayer(const std::string &name, const core::app::Options &options, int channels, const Timecode::Settings &timecode = {});
    ~CuePlayer() override;

    core::app::App &app() { return m_app; }
    Timecode &timecode() { return m_timecode; }
    core::app::Number &channel(int n) { return *m_channels.at(std::size_t(n - 1)); } // from 1

    bool record(const Cue &cue); // the channels as they are, at the end of the list. False: a cue has that name
    bool go() { return m_sequencer.go(); }
    bool goTo(const std::string &name);
    std::string current() const { return nameAt(m_sequencer.position()); } // empty: none yet
    std::string next() const { return nameAt(m_sequencer.next()); }
    void advance(double seconds); // the waits and the follows; the App's loop does it once it runs

    std::string toJson() const;
    bool load(std::string_view json);

private:
    const core::tree::Preset *look(std::uint64_t id) const;
    std::string nameAt(int step) const;
    int stepNamed(const std::string &name) const;
    void wake();
    void chase();

    // What the sequencer asks
    bool hasPreset(std::uint64_t id) const override { return look(id) != nullptr; }
    bool recallPreset(std::uint64_t id, const core::sequence::StepFade &fade, const core::tree::Preset &overrides) override;
    double presetDuration(std::uint64_t id, const core::sequence::StepFade &fade, const core::tree::Preset &overrides) const override;
    void finishRecalls() override { m_app.finishFades(); }
    void controlTimeline(std::uint64_t, core::timeline::Action, double, core::timeline::Loop, int) override {}
    double timelinePlayTime(std::uint64_t) const override { return 0; }
    double timelineRemaining(std::uint64_t) const override { return 0; }
    const core::sequence::BeatClock &beatClock() const override { return m_beats; }

    core::app::App m_app;
    Timecode m_timecode;
    std::vector<core::app::Number *> m_channels;
    std::vector<std::string> m_paths;
    core::app::Number *m_fade = nullptr;
    core::sequence::BeatClock m_beats;
    core::sequence::Sequencer m_sequencer;
    core::sequence::ClockFollower m_follower;
    core::FrameClock m_clock;
    int m_timer = 0;
};

} // namespace pxs::apps
