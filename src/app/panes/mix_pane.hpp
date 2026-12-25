// app/panes/mix_pane.hpp: the Color Mix pane (buildMixPane)
#pragma once

#include <algorithm>  // std::clamp
#include <cmath>      // std::lround
#include <cstddef>    // size_t
#include <cstdint>    // uint8_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Justify, Align,
                      // FontWeight, Display, Color

#include "app/app.hpp" // App
#include "app/widgets/color_ui.hpp"  // buildMixSlider
#include "app/controller/controller.hpp" // controller.ui, controller.look
#include "app/constants/activity.hpp" // kColorMixActivity
#include "app/constants/layout.hpp" // kMixTabW
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark
#include "engine/core/limits.hpp" // kMixBandCount
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"      // sidebarButton
#include "engine/color/point_color.hpp" // PointColor, kMaxPointColors, pointHslToRgb
#include "engine/color/color_mix.hpp"  // MixChan, kMixChanCount, kMixBandCount,
                                // mixChanAnyNonZero

// One Point Color slider, bound to the selected picked color.
inline View buildPointSlider(App &app, const char *name, float PointColor::*field,
                             float lo, float hi, int fieldKey) {
  SliderSpec s;
  s.name = name;
  s.lo = lo;
  s.hi = hi;
  s.get = [field, &app] {
    const EditorState &e = app.state.editor;
    const int i = e.pointSelected();
    return i < 0 ? 0.0f : e.adjust.pointColors()[static_cast<size_t>(i)].*field;
  };
  s.set = [field, fieldKey, &app](float v) { app.controller.look.editPoint(field, v, fieldKey); };
  s.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  s.onEnd = [&app] { app.controller.look.endPointEdit(); };
  return buildSliderRow(app, s);
}

// The Point Color section under the mixer: eyedropper, swatches, the selected color's sliders.
inline View buildPointColorSection(App &app) {
  View section;
  section.style.width = Size::full();
  section.style.direction = FlexDirection::Column;
  section.style.gap = 12.0f;

  Text title;
  title.label = std::string("Point Color");
  title.fontSize = 13.0f;
  title.fontWeight = FontWeight::SemiBold;
  title.color = kColorTextDark;
  section.addChild(std::move(title));

  section.addChild(sidebarButton(
      "Pick a Color", [&app] { app.controller.picker.togglePointPicker(); },
      [&app] { return app.controller.picker.pointPickerActive(); }, false,
      [&app] { return app.state.editor.chain.image != nullptr && !app.state.editor.chain.dragging; }));

  View swatches;
  swatches.style.direction = FlexDirection::Row;
  swatches.style.gap = 6.0f;
  swatches.style.flexShrink = 0;
  for (int i = 0; i < static_cast<int>(kMaxPointColors); ++i) {
    View sw;
    sw.style.width = Size::pixel(22);
    sw.style.height = Size::pixel(22);
    sw.style.flexShrink = 0;
    sw.style.borderRadius = 4.0f;
    sw.style.borderColor = kColorTextDark;
    sw.style.display = std::function<Display()>([i, &app] {
      return i < static_cast<int>(app.state.editor.adjust.pointColors().size()) ? Display::Flex
                                                                                : Display::None;
    });
    sw.style.borderWidth = std::function<float()>(
        [i, &app] { return app.state.editor.pointSelected() == i ? 2.0f : 0.0f; });
    sw.style.backgroundColor = std::function<Color()>([i, &app]() -> Color {
      const PointColorList &list = app.state.editor.adjust.pointColors();
      if (i >= static_cast<int>(list.size()))
        return kColorActivityBarBg;
      const PointColor &p = list[static_cast<size_t>(i)];
      float r, g, b;
      pointHslToRgb(p.hue, p.sat, p.lum, r, g, b);
      auto to8 = [](float v) { return static_cast<uint8_t>(std::lround(std::clamp(v, 0.0f, 255.0f))); };
      return Color{to8(r), to8(g), to8(b), 255};
    });
    sw.onClick = [i, &app] { app.controller.look.selectPoint(i); };
    swatches.addChild(std::move(sw));
  }
  section.addChild(std::move(swatches));

  View edit;
  edit.style.width = Size::full();
  edit.style.direction = FlexDirection::Column;
  edit.style.gap = 12.0f;
  edit.style.display = std::function<Display()>([&app] {
    return app.state.editor.pointSelected() >= 0 ? Display::Flex : Display::None;
  });
  edit.addChild(buildPointSlider(app, "Hue Shift", &PointColor::hueShift, -100.0f, 100.0f, 0));
  edit.addChild(buildPointSlider(app, "Sat Shift", &PointColor::satShift, -100.0f, 100.0f, 1));
  edit.addChild(buildPointSlider(app, "Lum Shift", &PointColor::lumShift, -100.0f, 100.0f, 2));
  edit.addChild(buildPointSlider(app, "Range", &PointColor::range, 0.0f, 100.0f, 3));
  edit.addChild(sidebarButton("Delete Color",
                              [&app] { app.controller.look.deleteSelectedPoint(); }));
  edit.addChild(sidebarButton("Reset Point Color",
                              [&app] { app.controller.look.resetPointColors(); }));
  section.addChild(std::move(edit));
  return section;
}

