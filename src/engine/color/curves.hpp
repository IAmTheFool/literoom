// curves.hpp - Tone curves: control points, the monotone cubic (PCHIP) that
// samples them into a table (curveSample at any step, curveToLut for the
// 256-entry case), and the edit operations (insert, move, remove) that keep
// the point list valid.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include "engine/core/pixel_math.hpp"

constexpr float kCurveMinGap = 2.0f;  // min x distance between points (0..255)
constexpr std::size_t kCurveMaxPoints = 16;

// ---- Curve types (used by the masks, so they live here) ----
struct CurvePoint
{
  float x = 0.0f, y = 0.0f;
  bool operator==(const CurvePoint &) const = default;
};
using CurvePoints = std::vector<CurvePoint>;

inline CurvePoints identityCurve() { return {{0.0f, 0.0f}, {255.0f, 255.0f}}; }

// Which curve is being edited / stored. Master applies to all three channels
// (first); Red/Green/Blue then apply to their own channel only.
enum class CurveChannel : int
{
  Master,
  Red,
  Green,
  Blue,
  Count
};
constexpr std::size_t kCurveChannelCount = static_cast<std::size_t>(CurveChannel::Count);
using CurveSet = std::array<CurvePoints, kCurveChannelCount>;

inline CurveSet identityCurves()
{
  return {identityCurve(), identityCurve(), identityCurve(), identityCurve()};
}

// ---------------- Tone curve ----------------
// Four curves — master (RGB) plus one each for R, G, B. Each is a list of
// control points (input level, output level), both in
// 0..255, sorted by x. The first and last points sit at x = 0 and x = 255
// (their y can move, e.g. to lift blacks). Interpolated with a monotone cubic
// (PCHIP: Fritsch-Butland slopes, one-sided shape-preserving end slopes): it passes through every point, never overshoots
// between neighbors, and is monotone wherever the points are monotone (it
// flattens at a local extremum) — so dragging a point can't make the curve
// ring or overshoot by accident.

// True if the points can be evaluated: at least two, all finite, x strictly
// increasing. (The edit operations below and the sidecar loader keep stricter
// invariants; this is the minimum curveToLut needs to produce a sane table.)
inline bool curveEvaluable(const CurvePoints &pts)
{
  if (pts.size() < 2)
    return false;
  for (std::size_t i = 0; i < pts.size(); ++i)
  {
    if (!std::isfinite(pts[i].x) || !std::isfinite(pts[i].y))
      return false;
    if (i > 0 && !(pts[i].x > pts[i - 1].x))
      return false;
  }
  return true;
}

