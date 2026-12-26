// upright.hpp - automatic perspective correction: find straight line segments in
// a picture, then choose the Transform (vertical, horizontal) and straighten
// angle that bring the near-vertical ones upright and the near-horizontal ones
// level. Pure functions; the picture is only read.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "engine/core/geometry.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/pixel_math.hpp"

struct LineSeg
{
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0; // continuous pixel coordinates
};

enum class UprightMode
{
  Auto,     // vertical, horizontal and level, gently
  Level,    // angle only
  Vertical, // angle and vertical keystone
  Full      // angle and both keystones
};

inline const char *uprightName(UprightMode m)
{
  switch (m)
  {
  case UprightMode::Auto:
    return "Auto";
  case UprightMode::Level:
    return "Level";
  case UprightMode::Vertical:
    return "Vertical";
  case UprightMode::Full:
    return "Full";
  }
  return "";
}

struct UprightResult
{
  bool found = false; // false: too few lines to say anything
  Perspective persp;  // vertical / horizontal solved, the rest as given
  float angle = 0.0f;
};

// Straight edges at least 4% of the long side. Pixels with a clear gradient are
// grown into regions of like gradient direction (as in LSD) and a line is fitted
// to each region that is long and thin. Meant for a picture of about 1024 px.
inline std::vector<LineSeg> detectLines(const Image16 &img)
{
  std::vector<LineSeg> out;
  const int W = img.width, H = img.height;
  if (W < 16 || H < 16)
    return out;
  const size_t n = static_cast<size_t>(W) * H;
  std::vector<float> luma(n), smooth(n), mag(n, 0.0f), dir(n, 0.0f);
  std::vector<uint8_t> opaque(n);
  for (size_t i = 0; i < n; ++i)
  {
    const uint16_t *p = &img.pixels[i * 4];
    luma[i] = (54.0f * p[0] + 183.0f * p[1] + 19.0f * p[2]) / (256.0f * 257.0f);
    opaque[i] = p[3] > 32768;
  }
  smooth = luma;
  for (int y = 1; y < H - 1; ++y)
    for (int x = 1; x < W - 1; ++x)
    {
      const size_t i = static_cast<size_t>(y) * W + x;
      smooth[i] = (4 * luma[i] + 2 * (luma[i - 1] + luma[i + 1] + luma[i - W] + luma[i + W]) +
                   luma[i - W - 1] + luma[i - W + 1] + luma[i + W - 1] + luma[i + W + 1]) /
                  16.0f;
    }
  constexpr float kMinGradient = 6.0f; // levels (0..255) per pixel
  std::vector<uint32_t> seeds;
  for (int y = 2; y < H - 2; ++y)
    for (int x = 2; x < W - 2; ++x)
    {
      const size_t i = static_cast<size_t>(y) * W + x;
      const float *s = &smooth[i];
      const float gx = (s[1 - W] + 2 * s[1] + s[1 + W] - s[-1 - W] - 2 * s[-1] - s[-1 + W]) / 8.0f;
      const float gy = (s[W - 1] + 2 * s[W] + s[W + 1] - s[-W - 1] - 2 * s[-W] - s[-W + 1]) / 8.0f;
      const float m = std::sqrt(gx * gx + gy * gy);
      // The empty corners of a turned picture are not edges.
      if (m < kMinGradient || !opaque[i - 2] || !opaque[i + 2] || !opaque[i - 2 * W] || !opaque[i + 2 * W])
        continue;
      mag[i] = m;
      dir[i] = std::atan2(gy, gx);
      seeds.push_back(static_cast<uint32_t>(i));
    }
  std::stable_sort(seeds.begin(), seeds.end(), [&](uint32_t a, uint32_t b) { return mag[a] > mag[b]; });

  const float minLen = 0.04f * std::max(W, H);
  const float cosTol = std::cos(static_cast<float>(22.5 * kDegToRad));
  std::vector<uint8_t> used(n, 0);
  std::vector<uint32_t> region;
  for (uint32_t seed : seeds)
  {
    if (used[seed])
      continue;
    used[seed] = 1;
    region.assign(1, seed);
    float sumC = std::cos(dir[seed]), sumS = std::sin(dir[seed]);
    for (size_t k = 0; k < region.size(); ++k)
    {
      const int x = static_cast<int>(region[k] % W), y = static_cast<int>(region[k] / W);
      const float len = std::sqrt(sumC * sumC + sumS * sumS);
      const float mc = sumC / len, ms = sumS / len;
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
        {
          const int nx = x + dx, ny = y + dy;
          if (nx < 0 || ny < 0 || nx >= W || ny >= H)
            continue;
          const size_t j = static_cast<size_t>(ny) * W + nx;
          if (used[j] || mag[j] == 0.0f)
            continue;
          const float c = std::cos(dir[j]), s = std::sin(dir[j]);
          if (c * mc + s * ms < cosTol)
            continue;
          used[j] = 1;
          region.push_back(static_cast<uint32_t>(j));
          sumC += c;
          sumS += s;
        }
    }
    if (region.size() < static_cast<size_t>(minLen))
      continue;
    double sw = 0, sx = 0, sy = 0;
    for (uint32_t i : region)
    {
      sw += mag[i];
      sx += mag[i] * (i % W + 0.5);
      sy += mag[i] * (i / W + 0.5);
    }
    const double mx = sx / sw, my = sy / sw;
    double xx = 0, xy = 0, yy = 0;
    for (uint32_t i : region)
    {
      const double dx = i % W + 0.5 - mx, dy = i / W + 0.5 - my;
      xx += mag[i] * dx * dx;
      xy += mag[i] * dx * dy;
      yy += mag[i] * dy * dy;
    }
    xx /= sw, xy /= sw, yy /= sw;
    const double theta = 0.5 * std::atan2(2 * xy, xx - yy);
    const double ux = std::cos(theta), uy = std::sin(theta);
    const double minor = (xx + yy) / 2 - std::hypot((xx - yy) / 2, xy);
    double lo = 0, hi = 0;
    for (uint32_t i : region)
    {
      const double t = (i % W + 0.5 - mx) * ux + (i / W + 0.5 - my) * uy;
      lo = std::min(lo, t);
      hi = std::max(hi, t);
    }
    if (hi - lo < minLen || std::sqrt(std::max(0.0, minor)) > 1.5)
      continue;
    out.push_back({static_cast<float>(mx + lo * ux), static_cast<float>(my + lo * uy),
                   static_cast<float>(mx + hi * ux), static_cast<float>(my + hi * uy)});
  }
  // The longest ones carry the answer; a cap keeps the search quick.
  auto len2 = [](const LineSeg &s)
  { return (s.x1 - s.x0) * (s.x1 - s.x0) + (s.y1 - s.y0) * (s.y1 - s.y0); };
  std::stable_sort(out.begin(), out.end(),
                   [&](const LineSeg &a, const LineSeg &b) { return len2(a) > len2(b); });
  if (out.size() > 150)
    out.resize(150);
  return out;
}

