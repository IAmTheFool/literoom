// app/panes/crop_pane.hpp: the Crop pane (buildCropPane)
#pragma once

#include <cmath>      // std::lround
#include <cstddef>    // size_t
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display,
                      // EdgeInsets, FontWeight

#include "app/app.hpp" // App
#include "app/constants/activity.hpp"    // kCropActivity
#include "app/constants/theme.hpp"       // kColorTextMid, kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor
#include "app/state/state.hpp"           // kCropAspects
#include "app/widgets/widgets.hpp"       // sidebarButton

// -- "Crop" pane: aspect-ratio presets, a live readout, and the
// Apply/Reset/Remove buttons. The selection itself is drawn and dragged
// directly on the canvas (paintCropOverlay / EditorController::cropPress /
// cropDrag).
inline View buildCropPane(App &app) {
  View cropPane;
  cropPane.style.width = Size::full();
  cropPane.style.direction = FlexDirection::Column;
  cropPane.style.gap = 6.0f;
  cropPane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kCropActivity ? Display::Flex
                                                    : Display::None;
  });

  Text cropHint;
  cropHint.label = std::function<std::string()>([&app]() -> std::string {
    return app.state.editor.image
               ? "Drag on the image to choose an area. Drag the handles to "
                 "resize, or the inside to move."
               : "Open an image to crop it.";
  });
  cropHint.fontSize = 12.0f;
  cropHint.color = kColorTextMuted;
  cropHint.style.margin = EdgeInsets{0, 0, 6, 0};
  cropHint.style.width = Size::full();
  cropPane.addChild(std::move(cropHint));

  Text cropAspectTitle;
  cropAspectTitle.label = std::string("Aspect ratio");
  cropAspectTitle.fontSize = 12.0f;
  cropAspectTitle.fontWeight = FontWeight::SemiBold;
  cropAspectTitle.color = kColorTextMuted;
  cropPane.addChild(std::move(cropAspectTitle));

  for (size_t i = 0; i < kCropAspects.size(); ++i)
    cropPane.addChild(sidebarButton(
        kCropAspects[i].label, [i, &app] { app.controller.editor.setCropAspect(i); },
        [i, &app] { return app.state.editor.crop.aspectIdx == i; }));

  Text cropInfo;
  cropInfo.label = std::function<std::string()>([&app]() -> std::string {
    if (!app.state.editor.image)
      return std::string();
    const int w = static_cast<int>(
        std::lround(app.state.editor.crop.r - app.state.editor.crop.l));
    const int h = static_cast<int>(
        std::lround(app.state.editor.crop.b - app.state.editor.crop.t));
    return "Selection: " + std::to_string(w) + " x " + std::to_string(h) +
           " px";
  });
  cropInfo.fontSize = 13.0f;
  cropInfo.color = kColorTextMid;
  cropInfo.style.margin = EdgeInsets{8, 0, 4, 0};
  cropPane.addChild(std::move(cropInfo));

  cropPane.addChild(sidebarButton(
      "Apply Crop", [&app] { app.controller.editor.applyCrop(); }, {}, true,
      [&app] { return !app.controller.editor.geometryBusy(); }));
  cropPane.addChild(sidebarButton("Reset Selection", [&app] {
    app.controller.editor.resetCropSelection();
    app.controller.editor.repaint();
  }));
  cropPane.addChild(sidebarButton(
      "Remove Crop", [&app] { app.controller.editor.removeCrop(); }, {}, false,
      [&app] { return !app.controller.editor.geometryBusy(); }));

  return cropPane;
}