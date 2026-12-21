// cases/codec_tiff.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace codec_tiff_cases.
//
// engine/io/codec_tiff.hpp: reading and writing TIFF on libtiff. The decoder is checked against the
// generated fixtures of (tests/fixtures/README.md): every variant a decoder trips over
// (strips, tiles, planar, LZW / Deflate with predictor, big endian, premultiplied alpha, gray, multi-page)
// must come out as the MASTER picture (tests/fixture_master.hpp), exactly. The encoder is checked by reading
// its files back, and the odd cases (orientation, palette, floating point, cut-off files) by files written
// here with libtiff itself.

#include "engine/io/codec_tiff.hpp"
#include "engine/io/color_tag.hpp"
#include "engine/io/icc_write.hpp"
#include "engine/io/image_meta.hpp"
#include "fixture_master.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <iterator>
#include <utility>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef LITEROOM_FIXTURES_DIR
#error "CMake defines LITEROOM_FIXTURES_DIR for literoom_test (tests/fixtures/generated)"
#endif
#include <tiffio.h>

namespace codec_tiff_cases
{
namespace fs = std::filesystem;

static std::string fx(const char *name) { return std::string(LITEROOM_FIXTURES_DIR) + "/" + name; }
static std::string tmpPath(const char *name)
{
  return (fs::temp_directory_path() / (std::string("literoom_codec_tiff_") + name)).string();
}
struct TempFile
{
  std::string path;
  explicit TempFile(const char *name) : path(tmpPath(name)) {}
  ~TempFile()
  {
    std::error_code ec;
    fs::remove(fs::path(path), ec);
  }
};


static fixture_master::Master &master()
{
  static fixture_master::Master m = fixture_master::make();
  return m;
}

// Number of samples that differ by more than `tol`.
template <class T>
static size_t mismatches(const std::vector<T> &a, const std::vector<T> &b, int tol = 0)
{
  if (a.size() != b.size())
    return a.size() + b.size();
  size_t n = 0;
  for (size_t i = 0; i < a.size(); ++i)
    n += std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])) > tol;
  return n;
}

// ------------------------------------------------------------------------------ the fixtures

TEST_CASE("codec_tiff: every 8-bit RGB variant decodes to the master", "[codec_tiff]")
{
  const auto want = master().rgba8Opaque();
  for (const char *name : {"tiff_rgb8_none.tif", "tiff_rgb8_strips_lzw.tif", "tiff_rgb8_tiled_deflate.tif",
                           "tiff_rgb8_planar.tif", "tiff_rgb8_multipage.tif"})
  {
    INFO(name);
    std::string err;
    const auto d = tiff_codec::decode(fx(name), &err);
    REQUIRE(d.has_value());
    REQUIRE(d->narrow.has_value());
    CHECK_FALSE(d->wide.has_value());
    CHECK(d->narrow->width == fixture_master::W);
    CHECK(d->narrow->height == fixture_master::H);
    CHECK(mismatches(d->narrow->pixels, want) == 0);
    CHECK(d->orientation == 1);
    CHECK(d->icc.empty());
  }
}

TEST_CASE("codec_tiff: every 16-bit RGB variant keeps all sixteen bits", "[codec_tiff]")
{
  // The low byte of the master differs from its high byte, so truncation to 8 bits or a byte swap shows.
  const auto want = master().rgba16Opaque();
  for (const char *name : {"tiff_rgb16_none.tif", "tiff_rgb16_deflate_predictor.tif", "tiff_rgb16_bigendian.tif"})
  {
    INFO(name);
    std::string err;
    const auto d = tiff_codec::decode(fx(name), &err);
    REQUIRE(d.has_value());
    REQUIRE(d->wide.has_value());
    CHECK_FALSE(d->narrow.has_value());
    CHECK(mismatches(d->wide->pixels, want) == 0);
  }
}

TEST_CASE("codec_tiff: straightAlphaIsKept", "[codec_tiff]")
{
  const auto d = tiff_codec::decode(fx("tiff_rgba8_straight_deflate.tif"));
  REQUIRE((d && d->narrow));
  CHECK(mismatches(d->narrow->pixels, master().rgba8()) == 0);
}

