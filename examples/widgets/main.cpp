// The widget gallery of pxs::ui, with SDL3 for the window and cairo for the pixels.
//   pxs_example_widgets                     the window
//   pxs_example_widgets --png out.png       the same page written to an image, no window
//       [--scale 2] [--light] [--disabled]
#include "cairo_painter.h"

#include <pxs/ui/controls.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace pxs::ui;
using pxs::core::tree::DisplayScale;

namespace {

constexpr int kWidth = 760, kHeight = 520;

struct Gallery {
    std::vector<RangeKnob> knobs = std::vector<RangeKnob>(4);
    std::vector<Slider> sliders = std::vector<Slider>(4);
    XYPad pad;
    std::vector<Control *> controls;
    bool light = false, disabled = false, readOnly = false, external = false;
    std::string typed; // the value being typed into `typing`
    Control *typing = nullptr;
    DrawList list; // kept: its capacity serves the next frame

    Gallery()
    {
        const auto number = [](Number &n, double lo, double hi, double v, int decimals, const char *suffix) {
            n.setRange(lo, hi);
            n.defaultValue = v;
            n.setValue(v);
            n.decimals = decimals;
            n.suffix = suffix;
        };
        const char *knobNames[] = {"GAIN", "PAN", "CUTOFF", "DEPTH"};
        number(knobs[0].value, -60, 12, -8, 1, " dB");
        number(knobs[1].value, -100, 100, 35, 0, "");
        number(knobs[2].value, 20, 20000, 1200, 0, " Hz");
        knobs[2].value.range.scale = DisplayScale::Logarithmic;
        number(knobs[3].value, 0, 100, 62, 0, " %");
        knobs[3].hasSpread = true;
        knobs[3].setSpread(0.18);
        for (std::size_t i = 0; i < knobs.size(); ++i) {
            knobs[i].label = knobNames[i];
            knobs[i].setBounds({32 + 112. * static_cast<double>(i), 42, 104, 162});
        }

        const char *sliderNames[] = {"OPACITY", "BALANCE", "SPEED", "FREQUENCY"};
        number(sliders[0].value, 0, 100, 72, 0, " %");
        number(sliders[1].value, -1, 1, -0.4, 2, "");
        number(sliders[2].value, 0, 4, 1, 2, " \xC3\x97");
        number(sliders[3].value, 20, 20000, 440, 0, " Hz");
        sliders[2].ticks = 4;
        sliders[2].snaps = {1, 2};
        sliders[3].value.range.scale = DisplayScale::Logarithmic;
        for (std::size_t i = 0; i < sliders.size(); ++i) {
            sliders[i].label = sliderNames[i];
            sliders[i].setBounds({32, 244 + 58. * static_cast<double>(i), 440, 40});
        }

        pad.label = "POSITION";
        number(pad.x, 0, 1, 0.68, 3, "");
        number(pad.y, 0, 1, 0.61, 3, "");
        pad.setBounds({508, 244, 220, 240});

        for (auto &k : knobs) controls.push_back(&k);
        for (auto &s : sliders) controls.push_back(&s);
        controls.push_back(&pad);
    }

    // Told as soon as they change: events already queued must find the new state
    void applyFlags()
    {
        for (Control *c : controls) {
            c->enabled = !disabled;
            c->readOnly = readOnly;
        }
    }

    // What a show would do: values written from outside while the hand may be on them
    void animate(double seconds)
    {
        const auto wave = [seconds](double rate) { return 0.5 + 0.45 * std::sin(seconds * rate); };
        if (!knobs[0].isEditing()) knobs[0].value.setValue(knobs[0].value.fromTravel(wave(1.1)));
        if (!sliders[0].isEditing()) sliders[0].value.setValue(sliders[0].value.fromTravel(wave(0.7)));
        if (!pad.isEditing()) {
            pad.x.setValue(wave(0.9));
            pad.y.setValue(wave(1.3));
        }
    }

