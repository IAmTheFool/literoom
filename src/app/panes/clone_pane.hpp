// app/panes/clone_pane.hpp: the Clone pane (buildClonePane)
#pragma once

#include <cmath>      // std::lround
#include <functional> // std::function
#include <string>     // std::string

#include "liteui.hpp"                     // View, Text, Size, FlexDirection, Display
#include "app/app.hpp"                    // App
#include "app/constants/activity.hpp"     // kCloneActivity
#include "app/constants/theme.hpp"        // kColorTextMuted
#include "app/widgets/widgets.hpp"        // buildSliderRow, SliderSpec, sidebarButton

// One Clone slider, shown as 0..100: `scale` turns that back into the spot's value.
inline View buildCloneSlider(App &app, const char *name, float CloneSpot::*field,
                             float CloneUi::*next, float lo, float hi, float scale,
                             int fieldKey) {
  SliderSpec s;
  s.name = name;
  s.lo = lo;
  s.hi = hi;
  s.affectsPixels = false; // the picture is rebuilt on release
  s.get = [&app, field, next, scale] {
    return app.controller.clone.value(field, next) / scale;
  };
  s.set = [&app, field, next, scale, fieldKey](float v) {
    app.controller.clone.setValue(field, next, v * scale, fieldKey);
  };
  s.format = [](float v) { return std::to_string(static_cast<int>(std::lround(v))); };
  s.onEnd = [&app] { app.controller.clone.endEdit(); };
  return buildSliderRow(app, s);
}

inline View buildClonePane(App &app) {
  View pane;
  pane.style.width = Size::full();
  pane.style.direction = FlexDirection::Column;
  pane.style.gap = 12.0f;
  pane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kCloneActivity ? Display::Flex : Display::None;
  });

  Text hint;
  hint.label = std::function<std::string()>([&app] {
    return std::string(app.state.editor.chain.pv2
                           ? "Clone is not available for RAW pictures yet."
                           : "Click the spot to cover, or drag from it to the area to copy.");
  });
  hint.fontSize = 11.0f;
  hint.color = kColorTextMuted;
  hint.style.width = Size::full();
  pane.addChild(std::move(hint));

  pane.addChild(sidebarButton(
      "Heal", [&app] { app.controller.clone.setHealing(true); },
      [&app] { return app.controller.clone.healing(); }));
  pane.addChild(sidebarButton(
      "Clone", [&app] { app.controller.clone.setHealing(false); },
      [&app] { return !app.controller.clone.healing(); }));

  // Size is in thousandths of the shorter side; the others are percentages.
  pane.addChild(buildCloneSlider(app, "Size", &CloneSpot::radius, &CloneUi::radius,
                                 3.0f, 250.0f, 0.001f, 0));
  pane.addChild(buildCloneSlider(app, "Feather", &CloneSpot::feather, &CloneUi::feather,
                                 0.0f, 100.0f, 0.01f, 1));
  pane.addChild(buildCloneSlider(app, "Opacity", &CloneSpot::opacity, &CloneUi::opacity,
                                 0.0f, 100.0f, 0.01f, 2));
  pane.addChild(sidebarButton("Find Another Source",
                              [&app] { app.controller.clone.findAnotherSource(); }));
  pane.addChild(sidebarButton("Deselect", [&app] { app.controller.clone.deselect(); }));
  pane.addChild(sidebarButton("Delete Spot", [&app] { app.controller.clone.deleteSelected(); }));
  pane.addChild(sidebarButton("Delete All Spots", [&app] { app.controller.clone.deleteAll(); }));
  return pane;
}
