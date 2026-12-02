// app/mask_curve.hpp: mask tone curve editor (canvas side)
#pragma once

#include <algorithm> // std::clamp
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t, uint64_t

#include "liteui.hpp"             // View, Size, Cursor, CanvasContext, Color

#include "app/constants.hpp"      // kCurvePadPx, kCurveHitPx, kCurvePointPx,
                                  // kColorWhite, kColorDividerHover
#include "app/curve_editor.hpp"   // curveChannelColor
#include "app/state/state.hpp"
#include "app/mask_effects.hpp"   // kMaskCurveSizePx, kMaskCtlCurve
#include "app/masks.hpp"          // selMask, selectedMask, maskEdit
#include "app/render_update.hpp"  // enterDrag
#include "app/widgets.hpp"        // bindDrag
#include "color/curves.hpp"       // CurvePoint, CurvePoints, CurveChannel, kCurveChannelCount,
                                  // kCurveMaxPoints, curveInsert, curveMovePoint,
                                  // curveRemove, curveToLut, identityCurve
#include "mask/mask.hpp"          // Mask (.curves)

// ---- Mask tone curve editor (canvas side) ----
// Same behavior as the Curve pane (click = add point, drag = move,
// right-click = delete) but on the selected mask's own curves, and a bit
// larger (kMaskCurveSizePx).
inline float mcPlotPx() { return kMaskCurveSizePx - 2.0f * kCurvePadPx; }
inline CurvePoint mcFromLocal(float lx, float ly) {
  const float plot = mcPlotPx();
  return {
      std::clamp((lx - kCurvePadPx) / plot * 255.0f, 0.0f, 255.0f),
      std::clamp(255.0f - (ly - kCurvePadPx) / plot * 255.0f, 0.0f, 255.0f)};
}
inline void mcToLocal(float x, float y, float &lx, float &ly) {
  const float plot = mcPlotPx();
  lx = kCurvePadPx + x / 255.0f * plot;
  ly = kCurvePadPx + (255.0f - y) / 255.0f * plot;
}
inline int mcHit(const CurvePoints &pts, float lx, float ly) {
  int hit = -1;
  float best = kCurveHitPx * kCurveHitPx;
  for (size_t i = 0; i < pts.size(); ++i) {
    float px, py;
    mcToLocal(pts[i].x, pts[i].y, px, py);
    const float d2 = (px - lx) * (px - lx) + (py - ly) * (py - ly);
    if (d2 <= best) {
      best = d2;
      hit = static_cast<int>(i);
    }
  }
  return hit;
}

// The curve being edited, copied (empty list if no mask is selected).
inline CurvePoints maskCurveCopy() {
  const Mask *m = selectedMask();
  return m ? m->curves[static_cast<size_t>(state.ui.maskPane.curveCh)] : CurvePoints{};
}
// coalesce = true folds a drag into one undo step; false = its own step.
inline void maskCurveCommit(const CurvePoints &pts, bool coalesce) {
  const CurveChannel ch = state.ui.maskPane.curveCh;
  maskEdit(
      selMask(), [&](Mask &m) { m.curves[static_cast<size_t>(ch)] = pts; },
      coalesce ? kMaskCtlCurve + static_cast<int>(ch) : -1);
}

inline void maskCurvePress(float lx, float ly) {
  if (!state.editor.original || !selectedMask())
    return;
  CurvePoints pts = maskCurveCopy();
  int hit = mcHit(pts, lx, ly);
  state.ui.maskPane.curveGrabDx = state.ui.maskPane.curveGrabDy = 0.0f;
  if (hit >= 0) {
    const CurvePoint m = mcFromLocal(lx, ly);
    state.ui.maskPane.curveGrabDx = pts[static_cast<size_t>(hit)].x - m.x;
    state.ui.maskPane.curveGrabDy = pts[static_cast<size_t>(hit)].y - m.y;
  } else {
    if (pts.size() >= kCurveMaxPoints)
      return;
    const CurvePoint m = mcFromLocal(lx, ly);
    hit = curveInsert(pts, m.x, m.y);
    if (hit < 0)
      return;
    maskCurveCommit(pts, true); // the drag that follows folds into this step
    state.editor.markAdjustDirty();
  }
  state.ui.maskPane.curveActive = hit;
  state.ui.maskPane.curveUiDirty = true;
}

inline void maskCurveDrag(float lx, float ly) {
  if (state.ui.maskPane.curveActive < 0 || !state.editor.original || !selectedMask())
    return;
  CurvePoints pts = maskCurveCopy();
  if (state.ui.maskPane.curveActive >= static_cast<int>(pts.size()))
    return;
  const CurvePoint m = mcFromLocal(lx, ly);
  const CurvePoints before = pts;
  curveMovePoint(pts, state.ui.maskPane.curveActive, m.x + state.ui.maskPane.curveGrabDx,
                 m.y + state.ui.maskPane.curveGrabDy);
  if (pts == before)
    return;
  maskCurveCommit(pts, true);
  enterDrag(false); // switches recompute+paint to the preview path
  state.editor.markAdjustDirty();
}

