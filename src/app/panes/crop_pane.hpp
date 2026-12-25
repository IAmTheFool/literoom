// app/panes/crop_pane.hpp: the Crop pane (buildCropPane)
#pragma once

#include <cmath>      // std::lround
#include <cstddef>    // size_t
#include <functional> // std::function
#include <initializer_list>
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display,
                      // EdgeInsets, FontWeight

#include "app/app.hpp" // App
#include "app/constants/activity.hpp"    // kCropActivity
#include "app/constants/theme.hpp"       // kColorTextMid, kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor
#include "app/state/state.hpp"           // kCropAspects
#include "app/widgets/widgets.hpp"       // sidebarButton, buildSliderRow, registerTextField

// One overlay choice: a small button that shares its row.
inline View cropOverlayChip(App &app, const char *label, CropOverlay kind) {
  View chip;
  chip.style.flexGrow = 1;
  chip.style.height = Size::pixel(24);
  chip.style.borderRadius = 4.0f;
  chip.style.justifyContent = Justify::Center;
  chip.style.alignItems = Align::Center;
  chip.style.hoverColor = kColorActivityHover;
  chip.style.backgroundColor = std::function<Color()>([&app, kind] {
    return app.state.editor.crop.overlay == kind ? kColorActivityActive
                                                 : kColorActivityBarBg;
  });
  chip.onClick = [&app, kind] { app.controller.crop.setOverlay(kind); };
  Text t;
  t.label = std::string(label);
  t.fontSize = 11.0f;
  t.wrap = TextWrap::NoWrap;
  t.color = kColorTextDark;
  chip.addChild(std::move(t));
  return chip;
}

// -- "Crop" pane: aspect-ratio presets and a custom one, guide overlay, dimming, a live readout, and the
// Apply/Reset/Remove buttons. The selection itself is drawn and dragged
// directly on the canvas (paintCropOverlay / CropController::press /
// drag).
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
    return app.state.editor.chain.image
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
        kCropAspects[i].label, [i, &app] { app.controller.crop.setAspect(i); },
        [i, &app] { return app.state.editor.crop.aspectIdx == i; }));

  {
    TextInput ti;
    ti.placeholder = "Custom, e.g. 5:4 or 2.35";
    ti.fontSize = 13.0f;
    ti.textColor = kColorTextDark;
    ti.placeholderColor = kColorTextMuted;
    ti.caretColor = kColorTextDark;
    ti.borderColor = kColorDividerHover;
    ti.focusedBorderColor = Color{90, 150, 235, 255};
    ti.style.width = Size::full();
    ti.style.height = Size::pixel(28);
    ti.style.flexShrink = 0;
    ti.style.borderWidth = 1.0f;
    ti.style.borderRadius = 4.0f;
    ti.style.backgroundColor = kColorActivityBarBg;
    ti.onSubmit = [&app](const std::string &s) { app.controller.crop.setCustomAspect(s); };
    app.controller.ui.bindCropRatio(ti.state);
    cropPane.addChild(std::move(ti));
    registerTextField(app, app.state.ui.names.cropRatio, cropPane.children.back());
  }
  cropPane.addChild(sidebarButton(
      "Use custom ratio",
      [&app] {
        const auto &field = app.state.ui.names.cropRatio;
        app.controller.crop.setCustomAspect(field ? field->text : std::string());
      },
      [&app] { return app.state.editor.crop.aspectIdx == kCropCustomAspect; }));

  Text ratioError;
  ratioError.label = std::string("Enter a ratio from 1:10 to 10:1.");
  ratioError.fontSize = 12.0f;
  ratioError.color = kColorTextMuted;
  ratioError.style.display = std::function<Display()>([&app] {
    return app.state.editor.crop.ratioRejected ? Display::Flex : Display::None;
  });
  cropPane.addChild(std::move(ratioError));

  Text overlayTitle;
  overlayTitle.label = std::string("Overlay");
  overlayTitle.fontSize = 12.0f;
  overlayTitle.fontWeight = FontWeight::SemiBold;
  overlayTitle.color = kColorTextMuted;
  overlayTitle.style.margin = EdgeInsets{8, 0, 0, 0};
  cropPane.addChild(std::move(overlayTitle));

  auto overlayRow = [&app](std::initializer_list<std::pair<const char *, CropOverlay>> chips) {
    View row;
    row.style.width = Size::full();
    row.style.direction = FlexDirection::Row;
    row.style.gap = 2.0f;
    for (const auto &[label, kind] : chips)
      row.addChild(cropOverlayChip(app, label, kind));
    return row;
  };
  cropPane.addChild(overlayRow({{"Thirds", CropOverlay::Thirds},
                                {"Grid", CropOverlay::Grid},
                                {"Golden", CropOverlay::Golden}}));
  cropPane.addChild(overlayRow({{"Diagonal", CropOverlay::Diagonal},
                                {"Center", CropOverlay::Center},
                                {"None", CropOverlay::None}}));

  SliderSpec dim;
  dim.name = "Outside dimming";
  dim.lo = 0.0f;
  dim.hi = 100.0f;
  dim.get = [&app] { return static_cast<float>(app.state.editor.crop.outsideDim); };
  dim.set = [&app](float v) { app.controller.crop.setOutsideDim(v); };
  dim.format = [](float v) { return std::to_string(static_cast<int>(std::lround(v))) + "%"; };
  dim.affectsPixels = false;
  cropPane.addChild(buildSliderRow(app, dim));

  Text cropInfo;
  cropInfo.label = std::function<std::string()>([&app]() -> std::string {
    if (!app.state.editor.chain.image)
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
      [&app] { return !app.controller.chain.geometryBusy(); }));
  cropPane.addChild(sidebarButton("Reset Selection", [&app] {
    app.controller.crop.resetSelection();
    app.controller.editor.repaint();
  }));
  cropPane.addChild(sidebarButton(
      "Remove Crop", [&app] { app.controller.editor.removeCrop(); }, {}, false,
      [&app] { return !app.controller.chain.geometryBusy(); }));

  return cropPane;
}