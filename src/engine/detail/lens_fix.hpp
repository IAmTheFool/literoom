// lens_fix.hpp - manual lens correction: distortion, corner vignetting, color fringes.
//
// Applied to the original before everything else (clone spots, geometry, adjustments), because
// all three are centered on the lens axis, i.e. the middle of the uncropped picture. The size
// does not change. The picture handed in is never modified.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "engine/core/image16.hpp"
#include "engine/core/parallel.hpp"
#include "engine/core/retouch_pixels.hpp"

constexpr float kLensDistortion = 0.2f; // Distortion +/-100: radial term at the corners
constexpr float kLensVignette = 0.8f;   // Vignetting +/-100: corner gain 1 +/- this
constexpr float kLensFringe = 0.004f;   // Fringe +/-100: red / blue magnification change

// One picture's correction from the lens database (engine/lens/lens_db.hpp), already worked out
// for its camera, focal length and aperture, so rendering needs no database. The models and
// coefficient scaling are lensfun's: a radius r here is in units of the real focal length.
struct LensProfile
{
  enum Dist { kNoDist = 0, kPoly3 = 1, kPoly5 = 2, kPtLens = 3 };
  enum Tca { kNoTca = 0, kLinear = 1, kTcaPoly3 = 2 };
  std::string name; // empty: no profile
  float unit = 0.0f; // normalized units per (pixel / diagonal in pixels)
  int dist = kNoDist;
  float d[3] = {0, 0, 0};
  int tca = kNoTca;
  float t[6] = {1, 1, 0, 0, 0, 0}; // vr, vb, cr, cb, br, bb
  bool vignette = false;
  float v[3] = {0, 0, 0};
  bool on() const { return !name.empty() && unit > 0.0f; }
  bool operator==(const LensProfile &) const = default;

  // Corrected position -> where it was recorded (green), in place.
  void distort(float &x, float &y) const
  {
    if (dist == kNoDist)
      return;
    const float r2 = x * x + y * y;
    const float k = dist == kPoly3   ? 1.0f + d[0] * r2
                    : dist == kPoly5 ? 1.0f + d[0] * r2 + d[1] * r2 * r2
                                     : 1.0f + (d[0] * r2 + d[2]) * std::sqrt(r2) + d[1] * r2;
    x *= k;
    y *= k;
  }
  // Scale of red (side 0) or blue (side 1) against green at radius r2 = r * r.
  float fringe(int side, float r2) const
  {
    if (tca == kNoTca)
      return 1.0f;
    if (tca == kLinear)
      return t[side];
    return t[side] + t[2 + side] * std::sqrt(r2) + t[4 + side] * r2;
  }
  // Factor on LINEAR light at a recorded position.
  float devignette(float r2) const
  {
    if (!vignette)
      return 1.0f;
    const float c = 1.0f + r2 * (v[0] + r2 * (v[1] + r2 * v[2]));
    // Extrapolated corners can approach zero: cap the gain at 10x, without a jump.
    return 1.0f / std::max(c, 0.1f);
  }
};

struct LensFix // slider values, -100..100, plus an optional database profile
{
  float distortion = 0.0f; // + straightens barrel distortion, - pincushion
  float vignetting = 0.0f; // + brightens the corners
  float redCyan = 0.0f;    // resizes red against green
  float blueYellow = 0.0f; // resizes blue against green
  LensProfile profile{};
  bool operator==(const LensFix &) const = default;
  bool neutral() const { return *this == LensFix{}; }
};

inline LensFix lensSanitize(LensFix f)
{
  auto sane = [](float v) { return std::isfinite(v) ? std::clamp(v, -100.0f, 100.0f) : 0.0f; };
  LensProfile p = f.profile;
  auto finite = [](float &v, float def) { v = std::isfinite(v) ? std::clamp(v, -1000.0f, 1000.0f) : def; };
  finite(p.unit, 0.0f);
  for (float &v : p.d)
    finite(v, 0.0f);
  for (size_t i = 0; i < 6; ++i)
    finite(p.t[i], i < 2 ? 1.0f : 0.0f);
  for (float &v : p.v)
    finite(v, 0.0f);
  if (!p.on())
    p = LensProfile{};
  return {sane(f.distortion), sane(f.vignetting), sane(f.redCyan), sane(f.blueYellow), p};
}

