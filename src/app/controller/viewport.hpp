// app/controller/viewport.hpp: the canvas view of the open picture
//
// Everything that changes `state.editor.view` (zoom, scroll, the scrollbars, the
// pan drag, Before / After) and the 8-bit "Before" copy the compare views draw.
// It works on `state` alone: no worker, no other controller. EditorController
// holds a reference only to reset the zoom when a picture is opened.
//
//   zoom        setZoom, zoomAbout, setDpr, changeView
//   scroll      setViewSize, clampView, viewBarPress, viewPanBegin/DragTo/DragEnd
//   geometry    viewGeo, viewOrigin, viewLocal (what the painters and the tools read)
//   compare     toggleBefore, toggleSplit, splitFromX, refreshBeforeView
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm> // std::clamp, std::max
#include <memory>    // std::make_shared

#include "liteui.hpp" // CanvasImage

#include "engine/render/render_core.hpp" // displayCopy
#include "app/services/display_color.hpp" // displayOutput

#include "app/constants/layout.hpp" // kZoomMin, kZoomMax
#include "app/shared/view_geo.hpp"  // ViewGeo, view* (the view math), kViewPad, kViewBar
#include "app/state/state.hpp"      // State

class Viewport {
public:
  explicit Viewport(State &state) : state_(state) {}

  // A newly opened picture starts at 100% (called by EditorController::adoptDecoded).
  void resetZoomForNewPicture() { applyZoomDev(1.0f); }

  // The canvas was laid out at w x h (every relayout, window resize included).
  void setViewSize(float w, float h) {
    state_.editor.view.w = w;
    state_.editor.view.h = h;
    clampView(); // keep the scroll offsets in range
  }

  // ---------------- Before / After ----------------
  // "Before" is `source`: the picture with its crop and rotation but none of the
  // slider, curve, color or mask edits. Keeping the geometry means the canvas
  // does not change size, so the comparison is pixel for pixel.

  void toggleBefore() {
    if (!state_.editor.chain.image)
      return;
    state_.editor.view.compare = state_.editor.view.compare == CompareMode::Before
                               ? CompareMode::Off
                               : CompareMode::Before;
    state_.editor.invalidate();
  }

  void toggleSplit() {
    if (!state_.editor.chain.image)
      return;
    state_.editor.view.compare = state_.editor.view.compare == CompareMode::Split
                               ? CompareMode::Off
                               : CompareMode::Split;
    state_.editor.invalidate();
  }

  // Dragging in the canvas moves the split line.
  void splitFromX(float localX) {
    const float w = state_.editor.docWidth() * state_.editor.view.zoom;
    if (w <= 0.0f)
      return;
    state_.editor.view.splitPos = std::clamp(localX / w, 0.02f, 0.98f);
    state_.editor.invalidate();
  }

  // ---------------- View: zoom, scroll, scrollbars ----------------
  // The picture is docWidth() x docHeight() pixels shown at `zoom` logical
  // units per pixel, with kViewPad of margin all round. If it fits an axis it is
  // centered there; otherwise that axis scrolls.

  // Geometry of the view; also keeps the scroll offsets inside their range (the
  // picture can change size under us: crop, rotate, a new zoom).
  // Pure: what a painter calls. It does NOT touch the scroll offsets.
  ViewGeo viewGeo() const {
    const View2D &v = state_.editor.view;
    const EditorState &e = state_.editor;
    return viewGeometry(e.docWidth(), e.docHeight(), e.view.zoom, v.w, v.h);
  }

  // viewGeo() after writing the scroll offsets back inside their range. The
  // handlers that move the view call it, and so does the prepare stage once per
  // frame, which is why painting needs no write.
  ViewGeo clampView() {
    View2D &v = state_.editor.view;
    const ViewGeo g = viewGeo();
    const ViewXY s = viewClampScroll(g, v.scrollX, v.scrollY);
    v.scrollX = s.x;
    v.scrollY = s.y;
    return g;
  }

  // The picture's top-left corner in canvas coordinates, on a whole device pixel
  // so a 100% picture is drawn pixel-exact at any display scale.
  void viewOrigin(const ViewGeo &g, float &ox, float &oy) const {
    const View2D &v = state_.editor.view;
    const ViewXY o = viewOriginPx(g, v.scrollX, v.scrollY, state_.editor.view.dpr);
    ox = o.x;
    oy = o.y;
  }

  // Canvas coordinates -> picture-local coordinates (what the crop, mask, picker
  // and readout code take: divide by `zoom` to get picture pixels).
  void viewLocal(float x, float y, float &lx, float &ly) {
    float ox, oy;
    viewOrigin(clampView(), ox, oy);
    lx = x - ox;
    ly = y - oy;
  }

  // Changes the display scale and / or the device-pixel zoom, keeping the
  // picture point under canvas position (ax, ay) where it is.
  void changeView(float newDpr, float newZoomDev, float ax, float ay) {
    EditorState &e = state_.editor;
    View2D &v = e.view;
    const bool have = e.chain.image && e.view.zoom > 0.0f;
    float ix = 0, iy = 0; // picture-pixel point under the anchor
    if (have) {
      const ViewXY p =
          viewPictureAt(clampView(), v.scrollX, v.scrollY, e.view.zoom, ax, ay);
      ix = p.x;
      iy = p.y;
    }
    e.view.dpr = std::max(1.0f, newDpr);
    applyZoomDev(newZoomDev);
    if (have) {
      const ViewXY sc = viewScrollKeeping(viewGeo(), ix, iy, e.view.zoom, ax, ay);
      v.scrollX = sc.x;
      v.scrollY = sc.y;
    }
    clampView();
    e.invalidate();
  }

