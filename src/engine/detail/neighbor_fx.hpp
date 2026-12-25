// Dehaze, Noise Reduction (luminance + color) and Blur, built on the same idea
// as detail_layer.hpp: every effect is a per-pixel formula that reads
// precomputed, cached planes of the SOURCE picture, so it needs no halo rows,
// works the same inside masks, and never recomputes anything while a slider is
// dragged. Read the top of detail_layer.hpp first; this file only adds what is
// different per effect:
//
//  Noise reduction, luminance. Noise is pixel-scale, so it lives in the
//    smallest detail layer (the Sharpness plane: pixel minus a ~1.4 px blur).
//    Instead of adding a share of that detail back (sharpening), take a share
//    away, but only the SMALL part: weight 1 / (1 + (d / T)^2) removes
//    differences near zero (noise) and spares large ones (real edges).
//
//  Noise reduction, color. Color noise is blotchy and low-frequency, so it
//    needs a blur of its own, of the CHROMA channels (R - luma and B - luma;
//    G follows because chroma has zero luma by construction). Each pixel moves
//    toward its blurred chroma, weighted 1 / (1 + (m / T)^2) with m the size
//    of the move, so a genuine color edge (a big move) is left alone.
//
//  Dehaze. Haze veils the picture: I = J t + A (1 - t). The "dark channel
//    prior" says a haze-free picture has some near-black channel in every small
//    patch, so the dark channel of the HAZY picture measures the veil:
//    t = 1 - w * dark / A. That map is smooth, so it is built tiny (about 384
//    px on its long edge: min-pool, erode, blur) and sampled bilinearly. Then
//    J = A + (I - A) / t. Negative values add haze: a flat blend toward a
//    light gray.
//
//  Blur. A blurred copy of the picture in color (a luma-only blur would leave
//    hard color edges). Three fixed strengths are stored at REDUCED resolution
//    (a blur that wide has no fine detail to keep, so memory is tiny) and the
//    slider interpolates between them; 0 is the picture itself.
//
// Source sample types: like detail_layer.hpp, everything here reads the source as RGBA8 or as 16-bit
// RGBA (detail_layer::SrcTraits<S>). An 8-bit source gives exactly the results it always did. A
// 16-bit one is measured at 16-bit precision: luma and chroma are not rounded to levels, and the
// planes and maps keep 1/64 level (Map::fix says how many units per level a map holds).
//
// Like the detail layers, noise reduction and blur are applied as a DELTA
// measured on the source ("blurred minus source"), added to the current pixel,
// so they sit on top of the tone and color sliders instead of undoing them.
//
//  Glow. The source's bright areas, blurred widely, screened onto the pixel.
//
// Order inside apply(): Dehaze (it rescales the pixel, so it goes first), then
// the detail layers, then noise reduction, then blur, then glow.
//
// Slider values are sanitized in gainsFromValues (clamped to their ranges,
// NaN/inf treated as 0), so the per-pixel code only ever sees finite values.
//
// Like detail_layer.hpp this has no UI dependency and is unit-tested alone
// (tests/cases/neighbor_fx.inc).

#pragma once

#include "engine/detail/detail_layer.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <vector>

namespace neighbor_fx
{
namespace dl = detail_layer;

// ---- tuning constants ----
constexpr float kChromaSigmaFrac = 0.0025f; // of the long edge...
constexpr float kChromaSigmaMin = 2.0f;     // ...but never below this (px)
constexpr float kNrLumaTMin = 2.0f;         // luminance NR threshold, levels,
constexpr float kNrLumaTMax = 16.0f;        //   at slider 0 / 100
constexpr float kNrColorT = 20.0f;          // chroma move that gets half weight
constexpr float kNrDetailOctaves = 1.5f;    // Noise Detail +-100 moves the threshold this far
constexpr float kNrContrastGain = 0.8f;     // Noise Contrast 100 at full Noise Reduction
constexpr float kNrContrastLimit = 32.0f;   // soft limit of the band it boosts, levels

constexpr float kHaloLimit = 8.0f;  // Sharpen Detail -100: detail saturates toward this
constexpr float kFineBoost = 1.5f;  // Sharpen Detail +100: faint detail x (1 + this)
constexpr float kFineT = 6.0f;      // ...fading out around this many levels
constexpr float kMaskEdge = 24.0f;  // Sharpen Masking 100: gradient that gets half weight

constexpr int kVeilEdge = 384;           // long edge of the veil map, px
constexpr int kVeilPatch = 3;            // erosion radius on that map (also the radius of its smoothing blur)
constexpr float kDehazeStrength = 0.85f; // "omega": how much of the veil to remove
constexpr float kDehazeMinT = 0.25f;     // transmission floor (limits blow-up)
constexpr float kLightMin = 180.0f;      // estimated airlight is clamped to
                                         //   [kLightMin, 255]
constexpr float kHazeAdd = 0.6f;         // negative Dehaze: blend at -100
constexpr float kHazeLight = 235.0f;     // ...toward this gray

constexpr float kBlurSigmaFrac[3] = {0.004f, 0.012f, 0.035f}; // x long edge
constexpr float kBlurSigmaMin = 1.5f;
constexpr float kBlurTargetSigma = 2.5f; // sigma, in reduced px, of the stored blur

constexpr float kGlowSigmaFrac = 0.015f; // of the long edge
constexpr float kGlowFrom = 150.0f;      // luma (levels) where a pixel starts to glow...
constexpr float kGlowFull = 230.0f;      // ...and where it glows fully
constexpr float kGlowStrength = 1.5f;    // Glow 100: the spread light x this

// ---- a small multi-channel map (reduced resolution) ----
// Values are stored * fix (16 for an 8-bit source, 64 for a 16-bit one), like detail_layer::Plane.
struct Map
{
  int w = 0, h = 0, ch = 1;
  float scale = 1.0f; // reduced px per source px (1 / reduction factor)
  float aux = 0.0f;   // Veil: the estimated airlight A
  float fix = 16.0f;  // plane units per level: a value / fix is in levels
  std::vector<uint16_t> v;
};
using MapPtr = std::shared_ptr<const Map>;

inline size_t byteSize(const dl::Plane &p) { return p.size() * sizeof(uint16_t); }
inline size_t byteSize(const Map &m) { return m.v.size() * sizeof(uint16_t); }

// Same idea as detail_layer::Cache, for any plane type: keyed on the picture
// (its serial, Image16::serial(), and its size) and a kind number, LRU with a byte cap, built
// outside the lock, never caches a cancelled build. Serial 0 = no identity: built, never stored.
template <class T>
class Store
{
public:
  using Ptr = std::shared_ptr<const T>;
  Store(size_t maxBytes, size_t maxEntries)
      : maxBytes_(maxBytes), maxEntries_(maxEntries) {}

