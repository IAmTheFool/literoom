// pv2_golden_test.cpp - fingerprints of the PV2 render (plan.md Phase 1 step 8).
//
// Renders a synthetic linear picture (a smooth ramp over seven stops, color bars, noise, a clipped patch) through PV2
// with many settings: exposure, white balance, every tone slider, a camera's base curve, a baseline exposure, the drag-preview
// path, and PV2 followed by the PV1 passes (the way the editor shows a RAW). Every result is fingerprinted and compared with a
// "golden" file, exactly like golden_render_test: a change that moves one output byte shows up with the name of the scenario.
//
//   pv2_golden_test --record tests/golden/pv2_<Compiler>_<Config>.txt    (once per compiler and configuration)
//   pv2_golden_test          tests/golden/pv2_<Compiler>_<Config>.txt    (after every change to PV2)
//
// Floating point results differ between compilers, so a golden file is only compared with a run of the same build.
// Two checks need no golden file and always run: every scenario must give the same picture on 1 thread and on 5.
// Exit code: 0 all match, 1 a mismatch or a failed check, 2 bad usage, 77 no golden file recorded yet (CTest: skipped).
#define LITEUI_IMPLEMENTATION
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "engine/core/parallel.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/render/pv2_adjust.hpp"
#include "engine/render/pv2_profile.hpp"
#include "engine/render/render.hpp"

namespace
{
  struct Fingerprint
  {
    uint64_t hash = 0;
    int w = 0, h = 0;
    uint64_t sum[4] = {0, 0, 0, 0};
  };

