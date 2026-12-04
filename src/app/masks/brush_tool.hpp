// app/masks/brush_tool.hpp: brush painting, mask press / drag, mask overlay painting
#pragma once

#include <algorithm> // std::min, std::max, std::clamp
#include <array>     // std::array
#include <cmath>     // std::hypot, std::fabs, std::atan2, std::lround
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t
#include <memory>    // std::shared_ptr
#include <optional>  // std::optional, std::nullopt
#include <string>    // std::to_string
#include <utility>   // std::move
#include <variant>   // std::get_if, std::holds_alternative
#include <vector>    // std::vector

#include "liteui.hpp" // CanvasContext, CanvasImage, CanvasGradient, Color

#include "app/constants/layout.hpp" // kMaskHandlePx, kMaskHitPx
#include "app/constants/theme.hpp" // kColorWhite
#include "app/state/state.hpp"
#include "app/masks/polygon_tool.hpp" // polygonBegin, polygonDragTo, polygonBodyHit, polyDocPts
#include "app/masks/mask_shapes.hpp" // MaskGeom, LinGeom, radialGeom, rectGeom, linearGeom,
                               // maskHit, linearHit, rectHit, kMaskHit*
#include "app/masks/masks.hpp" // brushInView, radialInView, linearInView, rectInView,
    // polygonInView, edit*InView, maskToolActive, maskTintColor
#include "engine/core/geometry.hpp"      // GeoFrame
#include "engine/edit/render_params.hpp" // RenderParams, buildMaskPasses
#include "engine/mask/mask.hpp"          // Mask, MaskSet, MaskPart
#include "engine/mask/mask_brush.hpp" // BrushShape, BrushPt, BrushStroke, kBrushMax*, kBrushPointGap
#include "engine/mask/mask_geom.hpp" // RadialShape, LinearShape, kMaskMinRadius, kMaskMaxRadius
#include "engine/mask/mask_object.hpp"   // ObjectShape
#include "engine/mask/mask_polygon.hpp"  // PolygonShape, PolyPt
#include "engine/mask/mask_range.hpp"    // ColorRangeShape
#include "engine/mask/mask_rect.hpp"     // RectShape
#include "engine/render/render_core.hpp" // renderToDisplay

// ---- Brush painting ----
// With a brush part selected, every press on the image starts a stroke and the
// drag extends it; the whole stroke is one undo step (control kMaskCtlBrush,
// closed by maskEndDrag). Points are recorded in document pixels of the
// picture on screen and stored through the GeoFrame.

// A brush mask has no body to grab; its "pin" (where its first stroke began)
// is what an unselected brush is picked by.
inline bool brushPinHit(const BrushShape &b, float px, float py) {
  if (b.strokes.empty() || b.strokes.front().pts.empty())
    return false;
  const BrushPt &p = b.strokes.front().pts.front();
  const float tol = kMaskHitPx / state.editor.zoom;
  return std::hypot(px - p.x * state.editor.docWidth(),
                    py - p.y * state.editor.docHeight()) <= tol;
}

// Defined in app/masks/mask_overlays.hpp. That header includes this one, so the
// function is declared here instead of including it (which would be a cycle).
inline std::shared_ptr<Image16> lumTintBase();

// Color of the picture at (fx, fy) (fractions of the picture on screen) as
// it stands just BEFORE mask `sel`: the same pixels ColorRangeEval sees.
inline std::optional<std::array<float, 3>> samplePreMaskColor(int sel, float fx,
                                                              float fy) {
  const MaskSet &ms = state.editor.adjust.masks();
  const auto base = lumTintBase();
  if (!base || sel < 0 || sel >= static_cast<int>(ms.size()))
    return std::nullopt;
  RenderParams rp = state.editor.adjust.buildRenderParams();
  rp.film = {}; // the picture BEFORE the mask: no Vignette / Grain (they run
                // after the masks)
  rp.masks = buildMaskPasses(MaskSet(ms.begin(), ms.begin() + sel),
                             state.editor.adjust.geoFrame());
  const auto pre = renderToDisplay(*base, rp);
  const int x =
      std::clamp(static_cast<int>(fx * pre->width), 0, pre->width - 1);
  const int y =
      std::clamp(static_cast<int>(fy * pre->height), 0, pre->height - 1);
  // Average a 5x5 patch so one noisy pixel doesn't pick the color.
  float sum[3] = {0, 0, 0};
  int n = 0;
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx) {
      const int xx = std::clamp(x + dx, 0, pre->width - 1);
      const int yy = std::clamp(y + dy, 0, pre->height - 1);
      const uint8_t *p =
          &pre->pixels[(static_cast<size_t>(yy) * pre->width + xx) * 4];
      for (int c = 0; c < 3; ++c)
        sum[c] += p[c];
      ++n;
    }
  return std::array<float, 3>{sum[0] / (255.0f * n), sum[1] / (255.0f * n),
                              sum[2] / (255.0f * n)};
}

