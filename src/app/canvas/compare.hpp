// app/canvas/compare.hpp: Before / After (fence: compare)
#pragma once

#include <cmath>      // std::floor
#include <string>

#include "liteui.hpp"            // CanvasContext, Color, FontWeight, TextAlign, TextBaseline
#include "app/constants/theme.hpp" // kColorWhite
#include "app/state/state.hpp"

// BEGIN compare
// ---------------- Before / After ----------------
// "Before" is state.editor.chain.source: the picture with its crop and rotation but none
// of the slider, curve, color or mask edits. Keeping the geometry means the
// canvas doesn't change size, so the comparison is pixel for pixel.
// Switching it on and off (toggleBefore, toggleSplit) and dragging the split
// line (splitFromX) are EditorController's; this header only paints.

// A small dark pill with `text`, its left (or, if alignRight, right) edge at x.
inline void paintCompareLabel(CanvasContext &ctx, const std::string &text,
                              float x, float y, bool alignRight) {
  ctx.setFont("", 12.0f, FontWeight::SemiBold);
  const float w = ctx.measureText(text).width + 16.0f, h = 22.0f;
  const float left = alignRight ? x - w : x;
  ctx.setFillColor(Color{0, 0, 0, 160});
  ctx.beginPath();
  ctx.roundRect(left, y, w, h, 4.0f);
  ctx.fill();
  ctx.setFillColor(kColorWhite);
  ctx.setTextAlign(TextAlign::Start);
  ctx.setTextBaseline(TextBaseline::Middle);
  ctx.fillText(text, left + 8.0f, y + h / 2.0f);
}

// Screen-space decoration over the canvas: labels and the split line.
inline void paintCompareOverlay(const State &state, CanvasContext &ctx) {
  const float W = state.editor.docWidth() * state.editor.view.zoom;
  const float H = state.editor.docHeight() * state.editor.view.zoom;
  if (state.editor.view.compare == CompareMode::Before) {
    paintCompareLabel(ctx, "Before", 10.0f, 10.0f, false);
    return;
  }
  const float x = std::floor(W * state.editor.view.splitPos);
  ctx.setStrokeColor(kColorWhite);
  ctx.setLineWidth(2.0f);
  ctx.beginPath();
  ctx.moveTo(x, 0);
  ctx.lineTo(x, H);
  ctx.stroke();
  paintCompareLabel(ctx, "Before", 10.0f, 10.0f, false);
  paintCompareLabel(ctx, "After", W - 10.0f, 10.0f, true);
}
// END compare