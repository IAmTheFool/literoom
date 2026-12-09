// cases/color_invariants.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace color_invariants_cases
// so they cannot collide with other cases.

#include "engine/io/color_tag.hpp"
#include "engine/io/exif.hpp"
#include "engine/io/minijson.hpp"
#include "engine/io/sidecar.hpp"
#include "engine/render/render.hpp"
#include "engine/workers/decode_job.hpp"

#include "encode_helpers.hpp" // jpegBytes
#include "icc_fixture.hpp"
#include "image_fixture.hpp" // makePng, TempFile

#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace color_invariants_cases
{
using Bytes = std::vector<uint8_t>;

// ------------------------------------------------------------------ tags built by hand
static void put32(Bytes &b, uint32_t v)
{
  b.push_back(static_cast<uint8_t>(v >> 24));
  b.push_back(static_cast<uint8_t>(v >> 16));
  b.push_back(static_cast<uint8_t>(v >> 8));
  b.push_back(static_cast<uint8_t>(v));
}
static uint32_t fixed5(double v) { return static_cast<uint32_t>(std::lround(v * 100000.0)); }

static color_tag::PngColor iccpColor(const std::string &name, const Bytes &profile)
{
  color_tag::PngColor c;
  c.iccp.assign(name.begin(), name.end());
  c.iccp.push_back(0); // end of the name
  c.iccp.push_back(0); // compression method 0
  const Bytes z = color_tag::zlibStored(profile.data(), profile.size());
  c.iccp.insert(c.iccp.end(), z.begin(), z.end());
  return c;
}
static color_tag::PngColor srgbChunk()
{
  color_tag::PngColor c;
  c.srgb = {0}; // rendering intent: perceptual
  return c;
}
// gAMA = 1 / gamma, cHRM = white point then red, green, blue (each x, y), all * 100000.
static color_tag::PngColor gamaChrm(double gamma, const icc_fixture::Primaries &p)
{
  color_tag::PngColor c;
  put32(c.gama, fixed5(1.0 / gamma));
  for (const double v : {p.white.x, p.white.y, p.r.x, p.r.y, p.g.x, p.g.y, p.b.x, p.b.y})
    put32(c.chrm, fixed5(v));
  return c;
}

// ------------------------------------------------------------------ opening
struct Opened
{
  std::shared_ptr<Image16> image;
  color_tag::ColorTag tag;
};
// Opens `bytes` the way the editor does (the real decode job), and reads the file's tag the way the Info
// pane does.
static Opened open(const Bytes &bytes, const char *ext)
{
  fixture::TempFile f(bytes, ext);
  auto r = runDecodeJob(DecodeJob{f.str()}, WorkerCancel{});
  REQUIRE(r.has_value());
  REQUIRE(r->image != nullptr);
  Opened o;
  o.image = r->image;
  o.tag = color_tag::colorTagOf(f.str());
  return o;
}

TEST_CASE("color_invariants: openingNeverConvertsPixels (png)", "[color_invariants]")
{
  struct Variant
  {
    const char *label;
    color_tag::PngColor color;
    bool srgbExpected; // what colorTagOf must say, so the case is not vacuous (the file really is tagged)
  };
  const std::vector<Variant> variants = {
      {"iCCP Display P3", iccpColor("Display P3", icc_fixture::displayP3()), false},
      {"iCCP Adobe RGB", iccpColor("Adobe RGB (1998)", icc_fixture::adobeRgb()), false},
      {"iCCP ProPhoto", iccpColor("ProPhoto RGB", icc_fixture::proPhoto()), false},
      {"iCCP linear", iccpColor("Linear RGB", icc_fixture::linearSrgb()), false},
      {"gAMA 1.0 + cHRM P3", gamaChrm(1.0, icc_fixture::kDisplayP3), false},
      {"gAMA 1.8", gamaChrm(1.8, icc_fixture::kSrgb), false},
      {"sRGB chunk", srgbChunk(), true},
  };
  for (const int depth : {8, 16})
  {
    const Bytes plain = fixture::makePng(24, 16, depth);
    const Opened base = open(plain, ".png");
    CHECK(base.tag.text == "untagged (assumed sRGB)");
    for (const Variant &v : variants)
    {
      INFO(v.label);
      INFO(depth);
      Bytes tagged = plain;
      REQUIRE(color_tag::insertColor(&tagged, v.color));
      color_tag::PngColor back;
      REQUIRE(color_tag::readPngColor(tagged.data(), tagged.size(), &back));
      REQUIRE(back.any()); // the tag is really in the file
      const Opened o = open(tagged, ".png");
      CHECK(o.tag.srgb == v.srgbExpected);
      REQUIRE(o.image->width == base.image->width);
      REQUIRE(o.image->height == base.image->height);
      CHECK(o.image->pixels == base.image->pixels); // not one sample moved
    }
  }
}

TEST_CASE("color_invariants: openingNeverConvertsPixels (jpeg)", "[color_invariants]")
{
  CanvasImage src(32, 24);
  for (int y = 0; y < 24; ++y)
    for (int x = 0; x < 32; ++x)
    {
      uint8_t *p = &src.pixels[(static_cast<size_t>(y) * 32 + x) * 4];
      p[0] = static_cast<uint8_t>(x * 8);
      p[1] = static_cast<uint8_t>(y * 10);
      p[2] = static_cast<uint8_t>(128 + x - y);
      p[3] = 255;
    }
  Bytes plain;
  std::string err;
  REQUIRE(encode_helpers::jpegBytes(src, 90, &plain, &err));
  const Opened base = open(plain, ".jpg");
  CHECK(base.tag.text == "untagged (assumed sRGB)");

  for (const auto &profile : {std::make_pair("Display P3", icc_fixture::displayP3()),
                              std::make_pair("Adobe RGB (1998)", icc_fixture::adobeRgb())})
  {
    INFO(profile.first);
    exif::JpegMeta meta;
    Bytes payload = {'I', 'C', 'C', '_', 'P', 'R', 'O', 'F', 'I', 'L', 'E', 0, 1, 1}; // one chunk of one
    payload.insert(payload.end(), profile.second.begin(), profile.second.end());
    meta.icc.push_back(payload);
    const Bytes tagged = exif::embed(plain, meta, 32, 24);
    REQUIRE(tagged.size() > plain.size()); // the profile went in
    const Opened o = open(tagged, ".jpg");
    CHECK(o.tag.srgb == false);
    REQUIRE(o.image->width == base.image->width);
    REQUIRE(o.image->height == base.image->height);
    CHECK(o.image->pixels == base.image->pixels);
  }
}

TEST_CASE("color_invariants: sRGBIsDecidedByTheProfileName", "[color_invariants]")
{
  // Today a profile is "sRGB" when its NAME says so; its primaries and curve are never read. So a linear
  // profile that happens to be called "sRGB linear" is reported as sRGB, and a Display P3 profile named
  // "sRGB" would be too. This reads the profile itself and this flips: the first two lines become
  // CHECK(!srgb) on purpose.
  const Bytes png = fixture::makePng(8, 8, 8);
  Bytes tagged = png;
  REQUIRE(color_tag::insertColor(&tagged, iccpColor("sRGB linear", icc_fixture::linearSrgb())));
  fixture::TempFile f(tagged, ".png");
  CHECK(color_tag::colorTagOf(f.str()).srgb == true); // wrong, and pinned
  Bytes tagged2 = png;
  REQUIRE(color_tag::insertColor(&tagged2, iccpColor("Display P3", icc_fixture::displayP3())));
  fixture::TempFile f2(tagged2, ".png");
  CHECK(color_tag::colorTagOf(f2.str()).srgb == false); // right
}

// ------------------------------------------------------------------ slider math
static AdjustmentSet setFor(int w, int h)
{
  AdjustmentSet s;
  s.reset();
  s.setOriginalSize(w, h);
  return s;
}
static CanvasImage flat(int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
  CanvasImage im(w, h);
  for (size_t i = 0; i + 3 < im.pixels.size(); i += 4)
  {
    im.pixels[i] = r;
    im.pixels[i + 1] = g;
    im.pixels[i + 2] = b;
    im.pixels[i + 3] = 255;
  }
  return im;
}

TEST_CASE("color_invariants: sliderMathIsEncodedSpaceMath", "[color_invariants]")
{
  // Exposure is a plain multiply of the STORED number (x * (1 + v / 100)): not photographic stops, not
  // linear light. Gray 40 / 100 / 160 at +50 are exactly 60 / 150 / 240, at -50 exactly 20 / 50 / 80.
  const std::vector<std::tuple<int, int, int>> grays = {{40, 60, 20}, {100, 150, 50}, {160, 240, 80}};
  for (const auto &[in, up, down] : grays)
  {
    INFO(in);
    const std::vector<std::pair<float, int>> steps = {{50.0f, up}, {-50.0f, down}};
    for (const auto &[value, want] : steps)
    {
      AdjustmentSet s = setFor(4, 4);
      s.set(AdjId::Exposure, value);
      const auto out = renderAdjusted(s, flat(4, 4, static_cast<uint8_t>(in), static_cast<uint8_t>(in), static_cast<uint8_t>(in)));
      REQUIRE(out != nullptr);
      CHECK(out->pixels[0] == want);
      CHECK(out->pixels[1] == want);
      CHECK(out->pixels[2] == want);
      CHECK(out->pixels[3] == 255); // alpha is never touched
    }
  }
  // Headroom: there is none. +100 on 200 would be 400 and is clipped at the top.
  {
    AdjustmentSet s = setFor(4, 4);
    s.set(AdjId::Exposure, 100.0f);
    const auto out = renderAdjusted(s, flat(4, 4, 200, 200, 200));
    CHECK(out->pixels[0] == 255);
  }
  // Saturation -100 gives every channel the Rec.601 luma of the stored numbers (0.299 / 0.587 / 0.114),
  // whatever the file's primaries are. 
  const std::vector<std::tuple<int, int, int, int>> primaries = {
      {255, 0, 0, 76},  // 0.299 * 255 = 76.2
      {0, 255, 0, 150}, // 0.587 * 255 = 149.7
      {0, 0, 255, 29}}; // 0.114 * 255 = 29.1
  for (const auto &[r, g, b, want] : primaries)
  {
    INFO(r << "," << g << "," << b);
    AdjustmentSet s = setFor(4, 4);
    s.set(AdjId::Saturation, -100.0f);
    const auto out = renderAdjusted(s, flat(4, 4, static_cast<uint8_t>(r), static_cast<uint8_t>(g), static_cast<uint8_t>(b)));
    CHECK(out->pixels[0] == want);
    CHECK(out->pixels[1] == want);
    CHECK(out->pixels[2] == want);
  }
}

// ------------------------------------------------------------------ sidecar
TEST_CASE("color_invariants: unknownSidecarKey", "[color_invariants]")
{
  using mj::Json;
  const std::string plain =
      sidecarFileText("p.jpg", 100, 80, sidecarEditsToJson(SidecarEdits{}), PhotoMeta{}, SnapshotList{});
  Json root;
  std::string perr;
  REQUIRE(Json::parse(plain, &root, &perr));
  Json color = Json::object();
  color.set("assign", Json::str("displayP3"));
  root.set("color", std::move(color));
  const std::string withColor = root.dump();

  // Loading: a key this build does not know is ignored, the file is read as if it were not there. (That is
  // why a new top-level key needs no kSidecarVersion bump.)
  SidecarHead head;
  CHECK(sidecarCheckText(withColor, 100, 80, &head) == SidecarCheck::Ok);
  REQUIRE(head.root.find("color") != nullptr);
  SidecarEdits e;
  PhotoMeta meta;
  SnapshotList snaps;
  int w = 0, h = 0;
  std::string err;
  REQUIRE(sidecarReadForRewrite(withColor, 100, 80, &e, &meta, &snaps, &w, &h, &err));
  CHECK(w == 100);
  CHECK(h == 80);


  const std::string rewritten = sidecarFileText("p.jpg", w, h, sidecarEditsToJson(e), meta, snaps);
  Json again;
  REQUIRE(Json::parse(rewritten, &again, &perr));
  CHECK(again.find("color") == nullptr);
}

} // namespace color_invariants_cases