// Red tint showing the mask's weight (1 = solid, 0 = clear) over the picture.
inline void paintRadialTint(CanvasContext &ctx, const RadialShape &r,
                            bool invert) {
  const MaskGeom g = radialGeom(r);
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  const float inner = r.innerFrac();
  const Color on = maskTintColor(120), off = maskTintColor(0);
  ctx.save();
  ctx.beginPath();
  ctx.rect(0, 0, W, H);
  ctx.clip();
  // Unit-circle gradient under the ellipse's own transform.
  ctx.translate(g.cx, g.cy);
  ctx.rotate(g.ang);
  ctx.scale(g.rx, g.ry);
  CanvasGradient grad = CanvasGradient::radial(0, 0, 0, 0, 0, 1);
  grad.addColorStop(0.0f, invert ? off : on);
  grad.addColorStop(inner, invert ? off : on);
  grad.addColorStop(1.0f, invert ? on : off);
  ctx.setFillGradient(grad);
  const float R = (W + H) / std::min(g.rx, g.ry) + 2.0f; // covers the document
  ctx.fillRect(-R, -R, 2.0f * R, 2.0f * R);
  ctx.restore();
}

// Outline of one radial mask; the selected one also gets its feather ring
// and handles.
inline void paintRadialOutline(CanvasContext &ctx, const RadialShape &r,
                               bool selected) {
  const MaskGeom g = radialGeom(r);
  const float px = 1.0f / state.editor.zoom; // one screen pixel, in image units
  constexpr float kTwoPi = 6.28318530717959f;

  ctx.beginPath();
  ctx.ellipse(g.cx, g.cy, g.rx, g.ry, g.ang, 0.0f, kTwoPi);
  ctx.setStrokeColor(Color{0, 0, 0, selected ? uint8_t{150} : uint8_t{90}});
  ctx.setLineWidth(px * 3.0f);
  ctx.stroke();
  ctx.setStrokeColor(
      Color{255, 255, 255, selected ? uint8_t{255} : uint8_t{140}});
  ctx.setLineWidth(px * (selected ? 1.5f : 1.0f));
  ctx.stroke();
  if (!selected)
    return;

  // Where the feather begins (skipped when it would sit on the outline or
  // collapse into the center).
  const float inner = r.innerFrac();
  if (r.feather > 0.02f && inner > 0.02f) {
    ctx.beginPath();
    ctx.ellipse(g.cx, g.cy, g.rx * inner, g.ry * inner, g.ang, 0.0f, kTwoPi);
    ctx.setLineDash({4.0f * px, 4.0f * px});
    ctx.setStrokeColor(Color{255, 255, 255, 170});
    ctx.setLineWidth(px);
    ctx.stroke();
    ctx.setLineDash({});
  }

  // Four square handles on the axes, and a ring at the center.
  const float hs = kMaskHandlePx * px;
  const float hx[4] = {g.cx + g.rx * g.c, g.cx - g.rx * g.c, g.cx - g.ry * g.s,
                       g.cx + g.ry * g.s};
  const float hy[4] = {g.cy + g.rx * g.s, g.cy - g.rx * g.s, g.cy + g.ry * g.c,
                       g.cy - g.ry * g.c};
  ctx.setFillColor(kColorWhite);
  ctx.setStrokeColor(Color{60, 60, 60, 255});
  ctx.setLineWidth(px);
  for (int k = 0; k < 4; ++k) {
    ctx.fillRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
    ctx.strokeRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
  }
  ctx.beginPath();
  ctx.arc(g.cx, g.cy, hs * 0.55f, 0.0f, kTwoPi);
  ctx.setFillColor(Color{255, 255, 255, 60});
  ctx.fill();
  ctx.setStrokeColor(kColorWhite);
  ctx.setLineWidth(px * 1.5f);
  ctx.stroke();
}

