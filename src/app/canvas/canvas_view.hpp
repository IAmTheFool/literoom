// app/canvas/canvas_view.hpp: where the picture sits inside the canvas: zoom, scroll, scrollbars

#pragma once

#include <algorithm> // std::max, std::clamp
#include <cmath>     // std::round

#include "liteui.hpp"               // CanvasContext, kScrollbarThickness
#include "app/constants/constants.hpp"        // kColorTrack, kColorScrollThumb
#include "app/state/state.hpp"
// ---- The canvas view: where the picture sits inside the canvas ----
// The picture is state.editor.docWidth() x docHeight() image pixels shown at
// state.editor.zoom logical units per pixel, with kViewPad of margin all round. If it
// fits an axis it is centered there; otherwise that axis scrolls.
inline constexpr float kViewPad = 24.0f;
inline constexpr float kViewBar = kScrollbarThickness;
inline constexpr float kViewMinThumb = 24.0f;

struct ViewGeo {
  float W = 0, H = 0;           // picture size on screen
  float cw = 0, ch = 0;         // padded content size
  bool hbar = false, vbar = false;
  float baseX = 0, baseY = 0;   // picture origin in the canvas at scroll 0
  float maxX = 0, maxY = 0;     // largest scroll offset
};

// The view's logic (geometry, zoom, pan, scrollbar presses and drags) is
// EditorController (viewGeo, viewOrigin, viewLocal, setZoom, zoomAbout, setDpr,
// viewBarPress, viewPanBegin, viewDragTo). This header keeps the layout
// numbers, ViewGeo, ViewThumb and the scrollbar painter.

// Scrollbar thumb along a track of length `track`.
struct ViewThumb {
  float pos, len;
};
inline ViewThumb viewThumb(float track, float content, float scroll,
                           float maxScroll) {
  const float len =
      std::clamp(track * track / std::max(1.0f, content), kViewMinThumb, track);
  const float pos = maxScroll > 0 ? scroll / maxScroll * (track - len) : 0.0f;
  return {pos, len};
}

// Paints the scrollbars; `g` is EditorController::viewGeo()'s answer for this
// frame.
inline void paintViewBars(CanvasContext &ctx, const ViewGeo &g) {
  auto &v = state.editor.view;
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
