// app/masks/mask_overlays.hpp: brush, luminosity and combined mask overlays
#pragma once

#include <algorithm> // std::min, std::max, std::clamp
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t
#include <memory>    // std::shared_ptr, std::weak_ptr, std::make_shared
#include <utility>   // std::move
#include <variant>   // std::holds_alternative, std::get
#include <vector>    // std::vector

#include "liteui.hpp"             // CanvasImage, CanvasContext, Color

#include "app/constants/layout.hpp" // kBrushTintEdge, kCompTintEdge, kLumTintEdge, kMaskHandlePx
#include "app/constants/theme.hpp" // kColorWhite
#include "app/state/state.hpp"
#include "app/masks/brush_tool.hpp"     // paintRadialTint, paintRadialOutline,
                                  // paintLinearTint, paintLinearOutline,
                                  // paintRectOutline, paintPolygonOutline
#include "app/masks/masks.hpp"          // selMask, selPart, selectedPart, selectedIsBrush,
                                  // maskTint, shapeInView, radialInView,
                                  // linearInView, brushInView, rectInView,
                                  // polygonInView
#include "engine/core/geometry.hpp"      // GeoFrame
#include "engine/mask/mask.hpp"          // Mask, MaskSet, MaskPart
#include "engine/mask/mask_brush.hpp"    // BrushShape, BrushEval, BrushPt
#include "engine/mask/mask_object.hpp"   // ObjectShape, ObjectPrompt
#include "engine/mask/mask_range.hpp"    // LuminosityShape, LuminosityEval, ColorRangeShape

// ---- Cached tint bitmaps ----
// The red bitmaps of the brush, luminosity and combined overlays are built by
// MaskController::refreshOverlayCaches() in the prepare stage of pumpFrame()
// (builders: app/shared/mask_tint.hpp) and kept in state.editor.mask. A painter
// only draws what is stored, so painting writes nothing.
inline void paintTintBitmap(const State &state, CanvasContext &ctx,
                            const std::shared_ptr<CanvasImage> &img) {
  if (img)
    ctx.drawImage(*img, 0, 0, state.editor.docWidth(), state.editor.docHeight());
}

// The pin marks where a brush mask's first stroke began (all a brush has
// for an "outline"); the selected one is drawn solid.
inline void paintBrushPin(const State &state, CanvasContext &ctx, const BrushShape &b,
                          bool selected) {
  if (b.strokes.empty() || b.strokes.front().pts.empty())
    return;
  const BrushPt &p = b.strokes.front().pts.front();
  const float px = 1.0f / state.editor.view.zoom; // one screen pixel, in image units
  constexpr float kTwoPi = 6.28318530717959f;
  const float cx = p.x * state.editor.docWidth(), cy = p.y * state.editor.docHeight();
  const float r = kMaskHandlePx * px * 0.55f;
  ctx.beginPath();
  ctx.arc(cx, cy, r, 0.0f, kTwoPi);
  ctx.setFillColor(Color{255, 255, 255, selected ? uint8_t{200} : uint8_t{90}});
  ctx.fill();
  ctx.setStrokeColor(Color{0, 0, 0, selected ? uint8_t{200} : uint8_t{120}});
  ctx.setLineWidth(px * 1.5f);
  ctx.stroke();
}

// The brush's footprint at the pointer while painting: the rim, and where the
// feather begins.
inline void paintBrushCursor(const State &state, CanvasContext &ctx) {
  const MaskUi &u = state.editor.mask;
  const float px = 1.0f / state.editor.view.zoom;
  constexpr float kTwoPi = 6.28318530717959f;
  const float r = u.brushSize * std::min(state.editor.docWidth(), state.editor.docHeight());
  ctx.beginPath();
  ctx.arc(u.curX, u.curY, r, 0.0f, kTwoPi);
  ctx.setStrokeColor(Color{0, 0, 0, 150});
  ctx.setLineWidth(px * 3.0f);
  ctx.stroke();
  ctx.setStrokeColor(kColorWhite);
  ctx.setLineWidth(px * 1.5f);
  ctx.stroke();
  const float inner = std::clamp(1.0f - u.brushFeather, 0.0f, 0.99f);
  if (u.brushFeather > 0.02f && inner > 0.02f) {
    ctx.beginPath();
    ctx.arc(u.curX, u.curY, r * inner, 0.0f, kTwoPi);
    ctx.setLineDash({4.0f * px, 4.0f * px});
    ctx.setStrokeColor(Color{255, 255, 255, 170});
    ctx.setLineWidth(px);
    ctx.stroke();
    ctx.setLineDash({});
  }
}

// (The luminosity and combined overlays draw state.editor.mask.lumTint and
// .compTint through paintTintBitmap; see mask_tint.hpp for how they are built.)

