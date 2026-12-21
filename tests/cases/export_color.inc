// cases/export_color.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace export_color_cases so they
// cannot collide with other cases.
//
// engine/workers/export_worker.hpp, the COLOR half: the Export pane's
// "Color space" converts a picture into sRGB / Display P3 / Adobe RGB and writes a profile for it; "Keep
// source" (the default) converts nothing and carries the source's own tags.
//
// Real files in a temp folder, exported by the real exportPicture and read back with the real decoders. Two
// things are checked, and kept apart: the PIXELS against a conversion made here with cms::build (the same
// engine, but the test decides what it should be applied to), and the TAGS that were written, read back
// with the same reader the Info pane uses (color_tag::profileOfFile).

#include "engine/workers/export_worker.hpp"

#include "encode_helpers.hpp" // writePng8 / writePng16 / jpegBytes
#include "icc_fixture.hpp"    // lutOnly(): a profile whose colors can't be read

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace export_color_cases
{
using Bytes = std::vector<uint8_t>;
using color::Known;
using color::Origin;

struct TempDir
{
  std::filesystem::path dir;
  TempDir()
  {
    static int n = 0;
    dir = std::filesystem::temp_directory_path() /
          ("literoom_export_color_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
           std::to_string(n++));
    std::filesystem::create_directories(dir);
  }
  ~TempDir()
  {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::string path(const std::string &name) const { return u8ToString(dir / fsPath(name)); }
  std::string root() const { return u8ToString(dir); }
};

// A gradient with saturated colors, so a change of color space moves most pixels by several levels.
static CanvasImage makeImage(int w, int h)
{
  CanvasImage img(w, h);
  img.pixels.resize(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &img.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / std::max(1, w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / std::max(1, h - 1));
      p[2] = 90;
      p[3] = 255;
    }
  return img;
}

static void writeBytes(const std::string &path, const Bytes &b)
{
  std::ofstream f(fsPath(path), std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
}
static Bytes readBytes(const std::string &path)
{
  std::ifstream f(fsPath(path), std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

// An 8-bit PNG tagged as `k` (sRGB chunk or iCCP; Other: left untagged).
static std::string taggedPng(const TempDir &d, const std::string &name, int w, int h, Known k)
{
  const std::string p = d.path(name);
  std::string err;
  REQUIRE(encode_helpers::writePng8(p, makeImage(w, h), &err));
  if (k != Known::Other)
    REQUIRE(color_tag::insertColorIntoFile(p, color_tag::pngColorOfKnown(k)));
  return p;
}

// A PNG with an iCCP chunk of exactly these profile bytes.
static std::string pngWithProfile(const TempDir &d, const std::string &name, int w, int h,
                                  const std::string &profileName, const Bytes &profile)
{
  const std::string p = d.path(name);
  std::string err;
  REQUIRE(encode_helpers::writePng8(p, makeImage(w, h), &err));
  color_tag::PngColor c;
  c.iccp.assign(profileName.begin(), profileName.end());
  c.iccp.push_back(0);
  c.iccp.push_back(0);
  const Bytes z = color_tag::zlibStored(profile.data(), profile.size());
  c.iccp.insert(c.iccp.end(), z.begin(), z.end());
  REQUIRE(color_tag::insertColorIntoFile(p, c));
  return p;
}

// A JPEG whose ICC profile is the synthesized one of `k`, and, when `exifSegment` is given, with that
// APP1 segment right after the SOI marker.
static std::string taggedJpeg(const TempDir &d, const std::string &name, int w, int h, Known k,
                              const Bytes *exifSegment = nullptr)
{
  Bytes jpeg;
  std::string err;
  REQUIRE(encode_helpers::jpegBytes(makeImage(w, h), 95, &jpeg, &err));
  if (k != Known::Other)
  {
    exif::JpegMeta m;
    const Bytes icc = icc_write::synthesize(k);
    m.icc = exif::iccToSegments(icc.data(), icc.size());
    jpeg = exif::embed(jpeg, m, w, h);
  }
  if (exifSegment)
    jpeg.insert(jpeg.begin() + 2, exifSegment->begin(), exifSegment->end());
  const std::string p = d.path(name);
  writeBytes(p, jpeg);
  return p;
}

// An EXIF APP1 segment whose only content is the ColorSpace tag (what a camera writes for Adobe RGB when it
// embeds no profile).
static Bytes exifColorSpaceSegment(int colorSpace)
{
  Bytes t{'I', 'I', 0x2A, 0};
  const auto le16 = [&](uint32_t v)
  {
    t.push_back(static_cast<uint8_t>(v));
    t.push_back(static_cast<uint8_t>(v >> 8));
  };
  const auto le32 = [&](uint32_t v)
  {
    le16(v & 0xFFFF);
    le16(v >> 16);
  };
  const auto entry = [&](uint32_t tag, uint32_t type, uint32_t count, uint32_t value)
  {
    le16(tag);
    le16(type);
    le32(count);
    le32(value);
  };
  le32(8);
  le16(1); // IFD0: one entry, the pointer to the Exif IFD (right after this IFD: 8 + 2 + 12 + 4)
  entry(0x8769, 4, 1, 26);
  le32(0);
  le16(1); // Exif IFD: ColorSpace
  entry(0xA001, 3, 1, static_cast<uint32_t>(colorSpace));
  le32(0);
  Bytes payload{'E', 'x', 'i', 'f', 0, 0};
  payload.insert(payload.end(), t.begin(), t.end());
  const size_t len = payload.size() + 2;
  Bytes seg{0xFF, 0xE1, static_cast<uint8_t>(len >> 8), static_cast<uint8_t>(len)};
  seg.insert(seg.end(), payload.begin(), payload.end());
  return seg;
}

static color::ColorProfile profileOf(const std::string &path)
{
  color::ColorProfile p;
  REQUIRE(color_tag::profileOfFile(path, &p, color_tag::kCarryPrefixBytes));
  return p;
}

static color_tag::PngColor pngChunksOf(const std::string &path)
{
  const Bytes b = readBytes(path);
  color_tag::PngColor c;
  REQUIRE(color_tag::readPngColor(b.data(), b.size(), &c));
  return c;
}

static std::optional<CanvasImage> readBack(const std::string &p)
{
  std::string err;
  return liteui_image::decodeFile(p, &err);
}

static ExportSettings settingsFor(const TempDir &out, bool jpeg, bool png16, color::ExportSpace space)
{
  ExportSettings s;
  s.format = jpeg ? ExportFormat::Jpeg : (png16 ? ExportFormat::Png16 : ExportFormat::Png);
  s.space = space;
  s.folder = out.root();
  return s;
}

static void writeSidecar(const std::string &imagePath, int w, int h, color::Assign assign)
{
  AdjustmentSet adj;
  adj.setOriginalSize(w, h);
  std::ofstream f(fsPath(sidecarFileOf(imagePath)), std::ios::binary);
  f << sidecarFileText(baseName(imagePath), w, h, adj.toJson(), PhotoMeta{}, {}, assign);
}

// What a pixel of `from` becomes in `to`: the conversion the export must have made (unedited pictures leave
// the pipeline's levels as they are).
static std::array<float, 3> converted(Known from, Known to, int r, int g, int b)
{
  std::array<float, 3> v{static_cast<float>(r), static_cast<float>(g), static_cast<float>(b)};
  const cms::Transform t = cms::build(color::makeSpace(from), color::makeSpace(to));
  if (!t.identity)
    t.convert(v[0], v[1], v[2]);
  return v;
}

// The largest difference, in 8-bit levels, between an exported picture and `src` converted from -> to.
static double worstDiff8(const CanvasImage &src, const CanvasImage &back, Known from, Known to)
{
  double worst = 0.0;
  for (size_t i = 0; i + 4 <= src.pixels.size(); i += 4)
  {
    const auto want = converted(from, to, src.pixels[i], src.pixels[i + 1], src.pixels[i + 2]);
    for (size_t c = 0; c < 3; ++c)
      worst = std::max(worst, std::fabs(static_cast<double>(back.pixels[i + c]) - want[c]));
  }
  return worst;
}

static double meanDiff8(const CanvasImage &src, const CanvasImage &back, Known from, Known to)
{
  double sum = 0.0;
  size_t n = 0;
  for (size_t i = 0; i + 4 <= src.pixels.size(); i += 4)
  {
    const auto want = converted(from, to, src.pixels[i], src.pixels[i + 1], src.pixels[i + 2]);
    for (size_t c = 0; c < 3; ++c, ++n)
      sum += std::fabs(static_cast<double>(back.pixels[i + c]) - want[c]);
  }
  return n ? sum / static_cast<double>(n) : 0.0;
}

static bool has(const std::string &hay, const char *needle) { return hay.find(needle) != std::string::npos; }

// ------------------------------------------------------------------------------------------ Keep source

TEST_CASE("export_color: keepSourceChangesNothing", "[export_color]")
{
  // The default: today's behavior. Pixels untouched, the source's own profile bytes travel with them.
  TempDir in, out;
  const std::string src = taggedPng(in, "p3.png", 24, 16, Known::DisplayP3);
  std::set<std::string> used;
  const ExportOutcome o =
      exportPicture(src, settingsFor(out, false, false, color::ExportSpace::KeepSource), used);
  REQUIRE(o.ok);
  const auto back = readBack(o.outFile);
  REQUIRE(back.has_value());
  CHECK((back->pixels == makeImage(24, 16).pixels));
  const color::ColorProfile p = profileOf(o.outFile);
  CHECK(p.origin == Origin::Icc);
  CHECK(p.known == Known::DisplayP3);
  CHECK(p.icc == icc_write::synthesize(Known::DisplayP3)); // the source's profile, byte for byte
  CHECK(has(o.note, "kept"));
}

TEST_CASE("export_color: keepSourceUntaggedStaysUntagged", "[export_color]")
{
  TempDir in, out;
  const std::string src = taggedPng(in, "plain.png", 16, 16, Known::Other);
  for (const bool jpeg : {false, true})
  {
    std::set<std::string> used;
    const ExportOutcome o =
        exportPicture(src, settingsFor(out, jpeg, false, color::ExportSpace::KeepSource), used);
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).origin == Origin::Untagged); // nothing is ever invented
    CHECK(o.note.empty());
  }
}

// ----------------------------------------------------------------------------------------- converting

TEST_CASE("export_color: pngIsConvertedAndTagged", "[export_color]")
{
  TempDir in, out;
  const CanvasImage original = makeImage(24, 16);
  const std::string src = taggedPng(in, "p3.png", 24, 16, Known::DisplayP3);

  {
    // Display P3 -> sRGB: every pixel is what the conversion says; the file says "sRGB".
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::Srgb), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK(worstDiff8(original, *back, Known::DisplayP3, Known::Srgb) <= 1.0);
    CHECK((back->pixels != original.pixels)); // and it really did change
    const color_tag::PngColor c = pngChunksOf(o.outFile);
    CHECK((c.srgb.size() == 1 && c.srgb[0] == 0));
    CHECK(c.iccp.empty());
    CHECK((!c.gama.empty() && !c.chrm.empty())); // the values the specification wants beside the sRGB chunk
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.origin == Origin::PngSrgb);
    CHECK(p.known == Known::Srgb);
    CHECK(o.note == " [converted to sRGB]");
  }
  {
    // Display P3 -> Adobe RGB: an iCCP with the synthesized Adobe RGB profile.
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::AdobeRgb), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK(worstDiff8(original, *back, Known::DisplayP3, Known::AdobeRgb) <= 1.0);
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.origin == Origin::Icc);
    CHECK(p.known == Known::AdobeRgb);
    CHECK(p.icc == icc_write::synthesize(Known::AdobeRgb));
    CHECK(o.note == " [converted to Adobe RGB (1998)]");
  }
  {
    // Display P3 -> Display P3: nothing to convert, and the file's own profile is kept as it is.
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::DisplayP3), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK((back->pixels == original.pixels));
    CHECK(profileOf(o.outFile).known == Known::DisplayP3);
    CHECK(has(o.note, "kept"));
  }
}

