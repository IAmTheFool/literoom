// app/constants/layout.hpp: sizes of the UI (panels, dividers, zoom range, tool handles)
//
// Plain numbers only: this header includes nothing but <cstddef>, so any file
// can use it without pulling in the engine, the workers or liteui.
#pragma once

#include <cstddef>

// ---------------- Layout constants ----------------
inline constexpr float kTitlebarH = 36.0f;
inline constexpr float kStatusBarH = 26.0f;
inline constexpr float kActivityBarW = 48.0f;
inline constexpr float kDividerW = 4.0f;
inline constexpr float kMinSidebarW = 180.0f;
inline constexpr float kMaxSidebarW = 420.0f;

// Right-hand panel of the Masks pane (the selected mask's controls).
inline constexpr float kMinMaskPanelW = 300.0f;
inline constexpr float kMaxMaskPanelW = 480.0f;
inline constexpr float kMaskPanelPad = 12.0f; // panel padding, each side
inline constexpr float kMaskTrackW = 240.0f;  // slider track length in that panel
                                       // (kMinMaskPanelW - 2 * pad - scrollbar
                                       // must stay >= this)

// Zoom range/step. Zoom is measured in DEVICE pixels (see
// EditorState::zoomDev): 1.0 = one image pixel per physical screen pixel, on
// any display scale.
inline constexpr float kZoomMin = 0.1f;
inline constexpr float kZoomMax = 8.0f;
inline constexpr float kZoomStep = 1.25f;

// Crop tool. Sizes marked "screen px" are constant on screen regardless of
// zoom (the overlay divides by state.editor.view.zoom when drawing/hit-testing).
inline constexpr float kCropMinPx = 16.0f;   // smallest selection edge, image px
inline constexpr float kCropHandlePx = 8.0f; // drawn handle size, screen px
inline constexpr float kCropHitPx = 10.0f;   // handle grab tolerance, screen px

// Color Mixer tab width (the engine constants live in color_mix.hpp).
inline constexpr float kMixTabW = 46.0f; // Hue/Sat/Lum tab width (3 + gaps = 150)

// Histogram canvas height (the counting constants live in histogram.hpp).
inline constexpr float kHistHeightPx = 80.0f;
// The same canvas is taller while it shows a waveform or a vectorscope (the
// vectorscope is a square, so it needs the room). See scopes.hpp.
inline constexpr float kScopeHeightPx = 120.0f;

// Clipping warnings: corner triangles on the histogram (the canvas overlay's
// constants live in histogram.hpp too).
inline constexpr float kHistTriPx = 9.0f;     // triangle leg length
inline constexpr float kHistTriHitPx = 18.0f; // click zone in each top corner

// Tone curve editor (canvas is square, kCurveSizePx on a side; the plot area
// is inset by kCurvePadPx so the end points aren't clipped).
inline constexpr float kCurveSizePx = 180.0f;
inline constexpr float kCurvePadPx = 8.0f;
inline constexpr float kCurveHitPx = 10.0f;  // point grab tolerance, screen px
inline constexpr float kCurvePointPx = 8.0f; // drawn point size, screen px
inline constexpr float kCurveTabW =
    42.0f; // channel tab width (4 tabs + gaps = canvas width)

// Document size before any image has been opened, so there's a visible
// page to scroll/zoom around from the start.
inline constexpr float kPlaceholderW = 800.0f;
inline constexpr float kPlaceholderH = 600.0f;

inline constexpr size_t kPresetRows = 24;

// Masks, UI side: tint-bitmap sizes and overlay handle sizes. The engine
// constants live next to their algorithms: mask_geom.hpp (radii),
// mask_brush.hpp, mask_range.hpp, mask_object.hpp, seg_basic.hpp and mask.hpp
// (list limits).
inline constexpr int kCompTintEdge = 512;    // long side of a combined mask's tint
inline constexpr float kMaskHandlePx = 9.0f; // overlay handle size, screen px
inline constexpr float kMaskHitPx = 12.0f;   // overlay handle grab tolerance, px
inline constexpr int kBrushTintEdge = 512;   // long side of the brush tint bitmap
inline constexpr int kLumTintEdge = 512;     // long side of the on-canvas tint bitmap

// Color Grading pane: the sidebar width its wheels are laid out for. Opening
// the pane widens a narrower sidebar to this (see UiController::selectActivity).
inline constexpr float kGradePaneW = 250.0f;

// Export pane's "Resize" slider: the long side, in px, in steps of
// kExportLongEdgeStep. ExportState::longEdge is kept inside this range.
inline constexpr int kExportLongEdgeMin = 128;
inline constexpr int kExportLongEdgeMax = 8192;
inline constexpr int kExportLongEdgeStep = 16;