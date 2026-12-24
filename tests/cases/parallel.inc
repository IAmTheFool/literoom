// Threads (engine/core/parallel.hpp) and the render loops that use them: the result must not depend on how
// many threads there are, and a superseded render must still stop.
#include <atomic>
#include <stdexcept>
#include "engine/core/parallel.hpp"
#include "engine/render/pv2_adjust.hpp"
#include "engine/render/render.hpp"

namespace par_test {
struct Threads { // sets the thread count for one test, and puts it back
  explicit Threads(int n) { par::setThreads(n); }
  ~Threads() { par::setThreads(0); }
};

inline Image16 noisyPicture(int w, int h) {
  Image16 img(w, h);
  uint32_t s = 12345;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      s = s * 1664525u + 1013904223u;
      const int base = (x * 40000 / w + y * 20000 / h) / 2 + static_cast<int>((s >> 24) % 2000);
      for (int c = 0; c < 3; ++c)
        img.pixels[(static_cast<size_t>(y) * w + x) * 4 + c] = static_cast<uint16_t>(std::clamp(base + c * 3000, 0, 65535));
      img.pixels[(static_cast<size_t>(y) * w + x) * 4 + 3] = 65535;
    }
  return img;
}

// Every kind of stage at once: tone, color, curve, neighbor effects, two masks, film effects.
inline AdjustmentSet everything(int w, int h) {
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
} // namespace par_test

TEST_CASE("parallel: every task runs once, on a valid worker", "[parallel]") {
  for (int workers : {1, 2, 7}) {
    std::vector<std::atomic<int>> ran(100);
    std::atomic<int> badWorker{0};
    par::forEach(100, workers, [&](int task, int worker) {
      ran[static_cast<size_t>(task)]++;
      if (worker < 0 || worker >= std::max(1, workers)) badWorker++;
    });
    int wrong = 0;
    for (auto &r : ran) wrong += r.load() != 1;
    CHECK(wrong == 0);
    CHECK(badWorker.load() == 0);
  }
  par::forEach(0, 4, [](int, int) { FAIL("no task to run"); });
  CHECK(par::workersFor(3) <= 3);
  CHECK(par::workersFor(1000, 2) <= 2);
  { par_test::Threads one(1); CHECK(par::workersFor(1000) == 1); }
}

TEST_CASE("parallel: an exception in a task comes out of forEach, after the others stopped", "[parallel]") {
  std::atomic<int> started{0};
  CHECK_THROWS_AS(par::forEach(50, 4, [&](int task, int) {
    started++;
    if (task == 7) throw std::runtime_error("boom");
  }), std::runtime_error);
  CHECK(started.load() >= 1);
  CHECK_THROWS_AS(par::forEach(5, 1, [](int, int) { throw std::runtime_error("inline"); }), std::runtime_error);
}

TEST_CASE("parallel: a render is the same picture on any number of threads", "[parallel][render]") {
  constexpr int W = 900, H = 700; // 6 blocks of 128 rows
  const Image16 src = par_test::noisyPicture(W, H);
  const AdjustmentSet adj = par_test::everything(W, H);
  std::shared_ptr<CanvasImage> first, firstAnalysis;
  for (int threads : {1, 2, 5, 16}) {
    par_test::Threads t(threads);
    const DisplayRender r = renderAdjustedEx(adj, src, nullptr);
    REQUIRE(r.display);
    if (!first) { first = r.display; continue; }
    CHECK(r.display->pixels == first->pixels);
  }
  // the plain, no-edit render and the Before copy too
  std::shared_ptr<CanvasImage> neutral1, copy1;
  AdjustmentSet none;
  none.setOriginalSize(W, H);
  for (int threads : {1, 5}) {
    par_test::Threads t(threads);
    const auto n = renderAdjustedEx(none, src, nullptr).display;
    const auto c = displayCopy(src, OutputTransform{});
    if (!neutral1) { neutral1 = n; copy1 = c; continue; }
    CHECK(n->pixels == neutral1->pixels);
    CHECK(c->pixels == copy1->pixels);
  }
}

TEST_CASE("parallel: a superseded render stops, on every number of threads", "[parallel][render]") {
  constexpr int W = 900, H = 700;
  const Image16 src = par_test::noisyPicture(W, H);
  const RenderParams rp = par_test::everything(W, H).buildRenderParams(nullptr);
  for (int threads : {1, 4}) {
    par_test::Threads t(threads);
    std::atomic<uint64_t> latest{2};
    CHECK(renderToDisplayEx(src, rp, &latest, 1).display == nullptr); // superseded: nothing comes back
    latest = 1;
    CHECK(renderToDisplayEx(src, rp, &latest, 1).display != nullptr); // not superseded: it finishes
  }
}

TEST_CASE("parallel: PV2's render is the same picture on any number of threads", "[parallel][pv2]") {
  ImageHalf img(700, 500); // large enough to be shared out
  for (int y = 0; y < 500; ++y)
    for (int x = 0; x < 700; ++x) {
      const float v = 0.0005f * static_cast<float>((x * 7 + y * 13) % 4000);
      for (int c = 0; c < 3; ++c)
        img.pixels[(static_cast<size_t>(y) * 700 + x) * 4 + c] = toHalf(v * (0.8f + 0.1f * static_cast<float>(c)));
      img.pixels[(static_cast<size_t>(y) * 700 + x) * 4 + 3] = toHalf(1.0f);
    }
  Pv2Source src;
  src.full = std::make_shared<ImageHalf>(img);
  src.asShot = {5200.0, 0.0};
  pv2::Params p;
  p.exposure = 0.7f; p.shadows = 40; p.highlights = -30; p.contrast = 12;
  std::vector<uint16_t> first;
  for (int threads : {1, 3, 8}) {
    par_test::Threads t(threads);
    const auto out = src.render(false, p);
    if (first.empty()) { first = out->pixels; continue; }
    CHECK(out->pixels == first);
  }
}
