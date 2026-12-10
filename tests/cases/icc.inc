// cases/icc.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace icc_cases
// so they cannot collide with other cases.
//
// engine/io/icc.hpp, the ICC profile reader. The profiles come from tests/icc_fixture.hpp, which builds
// them from primaries and a curve and is itself tested against published numbers (cases/icc_fixture.inc),
// so a profile read back here can be compared with what it was built from:
//   * every kind: matrix / TRC (v2 and v4), gray, LUT only, a matrix profile that also carries a LUT, CMYK;
//   * the colors that come out: the matrix against the primaries, each curve against its formula, and the
//     classification (color::classify) of each named profile, including the one a name would get wrong
//     (a LINEAR profile called "sRGB linear");
//   * everything that can be wrong with a profile: too short, no signature, a size field that lies, a
//     broken tag table, a tag that points outside the file, a tag of the wrong type, curves that do not fit
//     their tag, parametric types that do not exist, colorants that do not span a space;
//   * damage: every truncation and a byte set to 0x00 and 0xFF at every position of every profile. Nothing
//     may crash or read out of range (the sanitizers in the test build see to that), and whatever comes
//     back usable must be sane (an invertible matrix for RGB, curves that decode to finite numbers).

#include "engine/color/color_space.hpp"
#include "engine/io/icc.hpp"

#include "icc_fixture.hpp"