  // `build` returns a std::shared_ptr<T>, or null when cancelled. It captures the source
  // pixels itself (8-bit or 16-bit); the store only needs the picture's identity.
  template <class Build>
  Ptr get(uint64_t serial, int w, int h, int kind, Build &&build)
  {
    const bool storable = serial != 0;
    if (storable)
    {
      std::lock_guard<std::mutex> lock(m_);
      if (Entry *e = find(serial, w, h, kind))
      {
        e->used = ++tick_;
        return e->v;
      }
    }
    std::shared_ptr<T> made = build();
    if (!made || !storable)
      return made;
    std::lock_guard<std::mutex> lock(m_);
    if (Entry *e = find(serial, w, h, kind))
    {
      e->used = ++tick_;
      return e->v;
    }
    bytes_ += byteSize(*made);
    entries_.push_back(Entry{serial, w, h, kind, made, ++tick_});
    evict();
    return made;
  }
  void clear()
  {
    std::lock_guard<std::mutex> lock(m_);
    entries_.clear();
    bytes_ = 0;
  }
  size_t size() const
  {
    std::lock_guard<std::mutex> lock(m_);
    return entries_.size();
  }

private:
  struct Entry
  {
    uint64_t serial;
    int w, h, kind;
    Ptr v;
    uint64_t used;
  };
  Entry *find(uint64_t serial, int w, int h, int kind)
  {
    for (Entry &e : entries_)
      if (e.serial == serial && e.w == w && e.h == h && e.kind == kind)
        return &e;
    return nullptr;
  }
  void evict()
  {
    while (entries_.size() > 1 &&
           (bytes_ > maxBytes_ || entries_.size() > maxEntries_))
    {
      size_t oldest = 0;
      for (size_t i = 1; i < entries_.size(); ++i)
        if (entries_[i].used < entries_[oldest].used)
          oldest = i;
      if (oldest == entries_.size() - 1)
        break;
      bytes_ -= byteSize(*entries_[oldest].v);
      entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(oldest));
    }
  }
  mutable std::mutex m_;
  std::vector<Entry> entries_;
  size_t bytes_ = 0;
  uint64_t tick_ = 0;
  size_t maxBytes_, maxEntries_;
};

// Note: with detail_layer's own cache (384 MB) these add up to a worst case of
// about 700 MB of cached planes on very large pictures.
inline Store<dl::Plane> &chromaStore()
{
  static Store<dl::Plane> s(256u * 1024u * 1024u, 6); // full-size planes
  return s;
}
inline Store<Map> &mapStore()
{
  static Store<Map> s(64u * 1024u * 1024u, 40); // reduced-size maps
  return s;
}
inline Store<dl::Plane> &sharpenStore() // fine, wide and edge planes (full size)
{
  static Store<dl::Plane> s(256u * 1024u * 1024u, 6);
  return s;
}
inline void clearCaches()
{
  sharpenStore().clear();
  dl::cache().clear();
  chromaStore().clear();
  mapStore().clear();
}

// ---- blur helpers ----

// Box radius whose 3-pass blur approximates a Gaussian of `sigma` (see
// detail_layer::boxRadius for the derivation).
inline int boxRadiusForSigma(float sigma)
{
  const float width = std::sqrt(4.0f * sigma * sigma + 1.0f);
  const int r = static_cast<int>(std::lround((width - 1.0f) * 0.5f));
  return std::clamp(r, 1, dl::kMaxBoxRadius);
}

// 3 box passes each way, in place. False = cancelled.
inline bool blurPlane(dl::Plane &p, size_t W, size_t H, int r,
                      const std::atomic<uint64_t> *latest, uint64_t gen)
{
  const float inv = 1.0f / static_cast<float>(2 * r + 1);
  std::vector<uint16_t> pad(W + 2 * static_cast<size_t>(r));
  for (int pass = 0; pass < 3; ++pass)
    for (size_t y = 0; y < H; ++y)
    {
      if ((y & 15) == 0 && dl::cancelled(latest, gen))
        return false;
      dl::hboxRow(p.data() + y * W, W, r, pad.data(), inv);
    }
  dl::Plane tmp(W * H);
  std::vector<uint32_t> col(W);
  for (int pass = 0; pass < 3; ++pass)
  {
    if (!dl::vbox(p.data(), tmp.data(), W, H, r, col.data(), inv, latest, gen))
      return false;
    p.swap(tmp);
  }
  return true;
}

// ---- chroma planes (color noise reduction) ----

inline float chromaSigma(int w, int h)
{
  return std::max(kChromaSigmaMin,
                  kChromaSigmaFrac * static_cast<float>(std::max(w, h)));
}

