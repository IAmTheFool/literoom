// app/masks/mask_widgets.hpp: Masks pane widgets (also the preset / LUT / snapshot rows)
#pragma once

#include <array>      // std::array
#include <cmath>      // std::floor
#include <cstddef>    // size_t
#include <cstdint>    // uint64_t
#include <functional> // std::function
#include <memory>     // std::make_shared
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp"               // View, Text, Size, Align, EdgeInsets, Display,
                                    // Overflow, TextWrap, FlexDirection, Color,
                                    // CanvasContext, CanvasImage

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kLutsActivity, kPresetsActivity, kSnapshotsActivity
#include "app/constants/pane_sizes.hpp" // kLutRowH, kLutRowNamesH
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark, kColorTextMuted,
                                   // kColorTrack
#include "engine/core/limits.hpp" // kFilmThumbH, kFilmThumbW
#include "app/state/state.hpp"
#include "app/controller/controller.hpp" // controller.editor.applySnapshotEntry,
                                         // controller.look.applyPreset, applyLutRow
#include "app/runtime/lut_queries.hpp"         // state.lut.rows, lutRowDetail
#include "app/masks/masks.hpp"            // selMask
#include "engine/color/lut3d.hpp"          // LutRef
#include "engine/io/file_utils.hpp"        // filmLower
#include "engine/mask/mask.hpp"            // Mask, MaskSet, maskNameBlank, maskTypeName
#include "engine/workers/thumb_worker.hpp" // kFilmThumbW, kFilmThumbH

// ---- Masks pane widgets ----

// What a mask is called in the list: its first part's kind, then the next
// one, then how many more ("Radial + Brush +1").
inline std::string maskLabel(const Mask &m) {
  if (m.parts.empty())
    return "Empty";
  if (!maskNameBlank(m.name))
    return m.name;
  std::string s = maskTypeName(m.parts[0].type());
  if (m.parts.size() >= 2)
    s += std::string(" + ") + maskTypeName(m.parts[1].type());
  if (m.parts.size() > 2)
    s += " +" + std::to_string(m.parts.size() - 2);
  return s;
}

