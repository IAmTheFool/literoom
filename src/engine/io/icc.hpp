// icc.hpp - Reads an ICC profile: what kind of profile it is and, for the common ones, the colors it
// describes, as a color::ColorSpace. Pure parsing of a byte buffer: no file, no pixel, no UI. Every read is
// bounds-checked, so a damaged or hostile profile gives a refusal with a reason, never a crash and never an
// out-of-range read.
//
// What it understands (the profiles pictures are tagged with in practice):
//   * RGB matrix / TRC profiles (rXYZ gXYZ bXYZ + rTRC gTRC bTRC; v2 and v4): sRGB, Display P3, Adobe RGB,
//     ProPhoto, Rec.2020, camera and scanner matrix profiles. This is the Kind::Matrix result, with the
//     colorants (already adapted to D50, as the ICC stores them) as the matrix and each channel's curve
//     ('curv': identity, gamma or table; 'para': parametric types 0..4) as a color::Transfer.
//   * Gray profiles (kTRC): Kind::Gray, a ColorSpace with `gray` set.
// What it recognizes but does not turn into a ColorSpace (Kind::Lut / Kind::Unsupported): LUT-based
// profiles (A2B0 and friends: CMYK printers, some v4 "perceptual" sRGB profiles that carry no matrix),
// device links, abstract and named-color profiles, Lab or CMYK data. `hasLut` also says when a matrix
// profile carries tables too (the matrix is used: for a display profile the two agree).
// Kind::Invalid: not a profile at all, or truncated, or its tag table is broken.
//
// Also here: the profile's name (`description`) and the name cleaner `sanitizeName`, which color_tag.hpp
// uses for PNG's iCCP names too.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "engine/color/color_space.hpp"

namespace icc
{
  constexpr size_t kProfileNameMax = 79; // the PNG limit for an iCCP profile name

  namespace detail
  {
    inline uint32_t be32(const uint8_t *p)
    {
      return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
    }
    inline uint32_t be16(const uint8_t *p) { return (uint32_t{p[0]} << 8) | uint32_t{p[1]}; }
    // s15Fixed16: signed 16.16.
    inline double s15(const uint8_t *p) { return static_cast<int32_t>(be32(p)) / 65536.0; }
  } // namespace detail

  // Printable ASCII only, at most kProfileNameMax characters, trimmed.
  inline std::string sanitizeName(const std::string &s)
  {
    std::string o;
    for (const char ch : s)
    {
      const unsigned char c = static_cast<unsigned char>(ch);
      if (o.size() >= kProfileNameMax)
        break;
      o.push_back(c >= 32 && c < 127 ? static_cast<char>(c) : '?');
    }
    while (!o.empty() && o.back() == ' ')
      o.pop_back();
    const size_t b = o.find_first_not_of(' ');
    return b == std::string::npos ? std::string() : o.substr(b);
  }

  // A readable name for an ICC profile: its 'desc' tag (v2 textDescription or v4 multiLocalizedUnicode,
  // first record), printable ASCII only, at most kProfileNameMax characters. Empty if it can't be read.
  inline std::string description(const uint8_t *icc, size_t n)
  {
    using detail::be32;
    if (!icc || n < 132 || std::memcmp(icc + 36, "acsp", 4) != 0)
      return {};
    const uint32_t count = be32(icc + 128);
    if (count > 1000 || 132 + size_t{12} * count > n)
      return {};
    for (uint32_t i = 0; i < count; ++i)
    {
      const uint8_t *e = icc + 132 + size_t{12} * i;
      if (std::memcmp(e, "desc", 4) != 0)
        continue;
      const uint32_t off = be32(e + 4), size = be32(e + 8);
      if (off > n || size > n - off || size < 12)
        return {};
      const uint8_t *tag = icc + off;
      if (std::memcmp(tag, "desc", 4) == 0) // v2: ASCII count (with NUL), then the text
      {
        const uint32_t cnt = be32(tag + 8);
        if (cnt == 0 || cnt > size - 12)
          return {};
        return sanitizeName(std::string(reinterpret_cast<const char *>(tag + 12), cnt - 1));
      }
      if (std::memcmp(tag, "mluc", 4) == 0 && size >= 28) // v4: records of UTF-16BE text
      {
        const uint32_t recs = be32(tag + 8), recSize = be32(tag + 12);
        if (recs < 1 || recSize < 12)
          return {};
        const uint32_t len = be32(tag + 20), at = be32(tag + 24);
        if (at > size || len > size - at)
          return {};
        std::string s;
        for (uint32_t k = 0; k + 1 < len; k += 2)
        {
          const uint8_t hi = tag[at + k], lo = tag[at + k + 1];
          s.push_back(hi == 0 && lo >= 32 && lo < 127 ? static_cast<char>(lo) : '?');
        }
        return sanitizeName(s);
      }
      return {};
    }
    return {};
  }

