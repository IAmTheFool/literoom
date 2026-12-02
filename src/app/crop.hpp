// app/crop.hpp: crop selection helpers
#pragma once

#include <cstddef>  // size_t

#include "app/constants.hpp"     // kCropActivity
#include "app/state/state.hpp"
#include "core/geometry.hpp"     // CropRect, Orient
#include "core/raster_ops.hpp"   // orientImage, rotateArbitrary, cropImage, makePreviewBase
#include "core/wide_chain.hpp"   // wide_chain::oriented / rotated / cropped
// ---------------- Crop ----------------

inline bool cropToolActive() {
  return state.ui.activeActivity == kCropActivity && state.editor.image != nullptr;
}

// Width/height ratio the selection is locked to, or 0 for free-form.
inline float cropAspect() {
  const float ratio = kCropAspects[state.editor.crop.aspectIdx].ratio;
  if (ratio >= 0.0f)
    return ratio;
  return (state.editor.source && state.editor.source->height > 0)
             ? static_cast<float>(state.editor.source->width) /
                   static_cast<float>(state.editor.source->height)
             : 0.0f;
}

// Shrinks the selection (about its center) to the locked aspect ratio, so
// it always stays inside where it already was.
inline void cropFitToAspect() {
  const float a = cropAspect();
  if (a <= 0.0f)
    return;
  auto &c = state.editor.crop;
  float w = c.r - c.l, h = c.b - c.t;
  if (w <= 0.0f || h <= 0.0f)
    return;
  const float cx = (c.l + c.r) / 2.0f, cy = (c.t + c.b) / 2.0f;
  if (w / h > a)
    w = h * a;
  else
    h = w / a;
  c.l = cx - w / 2.0f;
  c.r = cx + w / 2.0f;
  c.t = cy - h / 2.0f;
  c.b = cy + h / 2.0f;
}

// Selection = the whole image being cropped (then fitted to the aspect lock).
inline void resetCropSelection() {
  auto &c = state.editor.crop;
  c.l = 0.0f;
  c.t = 0.0f;
  c.r = state.editor.source ? static_cast<float>(state.editor.source->width) : 0.0f;
  c.b = state.editor.source ? static_cast<float>(state.editor.source->height) : 0.0f;
  c.drag = CropUi::Drag::None;
  cropFitToAspect();
}

inline void setCropAspect(size_t idx) {
  state.editor.crop.aspectIdx = idx;
  cropFitToAspect();
  state.editor.markDirty();
}

// Rebuilds `state.editor.oriented` / `state.editor.source` (and the interactive-preview
// base derived from it) when the committed crop or orientation no longer
// matches what they were built with — after applying/removing a crop, a
// rotate/flip/straighten, an undo/redo across any of them, or (force) when a
// new image is opened. Also re-seeds the selection, since the image the
// selection is measured against just changed size.
inline void syncSource(bool force) {
  if (!state.editor.original)
    return;
  const CropRect crop = state.editor.adjust.crop();
  const Orient orient = state.editor.adjust.orient();
  const float angle = state.editor.adjust.angle();
  const bool expand = state.editor.adjust.expand();

  const bool orientChanged =
      force || !state.editor.oriented || orient != state.editor.orientedFor;
  // The corner mode only matters while there's an angle to straighten.
  const bool rotateChanged = orientChanged || !state.editor.rotated ||
                             angle != state.editor.rotatedAngle ||
                             (angle != 0.0f && expand != state.editor.rotatedExpand);
  if (!force && state.editor.source && !rotateChanged && crop == state.editor.sourceCrop)
    return;

  if (orientChanged) {
    state.editor.oriented = orientImage(state.editor.original, orient);
    state.editor.oriented16 = wide_chain::oriented(state.editor.original16, orient);
    state.editor.orientedFor = orient;
    state.editor.orientedPreview = makePreviewBase(*state.editor.oriented);
  }
  if (rotateChanged) {
    state.editor.rotated = angle == 0.0f
                        ? state.editor.oriented
                        : rotateArbitrary(*state.editor.oriented, angle, expand);
    state.editor.rotated16 = wide_chain::rotated(state.editor.oriented16, angle, expand);
    state.editor.rotatedAngle = angle;
    state.editor.rotatedExpand = expand;
  }
  state.editor.sourceCrop = crop;
  state.editor.source = crop.empty() ? state.editor.rotated : cropImage(*state.editor.rotated, crop);
  state.editor.source16 = wide_chain::cropped(state.editor.rotated16, crop);
  state.editor.previewBase = makePreviewBase(*state.editor.source);
  state.editor.previewBase16 =
      state.editor.source16 ? makePreviewBase(*state.editor.source16) : nullptr;
  state.editor.previewImage.reset();
  resetCropSelection();
}