// One row of the mask list: "1  Radial", highlighted when selected. There are
// kMaxMasks of these, shown only for the masks that exist (the view tree is
// built once, so the list is a fixed set of slots).
inline View buildMaskRow(App &app, size_t i) {
  View b;
  b.style.width = Size::full();
  b.style.height = Size::pixel(28);
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.alignItems = Align::Center;
  b.style.padding = EdgeInsets{0, 10, 0, 10};
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([i, &app] {
    return i < app.state.editor.adjust.masks().size() ? Display::Flex : Display::None;
  });
  const auto isSel = [i, &app] { return selMask(app.state) == static_cast<int>(i); };
  b.style.backgroundColor = std::function<Color()>([isSel]() -> Color {
    return isSel() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isSel] { return isSel() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [i, &app] {
    app.controller.mask.pickMask(static_cast<int>(i)); // moves the overlay to it
  };

  Text t;
  t.label = std::function<std::string()>([i, &app]() -> std::string {
    const MaskSet &ms = app.state.editor.adjust.masks();
    if (i >= ms.size())
      return std::string();
    const Mask &m = ms[i];
    std::string s = std::to_string(i + 1) + "   " + maskLabel(m);
    if (m.invert)
      s += "  (inverted)";
    if (!m.enabled)
      s += "  (off)";
    return s;
  });
  t.fontSize = 13.0f;
  t.color = kColorTextDark;
  b.addChild(std::move(t));
  return b;
}

// One row of the Presets list. Click applies the preset (undoable).
inline View buildPresetRow(App &app, size_t i) {
  View b;
  b.style.width = Size::full();
  b.style.height = Size::pixel(28);
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.alignItems = Align::Center;
  b.style.padding = EdgeInsets{0, 10, 0, 10};
  b.style.overflowX = Overflow::Hidden;
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([i, &app] {
    return app.state.ui.activeActivity == kPresetsActivity && i < app.state.ui.presets.list.size()
               ? Display::Flex
               : Display::None;
  });
  const auto isSel = [i, &app] { return app.state.ui.presets.sel == static_cast<int>(i); };
  b.style.backgroundColor = std::function<Color()>([isSel]() -> Color {
    return isSel() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isSel] { return isSel() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [i, &app] { app.controller.look.applyPreset(i); };

  Text t;
  t.label = std::function<std::string()>([i, &app]() -> std::string {
    return i < app.state.ui.presets.list.size() ? app.state.ui.presets.list[i].name : std::string();
  });
  t.fontSize = 13.0f;
  t.wrap = TextWrap::NoWrap;
  t.color = kColorTextDark;
  b.addChild(std::move(t));
  return b;
}

// One row of the LUTs list: the open picture under that LUT, the LUT's name and
// a line about the file. Click applies it (undoable). With no picture open a
// row is just the name.
inline View buildLutRow(App &app, size_t i) {
  const auto withPicture = [&app] { return app.state.editor.original != nullptr; };
  const auto isCur = [i, &app] {
    const LutRef &r = app.state.editor.adjust.lut();
    return i < app.state.lut.rows.size() && !r.empty() &&
           filmLower(r.name) == filmLower(app.state.lut.rows[i].entry.name);
  };

  View b;
  b.style.width = Size::full();
  b.style.height = std::function<Size()>([withPicture] {
    return Size::pixel(withPicture() ? kLutRowH : kLutRowNamesH);
  });
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.direction = FlexDirection::Row;
  b.style.alignItems = Align::Center;
  b.style.gap = 10.0f;
  b.style.padding = EdgeInsets{0, 10, 0, 6};
  b.style.overflowX = Overflow::Hidden;
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([i, &app] {
    return app.state.ui.activeActivity == kLutsActivity && i < app.state.lut.rows.size()
               ? Display::Flex
               : Display::None;
  });
  b.style.backgroundColor = std::function<Color()>([isCur]() -> Color {
    return isCur() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isCur] { return isCur() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [i, &app] { app.controller.look.applyLutRow(i); };

  // The preview. A click on it bubbles up to the row.
  View thumb;
  thumb.isCanvas = true;
  thumb.style.width = Size::pixel(kFilmThumbW);
  thumb.style.height = Size::pixel(kFilmThumbH);
  thumb.style.flexShrink = 0;
  thumb.style.display = std::function<Display()>(
      [withPicture] { return withPicture() ? Display::Flex : Display::None; });
  thumb.onPaint = [i, &app](CanvasContext &ctx) {
    ctx.setFillColor(kColorTrack);
    ctx.fillRect(0, 0, kFilmThumbW, kFilmThumbH);
    if (i < app.state.lut.rows.size() && app.state.lut.rows[i].thumb) {
      const CanvasImage &img = *app.state.lut.rows[i].thumb;
      ctx.drawImage(img, std::floor((kFilmThumbW - img.width) / 2.0f),
                    std::floor((kFilmThumbH - img.height) / 2.0f));
    }
  };
  // Repaint when this row's picture changed, or when the canvas has just been
  // shown again.
  auto last = std::make_shared<std::array<uint64_t, 3>>(
      std::array<uint64_t, 3>{~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}});
  thumb.canvasDamage = pollDamage(app, [i, last, withPicture, &app]() -> bool {
    const std::array<uint64_t, 3> now{
        i < app.state.lut.rows.size() ? app.state.lut.rows[i].paintVersion : 0, withPicture() ? 1u : 0u,
        app.state.ui.activeActivity == kLutsActivity ? 1u : 0u};
    if (now == *last)
      return false;
    *last = now;
    return true;
  });
  b.addChild(std::move(thumb));

  View col;
  col.style.direction = FlexDirection::Column;
  col.style.flexGrow = 1;
  col.style.gap = 2.0f;
  col.style.overflowX = Overflow::Hidden;

  Text name;
  name.label = std::function<std::string()>([i, &app]() -> std::string {
    return i < app.state.lut.rows.size() ? app.state.lut.rows[i].entry.name : std::string();
  });
  name.fontSize = 13.0f;
  name.wrap = TextWrap::NoWrap;
  name.color = kColorTextDark;
  col.addChild(std::move(name));

  Text detail;
  detail.label = std::function<std::string()>(
      [i, &app]() -> std::string { return lutRowDetail(app.state, i); });
  detail.fontSize = 11.0f;
  detail.wrap = TextWrap::NoWrap;
  detail.color = kColorTextMuted;
  col.addChild(std::move(detail));

  b.addChild(std::move(col));
  return b;
}

// One row of the Snapshots list. Click restores the snapshot (undoable).
inline View buildSnapshotRow(App &app, size_t i) {
  View b;
  b.style.width = Size::full();
  b.style.height = Size::pixel(28);
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.alignItems = Align::Center;
  b.style.padding = EdgeInsets{0, 10, 0, 10};
  b.style.overflowX = Overflow::Hidden;
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([i, &app] {
    return app.state.ui.activeActivity == kSnapshotsActivity &&
                   i < app.state.editor.snapshots.size()
               ? Display::Flex
               : Display::None;
  });
  const auto isSel = [i, &app] { return app.state.ui.snapshots.sel == static_cast<int>(i); };
  b.style.backgroundColor = std::function<Color()>([isSel]() -> Color {
    return isSel() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isSel] { return isSel() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [i, &app] { app.controller.editor.applySnapshotEntry(i); };

  Text t;
  t.label = std::function<std::string()>([i, &app]() -> std::string {
    return i < app.state.editor.snapshots.size() ? app.state.editor.snapshots[i].name : std::string();
  });
  t.fontSize = 13.0f;
  t.wrap = TextWrap::NoWrap;
  t.color = kColorTextDark;
  b.addChild(std::move(t));
  return b;
}