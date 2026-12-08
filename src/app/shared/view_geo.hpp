// app/shared/view_geo.hpp: where the picture sits inside the canvas: the layout numbers, ViewGeo and the view math
//
// Plain data and arithmetic: no painting, no controller. EditorController
// computes ViewGeo (through viewGeometry) and keeps the scroll state; the
// scrollbar painter (app/canvas/canvas_view.hpp) and the canvas read it. The
// free functions below are the view's math (geometry, scroll clamp, picture
// origin, zoom anchor, scrollbar hit test and thumb drag); they take numbers and
// return numbers, so they can be unit-tested without an App.
#pragma once

#include <algorithm> // std::max, std::clamp
#include <cmath>     // std::round

#include "liteui.hpp" // kScrollbarThickness

// ---- The canvas view: where the picture sits inside the canvas ----
// The picture is state.editor.docWidth() x docHeight() image pixels shown at
// state.editor.view.zoom logical units per pixel, with kViewPad of margin all round. If it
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

// A point or an offset in the canvas (or, for viewPictureAt, in the picture).
struct ViewXY {
  float x = 0, y = 0;
};

// The view's state (zoom, pan, scrollbar presses and drags) is
// EditorController (viewGeo, viewOrigin, viewLocal, setZoom, zoomAbout, setDpr,
// viewBarPress, viewPanBegin, viewDragTo); it calls the functions below.

// Geometry of a docW x docH picture shown at `zoom` in a viewW x viewH canvas
// (scroll offsets are not part of it; see viewClampScroll).
inline ViewGeo viewGeometry(float docW, float docH, float zoom, float viewW,
                            float viewH) {
  ViewGeo g;
  g.W = docW * zoom;
  g.H = docH * zoom;
  g.cw = g.W + 2.0f * kViewPad;
  g.ch = g.H + 2.0f * kViewPad;
  g.hbar = g.cw > viewW + 0.5f;
  g.vbar = g.ch > viewH + 0.5f;
  g.maxX = std::max(0.0f, g.cw - viewW);
  g.maxY = std::max(0.0f, g.ch - viewH);
  g.baseX = g.hbar ? kViewPad : (viewW - g.W) / 2.0f;
  g.baseY = g.vbar ? kViewPad : (viewH - g.H) / 2.0f;
  return g;
}

// Scroll offsets forced into [0, max] on each axis.
inline ViewXY viewClampScroll(const ViewGeo &g, float scrollX, float scrollY) {
  return {std::clamp(scrollX, 0.0f, g.maxX), std::clamp(scrollY, 0.0f, g.maxY)};
}

// The picture's top-left corner in canvas coordinates, on a whole device pixel
// (`dpr` device pixels per logical unit) so a 100% picture is drawn pixel-exact
// at any display scale.
inline ViewXY viewOriginPx(const ViewGeo &g, float scrollX, float scrollY,
                           float dpr) {
  return {std::round((g.baseX - scrollX) * dpr) / dpr,
          std::round((g.baseY - scrollY) * dpr) / dpr};
}

// The picture-pixel point under canvas position (ax, ay) at the current scroll.
inline ViewXY viewPictureAt(const ViewGeo &g, float scrollX, float scrollY,
                            float zoom, float ax, float ay) {
  return {(ax - (g.baseX - scrollX)) / zoom, (ay - (g.baseY - scrollY)) / zoom};
}

// The scroll that puts picture-pixel point (ix, iy) under canvas position
// (ax, ay): `g` is the geometry at the NEW zoom (not yet clamped).
inline ViewXY viewScrollKeeping(const ViewGeo &g, float ix, float iy,
                                float zoom, float ax, float ay) {
  return {g.baseX + ix * zoom - ax, g.baseY + iy * zoom - ay};
}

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

// The canvas area left for the picture once the scrollbars take their strips:
// x = width, y = height.
inline ViewXY viewBarAvail(const ViewGeo &g, float viewW, float viewH) {
  return {viewW - (g.vbar ? kViewBar : 0.0f),
          viewH - (g.hbar ? kViewBar : 0.0f)};
}

// What a press on the canvas at (x, y) landed on, as far as the scrollbars go:
// a thumb (starts a drag), a track on either side of it (pages the view by one
// avail width / height), or neither.
enum class ViewBarHit { None, VThumb, VPageUp, VPageDown, HThumb, HPageLeft,
                        HPageRight };

inline ViewBarHit viewBarHit(const ViewGeo &g, float viewW, float viewH,
                             float scrollX, float scrollY, float x, float y) {
  const ViewXY avail = viewBarAvail(g, viewW, viewH);
  if (g.vbar && x >= viewW - kViewBar && y < avail.y) {
    const ViewThumb t = viewThumb(avail.y, g.ch, scrollY, g.maxY);
    if (y >= t.pos && y <= t.pos + t.len)
      return ViewBarHit::VThumb;
    return y < t.pos ? ViewBarHit::VPageUp : ViewBarHit::VPageDown;
  }
  if (g.hbar && y >= viewH - kViewBar && x < avail.x) {
    const ViewThumb t = viewThumb(avail.x, g.cw, scrollX, g.maxX);
    if (x >= t.pos && x <= t.pos + t.len)
      return ViewBarHit::HThumb;
    return x < t.pos ? ViewBarHit::HPageLeft : ViewBarHit::HPageRight;
  }
  return ViewBarHit::None;
}

// The scroll an axis gets while its thumb is dragged by `delta` screen units
// since the press (the scroll then was `dragScroll`). `track` is that axis's
// avail length, `content` its padded size. When the thumb fills the track
// there is nothing to drag and the current scroll stays.
inline float viewThumbDragScroll(float track, float content, float scroll,
                                 float maxScroll, float dragScroll,
                                 float delta) {
  const ViewThumb t = viewThumb(track, content, scroll, maxScroll);
  const float range = track - t.len;
  return range > 0 ? dragScroll + delta / range * maxScroll : scroll;
}
