// app/panes/presets_pane.hpp: the Presets pane (buildPresetsPane)
#pragma once

#include <cstddef>    // size_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, TextInput, Size, FlexDirection, Display,
                      // EdgeInsets, Color

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kPresetsActivity
#include "app/constants/layout.hpp"   // kPresetRows
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorDividerHover, kColorTextDark,
                                   // kColorTextMuted
#include "app/controller/controller.hpp" // controller.look
#include "app/widgets/list_rows.hpp"    // buildPresetRow
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp" // sidebarButton, registerTextField
#include "engine/io/preset.hpp"    // presetDir
// -- "Presets" pane: saved looks. Click one to apply it (one undo step);
// type a name and Save to store the current look. The list is re-read from
// disk each time the pane is opened.
inline View buildPresetsPane(App &app) {
  View presetsPane;
  presetsPane.style.width = Size::full();
  presetsPane.style.direction = FlexDirection::Column;
  presetsPane.style.gap = 6.0f;
  presetsPane.style.display = std::function<Display()>([&app] {
    static bool wasShown = false;
    const bool shown = app.state.ui.activeActivity == kPresetsActivity;
    if (shown && !wasShown)
      app.controller.look.refreshPresets();
    wasShown = shown;
    return shown ? Display::Flex : Display::None;
  });

  Text presetsHint;
  presetsHint.label = std::string(
      "A preset is a look: sliders, curves, Color Mix, Color Grading and the "
      "LUT. "
      "Crop, rotation and masks are not included. Applying one replaces the "
      "current look and can be undone.");
  presetsHint.fontSize = 12.0f;
  presetsHint.color = kColorTextMuted;
  presetsHint.style.margin = EdgeInsets{0, 0, 6, 0};
  presetsHint.style.width = Size::full();
  presetsPane.addChild(std::move(presetsHint));

  {
    TextInput ti;
    ti.placeholder = "Name this look";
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
    ti.onChange = [&app](const std::string &s) { app.controller.ui.filterPresetName(s); };
    ti.onSubmit = [&app](const std::string &) {
      app.controller.look.saveCurrentPreset();
    }; // Enter saves, like the button
    app.controller.ui.bindPresetName(ti.state);
    presetsPane.addChild(std::move(ti));
    registerTextField(app, app.state.ui.names.preset, presetsPane.children.back());
  }
  presetsPane.addChild(sidebarButton(
      "Save current look", [&app] { app.controller.look.saveCurrentPreset(); }, {},
      true, [&app] { return app.state.editor.chain.original != nullptr; }));

  Text presetsEmpty;
  presetsEmpty.label =
      std::string("No presets yet. Name the current look and save it.");
  presetsEmpty.fontSize = 12.0f;
  presetsEmpty.color = kColorTextMuted;
  presetsEmpty.style.margin = EdgeInsets{6, 0, 0, 0};
  presetsEmpty.style.display = std::function<Display()>([&app] {
    return app.state.ui.presets.list.empty() ? Display::Flex : Display::None;
  });
  presetsPane.addChild(std::move(presetsEmpty));

  for (size_t i = 0; i < kPresetRows; ++i)
    presetsPane.addChild(buildPresetRow(app, i));

  presetsPane.addChild(sidebarButton(
      "Delete selected preset", [&app] { app.controller.look.deleteSelectedPreset(); },
      {}, false,
      [&app] {
        return app.state.ui.presets.sel >= 0 &&
               static_cast<size_t>(app.state.ui.presets.sel) <
                   app.state.ui.presets.list.size();
      }));

  Text presetsFolder;
  presetsFolder.label = "Saved in " + presetDir();
  presetsFolder.fontSize = 11.0f;
  presetsFolder.color = kColorTextMuted;
  presetsFolder.style.margin = EdgeInsets{8, 0, 0, 0};
  presetsPane.addChild(std::move(presetsFolder));

  return presetsPane;
}