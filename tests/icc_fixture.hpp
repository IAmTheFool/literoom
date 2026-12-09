// tests/icc_fixture.hpp - test-only: builds ICC profiles from parameters, as bytes.
//
// The color-management work (docs/color-management.md) needs real-looking profiles to read, classify and
// convert with, and no sample photos or .icc files are checked in. This header makes them: the primaries and
// a transfer curve go in, a structurally valid ICC v2 / v4 profile comes out. Nothing here is the app's
// code, and the app never includes it; it is the independent oracle the engine's ICC reader and
// transform are tested against. Pure standard C++ (no liteui, no Catch2), so any case may include it.
//
// What it writes (the shape of a real matrix / TRC display profile):
//   header (128 bytes)  size, version, class 'mntr', data space 'RGB ' / 'GRAY', PCS 'XYZ ', 'acsp', D50
//   desc  cprt  wtpt    name (v2 textDescription or v4 multiLocalizedUnicode), copyright, white point = D50
//   rXYZ gXYZ bXYZ      the primaries' columns, adapted to D50 with Bradford (what the ICC wants)
//   rTRC gTRC bTRC      one curve, shared by the three tags like real profiles do (same offset)
//   chad                v4 only: the adaptation matrix that was used
// or, for a gray profile, wtpt + kTRC; or, for a LUT profile, an A2B0 'mft1' table and no colorants.
//
// Named profiles (all with the numbers the standards publish):
//   srgb(v4)  displayP3()  adobeRgb()  proPhoto()  rec2020()  linearSrgb()  gray(g)  lutOnly()  cmyk()
// Everything else is a Spec: change one field and call build().
//
// kPublished* are the D50 colorants of the well-known spaces as the profile makers print them; a case
// compares the computed ones with them, so a mistake in the Bradford / primaries math here cannot hide.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace icc_fixture
{
  using Bytes = std::vector<uint8_t>;

  // ------------------------------------------------------------------ colorimetry
  struct Xy
  {
    double x, y;
  };
  struct Xyz
  {
    double x, y, z;
  };
  struct Primaries
  {
    Xy r, g, b, white;
  };

  inline constexpr Xy kD65{0.3127, 0.3290};
  inline constexpr Xy kD50xy{0.3457, 0.3585};
  // The ICC profile connection space white: D50 as the ICC writes it (not the CIE xy of D50).
  inline constexpr Xyz kPcsWhite{0.9642, 1.0, 0.8249};

  inline constexpr Primaries kSrgb{{0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kDisplayP3{{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kAdobeRgb{{0.640, 0.330}, {0.210, 0.710}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kProPhoto{{0.7347, 0.2653}, {0.1596, 0.8404}, {0.0366, 0.0001}, kD50xy};
  inline constexpr Primaries kRec2020{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}, kD65};

  struct Colorants
  {
    Xyz r, g, b;
  };

  // The D50-adapted colorants as published (ICC profiles of the standards; to the digits that matter here).
  inline constexpr Colorants kPublishedSrgb{{0.4361, 0.2225, 0.0139}, {0.3851, 0.7169, 0.0971}, {0.1431, 0.0606, 0.7141}};
  inline constexpr Colorants kPublishedDisplayP3{{0.5151, 0.2412, -0.0011}, {0.2920, 0.6922, 0.0419}, {0.1571, 0.0666, 0.7841}};
  inline constexpr Colorants kPublishedAdobeRgb{{0.6097, 0.3111, 0.0195}, {0.2053, 0.6257, 0.0609}, {0.1492, 0.0632, 0.7446}};
  inline constexpr Colorants kPublishedProPhoto{{0.7977, 0.2880, 0.0000}, {0.1352, 0.7119, 0.0000}, {0.0313, 0.0001, 0.8249}};

  using Mat3 = std::array<std::array<double, 3>, 3>;

  inline Xyz xyzOfXy(Xy c) { return {c.x / c.y, 1.0, (1.0 - c.x - c.y) / c.y}; }

  inline Mat3 mul(const Mat3 &a, const Mat3 &b)
  {
    Mat3 o{};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 3; ++k)
          o[i][j] += a[i][k] * b[k][j];
    return o;
  }
  inline Xyz applyMat(const Mat3 &m, Xyz v)
  {
    return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z,
            m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
  }
  inline Mat3 inverse(const Mat3 &m)
  {
    const double a = m[0][0], b = m[0][1], c = m[0][2], d = m[1][0], e = m[1][1], f = m[1][2],
                 g = m[2][0], h = m[2][1], i = m[2][2];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    const double s = 1.0 / det;
    return {{{(e * i - f * h) * s, (c * h - b * i) * s, (b * f - c * e) * s},
             {(f * g - d * i) * s, (a * i - c * g) * s, (c * d - a * f) * s},
             {(d * h - e * g) * s, (b * g - a * h) * s, (a * e - b * d) * s}}};
  }

  // Bradford chromatic adaptation from `from` to the PCS white (D50).
  inline Mat3 bradfordToPcs(Xyz from)
  {
    const Mat3 bfd{{{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}}};
    const Xyz cf = applyMat(bfd, from), ct = applyMat(bfd, kPcsWhite);
    const Mat3 scale{{{ct.x / cf.x, 0, 0}, {0, ct.y / cf.y, 0}, {0, 0, ct.z / cf.z}}};
    return mul(inverse(bfd), mul(scale, bfd));
  }

  // RGB -> XYZ(D50) columns of a set of primaries.
  inline Colorants colorantsOf(const Primaries &p)
  {
    const Xyz pr = xyzOfXy(p.r), pg = xyzOfXy(p.g), pb = xyzOfXy(p.b), w = xyzOfXy(p.white);
    const Mat3 m{{{pr.x, pg.x, pb.x}, {pr.y, pg.y, pb.y}, {pr.z, pg.z, pb.z}}};
    const Xyz s = applyMat(inverse(m), w); // the luminance of each primary that makes R = G = B = 1 white
    const Mat3 a = bradfordToPcs(w);
    return {applyMat(a, {pr.x * s.x, pr.y * s.x, pr.z * s.x}),
            applyMat(a, {pg.x * s.y, pg.y * s.y, pg.z * s.y}),
            applyMat(a, {pb.x * s.z, pb.y * s.z, pb.z * s.z})};
  }

  // ------------------------------------------------------------------ transfer curves
  // The sRGB (IEC 61966-2-1) decode: encoded 0..1 -> linear 0..1.
  inline double srgbDecode(double e) { return e <= 0.04045 ? e / 12.92 : std::pow((e + 0.055) / 1.055, 2.4); }

  struct Trc
  {
    enum class Kind
    {
      Linear,    // 'curv' with 0 entries: the identity
      Gamma,     // 'curv' with 1 entry: u8Fixed8 gamma
      SrgbTable, // 'curv' with `count` entries sampled from the sRGB function
      SrgbPara,  // 'para' type 3 with the sRGB parameters (v4)
      Table      // 'curv' with the given entries
    } kind = Kind::SrgbTable;
    double gamma = 2.2;
    int count = 1024;
    std::vector<uint16_t> table;
  };
  inline Trc trcLinear() { return Trc{Trc::Kind::Linear, 1.0, 0, {}}; }
  inline Trc trcGamma(double g) { return Trc{Trc::Kind::Gamma, g, 1, {}}; }
  inline Trc trcSrgbTable(int count = 1024) { return Trc{Trc::Kind::SrgbTable, 2.2, count, {}}; }
  inline Trc trcSrgbPara() { return Trc{Trc::Kind::SrgbPara, 2.4, 0, {}}; }
  inline Trc trcTable(std::vector<uint16_t> t)
  {
    Trc c;
    c.kind = Trc::Kind::Table;
    c.table = std::move(t);
    return c;
  }

  // ------------------------------------------------------------------ the profile
  struct Spec
  {
    std::string name = "Test profile";
    bool v4 = false;                 // version 4.2 header, 'mluc' description and a 'chad' tag; else 2.4
    std::string dataSpace = "RGB ";  // header data colour space signature (4 characters)
    Primaries primaries = kSrgb;
    Trc trc = trcSrgbTable();
    bool matrixTags = true;          // rXYZ gXYZ bXYZ + rTRC gTRC bTRC
    bool gray = false;               // kTRC only, data space 'GRAY'
    bool lutTag = false;             // an A2B0 'mft1' table (a LUT profile; with matrixTags a "both" profile)
    bool copyright = true;
    bool shareCurves = true;         // the three curve tags point at one block, as real profiles do
  };

  namespace detail
  {
    inline void put32(Bytes &b, uint32_t v)
    {
      b.push_back(static_cast<uint8_t>(v >> 24));
      b.push_back(static_cast<uint8_t>(v >> 16));
      b.push_back(static_cast<uint8_t>(v >> 8));
      b.push_back(static_cast<uint8_t>(v));
    }
    inline void put16(Bytes &b, uint32_t v)
    {
      b.push_back(static_cast<uint8_t>(v >> 8));
      b.push_back(static_cast<uint8_t>(v));
    }
    inline void putSig(Bytes &b, const char *s) { b.insert(b.end(), s, s + 4); }
    inline void putS15(Bytes &b, double v) { put32(b, static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 65536.0)))); }
    inline void zeros(Bytes &b, size_t n) { b.insert(b.end(), n, 0); }
    inline void pad4(Bytes &b)
    {
      while (b.size() % 4 != 0)
        b.push_back(0);
    }
    inline void setU32(Bytes &b, size_t at, uint32_t v)
    {
      b[at] = static_cast<uint8_t>(v >> 24);
      b[at + 1] = static_cast<uint8_t>(v >> 16);
      b[at + 2] = static_cast<uint8_t>(v >> 8);
      b[at + 3] = static_cast<uint8_t>(v);
    }

    inline Bytes textDescription(const std::string &s) // v2 'desc'
    {
      Bytes b;
      putSig(b, "desc");
      zeros(b, 4);
      put32(b, static_cast<uint32_t>(s.size() + 1));
      b.insert(b.end(), s.begin(), s.end());
      b.push_back(0);
      zeros(b, 4 + 4); // no Unicode text
      zeros(b, 2 + 1 + 67); // no ScriptCode text
      return b;
    }
    inline Bytes multiLocalized(const std::string &s) // v4 'mluc', one record, en-US, UTF-16BE
    {
      Bytes b;
      putSig(b, "mluc");
      zeros(b, 4);
      put32(b, 1);
      put32(b, 12);
      b.insert(b.end(), {'e', 'n', 'U', 'S'});
      put32(b, static_cast<uint32_t>(s.size() * 2));
      put32(b, 28);
      for (const char c : s)
      {
        b.push_back(0);
        b.push_back(static_cast<uint8_t>(c));
      }
      return b;
    }
    inline Bytes textTag(const std::string &s)
    {
      Bytes b;
      putSig(b, "text");
      zeros(b, 4);
      b.insert(b.end(), s.begin(), s.end());
      b.push_back(0);
      return b;
    }
    inline Bytes xyzTag(Xyz v)
    {
      Bytes b;
      putSig(b, "XYZ ");
      zeros(b, 4);
      putS15(b, v.x);
      putS15(b, v.y);
      putS15(b, v.z);
      return b;
    }
    inline Bytes chadTag(const Mat3 &m)
    {
      Bytes b;
      putSig(b, "sf32");
      zeros(b, 4);
      for (const auto &row : m)
        for (const double v : row)
          putS15(b, v);
      return b;
    }
    inline Bytes curveTag(const Trc &t)
    {
      Bytes b;
      if (t.kind == Trc::Kind::SrgbPara)
      {
        putSig(b, "para");
        zeros(b, 4);
        put16(b, 3); // Y = (aX + b)^g for X >= d, cX below
        put16(b, 0);
        putS15(b, 2.4);
        putS15(b, 1.0 / 1.055);
        putS15(b, 0.055 / 1.055);
        putS15(b, 1.0 / 12.92);
        putS15(b, 0.04045);
        return b;
      }
      putSig(b, "curv");
      zeros(b, 4);
      switch (t.kind)
      {
      case Trc::Kind::Linear:
        put32(b, 0);
        break;
      case Trc::Kind::Gamma:
        put32(b, 1);
        put16(b, static_cast<uint32_t>(std::lround(t.gamma * 256.0))); // u8Fixed8
        break;
      case Trc::Kind::SrgbTable:
      {
        const int n = std::max(2, t.count);
        put32(b, static_cast<uint32_t>(n));
        for (int i = 0; i < n; ++i)
          put16(b, static_cast<uint32_t>(std::lround(srgbDecode(static_cast<double>(i) / (n - 1)) * 65535.0)));
        break;
      }
      default:
        put32(b, static_cast<uint32_t>(t.table.size()));
        for (const uint16_t v : t.table)
          put16(b, v);
        break;
      }
      return b;
    }
    // A minimal valid lut8 ('mft1'): 3 in, 3 out, a 2-point grid, identity matrix and tables. The
    // numbers do not describe a real device: it is here for the profile's SHAPE (an A2B0 tag).
    inline Bytes lut8Tag()
    {
      Bytes b;
      putSig(b, "mft1");
      zeros(b, 4);
      b.insert(b.end(), {3, 3, 2, 0});
      for (int i = 0; i < 9; ++i)
        putS15(b, i % 4 == 0 ? 1.0 : 0.0);
      for (int t = 0; t < 3; ++t)
        for (int i = 0; i < 256; ++i)
          b.push_back(static_cast<uint8_t>(i));
      for (int r = 0; r < 2; ++r)
        for (int g = 0; g < 2; ++g)
          for (int bl = 0; bl < 2; ++bl)
          {
            b.push_back(r ? 255 : 0);
            b.push_back(g ? 255 : 0);
            b.push_back(bl ? 255 : 0);
          }
      for (int t = 0; t < 3; ++t)
        for (int i = 0; i < 256; ++i)
          b.push_back(static_cast<uint8_t>(i));
      return b;
    }
  } // namespace detail

  // The profile as bytes.
  inline Bytes build(const Spec &s)
  {
    using namespace detail;
    struct Tag
    {
      const char *sig;
      Bytes data;
      int shareWith; // index of an earlier tag whose data this one points at, or -1
    };
    std::vector<Tag> tags;
    const bool gray = s.gray;
    const Colorants col = colorantsOf(s.primaries);

    tags.push_back({"desc", s.v4 ? multiLocalized(s.name) : textDescription(s.name), -1});
    if (s.copyright)
      tags.push_back({"cprt", textTag("No copyright, test profile"), -1});
    tags.push_back({"wtpt", xyzTag(kPcsWhite), -1});
    if (gray)
    {
      tags.push_back({"kTRC", curveTag(s.trc), -1});
    }
    else if (s.matrixTags)
    {
      tags.push_back({"rXYZ", xyzTag(col.r), -1});
      tags.push_back({"gXYZ", xyzTag(col.g), -1});
      tags.push_back({"bXYZ", xyzTag(col.b), -1});
      const int first = static_cast<int>(tags.size());
      tags.push_back({"rTRC", curveTag(s.trc), -1});
      tags.push_back({"gTRC", s.shareCurves ? Bytes{} : curveTag(s.trc), s.shareCurves ? first : -1});
      tags.push_back({"bTRC", s.shareCurves ? Bytes{} : curveTag(s.trc), s.shareCurves ? first : -1});
    }
    if (s.v4 && !gray)
      tags.push_back({"chad", chadTag(bradfordToPcs(xyzOfXy(s.primaries.white))), -1});
    if (s.lutTag)
      tags.push_back({"A2B0", lut8Tag(), -1});

    // Layout: header, tag count, tag table, then each tag's data on a 4-byte boundary.
    const std::string space = gray ? "GRAY" : s.dataSpace;
    Bytes out(128, 0);
    put32(out, static_cast<uint32_t>(tags.size()));
    const size_t tableAt = out.size();
    zeros(out, tags.size() * 12);
    std::vector<size_t> offset(tags.size(), 0), size(tags.size(), 0);
    for (size_t i = 0; i < tags.size(); ++i)
    {
      if (tags[i].shareWith >= 0)
      {
        offset[i] = offset[static_cast<size_t>(tags[i].shareWith)];
        size[i] = size[static_cast<size_t>(tags[i].shareWith)];
        continue;
      }
      pad4(out);
      offset[i] = out.size();
      size[i] = tags[i].data.size();
      out.insert(out.end(), tags[i].data.begin(), tags[i].data.end());
    }
    pad4(out);
    for (size_t i = 0; i < tags.size(); ++i)
    {
      const size_t at = tableAt + i * 12;
      std::memcpy(&out[at], tags[i].sig, 4);
      setU32(out, at + 4, static_cast<uint32_t>(offset[i]));
      setU32(out, at + 8, static_cast<uint32_t>(size[i]));
    }

    // The header.
    setU32(out, 0, static_cast<uint32_t>(out.size()));
    setU32(out, 8, s.v4 ? 0x04200000u : 0x02400000u);
    std::memcpy(&out[12], "mntr", 4);
    std::memcpy(&out[16], space.c_str(), 4);
    std::memcpy(&out[20], "XYZ ", 4);
    out[24] = 0x07; // 2024-01-01 00:00:00: year at 24..25 (0x07E8), month 26..27, day 28..29
    out[25] = 0xE8;
    out[27] = 1;
    out[29] = 1;
    std::memcpy(&out[36], "acsp", 4);
    setU32(out, 68, static_cast<uint32_t>(std::lround(kPcsWhite.x * 65536.0)));
    setU32(out, 72, static_cast<uint32_t>(std::lround(kPcsWhite.y * 65536.0)));
    setU32(out, 76, static_cast<uint32_t>(std::lround(kPcsWhite.z * 65536.0)));
    return out;
  }

  // ------------------------------------------------------------------ named profiles
  inline Spec srgbSpec(bool v4 = false)
  {
    Spec s;
    s.name = v4 ? "sRGB v4 test" : "sRGB IEC61966-2.1";
    s.v4 = v4;
    s.primaries = kSrgb;
    s.trc = v4 ? trcSrgbPara() : trcSrgbTable();
    return s;
  }
  inline Bytes srgb(bool v4 = false) { return build(srgbSpec(v4)); }
  inline Bytes displayP3(bool v4 = false)
  {
    Spec s = srgbSpec(v4);
    s.name = "Display P3";
    s.primaries = kDisplayP3; // the sRGB curve
    return build(s);
  }
  inline Bytes adobeRgb()
  {
    Spec s;
    s.name = "Adobe RGB (1998)";
    s.primaries = kAdobeRgb;
    s.trc = trcGamma(563.0 / 256.0); // 2.19921875, the Adobe RGB gamma
    return build(s);
  }
  inline Bytes proPhoto()
  {
    Spec s;
    s.name = "ProPhoto RGB";
    s.primaries = kProPhoto;
    s.trc = trcGamma(1.8);
    return build(s);
  }
  inline Bytes rec2020()
  {
    Spec s;
    s.name = "Rec2020 gamma 2.4";
    s.primaries = kRec2020;
    s.trc = trcGamma(2.4);
    return build(s);
  }
  // sRGB primaries with a LINEAR curve: what a linear-light export looks like. Read as sRGB-encoded it is
  // very wrong, so a reader has to tell it from sRGB.
  inline Bytes linearSrgb()
  {
    Spec s;
    s.name = "sRGB linear";
    s.primaries = kSrgb;
    s.trc = trcLinear();
    return build(s);
  }
  inline Bytes gray(double gamma = 2.2)
  {
    Spec s;
    s.name = "Gray gamma";
    s.gray = true;
    s.trc = trcGamma(gamma);
    return build(s);
  }
  inline Bytes lutOnly(const std::string &name = "LUT profile")
  {
    Spec s;
    s.name = name;
    s.matrixTags = false;
    s.lutTag = true;
    return build(s);
  }
  inline Bytes cmyk()
  {
    Spec s;
    s.name = "CMYK test";
    s.dataSpace = "CMYK";
    s.matrixTags = false;
    s.lutTag = true;
    return build(s);
  }
} // namespace icc_fixture
