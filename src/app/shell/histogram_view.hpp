// app/shell/histogram_view.hpp: the pinned histogram / scopes view
#pragma once

#include <cstdint>    // uint32_t
#include <functional> // std::function
#include <utility>    // std::as_const

#include "liteui.hpp" // View, Size, EdgeInsets, Cursor, CanvasContext,
                      // PointerEvent, MouseButton

#include "app/app.hpp" // App
#include "app/widgets/histogram_paint.hpp" // paintHistogram
#include "app/constants/activity.hpp" // kNeverSeenActivity
#include "app/constants/layout.hpp" // kHistHeightPx, kScopeHeightPx
#include "app/controller/controller.hpp" // controller.ui
#include "app/state/state.hpp"
// Histogram of the picture as currently shown (see UiController::computeHistogram).
// Pinned above every pane, like Lightroom. A click cycles it through the
// histogram, a waveform and a vectorscope (UiController::cycleScope).
inline View buildHistogramView(App &app) {
  View histogram;
  histogram.isCanvas = true;
  histogram.style.width = Size::full();
  histogram.style.height = std::function<Size()>([&app] {
    return Size::pixel(app.state.ui.analysis.scopeKind == scopes::Kind::Histogram
                           ? kHistHeightPx
                           : kScopeHeightPx);
  });
  histogram.style.flexShrink = 0;
  histogram.style.margin = EdgeInsets{0, 0, 12, 0};
  // The corner hit test needs the canvas width; layout knows it, so painting
  // does not have to record it.
  histogram.onLayout = [&app](float, float, float w, float) {
    app.controller.ui.setHistCanvasWidth(w);
  };
  histogram.onPaint = [&app = std::as_const(app)](CanvasContext &ctx) {
    paintHistogram(app, ctx);
  };
  histogram.style.cursor = Cursor::Pointer;
  histogram.onPointerDown = [&app](PointerEvent &e) {
    if (e.button != MouseButton::Left)
      return;
    e.stopPropagation();
    app.controller.ui.closeMenus();
    // The top corners toggle the clipping overlays; anywhere else cycles the
    // view (histogram / waveform / vectorscope). No picture: nothing happens.
    app.controller.ui.clickHistogram(e.x, e.y);
  };
  histogram.canvasDamage = pollDamage(app, [&app] {
    static uint32_t lastPainted = 0;
    static int lastActivity = kNeverSeenActivity;
    // pumpFrame's prepare stage has already rebuilt the histogram this frame.
    // Also repaint when the sidebar is switched or reopened, in case it
    // was hidden while the picture changed.
    const bool tabChanged = app.state.ui.activeActivity != lastActivity;
    lastActivity = app.state.ui.activeActivity;
    if (app.state.ui.analysis.histVersion == lastPainted && !tabChanged)
      return false;
    lastPainted = app.state.ui.analysis.histVersion;
    return true;
  });

  return histogram;
}