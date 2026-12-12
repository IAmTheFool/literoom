// render.hpp - The pixel pass: tone tables -> color pass -> neighbor effects ->
// masks
// -> vignette and grain, in blocks of rows that a background render can
// abandon.
//
// The pass itself is render_core.hpp (float, 8- or 16-bit in, 8- or 16-bit
// out): renderToDisplay / renderToImage16 for the editor's Image16 pictures.
// This header adds the one piece that needs the editor's AdjustmentSet. Takes liteui's CanvasImage.
#pragma once
#include "engine/edit/adjustment_set.hpp"
#include "engine/render/render_core.hpp"

// Renders a copy of `original` (an Image16, the editor's picture type) with
// the adjustments in `set`, as the 8-bit picture the screen shows.
// Non-destructive: always starts from `original`'s untouched pixels, so
// re-running after any value change never compounds onto a prior result.
// `lut` is the table of the set's LUT (see AdjustmentSet::buildRenderParams).
// Synchronous; the full-resolution path for big images goes through
// RenderWorker instead (see updateImageFromAdjustments).
// `ot`: the conversion to the display (see renderToDisplay); the default is none.
inline std::shared_ptr<CanvasImage>
renderAdjusted(const AdjustmentSet &set, const Image16 &original,
               std::shared_ptr<const Lut3D> lut, const OutputTransform &ot = {},
               const LutSpace &space = {}) {
  return renderToDisplay(original, set.buildRenderParams(std::move(lut), space),
                         nullptr, 0, ot);
}

// The same, and the picture in its own color space too (see DisplayRender): what the editor's screen
// renders use, so the histogram and the other analysis tools can read the file's numbers.
inline DisplayRender
renderAdjustedEx(const AdjustmentSet &set, const Image16 &original,
                 std::shared_ptr<const Lut3D> lut, const OutputTransform &ot = {},
                 const LutSpace &space = {}) {
  return renderToDisplayEx(original, set.buildRenderParams(std::move(lut), space),
                           nullptr, 0, ot);
}