// which: 0 = blurred (R - luma), 1 = blurred (B - luma). Stored as
// (chroma + 255) * fix so the signed value fits an unsigned plane.
template <class S>
inline bool buildChroma(const S *rgba, int w, int h, int which,
                        dl::Plane &out, const std::atomic<uint64_t> *latest,
                        uint64_t gen)
{
  using T = dl::SrcTraits<S>;
  const size_t W = static_cast<size_t>(w), H = static_cast<size_t>(h);
  out.resize(W * H);
  for (size_t y = 0; y < H; ++y)
  {
    const S *s = rgba + y * W * 4;
    uint16_t *o = out.data() + y * W;
    for (size_t x = 0; x < W; ++x)
    {
      float cr, cb;
      T::chroma(s + x * 4, &cr, &cb);
      const float c = which == 0 ? cr : cb;
      o[x] = static_cast<uint16_t>((c + 255.0f) * T::kFix + 0.5f);
    }
  }
  return blurPlane(out, W, H, boxRadiusForSigma(chromaSigma(w, h)), latest, gen);
}

// ---- sharpening planes (Radius, Masking; Radius's wide plane also serves Noise Contrast) ----
//
// Sharpness reads the luma minus a box blur (detail_layer::Sharpness). Radius does not change
// that blur, which would mean rebuilding it on every slider step: it blends it with one of two
// fixed neighbors, a finer and a wider blur, so dragging only changes a weight.

// 3x3 binomial [1 2 1] blur of the luma, edges clamped: finer than the smallest box blur.
template <class S>
inline bool buildFine(const S *rgba, int w, int h, dl::Plane &out,
                      const std::atomic<uint64_t> *latest, uint64_t gen)
{
  using T = dl::SrcTraits<S>;
  const size_t W = static_cast<size_t>(w), H = static_cast<size_t>(h);
  dl::Plane luma(W * H);
  for (size_t i = 0; i < W * H; ++i)
    luma[i] = static_cast<uint16_t>(T::lumaFix(rgba + i * 4) + 0.5f);
  out.resize(W * H);
  for (size_t y = 0; y < H; ++y)
  {
    if ((y & 15) == 0 && dl::cancelled(latest, gen))
      return false;
    const uint16_t *m = luma.data() + y * W;
    const uint16_t *u = y > 0 ? m - W : m;
    const uint16_t *d = y + 1 < H ? m + W : m;
    for (size_t x = 0; x < W; ++x)
    {
      const size_t l = x > 0 ? x - 1 : 0, r = x + 1 < W ? x + 1 : x;
      const uint32_t sum = u[l] + 2u * u[x] + u[r] + 2u * (m[l] + 2u * m[x] + m[r]) +
                           d[l] + 2u * d[x] + d[r];
      out[y * W + x] = static_cast<uint16_t>((sum + 8u) / 16u);
    }
  }
  return true;
}

inline int wideRadius(int w, int h)
{
  return std::min(2 * dl::boxRadius(dl::Sharpness, w, h) + 1, dl::kMaxBoxRadius);
}

// Where the edges are: |dx| + |dy| of the Sharpness blur (so single noisy pixels hardly
// count), then smoothed so the weight does not flicker from pixel to pixel.
inline bool buildEdge(const dl::Plane &base, int w, int h, dl::Plane &out,
                      const std::atomic<uint64_t> *latest, uint64_t gen)
{
  const int r = dl::boxRadius(dl::Sharpness, w, h);
  out.resize(base.size());
  for (int y = 0; y < h; ++y)
  {
    if ((y & 15) == 0 && dl::cancelled(latest, gen))
      return false;
    const size_t row = static_cast<size_t>(y) * w;
    const size_t up = static_cast<size_t>(std::max(0, y - r)) * w;
    const size_t down = static_cast<size_t>(std::min(h - 1, y + r)) * w;
    for (int x = 0; x < w; ++x)
    {
      const int dx = int(base[row + std::min(w - 1, x + r)]) - int(base[row + std::max(0, x - r)]);
      const int dy = int(base[down + x]) - int(base[up + x]);
      out[row + x] = static_cast<uint16_t>(std::min(std::abs(dx) + std::abs(dy), 65535));
    }
  }
  return blurPlane(out, static_cast<size_t>(w), static_cast<size_t>(h), r, latest, gen);
}

// ---- veil map (dehaze) ----

// Min filter, radius r, edges clamped, separable; on a small map (here always plane units, uint16_t).
template <class V>
inline void erode(std::vector<V> &m, int w, int h, int r)
{
  std::vector<V> tmp(m.size());
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      V v = std::numeric_limits<V>::max();
      for (int k = -r; k <= r; ++k)
        v = std::min(v, m[static_cast<size_t>(y) * w + std::clamp(x + k, 0, w - 1)]);
      tmp[static_cast<size_t>(y) * w + x] = v;
    }
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      V v = std::numeric_limits<V>::max();
      for (int k = -r; k <= r; ++k)
        v = std::min(v, tmp[static_cast<size_t>(std::clamp(y + k, 0, h - 1)) * w + x]);
      m[static_cast<size_t>(y) * w + x] = v;
    }
}

template <class S>
inline std::shared_ptr<Map> buildVeil(const S *rgba, int w, int h,
                                      const std::atomic<uint64_t> *latest,
                                      uint64_t gen)
{
  using T = dl::SrcTraits<S>;
  const int f = std::max(
      1, static_cast<int>(std::ceil(static_cast<float>(std::max(w, h)) /
                                    static_cast<float>(kVeilEdge))));
  const int vw = (w + f - 1) / f, vh = (h + f - 1) / f;
  // 1. Dark channel, min-pooled to the small size: smallest of R, G, B over
  //    each f x f block. Held in plane units (level * fix): the conversion is monotone, so the
  //    minimum of the converted values is the converted minimum.
  std::vector<uint16_t> dark(static_cast<size_t>(vw) * vh, std::numeric_limits<uint16_t>::max());
  for (int y = 0; y < h; ++y)
  {
    if ((y & 31) == 0 && dl::cancelled(latest, gen))
      return nullptr;
    const S *s = rgba + static_cast<size_t>(y) * w * 4;
    uint16_t *row = dark.data() + static_cast<size_t>(y / f) * vw;
    int cx = 0, run = 0;
    for (int x = 0; x < w; ++x)
    {
      const S *p = s + static_cast<size_t>(x) * 4;
      const uint16_t m = T::darkFix(std::min({p[0], p[1], p[2]}));
      if (m < row[cx])
        row[cx] = m;
      if (++run == f)
      {
        run = 0;
        ++cx;
      }
    }
  }
  // 2. Patch minimum (erosion): the "dark channel" proper.
  erode(dark, vw, vh, kVeilPatch);
  // 3. Airlight: the brightest dark channel. A hazy scene has a region (sky,
  //    distance) where it is close to the light itself.
  float A = 0.0f;
  for (uint16_t d : dark)
    A = std::max(A, static_cast<float>(d) * T::kInvFix);
  A = std::clamp(A, kLightMin, 255.0f);
  // 4. Smooth it into a transmission-ready veil (precision: * fix).
  auto m = std::make_shared<Map>();
  m->w = vw;
  m->h = vh;
  m->ch = 1;
  m->scale = 1.0f / static_cast<float>(f);
  m->aux = A;
  m->fix = T::kFix;
  m->v = std::move(dark);
  if (!blurPlane(m->v, static_cast<size_t>(vw), static_cast<size_t>(vh),
                 kVeilPatch, latest, gen))
    return nullptr;
  return m;
}

