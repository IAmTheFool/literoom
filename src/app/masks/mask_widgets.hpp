// app/masks/mask_widgets.hpp: Masks pane widgets (the mask list's row and label)
#pragma once

#include <cstddef>    // size_t
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, Align, EdgeInsets, Display, Color

#include "app/app.hpp" // App
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark
#include "app/state/state.hpp"
#include "app/controller/controller.hpp" // controller.mask.pickMask
#include "app/masks/masks.hpp"            // selMask
#include "engine/mask/mask.hpp"            // Mask, MaskSet, maskNameBlank, maskTypeName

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