// app/shell/sidebar.hpp: the left sidebar: title, histogram and every pane
#pragma once

#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp" // View, Text, Size, Overflow, FlexDirection, EdgeInsets,
                      // FontWeight

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // Activity, kNoActivity
#include "app/constants/theme.hpp" // kColorPanelBg, kColorTextMuted
#include "app/state/state.hpp"
#include "app/panes/adjust_pane.hpp"    // buildAdjustPane
#include "app/panes/crop_pane.hpp"      // buildCropPane
#include "app/panes/curve_pane.hpp"     // buildCurvePane
#include "app/panes/export_pane.hpp"    // buildExportPane
#include "app/panes/grade_pane.hpp"     // buildGradePane
#include "app/panes/history_pane.hpp"   // buildHistoryPane
#include "app/panes/info_pane.hpp"      // buildInfoPane
#include "app/panes/luts_pane.hpp"      // buildLutsPane
#include "app/panes/clone_pane.hpp"     // buildClonePane
#include "app/panes/masks_pane.hpp"     // buildMaskPanes, MaskPaneViews
#include "app/panes/mix_pane.hpp"       // buildMixPane
#include "app/panes/presets_pane.hpp"   // buildPresetsPane
#include "app/panes/rotate_pane.hpp"    // buildRotatePane
#include "app/panes/snapshots_pane.hpp" // buildSnapshotsPane
#include "app/shell/histogram_view.hpp" // buildHistogramView

// ---- Sidebar (width driven by activeActivity: 0 when closed) ----
// Shell: owns width/background/padding and holds the pinned header
// (title + histogram). It does NOT scroll.
inline View buildSidebar(App &app, const std::vector<Activity> &activities,
                         View &maskEditor) {
  View sidebarShell;
  sidebarShell.style.height = Size::full();
  sidebarShell.style.flexShrink = 0;
  sidebarShell.style.direction = FlexDirection::Column;
  sidebarShell.style.backgroundColor = kColorPanelBg;
  sidebarShell.style.padding = EdgeInsets::all(12.0f);
  sidebarShell.style.overflowX = Overflow::Hidden;
  sidebarShell.style.overflowY = Overflow::Visible;
  sidebarShell.style.width = std::function<Size()>([&app] {
    return Size::pixel(app.state.ui.activeActivity != kNoActivity ? app.state.ui.sidebarWidth
                                                           : 0.0f);
  });

  // Body: all the panes live here, and this is the part that scrolls.
  View sidebar;
  sidebar.style.width = Size::full();
  sidebar.style.flexGrow = 1;
  sidebar.style.minHeight = 0;
  sidebar.style.direction = FlexDirection::Column;
  sidebar.style.overflowX = Overflow::Hidden;
  sidebar.style.overflowY = Overflow::Auto;

  Text sidebarTitle;
  sidebarTitle.label =
      std::function<std::string()>([activities, &app]() -> std::string {
        for (const auto &a : activities)
          if (a.id == app.state.ui.activeActivity)
            return a.title;
        return "";
      });
  sidebarTitle.fontSize = 12.0f;
  sidebarTitle.fontWeight = FontWeight::SemiBold;
  sidebarTitle.color = kColorTextMuted;
  sidebarTitle.style.margin = EdgeInsets{0, 0, 10, 0};
  sidebarTitle.style.flexShrink = 0;
  sidebarShell.addChild(std::move(sidebarTitle));

  sidebarShell.addChild(buildHistogramView(app));

  sidebar.addChild(buildInfoPane(app));
  sidebar.addChild(buildHistoryPane(app));
  sidebar.addChild(buildSnapshotsPane(app));
  sidebar.addChild(buildAdjustPane(app));
  sidebar.addChild(buildPresetsPane(app));
  sidebar.addChild(buildLutsPane(app));
  sidebar.addChild(buildClonePane(app));
  sidebar.addChild(buildCurvePane(app));
  sidebar.addChild(buildMixPane(app));
  sidebar.addChild(buildGradePane(app));
  MaskPaneViews masks = buildMaskPanes(app);
  sidebar.addChild(std::move(masks.pane));
  maskEditor = std::move(masks.editor);
  sidebar.addChild(buildCropPane(app));
  sidebar.addChild(buildRotatePane(app));
  sidebar.addChild(buildExportPane(app));

  sidebarShell.addChild(std::move(sidebar));

  return sidebarShell;
}
