// pv2_adjust.hpp - a RAW picture as the editor holds it, and how the Adjust sliders drive PV2
// (plan.md Phase 1 step 5, part 2). No LibRaw in here: only what the editor needs to render.
//
// For a RAW, `ChainState::source` stays a fixed, neutral development of the file (so sizes, the Before
// view and the preview base keep working). Every render starts from the linear picture instead:
//   Pv2Source::render(params)  ->  an sRGB Image16  ->  the existing PV1 passes (color, curves, masks,
//   detail, film...) with the sliders PV2 owns switched off  ->  the display.
#pragma once
#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>

#include "engine/core/adjustments.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/image_half.hpp"
#include "engine/core/parallel.hpp"
#include "engine/core/raster_ops.hpp" // isLargeImage, kPreviewMaxEdge
#include "engine/render/pv2_tone.hpp"

// Box-averages `src` down by a whole factor so its long side is at most kPreviewMaxEdge; null when the
// picture is small enough that a preview would not be cheaper (the same rule as makePreviewBase).
inline std::shared_ptr<const ImageHalf> makeHalfPreview(const ImageHalf &src)
{
  if (!isLargeImage(src))
    return nullptr;
  const int longSide = std::max(src.width, src.height);
  const int f = (longSide + kPreviewMaxEdge - 1) / kPreviewMaxEdge;
  auto out = std::make_shared<ImageHalf>(std::max(1, src.width / f), std::max(1, src.height / f));
  std::vector<float> acc(static_cast<size_t>(out->width) * 4), row(static_cast<size_t>(src.width) * 4);
  std::vector<float> line(acc.size());
  for (int y = 0; y < out->height; ++y)
  {
    std::fill(acc.begin(), acc.end(), 0.0f);
    for (int dy = 0; dy < f; ++dy)
    {
      halfToFloatRow(src.pixels.data() + static_cast<size_t>(y * f + dy) * row.size(), row.data(), row.size());
      for (int x = 0; x < out->width; ++x)
        for (int dx = 0; dx < f; ++dx)
          for (int c = 0; c < 4; ++c)
            acc[static_cast<size_t>(x) * 4 + c] += row[static_cast<size_t>(x * f + dx) * 4 + c];
    }
    const float inv = 1.0f / static_cast<float>(f * f);
    for (size_t i = 0; i < acc.size(); ++i)
      line[i] = acc[i] * inv;
    floatToHalfRow(line.data(), out->pixels.data() + static_cast<size_t>(y) * acc.size(), acc.size());
  }
  return out;
}

struct Pv2Source
{
  std::shared_ptr<const ImageHalf> full;    // linear Rec.2020, white balanced as shot, never modified
  std::shared_ptr<const ImageHalf> preview; // `full` boxed down for drags; null for a small picture
  pv2::Camera cam;
  color::wb::State asShot; // the light the camera's multipliers correspond to

  // The picture as sRGB for these settings. `reduced`: from the drag preview (when there is one).
  // Safe on any thread; the rows are shared between a few threads on a big picture.
  std::shared_ptr<Image16> render(bool reduced, const pv2::Params &p) const
  {
    const ImageHalf &src = (reduced && preview) ? *preview : *full;
    const pv2::Frozen f = pv2::prepare(p, cam);
    auto out = std::make_shared<Image16>(src.width, src.height);
    // Rows are independent: 64 rows a task, a worker takes the next free one. A drag preview (about 0.7 MP)
    // is already worth sharing out; below 200 000 pixels the threads would cost more than they save.
    constexpr int kRowsPerTask = 64;
    const int tasks = (src.height + kRowsPerTask - 1) / kRowsPerTask;
    const int workers = src.pixelCount() < 200000 ? 1 : par::workersFor(tasks);
    par::forEach(tasks, workers, [&](int t, int) {
      const int y0 = t * kRowsPerTask;
      pv2::renderRows(src, y0, std::min(src.height, y0 + kRowsPerTask), f, *out);
    });
    return out;
  }
};

// The Adjust sliders, as PV2 reads them while the pane keeps its PV1 ranges (plan step 5, part 3 gives
// them their own scales):
//   Exposure -100..100 -> -5..+5 stops;  Contrast .. Blacks as they are;
//   Temperature: + is warmer, in steps of 1.5 mired (so equal steps look equal at any Kelvin);
//   Tint: + is more magenta, 1.5 per step. Both are changes from the as-shot white balance.
inline double pv2KelvinOfSlider(const Pv2Source &s, float temperature)
{
  const double mired = std::clamp(1e6 / s.asShot.kelvin - 1.5 * temperature, 1e6 / color::wb::kMaxKelvin,
                                  1e6 / color::wb::kMinKelvin);
  return 1e6 / mired;
}
inline double pv2TintOfSlider(const Pv2Source &s, float tint)
{
  return std::clamp(s.asShot.tint + 1.5 * tint, -150.0, 150.0);
}

inline pv2::Params pv2ParamsFromAdj(const AdjValues &v, const Pv2Source &s)
{
  const auto g = [&](AdjId id) { return v[adjIndex(id)]; };
  pv2::Params p;
  p.exposure = g(AdjId::Exposure) / 20.0f;
  p.contrast = g(AdjId::Contrast);
  p.highlights = g(AdjId::Highlights);
  p.shadows = g(AdjId::Shadows);
  p.whites = g(AdjId::Whites);
  p.blacks = g(AdjId::Blacks);
  const float t = g(AdjId::Temperature), n = g(AdjId::Tint);
  if (t != 0.0f || n != 0.0f)
  {
    p.asShot = false;
    p.kelvin = static_cast<float>(pv2KelvinOfSlider(s, t));
    p.tint = static_cast<float>(pv2TintOfSlider(s, n));
  }
  return p;
}

// The sliders PV2 owns: the PV1 passes must not apply them a second time.
inline constexpr AdjId kPv2Owned[] = {AdjId::Exposure, AdjId::Contrast, AdjId::Highlights, AdjId::Shadows,
                                      AdjId::Whites,   AdjId::Blacks,   AdjId::Temperature, AdjId::Tint};
