// The widget gallery of pxs::ui, with SDL3 for the window and cairo for the pixels.
//   pxs_example_widgets                     the window
//   pxs_example_widgets --png out.png       one page written to an image, no window
//       [--page n] [--scale 2] [--light] [--disabled]
#include "cairo_painter.h"
#include "gallery.h"

#include <pxs/ui/surface.h>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>

using namespace pxs::ui;

namespace {

struct Gallery {
    std::vector<Page> pages = makePages();
    std::size_t page = 0;
    bool light = false, disabled = false, readOnly = false, live = false;
    std::string typed; // the value being typed into `typing`
    Control *typing = nullptr;
    DrawList list; // kept: its capacity serves the next frame

    Page &current() { return pages[page]; }

    // Told as soon as they change: events already queued must find the new state
    void applyFlags()
    {
        for (auto &p : pages)
            for (auto &c : p.controls) {
                c->enabled = !disabled;
                c->readOnly = readOnly;
            }
    }

    // One step of time: the outside source, then what moves by itself. True when something changed.
    bool advance(double seconds, double dt)
    {
        bool changed = live;
        if (current().source) {
            current().source(seconds, live);
            changed = true;
        }
        for (auto &c : current().controls) changed = c->tick(dt) || changed;
        return changed;
    }

    bool animating()
    {
        if (live || current().source) return true;
        return std::any_of(current().controls.begin(), current().controls.end(), [](const auto &c) { return c->animating(); });
    }

    void paint(cairo_t *cr)
    {
        const Theme theme = light ? porcelain() : graphite();
        list.clear();
        list.fillRect({0, 0, kWidth, kHeight}, 0, theme.window);
        for (const auto &[r, title] : current().panels) {
            list.fillRect(r, theme.radius + 4, theme.base);
            list.strokeRect(r.inset(0.5), theme.radius + 4, 1, theme.light.mix(theme.midlight, 0.5).alpha(0.7));
            list.text({r.x + 16, r.y + 8, r.w - 32, 16}, title, theme.caption, theme.muted, Align::Left, Weight::Bold);
        }
        for (const auto &c : current().controls) c->paint(theme, list);
        if (page == 0) {
            const char *help[] = {"Alt + Shift: fine   Shift: fast", "Alt + drag: spread",     "Double-click: reset",
                                  "Click a value: type it",     "Escape: cancel   Tab: next", "T theme   D disabled",
                                  "R read-only   E live source", "1 to 4: pages"};
            for (int i = 0; i < 8; ++i)
                list.text({496, 40 + 19. * i, 232, 18}, help[i], theme.caption, theme.muted, Align::Right);
        }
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

};

int writePng(Gallery &g, const char *path, double scale)
{
    for (int i = 0; i <= 130; ++i) g.advance(i * 0.1, 0.1); // the graph and the meters have a past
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

} // namespace

int main(int argc, char **argv)
{
    Gallery g;
    const char *png = nullptr;
    double scale = 1;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--png") && i + 1 < argc) png = argv[++i];
        else if (!std::strcmp(argv[i], "--scale") && i + 1 < argc) scale = std::clamp(std::atof(argv[++i]), 0.5, 4.);
        else if (!std::strcmp(argv[i], "--page") && i + 1 < argc)
            g.page = static_cast<std::size_t>(std::clamp(std::atoi(argv[++i]), 1, static_cast<int>(g.pages.size())) - 1);
        else if (!std::strcmp(argv[i], "--light")) g.light = true;
        else if (!std::strcmp(argv[i], "--disabled")) g.disabled = true;
        else {
            std::fprintf(stderr, "usage: %s [--png file [--page n] [--scale n]] [--light] [--disabled]\n", argv[0]);
            return 2;
        }
    }
    g.applyFlags();
    if (png) return writePng(g, png, scale);

    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0"); // fingers come as fingers
    if (!SDL_Init(SDL_INIT_VIDEO) ||
        !SDL_CreateWindowAndRenderer("pxs widgets", kWidth, kHeight, SDL_WINDOW_HIGH_PIXEL_DENSITY, &window, &renderer)) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    SDL_StartTextInput(window);

    SDL_Texture *texture = nullptr;
    cairo_surface_t *surface = nullptr;
    std::map<SDL_FingerID, int> fingers;
    Surface surface_;
    bool running = true, dirty = true;
    Uint64 last = SDL_GetTicksNS();

    SDL_Cursor *const cursors[] = {SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER)};

    const auto modifiers = [](int pointer) {
        const SDL_Keymod m = SDL_GetModState();
        return Modifiers{(m & SDL_KMOD_SHIFT) != 0, (m & SDL_KMOD_ALT) != 0, pointer};
    };
    const auto seconds = [] { return static_cast<double>(SDL_GetTicksNS()) / 1e9; };
    const auto wire = [&] {
        surface_.clear();
        for (auto &c : g.current().controls) surface_.add(*c);
    };
    surface_.onType = [&](Control &c) {
        g.typing = &c;
        g.typed.clear();
    };
    const auto showPage = [&](std::size_t page) {
        if (page >= g.pages.size() || page == g.page) return;
        g.typing = nullptr;
        g.page = page;
        wire();
    };
    const auto down = [&](int pointer, Point p, Surface::Device device) {
        if (g.typing) g.commit();
        surface_.down(p, seconds(), device, modifiers(pointer));
    };
    wire();