// -- "Color Mix" pane: HSL mixer. Eight color bands, each with Hue,
// Saturation and Luminance; the tabs pick which of the three sets of eight
// sliders is shown (a bullet marks a tab that has been changed, so an edit
// on a tab you've since switched away from isn't forgotten).
inline View buildMixPane(App &app) {
  View mixPane;
  mixPane.style.width = Size::full();
  mixPane.style.direction = FlexDirection::Column;
  mixPane.style.gap = 12.0f;
  mixPane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kColorMixActivity ? Display::Flex
                                                     : Display::None;
  });

  View mixTabs;
  mixTabs.style.direction = FlexDirection::Row;
  mixTabs.style.gap = 6.0f;
  mixTabs.style.width = Size::pixel(3.0f * kMixTabW + 2.0f * 6.0f);
  mixTabs.style.flexShrink = 0;
  for (int c = 0; c < static_cast<int>(kMixChanCount); ++c) {
    const auto chan = static_cast<MixChan>(c);
    View tab;
    tab.style.width = Size::pixel(kMixTabW);
    tab.style.height = Size::pixel(26);
    tab.style.flexShrink = 0;
    tab.style.borderRadius = 4.0f;
    tab.style.justifyContent = Justify::Center;
    tab.style.alignItems = Align::Center;
    tab.style.hoverColor = kColorActivityHover;
    tab.style.backgroundColor = std::function<Color()>([chan, &app]() -> Color {
      return app.state.ui.mix.chan == chan ? kColorDropdownRowHover
                                      : kColorActivityBarBg;
    });
    tab.style.borderWidth = std::function<float()>(
        [chan, &app] { return app.state.ui.mix.chan == chan ? 1.0f : 0.0f; });
    tab.style.borderColor = kColorDividerHover;
    tab.onClick = [chan, &app] { app.controller.ui.setMixChannel(chan); };

    Text tabText;
    tabText.label = std::function<std::string()>([chan, &app]() -> std::string {
      std::string name = chan == MixChan::Hue          ? "Hue"
                         : chan == MixChan::Saturation ? "Sat"
                                                       : "Lum";
      if (mixChanAnyNonZero(app.state.editor.adjust.mixValues(), chan))
        name += " \u2022";
      return name;
    });
    tabText.fontSize = 12.0f;
    tabText.fontWeight = FontWeight::SemiBold;
    tabText.color = kColorTextDark;
    tab.addChild(std::move(tabText));
    mixTabs.addChild(std::move(tab));
  }
  mixPane.addChild(std::move(mixTabs));

  // One group of eight sliders per tab; only the selected tab's is displayed.
  for (int c = 0; c < static_cast<int>(kMixChanCount); ++c) {
    const auto chan = static_cast<MixChan>(c);
    View group;
    group.style.width = Size::full();
    group.style.direction = FlexDirection::Column;
    group.style.gap = 12.0f;
    group.style.display = std::function<Display()>([chan, &app] {
      return app.state.ui.mix.chan == chan ? Display::Flex : Display::None;
    });
    for (size_t band = 0; band < kMixBandCount; ++band)
      group.addChild(buildMixSlider(app, chan, band));
    mixPane.addChild(std::move(group));
  }

  mixPane.addChild(sidebarButton("Reset Color Mix",
                                  [&app] { app.controller.look.resetColorMix(); }));

  mixPane.addChild(buildPointColorSection(app));

  return mixPane;
}
