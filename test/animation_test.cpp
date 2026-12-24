// Animations: the JSON of a track and of an animation, and the player (what is written where the clock is, the keys of a track that is not
// interpolated applied once, the filters, the "current value" keys), at values worked out by hand
#include <pxs/core/animation/animation.h>
#include <pxs/core/animation/signal_span.h>

#include "check.h"

#include <cmath>
#include <string>

using namespace pxs::core;
using namespace pxs::core::animation;

namespace {

bool near(double a, double b, double eps = 1e-9) { return std::abs(a - b) <= eps; }

timeline::Key key(double t, double v, int curve = 0)
{
    timeline::Key k;
    k.t = t;
    k.v = v;
    k.curve = curve;
    return k;
}

struct Written {
    std::uint64_t holder;
    std::string path;
    double value;
};

class Recorder final : public Sink
{
public:
    std::vector<Written> numbers;
    std::vector<std::array<double, 3>> colors;
    std::vector<std::array<double, 2>> points;
    std::vector<timeline::Key> events;
    std::vector<std::string> eventPaths;
    double current = 0.25;
    bool setNumber(std::uint64_t h, const std::string &p, double v) override
    {
        numbers.push_back({h, p, v});
        return true;
    }
    bool setColor(std::uint64_t, const std::string &, const std::array<double, 3> &rgb) override
    {
        colors.push_back(rgb);
        return true;
    }
    bool setPoint(std::uint64_t, const std::string &, double x, double y) override
    {
        points.push_back({x, y});
        return true;
    }
    bool setEvent(std::uint64_t, const std::string &p, const timeline::Key &k) override
    {
        events.push_back(k);
        eventPaths.push_back(p);
        return true;
    }
    bool currentNumber(std::uint64_t, const std::string &, double *v) const override
    {
        *v = current;
        return true;
    }
    void clear() { numbers.clear(); colors.clear(); points.clear(); events.clear(); eventPaths.clear(); }
};

Animation oneTrack(Track t, double duration = 4)
{
    Animation a;
    a.id = 7;
    a.name = "a";
    a.duration = duration;
    a.loop = timeline::Loop::Loop;
    a.tracks.push_back(std::move(t));
    return a;
}

Track curve()
{
    Track t;
    t.holder = 3;
    t.path = "opacity";
    t.keys = {key(0, 0), key(2, 1), key(4, 0)};
    return t;
}

void roundTrip()
{
    Track t = curve();
    t.name = "Fade";
    t.slug = "fade";
    timeline::Key k = key(1, 0.5, timeline::kBezier);
    k.outDt = 0.5;
    k.outDv = 0.25;
    t.keys.insert(t.keys.begin() + 1, k);
    t.keys.front().isCurrentValue = true;
    t.keys.back().curve = timeline::kHold;
    interaction::Stage gain = interaction::Stage::made(filter::Kind::Math);
    gain.op = filter::MathOp::Multiply;
    gain.a = 0.5;
    t.filters.push_back(gain);
    Animation a = oneTrack(t);
    a.repeat = 3;
    a.speed = 2;

    const std::string text = toJson(a);
    const auto back = animationFromJson(text);
    CHECK(back.has_value());
    if (back) {
        CHECK(toJson(*back) == text);
        CHECK_EQ(back->id, std::uint64_t(7));
        CHECK_EQ(back->repeat, 3);
        CHECK_EQ(back->speed, 2.0);
        const Track &r = back->tracks.at(0);
        CHECK_EQ(r.holder, std::uint64_t(3));
        CHECK(r.path == "opacity");
        CHECK(r.keys.size() == 4);
        CHECK(r.keys[0].isCurrentValue);
        CHECK_EQ(r.keys[1].curve, timeline::kBezier);
        CHECK(near(r.keys[1].outDv, 0.25));
        CHECK_EQ(r.keys[3].curve, timeline::kHold);
        CHECK(r.filters.size() == 1 && r.filters[0].op == filter::MathOp::Multiply);
    }
}

void roundTripKinds()
{
    // not interpolated, with typed arguments
    Track events;
    events.holder = 1;
    events.path = "show/go";
    events.mode = Mode::Events;
    timeline::Key a = key(1, 0);
    a.args = {Value(Nil{}), Value(true), Value(std::int32_t(7)), Value(std::int64_t(1) << 40), Value(1.5f), Value(2.25),
              Value(std::string("hi")), Value(Blob{1, 2, 3, 4, 5})};
    events.keys = {a, key(2, 1)};
    // an oscillator
    Track wave;
    wave.path = "speed";
    wave.oscillating = true;
    wave.oscillator.wave = timeline::Wave::Triangle;
    wave.oscillator.period = 2;
    wave.oscillator.seed = 9;
    // a colour
    Track color;
    color.path = "tint";
    color.color = true;
    timeline::Key c0 = key(0, 0), c1 = key(4, 0);
    c0.rgb = {1, 0, 0};
    c1.rgb = {0, 0, 1};
    color.keys = {c0, c1};
    // a point
    Track point;
    point.path = "pos";
    point.axes.resize(2);
    point.axes[0].keys = {key(0, 0), key(4, 1)};
    point.axes[1].keys = {key(0, 1), key(4, 0)};
    point.axes[1].enabled = false;
    sortKeys(point);

    Animation anim;
    anim.id = 12;
    anim.duration = 4;
    anim.tracks = {events, wave, color, point};
    const std::string text = toJson(anim);
    const auto back = animationFromJson(text);
    CHECK(back.has_value());
    if (!back) return;
    CHECK(toJson(*back) == text);
    CHECK(back->tracks[0].mode == Mode::Events);
    CHECK(back->tracks[0].keys[0].args == a.args);
    CHECK(back->tracks[1].oscillating && back->tracks[1].oscillator.wave == timeline::Wave::Triangle);
    CHECK_EQ(back->tracks[1].oscillator.seed, std::uint32_t(9));
    CHECK(back->tracks[2].color && back->tracks[2].mode == Mode::Interpolated);
    CHECK(near(back->tracks[2].keys[1].rgb[2], 1));
    CHECK(back->tracks[3].isPoint() && !back->tracks[3].axes[1].enabled);
    CHECK(back->tracks[3].axes[1].path == "pos/y");

    // The snapshot keeps where the transport is
    anim.state = timeline::State::Playing;
    anim.clock = 1.5;
    const auto snap = animationSnapshotFromJson(snapshotToJson(anim));
    CHECK(snap.has_value() && snap->state == timeline::State::Playing && near(snap->clock, 1.5));
    CHECK(!animationSnapshotFromJson(toJson(anim))); // a definition is not a snapshot
    // Rewound while it was paused: what is at the start is still to play, once the project is opened again too
    anim.state = timeline::State::Paused;
    anim.control(timeline::Action::Rewind);
    const auto rewound = animationSnapshotFromJson(snapshotToJson(anim));
    CHECK(anim.placed && rewound && rewound->placed);
    anim.control(timeline::Action::Play);
    const auto playing = animationSnapshotFromJson(snapshotToJson(anim));
    CHECK(playing && !playing->placed);
}

void rejected()
{
    CHECK(!animationFromJson("not json"));
    CHECK(!animationFromJson("[]"));
    CHECK(!animationFromJson(R"({"id":0,"tracks":[]})"));                        // an id is at least 1
    CHECK(!animationFromJson(R"({"id":1})"));                                    // no tracks
    CHECK(!animationFromJson(R"({"id":1,"tracks":[{"holder":-1,"path":"a"}]})")); // no such holder
    CHECK(!animationFromJson(R"({"id":1,"tracks":[{"path":3}]})"));              // a path is text
    std::string many = R"({"id":1,"tracks":[)";
    for (std::size_t i = 0; i <= kMaxTracks; ++i) many += std::string(i ? "," : "") + R"({"path":"a"})";
    CHECK(!animationFromJson(many + "]}"));
    // What is not of its type is the default, the clamps are kept
    const auto lenient = animationFromJson(R"({"id":1,"duration":1e9,"speed":99,"loop":"x","tracks":[{"path":"a","keys":[[-5,0.5],[9,"x"],[1]]}]})");
    CHECK(lenient.has_value());
    if (lenient) {
        CHECK_EQ(lenient->duration, kMaxDuration);
        CHECK_EQ(lenient->speed, 10.0);
        CHECK(lenient->loop == timeline::Loop::Loop);
        CHECK(lenient->tracks[0].keys.size() == 1 && lenient->tracks[0].keys[0].t == 0);
    }
}

void currentValueIsTheFirstKeys()
{
    // Found by the fuzz target: a "current" key that sorts past another one is a plain key, so that the text reads back the same
    const auto a = animationFromJson(R"({"id":1,"tracks":[{"path":"a","keys":[[3,0,"current"],[1,1]]}]})");
    CHECK(a.has_value());
    if (!a) return;
    CHECK(!a->tracks[0].keys[0].isCurrentValue && !a->tracks[0].keys[1].isCurrentValue);
    CHECK(toJson(*animationFromJson(toJson(*a))) == toJson(*a));
}

void playsACurve()
{
    Recorder sink;
    Player player;
    Animation a = oneTrack(curve());
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(sink.numbers.size() == 1 && near(sink.numbers[0].value, 0)); // its first value now
    CHECK_EQ(sink.numbers[0].holder, std::uint64_t(3));
    sink.clear();
    std::vector<double> values;
    CHECK(player.advance(a, 1, sink, &values));
    CHECK(sink.numbers.size() == 1 && near(sink.numbers[0].value, timeline::curveAt(a.tracks[0].keys, 1)));
    CHECK(values.size() == 1 && near(values[0], sink.numbers[0].value));
    sink.clear();
    a.state = timeline::State::Paused;
    CHECK(!player.advance(a, 1, sink));
    CHECK(sink.numbers.empty());
}

void oncePlaysItsLastValue()
{
    Recorder sink;
    Player player;
    Animation a = oneTrack(curve());
    a.loop = timeline::Loop::Once;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Once, 0, sink);
    CHECK(player.advance(a, 3, sink));
    CHECK(!player.advance(a, 2, sink)); // over
    CHECK(a.state == timeline::State::Stopped && a.clock == 0);
}

