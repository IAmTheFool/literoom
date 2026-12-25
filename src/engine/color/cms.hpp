// cms.hpp - Converts pixels from one RGB color space to another.
// Pure math on float levels, no file formats, no UI, no global state.
//
//   build(from, to)   makes a Transform: decode each channel with `from`'s curve, one 3x3 (from's
//                     linear RGB -> XYZ D50 -> to's linear RGB), clip to 0..1 (per-channel
//                     clip, relative colorimetric), encode each channel with the inverse of `to`'s curve.
//   Transform::apply  runs it on interleaved RGBA float levels (0..255, the pipeline's own numbers) in
//                     place. Alpha is untouched; the result is always inside 0..255 (NaN -> 0).
//   encode(t, y)      the exact inverse of a Transfer (linear 0..1 -> encoded 0..1): what the encode
//                     tables are built from, and the reference the tests compare the tables with.
//
// The curves are tables, built once per Transform:
//   decode  kTableSize entries over w = sqrt(encoded), linearly interpolated;
//   encode  kTableSize entries over u = linear^(1/4).
// Both put more samples near black, where a curve and its inverse bend hardest (x^(1/2.2) has an infinite
// slope at 0). With uniform tables a gamma-1.8 source into a gamma-2.4 target was 0.1 level off in the
// first cell; this way 4096 entries stay inside a 16-bit step everywhere (cases/cms.inc pins it).
// Per channel that is two lerps and three square roots.
//
// Identity: the Transform says `identity` and apply() does nothing at all, so the render stays bit-exact
// with today's, when
//   * both spaces classify as the same well-known space (color::classify: an sRGB profile, whatever
//     rounding its maker used, to an sRGB target). The colorants of real sRGB profiles are printed to 4
//     digits; the 1e-4 that leaves in the matrix's off-diagonal is up to half a level on a saturated
//     color, through the steep sRGB toe. What the Info pane calls sRGB is converted as sRGB; or
//   * converting changes no level by more than kIdentityTolerance (any other pair that is the same).
//
// A gray source (an ICC gray profile) keeps its RGB as it is: the edits may have added color, which a
// gray matrix would throw away, so only the curve is converted (the neutral axis maps to the neutral
// axis). A gray or singular TARGET cannot be converted to: build() returns an identity with ok = false
// and says why.
#pragma once
#include "engine/color/color_space.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

namespace cms
{
  inline constexpr int kTableSize = 4096;
  // The largest change (in 0..255 levels) a conversion may make and still count as no conversion.
  // Rounding a profile's numbers moves levels by tenths; a real change of space by 10 or more.
  inline constexpr double kIdentityTolerance = 0.25;

  // ------------------------------------------------------------------ the inverse curve
  namespace detail
  {
    // An analytic inverse for the curves that have one, or a negative number when there is none (or the
    // parameters make no sense: a damaged profile). The caller checks the answer against decode().
    inline double analyticInverse(const color::Transfer &t, double y)
    {
      using K = color::Transfer::Kind;
      const auto root = [](double v, double g) { return v > 0.0 ? std::pow(v, 1.0 / g) : 0.0; };
      switch (t.kind)
      {
      case K::Linear:
        return y;
      case K::Gamma:
        return t.gamma > 0.0 ? root(y, t.gamma) : -1.0;
      case K::Parametric:
      {
        const double g = t.p[0], a = t.p[1], b = t.p[2], c = t.p[3], d = t.p[4], e = t.p[5], f = t.p[6];
        if (!(g > 0.0))
          return -1.0;
        switch (t.funcType)
        {
        case 0:
          return root(y, g);
        case 1:
          return a != 0.0 ? (root(y, g) - b) / a : -1.0;
        case 2:
          return a != 0.0 ? (root(y - c, g) - b) / a : -1.0;
        case 3:
        {
          const double knee = t.decode(d); // the curve's value where the two pieces meet
          if (y >= knee)
            return a != 0.0 ? (root(y, g) - b) / a : -1.0;
          return c != 0.0 ? y / c : -1.0;
        }
        case 4:
        {
          const double knee = t.decode(d);
          if (y >= knee)
            return a != 0.0 ? (root(y - e, g) - b) / a : -1.0;
          return c != 0.0 ? (y - f) / c : -1.0;
        }
        default:
          return -1.0;
        }
      }
      case K::Table:
        return -1.0;
      }
      return -1.0;
    }
  } // namespace detail

