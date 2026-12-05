// app/shell/mask_panel.hpp: the right-hand mask panel and its divider
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, Display, Overflow, FlexDirection,
                      // EdgeInsets, FontWeight, Cursor

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kDividerW, kMaskPanelPad
#include "app/constants/theme.hpp" // kColorDivider, kColorDividerHover, kColorPanelBg,
                                   // kColorTextMuted
#include "app/controller/controller.hpp" // controller.ui.dragMaskPanelDivider
#include "app/state/state.hpp"
#include "app/masks/mask_widgets.hpp" // maskLabel
#include "app/masks/masks.hpp"        // maskToolActive, selMask, selectedMask
#include "app/widgets/widgets.hpp"      // bindDrag
#include "engine/mask/mask.hpp"        // Mask

// ---- Right-hand panel: the selected mask's controls ----
// Only on the Masks pane with a mask selected, so every other pane keeps
// the full canvas width. Drag its divider to resize.
inline void addMaskPanel(App &app, View &workspace, View maskEditor) {
  const auto maskPanelShown = [&app] { return maskToolActive(app.state) && selMask(app.state) >= 0; };

  View rDivider;
  rDivider.style.height = Size::full();
  rDivider.style.flexShrink = 0;
  rDivider.style.backgroundColor = kColorDivider;
  rDivider.style.hoverColor = kColorDividerHover;
  rDivider.style.width = Size::pixel(kDividerW);
  rDivider.style.display =
      std::function<Display()>([maskPanelShown]() -> Display {
        return maskPanelShown() ? Display::Flex : Display::None;
      });
  {
    // The panel sits to the right, so it grows as the divider moves LEFT.
    auto resize = [&app](float localX, float) {
      app.controller.ui.dragMaskPanelDivider(localX);
    };
    bindDrag(app, rDivider, resize, resize, nullptr, nullptr, Cursor::ResizeEW);
  }
  workspace.addChild(std::move(rDivider));

  View maskPanel;
  maskPanel.style.height = Size::full();
  maskPanel.style.flexShrink = 0;
  maskPanel.style.direction = FlexDirection::Column;
  maskPanel.style.backgroundColor = kColorPanelBg;
  maskPanel.style.padding = EdgeInsets::all(kMaskPanelPad);
  maskPanel.style.overflowX = Overflow::Hidden;
  maskPanel.style.overflowY = Overflow::Visible;
  maskPanel.style.width =
      std::function<Size()>([&app] { return Size::pixel(app.state.ui.maskPanelW); });
  maskPanel.style.display =
      std::function<Display()>([maskPanelShown]() -> Display {
        return maskPanelShown() ? Display::Flex : Display::None;
      });

  Text maskPanelTitle;
  maskPanelTitle.label = std::function<std::string()>([&app]() -> std::string {
    const Mask *m = selectedMask(app.state);
    if (!m)
      return std::string();
    return "MASK " + std::to_string(selMask(app.state) + 1) + "  " + maskLabel(*m);
  });
  maskPanelTitle.fontSize = 12.0f;
  maskPanelTitle.fontWeight = FontWeight::SemiBold;
  maskPanelTitle.color = kColorTextMuted;
  maskPanelTitle.style.margin = EdgeInsets{0, 0, 10, 0};
  maskPanelTitle.style.flexShrink = 0;
  maskPanel.addChild(std::move(maskPanelTitle));

  // Scrolling body, like the left sidebar's.
  View maskPanelBody;
  maskPanelBody.style.width = Size::full();
  maskPanelBody.style.flexGrow = 1;
  maskPanelBody.style.minHeight = 0;
  maskPanelBody.style.direction = FlexDirection::Column;
  maskPanelBody.style.overflowX = Overflow::Hidden;
  maskPanelBody.style.overflowY = Overflow::Auto;
  maskPanelBody.addChild(std::move(maskEditor));
  maskPanel.addChild(std::move(maskPanelBody));
  workspace.addChild(std::move(maskPanel));
}