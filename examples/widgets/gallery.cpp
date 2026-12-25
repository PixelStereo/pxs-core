#include "gallery.h"

#include <pxs/ui/choices.h>
#include <pxs/ui/color.h>
#include <pxs/ui/multi.h>
#include <pxs/ui/play.h>

#include <cmath>

using namespace pxs::ui;
using pxs::core::tree::DisplayScale;

namespace {

void number(Number &n, double lo, double hi, double v, int decimals, const char *suffix)
{
    n.setRange(lo, hi);
    n.defaultValue = v;
    n.setValue(v);
    n.decimals = decimals;
    n.suffix = suffix;
}

double wave(double seconds, double rate) { return 0.5 + 0.45 * std::sin(seconds * rate); }

// The dials, the bars and the pad of pxs-qt
Page basics()
{
    Page page;
    page.title = "Basics";
    page.panels = {{{16, 16, kWidth - 32, 188}, "RangeKnob"}, {{16, 216, 472, kHeight - 232}, "Slider"},
                   {{496, 216, kWidth - 512, kHeight - 232}, "XYPad"}};

    const auto knob = [&](int i, const char *name) -> RangeKnob & {
        auto &k = page.add<RangeKnob>({32 + 112. * i, 42, 104, 162});
        k.label = name;
        return k;
    };
    auto &gain = knob(0, "GAIN");
    number(gain.value, -60, 12, -8, 1, " dB");
    number(knob(1, "PAN").value, -100, 100, 35, 0, "");
    auto &cutoff = knob(2, "CUTOFF");
    number(cutoff.value, 20, 20000, 1200, 0, " Hz");
    cutoff.value.range.scale = DisplayScale::Logarithmic;
    auto &depth = knob(3, "DEPTH");
    number(depth.value, 0, 100, 62, 0, " %");
    depth.hasSpread = true;
    depth.setSpread(0.18);

    const auto slider = [&](int i, const char *name) -> Slider & {
        auto &s = page.add<Slider>({32, 244 + 58. * i, 440, 40});
        s.label = name;
        return s;
    };
    auto &opacity = slider(0, "OPACITY");
    number(opacity.value, 0, 100, 72, 0, " %");
    number(slider(1, "BALANCE").value, -1, 1, -0.4, 2, "");
    auto &speed = slider(2, "SPEED");
    number(speed.value, 0, 4, 1, 2, " \xC3\x97");
    speed.ticks = 4;
    speed.snaps = {1, 2};
    auto &frequency = slider(3, "FREQUENCY");
    number(frequency.value, 20, 20000, 440, 0, " Hz");
    frequency.value.range.scale = DisplayScale::Logarithmic;

    auto &pad = page.add<XYPad>({508, 244, 220, 240});
    pad.label = "POSITION";
    number(pad.x, 0, 1, 0.68, 3, "");
    number(pad.y, 0, 1, 0.61, 3, "");

    page.source = [&gain, &opacity, &pad](double s, bool live) {
        if (!live) return;
        if (!gain.isEditing()) gain.value.setValue(gain.value.fromTravel(wave(s, 1.1)));
        if (!opacity.isEditing()) opacity.value.setValue(opacity.value.fromTravel(wave(s, 0.7)));
        if (!pad.isEditing()) {
            pad.x.setValue(wave(s, 0.9));
            pad.y.setValue(wave(s, 1.3));
        }
    };
    return page;
}

// The widgets of one number on OSCQontrol's pages
Page values()
{
    Page page;
    page.title = "Values";
    page.panels = {{{16, 16, 360, 248}, "Faders"},          {{384, 16, 360, 248}, "Encoder and number"},
                   {{16, 276, 360, 228}, "Meters and graph"}, {{384, 276, 360, 228}, "Readout and LED"}};

    const auto fader = [&](Rect r, const char *name, Fader::Style style, bool vertical, double v) -> Fader & {
        auto &f = page.add<Fader>(r);
        f.label = name;
        f.style = style;
        f.vertical = vertical;
        number(f.value, 0, 1, v, 2, "");
        f.value.setStep(0.01);
        return f;
    };
    fader({32, 44, 200, 56}, "FADER", Fader::Style::Slab, false, 0.64);
    fader({32, 112, 200, 56}, "SLIM", Fader::Style::Slim, false, 0.4);
    fader({32, 180, 200, 72}, "WITH VALUE", Fader::Style::Slab, false, 0.25).showValue = true;
    fader({250, 44, 48, 208}, "VERT.", Fader::Style::Slab, true, 0.7).showValue = true;
    fader({312, 44, 48, 208}, "SLIM", Fader::Style::Slim, true, 0.55);

    auto &encoder = page.add<RangeKnob>({400, 44, 140, 208});
    encoder.label = "ENCODER";
    encoder.valueInside = true;
    encoder.travel = 170;
    number(encoder.value, 0, 100, 68, 0, " %");
    auto &stepper = page.add<Stepper>({552, 90, 176, 70});
    stepper.label = "NUMBER";
    number(stepper.value, 0, 240, 120, 1, "");
    stepper.value.setStep(0.5);

    const auto meter = [&](Rect r, const char *name, bool vertical) -> Meter & {
        auto &m = page.add<Meter>(r);
        m.label = name;
        m.vertical = vertical;
        number(m.value, 0, 1, 0.5, 2, "");
        return m;
    };
    auto &left = meter({32, 304, 36, 184}, "L", true);
    auto &right = meter({76, 304, 36, 184}, "R", true);
    auto &across = meter({128, 304, 232, 44}, "HORIZONTAL", false);
    auto &graph = page.add<Graph>({128, 360, 232, 128});
    graph.label = "GRAPH";
    number(graph.value, 0, 1, 0.5, 2, "");

    auto &readout = page.add<Readout>({400, 304, 200, 72});
    readout.label = "READOUT";
    number(readout.value, -60, 12, -12.4, 1, " dB");
    auto &word = page.add<Readout>({400, 396, 200, 72});
    word.label = "CHOICE";
    word.text = "Triangle";
    auto &on = page.add<Led>({616, 304, 48, 72});
    on.label = "ON";
    on.value.setValue(1);
    auto &off = page.add<Led>({672, 304, 48, 72});
    off.label = "OFF";
    auto &flash = page.add<Led>({616, 396, 104, 72});
    flash.label = "SIGNAL";

    page.source = [&left, &right, &across, &graph, &flash, beat = -1L](double s, bool) mutable {
        left.value.setValue(wave(s, 7.1) * wave(s, 1.3) + 0.05);
        right.value.setValue(wave(s, 6.3) * wave(s, 1.7) + 0.05);
        across.value.setValue(wave(s, 2.9));
        graph.value.setValue(wave(s, 2.2) * 0.7 + wave(s, 5.3) * 0.3);
        if (const long now = static_cast<long>(s * 1.5); now != beat) {
            beat = now;
            flash.flash();
        }
    };
    return page;
}

// Switches, choices, buttons and words
Page choices()
{
    Page page;
    page.title = "Choices";
    page.panels = {{{16, 16, 360, 248}, "Switches and buttons"}, {{384, 16, 360, 248}, "Choices"},
                   {{16, 276, 728, 228}, "Text"}};

    const auto toggle = [&](Rect r, const char *name, double v) {
        auto &t = page.add<Toggle>(r);
        t.label = name;
        number(t.value, 0, 1, v, 0, "");
    };
    toggle({32, 44, 156, 64}, "SWITCH", 1);
    toggle({204, 44, 156, 64}, "SWITCH", 0);
    const auto button = [&](Rect r, const char *name, bool tap) {
        auto &b = page.add<PushButton>(r);
        b.label = name;
        b.tap = tap;
        number(b.value, 0, 1, 0, 0, "");
    };
    button({32, 128, 156, 120}, "HOLD", false);
    button({204, 128, 156, 120}, "TAP", true);

    const auto buttons = [&](Rect r, const char *name, std::vector<std::string> names, int chosen) {
        auto &c = page.add<ChoiceButtons>(r);
        c.label = name;
        number(c.value, 0, static_cast<double>(names.size() - 1), chosen, 0, "");
        c.choices = std::move(names);
    };
    buttons({400, 44, 328, 64}, "BUTTONS", {"Sine", "Tri", "Saw", "Square"}, 1);
    buttons({400, 116, 328, 94}, "TWO ROWS",
            {"Normal", "Add", "Multiply", "Screen", "Overlay", "Darken", "Lighten", "Difference"}, 3);
    auto &menu = page.add<ChoiceMenu>({400, 216, 328, 40});
    menu.label.clear();
    menu.choices = {"Linear", "Ease in", "Ease out"};
    number(menu.value, 0, 2, 0, 0, "");
    menu.onRequest = [&menu](Request) { menu.choose((menu.selected() + 1) % 3); }; // no sheet here: the next one

    auto &field = page.add<TextBox>({32, 304, 696, 90});
    field.label = "FIELD";
    field.text = "Click to type. A field wraps its words on as many as three lines.";
    auto &words = page.add<TextBox>({32, 410, 696, 80});
    words.label = "READOUT";
    words.field = false;
    words.text = "layer.1 / opacity";
    return page;
}

// The widgets played with several fingers or several numbers
Page multi()
{
    Page page;
    page.title = "Multi";
    page.panels = {{{16, 16, 240, 248}, "Balls"}, {{264, 16, 240, 248}, "Multi-slider"}, {{512, 16, 232, 248}, "Color"},
                   {{16, 276, 360, 228}, "Envelope"}, {{384, 276, 360, 228}, "Curve"}};

    auto &balls = page.add<PointsPad>({32, 44, 208, 204});
    balls.balls.resize(4);
    const double at[4][2] = {{0.25, 0.7}, {0.7, 0.8}, {0.4, 0.3}, {0.75, 0.35}};
    for (std::size_t i = 0; i < 4; ++i) {
        balls.balls[i].x = at[i][0];
        balls.balls[i].y = at[i][1];
    }
    auto &bars = page.add<MultiSlider>({280, 44, 208, 204});
    bars.values = {0.2, 0.45, 0.7, 0.9, 0.75, 0.5, 0.35, 0.6};

    auto &swatch = page.add<ColorSwatch>({528, 44, 200, 34});
    swatch.value = {0.83, 0.42, 1};
    auto &picker = page.add<ColorPicker>({528, 90, 200, 160});
    picker.setValue(swatch.value);
    picker.onEdit = [&swatch, &picker](Edit) { swatch.value = picker.value(); };
    swatch.onRequest = [&picker](Request) { picker.focused = true; }; // the sheet is already here

    page.add<AdsrEditor>({32, 304, 328, 184});
    auto &curve = page.add<CurveEditor>({400, 304, 328, 142});
    const double keys[4][3] = {{0, 0, pxs::core::timeline::kBezier}, {0.4, 0.75, pxs::core::timeline::kBezier},
                               {0.65, 0.45, pxs::core::timeline::kHold}, {1, 1, 0}};
    curve.keys.assign(4, {});
    for (std::size_t i = 0; i < 4; ++i) {
        curve.keys[i].t = keys[i][0];
        curve.keys[i].v = keys[i][1];
        curve.keys[i].curve = static_cast<int>(keys[i][2]);
    }
    curve.press(curve.at(1)); // selected, so that its curve can be changed at once
    curve.release();
    auto &shape = page.add<ChoiceMenu>({400, 456, 328, 34});
    shape.choices = {"Linear", "Ease in", "Ease out", "In-out", "Cubic in", "Cubic out", "Bezier", "Hold"};
    number(shape.value, 0, 7, 6, 0, "");
    // here a press takes the next one; a host shows its menu
    shape.onRequest = [&shape](Request) { shape.choose((shape.selected() + 1) % 8); };
    shape.onEdit = [&shape, &curve](Edit e) {
        if (e != Edit::End) return;
        const int i = shape.selected();
        curve.setCurve(i == 6 ? pxs::core::timeline::kBezier : i == 7 ? pxs::core::timeline::kHold : i);
    };
    curve.onEdit = [&shape, &curve](Edit) {
        if (curve.selected() < 0 || static_cast<std::size_t>(curve.selected()) >= curve.keys.size()) return;
        const int c = curve.keys[static_cast<std::size_t>(curve.selected())].curve;
        shape.value.setValue(c == pxs::core::timeline::kBezier ? 6 : c == pxs::core::timeline::kHold ? 7 : c);
    };
    return page;
}

// What a show is run with
Page control()
{
    Page page;
    page.title = "Control";
    page.panels = {{{16, 16, 360, 248}, "Ranges"}, {{384, 16, 360, 248}, "Angle and jog wheel"},
                   {{16, 276, 360, 228}, "Springs"}, {{384, 276, 360, 228}, "Tempo and safety"}};

    const auto range = [&](Rect r, const char *name, double lo, double hi, const char *suffix) -> RangeSlider & {
        auto &s = page.add<RangeSlider>(r);
        s.label = name;
        s.setRange(0, 100);
        for (Number *n : {&s.low, &s.high}) {
            n->decimals = 0;
            n->suffix = suffix;
        }
        s.set(lo, hi);
        return s;
    };
    range({32, 48, 268, 52}, "DIMMER LIMITS", 20, 80, " %");
    range({32, 120, 268, 52}, "TEN APART", 40, 55, " %").minSpan = 10;
    auto &band = range({32, 192, 268, 52}, "BAND", 20, 20000, " Hz");
    band.setRange(20, 20000);
    band.low.range.scale = band.high.range.scale = DisplayScale::Logarithmic;
    band.set(120, 4000);
    range({316, 48, 44, 200}, "", 30, 70, "").vertical = true;

    auto &angle = page.add<AngleDial>({400, 44, 156, 208});
    angle.label = "PAN";
    angle.value.setValue(135);
    auto &jog = page.add<JogWheel>({572, 44, 156, 208});
    jog.label = "JOG";

    auto &bend = page.add<Fader>({32, 304, 52, 184});
    bend.label = "BEND";
    bend.vertical = bend.spring = true;
    number(bend.value, -1, 1, 0, 2, "");
    auto &speed = page.add<Fader>({100, 304, 100, 60});
    speed.label = "NUDGE";
    speed.spring = true;
    number(speed.value, -1, 1, 0, 2, "");
    auto &stick = page.add<XYPad>({212, 304, 148, 184});
    stick.label = "STICK";
    stick.round = stick.spring = true;
    stick.swing = pxs::core::physics::swinging(0.6);
    for (Number *n : {&stick.x, &stick.y}) number(*n, -1, 1, 0, 2, "");
    auto &disc = page.add<XYPad>({100, 380, 100, 108});
    disc.round = true;
    for (Number *n : {&disc.x, &disc.y}) number(*n, -1, 1, 0.4, 2, "");

    page.add<TapTempo>({400, 304, 328, 84}).label = "TEMPO";
    auto &blackout = page.add<HoldButton>({400, 408, 156, 80});
    blackout.label = "HOLD: BLACKOUT";
    blackout.accent = Color::rgb(0xff5a4d);
    auto &reset = page.add<HoldButton>({572, 408, 156, 80});
    reset.label = "HOLD 2 S: RESET";
    reset.seconds = 2;

    page.source = [&band, &angle, &jog](double s, bool live) {
        if (!live) return;
        if (!band.isEditing()) band.set(band.low.fromTravel(0.2 + 0.15 * std::sin(s)), band.high.fromTravel(0.75 + 0.15 * std::sin(s * 1.4)));
        if (!angle.isEditing()) angle.value.setValue(std::fmod(s * 40, 360));
        if (!jog.isEditing()) jog.position = s * 0.2;
    };
    return page;
}

// Steps, pads, keys and colours
Page play()
{
    Page page;
    page.title = "Play";
    page.panels = {{{16, 16, 480, 188}, "Step grid"}, {{504, 16, 240, 188}, "Pads"},
                   {{16, 216, 480, 148}, "Piano"}, {{504, 216, 240, 148}, "One a column"}, {{16, 376, 728, 128}, "Gradient"}};

    auto &steps = page.add<StepGrid>({32, 44, 448, 148});
    const char *const rows[4] = {"x...x...x...x...", "....x.......x..x", "x.x.x.x.x.x.x.x.", "......x....x...."};
    for (std::size_t r = 0; r < 4; ++r)
        for (std::size_t c = 0; c < 16; ++c) steps.set(r, c, rows[r][c] == 'x');
    auto &pads = page.add<PadGrid>({520, 44, 208, 148});
    pads.rows = 3;
    pads.columns = 3;
    pads.velocity = true;
    pads.names = {"Intro", "Verse", "Drop", "Wash", "Strobe", "Blind", "Smoke", "Laser"};
    auto &piano = page.add<Piano>({32, 244, 448, 108});
    piano.velocity = true;
    auto &melody = page.add<StepGrid>({520, 244, 208, 108});
    melody.resize(5, 8);
    melody.single = true;
    for (std::size_t c = 0; c < 8; ++c) melody.set((c * 3) % 5, c, true);
    auto &gradient = page.add<GradientEditor>({32, 404, 696, 88});
    gradient.setStops({{0, {0.07, 0.05, 0.25}}, {0.35, {0.75, 0.1, 0.45}}, {0.7, {1, 0.55, 0.15}}, {1, {1, 0.95, 0.7}}});
    // no sheet here: the next hue
    gradient.onRequest = [&gradient, hue = 0.](Request) mutable { gradient.choose(toRgb({hue = std::fmod(hue + 0.17, 1.), 0.8, 1})); };

    page.source = [&steps, &melody](double s, bool) {
        steps.playhead = static_cast<int>(std::fmod(s * 8, 16));
        melody.playhead = static_cast<int>(std::fmod(s * 4, 8));
    };
    return page;
}

} // namespace

std::vector<Page> makePages()
{
    std::vector<Page> pages;
    pages.push_back(basics());
    pages.push_back(values());
    pages.push_back(choices());
    pages.push_back(multi());
    pages.push_back(control());
    pages.push_back(play());
    return pages;
}
