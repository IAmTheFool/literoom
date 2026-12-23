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

#include "dng_fixture.hpp"
namespace raw_test {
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

TEST_CASE("raw: export develops the picture like the editor shows it", "[raw]") {
  raw_test::Temp f("literoom_raw_export.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860);
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "literoom_raw_export_out";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  ExportSettings s;
  s.format = ExportFormat::Png16;
  s.folder = dir.string();
  std::set<std::string> used;
  const ExportOutcome out = exportPicture(f.str(), s, used);
  INFO(out.error);
  REQUIRE(out.ok);
  CHECK(out.width == 64);
  CHECK(out.height == 48);
  const auto back = image_source::openUpright(out.outFile, exifOrientationOf(out.outFile));
  REQUIRE(back);
  const uint16_t g = back->image->pixels[(24 * 64 + 32) * 4 + 1];
  CHECK(std::abs(int(g) - 48196) < 300); // linear 0.5 -> sRGB, 16 bits
  std::filesystem::remove_all(dir);
}

#endif