  uint64_t fnv(const void *data, size_t n)
  {
    uint64_t h = 1469598103934665603ull;
    const unsigned char *p = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < n; ++i)
      h = (h ^ p[i]) * 1099511628211ull;
    return h;
  }
  Fingerprint of(const Image16 &img)
  {
    Fingerprint f;
    f.w = img.width, f.h = img.height;
    f.hash = fnv(img.pixels.data(), img.pixels.size() * sizeof(uint16_t));
    for (size_t i = 0; i < img.pixels.size(); ++i)
      f.sum[i & 3] += img.pixels[i];
    return f;
  }
  Fingerprint of(const CanvasImage &img)
  {
    Fingerprint f;
    f.w = img.width, f.h = img.height;
    f.hash = fnv(img.pixels.data(), img.pixels.size());
    for (size_t i = 0; i < img.pixels.size(); ++i)
      f.sum[i & 3] += img.pixels[i];
    return f;
  }

  // The scene: columns 0..W-1 climb from 1/4000 to 3 (7+ stops, white = 1.0 is inside); the top third is neutral, the middle third
  // color bars of rising saturation, the bottom third noise on a mid-gray; a small patch is far above white.
  ImageHalf scene(int w, int h)
  {
    ImageHalf img(w, h);
    uint32_t seed = 20261224;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x)
      {
        seed = seed * 1664525u + 1013904223u;
        const float ramp = 0.00025f * std::exp2(13.6f * static_cast<float>(x) / static_cast<float>(w));
        float rgb[3] = {ramp, ramp, ramp};
        if (y >= h / 3 && y < 2 * h / 3)
        {
          const int bar = x * 8 / w;
          const float sat = 0.1f + 0.12f * static_cast<float>(bar);
          rgb[0] *= 1.0f + 2.0f * sat * static_cast<float>(bar & 1);
          rgb[1] *= 1.0f + 2.0f * sat * static_cast<float>((bar >> 1) & 1);
          rgb[2] *= 1.0f + 2.0f * sat * static_cast<float>((bar >> 2) & 1);
        }
        else if (y >= 2 * h / 3)
        {
          const float n = 0.18f * (0.7f + 0.6f * static_cast<float>(seed >> 24) / 255.0f);
          rgb[0] = n * 1.05f, rgb[1] = n, rgb[2] = n * 0.92f;
        }
        if (x > w / 2 && x < w / 2 + w / 16 && y > h / 8 && y < h / 8 + h / 16)
          rgb[0] = rgb[1] = rgb[2] = 6.0f; // far above sensor white
        for (int c = 0; c < 3; ++c)
          img.pixels[(static_cast<size_t>(y) * w + x) * 4 + c] = toHalf(rgb[c]);
        img.pixels[(static_cast<size_t>(y) * w + x) * 4 + 3] = toHalf(1.0f);
      }
    return img;
  }

  // A plausible camera: its matrix, as-shot light, and the matrix that takes its white-balanced RGB to the working space.
  pv2::Camera camera()
  {
    pv2::Camera c;
    c.camFromXyz = {0.60, 0.25, 0.04, -0.20, 1.10, 0.08, 0.02, 0.15, 0.55};
    c.asShot = color::wb::multOfState(c.camFromXyz, {5200, 0});
    c.workingFromCamera = {1.2, -0.1, -0.1, -0.05, 1.1, -0.05, 0.0, -0.2, 1.2};
    return c;
  }

  camprofile::Profile lookOfACamera()
  {
    camprofile::Profile p;
    p.make = "Test";
    p.curve = {{-6, 0.0020}, {-3, 0.0200}, {0, 0.1800}, {1, 0.4400}, {2, 0.8000}, {3, 0.9700}, {4, 1.0}};
    return p;
  }

  struct Scenario
  {
    std::string name;
    std::function<Fingerprint()> run;
  };

  std::vector<Scenario> scenarios()
  {
    static const ImageHalf linear = scene(640, 480);
    static const ImageHalf big = scene(1800, 1200); // large enough to have a drag preview
    std::vector<Scenario> out;

    const auto pv2Scenario = [&](const std::string &name, pv2::Params p, bool withLook, double baseline) {
      out.push_back({"pv2/" + name, [=] {
                       pv2::Camera cam = camera();
                       if (withLook)
                         cam.base = pv2::baseCurveOf(lookOfACamera());
                       cam.baselineExposure = baseline;
                       return of(pv2::render(linear, pv2::prepare(p, cam)));
                     }});
    };
    pv2::Params p;
    pv2Scenario("neutral", p, false, 0);
    p = {}; p.exposure = 1.0f; pv2Scenario("exposure_plus1", p, false, 0);
    p = {}; p.exposure = -2.0f; pv2Scenario("exposure_minus2", p, false, 0);
    p = {}; p.asShot = false; p.kelvin = 3200; pv2Scenario("wb_3200", p, false, 0);
    p = {}; p.asShot = false; p.kelvin = 9000; p.tint = 40; pv2Scenario("wb_9000_tint40", p, false, 0);
    p = {}; p.asShot = false; p.kelvin = 6500; p.tint = -60; pv2Scenario("wb_6500_tintminus60", p, false, 0);
    p = {}; p.contrast = 40; pv2Scenario("contrast_plus40", p, false, 0);
    p = {}; p.contrast = -40; pv2Scenario("contrast_minus40", p, false, 0);
    p = {}; p.highlights = -100; pv2Scenario("highlights_minus100", p, false, 0);
    p = {}; p.shadows = 100; pv2Scenario("shadows_plus100", p, false, 0);
    p = {}; p.whites = 60; pv2Scenario("whites_plus60", p, false, 0);
    p = {}; p.blacks = -60; pv2Scenario("blacks_minus60", p, false, 0);
    p = {}; p.exposure = 0.5f; p.contrast = 15; p.highlights = -45; p.shadows = 35; p.whites = 10; p.blacks = -8;
    p.asShot = false; p.kelvin = 5600; p.tint = 12;
    pv2Scenario("everything", p, false, 0);
    p = {}; pv2Scenario("look_neutral", p, true, 0);
    pv2Scenario("look_everything", [&] { pv2::Params q; q.exposure = -0.3f; q.shadows = 40; q.highlights = -30; q.asShot = false; q.kelvin = 4800; return q; }(), true, 0);
    p = {}; pv2Scenario("baseline_plus0.7", p, false, 0.7);
    p = {}; p.exposure = 0.3f; pv2Scenario("baseline_and_exposure", p, true, -0.4);

    out.push_back({"pv2/drag_preview", [] {
                     Pv2Source s;
                     s.full = std::make_shared<ImageHalf>(big);
                     s.preview = makeHalfPreview(*s.full);
                     s.cam = camera();
                     s.asShot = color::wb::stateOfMult(s.cam.camFromXyz, s.cam.asShot);
                     pv2::Params q;
                     q.exposure = 0.4f; q.shadows = 30; q.highlights = -35;
                     return of(*s.render(true, q));
                   }});

    // PV2 then the PV1 passes: what the editor shows for a RAW (the PV2-owned sliders are off in the PV1 pass).
    out.push_back({"hybrid/pv2_then_pv1", [] {
                     Pv2Source s;
                     s.full = std::make_shared<ImageHalf>(linear);
                     s.cam = camera();
                     s.asShot = color::wb::stateOfMult(s.cam.camFromXyz, s.cam.asShot);
                     AdjustmentSet adj;
                     adj.reset();
                     adj.setPv2(true);
                     adj.setOriginalSize(640, 480);
                     adj.set(AdjId::Exposure, 12); adj.set(AdjId::Temperature, 20); adj.set(AdjId::Shadows, 25);
                     adj.set(AdjId::Saturation, 30); adj.set(AdjId::Vibrance, 25); adj.set(AdjId::Clarity, 20);
                     RadialShape r;
                     r.cx = 0.5f; r.cy = 0.5f; r.rx = 0.3f; r.ry = 0.3f; r.feather = 0.5f;
                     Mask m;
                     m.parts.push_back(MaskPart{r, MaskOp::Add});
                     m.amount = 100.0f;
                     m.adj[adjIndex(AdjId::Saturation)] = -40;
                     adj.setMasks({m}, -1);
                     const auto base = s.render(false, pv2ParamsFromAdj(adj.values(), s));
                     return of(*renderAdjustedEx(adj, *base, nullptr).display);
                   }});
    return out;
  }

  std::string line(const std::string &name, const Fingerprint &f)
  {
    char b[256];
    std::snprintf(b, sizeof b, "%s %016llx %d %d %llu %llu %llu %llu", name.c_str(), static_cast<unsigned long long>(f.hash),
                  f.w, f.h, static_cast<unsigned long long>(f.sum[0]), static_cast<unsigned long long>(f.sum[1]),
                  static_cast<unsigned long long>(f.sum[2]), static_cast<unsigned long long>(f.sum[3]));
    return b;
  }
} // namespace

