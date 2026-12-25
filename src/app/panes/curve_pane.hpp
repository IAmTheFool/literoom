// app/panes/curve_pane.hpp: the Curve pane (buildCurvePane)
#pragma once

#include <cmath>      // std::lround
#include <cstdint>    // uint32_t
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Justify, Align,
                      // Cursor, CanvasContext, FontWeight, Color

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kCurveActivity, kNeverSeenActivity
#include "app/constants/layout.hpp" // kCurveSizePx, kCurveTabW
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark, kColorTextFaint,
                                   // kColorTextMid
#include "app/controller/controller.hpp" // controller.ui, controller.look
#include "app/widgets/curve_editor.hpp"   // paintCurve, curveActiveCurve, curveChannelName
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"        // bindDrag, sidebarButton
#include "engine/color/curves.hpp" // CurveChannel, kCurveChannelCount, identityCurve

// -- "Curve" pane: the parametric curve (region and split sliders) and the point
// tone curves — RGB (master) plus per-channel R, G, B, one
// tab each. Click the plot to add a point, drag to move it, right-click a
// point to delete it. The whole gesture (add + drag, or a plain drag) is one
// undo step; the edited channel's histogram sits behind the curve, and
// other channels' curves that have been changed stay visible, dimmed.
inline View buildCurvePane(App &app) {
  View curvePane;
  curvePane.style.width = Size::full();
  curvePane.style.direction = FlexDirection::Column;
  curvePane.style.gap = 8.0f;
  curvePane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kCurveActivity ? Display::Flex
                                                  : Display::None;
  });

  // Point curves or the parametric curve. A bullet marks one that has been changed.
  View modeTabs;
  modeTabs.style.direction = FlexDirection::Row;
  modeTabs.style.gap = 4.0f;
  modeTabs.style.width = Size::pixel(kCurveSizePx);
  modeTabs.style.flexShrink = 0;
  for (const bool parametric : {false, true}) {
    View tab;
    tab.style.width = Size::pixel((kCurveSizePx - 4.0f) / 2.0f);
    tab.style.height = Size::pixel(26);
    tab.style.flexShrink = 0;
    tab.style.borderRadius = 4.0f;
    tab.style.justifyContent = Justify::Center;
    tab.style.alignItems = Align::Center;
    tab.style.hoverColor = kColorActivityHover;
    tab.style.backgroundColor = std::function<Color()>([parametric, &app]() -> Color {
      return app.state.ui.curve.parametric == parametric ? kColorDropdownRowHover
                                                         : kColorActivityBarBg;
    });
    tab.style.borderWidth = std::function<float()>([parametric, &app] {
      return app.state.ui.curve.parametric == parametric ? 1.0f : 0.0f;
    });
    tab.style.borderColor = kColorDividerHover;
    tab.onClick = [parametric, &app] { app.controller.ui.setCurveParametric(parametric); };

    Text text;
    text.label = std::function<std::string()>([parametric, &app]() -> std::string {
      const auto &adjust = app.state.editor.adjust;
      bool changed = false;
      if (parametric)
        changed = !(adjust.parametric() == ParamCurve{});
      else
        for (int c = 0; c < static_cast<int>(kCurveChannelCount); ++c)
          changed = changed || !(adjust.curve(static_cast<CurveChannel>(c)) == identityCurve());
      std::string name = parametric ? "Parametric" : "Point";
      if (changed)
        name += " \u2022";
      return name;
    });
    text.fontSize = 12.0f;
    text.fontWeight = FontWeight::SemiBold;
    text.color = kColorTextDark;
    tab.addChild(std::move(text));
    modeTabs.addChild(std::move(tab));
  }
  curvePane.addChild(std::move(modeTabs));

  // Shown in one of the two modes only.
  auto onlyIn = [&app](bool parametric, View &v) {
    v.style.display = std::function<Display()>([parametric, &app] {
      return app.state.ui.curve.parametric == parametric ? Display::Flex : Display::None;
    });
  };

  // Channel tabs. A bullet after a name marks a curve that has been changed,
  // so an edit on a channel you've since switched away from isn't forgotten.
  View curveTabs;
  curveTabs.style.direction = FlexDirection::Row;
  curveTabs.style.gap = 4.0f;
  curveTabs.style.width = Size::pixel(kCurveSizePx);
  curveTabs.style.flexShrink = 0;
  for (int c = 0; c < static_cast<int>(kCurveChannelCount); ++c) {
    const auto ch = static_cast<CurveChannel>(c);
    View tab;
    tab.style.width = Size::pixel(kCurveTabW);
    tab.style.height = Size::pixel(26);
    tab.style.flexShrink = 0;
    tab.style.borderRadius = 4.0f;
    tab.style.justifyContent = Justify::Center;
    tab.style.alignItems = Align::Center;
    tab.style.hoverColor = kColorActivityHover;
    tab.style.backgroundColor = std::function<Color()>([ch, &app]() -> Color {
      return app.state.ui.curve.channel == ch ? kColorDropdownRowHover
                                         : kColorActivityBarBg;
    });
    tab.style.borderWidth = std::function<float()>(
        [ch, &app] { return app.state.ui.curve.channel == ch ? 1.0f : 0.0f; });
    tab.style.borderColor = kColorDividerHover;
    tab.onClick = [ch, &app] { app.controller.ui.setCurveChannel(ch); };

    Text tabText;
    tabText.label = std::function<std::string()>([ch, &app]() -> std::string {
      std::string name = ch == CurveChannel::Master  ? "RGB"
                         : ch == CurveChannel::Red   ? "R"
                         : ch == CurveChannel::Green ? "G"
                                                     : "B";
      if (!(app.state.editor.adjust.curve(ch) == identityCurve()))
        name += " \u2022";
      return name;
    });
    tabText.fontSize = 12.0f;
    tabText.fontWeight = FontWeight::SemiBold;
    tabText.color = ch == CurveChannel::Master  ? kColorTextDark
                    : ch == CurveChannel::Red   ? Color{235, 95, 95, 255}
                    : ch == CurveChannel::Green ? Color{95, 200, 115, 255}
                                                : Color{115, 155, 255, 255};
    tab.addChild(std::move(tabText));
    curveTabs.addChild(std::move(tab));
  }
  onlyIn(false, curveTabs);
  curvePane.addChild(std::move(curveTabs));

  View curveCanvas;
  curveCanvas.isCanvas = true;
  curveCanvas.style.width = Size::pixel(kCurveSizePx);
  curveCanvas.style.height = Size::pixel(kCurveSizePx);
  curveCanvas.style.flexShrink = 0;
  curveCanvas.onPaint = [&app = std::as_const(app)](CanvasContext &ctx) {
    paintCurve(app.state, ctx);
  };
  curveCanvas.canvasDamage = pollDamage(app, [&app] {
    static uint32_t lastPainted = 0;
    static int lastActivity = kNeverSeenActivity;
    // Every image recompute bumps histVersion, which covers curve edits,
    // undo/redo, and a newly opened image.
    app.controller.ui.recomputeIfStale();
    const bool tabChanged = app.state.ui.activeActivity != lastActivity;
    lastActivity = app.state.ui.activeActivity;
    const bool uiDirty =
        app.controller.ui.consumeCurveUiDirty(); // channel switch / point selection
    if (app.state.ui.analysis.histVersion == lastPainted && !tabChanged && !uiDirty)
      return false;
    lastPainted = app.state.ui.analysis.histVersion;
    return true;
  });
  bindDrag(app, 
      curveCanvas,
      [&app](float lx, float ly) { app.controller.look.curvePress(lx, ly); },
      [&app](float lx, float ly) { app.controller.look.curveDrag(lx, ly); },
      [&app] { app.controller.look.curveEnd(); },
      [&app](float lx, float ly) { app.controller.look.curveRightPress(lx, ly); },
      Cursor::Crosshair);
  curvePane.addChild(std::move(curveCanvas));

  curvePane.addChild(sidebarButton(
      "Adjust on Picture", [&app] { app.controller.look.toggleCurveTarget(); },
      [&app] { return app.state.editor.curveTargeting; }));

  // Parametric mode: the four regions, then the splits between them.
  View paramBox;
  paramBox.style.direction = FlexDirection::Column;
  paramBox.style.gap = 8.0f;
  paramBox.style.flexShrink = 0;
  // Highlights at the top, like Lightroom. `key`: 0..3 = region, 4..6 = split.
  for (const int key : {3, 2, 1, 0, 4, 5, 6}) {
    const bool isSplit = key >= static_cast<int>(kParamRegions);
    const size_t i = static_cast<size_t>(isSplit ? key - static_cast<int>(kParamRegions) : key);
    SliderSpec s;
    static const char *const splitNames[3] = {"Shadow Split", "Midtone Split", "Highlight Split"};
    s.name = isSplit ? splitNames[i] : paramRegionName(i);
    s.lo = isSplit ? kParamSplitMin : -100.0f;
    s.hi = isSplit ? kParamSplitMax : 100.0f;
    s.get = [&app, isSplit, i] {
      const ParamCurve &p = app.state.editor.adjust.parametric();
      return isSplit ? p.split[i] : p.amount[i];
    };
    s.set = [&app, key](float v) { app.controller.look.setParametric(key, v); };
    s.format = [isSplit](float v) {
      const int n = static_cast<int>(std::lround(v));
      return (!isSplit && n > 0 ? "+" : "") + std::to_string(n);
    };
    s.onEnd = [&app] { app.controller.look.endParametricEdit(); };
    paramBox.addChild(buildSliderRow(app, s));
  }
  onlyIn(true, paramBox);
  curvePane.addChild(std::move(paramBox));

  Text curveInfo;
  curveInfo.label = std::function<std::string()>([&app]() -> std::string {
    if (app.state.ui.curve.parametric)
      return "All channels, before the point curve";
    const auto &p = curveActiveCurve(app.state);
    const std::string name = curveChannelName(app.state.ui.curve.channel);
    if (app.state.ui.curve.active >= 0 &&
        app.state.ui.curve.active < static_cast<int>(p.size()))
      return name + ": In " +
             std::to_string(
                 static_cast<int>(std::lround(p[app.state.ui.curve.active].x))) +
             "  Out " +
             std::to_string(
                 static_cast<int>(std::lround(p[app.state.ui.curve.active].y)));
    return name + ": " + std::to_string(p.size()) + " points";
  });
  curveInfo.fontSize = 13.0f;
  curveInfo.color = kColorTextMid;
  curvePane.addChild(std::move(curveInfo));

  Text curveHint1;
  curveHint1.label = std::function<std::string()>([&app]() -> std::string {
    return app.state.ui.curve.parametric ? "" : "Click: add point   Drag: move";
  });
  curveHint1.fontSize = 11.0f;
  curveHint1.color = kColorTextFaint;
  curvePane.addChild(std::move(curveHint1));
  Text curveHint2;
  curveHint2.label = std::function<std::string()>([&app]() -> std::string {
    return app.state.ui.curve.parametric ? "" : "Right-click: delete point";
  });
  curveHint2.fontSize = 11.0f;
  curveHint2.color = kColorTextFaint;
  curvePane.addChild(std::move(curveHint2));

  curvePane.addChild(sidebarButton("Reset Curve", [&app] { app.controller.look.resetCurve(); }));
  curvePane.addChild(sidebarButton("Reset All Curves",
                                  [&app] { app.controller.look.resetAllCurves(); }));

  return curvePane;
}