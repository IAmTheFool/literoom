// point_color.hpp - Point Color: up to eight colors picked from the picture, each with its own
// Hue / Saturation / Luminance shift and a Range (how far from the picked color it reaches).
// Pure math; the eyedropper is app/controller/picker_tools.hpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include "engine/color/color_mix.hpp" // kMixHueRangeDeg, kMixLumAmount, kMixChromaFull

constexpr std::size_t kMaxPointColors = 8;
constexpr float kPointRangeDefault = 50.0f;
// A sample with less chroma (0..1) than this has no usable hue: the picker refuses it.
constexpr float kPointMinChroma = 0.04f;

struct PointColor
{
  float hue = 0.0f; // the picked color as it REACHES this stage: degrees 0..360,
  float sat = 0.0f; // HSL saturation 0..1,
  float lum = 0.0f; // HSL lightness 0..1
  float hueShift = 0.0f, satShift = 0.0f, lumShift = 0.0f; // -100..100
  float range = kPointRangeDefault;                        // 0..100
  bool operator==(const PointColor &) const = default;
  bool shifts() const { return hueShift != 0.0f || satShift != 0.0f || lumShift != 0.0f; }
};
using PointColorList = std::vector<PointColor>;

inline PointColor pointSanitize(PointColor p)
{
  auto sane = [](float v, float lo, float hi, float def)
  { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
  p.hue = sane(p.hue, 0.0f, 360.0f, 0.0f);
  p.sat = sane(p.sat, 0.0f, 1.0f, 0.0f);
  p.lum = sane(p.lum, 0.0f, 1.0f, 0.0f);
  p.hueShift = sane(p.hueShift, -100.0f, 100.0f, 0.0f);
  p.satShift = sane(p.satShift, -100.0f, 100.0f, 0.0f);
  p.lumShift = sane(p.lumShift, -100.0f, 100.0f, 0.0f);
  p.range = sane(p.range, 0.0f, 100.0f, kPointRangeDefault);
  return p;
}
inline PointColorList pointSanitize(PointColorList list)
{
  if (list.size() > kMaxPointColors)
    list.resize(kMaxPointColors);
  for (PointColor &p : list)
    p = pointSanitize(p);
  return list;
}

// r, g, b in levels 0..255 (clamped by the caller). h in degrees 0..360, s and l in 0..1.
inline void pointRgbToHsl(float r, float g, float b, float &h, float &s, float &l)
{
  const float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
  const float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
  const float d = mx - mn;
  l = (mx + mn) * (0.5f / 255.0f);
  h = s = 0.0f;
  if (!(d > 0.0f))
    return;
  if (mx == r)
  {
    h = (g - b) / d;
    if (h < 0.0f)
      h += 6.0f;
  }
  else if (mx == g)
    h = (b - r) / d + 2.0f;
  else
    h = (r - g) / d + 4.0f;
  h *= 60.0f;
  const float den = 1.0f - std::fabs(2.0f * l - 1.0f);
  s = den > 1e-6f ? d * (1.0f / 255.0f) / den : 0.0f;
  if (s > 1.0f)
    s = 1.0f;
}

inline void pointHslToRgb(float h, float s, float l, float &r, float &g, float &b)
{
  const float a = s * (l < 0.5f ? l : 1.0f - l);
  const float hp = h * (1.0f / 30.0f);
  auto channel = [&](float n)
  {
    float k = n + hp;
    while (k >= 12.0f)
      k -= 12.0f;
    float t = k - 3.0f < 9.0f - k ? k - 3.0f : 9.0f - k;
    t = t < -1.0f ? -1.0f : (t > 1.0f ? 1.0f : t);
    return (l - a * t) * 255.0f;
  };
  r = channel(0.0f);
  g = channel(8.0f);
  b = channel(4.0f);
}

// The list boiled down for the per-pixel loop: only points that change something.
struct PointColorPass
{
  struct Point
  {
    float hue, sat, lum;           // the picked color
    float invHue, invSat, invLum;  // 1 / reach on each axis
    float dHue, dSat, dLum;        // degrees, -1..1, -1..1
  };
  std::size_t count = 0; // 0 = stage off
  Point point[kMaxPointColors]{};
};

inline PointColorPass makePointColorPass(const PointColorList &list)
{
  PointColorPass out;
  for (std::size_t i = 0; i < list.size() && i < kMaxPointColors; ++i)
  {
    const PointColor p = pointSanitize(list[i]);
    if (!p.shifts())
      continue;
    PointColorPass::Point &q = out.point[out.count++];
    q.hue = p.hue;
    q.sat = p.sat;
    q.lum = p.lum;
    q.invHue = 1.0f / (10.0f + 0.4f * p.range);  // reach: 10..50 degrees (30 at default)
    q.invSat = 1.0f / (0.2f + 0.006f * p.range); // 0.2..0.8
    q.invLum = 1.0f / (0.2f + 0.005f * p.range); // 0.2..0.7
    q.dHue = p.hueShift / 100.0f * kMixHueRangeDeg;
    q.dSat = p.satShift / 100.0f;
    q.dLum = p.lumShift / 100.0f;
  }
  return out;
}

// How strongly a point acts on a pixel: full inside half of its reach, smooth down to 0 at it.
inline float pointWeight(const PointColorPass::Point &q, float h, float s, float l)
{
  float dh = std::fabs(h - q.hue);
  if (dh > 180.0f)
    dh = 360.0f - dh;
  const float x = dh * q.invHue, y = (s - q.sat) * q.invSat, z = (l - q.lum) * q.invLum;
  const float d2 = x * x + y * y + z * z;
  if (d2 >= 1.0f)
    return 0.0f;
  if (d2 <= 0.25f)
    return 1.0f;
  const float t = (std::sqrt(d2) - 0.5f) * 2.0f;
  return 1.0f - t * t * (3.0f - 2.0f * t);
}

// One pixel in place. Every point is weighed against the SAME incoming color, so their order
// does not matter. A pixel no point reaches is left exactly as it was.
inline void applyPointColorPixel(const PointColorPass &pc, float &r, float &g, float &b)
{
  const float cr = r < 0.0f ? 0.0f : (r > 255.0f ? 255.0f : r);
  const float cg = g < 0.0f ? 0.0f : (g > 255.0f ? 255.0f : g);
  const float cb = b < 0.0f ? 0.0f : (b > 255.0f ? 255.0f : b);
  float h, s, l;
  pointRgbToHsl(cr, cg, cb, h, s, l);
  if (s <= 0.0f)
    return; // pure gray: no hue to match
  float dHue = 0.0f, dSat = 0.0f, dLum = 0.0f;
  bool hit = false;
  for (std::size_t i = 0; i < pc.count; ++i)
  {
    const PointColorPass::Point &q = pc.point[i];
    const float w = pointWeight(q, h, s, l);
    if (w <= 0.0f)
      continue;
    hit = true;
    dHue += q.dHue * w;
    dSat += q.dSat * w;
    dLum += q.dLum * w;
  }
  if (!hit)
    return;
  // Near-grays have an unstable hue: fade in with chroma, as the Color Mixer does.
  const float chroma = (1.0f - std::fabs(2.0f * l - 1.0f)) * s;
  float w = chroma >= kMixChromaFull ? 1.0f : chroma / kMixChromaFull;
  w = w * w * (3.0f - 2.0f * w);
  h += dHue * w;
  while (h < 0.0f)
    h += 360.0f;
  while (h >= 360.0f)
    h -= 360.0f;
  s *= 1.0f + dSat * w;
  s = s < 0.0f ? 0.0f : (s > 1.0f ? 1.0f : s);
  float a = dLum * w * kMixLumAmount;
  a = a < -1.0f ? -1.0f : (a > 1.0f ? 1.0f : a);
  l = a >= 0.0f ? l + (1.0f - l) * a : l + l * a;
  pointHslToRgb(h, s, l, r, g, b);
}
