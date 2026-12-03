// app/panes/snapshots_pane.hpp: the Snapshots pane (buildSnapshotsPane)
#pragma once

#include <algorithm>  // std::min
#include <cstddef>    // size_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, TextInput, Size, FlexDirection, Display,
                      // EdgeInsets, Color

#include "app/constants/activity.hpp" // kSnapshotsActivity
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorDividerHover, kColorTextDark,
                                   // kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor
#include "app/masks/mask_widgets.hpp"    // buildSnapshotRow
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp" // sidebarButton, registerTextField
#include "engine/io/sidecar.hpp"   // kMaxSnapshots, kSnapshotNameMax

// -- "Snapshots" pane: named copies of every edit on this picture. Click one
// to restore it (one undo step); type a name and Save to keep the current
// state. They are saved in the picture's edits file, not in the presets
// folder.
inline View buildSnapshotsPane() {
  // Keeps the name field to printable ASCII and the name cap (trimming happens
  // on save, so typing spaces between words still works). Pure field editing,
  // so it stays here and not in the controller.
  const auto filterNameField = [](const std::string &typed) {
    std::string s;
    for (char c : typed)
      if (c >= 0x20 && c <= 0x7E && s.size() < kSnapshotNameMax)
        s.push_back(c);
    if (state.ui.names.snapshot && state.ui.names.snapshot->text != s) {
      state.ui.names.snapshot->text = s;
      state.ui.names.snapshot->cursor =
          std::min(state.ui.names.snapshot->cursor, s.size());
      state.ui.names.snapshot->dirty = true;
    }
  };

  View snapshotsPane;
  snapshotsPane.style.width = Size::full();
  snapshotsPane.style.direction = FlexDirection::Column;
  snapshotsPane.style.gap = 6.0f;
  snapshotsPane.style.display = std::function<Display()>([] {
    return state.ui.activeActivity == kSnapshotsActivity ? Display::Flex
                                                         : Display::None;
  });

  Text snapshotsHint;
  snapshotsHint.label = std::function<std::string()>([]() -> std::string {
    return state.editor.original
               ? "A snapshot is a named copy of every edit on this picture: "
                 "sliders, curves, Color Mix, Color Grading, crop, rotation "
                 "and masks. Restoring one replaces all of them and can be "
                 "undone. Snapshots are saved with the picture's edits."
               : "Open an image to keep snapshots of its edits.";
  });
  snapshotsHint.fontSize = 12.0f;
  snapshotsHint.color = kColorTextMuted;
  snapshotsHint.style.margin = EdgeInsets{0, 0, 6, 0};
  snapshotsHint.style.width = Size::full();
  snapshotsPane.addChild(std::move(snapshotsHint));

  {
    TextInput ti;
    ti.placeholder = "Name this snapshot";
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
    ti.onChange = [filterNameField](const std::string &s) {
      filterNameField(s);
    };
    ti.onSubmit = [](const std::string &) {
      controller.editor.addSnapshot();
    }; // Enter saves, like the button
    state.ui.names.snapshot = ti.state;
    snapshotsPane.addChild(std::move(ti));
    registerTextField(state.ui.names.snapshot, snapshotsPane.children.back());
  }
  snapshotsPane.addChild(sidebarButton(
      "Save snapshot", [] { controller.editor.addSnapshot(); }, {}, true,
      [] {
        return state.editor.original != nullptr &&
               state.editor.snapshots.size() < kMaxSnapshots;
      }));

  Text snapshotsEmpty;
  snapshotsEmpty.label =
      std::string("No snapshots yet. Name the current state and save it.");
  snapshotsEmpty.fontSize = 12.0f;
  snapshotsEmpty.color = kColorTextMuted;
  snapshotsEmpty.style.margin = EdgeInsets{6, 0, 0, 0};
  snapshotsEmpty.style.display = std::function<Display()>([] {
    return state.editor.snapshots.empty() ? Display::Flex : Display::None;
  });
  snapshotsPane.addChild(std::move(snapshotsEmpty));

  for (size_t i = 0; i < kMaxSnapshots; ++i)
    snapshotsPane.addChild(buildSnapshotRow(i));

  snapshotsPane.addChild(sidebarButton(
      "Delete selected snapshot",
      [] { controller.editor.deleteSelectedSnapshot(); }, {}, false,
      [] {
        return state.ui.snapshots.sel >= 0 &&
               static_cast<size_t>(state.ui.snapshots.sel) <
                   state.editor.snapshots.size();
      }));

  return snapshotsPane;
}