  // Linear 0..1 -> encoded 0..1: the e with t.decode(e) = y. Curves are taken as rising (the ICC reader
  // refuses others); for y below the curve's start the answer is 0, above its end 1.
  inline double encode(const color::Transfer &t, double y)
  {
    if (!(y > 0.0)) // also NaN
      y = 0.0;
    const double lo = t.decode(0.0), hi = t.decode(1.0);
    if (y <= lo)
      return 0.0;
    if (y >= hi)
      return 1.0;
    const double guess = detail::analyticInverse(t, y);
    if (guess >= 0.0 && guess <= 1.0 && std::fabs(t.decode(guess) - y) <= 1e-9 + 1e-7 * y)
      return guess;
    double a = 0.0, b = 1.0; // bisection: decode(a) < y <= decode(b)
    for (int i = 0; i < 52; ++i)
    {
      const double m = 0.5 * (a + b);
      (t.decode(m) < y ? a : b) = m;
    }
    return 0.5 * (a + b);
  }

  // ------------------------------------------------------------------ the transform
  struct Transform
  {
    bool ok = true;        // false: the conversion could not be built (see problem); apply() does nothing
    bool identity = true;  // true: apply() does nothing (no conversion needed, or none possible)
    std::string problem;
    std::array<double, 9> m{1, 0, 0, 0, 1, 0, 0, 0, 1}; // from's linear RGB -> to's linear RGB, row-major
    std::array<std::vector<float>, 3> dec;             // sqrt(encoded) -> linear 0..1
    std::array<std::vector<float>, 3> enc;             // linear^(1/4)   -> encoded level 0..255

    // One pixel's three channels, 0..255 levels in and out. Whatever the input, the output is finite
    // and inside 0..255.
    void convert(float &r, float &g, float &b) const
    {
      constexpr float kLast = static_cast<float>(kTableSize - 1); // both tables have kTableSize entries
      const auto lookup = [](const std::vector<float> &tab, float pos) {
        if (!(pos > 0.0f)) // also NaN
          return tab.front();
        if (pos >= kLast)
          return tab.back();
        const int i = static_cast<int>(pos);
        const float f = pos - static_cast<float>(i);
        return tab[static_cast<size_t>(i)] + (tab[static_cast<size_t>(i) + 1] - tab[static_cast<size_t>(i)]) * f;
      };
      const auto w = [](float level) { // sqrt(level / 255) * kLast, 0 for NaN or below 0
        return level > 0.0f ? std::sqrt(level * (1.0f / 255.0f)) * kLast : 0.0f;
      };
      const float lr = lookup(dec[0], w(r)), lg = lookup(dec[1], w(g)), lb = lookup(dec[2], w(b));
      // In double: out-of-gamut colors cancel to near 0 here, and the target's inverse curve is steep there.
      const double dr = lr, dg = lg, db = lb;
      const double out[3] = {m[0] * dr + m[1] * dg + m[2] * db, m[3] * dr + m[4] * dg + m[5] * db,
                             m[6] * dr + m[7] * dg + m[8] * db};
      float *dst[3] = {&r, &g, &b};
      for (int c = 0; c < 3; ++c)
      {
        double y = out[c];
        y = y > 0.0 ? (y < 1.0 ? y : 1.0) : 0.0; // D4: per-channel clip (NaN -> 0)
        const float v = lookup(enc[static_cast<size_t>(c)], static_cast<float>(std::sqrt(std::sqrt(y)) * kLast));
        *dst[c] = v > 0.0f ? (v < 255.0f ? v : 255.0f) : 0.0f;
      }
    }

    // Would convert() have to clip this color: is it outside the target's gamut? Always false for
    // an identity (nothing is converted, so nothing is lost).
    bool outOfGamut(float r, float g, float b) const
    {
      if (identity)
        return false;
      const float in[3] = {r, g, b};
      double lin[3];
      for (size_t c = 0; c < 3; ++c)
      {
        const float level = in[c] > 0.0f ? (in[c] < 255.0f ? in[c] : 255.0f) : 0.0f;
        const float pos = std::sqrt(level * (1.0f / 255.0f)) * static_cast<float>(kTableSize - 1);
        const size_t i = std::min(static_cast<size_t>(pos), static_cast<size_t>(kTableSize - 2));
        lin[c] = dec[c][i] + (dec[c][i + 1] - dec[c][i]) * (pos - static_cast<float>(i));
      }
      constexpr double kSlack = 0.002; // rounding in the profiles' numbers is not "out of gamut"
      for (size_t row = 0; row < 3; ++row)
      {
        const double v = m[row * 3] * lin[0] + m[row * 3 + 1] * lin[1] + m[row * 3 + 2] * lin[2];
        if (v < -kSlack || v > 1.0 + kSlack)
          return true;
      }
      return false;
    }

