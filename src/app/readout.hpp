// app/readout.hpp: RGB readout under the cursor
#pragma once

#include <algorithm> // std::clamp
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t

#include "liteui.hpp"            // CanvasImage

#include "app/state/state.hpp"
#include "app/preview.hpp"

// ---------------- RGB readout under the cursor ----------------
// Both return true only when the readout changed, so LiteUI repaints only
// then (see View::onPointerMove: a change marks the canvas dirty).
inline bool hoverClear() {
  const bool was = state.ui.analysis.hoverValid;
  state.ui.analysis.hoverValid = false;
  return was;
}

// Samples the picture the canvas is showing: the original in Before (or the
// left half of Split), else the edited image / mid-drag preview.
inline bool hoverSample(float lx, float ly) {
  if (state.editor.dragging)
    return false; // a drag is running: leave the readout alone
  const float docW = state.editor.docWidth(), docH = state.editor.docHeight();
  if (!state.editor.image || docW <= 0.0f || docH <= 0.0f || state.editor.zoom <= 0.0f)
    return hoverClear();
  const float dx = lx / state.editor.zoom, dy = ly / state.editor.zoom;
  if (dx < 0.0f || dy < 0.0f || dx >= docW || dy >= docH)
    return hoverClear();
  const bool before =
      state.editor.compare == CompareMode::Before ||
      (state.editor.compare == CompareMode::Split && dx < docW * state.editor.splitPos);
  const CanvasImage *img = (before && state.editor.source)
                               ? state.editor.source.get()
                               : (showPreview() ? state.editor.previewImage.get()
                                                      : state.editor.image.get());
  if (!img || img->width <= 0 || img->height <= 0)
    return hoverClear();
  const int ix =
      std::clamp(static_cast<int>(dx / docW * img->width), 0, img->width - 1);
  const int iy =
      std::clamp(static_cast<int>(dy / docH * img->height), 0, img->height - 1);
  const uint8_t *px =
      img->pixels.data() + (static_cast<size_t>(iy) * img->width + ix) * 4;
  if (px[3] == 0)
    return hoverClear(); // straighten's empty corner
  const bool changed = !state.ui.analysis.hoverValid || state.ui.analysis.hoverR != px[0] ||
                       state.ui.analysis.hoverG != px[1] || state.ui.analysis.hoverB != px[2];
  state.ui.analysis.hoverValid = true;
  state.ui.analysis.hoverR = px[0];
  state.ui.analysis.hoverG = px[1];
  state.ui.analysis.hoverB = px[2];
  return changed;
}

