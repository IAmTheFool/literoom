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
inline std::shared_ptr<Image16> applyCloneSpots(const std::shared_ptr<Image16> &src,
                                                const CloneList &spots)
{
  if (!src || spots.empty() || src->width <= 0 || src->height <= 0)
    return src;
  auto out = std::make_shared<Image16>(*src);
  const int W = out->width, H = out->height;
  std::vector<uint16_t> patch;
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
    patch.assign(static_cast<size_t>(pw) * ph * 4, 0);
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x)
      {
        const int fx = x0 + x + dx, fy = y0 + y + dy;
        if (fx < 0 || fy < 0 || fx >= W || fy >= H)
          continue; // stays alpha 0: not copied
        const uint16_t *s = out->pixels.data() + (static_cast<size_t>(fy) * W + fx) * 4;
        std::copy(s, s + 4, patch.data() + (static_cast<size_t>(y) * pw + x) * 4);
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
          const uint16_t *s = patch.data() + i * 4;
          const uint16_t *p = out->pixels.data() + (static_cast<size_t>(y0 + y) * W + x0 + x) * 4;
          if (s[3] == 0 || p[3] == 0)
            continue;
          if (std::hypot(x0 + x + 0.5f - cx, y0 + y + 0.5f - cy) < R)
          {
            kind[i] = clone_detail::kFree;
            continue;
          }
          kind[i] = clone_detail::kFixed;
          for (size_t c = 0; c < 3; ++c)
            shift[i][c] = static_cast<float>(p[c]) - static_cast<float>(s[c]);
        }
      clone_detail::membrane(pw, ph, kind, shift);
    }
    for (int y = 0; y < ph; ++y)
      for (int x = 0; x < pw; ++x)
      {
        const uint16_t *s = patch.data() + (static_cast<size_t>(y) * pw + x) * 4;
        if (s[3] == 0)
          continue;
        const float d = std::hypot(x0 + x + 0.5f - cx, y0 + y + 0.5f - cy) / R;
        if (d >= 1.0f)
          continue;
        float w = std::min(1.0f, (1.0f - d) / feather);
        w = w * w * (3.0f - 2.0f * w) * raw.opacity;
        uint16_t *p = out->pixels.data() + (static_cast<size_t>(y0 + y) * W + x0 + x) * 4;
        for (int c = 0; c < 3; ++c) // alpha stays the destination's
        {
          float from = static_cast<float>(s[c]);
          if (raw.heal)
            from = std::clamp(from + shift[static_cast<size_t>(y) * pw + x][static_cast<size_t>(c)],
                              0.0f, 65535.0f);
          p[c] = static_cast<uint16_t>(p[c] + (from - p[c]) * w + 0.5f);
        }
      }
  }
  return out;
}
