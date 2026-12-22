// color_tag.hpp - What a picture file says about its COLOR SPACE, and carrying it into an export.
//
// The editor does its arithmetic on the file's numbers as they are (it edits in the file's own color space
// and converts nothing; docs/color-management.md). That is right while the export says the same thing the
// source did, and wrong when the tag is lost: a Display P3 or Adobe RGB picture exported as an untagged PNG
// is read as sRGB by every other program, and looks dull. So the tags travel with the picture:
//
//   * PNG source -> PNG export: its iCCP / sRGB / gAMA / cHRM chunks are copied (carryColorToPng),
//   * JPEG source -> PNG export: its ICC profile becomes an iCCP chunk,
//   * JPEG source -> JPEG export: already done by image_meta.hpp (embedSourceMetadata),
//   * the Info pane and the status bar say what the open file is (colorTagOf).
// A source with no tag stays untagged: nothing is ever invented. No pixel is converted anywhere.
//
// What a file's tag MEANS is worked out here from the file's contents, not from a name: profileOfFile reads
// the embedded ICC profile (engine/io/icc.hpp, inflating a PNG's compressed iCCP with inflate.hpp), or a
// PNG's sRGB / gAMA / cHRM chunks, or a JPEG's EXIF ColorSpace and interoperability index (Adobe RGB
// without a profile), into a color::ColorProfile: the primaries and curves, the well-known space they are
// if they are one, and where the information came from. A profile whose colors cannot be used (lookup
// tables only, CMYK, damaged) is reported as such, and then, as before, only its NAME is looked at.
//
// An export can also WRITE a space of its own choosing: pngColorOfKnown makes the chunks that say
// "this PNG is sRGB / Display P3 / Adobe RGB" (a synthesized profile, engine/io/icc_write.hpp), and
// profileBytesForJpeg gives a PNG source's profile as the ICC bytes a JPEG export can carry.
//
// The PNG work is a byte splice like exif::embed: no libpng, no zlib, so it behaves the same
// on Windows and Linux and is tested with synthetic files. The only thing taken from liteui.hpp is its
// inline crc32 (declarations only: no LITEUI_IMPLEMENTATION and no platform library is needed for it).
// The chunks go right after IHDR, as the PNG
// specification wants (before PLTE and IDAT; iCCP and sRGB never both, iCCP wins).
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "engine/color/color_space.hpp"
#include "engine/io/codec_tiff.hpp" // iccProfileOf (a TIFF's profile)
#include "engine/io/exif.hpp"
#include "engine/io/file_utils.hpp" // fsPath, readFilePrefix, isJpegPath
#include "engine/io/icc.hpp"
#include "engine/io/image_formats.hpp" // sniffBytes
#include "engine/io/webp_riff.hpp"     // a WebP's ICCP chunk
#include "engine/io/icc_write.hpp" // synthesize: the profiles an export writes
#include "engine/io/inflate.hpp"
#include "liteui.hpp"        // liteui_image::crc32

namespace color_tag
{
  // How much of the file's start is searched for tags: the Info pane's read (a ProPhoto profile is
  // about 0.8 MB, spread over many JPEG APP2 segments) and an export's read (the same limit as
  // embedSourceMetadata).
  constexpr size_t kInfoPrefixBytes = size_t{2} << 20;
  constexpr size_t kCarryPrefixBytes = size_t{8} << 20;
  constexpr size_t kMaxIccBytes = size_t{16} << 20;
  // How much of an exported PNG's start is searched for its first IDAT chunk when tags are inserted.
  constexpr size_t kPngHeadBytes = size_t{1} << 20;
  constexpr size_t kProfileNameMax = icc::kProfileNameMax; // the PNG limit for an iCCP profile name

  // ------------------------------------------------------------ checksums
  // The PNG chunk CRC is liteui_image::crc32 (liteui.hpp): 0 to start, like zlib's crc32().

  inline uint32_t adler32(const uint8_t *p, size_t n) { return inflate::adler32(p, n); }

  inline uint32_t be32(const uint8_t *p)
  {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
  }
  inline void putBe32(std::vector<uint8_t> &v, uint32_t x)
  {
    v.push_back(static_cast<uint8_t>(x >> 24));
    v.push_back(static_cast<uint8_t>(x >> 16));
    v.push_back(static_cast<uint8_t>(x >> 8));
    v.push_back(static_cast<uint8_t>(x));
  }

