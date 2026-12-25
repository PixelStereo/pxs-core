// pxs-core::ui for a host that is not C++: the controls of a surface, their events queued, their drawing as flat arrays.
#include "internal.h"

#include <pxs/ui/choices.h>
#include <pxs/ui/color.h>
#include <pxs/ui/multi.h>
#include <pxs/ui/play.h>
#include <pxs/ui/surface.h>
#include <pxs/ui/values.h>

#include <deque>
#include <map>

namespace ui = pxs::ui;

namespace {

constexpr std::size_t kMaxKeys = 4096;
constexpr std::size_t kMaxChoices = 4096;
constexpr std::size_t kMaxControls = 4096;
constexpr std::size_t kMaxEvents = 65536; // a host that never reads them loses the oldest

std::uint32_t argb(ui::Color c)
{
    return (std::uint32_t{c.a} << 24U) | (std::uint32_t{c.r} << 16U) | (std::uint32_t{c.g} << 8U) | std::uint32_t{c.b};
}

ui::Color color(std::uint32_t v)
{
    ui::Color c = ui::Color::rgb(v & 0xFFFFFFU);
    c.a = static_cast<std::uint8_t>(v >> 24U);
    return c;
}

// One drawing, its offsets its own: compared as bytes with the last one
struct Drawing {
    std::vector<pxs_ui_command> commands;
    std::vector<pxs_ui_stop> stops;
    std::vector<double> points;
    std::string text;
    std::string key() const
    {
        std::string k;
        const auto add = [&k](const void *data, std::size_t size) {
            k += std::to_string(size) + ':';
            if (size) k.append(static_cast<const char *>(data), size);
        };
        add(commands.data(), commands.size() * sizeof(pxs_ui_command));
        for (const pxs_ui_stop &s : stops) { // field by field: the struct is padded
            add(&s.at, sizeof s.at);
            add(&s.color, sizeof s.color);
        }
        add(points.data(), points.size() * sizeof(double));
        add(text.data(), text.size());
        return k;
    }
};

Drawing encode(const ui::DrawList &list)
{
    Drawing out;
    for (const ui::Command &c : list.commands()) {
        pxs_ui_command d;
        std::memset(&d, 0, sizeof d);
        d.kind = static_cast<int32_t>(c.kind);
        d.paint_kind = static_cast<int32_t>(c.paint.kind);
        d.align = static_cast<int32_t>(c.align);
        d.bold = c.weight == ui::Weight::Bold ? 1 : 0;
        d.whole = c.whole ? 1 : 0;
        d.lines = c.lines;
        d.color_from = argb(c.paint.from);
        d.color_to = argb(c.paint.to);
        d.stop_first = static_cast<uint32_t>(out.stops.size());
        d.stop_count = static_cast<uint32_t>(c.paint.stops.size());
        for (const auto &[at, colour] : c.paint.stops) out.stops.push_back({at, argb(colour)});
        d.point_first = static_cast<uint32_t>(out.points.size() / 2);
        d.point_count = static_cast<uint32_t>(c.points.size());
        for (const ui::Point &p : c.points) out.points.insert(out.points.end(), {p.x, p.y});
        d.text_first = static_cast<uint32_t>(out.text.size());
        d.text_size = static_cast<uint32_t>(c.text.size());
        if (c.kind == ui::Command::Kind::Text) {
            out.text += c.text;
            out.text += '\0';
        }
        d.x = c.rect.x, d.y = c.rect.y, d.w = c.rect.w, d.h = c.rect.h;
        d.center_x = c.center.x, d.center_y = c.center.y;
        d.from_x = c.from.x, d.from_y = c.from.y, d.to_x = c.to.x, d.to_y = c.to.y;
        d.radius = c.radius, d.width = c.width, d.start = c.start, d.sweep = c.sweep, d.size = c.size;
        d.ax = c.paint.a.x, d.ay = c.paint.a.y, d.bx = c.paint.b.x, d.by = c.paint.b.y, d.paint_radius = c.paint.radius;
        out.commands.push_back(d);
    }
    return out;
}

struct Entry {
    int kind = 0;
    std::unique_ptr<ui::Control> control;
    std::string drawn; // the last drawing handed out
};

} // namespace

struct pxs_ui {
    std::map<int, Entry> controls; // by id, which grows: the order they were added. Before the surface: it outlives it
    ui::Surface surface;
    ui::Theme theme = ui::graphite();
    std::deque<pxs_ui_event> events;
    int next = 1;

    Drawing all;
    std::vector<pxs_ui_drawing> drawings;
    pxs_ui_frame frame{};

    void push(int kind, int control, int value = 0, int index = 0)
    {
        if (events.size() >= kMaxEvents) events.pop_front();
        events.push_back({kind, static_cast<uint32_t>(control), value, index});
    }
    Entry *find(int id)
    {
        const auto it = controls.find(id);
        return it == controls.end() ? nullptr : &it->second;
    }
    const Entry *find(int id) const
    {
        const auto it = controls.find(id);
        return it == controls.end() ? nullptr : &it->second;
    }
    int id_of(const ui::Control *c) const
    {
        for (const auto &[id, e] : controls)
            if (e.control.get() == c) return id;
        return 0;
    }
};

