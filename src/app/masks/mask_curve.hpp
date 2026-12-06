// app/masks/mask_curve.hpp: mask tone curve editor (canvas side)
#pragma once

#include <utility>   // std::as_const
#include <algorithm> // std::clamp
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t, uint64_t

#include "liteui.hpp"             // View, Size, Cursor, CanvasContext, Color

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kCurvePadPx, kCurvePointPx
#include "app/constants/theme.hpp" // kColorDividerHover, kColorWhite
#include "app/widgets/curve_editor.hpp"   // curveChannelColor
#include "app/state/state.hpp"
#include "app/masks/mask_effects.hpp"   // kMaskCurveSizePx, kMaskCtlCurve
#include "app/shared/mask_curve_geom.hpp" // mcPlotPx, mcFromLocal, mcToLocal, mcHit,
                                  // maskCurveCopy
#include "app/masks/masks.hpp"          // selMask, selectedMask
#include "app/controller/controller.hpp" // controller.mask (curve press / drag)
#include "app/widgets/widgets.hpp"        // bindDrag
#include "engine/color/curves.hpp"       // CurvePoint, CurvePoints, CurveChannel, kCurveChannelCount,
                                  // kCurveMaxPoints, curveInsert, curveMovePoint,
                                  // curveRemove, curveToLut, identityCurve
#include "engine/mask/mask.hpp"          // Mask (.curves)

inline void paintMaskCurve(const State &state, CanvasContext &ctx) {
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

  const Mask *m = selectedMask(state);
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

inline View buildMaskCurveCanvas(App &app) {
  View c;
  c.isCanvas = true;
  c.style.width = Size::pixel(kMaskCurveSizePx);
  c.style.height = Size::pixel(kMaskCurveSizePx);
  c.style.flexShrink = 0;
  c.onPaint = [&app = std::as_const(app)](CanvasContext &ctx) {
    paintMaskCurve(app.state, ctx);
  };
  c.canvasDamage = pollDamage(app, [&app] {
    // Repaint on any edit (the version moves with every change, undo and
    // redo too), a different mask / tab, or a UI-only change (channel,
    // selected point).
    static uint64_t lastVer = ~0ull;
    static int lastSel = -2, lastTabs = -2;
    const uint64_t ver = app.state.editor.adjust.version();
    const int sel = selMask(app.state);
    const int tabs = app.state.ui.maskTab * 10 + app.state.ui.maskFx;
    const bool ui = app.controller.ui.consumeMaskCurveUiDirty();
    if (ver == lastVer && sel == lastSel && tabs == lastTabs && !ui)
      return false;
    lastVer = ver;
    lastSel = sel;
    lastTabs = tabs;
    return true;
  });
  bindDrag(app, 
      c, [&app](float lx, float ly) { app.controller.mask.maskCurvePress(lx, ly); },
      [&app](float lx, float ly) { app.controller.mask.maskCurveDrag(lx, ly); }, [&app] { app.controller.mask.maskCurveEnd(); },
      [&app](float lx, float ly) { app.controller.mask.maskCurveRightPress(lx, ly); },
      Cursor::Crosshair);
  return c;
}