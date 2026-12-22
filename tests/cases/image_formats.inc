// cases/image_formats.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace image_formats_cases.
//
// engine/io/image_formats.hpp (which container a file is, which names the app takes, which export format a
// file name asks for) and TIFF / WebP inside image_source.hpp (depth, upright size, opening, thumbnails),
// the one place that decides how a picture is opened.

#include "engine/io/image_formats.hpp"
#include "engine/io/image_source.hpp"
#include "fixture_master.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef LITEROOM_FIXTURES_DIR
#error "CMake defines LITEROOM_FIXTURES_DIR for literoom_test (tests/fixtures/generated)"
#endif

namespace image_formats_cases
{
namespace fs = std::filesystem;
using image_formats::Container;

static std::string fx(const char *name) { return std::string(LITEROOM_FIXTURES_DIR) + "/" + name; }

TEST_CASE("image_formats: theContainerIsToldByTheFirstBytes", "[image_formats]")
{
  auto kind = [](std::vector<uint8_t> b) { return image_formats::sniffBytes(b.data(), b.size()); };
  CHECK(kind({0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}) == Container::Png);
  CHECK(kind({0xFF, 0xD8, 0xFF, 0xE0}) == Container::Jpeg);
  CHECK(kind({'I', 'I', 42, 0, 8, 0, 0, 0}) == Container::Tiff);
  CHECK(kind({'M', 'M', 0, 42, 0, 0, 0, 8}) == Container::Tiff);
  CHECK(kind({'I', 'I', 43, 0, 8, 0, 0, 0}) == Container::Tiff); // BigTIFF
  CHECK(kind({'M', 'M', 0, 43, 0, 8, 0, 0}) == Container::Tiff);
  CHECK(kind({'R', 'I', 'F', 'F', 1, 2, 3, 4, 'W', 'E', 'B', 'P'}) == Container::WebP);
  CHECK(kind({'R', 'I', 'F', 'F', 1, 2, 3, 4, 'W', 'A', 'V', 'E'}) == Container::Unknown); // a WAV
  CHECK(kind({'I', 'I', 0, 0}) == Container::Unknown);
  CHECK(kind({}) == Container::Unknown);
  CHECK(kind({0xFF}) == Container::Unknown);
  CHECK(image_formats::sniffBytes(nullptr, 0) == Container::Unknown);
  CHECK(image_formats::sniffFile((fs::temp_directory_path() / "literoom_no_such_file_xyz").string()) == Container::Unknown);
  // by content, not by name: the fixtures
  CHECK(image_formats::sniffFile(fx("tiff_rgb16_bigendian.tif")) == Container::Tiff);
  CHECK(image_formats::sniffFile(fx("webp_lossy_q85.webp")) == Container::WebP);
}

TEST_CASE("image_formats: whichNamesAreOffered", "[image_formats]")
{
  using image_formats::isReadableExt;
  for (const char *e : {"jpg", "jpeg", "png", "tif", "tiff", "webp"})
    CHECK(isReadableExt(e));
  for (const char *e : {"gif", "bmp", "txt", "", "JPG"}) // `ext` is already lower case
    CHECK_FALSE(isReadableExt(e));
  CHECK(image_formats::isReadablePath("C:\\a\\b.TIFF"));
  CHECK(image_formats::isReadablePath("x/y.JPEG"));

  const std::string pattern = image_formats::openDialogPattern();
#ifdef LITEROOM_RAW
  CHECK(pattern.starts_with("*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.webp;*.dng;"));
  CHECK(isReadableExt("cr3"));
  CHECK(image_formats::readableFormatsText() == "JPEG, PNG, TIFF, WebP or RAW");
#else
  CHECK(pattern == "*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.webp");
  CHECK_FALSE(isReadableExt("cr3"));
  CHECK(image_formats::readableFormatsText() == "JPEG, PNG, TIFF or WebP");
#endif
}

TEST_CASE("image_formats: aFileNameAsksForItsFormat", "[image_formats]")
{
  using image_formats::exportFormatForPath;
  bool known = false;
  CHECK(exportFormatForPath("a.JPG", ExportFormat::Png, &known) == ExportFormat::Jpeg);
  CHECK(known);
  CHECK(exportFormatForPath("a.jpeg", ExportFormat::Tiff16, &known) == ExportFormat::Jpeg);
  // inside a family the pane decides the bit depth
  CHECK(exportFormatForPath("a.png", ExportFormat::Png16, &known) == ExportFormat::Png16);
  CHECK(exportFormatForPath("a.png", ExportFormat::Tiff16, &known) == ExportFormat::Png);
  CHECK(exportFormatForPath("a.tif", ExportFormat::Tiff16, &known) == ExportFormat::Tiff16);
  CHECK(exportFormatForPath("a.TIFF", ExportFormat::Png16, &known) == ExportFormat::Tiff8);
  CHECK(exportFormatForPath("a.webp", ExportFormat::Jpeg, &known) == ExportFormat::WebP);
  CHECK(known);
  CHECK(exportFormatForPath("a.xyz", ExportFormat::Jpeg, &known) == ExportFormat::Jpeg); // the pane's choice
  CHECK_FALSE(known);
  CHECK(exportFormatForPath("noext", ExportFormat::WebP, &known) == ExportFormat::WebP);
  CHECK_FALSE(known);
}

TEST_CASE("image_formats: exportFormatFacts", "[image_formats]")
{
  using namespace image_formats;
  CHECK(std::string(exportExtension(ExportFormat::Png16)) == "png");
  CHECK(std::string(exportExtension(ExportFormat::Jpeg)) == "jpg");
  CHECK(std::string(exportExtension(ExportFormat::Tiff8)) == "tif");
  CHECK(std::string(exportExtension(ExportFormat::WebP)) == "webp");
  CHECK((exportIs16(ExportFormat::Png16) && exportIs16(ExportFormat::Tiff16)));
  CHECK_FALSE((exportIs16(ExportFormat::Png) || exportIs16(ExportFormat::Jpeg) || exportIs16(ExportFormat::WebP) ||
               exportIs16(ExportFormat::Tiff8)));
  CHECK((exportHasQuality(ExportFormat::Jpeg) && exportHasQuality(ExportFormat::WebP)));
  CHECK_FALSE(exportHasQuality(ExportFormat::Tiff16));
}

TEST_CASE("image_formats: theFolderScanListsEveryReadableFormat", "[image_formats]")
{
  const fs::path dir = fs::temp_directory_path() / "literoom_image_formats_scan";
  fs::remove_all(dir);
  fs::create_directories(dir);
  for (const char *n : {"a.jpg", "b.PNG", "c.tif", "d.TIFF", "e.webp", "f.gif", "g.txt"})
    std::ofstream(dir / n) << "x";
  const std::vector<std::string> names = listImageFiles(dir.string(), 100);
  fs::remove_all(dir);
  auto has = [&](const char *n) { return std::find(names.begin(), names.end(), n) != names.end(); };
  CHECK((has("a.jpg") && has("b.PNG")));
  CHECK((has("c.tif") && has("d.TIFF") && has("e.webp")));
  CHECK_FALSE((has("f.gif") || has("g.txt")));
}

// ------------------------------------------------------------------------ image_source

TEST_CASE("image_source: aTiffIsWideWhenItHoldsSixteenBits", "[image_source][image_formats]")
{
  CHECK(image_source::depthOf(fx("tiff_rgb16_none.tif")) == image_source::Depth::Wide);
  CHECK(image_source::depthOf(fx("tiff_gray16_none.tif")) == image_source::Depth::Wide);
  CHECK(image_source::depthOf(fx("tiff_rgb8_none.tif")) == image_source::Depth::Narrow);
  CHECK_FALSE(image_source::pngIsTruncated(fx("tiff_rgb8_none.tif")));
}

TEST_CASE("image_source: aTiffOpensUprightAtItsPrecision", "[image_source][image_formats]")
{
  const auto m = fixture_master::make();
  std::string err;
  // 16 bits: every sample as it is in the file
  auto o = image_source::openUpright(fx("tiff_rgb16_none.tif"), Orient{}, &err);
  REQUIRE(o.has_value());
  CHECK(o->image->pixels == m.rgba16Opaque());
  // 8 bits: widened exactly (v * 257), like a JPEG
  o = image_source::openUpright(fx("tiff_rgb8_tiled_deflate.tif"), Orient{}, &err);
  REQUIRE(o.has_value());
  const auto want8 = m.rgba8Opaque();
  bool exact = o->image->pixels.size() == want8.size();
  for (size_t i = 0; exact && i < want8.size(); ++i)
    exact = o->image->pixels[i] == widen8(want8[i]);
  CHECK(exact);
  // a quarter turn swaps the sides, here and in the header-only size
  Orient quarter;
  quarter.rot = 1;
  o = image_source::openUpright(fx("tiff_rgb8_none.tif"), quarter, &err);
  REQUIRE(o.has_value());
  CHECK((o->image->width == fixture_master::H && o->image->height == fixture_master::W));
  int w = 0, h = 0;
  REQUIRE(image_source::uprightSize(fx("tiff_rgb8_none.tif"), quarter, &w, &h, &err));
  CHECK((w == fixture_master::H && h == fixture_master::W));
  REQUIRE(image_source::uprightSize(fx("tiff_rgb16_none.tif"), Orient{}, &w, &h, &err));
  CHECK((w == fixture_master::W && h == fixture_master::H));
}

TEST_CASE("image_source: aTiffThumbnailSourceIsEightBit", "[image_source][image_formats]")
{
  std::string err;
  const auto t8 = image_source::decodeForThumb(fx("tiff_rgb8_none.tif"), &err);
  REQUIRE(t8.has_value());
  CHECK(t8->pixels == fixture_master::make().rgba8Opaque());
  const auto t16 = image_source::decodeForThumb(fx("tiff_rgb16_none.tif"), &err);
  REQUIRE(t16.has_value());
  // the nearest byte of every 16-bit sample, the same rule as a 16-bit PNG
  const auto wide = decodeImage16(fx("tiff_rgb16_none.tif"), &err);
  REQUIRE(wide.has_value());
  CHECK(t16->pixels == narrowImage(*wide).pixels);
}

TEST_CASE("image_source: aTiffWithAWrongExtensionIsStillATiff", "[image_source][image_formats]")
{
  const fs::path p = fs::temp_directory_path() / "literoom_misnamed_tiff.jpg";
  fs::copy_file(fx("tiff_rgb8_none.tif"), p, fs::copy_options::overwrite_existing);
  std::string err;
  const auto o = image_source::openUpright(p.string(), Orient{}, &err);
  fs::remove(p);
  REQUIRE(o.has_value());
  CHECK((o->image->width == fixture_master::W));
}

TEST_CASE("image_source: aWebpOpensUprightAsAnEightBitPicture", "[image_source][image_formats]")
{
  std::string err;
  CHECK(image_source::depthOf(fx("webp_lossless.webp")) == image_source::Depth::Narrow);
  const auto o = image_source::openUpright(fx("webp_lossless.webp"), Orient{}, &err);
  REQUIRE(o.has_value());
  const auto want8 = fixture_master::make().rgba8Opaque();
  bool exact = o->image->pixels.size() == want8.size();
  for (size_t i = 0; exact && i < want8.size(); ++i)
    exact = o->image->pixels[i] == widen8(want8[i]);
  CHECK(exact);
  int w = 0, h = 0;
  Orient quarter;
  quarter.rot = 3;
  REQUIRE(image_source::uprightSize(fx("webp_lossy_q85.webp"), quarter, &w, &h, &err));
  CHECK((w == fixture_master::H && h == fixture_master::W));
  const auto t = image_source::decodeForThumb(fx("webp_lossless_alpha.webp"), &err);
  REQUIRE(t.has_value());
  CHECK(t->pixels == fixture_master::make().rgba8());
}
} // namespace image_formats_cases