void notInterpolated()
{
    Track t;
    t.holder = 2;
    t.path = "show/go";
    t.mode = Mode::Events;
    t.keys = {key(1, 0), key(2.5, 1)};
    t.keys[1].args = {Value(std::string("cue"))};
    Animation a = oneTrack(t);
    Recorder sink;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(sink.numbers.empty() && sink.events.empty()); // nothing between the keys, none at 0
    player.advance(a, 0.5, sink);
    CHECK(sink.events.empty());
    player.advance(a, 0.75, sink); // 0.5 → 1.25: the key at 1
    CHECK(sink.events.size() == 1 && near(sink.events[0].t, 1) && sink.eventPaths[0] == "show/go");
    player.advance(a, 0.5, sink); // 1.25 → 1.75: none, and nothing written
    CHECK(sink.events.size() == 1 && sink.numbers.empty());
    player.advance(a, 1, sink); // → 2.75: the key at 2.5, with its arguments
    CHECK(sink.events.size() == 2 && sink.events[1].args.size() == 1);
    // The loop: 2.75 → 4 → 5.2 goes through the key at 1 of the second pass (4 + 1 = 5)
    player.advance(a, 2.45, sink);
    CHECK(sink.events.size() == 3 && sink.numbers.empty());
}

void steps()
{
    Track t;
    t.holder = 3;
    t.path = "x";
    t.mode = Mode::Steps;
    t.keys = {key(0, 1), key(2, 5), key(3, 3)};
    Animation a = oneTrack(t);
    Recorder sink;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(sink.numbers.size() == 1 && near(sink.numbers.back().value, 1));
    CHECK(sink.events.empty()); // steps are written as a value, not fired
    player.advance(a, 1, sink);
    CHECK(near(sink.numbers.back().value, 1)); // no glide towards the next key
    player.advance(a, 1.5, sink);               // at 2.5
    CHECK(near(sink.numbers.back().value, 5));
    player.advance(a, 0.75, sink);              // at 3.25
    CHECK(near(sink.numbers.back().value, 3));
    // a colour holds its key too
    Track c;
    c.path = "tint";
    c.color = true;
    c.mode = Mode::Steps;
    timeline::Key red = key(0, 0), blue = key(2, 0);
    red.rgb = {1, 0, 0};
    blue.rgb = {0, 0, 1};
    c.keys = {red, blue};
    CHECK(near(c.colorAt(1.9)[0], 1) && near(c.colorAt(2.1)[2], 1));
    // saved: "interpolate": false holds, with "hold": false it fires; a track that glides writes neither
    for (Mode mode : {Mode::Interpolated, Mode::Steps, Mode::Events}) {
        Track one = t;
        one.mode = mode;
        const auto back = animationFromJson(toJson(oneTrack(one)));
        CHECK(back && back->tracks[0].mode == mode);
    }
    CHECK(toJson(oneTrack(curve())).find("\"interpolate\"") == std::string::npos);
}

