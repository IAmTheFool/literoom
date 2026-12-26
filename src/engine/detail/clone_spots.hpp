// clone_spots.hpp - Clone and heal spots: copy a soft-edged disk of the picture onto another
// place. Heal keeps the source's detail but takes the color and brightness around the target
// (gradient-domain blending).
//
// Spots are stored against the ORIGINAL picture (like masks), so a rotation or crop never has
// to touch them, and they are applied to it BEFORE the geometry and every adjustment. The
// picture handed in is never modified (the editor's images are replaced, not edited).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "engine/core/image16.hpp"
#include "engine/core/retouch_pixels.hpp"

constexpr std::size_t kMaxCloneSpots = 64;
constexpr float kCloneMinRadius = 0.003f, kCloneMaxRadius = 0.25f; // of the shorter side
constexpr float kCloneDefaultRadius = 0.02f;

struct CloneSpot
{
  float x = 0.5f, y = 0.5f;   // center of the spot being covered, 0..1 of width / height
  float sx = 0.5f, sy = 0.5f; // center of the area copied from
  float radius = kCloneDefaultRadius;
  float feather = 0.5f; // 0 = hard edge, 1 = soft from the center
  float opacity = 1.0f;
  bool heal = false;    // match the surroundings instead of copying as is
  bool operator==(const CloneSpot &) const = default;
};
using CloneList = std::vector<CloneSpot>;

inline CloneSpot cloneSanitize(CloneSpot s)
{
  auto sane = [](float v, float lo, float hi, float def)
  { return std::isfinite(v) ? std::clamp(v, lo, hi) : def; };
  s.x = sane(s.x, 0.0f, 1.0f, 0.5f);
  s.y = sane(s.y, 0.0f, 1.0f, 0.5f);
  s.sx = sane(s.sx, 0.0f, 1.0f, 0.5f);
  s.sy = sane(s.sy, 0.0f, 1.0f, 0.5f);
  s.radius = sane(s.radius, kCloneMinRadius, kCloneMaxRadius, kCloneDefaultRadius);
  s.feather = sane(s.feather, 0.0f, 1.0f, 0.5f);
  s.opacity = sane(s.opacity, 0.0f, 1.0f, 1.0f);
  return s;
}
inline CloneList cloneSanitize(CloneList list)
{
  if (list.size() > kMaxCloneSpots)
    list.resize(kMaxCloneSpots);
  for (CloneSpot &s : list)
    s = cloneSanitize(s);
  return list;
}

namespace clone_detail
{
  enum Cell : uint8_t { kIgnore, kFixed, kFree };
  using Value = std::array<float, 3>;

  // Fills the kFree cells with the smoothest surface that meets the kFixed ones (Laplace's
  // equation). kIgnore cells take no part. Solved half size first, so large spots converge.
  inline void membrane(int w, int h, const std::vector<uint8_t> &kind, std::vector<Value> &v)
  {
    const bool coarsest = std::min(w, h) <= 16;
    if (!coarsest)
    {
      const int cw = (w + 1) / 2, ch = (h + 1) / 2;
      std::vector<uint8_t> ck(static_cast<size_t>(cw) * ch, kIgnore);
      std::vector<Value> cv(ck.size(), Value{});
      std::vector<int> n(ck.size(), 0);
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
          const size_t i = static_cast<size_t>(y) * w + x, j = static_cast<size_t>(y / 2) * cw + x / 2;
          if (kind[i] == kFixed)
          {
            ck[j] = kFixed;
            for (size_t c = 0; c < 3; ++c)
              cv[j][c] += v[i][c];
            ++n[j];
          }
          else if (kind[i] == kFree && ck[j] == kIgnore)
            ck[j] = kFree;
        }
      for (size_t j = 0; j < ck.size(); ++j)
        if (n[j] > 0)
          for (size_t c = 0; c < 3; ++c)
            cv[j][c] /= static_cast<float>(n[j]);
      membrane(cw, ch, ck, cv);
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
          if (kind[static_cast<size_t>(y) * w + x] == kFree)
            v[static_cast<size_t>(y) * w + x] = cv[static_cast<size_t>(y / 2) * cw + x / 2];
    }
    const int sweeps = coarsest ? 120 : 24;
    constexpr float kOver = 1.8f; // successive over-relaxation
    for (int it = 0; it < sweeps; ++it)
      for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
        {
          const size_t i = static_cast<size_t>(y) * w + x;
          if (kind[i] != kFree)
            continue;
          Value sum{};
          int count = 0;
          auto add = [&](size_t j)
          {
            if (kind[j] == kIgnore)
              return;
            for (size_t c = 0; c < 3; ++c)
              sum[c] += v[j][c];
            ++count;
          };
          if (x > 0)
            add(i - 1);
          if (x + 1 < w)
            add(i + 1);
          if (y > 0)
            add(i - w);
          if (y + 1 < h)
            add(i + w);
          if (count == 0)
            continue;
          for (size_t c = 0; c < 3; ++c)
            v[i][c] += kOver * (sum[c] / static_cast<float>(count) - v[i][c]);
        }
  }
} // namespace clone_detail

