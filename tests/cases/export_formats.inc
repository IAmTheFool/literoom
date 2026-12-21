// cases/export_formats.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace export_formats_cases.
//
// engine/workers/export_worker.hpp: the TIFF (8 / 16-bit) and WebP (lossless / lossy) branches of
// exportPicture, by the real function and the real decoders: pixels exact (or close, for lossy), the file
// name and extension, the color profile carried or written, the status note, and the refusal of a picture
// WebP can't hold. The color rules are the ones export_color.inc pins for PNG and JPEG.

#include "engine/workers/export_worker.hpp"

#include "encode_helpers.hpp"
#include "fixture_master.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#ifndef LITEROOM_FIXTURES_DIR
#error "CMake defines LITEROOM_FIXTURES_DIR for literoom_test (tests/fixtures/generated)"
#endif

namespace export_formats_cases
{
using color::Known;

struct TempDir
{
  std::filesystem::path dir;
  TempDir()
  {
    static int n = 0;
    dir = std::filesystem::temp_directory_path() /
          ("literoom_export_formats_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" + std::to_string(n++));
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

// Smooth in every channel: what a lossy codec can be held to.
static CanvasImage smooth(int w, int h)
{
  CanvasImage im(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &im.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / (w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / (h - 1));
      p[2] = static_cast<uint8_t>((x + y) * 255 / (w + h - 2));
      p[3] = 255;
    }
  return im;
}

static CanvasImage gradient(int w, int h)
{
  CanvasImage im(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &im.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / std::max(1, w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / std::max(1, h - 1));
      p[2] = static_cast<uint8_t>((x * 11 + y * 5) & 255);
      p[3] = 255;
    }
  return im;
}

// A PNG source, optionally tagged as a known color space.
static std::string sourcePng(const TempDir &in, const char *name, int w, int h, Known tag = Known::Other,
                             bool smoothPicture = false)
{
  const std::string path = in.path(name);
  std::string err;
  REQUIRE(encode_helpers::writePng8(path, smoothPicture ? smooth(w, h) : gradient(w, h), &err));
  if (tag != Known::Other)
    REQUIRE(color_tag::insertColorIntoFile(path, color_tag::pngColorOfKnown(tag)));
  return path;
}

static ExportSettings settings(const TempDir &out, ExportFormat f, color::ExportSpace space = color::ExportSpace::KeepSource)
{
  ExportSettings s;
  s.format = f;
  s.space = space;
  s.folder = out.root();
  return s;
}

[[maybe_unused]] static bool endsWith(const std::string &s, const std::string &tail)
{
  return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

TEST_CASE("export_formats: tiffEightBitIsExactAndNamedTif", "[export_formats]")
{
  TempDir in, out;
  const std::string src = sourcePng(in, "photo.png", 24, 16);
  std::set<std::string> used;
  const ExportOutcome o = exportPicture(src, settings(out, ExportFormat::Tiff8), used);
  REQUIRE(o.ok);
  CHECK(endsWith(o.outFile, "photo-edit.tif"));
  const auto d = tiff_codec::decode(o.outFile);
  REQUIRE((d && d->narrow));
  CHECK(d->narrow->pixels == gradient(24, 16).pixels);
  CHECK_FALSE(tiff_codec::probe(o.outFile)->hasAlpha);
  CHECK(tiff_codec::iccProfileOf(o.outFile).empty()); // an untagged source stays untagged
  CHECK(o.note.empty());
  // the same name again: "-2", like every other format
  const ExportOutcome o2 = exportPicture(src, settings(out, ExportFormat::Tiff8), used);
  REQUIRE(o2.ok);
  CHECK(endsWith(o2.outFile, "photo-edit-2.tif"));
}

TEST_CASE("export_formats: tiffSixteenBitKeepsSixteenBits", "[export_formats]")
{
  TempDir out;
  std::set<std::string> used;
  // A 16-bit TIFF in, a 16-bit TIFF out: with no edits every sample comes back as it was.
  const std::string src = std::string(LITEROOM_FIXTURES_DIR) + "/tiff_rgb16_none.tif";
  const ExportOutcome o = exportPicture(src, settings(out, ExportFormat::Tiff16), used);
  REQUIRE(o.ok);
  const auto d = tiff_codec::decode(o.outFile);
  REQUIRE((d && d->wide));
  CHECK(d->wide->pixels == fixture_master::make().rgba16Opaque());
  // and an 8-bit source can be written at 16 bits (the float render keeps its precision)
  TempDir in;
  const ExportOutcome o8 = exportPicture(sourcePng(in, "e.png", 24, 16), settings(out, ExportFormat::Tiff16), used);
  REQUIRE(o8.ok);
  const auto d8 = tiff_codec::decode(o8.outFile);
  REQUIRE((d8 && d8->wide));
  const CanvasImage src8 = gradient(24, 16);
  size_t off = 0;
  for (size_t i = 0; i < src8.pixels.size(); ++i)
    off += std::abs(static_cast<int>(d8->wide->pixels[i]) - static_cast<int>(widen8(src8.pixels[i]))) > 1;
  CHECK(off == 0);
}

TEST_CASE("export_formats: tiffCarriesTheSourcesProfileOrTheChosenOne", "[export_formats]")
{
  TempDir in, out;
  const std::string src = sourcePng(in, "p3.png", 24, 16, Known::DisplayP3);
  std::set<std::string> used;
  {
    const ExportOutcome o = exportPicture(src, settings(out, ExportFormat::Tiff8), used);
    REQUIRE(o.ok);
    CHECK(tiff_codec::iccProfileOf(o.outFile) == icc_write::synthesize(Known::DisplayP3)); // byte for byte
    CHECK(o.note.find("kept") != std::string::npos);
    CHECK(tiff_codec::decode(o.outFile)->narrow->pixels == gradient(24, 16).pixels); // nothing converted
  }
  {
    const ExportOutcome o = exportPicture(src, settings(out, ExportFormat::Tiff16, color::ExportSpace::Srgb), used);
    REQUIRE(o.ok);
    CHECK(tiff_codec::iccProfileOf(o.outFile) == icc_write::synthesize(Known::Srgb));
    CHECK(o.note.find("converted to sRGB") != std::string::npos);
    color::ColorProfile p;
    REQUIRE(color_tag::profileOfFile(o.outFile, &p));
    CHECK(p.known == Known::Srgb);
    // the colors moved: Display P3 -> sRGB changes saturated pixels
    CHECK(tiff_codec::decode(o.outFile)->wide->pixels != widenImage(gradient(24, 16)).pixels);
  }
}

TEST_CASE("export_formats: aTiffSourceKeepsItsProfileIntoAJpegAndATiff", "[export_formats]")
{
  // Round trip through the container reader the Info pane uses: TIFF (with a profile) -> TIFF and -> WebP/JPEG.
  TempDir out;
  const std::vector<uint8_t> icc = icc_write::synthesize(Known::AdobeRgb);
  const std::string src = out.path("adobe.tif");
  REQUIRE(tiff_codec::encode(src, gradient(16, 16), icc));
  std::set<std::string> used;
  const ExportOutcome o = exportPicture(src, settings(out, ExportFormat::Tiff8), used);
  REQUIRE(o.ok);
  CHECK(tiff_codec::iccProfileOf(o.outFile) == icc);
  const ExportOutcome oj = exportPicture(src, settings(out, ExportFormat::Jpeg), used);
  REQUIRE(oj.ok);
  color::ColorProfile p;
  REQUIRE(color_tag::profileOfFile(oj.outFile, &p));
  CHECK(p.known == Known::AdobeRgb);
}

TEST_CASE("export_formats: webpLosslessIsExactAndLossyIsClose", "[export_formats]")
{
  TempDir in, out;
  const std::string src = sourcePng(in, "photo.png", 40, 30, Known::Other, /*smoothPicture=*/true);
  std::set<std::string> used;
  ExportSettings s = settings(out, ExportFormat::WebP);
  s.webpLossless = true;
  const ExportOutcome ol = exportPicture(src, s, used);
  REQUIRE(ol.ok);
  CHECK(endsWith(ol.outFile, "photo-edit.webp"));
  CHECK(webp_codec::decode(ol.outFile)->image.pixels == smooth(40, 30).pixels);

  s.webpLossless = false;
  s.quality = 90;
  const ExportOutcome oy = exportPicture(src, s, used);
  REQUIRE(oy.ok);
  const auto d = webp_codec::decode(oy.outFile);
  REQUIRE(d.has_value());
  const CanvasImage want = smooth(40, 30);
  double se = 0;
  for (size_t i = 0; i < want.pixels.size(); ++i)
    se += (want.pixels[i] - d->image.pixels[i]) * (want.pixels[i] - d->image.pixels[i]) * (i % 4 != 3);
  CHECK(10.0 * std::log10(255.0 * 255.0 / (se / (want.pixels.size() * 0.75))) > 30.0);
}

TEST_CASE("export_formats: webpCarriesTheProfile", "[export_formats]")
{
  TempDir in, out;
  const std::string src = sourcePng(in, "p3.png", 24, 16, Known::DisplayP3);
  std::set<std::string> used;
  ExportSettings s = settings(out, ExportFormat::WebP);
  s.webpLossless = true;
  const ExportOutcome o = exportPicture(src, s, used);
  REQUIRE(o.ok);
  CHECK(webp_riff::iccProfileOf(o.outFile) == icc_write::synthesize(Known::DisplayP3));
  CHECK(o.note.find("kept") != std::string::npos);
  s.space = color::ExportSpace::AdobeRgb;
  const ExportOutcome oc = exportPicture(src, s, used);
  REQUIRE(oc.ok);
  CHECK(webp_riff::iccProfileOf(oc.outFile) == icc_write::synthesize(Known::AdobeRgb));
  CHECK(oc.note.find("converted to Adobe RGB") != std::string::npos);
}

TEST_CASE("export_formats: aPictureWebpCantHoldIsRefusedInWords", "[export_formats]")
{
  TempDir in, out;
  const std::string src = sourcePng(in, "wide.png", 16384, 2);
  std::set<std::string> used;
  ExportSettings s = settings(out, ExportFormat::WebP);
  ExportOutcome o = exportPicture(src, s, used);
  CHECK_FALSE(o.ok);
  CHECK(o.error.find("too large for WebP") != std::string::npos);
  CHECK(std::filesystem::is_empty(out.dir));
  s.resize = true; // "turn on Resize" is the advice, and it works
  s.longEdge = 4000;
  o = exportPicture(src, s, used);
  CHECK(o.ok);
}
} // namespace export_formats_cases