void eventsOfEveryKind()
{
    Recorder sink;
    Player player;
    // an oscillator keeps writing its wave, whatever mode its keys were left in
    Track wave;
    wave.path = "w";
    wave.mode = Mode::Events;
    wave.oscillating = true;
    wave.oscillator.period = 1;
    wave.keys = {key(1, 0)};
    CHECK(!wave.isEvents());
    Animation a = oneTrack(wave);
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    sink.clear();
    player.advance(a, 0.25, sink);
    CHECK(sink.numbers.size() == 1 && sink.events.empty());
    // a colour fires its keys' colours
    Track c;
    c.path = "tint";
    c.color = true;
    c.mode = Mode::Events;
    timeline::Key red = key(1, 0);
    red.rgb = {1, 0, 0};
    c.keys = {red};
    Animation ac = oneTrack(c);
    Recorder cs;
    Player cp;
    cp.control(ac, timeline::Action::Play, 0, timeline::Loop::Loop, 0, cs);
    cs.clear();
    cp.advance(ac, 1.5, cs);
    CHECK(cs.colors.size() == 1 && near(cs.colors[0][0], 1) && cs.numbers.empty());
    // an axis of a point: its keys set that axis, the other one is left alone (not a number)
    Track p;
    p.path = "pos";
    p.axes.resize(2);
    p.axes[0].path = "pos/x";
    p.axes[1].path = "pos/y";
    p.axes[0].mode = Mode::Events;
    p.axes[0].keys = {key(1, 0.5)};
    p.axes[1].keys = {key(0, 0.25), key(4, 0.25)};
    Animation ap = oneTrack(p);
    Recorder ps;
    Player pp;
    pp.control(ap, timeline::Action::Play, 0, timeline::Loop::Loop, 0, ps);
    ps.clear();
    pp.advance(ap, 1.5, ps);
    bool fired = false;
    for (const auto &pt : ps.points)
        if (near(pt[0], 0.5) && std::isnan(pt[1])) fired = true;
    CHECK(fired);
}

