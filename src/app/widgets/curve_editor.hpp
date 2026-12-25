// app/widgets/curve_editor.hpp: tone curve editor (canvas side)

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "liteui.hpp"             // CanvasContext, Color
#include "app/constants/layout.hpp" // kCurvePadPx, kCurvePointPx
#include "app/constants/theme.hpp" // kColorDividerHover, kColorWhite
#include "app/state/state.hpp"
#include "app/shared/curve_geom.hpp"     // curvePlotPx, curveFromLocal, curveToLocal, curveHit,
                                  // curveActiveCurve
#include "engine/color/curves.hpp"       // CurvePoint(s), CurveChannel, kCurveMaxPoints, kCurveChannelCount,
                                  // curveInsert/MovePoint/Remove, identityCurve, curveToLut

// ---------------- Tone curve editor (canvas side) ----------------
// The pointer logic (press, drag, reset) is LookController (controller.look).

inline const char *curveChannelName(CurveChannel ch) {
  switch (ch) {
  case CurveChannel::Red:
    return "Red";
  case CurveChannel::Green:
    return "Green";
  case CurveChannel::Blue:
    return "Blue";
  default:
    return "RGB";
  }
}

// Line/tint color for a curve: white for the master, channel color otherwise.
inline Color curveChannelColor(CurveChannel ch, uint8_t alpha) {
  switch (ch) {
  case CurveChannel::Red:
    return Color{235, 70, 70, alpha};
  case CurveChannel::Green:
    return Color{70, 200, 90, alpha};
  case CurveChannel::Blue:
    return Color{80, 130, 255, alpha};
  default:
    return Color{255, 255, 255, alpha};
  }
}

// The histogram that matches a curve: luma for the master, else that channel.
inline const std::array<uint32_t, 256> &curveHistogram(const State &state, CurveChannel ch) {
  switch (ch) {
  case CurveChannel::Red:
    return state.ui.analysis.histR;
  case CurveChannel::Green:
    return state.ui.analysis.histG;
  case CurveChannel::Blue:
    return state.ui.analysis.histB;
  default:
    return state.ui.analysis.histL;
  }
}

// Dark plot with the edited channel's histogram faintly behind it, a quarter
// grid, the identity diagonal, every non-straight curve (the others dimmed in
// their own color), and the edited curve's control points.
inline void paintCurve(const State &state, CanvasContext &ctx) {
  const float W = ctx.width(), H = ctx.height();
  const float pad = kCurvePadPx, plot = curvePlotPx();
  ctx.setFillColor(Color{34, 34, 38, 255});
  ctx.fillRect(0, 0, W, H);

  const CurveChannel shown =
      state.ui.curve.parametric ? CurveChannel::Master : state.ui.curve.channel;
  const auto &hist = curveHistogram(state, shown);
  uint32_t peak = 1;
  for (int i = 1; i < 255; ++i)
    peak = std::max(peak, hist[i]);
  const float invPeak = 1.0f / std::sqrt(static_cast<float>(peak));
  ctx.setFillColor(curveChannelColor(shown, 45));
  for (int i = 0; i < 256; ++i) {
    const float hh =
        std::min(1.0f, std::sqrt(static_cast<float>(hist[i])) * invPeak) * plot;
    if (hh > 0.0f)
      ctx.fillRect(pad + static_cast<float>(i) / 256.0f * plot, pad + plot - hh,
                   plot / 256.0f + 0.5f, hh);
  }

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

  // Draws one curve as a polyline. Non-edited, non-straight curves first (dim),
  // so the edited curve ends up on top.
  auto strokePoints = [&](const CurvePoints &points, Color color, float width) {
    const auto lut = curveToLut(points);
    ctx.setStrokeColor(color);
    ctx.setLineWidth(width);
    ctx.beginPath();
    for (int i = 0; i < 256; ++i) {
      float lx, ly;
      curveToLocal(static_cast<float>(i), lut[i], lx, ly);
      if (i == 0)
        ctx.moveTo(lx, ly);
      else
        ctx.lineTo(lx, ly);
    }
    ctx.stroke();
  };
  if (state.ui.curve.parametric) {
    // The three splits as vertical lines, and the curve the sliders make.
    const ParamCurve &p = state.editor.adjust.parametric();
    ctx.setStrokeColor(Color{255, 255, 255, 90});
    ctx.setLineWidth(1.0f);
    ctx.beginPath();
    for (float s : p.split) {
      const float x = pad + plot * s / 100.0f;
      ctx.moveTo(x, pad);
      ctx.lineTo(x, pad + plot);
    }
    ctx.stroke();
    strokePoints(paramCurvePoints(p), Color{255, 255, 255, 255}, 1.75f);
    return;
  }
  auto strokeCurve = [&](CurveChannel ch, uint8_t alpha, float width) {
    strokePoints(state.editor.adjust.curve(ch), curveChannelColor(ch, alpha), width);
  };
  const CurvePoints straight = identityCurve();
  for (int c = 0; c < static_cast<int>(kCurveChannelCount); ++c) {
    const auto ch = static_cast<CurveChannel>(c);
    if (ch != state.ui.curve.channel && !(state.editor.adjust.curve(ch) == straight))
      strokeCurve(ch, 110, 1.0f);
  }
  strokeCurve(state.ui.curve.channel, 255, 1.75f);

  const CurvePoints &pts = curveActiveCurve(state);
  ctx.setLineWidth(1.0f);
  for (size_t i = 0; i < pts.size(); ++i) {
    float lx, ly;
    curveToLocal(pts[i].x, pts[i].y, lx, ly);
    const bool active = static_cast<int>(i) == state.ui.curve.active;
    ctx.setFillColor(active ? kColorDividerHover : kColorWhite);
    ctx.setStrokeColor(Color{20, 20, 20, 255});
    ctx.fillRect(lx - kCurvePointPx / 2.0f, ly - kCurvePointPx / 2.0f,
                 kCurvePointPx, kCurvePointPx);
    ctx.strokeRect(lx - kCurvePointPx / 2.0f, ly - kCurvePointPx / 2.0f,
                   kCurvePointPx, kCurvePointPx);
  }
}