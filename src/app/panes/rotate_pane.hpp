// app/panes/rotate_pane.hpp: the Rotate pane (buildRotatePane)
#pragma once
#include "engine/detail/upright.hpp" // UprightMode

#include <cstdio>     // std::snprintf
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Justify, Align,
                      // FontWeight, Display, EdgeInsets

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kRotateActivity
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorTextDark,
                                   // kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"  // SliderSpec, buildSliderRow, sidebarButton
#include "engine/core/geometry.hpp" // GeoOp, kAngleMax

// -- "Rotate" pane: 90-degree turns, mirrors, and a reset. Lossless (pure
// pixel moves) and each button press is one undo step.
inline View buildRotatePane(App &app) {
  View rotatePane;
  rotatePane.style.width = Size::full();
  rotatePane.style.direction = FlexDirection::Column;
  rotatePane.style.gap = 6.0f;
  rotatePane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kRotateActivity ? Display::Flex
                                                      : Display::None;
  });

  Text rotateHint;
  rotateHint.label = std::function<std::string()>([&app]() -> std::string {
    return app.state.editor.chain.image
               ? "Turn or flip the whole image, or straighten it with "
                 "the angle slider. Straightening clears any crop."
               : "Open an image to rotate it.";
  });
  rotateHint.fontSize = 12.0f;
  rotateHint.color = kColorTextMuted;
  rotateHint.style.margin = EdgeInsets{0, 0, 6, 0};
  rotateHint.style.width = Size::full();
  rotatePane.addChild(std::move(rotateHint));

  const auto geoIdle = [&app] { return !app.controller.chain.geometryBusy(); };
  rotatePane.addChild(sidebarButton(
      "\u21BA  Rotate Left 90\u00B0",
      [&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCCW); }, {}, false,
      geoIdle));
  rotatePane.addChild(sidebarButton(
      "\u21BB  Rotate Right 90\u00B0",
      [&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCW); }, {}, false,
      geoIdle));
  rotatePane.addChild(sidebarButton(
      "\u2194  Flip Horizontal",
      [&app] { app.controller.editor.applyGeoOp(GeoOp::FlipH); }, {}, false, geoIdle));
  rotatePane.addChild(sidebarButton(
      "\u2195  Flip Vertical",
      [&app] { app.controller.editor.applyGeoOp(GeoOp::FlipV); }, {}, false, geoIdle));
  rotatePane.addChild(sidebarButton(
      "Reset Turns & Flips", [&app] { app.controller.editor.resetOrientation(); }, {},
      false, geoIdle));

  // ---- Straighten: arbitrary angle ----
  Text straightenTitle;
  straightenTitle.label = std::string("Straighten");
  straightenTitle.fontSize = 12.0f;
  straightenTitle.fontWeight = FontWeight::SemiBold;
  straightenTitle.color = kColorTextMuted;
  straightenTitle.style.margin = EdgeInsets{10, 0, 0, 0};
  rotatePane.addChild(std::move(straightenTitle));

  SliderSpec angleSlider;
  angleSlider.name = "Angle";
  angleSlider.lo = -kAngleMax;
  angleSlider.hi = kAngleMax;
  angleSlider.get = [&app] { return app.state.editor.adjust.angle(); };
  angleSlider.set = [&app](float v) { app.controller.editor.setAngleFromSlider(v); };
  angleSlider.format = [](float v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f\u00B0", static_cast<double>(v));
    return std::string(buf);
  };
  angleSlider.isAngle = true;
  rotatePane.addChild(buildSliderRow(app, angleSlider));

  // Fine adjustment: the track is ~0.6 degrees per pixel, too coarse for
  // levelling a horizon, so step buttons sit right under it.
  auto nudgeBtn = [&app](const std::string &label, float delta) {
    View v;
    v.style.width = Size::pixel(36);
    v.style.height = Size::pixel(26);
    v.style.flexShrink = 0;
    v.style.borderRadius = 4.0f;
    v.style.justifyContent = Justify::Center;
    v.style.alignItems = Align::Center;
    v.style.backgroundColor = kColorActivityBarBg;
    v.style.hoverColor = kColorActivityHover;
    v.onClick = [delta, &app] { app.controller.editor.nudgeAngle(delta); };
    Text t;
    t.label = label;
    t.fontSize = 11.0f;
    t.color = kColorTextDark;
    v.addChild(std::move(t));
    return v;
  };
  View nudgeRow;
  nudgeRow.style.direction = FlexDirection::Row;
  nudgeRow.style.gap = 3.0f;
  nudgeRow.addChild(nudgeBtn("-1\u00B0", -1.0f));
  nudgeRow.addChild(nudgeBtn("-0.1\u00B0", -0.1f));
  nudgeRow.addChild(nudgeBtn("+0.1\u00B0", 0.1f));
  nudgeRow.addChild(nudgeBtn("+1\u00B0", 1.0f));
  rotatePane.addChild(std::move(nudgeRow));

  Text cornersTitle;
  cornersTitle.label = std::string("Corners");
  cornersTitle.fontSize = 12.0f;
  cornersTitle.fontWeight = FontWeight::SemiBold;
  cornersTitle.color = kColorTextMuted;
  cornersTitle.style.margin = EdgeInsets{4, 0, 0, 0};
  rotatePane.addChild(std::move(cornersTitle));

  rotatePane.addChild(sidebarButton(
      "Auto-crop empty corners", [&app] { app.controller.editor.setCornerMode(false); },
      [&app] { return !app.state.editor.adjust.expand(); }));
  rotatePane.addChild(sidebarButton(
      "Keep full canvas", [&app] { app.controller.editor.setCornerMode(true); },
      [&app] { return app.state.editor.adjust.expand(); }));
  rotatePane.addChild(sidebarButton(
      "Reset Angle", [&app] { app.controller.editor.setAngleDiscrete(0.0f); }));

  // ---- Transform: perspective ----
  Text transformTitle;
  transformTitle.label = std::string("Transform");
  transformTitle.fontSize = 12.0f;
  transformTitle.fontWeight = FontWeight::SemiBold;
  transformTitle.color = kColorTextMuted;
  transformTitle.style.margin = EdgeInsets{10, 0, 0, 0};
  rotatePane.addChild(std::move(transformTitle));

  for (UprightMode mode : {UprightMode::Auto, UprightMode::Level, UprightMode::Vertical,
                           UprightMode::Full})
    rotatePane.addChild(sidebarButton(
        std::string("Upright: ") + uprightName(mode),
        [&app, mode] { app.controller.editor.applyUpright(mode); }, {}, false, geoIdle));

  auto perspSlider = [&app](const char *name, float Perspective::*field, float range, int key) {
    SliderSpec s;
    s.name = name;
    s.lo = -range;
    s.hi = range;
    s.isAngle = true; // previewed on the small oriented picture, like Angle
    s.get = [&app, field] { return app.state.editor.adjust.perspective().*field; };
    s.set = [&app, field, key](float v) {
      app.controller.editor.setPerspectiveValue(field, v, key);
    };
    s.format = [](float v) {
      char buf[16];
      std::snprintf(buf, sizeof buf, "%.0f", static_cast<double>(v));
      return std::string(buf);
    };
    s.onEnd = [&app] { app.controller.editor.endPerspectiveEdit(); };
    return buildSliderRow(app, s);
  };
  rotatePane.addChild(perspSlider("Vertical", &Perspective::vertical, kPerspMax, 0));
  rotatePane.addChild(perspSlider("Horizontal", &Perspective::horizontal, kPerspMax, 1));
  rotatePane.addChild(perspSlider("Aspect", &Perspective::aspect, kPerspMax, 2));
  rotatePane.addChild(perspSlider("Scale", &Perspective::scale, kPerspScaleMax, 3));
  rotatePane.addChild(perspSlider("X Offset", &Perspective::x, kPerspMax, 4));
  rotatePane.addChild(perspSlider("Y Offset", &Perspective::y, kPerspMax, 5));
  rotatePane.addChild(sidebarButton(
      "Reset Transform", [&app] { app.controller.editor.resetTransform(); }));

  // ---- Lens correction (manual) ----
  Text lensTitle;
  lensTitle.label = std::string("Lens Correction");
  lensTitle.fontSize = 12.0f;
  lensTitle.fontWeight = FontWeight::SemiBold;
  lensTitle.color = kColorTextMuted;
  lensTitle.style.margin = EdgeInsets{10, 0, 0, 0};
  rotatePane.addChild(std::move(lensTitle));
  auto lensSlider = [&app](const char *name, float LensFix::*field, int key) {
    SliderSpec s;
    s.name = name;
    s.lo = -100.0f;
    s.hi = 100.0f;
    s.affectsPixels = false; // rebuilt on release
    s.get = [&app, field] { return app.state.editor.adjust.lens().*field; };
    s.set = [&app, field, key](float v) { app.controller.editor.setLensValue(field, v, key); };
    s.format = [](float v) {
      char buf[16];
      std::snprintf(buf, sizeof buf, "%.0f", static_cast<double>(v));
      return std::string(buf);
    };
    s.onEnd = [&app] { app.controller.editor.endLensEdit(); };
    return buildSliderRow(app, s);
  };
  Text profileName;
  profileName.label = std::function<std::string()>([&app] {
    const LensProfile &p = app.state.editor.adjust.lens().profile;
    return p.on() ? p.name : std::string("No lens profile");
  });
  profileName.fontSize = 11.0f;
  profileName.color = kColorTextMuted;
  profileName.style.width = Size::full();
  rotatePane.addChild(std::move(profileName));
  rotatePane.addChild(sidebarButton("Apply Lens Profile",
                                    [&app] { app.controller.editor.applyLensProfile(); }));
  // The manual list, a page at a time. A row's text follows the list, so the rows are fixed.
  constexpr int kLensRows = 6;
  rotatePane.addChild(sidebarButton(
      "Choose Lens...", [&app] { app.controller.editor.toggleLensList(); },
      [&app] { return !app.state.editor.lensChoices.lenses.empty(); }));
  auto rowIndex = [&app](int row) {
    return static_cast<size_t>(app.state.editor.lensChoices.page * kLensRows + row);
  };
  for (int row = 0; row < kLensRows; ++row) {
    View item;
    item.style.width = Size::full();
    item.style.flexShrink = 0;
    item.style.borderRadius = 4.0f;
    item.style.padding = EdgeInsets{4, 8, 4, 8};
    item.style.hoverColor = kColorActivityHover;
    item.style.display = std::function<Display()>([&app, rowIndex, row] {
      return rowIndex(row) < app.state.editor.lensChoices.lenses.size() ? Display::Flex
                                                                        : Display::None;
    });
    item.onClick = [&app, rowIndex, row] { app.controller.editor.chooseLens(rowIndex(row)); };
    Text label;
    label.label = std::function<std::string()>([&app, rowIndex, row] {
      const auto &list = app.state.editor.lensChoices.lenses;
      const size_t i = rowIndex(row);
      return i < list.size() ? list[i]->maker + " " + list[i]->model : std::string();
    });
    label.fontSize = 11.0f;
    label.color = kColorTextDark;
    label.style.width = Size::full();
    item.addChild(std::move(label));
    rotatePane.addChild(std::move(item));
  }
  View pager;
  pager.style.width = Size::full();
  pager.style.direction = FlexDirection::Column;
  pager.style.gap = 4.0f;
  pager.style.flexShrink = 0;
  pager.style.display = std::function<Display()>([&app] {
    return app.state.editor.lensChoices.lenses.size() > static_cast<size_t>(kLensRows)
               ? Display::Flex
               : Display::None;
  });
  pager.addChild(sidebarButton("More Lenses",
                               [&app] { app.controller.editor.pageLensList(1, kLensRows); }));
  pager.addChild(sidebarButton("Previous Lenses",
                               [&app] { app.controller.editor.pageLensList(-1, kLensRows); }));
  rotatePane.addChild(std::move(pager));

  Text lensHint;
  lensHint.label = std::string("If your camera already corrects its JPEGs, a profile would "
                               "correct them twice.");
  lensHint.fontSize = 10.0f;
  lensHint.color = kColorTextMuted;
  lensHint.style.width = Size::full();
  rotatePane.addChild(std::move(lensHint));
  rotatePane.addChild(sidebarButton("Remove Profile",
                                    [&app] { app.controller.editor.removeLensProfile(); }));
  rotatePane.addChild(lensSlider("Distortion", &LensFix::distortion, 0));
  rotatePane.addChild(lensSlider("Vignetting", &LensFix::vignetting, 1));
  rotatePane.addChild(lensSlider("Red / Cyan", &LensFix::redCyan, 2));
  rotatePane.addChild(lensSlider("Blue / Yellow", &LensFix::blueYellow, 3));
  rotatePane.addChild(
      sidebarButton("Reset Lens", [&app] { app.controller.editor.resetLens(); }));

  return rotatePane;
}
