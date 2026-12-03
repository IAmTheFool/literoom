// app/shell/sidebar_divider.hpp: the draggable divider right of the sidebar
#pragma once

#include <functional> // std::function

#include "liteui.hpp" // View, Size, Cursor

#include "app/constants/activity.hpp" // kNoActivity
#include "app/constants/layout.hpp" // kDividerW
#include "app/constants/theme.hpp" // kColorDivider, kColorDividerHover
#include "app/controller/controller.hpp" // controller.ui.dragSidebarDivider
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"      // bindDrag

// ---- Vertical divider — drag to resize the sidebar ----
inline View buildSidebarDivider() {
  View vDivider;
  vDivider.style.height = Size::full();
  vDivider.style.flexShrink = 0;
  vDivider.style.backgroundColor = kColorDivider;
  vDivider.style.hoverColor = kColorDividerHover;
  vDivider.style.width = std::function<Size()>([] {
    return Size::pixel(state.ui.activeActivity != kNoActivity ? kDividerW : 0.0f);
  });

  {
    auto resize = [](float localX, float) {
      controller.ui.dragSidebarDivider(localX);
    };
    bindDrag(vDivider, resize, resize, nullptr, nullptr, Cursor::ResizeEW);
  }

  return vDivider;
}