  enum class Kind
  {
    Invalid,    // not a usable profile: too short, wrong signature, a broken tag table, no colors at all
    Matrix,     // RGB matrix / TRC: `space` is filled
    Gray,       // a gray TRC: `space` is filled (gray = true)
    Lut,        // colors only in lookup tables (A2B0...): not converted
    Unsupported // a profile we do not convert: CMYK / Lab data, device link, abstract, named color
  };

  struct Profile
  {
    Kind kind = Kind::Invalid;
    std::string name;     // the description tag, cleaned; may be empty
    std::string problem;  // why Invalid / Unsupported / Lut, for a log or a tooltip
    uint32_t major = 0;   // the profile version's major number (2 or 4)
    std::string deviceClass, dataSpace, pcs; // header signatures, e.g. "mntr", "RGB ", "XYZ "
    bool hasMatrix = false; // all six colorant and curve tags are present
    bool hasLut = false;    // an A2B0 / A2B1 / A2B2 tag is present
    color::ColorSpace space; // valid for Matrix and Gray
    bool usable() const { return kind == Kind::Matrix || kind == Kind::Gray; }
  };

  namespace detail
  {
    struct Tag
    {
      size_t off = 0, size = 0;
      bool present = false;
    };

    struct Table
    {
      const uint8_t *p;
      size_t n;       // the bytes of the profile we may read
      size_t count;   // tags in the table
      Tag find(const char *sig) const
      {
        for (size_t i = 0; i < count; ++i)
        {
          const uint8_t *e = p + 132 + 12 * i;
          if (std::memcmp(e, sig, 4) != 0)
            continue;
          const size_t off = be32(e + 4), size = be32(e + 8);
          if (off > n || size > n - off || size < 8)
            return {};
          return {off, size, true};
        }
        return {};
      }
    };

    // An XYZType tag: 3 numbers. Values must be plausible colorants (a few units at most).
    inline bool readXyz(const uint8_t *p, size_t n, const Tag &t, color::Xyz *out)
    {
      if (!t.present || t.size < 20 || std::memcmp(p + t.off, "XYZ ", 4) != 0)
        return false;
      const double x = s15(p + t.off + 8), y = s15(p + t.off + 12), z = s15(p + t.off + 16);
      (void)n;
      if (!(std::fabs(x) <= 4.0 && std::fabs(y) <= 4.0 && std::fabs(z) <= 4.0))
        return false;
      *out = {x, y, z};
      return true;
    }

    // A 'curv' or 'para' tag as a color::Transfer.
    inline bool readCurve(const uint8_t *p, const Tag &t, color::Transfer *out)
    {
      if (!t.present || t.size < 12)
        return false;
      const uint8_t *d = p + t.off;
      color::Transfer c;
      if (std::memcmp(d, "curv", 4) == 0)
      {
        const size_t cnt = be32(d + 8);
        if (cnt > 65536 || t.size < 12 + 2 * cnt)
          return false;
        if (cnt == 0)
        {
          *out = color::Transfer::linear();
          return true;
        }
        if (cnt == 1)
        {
          const double g = be16(d + 12) / 256.0; // u8Fixed8
          if (!(g >= 0.1 && g <= 10.0))
            return false;
          *out = color::Transfer::makeGamma(g);
          return true;
        }
        c.kind = color::Transfer::Kind::Table;
        c.table.resize(cnt);
        for (size_t i = 0; i < cnt; ++i)
          c.table[i] = static_cast<float>(be16(d + 12 + 2 * i) / 65535.0);
        *out = std::move(c);
        return true;
      }
      if (std::memcmp(d, "para", 4) == 0)
      {
        const uint32_t type = be16(d + 8);
        static constexpr size_t kParams[5] = {1, 3, 4, 5, 7};
        if (type > 4 || t.size < 12 + 4 * kParams[type])
          return false;
        c.kind = color::Transfer::Kind::Parametric;
        c.funcType = static_cast<int>(type);
        for (size_t i = 0; i < kParams[type]; ++i)
          c.p[i] = s15(d + 12 + 4 * i);
        // Types 1..4 divide by a and take g as a power: refuse the values that make nonsense, and any
        // curve that does not decode to sensible numbers across 0..1 (a damaged b or c can make it NaN or huge).
        if (!(c.p[0] >= 0.1 && c.p[0] <= 10.0))
          return false;
        if (type >= 1 && !(std::fabs(c.p[1]) > 1e-6))
          return false;
        for (int i = 0; i <= 16; ++i)
        {
          const double v = c.decode(i / 16.0);
          if (!(v >= -0.01 && v <= 4.0)) // also false for NaN
            return false;
        }
        *out = std::move(c);
        return true;
      }
      return false;
    }

