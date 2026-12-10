// cases/icc_write.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace icc_write_cases
// so they cannot collide with other cases.
//
// engine/io/icc_write.hpp, the ICC synthesizer. The layout is checked by walking the bytes here, independently of the writer and of
// the reader; the colors by reading the profile back with engine/io/icc.hpp and comparing with the
// published colorants in tests/icc_fixture.hpp (which come from the standards, not from this code).

#include "engine/color/cms.hpp"
#include "engine/color/color_space.hpp"
#include "engine/io/icc.hpp"
#include "engine/io/icc_write.hpp"

#include "icc_fixture.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace icc_write_cases
{
using Bytes = std::vector<uint8_t>;
using color::Known;

static uint32_t be32(const Bytes &b, size_t at)
{
  return (uint32_t{b[at]} << 24) | (uint32_t{b[at + 1]} << 16) | (uint32_t{b[at + 2]} << 8) | uint32_t{b[at + 3]};
}
static std::string sig(const Bytes &b, size_t at) { return std::string(b.begin() + long(at), b.begin() + long(at) + 4); }

struct TagEntry
{
  std::string sig;
  uint32_t offset, size;
};
static std::vector<TagEntry> tags(const Bytes &b)
{
  std::vector<TagEntry> out;
  const uint32_t n = be32(b, 128);
  for (uint32_t i = 0; i < n; ++i)
    out.push_back({sig(b, 132 + 12 * i), be32(b, 136 + 12 * i), be32(b, 140 + 12 * i)});
  return out;
}

TEST_CASE("icc_write: layout", "[icc_write]")
{
  for (const Known k : {Known::Srgb, Known::DisplayP3, Known::AdobeRgb})
  {
    const Bytes b = icc_write::synthesize(k);
    INFO(color::knownName(k));
    REQUIRE(b.size() > 132);
    CHECK(be32(b, 0) == b.size());
    CHECK(b.size() % 4 == 0);
    CHECK(be32(b, 8) == 0x02400000u); // version 2.4
    CHECK(sig(b, 12) == "mntr");
    CHECK(sig(b, 16) == "RGB ");
    CHECK(sig(b, 20) == "XYZ ");
    CHECK(sig(b, 36) == "acsp");
    CHECK(be32(b, 68) == 0x0000F6D6u); // the D50 illuminant as the ICC writes it
    CHECK(be32(b, 72) == 0x00010000u);
    CHECK(be32(b, 76) == 0x0000D32Du);
    for (size_t i = 84; i < 100; ++i) // no profile ID in v2
      CHECK(b[i] == 0);

    std::set<std::string> seen;
    for (const TagEntry &t : tags(b))
    {
      INFO(t.sig);
      CHECK(seen.insert(t.sig).second);
      CHECK(t.offset % 4 == 0);
      CHECK(t.offset >= 128 + 4 + 12 * tags(b).size());
      CHECK(uint64_t(t.offset) + t.size <= b.size());
    }
    for (const char *s : {"desc", "cprt", "wtpt", "rXYZ", "gXYZ", "bXYZ", "rTRC", "gTRC", "bTRC"})
      CHECK(seen.count(s) == 1);

    // The three curves are one block, as in real profiles.
    const auto all = tags(b);
    const auto find = [&](const char *s) {
      for (const TagEntry &t : all)
        if (t.sig == s)
          return t;
      return TagEntry{};
    };
    CHECK(find("rTRC").offset == find("gTRC").offset);
    CHECK(find("rTRC").offset == find("bTRC").offset);
    CHECK(sig(b, find("rTRC").offset) == "curv");
    CHECK(sig(b, find("desc").offset) == "desc");
    CHECK(sig(b, find("cprt").offset) == "text");
  }
}

TEST_CASE("icc_write: curves", "[icc_write]")
{
  const auto curveCount = [](const Bytes &b) {
    for (const TagEntry &t : tags(b))
      if (t.sig == "rTRC")
        return be32(b, t.offset + 8);
    return 0xFFFFFFFFu;
  };
  // Adobe RGB's gamma is exactly 563/256, so it is one u8Fixed8 number, as in Adobe's own profile.
  const Bytes adobe = icc_write::synthesize(Known::AdobeRgb);
  REQUIRE(curveCount(adobe) == 1);
  for (const TagEntry &t : tags(adobe))
    if (t.sig == "rTRC")
      CHECK(((uint32_t{adobe[t.offset + 12]} << 8) | adobe[t.offset + 13]) == 563u);
  // sRGB (and Display P3) are 1024 samples.
  CHECK(curveCount(icc_write::synthesize(Known::Srgb)) == uint32_t(icc_write::kCurveSamples));
  CHECK(curveCount(icc_write::synthesize(Known::DisplayP3)) == uint32_t(icc_write::kCurveSamples));
  // A linear curve has no entries; a gamma that u8Fixed8 cannot hold (1.8 = 460.8 / 256) is sampled.
  CHECK(curveCount(icc_write::synthesize(color::makeSpace(color::kSrgbPrimaries, color::Transfer::linear()),
                                         "linear")) == 0);
  CHECK(curveCount(icc_write::synthesize(color::makeSpace(Known::ProPhoto), "pp")) ==
        uint32_t(icc_write::kCurveSamples));
}

TEST_CASE("icc_write: readsBackAsWhatItWasMadeFrom", "[icc_write]")
{
  struct Case
  {
    Known k;
    icc_fixture::Colorants published;
    const char *name;
  };
  const Case cases[] = {{Known::Srgb, icc_fixture::kPublishedSrgb, "sRGB IEC61966-2.1"},
                        {Known::DisplayP3, icc_fixture::kPublishedDisplayP3, "Display P3"},
                        {Known::AdobeRgb, icc_fixture::kPublishedAdobeRgb, "Adobe RGB (compatible)"}};
  for (const Case &c : cases)
  {
    INFO(color::knownName(c.k));
    const Bytes b = icc_write::synthesize(c.k);
    const icc::Profile p = icc::parse(b.data(), b.size());
    REQUIRE(p.kind == icc::Kind::Matrix);
    CHECK(p.major == 2);
    CHECK(p.name == c.name);
    CHECK(icc::description(b.data(), b.size()) == c.name);
    CHECK(color::classify(p.space) == c.k);

    // The colorants against the published ones (to the 4 digits they are printed with).
    const color::Mat3 &m = p.space.toXyz;
    const icc_fixture::Xyz cols[3] = {c.published.r, c.published.g, c.published.b};
    for (int i = 0; i < 3; ++i)
    {
      CHECK(m[0 + i] == within(cols[i].x, 0.0002));
      CHECK(m[3 + i] == within(cols[i].y, 0.0002));
      CHECK(m[6 + i] == within(cols[i].z, 0.0002));
    }
    // R = G = B = 1 is the PCS white.
    CHECK(m[0] + m[1] + m[2] == within(color::kPcsWhite.x, 0.0001));
    CHECK(m[3] + m[4] + m[5] == within(color::kPcsWhite.y, 0.0001));
    CHECK(m[6] + m[7] + m[8] == within(color::kPcsWhite.z, 0.0001));

    // Embedding it and reading it back changes no color: the transform to the space it came from is
    // the identity, and the written curve, read back, moves no 8-bit level by more than its rounding.
    CHECK(cms::build(p.space, color::makeSpace(c.k)).identity);
    double worst = 0.0;
    for (int v = 0; v < 256; ++v)
    {
      const double y = p.space.trc[0].decode(v / 255.0);
      worst = std::max(worst, std::fabs(255.0 * cms::encode(color::makeSpace(c.k).trc[0], y) - v));
    }
    CHECK(worst <= 0.05);
  }
}

TEST_CASE("icc_write: anySpaceAndWhatItRefuses", "[icc_write]")
{
  SECTION("ProPhoto and Rec. 2020 through the general writer")
  {
    for (const Known k : {Known::ProPhoto, Known::Rec2020})
    {
      const Bytes b = icc_write::synthesize(color::makeSpace(k), color::knownName(k));
      const icc::Profile p = icc::parse(b.data(), b.size());
      REQUIRE(p.kind == icc::Kind::Matrix);
      CHECK(color::classify(p.space) == k);
    }
  }
  SECTION("the named form only offers what export will")
  {
    CHECK(icc_write::synthesize(Known::ProPhoto).empty());
    CHECK(icc_write::synthesize(Known::Rec2020).empty());
    CHECK(icc_write::synthesize(Known::Other).empty());
  }
  SECTION("gray and unusable spaces are refused")
  {
    color::ColorSpace gray = color::srgbSpace();
    gray.gray = true;
    CHECK(icc_write::synthesize(gray, "g").empty());
    color::ColorSpace flat = color::srgbSpace();
    flat.toXyz = {0.4, 0.4, 0.2, 0.2, 0.2, 0.1, 0.0, 0.0, 0.0};
    CHECK(icc_write::synthesize(flat, "f").empty());
    color::ColorSpace nan = color::srgbSpace();
    nan.toXyz[4] = std::nan("");
    CHECK(icc_write::synthesize(nan, "n").empty());
  }
  SECTION("a name that is not plain ASCII is made safe")
  {
    const Bytes b = icc_write::synthesize(color::srgbSpace(), "caf\xC3\xA9\n");
    CHECK(icc::description(b.data(), b.size()) == "caf???");
  }
  SECTION("the same input gives the same bytes")
  {
    CHECK(icc_write::synthesize(Known::DisplayP3) == icc_write::synthesize(Known::DisplayP3));
  }
}
} // namespace icc_write_cases
