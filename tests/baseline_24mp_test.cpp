// baseline_24mp_test.cpp - the 24-megapixel baseline.
//
// WHAT IT PINS
// The golden render test (golden_render_test.cpp) fingerprints many small pictures, so it catches a
// change in WHAT the pipeline computes. It cannot say how fast the pipeline is on a real photo, and it
// never runs the large-picture paths (the preview base, the 128-row block loop over thousands of rows,
// the export of a straightened and cropped 24 MP picture). This program does both for one synthetic
// 6000 x 4000 JPEG, through the same functions the editor and the batch export call:
//
//   input     the synthetic picture as JPEG bytes, and as the Image16 the decoder gives back
//   geometry  orient -> straighten -> crop of the original (the geometry worker's chain), `typical` only
//   full      renderToDisplay of the whole `source` (what the render worker does after you let go)
//   preview   makePreviewBase, then renderToDisplay of it (what a slider drag renders)
//   export    renderForExport's pixels, and the bytes exportPicture writes (decode, sidecar, render,
//             JPEG encode, write), once at full size and once resized to 2048 px
//
// Two edits run through it: `neutral` (no edits) and `typical` (a portrait / landscape style edit: tone,
// color, curve, Mixer, Grading, detail, effects, two masks, a 1.2 degree straighten and a crop).
//
// FINGERPRINTS (deterministic: compared exactly, a difference fails)
// One line per stage in tests/golden/baseline24_<COMPILER>_<CONFIG>.txt, in the golden file's format
// (name hash w h sumR sumG sumB sumA), so tests/golden/golden_compare.py works on it. The `input/*` lines
// come first: if only they differ, the codec or the generator moved, not the pipeline.
//
// TIMINGS (machine-specific: compared as ratios, a difference only warns unless --strict-timing)
// One line per stage in tests/golden/baseline24_<COMPILER>_<CONFIG>_timing.txt: the first run with every
// cache cold, then the median and minimum of the warm runs. Record and compare on the same machine, with
// nothing else running. The slider drag changes Exposure a little on every run, so no result is reused.
//
//   baseline_24mp --record tests/golden/baseline24_GNU_Release.txt   
//   baseline_24mp             tests/golden/baseline24_GNU_Release.txt   (after every step)
//   options: --quick (1 warm run, for a smoke test), --size WxH (default 6000x4000), --keep <dir>
//            (keep the JPEG and the exports), --strict-timing, --tolerance 0.25
//
// Exit code: 0 = every fingerprint matches, 1 = a mismatch or invariant failure (or, with
// --strict-timing, a stage slower than the tolerance), 2 = bad usage, 77 = nothing recorded yet.
#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "engine/core/adjustments.hpp"
#include "engine/core/geometry.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/image16_convert.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/detail/detail_layer.hpp"
#include "engine/detail/neighbor_fx.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/io/image_meta.hpp"
#include "engine/io/image_source.hpp"
#include "engine/io/sidecar.hpp"
#include "engine/io/sidecar_file.hpp"
#include "engine/mask/mask.hpp"
#include "engine/workers/export_render.hpp"
#include "engine/workers/export_worker.hpp"
#include "render_fixture.hpp" // paramsOf: an edit set's RenderParams, the way a worker builds them

namespace baseline
{
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;

  // ------------------------------------------------------------ bookkeeping
  struct Fp
  {
    uint64_t hash = 0;
    int w = 0, h = 0;
    uint64_t sum[4] = {0, 0, 0, 0}; // per-channel sums (images) or the size in bytes (files)
    bool operator==(const Fp &o) const
    {
      return hash == o.hash && w == o.w && h == o.h && std::memcmp(sum, o.sum, sizeof sum) == 0;
    }
  };
  struct Timing
  {
    std::string name;
    double coldMs = 0, medianMs = 0, minMs = 0;
    int warmRuns = 0;
  };

  static std::vector<std::pair<std::string, Fp>> gResults;
  static std::vector<Timing> gTimings;
  static std::vector<std::string> gFailures;
  static int gWarmRuns = 0; // 0 = each stage's own default; --quick sets 1

  static void fail(const std::string &where, const std::string &what) { gFailures.push_back(where + ": " + what); }