// Outline of one rectangle mask; the selected one also gets its feather
// rectangle, handles (middle of each side) and a ring at the center.
inline void paintRectOutline(CanvasContext &ctx, const RectShape &r,
                             bool selected) {
  const MaskGeom g = rectGeom(r);
  const float px = 1.0f / state.editor.zoom; // one screen pixel, in image units
  constexpr float kTwoPi = 6.28318530717959f;
  // The rectangle `k` times the half-sizes, as a closed path.
  const auto path = [&](float k) {
    const float ax = g.rx * k * g.c, ay = g.rx * k * g.s;  // along rx
    const float bx = -g.ry * k * g.s, by = g.ry * k * g.c; // along ry
    ctx.beginPath();
    ctx.moveTo(g.cx - ax - bx, g.cy - ay - by);
    ctx.lineTo(g.cx + ax - bx, g.cy + ay - by);
    ctx.lineTo(g.cx + ax + bx, g.cy + ay + by);
    ctx.lineTo(g.cx - ax + bx, g.cy - ay + by);
    ctx.closePath();
  };
  path(1.0f);
  ctx.setStrokeColor(Color{0, 0, 0, selected ? uint8_t{150} : uint8_t{90}});
  ctx.setLineWidth(px * 3.0f);
  ctx.stroke();
  ctx.setStrokeColor(
      Color{255, 255, 255, selected ? uint8_t{255} : uint8_t{140}});
  ctx.setLineWidth(px * (selected ? 1.5f : 1.0f));
  ctx.stroke();
  if (!selected)
    return;

  // Where the feather begins (skipped when it sits on the outline or
  // collapses).
  const float inner = r.innerFrac();
  if (r.feather > 0.02f && inner > 0.02f) {
    path(inner);
    ctx.setLineDash({4.0f * px, 4.0f * px});
    ctx.setStrokeColor(Color{255, 255, 255, 170});
    ctx.setLineWidth(px);
    ctx.stroke();
    ctx.setLineDash({});
  }

  // Four square handles on the axes, and a ring at the center.
  const float hs = kMaskHandlePx * px;
  const float hx[4] = {g.cx + g.rx * g.c, g.cx - g.rx * g.c, g.cx - g.ry * g.s,
                       g.cx + g.ry * g.s};
  const float hy[4] = {g.cy + g.rx * g.s, g.cy - g.rx * g.s, g.cy + g.ry * g.c,
                       g.cy - g.ry * g.c};
  ctx.setFillColor(kColorWhite);
  ctx.setStrokeColor(Color{60, 60, 60, 255});
  ctx.setLineWidth(px);
  for (int k = 0; k < 4; ++k) {
    ctx.fillRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
    ctx.strokeRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
  }
  ctx.beginPath();
  ctx.arc(g.cx, g.cy, hs * 0.55f, 0.0f, kTwoPi);
  ctx.setFillColor(Color{255, 255, 255, 60});
  ctx.fill();
  ctx.setStrokeColor(kColorWhite);
  ctx.setLineWidth(px * 1.5f);
  ctx.stroke();
}

// Outline of one polygon mask. The outline is closed once it has three
// points; the selected one also shows a square handle on every vertex (the
// first one filled, so the start of a lasso is easy to see).
inline void paintPolygonOutline(CanvasContext &ctx, const PolygonShape &view,
                                bool selected) {
  if (view.pts.empty())
    return;
  const std::vector<PolyPt> dp = polyDocPts(view);
  const float px = 1.0f / state.editor.zoom; // one screen pixel, in image units
  const auto path = [&] {
    ctx.beginPath();
    ctx.moveTo(dp[0].x, dp[0].y);
    for (size_t i = 1; i < dp.size(); ++i)
      ctx.lineTo(dp[i].x, dp[i].y);
    if (dp.size() >= 3)
      ctx.closePath();
  };
  if (dp.size() >= 2) {
    path();
    ctx.setStrokeColor(Color{0, 0, 0, selected ? uint8_t{150} : uint8_t{90}});
    ctx.setLineWidth(px * 3.0f);
    ctx.stroke();
    ctx.setStrokeColor(
        Color{255, 255, 255, selected ? uint8_t{255} : uint8_t{140}});
    ctx.setLineWidth(px * (selected ? 1.5f : 1.0f));
    ctx.stroke();
  }
  if (!selected)
    return;
  const float hs = kMaskHandlePx * px * 0.8f;
  ctx.setStrokeColor(Color{60, 60, 60, 255});
  ctx.setLineWidth(px);
  for (size_t i = 0; i < dp.size(); ++i) {
    ctx.setFillColor(i == 0 ? Color{255, 210, 60, 255} : kColorWhite);
    ctx.fillRect(dp[i].x - hs / 2.0f, dp[i].y - hs / 2.0f, hs, hs);
    ctx.strokeRect(dp[i].x - hs / 2.0f, dp[i].y - hs / 2.0f, hs, hs);
  }
}

