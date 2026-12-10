// icc_write.hpp - Writes a small ICC v2 matrix / TRC display profile from a ColorSpace, so an export can
// embed sRGB, Display P3 or Adobe RGB without shipping .icc files.
//
//   synthesize(known)            the profile for Known::Srgb, DisplayP3 or AdobeRgb (empty for others)
//   synthesize(space, name)      any RGB ColorSpace (empty for a gray or unusable one)
//
// What it writes is the oldest shape every reader understands (version 2.4, class 'mntr', 'RGB ' -> 'XYZ '):
//   desc   textDescriptionType (ASCII; the Unicode and ScriptCode parts empty)
//   cprt   textType
//   wtpt   the PCS white (D50): the colorants are already adapted to it
//   rXYZ gXYZ bXYZ   the columns of the matrix, s15Fixed16
//   rTRC gTRC bTRC   'curv': no entries for a linear curve, one u8Fixed8 gamma when the gamma is exactly
//                    representable (Adobe RGB's 563/256), else 1024 uint16 samples (sRGB, like the
//                    profiles Windows and macOS ship). Identical curves share one block.
// The bytes depend only on the input (a fixed date, no profile ID), so the same export is the same file.
// The reader (engine/io/icc.hpp) reads all of it back; cases/icc_write.inc checks that and the layout.
#pragma once
#include "engine/color/color_space.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace icc_write
{
  using Bytes = std::vector<uint8_t>;

  inline constexpr int kCurveSamples = 1024;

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
    inline void putS15(Bytes &b, double v)
    {
      put32(b, static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 65536.0))));
    }
    inline void set32(Bytes &b, size_t at, uint32_t v)
    {
      b[at] = static_cast<uint8_t>(v >> 24);
      b[at + 1] = static_cast<uint8_t>(v >> 16);
      b[at + 2] = static_cast<uint8_t>(v >> 8);
      b[at + 3] = static_cast<uint8_t>(v);
    }
    // Printable ASCII only (a name is shown by other programs; nothing else is safe in a v2 'desc').
    inline std::string ascii(const std::string &s)
    {
      std::string o;
      for (const char c : s)
        o += (c >= 0x20 && c < 0x7F) ? c : '?';
      return o;
    }

    inline Bytes descTag(const std::string &name)
    {
      Bytes b;
      putSig(b, "desc");
      put32(b, 0);
      put32(b, static_cast<uint32_t>(name.size() + 1));
      b.insert(b.end(), name.begin(), name.end());
      b.push_back(0);
      put32(b, 0);              // Unicode language code
      put32(b, 0);              // Unicode count
      put16(b, 0);              // ScriptCode code
      b.push_back(0);           // ScriptCode count
      b.insert(b.end(), 67, 0); // ScriptCode string
      return b;
    }
    inline Bytes textTag(const std::string &s)
    {
      Bytes b;
      putSig(b, "text");
      put32(b, 0);
      b.insert(b.end(), s.begin(), s.end());
      b.push_back(0);
      return b;
    }
    inline Bytes xyzTag(double x, double y, double z)
    {
      Bytes b;
      putSig(b, "XYZ ");
      put32(b, 0);
      putS15(b, x);
      putS15(b, y);
      putS15(b, z);
      return b;
    }
    inline Bytes curveTag(const color::Transfer &t)
    {
      Bytes b;
      putSig(b, "curv");
      put32(b, 0);
      if (t.kind == color::Transfer::Kind::Linear)
      {
        put32(b, 0);
        return b;
      }
      if (t.kind == color::Transfer::Kind::Gamma)
      {
        const double fixed = t.gamma * 256.0;
        if (fixed == std::floor(fixed) && fixed > 0.0 && fixed < 65536.0)
        {
          put32(b, 1);
          put16(b, static_cast<uint32_t>(fixed));
          return b;
        }
      }
      put32(b, kCurveSamples);
      for (int i = 0; i < kCurveSamples; ++i)
      {
        double y = t.decode(static_cast<double>(i) / (kCurveSamples - 1));
        y = std::isfinite(y) ? (y < 0.0 ? 0.0 : (y > 1.0 ? 1.0 : y)) : 0.0;
        put16(b, static_cast<uint32_t>(std::lround(y * 65535.0)));
      }
      return b;
    }

    inline Bytes header()
    {
      Bytes h(128, 0);
      set32(h, 8, 0x02400000);         // version 2.4
      std::memcpy(&h[12], "mntr", 4);  // display device
      std::memcpy(&h[16], "RGB ", 4);
      std::memcpy(&h[20], "XYZ ", 4);
      h[24] = 0x07;                    // 2026-01-01 00:00:00 (fixed: same input, same bytes)
      h[25] = 0xEA;
      h[27] = 1;
      h[29] = 1;
      std::memcpy(&h[36], "acsp", 4);
      set32(h, 68, static_cast<uint32_t>(std::lround(color::kPcsWhite.x * 65536.0)));
      set32(h, 72, static_cast<uint32_t>(std::lround(color::kPcsWhite.y * 65536.0)));
      set32(h, 76, static_cast<uint32_t>(std::lround(color::kPcsWhite.z * 65536.0)));
      std::memcpy(&h[80], "lrom", 4);  // creator
      return h;
    }
  } // namespace detail

  inline Bytes synthesize(const color::ColorSpace &space, const std::string &name)
  {
    using namespace detail;
    if (space.gray)
      return {};
    for (const double v : space.toXyz)
      if (!std::isfinite(v))
        return {};
    if (!(std::fabs(color::det(space.toXyz)) > 1e-9))
      return {};

    const color::Mat3 &m = space.toXyz; // columns are the colorants
    struct Item
    {
      const char *sig;
      Bytes data;
    };
    std::vector<Item> items;
    items.push_back({"desc", descTag(ascii(name))});
    items.push_back({"cprt", textTag("No copyright, use freely")});
    items.push_back({"wtpt", xyzTag(color::kPcsWhite.x, color::kPcsWhite.y, color::kPcsWhite.z)});
    items.push_back({"rXYZ", xyzTag(m[0], m[3], m[6])});
    items.push_back({"gXYZ", xyzTag(m[1], m[4], m[7])});
    items.push_back({"bXYZ", xyzTag(m[2], m[5], m[8])});
    items.push_back({"rTRC", curveTag(space.trc[0])});
    items.push_back({"gTRC", curveTag(space.trc[1])});
    items.push_back({"bTRC", curveTag(space.trc[2])});

    const size_t tableBytes = 4 + 12 * items.size();
    Bytes out = header();
    put32(out, static_cast<uint32_t>(items.size()));
    out.resize(128 + tableBytes, 0);

    std::vector<std::pair<size_t, size_t>> placed(items.size()); // offset, size
    for (size_t i = 0; i < items.size(); ++i)
    {
      bool shared = false;
      for (size_t j = 0; j < i; ++j)
        if (items[j].data == items[i].data)
        {
          placed[i] = placed[j];
          shared = true;
          break;
        }
      if (shared)
        continue;
      while (out.size() % 4 != 0)
        out.push_back(0);
      placed[i] = {out.size(), items[i].data.size()};
      out.insert(out.end(), items[i].data.begin(), items[i].data.end());
    }
    while (out.size() % 4 != 0)
      out.push_back(0);

    for (size_t i = 0; i < items.size(); ++i)
    {
      const size_t at = 132 + 12 * i;
      std::memcpy(&out[at], items[i].sig, 4);
      set32(out, at + 4, static_cast<uint32_t>(placed[i].first));
      set32(out, at + 8, static_cast<uint32_t>(placed[i].second));
    }
    set32(out, 0, static_cast<uint32_t>(out.size()));
    return out;
  }

  // The name each synthesized profile carries. Adobe RGB is written as "compatible", as free software
  // does: the numbers are the published ones, the name is Adobe's.
  inline const char *profileName(color::Known k)
  {
    switch (k)
    {
    case color::Known::Srgb:
      return "sRGB IEC61966-2.1";
    case color::Known::DisplayP3:
      return "Display P3";
    case color::Known::AdobeRgb:
      return "Adobe RGB (compatible)";
    default:
      return "";
    }
  }

  inline Bytes synthesize(color::Known k)
  {
    if (k != color::Known::Srgb && k != color::Known::DisplayP3 && k != color::Known::AdobeRgb)
      return {};
    return synthesize(color::makeSpace(k), profileName(k));
  }
} // namespace icc_write
