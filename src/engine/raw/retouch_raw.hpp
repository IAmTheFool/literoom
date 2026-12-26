// retouch_raw.hpp - lens correction, clone / heal and geometry (rotate, flip, straighten,
// crop) for a RAW, on its linear picture, so that tone and white balance (PV2) act on the
// result. Used by screen and export.
#pragma once
#include <cmath>
#include <memory>

#include "engine/core/geometry.hpp"
#include "engine/core/image_half.hpp"
#include "engine/core/raster_ops.hpp" // orientImage, rotateArbitrary, cropImage
#include "engine/core/retouch_pixels.hpp"
#include "engine/detail/clone_spots.hpp"
#include "engine/detail/lens_fix.hpp"
#include "engine/render/pv2_adjust.hpp" // Pv2Source, makeHalfPreview

// Linear samples, 1.0 = sensor white after balancing; highlights may run above it.
template <>
struct RetouchPixels<ImageHalf>
{
  static constexpr bool kLinear = true;
  static constexpr float kMax = 65504.0f; // the largest half
  static float get(const ImageHalf &img, size_t i) { return toFloat(img.pixels[i]); }
  static void set(ImageHalf &img, size_t i, float v)
  {
    img.pixels[i] = toHalf(std::clamp(v, -kMax, kMax));
  }
  // Clone and heal blend on a square-root scale (0..65535 for 0..1), close to how the eye
  // and the JPEG path see tones.
  static float encoded(const ImageHalf &img, size_t i)
  {
    return std::sqrt(std::max(0.0f, get(img, i))) * 65535.0f;
  }
  static void setEncoded(ImageHalf &img, size_t i, float v)
  {
    const float u = std::max(0.0f, v) / 65535.0f;
    set(img, i, u * u);
  }
};

// What the RAW on screen was built from, so a spot edit does not redo the lens correction.
struct RawRetouch
{
  std::shared_ptr<ImageHalf> lensed; // the decoded picture with the lens correction
  LensFix lensFor;
};

// `raw` itself when there is nothing to do, else a source with the corrected picture.
inline std::shared_ptr<Pv2Source> retouchPv2(const std::shared_ptr<Pv2Source> &raw,
                                             const LensFix &lens, const CloneList &spots,
                                             RawRetouch *cache = nullptr)
{
  if (!raw || !raw->full || (lens.neutral() && spots.empty()))
    return raw;
  // The stages take a mutable pointer but never write through it.
  const auto original = std::const_pointer_cast<ImageHalf>(raw->full);
  std::shared_ptr<ImageHalf> lensed;
  if (cache && cache->lensed && cache->lensFor == lens)
    lensed = cache->lensed;
  else
    lensed = applyLensFix(original, lens);
  if (cache)
    *cache = RawRetouch{lensed, lens};
  auto out = std::make_shared<Pv2Source>(*raw);
  out->full = applyCloneSpots(lensed, spots);
  out->preview = makeHalfPreview(*out->full);
  return out;
}

// orient -> straighten -> crop, the same order and functions as every other picture, on the
// linear pixels. `src` itself when there is nothing to do. Null = superseded (see
// rotateArbitrary's `latest` / `gen`).
inline std::shared_ptr<Pv2Source> framePv2(const std::shared_ptr<Pv2Source> &src,
                                           const Orient &orient, float angle, bool expand,
                                           const CropRect &crop,
                                           const std::atomic<uint64_t> *latest = nullptr,
                                           uint64_t gen = 0,
                                           const Perspective &persp = {})
{
  if (!src || !src->full || (orient.identity() && angle == 0.0f && crop.empty() && persp.neutral()))
    return src;
  // As in retouchPv2: the stages take a mutable pointer but never write through it.
  std::shared_ptr<ImageHalf> img = orientImage(std::const_pointer_cast<ImageHalf>(src->full), orient);
  img = straightenImage(img, angle, expand, persp, latest, gen);
  if (!img)
    return nullptr;
  if (!crop.empty())
    img = cropImage(*img, crop);
  auto out = std::make_shared<Pv2Source>(*src);
  out->full = std::move(img);
  out->preview = makeHalfPreview(*out->full);
  return out;
}