// Red tint of a linear mask: a gradient along the axis from the weight-1 line
// to the weight-0 line, with stops sampled from the same smoothstep the
// renderer uses (the gradient itself is piecewise linear).
inline void paintLinearTint(CanvasContext &ctx, const LinearShape &l,
                            bool invert) {
  const LinGeom g = linearGeom(l);
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  const auto alphaAt = [invert](float t) -> Color {
    float w = 1.0f - t * t * (3.0f - 2.0f * t);
    if (invert)
      w = 1.0f - w;
    return maskTintColor(static_cast<uint8_t>(std::lround(120.0f * w)));
  };
  CanvasGradient grad = CanvasGradient::linear(g.sx(), g.sy(), g.ex(), g.ey());
  constexpr int kStops = 8;
  for (int k = 0; k <= kStops; ++k) {
    const float t = static_cast<float>(k) / kStops;
    grad.addColorStop(t, alphaAt(t));
  }
  ctx.save();
  ctx.setFillGradient(grad);
  ctx.fillRect(0, 0, W, H); // the gradient pads beyond both lines
  ctx.restore();
}

// Outline of one linear mask: the two lines of the ramp; the selected one
// also gets the center line, the axis with an arrowhead, and its handles.
inline void paintLinearOutline(CanvasContext &ctx, const LinearShape &l,
                               bool selected) {
  const LinGeom g = linearGeom(l);
  const float px = 1.0f / state.editor.zoom; // one screen pixel, in image units
  constexpr float kTwoPi = 6.28318530717959f;
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  const float R = W + H;             // long enough to cross the document
  const float vx = -g.uy, vy = g.ux; // along the lines
  const auto line = [&](float ax, float ay) {
    ctx.beginPath();
    ctx.moveTo(ax - vx * R, ay - vy * R);
    ctx.lineTo(ax + vx * R, ay + vy * R);
  };
  const auto strokeTwice = [&](float wOuter, float wInner, uint8_t a1,
                               uint8_t a2) {
    ctx.setStrokeColor(Color{0, 0, 0, a1});
    ctx.setLineWidth(px * wOuter);
    ctx.stroke();
    ctx.setStrokeColor(Color{255, 255, 255, a2});
    ctx.setLineWidth(px * wInner);
    ctx.stroke();
  };

  // The lines are clipped to the picture; handles are drawn outside the clip.
  ctx.save();
  ctx.beginPath();
  ctx.rect(0, 0, W, H);
  ctx.clip();
  const uint8_t a1 = selected ? uint8_t{150} : uint8_t{90};
  const uint8_t a2 = selected ? uint8_t{255} : uint8_t{140};
  line(g.sx(), g.sy());
  strokeTwice(3.0f, selected ? 1.5f : 1.0f, a1, a2);
  line(g.ex(), g.ey());
  strokeTwice(3.0f, selected ? 1.5f : 1.0f, a1, a2);
  if (selected) {
    line(g.cx, g.cy); // the 50% line
    ctx.setLineDash({4.0f * px, 4.0f * px});
    ctx.setStrokeColor(Color{255, 255, 255, 170});
    ctx.setLineWidth(px);
    ctx.stroke();
    ctx.setLineDash({});
  }
  ctx.restore();
  if (!selected)
    return;

  // The axis between the handles, with an arrowhead showing the fade-out.
  const float hs = kMaskHandlePx * px;
  ctx.beginPath();
  ctx.moveTo(g.sx(), g.sy());
  ctx.lineTo(g.ex(), g.ey());
  ctx.setStrokeColor(Color{255, 255, 255, 200});
  ctx.setLineWidth(px);
  ctx.stroke();
  ctx.beginPath();
  ctx.moveTo(g.ex() + g.ux * hs * 1.6f, g.ey() + g.uy * hs * 1.6f);
  ctx.lineTo(g.ex() + g.ux * hs * 0.7f + vx * hs * 0.7f,
             g.ey() + g.uy * hs * 0.7f + vy * hs * 0.7f);
  ctx.lineTo(g.ex() + g.ux * hs * 0.7f - vx * hs * 0.7f,
             g.ey() + g.uy * hs * 0.7f - vy * hs * 0.7f);
  ctx.closePath();
  ctx.setFillColor(kColorWhite);
  ctx.fill();

  // Square handles on the two lines, and a ring at the center.
  const float hx[2] = {g.sx(), g.ex()}, hy[2] = {g.sy(), g.ey()};
  ctx.setFillColor(kColorWhite);
  ctx.setStrokeColor(Color{60, 60, 60, 255});
  ctx.setLineWidth(px);
  for (int k = 0; k < 2; ++k) {
    ctx.fillRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
    ctx.strokeRect(hx[k] - hs / 2.0f, hy[k] - hs / 2.0f, hs, hs);
  }
  ctx.beginPath();
  ctx.arc(g.cx, g.cy, hs * 0.55f, 0.0f, kTwoPi);
  ctx.setFillColor(Color{255, 255, 255, 60});
  ctx.fill();
  ctx.setStrokeColor(kColorWhite);
  ctx.setLineWidth(px * 1.5f);
  ctx.stroke();
}
