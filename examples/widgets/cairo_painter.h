#pragma once
// The demo's adapter: a draw list replayed with cairo.
#include <pxs/ui/draw.h>

#include <cairo.h>

void paintWithCairo(cairo_t *cr, const pxs::ui::DrawList &list);