// `src` itself when the settings are neutral, else a corrected copy.
template <class Img>
inline std::shared_ptr<Img> applyLensFix(const std::shared_ptr<Img> &src, const LensFix &raw)
{
  using Px = RetouchPixels<Img>;
  const LensFix f = lensSanitize(raw);
  if (!src || f.neutral() || src->width <= 0 || src->height <= 0)
    return src;
  auto out = std::make_shared<Img>(*src);
  if constexpr (requires { out->touch(); })
    out->touch();
  const Img &in = *src;
  const int W = in.width, H = in.height;
  const float cx = W * 0.5f, cy = H * 0.5f;
  const float invHalfDiag2 = 1.0f / (cx * cx + cy * cy); // r = 1 at the corners
  // Radial map: source = center + (p - center) * scale * (1 + k r^2)
  const float k = -kLensDistortion * f.distortion / 100.0f;
  const float rEdge = std::min(cx, cy); // the nearest point of the border
  // The largest scale that never reads outside the picture: no empty borders.
  float scale = 1.0f / std::max(1.0f + k * rEdge * rEdge * invHalfDiag2, 1.0f + k);
  const LensProfile &lp = f.profile;
  const float toN = lp.on() ? lp.unit / (2.0f * std::sqrt(cx * cx + cy * cy)) : 0.0f;
  // Output position (from the center, pixels) -> recorded position of green.
  auto recorded = [&](float &x, float &y)
  {
    if (lp.on())
    {
      x *= toN;
      y *= toN;
      lp.distort(x, y);
      x /= toN;
      y /= toN;
    }
    const float m = 1.0f + k * (x * x + y * y) * invHalfDiag2;
    x *= m;
    y *= m;
  };
  if (lp.on()) // no closed form: the largest scale whose border stays inside the picture
  {
    auto inside = [&](float s)
    {
      for (int i = 0; i <= 32; ++i)
      {
        const float u = -1.0f + i / 16.0f;
        for (int side = 0; side < 4; ++side)
        {
          float x = (side < 2 ? u : (side == 2 ? -1.0f : 1.0f)) * cx * s;
          float y = (side < 2 ? (side == 0 ? -1.0f : 1.0f) : u) * cy * s;
          recorded(x, y);
          if (std::fabs(x) > cx + 0.01f || std::fabs(y) > cy + 0.01f)
            return false;
        }
      }
      return true;
    };
    float lo = 0.3f, hi = 2.0f;
    for (int i = 0; i < 24; ++i)
    {
      const float mid = 0.5f * (lo + hi);
      (inside(mid) ? lo : hi) = mid;
    }
    scale = lo;
  }
  // Profile vignetting works on linear light: sRGB decode, gain, encode, by table.
  std::vector<float> toLinear;
  std::vector<uint16_t> toEncoded;
  if (lp.on() && lp.vignette && !Px::kLinear)
  {
    toLinear.resize(65536);
    toEncoded.resize(65536);
    for (int i = 0; i < 65536; ++i)
    {
      const double u = i / 65535.0;
      toLinear[i] = static_cast<float>(u <= 0.04045 ? u / 12.92 : std::pow((u + 0.055) / 1.055, 2.4));
      const double e = u <= 0.0031308 ? u * 12.92 : 1.055 * std::pow(u, 1.0 / 2.4) - 0.055;
      toEncoded[i] = static_cast<uint16_t>(std::clamp(e, 0.0, 1.0) * 65535.0 + 0.5);
    }
  }
  const float zoom[3] = {1.0f + kLensFringe * f.redCyan / 100.0f, 1.0f,
                         1.0f + kLensFringe * f.blueYellow / 100.0f};
  const float vig = kLensVignette * f.vignetting / 100.0f;

  auto sample = [&](float x, float y, int c)
  {
    x = std::clamp(x - 0.5f, 0.0f, static_cast<float>(W - 1));
    y = std::clamp(y - 0.5f, 0.0f, static_cast<float>(H - 1));
    const int x0 = static_cast<int>(x), y0 = static_cast<int>(y);
    const int x1 = std::min(x0 + 1, W - 1), y1 = std::min(y0 + 1, H - 1);
    const float tx = x - x0, ty = y - y0;
    auto at = [&](int px, int py)
    { return Px::get(in, (static_cast<size_t>(py) * W + px) * 4 + c); };
    const float a = at(x0, y0) + (at(x1, y0) - at(x0, y0)) * tx;
    const float b = at(x0, y1) + (at(x1, y1) - at(x0, y1)) * tx;
    return a + (b - a) * ty;
  };

  constexpr int kRows = 64;
  const int tasks = (H + kRows - 1) / kRows;
  par::forEach(tasks, par::workersFor(tasks), [&](int task, int)
               {
    for (int y = task * kRows; y < std::min(H, (task + 1) * kRows); ++y)
      for (int x = 0; x < W; ++x)
      {
        float dx = (x + 0.5f - cx) * scale, dy = (y + 0.5f - cy) * scale;
        recorded(dx, dy);
        // Falloff belongs to the lens, so it is measured where the light actually landed.
        float gain = 1.0f + vig * (dx * dx + dy * dy) * invHalfDiag2;
        if constexpr (Px::kLinear) // the slider is tuned on encoded values: same look here
          gain = std::pow(std::max(0.0f, gain), 2.2f);
        const float r2n = (dx * dx + dy * dy) * toN * toN;
        const float light = lp.on() ? lp.devignette(r2n) : 1.0f;
        const size_t p = (static_cast<size_t>(y) * W + x) * 4;
        for (int c = 0; c < 4; ++c)
        {
          float z = c < 3 ? zoom[c] : 1.0f;
          if (lp.on() && (c == 0 || c == 2))
            z *= lp.fringe(c / 2, r2n);
          float v = sample(cx + dx * z, cy + dy * z, c);
          if (c < 3 && !toLinear.empty())
          {
            const float lin = toLinear[static_cast<size_t>(std::clamp(v, 0.0f, 65535.0f))] * light;
            v = toEncoded[static_cast<size_t>(std::min(lin, 1.0f) * 65535.0f + 0.5f)];
          }
          if constexpr (Px::kLinear)
            if (c < 3)
              v *= light;
          if (c < 3)
            v *= gain;
          Px::set(*out, p + c, v);
        }
      } });
  return out;
}