  // `data` as a zlib stream made of STORED (uncompressed) deflate blocks: valid zlib, needs no
  // compressor. A profile is a few hundred bytes to a few hundred KB, so size is no concern.
  inline std::vector<uint8_t> zlibStored(const uint8_t *data, size_t n)
  {
    std::vector<uint8_t> out{0x78, 0x01};
    size_t pos = 0;
    do
    {
      const size_t len = std::min<size_t>(n - pos, 65535);
      const bool last = pos + len >= n;
      out.push_back(last ? 1 : 0); // BFINAL, BTYPE = 00 (stored)
      out.push_back(static_cast<uint8_t>(len & 0xFF));
      out.push_back(static_cast<uint8_t>(len >> 8));
      out.push_back(static_cast<uint8_t>(~len & 0xFF));
      out.push_back(static_cast<uint8_t>((~len >> 8) & 0xFF));
      out.insert(out.end(), data + pos, data + pos + len);
      pos += len;
    } while (pos < n);
    putBe32(out, adler32(data, n));
    return out;
  }

  // ---------------------------------------------------------------- PNG
  inline bool pngSignature(const uint8_t *p, size_t n)
  {
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    return p && n >= 8 && std::memcmp(p, sig, 8) == 0;
  }

  inline bool isType(const uint8_t *type, const char *name) { return std::memcmp(type, name, 4) == 0; }
  inline bool isColorChunk(const uint8_t *type)
  {
    return isType(type, "iCCP") || isType(type, "sRGB") || isType(type, "gAMA") || isType(type, "cHRM");
  }

  // Calls f(type, data, length, offsetOfChunk, fits) for each chunk after the signature whose 8-byte
  // header is in the buffer, in order, until f returns false or the buffer ends. `fits` says whether
  // the whole chunk (data and CRC) is in the buffer; when it is not, f is called once more for that
  // chunk (it may still want the type, as for a huge IDAT) and the walk stops: f must not read `data`.
  template <class F>
  inline void forEachPngChunk(const uint8_t *p, size_t n, F &&f)
  {
    size_t pos = 8;
    while (pos + 8 <= n)
    {
      const uint32_t len = be32(p + pos);
      if (len > 0x7FFFFFFFu)
        return;
      const bool fits = size_t{len} + 4 <= n - pos - 8;
      if (!f(p + pos + 4, p + pos + 8, static_cast<size_t>(len), pos, fits) || !fits)
        return;
      pos += 12 + static_cast<size_t>(len);
    }
  }

  inline std::vector<uint8_t> makeChunk(const char *type, const uint8_t *data, size_t n)
  {
    std::vector<uint8_t> c;
    c.reserve(n + 12);
    putBe32(c, static_cast<uint32_t>(n));
    c.insert(c.end(), type, type + 4);
    c.insert(c.end(), data, data + n);
    putBe32(c, liteui_image::crc32(c.data() + 4, n + 4)); // over the type and the data
    return c;
  }

  // The color chunks of a PNG, payloads only (the CRCs are made again on the way out).
  struct PngColor
  {
    std::vector<uint8_t> iccp; // profile name, NUL, compression method, compressed profile
    std::vector<uint8_t> srgb; // 1 byte: the rendering intent
    std::vector<uint8_t> gama; // 4 bytes: image gamma * 100000
    std::vector<uint8_t> chrm; // 32 bytes: white point and primaries
    bool any() const { return !iccp.empty() || !srgb.empty() || !gama.empty() || !chrm.empty(); }
  };

  // Reads the color chunks that come before the image data. Only the first of each kind counts; a
  // chunk with a wrong size or CRC is skipped (a damaged tag is worse than none). False if the buffer
  // does not start like a PNG.
  inline bool readPngColor(const uint8_t *p, size_t n, PngColor *out)
  {
    *out = PngColor{};
    if (!pngSignature(p, n))
      return false;
    forEachPngChunk(p, n, [&](const uint8_t *type, const uint8_t *data, size_t len, size_t, bool fits)
                    {
      if (isType(type, "IDAT") || isType(type, "IEND"))
        return false; // the color chunks all come first
      if (!isColorChunk(type))
        return true;
      if (!fits)
        return false;
      if (liteui_image::crc32(type, len + 4) != be32(data + len))
        return true;
      std::vector<uint8_t> *dst = nullptr;
      bool sizeOk = false;
      if (isType(type, "iCCP"))
      {
        dst = &out->iccp;
        sizeOk = len >= 4 && len <= kMaxIccBytes;
      }
      else if (isType(type, "sRGB"))
      {
        dst = &out->srgb;
        sizeOk = len == 1;
      }
      else if (isType(type, "gAMA"))
      {
        dst = &out->gama;
        sizeOk = len == 4;
      }
      else
      {
        dst = &out->chrm;
        sizeOk = len == 32;
      }
      if (sizeOk && dst->empty())
        dst->assign(data, data + len);
      return true; });
    return true;
  }