namespace {

template <class T> T *as(Entry &e) { return dynamic_cast<T *>(e.control.get()); }
template <class T> const T *as(const Entry &e) { return dynamic_cast<const T *>(e.control.get()); }

// The single number of a control that has one
ui::Number *number(ui::Control &c)
{
    if (auto *w = dynamic_cast<ui::RangeKnob *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Slider *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Fader *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Stepper *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Readout *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Meter *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Graph *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Led *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::Toggle *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::ChoiceButtons *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::ChoiceMenu *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::PushButton *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::AngleDial *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::TapTempo *>(&c)) return &w->value;
    if (auto *w = dynamic_cast<ui::HoldButton *>(&c)) return &w->value;
    return nullptr;
}

std::string *label(ui::Control &c)
{
#define PXS_LABEL(T) \
    if (auto *w = dynamic_cast<ui::T *>(&c)) return &w->label;
    PXS_LABEL(RangeKnob) PXS_LABEL(Slider) PXS_LABEL(Fader) PXS_LABEL(Stepper) PXS_LABEL(Readout) PXS_LABEL(Meter)
    PXS_LABEL(Graph) PXS_LABEL(Led) PXS_LABEL(Toggle) PXS_LABEL(ChoiceButtons) PXS_LABEL(ChoiceMenu) PXS_LABEL(PushButton)
    PXS_LABEL(TextBox) PXS_LABEL(XYPad) PXS_LABEL(PointsPad) PXS_LABEL(MultiSlider) PXS_LABEL(AdsrEditor)
    PXS_LABEL(CurveEditor) PXS_LABEL(ColorSwatch) PXS_LABEL(ColorPicker) PXS_LABEL(Section)
    PXS_LABEL(RangeSlider) PXS_LABEL(AngleDial) PXS_LABEL(JogWheel) PXS_LABEL(StepGrid) PXS_LABEL(Keys) PXS_LABEL(TapTempo)
    PXS_LABEL(HoldButton) PXS_LABEL(GradientEditor)
#undef PXS_LABEL
    return nullptr;
}

std::unique_ptr<ui::Control> make(int kind)
{
    switch (kind) {
    case PXS_UI_KNOB: return std::make_unique<ui::RangeKnob>();
    case PXS_UI_SLIDER: return std::make_unique<ui::Slider>();
    case PXS_UI_FADER: return std::make_unique<ui::Fader>();
    case PXS_UI_STEPPER: return std::make_unique<ui::Stepper>();
    case PXS_UI_READOUT: return std::make_unique<ui::Readout>();
    case PXS_UI_METER: return std::make_unique<ui::Meter>();
    case PXS_UI_GRAPH: return std::make_unique<ui::Graph>();
    case PXS_UI_LED: return std::make_unique<ui::Led>();
    case PXS_UI_TOGGLE: return std::make_unique<ui::Toggle>();
    case PXS_UI_CHOICE_BUTTONS: return std::make_unique<ui::ChoiceButtons>();
    case PXS_UI_CHOICE_MENU: return std::make_unique<ui::ChoiceMenu>();
    case PXS_UI_PUSH_BUTTON: return std::make_unique<ui::PushButton>();
    case PXS_UI_TEXT_BOX: return std::make_unique<ui::TextBox>();
    case PXS_UI_XY_PAD: return std::make_unique<ui::XYPad>();
    case PXS_UI_POINTS_PAD: return std::make_unique<ui::PointsPad>();
    case PXS_UI_MULTI_SLIDER: return std::make_unique<ui::MultiSlider>();
    case PXS_UI_ADSR: return std::make_unique<ui::AdsrEditor>();
    case PXS_UI_CURVE: return std::make_unique<ui::CurveEditor>();
    case PXS_UI_COLOR_SWATCH: return std::make_unique<ui::ColorSwatch>();
    case PXS_UI_COLOR_PICKER: return std::make_unique<ui::ColorPicker>();
    case PXS_UI_SECTION: return std::make_unique<ui::Section>();
    case PXS_UI_FADE_PROGRESS: return std::make_unique<ui::FadeProgress>();
    case PXS_UI_RANGE_SLIDER: return std::make_unique<ui::RangeSlider>();
    case PXS_UI_ANGLE: return std::make_unique<ui::AngleDial>();
    case PXS_UI_JOG: return std::make_unique<ui::JogWheel>();
    case PXS_UI_STEP_GRID: return std::make_unique<ui::StepGrid>();
    case PXS_UI_PADS: return std::make_unique<ui::PadGrid>();
    case PXS_UI_PIANO: return std::make_unique<ui::Piano>();
    case PXS_UI_TAP_TEMPO: return std::make_unique<ui::TapTempo>();
    case PXS_UI_HOLD_BUTTON: return std::make_unique<ui::HoldButton>();
    case PXS_UI_GRADIENT: return std::make_unique<ui::GradientEditor>();
    default: return nullptr;
    }
}

std::vector<double> values(const ui::Control &control)
{
    auto &c = const_cast<ui::Control &>(control); // read only
    if (auto *w = dynamic_cast<ui::RangeKnob *>(&c)) return {w->value.value(), w->spread()};
    if (auto *w = dynamic_cast<ui::XYPad *>(&c)) return {w->x.value(), w->y.value()};
    if (auto *w = dynamic_cast<ui::PointsPad *>(&c)) {
        std::vector<double> out;
        for (const auto &b : w->balls) out.insert(out.end(), {b.x, b.y});
        return out;
    }
    if (auto *w = dynamic_cast<ui::MultiSlider *>(&c)) return w->values;
    if (auto *w = dynamic_cast<ui::AdsrEditor *>(&c)) return {w->values.begin(), w->values.end()};
    if (auto *w = dynamic_cast<ui::ColorSwatch *>(&c)) return {w->value.r, w->value.g, w->value.b};
    if (auto *w = dynamic_cast<ui::ColorPicker *>(&c)) return {w->value().r, w->value().g, w->value().b};
    if (auto *w = dynamic_cast<ui::FadeProgress *>(&c)) return {w->elapsed, w->delay, w->duration};
    if (auto *w = dynamic_cast<ui::RangeSlider *>(&c)) return {w->low.value(), w->high.value()};
    if (auto *w = dynamic_cast<ui::JogWheel *>(&c)) return {w->position};
    if (auto *w = dynamic_cast<ui::StepGrid *>(&c)) {
        std::vector<double> out;
        for (std::size_t r = 0; r < w->rows(); ++r)
            for (std::size_t i = 0; i < w->columns(); ++i) out.push_back(w->on(r, i) ? 1 : 0);
        return out;
    }
    if (auto *w = dynamic_cast<ui::Keys *>(&c)) {
        std::vector<double> out(w->count());
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = w->level(i);
        return out;
    }
    if (auto *w = dynamic_cast<ui::GradientEditor *>(&c)) {
        std::vector<double> out;
        for (const auto &s : w->stops()) out.insert(out.end(), {s.at, s.color.r, s.color.g, s.color.b});
        return out;
    }
    if (ui::Number *n = number(c)) return {n->value()};
    return {};
}

int assign(ui::Control &c, const double *v, std::size_t n)
{
    const auto unit = [](double x) { return std::clamp(x, 0., 1.); };
    if (auto *w = dynamic_cast<ui::RangeKnob *>(&c)) {
        if (n < 1 || n > 2) return PXS_ERR_ARGUMENT;
        w->value.setValue(v[0]);
        if (n == 2) w->setSpread(v[1]);
    } else if (auto *w2 = dynamic_cast<ui::XYPad *>(&c)) {
        if (n != 2) return PXS_ERR_ARGUMENT;
        w2->x.setValue(v[0]);
        w2->y.setValue(v[1]);
    } else if (auto *p = dynamic_cast<ui::PointsPad *>(&c)) {
        if (n % 2 || n / 2 > ui::PointsPad::kMax) return PXS_ERR_ARGUMENT;
        p->balls.resize(n / 2);
        for (std::size_t i = 0; i < n / 2; ++i) p->set(i, v[2 * i], v[2 * i + 1]);
    } else if (auto *m = dynamic_cast<ui::MultiSlider *>(&c)) {
        if (n > ui::MultiSlider::kMax) return PXS_ERR_ARGUMENT;
        m->values.assign(v, v + n);
        for (double &x : m->values) x = std::clamp(x, std::min(m->min, m->max), std::max(m->min, m->max));
    } else if (auto *a = dynamic_cast<ui::AdsrEditor *>(&c)) {
        if (n != 4) return PXS_ERR_ARGUMENT;
        a->values = {std::max(0., v[0]), std::max(0., v[1]), unit(v[2]), std::max(0., v[3])};
    } else if (auto *s = dynamic_cast<ui::ColorSwatch *>(&c)) {
        if (n != 3) return PXS_ERR_ARGUMENT;
        s->value = {unit(v[0]), unit(v[1]), unit(v[2])};
    } else if (auto *k = dynamic_cast<ui::ColorPicker *>(&c)) {
        if (n != 3) return PXS_ERR_ARGUMENT;
        k->setValue({unit(v[0]), unit(v[1]), unit(v[2])});
    } else if (auto *f = dynamic_cast<ui::FadeProgress *>(&c)) {
        if (n != 3) return PXS_ERR_ARGUMENT;
        f->elapsed = v[0];
        f->delay = v[1];
        f->duration = v[2];
    } else if (auto *range = dynamic_cast<ui::RangeSlider *>(&c)) {
        if (n != 2) return PXS_ERR_ARGUMENT;
        range->set(v[0], v[1]);
    } else if (auto *jog = dynamic_cast<ui::JogWheel *>(&c)) {
        if (n != 1) return PXS_ERR_ARGUMENT;
        jog->position = v[0];
    } else if (auto *grid = dynamic_cast<ui::StepGrid *>(&c)) {
        if (n != grid->rows() * grid->columns()) return PXS_ERR_ARGUMENT;
        for (std::size_t i = 0; i < n; ++i) grid->set(i / grid->columns(), i % grid->columns(), v[i] >= 0.5);
    } else if (auto *keys = dynamic_cast<ui::Keys *>(&c)) {
        if (n != keys->count()) return PXS_ERR_ARGUMENT;
        for (std::size_t i = 0; i < n; ++i) keys->set(i, v[i]);
    } else if (auto *gradient = dynamic_cast<ui::GradientEditor *>(&c)) {
        if (n % 4 || n < 8 || n / 4 > ui::GradientEditor::kMax) return PXS_ERR_ARGUMENT;
        std::vector<ui::GradientEditor::Stop> stops;
        for (std::size_t i = 0; i < n; i += 4) stops.push_back({v[i], {unit(v[i + 1]), unit(v[i + 2]), unit(v[i + 3])}});
        gradient->setStops(std::move(stops));
    } else {
        ui::Number *one = number(c);
        if (!one || n != 1) return PXS_ERR_ARGUMENT;
        one->setValue(v[0]);
    }
    return PXS_OK;
}

void setRange(ui::Number &n, const pxs_ui_range &r)
{
    n.setRange(r.min, r.max);
    n.skew = r.skew;
    n.defaultValue = std::clamp(r.default_value, n.range.min, n.range.max);
    n.whole = r.whole != 0;
    n.decimals = std::clamp(static_cast<int>(r.decimals), 0, 12);
    n.suffix = r.suffix ? r.suffix : "";
    n.step = 0;
    if (r.step > 0) n.setStep(r.step);
    n.setValue(n.value());
}

ui::Modifiers modifiers(int mask, int pointer = 0) { return {(mask & PXS_UI_FINE) != 0, (mask & PXS_UI_ALT) != 0, pointer}; }

bool finite(double x, double y) { return std::isfinite(x) && std::isfinite(y); }

} // namespace

