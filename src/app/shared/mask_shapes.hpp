// app/shared/mask_shapes.hpp: radial, linear and rectangle mask geometry on the canvas
#pragma once

#include <algorithm> // std::min, std::max
#include <cmath>     // std::cos, std::sin, std::hypot, std::fabs

#include "app/constants/layout.hpp" // kMaskHitPx
#include "app/state/state.hpp"
#include "engine/mask/mask_brush.hpp" // BrushShape, BrushPt
#include "engine/mask/mask_geom.hpp"   // RadialShape, LinearShape, kMaskMinRadius
#include "engine/mask/mask_rect.hpp"   // RectShape

// ---- Radial mask geometry on the canvas (document pixels) ----
struct MaskGeom {
  float cx, cy; // center
  float rx, ry; // half-axes
  float ang;    // radians, clockwise
  float c, s;   // cos, sin of ang
  float S;      // the shorter document side (radius unit)
};

inline MaskGeom radialGeom(const State &state, const RadialShape &r) {
  MaskGeom g{};
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  g.S = std::min(W, H);
  g.cx = r.cx * W;
  g.cy = r.cy * H;
  g.rx = r.rx * g.S;
  g.ry = r.ry * g.S;
  g.ang = r.angle * (3.14159265358979f / 180.0f);
  g.c = std::cos(g.ang);
  g.s = std::sin(g.ang);
  return g;
}

enum {
  kMaskHitNone = 0,
  kMaskHitBody,
  kMaskHitX,
  kMaskHitY,
  kMaskHitLinEnd,
  kMaskHitLinStart
};

// What is under (px, py)? Handles (only for the selected mask) win over the
// body. The four handles sit on the rotated axes at the ellipse outline.
inline int maskHit(const State &state, const RadialShape &r, float px, float py, bool handles) {
  const MaskGeom g = radialGeom(state, r);
  const float tol = kMaskHitPx / state.editor.view.zoom;
  if (handles) {
    const float hx[2] = {g.cx + g.rx * g.c, g.cx - g.rx * g.c};
    const float hy[2] = {g.cy + g.rx * g.s, g.cy - g.rx * g.s};
    const float vx[2] = {g.cx - g.ry * g.s, g.cx + g.ry * g.s};
    const float vy[2] = {g.cy + g.ry * g.c, g.cy - g.ry * g.c};
    for (int k = 0; k < 2; ++k) {
      if (std::hypot(px - hx[k], py - hy[k]) <= tol)
        return kMaskHitX;
      if (std::hypot(px - vx[k], py - vy[k]) <= tol)
        return kMaskHitY;
    }
  }
  const float dx = px - g.cx, dy = py - g.cy;
  const float u = (dx * g.c + dy * g.s) / g.rx;
  const float v = (-dx * g.s + dy * g.c) / g.ry;
  return (u * u + v * v <= 1.0f) ? kMaskHitBody : kMaskHitNone;
}

// ---- Linear mask geometry on the canvas (document pixels) ----
struct LinGeom {
  float cx, cy; // center
  float ux, uy; // unit direction of fade-out
  float len;    // half length of the ramp
  float ang;    // radians
  float S;      // the shorter document side
  // The weight-1 line's and the weight-0 line's axis points.
  float sx() const { return cx - ux * len; }
  float sy() const { return cy - uy * len; }
  float ex() const { return cx + ux * len; }
  float ey() const { return cy + uy * len; }
};

inline LinGeom linearGeom(const State &state, const LinearShape &l) {
  LinGeom g{};
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  g.S = std::min(W, H);
  g.cx = l.cx * W;
  g.cy = l.cy * H;
  g.len = std::max(l.len, kMaskMinRadius) * g.S;
  g.ang = l.angle * (3.14159265358979f / 180.0f);
  g.ux = std::cos(g.ang);
  g.uy = std::sin(g.ang);
  return g;
}

// Handles (selected mask only) sit where the axis crosses the two lines; the
// body is the band between the lines.
inline int linearHit(const State &state, const LinearShape &l, float px, float py, bool handles) {
  const LinGeom g = linearGeom(state, l);
  const float tol = kMaskHitPx / state.editor.view.zoom;
  if (handles) {
    if (std::hypot(px - g.ex(), py - g.ey()) <= tol)
      return kMaskHitLinEnd;
    if (std::hypot(px - g.sx(), py - g.sy()) <= tol)
      return kMaskHitLinStart;
  }
  const float s = (px - g.cx) * g.ux + (py - g.cy) * g.uy;
  return std::fabs(s) <= g.len ? kMaskHitBody : kMaskHitNone;
}

// ---- Rectangle mask geometry on the canvas (document pixels) ----
// Same layout as the radial mask: a center, half-sizes along the rotated axes,
// and four handles on the axes (here at the middle of each side).
inline MaskGeom rectGeom(const State &state, const RectShape &r) {
  MaskGeom g{};
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  g.S = std::min(W, H);
  g.cx = r.cx * W;
  g.cy = r.cy * H;
  g.rx = std::max(r.rx, kMaskMinRadius) * g.S;
  g.ry = std::max(r.ry, kMaskMinRadius) * g.S;
  g.ang = r.angle * (3.14159265358979f / 180.0f);
  g.c = std::cos(g.ang);
  g.s = std::sin(g.ang);
  return g;
}

// Handles (selected part only) win over the body, which is the rectangle.
inline int rectHit(const State &state, const RectShape &r, float px, float py, bool handles) {
  const MaskGeom g = rectGeom(state, r);
  const float tol = kMaskHitPx / state.editor.view.zoom;
  if (handles) {
    const float hx[2] = {g.cx + g.rx * g.c, g.cx - g.rx * g.c};
    const float hy[2] = {g.cy + g.rx * g.s, g.cy - g.rx * g.s};
    const float vx[2] = {g.cx - g.ry * g.s, g.cx + g.ry * g.s};
    const float vy[2] = {g.cy + g.ry * g.c, g.cy - g.ry * g.c};
    for (int k = 0; k < 2; ++k) {
      if (std::hypot(px - hx[k], py - hy[k]) <= tol)
        return kMaskHitX;
      if (std::hypot(px - vx[k], py - vy[k]) <= tol)
        return kMaskHitY;
    }
  }
  const float dx = px - g.cx, dy = py - g.cy;
  const float u = (dx * g.c + dy * g.s) / g.rx;
  const float v = (-dx * g.s + dy * g.c) / g.ry;
  return (std::fabs(u) <= 1.0f && std::fabs(v) <= 1.0f) ? kMaskHitBody
                                                        : kMaskHitNone;
}

// A brush mask has no body to grab; its "pin" (where its first stroke began)
// is what an unselected brush is picked by.
inline bool brushPinHit(const State &state, const BrushShape &b, float px, float py) {
  if (b.strokes.empty() || b.strokes.front().pts.empty())
    return false;
  const BrushPt &p = b.strokes.front().pts.front();
  const float tol = kMaskHitPx / state.editor.view.zoom;
  return std::hypot(px - p.x * state.editor.docWidth(),
                    py - p.y * state.editor.docHeight()) <= tol;
}
