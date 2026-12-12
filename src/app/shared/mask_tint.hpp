// app/shared/mask_tint.hpp: the red selection bitmaps of the mask overlay (pure builders)
//
// What the overlay painters used to build while painting. These functions only
// READ the State and return a finished bitmap; MaskController::refreshOverlayCaches()
// (the prepare stage of pumpFrame) decides when one is needed, keeps it with its
// cache key in state.editor.mask, and the painters (app/masks/mask_overlays.hpp)
// only draw what is stored there.
#pragma once

#include <algorithm> // std::min, std::max
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t
#include <memory>    // std::shared_ptr, std::make_shared
#include <variant>   // std::holds_alternative
#include <vector>    // std::vector

#include "liteui.hpp" // CanvasImage

#include "app/constants/layout.hpp"      // kBrushTintEdge, kCompTintEdge
#include "app/shared/mask_select.hpp"    // selMask, maskTint, *InView
#include "app/services/display_color.hpp" // lutSpaceCached
#include "app/services/lut_queries.hpp" // knownLutTable
#include "app/state/state.hpp"
#include "engine/core/geometry.hpp"      // GeoFrame
#include "engine/core/image16.hpp"       // Image16
#include "engine/edit/render_params.hpp" // RenderParams, buildMaskPasses
#include "engine/mask/mask.hpp"          // Mask, MaskSet, MaskPart, MaskPassPart,
                                         // MaskComposite, prepareComposite,
                                         // maskTypeUsesPixels, maskShapeToSource
#include "engine/mask/mask_brush.hpp"    // BrushShape, BrushEval
#include "engine/mask/mask_object.hpp"   // ObjectShape
#include "engine/mask/mask_range.hpp"    // LuminosityShape, LuminosityEval, ColorRangeShape
#include "engine/render/render_core.hpp" // renderToDisplay

// Which cached bitmap the selected mask's overlay draws (None: the overlay has
// no bitmap, or the tint is switched off). The painter and the prepare stage
// both ask this, so they cannot disagree about what is needed.
enum class OverlayTint { None, Brush, Luminosity, Composite };

inline OverlayTint overlayTintKind(const State &state) {
  const MaskSet &ms = state.editor.adjust.masks();
  const int sel = selMask(state);
  if (sel < 0)
    return OverlayTint::None;
  const Mask &m = ms[static_cast<size_t>(sel)];
  if (m.parts.empty())
    return OverlayTint::None;
  if (m.parts.size() > 1)
    return state.editor.maskShowTint ? OverlayTint::Composite : OverlayTint::None;
  const MaskPart &p = m.parts[0];
  const GeoFrame frame = state.editor.adjust.geoFrame();
  if (radialInView(p, frame) || linearInView(p, frame))
    return OverlayTint::None; // drawn straight from the shape, nothing cached
  if (brushInView(p, frame))
    return state.editor.mask.brushTint ? OverlayTint::Brush : OverlayTint::None;
  if (shapeInView<LuminosityShape>(p, frame))
    return state.editor.maskShowTint ? OverlayTint::Luminosity : OverlayTint::None;
  if (std::holds_alternative<ObjectShape>(p.shape) ||
      std::holds_alternative<ColorRangeShape>(p.shape) || rectInView(p, frame) ||
      polygonInView(p, frame))
    return state.editor.maskShowTint ? OverlayTint::Composite : OverlayTint::None;
  return OverlayTint::None;
}

// ---- Brush ----
// The red coverage bitmap: the brush rasterized at a small size through the
// SAME BrushShape::prepare the renderer uses, so what is tinted is exactly what
// gets adjusted.
inline void brushTintSize(const State &state, int &tw, int &th) {
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  const float sc = std::min(1.0f, static_cast<float>(kBrushTintEdge) / std::max(W, H));
  tw = std::max(1, static_cast<int>(std::lround(W * sc)));
  th = std::max(1, static_cast<int>(std::lround(H * sc)));
}

