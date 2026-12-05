// app/shared/view_geo.hpp: where the picture sits inside the canvas: the layout numbers and ViewGeo
//
// Plain data and arithmetic: no painting, no controller. EditorController
// computes ViewGeo; the scrollbar painter (app/canvas/canvas_view.hpp) and the
// canvas read it.
#pragma once

#include <algorithm> // std::max, std::clamp

#include "liteui.hpp" // kScrollbarThickness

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