  static uint64_t fnv(const void *data, size_t n, uint64_t h = 1469598103934665603ull)
  {
    const uint8_t *p = static_cast<const uint8_t *>(data);
    for (size_t i = 0; i < n; ++i)
      h = (h ^ p[i]) * 1099511628211ull;
    return h;
  }
  static Fp fpCanvas(const CanvasImage &img)
  {
    Fp f;
    f.w = img.width;
    f.h = img.height;
    f.hash = fnv(img.pixels.data(), img.pixels.size());
    for (size_t i = 0; i + 3 < img.pixels.size(); i += 4)
      for (size_t c = 0; c < 4; ++c)
        f.sum[c] += img.pixels[i + c];
    return f;
  }
  static Fp fpImage16(const Image16 &img)
  {
    Fp f;
    f.w = img.width;
    f.h = img.height;
    f.hash = fnv(img.pixels.data(), img.pixels.size() * sizeof(uint16_t));
    for (size_t i = 0; i + 3 < img.pixels.size(); i += 4)
      for (size_t c = 0; c < 4; ++c)
        f.sum[c] += img.pixels[i + c];
    return f;
  }
  static Fp fpBytes(const std::vector<uint8_t> &b)
  {
    Fp f;
    f.hash = fnv(b.data(), b.size());
    f.sum[0] = b.size();
    return f;
  }
  static Fp fpText(const std::string &s)
  {
    Fp f;
    f.hash = fnv(s.data(), s.size());
    f.sum[0] = s.size();
    return f;
  }
  static void put(const std::string &name, const Fp &fp)
  {
    for (const auto &r : gResults)
      if (r.first == name)
      {
        fail(name, "scenario name used twice");
        return;
      }
    gResults.emplace_back(name, fp);
    std::printf("  fingerprint  %-28s %016llx\n", name.c_str(), static_cast<unsigned long long>(fp.hash));
    std::fflush(stdout);
  }

  static std::vector<uint8_t> readFile(const fs::path &p)
  {
    std::ifstream in(p, std::ios::binary);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }

  static void resetAllCaches()
  {
    detail_layer::cache().clear();
    neighbor_fx::clearCaches();
    clearMaskCaches();
  }

  // ----------------------------------------------------------------- timing
  static double msSince(Clock::time_point t0)
  {
    return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
  }

  // Runs run(0) with every cache cold, then run(1..warm) with the caches the first run filled, and
  // records the times. run(i) returns the stage's result; the result of run(0) is returned (so the
  // caller can fingerprint it) and the others are dropped OUTSIDE the timed part. `warmDefault` is how
  // many warm runs the stage gets unless --quick asks for one.
  template <class Run>
  static auto timeStage(const std::string &name, int warmDefault, Run &&run)
  {
    const int warm = gWarmRuns > 0 ? std::min(gWarmRuns, warmDefault) : warmDefault;
    resetAllCaches();
    Timing t;
    t.name = name;
    t.warmRuns = warm;
    auto t0 = Clock::now();
    auto first = run(0);
    t.coldMs = msSince(t0);
    std::vector<double> v;
    for (int i = 1; i <= warm; ++i)
    {
      t0 = Clock::now();
      auto r = run(i);
      v.push_back(msSince(t0));
      r = {};
    }
    if (v.empty())
      v.push_back(t.coldMs);
    std::sort(v.begin(), v.end());
    t.medianMs = v[v.size() / 2];
    t.minMs = v.front();
    gTimings.push_back(t);
    std::printf("  timing       %-28s cold %9.1f ms   median %9.1f ms   min %9.1f ms   (%d warm)\n", name.c_str(),
                t.coldMs, t.medianMs, t.minMs, warm);
    std::fflush(stdout);
    return first;
  }

