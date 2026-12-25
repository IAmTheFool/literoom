// perf_bench.cpp - how fast are the render passes on THIS machine, with one thread and with all of them?
//
//   literoom_perf_bench [--size 6000x4000] [--reps 5]
//
// Builds a synthetic picture, a RAW-like linear copy of it, and a "typical" edit (tone, color, curve, clarity,
// sharpening, noise reduction, two masks, vignette, grain). Then times each pass with the thread count forced to 1
// and with the machine's own. "Drag preview" is what one slider-drag tick costs: PV2 on the small linear copy,
// then the PV1 passes on its result. plan.md's budget for it is 100 ms.
#define LITEUI_IMPLEMENTATION
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "engine/core/parallel.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/render/pv2_adjust.hpp"
#include "engine/render/render.hpp"

static double medianMs(const std::function<void()> &fn, int reps)
{
  std::vector<double> t;
  for (int i = 0; i < reps + 1; ++i) // the first run is cold: not counted
  {
    const auto t0 = std::chrono::steady_clock::now();
    fn();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (i)
      t.push_back(ms);
  }
  std::sort(t.begin(), t.end());
  return t[t.size() / 2];
}

static AdjustmentSet typicalEdit(int w, int h)
{
  AdjustmentSet s;
  s.reset();
  s.setOriginalSize(w, h);
  s.set(AdjId::Exposure, 18); s.set(AdjId::Contrast, 14); s.set(AdjId::Highlights, -35);
  s.set(AdjId::Shadows, 28); s.set(AdjId::Temperature, 10); s.set(AdjId::Vibrance, 22);
  s.set(AdjId::Saturation, 6); s.set(AdjId::Clarity, 16); s.set(AdjId::Dehaze, 10);
  s.set(AdjId::Sharpness, 28); s.set(AdjId::NoiseLuma, 18); s.set(AdjId::Vignette, -22); s.set(AdjId::Grain, 12);
  s.setCurve(CurveChannel::Master, CurvePoints{{0, 0}, {64, 52}, {128, 134}, {200, 214}, {255, 255}}, false);
  RadialShape r;
  r.cx = 0.4f; r.cy = 0.55f; r.rx = 0.3f; r.ry = 0.22f; r.angle = 20.0f; r.feather = 0.5f;
  Mask subject;
  subject.parts.push_back(MaskPart{r, MaskOp::Add});
  subject.amount = 100.0f;
  subject.adj[adjIndex(AdjId::Exposure)] = 22;
  subject.adj[adjIndex(AdjId::Clarity)] = 18;
  LinearShape l;
  l.cx = 0.5f; l.cy = 0.3f; l.len = 0.3f; l.angle = 0.0f;
  Mask sky;
  sky.parts.push_back(MaskPart{l, MaskOp::Add});
  sky.amount = 85.0f;
  sky.adj[adjIndex(AdjId::Exposure)] = -28;
  s.setMasks({subject, sky}, -1);
  return s;
}

int main(int argc, char **argv)
{
  int W = 6000, H = 4000, reps = 5;
  for (int i = 1; i < argc; ++i)
  {
    const std::string a = argv[i];
    if (a == "--size" && i + 1 < argc && std::sscanf(argv[++i], "%dx%d", &W, &H) != 2)
      return 2;
    else if (a == "--reps" && i + 1 < argc)
      reps = std::max(1, std::atoi(argv[++i]));
  }
  std::printf("picture %dx%d (%.1f MP), %d hardware threads (LITEROOM_THREADS overrides)\n", W, H, W * double(H) / 1e6,
              par::hardwareThreads());

  Image16 src(W, H);
  ImageHalf lin(W, H);
  uint32_t seed = 1;
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x)
    {
      seed = seed * 1664525u + 1013904223u;
      const int v = (x * 40000 / W + y * 20000 / H) / 2 + static_cast<int>((seed >> 24) % 2000);
      const size_t i = (static_cast<size_t>(y) * W + x) * 4;
      for (int c = 0; c < 3; ++c)
      {
        src.pixels[i + c] = static_cast<uint16_t>(std::min(65535, v + c * 3000));
        lin.pixels[i + c] = toHalf(static_cast<float>(v) / 30000.0f);
      }
      src.pixels[i + 3] = 65535;
      lin.pixels[i + 3] = toHalf(1.0f);
    }
  const AdjustmentSet edit = typicalEdit(W, H);
  // A picture too small to need a preview copy has none: its "preview" is the picture itself.
  std::shared_ptr<Image16> base = makePreviewBase(src);
  if (!base)
    base = std::make_shared<Image16>(src);
  Pv2Source raw;
  raw.full = std::make_shared<ImageHalf>(std::move(lin));
  raw.preview = makeHalfPreview(*raw.full);
  raw.asShot = {5200.0, 0.0};
  pv2::Params p;
  p.exposure = 0.5f; p.shadows = 35; p.highlights = -40; p.contrast = 10;

  struct Row
  {
    const char *name;
    std::function<void()> fn;
    int reps;
    double one = 0, all = 0;
  };
  std::vector<Row> rows = {
      {"PV1 neutral, full picture", [&] { renderAdjustedEx(AdjustmentSet{}, src, nullptr); }, reps},
      {"PV1 typical edit, full picture", [&] { renderAdjustedEx(edit, src, nullptr); }, std::max(1, reps / 2)},
      {"PV1 typical edit, preview", [&] { renderAdjustedEx(edit, *base, nullptr); }, reps * 3},
      {"PV2 tone pass, full picture", [&] { raw.render(false, p); }, reps},
      {"PV2 tone pass, drag preview", [&] { raw.render(true, p); }, reps * 3},
      {"RAW drag tick (PV2 preview + PV1 preview)",
       [&] {
         const auto reduced = raw.render(true, p);
         renderAdjustedEx(edit, *reduced, nullptr);
       },
       reps * 3},
  };
  for (int pass = 0; pass < 2; ++pass)
  {
    par::setThreads(pass == 0 ? 1 : 0);
    for (Row &r : rows)
      (pass == 0 ? r.one : r.all) = medianMs(r.fn, r.reps);
  }
  const int used = par::workersFor(64);
  std::printf("\n%-44s %12s %12s %9s\n", "pass (median of warm runs)", "1 thread", (std::to_string(used) + " threads").c_str(), "speedup");
  for (const Row &r : rows)
    std::printf("%-44s %9.1f ms %9.1f ms %8.1fx\n", r.name, r.one, r.all, r.one / std::max(0.01, r.all));
  const double tick = rows.back().all;
  std::printf("\nRAW drag tick: %.1f ms on %d threads; the budget is 100 ms: %s\n", tick, used, tick < 100.0 ? "met" : "NOT met");
  return 0;
}
