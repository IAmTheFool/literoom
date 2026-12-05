// app/panes/grade_pane.hpp: the Color Grade pane (buildGradePane)
#pragma once

#include <cmath>      // std::lround, std::round
#include <cstdio>     // std::snprintf
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Justify, Align,
                      // FontWeight, Display, Color

#include "app/app.hpp" // App
#include "app/widgets/color_ui.hpp"  // buildGradeThreeWay, buildGradeSingle,
                             // gradeRangeName, kGradeTabW
#include "app/controller/controller.hpp" // controller.ui, controller.look
#include "app/constants/activity.hpp" // kColorGradingActivity
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark, kColorTextMid
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"       // SliderSpec, buildSliderRow, sidebarButton
#include "engine/color/color_grade.hpp" // GradeWheel, ColorGrade

// -- "Color Grade" pane: 3-way / single-range color wheels (Shadows,
// Midtones, Highlights, Global) plus shared Blending and Balance sliders.
inline View buildGradePane(App &app) {
  View gradePane;
  gradePane.style.width = Size::full();
  gradePane.style.direction = FlexDirection::Column;
  gradePane.style.gap = 10.0f;
  gradePane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kColorGradingActivity ? Display::Flex
                                                         : Display::None;
  });

  // Mode tabs: 3-Way | Shadows | Mid | High | Global. A bullet marks a range
  // that has been adjusted.
  View gradeTabs;
  gradeTabs.style.direction = FlexDirection::Row;
  gradeTabs.style.gap = 4.0f;
  gradeTabs.style.flexShrink = 0;
  for (int m = 0; m < 5; ++m) {
    View tab;
    tab.style.width = Size::pixel(kGradeTabW);
    tab.style.height = Size::pixel(26);
    tab.style.flexShrink = 0;
    tab.style.borderRadius = 4.0f;
    tab.style.justifyContent = Justify::Center;
    tab.style.alignItems = Align::Center;
    tab.style.hoverColor = kColorActivityHover;
    tab.style.backgroundColor = std::function<Color()>([m, &app]() -> Color {
      return app.state.ui.grade.mode == m ? kColorDropdownRowHover
                                     : kColorActivityBarBg;
    });
    tab.style.borderWidth = std::function<float()>(
        [m, &app] { return app.state.ui.grade.mode == m ? 1.0f : 0.0f; });
    tab.style.borderColor = kColorDividerHover;
    tab.onClick = [m, &app] { app.controller.ui.setGradeMode(m); };

    Text tabText;
    tabText.label = std::function<std::string()>([m, &app]() -> std::string {
      static const char *const names[5] = {"3-Way", "Shad", "Mid", "High",
                                           "Glob"};
      std::string name = names[m];
      if (m > 0 && !app.state.editor.adjust.grade().wheel[m - 1].neutral())
        name += "\u2022";
      return name;
    });
    tabText.fontSize = 11.0f;
    tabText.fontWeight = FontWeight::SemiBold;
    tabText.color = kColorTextDark;
    tab.addChild(std::move(tabText));
    gradeTabs.addChild(std::move(tab));
  }
  gradePane.addChild(std::move(gradeTabs));

  // H:13 S:72 L:+1 for the wheel touched last
  Text gradeReadout;
  gradeReadout.label = std::function<std::string()>([&app]() -> std::string {
    const int r =
        app.state.ui.grade.mode > 0 ? app.state.ui.grade.mode - 1 : app.state.ui.grade.active;
    const GradeWheel &w = app.state.editor.adjust.grade().wheel[r];
    char buf[64];
    std::snprintf(buf, sizeof buf, "%s   H:%d S:%d L:%+d", gradeRangeName(r),
                  static_cast<int>(std::lround(w.hue)),
                  static_cast<int>(std::lround(w.sat)),
                  static_cast<int>(std::lround(w.lum)));
    return buf;
  });
  gradeReadout.fontSize = 12.0f;
  gradeReadout.color = kColorTextMid;
  gradePane.addChild(std::move(gradeReadout));

  // One body per mode; only the selected one is displayed.
  auto modeBody = [&app](int m, View body) {
    body.style.display = std::function<Display()>([m, &app] {
      return app.state.ui.grade.mode == m ? Display::Flex : Display::None;
    });
    return body;
  };
  gradePane.addChild(modeBody(0, buildGradeThreeWay(app)));
  for (int m = 1; m <= 4; ++m)
    gradePane.addChild(modeBody(m, buildGradeSingle(app, m - 1)));

  // Blending / Balance, shared by every mode.
  SliderSpec blending;
  blending.name = "Blending";
  blending.lo = 0;
  blending.hi = 100;
  blending.get = [&app] { return app.state.editor.adjust.grade().blending; };
  blending.set = [&app](float v) {
    app.controller.look.editGrade([&](ColorGrade &g) { g.blending = std::round(v); }, 16);
  };
  blending.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  blending.onEnd = [&app] { app.controller.look.endGradeEdit(); };
  gradePane.addChild(buildSliderRow(app, blending));

  SliderSpec balance = blending;
  balance.name = "Balance";
  balance.lo = -100;
  balance.hi = 100;
  balance.get = [&app] { return app.state.editor.adjust.grade().balance; };
  balance.set = [&app](float v) {
    app.controller.look.editGrade([&](ColorGrade &g) { g.balance = std::round(v); }, 17);
  };
  balance.format = [](float v) {
    const int i = static_cast<int>(std::lround(v));
    return i > 0 ? "+" + std::to_string(i) : std::to_string(i);
  };
  gradePane.addChild(buildSliderRow(app, balance));

  gradePane.addChild(sidebarButton("Reset Color Grading",
                                    [&app] { app.controller.look.resetColorGrade(); }));

  return gradePane;
}