// ---- blurred copy (blur) ----

// level 0..2: a color blur of sigma kBlurSigmaFrac[level] * long edge, stored
// at reduced size (box average, then a small blur at that size).
template <class S>
inline std::shared_ptr<Map> buildBlurLevel(const S *rgba, int w, int h,
                                           int level,
                                           const std::atomic<uint64_t> *latest,
                                           uint64_t gen)
{
  using T = dl::SrcTraits<S>;
  const float sigma = std::max(
      kBlurSigmaMin, kBlurSigmaFrac[level] * static_cast<float>(std::max(w, h)));
  const int f = std::max(1, static_cast<int>(std::lround(sigma / kBlurTargetSigma)));
  const int rw = (w + f - 1) / f, rh = (h + f - 1) / f;
  const size_t n = static_cast<size_t>(rw) * rh;
  std::array<dl::Plane, 3> ch;
  for (auto &p : ch)
    p.resize(n);
  for (int ry = 0; ry < rh; ++ry)
  {
    if ((ry & 7) == 0 && dl::cancelled(latest, gen))
      return nullptr;
    const int y0 = ry * f, y1 = std::min(h, y0 + f);
    for (int rx = 0; rx < rw; ++rx)
    {
      const int x0 = rx * f, x1 = std::min(w, x0 + f);
      uint64_t sum[3] = {0, 0, 0};
      for (int y = y0; y < y1; ++y)
      {
        const S *p = rgba + (static_cast<size_t>(y) * w + x0) * 4;
        for (int x = x0; x < x1; ++x, p += 4)
        {
          sum[0] += p[0];
          sum[1] += p[1];
          sum[2] += p[2];
        }
      }
      const uint32_t cnt = static_cast<uint32_t>((y1 - y0) * (x1 - x0));
      for (int c = 0; c < 3; ++c) // 64-bit sums: sum * fix would overflow 32 bits for big blocks
        ch[static_cast<size_t>(c)][static_cast<size_t>(ry) * rw + rx] =
            T::fixFromSum(sum[c], cnt);
    }
  }
  const int r = boxRadiusForSigma(std::max(0.8f, sigma / static_cast<float>(f)));
  for (auto &p : ch)
    if (!blurPlane(p, static_cast<size_t>(rw), static_cast<size_t>(rh), r, latest, gen))
      return nullptr;
  auto m = std::make_shared<Map>();
  m->w = rw;
  m->h = rh;
  m->ch = 3;
  m->scale = 1.0f / static_cast<float>(f);
  m->fix = T::kFix;
  m->v.resize(n * 3);
  for (size_t i = 0; i < n; ++i)
    for (size_t c = 0; c < 3; ++c)
      m->v[i * 3 + c] = ch[c][i];
  return m;
}

// ---- bright pass (glow) ----

// The picture's bright areas only (by luma), reduced and blurred widely.
template <class S>
inline std::shared_ptr<Map> buildGlow(const S *rgba, int w, int h,
                                      const std::atomic<uint64_t> *latest, uint64_t gen)
{
  using T = dl::SrcTraits<S>;
  const float sigma = std::max(kBlurSigmaMin, kGlowSigmaFrac * static_cast<float>(std::max(w, h)));
  const int f = std::max(1, static_cast<int>(std::lround(sigma / kBlurTargetSigma)));
  const int rw = (w + f - 1) / f, rh = (h + f - 1) / f;
  const size_t n = static_cast<size_t>(rw) * rh;
  std::array<dl::Plane, 3> ch;
  for (auto &p : ch)
    p.resize(n);
  for (int ry = 0; ry < rh; ++ry)
  {
    if ((ry & 7) == 0 && dl::cancelled(latest, gen))
      return nullptr;
    const int y0 = ry * f, y1 = std::min(h, y0 + f);
    for (int rx = 0; rx < rw; ++rx)
    {
      const int x0 = rx * f, x1 = std::min(w, x0 + f);
      float sum[3] = {0, 0, 0};
      for (int y = y0; y < y1; ++y)
      {
        const S *p = rgba + (static_cast<size_t>(y) * w + x0) * 4;
        for (int x = x0; x < x1; ++x, p += 4)
        {
          float k = (T::lumaFix(p) * T::kInvFix - kGlowFrom) * (1.0f / (kGlowFull - kGlowFrom));
          k = k < 0.0f ? 0.0f : (k > 1.0f ? 1.0f : k);
          k = k * k * (3.0f - 2.0f * k);
          for (int c = 0; c < 3; ++c)
            sum[c] += T::level(p[c]) * k;
        }
      }
      const float scale = T::kFix / static_cast<float>((y1 - y0) * (x1 - x0));
      for (int c = 0; c < 3; ++c)
        ch[static_cast<size_t>(c)][static_cast<size_t>(ry) * rw + rx] =
            static_cast<uint16_t>(sum[c] * scale + 0.5f);
    }
  }
  const int r = boxRadiusForSigma(std::max(0.8f, sigma / static_cast<float>(f)));
  for (auto &p : ch)
    if (!blurPlane(p, static_cast<size_t>(rw), static_cast<size_t>(rh), r, latest, gen))
      return nullptr;
  auto m = std::make_shared<Map>();
  m->w = rw;
  m->h = rh;
  m->ch = 3;
  m->scale = 1.0f / static_cast<float>(f);
  m->fix = T::kFix;
  m->v.resize(n * 3);
  for (size_t i = 0; i < n; ++i)
    for (size_t c = 0; c < 3; ++c)
      m->v[i * 3 + c] = ch[c][i];
  return m;
}