// Every entry point that acts on one control
#define PXS_UI_CONTROL(failure)                \
    Entry *e = u ? u->find(control) : nullptr; \
    if (!e) return failure

extern "C" {

pxs_ui *pxs_ui_new(void)
{
    PXS_TRY(nullptr, {
        auto owned = std::make_unique<pxs_ui>();
        pxs_ui *u = owned.get();
        u->surface.onType = [u](ui::Control &c) { u->push(PXS_UI_EVENT_TYPE, u->id_of(&c)); };
        return owned.release();
    })
}

void pxs_ui_free(pxs_ui *u) { delete u; }

int pxs_ui_add(pxs_ui *u, int kind)
{
    if (!u || u->controls.size() >= kMaxControls) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::unique_ptr<ui::Control> owned = make(kind);
        if (!owned) return PXS_ERR_ARGUMENT;
        ui::Control *c = owned.get();
        const int id = u->next++;
        c->onEdit = [u, id, c](ui::Edit edit) {
            const auto *pad = dynamic_cast<const ui::PointsPad *>(c);
            const auto *keys = dynamic_cast<const ui::Keys *>(c);
            u->push(PXS_UI_EVENT_EDIT, id, static_cast<int>(edit), static_cast<int>(pad ? pad->changed() : keys ? keys->changed() : 0));
        };
        c->onHaptic = [u, id](ui::Haptic h) { u->push(PXS_UI_EVENT_HAPTIC, id, static_cast<int>(h)); };
        c->onRequest = [u, id](ui::Request r) { u->push(PXS_UI_EVENT_REQUEST, id, static_cast<int>(r)); };
        if (auto *text = dynamic_cast<ui::TextBox *>(c)) text->onText = [u, id](const std::string &) { u->push(PXS_UI_EVENT_TEXT, id); };
        if (auto *pad = dynamic_cast<ui::PointsPad *>(c))
            pad->onBallUp = [u, id](std::size_t ball) { u->push(PXS_UI_EVENT_BALL_UP, id, 0, static_cast<int>(ball)); };
        u->controls[id] = Entry{kind, std::move(owned), {}};
        u->surface.add(*c);
        return id;
    })
}

