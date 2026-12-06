// cases/image16.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace image16_cases
// so they cannot collide with other cases.
//
// image16_test.cpp - the 16-bit storage and its conversions: every value round-trips, an 8-bit
// picture widened and brought back is untouched, and 8-bit data is EXACT float levels.

#include "engine/core/image16.hpp"

#include <cmath>
#include <cstdint>
#include <set>
#include <thread>
#include <utility>
#include <vector>

namespace image16_cases
{
TEST_CASE("image16: widenNarrow", "[image16]")
{
  for (int v = 0; v < 256; ++v)
  {
    const uint16_t w = widen8(static_cast<uint8_t>(v));
    CHECK((w == v * 257 && narrow16(w) == v));
    CHECK(u16ToLevels(w) == static_cast<float>(v)); // exact, not just close
    CHECK(toU16Clamped(static_cast<float>(v)) == w);
  }
  CHECK((widen8(255) == 65535 && widen8(0) == 0));
  // narrow16 is the nearest byte, and the same rule as the float path's toU8Clamped.
  for (uint32_t v = 0; v <= 65535; ++v)
  {
    const uint16_t s = static_cast<uint16_t>(v);
    CHECK(narrow16(s) == toU8Clamped(u16ToLevels(s)));
    // 16-bit -> levels -> 16-bit is lossless for every sample.
    CHECK(toU16Clamped(u16ToLevels(s)) == s);
  }
}

TEST_CASE("image16: roundingRule", "[image16]")
{
  CHECK((toU16Clamped(255.0f) == 65535 && toU16Clamped(0.0f) == 0));
  CHECK((toU16Clamped(-5.0f) == 0 && toU16Clamped(300.0f) == 65535));
  CHECK(toU16Clamped(std::nanf("")) == 0);
  CHECK((toU16Clamped(INFINITY) == 65535 && toU16Clamped(-INFINITY) == 0));
  CHECK((toU16Clamped(0.5f / 257.0f) == 1 || toU16Clamped(0.5f / 257.0f) == 0)); // a tie lands on one side, never elsewhere
  CHECK(toU16Clamped(1.0f / 257.0f) == 1);
  CHECK(toU16Clamped(128.0f) == 128 * 257);
}

TEST_CASE("image16: rowConversions", "[image16]")
{
  std::vector<uint8_t> b(256);
  for (int i = 0; i < 256; ++i)
    b[static_cast<size_t>(i)] = static_cast<uint8_t>(i);
  std::vector<uint16_t> w(256);
  std::vector<uint8_t> back(256);
  widenSamples(b.data(), w.data(), 256);
  narrowSamples(w.data(), back.data(), 256);
  CHECK(back == b);
  // 8-bit -> float -> 8-bit, and 16-bit -> float -> 16-bit, through the row helpers.
  std::vector<float> f(256);
  samplesToLevels(b.data(), f.data(), 256);
  std::vector<uint8_t> b2(256);
  levelsToSamples(f.data(), b2.data(), 256);
  CHECK(b2 == b);
  samplesToLevels(w.data(), f.data(), 256); // widened 8-bit data is exactly the same levels
  for (int i = 0; i < 256; ++i)
    CHECK(f[static_cast<size_t>(i)] == static_cast<float>(i));
  std::vector<uint16_t> w2(256);
  levelsToSamples(f.data(), w2.data(), 256);
  CHECK(w2 == w);
  // Out-of-range floats clamp instead of wrapping.
  const float wild[4] = {-40.0f, 255.4f, 1e9f, std::nanf("")};
  uint8_t o8[4];
  uint16_t o16[4];
  levelsToSamples(wild, o8, 4);
  levelsToSamples(wild, o16, 4);
  CHECK((o8[0] == 0 && o8[1] == 255 && o8[2] == 255 && o8[3] == 0));
  CHECK((o16[0] == 0 && o16[1] == 65535 && o16[2] == 65535 && o16[3] == 0));
}

TEST_CASE("image16: image16", "[image16]")
{
  const Image16 a(5, 3);
  CHECK((a.width == 5 && a.height == 3 && a.pixels.size() == 60 && a.pixelCount() == 15 && !a.empty()));
  CHECK((a.pixels[0] == 0 && a.pixels[59] == 0));
  const Image16 none;
  CHECK((none.empty() && none.pixels.empty()));
  const Image16 neg(-3, 4); // a bogus size is an empty picture, not a huge allocation
  CHECK((neg.width == 0 && neg.height == 4 && neg.pixels.empty() && neg.empty()));
  const Image16 neg2(4, -1);
  CHECK((neg2.empty() && neg2.pixels.empty()));
}

// The serial is the picture's identity for the plane caches (detail_layer::Cache,
// neighbor_fx::Store): one per set of pixels, never 0, never repeated.
TEST_CASE("image16: serial", "[image16]")
{
  const Image16 a(4, 4), b(4, 4), none;
  CHECK((a.serial() != 0 && b.serial() != 0 && none.serial() != 0));
  CHECK((a.serial() != b.serial() && a.serial() != none.serial()));
  CHECK(a.serial() == a.serial()); // reading it changes nothing

  // A copy is another picture: it may be edited on its own.
  Image16 c = a;
  CHECK((c.serial() != a.serial() && c.pixels == a.pixels));
  Image16 d(2, 2);
  const uint64_t dOld = d.serial();
  d = a;
  CHECK((d.serial() != dOld && d.serial() != a.serial() && d.serial() != c.serial() && d.pixels == a.pixels));

  // A move hands the serial over with the buffer (cached planes stay valid); the moved-from
  // picture gets a new one, so refilling it cannot reach the old picture's planes.
  Image16 m(4, 4);
  const uint64_t ms = m.serial();
  Image16 n = std::move(m);
  CHECK((n.serial() == ms && m.serial() != ms && m.serial() != 0));
  Image16 e;
  e = std::move(n);
  CHECK((e.serial() == ms && n.serial() != ms && n.serial() != 0));

  // touch() = "my pixels changed in place": a new serial, the pixels untouched.
  const std::vector<uint16_t> before = e.pixels;
  e.touch();
  CHECK((e.serial() > ms && e.pixels == before));

  // Serials only go up, and threads never get the same one.
  bool up = true;
  uint64_t last = nextImageSerial();
  for (int i = 0; i < 1000; ++i)
  {
    const uint64_t s = nextImageSerial();
    up = up && s > last;
    last = s;
  }
  CHECK(up);
  std::vector<std::vector<uint64_t>> got(4);
  std::vector<std::thread> ts;
  for (size_t t = 0; t < got.size(); ++t)
    ts.emplace_back([&got, t]
                    {
      for (int i = 0; i < 2000; ++i)
        got[t].push_back(nextImageSerial()); });
  for (auto &t : ts)
    t.join();
  std::set<uint64_t> all;
  for (const auto &v : got)
    all.insert(v.begin(), v.end());
  CHECK(all.size() == 4u * 2000u);
}
} // namespace image16_cases
