#pragma once
// The pages of the gallery: which widgets, where, and what a show would write into them.
#include <pxs/ui/controls.h>
#include <pxs/ui/values.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

inline constexpr int kWidth = 760, kHeight = 520;

struct Page {
    std::string title;
    std::vector<std::pair<pxs::ui::Rect, std::string>> panels;
    std::vector<std::unique_ptr<pxs::ui::Control>> controls;
    // Writes from outside at `seconds`; `live` is the "E" key: what the hand could be on moves only then
    std::function<void(double seconds, bool live)> source;

    template <typename T> T &add(pxs::ui::Rect bounds)
    {
        auto owned = std::make_unique<T>();
        T &widget = *owned;
        widget.setBounds(bounds);
        controls.push_back(std::move(owned));
        return widget;
    }
};

std::vector<Page> makePages();
