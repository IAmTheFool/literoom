// cases/output_transform.inc - included from literoom_test.cpp.
// the OutputTransform argument of renderToDisplay / renderToImage16 (render/output_transform.hpp), the
// Before view's displayCopy, and the dither (decision D5).
//
// What is pinned:
//   * no transform, an identity transform and a default OutputTransform all give the render of before
//     now, bit for bit (8 and 16 bits), so the golden render test cannot move for an sRGB picture;
//   * a conversion is applied once, after everything else, exactly as cms::Transform::apply on the
//     finished levels; renderToImage16 converts too;
//   * a Display P3 picture of sRGB red (CSS Color 4: 0.9175 0.2003 0.1386) shows as sRGB red;
//   * dither: whole levels never move, the pattern is the same on every render and for every block
//     size, a fraction is spread in proportion to its size, 16-bit results ignore it.

#include "engine/color/cms.hpp"
#include "engine/color/color_space.hpp"
#include "engine/core/image16_convert.hpp" // narrowImage, widenImage
#include "engine/render/output_transform.hpp"
#include "engine/render/render.hpp" // AdjustmentSet, renderToDisplay

#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

namespace output_transform_cases
{
using color::Known;

// A 16-bit picture with every kind of value: a ramp, saturated colors, and in-between samples that are
// not whole 8-bit levels.
static Image16 mixedPicture(int w = 61, int h = 37)
{
  Image16 im(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint16_t *p = &im.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint16_t>((x * 65535) / (w - 1));
      p[1] = static_cast<uint16_t>((y * 65535) / (h - 1));
      p[2] = static_cast<uint16_t>(((x + y) * 9973) % 65536);
      p[3] = static_cast<uint16_t>(65535 - x * 7);
    }
  return im;
}

// No edits. (A default RenderParams is not that: its tone tables are empty.)
static RenderParams noEdits() { return AdjustmentSet{}.buildRenderParams(nullptr); }

// Exposure, Saturation and a Vignette: tone, the color pass and the film effects all run.
static RenderParams someEdits()
{
  AdjustmentSet set;
  set.set(AdjId::Exposure, 20.0f);
  set.set(AdjId::Saturation, 30.0f);
  set.set(AdjId::Vignette, -40.0f);
  return set.buildRenderParams(nullptr);
}

static std::shared_ptr<const cms::Transform> conv(Known from, Known to)
{
  return std::make_shared<const cms::Transform>(cms::build(color::makeSpace(from), color::makeSpace(to)));
}

template <class Img> static bool same(const Img &a, const Img &b)
{
  return a.width == b.width && a.height == b.height && a.pixels == b.pixels;
}

TEST_CASE("output_transform: no transform, a default one and an identity are the old render", "[output_transform]")
{
  const Image16 src = mixedPicture();
  const RenderParams rp = someEdits();
  const auto plain8 = renderToDisplay(src, rp);
  const auto plain16 = renderToImage16(src, rp);

  OutputTransform none;
  CHECK(none.none());
  CHECK(same(*plain8, *renderToDisplay(src, rp, nullptr, 0, none)));

  OutputTransform id;
  id.cms = conv(Known::Srgb, Known::Srgb);
  REQUIRE(id.cms->identity);
  CHECK(id.none());
  CHECK(same(*plain8, *renderToDisplay(src, rp, nullptr, 0, id)));
  CHECK(same(*plain16, *renderToImage16(src, rp, nullptr, 0, id)));

  // An sRGB profile as real files carry it (colorants rounded to 4 digits) is still the identity.
  color::ColorSpace rounded = color::makeSpace(Known::Srgb);
  for (double &v : rounded.toXyz)
    v = std::round(v * 1e4) / 1e4;
  CHECK(cms::build(rounded, color::srgbSpace()).identity);

  // displayCopy with nothing to do is narrowImage, byte for byte.
  CHECK(same(*displayCopy(src), narrowImage(src)));
  CHECK(same(*displayCopy(src, id), narrowImage(src)));
}

TEST_CASE("output_transform: the conversion is the last step, on the finished levels", "[output_transform]")
{
  const Image16 src = mixedPicture();
  const RenderParams rp = noEdits(); // the levels reaching the output step are the source's
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  REQUIRE_FALSE(ot.cms->identity);

  std::vector<float> lv(src.pixels.size());
  samplesToLevels(src.pixels.data(), lv.data(), lv.size());
  ot.cms->apply(lv.data(), lv.size());
  std::vector<uint8_t> want8(lv.size());
  std::vector<uint16_t> want16(lv.size());
  levelsToSamples(lv.data(), want8.data(), lv.size());
  levelsToSamples(lv.data(), want16.data(), lv.size());

  const auto got8 = renderToDisplay(src, rp, nullptr, 0, ot);
  const auto got16 = renderToImage16(src, rp, nullptr, 0, ot);
  CHECK(got8->pixels == want8);
  CHECK(got16->pixels == want16);
  CHECK(displayCopy(src, ot)->pixels == want8); // the Before view agrees with the render
  CHECK_FALSE(got8->pixels == narrowImage(src).pixels);

  // Alpha is never touched.
  bool alphaKept = true;
  for (size_t i = 3; i < src.pixels.size(); i += 4)
    alphaKept = alphaKept && got16->pixels[i] == src.pixels[i];
  CHECK(alphaKept);
}

TEST_CASE("output_transform: a Display P3 picture of sRGB red shows as sRGB red", "[output_transform]")
{
  // CSS Color 4: sRGB red is color(display-p3 0.9175 0.2003 0.1386).
  Image16 src(4, 4);
  for (size_t i = 0; i < src.pixels.size(); i += 4)
  {
    src.pixels[i] = static_cast<uint16_t>(std::lround(0.9175 * 65535));
    src.pixels[i + 1] = static_cast<uint16_t>(std::lround(0.2003 * 65535));
    src.pixels[i + 2] = static_cast<uint16_t>(std::lround(0.1386 * 65535));
    src.pixels[i + 3] = 65535;
  }
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  const auto img = renderToDisplay(src, noEdits(), nullptr, 0, ot);
  CHECK(img->pixels[0] >= 254);
  CHECK(img->pixels[1] <= 1);
  CHECK(img->pixels[2] <= 1);
  // Unconverted, the same numbers would be shown as a dull brick red.
  CHECK(renderToDisplay(src, noEdits())->pixels[0] == 234);
}

TEST_CASE("output_transform: dither never moves a whole level", "[output_transform]")
{
  const Image16 src = widenImage(narrowImage(mixedPicture())); // every sample a whole 8-bit level
  OutputTransform ot;
  ot.dither = true;
  CHECK_FALSE(ot.none());
  CHECK(same(*renderToDisplay(src, noEdits(), nullptr, 0, ot), narrowImage(src)));
  CHECK(same(*displayCopy(src, ot), narrowImage(src)));
}

TEST_CASE("output_transform: dither is deterministic, block-independent and 8-bit only", "[output_transform]")
{
  const Image16 src = mixedPicture(300, 300); // more than one block of rows
  OutputTransform ot;
  ot.cms = conv(Known::AdobeRgb, Known::Srgb);
  ot.dither = true;
  const auto a = renderToDisplay(src, noEdits(), nullptr, 0, ot);
  const auto b = renderToDisplay(src, noEdits(), nullptr, 0, ot);
  CHECK(same(*a, *b));

  // Pixel by pixel, the offset depends on its position only (not on where a block started).
  std::vector<float> lv(src.pixels.size());
  samplesToLevels(src.pixels.data(), lv.data(), lv.size());
  output_transform::applyOutput(ot, lv.data(), lv.size() / 4, 0, src.width, true);
  std::vector<uint8_t> whole(lv.size());
  levelsToSamples(lv.data(), whole.data(), lv.size());
  CHECK(a->pixels == whole);

  // Within one level of the undithered conversion.
  OutputTransform plain = ot;
  plain.dither = false;
  const auto u = renderToDisplay(src, noEdits(), nullptr, 0, plain);
  int worst = 0;
  for (size_t i = 0; i < u->pixels.size(); ++i)
    worst = std::max(worst, std::abs(int(u->pixels[i]) - int(a->pixels[i])));
  CHECK(worst <= 1);
  CHECK_FALSE(same(*a, *u)); // and it did something

  // A 16-bit result ignores the flag.
  CHECK(same(*renderToImage16(src, noEdits(), nullptr, 0, ot),
             *renderToImage16(src, noEdits(), nullptr, 0, plain)));
}

TEST_CASE("output_transform: dither spreads a fraction in proportion to its size", "[output_transform]")
{
  // A flat 100.3 levels: about 30 % of the samples round up to 101, the rest to 100.
  const int W = 128, H = 128;
  std::vector<float> q(static_cast<size_t>(W) * H * 4, 100.3f);
  output_transform::ditherBlock(q.data(), static_cast<size_t>(W) * H, 0, W);
  std::vector<uint8_t> o(q.size());
  levelsToSamples(q.data(), o.data(), q.size());
  size_t up = 0, n = 0;
  for (size_t i = 0; i < o.size(); ++i)
  {
    if (i % 4 == 3)
      continue;
    CHECK((o[i] == 100 || o[i] == 101));
    up += o[i] == 101;
    ++n;
  }
  const double share = static_cast<double>(up) / static_cast<double>(n);
  CHECK(share > 0.27);
  CHECK(share < 0.33);
  // The offsets stay inside [-0.5, 0.5).
  for (uint32_t y = 0; y < 64; ++y)
    for (uint32_t x = 0; x < 64; ++x)
      for (int c = 0; c < 3; ++c)
      {
        const float d = output_transform::ditherOffset(x, y, c);
        CHECK((d >= -0.5f && d < 0.5f));
      }
}
} // namespace output_transform_cases