  // The chunks to write, in the order the specification wants: iCCP or sRGB (iCCP wins), gAMA, cHRM.
  inline std::vector<uint8_t> colorChunkBytes(const PngColor &c)
  {
    std::vector<uint8_t> out;
    const auto add = [&](const char *type, const std::vector<uint8_t> &payload)
    {
      const std::vector<uint8_t> chunk = makeChunk(type, payload.data(), payload.size());
      out.insert(out.end(), chunk.begin(), chunk.end());
    };
    if (!c.iccp.empty())
      add("iCCP", c.iccp);
    else if (!c.srgb.empty())
      add("sRGB", c.srgb);
    if (!c.gama.empty())
      add("gAMA", c.gama);
    if (!c.chrm.empty())
      add("cHRM", c.chrm);
    return out;
  }

  // Builds the start of a PNG (signature, IHDR, then `c`'s chunks, then the other chunks that came
  // before the first IDAT, without any color chunk of their own) from the first `n` bytes `p` of a PNG.
  // `*idatAt` is the offset of the first IDAT chunk in `p`: everything from there on is copied as it is.
  // False if `p` does not start with a PNG signature and a 13-byte IHDR, or no IDAT starts inside it.
  inline bool buildColoredHead(const uint8_t *p, size_t n, const PngColor &c,
                               std::vector<uint8_t> *head, size_t *idatAt)
  {
    if (!pngSignature(p, n))
      return false;
    size_t ihdrEnd = 0, idat = 0;
    bool first = true, ihdrOk = false;
    std::vector<std::pair<size_t, size_t>> keep; // [begin, end) of the chunks to keep after the new ones
    forEachPngChunk(p, n, [&](const uint8_t *type, const uint8_t *, size_t len, size_t at, bool fits)
                    {
      if (first)
      {
        first = false;
        if (!isType(type, "IHDR") || len != 13 || !fits)
          return false;
        ihdrOk = true;
        ihdrEnd = at + 12 + len;
        return true;
      }
      if (isType(type, "IDAT")) // only its start is needed: the data is copied from here on as it is
      {
        idat = at;
        return false;
      }
      if (isType(type, "IEND") || !fits)
        return false;
      if (!isColorChunk(type))
        keep.emplace_back(at, at + 12 + len);
      return true; });
    if (!ihdrOk || idat == 0)
      return false;
    head->assign(p, p + ihdrEnd);
    const std::vector<uint8_t> chunks = colorChunkBytes(c);
    head->insert(head->end(), chunks.begin(), chunks.end());
    for (const auto &k : keep)
      head->insert(head->end(), p + k.first, p + k.second);
    *idatAt = idat;
    return true;
  }

  // The whole PNG in memory with `c`'s chunks in place of any it had. False (png untouched) if it is
  // not a PNG with an IHDR and an IDAT.
  inline bool insertColor(std::vector<uint8_t> *png, const PngColor &c)
  {
    std::vector<uint8_t> head;
    size_t idat = 0;
    if (!buildColoredHead(png->data(), png->size(), c, &head, &idat))
      return false;
    head.insert(head.end(), png->begin() + static_cast<std::ptrdiff_t>(idat), png->end());
    *png = std::move(head);
    return true;
  }

