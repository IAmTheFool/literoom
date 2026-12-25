// Real camera files (plan.md Phase 1 step 8). Looks for RAW files in
//   - $LITEROOM_RAW_SAMPLES        your own samples, any license: nothing is copied into the repo
//   - tests/fixtures/downloaded/   CC0 samples listed in the manifest (tools/fixtures.py)
// and checks that each one decodes to numbers that make sense, goes through the PV2 path the editor uses, and
// does so the same way every time. With no files it is skipped, so CI without samples stays green. One WARN line per
// file prints what was read: camera, size, levels, white balance, matrix, preview, brightness.
#ifdef LITEROOM_RAW
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include "engine/io/image_source.hpp"

namespace raw_samples {
inline std::vector<std::filesystem::path> find() {
  std::vector<std::filesystem::path> dirs, files;
  if (const char *e = std::getenv("LITEROOM_RAW_SAMPLES"); e && *e)
    dirs.emplace_back(e);
#ifdef LITEROOM_FIXTURES_DIR
  dirs.push_back(std::filesystem::path(LITEROOM_FIXTURES_DIR).parent_path() / "downloaded");
#endif
  for (const auto &d : dirs) {
    std::error_code ec;
    for (const auto &entry : std::filesystem::recursive_directory_iterator(d, ec))
      if (entry.is_regular_file(ec) && image_formats::isRawExt(fileExtLower(entry.path().string())))
        files.push_back(entry.path());
  }
  std::sort(files.begin(), files.end());
  return files;
}
inline uint64_t hashOf(const ImageHalf &img) {
  uint64_t h = 1469598103934665603ull;
  for (const Half &p : img.pixels) h = (h ^ p.bits) * 1099511628211ull;
  return h;
}
} // namespace raw_samples

TEST_CASE("raw samples: every real RAW file found decodes to sensible numbers", "[raw][samples]") {
  const auto files = raw_samples::find();
  if (files.empty())
    SKIP("no RAW samples: set LITEROOM_RAW_SAMPLES to a folder of RAW files, or add CC0 files to tests/fixtures/downloaded");
  for (const auto &path : files) {
    const std::string name = path.filename().string();
    INFO(name);
    const std::string utf8 = [&] { const auto u = path.u8string(); return std::string(u.begin(), u.end()); }();

    const raw::Decoded full = raw::decode(utf8);
    INFO(full.error);
    REQUIRE(full.image);
    const raw::Info &i = full.info;
    CHECK(full.image->width > 500);
    CHECK(full.image->height > 300);
    CHECK(i.white > i.black);
    CHECK(i.black >= 0);
    CHECK(i.white <= 65535);
    for (double m : i.wbMul) {
      CHECK(m > 0.3);
      CHECK(m < 8.0);
    }
    CHECK(i.wbMul[1] == within(1.0, 1e-6)); // green is the reference
    bool matrix = false;
    for (const auto &row : i.camFromXyz)
      for (float v : row) matrix = matrix || v != 0.0f;
    CHECK(matrix); // a camera with no matrix would be developed as if it were sRGB
    CHECK(i.baselineExposure > -5.0f);
    CHECK(i.baselineExposure < 5.0f);

    // the half-size decode is the same picture at half the size
    const raw::Decoded half = raw::decode(utf8, raw::Quality::half);
    REQUIRE(half.image);
    CHECK(std::abs(half.image->width * 2 - full.image->width) <= 2);
    CHECK(std::abs(half.image->height * 2 - full.image->height) <= 2);
    const raw::Decoded again = raw::decode(utf8, raw::Quality::half);
    REQUIRE(again.image);
    CHECK(raw_samples::hashOf(*again.image) == raw_samples::hashOf(*half.image)); // decoding is repeatable

    // the path the editor takes
    std::string error;
    const auto opened = image_source::openUpright(utf8, exifOrientationOf(utf8), &error);
    INFO(error);
    REQUIRE(opened);
    REQUIRE(opened->pv2);
    CHECK(opened->image->width == full.image->width);
    CHECK(opened->image->height == full.image->height);
    double sum = 0;
    size_t clipped = 0, black = 0, n = 0;
    const auto &px = opened->image->pixels;
    for (size_t k = 0; k < px.size(); k += 4 * 61, ++n) { // a spread sample of the pixels
      sum += (px[k] + px[k + 1] + px[k + 2]) / (3.0 * 257.0);
      clipped += px[k] > 65000 && px[k + 1] > 65000 && px[k + 2] > 65000;
      black += px[k] < 300 && px[k + 1] < 300 && px[k + 2] < 300;
    }
    const double mean = sum / static_cast<double>(n);
    CHECK(mean > 12.0);                              // not black
    CHECK(mean < 235.0);                             // not white
    CHECK(clipped < n * 0.35);
    CHECK(black < n * 0.6);

    // PV2's threads must not change a RAW's picture, and the drag preview is the same picture, smaller
    pv2::Params p;
    p.exposure = 0.4f; p.shadows = 30; p.highlights = -30;
    std::vector<uint16_t> one;
    { par::setThreads(1); one = opened->pv2->render(true, p)->pixels; par::setThreads(0); }
    { par::setThreads(6); CHECK(opened->pv2->render(true, p)->pixels == one); par::setThreads(0); }

    const std::string preview = raw::preview(utf8).jpeg.empty() ? "no" : "yes";
    char line[512];
    std::snprintf(line, sizeof line, "%s: %s %s, %dx%d, black %.0f white %.0f, wb %.2f/1/%.2f, baseline %+.2f EV, embedded JPEG %s, mean level %.0f/255",
                  name.c_str(), i.make.c_str(), i.model.c_str(), full.image->width, full.image->height, i.black, i.white,
                  i.wbMul[0], i.wbMul[2], static_cast<double>(i.baselineExposure), preview.c_str(), mean);
    WARN(line);
  }
}
#endif