int main(int argc, char **argv)
{
  bool record = false;
  std::string goldenFile;
  for (int i = 1; i < argc; ++i)
  {
    const std::string a = argv[i];
    if (a == "--record")
      record = true;
    else
      goldenFile = a;
  }
  if (goldenFile.empty())
  {
    std::printf("usage: pv2_golden_test [--record] <golden file>\n");
    return 2;
  }

  int failures = 0;
  std::map<std::string, std::string> now;
  for (const Scenario &s : scenarios())
  {
    par::setThreads(1);
    const Fingerprint one = s.run();
    par::setThreads(5);
    const Fingerprint five = s.run();
    par::setThreads(0);
    if (one.hash != five.hash)
    {
      std::printf("FAILED   %-28s a different picture on 1 thread and on 5\n", s.name.c_str());
      ++failures;
    }
    now[s.name] = line(s.name, one);
  }

  if (record)
  {
    std::filesystem::path p(goldenFile);
    if (p.has_parent_path())
      std::filesystem::create_directories(p.parent_path());
    std::ofstream o(p);
    o << "# literoom PV2 golden fingerprints: name hash w h sumR sumG sumB sumA\n";
    for (const auto &kv : now)
      o << kv.second << "\n";
    std::printf("recorded %zu scenarios in %s\n", now.size(), goldenFile.c_str());
    return failures ? 1 : 0;
  }

  std::ifstream in(goldenFile);
  if (!in)
  {
    std::printf("no golden file %s yet: record one with --record\n", goldenFile.c_str());
    return failures ? 1 : 77;
  }
  std::map<std::string, std::string> golden;
  for (std::string l; std::getline(in, l);)
    if (!l.empty() && l[0] != '#')
      golden[l.substr(0, l.find(' '))] = l;
  int mismatches = 0;
  for (const auto &kv : now)
  {
    const auto g = golden.find(kv.first);
    if (g == golden.end())
    {
      std::printf("MISMATCH %-28s not in the golden file (a new scenario: record again)\n", kv.first.c_str());
      ++mismatches;
    }
    else if (g->second != kv.second)
    {
      std::printf("MISMATCH %-28s\n   golden %s\n   now    %s\n", kv.first.c_str(), g->second.c_str(), kv.second.c_str());
      ++mismatches;
    }
  }
  for (const auto &kv : golden)
    if (!now.count(kv.first))
    {
      std::printf("MISMATCH %-28s in the golden file but no longer rendered\n", kv.first.c_str());
      ++mismatches;
    }
  std::printf("%zu scenarios, %d mismatches, %d failures\n", now.size(), mismatches, failures);
  if (!mismatches && !failures)
    std::printf("all ok\n");
  return mismatches || failures ? 1 : 0;
}