    // Interleaved RGBA float levels, n SAMPLES (4 per pixel, as everywhere in the pipeline), in place.
    void apply(float *rgba, size_t n) const
    {
      if (identity)
        return;
      for (size_t i = 0; i + 4 <= n; i += 4)
        convert(rgba[i], rgba[i + 1], rgba[i + 2]);
    }
  };

  namespace detail
  {
    inline std::vector<float> decodeTable(const color::Transfer &t)
    {
      std::vector<float> v(kTableSize);
      for (int i = 0; i < kTableSize; ++i)
      {
        const double w = static_cast<double>(i) / (kTableSize - 1), y = t.decode(w * w);
        v[static_cast<size_t>(i)] = std::isfinite(y) ? static_cast<float>(y) : 0.0f;
      }
      return v;
    }
    inline std::vector<float> encodeTable(const color::Transfer &t)
    {
      std::vector<float> v(kTableSize);
      for (int i = 0; i < kTableSize; ++i)
      {
        const double u = static_cast<double>(i) / (kTableSize - 1), y = u * u * u * u;
        v[static_cast<size_t>(i)] = static_cast<float>(255.0 * encode(t, y));
      }
      return v;
    }
    inline bool sameTransfer(const color::Transfer &a, const color::Transfer &b)
    {
      return a.kind == b.kind && a.gamma == b.gamma && a.funcType == b.funcType && a.p == b.p &&
             a.table == b.table;
    }
    inline bool finiteMatrix(const color::Mat3 &m)
    {
      for (const double v : m)
        if (!std::isfinite(v))
          return false;
      return true;
    }

    // The largest change the transform makes to any level, over all 256 neutrals and a 17^3 grid.
    inline double largestChange(const Transform &t)
    {
      double worst = 0.0;
      const auto probe = [&](float r, float g, float b) {
        float x = r, y = g, z = b;
        t.convert(x, y, z);
        worst = std::max({worst, std::fabs(double(x) - r), std::fabs(double(y) - g), std::fabs(double(z) - b)});
      };
      for (int v = 0; v < 256; ++v)
        probe(float(v), float(v), float(v));
      for (int r = 0; r <= 16; ++r)
        for (int g = 0; g <= 16; ++g)
          for (int b = 0; b <= 16; ++b)
            probe(std::min(255.0f, static_cast<float>(r * 16)), std::min(255.0f, static_cast<float>(g * 16)),
                  std::min(255.0f, static_cast<float>(b * 16)));
      return worst;
    }
  } // namespace detail

  // The conversion from `from` (the picture's space) to `to` (the display or the export).
  inline Transform build(const color::ColorSpace &from, const color::ColorSpace &to)
  {
    Transform t;
    if (to.gray)
    {
      t.ok = false;
      t.problem = "cannot convert to a gray profile";
      return t;
    }
    if (!detail::finiteMatrix(from.toXyz))
    {
      t.ok = false;
      t.problem = "the source's primaries are not usable";
      return t;
    }
    if (!detail::finiteMatrix(to.toXyz) || !(std::fabs(color::det(to.toXyz)) > 1e-9))
    {
      t.ok = false;
      t.problem = "the target's primaries do not span a color space";
      return t;
    }
    if (from.gray == to.gray && from.toXyz == to.toXyz && detail::sameTransfer(from.trc[0], to.trc[0]) &&
        detail::sameTransfer(from.trc[1], to.trc[1]) && detail::sameTransfer(from.trc[2], to.trc[2]))
      return t; // the same space: nothing to do

    // Both the same well-known space: the identity, decided before any table is built.
    const color::Known kf = color::classify(from), kt = color::classify(to);
    if (kf == kt && kf != color::Known::Other && from.gray == to.gray)
      return t;

    // A gray source keeps its RGB (see the top of the file): the matrix is the identity.
    const color::Mat3 m = from.gray ? color::kIdentity : color::mul(color::inverse(to.toXyz), from.toXyz);
    for (size_t i = 0; i < 9; ++i)
      t.m[i] = m[i];
    for (size_t c = 0; c < 3; ++c)
    {
      t.dec[c] = detail::decodeTable(from.trc[c]);
      t.enc[c] = detail::encodeTable(to.trc[c]);
    }
    t.identity = false;
    if (detail::largestChange(t) <= kIdentityTolerance)
    {
      t.identity = true;
      t.m = {1, 0, 0, 0, 1, 0, 0, 0, 1};
      t.dec = {};
      t.enc = {};
    }
    return t;
  }
} // namespace cms