#include <cmath>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace icc_cases
{
using Bytes = std::vector<uint8_t>;

static icc::Profile parseOf(const Bytes &b) { return icc::parse(b.data(), b.size()); }
static bool approx(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

// [offset, size] of a tag, found by walking the tag table (independent of icc.hpp).
static std::pair<size_t, size_t> tagRange(const Bytes &b, const char *sig)
{
  const auto be32 = [&](size_t at) {
    return (size_t{b[at]} << 24) | (size_t{b[at + 1]} << 16) | (size_t{b[at + 2]} << 8) | size_t{b[at + 3]};
  };
  const size_t n = be32(128);
  for (size_t i = 0; i < n; ++i)
  {
    const size_t at = 132 + 12 * i;
    if (std::string(reinterpret_cast<const char *>(&b[at]), 4) == sig)
      return {be32(at + 4), be32(at + 8)};
  }
  return {0, 0};
}
static void put32(Bytes &b, size_t at, uint32_t v)
{
  b[at] = static_cast<uint8_t>(v >> 24);
  b[at + 1] = static_cast<uint8_t>(v >> 16);
  b[at + 2] = static_cast<uint8_t>(v >> 8);
  b[at + 3] = static_cast<uint8_t>(v);
}

TEST_CASE("icc: theKindsOfProfile", "[icc]")
{
  struct Case
  {
    const char *label;
    Bytes bytes;
    icc::Kind kind;
    uint32_t major;
  };
  const Case cases[] = {
      {"srgb v2", icc_fixture::srgb(false), icc::Kind::Matrix, 2}, {"srgb v4", icc_fixture::srgb(true), icc::Kind::Matrix, 4},
      {"p3", icc_fixture::displayP3(), icc::Kind::Matrix, 2},      {"p3 v4", icc_fixture::displayP3(true), icc::Kind::Matrix, 4},
      {"adobe", icc_fixture::adobeRgb(), icc::Kind::Matrix, 2},    {"prophoto", icc_fixture::proPhoto(), icc::Kind::Matrix, 2},
      {"rec2020", icc_fixture::rec2020(), icc::Kind::Matrix, 2},   {"linear", icc_fixture::linearSrgb(), icc::Kind::Matrix, 2},
      {"gray", icc_fixture::gray(), icc::Kind::Gray, 2},           {"lut", icc_fixture::lutOnly(), icc::Kind::Lut, 2},
      {"cmyk", icc_fixture::cmyk(), icc::Kind::Unsupported, 2}};
  for (const Case &c : cases)
  {
    INFO(c.label);
    const icc::Profile p = parseOf(c.bytes);
    CHECK(p.kind == c.kind);
    CHECK(p.major == c.major);
    CHECK(p.deviceClass == "mntr");
    CHECK(p.pcs == "XYZ ");
    CHECK(p.usable() == (c.kind == icc::Kind::Matrix || c.kind == icc::Kind::Gray));
    if (!p.usable())
      CHECK(!p.problem.empty());
  }
  CHECK(parseOf(icc_fixture::srgb()).dataSpace == "RGB ");
  CHECK(parseOf(icc_fixture::gray()).dataSpace == "GRAY");
  CHECK(parseOf(icc_fixture::cmyk()).dataSpace == "CMYK");
}

TEST_CASE("icc: classificationOfTheNamedProfiles", "[icc]")
{
  using color::Known;
  const auto known = [](const Bytes &b) { return color::classify(parseOf(b).space); };
  CHECK(known(icc_fixture::srgb(false)) == Known::Srgb); // a 1024-entry table
  CHECK(known(icc_fixture::srgb(true)) == Known::Srgb);  // a parametric curve
  CHECK(known(icc_fixture::displayP3()) == Known::DisplayP3);
  CHECK(known(icc_fixture::displayP3(true)) == Known::DisplayP3);
  CHECK(known(icc_fixture::adobeRgb()) == Known::AdobeRgb);
  CHECK(known(icc_fixture::proPhoto()) == Known::ProPhoto);
  CHECK(known(icc_fixture::rec2020()) == Known::Rec2020);
  // sRGB primaries with a linear curve: NOT sRGB, whatever it is called.
  CHECK(known(icc_fixture::linearSrgb()) == Known::Other);
  icc_fixture::Spec s = icc_fixture::srgbSpec();
  s.name = "sRGB IEC61966-2.1";
  s.trc = icc_fixture::trcGamma(2.2); // the right name on the wrong curve
  CHECK(known(icc_fixture::build(s)) == Known::Other);
  s = icc_fixture::srgbSpec();
  s.name = "Totally Not sRGB";
  CHECK(known(icc_fixture::build(s)) == Known::Srgb); // the right colors under a wrong name
  CHECK(known(icc_fixture::gray()) == Known::Other);
}

TEST_CASE("icc: theColorsThatComeOut", "[icc]")
{
  {
    // The matrix is the primaries' matrix, to the precision of s15Fixed16 and the fixture's own rounding.
    const icc::Profile p = parseOf(icc_fixture::srgb());
    const color::Mat3 want = color::rgbToXyzD50(color::kSrgbPrimaries);
    for (size_t i = 0; i < 9; ++i)
      CHECK(approx(p.space.toXyz[i], want[i], 2e-5));
    CHECK(p.hasMatrix);
    CHECK(!p.hasLut);
    // v2 sRGB: a 1024-entry table; v4: a type-3 parametric curve with the sRGB numbers.
    CHECK(p.space.trc[0].kind == color::Transfer::Kind::Table);
    CHECK(p.space.trc[0].table.size() == 1024);
    for (const double e : {0.0, 0.02, 0.2, 0.5, 0.8, 1.0})
      CHECK(approx(p.space.trc[1].decode(e), icc_fixture::srgbDecode(e), 1e-3));
  }
  {
    const icc::Profile p = parseOf(icc_fixture::srgb(true));
    const color::Transfer &t = p.space.trc[2];
    CHECK(t.kind == color::Transfer::Kind::Parametric);
    CHECK(t.funcType == 3);
    CHECK(approx(t.p[0], 2.4, 1e-4));
    CHECK(approx(t.p[1], 1.0 / 1.055, 1e-4));
    CHECK(approx(t.p[4], 0.04045, 1e-4));
    CHECK(approx(t.decode(0.5), icc_fixture::srgbDecode(0.5), 1e-4));
  }
  {
    const icc::Profile p = parseOf(icc_fixture::adobeRgb());
    CHECK(p.space.trc[0].kind == color::Transfer::Kind::Gamma);
    CHECK(approx(p.space.trc[0].gamma, 563.0 / 256.0, 1e-9)); // the u8Fixed8 0x0233
    CHECK(approx(p.space.trc[0].decode(0.5), std::pow(0.5, 563.0 / 256.0), 1e-9));
  }
  {
    const icc::Profile p = parseOf(icc_fixture::linearSrgb());
    CHECK(p.space.trc[0].kind == color::Transfer::Kind::Linear);
    CHECK(approx(p.space.trc[0].decode(0.3), 0.3, 1e-12));
  }
  {
    const icc::Profile p = parseOf(icc_fixture::proPhoto());
    CHECK(approx(p.space.trc[1].gamma, 461.0 / 256.0, 1e-9)); // 1.8 as u8Fixed8 is 0x01CD = 1.80078
  }
  {
    // A hand-made table is read as written.
    icc_fixture::Spec s = icc_fixture::srgbSpec();
    s.trc = icc_fixture::trcTable({0, 16384, 65535});
    const icc::Profile p = parseOf(icc_fixture::build(s));
    REQUIRE(p.space.trc[0].table.size() == 3);
    CHECK(approx(p.space.trc[0].decode(0.5), 16384.0 / 65535.0, 1e-6));
  }
}

TEST_CASE("icc: grayProfiles", "[icc]")
{
  const icc::Profile p = parseOf(icc_fixture::gray(2.2));
  REQUIRE(p.kind == icc::Kind::Gray);
  CHECK(p.space.gray);
  CHECK(approx(p.space.trc[0].gamma, std::lround(2.2 * 256) / 256.0, 1e-9));
  CHECK(p.space.trc[0].gamma == p.space.trc[1].gamma);
  CHECK(p.space.trc[1].gamma == p.space.trc[2].gamma);
  // R = G = B = 1 is the D50 white.
  const color::Xyz w = color::mulVec(p.space.toXyz, {1, 1, 1});
  CHECK(approx(w.x, color::kPcsWhite.x, 1e-9));
  CHECK(approx(w.y, color::kPcsWhite.y, 1e-9));
  CHECK(approx(w.z, color::kPcsWhite.z, 1e-9));
  // A gray profile whose only tables are LUTs is a LUT profile, not usable.
  icc_fixture::Spec s;
  s.gray = true;
  s.lutTag = true;
  s.trc = icc_fixture::trcGamma(2.2);
  Bytes b = icc_fixture::build(s);
  CHECK(parseOf(b).kind == icc::Kind::Gray); // it has the curve too
}

TEST_CASE("icc: matrixAndLutTogether", "[icc]")
{
  // What a v4 sRGB "preference" profile looks like: both. The matrix is what is used.
  icc_fixture::Spec s = icc_fixture::srgbSpec(true);
  s.lutTag = true;
  const icc::Profile p = parseOf(icc_fixture::build(s));
  CHECK(p.kind == icc::Kind::Matrix);
  CHECK(p.hasMatrix);
  CHECK(p.hasLut);
  CHECK(color::classify(p.space) == color::Known::Srgb);
  // The LUT-only profile has no matrix, and is not converted.
  const icc::Profile l = parseOf(icc_fixture::lutOnly());
  CHECK(l.kind == icc::Kind::Lut);
  CHECK(!l.hasMatrix);
  CHECK(l.hasLut);
}

TEST_CASE("icc: names", "[icc]")
{
  CHECK(parseOf(icc_fixture::srgb(false)).name == "sRGB IEC61966-2.1");
  CHECK(parseOf(icc_fixture::srgb(true)).name == "sRGB v4 test");
  CHECK(parseOf(icc_fixture::displayP3(true)).name == "Display P3");
  CHECK(parseOf(icc_fixture::lutOnly("Coated FOGRA39")).name == "Coated FOGRA39");
  const Bytes b = icc_fixture::adobeRgb();
  CHECK(icc::description(b.data(), b.size()) == "Adobe RGB (1998)");
  CHECK(icc::description(nullptr, 0).empty());
  CHECK(icc::description(b.data(), 100).empty());
  // sanitizeName: printable ASCII only, trimmed, at most 79 characters.
  CHECK(icc::sanitizeName("  Display P3  ") == "Display P3");
  CHECK(icc::sanitizeName(std::string("a\x01" "b\xC3\xA9", 5)) == "a?b??");
  CHECK(icc::sanitizeName(std::string(200, 'x')).size() == icc::kProfileNameMax);
  CHECK(icc::sanitizeName("   ").empty());
}

TEST_CASE("icc: notAProfile", "[icc]")
{
  CHECK(icc::parse(nullptr, 0).kind == icc::Kind::Invalid);
  CHECK(icc::parse(nullptr, 500).kind == icc::Kind::Invalid);
  const Bytes good = icc_fixture::srgb();
  CHECK(icc::parse(good.data(), 131).kind == icc::Kind::Invalid);
  CHECK(icc::parse(good.data(), 0).kind == icc::Kind::Invalid);
  Bytes b = good;
  b[36] = 'x'; // no 'acsp'
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  CHECK(!parseOf(b).problem.empty());
  b = good;
  put32(b, 0, 100); // a size field smaller than a header
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, 0, static_cast<uint32_t>(good.size() + 1)); // claims more than there is: cut short
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  // Trailing bytes after the declared size are padding, not damage.
  b = good;
  b.insert(b.end(), 100, 0);
  CHECK(parseOf(b).kind == icc::Kind::Matrix);
  // A header with nothing behind it.
  Bytes header(good.begin(), good.begin() + 132);
  put32(header, 0, 132);
  put32(header, 128, 0); // no tags
  CHECK(parseOf(header).kind == icc::Kind::Invalid);
  // Tag counts that cannot be true.
  b = good;
  put32(b, 128, 1001);
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, 128, 100000);
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, 128, 0xFFFFFFFFu);
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  // Only a name: no colorants, no tables.
  icc_fixture::Spec s;
  s.matrixTags = false;
  CHECK(parseOf(icc_fixture::build(s)).kind == icc::Kind::Invalid);
}