int pxs_ui_remove(pxs_ui *u, int control)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    PXS_TRY(PXS_ERR_INTERNAL, {
        u->surface.remove(*e->control);
        u->controls.erase(control);
        u->events.erase(std::remove_if(u->events.begin(), u->events.end(),
                                       [control](const pxs_ui_event &ev) { return ev.control == static_cast<uint32_t>(control); }),
                        u->events.end());
        return PXS_OK;
    })
}

int pxs_ui_set_bounds(pxs_ui *u, int control, double x, double y, double w, double h)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!finite(x, y) || !finite(w, h) || w < 0 || h < 0) return PXS_ERR_ARGUMENT;
    e->control->setBounds({x, y, w, h});
    return PXS_OK;
}

int pxs_ui_set_label(pxs_ui *u, int control, const char *text)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!text) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::string *to = label(*e->control);
        if (!to) return PXS_ERR_REFUSED;
        *to = text;
        return PXS_OK;
    })
}

int pxs_ui_set_choices(pxs_ui *u, int control, const char *const *choices, size_t count)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if ((count && !choices) || count > kMaxChoices) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        std::vector<std::string> list;
        for (size_t i = 0; i < count; ++i) {
            if (!choices[i]) return PXS_ERR_ARGUMENT;
            list.emplace_back(choices[i]);
        }
        const double last = count > 1 ? static_cast<double>(count - 1) : 1.;
        const auto apply = [&list, last](auto &w) {
            w.choices = std::move(list);
            w.value.whole = true;
            w.value.setRange(0, last);
            return PXS_OK;
        };
        if (auto *pads = as<ui::PadGrid>(*e)) {
            pads->names = std::move(list);
            return PXS_OK;
        }
        if (auto *b = as<ui::ChoiceButtons>(*e)) return apply(*b);
        if (auto *m = as<ui::ChoiceMenu>(*e)) return apply(*m);
        return PXS_ERR_REFUSED;
    })
}

