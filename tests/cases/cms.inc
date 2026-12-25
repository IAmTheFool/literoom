// cases/cms.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace cms_cases
// so they cannot collide with other cases.
//
// engine/color/cms.hpp, the transform engine:
//   * encode() is the inverse of every kind of curve (gamma, the parametric types, tables);
//   * the tables against an exact double-precision reference built here from Transfer::decode and the
//     matrix math: within a quarter of a 16-bit step, on every 16-bit neutral and on random colors,
//     for every pair of the well-known spaces (see "accuracy" for the one place it is looser);
//   * identity: the same space, an sRGB profile as profile makers write it, and a synthesized one;
//   * round trips A -> B -> A, and colors against published numbers that do not come from this code
//     (CSS Color 4's display-p3 values of the sRGB primaries, Photoshop's Adobe RGB values);
//   * clipping, alpha, NaN, a gray source and a target that cannot be converted to.

#include "engine/color/cms.hpp"
#include "engine/color/color_space.hpp"
#include "engine/core/pixel_math.hpp"
#include "engine/io/icc.hpp"

#include "icc_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <random>
#include <vector>

namespace cms_cases
{
using color::Known;

static const Known kAll[] = {Known::Srgb, Known::DisplayP3, Known::AdobeRgb, Known::ProPhoto, Known::Rec2020};

// The exact conversion of one color, in double, straight from the definitions.
static void reference(const color::ColorSpace &from, const color::ColorSpace &to, const double in[3], double out[3])
{
  const color::Mat3 m = color::mul(color::inverse(to.toXyz), from.toXyz);
  double lin[3];
  for (int c = 0; c < 3; ++c)
    lin[c] = from.trc[c].decode(in[c] / 255.0);
  for (int c = 0; c < 3; ++c)
  {
    double y = m[c * 3] * lin[0] + m[c * 3 + 1] * lin[1] + m[c * 3 + 2] * lin[2];
    y = y < 0.0 ? 0.0 : (y > 1.0 ? 1.0 : y);
    out[c] = 255.0 * cms::encode(to.trc[c], y);
  }
}

static void run(const cms::Transform &t, float &r, float &g, float &b)
{
  float px[4] = {r, g, b, 0.5f};
  t.apply(px, 4);
  r = px[0];
  g = px[1];
  b = px[2];
}

static color::ColorSpace parsed(const std::vector<uint8_t> &bytes)
{
  const icc::Profile p = icc::parse(bytes.data(), bytes.size());
  REQUIRE(p.usable());
  return p.space;
}

TEST_CASE("cms: encodeInvertsEveryKindOfCurve", "[cms]")
{
  std::vector<color::Transfer> curves = {color::Transfer::linear(), color::Transfer::makeGamma(2.2),
                                         color::Transfer::makeGamma(1.8), color::Transfer::srgb(),
                                         color::Transfer::bt709()};
  color::Transfer t1;
  t1.kind = color::Transfer::Kind::Parametric;
  t1.funcType = 1;
  t1.p = {2.0, 0.9, 0.1, 0, 0, 0, 0};
  curves.push_back(t1);
  color::Transfer t2 = t1;
  t2.funcType = 2;
  t2.p = {2.4, 0.95, 0.05, 0.01, 0, 0, 0};
  curves.push_back(t2);
  color::Transfer t4 = color::Transfer::srgb();
  t4.funcType = 4;
  t4.p[5] = 0.002; // e
  t4.p[6] = 0.001; // f
  curves.push_back(t4);
  color::Transfer table;
  table.kind = color::Transfer::Kind::Table;
  for (int i = 0; i < 256; ++i)
    table.table.push_back(static_cast<float>(std::pow(i / 255.0, 2.2)));
  curves.push_back(table);
  color::Transfer damaged = color::Transfer::srgb(); // a = 0: no analytic inverse, bisection takes over
  damaged.p[1] = 0.0;
  curves.push_back(damaged);

  for (size_t k = 0; k < curves.size(); ++k)
  {
    const color::Transfer &t = curves[k];
    const double lo = t.decode(0.0), hi = t.decode(1.0);
    for (int i = 0; i <= 1000; ++i)
    {
      const double e = i / 1000.0, y = t.decode(e);
      if (y <= lo || y >= hi)
        continue; // flat ends (the damaged curve) have no single inverse
      INFO("curve " << k << " at " << e);
      CHECK(t.decode(cms::encode(t, y)) == within(y, 1e-9 + 1e-7 * y));
    }
    CHECK(cms::encode(t, -1.0) == 0.0);
    CHECK(cms::encode(t, 2.0) == 1.0);
    CHECK(cms::encode(t, std::nan("")) == 0.0);
  }
}

TEST_CASE("cms: accuracyAgainstTheExactMath", "[cms]")
{
  // A quarter of a 16-bit step, in levels. The tables meet it everywhere except where an out-of-gamut
  // color cancels to a few levels above black: there the target curve is steep enough that 1e-7 of
  // interpolation in linear light is a hundredth of a level (as in any CMS); bounded separately.
  const double kQuarterStep = 0.25 / kU16PerLevel;
  std::mt19937 rng(7);
  std::uniform_real_distribution<double> level(0.0, 255.0);
  for (const Known a : kAll)
    for (const Known b : kAll)
    {
      if (a == b)
        continue;
      const color::ColorSpace from = color::makeSpace(a), to = color::makeSpace(b);
      const cms::Transform t = cms::build(from, to);
      REQUIRE(t.ok);
      REQUIRE_FALSE(t.identity);
      double worstNeutral = 0.0, worstColor = 0.0, worstNearBlack = 0.0;
      for (int v = 0; v <= 65535; ++v) // every 16-bit neutral
      {
        const double in[3] = {u16ToLevels(uint16_t(v)), u16ToLevels(uint16_t(v)), u16ToLevels(uint16_t(v))};
        double ref[3];
        reference(from, to, in, ref);
        float r = float(in[0]), g = float(in[1]), bl = float(in[2]);
        run(t, r, g, bl);
        worstNeutral = std::max({worstNeutral, std::fabs(r - ref[0]), std::fabs(g - ref[1]), std::fabs(bl - ref[2])});
      }
      for (int i = 0; i < 20000; ++i)
      {
        const double in[3] = {level(rng), level(rng), level(rng)};
        double ref[3];
        reference(from, to, in, ref);
        float r = float(in[0]), g = float(in[1]), bl = float(in[2]);
        run(t, r, g, bl);
        const double err = std::max({std::fabs(r - ref[0]), std::fabs(g - ref[1]), std::fabs(bl - ref[2])});
        const bool nearBlack = (ref[0] > 0.0 && ref[0] < 8.0) || (ref[1] > 0.0 && ref[1] < 8.0) ||
                               (ref[2] > 0.0 && ref[2] < 8.0);
        (nearBlack ? worstNearBlack : worstColor) = std::max(nearBlack ? worstNearBlack : worstColor, err);
      }
      INFO(color::knownName(a) << " -> " << color::knownName(b));
      CHECK(worstNeutral <= kQuarterStep);
      CHECK(worstColor <= kQuarterStep);
      CHECK(worstNearBlack <= 0.05);
    }
}

TEST_CASE("cms: identity", "[cms]")
{
  SECTION("the same space is no conversion")
  {
    for (const Known k : kAll)
    {
      const cms::Transform t = cms::build(color::makeSpace(k), color::makeSpace(k));
      CHECK(t.ok);
      CHECK(t.identity);
    }
  }
  SECTION("sRGB as profile makers write it is sRGB")
  {
    const color::ColorSpace &srgb = color::srgbSpace();
    CHECK(cms::build(parsed(icc_fixture::srgb(false)), srgb).identity); // 1024-entry table, v2
    CHECK(cms::build(parsed(icc_fixture::srgb(true)), srgb).identity);  // parametric, v4
    CHECK(cms::build(parsed(icc_fixture::displayP3()), color::makeSpace(Known::DisplayP3)).identity);
    CHECK(cms::build(parsed(icc_fixture::adobeRgb()), color::makeSpace(Known::AdobeRgb)).identity);

    // The colorants of the published sRGB profile, printed to 4 digits: off by ~1e-4 from the exact
    // matrix, which is close to half a level on saturated colors through the sRGB toe. Still sRGB.
    const auto &pc = icc_fixture::kPublishedSrgb;
    color::ColorSpace printed = srgb;
    printed.toXyz = {pc.r.x, pc.g.x, pc.b.x, pc.r.y, pc.g.y, pc.b.y, pc.r.z, pc.g.z, pc.b.z};
    REQUIRE(color::classify(printed) == Known::Srgb);
    CHECK(cms::build(printed, srgb).identity);
  }
  SECTION("identity does not touch a single bit")
  {
    const cms::Transform t = cms::build(color::srgbSpace(), color::srgbSpace());
    std::vector<float> px = {0.1f, 17.25f, 254.9f, 0.3f, -3.0f, 300.0f, std::nanf(""), 1.0f};
    const std::vector<float> before = px;
    t.apply(px.data(), px.size());
    for (size_t i = 0; i < px.size(); ++i)
      CHECK(std::memcmp(&px[i], &before[i], sizeof(float)) == 0);
  }
  SECTION("different spaces are never identity")
  {
    CHECK_FALSE(cms::build(parsed(icc_fixture::linearSrgb()), color::srgbSpace()).identity);
    CHECK_FALSE(cms::build(color::makeSpace(Known::DisplayP3), color::srgbSpace()).identity);
    CHECK_FALSE(cms::build(color::srgbSpace(), color::makeSpace(Known::AdobeRgb)).identity);
    // sRGB primaries with gamma 2.2: close to sRGB, but not within a quarter level.
    CHECK_FALSE(cms::build(color::makeSpace(color::kSrgbPrimaries, color::Transfer::makeGamma(2.2)),
                           color::srgbSpace())
                    .identity);
  }
}

TEST_CASE("cms: roundTrips", "[cms]")
{
  // A -> B -> A for colors inside both gamuts: every 8-bit color on a 17^3 grid starting in the smaller
  // space, and every 8-bit neutral.
  struct Pair
  {
    Known inner, outer; // not `small`: <rpcndr.h> defines it as `char` on Windows
  };
  const Pair pairs[] = {{Known::Srgb, Known::DisplayP3}, {Known::Srgb, Known::AdobeRgb},
                        {Known::Srgb, Known::ProPhoto},  {Known::Srgb, Known::Rec2020},
                        {Known::AdobeRgb, Known::ProPhoto}};
  for (const Pair &p : pairs)
  {
    // `outer` holds all of `inner` exactly when no entry of the matrix is negative. (Not true of Display P3
    // in Rec. 2020 or ProPhoto: P3's red sits on or just past their red-green edges, so it is clipped by
    // a thousandth, by design.)
    const color::Mat3 m = color::mul(color::inverse(color::makeSpace(p.outer).toXyz), color::makeSpace(p.inner).toXyz);
    for (const double v : m)
      REQUIRE(v >= -1e-9); // (sRGB and P3 share a blue: that entry is 0 give or take rounding)
    const cms::Transform there = cms::build(color::makeSpace(p.inner), color::makeSpace(p.outer)),
                         back = cms::build(color::makeSpace(p.outer), color::makeSpace(p.inner));
    // A channel that has to come back as (nearly) 0 next to a bright one is found by cancellation, and the
    // target curve is steep there: 1e-7 in linear light is a few tenths of a level just above black. So
    // the tight bound is for channels from 8 levels up; below that, no 8-bit value may change.
    double worst = 0.0, worstNearBlack = 0.0;
    const auto probe = [&](float r, float g, float b) {
      float out[3] = {r, g, b};
      const float in[3] = {r, g, b};
      run(there, out[0], out[1], out[2]);
      run(back, out[0], out[1], out[2]);
      for (int c = 0; c < 3; ++c)
      {
        double &w = in[c] >= 8.0f ? worst : worstNearBlack;
        w = std::max(w, double(std::fabs(out[c] - in[c])));
      }
    };
    for (int v = 0; v < 256; ++v)
      probe(float(v), float(v), float(v));
    for (int r = 0; r <= 16; ++r)
      for (int g = 0; g <= 16; ++g)
        for (int b = 0; b <= 16; ++b)
          probe(std::min(255.f, r * 16.f), std::min(255.f, g * 16.f), std::min(255.f, b * 16.f));
    INFO(color::knownName(p.inner) << " -> " << color::knownName(p.outer) << " -> back");
    CHECK(worst <= 0.02);
    CHECK(worstNearBlack <= 0.4);
  }

  SECTION("Display P3's red is (just) outside Rec. 2020 and ProPhoto")
  {
    for (const Known outer : {Known::Rec2020, Known::ProPhoto})
    {
      const color::Mat3 m = color::mul(color::inverse(color::makeSpace(outer).toXyz),
                                       color::makeSpace(Known::DisplayP3).toXyz);
      CHECK(std::min({m[3], m[6]}) < 0.0); // P3 red -> a little negative green or blue
      CHECK(std::min({m[3], m[6]}) > -0.005);
    }
  }
  SECTION("16-bit: every 16-bit neutral comes back to the same 16-bit code")
  {
    const cms::Transform there = cms::build(color::srgbSpace(), color::makeSpace(Known::AdobeRgb)),
                         back = cms::build(color::makeSpace(Known::AdobeRgb), color::srgbSpace());
    int moved = 0;
    for (int v = 0; v <= 65535; ++v)
    {
      float r = u16ToLevels(uint16_t(v)), g = r, b = r;
      run(there, r, g, b);
      run(back, r, g, b);
      if (std::lround(r * kU16PerLevel) != v || std::lround(b * kU16PerLevel) != v)
        ++moved;
    }
    CHECK(moved == 0);
  }
}

TEST_CASE("cms: publishedColors", "[cms]")
{
  SECTION("the sRGB primaries in Display P3 (CSS Color 4)")
  {
    const cms::Transform t = cms::build(color::srgbSpace(), color::makeSpace(Known::DisplayP3));
    const struct
    {
      float in[3];
      double p3[3];
    } cases[] = {{{255, 0, 0}, {0.9175, 0.2003, 0.1386}},
                 {{0, 255, 0}, {0.4584, 0.9853, 0.2983}},
                 {{0, 0, 255}, {0.0000, 0.0000, 0.9596}}};
    for (const auto &c : cases)
    {
      float r = c.in[0], g = c.in[1], b = c.in[2];
      run(t, r, g, b);
      CHECK(r / 255.0 == within(c.p3[0], 0.0002));
      CHECK(g / 255.0 == within(c.p3[1], 0.0002));
      CHECK(b / 255.0 == within(c.p3[2], 0.0002));
    }
  }
  SECTION("the sRGB primaries in Adobe RGB (Photoshop, relative colorimetric)")
  {
    const cms::Transform t = cms::build(color::srgbSpace(), color::makeSpace(Known::AdobeRgb));
    const struct
    {
      float in[3];
      int adobe[3];
    } cases[] = {{{255, 0, 0}, {219, 0, 0}}, {{0, 255, 0}, {144, 255, 60}}, {{0, 0, 255}, {0, 0, 250}}};
    for (const auto &c : cases)
    {
      float r = c.in[0], g = c.in[1], b = c.in[2];
      run(t, r, g, b);
      CHECK(std::lround(r) == c.adobe[0]);
      CHECK(std::lround(g) == c.adobe[1]);
      CHECK(std::lround(b) == c.adobe[2]);
    }
  }
  SECTION("white and black stay put, neutrals stay neutral (all of these spaces share a white)")
  {
    for (const Known a : kAll)
      for (const Known b : kAll)
      {
        const cms::Transform t = cms::build(color::makeSpace(a), color::makeSpace(b));
        for (const float v : {0.0f, 255.0f})
        {
          float r = v, g = v, bl = v;
          run(t, r, g, bl);
          CHECK(r == within(v, 0.001));
          CHECK(g == within(v, 0.001));
          CHECK(bl == within(v, 0.001));
        }
        float r = 128, g = 128, bl = 128;
        run(t, r, g, bl);
        CHECK(g == within(r, 0.001));
        CHECK(bl == within(r, 0.001));
      }
  }
}

TEST_CASE("cms: clippingAlphaAndBadInput", "[cms]")
{
  const cms::Transform t = cms::build(color::makeSpace(Known::DisplayP3), color::srgbSpace());
  SECTION("a color outside the target is clipped per channel (D4)")
  {
    float r = 255, g = 0, b = 0; // P3 red is outside sRGB: green and blue would go below 0
    run(t, r, g, b);
    CHECK(r == within(255.0, 0.001));
    CHECK(g == 0.0f);
    CHECK(b == 0.0f);
  }
  SECTION("alpha is untouched, a partial pixel at the end is left alone")
  {
    std::vector<float> px = {200, 100, 50, 0.25f, 10, 20, 30, 1.0f, 99, 98};
    t.apply(px.data(), px.size());
    CHECK(px[3] == 0.25f);
    CHECK(px[7] == 1.0f);
    CHECK(px[8] == 99.0f);
    CHECK(px[9] == 98.0f);
  }
  SECTION("whatever comes in, 0..255 comes out")
  {
    std::vector<float> px = {-50, 400, std::nanf(""), 1, std::numeric_limits<float>::infinity(),
                             -std::numeric_limits<float>::infinity(), 1e30f, 1};
    t.apply(px.data(), px.size());
    for (size_t i = 0; i < px.size(); ++i)
    {
      if (i % 4 == 3)
        continue;
      CHECK(std::isfinite(px[i]));
      CHECK(px[i] >= 0.0f);
      CHECK(px[i] <= 255.0f);
    }
  }
  SECTION("in place on whole blocks: the same as one pixel at a time")
  {
    std::mt19937 rng(3);
    std::uniform_real_distribution<float> lv(0.0f, 255.0f);
    std::vector<float> block(4 * 1000);
    for (float &v : block)
      v = lv(rng);
    std::vector<float> single = block;
    t.apply(block.data(), block.size());
    for (size_t i = 0; i < single.size(); i += 4)
      t.convert(single[i], single[i + 1], single[i + 2]);
    CHECK(block == single);
  }
}

TEST_CASE("cms: graySourceAndImpossibleTargets", "[cms]")
{
  SECTION("a gray source converts the curve and keeps the edits' color")
  {
    const color::ColorSpace gray = parsed(icc_fixture::gray(2.2));
    REQUIRE(gray.gray);
    const cms::Transform t = cms::build(gray, color::srgbSpace());
    REQUIRE(t.ok);
    REQUIRE_FALSE(t.identity);
    float r = 128, g = 128, b = 128;
    run(t, r, g, b);
    // The fixture stores gamma 2.2 as u8Fixed8 (563/256), so the expectation uses the curve as read.
    const double expect = 255.0 * cms::encode(color::Transfer::srgb(), gray.trc[0].decode(128.0 / 255.0));
    CHECK(r == within(expect, 0.01));
    CHECK(g == within(expect, 0.01));
    CHECK(b == within(expect, 0.01));
    float tr = 200, tg = 120, tb = 60; // a toned gray: still warm after the conversion
    run(t, tr, tg, tb);
    CHECK(tr > tg);
    CHECK(tg > tb);
  }
  SECTION("a gray target cannot be converted to")
  {
    const cms::Transform t = cms::build(color::srgbSpace(), parsed(icc_fixture::gray(2.2)));
    CHECK_FALSE(t.ok);
    CHECK(t.identity);
    CHECK_FALSE(t.problem.empty());
  }
  SECTION("neither can primaries that do not span a space")
  {
    color::ColorSpace flat = color::srgbSpace();
    flat.toXyz = {0.4, 0.4, 0.2, 0.2, 0.2, 0.1, 0.0, 0.0, 0.0};
    const cms::Transform t = cms::build(color::srgbSpace(), flat);
    CHECK_FALSE(t.ok);
    CHECK(t.identity);
  }
}
} // namespace cms_cases