TEST_CASE("codec_tiff: premultipliedAlphaBecomesStraight", "[codec_tiff]")
{
  // The file holds colors * alpha. Un-premultiplying cannot bring back what rounding lost: a pixel at alpha a
  // is within 255 / (2a) + 1 of the original, and a fully transparent pixel has no color left at all.
  const auto d = tiff_codec::decode(fx("tiff_rgba8_premult_none.tif"));
  REQUIRE((d && d->narrow));
  const auto straight = master().rgba8();
  const auto &px = d->narrow->pixels;
  REQUIRE(px.size() == straight.size());
  size_t bad = 0;
  for (size_t i = 0; i < px.size(); i += 4)
  {
    const int a = straight[i + 3];
    if (px[i + 3] != a)
      ++bad; // the alpha itself is exact
    if (a == 0)
      continue;
    const int tol = 255 / (2 * a) + 1;
    for (int c = 0; c < 3; ++c)
      if (std::abs(static_cast<int>(px[i + c]) - straight[i + c]) > tol)
        ++bad;
  }
  CHECK(bad == 0);
}

TEST_CASE("codec_tiff: grayIsReplicatedIntoRgb", "[codec_tiff]")
{
  const auto g8 = tiff_codec::decode(fx("tiff_gray8_none.tif"));
  REQUIRE((g8 && g8->narrow));
  CHECK(mismatches(g8->narrow->pixels, master().gray8Rgba()) == 0);
  const auto g16 = tiff_codec::decode(fx("tiff_gray16_none.tif"));
  REQUIRE((g16 && g16->wide));
  CHECK(mismatches(g16->wide->pixels, master().gray16Rgba()) == 0);
}

TEST_CASE("codec_tiff: probeReadsTheHeaderOnly", "[codec_tiff]")
{
  auto p = tiff_codec::probe(fx("tiff_rgb16_bigendian.tif"));
  REQUIRE(p.has_value());
  CHECK((p->width == 256 && p->height == 192 && p->bitDepth == 16 && !p->hasAlpha));
  p = tiff_codec::probe(fx("tiff_rgba8_premult_none.tif"));
  REQUIRE(p.has_value());
  CHECK((p->bitDepth == 8 && p->hasAlpha));
  p = tiff_codec::probe(fx("tiff_rgb8_multipage.tif")); // the first page, not the reduced copy
  REQUIRE(p.has_value());
  CHECK((p->width == 256 && p->height == 192));
}

// ------------------------------------------------------------------------------ files made here

