// image_half.hpp - ImageHalf: the PV2 picture. Half float RGBA, linear light, 1.0 = sensor/diffuse
// white; values above 1 and below 0 are allowed. Same layout and cache identity as Image16
// (interleaved, straight alpha, row-major, no padding). See docs/sample-type.md.
#pragma once
#include <cstddef>
#include <vector>

#include "engine/core/half.hpp"
#include "engine/core/image16.hpp" // ImageSerial

struct ImageHalf
{
  int width = 0, height = 0;
  std::vector<Half> pixels; // width * height * 4 samples
  ImageHalf() = default;
  ImageHalf(int w, int h)
      : width(w < 0 ? 0 : w), height(h < 0 ? 0 : h),
        pixels(static_cast<size_t>(width) * static_cast<size_t>(height) * 4)
  {
  }
  bool empty() const { return width <= 0 || height <= 0; }
  size_t pixelCount() const { return static_cast<size_t>(width) * static_cast<size_t>(height); }
  uint64_t serial() const noexcept { return serial_.value(); }
  void touch() noexcept { serial_.renew(); } // after editing `pixels` in place

private:
  ImageSerial serial_;
};
