// cases/wb_space.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace wb_space_cases so they cannot
// collide with other cases.
//
// The white-balance picker reads the picture in its own (file) space and the gains are applied
// there. That stays right on a wide-gamut picture because the neutral axis maps to the neutral axis of
// any space (D50-adapted primaries): a spot made gray in the file's numbers is gray on screen too.

#include "engine/color/cms.hpp"
#include "engine/color/color_pass.hpp"
#include "engine/color/color_space.hpp"

#include <algorithm>
#include <cmath>

namespace wb_space_cases
{
using color::Known;

// The picker's answer through the real color pass (white balance only), on float levels.
static void applyPick(const WbPick &w, float rgb[3])
{
  const ColorPass cp = makeColorPass(w.temperature, w.tint, 0.0f, 0.0f, MixValues{}, ColorGrade{}, 0.0f, 0.0f, 0.0f,
                                     FilterValues{});
  float px[4] = {rgb[0], rgb[1], rgb[2], 255.0f};
  applyColorPassF(cp, px, 4);
  rgb[0] = px[0];
  rgb[1] = px[1];
  rgb[2] = px[2];
}

static float gap(const float c[3])
{
  return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]});
}

TEST_CASE("wb_space: aSpotMadeGrayInTheFileIsGrayOnScreenToo", "[wb_space]")
{
  // A warm patch, in each wide-gamut space: pick it, apply the gains in the file's numbers, then show it
  // the way the display does (to sRGB).
  for (const Known k : {Known::DisplayP3, Known::AdobeRgb, Known::ProPhoto})
  {
    const WbPick pick = solveWhiteBalance(180.0f, 150.0f, 120.0f);
    REQUIRE(pick.usable());

    float file[3] = {180.0f, 150.0f, 120.0f};
    applyPick(pick, file);
    CHECK(gap(file) <= 2.5f); // gray to within slider rounding

    const cms::Transform toScreen = cms::build(color::makeSpace(k), color::srgbSpace());
    REQUIRE_FALSE(toScreen.identity);
    float screen[3] = {file[0], file[1], file[2]};
    toScreen.convert(screen[0], screen[1], screen[2]);
    CHECK(gap(screen) <= gap(file) + 1.0f); // the conversion adds no cast of its own
  }
}

TEST_CASE("wb_space: neutralStaysNeutralThroughTheConversion", "[wb_space]")
{
  // The reason the above holds: every neutral (v, v, v) of a wide-gamut space is a neutral on screen.
  for (const Known k : {Known::DisplayP3, Known::AdobeRgb, Known::ProPhoto})
  {
    const cms::Transform toScreen = cms::build(color::makeSpace(k), color::srgbSpace());
    REQUIRE_FALSE(toScreen.identity);
    for (int v = 10; v <= 245; v += 15)
    {
      float c[3] = {static_cast<float>(v), static_cast<float>(v), static_cast<float>(v)};
      toScreen.convert(c[0], c[1], c[2]);
      CHECK(gap(c) <= 0.3f);
    }
  }
}

TEST_CASE("wb_space: thePickIsAFunctionOfTheNumbersOnly", "[wb_space]")
{
  // The solver has no notion of a color space: the same file numbers give the same Temperature / Tint
  // whatever space the picture is in. (What differs between spaces is only how that looks on screen.)
  const WbPick a = solveWhiteBalance(140.0f, 120.0f, 100.0f);
  const WbPick b = solveWhiteBalance(140.0f, 120.0f, 100.0f);
  CHECK((a.status == b.status && a.temperature == b.temperature && a.tint == b.tint));
  CHECK(a.usable());
}
} // namespace wb_space_cases