TEST_CASE("export_color: png16IsConvertedAndTagged", "[export_color]")
{
  // The 16-bit render keeps the conversion's fraction: every sample is within a few 16-bit steps of the exact
  // value, where an 8-bit export can only be within half an 8-bit level (128 steps).
  TempDir in, out;
  const CanvasImage original = makeImage(24, 16);
  const std::string src = in.path("src16.png"); // untagged: sRGB
  std::string err;
  REQUIRE(encode_helpers::writePng16(src, widenImage(original), &err));
  for (const color::ExportSpace space :
       {color::ExportSpace::Srgb, color::ExportSpace::DisplayP3, color::ExportSpace::AdobeRgb})
  {
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, true, space), used);
    REQUIRE(o.ok);
    const auto back = decodeImage16(o.outFile, &err);
    REQUIRE(back.has_value());
    const Known to = color::exportKnown(space);
    double worst = 0.0;
    for (size_t i = 0; i + 4 <= original.pixels.size(); i += 4)
    {
      const auto want = converted(Known::Srgb, to, original.pixels[i], original.pixels[i + 1], original.pixels[i + 2]);
      for (size_t c = 0; c < 3; ++c)
        worst = std::max(worst, std::fabs(static_cast<double>(back->pixels[i + c]) - want[c] * 257.0));
    }
    CHECK(worst <= 3.0);
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.known == to);
    if (to == Known::Srgb)
    {
      CHECK(p.origin == Origin::PngSrgb);
      CHECK(o.note == " [sRGB profile written]"); // nothing to convert, but the file now says what it is
    }
    else
    {
      CHECK(p.origin == Origin::Icc);
      CHECK(p.icc == icc_write::synthesize(to));
      CHECK(has(o.note, "converted to"));
    }
  }
}