namespace upright_detail
{
  constexpr double kWindowDeg = 25.0; // farther from an axis than this is not a candidate

  struct Line
  {
    LineSeg s;
    double weight;
    bool vertical;
  };

  inline std::vector<Line> classify(const std::vector<LineSeg> &segs)
  {
    std::vector<Line> out;
    for (const LineSeg &s : segs)
    {
      const double dx = std::abs(s.x1 - s.x0), dy = std::abs(s.y1 - s.y0);
      const double len = std::hypot(dx, dy);
      if (len <= 0)
        continue;
      if (std::atan2(dx, dy) <= kWindowDeg * kDegToRad)
        out.push_back({s, len, true});
      else if (std::atan2(dy, dx) <= kWindowDeg * kDegToRad)
        out.push_back({s, len, false});
    }
    return out;
  }

  // Mean squared distance from the axis in degrees, each line capped at `cap`
  // so that lines that belong to no axis do not pull the answer.
  inline double cost(const std::vector<Line> &lines, int w, int h, const Perspective &p,
                     double angle, double cap, double prior)
  {
    const Homography m = perspectiveMatrix(w, h, p, static_cast<float>(angle), true);
    double sum = 0, total = 0;
    for (const Line &l : lines)
    {
      double ax, ay, bx, by, dev = cap;
      if (m.map(l.s.x0, l.s.y0, ax, ay) && m.map(l.s.x1, l.s.y1, bx, by))
      {
        const double dx = std::abs(bx - ax), dy = std::abs(by - ay);
        dev = std::min(cap, std::atan2(l.vertical ? dx : dy, l.vertical ? dy : dx) / kDegToRad);
      }
      sum += l.weight * dev * dev;
      total += l.weight;
    }
    const double v = p.vertical, hz = p.horizontal;
    return sum / total + prior * (v * v + hz * hz) + 1e-4 * angle * angle;
  }
} // namespace upright_detail

