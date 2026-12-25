// output_transform.hpp - What happens to a rendered picture on its way OUT of the pipeline: 
// the conversion from the picture's color space to the display's, and the
// optional dither before the 8-bit rounding.
//
//   OutputTransform   the argument renderToDisplay / renderToImage16 take (an argument,
//                     never global state). Default-constructed it does nothing at all, so the render is
//                     today's exact code path: the golden render test runs this way.
//   applyOutput       the two steps on one block of float levels, just before levelsToSamples.
//   ditherBlock       the dither alone (D5): a position hash, like film grain, so the same picture always
//                     gets the same pattern (preview, full render and a re-render agree pixel for pixel).
//
// The dither adds u in [-0.5, 0.5) to R, G and B (a different hash per channel). The rounding that
// follows is v + 0.5 truncated, so a value that is already a whole level stays exactly where it is:
// only the fractions a conversion produces are spread out, which is what breaks up banding. Black and
// white stay black and white. Alpha is never touched.
//
// Only an 8-bit result is dithered. A 16-bit result already keeps the fraction (1/257 of a level), so
// renderToImage16 ignores the flag.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>

#include "engine/color/cms.hpp"      // cms::Transform
#include "engine/detail/film_fx.hpp" // film_fx::hash2 (the same position hash as grain)

struct OutputTransform
{
  std::shared_ptr<const cms::Transform> cms; // null, or an identity: no conversion
  bool dither = false;                       // 8-bit results only (see the top of the file)
  // Soft proofing (screen only): the picture is first converted to `proof` (clipping what that
  // space cannot hold), and `cms` then takes the PROOF space to the display.
  std::shared_ptr<const cms::Transform> proof; // null: not proofing
  bool gamutWarning = false;                   // paint the pixels `proof` had to clip

  // Does the conversion change any pixel?
  bool converts() const { return (cms && !cms->identity) || (proof && !proof->identity); }
  // Nothing at all to do: the render is bit-exact with a render that had no OutputTransform.
  bool none() const { return !converts() && !dither; }
};

namespace output_transform
{
  // Seeds for the three channels' patterns (any fixed, different numbers; grain uses its own).
  inline constexpr uint32_t kSeedR = 0x5D17E1A3u, kSeedG = 0x2C9B44F1u, kSeedB = 0x91A0C6E7u;

  // The dither offset for channel c (0..2) of the pixel at (x, y): in [-0.5, 0.5).
  inline float ditherOffset(uint32_t x, uint32_t y, int c)
  {
    const uint32_t seed = c == 0 ? kSeedR : (c == 1 ? kSeedG : kSeedB);
    return static_cast<float>(film_fx::hash2(x, y, seed) >> 8) * (1.0f / 16777216.0f) - 0.5f;
  }

  // `count` pixels (4 floats each) starting at pixel index `first` of a picture `width` pixels wide.
  inline void ditherBlock(float *p, size_t count, size_t first, int width)
  {
    if (width <= 0)
      return;
    const size_t w = static_cast<size_t>(width);
    size_t x = first % w, y = first / w;
    for (size_t i = 0; i < count; ++i)
    {
      float *px = p + i * 4;
      for (int c = 0; c < 3; ++c)
        px[c] += ditherOffset(static_cast<uint32_t>(x), static_cast<uint32_t>(y), c);
      if (++x == w)
      {
        x = 0;
        ++y;
      }
    }
  }

  // The output steps on `count` pixels starting at pixel `first`: convert (the result is inside
  // 0..255), then dither if asked and the result is 8-bit.
  inline void applyOutput(const OutputTransform &ot, float *p, size_t count, size_t first, int width,
                          bool eightBit)
  {
    if (ot.proof && !ot.proof->identity)
    {
      for (size_t i = 0; i < count; ++i)
      {
        float *px = p + i * 4;
        const bool warn = ot.gamutWarning && ot.proof->outOfGamut(px[0], px[1], px[2]);
        ot.proof->convert(px[0], px[1], px[2]);
        if (ot.cms && !ot.cms->identity)
          ot.cms->convert(px[0], px[1], px[2]);
        if (warn) // magenta, whatever the display
        {
          px[0] = 255.0f;
          px[1] = 0.0f;
          px[2] = 255.0f;
        }
      }
    }
    else if (ot.cms)
      ot.cms->apply(p, count * 4); // does nothing for an identity
    if (ot.dither && eightBit)
      ditherBlock(p, count, first, width);
  }
} // namespace output_transform
