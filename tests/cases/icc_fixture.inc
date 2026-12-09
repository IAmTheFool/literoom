// cases/icc_fixture.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace icc_fixture_cases
// so they cannot collide with other cases.
//
// tests/icc_fixture.hpp is a test-only builder of ICC profiles (the oracle the ICC reader and the color
// transform are tested against in the color-management work). These cases test the BUILDER: if it wrote a
// wrong header, a wrong colorant or a broken tag table, every later test built on it would be wrong in the
// same way and still pass. So each property is checked against a number that does not come from the
// builder's own code: the ICC layout rules, the published D50 colorants, the sRGB curve.
//
// The builder is read back here with a few lines of byte reading, and, for the description tag, with the
// engine's own color_tag::iccDescription (v2 text and v4 multi-localized), which already exists.

#include "icc_fixture.hpp"

#include "engine/io/color_tag.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace icc_fixture_cases
{
using namespace icc_fixture;

static uint32_t be32(const Bytes &b, size_t at)
{
  return (uint32_t{b[at]} << 24) | (uint32_t{b[at + 1]} << 16) | (uint32_t{b[at + 2]} << 8) | uint32_t{b[at + 3]};
}
static uint32_t be16(const Bytes &b, size_t at) { return (uint32_t{b[at]} << 8) | uint32_t{b[at + 1]}; }
static double s15(const Bytes &b, size_t at) { return static_cast<int32_t>(be32(b, at)) / 65536.0; }
static std::string sigAt(const Bytes &b, size_t at) { return std::string(reinterpret_cast<const char *>(&b[at]), 4); }

struct TagRef
{
  std::string sig;
  size_t off = 0, size = 0;
};
static std::vector<TagRef> tagsOf(const Bytes &b)
{
  std::vector<TagRef> out;
  const uint32_t n = be32(b, 128);
  for (uint32_t i = 0; i < n; ++i)
  {
    const size_t at = 132 + size_t{12} * i;
    out.push_back({sigAt(b, at), be32(b, at + 4), be32(b, at + 8)});
  }
  return out;
}
static const TagRef *findTag(const std::vector<TagRef> &t, const char *sig)
{
  for (const TagRef &r : t)
    if (r.sig == sig)
      return &r;
  return nullptr;
}
static TagRef tagOf(const Bytes &b, const char *sig)
{
  const std::vector<TagRef> t = tagsOf(b);
  const TagRef *r = findTag(t, sig);
  return r ? *r : TagRef{};
}
static Xyz xyzOfTag(const Bytes &b, const TagRef &t)
{
  return {s15(b, t.off + 8), s15(b, t.off + 12), s15(b, t.off + 16)};
}

struct Named
{
  const char *label;
  Bytes bytes;
};
static std::vector<Named> everyProfile()
{
  return {{"srgb v2", srgb(false)},     {"srgb v4", srgb(true)}, {"p3", displayP3()},      {"p3 v4", displayP3(true)},
          {"adobe", adobeRgb()},        {"prophoto", proPhoto()}, {"rec2020", rec2020()},  {"linear", linearSrgb()},
          {"gray", gray()},             {"lut", lutOnly()},       {"cmyk", cmyk()}};
}

TEST_CASE("icc_fixture: headerIsValid", "[icc_fixture]")
{
  for (const Named &p : everyProfile())
  {
    INFO(p.label);
    const Bytes &b = p.bytes;
    REQUIRE(b.size() > 132);
    CHECK(be32(b, 0) == b.size());                  // the size field is the real size
    CHECK(b.size() % 4 == 0);                       // profiles are padded to 4 bytes
    CHECK(sigAt(b, 36) == "acsp");                  // the file signature
    CHECK(sigAt(b, 12) == "mntr");                  // device class
    CHECK(sigAt(b, 20) == "XYZ ");                  // profile connection space
    CHECK(be32(b, 68) == 0x0000F6D6u);              // PCS illuminant D50: 0.9642
    CHECK(be32(b, 72) == 0x00010000u);              //                     1.0
    CHECK(be32(b, 76) == 0x0000D32Du);              //                     0.8249
    CHECK(be16(b, 24) == 2024u);                    // a plausible creation date
    CHECK((be32(b, 8) == 0x02400000u || be32(b, 8) == 0x04200000u));
    for (size_t i = 100; i < 128; ++i)              // reserved bytes are zero
      CHECK(b[i] == 0);
  }
}

TEST_CASE("icc_fixture: dataSpaceAndVersion", "[icc_fixture]")
{
  CHECK(sigAt(srgb(false), 16) == "RGB ");
  CHECK(be32(srgb(false), 8) == 0x02400000u);
  CHECK(be32(srgb(true), 8) == 0x04200000u);
  CHECK(sigAt(gray(), 16) == "GRAY");
  CHECK(sigAt(cmyk(), 16) == "CMYK");
  CHECK(sigAt(lutOnly(), 16) == "RGB ");
}

TEST_CASE("icc_fixture: tagTable", "[icc_fixture]")
{
  for (const Named &p : everyProfile())
  {
    INFO(p.label);
    const Bytes &b = p.bytes;
    const std::vector<TagRef> tags = tagsOf(b);
    REQUIRE(!tags.empty());
    // The table ends before the first data block.
    const size_t tableEnd = 132 + size_t{12} * tags.size();
    for (const TagRef &t : tags)
    {
      CHECK(t.off % 4 == 0);                 // every tag starts on a 4-byte boundary
      CHECK(t.off >= tableEnd);              // after the table
      CHECK(t.size >= 8);                    // a type signature and 4 reserved bytes at least
      CHECK(t.off + t.size <= b.size());     // inside the file
    }
    // Two tags either share one block exactly (the three curves) or do not overlap at all.
    for (size_t i = 0; i < tags.size(); ++i)
      for (size_t j = i + 1; j < tags.size(); ++j)
      {
        const bool same = tags[i].off == tags[j].off && tags[i].size == tags[j].size;
        const bool apart = tags[i].off + tags[i].size <= tags[j].off || tags[j].off + tags[j].size <= tags[i].off;
        CHECK((same || apart));
      }
    // Every tag's data starts with a four-character type signature that is printable.
    for (const TagRef &t : tags)
      for (size_t k = 0; k < 4; ++k)
        CHECK((b[t.off + k] >= 0x20 && b[t.off + k] < 0x7F));
  }
}

TEST_CASE("icc_fixture: whichTagsEachKindHas", "[icc_fixture]")
{
  const char *matrixTags[] = {"desc", "cprt", "wtpt", "rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"};
  for (const bool v4 : {false, true})
  {
    const Bytes b = srgb(v4);
    const auto t = tagsOf(b);
    for (const char *sig : matrixTags)
    {
      INFO(sig);
      CHECK(findTag(t, sig) != nullptr);
    }
    CHECK((findTag(t, "chad") != nullptr) == v4); // only v4 carries the adaptation matrix
    CHECK(findTag(t, "A2B0") == nullptr);
    // Real profiles point the three curve tags at one block.
    CHECK(findTag(t, "rTRC")->off == findTag(t, "gTRC")->off);
    CHECK(findTag(t, "rTRC")->off == findTag(t, "bTRC")->off);
  }
  {
    const auto t = tagsOf(gray());
    CHECK(findTag(t, "kTRC") != nullptr);
    CHECK(findTag(t, "wtpt") != nullptr);
    CHECK(findTag(t, "rXYZ") == nullptr);
    CHECK(findTag(t, "rTRC") == nullptr);
  }
  {
    const auto t = tagsOf(lutOnly());
    CHECK(findTag(t, "A2B0") != nullptr);
    CHECK(findTag(t, "rXYZ") == nullptr);
    CHECK(sigAt(lutOnly(), findTag(t, "A2B0")->off) == "mft1");
    CHECK(findTag(t, "A2B0")->size == size_t{1608}); // 48 + 3 * 256 + 2^3 * 3 + 3 * 256
  }
  {
    // A profile with BOTH a matrix and a LUT (what a v4 sRGB "perceptual" profile looks like).
    Spec s = srgbSpec(true);
    s.lutTag = true;
    const auto t = tagsOf(build(s));
    CHECK(findTag(t, "rXYZ") != nullptr);
    CHECK(findTag(t, "A2B0") != nullptr);
  }
  {
    // Unshared curves: three separate blocks.
    Spec s = srgbSpec();
    s.shareCurves = false;
    const auto t = tagsOf(build(s));
    CHECK(findTag(t, "rTRC")->off != findTag(t, "gTRC")->off);
    CHECK(findTag(t, "gTRC")->off != findTag(t, "bTRC")->off);
  }
}

TEST_CASE("icc_fixture: descriptionRoundTrip", "[icc_fixture]")
{
  // The engine's own reader of the 'desc' tag: v2 text and v4 multi-localized.
  CHECK(color_tag::iccDescription(srgb(false).data(), srgb(false).size()) == "sRGB IEC61966-2.1");
  CHECK(color_tag::iccDescription(srgb(true).data(), srgb(true).size()) == "sRGB v4 test");
  const Bytes p3 = displayP3(), p3v4 = displayP3(true), adobe = adobeRgb(), pro = proPhoto(), g = gray(), lut = lutOnly("My LUT");
  CHECK(color_tag::iccDescription(p3.data(), p3.size()) == "Display P3");
  CHECK(color_tag::iccDescription(p3v4.data(), p3v4.size()) == "Display P3");
  CHECK(color_tag::iccDescription(adobe.data(), adobe.size()) == "Adobe RGB (1998)");
  CHECK(color_tag::iccDescription(pro.data(), pro.size()) == "ProPhoto RGB");
  CHECK(color_tag::iccDescription(g.data(), g.size()) == "Gray gamma");
  CHECK(color_tag::iccDescription(lut.data(), lut.size()) == "My LUT");
  // A name over the PNG limit is cut by the reader, not by the builder.
  Spec s = srgbSpec();
  s.name = std::string(100, 'x');
  const Bytes longName = build(s);
  CHECK(color_tag::iccDescription(longName.data(), longName.size()).size() == color_tag::kProfileNameMax);
}

TEST_CASE("icc_fixture: colorantsMatchThePublishedOnes", "[icc_fixture]")
{
  struct Case
  {
    const char *label;
    Bytes bytes;
    Colorants published;
  };
  const Case cases[] = {{"sRGB", srgb(), kPublishedSrgb},
                        {"Display P3", displayP3(), kPublishedDisplayP3},
                        {"Adobe RGB", adobeRgb(), kPublishedAdobeRgb},
                        {"ProPhoto", proPhoto(), kPublishedProPhoto}};
  for (const Case &c : cases)
  {
    INFO(c.label);
    const auto t = tagsOf(c.bytes);
    const Xyz r = xyzOfTag(c.bytes, *findTag(t, "rXYZ"));
    const Xyz g = xyzOfTag(c.bytes, *findTag(t, "gXYZ"));
    const Xyz b = xyzOfTag(c.bytes, *findTag(t, "bXYZ"));
    const auto closeTo = [](double a, double e) { return std::fabs(a - e) <= 1.2e-3; };
    CHECK(closeTo(r.x, c.published.r.x));
    CHECK(closeTo(r.y, c.published.r.y));
    CHECK(closeTo(r.z, c.published.r.z));
    CHECK(closeTo(g.x, c.published.g.x));
    CHECK(closeTo(g.y, c.published.g.y));
    CHECK(closeTo(g.z, c.published.g.z));
    CHECK(closeTo(b.x, c.published.b.x));
    CHECK(closeTo(b.y, c.published.b.y));
    CHECK(closeTo(b.z, c.published.b.z));
    // The matrix property that needs no reference: R = G = B = 1 is the PCS white, to the file's own precision.
    CHECK(std::fabs(r.x + g.x + b.x - kPcsWhite.x) < 2e-4);
    CHECK(std::fabs(r.y + g.y + b.y - kPcsWhite.y) < 2e-4);
    CHECK(std::fabs(r.z + g.z + b.z - kPcsWhite.z) < 2e-4);
    // The white point tag is the PCS white.
    const Xyz w = xyzOfTag(c.bytes, *findTag(t, "wtpt"));
    CHECK(std::fabs(w.x - kPcsWhite.x) < 2e-5);
    CHECK(std::fabs(w.y - kPcsWhite.y) < 2e-5);
    CHECK(std::fabs(w.z - kPcsWhite.z) < 2e-5);
  }
}

TEST_CASE("icc_fixture: colorantMathIsIndependentOfTheWhiteItStartedFrom", "[icc_fixture]")
{
  // ProPhoto is already D50: Bradford leaves it alone, so its colorants are the plain primaries' matrix.
  const Colorants pro = colorantsOf(kProPhoto);
  CHECK(std::fabs(pro.r.y - 0.2880) < 1e-3);
  // The same primaries with the white declared as D65 instead must come out different (the adaptation
  // really runs), but still add up to the PCS white.
  Primaries odd = kSrgb;
  odd.white = kD50xy;
  const Colorants a = colorantsOf(kSrgb), b = colorantsOf(odd);
  CHECK(std::fabs(a.r.x - b.r.x) > 1e-3);
  CHECK(std::fabs(b.r.x + b.g.x + b.b.x - kPcsWhite.x) < 1e-9);
  CHECK(std::fabs(b.r.y + b.g.y + b.b.y - kPcsWhite.y) < 1e-9);
  CHECK(std::fabs(b.r.z + b.g.z + b.b.z - kPcsWhite.z) < 1e-9);
}

TEST_CASE("icc_fixture: curves", "[icc_fixture]")
{
  {
    // v2 sRGB: a 1024-entry table sampled from the sRGB function.
    const Bytes b = srgb();
    const auto t = tagsOf(b);
    const TagRef &c = *findTag(t, "rTRC");
    CHECK(sigAt(b, c.off) == "curv");
    REQUIRE(be32(b, c.off + 8) == 1024u);
    CHECK(c.size == size_t{12 + 2 * 1024});
    CHECK(be16(b, c.off + 12) == 0u);
    CHECK(be16(b, c.off + 12 + 2 * 1023) == 65535u);
    uint32_t prev = 0;
    for (size_t i = 0; i < 1024; ++i)
    {
      const uint32_t v = be16(b, c.off + 12 + 2 * i);
      CHECK(v >= prev); // monotonic
      prev = v;
    }
    // The middle: encoded 512/1023 decodes to the sRGB function's value, to one table step.
    const double want = srgbDecode(512.0 / 1023.0) * 65535.0;
    CHECK(std::fabs(static_cast<double>(be16(b, c.off + 12 + 2 * 512)) - want) <= 1.0);
    // The knee: encoded 0.04045 is where the linear part ends, 0.04045 / 12.92 = 0.0031308.
    CHECK(std::fabs(srgbDecode(0.04045) - 0.0031308) < 1e-6);
  }
  {
    // v4 sRGB: a parametric curve, type 3, with the sRGB numbers.
    const Bytes b = srgb(true);
    const TagRef c = tagOf(b, "rTRC");
    CHECK(sigAt(b, c.off) == "para");
    CHECK(be16(b, c.off + 8) == 3u);
    CHECK(std::fabs(s15(b, c.off + 12) - 2.4) < 1e-4);
    CHECK(std::fabs(s15(b, c.off + 16) - 1.0 / 1.055) < 1e-4);
    CHECK(std::fabs(s15(b, c.off + 20) - 0.055 / 1.055) < 1e-4);
    CHECK(std::fabs(s15(b, c.off + 24) - 1.0 / 12.92) < 1e-4);
    CHECK(std::fabs(s15(b, c.off + 28) - 0.04045) < 1e-4);
  }
  {
    // Gamma curves: one entry, u8Fixed8. Adobe RGB is 563 / 256 = 2.19921875 = 0x0233; ProPhoto 1.8 = 0x01CD.
    const Bytes a = adobeRgb(), p = proPhoto(), r = rec2020();
    const TagRef ca = tagOf(a, "rTRC"), cp = tagOf(p, "rTRC"), cr = tagOf(r, "rTRC");
    CHECK(be32(a, ca.off + 8) == 1u);
    CHECK(be16(a, ca.off + 12) == 0x0233u);
    CHECK(be32(p, cp.off + 8) == 1u);
    CHECK(be16(p, cp.off + 12) == 0x01CDu);
    CHECK(be16(r, cr.off + 12) == static_cast<uint32_t>(std::lround(2.4 * 256))); // 614
  }
  {
    // A linear curve is a 'curv' with no entries: the identity.
    const Bytes b = linearSrgb();
    const TagRef c = tagOf(b, "rTRC");
    CHECK(sigAt(b, c.off) == "curv");
    CHECK(be32(b, c.off + 8) == 0u);
  }
  {
    // A gray profile has its curve under kTRC.
    const Bytes b = gray(1.8);
    const TagRef c = tagOf(b, "kTRC");
    CHECK(be16(b, c.off + 12) == 0x01CDu);
  }
  {
    // A hand-made table is written as given.
    Spec s = srgbSpec();
    s.trc = trcTable({0, 1000, 65535});
    const Bytes b = build(s);
    const TagRef c = tagOf(b, "rTRC");
    CHECK(be32(b, c.off + 8) == 3u);
    CHECK(be16(b, c.off + 14) == 1000u);
  }
}

TEST_CASE("icc_fixture: profilesThatShouldBeToldApartAreDifferent", "[icc_fixture]")
{
  // sRGB and its linear twin: same colorants, different curve. A reader that only looks at primaries
  // would call the linear one sRGB, which is the mistake this pair exists to catch.
  const Bytes s = srgb(), l = linearSrgb();
  const auto ts = tagsOf(s), tl = tagsOf(l);
  const Xyz rs = xyzOfTag(s, *findTag(ts, "rXYZ")), rl = xyzOfTag(l, *findTag(tl, "rXYZ"));
  CHECK(std::fabs(rs.x - rl.x) < 1e-9);
  CHECK(be32(s, findTag(ts, "rTRC")->off + 8) != be32(l, findTag(tl, "rTRC")->off + 8));
  // sRGB and Display P3: same curve (the sRGB one), different primaries.
  const Bytes p3 = displayP3();
  const auto tp = tagsOf(p3);
  CHECK(xyzOfTag(p3, *findTag(tp, "rXYZ")).x > rs.x + 0.05);
  CHECK(be32(p3, findTag(tp, "rTRC")->off + 8) == be32(s, findTag(ts, "rTRC")->off + 8));
  // Deterministic: building twice gives the same bytes.
  CHECK(srgb() == srgb());
  CHECK(adobeRgb() == adobeRgb());
}

} // namespace icc_fixture_cases