TEST_CASE("icc: tagsThatLieAboutThemselves", "[icc]")
{
  const Bytes good = icc_fixture::srgb();
  const auto rx = tagRange(good, "rXYZ");
  const auto rt = tagRange(good, "rTRC");
  REQUIRE(rx.first != 0);
  REQUIRE(rt.first != 0);
  const auto tableEntry = [&](const char *sig)
  {
    const size_t n = (size_t{good[128]} << 24) | (size_t{good[129]} << 16) | (size_t{good[130]} << 8) | size_t{good[131]};
    for (size_t i = 0; i < n; ++i)
      if (std::string(reinterpret_cast<const char *>(&good[132 + 12 * i]), 4) == sig)
        return 132 + 12 * i;
    return size_t{0};
  };
  Bytes b = good;
  // A colorant tag that points past the end of the file: the matrix can't be read, and with no LUT the
  // profile is invalid (never an out-of-range read).
  put32(b, tableEntry("rXYZ") + 4, static_cast<uint32_t>(good.size() - 4));
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, tableEntry("rXYZ") + 4, 0xFFFFFFF0u); // an offset that would overflow a sum
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, tableEntry("rXYZ") + 8, 0xFFFFFFFFu); // a size that would overflow a sum
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, tableEntry("rXYZ") + 8, 12); // too small to hold three numbers
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  b[rx.first] = 'Z'; // the tag's type signature is not 'XYZ '
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, rx.first + 8, 0x7FFFFFFFu); // a colorant of 32768: not a colorant
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  b[rt.first] = 'q'; // a curve tag of an unknown type
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, rt.first + 8, 60000); // a table that claims more entries than the tag holds
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = good;
  put32(b, rt.first + 8, 100000); // more entries than any curve may have
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  // With a LUT present the same damage leaves a LUT profile, not garbage.
  icc_fixture::Spec s = icc_fixture::srgbSpec();
  s.lutTag = true;
  Bytes withLut = icc_fixture::build(s);
  const auto rx2 = tagRange(withLut, "rXYZ");
  withLut[rx2.first] = 'Z';
  CHECK(parseOf(withLut).kind == icc::Kind::Lut);
}