    void paint(cairo_t *cr)
    {
        const Theme theme = light ? porcelain() : graphite();
        list.clear();
        list.fillRect({0, 0, kWidth, kHeight}, 0, theme.window);
        const auto panel = [&](Rect r, const char *title) {
            list.fillRect(r, theme.radius + 4, theme.base);
            list.strokeRect(r.inset(0.5), theme.radius + 4, 1, theme.light.mix(theme.midlight, 0.5).alpha(0.7));
            list.text({r.x + 16, r.y + 8, r.w, 16}, title, theme.caption, theme.muted, Align::Left, Weight::Bold);
        };
        panel({16, 16, kWidth - 32, 188}, "RangeKnob");
        panel({16, 216, 472, kHeight - 232}, "Slider");
        panel({496, 216, kWidth - 512, kHeight - 232}, "XYPad");
        for (const Control *c : controls) c->paint(theme, list);
        const char *help[] = {"Drag: change   Shift: fine", "Alt + drag: spread", "Double-click: reset", "Click a value: type it",
                              "Escape: cancel   Tab: next", "T theme   D disabled", "R read-only   E live source"};
        for (int i = 0; i < 7; ++i)
            list.text({496, 48 + 20. * i, 232, 18}, help[i], theme.caption, theme.muted, Align::Right);
        if (typing) {
            const Rect r = typing->textRect();
            list.fillRect(r, 6, theme.dark);
            list.strokeRect(r, 6, 1.5, theme.accent);
            list.text(r, typed + "|", theme.body - 1, theme.text);
        }
        paintWithCairo(cr, list);
    }

    void commit()
    {
        if (typing) typing->commitText(typed);
        typing = nullptr;
    }

    Control *at(Point p)
    {
        for (Control *c : controls)
            if (c->bounds().contains(p)) return c;
        return nullptr;
    }
};

int writePng(Gallery &g, const char *path, double scale)
{
    cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, static_cast<int>(kWidth * scale),
                                                          static_cast<int>(kHeight * scale));
    cairo_t *cr = cairo_create(surface);
    cairo_scale(cr, scale, scale);
    g.paint(cr);
    const cairo_status_t status = cairo_surface_write_to_png(surface, path);
    cairo_destroy(cr);
    cairo_surface_destroy(surface);
    if (status != CAIRO_STATUS_SUCCESS) std::fprintf(stderr, "%s: %s\n", path, cairo_status_to_string(status));
    return status == CAIRO_STATUS_SUCCESS ? 0 : 1;
}

Modifiers modifiers()
{
    const SDL_Keymod m = SDL_GetModState();
    return {(m & SDL_KMOD_SHIFT) != 0, (m & SDL_KMOD_ALT) != 0};
}

} // namespace