TEST_CASE("export_color: jpegGetsTheTargetProfile", "[export_color]")
{
  TempDir in, out;
  const CanvasImage original = makeImage(32, 32);
  const std::string plain = taggedPng(in, "plain.png", 32, 32, Known::Other); // untagged: sRGB
  // The profile is not personal data: it is written with or without the EXIF the pane keeps.
  for (const bool keepMetadata : {true, false})
  {
    ExportSettings s = settingsFor(out, true, false, color::ExportSpace::DisplayP3);
    s.keepMetadata = keepMetadata;
    s.overwrite = true;
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(plain, s, used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK(meanDiff8(original, *back, Known::Srgb, Known::DisplayP3) < 4.0); // JPEG is lossy: a mean, not a max
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.origin == Origin::Icc);
    CHECK(p.known == Known::DisplayP3);
    CHECK(p.icc == icc_write::synthesize(Known::DisplayP3));
    CHECK(o.note == " [converted to Display P3]");
  }

  // A JPEG source that carries a Display P3 profile, exported as sRGB: the new profile REPLACES the old one
  // (two profiles in one file would make a reader refuse both).
  const std::string p3 = taggedJpeg(in, "p3.jpg", 32, 32, Known::DisplayP3);
  const auto decodedSource = readBack(p3);
  REQUIRE(decodedSource.has_value());
  ExportSettings s = settingsFor(out, true, false, color::ExportSpace::Srgb);
  s.overwrite = true;
  std::set<std::string> used;
  const ExportOutcome o = exportPicture(p3, s, used);
  REQUIRE(o.ok);
  const color::ColorProfile p = profileOf(o.outFile);
  CHECK(p.known == Known::Srgb);
  CHECK(p.icc == icc_write::synthesize(Known::Srgb));
  const auto back = readBack(o.outFile);
  REQUIRE(back.has_value());
  CHECK(meanDiff8(*decodedSource, *back, Known::DisplayP3, Known::Srgb) < 4.0);
}

