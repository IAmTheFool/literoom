// app/widgets/histogram_paint.hpp: the histogram and scope painters
//
// Painting only. The logic is UiController (histogram, scopes, clipping:
// computeHistogram, setClipping, toggleClipping, toggleChannelClipping,
// cycleScope, recomputeIfStale) and EditorController (autoTone, pump()).
#pragma once

#include <algorithm>
#include <array>
#include <cmath> // std::sqrt, std::floor
#include <cstdint>

#include "liteui.hpp"           // CanvasContext, CanvasImage, Color, TextAlign,
                                // TextBaseline
#include "engine/render/histogram.hpp" // histogram::clipChannelColor
#include "engine/render/scopes.hpp"    // scopes::

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kHistTriPx
#include "app/constants/theme.hpp" // kColorWhite
#include "app/controller/controller.hpp" // controller.ui.setHistCanvasWidth
#include "app/state/state.hpp"

// Luma as gray bars, R/G/B as thin colored outlines on top. Bar heights use
// sqrt scaling and are normalized to the tallest bin among 1..254, so a pile
// of clipped pixels in bin 0/255 doesn't flatten the rest of the graph.
inline void paintHistogramBars(State &state, CanvasContext &ctx, float W, float H) {
  uint32_t peak = 1;
  for (int i = 1; i < 255; ++i)
    peak = std::max(
        {peak, state.ui.analysis.histL[i], state.ui.analysis.histR[i], state.ui.analysis.histG[i], state.ui.analysis.histB[i]});
  const float invPeak = 1.0f / std::sqrt(static_cast<float>(peak));
  const float binW = W / 256.0f;
  auto heightOf = [&](uint32_t v) {
    return std::min(1.0f, std::sqrt(static_cast<float>(v)) * invPeak) *
           (H - 2.0f);
  };

  ctx.setFillColor(Color{170, 170, 175, 255});
  for (int i = 0; i < 256; ++i) {
    const float h = heightOf(state.ui.analysis.histL[i]);
    if (h > 0.0f)
      ctx.fillRect(static_cast<float>(i) * binW, H - h, binW + 0.5f, h);
  }

  auto outline = [&](const std::array<uint32_t, 256> &bins, Color c) {
    ctx.setStrokeColor(c);
    ctx.setLineWidth(1.0f);
    ctx.beginPath();
    for (int i = 0; i < 256; ++i) {
      const float x = (static_cast<float>(i) + 0.5f) * binW;
      const float y = H - heightOf(bins[i]);
      if (i == 0)
        ctx.moveTo(x, y);
      else
        ctx.lineTo(x, y);
    }
    ctx.stroke();
  };
  outline(state.ui.analysis.histR, Color{235, 70, 70, 200});
  outline(state.ui.analysis.histG, Color{70, 200, 90, 200});
  outline(state.ui.analysis.histB, Color{80, 130, 255, 200});
}

// The two clipping triangles in the top corners of the pinned canvas. They
// stay in every view (histogram, waveform, vectorscope): clipping is a
// property of the picture, not of the way it is plotted.
inline void paintClipTriangles(State &state, CanvasContext &ctx, float W) {
  // Clipping triangles. Dark: nothing clipped. Otherwise colored by which
  // channels clip (white = all three). White outline: that overlay is on.
  auto triangle = [&](bool left, uint8_t mask, bool overlayOn) {
    const float s = kHistTriPx, m = 3.0f;
    const Color c = mask ? histogram::clipChannelColor(mask, false)
                         : Color{90, 90, 95, 255};
    const float x0 = left ? m : W - m;
    const float dx = left ? s : -s;
    auto path = [&] {
      ctx.beginPath();
      ctx.moveTo(x0, m);
      ctx.lineTo(x0 + dx, m);
      ctx.lineTo(x0, m + s);
      ctx.closePath();
    };
    path();
    ctx.setFillColor(c);
    ctx.fill();
    if (overlayOn) {
      path();
      ctx.setStrokeColor(kColorWhite);
      ctx.setLineWidth(1.0f);
      ctx.stroke();
    }
  };
  triangle(true, state.ui.analysis.histClipLo, state.ui.analysis.clipShadowsOn);
  triangle(false, state.ui.analysis.histClipHi, state.ui.analysis.clipHighlightsOn);
}

// Waveform or vectorscope: the picture scopes::render made, stretched over the
// canvas (the waveform fills it, the vectorscope is a centered square), plus a
// faint graticule and the view's name in the bottom-left corner.
inline void paintScope(State &state, CanvasContext &ctx, float W, float H) {
  const bool wave = state.ui.analysis.scopeKind == scopes::Kind::Waveform;
  float x0 = 0.0f, y0 = 0.0f, w = W, h = H;
  if (!wave) {
    const float side = std::min(W, H);
    x0 = (W - side) / 2.0f;
    y0 = (H - side) / 2.0f;
    w = h = side;
  }
  if (state.ui.analysis.scopeImage)
    ctx.drawImage(*state.ui.analysis.scopeImage, x0, y0, w, h);

  ctx.setLineWidth(1.0f);
  ctx.setStrokeColor(Color{255, 255, 255, 40});
  ctx.beginPath();
  if (wave) {
    // Quarter lines of the 0..255 level axis.
    for (int q = 1; q <= 3; ++q) {
      const float y = std::floor(y0 + h * static_cast<float>(q) / 4.0f) + 0.5f;
      ctx.moveTo(0.0f, y);
      ctx.lineTo(W, y);
    }
  } else {
    // Outer ring (full saturation), half ring, the two axes, and the skin-tone
    // line (the I axis, 123 degrees from +Cb toward red).
    const float cx = x0 + w / 2.0f, cy = y0 + h / 2.0f, r = w / 2.0f - 1.0f;
    ctx.moveTo(cx + r, cy);
    ctx.arc(cx, cy, r, 0.0f, 6.2831853f);
    ctx.moveTo(cx + r / 2.0f, cy);
    ctx.arc(cx, cy, r / 2.0f, 0.0f, 6.2831853f);
    ctx.moveTo(cx - r, cy);
    ctx.lineTo(cx + r, cy);
    ctx.moveTo(cx, cy - r);
    ctx.lineTo(cx, cy + r);
    ctx.moveTo(cx, cy);
    ctx.lineTo(cx - 0.545f * r, cy - 0.839f * r);
  }
  ctx.stroke();

  ctx.setFont("", 9.0f);
  ctx.setTextAlign(TextAlign::Start);
  ctx.setTextBaseline(TextBaseline::Top);
  ctx.setFillColor(Color{255, 255, 255, 110});
  ctx.fillText(scopes::kindName(state.ui.analysis.scopeKind), 4.0f, H - 13.0f);
}

// The pinned canvas: the histogram, or the waveform / vectorscope picked with
// a click (UiController::cycleScope), always with the clipping triangles on top.
inline void paintHistogram(App &app, CanvasContext &ctx) {
  const float W = ctx.width(), H = ctx.height();
  app.controller.ui.setHistCanvasWidth(W);
  ctx.setFillColor(Color{34, 34, 38, 255});
  ctx.fillRect(0, 0, W, H);
  if (app.state.ui.analysis.scopeKind == scopes::Kind::Histogram)
    paintHistogramBars(app.state, ctx, W, H);
  else
    paintScope(app.state, ctx, W, H);
  paintClipTriangles(app.state, ctx, W);
}