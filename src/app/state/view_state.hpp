// app/state/view_state.hpp: how the picture is shown in the canvas
// (`state.editor.view`)
//
// Where the picture sits (View2D: canvas size, scroll, the drag that moves it),
// how big it is drawn (zoom, device scale) and what is drawn (the edited picture,
// the Before picture, or both). None of it changes the picture or its edits;
// Viewport::setZoom() / setDpr() / the compare commands are the writers.
#pragma once

// What the pointer is doing to the canvas view (not to the picture's edits).
enum class ViewDrag { None, Pan, VThumb, HThumb };

// The canvas is as big as the area it fills (not as big as the zoomed
// picture), so its texture stays window-sized at any zoom. The picture is
// drawn into it at an offset that we compute: centered when it fits, scrolled
// by scrollX/scrollY (logical units, in the padded picture) when it doesn't.
struct View2D {
  float w = 0, h = 0; // canvas size, from onLayout
  float scrollX = 0, scrollY = 0;
  ViewDrag drag = ViewDrag::None;
  float dragX = 0, dragY = 0;             // pointer at press
  float dragScrollX = 0, dragScrollY = 0; // scroll at press
};

// What the canvas shows: the edited picture, the same picture with every
// edit switched off (crop and rotation stay), or both side by side.
enum class CompareMode { Off, Before, Split };

// View2D plus the zoom and the compare mode, so `state.editor.view.scrollX` and
// `state.editor.view.zoom` live side by side (the same idiom as CropUi : CropSel).
struct ViewState : View2D {
  // Zoom. Everything on screen (the canvas size, overlays, hit-testing) is in
  // LOGICAL units, so `zoom` is logical units per image pixel, and every use of
  // it (lx / view.zoom, ctx.scale(view.zoom), ...) stays correct on a HiDPI
  // display. What the user sees ("100%") is device-based: zoomDev is device
  // pixels per image pixel, so 100% really is one image pixel per physical
  // pixel (pixel-exact), and zoom = zoomDev / dpr. Change them only through
  // Viewport::setZoom() / setDpr().
  float zoom = 1.0f;
  float zoomDev = 1.0f;
  float dpr = 1.0f; // device pixels per logical unit (LiteUI::contentScale())

  CompareMode compare = CompareMode::Off; // Before / After view
  float splitPos = 0.5f; // Split view: line position, 0..1 of width
};