  // ---------------------------------------------------------- synthetic photo
  // Integer arithmetic only, so the INPUT is identical on every platform and compiler.
  struct Rgb
  {
    int r, g, b;
  };
  static Rgb hsv(int h, int s, int v)
  {
    const int region = h / 60, rem = (h % 60) * 255 / 60;
    const int p = v * (255 - s) / 255;
    const int q = v * (255 - s * rem / 255) / 255;
    const int t = v * (255 - s * (255 - rem) / 255) / 255;
    switch (region)
    {
    case 0: return {v, t, p};
    case 1: return {q, v, p};
    case 2: return {p, v, t};
    case 3: return {p, q, v};
    case 4: return {t, p, v};
    default: return {v, p, q};
    }
  }
  static uint32_t mix32(uint32_t x, uint32_t y, uint32_t seed)
  {
    uint32_t n = x * 374761393u + y * 668265263u + seed * 2246822519u;
    n = (n ^ (n >> 13)) * 1274126177u;
    return n ^ (n >> 16);
  }
  static int cl(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

  // Value noise on a lattice `1 << bits` pixels apart, bilinearly interpolated: 0..255.
  struct Lattice
  {
    int bits = 0, cols = 0, rows = 0;
    std::vector<int> v;
    Lattice(int W, int H, int b, uint32_t seed) : bits(b)
    {
      const int cell = 1 << b;
      cols = W / cell + 2;
      rows = H / cell + 2;
      v.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
      for (int j = 0; j < rows; ++j)
        for (int i = 0; i < cols; ++i)
          v[static_cast<size_t>(j) * static_cast<size_t>(cols) + static_cast<size_t>(i)] =
              static_cast<int>(mix32(static_cast<uint32_t>(i), static_cast<uint32_t>(j), seed) & 255u);
    }
    int at(int x, int y) const
    {
      const int mask = (1 << bits) - 1;
      const int cx = x >> bits, cy = y >> bits;
      const int fx = ((x & mask) << 8) >> bits, fy = ((y & mask) << 8) >> bits;
      const size_t i = static_cast<size_t>(cy) * static_cast<size_t>(cols) + static_cast<size_t>(cx);
      const int a = v[i], b = v[i + 1], c = v[i + static_cast<size_t>(cols)], d = v[i + static_cast<size_t>(cols) + 1];
      const int top = (a * (256 - fx) + b * fx) >> 8, bot = (c * (256 - fx) + d * fx) >> 8;
      return (top * (256 - fy) + bot * fy) >> 8;
    }
  };

  // A photograph-like scene, built to exercise what the pipeline does:
  //   sky           a smooth gradient with soft clouds (Dehaze, Highlights, Temperature, graduated masks)
  //   sun           a small clipped-white disk (Whites, Highlights recovery, clipping)
  //   ground        earthy hues with texture at three scales (Texture, Clarity, Mixer bands)
  //   buildings     hard-edged blocks with window grids (Sharpness halos, edge detail)
  //   deep shadow   a near-black corner (Shadows, Blacks, noise reduction)
  //   sensor noise  a few levels of per-channel noise, stronger in the shadows (Noise Reduction, Grain)
  static CanvasImage makePhoto(int W, int H)
  {
    CanvasImage img(W, H);
    const Lattice big(W, H, 9, 1), mid(W, H, 7, 2), fine(W, H, 5, 3);
    const int horizon = H * 55 / 100, cityTop = H * 62 / 100, cityEnd = H * 80 / 100;
    const int bw = std::max(8, W / 48);
    const int64_t sunX = W * 70 / 100, sunY = H * 22 / 100, sunR = std::max(4, H / 9);
    for (int y = 0; y < H; ++y)
    {
      uint8_t *row = &img.pixels[static_cast<size_t>(y) * static_cast<size_t>(W) * 4];
      for (int x = 0; x < W; ++x)
      {
        const int n0 = big.at(x, y), n1 = mid.at(x, y), n2 = fine.at(x, y);
        int lum = 205 - y * 115 / H + (n0 - 128) * 60 / 256 + (n1 - 128) * 30 / 256 + (n2 - 128) * 14 / 256;
        int hue, sat;
        if (y < horizon)
        {
          hue = 195 + x * 40 / W + (n1 >> 4);
          sat = 60 + (n0 >> 2) + (y * 40 / H);
        }
        else
        {
          hue = 25 + x * 80 / W + (n1 >> 3);
          sat = 90 + (n0 >> 2);
        }
        lum = cl(lum);
        Rgb c = hsv(hue % 360, cl(sat), lum);

        // the sun: blends toward clipped white
        const int64_t dx = x - sunX, dy = y - sunY, d2 = dx * dx + dy * dy;
        if (d2 < sunR * sunR)
        {
          const int t = static_cast<int>(256 - d2 * 256 / (sunR * sunR));
          c.r += (255 - c.r) * t / 256;
          c.g += (255 - c.g) * t / 256;
          c.b += (255 - c.b) * t / 256;
        }
        // buildings: hard edges and a window grid
        if (y >= cityTop && y < cityEnd)
        {
          const int bx = x / bw;
          const int top = cityTop + static_cast<int>(mix32(static_cast<uint32_t>(bx), 0, 7) & 511u) *
                                        (cityEnd - cityTop) / 2 / 512;
          if (y >= top)
          {
            int v = 60 + static_cast<int>(mix32(static_cast<uint32_t>(bx), 1, 7) & 63u);
            if ((x / 20) % 3 == 1 && (y / 30) % 2 == 1)
              v += 70;
            c = {v, v + 4, v + 10};
          }
        }
        // deep shadow in the lower-left corner
        if (x < W / 5 && y > H * 80 / 100)
        {
          c.r /= 6;
          c.g /= 6;
          c.b /= 6;
        }
        // sensor noise, stronger where it is dark
        const int amp = 2 + (255 - std::max(0, lum)) / 40;
        const int ch[3] = {c.r, c.g, c.b};
        for (int k = 0; k < 3; ++k)
        {
          const int nz = static_cast<int>((mix32(static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                                                 static_cast<uint32_t>(11 + k)) & 0xFFFFu) *
                                          static_cast<uint32_t>(2 * amp + 1) >> 16) - amp;
          row[x * 4 + k] = static_cast<uint8_t>(cl(ch[k] + nz));
        }
        row[x * 4 + 3] = 255;
      }
    }
    return img;
  }

  // ------------------------------------------------------------------- edits
  static size_t idx(AdjId id) { return static_cast<size_t>(id); }

  // A typical finished photo. The values are fixed: changing one changes every `typical/*` fingerprint.
  static void typicalEdit(AdjustmentSet &s, int W, int H)
  {
    s.reset();
    s.setOriginalSize(W, H);
    // tone
    s.set(AdjId::Exposure, 18);
    s.set(AdjId::Contrast, 14);
    s.set(AdjId::Highlights, -35);
    s.set(AdjId::Shadows, 28);
    s.set(AdjId::Whites, 12);
    s.set(AdjId::Blacks, -10);
    // color
    s.set(AdjId::Temperature, 10);
    s.set(AdjId::Tint, -4);
    s.set(AdjId::Vibrance, 22);
    s.set(AdjId::Saturation, 6);
    // detail
    s.set(AdjId::Texture, 20);
    s.set(AdjId::Clarity, 16);
    s.set(AdjId::Dehaze, 10);
    s.set(AdjId::Sharpness, 28);
    s.set(AdjId::NoiseLuma, 18);
    s.set(AdjId::NoiseColor, 22);
    // effects
    s.set(AdjId::Vignette, -22);
    s.set(AdjId::Grain, 12);
    // curve, Color Mixer, Color Grading
    s.setCurve(CurveChannel::Master, CurvePoints{{0, 0}, {64, 52}, {128, 134}, {200, 214}, {255, 255}}, false);
    s.setMix(MixChan::Hue, 2, 12.0f);
    s.setMix(MixChan::Saturation, 3, -18.0f);
    s.setMix(MixChan::Luminance, 5, 15.0f);
    ColorGrade g;
    g.wheel[0].lum = -10;
    g.wheel[1].hue = 205;
    g.wheel[1].sat = 22;
    g.wheel[2].hue = 40;
    g.wheel[2].sat = 18;
    s.setGrade(g, -1);

    // two masks: a radial one that lifts a subject, a graduated one that darkens the sky
    RadialShape r;
    r.cx = 0.40f;
    r.cy = 0.55f;
    r.rx = 0.30f;
    r.ry = 0.22f;
    r.angle = 20.0f;
    r.feather = 0.5f;
    Mask subject;
    subject.parts.push_back(MaskPart{r, MaskOp::Add});
    subject.amount = 100.0f;
    subject.adj[idx(AdjId::Exposure)] = 22;
    subject.adj[idx(AdjId::Clarity)] = 18;
    subject.adj[idx(AdjId::Saturation)] = -12;
    LinearShape l;
    l.cx = 0.5f;
    l.cy = 0.30f;
    l.len = 0.30f;
    l.angle = 0.0f;
    Mask sky;
    sky.parts.push_back(MaskPart{l, MaskOp::Add});
    sky.amount = 85.0f;
    sky.adj[idx(AdjId::Exposure)] = -28;
    sky.adj[idx(AdjId::Temperature)] = -12;
    sky.adj[idx(AdjId::Dehaze)] = 14;
    s.setMasks({subject, sky}, -1);

    // geometry: a 1.2 degree straighten, then a crop of the straightened picture
    constexpr float kAngle = 1.2f;
    const Dims rd = rotatedDims(W, H, kAngle, false);
    CropRect crop;
    crop.x = (rd.w * 7 / 100) & ~1;
    crop.y = (rd.h * 6 / 100) & ~1;
    crop.w = (rd.w * 86 / 100) & ~1;
    crop.h = (rd.h * 88 / 100) & ~1;
    s.setGeometry(Orient{}, kAngle, crop);
  }

  // The same sliders, with Exposure nudged: what a slider drag does. `rep` 0 is the edit as it is.
  static RenderParams dragParams(const AdjustmentSet &base, int rep, bool nudge)
  {
    if (!nudge || rep == 0)
      return paramsOf(base);
    AdjustmentSet s = base;
    s.set(AdjId::Exposure, base.get(AdjId::Exposure) + static_cast<float>((rep % 5) - 2));
    return paramsOf(s);
  }

  // ----------------------------------------------------------------- stages
  // The editor's chain for one edit set, from the decoded original: geometry, then full render,
  // then the preview base and a drag render of it.
  static void editorChain(const std::string &tag, const AdjustmentSet &adj,
                          const std::shared_ptr<Image16> &original, bool nudge)
  {
    ExportGeometry g;
    g.orient = adj.orient();
    g.angle = adj.angle();
    g.expand = adj.expand();
    g.crop = adj.crop();

    // geometry: orient -> straighten -> crop (nothing to do for `neutral`: the same picture back)
    std::shared_ptr<Image16> source = original;
    if (g.angle != 0.0f || !g.crop.empty() || !g.orient.identity())
    {
      source = timeStage(tag + "/geometry", 1, [&](int) {
        return export_render_detail::buildSource(original, g, nullptr, 0);
      });
      if (!source)
      {
        fail(tag + "/geometry", "returned null");
        return;
      }
      put(tag + "/geometry", fpImage16(*source));
    }

    // full render: the render worker, after you let go of a slider
    {
      auto out = timeStage(tag + "/full", 3, [&](int rep) {
        return renderToDisplay(*source, dragParams(adj, rep, nudge), nullptr, 0);
      });
      if (!out)
      {
        fail(tag + "/full", "returned null");
        return;
      }
      put(tag + "/full", fpCanvas(*out));
    }

    // preview: box-downsample once per picture, then render that on every drag step
    std::shared_ptr<Image16> base = timeStage(tag + "/preview_base", 2, [&](int) { return makePreviewBase(*source); });
    if (!base)
    {
      fail(tag + "/preview_base", "no preview base (the picture is not large)");
      return;
    }
    put(tag + "/preview_base", fpImage16(*base));
    {
      auto out = timeStage(tag + "/preview", 15, [&](int rep) {
        return renderToDisplay(*base, dragParams(adj, rep, nudge), nullptr, 0);
      });
      if (!out)
      {
        fail(tag + "/preview", "returned null");
        return;
      }
      put(tag + "/preview", fpCanvas(*out));
    }
  }

  // The batch export of `jpgPath` with the sidecar next to it, and the pixels it renders.
  static void exportStages(const std::string &tag, const AdjustmentSet &adj, const std::string &jpgPath,
                           const std::shared_ptr<Image16> &original, const fs::path &outDir)
  {
    // the pixels: the render half of the export, before the encoder
    {
      ExportGeometry g;
      g.orient = adj.orient();
      g.angle = adj.angle();
      g.expand = adj.expand();
      g.crop = adj.crop();
      auto px = timeStage(tag + "/export_pixels", 1, [&](int) {
        ExportPixels p;
        if (!renderForExport(original, g, paramsOf(adj), false, nullptr, 0, &p))
          p = ExportPixels{};
        return p.img8;
      });
      if (!px)
      {
        fail(tag + "/export_pixels", "returned null");
        return;
      }
      put(tag + "/export_pixels", fpCanvas(*px));
    }

    // the file: decode, sidecar, render, encode, write
    const struct
    {
      const char *name;
      bool resize;
    } kinds[] = {{"export_file", false}, {"export_2048_file", true}};
    for (const auto &k : kinds)
    {
      const fs::path outFile = outDir / (std::string(k.name) + ".jpg");
      ExportSettings s;
      s.format = ExportFormat::Jpeg;
      s.quality = 92;
      s.resize = k.resize;
      s.longEdge = 2048;
      s.targetFile = outFile.string();
      ExportOutcome outcome;
      timeStage(tag + "/" + k.name, 1, [&](int) {
        std::set<std::string> used;
        outcome = exportPicture(jpgPath, s, used);
        return 0;
      });
      if (!outcome.ok)
      {
        fail(tag + "/" + k.name, "export failed: " + outcome.error);
        continue;
      }
      const auto bytes = readFile(outFile);
      Fp f = fpBytes(bytes);
      f.w = outcome.width;
      f.h = outcome.height;
      put(tag + "/" + k.name, f);
      // The sidecar's crop must have survived the round trip (a crop that no longer fits is dropped
      // by the loader), or the file would show a different picture than the pixels above.
      if (!k.resize && !adj.crop().empty() && (outcome.fullWidth != adj.crop().w || outcome.fullHeight != adj.crop().h))
        fail(tag + "/" + k.name, "the exported size is not the crop's: the sidecar did not round-trip");
    }
  }

  // ----------------------------------------------------------------- reporting
  static std::string hex(uint64_t v)
  {
    char b[20];
    std::snprintf(b, sizeof b, "%016llx", static_cast<unsigned long long>(v));
    return b;
  }
  static std::string line(const std::string &name, const Fp &f)
  {
    std::ostringstream o;
    o << name << ' ' << hex(f.hash) << ' ' << f.w << ' ' << f.h << ' ' << f.sum[0] << ' ' << f.sum[1] << ' ' << f.sum[2]
      << ' ' << f.sum[3];
    return o.str();
  }
  static std::string describe(const Fp &f)
  {
    std::ostringstream o;
    o << hex(f.hash) << "  " << f.w << "x" << f.h << "  sums " << f.sum[0] << '/' << f.sum[1] << '/' << f.sum[2] << '/'
      << f.sum[3];
    return o.str();
  }
  static const char *compilerName()
  {
#if defined(_MSC_VER) && !defined(__clang__)
    return "MSVC";
#elif defined(__clang__)
    return "Clang";
#else
    return "GNU";
#endif
  }
  static const char *configName()
  {
#ifdef NDEBUG
    return "optimized (NDEBUG)";
#else
    return "unoptimized (no NDEBUG)";
#endif
  }
  static std::string machineLine(int W, int H)
  {
    std::ostringstream o;
    o << "compiler " << compilerName() << ", build " << configName() << ", hardware threads "
      << std::thread::hardware_concurrency() << ", picture " << W << "x" << H;
    return o.str();
  }
  static std::string timingFileOf(const std::string &goldenFile)
  {
    std::string s = goldenFile;
    if (s.size() > 4 && s.compare(s.size() - 4, 4, ".txt") == 0)
      s.resize(s.size() - 4);
    return s + "_timing.txt";
  }

} // namespace baseline

int main(int argc, char **argv)
{
  using namespace baseline;
  bool record = false, strictTiming = false;
  double tolerance = 0.25;
  int W = 6000, H = 4000;
  std::string goldenFile, keepDir;
  for (int i = 1; i < argc; ++i)
  {
    const std::string a = argv[i];
    if (a == "--record")
      record = true;
    else if (a == "--quick")
      gWarmRuns = 1;
    else if (a == "--strict-timing")
      strictTiming = true;
    else if (a == "--tolerance" && i + 1 < argc)
      tolerance = std::atof(argv[++i]);
    else if (a == "--keep" && i + 1 < argc)
      keepDir = argv[++i];
    else if (a == "--size" && i + 1 < argc)
    {
      if (std::sscanf(argv[++i], "%dx%d", &W, &H) != 2 || W < 2000 || H < 1500 || W > 12000 || H > 12000)
      {
        std::printf("--size WxH: each side 2000..12000 (it must be a large picture: below that there is no preview base)\n");
        return 2;
      }
    }
    else
      goldenFile = a;
  }
  if (goldenFile.empty())
  {
    std::printf("usage: baseline_24mp [--record] [--quick] [--size WxH] [--keep <dir>] [--strict-timing] "
                "[--tolerance 0.25] <golden file>\n");
    return 2;
  }
  // A missing golden file is \"not recorded yet for this build\": skip BEFORE the long run.
  if (!record && !fs::exists(goldenFile))
  {
    std::printf("cannot open %s (record it first with --record); skipping\n", goldenFile.c_str());
    return 77;
  }

  std::printf("literoom 24 MP baseline: %s\n", machineLine(W, H).c_str());
  const fs::path work = keepDir.empty() ? fs::temp_directory_path() / ("literoom_baseline24_" + std::to_string(std::rand()))
                                        : fs::path(keepDir);
  fs::create_directories(work);
  const std::string jpgPath = (work / "baseline24.jpg").string();

  // ---- the input: a synthetic picture, as a JPEG file, and as the decoder returns it
  std::printf("input\n");
  {
    const CanvasImage photo = makePhoto(W, H);
    const auto buf = toImageBuffer(photo);
    std::vector<uint8_t> jpeg;
    std::string err;
    if (!buf || !liteui_image::encodeJpegMemory(jpeg, *buf, 92, &err))
    {
      std::printf("cannot encode the synthetic JPEG: %s\n", err.c_str());
      return 2;
    }
    std::ofstream o(jpgPath, std::ios::binary);
    o.write(reinterpret_cast<const char *>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
    if (!o)
    {
      std::printf("cannot write %s\n", jpgPath.c_str());
      return 2;
    }
    put("input/jpeg_bytes", fpBytes(jpeg));
  }
  std::shared_ptr<Image16> original = timeStage("input/decode", 2, [&](int) {
    std::string err;
    auto opened = image_source::openUpright(jpgPath, exifOrientationOf(jpgPath), &err);
    return opened ? opened->image : std::shared_ptr<Image16>();
  });
  if (!original || original->width != W || original->height != H)
  {
    std::printf("cannot decode the synthetic JPEG back at %dx%d\n", W, H);
    return 2;
  }
  put("input/decoded", fpImage16(*original));

  // ---- the two edits
  AdjustmentSet neutral;
  neutral.setOriginalSize(W, H);
  AdjustmentSet typical;
  typicalEdit(typical, W, H);

  std::printf("neutral\n");
  editorChain("neutral", neutral, original, false);

  std::printf("typical\n");
  editorChain("typical", typical, original, true);

  // The batch export reads the sidecar next to the picture, so write the typical edit's. It is the
  // real writer's text, and it pins that a PV1 sidecar still has no "process" key.
  const std::string sidecar = sidecarFileText(baseName(jpgPath), W, H, typical.toJson(), PhotoMeta{});
  put("typical/sidecar_text", fpText(sidecar));
  if (sidecar.find("\"process\"") != std::string::npos)
    fail("typical/sidecar_text", "a PV1 sidecar must not carry a \"process\" key");
  {
    std::ofstream o(sidecarFilePath(jpgPath), std::ios::binary);
    o << sidecar;
  }
  exportStages("typical", typical, jpgPath, original, work);

  // What the screen renders after you let go and what the export renders are two routes (the editor's
  // chain and renderForExport) to the same picture, so they must agree to the byte. 
  {
    const Fp *full = nullptr, *exported = nullptr;
    for (const auto &r : gResults)
    {
      if (r.first == "typical/full")
        full = &r.second;
      if (r.first == "typical/export_pixels")
        exported = &r.second;
    }
    if (!full || !exported)
      fail("typical/full vs export_pixels", "one of the two was not produced");
    else if (!(*full == *exported))
      fail("typical/full vs export_pixels", "the screen render and the export render differ");
  }

  // ---- invariants: things that must hold whatever the fingerprints say
  {
    resetAllCaches();
    const auto a = renderToDisplay(*original, paramsOf(neutral), nullptr, 0);
    if (!a || a->pixels.size() != original->pixels.size())
      fail("neutral/full", "the render changed the picture's size");
    else
    {
      // a neutral edit leaves an 8-bit-origin picture as it was: render(widen(x)) == x for every sample
      bool same = true;
      for (size_t i = 0; i < a->pixels.size() && same; ++i)
        same = a->pixels[i] == narrow16(original->pixels[i]);
      if (!same)
        fail("neutral/full", "a neutral render does not give back the decoded picture");
    }
  }

  // ---- write the outcome
  if (keepDir.empty())
  {
    std::error_code ec;
    fs::remove_all(work, ec);
  }
  else
    std::printf("kept the JPEG and the exports in %s\n", keepDir.c_str());

  const std::string timingFile = timingFileOf(goldenFile);
  int mismatches = 0;
  if (record)
  {
    fs::path p(goldenFile);
    if (p.has_parent_path())
      fs::create_directories(p.parent_path());
    std::ofstream o(p);
    o << "# literoom 24 MP baseline fingerprints: name hash w h sumR sumG sumB sumA\n";
    o << "# " << machineLine(W, H) << "\n";
    o << "# (file entries: w h = the written picture's size, sumR = the file's size in bytes)\n";
    for (const auto &r : gResults)
      o << line(r.first, r.second) << "\n";
    std::ofstream t(timingFile);
    t << "# literoom 24 MP baseline timings: name cold_ms median_ms min_ms warm_runs\n";
    t << "# machine-specific: compare only on the machine that recorded them, with nothing else running\n";
    t << "# " << machineLine(W, H) << "\n";
    for (const auto &x : gTimings)
    {
      char b[256];
      std::snprintf(b, sizeof b, "%s %.1f %.1f %.1f %d\n", x.name.c_str(), x.coldMs, x.medianMs, x.minMs, x.warmRuns);
      t << b;
    }
    std::printf("recorded %zu fingerprints to %s and %zu timings to %s\n", gResults.size(), goldenFile.c_str(),
                gTimings.size(), timingFile.c_str());
  }
  else
  {
    std::ifstream in(goldenFile);
    std::map<std::string, Fp> want;
    std::string ln;
    while (std::getline(in, ln))
    {
      if (ln.empty() || ln[0] == '#')
        continue;
      std::istringstream is(ln);
      std::string name, h;
      Fp f;
      is >> name >> h >> f.w >> f.h >> f.sum[0] >> f.sum[1] >> f.sum[2] >> f.sum[3];
      f.hash = std::strtoull(h.c_str(), nullptr, 16);
      want[name] = f;
    }
    for (const auto &r : gResults)
    {
      auto it = want.find(r.first);
      if (it == want.end())
      {
        std::printf("NEW      %s (not in the baseline; re-record if intended)\n", r.first.c_str());
        ++mismatches;
      }
      else if (!(it->second == r.second))
      {
        std::printf("MISMATCH %s\n   expected %s\n   got      %s\n", r.first.c_str(), describe(it->second).c_str(),
                    describe(r.second).c_str());
        ++mismatches;
      }
    }
    for (const auto &kv : want)
    {
      bool found = false;
      for (const auto &r : gResults)
        found = found || r.first == kv.first;
      if (!found)
      {
        std::printf("MISSING  %s (in the baseline, not produced now)\n", kv.first.c_str());
        ++mismatches;
      }
    }

    // timings: a table of ratios against the recorded machine, only a failure with --strict-timing
    std::ifstream tin(timingFile);
    if (!tin)
      std::printf("no timing file %s: timings not compared\n", timingFile.c_str());
    else
    {
      std::map<std::string, Timing> rec;
      while (std::getline(tin, ln))
      {
        if (ln.empty() || ln[0] == '#')
          continue;
        std::istringstream is(ln);
        Timing t;
        is >> t.name >> t.coldMs >> t.medianMs >> t.minMs >> t.warmRuns;
        rec[t.name] = t;
      }
      std::printf("\ntimings against the recording (median of the warm runs; > %.0f%% slower is flagged)\n",
                  tolerance * 100.0);
      int slower = 0;
      for (const auto &x : gTimings)
      {
        auto it = rec.find(x.name);
        if (it == rec.end() || it->second.medianMs <= 0.0)
          continue;
        const double ratio = x.medianMs / it->second.medianMs;
        const bool slow = ratio > 1.0 + tolerance;
        slower += slow ? 1 : 0;
        std::printf("  %-28s was %9.1f ms  now %9.1f ms  x%.2f%s\n", x.name.c_str(), it->second.medianMs, x.medianMs,
                    ratio, slow ? "   SLOWER" : "");
      }
      if (slower && strictTiming)
        fail("timing", std::to_string(slower) + " stage(s) slower than the tolerance");
      else if (slower)
        std::printf("note: %d stage(s) slower than the tolerance (not a failure without --strict-timing)\n", slower);
    }
  }

  for (const auto &f : gFailures)
    std::printf("INVARIANT FAILED  %s\n", f.c_str());
  const bool ok = mismatches == 0 && gFailures.empty();
  std::printf("%zu fingerprints, %d mismatches, %zu failures\n", gResults.size(), mismatches, gFailures.size());
  std::printf(ok ? "all ok\n" : "FAILED\n");
  return ok ? 0 : 1;
}
