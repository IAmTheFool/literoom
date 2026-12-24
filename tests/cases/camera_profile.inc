// Camera profiles: matching, JSON, the base curve in PV2, and the fitter (engine/color/camera_profile.hpp,
// engine/color/profile_fit.hpp, engine/render/pv2_profile.hpp).
#include <filesystem>
#include <fstream>
#include <random>
#include "engine/color/profile_fit.hpp"
#include "engine/render/pv2_profile.hpp"

namespace camprofile_test {
inline camprofile::Profile standard() {
  camprofile::Profile p;
  p.name = "test";
  p.make = "Canon";
  p.model = "EOS R";
  p.curve = {{-6, 0.0020}, {-3, 0.0200}, {0, 0.1800}, {1, 0.4400}, {2, 0.8000}, {3, 0.9700}, {4, 1.0}};
  return p;
}
inline std::filesystem::path scratchDir(const char *name) {
  const auto d = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove_all(d);
  std::filesystem::create_directories(d);
  return d;
}
inline void write(const std::filesystem::path &p, const std::string &text) { std::ofstream(p, std::ios::binary) << text; }
} // namespace camprofile_test

TEST_CASE("camera profile: a model is told apart however it is spelled", "[camprofile]") {
  using camprofile::modelKey;
  CHECK(modelKey("Canon", "Canon EOS R") == "eos r");
  CHECK(modelKey("CANON", "  eos   R ") == "eos r");
  CHECK(modelKey("SONY", "ILCE-7M4") == "ilce-7m4");
  CHECK(modelKey("", "X") == "x");
}

TEST_CASE("camera profile: json round trip and validation", "[camprofile]") {
  const camprofile::Profile p = camprofile_test::standard();
  camprofile::Profile back;
  std::string why;
  mj::Json parsed;
  REQUIRE(mj::Json::parse(camprofile::toJson(p).dump(), &parsed, &why));
  REQUIRE(camprofile::fromJson(parsed, &back, &why));
  CHECK(back.make == "Canon");
  CHECK(back.curve.size() == p.curve.size());
  CHECK(back.curve[3].out == within(0.44, 1e-4));

  camprofile::Profile bad = p;
  bad.curve[3].out = 0.1; // goes down
  CHECK_FALSE(camprofile::valid(bad));
  bad = p;
  bad.curve.resize(1);
  CHECK_FALSE(camprofile::valid(bad));
  bad = p;
  bad.curve[2].stops = bad.curve[1].stops; // not rising
  CHECK_FALSE(camprofile::valid(bad));
  bad = p;
  bad.baselineExposure = 9;
  CHECK_FALSE(camprofile::valid(bad));
  mj::Json noMake = camprofile::toJson(p);
  noMake.set("make", mj::Json::str(""));
  CHECK_FALSE(camprofile::fromJson(noMake, &back, &why));
}

TEST_CASE("camera profile: the registry finds the model, else the make, else nothing", "[camprofile]") {
  const auto dir = camprofile_test::scratchDir("literoom_profiles_a");
  camprofile::Profile model = camprofile_test::standard(), make = camprofile_test::standard();
  model.name = "model";
  make.name = "make";
  make.model.clear();
  camprofile_test::write(dir / "a.json", camprofile::toJson(make).dump());
  camprofile_test::write(dir / "b.json", camprofile::toJson(model).dump());
  camprofile_test::write(dir / "broken.json", "{ not json");
  camprofile_test::write(dir / "notes.txt", "ignored");
  camprofile_test::write(dir / "wrong.json", "{\"make\": \"Nikon\", \"curve\": [[0, 0.2]]}");
  std::vector<std::string> skipped;
  CHECK(camprofile::loadDirectory(dir.string(), &skipped).size() == 2);
  CHECK(skipped.size() == 2);

  auto &reg = camprofile::Registry::get();
  reg.reload(dir.string());
  REQUIRE(reg.find("Canon", "Canon EOS R"));
  CHECK(reg.find("Canon", "Canon EOS R")->name == "model");
  REQUIRE(reg.find("CANON", "Canon EOS 5D"));
  CHECK(reg.find("CANON", "Canon EOS 5D")->name == "make");
  CHECK_FALSE(reg.find("Sony", "ILCE-7M4"));
  reg.reload(""); // leave no profiles behind for other tests
  CHECK_FALSE(reg.find("Canon", "Canon EOS R"));
  std::filesystem::remove_all(dir);
}

