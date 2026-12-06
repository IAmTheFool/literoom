// image16.hpp - Image16: the 16-bit-per-channel RGBA picture the float pipeline starts from,
// and the row conversions between it, the 8-bit RGBA that liteui's CanvasImage holds, and
// the float "levels" (0..255) the pixel passes work in. No liteui, no editor state: plain
// buffers, so it is tested without a window (tests/cases/image16.inc).
//
// Why 16 bits and not float for storage: a 24 MP picture is 192 MB at 16 bits and 384 MB as
// float, and the photo editor keeps several stages of it (original, oriented, rotated,
// source). 16 bits holds everything a 16-bit PNG / TIFF or a 12-14 bit RAW can say; the passes
// themselves compute in float, a block of rows at a time (render_core.hpp).
//
// Layout: R, G, B, A interleaved, straight (not premultiplied) alpha, row-major, no padding;
// the same as CanvasImage but with uint16_t samples. Alpha is 16-bit too (0 = transparent,
// 65535 = opaque).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "engine/core/pixel_math.hpp"

// ---- identity for the caches ----
// The next serial number: 1, 2, 3, ... never repeated, never 0 (0 means "no identity"). Thread safe.
inline uint64_t nextImageSerial() noexcept
{
  static std::atomic<uint64_t> counter{0};
  return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

// The serial an Image16 carries, and what copying and moving do to it. A serial names ONE set of
// pixels, which is what the plane caches (detail_layer::Cache, neighbor_fx::Store) key on:
//  - a new picture gets a new serial;
//  - a COPY gets a new serial (it is a different buffer that may be edited on its own);
//  - a MOVE hands the serial over with the buffer (same pixels, so cached planes stay valid) and
//    the moved-from picture gets a new one, so refilling it cannot hit the old picture's planes;
//  - an in-place edit must call Image16::touch() (renew() here), which makes every plane built
//    from the old pixels unreachable.
class ImageSerial
{
public:
  ImageSerial() = default;
  ImageSerial(const ImageSerial &) noexcept : v_(nextImageSerial()) {}
  ImageSerial(ImageSerial &&o) noexcept : v_(o.v_) { o.v_ = nextImageSerial(); }
  ImageSerial &operator=(const ImageSerial &) noexcept
  {
    v_ = nextImageSerial();
    return *this;
  }
  ImageSerial &operator=(ImageSerial &&o) noexcept
  {
    if (this != &o)
    {
      v_ = o.v_;
      o.v_ = nextImageSerial();
    }
    return *this;
  }
  uint64_t value() const noexcept { return v_; }
  void renew() noexcept { v_ = nextImageSerial(); }

private:
  uint64_t v_ = nextImageSerial();
};

struct Image16
{
  int width = 0, height = 0;
  std::vector<uint16_t> pixels; // width * height * 4 samples
  Image16() = default;
  Image16(int w, int h)
      : width(w < 0 ? 0 : w), height(h < 0 ? 0 : h),
        pixels(static_cast<size_t>(w < 0 ? 0 : w) * static_cast<size_t>(h < 0 ? 0 : h) * 4, 0)
  {
  }
  bool empty() const { return width <= 0 || height <= 0; }
  size_t pixelCount() const { return static_cast<size_t>(width) * static_cast<size_t>(height); }

  // The picture's identity for the plane caches (see ImageSerial). Never 0.
  uint64_t serial() const noexcept { return serial_.value(); }
  // Call after changing `pixels` in place (a retouch tool, say), once per edit and before the
  // next render: planes cached for the old pixels are then never used again. Not needed when a
  // new Image16 is built or copied (those get their own serial).
  void touch() noexcept { serial_.renew(); }

private:
  ImageSerial serial_;
};

// ---- 8-bit <-> 16-bit ----
// v * 257 spreads 0..255 over 0..65535 exactly (255 * 257 = 65535).
inline uint16_t widen8(uint8_t v) { return static_cast<uint16_t>(v * 257u); }
// Nearest 8-bit value (257 is odd, so there are no exact ties); widen8 followed by narrow16 is the identity.
inline uint8_t narrow16(uint16_t v) { return static_cast<uint8_t>((v + 128u) / 257u); }

// `n` samples (not pixels).
inline void widenSamples(const uint8_t *src, uint16_t *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = widen8(src[i]);
}
inline void narrowSamples(const uint16_t *src, uint8_t *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = narrow16(src[i]);
}

// ---- samples <-> float levels (0..255) ----
// Loads: exact for 8-bit data and for the widened form of it (see kU16PerLevel).
inline void samplesToLevels(const uint8_t *src, float *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = static_cast<float>(src[i]);
}
inline void samplesToLevels(const uint16_t *src, float *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = u16ToLevels(src[i]);
}
// Stores: round to nearest and clamp to the sample's range (NaN -> 0).
inline void levelsToSamples(const float *src, uint8_t *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = toU8Clamped(src[i]);
}
inline void levelsToSamples(const float *src, uint16_t *dst, size_t n)
{
  for (size_t i = 0; i < n; ++i)
    dst[i] = toU16Clamped(src[i]);
}