inline void maskCurveEnd() {
  state.ui.maskPane.curveActive = -1;
  state.ui.maskPane.curveUiDirty = true;
  state.editor.adjust.endMaskEdit();
  if (state.editor.dragging) { // leave preview mode: one full-resolution recompute
    state.editor.dragging = false;
    state.editor.dragIsAngle = false;
    state.editor.markAdjustDirty();
  }
}

inline void maskCurveRightPress(float lx, float ly) {
  if (!state.editor.original || !selectedMask())
    return;
  CurvePoints pts = maskCurveCopy();
  if (curveRemove(pts, mcHit(pts, lx, ly))) {
    maskCurveCommit(pts, false);
    state.editor.markAdjustDirty();
  }
}

inline void paintMaskCurve(CanvasContext &ctx) {
  const float W = ctx.width(), H = ctx.height();
  const float pad = kCurvePadPx, plot = mcPlotPx();
  ctx.setFillColor(Color{34, 34, 38, 255});
  ctx.fillRect(0, 0, W, H);

  ctx.setLineWidth(1.0f);
  ctx.setStrokeColor(Color{255, 255, 255, 30});
  ctx.beginPath();
  for (int q = 0; q <= 4; ++q) {
    const float t = pad + plot * static_cast<float>(q) / 4.0f;
    ctx.moveTo(t, pad);
    ctx.lineTo(t, pad + plot);
    ctx.moveTo(pad, t);
    ctx.lineTo(pad + plot, t);
  }
  ctx.stroke();
  ctx.setStrokeColor(Color{255, 255, 255, 70});
  ctx.beginPath();
  ctx.moveTo(pad, pad + plot);
  ctx.lineTo(pad + plot, pad);
  ctx.stroke();

  const Mask *m = selectedMask();
  if (!m)
    return;
  auto strokeCurve = [&](CurveChannel ch, uint8_t alpha, float width) {
    const auto lut = curveToLut(m->curves[static_cast<size_t>(ch)]);
    ctx.setStrokeColor(curveChannelColor(ch, alpha));
    ctx.setLineWidth(width);
    ctx.beginPath();
    for (int i = 0; i < 256; ++i) {
      float lx, ly;
      mcToLocal(static_cast<float>(i), lut[static_cast<size_t>(i)], lx, ly);
      if (i == 0)
        ctx.moveTo(lx, ly);
      else
        ctx.lineTo(lx, ly);
    }
    ctx.stroke();
  };
  const CurvePoints straight = identityCurve();
  for (int c = 0; c < static_cast<int>(kCurveChannelCount); ++c) {
    const auto ch = static_cast<CurveChannel>(c);
    if (ch != state.ui.maskPane.curveCh && !(m->curves[static_cast<size_t>(c)] == straight))
      strokeCurve(ch, 110, 1.0f);
  }
  strokeCurve(state.ui.maskPane.curveCh, 255, 1.75f);

  const CurvePoints &pts = m->curves[static_cast<size_t>(state.ui.maskPane.curveCh)];
  ctx.setLineWidth(1.0f);
  for (size_t i = 0; i < pts.size(); ++i) {
    float lx, ly;
    mcToLocal(pts[i].x, pts[i].y, lx, ly);
    const bool active = static_cast<int>(i) == state.ui.maskPane.curveActive;
    ctx.setFillColor(active ? kColorDividerHover : kColorWhite);
    ctx.setStrokeColor(Color{20, 20, 20, 255});
    ctx.fillRect(lx - kCurvePointPx / 2.0f, ly - kCurvePointPx / 2.0f,
                 kCurvePointPx, kCurvePointPx);
    ctx.strokeRect(lx - kCurvePointPx / 2.0f, ly - kCurvePointPx / 2.0f,
                   kCurvePointPx, kCurvePointPx);
  }
}

inline View buildMaskCurveCanvas() {
  View c;
  c.isCanvas = true;
  c.style.width = Size::pixel(kMaskCurveSizePx);
  c.style.height = Size::pixel(kMaskCurveSizePx);
  c.style.flexShrink = 0;
  c.onPaint = [](CanvasContext &ctx) { paintMaskCurve(ctx); };
  c.canvasDirtySource = [] {
    // Repaint on any edit (the version moves with every change, undo and
    // redo too), a different mask / tab, or a UI-only change (channel,
    // selected point).
    static uint64_t lastVer = ~0ull;
    static int lastSel = -2, lastTabs = -2;
    const uint64_t ver = state.editor.adjust.version();
    const int sel = selMask();
    const int tabs = state.ui.maskTab * 10 + state.ui.maskFx;
    const bool ui = state.ui.maskPane.curveUiDirty;
    state.ui.maskPane.curveUiDirty = false;
    if (ver == lastVer && sel == lastSel && tabs == lastTabs && !ui)
      return false;
    lastVer = ver;
    lastSel = sel;
    lastTabs = tabs;
    return true;
  };
  bindDrag(
      c, [](float lx, float ly) { maskCurvePress(lx, ly); },
      [](float lx, float ly) { maskCurveDrag(lx, ly); }, [] { maskCurveEnd(); },
      [](float lx, float ly) { maskCurveRightPress(lx, ly); },
      Cursor::Crosshair);
  return c;
}

