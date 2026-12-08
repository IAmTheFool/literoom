// app/shell/status_bar.hpp: the status bar (buildStatusBar)
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, EdgeInsets, Align, Justify,
                      // FlexDirection, TextWrap, Color

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kStatusBarH, kZoomStep
#include "app/constants/theme.hpp" // kColorStatusBarBg, kColorStatusError, kColorStatusHover,
                                   // kColorWhite
#include "app/controller/controller.hpp" // controller.editor.setZoom
#include "app/state/state.hpp"
#include "app/services/saved_edits.hpp"  // pictureLabel

// Status bar: image info on the left, zoom controls on the right.
inline View buildStatusBar(App &app) {
  View statusBar;
  statusBar.style.width = Size::full();
  statusBar.style.height = Size::pixel(kStatusBarH);
  statusBar.style.flexShrink = 0;
  statusBar.style.direction = FlexDirection::Row;
  statusBar.style.alignItems = Align::Center;
  statusBar.style.justifyContent = Justify::SpaceBetween;
  statusBar.style.backgroundColor = kColorStatusBarBg;
  statusBar.style.padding = EdgeInsets{0, 10, 0, 12};

  Text statusLeft;
  statusLeft.label = std::function<std::string()>([&app] {
    std::string s = app.state.editor.chain.image
                        ? pictureLabel(app.state.editor.imagePath) + "  —  " +
                              std::to_string(app.state.editor.chain.image->width) + " x " +
                              std::to_string(app.state.editor.chain.image->height) + " px"
                        : std::string("No image open");
    if (app.state.editor.chain.image && app.state.editor.view.compare == CompareMode::Before)
      s += "     •     Before (press \\ to return)";
    else if (app.state.editor.chain.image && app.state.editor.view.compare == CompareMode::Split)
      s += "     •     Before | After (Y to close, drag to move the line)";
    if (!app.state.ui.statusMsg.empty())
      s += "     •     " + app.state.ui.statusMsg;
    return s;
  });
  statusLeft.fontSize = 12.0f;
  statusLeft.wrap = TextWrap::NoWrap; // one line, even with a long message
  statusLeft.color = std::function<Color()>(
      [&app] { return app.state.ui.statusIsError ? kColorStatusError : kColorWhite; });
  statusBar.addChild(std::move(statusLeft));

  // Right side of the status bar: zoom controls.
  auto statusGlyphBtn = [](const std::string &label,
                           std::function<void()> onClick) {
    View v;
    v.style.width = Size::pixel(20);
    v.style.height = Size::pixel(20);
    v.style.borderRadius = 3.0f;
    v.style.justifyContent = Justify::Center;
    v.style.alignItems = Align::Center;
    v.style.hoverColor = kColorStatusHover;
    v.onClick = std::move(onClick);
    Text t;
    t.label = label;
    t.fontSize = 12.0f;
    t.color = kColorWhite;
    v.addChild(std::move(t));
    return v;
  };

  View zoomControls;
  zoomControls.style.direction = FlexDirection::Row;
  zoomControls.style.alignItems = Align::Center;
  zoomControls.style.gap = 4.0f;

  // RGB under the cursor: swatch + values. Fixed width so the zoom controls
  // to its right never shift as the numbers change.
  View rgbReadout;
  rgbReadout.style.width = Size::pixel(176);
  rgbReadout.style.direction = FlexDirection::Row;
  rgbReadout.style.alignItems = Align::Center;
  rgbReadout.style.gap = 6.0f;
  rgbReadout.style.margin = EdgeInsets{0, 14, 0, 0};

  View rgbSwatch;
  rgbSwatch.style.width = Size::pixel(12);
  rgbSwatch.style.height = Size::pixel(12);
  rgbSwatch.style.flexShrink = 0;
  rgbSwatch.style.borderRadius = 2.0f;
  rgbSwatch.style.backgroundColor = std::function<Color()>([&app]() -> Color {
    return app.state.ui.analysis.hoverValid
               ? Color{app.state.ui.analysis.hoverR, app.state.ui.analysis.hoverG, app.state.ui.analysis.hoverB, 255}
               : Color{0, 0, 0, 0};
  });
  rgbReadout.addChild(std::move(rgbSwatch));

  Text rgbText;
  rgbText.label = std::function<std::string()>([&app] {
    if (!app.state.ui.analysis.hoverValid)
      return std::string();
    return "R " + std::to_string(app.state.ui.analysis.hoverR) + "  G " +
           std::to_string(app.state.ui.analysis.hoverG) + "  B " + std::to_string(app.state.ui.analysis.hoverB);
  });
  rgbText.fontSize = 12.0f;
  rgbText.wrap = TextWrap::NoWrap;
  rgbText.color = kColorWhite;
  rgbReadout.addChild(std::move(rgbText));
  zoomControls.addChild(std::move(rgbReadout));

  zoomControls.addChild(
      statusGlyphBtn("-", [&app] {
        app.controller.viewport.setZoom(app.state.editor.view.zoomDev / kZoomStep);
      }));

  Text zoomLabel;
  zoomLabel.label = [&app] {
    return std::to_string(static_cast<int>(app.state.editor.view.zoomDev * 100.0f + 0.5f)) +
           "%";
  };
  zoomLabel.fontSize = 12.0f;
  zoomLabel.color = kColorWhite;
  zoomLabel.style.margin = EdgeInsets{0, 4, 0, 4};
  zoomControls.addChild(std::move(zoomLabel));

  zoomControls.addChild(
      statusGlyphBtn("+", [&app] {
        app.controller.viewport.setZoom(app.state.editor.view.zoomDev * kZoomStep);
      }));

  View zoomResetSpacer;
  zoomResetSpacer.style.width = Size::pixel(6);
  zoomControls.addChild(std::move(zoomResetSpacer));

  View zoomResetBtn;
  zoomResetBtn.style.justifyContent = Justify::Center;
  zoomResetBtn.style.alignItems = Align::Center;
  zoomResetBtn.style.hoverColor = kColorStatusHover;
  zoomResetBtn.style.borderRadius = 3.0f;
  zoomResetBtn.style.padding = EdgeInsets{2, 6, 2, 6};
  zoomResetBtn.onClick = [&app] { app.controller.viewport.setZoom(1.0f); };
  {
    Text t;
    t.label = std::string("100%");
    t.fontSize = 12.0f;
    t.color = kColorWhite;
    zoomResetBtn.addChild(std::move(t));
  }
  zoomControls.addChild(std::move(zoomResetBtn));

  statusBar.addChild(std::move(zoomControls));

  return statusBar;
}