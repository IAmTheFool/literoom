// pv2_profile.hpp - a camera profile's base curve as the lookup table PV2 uses (plan.md step 6).
#pragma once
#include <cmath>
#include <memory>
#include <vector>

#include "engine/color/camera_profile.hpp"
#include "engine/render/pv2_tone.hpp"

namespace pv2
{
  // Monotone piecewise-cubic (Fritsch-Carlson / PCHIP) through the knots: smooth, and it can never
  // overshoot or go backwards between two knots, which a plain cubic spline can.
  class MonotoneCurve
  {
  public:
    explicit MonotoneCurve(const std::vector<camprofile::Knot> &k) : k_(k), m_(k.size(), 0.0)
    {
      const size_t n = k.size();
      std::vector<double> d(n - 1);
      for (size_t i = 0; i + 1 < n; ++i)
        d[i] = (k[i + 1].out - k[i].out) / (k[i + 1].stops - k[i].stops);
      m_[0] = d[0];
      m_[n - 1] = d[n - 2];
      for (size_t i = 1; i + 1 < n; ++i)
      {
        if (d[i - 1] * d[i] <= 0)
          m_[i] = 0; // a flat spot or a turn: stay level there
        else
        {
          const double h0 = k[i].stops - k[i - 1].stops, h1 = k[i + 1].stops - k[i].stops;
          const double w0 = 2 * h1 + h0, w1 = h1 + 2 * h0;
          m_[i] = (w0 + w1) / (w0 / d[i - 1] + w1 / d[i]); // weighted harmonic mean
        }
      }
      for (size_t i = 0; i + 1 < n; ++i) // keep each slope within 3x the neighbouring chord's
      {
        if (d[i] == 0)
          m_[i] = m_[i + 1] = 0;
        else
        {
          const double a = m_[i] / d[i], b = m_[i + 1] / d[i], s = a * a + b * b;
          if (s > 9)
          {
            const double t = 3 / std::sqrt(s);
            m_[i] = t * a * d[i];
            m_[i + 1] = t * b * d[i];
          }
        }
      }
    }
    double operator()(double s) const
    {
      if (s <= k_.front().stops)
        return k_.front().out * std::exp2(s - k_.front().stops); // below the first knot: straight in linear light
      if (s >= k_.back().stops)
        return k_.back().out;
      size_t i = 0;
      while (s > k_[i + 1].stops)
        ++i;
      const double h = k_[i + 1].stops - k_[i].stops, t = (s - k_[i].stops) / h, t2 = t * t, t3 = t2 * t;
      return (2 * t3 - 3 * t2 + 1) * k_[i].out + (t3 - 2 * t2 + t) * h * m_[i] + (-2 * t3 + 3 * t2) * k_[i + 1].out +
             (t3 - t2) * h * m_[i + 1];
    }

  private:
    std::vector<camprofile::Knot> k_;
    std::vector<double> m_;
  };

  // null when the profile has no curve.
  inline std::shared_ptr<const BaseCurve> baseCurveOf(const camprofile::Profile &p)
  {
    if (p.curve.size() < 2)
      return nullptr;
    const MonotoneCurve f(p.curve);
    auto base = std::make_shared<BaseCurve>();
    for (int i = 0; i <= kTableSize; ++i)
    {
      const double s = kStopsMin + (kStopsMax - kStopsMin) * i / kTableSize;
      base->gain[i] = static_cast<float>(f(s) / (kMiddleGray * std::exp2(s))); // output / input
    }
    return base;
  }
} // namespace pv2