inline std::shared_ptr<CanvasImage> buildBrushTint(const State &state, const BrushShape &b,
                                                   bool invert, int tw, int th) {
  const BrushEval ev = b.prepare(tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  const MaskTintRgb &tint = maskTint(state);
  std::vector<float> wb(static_cast<size_t>(tw));
  for (int y = 0; y < th; ++y) {
    ev.rowWeights(y, 0, tw, wb.data());
    uint8_t *row = img->pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(tw) * 4;
    for (int x = 0; x < tw; ++x) {
      float w = wb[static_cast<size_t>(x)];
      if (invert)
        w = 1.0f - w;
      uint8_t *p = row + static_cast<size_t>(x) * 4;
      p[0] = tint.r;
      p[1] = tint.g;
      p[2] = tint.b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  return img;
}

// The small picture as it stands just BEFORE mask `sel`: the global adjustments
// plus the masks listed above it, but not `sel`'s own edits (which cannot change
// what it selects). Null for a bad index.
inline std::shared_ptr<CanvasImage> preMaskPicture(const State &state, const Image16 &base,
                                                   int sel) {
  const MaskSet &ms = state.editor.adjust.masks();
  if (sel < 0 || sel >= static_cast<int>(ms.size()))
    return nullptr;
  RenderParams rp = state.editor.adjust.buildRenderParams(knownLutTable(state), lutSpaceCached(state.editor));
  rp.film = {}; // the picture BEFORE the mask: no Vignette / Grain (they run
                // after the masks)
  rp.masks = buildMaskPasses(MaskSet(ms.begin(), ms.begin() + sel),
                             state.editor.adjust.geoFrame());
  return renderToDisplay(base, rp);
}

// ---- Luminosity ----
// What the mask selects, as a red bitmap. The weights come from the SAME
// LuminosityShape::prepare the renderer uses, run over the small picture as it
// stands just before this mask. Null when there is no such picture.
inline std::shared_ptr<CanvasImage> buildLumTint(const State &state, const Image16 &base,
                                                 const LuminosityShape &s, bool invert, int sel) {
  const auto pre = preMaskPicture(state, base, sel);
  if (!pre)
    return nullptr;
  const int tw = pre->width, th = pre->height;
  const LuminosityEval ev = s.prepare(tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  const MaskTintRgb &tint = maskTint(state);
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
      p[0] = tint.r;
      p[1] = tint.g;
      p[2] = tint.b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  return img;
}

// ---- Several parts (and the pixel-free single shapes) ----
// The whole combination, evaluated by the same MaskComposite the renderer uses.
// `key` is the cache key: the parts in their in-view form (so a rotate / crop /
// edit all rebuild it), whether any part reads pixels, and the bitmap's size
// (taken from the document when no part reads pixels).
struct CompTintKey {
  std::vector<MaskPart> view;
  bool usesPix = false;
  int tw = 0, th = 0;
};

inline CompTintKey compTintKey(const State &state, const Mask &m) {
  const GeoFrame frame = state.editor.adjust.geoFrame();
  CompTintKey k;
  k.view.reserve(m.parts.size());
  for (const MaskPart &p : m.parts) {
    if (maskTypeUsesPixels(p.type()))
      k.usesPix = true;
    k.view.push_back(MaskPart{maskShapeToSource(p.shape, frame), p.op});
  }
  if (!k.usesPix) {
    const float W = state.editor.docWidth(), H = state.editor.docHeight();
    const float sc = std::min(1.0f, static_cast<float>(kCompTintEdge) / std::max(W, H));
    k.tw = std::max(1, static_cast<int>(std::lround(W * sc)));
    k.th = std::max(1, static_cast<int>(std::lround(H * sc)));
  }
  return k;
}

// `base` is the small picture (see MaskController::lumBase) and is read only
// when the key says a part uses pixels; the bitmap then takes its size from the
// picture before this mask and `k.tw`, `k.th` are updated to it. Null when that
// picture cannot be made.
inline std::shared_ptr<CanvasImage> buildCompTint(const State &state, const Mask &m,
                                                  CompTintKey &k, int sel,
                                                  const Image16 *base) {
  std::shared_ptr<CanvasImage> pre;
  if (k.usesPix) {
    if (!base)
      return nullptr;
    pre = preMaskPicture(state, *base, sel);
    if (!pre)
      return nullptr;
    k.tw = pre->width;
    k.th = pre->height;
  }
  const int tw = k.tw, th = k.th;
  std::vector<MaskPassPart> pp;
  pp.reserve(k.view.size());
  for (const MaskPart &p : k.view)
    pp.push_back(MaskPassPart{p.shape, p.op});
  const MaskComposite comp = prepareComposite(pp, tw, th);
  auto img = std::make_shared<CanvasImage>(tw, th);
  const MaskTintRgb &tint = maskTint(state);
  std::vector<float> wb(static_cast<size_t>(tw)), wb2(static_cast<size_t>(tw));
  for (int y = 0; y < th; ++y) {
    const size_t off = static_cast<size_t>(y) * static_cast<size_t>(tw) * 4;
    comp.rowWeights(y, 0, tw, wb.data(), pre ? pre->pixels.data() + off : nullptr, wb2.data());
    uint8_t *row = img->pixels.data() + off;
    for (int x = 0; x < tw; ++x) {
      float w = wb[static_cast<size_t>(x)];
      if (m.invert)
        w = 1.0f - w;
      uint8_t *p = row + static_cast<size_t>(x) * 4;
      p[0] = tint.r;
      p[1] = tint.g;
      p[2] = tint.b;
      p[3] = static_cast<uint8_t>(std::lround(120.0f * w));
    }
  }
  return img;
}