// Bilinear sample of a map at SOURCE pixel (x, y); `out` gets `ch` values
// in the map's own plane units (still * m.fix: 16 for an 8-bit source, 64 for a 16-bit one).
// Coordinates are clamped to the map.
inline void sampleMap(const Map &m, int x, int y, float *out)
{
  float fx = (static_cast<float>(x) + 0.5f) * m.scale - 0.5f;
  float fy = (static_cast<float>(y) + 0.5f) * m.scale - 0.5f;
  const float mx = static_cast<float>(m.w - 1), my = static_cast<float>(m.h - 1);
  fx = fx < 0.0f ? 0.0f : (fx > mx ? mx : fx);
  fy = fy < 0.0f ? 0.0f : (fy > my ? my : fy);
  const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy);
  const int x1 = x0 + 1 < m.w ? x0 + 1 : x0, y1 = y0 + 1 < m.h ? y0 + 1 : y0;
  const float tx = fx - static_cast<float>(x0), ty = fy - static_cast<float>(y0);
  const int ch = m.ch;
  const uint16_t *a = m.v.data() + (static_cast<size_t>(y0) * m.w + x0) * ch;
  const uint16_t *b = m.v.data() + (static_cast<size_t>(y0) * m.w + x1) * ch;
  const uint16_t *c = m.v.data() + (static_cast<size_t>(y1) * m.w + x0) * ch;
  const uint16_t *d = m.v.data() + (static_cast<size_t>(y1) * m.w + x1) * ch;
  for (int k = 0; k < ch; ++k)
  {
    const float top = static_cast<float>(a[k]) + (static_cast<float>(b[k]) - static_cast<float>(a[k])) * tx;
    const float bot = static_cast<float>(c[k]) + (static_cast<float>(d[k]) - static_cast<float>(c[k])) * tx;
    out[k] = top + (bot - top) * ty;
  }
}

// ---- slider values -> gains ----

struct Gains
{
  dl::Gains detail;     // Texture / Clarity / Sharpness
  float dehaze = 0.0f;  // -1 (add haze) .. +1 (remove haze)
  float nrLuma = 0.0f;  // 0..1
  float nrColor = 0.0f; // 0..1
  float blur = 0.0f;    // 0..1
  float glow = 0.0f;    // 0..1
  // These only shape Sharpness and Noise Reduction, so any() ignores them.
  float shRadius = 0.0f;   // -1 (finer) .. +1 (wider)
  float shDetail = 0.0f;   // -1 (hold back halos) .. +1 (bring up faint texture)
  float shMasking = 0.0f;  // 0..1
  float nrDetail = 0.0f;   // -1 .. +1
  float nrContrast = 0.0f; // 0..1
  bool sharpenShaped() const
  {
    return detail.g[dl::Sharpness] != 0.0f &&
           (shRadius != 0.0f || shDetail != 0.0f || shMasking != 0.0f);
  }
  bool any() const
  {
    return detail.any() || dehaze != 0.0f || nrLuma != 0.0f ||
           nrColor != 0.0f || blur != 0.0f || glow != 0.0f;
  }

  // Which blur levels this setting reads: position 0..3 along
  // [source, level0, level1, level2]; returns a bitmask over levels 0..2.
  unsigned blurLevels() const
  {
    if (blur <= 0.0f)
      return 0;
    const float pos = std::min(blur, 1.0f) * 3.0f;
    const int seg = std::min(static_cast<int>(pos), 2);
    return seg == 0 ? 1u : (seg == 1 ? 3u : 6u);
  }

  // Bits: 0..2 the luma detail planes (Texture, Clarity, Sharpness; noise
  // reduction reads Sharpness's), 3 chroma planes, 4 veil, 5..7 blur levels,
  // 8 fine, 9 wide, 10 edge, 11 glow.
  uint32_t need() const
  {
    uint32_t n = detail.need();
    if (nrLuma > 0.0f)
      n |= 1u << dl::Sharpness;
    if (nrColor > 0.0f)
      n |= 1u << 3;
    if (dehaze > 0.0f)
      n |= 1u << 4;
    n |= blurLevels() << 5;
    if (glow > 0.0f)
      n |= 1u << 11;
    if (sharpenShaped())
    {
      if (shRadius < 0.0f)
        n |= 1u << 8;
      if (shRadius > 0.0f)
        n |= 1u << 9;
      if (shMasking > 0.0f)
        n |= 1u << 10;
    }
    if (nrLuma > 0.0f && nrContrast > 0.0f)
      n |= 1u << 9;
    return n;
  }
  bool operator==(const Gains &) const = default;
};

