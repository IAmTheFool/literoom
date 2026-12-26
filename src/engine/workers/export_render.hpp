// export_render.hpp - The pixel half of exporting one picture: from the decoded ORIGINAL to the rendered
// picture the encoders write. A pure function of its inputs (no files, no editor state, no sidecar), so it
// is tested without any of those (tests/cases/export_render.inc); exportPicture (export_worker.hpp) does the
// file work around it.
//
// The chain is the geometry worker's: orient -> straighten -> crop, from the untouched original, then the
// render. The original is an Image16 whatever the file was (an 8-bit file is widened exactly when it is
// opened, see image_source.hpp), so there is one chain; the result is 8-bit (JPEG / 8-bit PNG) or, when
// `want16` is set, 16-bit (16-bit PNG). An 8-bit original can be exported as 16-bit as well: the float
// pipeline then keeps its extra precision, so a heavy edit does not show steps in smooth gradients.
//
// Color: the render takes an OutputTransform, the same argument the screen
// renders take, and converts the picture into the export's color space as its very last step (just before the
// rounding to 8 or 16 bits, so the conversion sees the full float precision). The default does nothing, which
// is the render the export always made: pixels in the picture's own space.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

#include "engine/detail/clone_spots.hpp"
#include "engine/detail/lens_fix.hpp"
#include "engine/core/geometry.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/edit/render_params.hpp"
#include "liteui.hpp"
#include "engine/render/render_core.hpp"

// What the encoders get: exactly one of the two is set.
struct ExportPixels
{
  std::shared_ptr<CanvasImage> img8;
  std::shared_ptr<Image16> img16;
  bool is16() const { return img16 != nullptr; }
  int width() const { return img16 ? img16->width : (img8 ? img8->width : 0); }
  int height() const { return img16 ? img16->height : (img8 ? img8->height : 0); }
  // Scaled so the long side is `longEdge` (see fitLongEdge: never enlarges; < 1 changes nothing).
  void resizeToLongEdge(int longEdge)
  {
    if (img16)
      img16 = ::resizeToLongEdge(img16, longEdge);
    else if (img8)
      img8 = ::resizeToLongEdge(img8, longEdge);
  }
};

// The geometry edits of one picture (AdjustmentSet::orient / angle / expand / crop).
struct ExportGeometry
{
  Orient orient;
  float angle = 0.0f;
  bool expand = false;
  CropRect crop;
  CloneList spots{}; // applied to the original, before the rest
  LensFix lens{};    // ...and this before the spots
  Perspective persp{}; // Transform, resampled together with the angle
};

namespace export_render_detail
{
  // orient -> straighten -> crop. Null = superseded (rotateArbitrary saw `latest` != `gen`).
  inline std::shared_ptr<Image16> buildSource(std::shared_ptr<Image16> original, const ExportGeometry &g,
                                              const std::atomic<uint64_t> *latest, uint64_t gen)
  {
    original = applyLensFix(original, g.lens);
    original = applyCloneSpots(original, g.spots);
    std::shared_ptr<Image16> oriented = orientImage(original, g.orient);
    original.reset(); // keep the peak low: only what the next step needs stays
    std::shared_ptr<Image16> rotated =
        straightenImage(oriented, g.angle, g.expand, g.persp, latest, gen);
    if (!rotated)
      return nullptr;
    oriented.reset();
    return g.crop.empty() ? rotated : cropImage(*rotated, g.crop);
  }
} // namespace export_render_detail

// Renders an original (orient -> straighten -> crop -> render). False = superseded (nothing in `out`).
// `ot` converts the result to the export's color space (default: no conversion). Its dither flag is not set
// by any export: dither is the screen's opt-in.
inline bool renderForExport(std::shared_ptr<Image16> original, const ExportGeometry &g,
                            const RenderParams &rp, bool want16,
                            const std::atomic<uint64_t> *latest, uint64_t gen, ExportPixels *out,
                            const OutputTransform &ot = {})
{
  std::shared_ptr<Image16> source =
      export_render_detail::buildSource(std::move(original), g, latest, gen);
  if (!source)
    return false;
  *out = ExportPixels{};
  if (want16)
    out->img16 = renderToImage16(*source, rp, latest, gen, ot);
  else
    out->img8 = renderToDisplay(*source, rp, latest, gen, ot);
  return out->img16 || out->img8;
}
