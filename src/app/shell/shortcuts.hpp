// app/shell/shortcuts.hpp: keyboard shortcuts (installShortcuts)
#pragma once

#include <functional> // std::function
#include <utility>    // std::move

#include "liteui.hpp" // LiteUI, Key, KeyModifiers, KeyEvent

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kZoomStep
#include "app/controller/controller.hpp" // controller (editor, ui, library,
                                         // exporter)
#include "app/state/state.hpp"
#include "app/masks/masks.hpp"     // maskToolActive, typingInTextField
#include "app/widgets/widgets.hpp"        // forwardKeyToTextField
#include "engine/core/geometry.hpp"      // GeoOp
#include "engine/io/photo_meta.hpp"      // PhotoFlag, kMaxRating

// ---- Keyboard shortcuts ----
// LiteUI's addShortcut is global: it fires whatever has focus, so these work
// after clicking a sidebar button too. Modifiers must match exactly.
// Zoom uses the unshifted Ctrl+= / Ctrl+-: on Linux LiteUI reports shifted
// symbols like '+' as Key::Unknown, so Ctrl+Shift+= can't be bound there.
inline void installShortcuts(App &app, LiteUI &ui) {
  auto withMods = [](bool ctrl, bool shift) {
    KeyModifiers m;
    m.ctrl = ctrl;
    m.shift = shift;
    return m;
  };
  const KeyModifiers none = withMods(false, false);
  const KeyModifiers shiftOnly = withMods(false, true);
  const KeyModifiers ctrl = withMods(true, false);
  const KeyModifiers ctrlShift = withMods(true, true);
  // Edits and dialogs are ignored mid-drag (a slider or crop handle is
  // being held): changing the image under the drag would fight it.
  auto idle = [&app](std::function<void()> fn) {
    return [fn = std::move(fn), &app] {
      if (!app.state.editor.chain.dragging)
        fn();
    };
  };
  // Plain-key shortcuts must not fire while the mask name field is being
  // typed in (see typingInTextField).
  auto notTyping = [idle, &app](std::function<void()> fn) {
    return idle([fn = std::move(fn), &app] {
      if (!typingInTextField(app.state))
        fn();
    });
  };
  // Left / Right / Delete / Enter are also the keys a text field edits with.
  // While one has focus it gets the key (see forwardKeyToTextField);
  // otherwise the shortcut runs.
  auto fieldFirst = [none, &app](Key key, std::function<void()> fn) {
    return [key, none, fn = std::move(fn), &app] {
      if (!forwardKeyToTextField(app, KeyEvent{key, none}))
        fn();
    };
  };
  auto zoomIn = [&app] {
    app.controller.viewport.setZoom(app.state.editor.view.zoomDev * kZoomStep);
  };
  auto zoomOut = [&app] {
    app.controller.viewport.setZoom(app.state.editor.view.zoomDev / kZoomStep);
  };

  ui.addShortcut(ctrlShift, Key::C, notTyping([&app] { app.controller.look.copySettings(); }));
  ui.addShortcut(ctrlShift, Key::V, notTyping(idle([&app] { app.controller.look.pasteSettings(); })));

  ui.addShortcut(ctrl, Key::Z, idle([&app] { app.controller.editor.undo(); }));
  ui.addShortcut(ctrl, Key::Y, idle([&app] { app.controller.editor.redo(); }));
  ui.addShortcut(ctrlShift, Key::Z, idle([&app] { app.controller.editor.redo(); }));
  ui.addShortcut(ctrl, Key::O, idle([&app] { app.controller.library.openImages(); }));
  ui.addShortcut(ctrlShift, Key::S,
                 notTyping(idle([&app] { app.controller.photo.syncSettings(); })));
  ui.addShortcut(ctrl, Key::A,
                 notTyping([&app] { app.controller.library.selectAll(); }));
  ui.addShortcut(ctrl, Key::E, idle([&app] { app.controller.exporter.exportImage(); }));
  ui.addShortcut(ctrlShift, Key::E,
                 notTyping(idle([&app] { app.controller.exporter.exportSelected(); })));
  ui.addShortcut(ctrl, Key::Q, [&ui] { ui.requestClose(); });
  ui.addShortcut(ctrl, Key::B, [&app] { app.controller.ui.toggleSidebar(); });
  ui.addShortcut(ctrl, Key::Equal, zoomIn);
  ui.addShortcut(ctrlShift, Key::Equal,
                 zoomIn); // '+' on layouts that report it
  ui.addShortcut(ctrl, Key::Minus, zoomOut);
  ui.addShortcut(ctrl, Key::N0, [&app] { app.controller.viewport.setZoom(1.0f); });
  ui.addShortcut(ctrl, Key::LeftBracket,
                 idle([&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCCW); }));
  ui.addShortcut(ctrl, Key::RightBracket,
                 idle([&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCW); }));
  ui.addShortcut(ctrlShift, Key::O,
                 idle([&app] { app.controller.library.openFolder(); }));
  ui.addShortcut(
      ctrlShift, Key::N,
      notTyping(idle([&app] { app.controller.library.createVirtualCopy(); }))); // listed in the Image menu
  ui.addShortcut(none, Key::Left,
                 fieldFirst(Key::Left,
                            notTyping([&app] { app.controller.library.step(-1); })));
  ui.addShortcut(none, Key::Right,
                 fieldFirst(Key::Right,
                            notTyping([&app] { app.controller.library.step(1); })));
  ui.addShortcut(none, Key::F6, [&app] { app.controller.library.toggleVisible(); });
  ui.addShortcut(none, Key::Backslash,
                 notTyping([&app] { app.controller.viewport.toggleBefore(); })); // Before / After
  ui.addShortcut(none, Key::Y,
                 notTyping([&app] { app.controller.viewport.toggleSplit(); })); // split view
  ui.addShortcut(none, Key::J,
                 notTyping([&app] { app.controller.ui.toggleClipping(); })); // clipping warnings
  ui.addShortcut(shiftOnly, Key::J,
                 notTyping([&app] { app.controller.ui.toggleChannelClipping(); })); // per-channel colors
  ui.addShortcut(none, Key::W,
                 notTyping([&app] { app.controller.picker.toggleWbPicker(); })); // white-balance picker
  ui.addShortcut(none, Key::A,
                 notTyping([&app] { app.controller.picker.autoTone(); })); // Auto Tone
  // Rating (0 clears, 1-5), flag (P pick, X reject, U unflag) and color label
  // (6 red, 7 yellow, 8 green, 9 blue) of the open picture. Not edits.
  for (int s = 0; s <= kMaxRating; ++s)
    ui.addShortcut(none, static_cast<Key>(static_cast<int>(Key::N0) + s),
                   notTyping([s, &app] { app.controller.photo.ratePhoto(s); }));
  ui.addShortcut(none, Key::P, notTyping([&app] {
                   app.controller.photo.flagPhoto(PhotoFlag::Pick);
                 }));
  ui.addShortcut(none, Key::X, notTyping([&app] {
                   app.controller.photo.flagPhoto(PhotoFlag::Reject);
                 }));
  ui.addShortcut(none, Key::U, notTyping([&app] {
                   app.controller.photo.flagPhoto(PhotoFlag::None);
                 }));
  for (int c = 1; c <= 4; ++c)
    ui.addShortcut(none, static_cast<Key>(static_cast<int>(Key::N0) + 5 + c),
                   notTyping([c, &app] { app.controller.photo.labelPhoto(c); }));
  ui.addShortcut(none, Key::Escape, [&app] {
    app.controller.ui.closeMenus();
    app.controller.picker.cancelWbPicker();
    app.controller.picker.cancelPointPicker();
    app.controller.look.cancelCurveTarget();
  });
  ui.addShortcut(none, Key::Delete, fieldFirst(Key::Delete, notTyping([&app] {
                                                 if (maskToolActive(app.state))
                                                   app.controller.mask.deleteSelectedMask();
                                               })));
  ui.addShortcut(
      none, Key::Enter,
      fieldFirst(Key::Enter, idle([&app] {
                   if (app.controller.crop.active())
                     app.controller.editor.applyCrop(); // commit the selection, like the button
                 })));
}