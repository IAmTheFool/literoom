// app/rotate.hpp: rotate / flip and straighten
#pragma once

#include "app/state/state.hpp"
#include "app/geometry_worker.hpp" // geometryBusy
#include "app/render_update.hpp"   // updateImageFromAdjustments
#include "core/geometry.hpp"       // GeoOp, geoStep, Orient, CropRect, Dims,
                                   // rotatedDims, snapAngle
#include "core/raster_ops.hpp"     // rotateArbitrary
#include "render/render.hpp"       // renderAdjusted

// ---------------- Rotate / flip ----------------

// One undo step. `state.editor.rotated` is what crops are measured against, so its
// size is the (W, H) geoStep needs.
inline void applyGeoOp(GeoOp op) {
  if (!state.editor.original || !state.editor.rotated || geometryBusy())
    return;
  Orient o = state.editor.adjust.orient();
  float angle = state.editor.adjust.angle();
  CropRect c = state.editor.adjust.crop();
  int W = state.editor.rotated->width, H = state.editor.rotated->height;
  geoStep(o, angle, c, W, H, op);
  state.editor.adjust.setGeometry(o, angle, c);
  updateImageFromAdjustments(); // syncSource() rebuilds oriented/rotated/source
}

// Undoes every 90-degree turn and flip in one step (the crop follows,
// staying on the same part of the picture; the straighten angle is kept,
// still tilting the picture the same way relative to its own edges).
inline void resetOrientation() {
  if (!state.editor.original || !state.editor.rotated || geometryBusy() ||
      state.editor.adjust.orient().identity())
    return;
  Orient o = state.editor.adjust.orient();
  float angle = state.editor.adjust.angle();
  CropRect c = state.editor.adjust.crop();
  int W = state.editor.rotated->width, H = state.editor.rotated->height;
  if (o.flip)
    geoStep(o, angle, c, W, H, GeoOp::FlipH); // leaves a pure rotation
  while (o.rot != 0)
    geoStep(o, angle, c, W, H, GeoOp::RotateCCW);
  state.editor.adjust.setGeometry(o, angle, c);
  updateImageFromAdjustments();
}

// ---------------- Straighten (arbitrary-angle rotation) ----------------

// Slider drag: one undo step per drag. Only records the value — the
// resample is deferred to canvasDirtySource (see there), once per frame.
inline void setAngleFromSlider(float deg) {
  state.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/true);
}

// A discrete change (nudge button / reset): its own undo step, resampled at
// full resolution on the next frame.
inline void setAngleDiscrete(float deg) {
  if (!state.editor.original)
    return;
  state.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/false);
  state.editor.markAdjustDirty();
}
inline void nudgeAngle(float delta) {
  setAngleDiscrete(state.editor.adjust.angle() + delta);
}

inline void setCornerMode(bool expand) {
  if (!state.editor.original)
    return;
  state.editor.adjust.setExpand(expand);
  state.editor.markAdjustDirty();
}

// Interactive path for an angle drag on a large image: turns the small
// `orientedPreview` instead of the full-resolution picture, drawn stretched
// to the size the full-resolution result will have (previewDoc*). The
// full-resolution turn runs once, when the drag ends (pointer up / cancel).
inline void updateAnglePreview() {
  if (!state.editor.orientedPreview || !state.editor.oriented)
    return;
  const float a = state.editor.adjust.angle();
  const bool ex = state.editor.adjust.expand();
  auto turned = rotateArbitrary(*state.editor.orientedPreview, a, ex);
  state.editor.previewImage = renderAdjusted(state.editor.adjust, *turned);
  state.ui.analysis.histStale = true;
  const Dims d =
      rotatedDims(state.editor.oriented->width, state.editor.oriented->height, a, ex);
  state.editor.previewDocW = static_cast<float>(d.w);
  state.editor.previewDocH = static_cast<float>(d.h);
  state.editor.markDirty();
}

inline void undo() {
  if (!state.editor.adjust.canUndo())
    return;
  state.editor.adjust.undo();
  state.ui.dropCurveSelections(); // the curves may be different ones now
  updateImageFromAdjustments();
}

inline void redo() {
  if (!state.editor.adjust.canRedo())
    return;
  state.editor.adjust.redo();
  state.ui.dropCurveSelections();
  updateImageFromAdjustments();
}