TEST_CASE("cms: soft proof clips, and can mark, what the proof space cannot hold", "[cms]")
{
  const color::ColorSpace wide = color::makeSpace(color::Known::DisplayP3);
  const color::ColorSpace srgb = color::srgbSpace();
  OutputTransform ot;
  ot.proof = std::make_shared<const cms::Transform>(cms::build(wide, srgb));
  ot.cms = std::make_shared<const cms::Transform>(cms::build(srgb, wide));
  CHECK(ot.converts());
  CHECK(ot.proof->outOfGamut(255, 0, 0));      // P3's pure red is outside sRGB
  CHECK(!ot.proof->outOfGamut(128, 128, 128)); // grays are inside
  CHECK(!ot.cms->outOfGamut(255, 0, 0));       // sRGB red is inside P3

  float px[8] = {255, 0, 0, 255, 128, 128, 128, 255};
  output_transform::applyOutput(ot, px, 2, 0, 2, false);
  CHECK(px[0] < 250.0f); // the clipped red is no longer P3's pure red
  CHECK(std::fabs(px[4] - 128.0f) < 1.0f);

  ot.gamutWarning = true;
  float w[4] = {255, 0, 0, 255};
  output_transform::applyOutput(ot, w, 1, 0, 1, false);
  CHECK((w[0] == 255.0f && w[1] == 0.0f && w[2] == 255.0f));
}
