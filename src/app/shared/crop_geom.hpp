// app/shared/crop_geom.hpp: the crop selection's geometry as free functions
//
// Plain data and arithmetic: no state, no controller, no LiteUI. Every function
// takes the selection and the numbers it needs (picture size, aspect lock,
// hit tolerance, minimum size) and returns or edits a CropSel. EditorController
// owns the tool (when it is active, which picture, the undo step); this header
// owns the rectangle math, so it can be unit-tested without an App.
//
// Coordinates are pixels of the picture being cropped (EditorState::source),
// except where a parameter says screen px.
#pragma once

#include <algorithm> // std::clamp, std::min, std::max
#include <cmath>     // std::abs, std::lround
#include <optional>
#include <string_view>
#include <vector>

// Selection-drag "handle" bitmask: which edges of the selection a drag is
// moving. Two bits (e.g. L|T) = a corner; one bit = an edge; kEdgeMove =
// the whole rectangle.
inline constexpr int kEdgeL = 1, kEdgeR = 2, kEdgeT = 4, kEdgeB = 8;
inline constexpr int kEdgeMove = 16;

// The selection rectangle: left, top, right, bottom (right / bottom exclusive).
struct CropSel {
  float l = 0, t = 0, r = 0, b = 0;
};

// The selection in whole pixels, as stored in a CropRect (x, y, w, h).
struct CropPx {
  int x = 0, y = 0, w = 0, h = 0;
};

// ---- Aspect lock ----

// Width / height the selection is locked to, or 0 for free-form. `preset` is a
// kCropAspects ratio: 0 = free, negative = "same as the picture being cropped"
// (srcW x srcH; 0 when that picture is not known).
inline float cropAspectRatio(float preset, int srcW, int srcH) {
  if (preset >= 0.0f)
    return preset;
  return srcH > 0 ? static_cast<float>(srcW) / static_cast<float>(srcH) : 0.0f;
}

// Shrinks the selection (about its center) to the locked aspect `a`, so it
// always stays inside where it already was. No-op for a free selection (a <= 0)
// or an empty one.
inline void cropFitToAspect(CropSel &c, float a) {
  if (a <= 0.0f)
    return;
  float w = c.r - c.l, h = c.b - c.t;
  if (w <= 0.0f || h <= 0.0f)
    return;
  const float cx = (c.l + c.r) / 2.0f, cy = (c.t + c.b) / 2.0f;
  if (w / h > a)
    w = h * a;
  else
    h = w / a;
  c.l = cx - w / 2.0f;
  c.r = cx + w / 2.0f;
  c.t = cy - h / 2.0f;
  c.b = cy + h / 2.0f;
}

// The selection that starts a fresh crop: the whole w x h picture, fitted to the
// aspect lock `a`.
inline CropSel cropWholePicture(int w, int h, float a) {
  CropSel c{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h)};
  cropFitToAspect(c, a);
  return c;
}

// ---- Custom ratio ----

// Widest and tallest ratio a typed value may ask for (width / height).
inline constexpr float kCropRatioMax = 10.0f;

// A typed aspect ratio: "5:4", "5x4", "5/4" or a plain number ("2.35"), spaces
// allowed around the parts. Width / height, or nothing when it is not a ratio
// between 1:10 and 10:1. (Parsed by hand: the decimal point is always '.',
// whatever the locale.)
inline std::optional<float> parseCropRatio(std::string_view s) {
  size_t i = 0;
  auto spaces = [&] {
    while (i < s.size() && s[i] == ' ')
      ++i;
  };
  auto number = [&]() -> std::optional<double> {
    spaces();
    double v = 0.0, place = 1.0;
    bool any = false, dot = false;
    for (; i < s.size(); ++i) {
      const char c = s[i];
      if (c >= '0' && c <= '9') {
        any = true;
        if (dot)
          v += (c - '0') * (place /= 10.0);
        else
          v = v * 10.0 + (c - '0');
      } else if (c == '.' && !dot)
        dot = true;
      else
        break;
    }
    spaces();
    return any ? std::optional<double>(v) : std::nullopt;
  };

  const auto w = number();
  if (!w)
    return std::nullopt;
  double h = 1.0;
  if (i < s.size() && (s[i] == ':' || s[i] == 'x' || s[i] == 'X' || s[i] == '/')) {
    ++i;
    const auto second = number();
    if (!second)
      return std::nullopt;
    h = *second;
  }
  if (i != s.size() || !(h > 0.0) || !(*w > 0.0))
    return std::nullopt;
  const float r = static_cast<float>(*w / h);
  if (!(r >= 1.0f / kCropRatioMax && r <= kCropRatioMax))
    return std::nullopt;
  return r;
}

