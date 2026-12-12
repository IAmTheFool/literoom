// cases/lut_space.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace lut_space_cases so they cannot
// collide with other cases.
//
// A LUT is made for sRGB, so on a Display P3 / Adobe RGB / ProPhoto picture the LUT stage
// converts the pixel to sRGB, runs the LUT, and carries back what the LUT CHANGED (lut_space.hpp,
// applyLutPixel). Nothing changes for an sRGB picture.

#include "engine/color/lut_space.hpp"
#include "engine/color/lut3d.hpp"
#include "engine/color/color_pass.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/render/render_core.hpp"

#include <cmath>
#include <memory>

namespace lut_space_cases
{
using color::Known;

static std::shared_ptr<const Lut3D> invertLut()
{
  Lut3D L = identityLut(2);
  for (float &v : L.rgb)
    v = 255.0f - v;
  return std::make_shared<const Lut3D>(std::move(L));
}
static std::shared_ptr<const Lut3D> doNothingLut() { return std::make_shared<const Lut3D>(identityLut(9)); }

static bool closeTo(float a, float b, float tol) { return std::fabs(a - b) <= tol; }

TEST_CASE("lut_space: whichPicturesGetOne", "[lut_space]")
{
  CHECK_FALSE(makeLutSpace(color::makeSpace(Known::Srgb)).any());     // sRGB: nothing changes
  CHECK_FALSE(makeLutSpace(color::srgbSpace()).any());
  CHECK(makeLutSpace(color::makeSpace(Known::DisplayP3)).any());
  CHECK(makeLutSpace(color::makeSpace(Known::AdobeRgb)).any());
  CHECK(makeLutSpace(color::makeSpace(Known::ProPhoto)).any());
  color::ColorSpace gray = color::srgbSpace();
  gray.gray = true;
  CHECK_FALSE(makeLutSpace(gray).any()); // a gray profile keeps its RGB: no way back
}

TEST_CASE("lut_space: withoutASpaceItIsTheOldFunctionBitForBit", "[lut_space]")
{
  const LutPass half = makeLutPass(invertLut(), 50.0f);
  for (float v : {0.0f, 13.0f, 128.0f, 200.5f, 255.0f})
  {
    float a[3] = {v, 255.0f - v, 0.5f * v}, b[3] = {a[0], a[1], a[2]};
    applyLutPixel(half, a[0], a[1], a[2]);
    applyLutPixel(half, LutSpace{}, b[0], b[1], b[2]);
    CHECK((a[0] == b[0] && a[1] == b[1] && a[2] == b[2]));
  }
}

TEST_CASE("lut_space: aLutThatDoesNothingLeavesAWideGamutColorAlone", "[lut_space]")
{
  // Display P3 (250, 100, 100): a red sRGB cannot hold. A convert -> LUT -> convert back would clip it into
  // sRGB and could not give the saturation back; carrying only the LUT's change leaves it as it was.
  const LutSpace space = makeLutSpace(color::makeSpace(Known::DisplayP3));
  REQUIRE(space.any());
  const LutPass pass = makeLutPass(doNothingLut(), 100.0f);
  float r = 250.0f, g = 100.0f, b = 100.0f;
  applyLutPixel(pass, space, r, g, b);
  CHECK((closeTo(r, 250.0f, 0.01f) && closeTo(g, 100.0f, 0.01f) && closeTo(b, 100.0f, 0.01f)));

  // The plain wrap (what this replaced) really would have lost it.
  float nr = 250.0f, ng = 100.0f, nb = 100.0f;
  space.toSrgb->convert(nr, ng, nb);
  applyLutPixel(pass, nr, ng, nb);
  space.fromSrgb->convert(nr, ng, nb);
  CHECK(std::fabs(nr - 250.0f) > 5.0f);
}

TEST_CASE("lut_space: theLutSeesTheNeutralAxisAsNeutral", "[lut_space]")
{
  // ProPhoto has a gamma-1.8 curve: its mid gray is a different number in sRGB. The LUT (an inversion)
  // must act on the sRGB number, and the result must stay neutral in the picture's space.
  const LutSpace space = makeLutSpace(color::makeSpace(Known::ProPhoto));
  REQUIRE(space.any());
  float r = 128.0f, g = 128.0f, b = 128.0f;
  applyLutPixel(makeLutPass(invertLut(), 100.0f), space, r, g, b);

  float s[3] = {128.0f, 128.0f, 128.0f};
  space.toSrgb->convert(s[0], s[1], s[2]); // the gray as sRGB sees it
  float e[3] = {255.0f - s[0], 255.0f - s[1], 255.0f - s[2]};
  space.fromSrgb->convert(e[0], e[1], e[2]); // inverted there, back in the picture's space
  CHECK((closeTo(r, e[0], 0.6f) && closeTo(g, e[1], 0.6f) && closeTo(b, e[2], 0.6f)));
  CHECK((closeTo(r, g, 0.3f) && closeTo(g, b, 0.3f)));
  CHECK_FALSE(closeTo(r, 255.0f - 128.0f, 2.0f)); // not the plain inversion: the space mattered
}

TEST_CASE("lut_space: theResultStaysInRange", "[lut_space]")
{
  const LutSpace space = makeLutSpace(color::makeSpace(Known::DisplayP3));
  const LutPass pass = makeLutPass(invertLut(), 100.0f);
  for (int r = 0; r <= 255; r += 51)
    for (int g = 0; g <= 255; g += 51)
      for (int b = 0; b <= 255; b += 51)
      {
        float x = static_cast<float>(r), y = static_cast<float>(g), z = static_cast<float>(b);
        applyLutPixel(pass, space, x, y, z);
        CHECK((x >= 0.0f && x <= 255.0f && y >= 0.0f && y <= 255.0f && z >= 0.0f && z <= 255.0f));
      }
}

TEST_CASE("lut_space: theColorPassKeepsItWhenALutIsSwappedIn", "[lut_space]")
{
  const LutSpace space = makeLutSpace(color::makeSpace(Known::DisplayP3));
  const RenderParams base = AdjustmentSet{}.buildRenderParams(nullptr, space);
  CHECK(base.color.lutSpace.any());                                  // kept with no LUT on
  CHECK_FALSE(AdjustmentSet{}.buildRenderParams(nullptr).color.lutSpace.any()); // the default: none

  // A LUT preview swaps its own table in on a copy of the picture's pass; it still runs in the space.
  const LutPass inv = makeLutPass(invertLut(), 100.0f);
  const ColorPass q = colorPassWithLut(base.color, inv);
  REQUIRE(q.lut.any());
  CHECK(q.lutSpace.any());

  float px[4] = {250.0f, 100.0f, 100.0f, 255.0f};
  applyColorPassF(q, px, 4);
  float ref[3] = {250.0f, 100.0f, 100.0f};
  applyLutPixel(inv, space, ref[0], ref[1], ref[2]);
  CHECK((closeTo(px[0], ref[0], 1e-3f) && closeTo(px[1], ref[1], 1e-3f) && closeTo(px[2], ref[2], 1e-3f)));
  CHECK(px[3] == 255.0f);
}

TEST_CASE("lut_space: aRenderOfAProPhotoPictureUsesIt", "[lut_space]")
{
  Image16 src(4, 4);
  for (size_t i = 0; i < src.pixels.size(); i += 4)
  {
    src.pixels[i] = src.pixels[i + 1] = src.pixels[i + 2] = static_cast<uint16_t>(100 * 257);
    src.pixels[i + 3] = 65535;
  }
  const auto render = [&](const LutSpace &space) {
    RenderParams rp = AdjustmentSet{}.buildRenderParams(nullptr, space);
    rp.color = colorPassWithLut(rp.color, makeLutPass(invertLut(), 100.0f));
    return renderToDisplay(src, rp);
  };
  const auto plain = render(LutSpace{});
  const auto wrapped = render(makeLutSpace(color::makeSpace(Known::ProPhoto)));
  REQUIRE((plain && wrapped));
  CHECK((plain->pixels[0] == 155 && plain->pixels[1] == 155 && plain->pixels[2] == 155)); // 255 - 100
  CHECK(std::abs(int(wrapped->pixels[0]) - 155) > 4);                                      // another number
  CHECK((wrapped->pixels[0] == wrapped->pixels[1] && wrapped->pixels[1] == wrapped->pixels[2])); // still gray
}
} // namespace lut_space_cases
