// RAW decode (engine/raw/raw_decode.hpp). Needs LITEROOM_RAW; the pictures are tiny DNGs written here,
// so no downloaded samples are needed. Real camera files still need their own checks.
#ifdef LITEROOM_RAW
#include <chrono>
#include <filesystem>
#include <fstream>
#include <thread>
#include "engine/io/image_source.hpp"
#include "engine/workers/export_worker.hpp"
#include "engine/workers/raw_decode_job.hpp"

namespace raw_test {
// A 64x48 RGGB mosaic DNG, every R/G/B site holding one value each. Black 512, white 16383.
inline void writeDng(const std::filesystem::path &path, uint16_t r, uint16_t g, uint16_t b,
                     int orientation = 1) {
  constexpr uint32_t W = 64, H = 48;
  struct Tag { uint16_t id, type; uint32_t count; std::vector<uint8_t> data; };
  const auto le = [](std::vector<uint8_t> &v, uint32_t x, int n) {
    for (int i = 0; i < n; ++i)
      v.push_back(static_cast<uint8_t>(x >> (8 * i)));
  };
  const auto num = [&](uint16_t id, uint16_t type, std::initializer_list<uint32_t> xs) {
    Tag t{id, type, static_cast<uint32_t>(xs.size()), {}};
    for (uint32_t x : xs)
      le(t.data, x, type == 1 ? 1 : type == 3 ? 2 : 4);
    return t;
  };
  const auto rat = [&](uint16_t id, uint16_t type, std::initializer_list<int> numerators) {
    Tag t{id, type, static_cast<uint32_t>(numerators.size()), {}};
    for (int n : numerators) { le(t.data, static_cast<uint32_t>(n), 4); le(t.data, 10000, 4); }
    return t;
  };
  Tag name{50708, 2, 9, {'T', 'e', 's', 't', ' ', 'C', 'a', 'm', 0}};
  std::vector<Tag> tags = {
      num(254, 4, {0}), num(256, 4, {W}), num(257, 4, {H}), num(258, 3, {16}), num(259, 3, {1}),
      num(262, 3, {32803}), num(273, 4, {0}), num(274, 3, {static_cast<uint32_t>(orientation)}),
      num(277, 3, {1}), num(278, 4, {H}), num(279, 4, {W * H * 2}), num(33421, 3, {2, 2}),
      num(33422, 1, {0, 1, 1, 2}), num(50706, 1, {1, 4, 0, 0}), name, num(50714, 3, {512}),
      num(50717, 4, {16383}), rat(50721, 10, {10000, 0, 0, 0, 10000, 0, 0, 0, 10000}),
      rat(50728, 5, {5000, 10000, 8000}), num(50778, 3, {21})};
  uint32_t dataAt = 8 + 2 + static_cast<uint32_t>(tags.size()) * 12 + 4;
  uint32_t stripAt = dataAt;
  for (const Tag &t : tags)
    if (t.data.size() > 4)
      stripAt += static_cast<uint32_t>(t.data.size() + 1) & ~1u;
  std::vector<uint8_t> head{'I', 'I', 42, 0, 8, 0, 0, 0}, extra;
  le(head, static_cast<uint32_t>(tags.size()), 2);
  for (Tag &t : tags) {
    if (t.id == 273) { t.data.clear(); le(t.data, stripAt, 4); }
    le(head, t.id, 2); le(head, t.type, 2); le(head, t.count, 4);
    if (t.data.size() <= 4) {
      auto d = t.data;
      d.resize(4);
      head.insert(head.end(), d.begin(), d.end());
    } else {
      le(head, dataAt + static_cast<uint32_t>(extra.size()), 4);
      extra.insert(extra.end(), t.data.begin(), t.data.end());
      if (extra.size() & 1) extra.push_back(0);
    }
  }
  le(head, 0, 4);
  head.insert(head.end(), extra.begin(), extra.end());
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x)
      le(head, (y & 1) == 0 ? ((x & 1) == 0 ? r : g) : ((x & 1) == 0 ? g : b), 2);
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(head.data()), static_cast<std::streamsize>(head.size()));
}

struct Temp {
  std::filesystem::path path;
  explicit Temp(const char *name) : path(std::filesystem::temp_directory_path() / name) {}
  ~Temp() { std::error_code ec; std::filesystem::remove(path, ec); }
  std::string str() const { const auto u = path.u8string(); return {u.begin(), u.end()}; }
};

inline float at(const ImageHalf &img, int x, int y, int c) {
  return toFloat(img.pixels[(static_cast<size_t>(y) * img.width + x) * 4 + c]);
}
inline double linear(uint16_t v) { return (v - 512.0) / (16383.0 - 512.0); }
} // namespace raw_test