    inline std::string sig4(const uint8_t *p) { return std::string(reinterpret_cast<const char *>(p), 4); }
  } // namespace detail

  // Parses the profile in [icc, icc + n). Never throws, never reads out of range.
  inline Profile parse(const uint8_t *icc, size_t n)
  {
    using detail::be32;
    Profile out;
    if (!icc || n < 132)
    {
      out.problem = "too short to be a profile";
      return out;
    }
    if (std::memcmp(icc + 36, "acsp", 4) != 0)
    {
      out.problem = "not an ICC profile (no acsp signature)";
      return out;
    }
    const size_t declared = be32(icc);
    if (declared < 132 || declared > n)
    {
      out.problem = declared < 132 ? "the size field is too small" : "the profile is cut short";
      return out;
    }
    const size_t limit = declared; // anything past the declared size is padding
    out.major = icc[8];
    out.deviceClass = detail::sig4(icc + 12);
    out.dataSpace = detail::sig4(icc + 16);
    out.pcs = detail::sig4(icc + 20);
    out.name = description(icc, limit);

    const size_t count = be32(icc + 128);
    if (count == 0 || count > 1000 || 132 + 12 * count > limit)
    {
      out.problem = "the tag table is broken";
      return out;
    }
    const detail::Table table{icc, limit, count};

    out.hasLut = table.find("A2B0").present || table.find("A2B1").present || table.find("A2B2").present;
    const char *cls = out.deviceClass.c_str();
    if (std::strcmp(cls, "link") == 0 || std::strcmp(cls, "abst") == 0 || std::strcmp(cls, "nmcl") == 0)
    {
      out.kind = Kind::Unsupported;
      out.problem = "a " + out.deviceClass + " profile is not a picture's color space";
      return out;
    }
    const bool rgb = out.dataSpace == "RGB ", gray = out.dataSpace == "GRAY";
    if (!rgb && !gray)
    {
      out.kind = Kind::Unsupported;
      out.problem = "the data space is " + out.dataSpace + ", not RGB or gray";
      return out;
    }

    if (gray)
    {
      color::Transfer t;
      const detail::Tag k = table.find("kTRC");
      if (out.pcs == "XYZ " && detail::readCurve(icc, k, &t))
      {
        out.kind = Kind::Gray;
        out.space.gray = true;
        // R = G = B = 1 is the D50 white, so every colorant is a third of it.
        const color::Xyz w = color::kPcsWhite;
        out.space.toXyz = {w.x / 3, w.x / 3, w.x / 3, w.y / 3, w.y / 3, w.y / 3, w.z / 3, w.z / 3, w.z / 3};
        out.space.trc = {t, t, t};
        return out;
      }
      out.kind = out.hasLut ? Kind::Lut : Kind::Invalid;
      out.problem = out.hasLut ? "a gray profile with lookup tables only" : "a gray profile with no usable curve";
      return out;
    }

    // RGB: the matrix / TRC form needs the three colorants and the three curves, and an XYZ connection space.
    color::Xyz cr{}, cg{}, cb{};
    color::Transfer tr, tg, tb;
    const bool matrix = out.pcs == "XYZ " && detail::readXyz(icc, limit, table.find("rXYZ"), &cr) &&
                        detail::readXyz(icc, limit, table.find("gXYZ"), &cg) &&
                        detail::readXyz(icc, limit, table.find("bXYZ"), &cb) &&
                        detail::readCurve(icc, table.find("rTRC"), &tr) &&
                        detail::readCurve(icc, table.find("gTRC"), &tg) &&
                        detail::readCurve(icc, table.find("bTRC"), &tb);
    if (matrix)
    {
      const color::Mat3 m{cr.x, cg.x, cb.x, cr.y, cg.y, cb.y, cr.z, cg.z, cb.z}; // the colorants are the columns
      if (std::fabs(color::det(m)) > 1e-6)
      {
        out.kind = Kind::Matrix;
        out.hasMatrix = true;
        out.space.toXyz = m;
        out.space.trc = {std::move(tr), std::move(tg), std::move(tb)};
        return out;
      }
      out.problem = "the colorants do not span a color space";
    }
    if (out.hasLut)
    {
      out.kind = Kind::Lut;
      if (out.problem.empty())
        out.problem = "the colors are in lookup tables";
      return out;
    }
    out.kind = Kind::Invalid;
    if (out.problem.empty())
      out.problem = "no usable colorants and curves";
    return out;
  }
} // namespace icc