  // The same for a file, rewritten through a temporary file next to it and renamed over it (the image
  // data, which can be hundreds of MB, is streamed, never held). False with the file untouched if
  // anything fails.
  inline bool insertColorIntoFile(const std::string &path, const PngColor &c)
  {
    namespace fs = std::filesystem;
    const fs::path target = fsPath(path);
    fs::path tmp = target;
    tmp += ".colortag.tmp";
    bool ok = false;
    {
      std::ifstream in(target, std::ios::binary);
      if (!in)
        return false;
      std::vector<uint8_t> prefix(kPngHeadBytes);
      in.read(reinterpret_cast<char *>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
      prefix.resize(static_cast<size_t>(in.gcount()));
      in.clear();
      std::vector<uint8_t> head;
      size_t idat = 0;
      if (!buildColoredHead(prefix.data(), prefix.size(), c, &head, &idat))
        return false;
      std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
      if (!out)
        return false;
      out.write(reinterpret_cast<const char *>(head.data()), static_cast<std::streamsize>(head.size()));
      in.seekg(static_cast<std::streamoff>(idat));
      std::vector<char> block(size_t{1} << 20);
      while (in)
      {
        in.read(block.data(), static_cast<std::streamsize>(block.size()));
        const std::streamsize got = in.gcount();
        if (got > 0)
          out.write(block.data(), got);
      }
      out.flush();
      ok = static_cast<bool>(out) && in.eof();
    } // both files are closed here (a rename over an open file fails on Windows)
    std::error_code ec;
    if (ok)
    {
      fs::rename(tmp, target, ec);
      ok = !ec;
    }
    if (!ok)
      fs::remove(tmp, ec);
    return ok;
  }

  inline std::string sanitizeName(const std::string &s) { return icc::sanitizeName(s); }

  // ---------------------------------------------------------------- ICC
  // A readable name for an ICC profile: its 'desc' tag (see icc::description). Empty if it can't be read.
  inline std::string iccDescription(const uint8_t *icc, size_t n) { return icc::description(icc, n); }

  // The ICC profile of a JPEG, whole: its APP2 payloads (see exif::JpegMeta::icc) without their
  // "ICC_PROFILE\0" + sequence header (14 bytes each).
  inline std::vector<uint8_t> assembleIcc(const std::vector<std::vector<uint8_t>> &chunks)
  {
    std::vector<uint8_t> icc;
    for (const auto &c : chunks)
      if (c.size() > 14)
        icc.insert(icc.end(), c.begin() + 14, c.end());
    return icc;
  }

  // ---------------------------------------------------------------- describing
  struct ColorTag
  {
    std::string text; // for the Info pane; empty when the file could not be read
    bool srgb = true; // false: the file is tagged as something else
    color::Known known = color::Known::Srgb; // Other: a profile that is not one of the well-known spaces
  };

  inline bool containsNoCase(const std::string &hay, const char *needle)
  {
    const std::string n = needle;
    return std::search(hay.begin(), hay.end(), n.begin(), n.end(), [](char a, char b)
                       { return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b)); }) != hay.end();
  }

  // An embedded profile called `name` (empty: unnamed), sRGB or not as the caller has decided.
  inline ColorTag describeProfile(const std::string &name, bool srgb)
  {
    ColorTag t;
    if (srgb)
    {
      t.text = "sRGB (embedded profile)";
      return t;
    }
    t.srgb = false;
    t.known = color::Known::Other;
    t.text = (name.empty() ? std::string("unnamed profile") : name) + " (embedded profile, not sRGB)";
    return t;
  }
  // The same when only the NAME is known: it is sRGB if the name says so. (What a profile that cannot be
  // read is judged by; a readable profile is judged by its colors, see profileOfIcc.)
  inline ColorTag describeProfile(const std::string &name) { return describeProfile(name, containsNoCase(name, "srgb")); }

  inline std::string profileNameOf(const PngColor &c)
  {
    std::string raw;
    for (size_t i = 0; i < c.iccp.size() && c.iccp[i] != 0 && i < kProfileNameMax + 1; ++i)
      raw.push_back(static_cast<char>(c.iccp[i]));
    return sanitizeName(raw);
  }

  // ---------------------------------------------------------------- what the tags mean
  // The ICC profile inside an iCCP chunk's payload (name, NUL, compression method 0, a zlib stream),
  // inflated. False if the payload is damaged, not deflate, or inflates to more than kMaxIccBytes.
  inline bool pngIccBytes(const PngColor &c, std::vector<uint8_t> *bytes)
  {
    bytes->clear();
    size_t i = 0;
    while (i < c.iccp.size() && c.iccp[i] != 0 && i <= kProfileNameMax)
      ++i;
    if (i + 2 >= c.iccp.size() || c.iccp[i] != 0 || c.iccp[i + 1] != 0)
      return false;
    return inflate::zlibDecompress(c.iccp.data() + i + 2, c.iccp.size() - i - 2, bytes, kMaxIccBytes);
  }

  // A profile's bytes as a ColorProfile. `chunkName` is the name a PNG's iCCP chunk gave it (it wins over
  // the profile's own description; empty: use the description). A profile whose colors can be read is
  // classified by its numbers; one that cannot (lookup tables only, CMYK, damaged) is IccUnread and is
  // judged by its name alone, as every profile was before the colors were read.
  inline color::ColorProfile profileOfIcc(std::vector<uint8_t> bytes, const std::string &chunkName)
  {
    color::ColorProfile p;
    p.icc = std::move(bytes);
    const icc::Profile q = icc::parse(p.icc.data(), p.icc.size());
    p.name = chunkName.empty() ? q.name : chunkName;
    if (q.usable())
    {
      p.origin = color::Origin::Icc;
      p.space = q.space;
      p.known = color::classify(q.space);
      return p;
    }
    p.origin = color::Origin::IccUnread;
    p.supported = false;
    p.problem = q.problem;
    p.known = containsNoCase(p.name, "srgb") ? color::Known::Srgb : color::Known::Other;
    return p;
  }

  inline color::ColorProfile profileOfPngIccp(const PngColor &c)
  {
    std::vector<uint8_t> bytes;
    const std::string name = profileNameOf(c);
    if (pngIccBytes(c, &bytes))
      return profileOfIcc(std::move(bytes), name);
    color::ColorProfile p; // the profile can't be inflated: the name is all there is
    p.origin = color::Origin::IccUnread;
    p.name = name;
    p.supported = false;
    p.problem = "the embedded profile could not be decompressed";
    p.known = containsNoCase(name, "srgb") ? color::Known::Srgb : color::Known::Other;
    return p;
  }

  // The cHRM chunk (white point, then red, green, blue; each x and y times 100000) as primaries. False if the
  // chunk is not 32 bytes, a value is out of range, or the three primaries do not span a color space.
  inline bool primariesFromChrm(const std::vector<uint8_t> &chrm, color::Primaries *out)
  {
    if (chrm.size() != 32)
      return false;
    double v[8];
    for (size_t i = 0; i < 8; ++i)
    {
      v[i] = be32(chrm.data() + 4 * i) / 100000.0;
      if (!(v[i] >= 0.0 && v[i] <= 1.0) || (i % 2 == 1 && v[i] <= 0.0))
        return false;
    }
    const color::Primaries p{{v[2], v[3]}, {v[4], v[5]}, {v[6], v[7]}, {v[0], v[1]}};
    const color::Xyz r = color::xyzOf(p.r), g = color::xyzOf(p.g), b = color::xyzOf(p.b);
    if (!(std::fabs(color::det({r.x, g.x, b.x, r.y, g.y, b.y, r.z, g.z, b.z})) > 1e-9))
      return false;
    *out = p;
    return true;
  }

  // What a PNG's chunks say. iCCP wins, then sRGB, then gAMA / cHRM (a gAMA of about 0.45455 is the sRGB
  // curve; another gamma is a plain power curve; no cHRM means sRGB primaries). No chunk: untagged.
  inline color::ColorProfile profileOfPng(const PngColor &c)
  {
    using namespace color;
    if (!c.iccp.empty())
      return profileOfPngIccp(c);
    ColorProfile p; // untagged: sRGB assumed
    if (!c.srgb.empty())
    {
      p.origin = Origin::PngSrgb;
      return p;
    }
    if (c.gama.empty() && c.chrm.empty())
      return p;
    p.origin = Origin::PngChunks;
    Primaries prim = kSrgbPrimaries;
    const bool primOk = c.chrm.empty() || primariesFromChrm(c.chrm, &prim);
    Transfer t = Transfer::srgb();
    bool gammaOk = true;
    if (!c.gama.empty())
    {
      const double g = be32(c.gama.data()) / 100000.0; // the file's gamma: 0.45455 for sRGB-like
      if (g > 0.0 && std::fabs(g - 0.45455) <= 0.005)
        t = Transfer::srgb();
      else if (g > 0.0 && 1.0 / g >= 0.1 && 1.0 / g <= 10.0)
        t = Transfer::makeGamma(1.0 / g);
      else
        gammaOk = false;
    }
    if (!primOk || !gammaOk)
    {
      p.supported = false;
      p.known = Known::Other;
      p.problem = !primOk ? "the cHRM chunk is not usable" : "the gAMA chunk is not usable";
      return p;
    }
    p.space = makeSpace(prim, t);
    p.known = classify(p.space);
    return p;
  }

  // What a JPEG says: its ICC profile if it has one; else its EXIF ColorSpace (1: sRGB) or Adobe RGB
  // (ColorSpace 2, or the interoperability index R03 that cameras write instead of a profile); else nothing.
  inline color::ColorProfile profileOfJpeg(const uint8_t *data, size_t n)
  {
    using namespace color;
    ColorProfile p;
    exif::JpegMeta meta;
    if (!exif::readJpegMeta(data, n, &meta))
      return p;
    if (!meta.icc.empty())
    {
      std::vector<uint8_t> bytes = assembleIcc(meta.icc);
      if (!bytes.empty() && bytes.size() <= kMaxIccBytes)
      {
        p = profileOfIcc(std::move(bytes), "");
        if (p.name.empty())
          p.name = "ICC profile"; // the same fallback colorOfSource uses
        return p;
      }
    }
    exif::ColorHints h;
    exif::readColorHints(data, n, &h);
    if (h.colorSpace == 1)
    {
      p.origin = Origin::ExifSrgb;
      return p;
    }
    if (h.colorSpace == 2 || h.interop == "R03")
    {
      p.origin = Origin::ExifAdobeRgb;
      p.name = knownName(Known::AdobeRgb);
      p.space = makeSpace(Known::AdobeRgb);
      p.known = Known::AdobeRgb;
    }
    return p;
  }

  // What a TIFF or WebP says: the ICC profile it embeds (a TIFF's ICCProfile tag, a WebP's ICCP chunk), else
  // nothing (neither format has an sRGB flag or EXIF color hints worth reading here: untagged means sRGB).
  // The profile is read from the container, not from `head`: a TIFF's tags can sit at the end of the file.
  inline color::ColorProfile profileOfTiffOrWebp(const std::string &path, image_formats::Container kind)
  {
    color::ColorProfile p;
    std::vector<uint8_t> bytes = kind == image_formats::Container::Tiff ? tiff_codec::iccProfileOf(path)
                                                                        : webp_riff::iccProfileOf(path);
    if (bytes.empty() || bytes.size() > kMaxIccBytes)
      return p;
    p = profileOfIcc(std::move(bytes), "");
    if (p.name.empty())
      p.name = "ICC profile"; // the same fallback profileOfJpeg uses
    return p;
  }

  // What the file at `path` says about its color (a PNG by its signature, a TIFF or WebP by theirs, a JPEG by
  // its extension and contents; anything else is untagged). False if the file can't be read.
  inline bool profileOfFile(const std::string &path, color::ColorProfile *out, size_t prefixBytes = kInfoPrefixBytes)
  {
    *out = color::ColorProfile{};
    // A RAW is developed to sRGB on opening; tags inside the file (a DNG is a TIFF) don't describe that.
    if (image_formats::isRawExt(fileExtLower(path)))
      return false;
    std::vector<uint8_t> head;
    if (!readFilePrefix(path, prefixBytes, &head) || head.empty())
      return false;
    if (pngSignature(head.data(), head.size()))
    {
      PngColor c;
      if (readPngColor(head.data(), head.size(), &c))
        *out = profileOfPng(c);
      return true;
    }
    if (isJpegPath(path))
    {
      *out = profileOfJpeg(head.data(), head.size());
      return true;
    }
    const image_formats::Container kind = image_formats::sniffBytes(head.data(), head.size());
    if (kind == image_formats::Container::Tiff || kind == image_formats::Container::WebP)
      *out = profileOfTiffOrWebp(path, kind);
    return true;
  }

  // The Info-pane wording for a profile. (A PNG's chunk cases are worded by describePng.)
  inline ColorTag describeProfileOf(const color::ColorProfile &p)
  {
    using color::Origin;
    ColorTag t;
    t.known = p.known;
    t.srgb = p.known == color::Known::Srgb;
    switch (p.origin)
    {
    case Origin::Untagged:
      t.text = "untagged (assumed sRGB)";
      break;
    case Origin::Icc:
    case Origin::IccUnread:
    {
      if (t.srgb)
      {
        t.text = "sRGB (embedded profile)";
        break;
      }
      std::string name = p.name;
      if (name.empty())
        name = p.origin == Origin::Icc && p.known != color::Known::Other ? color::knownName(p.known) : "unnamed profile";
      t.text = name + " (embedded profile, not sRGB)";
      break;
    }
    case Origin::PngSrgb:
      t.text = "sRGB";
      break;
    case Origin::PngChunks:
      t.text = t.srgb ? "sRGB (PNG gAMA / cHRM)" : "custom color space (PNG gAMA / cHRM)";
      break;
    case Origin::ExifSrgb:
      t.text = "sRGB (EXIF)";
      break;
    case Origin::ExifAdobeRgb:
      t.text = "Adobe RGB (EXIF, no profile embedded)";
      break;
    case Origin::Assigned:
      t.text = p.name + " (assigned)";
      break;
    }
    return t;
  }

  inline ColorTag describePng(const PngColor &c)
  {
    const color::ColorProfile p = profileOfPng(c);
    ColorTag t = describeProfileOf(p);
    if (p.origin != color::Origin::PngChunks)
      return t;
    // The wording that says WHICH chunks decided it.
    const bool haveGama = !c.gama.empty(), havePrim = !c.chrm.empty();
    const double g = haveGama ? be32(c.gama.data()) / 100000.0 : 0.0; // the file's gamma, 0.45455 for sRGB-like
    const bool srgbCurve = haveGama && g > 0.0 && std::fabs(g - 0.45455) <= 0.005;
    char buf[64];
    if (haveGama && !srgbCurve) // some other gamma, usable or not
    {
      std::snprintf(buf, sizeof buf, "gamma %.2f, not sRGB", g > 0.0 ? 1.0 / g : 0.0);
      t.srgb = false;
      t.known = color::Known::Other;
      t.text = buf;
      if (havePrim)
        t.text += " (with primaries)";
      return t;
    }
    if (!p.supported) // an sRGB curve (or none) with primaries that make no sense
    {
      t.srgb = false;
      t.known = color::Known::Other;
      t.text = "custom primaries, not sRGB";
      return t;
    }
    if (t.srgb)
      t.text = havePrim ? (haveGama ? "sRGB (gAMA + cHRM)" : "sRGB primaries (assumed sRGB)") : "gamma 2.2 (assumed sRGB)";
    else if (p.known != color::Known::Other)
      t.text = std::string(color::knownName(p.known)) + (haveGama ? " (gAMA + cHRM), not sRGB" : " primaries, not sRGB");
    else
    {
      const color::Known prim = color::classifyPrimaries(p.space.toXyz);
      t.text = prim != color::Known::Other ? std::string(color::knownName(prim)) + " primaries, not sRGB"
                                           : std::string("custom primaries, not sRGB");
    }
    return t;
  }

  // What the file at `path` is tagged as: a PNG by its signature (not its extension), a JPEG by its
  // ICC profile or its EXIF color hints. Anything else, or a picture with no tag, is "untagged (assumed
  // sRGB)". An unreadable file gives an empty text. `profile` (optional) gets what the tag was worded
  // from, out of the same read of the file.
  inline ColorTag colorTagOf(const std::string &path, color::ColorProfile *profile = nullptr)
  {
    ColorTag t;
    if (profile)
      *profile = color::ColorProfile{};
    std::vector<uint8_t> head;
    if (!readFilePrefix(path, kInfoPrefixBytes, &head) || head.empty())
      return t;
    t.text = "untagged (assumed sRGB)";
    if (pngSignature(head.data(), head.size()))
    {
      PngColor c;
      if (!readPngColor(head.data(), head.size(), &c))
        return t;
      if (profile)
        *profile = profileOfPng(c);
      return describePng(c);
    }
    if (isJpegPath(path))
    {
      const color::ColorProfile p = profileOfJpeg(head.data(), head.size());
      if (profile)
        *profile = p;
      return describeProfileOf(p);
    }
    const image_formats::Container kind = image_formats::sniffBytes(head.data(), head.size());
    if (kind == image_formats::Container::Tiff || kind == image_formats::Container::WebP)
    {
      const color::ColorProfile p = profileOfTiffOrWebp(path, kind);
      if (profile)
        *profile = p;
      return describeProfileOf(p);
    }
    return t;
  }

  // The tags `sourcePath` (a PNG or a JPEG) has, as the chunks a PNG export gets: its own for a PNG, an
  // iCCP made from the profile for a JPEG. Empty (any() false) for an untagged or unreadable source.
  // `*text` gets the description for the status line.
  inline PngColor colorOfSource(const std::string &sourcePath, std::string *text)
  {
    PngColor c;
    std::vector<uint8_t> head;
    if (!readFilePrefix(sourcePath, kCarryPrefixBytes, &head) || head.empty())
      return c;
    if (pngSignature(head.data(), head.size()))
    {
      if (readPngColor(head.data(), head.size(), &c) && c.any() && text)
        *text = describePng(c).text;
      return c;
    }
    if (isJpegPath(sourcePath))
    {
      exif::JpegMeta meta;
      if (exif::readJpegMeta(head.data(), head.size(), &meta) && !meta.icc.empty())
      {
        std::vector<uint8_t> bytes = assembleIcc(meta.icc);
        if (bytes.empty() || bytes.size() > kMaxIccBytes)
          return c;
        std::string name = iccDescription(bytes.data(), bytes.size());
        if (name.empty())
          name = "ICC profile";
        c.iccp.assign(name.begin(), name.end());
        c.iccp.push_back(0); // end of the name
        c.iccp.push_back(0); // compression method 0 (deflate)
        const std::vector<uint8_t> z = zlibStored(bytes.data(), bytes.size());
        c.iccp.insert(c.iccp.end(), z.begin(), z.end());
        if (text)
        {
          color::ColorProfile p = profileOfIcc(std::move(bytes), "");
          p.name = name;
          *text = describeProfileOf(p).text;
        }
      }
    }
    return c;
  }

  // Writes the source's color tags into the PNG that was just exported at `pngPath`. Returns the
  // description of what was written ("Display P3 (embedded profile, not sRGB)"), or "" when the source
  // has no tag or the file could not be rewritten (the export itself stays valid either way).
  inline std::string carryColorToPng(const std::string &pngPath, const std::string &sourcePath)
  {
    std::string text;
    const PngColor c = colorOfSource(sourcePath, &text);
    if (!c.any() || !insertColorIntoFile(pngPath, c))
      return {};
    return text;
  }

  // The chunks that tag a PNG as `k` (sRGB, Display P3 or Adobe RGB; any other space gives nothing, any() is
  // false). sRGB is the sRGB chunk (rendering intent 0, perceptual, as the synthesized profile's header says)
  // together with the gAMA and cHRM values the PNG specification asks to be written beside it, so a reader
  // that doesn't know the sRGB chunk still gets the right curve and primaries. The others are an iCCP chunk
  // holding the synthesized profile (stored deflate blocks: valid zlib, no compressor needed) and nothing
  // else: gAMA / cHRM beside an iCCP are to be ignored anyway.
  inline PngColor pngColorOfKnown(color::Known k)
  {
    PngColor c;
    if (k == color::Known::Srgb)
    {
      c.srgb = {0};
      putBe32(c.gama, 45455); // 1 / 2.2, as the specification gives it
      for (const uint32_t v : {31270u, 32900u, 64000u, 33000u, 30000u, 60000u, 15000u, 6000u})
        putBe32(c.chrm, v); // white x y, red x y, green x y, blue x y
      return c;
    }
    const std::vector<uint8_t> bytes = icc_write::synthesize(k);
    if (bytes.empty())
      return c;
    const std::string name = sanitizeName(icc_write::profileName(k));
    c.iccp.assign(name.begin(), name.end());
    c.iccp.push_back(0); // end of the name
    c.iccp.push_back(0); // compression method 0 (deflate)
    const std::vector<uint8_t> z = zlibStored(bytes.data(), bytes.size());
    c.iccp.insert(c.iccp.end(), z.begin(), z.end());
    return c;
  }

  // The ICC profile a JPEG export should carry for a source whose tags are `p` (what profileOfFile read), when
  // the source is NOT itself a JPEG (a JPEG source's own profile is carried by embedSourceMetadata):
  //   * an embedded profile: its bytes, as they are (even one whose colors can't be read: it is the file's
  //     statement and nothing is converted),
  //   * a PNG's gAMA / cHRM that are not sRGB: a profile synthesized from those numbers,
  //   * anything else (untagged, an sRGB chunk, sRGB numbers): empty, because an untagged JPEG is sRGB.
  inline std::vector<uint8_t> profileBytesForJpeg(const color::ColorProfile &p)
  {
    using color::Origin;
    if ((p.origin == Origin::Icc || p.origin == Origin::IccUnread) && !p.icc.empty())
      return p.icc;
    if (p.origin == Origin::PngChunks && p.supported && p.known != color::Known::Srgb)
    {
      std::vector<uint8_t> bytes = icc_write::synthesize(p.known); // Display P3, Adobe RGB
      if (bytes.empty())
        bytes = icc_write::synthesize(p.space, "Custom RGB (from PNG gAMA and cHRM)");
      return bytes;
    }
    return {};
  }

  // The ICC profile a TIFF or WebP export should carry for a source whose tags are `p` (what profileOfFile
  // read), whatever the source's own format is: the same rule as profileBytesForJpeg (an embedded profile as
  // it is; a PNG's gAMA / cHRM that are not sRGB as a synthesized one), plus a JPEG with no profile that
  // says Adobe RGB through its EXIF hints (a profile is synthesized, because an untagged TIFF or WebP would
  // be read as sRGB). Empty for an untagged or sRGB source.
  inline std::vector<uint8_t> profileBytesForContainer(const color::ColorProfile &p)
  {
    std::vector<uint8_t> bytes = profileBytesForJpeg(p);
    if (bytes.empty() && p.origin == color::Origin::ExifAdobeRgb)
      bytes = icc_write::synthesize(color::Known::AdobeRgb);
    return bytes;
  }

  // Takes the color chunks the PNG encoder wrote on its own out of a file it just wrote.
  //   * Linux: liteui's libpng backend writes none, so there is nothing to do (returns true at once).
  //   * Windows: WIC always writes gAMA + cHRM chunks of its own. An export must come out of the encoder
  //     untagged, so that the source's tags (or none) are the only ones it carries (nothing is ever
  //     invented). Call it right after liteui_image::encodePng, before carryColorToPng. Best effort: the
  //     PNG is valid either way, and false only says that the chunks are still there.
  inline bool dropEncoderColor(const std::string &pngPath)
  {
#if defined(_WIN32)
    return insertColorIntoFile(pngPath, PngColor{});
#else
    (void)pngPath;
    return true;
#endif
  }

} // namespace color_tag