// `src` itself when there are no spots, else a healed copy. Spots apply in order, so a later
// one can copy what an earlier one painted.
template <class Img>
inline std::shared_ptr<Img> applyCloneSpots(const std::shared_ptr<Img> &src, const CloneList &spots)
{
  using Px = RetouchPixels<Img>;
  if (!src || spots.empty() || src->width <= 0 || src->height <= 0)
    return src;
  auto out = std::make_shared<Img>(*src);
  if constexpr (requires { out->touch(); })
    out->touch(); // a new picture, for anything that caches by serial
  const int W = out->width, H = out->height;
  std::vector<float> patch; // color on the encoded scale; alpha < 0: nothing to copy
  for (const CloneSpot &raw : cloneSanitize(spots))
  {
    const float R = std::max(1.0f, raw.radius * static_cast<float>(std::min(W, H)));
    const float cx = raw.x * W, cy = raw.y * H;
    const int dx = static_cast<int>(std::lround((raw.sx - raw.x) * W));
    const int dy = static_cast<int>(std::lround((raw.sy - raw.y) * H));
    // One pixel wider than the disk on every side: heal reads the ring around it.
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - R)) - 1);
    const int x1 = std::min(W, static_cast<int>(std::ceil(cx + R)) + 2);
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - R)) - 1);
    const int y1 = std::min(H, static_cast<int>(std::ceil(cy + R)) + 2);
    if (x0 >= x1 || y0 >= y1 || (dx == 0 && dy == 0))
      continue;
    const int pw = x1 - x0, ph = y1 - y0;
    // The source patch is taken before writing, so an overlapping source does not smear.
    patch.assign(static_cast<size_t>(pw) * ph * 4, -1.0f);
    auto at = [W](int x, int y) { return (static_cast<size_t>(y) * W + x) * 4; };
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x)
      {
        const int fx = x0 + x + dx, fy = y0 + y + dy;
        if (fx < 0 || fy < 0 || fx >= W || fy >= H)
          continue; // stays -1: not copied
        const size_t from = at(fx, fy), to = (static_cast<size_t>(y) * pw + x) * 4;
        if (!(Px::get(*out, from + 3) > 0.0f))
          continue;
        for (size_t c = 0; c < 3; ++c)
          patch[to + c] = Px::encoded(*out, from + c);
        patch[to + 3] = 1.0f;
      }
    const float feather = std::max(raw.feather, 1.0f / R); // at least one pixel of edge
    // Heal: what to add to the source so it meets the destination at the rim.
    std::vector<clone_detail::Value> shift;
    if (raw.heal)
    {
      std::vector<uint8_t> kind(static_cast<size_t>(pw) * ph, clone_detail::kIgnore);
      shift.assign(kind.size(), clone_detail::Value{});
      for (int y = 0; y < ph; ++y)
        for (int x = 0; x < pw; ++x)
        {
          const size_t i = static_cast<size_t>(y) * pw + x;
          const float *s = patch.data() + i * 4;
          const size_t p = at(x0 + x, y0 + y);
          if (s[3] < 0.0f || !(Px::get(*out, p + 3) > 0.0f))
            continue;
          if (std::hypot(x0 + x + 0.5f - cx, y0 + y + 0.5f - cy) < R)
          {
            kind[i] = clone_detail::kFree;
            continue;
          }
          kind[i] = clone_detail::kFixed;
          for (size_t c = 0; c < 3; ++c)
            shift[i][c] = Px::encoded(*out, p + c) - s[c];
        }
      clone_detail::membrane(pw, ph, kind, shift);
    }
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x)
      {
        const float *s = patch.data() + (static_cast<size_t>(y) * pw + x) * 4;
        if (s[3] < 0.0f)
          continue;
        const float d = std::hypot(x0 + x + 0.5f - cx, y0 + y + 0.5f - cy) / R;
        if (d >= 1.0f)
          continue;
        float w = std::min(1.0f, (1.0f - d) / feather);
        w = w * w * (3.0f - 2.0f * w) * raw.opacity;
        const size_t p = at(x0 + x, y0 + y);
        for (size_t c = 0; c < 3; ++c) // alpha stays the destination's
        {
          float from = s[c];
          if (raw.heal)
            from = std::max(0.0f, from + shift[static_cast<size_t>(y) * pw + x][c]);
          const float was = Px::encoded(*out, p + c);
          Px::setEncoded(*out, p + c, was + (from - was) * w);
        }
      }
  }
  return out;
}

// ---- choosing a source ----

