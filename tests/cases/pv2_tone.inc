// PV2 tone engine and Kelvin/tint white balance (engine/render/pv2_tone.hpp, engine/color/white_balance.hpp).
#include <random>
#include "engine/render/pv2_tone.hpp"

namespace pv2_test {
// A one-pixel-high picture of linear values, rendered; returns the 16-bit sRGB samples (r, g, b per pixel).
inline std::vector<uint16_t> run(const pv2::Params &p, std::vector<std::array<float, 3>> px, pv2::Camera cam = {}) {
  ImageHalf img(static_cast<int>(px.size()), 1);
  for (size_t i = 0; i < px.size(); ++i)
    for (int c = 0; c < 3; ++c)
      img.pixels[i * 4 + c] = toHalf(px[i][c]);
  for (size_t i = 0; i < px.size(); ++i)
    img.pixels[i * 4 + 3] = toHalf(1.0f);
  const Image16 out = pv2::render(img, pv2::prepare(p, cam));
  std::vector<uint16_t> v;
  for (size_t i = 0; i < px.size(); ++i)
    for (int c = 0; c < 3; ++c)
      v.push_back(out.pixels[i * 4 + c]);
  return v;
}
inline double lin(uint16_t v) { // 16-bit sRGB back to linear
  const double e = v / 65535.0;
  return e <= 0.04045 ? e / 12.92 : std::pow((e + 0.055) / 1.055, 2.4);
}
} // namespace pv2_test

TEST_CASE("pv2: fastLog2 is close", "[pv2]") {
  double worst = 0;
  for (float x = 1e-5f; x < 1e4f; x *= 1.013f)
    worst = std::max(worst, std::fabs(double(pv2::fastLog2(x)) - std::log2(double(x))));
  CHECK(worst < 2e-4);
}

TEST_CASE("pv2: neutral settings leave midtones alone and keep black black", "[pv2]") {
  const auto v = pv2_test::run({}, {{0, 0, 0}, {0.18f, 0.18f, 0.18f}, {0.5f, 0.5f, 0.5f}});
  CHECK(v[0] == 0);
  for (int c = 0; c < 3; ++c) { // gray stays gray, and below the shoulder it is exactly sRGB's curve
    CHECK(pv2_test::lin(v[3 + c]) == within(0.18, 0.002));
    CHECK(pv2_test::lin(v[6 + c]) == within(0.5, 0.002));
  }
}

TEST_CASE("pv2: exposure is stops of light", "[pv2]") {
  pv2::Params p;
  p.exposure = 1.0f;
  const auto v = pv2_test::run(p, {{0.1f, 0.1f, 0.1f}});
  CHECK(pv2_test::lin(v[1]) == within(0.2, 0.002));
  p.exposure = -2.0f;
  CHECK(pv2_test::lin(pv2_test::run(p, {{0.4f, 0.4f, 0.4f}})[1]) == within(0.1, 0.002));
}

TEST_CASE("pv2: the shoulder keeps bright values inside the display and in order", "[pv2]") {
  std::vector<std::array<float, 3>> ramp;
  for (float x = 0.0f; x <= 8.0f; x += 0.05f)
    ramp.push_back({x, x, x});
  const auto v = pv2_test::run({}, ramp);
  for (size_t i = 1; i < ramp.size(); ++i)
    CHECK(v[i * 3 + 1] >= v[(i - 1) * 3 + 1]);
  CHECK(v.back() <= 65535);
  CHECK(pv2_test::lin(v[20 * 3 + 1]) == within(pv2::shoulder(1.0f), 0.003)); // x = 1.0
  CHECK(pv2::shoulder(1.0f) > 0.9f);
}

TEST_CASE("pv2: the shoulder keeps hue (a bright orange stays orange)", "[pv2]") {
  const auto v = pv2_test::run({}, {{3.0f, 1.5f, 0.3f}});
  // the channel ratios are those of a squeeze by one number
  const double r = pv2_test::lin(v[0]), g = pv2_test::lin(v[1]);
  CHECK(r > g);
  CHECK(v[2] < v[1]);
}

TEST_CASE("pv2: highlights, shadows, whites and blacks move the right part of the range", "[pv2]") {
  const std::vector<std::array<float, 3>> px = {{0.004f, 0.004f, 0.004f}, {0.045f, 0.045f, 0.045f},
                                                {0.18f, 0.18f, 0.18f},   {0.6f, 0.6f, 0.6f},
                                                {0.95f, 0.95f, 0.95f}};
  const auto base = pv2_test::run({}, px);
  const auto change = [&](auto set, float value) {
    pv2::Params p;
    set(p, value);
    const auto v = pv2_test::run(p, px);
    std::array<int, 5> d{};
    for (int i = 0; i < 5; ++i)
      d[i] = static_cast<int>(v[i * 3 + 1]) - static_cast<int>(base[i * 3 + 1]);
    return d;
  };
  const auto hi = change([](pv2::Params &p, float x) { p.highlights = x; }, -100);
  CHECK(hi[3] < -2000); // bright: darker
  CHECK(hi[4] < -2000);
  CHECK(std::abs(hi[2]) < std::abs(hi[3]));  // middle gray moves less than the highlights
  CHECK(std::abs(hi[0]) < 600);               // deep shadows hardly move
  const auto sh = change([](pv2::Params &p, float x) { p.shadows = x; }, 100);
  CHECK(sh[1] > 2000); // dark: brighter
  CHECK(std::abs(sh[4]) < 600);
  const auto wh = change([](pv2::Params &p, float x) { p.whites = x; }, 100);
  CHECK(wh[4] > wh[2]);
  CHECK(std::abs(wh[0]) < 300);
  const auto bl = change([](pv2::Params &p, float x) { p.blacks = x; }, -100);
  CHECK(bl[0] < 0);
  CHECK(std::abs(bl[4]) < 300);
}

