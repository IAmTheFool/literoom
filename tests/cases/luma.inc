// cases/luma.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace luma_cases so they cannot
// collide with other cases.
//
// Named the luma weights in engine/color/luma.hpp WITHOUT changing a value. These tests pin
// that: the numbers themselves, each helper against the literal expression it replaced (bit for bit), and
// every consumer's constants against the set it is documented to use.

#include "engine/color/luma.hpp"
#include "engine/color/color_grade.hpp"
#include "engine/detail/detail_layer.hpp"

#include <cstdint>
#include <cstring>

namespace luma_cases
{
static bool sameBits(float a, float b) { return std::memcmp(&a, &b, sizeof a) == 0; }

TEST_CASE("luma: theNumbers", "[luma]")
{
  CHECK((luma::k601Q8R == 77 && luma::k601Q8G == 150 && luma::k601Q8B == 29));
  CHECK((luma::k709Q8R == 54 && luma::k709Q8G == 183 && luma::k709Q8B == 19));
  CHECK((luma::k601R == 0.299f && luma::k601G == 0.587f && luma::k601B == 0.114f));
  CHECK((luma::k709R == 0.2126f && luma::k709G == 0.7152f && luma::k709B == 0.0722f));
}

TEST_CASE("luma: helpersEqualTheOldExpressions", "[luma]")
{
  for (int r = 0; r < 256; r += 5)
    for (int g = 0; g < 256; g += 7)
      for (int b = 0; b < 256; b += 11)
      {
        CHECK(luma::y601Q8(r, g, b) == ((r * 77 + g * 150 + b * 29) >> 8));
        CHECK(luma::y709Q8Round(r, g, b) == ((54 * r + 183 * g + 19 * b + 128) >> 8));
        const float fr = static_cast<float>(r) + 0.37f, fg = static_cast<float>(g) + 0.11f,
                    fb = static_cast<float>(b) + 0.83f;
        CHECK(sameBits(luma::y709Q8Sum(fr, fg, fb), 54.0f * fr + 183.0f * fg + 19.0f * fb));
        CHECK(sameBits(luma::y709(fr, fg, fb), 0.2126f * fr + 0.7152f * fg + 0.0722f * fb));
      }
}

TEST_CASE("luma: whiteAndBlack", "[luma]")
{
  CHECK((luma::y601Q8(255, 255, 255) == 255 && luma::y601Q8(0, 0, 0) == 0));
  CHECK((luma::y709Q8Round(255, 255, 255) == 255 && luma::y709Q8Round(0, 0, 0) == 0));
}

TEST_CASE("luma: consumersUseTheirDocumentedSet", "[luma]")
{
  // Color Grading, Filters, Saturation: Rec.601 float.
  CHECK((kGradeLumaR == 0.299f && kGradeLumaG == 0.587f && kGradeLumaB == 0.114f));
  // The detail layer: Rec.709 /256.
  CHECK((detail_layer::kLumaR == 54 && detail_layer::kLumaG == 183 && detail_layer::kLumaB == 19));
  const uint8_t px[4] = {200, 100, 50, 255};
  CHECK(detail_layer::lumaOf(px) == luma::y709Q8Round(200, 100, 50));
}
} // namespace luma_cases