void aTrackAlone()
{
    Track t = curve();
    t.holder = 9;
    t.path = "a/b";
    t.name = "Fade";
    t.mode = Mode::Steps;
    const std::string text = toJson(t);
    const auto back = trackFromJson(text, 4);
    CHECK(back && back->holder == 9 && back->path == "a/b" && back->name == "Fade" && back->mode == Mode::Steps);
    CHECK(back && toJson(*back) == text);
    CHECK(!trackFromJson("[1]", 4) && !trackFromJson("{}", 4)); // no path: not a track
    CHECK(std::string(loopKey(timeline::Loop::PingPong)) == "pingpong" && loopFromKey("once") == timeline::Loop::Once && !loopFromKey("x"));
    CHECK(std::string(waveKey(timeline::Wave::SmoothRandom)) == "smooth_random");
}

void holders()
{
    Animation a, b;
    a.tracks.resize(2);
    a.tracks[0].holder = 3;
    a.tracks[1].holder = 0; // the application's own
    b.tracks.resize(1);
    b.tracks[0].holder = 5;
    CHECK((referencedHolders({a, b}) == std::set<std::uint64_t>{3, 5}));
    CHECK(referencedHolders({}).empty());
}

// The captured values follow the target, not the row: one track removed, one moved, one sent elsewhere
void capturesKept()
{
    std::vector<Track> playing(3);
    playing[0].path = "/gone";
    playing[0].captured = 1;
    playing[1].holder = 2;
    playing[1].path = "/level";
    playing[1].captured = 0.5;
    playing[2].path = "/tint";
    playing[2].color = true;
    playing[2].capturedRgb = {0.1, 0.2, 0.3};
    std::vector<Track> edited{playing[2], playing[1], playing[1]};
    edited[0].capturedRgb = timeline::kNoColor;
    edited[1].captured = 9; // from a start before this one
    edited[2].path = "/elsewhere";
    keepCaptured(edited, playing);
    CHECK((edited[0].capturedRgb == std::array<double, 3>{0.1, 0.2, 0.3}));
    CHECK(edited[1].captured == 0.5);
    CHECK(std::isnan(edited[2].captured));
    Track point;
    point.path = "/pan";
    point.axes.resize(2);
    std::vector<Track> moved{point};
    point.axes[1].captured = 0.7;
    keepCaptured(moved, {point});
    CHECK(std::isnan(moved[0].axes[0].captured) && moved[0].axes[1].captured == 0.7);
}

void keyAtTheStart()
{
    Track t;
    t.path = "x";
    t.mode = Mode::Events;
    t.keys = {key(0, 1)};
    Animation a = oneTrack(t);
    Recorder sink;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(sink.events.size() == 1); // a Play from the start applies the key at 0
}

