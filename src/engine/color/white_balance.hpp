// white_balance.hpp - Temperature (Kelvin) and Tint for a camera (plan.md Phase 1 step 5).
//
// A white balance is a choice of which light counts as white. The light is named by its position
// on the chromaticity chart: how far along the Planckian locus (the colors of a hot glowing body, so
// "warm" 3000 K to "cool" 9000 K) and how far above or below it (Tint: negative = greener, positive =
// more magenta, as in Lightroom). The camera answers one question: what multipliers make THAT light
// give R = G = B? camFromXyz (XYZ -> camera RGB) lets us ask it for any light.
//
// No LibRaw and no picture here: plain numbers in, plain numbers out.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

#include "engine/color/color_space.hpp"

namespace color::wb
{
  inline constexpr double kMinKelvin = 2000.0, kMaxKelvin = 25000.0; // the locus formulas below are good to 1667..25000
  inline constexpr double kTintPerUv = 3000.0;                       // Tint 150 = 0.05 off the locus

  struct State
  {
    double kelvin = 6500.0;
    double tint = 0.0;
  };

  // CIE 1931 xy of the Planckian locus (Kim et al. 2002 cubic spline).
  inline Xy planckXy(double t)
  {
    t = std::clamp(t, 1667.0, 25000.0);
    const double t2 = t * t, t3 = t2 * t;
    const double x = t <= 4000.0 ? -0.2661239e9 / t3 - 0.2343589e6 / t2 + 0.8776956e3 / t + 0.179910
                                 : -3.0258469e9 / t3 + 2.1070379e6 / t2 + 0.2226347e3 / t + 0.240390;
    double y;
    if (t <= 2222.0)
      y = -1.1063814 * x * x * x - 1.34811020 * x * x + 2.18555832 * x - 0.20219683;
    else if (t <= 4000.0)
      y = -0.9549476 * x * x * x - 1.37418593 * x * x + 2.09137015 * x - 0.16748867;
    else
      y = 3.0817580 * x * x * x - 5.87338670 * x * x + 3.75112997 * x - 0.37001483;
    return {x, y};
  }

  // CIE 1960 uv: distances on this chart roughly match how different two whites look.
  struct Uv
  {
    double u, v;
  };
  inline Uv uvOf(Xy c)
  {
    const double d = -2.0 * c.x + 12.0 * c.y + 3.0;
    return {4.0 * c.x / d, 6.0 * c.y / d};
  }
  inline Xy xyOf(Uv c)
  {
    const double d = 2.0 * c.u - 8.0 * c.v + 4.0;
    return {3.0 * c.u / d, 2.0 * c.v / d};
  }

  // The direction at right angles to the locus at t, pointing to larger v (greener).
  inline Uv locusNormal(double t)
  {
    const double h = std::max(1.0, t * 1e-3);
    const Uv a = uvOf(planckXy(t - h)), b = uvOf(planckXy(t + h));
    const double n = std::hypot(b.u - a.u, b.v - a.v);
    Uv normal{-(b.v - a.v) / n, (b.u - a.u) / n}; // the tangent turned a quarter
    if (normal.v < 0)
      normal = {-normal.u, -normal.v};
    return normal;
  }

  inline Xy xyOfState(const State &s)
  {
    const double t = std::clamp(s.kelvin, kMinKelvin, kMaxKelvin);
    const Uv l = uvOf(planckXy(t)), n = locusNormal(t);
    const double d = -s.tint / kTintPerUv; // positive Tint = magenta = below the locus
    return xyOf({l.u + n.u * d, l.v + n.v * d});
  }

  // The inverse: the nearest point of the locus to a white, and how far off it that white is.
  inline State stateOfXy(Xy c)
  {
    const Uv p = uvOf(c);
    const auto dist = [&](double lt)
    {
      const Uv l = uvOf(planckXy(std::exp(lt)));
      return std::hypot(p.u - l.u, p.v - l.v);
    };
    double lo = std::log(1700.0), hi = std::log(kMaxKelvin);
    // The distance has one minimum along the locus: shrink the bracket (golden section).
    const double g = 0.3819660112501051;
    double a = lo + g * (hi - lo), b = hi - g * (hi - lo), fa = dist(a), fb = dist(b);
    for (int i = 0; i < 60; ++i)
    {
      if (fa < fb)
      {
        hi = b, b = a, fb = fa, a = lo + g * (hi - lo), fa = dist(a);
      }
      else
      {
        lo = a, a = b, fa = fb, b = hi - g * (hi - lo), fb = dist(b);
      }
    }
    const double t = std::exp(0.5 * (lo + hi));
    const Uv l = uvOf(planckXy(t)), n = locusNormal(t);
    const double off = (p.u - l.u) * n.u + (p.v - l.v) * n.v; // positive = greener
    return {t, -off * kTintPerUv};
  }

  using Mult = std::array<double, 3>; // R, G, B multipliers, green = 1

  // What the camera multiplies by to call this light white.
  inline Mult multOfState(const Mat3 &camFromXyz, const State &s)
  {
    const Xyz white = xyzOf(xyOfState(s));
    const Xyz n = mulVec(camFromXyz, white); // the camera's raw answer to that light
    Mult m{1.0 / n.x, 1.0 / n.y, 1.0 / n.z};
    return {m[0] / m[1], 1.0, m[2] / m[1]};
  }

  // The light a set of multipliers corresponds to (how the as-shot white balance is shown).
  inline State stateOfMult(const Mat3 &camFromXyz, const Mult &m)
  {
    const Xyz n{1.0 / m[0], 1.0 / m[1], 1.0 / m[2]};
    const Xyz xyz = mulVec(inverse(camFromXyz), n);
    const double sum = xyz.x + xyz.y + xyz.z;
    return stateOfXy({xyz.x / sum, xyz.y / sum});
  }
} // namespace color::wb
