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

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kBrushTintEdge, kCompTintEdge, kLumTintEdge, kMaskHandlePx
#include "app/constants/theme.hpp" // kColorWhite
#include "app/state/state.hpp"
#include "app/shared/mask_sampling.hpp" // sameOwner, makeLumTintBase
#include "app/controller/controller.hpp" // controller.mask: the cache* setters
#include "app/masks/brush_tool.hpp"     // paintRadialTint, paintRadialOutline,
                                  // paintLinearTint, paintLinearOutline,
                                  // paintRectOutline, paintPolygonOutline
#include "app/masks/masks.hpp"          // selMask, selPart, selectedPart, selectedIsBrush,
                                  // maskTint, shapeInView, radialInView,
                                  // linearInView, brushInView, rectInView,
                                  // polygonInView
#include "engine/core/geometry.hpp"      // GeoFrame
#include "engine/edit/render_params.hpp" // RenderParams, buildMaskPasses
#include "engine/mask/mask.hpp"          // Mask, MaskSet, MaskPart, MaskPassPart,
                                  // MaskComposite, prepareComposite,
                                  // maskTypeUsesPixels, maskShapeToSource
#include "engine/mask/mask_brush.hpp"    // BrushShape, BrushEval, BrushPt
#include "engine/mask/mask_object.hpp"   // ObjectShape, ObjectPrompt
#include "engine/mask/mask_range.hpp"    // LuminosityShape, LuminosityEval, ColorRangeShape
#include "engine/render/render_core.hpp" // renderToDisplay