TEST_CASE("icc: curvesThatCannotBeRight", "[icc]")
{
  const auto withCurve = [](icc_fixture::Trc t) {
    icc_fixture::Spec s = icc_fixture::srgbSpec();
    s.trc = std::move(t);
    return icc_fixture::build(s);
  };
  // gamma 0 and gamma 100 (u8Fixed8): refused.
  Bytes b = withCurve(icc_fixture::trcGamma(2.2));
  const auto r = tagRange(b, "rTRC");
  b[r.first + 12] = 0;
  b[r.first + 13] = 0;
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  b = withCurve(icc_fixture::trcGamma(2.2));
  b[r.first + 12] = 100; // 100.0
  b[r.first + 13] = 0;
  CHECK(parseOf(b).kind == icc::Kind::Invalid);
  // Parametric curves: a type that does not exist, a gamma of 0, a divisor of 0.
  b = withCurve(icc_fixture::trcSrgbPara());
  const auto p = tagRange(b, "rTRC");
  Bytes bad = b;
  bad[p.first + 8] = 0;
  bad[p.first + 9] = 7; // type 7
  CHECK(parseOf(bad).kind == icc::Kind::Invalid);
  bad = b;
  put32(bad, p.first + 12, 0); // g = 0
  CHECK(parseOf(bad).kind == icc::Kind::Invalid);
  bad = b;
  put32(bad, p.first + 16, 0); // a = 0
  CHECK(parseOf(bad).kind == icc::Kind::Invalid);
  // Parameters that make the curve explode (a = 32767) are refused; ones that make the base negative
  // (b = -1) give a finite curve, never NaN.
  bad = b;
  put32(bad, p.first + 16, 0x7FFF0000u);
  CHECK(parseOf(bad).kind == icc::Kind::Invalid);
  bad = b;
  put32(bad, p.first + 20, 0xFFFF0000u);
  {
    const icc::Profile q = parseOf(bad);
    if (q.usable())
      for (const double e : {0.0, 0.3, 0.5, 1.0})
        CHECK(std::isfinite(q.space.trc[0].decode(e)));
  }
  // All five parametric types parse (the type-4 tag is 28 bytes of parameters).
  for (int type = 0; type <= 4; ++type)
  {
    Bytes c = b;
    c[p.first + 8] = 0;
    c[p.first + 9] = static_cast<uint8_t>(type);
    const icc::Profile q = parseOf(c);
    INFO(type);
    if (type <= 3)
      CHECK(q.kind == icc::Kind::Matrix);
    // type 4 needs 7 parameters = 12 + 28 bytes; the sRGB tag holds 12 + 20: refused
    else
      CHECK(q.kind == icc::Kind::Invalid);
  }
}