    while (running) {
        SDL_Event e;
        // Idle until something happens, unless something moves by itself. The timeout lets SDL see Ctrl+C.
        bool have = g.animating() || dirty ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, 200);
        for (; have; have = SDL_PollEvent(&e)) {
            dirty = true;
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) down(0, {e.button.x, e.button.y}, Surface::Device::Mouse);
                break;
            case SDL_EVENT_MOUSE_MOTION: {
                const Point p{e.motion.x, e.motion.y};
                surface_.move(p, modifiers(0));
                surface_.hover(p);
                SDL_SetCursor(cursors[static_cast<int>(surface_.cursor(p))]);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT) surface_.up({e.button.x, e.button.y}, seconds(), modifiers(0));
                break;
            case SDL_EVENT_MOUSE_WHEEL:
                surface_.wheel({e.wheel.mouse_x, e.wheel.mouse_y}, e.wheel.y, modifiers(0));
                break;
            case SDL_EVENT_WINDOW_MOUSE_LEAVE: surface_.leave(); break;
            case SDL_EVENT_FINGER_DOWN:
            case SDL_EVENT_FINGER_MOTION:
            case SDL_EVENT_FINGER_UP:
            case SDL_EVENT_FINGER_CANCELED: {
                int w = 0, h = 0;
                SDL_GetWindowSize(window, &w, &h);
                const Point p{e.tfinger.x * static_cast<float>(w), e.tfinger.y * static_cast<float>(h)};
                if (e.type == SDL_EVENT_FINGER_DOWN) {
                    int pointer = 1;
                    while (std::any_of(fingers.begin(), fingers.end(), [&](const auto &f) { return f.second == pointer; })) ++pointer;
                    fingers[e.tfinger.fingerID] = pointer;
                    down(pointer, p, Surface::Device::Touch);
                } else if (const auto it = fingers.find(e.tfinger.fingerID); it != fingers.end()) {
                    if (e.type == SDL_EVENT_FINGER_MOTION) {
                        surface_.move(p, modifiers(it->second));
                    } else {
                        if (e.type == SDL_EVENT_FINGER_UP)
                            surface_.up(p, seconds(), modifiers(it->second));
                        else
                            surface_.cancel(it->second);
                        fingers.erase(it);
                    }
                }
                break;
            }
            case SDL_EVENT_WINDOW_FOCUS_LOST: surface_.cancelAll(); break;
            case SDL_EVENT_TEXT_INPUT:
                if (g.typing && g.typed.size() < 24) g.typed += e.text.text;
                break;
            case SDL_EVENT_KEY_DOWN: {
                const SDL_Keycode k = e.key.key;
                if (g.typing) {
                    if (k == SDLK_RETURN) g.commit();
                    else if (k == SDLK_ESCAPE) g.typing = nullptr;
                    else if (k == SDLK_BACKSPACE && !g.typed.empty()) {
                        while (!g.typed.empty() && (static_cast<unsigned char>(g.typed.back()) & 0xC0) == 0x80) g.typed.pop_back();
                        if (!g.typed.empty()) g.typed.pop_back();
                    }
                    break;
                }
                if (k >= SDLK_1 && k <= SDLK_9) {
                    showPage(static_cast<std::size_t>(k - SDLK_1));
                } else if (k == SDLK_TAB) {
                    surface_.focusNext(modifiers(0).fine);
                } else if (k == SDLK_T) {
                    g.light = !g.light;
                } else if (k == SDLK_D || k == SDLK_R) {
                    surface_.cancelAll();
                    bool &flag = k == SDLK_D ? g.disabled : g.readOnly;
                    flag = !flag;
                    g.applyFlags();
                } else if (k == SDLK_E) {
                    g.live = !g.live;
                } else {
                    const Modifiers m = modifiers(0);
                    if (k == SDLK_LEFT) surface_.key(Key::Left, m);
                    if (k == SDLK_RIGHT) surface_.key(Key::Right, m);
                    if (k == SDLK_UP) surface_.key(Key::Up, m);
                    if (k == SDLK_DOWN) surface_.key(Key::Down, m);
                    if (k == SDLK_HOME) surface_.key(Key::Reset, m);
                    if ((k == SDLK_RETURN || k == SDLK_SPACE) && !e.key.repeat) surface_.key(Key::Activate, m);
                    if (k == SDLK_ESCAPE) surface_.key(Key::Escape, m);
                }
                break;
            }
            default: break;
            }
        }
        const Uint64 now = SDL_GetTicksNS();
        const double dt = static_cast<double>(now - last) / 1e9;
        last = now;
        if (g.advance(static_cast<double>(now) / 1e9, dt)) dirty = true;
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
