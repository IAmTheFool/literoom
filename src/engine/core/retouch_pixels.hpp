// retouch_pixels.hpp - how lens correction and clone / heal read and write a picture.
//
// Image16 samples are already display-encoded, and pass through unchanged. A RAW's linear
// picture specializes this too (engine/raw/retouch_raw.hpp).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "engine/core/image16.hpp"

template <class Img>
struct RetouchPixels;

template <>
struct RetouchPixels<Image16>
{
  static constexpr bool kLinear = false;
  static constexpr float kMax = 65535.0f; // 1.0 and the highest value a sample holds
  // Sample i in storage units (lens resampling).
  static float get(const Image16 &img, size_t i) { return static_cast<float>(img.pixels[i]); }
  static void set(Image16 &img, size_t i, float v)
  {
    img.pixels[i] = static_cast<uint16_t>(std::clamp(v, 0.0f, 65535.0f) + 0.5f);
  }
  // Color sample i on the encoded scale (clone / heal blend there).
  static float encoded(const Image16 &img, size_t i) { return get(img, i); }
  static void setEncoded(Image16 &img, size_t i, float v) { set(img, i, v); }
};