TEST_CASE("pv2: tone sliders change brightness but not color", "[pv2]") {
  pv2::Params p;
  p.shadows = 80, p.highlights = -60, p.contrast = 30;
  const auto v = pv2_test::run(p, {{0.04f, 0.02f, 0.01f}}); // a dark brown
  const auto flat = pv2_test::run({}, {{0.04f, 0.02f, 0.01f}});
  CHECK(v[1] != flat[1]); // the sliders did change the brightness...
  const auto ratio = [](const std::vector<uint16_t> &x, int a, int b) { return pv2_test::lin(x[a]) / pv2_test::lin(x[b]); };
  CHECK(ratio(v, 0, 1) == within(ratio(flat, 0, 1), 0.03)); // ...and the colors keep their proportions
  CHECK(ratio(v, 1, 2) == within(ratio(flat, 1, 2), 0.05));
}

TEST_CASE("pv2: any slider combination is monotonic", "[pv2]") {
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> any(-100, 100);
  std::vector<std::array<float, 3>> ramp;
  for (float s = -12; s <= 5; s += 0.05f) {
    const float x = 0.18f * std::exp2(s);
    ramp.push_back({x, x, x});
  }
  for (int n = 0; n < 200; ++n) {
    pv2::Params p;
    p.contrast = any(rng), p.highlights = any(rng), p.shadows = any(rng), p.whites = any(rng), p.blacks = any(rng);
    const auto v = pv2_test::run(p, ramp);
    for (size_t i = 1; i < ramp.size(); ++i) {
      INFO("c " << p.contrast << " h " << p.highlights << " s " << p.shadows << " w " << p.whites << " b " << p.blacks
                << " at stop " << std::log2(ramp[i][0] / 0.18f) << " " << v[(i - 1) * 3 + 1] << " -> " << v[i * 3 + 1]);
      // fastLog2 is good to ~2e-4 stops, so where sliders make the curve almost flat the output can
      // jitter by a few 16-bit steps (of 65535): far below anything visible. Real reversals are larger.
      REQUIRE(v[i * 3 + 1] + 4 >= v[(i - 1) * 3 + 1]);
    }
  }
}

TEST_CASE("wb: Kelvin and Tint round-trip through the locus", "[pv2][wb]") {
  namespace wb = color::wb;
  for (double k : {2300.0, 3200.0, 5000.0, 6500.0, 9000.0, 15000.0})
    for (double tint : {-80.0, 0.0, 40.0, 120.0}) {
      const wb::State back = wb::stateOfXy(wb::xyOfState({k, tint}));
      CHECK(back.kelvin == within(k, k * 0.002));
      CHECK(back.tint == within(tint, 0.2));
    }
  CHECK(wb::planckXy(6500).x == within(0.3135, 0.002)); // known: 6500 K is about (0.3135, 0.3237)
  CHECK(wb::planckXy(2856).x == within(0.4476, 0.002)); // illuminant A
}

TEST_CASE("wb: multipliers and the light they correspond to agree", "[pv2][wb]") {
  namespace wb = color::wb;
  // a plausible camera: unequal sensitivities, some cross-talk
  const color::Mat3 cam{0.60, 0.25, 0.04, -0.20, 1.10, 0.08, 0.02, 0.15, 0.55};
  for (double k : {3000.0, 5500.0, 8000.0}) {
    const wb::Mult m = wb::multOfState(cam, {k, 10.0});
    CHECK(m[1] == 1.0);
    const wb::State back = wb::stateOfMult(cam, m);
    CHECK(back.kelvin == within(k, k * 0.003));
    CHECK(back.tint == within(10.0, 0.3));
  }
  // a warmer light needs more blue and less red
  const wb::Mult warm = wb::multOfState(cam, {3000, 0}), cool = wb::multOfState(cam, {8000, 0});
  CHECK(warm[2] > cool[2]);
  CHECK(warm[0] < cool[0]);
}

TEST_CASE("pv2: Temperature as shot changes nothing; a new one moves the picture the right way", "[pv2][wb]") {
  using namespace color;
  pv2::Camera cam;
  cam.camFromXyz = {0.60, 0.25, 0.04, -0.20, 1.10, 0.08, 0.02, 0.15, 0.55};
  const wb::State shot{5200, 0};
  cam.asShot = wb::multOfState(cam.camFromXyz, shot);
  // camera RGB -> working: any invertible matrix will do for this check
  cam.workingFromCamera = {1.2, -0.1, -0.1, -0.05, 1.1, -0.05, 0.0, -0.2, 1.2};
  pv2::Params p;
  p.asShot = false, p.kelvin = 5200, p.tint = 0;
  const auto same = pv2_test::run(p, {{0.2f, 0.3f, 0.25f}}, cam);
  const auto asShot = pv2_test::run({}, {{0.2f, 0.3f, 0.25f}}, cam);
  for (int c = 0; c < 3; ++c)
    CHECK(std::abs(int(same[c]) - int(asShot[c])) <= 2);
  p.kelvin = 8000; // telling the camera the light was cooler makes the picture warmer
  const auto warmer = pv2_test::run(p, {{0.3f, 0.3f, 0.3f}}, cam);
  CHECK(warmer[0] > warmer[2]);
  p.kelvin = 3500;
  const auto cooler = pv2_test::run(p, {{0.3f, 0.3f, 0.3f}}, cam);
  CHECK(cooler[2] > cooler[0]);
}