TEST_CASE("raw: linear camera RGB, no white balance, metadata", "[raw]") {
  raw_test::Temp f("literoom_raw_basic.dng");
  raw_test::writeDng(f.path, 3000, 8000, 5000);
  const raw::Decoded d = raw::decode(f.str());
  INFO(d.error);
  REQUIRE(d.image);
  CHECK(d.image->width == 64);
  CHECK(d.image->height == 48);
  CHECK(raw_test::at(*d.image, 30, 20, 0) == within(raw_test::linear(3000), 0.001));
  CHECK(raw_test::at(*d.image, 30, 20, 1) == within(raw_test::linear(8000), 0.001));
  CHECK(raw_test::at(*d.image, 30, 20, 2) == within(raw_test::linear(5000), 0.001));
  CHECK(raw_test::at(*d.image, 30, 20, 3) == 1.0f);
  CHECK(d.info.wbKnown);
  CHECK(d.info.wbMul[0] == within(2.0, 0.001));
  CHECK(d.info.wbMul[2] == within(1.25, 0.001));
  CHECK(d.info.black == 512);
  CHECK(d.info.white == 16383);
  CHECK(d.info.camFromXyz[0][0] == within(1.0, 0.001)); // the DNG's ColorMatrix1
  CHECK(d.info.camFromXyz[1][1] == within(1.0, 0.001));
  CHECK(d.info.camFromXyz[0][1] == within(0.0, 0.001));
}

TEST_CASE("raw: sensor white is 1.0", "[raw]") {
  raw_test::Temp f("literoom_raw_white.dng");
  raw_test::writeDng(f.path, 16383, 16383, 16383);
  const raw::Decoded d = raw::decode(f.str());
  REQUIRE(d.image);
  CHECK(raw_test::at(*d.image, 10, 10, 1) == within(1.0, 0.001));
}

TEST_CASE("raw: half size and orientation", "[raw]") {
  raw_test::Temp f("literoom_raw_turned.dng");
  raw_test::writeDng(f.path, 3000, 8000, 5000, 6); // 90 degrees clockwise
  const raw::Decoded full = raw::decode(f.str());
  const raw::Decoded half = raw::decode(f.str(), raw::Quality::half);
  REQUIRE(full.image);
  REQUIRE(half.image);
  CHECK(full.image->width == 48);
  CHECK(full.image->height == 64);
  CHECK(half.image->width == 24);
  CHECK(half.image->height == 32);
  CHECK(raw_test::at(*half.image, 12, 16, 1) == within(raw_test::linear(8000), 0.001));
}

TEST_CASE("raw: bad files report an error", "[raw]") {
  raw_test::Temp f("literoom_raw_bad.dng");
  std::ofstream(f.path) << "not a raw file";
  const raw::Decoded d = raw::decode(f.str());
  CHECK_FALSE(d.image);
  CHECK_FALSE(d.error.empty());
  CHECK_FALSE(raw::decode("/no/such/file.dng").image);
  CHECK(raw::preview(f.str()).jpeg.empty());
}

TEST_CASE("raw: a superseded decode gives no picture", "[raw]") {
  raw_test::Temp f("literoom_raw_cancel.dng");
  raw_test::writeDng(f.path, 3000, 8000, 5000);
  std::atomic<uint64_t> latest{2};
  CHECK_FALSE(raw::decode(f.str(), raw::Quality::full, raw::Cancel{&latest, 1}).image);
}

TEST_CASE("raw: the worker delivers a result", "[raw][threaded]") {
  raw_test::Temp f("literoom_raw_worker.dng");
  raw_test::writeDng(f.path, 3000, 8000, 5000);
  RawDecodeWorker w;
  w.submit({f.str(), raw::Quality::half});
  std::optional<RawDecodeResult> r;
  for (int i = 0; i < 500 && !(r = w.collect()); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  REQUIRE(r);
  CHECK(r->decoded.image);
  w.shutdown();
}

TEST_CASE("raw: working space keeps a neutral neutral and blown highlights white", "[raw]") {
  // white balance is (2, 1, 1.25): camera (0.25, 0.5, 0.4) is a neutral half
  raw_test::Temp f("literoom_raw_gray.dng"), white("literoom_raw_blown.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860);
  raw_test::writeDng(white.path, 16383, 16383, 16383);
  for (const auto &[file, level] : {std::pair{&f, 0.5}, std::pair{&white, 1.0}}) {
    const raw::Decoded d = raw::decode(file->str());
    REQUIRE(d.image);
    const auto work = raw::toWorking(*d.image, d.info);
    for (int c = 0; c < 3; ++c)
      CHECK(raw_test::at(*work, 20, 20, c) == within(level, 0.002));
  }
}

TEST_CASE("raw: the app's loader opens a RAW as an upright sRGB picture", "[raw]") {
  raw_test::Temp f("literoom_raw_open.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860, 6);
  CHECK(exifOrientationOf(f.str()).identity()); // LibRaw already turns it
  std::string error;
  const auto o = image_source::openUpright(f.str(), exifOrientationOf(f.str()), &error);
  INFO(error);
  REQUIRE(o);
  CHECK(o->image->width == 48);
  CHECK(o->image->height == 64);
  CHECK(std::abs(o->image->pixels[0] - 48196) < 200); // linear 0.5 in sRGB
  CHECK(image_source::decodeForThumb(f.str()));
}

TEST_CASE("raw: view only, so export is refused", "[raw]") {
  raw_test::Temp f("literoom_raw_noexport.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860);
  std::set<std::string> used;
  const ExportOutcome out = exportPicture(f.str(), ExportSettings{}, used);
  CHECK_FALSE(out.ok);
  CHECK_FALSE(out.error.empty());
}
#endif