// ---- Brush overlay ----
// The red coverage bitmap: the brush rasterized at a small size through the
// SAME BrushShape::prepare the renderer uses, so what is tinted is exactly what
// gets adjusted. Cached until the strokes or the picture's size change (the
// shape is compared, which is cheap next to rasterizing it).
inline std::shared_ptr<CanvasImage> brushTintImage(App &app, const BrushShape &b,
                                                   bool invert) {
  const float W = app.state.editor.docWidth(), H = app.state.editor.docHeight();
  const float sc =
      std::min(1.0f, static_cast<float>(kBrushTintEdge) / std::max(W, H));
  const int tw = std::max(1, static_cast<int>(std::lround(W * sc)));
  const int th = std::max(1, static_cast<int>(std::lround(H * sc)));
  const MaskUi &u = app.state.editor.mask;
  if (u.tint && u.tint->width == tw && u.tint->height == th &&
      u.tintInvert == invert && u.tintShape == b)
    return u.tint;
  const BrushEval ev = b.prepare(tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  std::vector<float> wb(static_cast<size_t>(tw));
  for (int y = 0; y < th; ++y) {
    ev.rowWeights(y, 0, tw, wb.data());
    uint8_t *row = img->pixels.data() +
                   static_cast<size_t>(y) * static_cast<size_t>(tw) * 4;
    for (int x = 0; x < tw; ++x) {
      float w = wb[static_cast<size_t>(x)];
      if (invert)
        w = 1.0f - w;
      uint8_t *p = row + static_cast<size_t>(x) * 4;
      p[0] = maskTint(app.state).r;
      p[1] = maskTint(app.state).g;
      p[2] = maskTint(app.state).b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  app.controller.mask.cacheBrushTint(img, b, invert);
  return img;
}

inline void paintBrushTint(App &app, CanvasContext &ctx, const BrushShape &b,
                           bool invert) {
  if (b.strokes.empty() && !invert)
    return; // nothing painted yet
  const auto img = brushTintImage(app, b, invert);
  ctx.drawImage(*img, 0, 0, app.state.editor.docWidth(), app.state.editor.docHeight());
}

// The pin marks where a brush mask's first stroke began (all a brush has
// for an "outline"); the selected one is drawn solid.
inline void paintBrushPin(State &state, CanvasContext &ctx, const BrushShape &b,
                          bool selected) {
  if (b.strokes.empty() || b.strokes.front().pts.empty())
    return;
  const BrushPt &p = b.strokes.front().pts.front();
  const float px = 1.0f / state.editor.zoom; // one screen pixel, in image units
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
inline void paintBrushCursor(State &state, CanvasContext &ctx) {
  const MaskUi &u = state.editor.mask;
  const float px = 1.0f / state.editor.zoom;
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

// ---- Luminosity overlay ----
// The downsampled picture the overlay is computed from. A painter may not write
// state, so the memo goes through the mask controller (cacheLumBase); the
// computation itself is makeLumTintBase (shared/mask_sampling.hpp, which the mask
// controller includes too).
inline std::shared_ptr<Image16> lumTintBase(App &app) {
  const std::shared_ptr<Image16> src = app.state.editor.source;
  if (!src || src->width <= 0 || src->height <= 0)
    return nullptr;
  const MaskUi &u = app.state.editor.mask;
  if (u.lumBase && sameOwner(u.lumBaseSrc, src))
    return u.lumBase;
  std::shared_ptr<Image16> base = makeLumTintBase(src);
  if (!base)
    return nullptr;
  app.controller.mask.cacheLumBase(base, src);
  return base;
}

// What the mask selects, as a red bitmap. The weights come from the SAME
// LuminosityShape::prepare the renderer uses, run over the small picture as
// it stands just before this mask: the global adjustments plus the masks
// listed above it, but not this mask's own edits (which cannot change what it
// selects). Cached until the shape, the picture's pixels or the mask's place in
// the list change.
inline std::shared_ptr<CanvasImage>
luminosityTintImage(App &app, const LuminosityShape &s, bool invert, int sel) {
  const MaskUi &u = app.state.editor.mask;
  if (u.lumTint && u.lumSel == sel && u.lumInvert == invert &&
      u.lumShape == s && sameOwner(u.lumKeyImage, app.state.editor.image) &&
      sameOwner(u.lumKeyPreview, app.state.editor.previewImage))
    return u.lumTint;
  const MaskSet &ms = app.state.editor.adjust.masks();
  const auto base = lumTintBase(app);
  if (!base || sel < 0 || sel >= static_cast<int>(ms.size()))
    return nullptr;
  RenderParams rp = app.state.editor.adjust.buildRenderParams();
  rp.film = {}; // the picture BEFORE the mask: no Vignette / Grain (they run
                // after the masks)
  rp.masks = buildMaskPasses(MaskSet(ms.begin(), ms.begin() + sel),
                             app.state.editor.adjust.geoFrame());
  const auto pre = renderToDisplay(*base, rp);
  const int tw = pre->width, th = pre->height;
  const LuminosityEval ev = s.prepare(tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  std::vector<float> wb(static_cast<size_t>(tw));
  for (int y = 0; y < th; ++y) {
    const size_t off = static_cast<size_t>(y) * static_cast<size_t>(tw) * 4;
    ev.rowWeights(y, 0, tw, wb.data(), pre->pixels.data() + off);
    uint8_t *row = img->pixels.data() + off;
    for (int x = 0; x < tw; ++x) {
      float w = wb[static_cast<size_t>(x)];
      if (invert)
        w = 1.0f - w;
      uint8_t *p = row + static_cast<size_t>(x) * 4;
      p[0] = maskTint(app.state).r;
      p[1] = maskTint(app.state).g;
      p[2] = maskTint(app.state).b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  app.controller.mask.cacheLumTint(img, s, invert, sel);
  return img;
}

inline void paintLuminosityTint(App &app, CanvasContext &ctx, const LuminosityShape &s,
                                bool invert, int sel) {
  if (const auto img = luminosityTintImage(app, s, invert, sel))
    ctx.drawImage(*img, 0, 0, app.state.editor.docWidth(), app.state.editor.docHeight());
}

// ---- Combined mask overlay ----
// The red bitmap of a selected mask with SEVERAL parts: the whole combination,
// evaluated by the same MaskComposite the renderer uses, on a small picture.
// If any part is a luminosity range the picture is the one just BEFORE this
// mask (see luminosityTintImage); otherwise the weights need no pixels and
// the bitmap is sized from the document. Cached on the parts in their in-view
// form, so a rotate / crop / edit all rebuild it.
inline std::shared_ptr<CanvasImage> compositeTintImage(App &app, const Mask &m, int sel) {
  const MaskUi &u = app.state.editor.mask;
  const GeoFrame frame = app.state.editor.adjust.geoFrame();
  bool usesPix = false;
  std::vector<MaskPart> view;
  view.reserve(m.parts.size());
  for (const MaskPart &p : m.parts) {
    if (maskTypeUsesPixels(p.type()))
      usesPix = true;
    view.push_back(MaskPart{maskShapeToSource(p.shape, frame), p.op});
  }
  int tw = 0, th = 0;
  if (!usesPix) {
    const float W = app.state.editor.docWidth(), H = app.state.editor.docHeight();
    const float sc =
        std::min(1.0f, static_cast<float>(kCompTintEdge) / std::max(W, H));
    tw = std::max(1, static_cast<int>(std::lround(W * sc)));
    th = std::max(1, static_cast<int>(std::lround(H * sc)));
  }
  if (u.compTint && u.compSel == sel && u.compInvert == m.invert &&
      u.compUsesPix == usesPix && u.compParts == view &&
      (usesPix ? (sameOwner(u.compKeyImage, app.state.editor.image) &&
                  sameOwner(u.compKeyPreview, app.state.editor.previewImage))
               : (u.compW == tw && u.compH == th)))
    return u.compTint;

  std::shared_ptr<CanvasImage> pre;
  if (usesPix) {
    const MaskSet &ms = app.state.editor.adjust.masks();
    const auto base = lumTintBase(app);
    if (!base || sel < 0 || sel >= static_cast<int>(ms.size()))
      return nullptr;
    RenderParams rp = app.state.editor.adjust.buildRenderParams();
    rp.film = {}; // the picture BEFORE the mask: no Vignette / Grain (they run
                  // after the masks)
    rp.masks = buildMaskPasses(MaskSet(ms.begin(), ms.begin() + sel), frame);
    pre = renderToDisplay(*base, rp);
    tw = pre->width;
    th = pre->height;
  }
  std::vector<MaskPassPart> pp;
  pp.reserve(view.size());
  for (const MaskPart &p : view)
    pp.push_back(MaskPassPart{p.shape, p.op});
  const MaskComposite comp = prepareComposite(pp, tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  std::vector<float> wb(static_cast<size_t>(tw)), wb2(static_cast<size_t>(tw));
  for (int y = 0; y < th; ++y) {
    const size_t off = static_cast<size_t>(y) * static_cast<size_t>(tw) * 4;
    comp.rowWeights(y, 0, tw, wb.data(),
                    pre ? pre->pixels.data() + off : nullptr, wb2.data());
    uint8_t *row = img->pixels.data() + off;
    for (int x = 0; x < tw; ++x) {
      float w = wb[static_cast<size_t>(x)];
      if (m.invert)
        w = 1.0f - w;
      uint8_t *p = row + static_cast<size_t>(x) * 4;
      p[0] = maskTint(app.state).r;
      p[1] = maskTint(app.state).g;
      p[2] = maskTint(app.state).b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  app.controller.mask.cacheCompTint(img, std::move(view), m.invert, usesPix, sel, tw,
                                th);
  return img;
}

inline void paintCompositeTint(App &app, CanvasContext &ctx, const Mask &m, int sel) {
  if (const auto img = compositeTintImage(app, m, sel))
    ctx.drawImage(*img, 0, 0, app.state.editor.docWidth(), app.state.editor.docHeight());
}

inline void paintSelectedObjectPrompts(State &state, CanvasContext &ctx) {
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
  const float px = 1.0f / state.editor.zoom;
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
inline void paintPartOutline(State &state, CanvasContext &ctx, const MaskPart &p,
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

inline void paintMaskOverlay(App &app, CanvasContext &ctx) {
  const MaskSet &ms = app.state.editor.adjust.masks();
  const int sel = selMask(app.state);
  const int selP = selPart(app.state);
  const GeoFrame frame = app.state.editor.adjust.geoFrame();
  // Unselected masks first (faint), the selected one on top.
  for (int i = 0; i < static_cast<int>(ms.size()); ++i) {
    if (i == sel)
      continue;
    for (const MaskPart &p : ms[static_cast<size_t>(i)].parts)
      paintPartOutline(app.state, ctx, p, frame, false);
  }
  if (sel < 0)
    return;
  const Mask &m = ms[static_cast<size_t>(sel)];
  if (m.parts.empty())
    return;
  if (m.parts.size() > 1) {
    // Several parts: tint the combination, then the parts' own outlines
    // (the selected part's with its handles).
    if (app.state.editor.maskShowTint)
      paintCompositeTint(app, ctx, m, sel);
    for (int j = 0; j < static_cast<int>(m.parts.size()); ++j)
      if (j != selP)
        paintPartOutline(app.state, ctx, m.parts[static_cast<size_t>(j)], frame, false);
    paintPartOutline(app.state, ctx, m.parts[static_cast<size_t>(selP)], frame, true);
    paintSelectedObjectPrompts(app.state, ctx);
    if (app.state.editor.mask.drag == MaskUi::Drag::Paint && selectedIsBrush(app.state))
      paintBrushCursor(app.state, ctx);
    return;
  }
  const MaskPart &p = m.parts[0];
  if (const auto r = radialInView(p, frame)) {
    if (app.state.editor.maskShowTint)
      paintRadialTint(app.state, ctx, *r, m.invert);
    paintRadialOutline(app.state, ctx, *r, true);
  } else if (const auto l = linearInView(p, frame)) {
    if (app.state.editor.maskShowTint)
      paintLinearTint(app.state, ctx, *l, m.invert);
    paintLinearOutline(app.state, ctx, *l, true);
  } else if (const auto b = brushInView(p, frame)) {
    if (app.state.editor.mask.brushTint)
      paintBrushTint(app, ctx, *b, m.invert);
    paintBrushPin(app.state, ctx, *b, true);
    if (app.state.editor.mask.drag == MaskUi::Drag::Paint)
      paintBrushCursor(app.state, ctx);
  } else if (const auto lm = shapeInView<LuminosityShape>(p, frame)) {
    // No outline or handles: the tint is the whole overlay.
    if (app.state.editor.maskShowTint)
      paintLuminosityTint(app, ctx, *lm, m.invert, sel);
  } else if (std::holds_alternative<ObjectShape>(p.shape)) {
    if (app.state.editor.maskShowTint)
      paintCompositeTint(app, ctx, m, sel);
    paintSelectedObjectPrompts(app.state, ctx);
  } else if (std::holds_alternative<ColorRangeShape>(p.shape)) {
    // Not spatial: the tint (built from the picture before this mask) is
    // the whole overlay.
    if (app.state.editor.maskShowTint)
      paintCompositeTint(app, ctx, m, sel);
  } else if (const auto q = rectInView(p, frame)) {
    if (app.state.editor.maskShowTint)
      paintCompositeTint(app, ctx, m, sel);
    paintRectOutline(app.state, ctx, *q, true);
  } else if (const auto pg = polygonInView(p, frame)) {
    if (app.state.editor.maskShowTint)
      paintCompositeTint(app, ctx, m, sel);
    paintPolygonOutline(app.state, ctx, *pg, true);
  }
}