// app/shared/curve_geom.hpp: where the tone curve's points are on the canvas
//
// The mapping between canvas-local screen px and curve units, and the hit
// test. Shared by the painter (curve_editor.hpp) and the pointer logic
// (controller/look_controller.hpp); it includes no controller, so both can
// include it.
#pragma once

#include <algorithm>
#include <cstddef>

#include "app/constants/layout.hpp" // kCurveHitPx, kCurvePadPx, kCurveSizePx
#include "app/state/state.hpp"
#include "engine/color/curves.hpp"       // CurvePoint(s)

// Mapping between canvas-local screen px and curve units (0..255, y up).
inline float curvePlotPx() { return kCurveSizePx - 2.0f * kCurvePadPx; }

inline CurvePoint curveFromLocal(float lx, float ly) {
  const float plot = curvePlotPx();
  return {
      std::clamp((lx - kCurvePadPx) / plot * 255.0f, 0.0f, 255.0f),
      std::clamp(255.0f - (ly - kCurvePadPx) / plot * 255.0f, 0.0f, 255.0f)};
}

inline void curveToLocal(float x, float y, float &lx, float &ly) {
  const float plot = curvePlotPx();
  lx = kCurvePadPx + x / 255.0f * plot;
  ly = kCurvePadPx + (255.0f - y) / 255.0f * plot;
}

// Index of the point within kCurveHitPx of (lx, ly), nearest wins; -1 if none.
inline int curveHit(const CurvePoints &pts, float lx, float ly) {
  int hit = -1;
  float best = kCurveHitPx * kCurveHitPx;
  for (size_t i = 0; i < pts.size(); ++i) {
    float px, py;
    curveToLocal(pts[i].x, pts[i].y, px, py);
    const float d2 = (px - lx) * (px - lx) + (py - ly) * (py - ly);
    if (d2 <= best) {
      best = d2;
      hit = static_cast<int>(i);
    }
  }
  return hit;
}

inline const CurvePoints &curveActiveCurve(const State &state) {
  return state.editor.adjust.curve(state.ui.curve.channel);
}
