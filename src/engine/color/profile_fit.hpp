// profile_fit.hpp - learn a camera's base curve from pairs of (scene light, what the camera's own JPEG shows).
//
// Feed it one pair per picture position: `scene` is the linear brightness the RAW holds there (the biggest
// of R, G, B in linear Rec.2020, as PV2's base curve sees it) and `shown` the brightness the camera's JPEG
// gives the same spot (linear, the biggest channel of sRGB). Many pictures, many exposures: the more
// of the tonal range they cover, the better the curve. result() takes the MEDIAN shown value in each
// quarter-stop of scene brightness (robust against local contrast tricks and misaligned edges), makes
// it monotone, smooths it, and thins it to a few knots.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "engine/color/camera_profile.hpp"

namespace camprofile
{
  class CurveFitter
  {
  public:
    static constexpr double kLoStops = -9.0, kHiStops = 4.0, kBin = 0.25;
    static constexpr int kBins = static_cast<int>((kHiStops - kLoStops) / kBin);
    static constexpr size_t kKeep = 20000;     // samples kept per bin (a spread subset when there are more)
    static constexpr size_t kMinPerBin = 200;  // fewer than this and the bin is not trusted

    void add(double scene, double shown)
    {
      if (!(scene > 0) || !(shown >= 0) || !std::isfinite(scene) || !std::isfinite(shown))
        return;
      const double s = std::log2(scene / 0.18);
      if (s < kLoStops || s >= kHiStops)
        return;
      const int b = static_cast<int>((s - kLoStops) / kBin);
      Bin &bin = bins_[static_cast<size_t>(b)];
      ++bin.seen;
      if (bin.v.size() < kKeep)
        bin.v.push_back(static_cast<float>(shown));
      else // a fixed, well-spread replacement order: the same input always gives the same curve
        bin.v[(bin.seen * 2654435761u) % kKeep] = static_cast<float>(shown);
    }

    // False when there is not enough to fit; `why` says what is missing.
    bool result(Profile *out, std::string *why) const
    {
      std::vector<Knot> pts;
      for (int b = 0; b < kBins; ++b)
      {
        const Bin &bin = bins_[static_cast<size_t>(b)];
        if (bin.v.size() < kMinPerBin)
          continue;
        std::vector<float> v = bin.v;
        std::nth_element(v.begin(), v.begin() + static_cast<long>(v.size() / 2), v.end());
        pts.push_back({kLoStops + (b + 0.5) * kBin, static_cast<double>(v[v.size() / 2])});
      }
      if (pts.size() < 10)
      {
        if (why)
          *why = "too little of the tonal range was seen (" + std::to_string(pts.size()) +
                 " bands of 0.25 stop had enough pixels; need 10). Use more pictures, with darker and brighter parts.";
        return false;
      }
      if (pts.back().stops < 2.0)
      {
        if (why)
          *why = "no highlights were seen (the brightest band is only " +
                 std::to_string(pts.back().stops).substr(0, 4) + " stops above gray; need 2). "
                 "Include a picture with bright, unclipped areas.";
        return false;
      }
      for (size_t i = 1; i < pts.size(); ++i) // never down
        pts[i].out = std::max(pts[i].out, pts[i - 1].out);
      std::vector<Knot> sm = pts; // light 3-point smoothing of the median noise, ends kept
      for (size_t i = 1; i + 1 < pts.size(); ++i)
        sm[i].out = 0.25 * pts[i - 1].out + 0.5 * pts[i].out + 0.25 * pts[i + 1].out;
      std::vector<Knot> knots;
      for (size_t i = 0; i < sm.size(); ++i)
        if (i == 0 || i + 1 == sm.size() || i % 2 == 0)
          knots.push_back({sm[i].stops, std::min(1.0, sm[i].out)});
      for (size_t i = 1; i < knots.size(); ++i)
        knots[i].out = std::max(knots[i].out, knots[i - 1].out);
      // the curve is flat above its last knot: if that is not yet white, run it up to nearly 1 over 1.5 stops
      if (knots.back().out < 0.995)
        knots.push_back({knots.back().stops + 1.5, 1.0 - (1.0 - knots.back().out) * 0.3});
      Profile p = *out;
      p.curve = std::move(knots);
      p.baselineExposure = 0; // the curve already contains it
      if (!valid(p, why))
        return false;
      *out = std::move(p);
      return true;
    }

    // The brightness ranges the pictures so far cover well enough to trust, in stops from middle gray, e.g.
    // "-4.5 to -1.0, 0.0 to +1.5". Sensor white is about +2.5. Empty when nothing is covered.
    std::string coverage() const
    {
      std::string out;
      int start = -1;
      const auto close = [&](int endBin)
      {
        char b[64];
        std::snprintf(b, sizeof b, "%s%+.1f to %+.1f", out.empty() ? "" : ", ", kLoStops + start * kBin,
                      kLoStops + (endBin + 1) * kBin);
        out += b;
        start = -1;
      };
      for (int b = 0; b < kBins; ++b)
      {
        const bool ok = bins_[static_cast<size_t>(b)].v.size() >= kMinPerBin;
        if (ok && start < 0)
          start = b;
        if (!ok && start >= 0)
          close(b - 1);
      }
      if (start >= 0)
        close(kBins - 1);
      return out;
    }

    size_t samples() const
    {
      size_t n = 0;
      for (const Bin &b : bins_)
        n += b.seen;
      return n;
    }

  private:
    struct Bin
    {
      std::vector<float> v;
      uint64_t seen = 0;
    };
    Bin bins_[kBins];
  };
} // namespace camprofile