int pxs_ui_set_range(pxs_ui *u, int control, size_t index, const pxs_ui_range *range)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!range || !finite(range->min, range->max) || !finite(range->default_value, range->step) || !std::isfinite(range->skew))
        return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (auto *xy = as<ui::XYPad>(*e)) {
            if (index > 1) return PXS_ERR_ARGUMENT;
            setRange(index ? xy->y : xy->x, *range);
        } else if (auto *multi = as<ui::MultiSlider>(*e)) {
            if (index || range->max <= range->min) return PXS_ERR_ARGUMENT;
            multi->min = range->min;
            multi->max = range->max;
            multi->step = range->step;
        } else if (auto *two = as<ui::RangeSlider>(*e)) {
            if (index) return PXS_ERR_ARGUMENT;
            for (ui::Number *n : {&two->low, &two->high}) setRange(*n, *range);
            two->low.defaultValue = two->low.range.min; // the defaults are the ends
            two->high.defaultValue = two->high.range.max;
        } else if (auto *pad = as<ui::PointsPad>(*e)) {
            if (index / 2 >= pad->balls.size() || range->max <= range->min) return PXS_ERR_ARGUMENT;
            auto &ball = pad->balls[index / 2];
            (index % 2 ? ball.minY : ball.minX) = range->min;
            (index % 2 ? ball.maxY : ball.maxX) = range->max;
        } else {
            ui::Number *n = number(*e->control);
            if (!n || index) return PXS_ERR_ARGUMENT;
            setRange(*n, *range);
        }
        return PXS_OK;
    })
}

int pxs_ui_set_values(pxs_ui *u, int control, const double *v, size_t count)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (count && !v) return PXS_ERR_ARGUMENT;
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(v[i])) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return assign(*e->control, v, count); })
}

int pxs_ui_get_values(const pxs_ui *u, int control, double *out, size_t capacity)
{
    const Entry *e = u ? u->find(control) : nullptr;
    if (!e) return PXS_ERR_NOT_FOUND;
    if (capacity && !out) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const std::vector<double> v = values(*e->control);
        std::copy_n(v.begin(), std::min(capacity, v.size()), out);
        return static_cast<int>(v.size());
    })
}

int pxs_ui_set_text(pxs_ui *u, int control, const char *text)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!text) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (auto *box = as<ui::TextBox>(*e))
            box->text = text;
        else if (auto *readout = as<ui::Readout>(*e))
            readout->text = text;
        else
            return PXS_ERR_REFUSED;
        return PXS_OK;
    })
}

char *pxs_ui_text(const pxs_ui *u, int control)
{
    const Entry *e = u ? u->find(control) : nullptr;
    if (!e) return nullptr;
    PXS_TRY(nullptr, {
        std::string s;
        if (const auto *box = as<ui::TextBox>(*e))
            s = box->text;
        else if (const ui::Number *n = number(*e->control))
            s = n->text();
        else
            return nullptr;
        return duplicate(s);
    })
}

int pxs_ui_set_flags(pxs_ui *u, int control, int enabled, int read_only)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    PXS_TRY(PXS_ERR_INTERNAL, {
        e->control->enabled = enabled != 0;
        e->control->readOnly = read_only != 0;
        if (!enabled || read_only) e->control->cancel();
        return PXS_OK;
    })
}

int pxs_ui_set_accent(pxs_ui *u, int control, uint32_t value)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (value)
        e->control->accent = color(value);
    else
        e->control->accent.reset();
    return PXS_OK;
}

int pxs_ui_set_ball_color(pxs_ui *u, int control, size_t ball, uint32_t value)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    auto *pad = as<ui::PointsPad>(*e);
    if (!pad || ball >= pad->balls.size()) return PXS_ERR_ARGUMENT;
    if (value)
        pad->balls[ball].color = color(value);
    else
        pad->balls[ball].color.reset();
    return PXS_OK;
}

