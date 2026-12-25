// calibration.hpp - Camera Calibration: hue and saturation of the red, green and blue
// primaries, plus a green / magenta Shadow Tint. Global only.
//
// The primaries are a 3x3 matrix whose every row sums to 1, so a neutral stays exactly
// neutral (and the white-balance picker's answer still holds).
#pragma once
#include <algorithm>
#include <cmath>

constexpr float kCalHueAmount = 0.25f;  // Hue +/-100: this much of a primary crosses to a neighbor
constexpr float kCalSatAmount = 0.30f;  // Saturation +/-100: this much purer / weaker
constexpr float kCalTintLevels = 30.0f; // Shadow Tint +/-100: peak offset scale, levels

struct Calibration // slider values, -100..100
{
  float shadowTint = 0.0f;
  float hue[3] = {0, 0, 0}; // red, green, blue. + moves R toward G, G toward B, B toward R
  float sat[3] = {0, 0, 0};
};

struct CalibrationPass
{
  bool matrix = false; // m is not the identity
  float m[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}; // row-major
  float tint = 0.0f;   // -1 (green) .. +1 (magenta)
  bool any() const { return matrix || tint != 0.0f; }
};

inline CalibrationPass makeCalibrationPass(const Calibration &c)
{
  auto sane = [](float v)
  { return std::isfinite(v) ? std::clamp(v, -100.0f, 100.0f) / 100.0f : 0.0f; };
  CalibrationPass out;
  out.tint = sane(c.shadowTint);
  for (int p = 0; p < 3; ++p)
  {
    const float h = sane(c.hue[p]) * kCalHueAmount, s = sane(c.sat[p]) * kCalSatAmount;
    if (h == 0.0f && s == 0.0f)
      continue;
    out.matrix = true;
    const int next = (p + 1) % 3, prev = (p + 2) % 3;
    // What this primary's column changes by.
    float d[3];
    d[p] = s;
    d[next] = h - 0.5f * s;
    d[prev] = -h - 0.5f * s;
    for (int row = 0; row < 3; ++row)
    {
      out.m[row * 3 + p] += d[row];
      // Give the row its sum of 1 back.
      if (row != p)
        out.m[row * 3 + row] -= d[row];
      else
      {
        out.m[row * 3 + next] -= 0.5f * d[row];
        out.m[row * 3 + prev] -= 0.5f * d[row];
      }
    }
  }
  return out;
}

// One pixel, levels 0..255, in place. Not clamped (later stages do).
inline void applyCalibrationPixel(const CalibrationPass &c, float &r, float &g, float &b)
{
  if (c.matrix)
  {
    const float r0 = r, g0 = g, b0 = b;
    r = c.m[0] * r0 + c.m[1] * g0 + c.m[2] * b0;
    g = c.m[3] * r0 + c.m[4] * g0 + c.m[5] * b0;
    b = c.m[6] * r0 + c.m[7] * g0 + c.m[8] * b0;
  }
  if (c.tint != 0.0f)
  {
    // Zero at black and at white, strongest a third of the way up; luma is kept.
    float y = (0.2126f * r + 0.7152f * g + 0.0722f * b) * (1.0f / 255.0f);
    y = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);
    const float k = c.tint * kCalTintLevels * 6.75f * y * (1.0f - y) * (1.0f - y);
    r += 0.7152f * k;
    g -= 0.2848f * k;
    b += 0.7152f * k;
  }
}
