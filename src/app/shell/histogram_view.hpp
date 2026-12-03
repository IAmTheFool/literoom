// app/shell/histogram_view.hpp: the pinned histogram / scopes view
#pragma once

#include <cstdint>    // uint32_t
#include <functional> // std::function

#include "liteui.hpp" // View, Size, EdgeInsets, Cursor, CanvasContext,
                      // PointerEvent, MouseButton

#include "app/widgets/histogram_paint.hpp" // paintHistogram
#include "app/constants/activity.hpp" // kNeverSeenActivity
#include "app/constants/layout.hpp" // kHistHeightPx, kScopeHeightPx
#include "app/controller/controller.hpp" // controller.ui, pumpFrame()
#include "app/state/state.hpp"
// Histogram of the picture as currently shown (see UiController::computeHistogram).
// Pinned above every pane, like Lightroom. A click cycles it through the
// histogram, a waveform and a vectorscope (UiController::cycleScope).
inline View buildHistogramView() {
  View histogram;
  histogram.isCanvas = true;
  histogram.style.width = Size::full();
  histogram.style.height = std::function<Size()>([] {
    return Size::pixel(state.ui.analysis.scopeKind == scopes::Kind::Histogram
                           ? kHistHeightPx
                           : kScopeHeightPx);
  });
  histogram.style.flexShrink = 0;
  histogram.style.margin = EdgeInsets{0, 0, 12, 0};
  histogram.onPaint = [](CanvasContext &ctx) { paintHistogram(ctx); };
  histogram.style.cursor = Cursor::Pointer;
  histogram.onPointerDown = [](PointerEvent &e) {
    if (e.button != MouseButton::Left)
      return;
    e.stopPropagation();
    controller.ui.closeMenus();
    // The top corners toggle the clipping overlays; anywhere else cycles the
    // view (histogram / waveform / vectorscope). No picture: nothing happens.
    controller.ui.clickHistogram(e.x, e.y);
  };
  histogram.canvasDirtySource = [] {
    static uint32_t lastPainted = 0;
    static int lastActivity = kNeverSeenActivity;
    // Sidebar is polled before the canvas: do the pending recompute now.
    pumpFrame();
    controller.ui.recomputeIfStale();
    // Also repaint when the sidebar is switched or reopened, in case it
    // was hidden while the picture changed.
    const bool tabChanged = state.ui.activeActivity != lastActivity;
    lastActivity = state.ui.activeActivity;
    if (state.ui.analysis.histVersion == lastPainted && !tabChanged)
      return false;
    lastPainted = state.ui.analysis.histVersion;
    return true;
  };

  return histogram;
}