int main(int argc, char **argv)
{
    Gallery g;
    const char *png = nullptr;
    double scale = 1;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = std::clamp(std::atof(argv[++i]), 0.5, 4.);
        else if (!std::strcmp(argv[i], "--light")) g.light = true;
        else if (!std::strcmp(argv[i], "--disabled")) g.disabled = true;
        else {
            std::fprintf(stderr, "usage: %s [--png file [--scale n]] [--light] [--disabled]\n", argv[0]);
            return 2;
        }
    }
    g.applyFlags();
    if (png) return writePng(g, png, scale);

    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !SDL_CreateWindowAndRenderer("pxs widgets", kWidth, kHeight, SDL_WINDOW_HIGH_PIXEL_DENSITY, &window, &renderer)) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    SDL_StartTextInput(window);

    SDL_Texture *texture = nullptr;
    cairo_surface_t *surface = nullptr;
    Control *active = nullptr, *focus = nullptr;
    bool running = true, dirty = true;

    SDL_Cursor *const cursors[] = {SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT)};
    const auto cursorAt = [&](const Control *c, Point p) { return cursors[c ? static_cast<int>(c->cursor(p)) : 0]; };

    const auto setFocus = [&](Control *c) {
        if (focus) focus->focused = false;
        focus = c;
        if (focus) focus->focused = true;
    };

    while (running) {
        SDL_Event e;
        // Idle until something happens, except while the live source runs. The timeout lets SDL see Ctrl+C.
        bool have = g.external || dirty ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, 200);
        for (; have; have = SDL_PollEvent(&e)) {
            dirty = true;
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                if (e.button.button != SDL_BUTTON_LEFT) break;
                const Point p{e.button.x, e.button.y};
                if (g.typing) g.commit();
                Control *c = g.at(p);
                setFocus(c);
                if (!c) break;
                if (c->cursor(p) == Cursor::Text) {
                    g.typing = c;
                    g.typed.clear();
                } else if (e.button.clicks == 2 && c->doubleClick(p, modifiers())) {
                } else if (c->press(p, modifiers())) {
                    active = c;
                }
                break;
            }
            case SDL_EVENT_MOUSE_MOTION: {
                const Point p{e.motion.x, e.motion.y};
                for (Control *c : g.controls) c->hovered = c == (active ? active : g.at(p));
                if (active) active->move(p, modifiers());
                SDL_SetCursor(cursorAt(active ? active : g.at(p), p));
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT && active) {
                    active->release();
                    active = nullptr;
                }
                break;
            case SDL_EVENT_WINDOW_FOCUS_LOST:
                if (active) active->cancel();
                active = nullptr;
                break;
            case SDL_EVENT_TEXT_INPUT:
                if (g.typing && g.typed.size() < 24)
                    for (const char *t = e.text.text; *t; ++t)
                        if (std::strchr("0123456789.,-+", *t)) g.typed += *t;
                break;
            case SDL_EVENT_KEY_DOWN: {
                const SDL_Keycode k = e.key.key;
                if (g.typing) {
                    if (k == SDLK_RETURN) g.commit();
                    else if (k == SDLK_ESCAPE) g.typing = nullptr;
                    else if (k == SDLK_BACKSPACE && !g.typed.empty()) g.typed.pop_back();
                    break;
                }
                if (k == SDLK_TAB) {
                    const auto n = static_cast<std::ptrdiff_t>(g.controls.size());
                    const auto it = std::find(g.controls.begin(), g.controls.end(), focus);
                    const bool back = modifiers().fine;
                    const std::ptrdiff_t i = it == g.controls.end() ? (back ? n - 1 : 0)
                                                                    : (it - g.controls.begin() + (back ? n - 1 : 1)) % n;
                    setFocus(g.controls[static_cast<std::size_t>(i)]);
                } else if (k == SDLK_T) g.light = !g.light;
                else if (k == SDLK_D || k == SDLK_R) {
                    if (active) active->cancel();
                    active = nullptr;
                    bool &flag = k == SDLK_D ? g.disabled : g.readOnly;
                    flag = !flag;
                    g.applyFlags();
                } else if (k == SDLK_E) g.external = !g.external;
                else if (focus) {
                    const Modifiers m = modifiers();
                    if (k == SDLK_LEFT) focus->key(Key::Left, m);
                    if (k == SDLK_RIGHT) focus->key(Key::Right, m);
                    if (k == SDLK_UP) focus->key(Key::Up, m);
                    if (k == SDLK_DOWN) focus->key(Key::Down, m);
                    if (k == SDLK_HOME) focus->key(Key::Reset, m);
                    if (k == SDLK_ESCAPE && focus->key(Key::Escape, m)) active = nullptr;
                }
                break;
            }
            default: break;
            }
        }
        if (g.external) {
            g.animate(static_cast<double>(SDL_GetTicks()) / 1000.);
            dirty = true;
        }
        if (!running || !dirty) continue;
        dirty = false;

        // cairo draws at the pixels of the screen; SDL shows them one for one
        int pw = 0, ph = 0, ww = 0, wh = 0;
        SDL_GetRenderOutputSize(renderer, &pw, &ph);
        SDL_GetWindowSize(window, &ww, &wh);
        if (pw <= 0 || ph <= 0 || ww <= 0) continue;
        if (!surface || cairo_image_surface_get_width(surface) != pw || cairo_image_surface_get_height(surface) != ph) {
            if (surface) cairo_surface_destroy(surface);
            if (texture) SDL_DestroyTexture(texture);
            surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
            texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, pw, ph);
            if (!texture) break;
            SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_NONE);
        }
        // Mouse events come in window points (left as they are); the drawing is in the same space, scaled to the pixels
        const double density = static_cast<double>(pw) / ww;
        cairo_t *cr = cairo_create(surface);
        cairo_scale(cr, density, density);
        g.paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(surface);
        SDL_UpdateTexture(texture, nullptr, cairo_image_surface_get_data(surface), cairo_image_surface_get_stride(surface));
        SDL_RenderTexture(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
    }

    for (SDL_Cursor *c : cursors) SDL_DestroyCursor(c);
    if (surface) cairo_surface_destroy(surface);
    if (texture) SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
