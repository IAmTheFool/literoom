// app/shell/activity_bar.hpp: the activity bar (buildActivityBar)
#pragma once

#include <functional> // std::function
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp"            // View, Text, Size, Align, Justify, FlexDirection, EdgeInsets,
                                 // FontWeight, Color

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // Activity
#include "app/constants/layout.hpp" // kActivityBarW
#include "app/constants/theme.hpp" // kColorActivityActive, kColorActivityBarBg,
                                   // kColorActivityHover, kColorTextIcon
#include "app/controller/controller.hpp" // controller.ui.selectActivity
#include "app/state/state.hpp"

// ---- Activity bar ----
inline View buildActivityBar(App &app, const std::vector<Activity> &activities) {
  View activityBar;
  activityBar.style.width = Size::pixel(kActivityBarW);
  activityBar.style.height = Size::full();
  activityBar.style.flexShrink = 0;
  activityBar.style.direction = FlexDirection::Column;
  activityBar.style.alignItems = Align::Center;
  activityBar.style.backgroundColor = kColorActivityBarBg;
  activityBar.style.padding = EdgeInsets::all(6.0f);
  activityBar.style.gap = 10.0f;

  for (const auto &item : activities) {
    View button;
    button.style.width = Size::pixel(32);
    button.style.height = Size::pixel(32);
    button.style.borderRadius = 6.0f;
    button.style.justifyContent = Justify::Center;
    button.style.alignItems = Align::Center;
    button.style.hoverColor = kColorActivityHover;

    int id = item.id;
    button.style.backgroundColor = std::function<Color()>([id, &app] {
      return app.state.ui.activeActivity == id ? kColorActivityActive
                                        : kColorActivityBarBg;
    });
    // Toggles the tab, widens the sidebar for the color wheels and repaints
    // the canvas (the crop overlay shows only while the Crop pane is open).
    button.onClick = [id, &app] { app.controller.ui.selectActivity(id); };

    Text icon;
    icon.label = item.icon;
    icon.fontSize = 15.0f;
    icon.fontWeight = FontWeight::SemiBold;
    icon.color = kColorTextIcon;
    button.addChild(std::move(icon));

    activityBar.addChild(std::move(button));
  }

  return activityBar;
}