TEST_CASE("export_color: pngProfileIsCarriedIntoJpeg", "[export_color]")
{
  // "Keep source" used to drop a PNG source's profile on the way into a JPEG ("not carried"). The profile is
  // inflated from the iCCP chunk and rides in the JPEG now.
  TempDir in, out;
  const auto toJpeg = [&](const std::string &src)
  {
    std::set<std::string> used;
    ExportSettings s = settingsFor(out, true, false, color::ExportSpace::KeepSource);
    s.overwrite = true;
    return exportPicture(src, s, used);
  };

  {
    const ExportOutcome o = toJpeg(taggedPng(in, "p3.png", 16, 16, Known::DisplayP3));
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).icc == icc_write::synthesize(Known::DisplayP3));
    CHECK(has(o.note, "kept"));
    CHECK(!has(o.note, "not carried"));
  }
  {
    // An sRGB source needs nothing: an untagged JPEG is sRGB.
    const ExportOutcome o = toJpeg(taggedPng(in, "srgb.png", 16, 16, Known::Srgb));
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).origin == Origin::Untagged);
    CHECK(o.note.empty());
  }
  {
    // gAMA + cHRM with P3 primaries: a profile is made from the numbers.
    const std::string p = in.path("chunks.png");
    std::string err;
    REQUIRE(encode_helpers::writePng8(p, makeImage(16, 16), &err));
    color_tag::PngColor c;
    color_tag::putBe32(c.gama, 45455);
    const color::Primaries &pr = color::kDisplayP3Primaries;
    for (const double v : {pr.white.x, pr.white.y, pr.r.x, pr.r.y, pr.g.x, pr.g.y, pr.b.x, pr.b.y})
      color_tag::putBe32(c.chrm, static_cast<uint32_t>(std::lround(v * 100000.0)));
    REQUIRE(color_tag::insertColorIntoFile(p, c));
    const ExportOutcome o = toJpeg(p);
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).known == Known::DisplayP3);
    CHECK(has(o.note, "kept"));
  }
  {
    // A profile whose colors can't be read is still the file's statement: carried verbatim.
    const Bytes lut = icc_fixture::lutOnly();
    const ExportOutcome o = toJpeg(pngWithProfile(in, "lut.png", 16, 16, "LUT profile", lut));
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).icc == lut);
    CHECK(has(o.note, "kept"));
  }
  {
    // One that can't even be inflated can't be carried, and the status line says so (as it always did).
    const std::string p = in.path("broken.png");
    std::string err;
    REQUIRE(encode_helpers::writePng8(p, makeImage(16, 16), &err));
    color_tag::PngColor c;
    const std::string name = "broken";
    c.iccp.assign(name.begin(), name.end());
    c.iccp.push_back(0);
    c.iccp.push_back(0);
    c.iccp.insert(c.iccp.end(), 40, 0x55); // not a zlib stream
    REQUIRE(color_tag::insertColorIntoFile(p, c));
    const ExportOutcome o = toJpeg(p);
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).origin == Origin::Untagged);
    CHECK(o.note == " (color profile not carried into JPEG)");
  }
}