namespace clone_detail
{
  // How badly copying from (dx, dy) pixels away would suit the spot at (cx, cy) with radius R
  // (lower is better). Negative: not usable (the source would leave the picture).
  inline double sourceScore(const Image16 &img, float cx, float cy, float R, float dx, float dy,
                            bool heal)
  {
    const int W = img.width, H = img.height;
    if (cx + dx - R < 0 || cy + dy - R < 0 || cx + dx + R > W || cy + dy + R > H)
      return -1.0;
    auto at = [&](float x, float y) -> const uint16_t *
    {
      if (!(x >= 0 && y >= 0 && x < W && y < H))
        return nullptr;
      const uint16_t *p =
          img.pixels.data() + (static_cast<size_t>(y) * W + static_cast<size_t>(x)) * 4;
      return p[3] == 0 ? nullptr : p;
    };
    constexpr float kTwoPi = 6.28318530717959f;
    // The ring around the target against the ring around the source.
    double sum[3] = {}, sq[3] = {}, srcSum[3] = {}, srcSq[3] = {};
    int n = 0;
    for (float ring : {1.1f, 1.4f})
      for (int i = 0; i < 32; ++i)
      {
        const float a = kTwoPi * i / 32.0f;
        const float x = cx + ring * R * std::cos(a), y = cy + ring * R * std::sin(a);
        const uint16_t *t = at(x, y), *s = at(x + dx, y + dy);
        if (!t || !s)
          continue;
        for (int c = 0; c < 3; ++c)
        {
          const double v = s[c] / 65535.0, d = v - t[c] / 65535.0;
          sum[c] += d;
          sq[c] += d * d;
          srcSum[c] += v;
          srcSq[c] += v * v;
        }
        ++n;
      }
    if (n < 8)
      return -1.0;
    double score = 0.0;
    for (int c = 0; c < 3; ++c) // heal corrects a constant difference, so only the rest counts
      score += heal ? sq[c] / n - (sum[c] / n) * (sum[c] / n) : sq[c] / n;
    // The inside of the source must look like its own surroundings (no other blemish there).
    for (float ring : {0.0f, 0.35f, 0.7f})
      for (int i = 0; i < (ring == 0.0f ? 1 : 12); ++i)
      {
        const float a = kTwoPi * i / 12.0f;
        const uint16_t *s = at(cx + dx + ring * R * std::cos(a), cy + dy + ring * R * std::sin(a));
        if (!s)
          return -1.0;
        for (int c = 0; c < 3; ++c)
        {
          const double mean = srcSum[c] / n;
          const double var = std::max(0.0, srcSq[c] / n - mean * mean);
          const double off = s[c] / 65535.0 - mean;
          score += std::max(0.0, off * off - 4.0 * var) / 25.0; // only clear outliers
        }
      }
    return score;
  }
} // namespace clone_detail

// Sets spot.sx / sy to the nearby area that matches the spot's surroundings best, keeping away
// from the targets of `others` (they are what is being removed). `skipCurrent`: find a different
// one than spot.sx / sy. False (spot untouched): no candidate fits inside the picture.
inline bool findCloneSource(const Image16 &img, CloneSpot &spot, const CloneList &others,
                            bool skipCurrent = false)
{
  const int W = img.width, H = img.height;
  if (W <= 0 || H <= 0)
    return false;
  const float shortSide = static_cast<float>(std::min(W, H));
  const float R = std::max(1.0f, spot.radius * shortSide);
  const float cx = spot.x * W, cy = spot.y * H;
  double best = -1.0;
  float bestDx = 0.0f, bestDy = 0.0f;
  for (float dist : {2.2f, 2.8f, 3.6f, 4.6f, 6.0f, 8.0f})
    for (int i = 0; i < 32; ++i)
    {
      const float a = 6.28318530717959f * i / 32.0f;
      const float dx = std::round(dist * R * std::cos(a)), dy = std::round(dist * R * std::sin(a));
      if (skipCurrent && std::hypot(cx + dx - spot.sx * W, cy + dy - spot.sy * H) < 1.5f * R)
        continue;
      const bool onBlemish = std::any_of(others.begin(), others.end(), [&](const CloneSpot &o)
                                         { return std::hypot(cx + dx - o.x * W, cy + dy - o.y * H) <
                                                  R + o.radius * shortSide; });
      if (onBlemish)
        continue;
      double score = clone_detail::sourceScore(img, cx, cy, R, dx, dy, spot.heal);
      if (score < 0.0)
        continue;
      score += 2e-6 * dist; // among equals, the nearest
      if (best < 0.0 || score < best)
      {
        best = score;
        bestDx = dx;
        bestDy = dy;
      }
    }
  if (best < 0.0)
    return false;
  spot.sx = (cx + bestDx) / W;
  spot.sy = (cy + bestDy) / H;
  return true;
}
