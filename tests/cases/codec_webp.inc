// cases/codec_webp.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace codec_webp_cases.
//
// engine/io/codec_webp.hpp (libwebp) and engine/io/webp_riff.hpp (the container, no library). The RIFF reader
// is tested on files built here byte by byte and always runs. The codec is checked against the generated
// fixtures: lossless files must come out as the master exactly, lossy ones by PSNR outside the noise block,
// and the alpha of a lossy file exactly (tests/fixtures/README.md).

#include "engine/io/codec_webp.hpp"
#include "engine/io/color_tag.hpp"
#include "engine/io/icc_write.hpp"
#include "engine/io/image_meta.hpp"
#include "engine/io/webp_riff.hpp"
#include "fixture_master.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifndef LITEROOM_FIXTURES_DIR
#error "CMake defines LITEROOM_FIXTURES_DIR for literoom_test (tests/fixtures/generated)"
#endif
#include <webp/mux.h>

namespace codec_webp_cases
{
namespace fs = std::filesystem;
using Bytes = std::vector<uint8_t>;

static std::string fx(const char *name) { return std::string(LITEROOM_FIXTURES_DIR) + "/" + name; }
static std::string tmpPath(const char *name)
{
  return (fs::temp_directory_path() / (std::string("literoom_codec_webp_") + name)).string();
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
static void writeBytes(const std::string &path, const Bytes &b)
{
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(b.data()), static_cast<std::streamsize>(b.size()));
}
[[maybe_unused]] static Bytes readBytes(const std::string &path)
{
  std::ifstream in(path, std::ios::binary);
  return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// ------------------------------------------------------------------ a RIFF container built by hand
static void put32(Bytes &b, uint32_t v)
{
  for (int i = 0; i < 4; ++i)
    b.push_back(static_cast<uint8_t>(v >> (8 * i)));
}
static void chunk(Bytes &b, const char *fourcc, const Bytes &payload)
{
  b.insert(b.end(), fourcc, fourcc + 4);
  put32(b, static_cast<uint32_t>(payload.size()));
  b.insert(b.end(), payload.begin(), payload.end());
  if (payload.size() & 1)
    b.push_back(0); // padded to an even size
}
static Bytes riff(const std::vector<std::pair<const char *, Bytes>> &chunks)
{
  Bytes body = {'W', 'E', 'B', 'P'};
  for (const auto &c : chunks)
    chunk(body, c.first, c.second);
  Bytes out = {'R', 'I', 'F', 'F'};
  put32(out, static_cast<uint32_t>(body.size()));
  out.insert(out.end(), body.begin(), body.end());
  return out;
}
// A TIFF block with one IFD0 entry: Orientation = `o`.
static Bytes exifWithOrientation(int o, bool bigEndian)
{
  if (!bigEndian)
    return {'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 0x01, 3, 0, 1, 0, 0, 0, static_cast<uint8_t>(o), 0, 0, 0, 0, 0, 0, 0};
  return {'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1, 0x01, 0x12, 0, 3, 0, 0, 0, 1, 0, static_cast<uint8_t>(o), 0, 0, 0, 0, 0, 0};
}

TEST_CASE("webp_riff: iccAndOrientationAreReadFromTheContainer", "[webp_riff]")
{
  TempFile f("riff.webp");
  const Bytes icc = {1, 2, 3, 4, 5, 6, 7}; // odd length: the pad byte must not confuse the walk
  Bytes vp8x(10, 0);
  writeBytes(f.path, riff({{"VP8X", vp8x}, {"ICCP", icc}, {"VP8 ", Bytes(33, 9)}, {"EXIF", exifWithOrientation(6, false)}}));
  CHECK(webp_riff::iccProfileOf(f.path) == icc);
  CHECK(webp_riff::orientationOf(f.path) == 6);

  writeBytes(f.path, riff({{"VP8L", Bytes(11, 1)}, {"EXIF", exifWithOrientation(8, true)}})); // big endian block
  CHECK(webp_riff::orientationOf(f.path) == 8);
  CHECK(webp_riff::iccProfileOf(f.path).empty());

  // Some writers put the JPEG-style "Exif\0\0" in front of the TIFF block.
  Bytes prefixed = {'E', 'x', 'i', 'f', 0, 0};
  const Bytes block = exifWithOrientation(3, false);
  prefixed.insert(prefixed.end(), block.begin(), block.end());
  writeBytes(f.path, riff({{"VP8L", Bytes(4, 1)}, {"EXIF", prefixed}}));
  CHECK(webp_riff::orientationOf(f.path) == 3);
}

TEST_CASE("webp_riff: damagedContainersGiveNothingAndNeverReadOutOfRange", "[webp_riff]")
{
  TempFile f("bad.webp");
  // a chunk that claims more bytes than the file has
  Bytes b = riff({{"VP8X", Bytes(10, 0)}});
  chunk(b, "ICCP", Bytes(8, 5));
  b.resize(b.size() - 5); // cut inside the ICCP payload
  writeBytes(f.path, b);
  CHECK(webp_riff::iccProfileOf(f.path).empty());
  // an orientation outside 1..8, and a block that is not TIFF at all
  writeBytes(f.path, riff({{"EXIF", exifWithOrientation(9, false)}}));
  CHECK(webp_riff::orientationOf(f.path) == 1);
  writeBytes(f.path, riff({{"EXIF", Bytes(20, 0x55)}}));
  CHECK(webp_riff::orientationOf(f.path) == 1);
  // not RIFF; empty; missing
  writeBytes(f.path, Bytes(64, 0x41));
  CHECK(webp_riff::iccProfileOf(f.path).empty());
  writeBytes(f.path, Bytes());
  CHECK(webp_riff::orientationOf(f.path) == 1);
  CHECK(webp_riff::orientationOf(tmpPath("missing.webp")) == 1);
  CHECK_FALSE(webp_riff::chunks(tmpPath("missing.webp"), [](const webp_riff::Chunk &) { return true; }));
}


static fixture_master::Master &master()
{
  static fixture_master::Master m = fixture_master::make();
  return m;
}
static bool outsideNoise(int x, int y, uint8_t) { return !fixture_master::Master::inNoise(x, y); }
static bool outsideNoiseAndSolid(int x, int y, uint8_t a) { return !fixture_master::Master::inNoise(x, y) && a >= 200; }

TEST_CASE("codec_webp: losslessFilesAreExact", "[codec_webp]")
{
  std::string err;
  auto d = webp_codec::decode(fx("webp_lossless.webp"), &err);
  REQUIRE(d.has_value());
  CHECK((d->image.width == fixture_master::W && d->image.height == fixture_master::H));
  CHECK(d->image.pixels == master().rgba8Opaque());
  // with alpha: the transparent pixels keep their colors, straight (not premultiplied)
  d = webp_codec::decode(fx("webp_lossless_alpha.webp"), &err);
  REQUIRE(d.has_value());
  CHECK(d->image.pixels == master().rgba8());
}

TEST_CASE("codec_webp: lossyFilesAreCloseAndTheirAlphaIsExact", "[codec_webp]")
{
  // A correct decode of the q85 fixture scores about 30.6 dB; a swapped red and blue scores 8.6.
  auto d = webp_codec::decode(fx("webp_lossy_q85.webp"));
  REQUIRE(d.has_value());
  CHECK(fixture_master::psnr(master().rgba8Opaque(), d->image.pixels, outsideNoise) >= 28.0);
  d = webp_codec::decode(fx("webp_lossy_alpha_q85.webp"));
  REQUIRE(d.has_value());
  const auto want = master().rgba8();
  size_t alphaOff = 0;
  for (size_t i = 3; i < want.size(); i += 4)
    alphaOff += want[i] != d->image.pixels[i];
  CHECK(alphaOff == 0);
  CHECK(fixture_master::psnr(want, d->image.pixels, outsideNoiseAndSolid) >= 28.0);
}

TEST_CASE("codec_webp: probeReadsTheHeader", "[codec_webp]")
{
  auto p = webp_codec::probe(fx("webp_lossy_q85.webp"));
  REQUIRE(p.has_value());
  CHECK((p->width == 256 && p->height == 192 && !p->hasAlpha));
  p = webp_codec::probe(fx("webp_lossless_alpha.webp"));
  REQUIRE(p.has_value());
  CHECK(p->hasAlpha);
}

TEST_CASE("codec_webp: aCutOffFileIsRefused", "[codec_webp]")
{
  TempFile f("cut.webp");
  const Bytes whole = readBytes(fx("webp_lossless.webp"));
  writeBytes(f.path, Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(whole.size() / 2)));
  std::string err;
  CHECK_FALSE(webp_codec::decode(f.path, &err).has_value());
  CHECK_FALSE(err.empty());
  err.clear();
  writeBytes(f.path, Bytes(100, 0x20));
  CHECK_FALSE(webp_codec::decode(f.path, &err).has_value());
  CHECK_FALSE(err.empty());
  CHECK_FALSE(webp_codec::decode(tmpPath("missing.webp"), &err).has_value());
}

TEST_CASE("codec_webp: animatedFilesAreRefusedWithAReason", "[codec_webp]")
{
  TempFile f("anim.webp");
  Bytes vp8x(10, 0);
  vp8x[0] = 0x02; // the animation flag; canvas 1 x 1
  writeBytes(f.path, riff({{"VP8X", vp8x}, {"ANIM", Bytes(6, 0)}}));
  std::string err;
  CHECK_FALSE(webp_codec::decode(f.path, &err).has_value());
  CHECK(err.find("animated") != std::string::npos);
}

static CanvasImage picture(int w, int h, bool withAlpha)
{
  CanvasImage im(w, h);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &im.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / std::max(1, w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / std::max(1, h - 1));
      p[2] = static_cast<uint8_t>((x * 7 + y * 13) & 255);
      p[3] = withAlpha ? static_cast<uint8_t>((x * 5 + y) % 256) : 255;
    }
  return im;
}

// Smooth in every channel (a lossy codec's home ground; the sawtooth of picture() is not).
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

TEST_CASE("codec_webp: losslessRoundTripIsExactEvenUnderTransparentPixels", "[codec_webp]")
{
  TempFile f("rt.webp");
  CanvasImage in = picture(53, 31, true);
  for (size_t i = 0; i < 40; ++i)
    in.pixels[i * 4 + 3] = 0; // fully transparent pixels whose colors must survive
  std::string err;
  REQUIRE(webp_codec::encode(f.path, in, {true, 60}, {}, &err));
  const auto d = webp_codec::decode(f.path, &err);
  REQUIRE(d.has_value());
  CHECK(d->image.pixels == in.pixels);
}

TEST_CASE("codec_webp: anOpaquePictureHasNoAlphaPlane", "[codec_webp]")
{
  TempFile f("opaque.webp");
  std::string err;
  const CanvasImage in = picture(40, 40, false);
  REQUIRE(webp_codec::encode(f.path, in, {true, 60}, {}, &err));
  CHECK_FALSE(webp_codec::probe(f.path)->hasAlpha);
  CHECK(webp_codec::decode(f.path)->image.pixels == in.pixels);
  REQUIRE(webp_codec::encode(f.path, picture(40, 40, true), {true, 60}, {}, &err));
  CHECK(webp_codec::probe(f.path)->hasAlpha);
}

TEST_CASE("codec_webp: lossyQualityMovesTheFileSizeAndKeepsThePicture", "[codec_webp]")
{
  const CanvasImage in = smooth(128, 96);
  Bytes low, high;
  std::string err;
  REQUIRE(webp_codec::encodeToMemory(&low, in, {false, 20}, {}, &err));
  REQUIRE(webp_codec::encodeToMemory(&high, in, {false, 95}, {}, &err));
  CHECK(low.size() < high.size());
  TempFile f("lossy.webp");
  writeBytes(f.path, high);
  const auto d = webp_codec::decode(f.path);
  REQUIRE(d.has_value());
  std::vector<uint8_t> a = in.pixels, b = d->image.pixels;
  double se = 0;
  for (size_t i = 0; i < a.size(); ++i)
    se += (a[i] - b[i]) * (a[i] - b[i]) * (i % 4 != 3);
  CHECK(10.0 * std::log10(255.0 * 255.0 / (se / (a.size() * 0.75))) > 33.0);
}

TEST_CASE("codec_webp: theIccProfileIsWrittenInTheContainer", "[codec_webp]")
{
  TempFile f("icc.webp");
  const Bytes icc = icc_write::synthesize(color::Known::AdobeRgb);
  REQUIRE_FALSE(icc.empty());
  std::string err;
  for (const bool lossless : {true, false})
    for (const bool alpha : {false, true})
    {
      REQUIRE(webp_codec::encode(f.path, picture(32, 32, alpha), {lossless, 70}, icc, &err));
      CHECK(webp_riff::iccProfileOf(f.path) == icc);
      const auto d = webp_codec::decode(f.path);
      REQUIRE(d.has_value());
      CHECK(d->icc == icc);
      color::ColorProfile p;
      REQUIRE(color_tag::profileOfFile(f.path, &p));
      CHECK(p.known == color::Known::AdobeRgb);
    }
  REQUIRE(webp_codec::encode(f.path, picture(32, 32, false), {true, 70}, {}, &err));
  CHECK(webp_riff::iccProfileOf(f.path).empty());
}

TEST_CASE("codec_webp: orientationComesFromTheExifChunk", "[codec_webp]")
{
  // Add an EXIF chunk to a real file with the mux, then read it back through the editor's entry point.
  TempFile f("exif.webp");
  std::string err;
  Bytes plain;
  REQUIRE(webp_codec::encodeToMemory(&plain, picture(16, 8, false), {true, 50}, {}, &err));
  WebPData image{plain.data(), plain.size()};
  WebPMux *mux = WebPMuxCreate(&image, 1);
  REQUIRE(mux != nullptr);
  const Bytes exif = exifWithOrientation(6, false);
  WebPData ex{exif.data(), exif.size()};
  REQUIRE(WebPMuxSetChunk(mux, "EXIF", &ex, 1) == WEBP_MUX_OK);
  WebPData out{nullptr, 0};
  REQUIRE(WebPMuxAssemble(mux, &out) == WEBP_MUX_OK);
  WebPMuxDelete(mux);
  writeBytes(f.path, Bytes(out.bytes, out.bytes + out.size));
  WebPDataClear(&out);

  CHECK(webp_codec::orientationOf(f.path) == 6);
  const Orient o = exifOrientationOf(f.path);
  const exif::Transform t = exif::orientationToTransform(6);
  CHECK((o.rot == t.rot && o.flip == t.flip));
  CHECK(webp_codec::decode(f.path).has_value()); // the extra chunk does not upset the decoder
}

TEST_CASE("codec_webp: tooLargeAPictureIsSaidInWords", "[codec_webp]")
{
  CHECK(webp_codec::sizeOk(16383, 16383));
  CHECK_FALSE(webp_codec::sizeOk(16384, 10));
  CHECK_FALSE(webp_codec::sizeOk(10, 0));
  std::string err;
  Bytes out;
  CHECK_FALSE(webp_codec::encodeToMemory(&out, picture(16384, 2, false), {true, 10}, {}, &err));
  CHECK(err.find("16383") != std::string::npos);
  CHECK_FALSE(webp_codec::encodeToMemory(&out, CanvasImage(), {true, 10}, {}, &err));
}

} // namespace codec_webp_cases