// ------------------------------------------------------------------------------- Interpret as, EXIF

TEST_CASE("export_color: interpretAsIsHonored", "[export_color]")
{
  TempDir in, out;
  const CanvasImage original = makeImage(24, 16);
  const std::string src = taggedPng(in, "plain.png", 24, 16, Known::Other);
  writeSidecar(src, 24, 16, color::Assign::DisplayP3); // "Interpret as: Display P3", saved with the file

  {
    // Keep source: no pixel moves, but the file now says what the person said it is.
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::KeepSource), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK((back->pixels == original.pixels));
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.known == Known::DisplayP3);
    CHECK(p.icc == icc_write::synthesize(Known::DisplayP3));
    CHECK(o.note == " [Display P3 profile written]");
  }
  {
    // A target: converted FROM what the picture is taken to be (Display P3), not from the file's silence.
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::Srgb), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK(worstDiff8(original, *back, Known::DisplayP3, Known::Srgb) <= 1.0);
    CHECK(profileOf(o.outFile).origin == Origin::PngSrgb);
    CHECK(o.note == " [converted to sRGB]");
  }
  {
    // The open picture comes from memory with its LIVE choice, which wins over what is on disk.
    AdjustmentSet adj;
    adj.setOriginalSize(24, 16);
    ExportInMemory mem;
    mem.original = std::make_shared<Image16>(widenImage(original));
    mem.geometry = ExportGeometry{adj.orient(), adj.angle(), adj.expand(), adj.crop()};
    mem.params = adj.buildRenderParams(nullptr);
    mem.assign = color::Assign::AdobeRgb;
    ExportSettings s = settingsFor(out, false, false, color::ExportSpace::KeepSource);
    s.targetFile = out.path("mem.png");
    std::set<std::string> used;
    const ExportOutcome o = exportRendered(src, std::move(mem), s, used);
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).known == Known::AdobeRgb);
    CHECK(o.note == " [Adobe RGB (1998) profile written]");
  }
}