// Evaluates the curve at `count` input levels x = i * step (i = 0..count-1),
// unrounded and clamped to 0..255, into `lut`. Points that can't be evaluated
// (see curveEvaluable) give the identity. curveToLut below is the 256-entry,
// step-1 case; the float pipeline samples a finer grid (tone_table.hpp).
inline void curveSample(const CurvePoints &pts, float *lut, std::size_t count,
                        float step)
{
  const std::size_t n = pts.size();
  if (!curveEvaluable(pts))
  {
    for (std::size_t i = 0; i < count; ++i)
      lut[i] = static_cast<float>(i) * step;
    return;
  }
  std::vector<float> h(n - 1), d(n - 1), m(n);
  for (std::size_t k = 0; k + 1 < n; ++k)
  {
    h[k] = std::max(pts[k + 1].x - pts[k].x, 1e-3f);
    d[k] = (pts[k + 1].y - pts[k].y) / h[k];
  }
  if (n == 2)
  {
    m[0] = m[1] = d[0];
  }
  else
  {
    for (std::size_t k = 1; k + 1 < n; ++k)
    {
      if (d[k - 1] * d[k] <= 0.0f)
      {
        m[k] = 0.0f; // local extremum or flat: no overshoot
      }
      else
      {
        const float w1 = 2.0f * h[k] + h[k - 1];
        const float w2 = h[k] + 2.0f * h[k - 1];
        m[k] = (w1 + w2) / (w1 / d[k - 1] + w2 / d[k]);
      }
    }
    // Shape-preserving one-sided end slopes.
    auto endSlope = [](float h0, float h1, float d0, float d1)
    {
      float sl = ((2.0f * h0 + h1) * d0 - h0 * d1) / (h0 + h1);
      if (sl * d0 <= 0.0f)
        sl = 0.0f;
      else if (d0 * d1 <= 0.0f && std::fabs(sl) > 3.0f * std::fabs(d0))
        sl = 3.0f * d0;
      return sl;
    };
    m[0] = endSlope(h[0], h[1], d[0], d[1]);
    m[n - 1] = endSlope(h[n - 2], h[n - 3], d[n - 2], d[n - 3]);
  }
  std::size_t k = 0;
  for (std::size_t i = 0; i < count; ++i)
  {
    const float x = static_cast<float>(i) * step;
    float v;
    if (x <= pts.front().x)
    {
      v = pts.front().y;
    }
    else if (x >= pts.back().x)
    {
      v = pts.back().y;
    }
    else
    {
      while (k + 2 < n && x > pts[k + 1].x)
        ++k;
      const float t = (x - pts[k].x) / h[k];
      const float t2 = t * t, t3 = t2 * t;
      v = (2.0f * t3 - 3.0f * t2 + 1.0f) * pts[k].y +
          (t3 - 2.0f * t2 + t) * h[k] * m[k] +
          (-2.0f * t3 + 3.0f * t2) * pts[k + 1].y + (t3 - t2) * h[k] * m[k + 1];
    }
    lut[i] = std::clamp(v, 0.0f, 255.0f);
  }
}

// Evaluates the curve at every input level 0..255 (unrounded, clamped).
// Points that can't be evaluated (see curveEvaluable) give the identity table.
inline std::array<float, 256> curveToLut(const CurvePoints &pts)
{
  std::array<float, 256> lut{};
  curveSample(pts, lut.data(), 256, 1.0f);
  return lut;
}

// True when rounding the curve to 8 bits gives the identity mapping — the
// byte pipeline and the float one (makeToneSet, tone_table.hpp) skip the curve
// stage entirely then. For the byte pipeline that is only exactly equivalent if
// this uses the SAME rounding as the code that applies the
// curve, so it uses toU8Clamped (pixel_math.hpp), the pipeline's one rounding
// rule. Anything that turns a curve table into bytes must use it too.
inline bool curveIsIdentity(const std::array<float, 256> &lut)
{
  for (std::size_t i = 0; i < 256; ++i)
    if (static_cast<std::size_t>(toU8Clamped(lut[i])) != i)
      return false;
  return true;
}

// Inserts an interior point at (x, y), keeping the list sorted. Returns its
// index, or -1 if the values aren't finite, the list is already at
// kCurveMaxPoints, or the point would sit on/next to an existing point or an
// end.
inline int curveInsert(CurvePoints &pts, float x, float y)
{
  if (!std::isfinite(x) || !std::isfinite(y) || pts.size() >= kCurveMaxPoints)
    return -1;
  x = std::clamp(x, 0.0f, 255.0f);
  y = std::clamp(y, 0.0f, 255.0f);
  std::size_t i = 0;
  while (i < pts.size() && pts[i].x < x)
    ++i;
  if (i == 0 || i >= pts.size())
    return -1;
  if (x - pts[i - 1].x < kCurveMinGap || pts[i].x - x < kCurveMinGap)
    return -1;
  pts.insert(pts.begin() + static_cast<std::ptrdiff_t>(i), CurvePoint{x, y});
  return static_cast<int>(i);
}

// Moves point `idx`. End points keep their x; interior points stay strictly
// between their neighbors (at least kCurveMinGap apart), so order never changes.
// Non-finite coordinates are ignored.
inline void curveMovePoint(CurvePoints &pts, int idx, float x, float y)
{
  if (idx < 0 || idx >= static_cast<int>(pts.size()))
    return;
  if (!std::isfinite(x) || !std::isfinite(y))
    return;
  pts[idx].y = std::clamp(y, 0.0f, 255.0f);
  if (idx == 0 || idx == static_cast<int>(pts.size()) - 1)
    return;
  const float lo = pts[idx - 1].x + kCurveMinGap;
  const float hi = pts[idx + 1].x - kCurveMinGap;
  if (lo <= hi)
    pts[idx].x = std::clamp(x, lo, hi);
}