int pxs_ui_set_option(pxs_ui *u, int control, int option, double value)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!std::isfinite(value)) return PXS_ERR_ARGUMENT;
    const bool on = value != 0;
    auto *fader = as<ui::Fader>(*e);
    auto *knob = as<ui::RangeKnob>(*e);
    auto *slider = as<ui::Slider>(*e);
    auto *xy = as<ui::XYPad>(*e);
    auto *grid = as<ui::StepGrid>(*e);
    auto *piano = as<ui::Piano>(*e);
    switch (option) {
    case PXS_UI_VERTICAL:
        if (fader) fader->vertical = on;
        else if (auto *meter = as<ui::Meter>(*e)) meter->vertical = on;
        else if (auto *range = as<ui::RangeSlider>(*e)) range->vertical = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_SLIM:
        if (!fader) return PXS_ERR_REFUSED;
        fader->style = on ? ui::Fader::Style::Slim : ui::Fader::Style::Slab;
        break;
    case PXS_UI_SHOW_VALUE:
        if (!fader) return PXS_ERR_REFUSED;
        fader->showValue = on;
        break;
    case PXS_UI_TAP:
        if (auto *button = as<ui::PushButton>(*e)) button->tap = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_SPREAD:
        if (!knob) return PXS_ERR_REFUSED;
        knob->hasSpread = on;
        break;
    case PXS_UI_VALUE_INSIDE:
        if (!knob) return PXS_ERR_REFUSED;
        knob->valueInside = on;
        break;
    case PXS_UI_TRAVEL:
        if (!knob || value <= 0) return PXS_ERR_REFUSED;
        knob->travel = value;
        break;
    case PXS_UI_TICKS:
        if (!slider) return PXS_ERR_REFUSED;
        slider->ticks = static_cast<int>(std::clamp(value, 0., 1000.));
        break;
    case PXS_UI_ORIGIN:
        if (!slider) return PXS_ERR_REFUSED;
        slider->origin = value;
        break;
    case PXS_UI_HORIZONTAL:
        if (auto *multi = as<ui::MultiSlider>(*e)) multi->horizontal = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_SECONDS:
        if (auto *adsr = as<ui::AdsrEditor>(*e)) adsr->seconds = value;
        else if (auto *hold = as<ui::HoldButton>(*e)) hold->seconds = std::max(0., value);
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_FIELD:
        if (auto *box = as<ui::TextBox>(*e)) box->field = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_SPRING:
        if (fader) fader->spring = on;
        else if (xy) xy->spring = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_FOLLOW:
        if (auto *pad = as<ui::PointsPad>(*e)) pad->follow = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_INERTIA:
        if (!xy) return PXS_ERR_REFUSED;
        xy->swing = value > 0 ? pxs::core::physics::swinging(value) : pxs::core::physics::Settings{};
        break;
    case PXS_UI_ROUND:
        if (!xy) return PXS_ERR_REFUSED;
        xy->round = on;
        break;
    case PXS_UI_DETENTS:
        if (auto *jog = as<ui::JogWheel>(*e)) jog->detents = static_cast<int>(std::clamp(value, 0., 1000.));
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_ROWS:
    case PXS_UI_COLUMNS: {
        const bool rows = option == PXS_UI_ROWS;
        const auto n = static_cast<std::size_t>(std::clamp(value, 1., 1000.));
        if (grid) {
            PXS_TRY(PXS_ERR_INTERNAL, {
                grid->resize(rows ? n : grid->rows(), rows ? grid->columns() : n);
                return PXS_OK;
            })
        }
        auto *pads = as<ui::PadGrid>(*e);
        if (!pads) return PXS_ERR_REFUSED;
        PXS_TRY(PXS_ERR_INTERNAL, { pads->cancel(); }) // the keys under the fingers would be others
        (rows ? pads->rows : pads->columns) = std::min(n, ui::PadGrid::kMaxSide);
        break;
    }
    case PXS_UI_PLAYHEAD:
        if (!grid) return PXS_ERR_REFUSED;
        grid->playhead = static_cast<int>(std::clamp(value, -1., 1000.));
        break;
    case PXS_UI_SINGLE:
        if (!grid) return PXS_ERR_REFUSED;
        grid->single = on;
        break;
    case PXS_UI_FIRST_NOTE:
    case PXS_UI_KEYS:
        if (!piano) return PXS_ERR_REFUSED;
        PXS_TRY(PXS_ERR_INTERNAL, { piano->cancel(); })
        if (option == PXS_UI_KEYS) piano->keys = static_cast<std::size_t>(std::clamp(value, 1., 128.));
        else piano->first = static_cast<int>(std::clamp(value, 0., 127.));
        break;
    case PXS_UI_VELOCITY:
        if (auto *keys = as<ui::Keys>(*e)) keys->velocity = on;
        else return PXS_ERR_REFUSED;
        break;
    case PXS_UI_MIN_SPAN:
        if (auto *range = as<ui::RangeSlider>(*e)) range->minSpan = std::max(0., value);
        else return PXS_ERR_REFUSED;
        break;
    default: return PXS_ERR_ARGUMENT;
    }
    return PXS_OK;
}

int pxs_ui_flash(pxs_ui *u, int control)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    auto *led = as<ui::Led>(*e);
    if (!led) return PXS_ERR_REFUSED;
    led->flash();
    return PXS_OK;
}

int pxs_ui_set_keys(pxs_ui *u, int control, const pxs_ui_key *keys, size_t count)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!keys || count < 2 || count > kMaxKeys) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        auto *curve = as<ui::CurveEditor>(*e);
        if (!curve) return PXS_ERR_REFUSED;
        std::vector<core::timeline::Key> list(count);
        for (size_t i = 0; i < count; ++i) {
            const pxs_ui_key &k = keys[i];
            if (!finite(k.t, k.v) || !finite(k.in_dt, k.in_dv) || !finite(k.out_dt, k.out_dv) || (i && k.t < keys[i - 1].t))
                return PXS_ERR_ARGUMENT;
            list[i].t = k.t, list[i].v = k.v, list[i].curve = k.curve;
            list[i].inDt = k.in_dt, list[i].inDv = k.in_dv, list[i].outDt = k.out_dt, list[i].outDv = k.out_dv;
        }
        curve->cancel();
        curve->keys = std::move(list);
        return PXS_OK;
    })
}