// A small uncompressed TIFF written with libtiff directly: `data` is the raw interleaved samples.
static bool rawTiff(const std::string &path, uint32_t w, uint32_t h, uint16_t bps, uint16_t spp, uint16_t photo,
                    uint16_t orientation, uint16_t sampleFormat, const std::vector<uint8_t> &data)
{
  TIFF *t = TIFFOpen(path.c_str(), "w");
  if (!t)
    return false;
  TIFFSetField(t, TIFFTAG_IMAGEWIDTH, w);
  TIFFSetField(t, TIFFTAG_IMAGELENGTH, h);
  TIFFSetField(t, TIFFTAG_BITSPERSAMPLE, bps);
  TIFFSetField(t, TIFFTAG_SAMPLESPERPIXEL, spp);
  TIFFSetField(t, TIFFTAG_PHOTOMETRIC, photo);
  TIFFSetField(t, TIFFTAG_ORIENTATION, orientation);
  TIFFSetField(t, TIFFTAG_SAMPLEFORMAT, sampleFormat);
  TIFFSetField(t, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(t, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(t, TIFFTAG_ROWSPERSTRIP, h);
  if (photo == PHOTOMETRIC_PALETTE)
  {
    uint16_t r[256] = {}, g[256] = {}, b[256] = {};
    r[1] = 65535; // index 1: red
    g[2] = 65535; // index 2: green
    b[3] = 65535; // index 3: blue
    r[3] = g[3] = 0;
    TIFFSetField(t, TIFFTAG_COLORMAP, r, g, b);
  }
  std::vector<uint8_t> copy = data;
  const bool ok = TIFFWriteEncodedStrip(t, 0, copy.data(), static_cast<tmsize_t>(copy.size())) >= 0;
  TIFFClose(t);
  return ok;
}

TEST_CASE("codec_tiff: theOrientationTagIsRead", "[codec_tiff]")
{
  TempFile f("orient.tif");
  const std::vector<uint8_t> rgb(4 * 2 * 3, 90);
  for (const int o : {1, 3, 6, 8})
  {
    INFO(o);
    REQUIRE(rawTiff(f.path, 4, 2, 8, 3, PHOTOMETRIC_RGB, static_cast<uint16_t>(o), SAMPLEFORMAT_UINT, rgb));
    CHECK(tiff_codec::orientationOf(f.path) == o);
    const auto d = tiff_codec::decode(f.path);
    REQUIRE(d.has_value());
    CHECK(d->orientation == o);
    CHECK(d->narrow->width == 4); // the pixels are the STORED ones: turning is the caller's job
    // and the editor's own entry point turns by it
    const Orient turned = exifOrientationOf(f.path);
    const exif::Transform t = exif::orientationToTransform(o);
    CHECK((turned.rot == t.rot && turned.flip == t.flip));
  }
}

TEST_CASE("codec_tiff: paletteAndOtherOddFilesGoThroughLibtiffsRgbaReader", "[codec_tiff]")
{
  TempFile f("palette.tif");
  // 2 x 2, 8-bit palette: black, red / green, blue.
  REQUIRE(rawTiff(f.path, 2, 2, 8, 1, PHOTOMETRIC_PALETTE, ORIENTATION_TOPLEFT, SAMPLEFORMAT_UINT, {0, 1, 2, 3}));
  const auto d = tiff_codec::decode(f.path);
  REQUIRE((d && d->narrow));
  const std::vector<uint8_t> want = {0, 0, 0, 255, 255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255};
  CHECK(d->narrow->pixels == want);
}

TEST_CASE("codec_tiff: floatingPointIsRefusedWithAReason", "[codec_tiff]")
{
  TempFile f("float.tif");
  const std::vector<uint8_t> data(2 * 2 * 3 * 4, 0);
  REQUIRE(rawTiff(f.path, 2, 2, 32, 3, PHOTOMETRIC_RGB, ORIENTATION_TOPLEFT, SAMPLEFORMAT_IEEEFP, data));
  std::string err;
  CHECK_FALSE(tiff_codec::decode(f.path, &err).has_value());
  CHECK(err.find("floating-point") != std::string::npos);
}

TEST_CASE("codec_tiff: aFileThatIsCutOffIsRefusedNotShownBlank", "[codec_tiff]")
{
  // Like a truncated PNG: the missing strips must not come back as a picture with blank rows.
  for (const char *name : {"tiff_rgb8_none.tif", "tiff_rgb8_strips_lzw.tif", "tiff_rgb16_none.tif"})
  {
    INFO(name);
    TempFile f("cut.tif");
    std::ifstream in(fx(name), std::ios::binary);
    std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    REQUIRE(bytes.size() > 20000);
    // Keep the header and the first part of the data; the directory (at the end for some writers) may go too.
    std::ofstream(f.path, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size() / 3));
    std::string err;
    CHECK_FALSE(tiff_codec::decode(f.path, &err).has_value());
    CHECK_FALSE(err.empty());
  }
}

TEST_CASE("codec_tiff: notATiffAndMissingFilesGiveMessages", "[codec_tiff]")
{
  TempFile junk("junk.tif");
  std::ofstream(junk.path, std::ios::binary) << "this is not a picture at all";
  std::string err;
  CHECK_FALSE(tiff_codec::decode(junk.path, &err).has_value());
  CHECK_FALSE(err.empty());
  err.clear();
  CHECK_FALSE(tiff_codec::probe(tmpPath("does_not_exist.tif"), &err).has_value());
  CHECK_FALSE(err.empty());
  CHECK(tiff_codec::orientationOf(tmpPath("does_not_exist.tif")) == 1);
  CHECK(tiff_codec::iccProfileOf(tmpPath("does_not_exist.tif")).empty());
}

// ------------------------------------------------------------------------------ the encoder

static CanvasImage picture8(int w, int h, bool withAlpha)
{
  CanvasImage im(w, h);
  for (size_t i = 0; i < im.pixels.size(); ++i)
    im.pixels[i] = static_cast<uint8_t>(i * 37u + 11u);
  for (size_t i = 3; i < im.pixels.size(); i += 4)
    im.pixels[i] = withAlpha ? static_cast<uint8_t>(i % 251) : 255;
  return im;
}
static Image16 picture16(int w, int h, bool withAlpha)
{
  Image16 im(w, h);
  for (size_t i = 0; i < im.pixels.size(); ++i)
    im.pixels[i] = static_cast<uint16_t>((i * 2654435761u >> 7) & 0xFFFF); // NOT multiples of 257
  for (size_t i = 3; i < im.pixels.size(); i += 4)
    im.pixels[i] = withAlpha ? static_cast<uint16_t>(i * 7 % 65521) : 65535;
  return im;
}

TEST_CASE("codec_tiff: eightBitRoundTripIsExact", "[codec_tiff]")
{
  TempFile f("rt8.tif");
  for (const auto &dims : {std::pair{37, 29}, std::pair{1, 1}, std::pair{300, 2}}) // odd sizes, one-row strips
  {
    const CanvasImage in = picture8(dims.first, dims.second, false);
    std::string err;
    REQUIRE(tiff_codec::encode(f.path, in, {}, &err));
    const auto d = tiff_codec::decode(f.path, &err);
    REQUIRE((d && d->narrow));
    CHECK(d->narrow->pixels == in.pixels);
    CHECK(d->orientation == 1); // written upright
  }
}

TEST_CASE("codec_tiff: sixteenBitRoundTripIsExact", "[codec_tiff]")
{
  TempFile f("rt16.tif");
  const Image16 in = picture16(61, 43, false);
  std::string err;
  REQUIRE(tiff_codec::encode(f.path, in, {}, &err));
  const auto d = tiff_codec::decode(f.path, &err);
  REQUIRE((d && d->wide));
  CHECK(d->wide->pixels == in.pixels);
}

TEST_CASE("codec_tiff: anOpaquePictureIsWrittenWithoutAlphaAndATranslucentOneWithStraightAlpha", "[codec_tiff]")
{
  TempFile f("alpha.tif");
  std::string err;
  const CanvasImage opaque = picture8(20, 10, false);
  REQUIRE(tiff_codec::encode(f.path, opaque, {}, &err));
  CHECK_FALSE(tiff_codec::probe(f.path)->hasAlpha); // a plain RGB TIFF, as photo programs expect

  const CanvasImage translucent = picture8(20, 10, true);
  REQUIRE(tiff_codec::encode(f.path, translucent, {}, &err));
  CHECK(tiff_codec::probe(f.path)->hasAlpha);
  auto d = tiff_codec::decode(f.path, &err);
  REQUIRE((d && d->narrow));
  CHECK(d->narrow->pixels == translucent.pixels); // straight alpha, every sample exact

  const Image16 t16 = picture16(20, 10, true);
  REQUIRE(tiff_codec::encode(f.path, t16, {}, &err));
  auto d16 = tiff_codec::decode(f.path, &err);
  REQUIRE((d16 && d16->wide));
  CHECK(d16->wide->pixels == t16.pixels);
}

TEST_CASE("codec_tiff: theIccProfileTravelsByteForByte", "[codec_tiff]")
{
  TempFile f("icc.tif");
  const std::vector<uint8_t> icc = icc_write::synthesize(color::Known::DisplayP3);
  REQUIRE_FALSE(icc.empty());
  std::string err;
  REQUIRE(tiff_codec::encode(f.path, picture8(8, 8, false), icc, &err));
  CHECK(tiff_codec::iccProfileOf(f.path) == icc);
  const auto d = tiff_codec::decode(f.path);
  REQUIRE(d.has_value());
  CHECK(d->icc == icc);
  // and the Info pane's reader sees it as the space it is
  color::ColorProfile p;
  REQUIRE(color_tag::profileOfFile(f.path, &p));
  CHECK(p.known == color::Known::DisplayP3);
  // no profile given: none written
  REQUIRE(tiff_codec::encode(f.path, picture8(8, 8, false), {}, &err));
  CHECK(tiff_codec::iccProfileOf(f.path).empty());
}

TEST_CASE("codec_tiff: encodeRefusesNothingToWrite", "[codec_tiff]")
{
  std::string err;
  std::vector<uint8_t> out;
  CHECK_FALSE(tiff_codec::encodeToMemory(&out, CanvasImage(), {}, &err));
  CHECK_FALSE(err.empty());
  CHECK_FALSE(tiff_codec::encode("/nonexistent_dir_literoom/x.tif", picture8(4, 4, false), {}, &err));
}

} // namespace codec_tiff_cases