TEST_CASE("camera profile: the curve passes through its knots and never goes backwards", "[camprofile]") {
  const camprofile::Profile p = camprofile_test::standard();
  const pv2::MonotoneCurve f(p.curve);
  for (const auto &k : p.curve)
    CHECK(f(k.stops) == within(k.out, 1e-9));
  double last = -1;
  for (double s = -12; s <= 6; s += 0.01) {
    const double y = f(s);
    REQUIRE(y >= last - 1e-12);
    REQUIRE(y <= 1.0 + 1e-9); // no overshoot above the top knot
    last = y;
  }
  CHECK(f(-10) == within(p.curve[0].out * std::exp2(-4.0), 1e-9)); // below the first knot: straight in linear light
  CHECK(f(9) == 1.0);

  std::mt19937 rng(11);
  std::uniform_real_distribution<double> d(0.001, 0.3);
  for (int n = 0; n < 100; ++n) { // any rising knots: still monotone, still no overshoot
    camprofile::Profile r;
    double s = -8, y = 0;
    for (int i = 0; i < 12; ++i) {
      r.curve.push_back({s, y});
      s += 0.5 + d(rng) * 4;
      y = std::min(1.0, y + d(rng) * (n % 3 ? 0.5 : 4.0)); // includes flat stretches and sudden steps
    }
    const pv2::MonotoneCurve g(r.curve);
    double prev = -1;
    for (double t = r.curve.front().stops; t <= r.curve.back().stops; t += 0.02) {
      REQUIRE(g(t) >= prev - 1e-12);
      REQUIRE(g(t) <= r.curve.back().out + 1e-9);
      prev = g(t);
    }
  }
}

TEST_CASE("camera profile: PV2 renders with the camera's curve, once", "[camprofile][pv2]") {
  const camprofile::Profile p = camprofile_test::standard();
  pv2::Camera cam;
  cam.base = pv2::baseCurveOf(p);
  REQUIRE(cam.base);
  const auto v = pv2_test::run({}, {{0.18f, 0.18f, 0.18f}, {0.72f, 0.72f, 0.72f}, {0.0225f, 0.0225f, 0.0225f}}, cam);
  CHECK(pv2_test::lin(v[1]) == within(0.18, 0.003));  // middle gray stays
  CHECK(pv2_test::lin(v[4]) == within(0.80, 0.004));  // +2 stops: the knot
  CHECK(pv2_test::lin(v[7]) == within(0.020, 0.0015)); // -3 stops: the knot (a straight line would give 0.0225)
  // hue stays: a bright orange keeps its channel proportions under the curve
  const auto flat = pv2_test::run({}, {{0.5f, 0.25f, 0.05f}}, cam);
  const auto plain = pv2_test::run({}, {{0.5f, 0.25f, 0.05f}});
  const auto ratio = [](const std::vector<uint16_t> &x, int a, int b) { return pv2_test::lin(x[a]) / pv2_test::lin(x[b]); };
  CHECK(ratio(flat, 0, 1) == within(ratio(plain, 0, 1), 0.02));
  // no profile = the default curve, exactly as before
  pv2::Camera none;
  CHECK(pv2_test::run({}, {{0.18f, 0.18f, 0.18f}}, none) == pv2_test::run({}, {{0.18f, 0.18f, 0.18f}}));
}

TEST_CASE("camera profile: a baseline exposure is a free lift of the picture", "[camprofile][pv2]") {
  pv2::Camera lifted;
  lifted.baselineExposure = 1.0;
  pv2::Params up;
  up.exposure = 1.0f;
  CHECK(pv2_test::run({}, {{0.1f, 0.2f, 0.3f}}, lifted) == pv2_test::run(up, {{0.1f, 0.2f, 0.3f}}));
  // ... and the Exposure slider adds to it
  CHECK(pv2_test::run(up, {{0.05f, 0.05f, 0.05f}}, lifted) == pv2_test::run({}, {{0.2f, 0.2f, 0.2f}}));
}

namespace camprofile_test {
// What a camera with `curve` would show for `scene`, plus a little disagreement from local contrast tricks.
inline void feed(camprofile::CurveFitter &fit, const camprofile::Profile &truth, int n, unsigned seed, double lo, double hi) {
  const pv2::MonotoneCurve f(truth.curve);
  std::mt19937 rng(seed);
  std::uniform_real_distribution<double> stops(lo, hi), jitter(-0.03, 0.03);
  for (int i = 0; i < n; ++i) {
    const double s = stops(rng);
    const double shown = std::clamp(f(s) * (1.0 + jitter(rng)), 0.0, 1.5);
    fit.add(0.18 * std::exp2(s), shown);
  }
}
} // namespace camprofile_test