int pxs_ui_get_keys(const pxs_ui *u, int control, pxs_ui_key *out, size_t capacity)
{
    const Entry *e = u ? u->find(control) : nullptr;
    if (!e) return PXS_ERR_NOT_FOUND;
    if (capacity && !out) return PXS_ERR_ARGUMENT;
    const auto *curve = as<ui::CurveEditor>(*e);
    if (!curve) return PXS_ERR_REFUSED;
    for (size_t i = 0; i < std::min(capacity, curve->keys.size()); ++i) {
        const core::timeline::Key &k = curve->keys[i];
        out[i] = {k.t, k.v, k.curve, k.inDt, k.inDv, k.outDt, k.outDv};
    }
    return static_cast<int>(curve->keys.size());
}

int pxs_ui_set_curve(pxs_ui *u, int control, int value)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    PXS_TRY(PXS_ERR_INTERNAL, {
        auto *curve = as<ui::CurveEditor>(*e);
        if (!curve) return PXS_ERR_REFUSED;
        return curve->setCurve(value) ? 1 : 0;
    })
}

int pxs_ui_choose(pxs_ui *u, int control, int index)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (auto *b = as<ui::ChoiceButtons>(*e)) return b->choose(index) ? 1 : 0;
        if (auto *m = as<ui::ChoiceMenu>(*e)) return m->choose(index) ? 1 : 0;
        return PXS_ERR_REFUSED;
    })
}

int pxs_ui_get_color(const pxs_ui *u, int control, double out[3])
{
    const Entry *e = u ? u->find(control) : nullptr;
    if (!e) return PXS_ERR_NOT_FOUND;
    if (!out) return PXS_ERR_ARGUMENT;
    ui::Rgb c;
    if (const auto *swatch = as<ui::ColorSwatch>(*e)) c = swatch->value;
    else if (const auto *picker = as<ui::ColorPicker>(*e)) c = picker->value();
    else if (const auto *gradient = as<ui::GradientEditor>(*e)) c = gradient->stops()[static_cast<std::size_t>(gradient->selected())].color;
    else return PXS_ERR_REFUSED;
    out[0] = c.r, out[1] = c.g, out[2] = c.b;
    return PXS_OK;
}

int pxs_ui_choose_color(pxs_ui *u, int control, double r, double g, double b)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!finite(r, g) || !std::isfinite(b)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const ui::Rgb c{std::clamp(r, 0., 1.), std::clamp(g, 0., 1.), std::clamp(b, 0., 1.)};
        if (auto *swatch = as<ui::ColorSwatch>(*e)) return swatch->choose(c) ? 1 : 0;
        if (auto *gradient = as<ui::GradientEditor>(*e)) return gradient->choose(c) ? 1 : 0;
        return PXS_ERR_REFUSED;
    })
}

int pxs_ui_commit_text(pxs_ui *u, int control, const char *text)
{
    PXS_UI_CONTROL(PXS_ERR_NOT_FOUND);
    if (!text) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return e->control->commitText(text) ? 1 : 0; })
}

int pxs_ui_text_rect(const pxs_ui *u, int control, double out[4])
{
    const Entry *e = u ? u->find(control) : nullptr;
    if (!e) return PXS_ERR_NOT_FOUND;
    if (!out) return PXS_ERR_ARGUMENT;
    const ui::Rect r = e->control->textRect();
    out[0] = r.x, out[1] = r.y, out[2] = r.w, out[3] = r.h;
    return PXS_OK;
}

int pxs_ui_down(pxs_ui *u, double x, double y, double seconds, int device, int pointer, int mask)
{
    if (!u || !finite(x, y) || !std::isfinite(seconds)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        const auto kind = device == PXS_UI_TOUCH ? ui::Surface::Device::Touch : ui::Surface::Device::Mouse;
        return u->surface.down({x, y}, seconds, kind, modifiers(mask, pointer)) ? 1 : 0;
    })
}

int pxs_ui_secondary(pxs_ui *u, double x, double y)
{
    if (!u || !finite(x, y)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.secondary({x, y}) ? 1 : 0; })
}

int pxs_ui_move(pxs_ui *u, double x, double y, int pointer, int mask)
{
    if (!u || !finite(x, y)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.move({x, y}, modifiers(mask, pointer)) ? 1 : 0; })
}

int pxs_ui_up(pxs_ui *u, double x, double y, double seconds, int pointer, int mask)
{
    if (!u || !finite(x, y) || !std::isfinite(seconds)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.up({x, y}, seconds, modifiers(mask, pointer)) ? 1 : 0; })
}

int pxs_ui_cancel(pxs_ui *u, int pointer)
{
    if (!u) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        if (pointer < 0)
            u->surface.cancelAll();
        else
            u->surface.cancel(pointer);
        return PXS_OK;
    })
}

