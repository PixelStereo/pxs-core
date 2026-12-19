// The widget gallery of pxs::ui, with SDL3 for the window and cairo for the pixels.
//   pxs_example_widgets                     the window
//   pxs_example_widgets --png out.png       one page written to an image, no window
//       [--page n] [--scale 2] [--light] [--disabled]
#include "cairo_painter.h"
#include "gallery.h"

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
            const char *help[] = {"Drag: change   Shift: fine", "Alt + drag: spread",     "Double-click: reset",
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

    Control *at(Point p)
    {
        for (auto &c : current().controls)
            if (c->bounds().contains(p)) return c.get();
        return nullptr;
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
    std::map<int, Control *> held; // pointer -> the control it plays (0: the mouse)
    std::map<SDL_FingerID, int> fingers;
    Control *focus = nullptr;
    bool running = true, dirty = true;
    Uint64 last = SDL_GetTicksNS();

    SDL_Cursor *const cursors[] = {SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE), SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR),
                                   SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_TEXT)};

    const auto modifiers = [](int pointer) {
        const SDL_Keymod m = SDL_GetModState();
        return Modifiers{(m & SDL_KMOD_SHIFT) != 0, (m & SDL_KMOD_ALT) != 0, pointer};
    };
    const auto setFocus = [&](Control *c) {
        if (focus) focus->focused = false;
        focus = c;
        if (focus) focus->focused = true;
    };
    const auto letGo = [&] { // the gestures under way are undone
        for (auto &[pointer, c] : held) c->cancel();
        held.clear();
    };
    const auto down = [&](int pointer, Point p, int clicks) {
        if (g.typing) g.commit();
        Control *c = g.at(p);
        if (pointer == 0) setFocus(c);
        if (!c) return;
        if (c->cursor(p) == Cursor::Text) {
            g.typing = c;
            g.typed.clear();
        } else if (clicks == 2 && c->doubleClick(p, modifiers(pointer))) {
        } else if (c->press(p, modifiers(pointer))) {
            held[pointer] = c;
        }
    };
    const auto moved = [&](int pointer, Point p) {
        if (const auto it = held.find(pointer); it != held.end()) it->second->move(p, modifiers(pointer));
    };
    const auto up = [&](int pointer) {
        if (const auto it = held.find(pointer); it != held.end()) {
            it->second->release(modifiers(pointer));
            held.erase(it);
        }
    };
    const auto showPage = [&](std::size_t page) {
        if (page >= g.pages.size() || page == g.page) return;
        letGo();
        setFocus(nullptr);
        g.typing = nullptr;
        g.page = page;
    };

    while (running) {
        SDL_Event e;
        // Idle until something happens, unless something moves by itself. The timeout lets SDL see Ctrl+C.
        bool have = g.animating() || dirty ? SDL_PollEvent(&e) : SDL_WaitEventTimeout(&e, 200);
        for (; have; have = SDL_PollEvent(&e)) {
            dirty = true;
            switch (e.type) {
            case SDL_EVENT_QUIT: running = false; break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (e.button.button == SDL_BUTTON_LEFT) down(0, {e.button.x, e.button.y}, e.button.clicks);
                break;
            case SDL_EVENT_MOUSE_MOTION: {
                const Point p{e.motion.x, e.motion.y};
                const auto it = held.find(0);
                Control *under = it != held.end() ? it->second : g.at(p);
                for (auto &c : g.current().controls) c->hovered = c.get() == under;
                moved(0, p);
                SDL_SetCursor(cursors[under ? static_cast<int>(under->cursor(p)) : 0]);
                break;
            }
            case SDL_EVENT_MOUSE_BUTTON_UP:
                if (e.button.button == SDL_BUTTON_LEFT) up(0);
                break;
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
                    down(pointer, p, 1);
                } else if (const auto it = fingers.find(e.tfinger.fingerID); it != fingers.end()) {
                    if (e.type == SDL_EVENT_FINGER_MOTION) {
                        moved(it->second, p);
                    } else {
                        up(it->second);
                        fingers.erase(it);
                    }
                }
                break;
            }
            case SDL_EVENT_WINDOW_FOCUS_LOST: letGo(); break;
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
                const auto &controls = g.current().controls;
                if (k >= SDLK_1 && k <= SDLK_9) {
                    showPage(static_cast<std::size_t>(k - SDLK_1));
                } else if (k == SDLK_TAB && !controls.empty()) {
                    const auto n = static_cast<std::ptrdiff_t>(controls.size());
                    const auto it = std::find_if(controls.begin(), controls.end(), [&](const auto &c) { return c.get() == focus; });
                    const bool back = modifiers(0).fine;
                    const std::ptrdiff_t i = it == controls.end() ? (back ? n - 1 : 0)
                                                                  : (it - controls.begin() + (back ? n - 1 : 1)) % n;
                    setFocus(controls[static_cast<std::size_t>(i)].get());
                } else if (k == SDLK_T) {
                    g.light = !g.light;
                } else if (k == SDLK_D || k == SDLK_R) {
                    letGo();
                    bool &flag = k == SDLK_D ? g.disabled : g.readOnly;
                    flag = !flag;
                    g.applyFlags();
                } else if (k == SDLK_E) {
                    g.live = !g.live;
                } else if (focus) {
                    const Modifiers m = modifiers(0);
                    if (k == SDLK_LEFT) focus->key(Key::Left, m);
                    if (k == SDLK_RIGHT) focus->key(Key::Right, m);
                    if (k == SDLK_UP) focus->key(Key::Up, m);
                    if (k == SDLK_DOWN) focus->key(Key::Down, m);
                    if (k == SDLK_HOME) focus->key(Key::Reset, m);
                    if ((k == SDLK_RETURN || k == SDLK_SPACE) && !e.key.repeat) focus->key(Key::Activate, m);
                    if (k == SDLK_ESCAPE && focus->key(Key::Escape, m)) held.erase(0);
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