TEST_CASE("icc: colorantsThatDoNotSpanASpace", "[icc]")
{
  // The three colorants all zero: a singular matrix.
  Bytes b = icc_fixture::srgb();
  for (const char *sig : {"rXYZ", "gXYZ", "bXYZ"})
  {
    const auto t = tagRange(b, sig);
    for (size_t i = 8; i < 20; ++i)
      b[t.first + i] = 0;
  }
  const icc::Profile p = parseOf(b);
  CHECK(p.kind == icc::Kind::Invalid);
  CHECK(!p.problem.empty());
}

TEST_CASE("icc: everyTruncationAndEveryDamagedByte", "[icc]")
{
  const std::vector<Bytes> profiles = {icc_fixture::srgb(false), icc_fixture::srgb(true), icc_fixture::displayP3(true),
                                       icc_fixture::adobeRgb(),  icc_fixture::gray(),     icc_fixture::lutOnly(),
                                       icc_fixture::cmyk()};
  const auto sane = [](const icc::Profile &p)
  {
    if (!p.usable())
      return true;
    if (p.kind == icc::Kind::Gray ? !p.space.gray : !(std::fabs(color::det(p.space.toXyz)) > 1e-6)) // a gray matrix is rank 1 by design
      return false;
    for (const color::Transfer &t : p.space.trc)
      for (const double e : {0.0, 0.1, 0.5, 0.9, 1.0})
        if (!std::isfinite(t.decode(e)))
          return false;
    return true;
  };
  for (const Bytes &prof : profiles)
  {
    // A profile cut anywhere short of its declared size is invalid, never a crash.
    for (size_t n = 0; n < prof.size(); ++n)
    {
      const icc::Profile p = icc::parse(prof.data(), n);
      CHECK(p.kind == icc::Kind::Invalid);
    }
    // One byte set to 0x00 or 0xFF, at every position.
    for (size_t i = 0; i < prof.size(); ++i)
      for (const uint8_t v : {uint8_t{0x00}, uint8_t{0xFF}})
      {
        Bytes b = prof;
        b[i] = v;
        const icc::Profile p = parseOf(b);
        CHECK(sane(p));
      }
  }
}
} // namespace icc_cases