int pxs_ui_hover(pxs_ui *u, double x, double y)
{
    if (!u || !finite(x, y)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, {
        u->surface.hover({x, y});
        return PXS_OK;
    })
}

int pxs_ui_leave(pxs_ui *u)
{
    if (!u) return PXS_ERR_ARGUMENT;
    u->surface.leave();
    return PXS_OK;
}

int pxs_ui_wheel(pxs_ui *u, double x, double y, double steps, int mask)
{
    if (!u || !finite(x, y) || !std::isfinite(steps)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.wheel({x, y}, steps, modifiers(mask)) ? 1 : 0; })
}

int pxs_ui_press_key(pxs_ui *u, int key, int mask)
{
    if (!u || key < PXS_UI_LEFT || key > PXS_UI_ACTIVATE) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.key(static_cast<ui::Key>(key), modifiers(mask)) ? 1 : 0; })
}

int pxs_ui_focus_next(pxs_ui *u, int backwards)
{
    if (!u) return PXS_ERR_ARGUMENT;
    u->surface.focusNext(backwards != 0);
    return PXS_OK;
}

int pxs_ui_focus(const pxs_ui *u) { return u && u->surface.focus() ? u->id_of(u->surface.focus()) : 0; }

int pxs_ui_blur(pxs_ui *u)
{
    if (!u) return PXS_ERR_ARGUMENT;
    if (ui::Control *c = u->surface.focus()) c->focused = false;
    return PXS_OK;
}

int pxs_ui_control_at(const pxs_ui *u, double x, double y)
{
    if (!u) return 0;
    const ui::Control *c = u->surface.at({x, y});
    return c ? u->id_of(c) : 0;
}

int pxs_ui_cursor(const pxs_ui *u, double x, double y)
{
    if (!u) return 0;
    PXS_TRY(0, { return static_cast<int>(u->surface.cursor({x, y})); })
}

int pxs_ui_tick(pxs_ui *u, double seconds)
{
    if (!u || !std::isfinite(seconds)) return PXS_ERR_ARGUMENT;
    PXS_TRY(PXS_ERR_INTERNAL, { return u->surface.tick(seconds) ? 1 : 0; })
}

int pxs_ui_animating(const pxs_ui *u) { return u && u->surface.animating() ? 1 : 0; }

int pxs_ui_poll(pxs_ui *u, pxs_ui_event *out)
{
    if (!u || !out) return PXS_ERR_ARGUMENT;
    if (u->events.empty()) return 0;
    *out = u->events.front();
    u->events.pop_front();
    return 1;
}

int pxs_ui_theme_preset(int preset, pxs_ui_theme *out)
{
    if (!out || preset < 0 || preset > 1) return PXS_ERR_ARGUMENT;
    const ui::Theme t = preset ? ui::porcelain() : ui::graphite();
    *out = {argb(t.window), argb(t.base),   argb(t.button),          argb(t.light), argb(t.midlight), argb(t.dark), argb(t.shadow),
            argb(t.accent), argb(t.secondaryAccent), argb(t.text), argb(t.muted), t.radius,         t.caption,    t.body};
    return PXS_OK;
}

int pxs_ui_set_theme(pxs_ui *u, const pxs_ui_theme *t)
{
    if (!u || !t || !finite(t->radius, t->caption) || !std::isfinite(t->body)) return PXS_ERR_ARGUMENT;
    u->theme = {color(t->window), color(t->base),   color(t->button),          color(t->light), color(t->midlight), color(t->dark),
                color(t->shadow), color(t->accent), color(t->secondary_accent), color(t->text),  color(t->muted),    t->radius,
                t->caption,       t->body};
    return PXS_OK;
}

const pxs_ui_frame *pxs_ui_paint(pxs_ui *u, int all)
{
    if (!u) return nullptr;
    PXS_TRY(nullptr, {
        u->all = {};
        u->drawings.clear();
        ui::DrawList list;
        for (auto &[id, e] : u->controls) {
            list.clear();
            e.control->paint(u->theme, list);
            const Drawing d = encode(list);
            std::string key = d.key();
            if (!all && key == e.drawn) continue;
            e.drawn = std::move(key);
            const auto stops = static_cast<uint32_t>(u->all.stops.size());
            const auto points = static_cast<uint32_t>(u->all.points.size() / 2);
            const auto text = static_cast<uint32_t>(u->all.text.size());
            u->drawings.push_back({static_cast<uint32_t>(id), static_cast<uint32_t>(u->all.commands.size()),
                                   static_cast<uint32_t>(d.commands.size())});
            for (pxs_ui_command c : d.commands) {
                c.stop_first += stops;
                c.point_first += points;
                c.text_first += text;
                u->all.commands.push_back(c);
            }
            u->all.stops.insert(u->all.stops.end(), d.stops.begin(), d.stops.end());
            u->all.points.insert(u->all.points.end(), d.points.begin(), d.points.end());
            u->all.text += d.text;
        }
        u->frame = {u->drawings.data(),    u->drawings.size(), u->all.commands.data(), u->all.commands.size(), u->all.stops.data(),
                    u->all.stops.size(),   u->all.points.data(), u->all.points.size() / 2, u->all.text.data(), u->all.text.size()};
        return &u->frame;
    })
}

} // extern "C"