// Removes an interior point; the two end points can't be removed.
inline bool curveRemove(CurvePoints &pts, int idx)
{
  if (idx <= 0 || idx >= static_cast<int>(pts.size()) - 1)
    return false;
  pts.erase(pts.begin() + idx);
  return true;
}

// ---------------- Parametric curve ----------------
// Four region sliders (Shadows, Darks, Lights, Highlights; -100..100) and the three splits that
// divide the regions (percent of the input range). It applies to all three channels and runs BEFORE
// the master point curve. It is stored as these numbers, never as points.
constexpr std::size_t kParamRegions = 4;
constexpr float kParamSplitMin = 10.0f, kParamSplitMax = 90.0f, kParamSplitGap = 10.0f;

struct ParamCurve
{
  std::array<float, kParamRegions> amount{};          // Shadows, Darks, Lights, Highlights
  std::array<float, kParamRegions - 1> split{25.0f, 50.0f, 75.0f};
  // True when the curve is a straight line (moved splits alone change nothing).
  bool flat() const { return amount == std::array<float, kParamRegions>{}; }
  bool operator==(const ParamCurve &) const = default;
};

inline const char *paramRegionName(std::size_t i)
{
  static const char *const names[kParamRegions] = {"Shadows", "Darks", "Lights", "Highlights"};
  return i < kParamRegions ? names[i] : "";
}

// Clamps every number into range and keeps the splits in order, at least kParamSplitGap apart.
// Non-finite values become the default.
inline ParamCurve paramSanitize(ParamCurve p)
{
  for (float &a : p.amount)
    a = std::isfinite(a) ? std::clamp(a, -100.0f, 100.0f) : 0.0f;
  const ParamCurve def;
  float lo = kParamSplitMin;
  for (std::size_t i = 0; i < p.split.size(); ++i)
  {
    const float hi = kParamSplitMax - kParamSplitGap * static_cast<float>(p.split.size() - 1 - i);
    p.split[i] = std::clamp(std::isfinite(p.split[i]) ? p.split[i] : def.split[i], lo, hi);
    lo = p.split[i] + kParamSplitGap;
  }
  return p;
}

// Which region an input level (0..255) belongs to.
inline std::size_t paramRegionAt(const ParamCurve &p, float level)
{
  std::size_t r = 0;
  while (r < p.split.size() && level >= p.split[r] * 2.55f)
    ++r;
  return r;
}

// The parametric curve as control points for curveSample: the two fixed ends and one point at the
// middle of each region, which its slider moves up or down. A point moves at most 0.45 of the gap to
// a neighboring region point and 0.8 of the gap to an end, so the points stay strictly increasing
// for every combination of sliders and splits, and the monotone cubic through them is monotone.
inline CurvePoints paramCurvePoints(const ParamCurve &in)
{
  const ParamCurve p = paramSanitize(in);
  const std::array<float, kParamRegions + 1> edge{0.0f, p.split[0] * 2.55f, p.split[1] * 2.55f,
                                                  p.split[2] * 2.55f, 255.0f};
  std::array<float, kParamRegions> mid{};
  for (std::size_t i = 0; i < kParamRegions; ++i)
    mid[i] = 0.5f * (edge[i] + edge[i + 1]);
  CurvePoints pts{{0.0f, 0.0f}};
  for (std::size_t i = 0; i < kParamRegions; ++i)
  {
    float reach = 255.0f;
    reach = std::min(reach, i == 0 ? 0.8f * mid[i] : 0.45f * (mid[i] - mid[i - 1]));
    reach = std::min(reach, i + 1 == kParamRegions ? 0.8f * (255.0f - mid[i]) : 0.45f * (mid[i + 1] - mid[i]));
    pts.push_back({mid[i], mid[i] + reach * p.amount[i] / 100.0f});
  }
  pts.push_back({255.0f, 255.0f});
  return pts;
}