// UI values: texture / clarity / dehaze in -100..100, the rest 0..100. Each is
// clamped to its range and NaN/inf count as 0 (untouched), so every gain is
// finite: a NaN would otherwise turn into a NaN pixel and an undefined cast.
inline Gains gainsFromValues(float texture, float clarity, float sharpness,
                             float dehaze = 0.0f, float noiseLuma = 0.0f,
                             float noiseColor = 0.0f, float blur = 0.0f,
                             float sharpenRadius = 0.0f, float sharpenDetail = 0.0f,
                             float sharpenMasking = 0.0f, float noiseDetail = 0.0f,
                             float noiseContrast = 0.0f, float glow = 0.0f)
{
  auto sane = [](float v, float lo, float hi)
  { return std::isfinite(v) ? std::clamp(v, lo, hi) : 0.0f; };
  Gains g;
  g.detail = dl::gainsFromValues(texture, clarity, sharpness);
  g.dehaze = sane(dehaze, -100.0f, 100.0f) / 100.0f;
  g.nrLuma = sane(noiseLuma, 0.0f, 100.0f) / 100.0f;
  g.nrColor = sane(noiseColor, 0.0f, 100.0f) / 100.0f;
  g.blur = sane(blur, 0.0f, 100.0f) / 100.0f;
  g.glow = sane(glow, 0.0f, 100.0f) / 100.0f;
  g.shRadius = sane(sharpenRadius, -100.0f, 100.0f) / 100.0f;
  g.shDetail = sane(sharpenDetail, -100.0f, 100.0f) / 100.0f;
  g.shMasking = sane(sharpenMasking, 0.0f, 100.0f) / 100.0f;
  g.nrDetail = sane(noiseDetail, -100.0f, 100.0f) / 100.0f;
  g.nrContrast = sane(noiseContrast, 0.0f, 100.0f) / 100.0f;
  return g;
}

// ---- the planes one render uses ----

struct Planes
{
  dl::Planes luma;
  dl::Cache::PlanePtr chroma[2];
  MapPtr veil;
  MapPtr blur[3];
  MapPtr glow;
  dl::Cache::PlanePtr fine, wide, edge;
};

// Fetches (or builds, the first time) what `need` asks for, from the RGBA8 or the 16-bit source
// (`rgba`), which is identified by `serial` (Image16::serial()).
// False = cancelled. (No pixels or a non-positive size means nothing to do: true, planes null.)
template <class S>
inline bool acquireT(Planes &out, const S *rgba, uint64_t serial, int w, int h,
                     uint32_t need, const std::atomic<uint64_t> *latest,
                     uint64_t gen)
{
  if (!rgba || w <= 0 || h <= 0)
    return true;
  if (!dl::acquire(out.luma, rgba, serial, w, h, need & 7u, latest, gen))
    return false;
  if (need & (1u << 3))
    for (int k = 0; k < 2; ++k)
    {
      out.chroma[k] = chromaStore().get(
          serial, w, h, 10 + k,
          [&]() -> std::shared_ptr<dl::Plane>
          {
            auto p = std::make_shared<dl::Plane>();
            return buildChroma(rgba, w, h, k, *p, latest, gen) ? p : nullptr;
          });
      if (!out.chroma[k])
        return false;
    }
  if (need & (1u << 4))
  {
    out.veil = mapStore().get(serial, w, h, 20,
                              [&]() -> std::shared_ptr<Map>
                              { return buildVeil(rgba, w, h, latest, gen); });
    if (!out.veil)
      return false;
  }
  for (int k = 0; k < 3; ++k)
    if (need & (1u << (5 + k)))
    {
      out.blur[k] = mapStore().get(
          serial, w, h, 30 + k,
          [&]() -> std::shared_ptr<Map>
          { return buildBlurLevel(rgba, w, h, k, latest, gen); });
      if (!out.blur[k])
        return false;
    }
  if (need & (1u << 11))
  {
    out.glow = mapStore().get(serial, w, h, 50,
                              [&]() -> std::shared_ptr<Map>
                              { return buildGlow(rgba, w, h, latest, gen); });
    if (!out.glow)
      return false;
  }
  auto sharpenPlane = [&](dl::Cache::PlanePtr &dst, int kind, auto &&fill)
  {
    dst = sharpenStore().get(serial, w, h, kind,
                             [&]() -> std::shared_ptr<dl::Plane>
                             {
                               auto p = std::make_shared<dl::Plane>();
                               return fill(*p) ? p : nullptr;
                             });
    return dst != nullptr;
  };
  if ((need & (1u << 8)) && !sharpenPlane(out.fine, 40, [&](dl::Plane &p)
                                          { return buildFine(rgba, w, h, p, latest, gen); }))
    return false;
  if ((need & (1u << 9)) && !sharpenPlane(out.wide, 41, [&](dl::Plane &p)
                                          { return dl::blurLumaT<S>(rgba, w, h, wideRadius(w, h), p, latest, gen); }))
    return false;
  // (The edge map is made from the Sharpness plane, which every Masking render also needs.)
  if ((need & (1u << 10)) && out.luma.p[dl::Sharpness] &&
      !sharpenPlane(out.edge, 42, [&](dl::Plane &p)
                    { return buildEdge(*out.luma.p[dl::Sharpness], w, h, p, latest, gen); }))
    return false;
  return true;
}
// The 8-bit one is a plain function (a null pointer still finds it); the 16-bit one is its twin.
inline bool acquire(Planes &out, const uint8_t *rgba, uint64_t serial, int w, int h, uint32_t need,
                    const std::atomic<uint64_t> *latest, uint64_t gen)
{
  return acquireT<uint8_t>(out, rgba, serial, w, h, need, latest, gen);
}
inline bool acquire(Planes &out, const uint16_t *rgba, uint64_t serial, int w, int h, uint32_t need,
                    const std::atomic<uint64_t> *latest, uint64_t gen)
{
  return acquireT<uint16_t>(out, rgba, serial, w, h, need, latest, gen);
}

// ---- applying ----

// Rounds and clamps to a byte: the same rule as toU8Clamped in pixel_math.hpp
// (NaN -> 0, +/-inf saturate, halfway rounds up), written without std:: calls
// for the same Debug-build reason as the other per-pixel loops.
inline uint8_t toU8(float v)
{
  if (!(v >= 0.0f)) // also true for NaN
    return 0;
  if (v > 255.0f)
    return 255;
  return static_cast<uint8_t>(v + 0.5f);
}