// The segments are in the coordinates of a w x h (oriented) picture. `base`
// supplies the sliders that are not solved (aspect, scale, offsets).
inline UprightResult solveUpright(const std::vector<LineSeg> &segs, int w, int h, UprightMode mode,
                                  const Perspective &base = {})
{
  using namespace upright_detail;
  UprightResult result;
  result.persp = base;
  result.persp.vertical = result.persp.horizontal = 0.0f;
  std::vector<Line> lines = classify(segs);
  const auto count = [&](bool vertical)
  { return std::count_if(lines.begin(), lines.end(), [&](const Line &l) { return l.vertical == vertical; }); };
  // One line cannot tell a lean from a keystone: a keystone needs two.
  const bool solveV = mode != UprightMode::Level && count(true) >= 2;
  const bool solveH = (mode == UprightMode::Full || mode == UprightMode::Auto) && count(false) >= 2;
  if (mode == UprightMode::Vertical)
  {
    if (!solveV)
      return result;
    std::erase_if(lines, [](const Line &l) { return !l.vertical; });
  }
  if (lines.empty() || (mode == UprightMode::Full && !solveV && !solveH))
    return result;
  const double prior = mode == UprightMode::Auto ? 4e-4 : 5e-5;

  Perspective p = result.persp;
  double angle = 0.0;
  // Coarse grid over the angle and the vertical, then the horizontal.
  double best = cost(lines, w, h, p, angle, 6.0, prior);
  const auto consider = [&](const Perspective &q, double a, double cap)
  {
    const double c = cost(lines, w, h, q, a, cap, prior);
    if (c < best - 1e-9)
    {
      best = c;
      p = q;
      angle = a;
    }
  };
  for (int pass = 0; pass < (solveH ? 2 : 1); ++pass)
  {
    const Perspective from = p;
    for (int a = -15; a <= 15; ++a)
      for (int v = solveV ? -10 : 0; v <= (solveV ? 10 : 0); ++v)
      {
        Perspective q = from;
        if (solveV)
          q.vertical = static_cast<float>(v * 10);
        consider(q, a, 6.0);
      }
    if (solveH)
    {
      const Perspective mid = p;
      const double at = angle;
      for (int hz = -10; hz <= 10; ++hz)
      {
        Perspective q = mid;
        q.horizontal = static_cast<float>(hz * 10);
        consider(q, at, 6.0);
      }
    }
  }
  // Pattern search, tightening the cap so outliers drop out.
  for (double cap : {4.0, 2.0, 1.0})
  {
    best = cost(lines, w, h, p, angle, cap, prior);
    for (double step = 5.0; step > 0.1; step *= 0.5)
      for (int iter = 0; iter < 40; ++iter)
      {
        const double before = best;
        for (double sign : {-1.0, 1.0})
        {
          consider(p, std::clamp(angle + sign * step * 0.2, -45.0, 45.0), cap);
          if (solveV)
          {
            Perspective q = p;
            q.vertical = std::clamp(q.vertical + static_cast<float>(sign * step), -kPerspMax, kPerspMax);
            consider(q, angle, cap);
          }
          if (solveH)
          {
            Perspective q = p;
            q.horizontal = std::clamp(q.horizontal + static_cast<float>(sign * step), -kPerspMax, kPerspMax);
            consider(q, angle, cap);
          }
        }
        if (best >= before)
          break;
      }
  }
  // Sliders show whole numbers.
  p.vertical = std::round(p.vertical) + 0.0f;
  p.horizontal = std::round(p.horizontal) + 0.0f;
  result.found = true;
  result.persp = perspSanitize(p);
  result.angle = static_cast<float>(angle);
  return result;
}