TEST_CASE("export_color: exifOnlyAdobeRgbGetsItsProfile", "[export_color]")
{
  // Cameras write "Adobe RGB" as an EXIF marker, with no profile. Exported, the picture gets the profile the
  // marker stands for, so other programs show it right.
  TempDir in, out;
  const Bytes seg = exifColorSpaceSegment(2);
  const std::string src = taggedJpeg(in, "adobe.jpg", 24, 16, Known::Other, &seg);
  REQUIRE(profileOf(src).origin == Origin::ExifAdobeRgb); // the fixture reads as intended
  const auto decoded = readBack(src);
  REQUIRE(decoded.has_value());

  for (const bool jpeg : {false, true})
  {
    std::set<std::string> used;
    ExportSettings s = settingsFor(out, jpeg, false, color::ExportSpace::KeepSource);
    s.overwrite = true;
    const ExportOutcome o = exportPicture(src, s, used);
    REQUIRE(o.ok);
    const color::ColorProfile p = profileOf(o.outFile);
    CHECK(p.origin == Origin::Icc);
    CHECK(p.known == Known::AdobeRgb);
    CHECK(p.icc == icc_write::synthesize(Known::AdobeRgb));
    CHECK(o.note == " [Adobe RGB (1998) profile written]");
    if (!jpeg)
    {
      const auto back = readBack(o.outFile);
      REQUIRE(back.has_value());
      CHECK((back->pixels == decoded->pixels)); // Keep source: no pixel moved
    }
  }
  // And converting to sRGB starts from Adobe RGB, not from "no tag".
  std::set<std::string> used;
  const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::Srgb), used);
  REQUIRE(o.ok);
  const auto back = readBack(o.outFile);
  REQUIRE(back.has_value());
  CHECK(worstDiff8(*decoded, *back, Known::AdobeRgb, Known::Srgb) <= 1.0);
}

TEST_CASE("export_color: unreadableProfileIsTakenAsSrgb", "[export_color]")
{
  TempDir in, out;
  const CanvasImage original = makeImage(24, 16);
  const Bytes lut = icc_fixture::lutOnly(); // lookup tables only: its colors can't be read
  const std::string src = pngWithProfile(in, "lut.png", 24, 16, "LUT profile", lut);
  REQUIRE(!profileOf(src).supported);
  {
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::DisplayP3), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK(worstDiff8(original, *back, Known::Srgb, Known::DisplayP3) <= 1.0);
    CHECK(profileOf(o.outFile).known == Known::DisplayP3);
    CHECK(o.note == " [converted to Display P3, the source's profile can't be read: taken as sRGB]");
  }
  {
    // Keep source converts nothing, so there is nothing to guess: the profile travels as it always did.
    std::set<std::string> used;
    const ExportOutcome o = exportPicture(src, settingsFor(out, false, false, color::ExportSpace::KeepSource), used);
    REQUIRE(o.ok);
    const auto back = readBack(o.outFile);
    REQUIRE(back.has_value());
    CHECK((back->pixels == original.pixels));
    CHECK(profileOf(o.outFile).icc == lut);
  }
}

// ------------------------------------------------------------------------------------------- the worker

TEST_CASE("export_color: workerBatchConverts", "[export_color][threaded]")
{
  TempDir in, out;
  const std::vector<std::string> paths = {taggedPng(in, "a.png", 16, 16, Known::AdobeRgb),
                                          taggedPng(in, "b.png", 16, 16, Known::DisplayP3),
                                          taggedPng(in, "c.png", 16, 16, Known::Other)};
  ExportWorker w;
  REQUIRE(w.start(paths, settingsFor(out, false, false, color::ExportSpace::DisplayP3)));
  const auto t0 = std::chrono::steady_clock::now();
  while (w.busy())
  {
    REQUIRE(std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  const std::vector<ExportOutcome> results = w.collect();
  REQUIRE(results.size() == paths.size());
  for (const ExportOutcome &o : results)
  {
    REQUIRE(o.ok);
    CHECK(profileOf(o.outFile).known == Known::DisplayP3); // every picture says what it is now
  }
}
} // namespace export_color_cases