// Stores one channel of a finished pixel: a byte is rounded and clamped (toU8); a float is
// clamped to 0..255 (NaN -> 0) and NOT rounded, so the float pipeline keeps the precision
// between passes and rounds once at the end. `Dst` below is the destination's sample type.
inline void put(uint8_t *d, float v) { *d = toU8(v); }
inline void put(float *d, float v)
{
  *d = !(v >= 0.0f) ? 0.0f : (v > 255.0f ? 255.0f : v);
}

// True when plane `p` covers pixels [first, first + count).
inline bool covers(const dl::Plane *p, size_t first, size_t count)
{
  return p && first <= p->size() && count <= p->size() - first;
}

// Steps through consecutive pixels of a picture W wide, keeping (x, y).
// W must be positive.
struct Walker
{
  int W, x, y;
  Walker(size_t first, int width)
      : W(width), x(static_cast<int>(first % static_cast<size_t>(width))),
        y(static_cast<int>(first / static_cast<size_t>(width))) {}
  void next()
  {
    if (++x == W)
    {
      x = 0;
      ++y;
    }
  }
};

template <class Dst>
inline void dehazePass(const Map *veil, float amount, Dst *dst,
                       size_t count, size_t first, int W)
{
  if (amount < 0.0f)
  { // add haze: a flat blend toward light gray; needs no map
    const float h = kHazeAdd * -amount;
    for (size_t i = 0; i < count; ++i)
      for (int c = 0; c < 3; ++c)
      {
        const float v = static_cast<float>(dst[i * 4 + c]);
        put(&dst[i * 4 + c], v + (kHazeLight - v) * h);
      }
    return;
  }
  if (!veil)
    return;
  const float omega = kDehazeStrength * amount;
  const float A = veil->aux, invA = 1.0f / A;
  const float invFix = 1.0f / veil->fix;
  Walker wk(first, W);
  for (size_t i = 0; i < count; ++i, wk.next())
  {
    float d;
    sampleMap(*veil, wk.x, wk.y, &d);
    float t = 1.0f - omega * (d * invFix) * invA;
    t = t < kDehazeMinT ? kDehazeMinT : (t > 1.0f ? 1.0f : t);
    const float invT = 1.0f / t;
    for (int c = 0; c < 3; ++c)
    {
      const float v = static_cast<float>(dst[i * 4 + c]);
      put(&dst[i * 4 + c], A + (v - A) * invT);
    }
  }
}

// Sharpness with Radius, Detail and / or Masking moved. (With all three at 0 the render uses
// detail_layer::addPixels, as it always did.) A missing plane skips what needs it.
template <class Dst, class S>
inline void sharpenPass(const Planes &pl, const Gains &g, const S *src,
                        Dst *dst, size_t count, size_t first)
{
  using Tr = dl::SrcTraits<S>;
  const dl::Plane *base = pl.luma.p[dl::Sharpness].get();
  if (!covers(base, first, count))
    return;
  const dl::Plane *other = g.shRadius < 0.0f ? pl.fine.get() : pl.wide.get();
  const float mix = covers(other, first, count) ? std::fabs(g.shRadius) : 0.0f;
  const uint16_t *b = base->data() + first;
  const uint16_t *o2 = mix > 0.0f ? other->data() + first : nullptr;
  const bool masked = g.shMasking > 0.0f && covers(pl.edge.get(), first, count);
  const uint16_t *e = masked ? pl.edge->data() + first : nullptr;
  const float invT = masked ? 1.0f / (kMaskEdge * g.shMasking) : 0.0f;
  const float halo = g.shDetail < 0.0f ? -g.shDetail / kHaloLimit : 0.0f;
  const float fine = g.shDetail > 0.0f ? g.shDetail * kFineBoost : 0.0f;
  const float invFineT2 = 1.0f / (kFineT * kFineT);
  for (size_t i = 0; i < count; ++i)
  {
    float blurred = static_cast<float>(b[i]);
    if (o2)
      blurred += (static_cast<float>(o2[i]) - blurred) * mix;
    float d = (Tr::lumaFix(src + i * 4) - blurred) * Tr::kInvFix;
    if (halo > 0.0f)
      d = d / (1.0f + (d < 0.0f ? -d : d) * halo);
    else if (fine > 0.0f)
      d *= 1.0f + fine / (1.0f + d * d * invFineT2);
    float k = g.detail.g[dl::Sharpness] * d;
    if (e)
    {
      const float r = static_cast<float>(e[i]) * Tr::kInvFix * invT;
      const float r4 = r * r * r * r;
      k *= r4 / (1.0f + r4);
    }
    Dst *o = dst + i * 4;
    for (int c = 0; c < 3; ++c)
      put(&o[c], static_cast<float>(o[c]) + k);
  }
}

template <class Dst, class S>
inline void nrLumaPass(const Planes &pl, const Gains &g, const S *src,
                       Dst *dst, size_t count, size_t first)
{
  const dl::Plane *sharp = pl.luma.p[dl::Sharpness].get();
  const float s = g.nrLuma;
  using Tr = dl::SrcTraits<S>;
  if (!covers(sharp, first, count))
    return;
  const uint16_t *b = sharp->data() + first;
  float T = kNrLumaTMin + (kNrLumaTMax - kNrLumaTMin) * s;
  if (g.nrDetail != 0.0f)
    T *= std::exp2(-g.nrDetail * kNrDetailOctaves);
  // Noise Contrast: the band between the fine blur and the wide one, one size up from the
  // noise that is being removed.
  const bool contrast = g.nrContrast > 0.0f && covers(pl.wide.get(), first, count);
  const uint16_t *wide = contrast ? pl.wide->data() + first : nullptr;
  const float cGain = g.nrContrast * s * kNrContrastGain;
  const float invT2 = 1.0f / (T * T);
  for (size_t i = 0; i < count; ++i)
  {
    const S *p = src + i * 4;
    const float d = (Tr::lumaFix(p) - static_cast<float>(b[i])) * Tr::kInvFix;
    float k = -s * d / (1.0f + d * d * invT2);
    if (wide)
    {
      const float m = (static_cast<float>(b[i]) - static_cast<float>(wide[i])) * Tr::kInvFix;
      k += cGain * m / (1.0f + (m < 0.0f ? -m : m) * (1.0f / kNrContrastLimit));
    }
    Dst *o = dst + i * 4;
    put(&o[0], static_cast<float>(o[0]) + k);
    put(&o[1], static_cast<float>(o[1]) + k);
    put(&o[2], static_cast<float>(o[2]) + k);
  }
}

