// luma.hpp - The luma weights the editor uses, in one place.
//
// "Luma" here is computed on gamma-ENCODED numbers (the pipeline's levels), so it is the conventional
// luma-prime of a video standard, not photometric luminance, and the weights do not follow the file's
// primaries. Literoom uses four sets, for historical reasons. Names them here with NO change of value: 
// every set below is the number each call site had before.
// Moving a consumer from one set to another changes the look and is a separate, deliberate step.
//
//   Rec.601, float   0.299 / 0.587 / 0.114        Color Grading, Filters, Colorize, Saturation, Vibrance
//   Rec.601, /256    77 / 150 / 29                the histogram's luma bars (so Auto Tone); the
//                                                 scopes' Cb / Cr (scopes.hpp) are the same family
//   Rec.709, /256    54 / 183 / 19                the detail layer (Texture, Clarity, Sharpness, Noise
//                                                 Reduction), Luminosity masks, grain, the test object map
//   Rec.709, float   0.2126 / 0.7152 / 0.0722     Color Range masks
//
// Not luma, so not here: the hue rotation matrix in color_pass.hpp (0.213 / 0.715 / 0.072, the SVG
// hue-rotate numbers) and the sepia matrix (0.393 ...). They are color matrices.
//
// The helpers keep the exact order of operations of the code they replaced, so results are bit-identical.
#pragma once

namespace luma
{
  // ---- Rec.601 ----
  inline constexpr float k601R = 0.299f, k601G = 0.587f, k601B = 0.114f;
  inline constexpr int k601Q8R = 77, k601Q8G = 150, k601Q8B = 29; // /256; they sum to exactly 256
  static_assert(k601Q8R + k601Q8G + k601Q8B == 256, "Rec.601 /256 weights must sum to 256");

  // ---- Rec.709 ----
  inline constexpr float k709R = 0.2126f, k709G = 0.7152f, k709B = 0.0722f;
  inline constexpr int k709Q8R = 54, k709Q8G = 183, k709Q8B = 19; // /256; they sum to exactly 256
  static_assert(k709Q8R + k709Q8G + k709Q8B == 256, "Rec.709 /256 weights must sum to 256");

  // Rec.601 luma of three 8-bit values, 0..255, rounded down: the histogram's bin.
  inline int y601Q8(int r, int g, int b) { return (r * k601Q8R + g * k601Q8G + b * k601Q8B) >> 8; }

  // Rec.709 luma of three 8-bit values, 0..255, rounded to nearest.
  inline int y709Q8Round(int r, int g, int b)
  {
    return (k709Q8R * r + k709Q8G * g + k709Q8B * b + 128) >> 8;
  }

  // The Rec.709 /256 weighted SUM of three float levels, NOT yet divided by 256: the caller applies its own
  // scale (1 / 256 for levels, 1 / (256 * 255) for 0..1), as it always did.
  inline float y709Q8Sum(float r, float g, float b)
  {
    return static_cast<float>(k709Q8R) * r + static_cast<float>(k709Q8G) * g + static_cast<float>(k709Q8B) * b;
  }

  // Rec.709 luma of three floats in 0..1 (or any scale: it is linear in its inputs).
  inline float y709(float r, float g, float b) { return k709R * r + k709G * g + k709B * b; }
} // namespace luma