// ---- Composition guides ----

enum class CropOverlay { Thirds, Grid, Golden, Diagonal, Center, None };

struct CropLine {
  float x0, y0, x1, y1;
};

// The guide lines drawn inside the selection.
inline std::vector<CropLine> cropGuideLines(const CropSel &c, CropOverlay kind) {
  std::vector<CropLine> out;
  const float w = c.r - c.l, h = c.b - c.t;
  if (w <= 0.0f || h <= 0.0f)
    return out;
  auto at = [&](float f) { // a vertical and a horizontal line at fraction f
    out.push_back({c.l + w * f, c.t, c.l + w * f, c.b});
    out.push_back({c.l, c.t + h * f, c.r, c.t + h * f});
  };
  switch (kind) {
  case CropOverlay::Thirds:
    at(1.0f / 3.0f);
    at(2.0f / 3.0f);
    break;
  case CropOverlay::Grid:
    for (int i = 1; i < 6; ++i)
      at(static_cast<float>(i) / 6.0f);
    break;
  case CropOverlay::Golden:
    at(0.381966f);
    at(0.618034f);
    break;
  case CropOverlay::Diagonal: { // 45 degrees from each corner
    const float d = std::min(w, h);
    out.push_back({c.l, c.t, c.l + d, c.t + d});
    out.push_back({c.r, c.t, c.r - d, c.t + d});
    out.push_back({c.l, c.b, c.l + d, c.b - d});
    out.push_back({c.r, c.b, c.r - d, c.b - d});
    break;
  }
  case CropOverlay::Center:
    at(0.5f);
    break;
  case CropOverlay::None:
    break;
  }
  return out;
}

// ---- Pointer ----

// A canvas-local coordinate (screen px from the picture's corner) as a picture
// pixel, clamped to [0, extent].
inline float cropPointerPx(float local, float zoom, float extent) {
  return std::clamp(local / zoom, 0.0f, extent);
}

// Which part of the selection is under (px, py)? Returns kEdge* bits for a
// handle, kEdgeMove for the interior, 0 for none. `tol` is the grab distance in
// picture px (kCropHitPx / zoom).
inline int cropHitTest(const CropSel &c, float px, float py, float tol) {
  const bool inX = px >= c.l - tol && px <= c.r + tol;
  const bool inY = py >= c.t - tol && py <= c.b + tol;
  int m = 0;
  if (inY) {
    if (std::abs(px - c.l) <= tol)
      m |= kEdgeL;
    else if (std::abs(px - c.r) <= tol)
      m |= kEdgeR;
  }
  if (inX) {
    if (std::abs(py - c.t) <= tol)
      m |= kEdgeT;
    else if (std::abs(py - c.b) <= tol)
      m |= kEdgeB;
  }
  if (m)
    return m;
  if (px > c.l && px < c.r && py > c.t && py < c.b)
    return kEdgeMove;
  return 0;
}

// ---- Drags (W x H is the picture; a is the aspect lock, 0 = free) ----

// Moves the whole selection so the pointer (px, py) keeps its grab offset
// (grabX, grabY from the selection's l / t). The size is kept; the rectangle
// stays inside the picture.
inline void cropMove(CropSel &c, float px, float py, float grabX, float grabY,
                     float W, float H) {
  const float w = c.r - c.l, h = c.b - c.t;
  c.l = std::clamp(px - grabX, 0.0f, W - w);
  c.t = std::clamp(py - grabY, 0.0f, H - h);
  c.r = c.l + w;
  c.b = c.t + h;
}