template <class Dst, class S>
inline void nrColorPass(const dl::Plane *cr, const dl::Plane *cb, float s,
                        const S *src, Dst *dst, size_t count,
                        size_t first)
{
  using Tr = dl::SrcTraits<S>;
  if (!covers(cr, first, count) || !covers(cb, first, count))
    return;
  const uint16_t *br = cr->data() + first;
  const uint16_t *bb = cb->data() + first;
  const float invT2 = 1.0f / (kNrColorT * kNrColorT);
  const float wR = static_cast<float>(dl::kLumaR);
  const float wB = static_cast<float>(dl::kLumaB);
  const float invWG = 1.0f / static_cast<float>(dl::kLumaG);
  for (size_t i = 0; i < count; ++i)
  {
    const S *p = src + i * 4;
    float pr, pb; // this pixel's R - luma and B - luma, in levels
    Tr::chroma(p, &pr, &pb);
    // Move toward the blurred chroma. dg follows from dr and db because the
    // luma weights of the three chroma moves must sum to zero.
    const float dr = static_cast<float>(br[i]) * Tr::kInvFix - 255.0f - pr;
    const float db = static_cast<float>(bb[i]) * Tr::kInvFix - 255.0f - pb;
    const float dg = -(wR * dr + wB * db) * invWG;
    const float w = s / (1.0f + (dr * dr + db * db + dg * dg) * invT2);
    Dst *o = dst + i * 4;
    put(&o[0], static_cast<float>(o[0]) + w * dr);
    put(&o[1], static_cast<float>(o[1]) + w * dg);
    put(&o[2], static_cast<float>(o[2]) + w * db);
  }
}

template <class Dst, class S>
inline void blurPass(const MapPtr *levels, float amount, const S *src,
                     Dst *dst, size_t count, size_t first, int W)
{
  using Tr = dl::SrcTraits<S>;
  const float pos = std::min(amount, 1.0f) * 3.0f;
  const int seg = std::min(static_cast<int>(pos), 2);
  const float t = pos - static_cast<float>(seg);
  const Map *lo = seg == 0 ? nullptr : levels[seg - 1].get(); // null = the source itself
  const Map *hi = levels[seg].get();
  if (!hi || (seg > 0 && !lo))
    return;
  const float fix = hi->fix, invFix = 1.0f / fix; // the maps' own units (16 or 64 per level)
  Walker wk(first, W);
  for (size_t i = 0; i < count; ++i, wk.next())
  {
    float a[3], b[3];
    sampleMap(*hi, wk.x, wk.y, b);
    const S *p = src + i * 4;
    if (lo)
      sampleMap(*lo, wk.x, wk.y, a);
    else
      for (int c = 0; c < 3; ++c)
        a[c] = Tr::level(p[c]) * fix;
    Dst *o = dst + i * 4;
    for (int c = 0; c < 3; ++c)
    {
      const float blurred = (a[c] + (b[c] - a[c]) * t) * invFix;
      put(&o[c], static_cast<float>(o[c]) + (blurred - Tr::level(p[c])));
    }
  }
}

// Screen blend of the spread light onto the pixel: it only brightens, and white stays white.
template <class Dst>
inline void glowPass(const Map *glow, float amount, Dst *dst, size_t count, size_t first, int W)
{
  if (!glow)
    return;
  const float k = amount * kGlowStrength / glow->fix;
  Walker wk(first, W);
  for (size_t i = 0; i < count; ++i, wk.next())
  {
    float light[3];
    sampleMap(*glow, wk.x, wk.y, light);
    Dst *o = dst + i * 4;
    for (int c = 0; c < 3; ++c)
    {
      float g = light[c] * k;
      if (g > 255.0f)
        g = 255.0f;
      const float v = static_cast<float>(o[c]);
      put(&o[c], v + g * (255.0f - v) * (1.0f / 255.0f));
    }
  }
}

// All the neighbor effects for `count` consecutive pixels of `dst` (RGBA8 or float levels,
// alpha untouched). `src` holds the SOURCE pixels for the same positions (RGBA8 or 16-bit: the
// planes in `pl` must have been built from a source of the same type) and `first` is their index
// in the whole picture of width W (which must be positive; otherwise nothing is done). `Dst` is the
// first template parameter so apply<Dst>(...) keeps working; the source type is deduced.
template <class Dst, class S>
inline void apply(const Planes &pl, const Gains &g, const S *src,
                  Dst *dst, size_t count, size_t first, int W)
{
  if (W <= 0)
    return;
  if (g.dehaze != 0.0f)
    dehazePass(pl.veil.get(), g.dehaze, dst, count, first, W);
  if (g.sharpenShaped())
  {
    dl::Gains rest = g.detail; // Texture and Clarity as usual
    rest.g[dl::Sharpness] = 0.0f;
    dl::addPixels(pl.luma, rest, src, dst, count, first);
    sharpenPass(pl, g, src, dst, count, first);
  }
  else
    dl::addPixels(pl.luma, g.detail, src, dst, count, first);
  if (g.nrLuma > 0.0f)
    nrLumaPass(pl, g, src, dst, count, first);
  if (g.nrColor > 0.0f)
    nrColorPass(pl.chroma[0].get(), pl.chroma[1].get(), g.nrColor, src, dst,
                count, first);
  if (g.blur > 0.0f)
    blurPass(pl.blur, g.blur, src, dst, count, first, W);
  if (g.glow > 0.0f)
    glowPass(pl.glow.get(), g.glow, dst, count, first, W);
}

} // namespace neighbor_fx