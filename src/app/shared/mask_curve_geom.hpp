// app/shared/mask_curve_geom.hpp: where the mask tone curve's points are on the canvas
//
// The mapping between canvas-local px and curve units, and the hit test, for
// the Effect tab's curve (the size is kMaskCurveSizePx). Shared by the painter
// (mask_curve.hpp) and MaskController; it includes no controller.
#pragma once

#include <algorithm> // std::clamp
#include <cstddef>   // size_t

#include "app/constants/layout.hpp" // kCurveHitPx, kCurvePadPx
#include "app/shared/mask_ctl.hpp"    // kMaskCurveSizePx
#include "app/shared/mask_select.hpp" // selectedMask
#include "app/state/state.hpp"
#include "engine/color/curves.hpp"    // CurvePoint, CurvePoints
#include "engine/mask/mask.hpp"       // Mask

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
inline CurvePoints maskCurveCopy(const State &state) {
  const Mask *m = selectedMask(state);
  return m ? m->curves[static_cast<size_t>(state.ui.maskPane.curveCh)] : CurvePoints{};
}
