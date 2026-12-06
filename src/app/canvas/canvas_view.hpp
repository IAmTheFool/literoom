// app/canvas/canvas_view.hpp: the scrollbar painter (ViewGeo and the layout numbers are
// in app/shared/view_geo.hpp, which this header includes)

#pragma once

#include <algorithm> // std::max, std::clamp
#include <cmath>     // std::round

#include "liteui.hpp"               // CanvasContext, kScrollbarThickness
#include "app/constants/theme.hpp" // kColorScrollThumb, kColorTrack
#include "app/shared/view_geo.hpp"  // ViewGeo, ViewThumb, viewThumb, kView*
#include "app/state/state.hpp"
// Paints the scrollbars; `g` is EditorController::viewGeo()'s answer for this
// frame.
inline void paintViewBars(const State &state, CanvasContext &ctx, const ViewGeo &g) {
  const auto &v = state.editor.view;
  const float availW = v.w - (g.vbar ? kViewBar : 0.0f);
  const float availH = v.h - (g.hbar ? kViewBar : 0.0f);
  if (g.vbar) {
    const ViewThumb t = viewThumb(availH, g.ch, v.scrollY, g.maxY);
    ctx.setFillColor(kColorTrack);
    ctx.fillRect(v.w - kViewBar, 0, kViewBar, availH);
    ctx.setFillColor(kColorScrollThumb);
    ctx.beginPath();
    ctx.roundRect(v.w - kViewBar + 2, t.pos + 1, kViewBar - 4, t.len - 2, 3);
    ctx.fill();
  }
  if (g.hbar) {
    const ViewThumb t = viewThumb(availW, g.cw, v.scrollX, g.maxX);
    ctx.setFillColor(kColorTrack);
    ctx.fillRect(0, v.h - kViewBar, availW, kViewBar);
    ctx.setFillColor(kColorScrollThumb);
    ctx.beginPath();
    ctx.roundRect(t.pos + 1, v.h - kViewBar + 2, t.len - 2, kViewBar - 4, 3);
    ctx.fill();
  }
  if (g.vbar && g.hbar) {
    ctx.setFillColor(kColorTrack);
    ctx.fillRect(v.w - kViewBar, v.h - kViewBar, kViewBar, kViewBar);
  }
}