// Sets the selection to the rectangle spanned by a fixed corner (ax, ay) and
// the pointer, honoring the aspect lock and the picture bounds. Used for both
// "drag out a new selection" and "drag a corner handle".
inline void cropDragCorner(CropSel &c, float ax, float ay, float px, float py,
                           float W, float H, float a) {
  const float sx = px >= ax ? 1.0f : -1.0f;
  const float sy = py >= ay ? 1.0f : -1.0f;
  float w = std::abs(px - ax), h = std::abs(py - ay);
  if (a > 0.0f) {
    w = std::max(w, h * a); // grow to whichever dimension asks for more
    h = w / a;
    const float maxW = sx > 0.0f ? W - ax : ax;
    const float maxH = sy > 0.0f ? H - ay : ay;
    if (w > maxW) {
      w = maxW;
      h = w / a;
    }
    if (h > maxH) {
      h = maxH;
      w = h * a;
    }
  }
  const float x2 = ax + sx * w, y2 = ay + sy * h;
  c.l = std::min(ax, x2);
  c.r = std::max(ax, x2);
  c.t = std::min(ay, y2);
  c.b = std::max(ay, y2);
}

// Drags one edge or corner (`mask`: kEdge* bits) of the existing selection to
// the pointer. `minSz` is the smallest edge the selection may shrink to
// (kCropMinPx; clamped to the picture).
inline void cropResize(CropSel &c, int mask, float px, float py, float W,
                       float H, float a, float minSz) {
  minSz = std::min({minSz, W, H});
  const bool horiz = (mask & (kEdgeL | kEdgeR)) != 0;
  const bool vert = (mask & (kEdgeT | kEdgeB)) != 0;

  if (horiz && vert) { // corner: the opposite corner stays put
    cropDragCorner(c, (mask & kEdgeL) ? c.r : c.l, (mask & kEdgeT) ? c.b : c.t,
                   px, py, W, H, a);
    return;
  }

  if (a <= 0.0f) { // free-form edge
    if (mask & kEdgeL)
      c.l = std::clamp(px, 0.0f, c.r - minSz);
    if (mask & kEdgeR)
      c.r = std::clamp(px, c.l + minSz, W);
    if (mask & kEdgeT)
      c.t = std::clamp(py, 0.0f, c.b - minSz);
    if (mask & kEdgeB)
      c.b = std::clamp(py, c.t + minSz, H);
    return;
  }

  // Aspect-locked edge: the dragged edge sets the primary dimension, and the
  // other dimension follows, centered on where the selection was.
  if (horiz) {
    const float cy = (c.t + c.b) / 2.0f;
    const bool left = (mask & kEdgeL) != 0;
    const float room = left ? c.r : W - c.l;
    const float roomByH = 2.0f * std::min(cy, H - cy) * a;
    float w = left ? c.r - px : px - c.l;
    w = std::clamp(w, minSz, std::max(minSz, std::min(room, roomByH)));
    const float h = w / a;
    if (left)
      c.l = c.r - w;
    else
      c.r = c.l + w;
    c.t = cy - h / 2.0f;
    c.b = cy + h / 2.0f;
  } else {
    const float cx = (c.l + c.r) / 2.0f;
    const bool top = (mask & kEdgeT) != 0;
    const float room = top ? c.b : H - c.t;
    const float roomByW = 2.0f * std::min(cx, W - cx) / a;
    float h = top ? c.b - py : py - c.t;
    h = std::clamp(h, minSz, std::max(minSz, std::min(room, roomByW)));
    const float w = h * a;
    if (top)
      c.t = c.b - h;
    else
      c.b = c.t + h;
    c.l = cx - w / 2.0f;
    c.r = cx + w / 2.0f;
  }
}

// ---- Applying ----

// The selection as a whole-pixel rectangle inside a sw x sh picture (what
// Apply Crop commits, relative to that picture). Empty when there is nothing to
// crop: the selection is under one pixel, or it covers the whole picture.
inline std::optional<CropPx> cropToPixels(const CropSel &c, int sw, int sh) {
  const int x0 = std::clamp(static_cast<int>(std::lround(c.l)), 0, sw);
  const int y0 = std::clamp(static_cast<int>(std::lround(c.t)), 0, sh);
  const int x1 = std::clamp(static_cast<int>(std::lround(c.r)), x0, sw);
  const int y1 = std::clamp(static_cast<int>(std::lround(c.b)), y0, sh);
  const int w = x1 - x0, h = y1 - y0;
  if (w < 1 || h < 1)
    return std::nullopt;
  if (w == sw && h == sh)
    return std::nullopt; // covers everything: nothing to crop
  return CropPx{x0, y0, w, h};
}
