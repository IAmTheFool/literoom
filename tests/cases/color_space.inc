// cases/color_space.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace color_space_cases
// so they cannot collide with other cases.
//
// engine/color/color_space.hpp: transfer curves, the primaries-to-XYZ matrix, and the classification of a
// space as one of the well-known ones. Where a number is checked it comes from somewhere that is not this
// header's own arithmetic: the sRGB standard's values, hand-worked curve points, and the independent
// colorant math in tests/icc_fixture.hpp (written separately, in the test tree).

#include "engine/color/color_space.hpp"

#include "icc_fixture.hpp"

#include <cmath>
#include <vector>

namespace color_space_cases
{
static bool approx(double a, double b, double tol = 1e-9) { return std::fabs(a - b) <= tol; }

TEST_CASE("color_space: matrixAlgebra", "[color_space]")
{
  using namespace color;
  CHECK(approx(det(kIdentity), 1.0));
  const Mat3 m = rgbToXyzD50(kSrgbPrimaries);
  const Mat3 product = mul(inverse(m), m);
  for (size_t i = 0; i < 9; ++i)
    CHECK(approx(product[i], kIdentity[i], 1e-12));
  // A singular matrix has no inverse: the identity comes back (callers test det() first).
  const Mat3 flat{1, 2, 3, 2, 4, 6, 0, 0, 1};
  CHECK(approx(det(flat), 0.0));
  CHECK(inverse(flat) == kIdentity);
  const Xyz v = mulVec(m, {1, 1, 1});
  CHECK(approx(v.x, kPcsWhite.x, 1e-4)); // R = G = B = 1 is the D50 white
  CHECK(approx(v.y, kPcsWhite.y, 1e-4));
  CHECK(approx(v.z, kPcsWhite.z, 1e-4));
}

TEST_CASE("color_space: bradford", "[color_space]")
{
  using namespace color;
  // From D50 to D50 changes nothing.
  const Mat3 same = bradfordToPcs(kPcsWhite);
  for (size_t i = 0; i < 9; ++i)
    CHECK(approx(same[i], kIdentity[i], 1e-12));
  // From D65, the D65 white lands on the D50 white.
  const Xyz w65 = xyzOf(kD65);
  const Xyz out = mulVec(bradfordToPcs(w65), w65);
  CHECK(approx(out.x, kPcsWhite.x, 1e-9));
  CHECK(approx(out.y, kPcsWhite.y, 1e-9));
  CHECK(approx(out.z, kPcsWhite.z, 1e-9));
}

TEST_CASE("color_space: matrixMatchesTheIndependentColorantMath", "[color_space]")
{
  struct Case
  {
    const char *label;
    color::Primaries ours;
    icc_fixture::Primaries theirs;
  };
  using namespace icc_fixture;
  const Case cases[] = {
      {"srgb", color::kSrgbPrimaries, kSrgb},         {"p3", color::kDisplayP3Primaries, kDisplayP3},
      {"adobe", color::kAdobeRgbPrimaries, kAdobeRgb}, {"prophoto", color::kProPhotoPrimaries, kProPhoto},
      {"rec2020", color::kRec2020Primaries, kRec2020}};
  for (const Case &c : cases)
  {
    INFO(c.label);
    const color::Mat3 m = color::rgbToXyzD50(c.ours);
    const Colorants ref = colorantsOf(c.theirs);
    // Row-major: the red colorant is the first COLUMN.
    CHECK(approx(m[0], ref.r.x, 1e-9));
    CHECK(approx(m[3], ref.r.y, 1e-9));
    CHECK(approx(m[6], ref.r.z, 1e-9));
    CHECK(approx(m[1], ref.g.x, 1e-9));
    CHECK(approx(m[4], ref.g.y, 1e-9));
    CHECK(approx(m[7], ref.g.z, 1e-9));
    CHECK(approx(m[2], ref.b.x, 1e-9));
    CHECK(approx(m[5], ref.b.y, 1e-9));
    CHECK(approx(m[8], ref.b.z, 1e-9));
  }
}

TEST_CASE("color_space: transferCurves", "[color_space]")
{
  using namespace color;
  const Transfer s = Transfer::srgb();
  CHECK(approx(s.decode(0.0), 0.0));
  CHECK(approx(s.decode(1.0), 1.0, 1e-12));
  CHECK(approx(s.decode(0.04045), 0.0031308, 1e-6)); // where the linear part ends
  CHECK(approx(s.decode(0.02), 0.02 / 12.92));       // inside the linear part
  CHECK(approx(s.decode(0.5), 0.2140411, 1e-6));     // the usual mid-gray value
  CHECK(approx(s.decode(-1.0), 0.0));                // input is clamped to 0..1
  CHECK(approx(s.decode(2.0), 1.0, 1e-12));

  CHECK(approx(Transfer::makeGamma(2.2).decode(0.5), std::pow(0.5, 2.2)));
  CHECK(Transfer::makeGamma(1.0).kind == Transfer::Kind::Linear); // gamma 1 is the identity
  CHECK(approx(Transfer::linear().decode(0.37), 0.37));

  const Transfer b = Transfer::bt709();
  CHECK(approx(b.decode(0.05), 0.05 / 4.5, 1e-9));    // the linear toe (below 0.081 encoded)
  CHECK(approx(b.decode(0.081), 0.018, 5e-4));        // ...ends at 0.018 linear; the standard's two pieces meet to within 0.0003
  CHECK(approx(b.decode(1.0), 1.0, 1e-9));
  CHECK(approx(b.decode(0.5), std::pow((0.5 + 0.099) / 1.099, 1.0 / 0.45), 1e-9));
}

TEST_CASE("color_space: parametricCurveTypes", "[color_space]")
{
  using namespace color;
  const auto para = [](int type, std::array<double, 7> p)
  {
    Transfer t;
    t.kind = Transfer::Kind::Parametric;
    t.funcType = type;
    t.p = p;
    return t;
  };
  // g a b c d e f
  CHECK(approx(para(0, {2, 1, 0, 0, 0, 0, 0}).decode(0.5), 0.25));                       // Y = X^g
  CHECK(approx(para(1, {2, 1, -0.2, 0, 0, 0, 0}).decode(0.1), 0.0));                     // below -b/a: 0
  CHECK(approx(para(1, {2, 1, -0.2, 0, 0, 0, 0}).decode(0.5), 0.09));                    // (aX + b)^g
  CHECK(approx(para(2, {2, 1, -0.2, 0.1, 0, 0, 0}).decode(0.1), 0.1));                   // below: c
  CHECK(approx(para(2, {2, 1, -0.2, 0.1, 0, 0, 0}).decode(0.5), 0.19));                  // + c
  CHECK(approx(para(3, {2, 1, 0, 0.5, 0.5, 0, 0}).decode(0.4), 0.2));                    // below d: cX
  CHECK(approx(para(3, {2, 1, 0, 0.5, 0.5, 0, 0}).decode(0.6), 0.36));                   // (aX + b)^g
  CHECK(approx(para(4, {2, 1, 0, 0.5, 0.5, 0.1, 0.01}).decode(0.4), 0.21));              // below d: cX + f
  CHECK(approx(para(4, {2, 1, 0, 0.5, 0.5, 0.1, 0.01}).decode(0.6), 0.46));              // (aX + b)^g + e
}

TEST_CASE("color_space: tableCurves", "[color_space]")
{
  using namespace color;
  Transfer t;
  t.kind = Transfer::Kind::Table;
  t.table = {0.0f, 0.25f, 1.0f}; // entries at 0, 0.5, 1
  CHECK(approx(t.decode(0.0), 0.0));
  CHECK(approx(t.decode(0.25), 0.125)); // halfway between entries 0 and 1
  CHECK(approx(t.decode(0.5), 0.25));
  CHECK(approx(t.decode(0.75), 0.625));
  CHECK(approx(t.decode(1.0), 1.0));
  t.table = {0.4f}; // one entry: a constant
  CHECK(approx(t.decode(0.9), 0.4, 1e-6));
  t.table.clear(); // none: the identity
  CHECK(approx(t.decode(0.9), 0.9));
}

TEST_CASE("color_space: similarCurves", "[color_space]")
{
  using namespace color;
  // sRGB written as a table of 1024 samples is the same curve as the formula...
  Transfer table;
  table.kind = Transfer::Kind::Table;
  for (int i = 0; i < 1024; ++i)
    table.table.push_back(static_cast<float>(icc_fixture::srgbDecode(i / 1023.0)));
  CHECK(similar(Transfer::srgb(), table));
  // ...and so are Adobe RGB's 563/256 and a plain 2.2.
  CHECK(similar(Transfer::makeGamma(563.0 / 256.0), Transfer::makeGamma(2.2)));
  // But sRGB is not gamma 2.2, nor 1.8, nor linear, nor BT.709.
  CHECK(!similar(Transfer::srgb(), Transfer::makeGamma(2.2)));
  CHECK(!similar(Transfer::srgb(), Transfer::makeGamma(1.8)));
  CHECK(!similar(Transfer::srgb(), Transfer::linear()));
  CHECK(!similar(Transfer::srgb(), Transfer::bt709()));
  CHECK(similar(Transfer::srgb(), Transfer::srgb()));
}

TEST_CASE("color_space: classifyTheKnownSpaces", "[color_space]")
{
  using namespace color;
  for (const Known k : {Known::Srgb, Known::DisplayP3, Known::AdobeRgb, Known::ProPhoto, Known::Rec2020})
  {
    INFO(knownName(k));
    CHECK(classify(makeSpace(k)) == k);
    CHECK(classifyPrimaries(makeSpace(k).toXyz) == k);
  }
  CHECK(std::string(knownName(Known::Srgb)) == "sRGB");
  CHECK(std::string(knownName(Known::DisplayP3)) == "Display P3");
  CHECK(std::string(knownName(Known::AdobeRgb)) == "Adobe RGB (1998)");
  CHECK(std::string(knownName(Known::Other)) == "custom");
  // Rec.2020 is also recognized with the BT.709 curve it is often written with.
  ColorSpace r = makeSpace(Known::Rec2020);
  r.trc = {Transfer::bt709(), Transfer::bt709(), Transfer::bt709()};
  CHECK(classify(r) == Known::Rec2020);
}

TEST_CASE("color_space: classifyUsesTheNumbersNotTheName", "[color_space]")
{
  using namespace color;
  const auto withCurve = [](Known primaries, const Transfer &t)
  {
    ColorSpace s = makeSpace(primaries);
    s.trc = {t, t, t};
    return s;
  };
  // Right primaries, wrong curve: not the well-known space.
  CHECK(classify(withCurve(Known::Srgb, Transfer::makeGamma(2.2))) == Known::Other);
  CHECK(classify(withCurve(Known::Srgb, Transfer::linear())) == Known::Other);
  CHECK(classify(withCurve(Known::DisplayP3, Transfer::makeGamma(2.2))) == Known::Other);
  CHECK(classify(withCurve(Known::AdobeRgb, Transfer::srgb())) == Known::Other);
  CHECK(classify(withCurve(Known::Rec2020, Transfer::srgb())) == Known::Other);
  // But the primaries alone are still told apart (what a PNG's cHRM gives).
  CHECK(classifyPrimaries(withCurve(Known::Srgb, Transfer::linear()).toXyz) == Known::Srgb);
  // One channel with the wrong curve is not sRGB.
  ColorSpace odd = makeSpace(Known::Srgb);
  odd.trc[1] = Transfer::makeGamma(1.8);
  CHECK(classify(odd) == Known::Other);
  // A profile maker's rounding is tolerated, a different space is not.
  ColorSpace slightlyOff = makeSpace(Known::Srgb);
  slightlyOff.toXyz[0] += 0.002;
  slightlyOff.toXyz[4] -= 0.002;
  CHECK(classify(slightlyOff) == Known::Srgb);
  ColorSpace wayOff = makeSpace(Known::Srgb);
  wayOff.toXyz[0] += 0.02;
  CHECK(classify(wayOff) == Known::Other);
  // A gray space is never one of the RGB spaces.
  ColorSpace g = makeSpace(Known::Srgb);
  g.gray = true;
  CHECK(classify(g) == Known::Other);
}

TEST_CASE("color_space: makeSpaceFromPrimariesAndCurve", "[color_space]")
{
  using namespace color;
  const ColorSpace s = makeSpace(kDisplayP3Primaries, Transfer::srgb());
  CHECK(classify(s) == Known::DisplayP3);
  const ColorSpace u = makeSpace(kSrgbPrimaries, Transfer::makeGamma(1.8));
  CHECK(classify(u) == Known::Other);
  CHECK(approx(u.trc[2].gamma, 1.8));
}

TEST_CASE("color_space: aProfileStartsOutUntaggedSrgb", "[color_space]")
{
  using namespace color;
  const ColorProfile p;
  CHECK(p.origin == Origin::Untagged);
  CHECK(!p.tagged());
  CHECK(p.known == Known::Srgb);
  CHECK(p.supported);
  CHECK(p.icc.empty());
  CHECK(classify(p.space) == Known::Srgb);
  ColorProfile q;
  q.origin = Origin::Icc;
  CHECK(q.tagged());
}
} // namespace color_space_cases