TEST_CASE("profile fit: a known curve is recovered from noisy pairs", "[camprofile][fit]") {
  const camprofile::Profile truth = camprofile_test::standard();
  camprofile::CurveFitter fit;
  camprofile_test::feed(fit, truth, 200000, 5, -8.5, 3.9);
  camprofile::Profile out;
  out.make = "Canon";
  out.model = "EOS R";
  std::string why;
  REQUIRE(fit.result(&out, &why));
  INFO(why);
  const pv2::MonotoneCurve want(truth.curve), got(out.curve);
  for (double s = -7; s <= 3.5; s += 0.25) {
    const double w = want(s), g = got(s);
    CHECK(std::fabs(g - w) < std::max(0.004, 0.05 * w)); // within 5% (or 0.004 near black)
  }
  CHECK(out.curve.size() < 30); // thinned, not one knot per band
  CHECK(camprofile::valid(out));
}

TEST_CASE("profile fit: two partial sets of pictures add up", "[camprofile][fit]") {
  const camprofile::Profile truth = camprofile_test::standard();
  camprofile::CurveFitter fit;
  camprofile_test::feed(fit, truth, 80000, 1, -8.5, 0.5); // a dark picture
  camprofile_test::feed(fit, truth, 80000, 2, -0.5, 3.9); // a bright one
  camprofile::Profile out;
  out.make = "Canon";
  std::string why;
  CHECK(fit.result(&out, &why));
}

TEST_CASE("profile fit: it reports which brightness ranges are covered", "[camprofile][fit]") {
  const camprofile::Profile truth = camprofile_test::standard();
  camprofile::CurveFitter fit;
  CHECK(fit.coverage().empty());
  camprofile_test::feed(fit, truth, 60000, 4, -5.0, -1.0);
  camprofile_test::feed(fit, truth, 60000, 6, 0.5, 2.0);
  const std::string c = fit.coverage();
  INFO(c);
  CHECK(c.find("-5.0 to -1.0") != std::string::npos);
  CHECK(c.find("+0.5 to +2.0") != std::string::npos);
  CHECK(c.find(", ") != std::string::npos); // two separate ranges: the gap between them is not "covered"
}

TEST_CASE("profile fit: it says what is missing instead of guessing", "[camprofile][fit]") {
  const camprofile::Profile truth = camprofile_test::standard();
  std::string why;
  camprofile::Profile out;
  out.make = "Canon";
  camprofile::CurveFitter nothing;
  CHECK_FALSE(nothing.result(&out, &why));
  CHECK(why.find("too little") != std::string::npos);

  camprofile::CurveFitter noHighlights;
  camprofile_test::feed(noHighlights, truth, 100000, 3, -8.5, 1.0);
  CHECK_FALSE(noHighlights.result(&out, &why));
  CHECK(why.find("no highlights") != std::string::npos);

  camprofile::CurveFitter junk; // NaN, zero and negative input are ignored
  junk.add(std::nan(""), 0.5);
  junk.add(0.0, 0.5);
  junk.add(-1.0, 0.5);
  junk.add(0.5, std::nan(""));
  CHECK(junk.samples() == 0);
}

#ifdef LITEROOM_RAW
TEST_CASE("camera profile: a RAW picks up its camera's profile and a DNG's baseline exposure", "[camprofile][raw]") {
  raw_test::Temp f("literoom_profile_pick.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860);
  const raw::Decoded d = raw::decode(f.str());
  REQUIRE(d.image);
  const auto before = raw::cameraFor(d.info);
  CHECK_FALSE(before.base);
  CHECK(before.baselineExposure == 0.0);

  const auto dir = camprofile_test::scratchDir("literoom_profiles_b");
  camprofile::Profile p = camprofile_test::standard();
  p.make = d.info.make;
  p.model = d.info.model;
  p.baselineExposure = 0.5;
  camprofile_test::write(dir / "test.json", camprofile::toJson(p).dump());
  camprofile::Registry::get().reload(dir.string());
  const auto after = raw::cameraFor(d.info);
  CHECK(after.base);
  CHECK(after.baselineExposure == 0.5); // the file says nothing, so the profile's value is used
  raw::Info withFileValue = d.info;
  withFileValue.baselineExposure = 0.25f;
  CHECK(raw::cameraFor(withFileValue).baselineExposure == 0.25); // a DNG's own value wins
  camprofile::Registry::get().reload("");
  std::filesystem::remove_all(dir);
}
#endif