inline void paintSelectedObjectPrompts(const State &state, CanvasContext &ctx) {
  const MaskPart *part = selectedPart(state);
  if (!part || !std::holds_alternative<ObjectShape>(part->shape))
    return;
  const auto &stored = std::get<ObjectShape>(part->shape);
  const auto &pend = state.editor.mask.objPending;
  const std::vector<ObjectPrompt> &src =
      (pend.mask == selMask(state) && pend.part == selPart(state)) ? pend.prompts
                                                         : stored.prompts;
  const GeoFrame f = state.editor.adjust.geoFrame();
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  const float px = 1.0f / state.editor.view.zoom;
  for (const ObjectPrompt &p : src) {
    double sx, sy;
    f.toSrc(p.x * f.origW, p.y * f.origH, sx, sy);
    const float cx = static_cast<float>(sx / f.srcW) * W;
    const float cy = static_cast<float>(sy / f.srcH) * H;
    ctx.beginPath();
    ctx.arc(cx, cy, 5.0f * px, 0.0f, 6.28318530717959f);
    ctx.setFillColor(p.fg ? Color{60, 220, 90, 255} : Color{80, 150, 255, 255});
    ctx.fill();
    ctx.setStrokeColor(kColorWhite);
    ctx.setLineWidth(1.5f * px);
    ctx.stroke();
  }
}

// A part's outline / handles / pin (nothing for a luminosity range).
inline void paintPartOutline(const State &state, CanvasContext &ctx, const MaskPart &p,
                             const GeoFrame &frame, bool selected) {
  if (const auto r = radialInView(p, frame))
    paintRadialOutline(state, ctx, *r, selected);
  else if (const auto l = linearInView(p, frame))
    paintLinearOutline(state, ctx, *l, selected);
  else if (const auto b = brushInView(p, frame))
    paintBrushPin(state, ctx, *b, selected);
  else if (const auto q = rectInView(p, frame))
    paintRectOutline(state, ctx, *q, selected);
  else if (const auto pg = polygonInView(p, frame))
    paintPolygonOutline(state, ctx, *pg, selected);
}

inline void paintMaskOverlay(const State &state, CanvasContext &ctx) {
  const MaskSet &ms = state.editor.adjust.masks();
  const int sel = selMask(state);
  const int selP = selPart(state);
  const GeoFrame frame = state.editor.adjust.geoFrame();
  // Unselected masks first (faint), the selected one on top.
  for (int i = 0; i < static_cast<int>(ms.size()); ++i) {
    if (i == sel)
      continue;
    for (const MaskPart &p : ms[static_cast<size_t>(i)].parts)
      paintPartOutline(state, ctx, p, frame, false);
  }
  if (sel < 0)
    return;
  const Mask &m = ms[static_cast<size_t>(sel)];
  if (m.parts.empty())
    return;
  if (m.parts.size() > 1) {
    // Several parts: tint the combination, then the parts' own outlines
    // (the selected part's with its handles).
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.compTint);
    for (int j = 0; j < static_cast<int>(m.parts.size()); ++j)
      if (j != selP)
        paintPartOutline(state, ctx, m.parts[static_cast<size_t>(j)], frame, false);
    paintPartOutline(state, ctx, m.parts[static_cast<size_t>(selP)], frame, true);
    paintSelectedObjectPrompts(state, ctx);
    if (state.editor.mask.drag == MaskUi::Drag::Paint && selectedIsBrush(state))
      paintBrushCursor(state, ctx);
    return;
  }
  const MaskPart &p = m.parts[0];
  if (const auto r = radialInView(p, frame)) {
    if (state.editor.maskShowTint)
      paintRadialTint(state, ctx, *r, m.invert);
    paintRadialOutline(state, ctx, *r, true);
  } else if (const auto l = linearInView(p, frame)) {
    if (state.editor.maskShowTint)
      paintLinearTint(state, ctx, *l, m.invert);
    paintLinearOutline(state, ctx, *l, true);
  } else if (const auto b = brushInView(p, frame)) {
    if (state.editor.mask.brushTint)
      paintTintBitmap(state, ctx, state.editor.mask.tint);
    paintBrushPin(state, ctx, *b, true);
    if (state.editor.mask.drag == MaskUi::Drag::Paint)
      paintBrushCursor(state, ctx);
  } else if (const auto lm = shapeInView<LuminosityShape>(p, frame)) {
    // No outline or handles: the tint is the whole overlay.
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.lumTint);
  } else if (std::holds_alternative<ObjectShape>(p.shape)) {
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.compTint);
    paintSelectedObjectPrompts(state, ctx);
  } else if (std::holds_alternative<ColorRangeShape>(p.shape)) {
    // Not spatial: the tint (built from the picture before this mask) is
    // the whole overlay.
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.compTint);
  } else if (const auto q = rectInView(p, frame)) {
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.compTint);
    paintRectOutline(state, ctx, *q, true);
  } else if (const auto pg = polygonInView(p, frame)) {
    if (state.editor.maskShowTint)
      paintTintBitmap(state, ctx, state.editor.mask.compTint);
    paintPolygonOutline(state, ctx, *pg, true);
  }
}