// Put somewhere while it does not play, what is there comes with the Play that follows, once
void keysWhereItIsPut()
{
    using timeline::Action;
    Track t;
    t.path = "x";
    t.mode = Mode::Events;
    t.keys = {key(0, 1), key(1, 2)};
    Animation a = oneTrack(t);
    Recorder sink;
    Player player;
    const auto control = [&](Action action, double time = 0) { player.control(a, action, time, timeline::Loop::Loop, 0, sink); };
    const auto fired = [&] {
        std::vector<double> values;
        for (const auto &event : sink.events) values.push_back(event.v);
        sink.clear();
        return values;
    };
    control(Action::Play);
    player.advance(a, 0.5, sink);
    control(Action::Pause);
    CHECK(fired() == std::vector<double>{1});
    control(Action::Play);
    CHECK(fired().empty()); // a pause goes on from where it was
    control(Action::Pause);
    control(Action::Rewind);
    CHECK(fired().empty()); // not yet
    control(Action::Play);
    player.advance(a, 0.5, sink);
    CHECK(fired() == std::vector<double>{1});
    control(Action::Pause);
    control(Action::Play);
    CHECK(fired().empty()); // once
    control(Action::Stop);
    control(Action::Seek, 1);
    control(Action::Play);
    player.advance(a, 0.5, sink);
    CHECK(fired() == std::vector<double>{2});
    control(Action::Pause);
    control(Action::Seek, 0);
    control(Action::Stop);
    control(Action::Play);
    CHECK(fired() == std::vector<double>{1}); // from the start, not twice
}

void currentValue()
{
    Track t = curve();
    t.keys[0].isCurrentValue = true;
    Animation a = oneTrack(t);
    Recorder sink;
    sink.current = 0.25;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    CHECK(near(sink.numbers.at(0).value, 0.25)); // starts from where the number was, no jump
}

void filtered()
{
    Track t = curve();
    interaction::Stage gain = interaction::Stage::made(filter::Kind::Math);
    gain.op = filter::MathOp::Multiply;
    gain.a = 0.5;
    t.filters.push_back(gain);
    Animation a = oneTrack(t);
    Recorder sink;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    sink.clear();
    std::vector<double> values;
    player.advance(a, 2, sink, &values); // at 2 the curve is at 1
    CHECK(sink.numbers.size() == 1 && near(sink.numbers[0].value, 0.5));
    double input = 0;
    std::vector<double> stages;
    CHECK(player.signal(Player::filterKey(3, a.id, 0), &input, &stages));
    CHECK(near(input, 1) && stages.size() == 1 && near(stages[0], 0.5));
    player.clearHistory(0, a.id);
    CHECK(!player.signal(Player::filterKey(3, a.id, 0), &input, &stages));
}

void colorsAndPoints()
{
    Track color;
    color.path = "tint";
    color.color = true;
    timeline::Key c0 = key(0, 0), c1 = key(4, 0);
    c0.rgb = {0, 0, 0};
    c1.rgb = {1, 1, 1};
    color.keys = {c0, c1};
    Track point;
    point.path = "pos";
    point.axes.resize(2);
    point.axes[0].keys = {key(0, 0), key(4, 1)};
    point.axes[1].keys = {key(0, 1), key(4, 0)};
    point.axes[1].enabled = false;
    sortKeys(point);
    Animation a;
    a.id = 1;
    a.duration = 4;
    a.tracks = {color, point};
    Recorder sink;
    Player player;
    player.control(a, timeline::Action::Play, 0, timeline::Loop::Loop, 0, sink);
    sink.clear();
    player.advance(a, 2, sink);
    CHECK(sink.colors.size() == 1);
    CHECK(sink.points.size() == 1 && std::isfinite(sink.points[0][0]) && std::isnan(sink.points[0][1])); // a disabled axis is left alone
    CHECK((a.tracks[0].drives("tint/g") && !a.tracks[0].drives("pos")));
    CHECK((a.tracks[1].drives("pos/x") && !a.tracks[1].drives("pos/y")));
}

} // namespace

int main()
{
    capturesKept();
    {
        Track t;
        t.keys = {key(0, 0), key(1, 2)};
        t.keys.front().isCurrentValue = true;
        CHECK(signalSpan(t, -3, {0, 1}) == std::make_pair(-3.0, 2.0));
        t.oscillating = true;
        t.oscillator.center = 4;
        t.oscillator.amplitude = 2;
        CHECK(signalSpan(t, -3, {0, 1}) == std::make_pair(2.0, 6.0));
    }
    roundTrip();
    roundTripKinds();
    rejected();
    currentValueIsTheFirstKeys();
    playsACurve();
    oncePlaysItsLastValue();
    notInterpolated();
    steps();
    aTrackAlone();
    eventsOfEveryKind();
    holders();
    keyAtTheStart();
    keysWhereItIsPut();
    currentValue();
    filtered();
    colorsAndPoints();
    return pxs_test::finish("animation");
}