  void zoomAbout(float zoomDev, float ax, float ay) {
    changeView(state_.editor.view.dpr, zoomDev, ax, ay);
  }

  // Zooms about the middle of the canvas (menus, buttons, shortcuts).
  void setZoom(float zoomDev) {
    zoomAbout(zoomDev, state_.editor.view.w / 2.0f, state_.editor.view.h / 2.0f);
  }

  // The display scale changed (first known at startup, or the window moved to
  // another monitor): keep the same device zoom, so 100% stays 100%.
  void setDpr(float dpr) {
    changeView(dpr, state_.editor.view.zoomDev, state_.editor.view.w / 2.0f,
               state_.editor.view.h / 2.0f);
  }

  // A press at canvas position (x, y): starts a scrollbar drag, or pages the
  // view when it lands on a track. Returns true if it landed on a bar.
  bool viewBarPress(float x, float y) {
    if (!state_.editor.chain.image)
      return false;
    View2D &v = state_.editor.view;
    const ViewGeo g = clampView();
    const ViewXY avail = viewBarAvail(g, v.w, v.h);
    const ViewBarHit hit =
        viewBarHit(g, v.w, v.h, v.scrollX, v.scrollY, x, y);
    switch (hit) {
    case ViewBarHit::VThumb:
      v.drag = ViewDrag::VThumb;
      v.dragY = y;
      v.dragScrollY = v.scrollY;
      return true;
    case ViewBarHit::HThumb:
      v.drag = ViewDrag::HThumb;
      v.dragX = x;
      v.dragScrollX = v.scrollX;
      return true;
    case ViewBarHit::VPageUp:
    case ViewBarHit::VPageDown:
      v.scrollY += (hit == ViewBarHit::VPageUp ? -avail.y : avail.y);
      break;
    case ViewBarHit::HPageLeft:
    case ViewBarHit::HPageRight:
      v.scrollX += (hit == ViewBarHit::HPageLeft ? -avail.x : avail.x);
      break;
    case ViewBarHit::None:
      return false;
    }
    clampView();
    state_.editor.invalidate();
    return true;
  }

  void viewPanBegin(float x, float y) {
    View2D &v = state_.editor.view;
    v.drag = ViewDrag::Pan;
    v.dragX = x;
    v.dragY = y;
    v.dragScrollX = v.scrollX;
    v.dragScrollY = v.scrollY;
  }

  void viewDragTo(float x, float y) {
    View2D &v = state_.editor.view;
    if (!state_.editor.chain.image || v.drag == ViewDrag::None)
      return;
    const ViewGeo g = clampView();
    const ViewXY avail = viewBarAvail(g, v.w, v.h);
    switch (v.drag) {
    case ViewDrag::Pan:
      v.scrollX = v.dragScrollX - (x - v.dragX);
      v.scrollY = v.dragScrollY - (y - v.dragY);
      break;
    case ViewDrag::VThumb:
      v.scrollY = viewThumbDragScroll(avail.y, g.ch, v.scrollY, g.maxY,
                                      v.dragScrollY, y - v.dragY);
      break;
    case ViewDrag::HThumb:
      v.scrollX = viewThumbDragScroll(avail.x, g.cw, v.scrollX, g.maxX,
                                      v.dragScrollX, x - v.dragX);
      break;
    default:
      break;
    }
    clampView();
    state_.editor.invalidate();
  }

  // The pointer was released (or the press cancelled).
  void viewDragEnd() { state_.editor.view.drag = ViewDrag::None; }

  // ---------------- The "Before" picture ----------------

  // The prepare stage's step (pumpFrame -> prepareFrame): makes `beforeView`
  // match what the canvas is about to paint, so the painter only reads it.
  // While comparing (Before / Split) it is `source` as the 8-bit picture the
  // canvas can draw (the nearest byte of every sample), made on first use and
  // kept until `source` is replaced; otherwise (or with no `source`) the copy
  // is given back. A picture that is never compared never pays for it.
  void refreshBeforeView() {
    EditorState &e = state_.editor;
    if (e.view.compare == CompareMode::Off || !e.chain.source) {
      dropBeforeView();
      return;
    }
    // Shown in the display's colors like the After picture (and dithered the
    // same way), so a comparison shows the edits and nothing else.
    const OutputTransform ot = displayOutput(e);
    const bool same = !e.chain.beforeViewOf.owner_before(e.chain.source) &&
                      !e.chain.source.owner_before(e.chain.beforeViewOf) &&
                      e.chain.beforeViewConv == e.display.builds &&
                      e.chain.beforeViewDither == ot.dither;
    if (!e.chain.beforeView || !same) {
      e.chain.beforeView = displayCopy(*e.chain.source, ot);
      e.chain.beforeViewOf = e.chain.source;
      e.chain.beforeViewConv = e.display.builds;
      e.chain.beforeViewDither = ot.dither;
    }
  }

  void dropBeforeView() {
    if (!state_.editor.chain.beforeView && state_.editor.chain.beforeViewOf.expired())
      return;
    state_.editor.chain.beforeView.reset();
    state_.editor.chain.beforeViewOf.reset();
    state_.editor.chain.beforeViewConv = ~uint64_t{0};
  }

private:
  // Sets the zoom from a device-pixel zoom (1.0 = 100%, pixel-exact) and derives
  // the logical scale everything else uses. Does not mark dirty.
  void applyZoomDev(float zoomDev) {
    EditorState &e = state_.editor;
    e.view.zoomDev = std::clamp(zoomDev, kZoomMin, kZoomMax);
    e.view.zoom = e.view.zoomDev / e.view.dpr;
  }

  State &state_;
};
