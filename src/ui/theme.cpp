#include <pxs/ui/theme.h>

namespace pxs::ui {

Theme graphite()
{
    Theme t;
    t.window = Color::rgb(0x191919);
    t.base = Color::rgb(0x242424);
    t.button = Color::rgb(0x303030);
    t.light = Color::rgb(0x474747);
    t.midlight = Color::rgb(0x393939);
    t.dark = Color::rgb(0x131313);
    t.shadow = Color::rgb(0x0d0d0d);
    t.accent = Color::rgb(0x29c7e0);
    t.secondaryAccent = Color::rgb(0xd58d5b);
    t.text = Color::rgb(0xf2f2f2);
    t.muted = Color::rgb(0xbbbbbb);
    return t;
}

Theme porcelain()
{
    Theme t;
    t.window = Color::rgb(0xeceef1);
    t.base = Color::rgb(0xf8f9fa);
    t.button = Color::rgb(0xffffff);
    t.light = Color::rgb(0xffffff);
    t.midlight = Color::rgb(0xdde0e5);
    t.dark = Color::rgb(0xe0e3e8);
    t.shadow = Color::rgb(0x8d97a8);
    t.accent = Color::rgb(0x0b7fd4);
    t.secondaryAccent = Color::rgb(0xc25e1f);
    t.text = Color::rgb(0x1b1f26);
    t.muted = Color::rgb(0x5d6674);
    return t;
}

} // namespace pxs::ui
