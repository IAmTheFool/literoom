// app/app_all.hpp - every app header the editor's main() uses.
//
// Why this file exists: main.cpp holds only main(), so the tests that need the
// whole app (the golden render test, the LUT pane test, both translation units
// of the ODR test) include this header to get the same app headers without a
// main().
//
// The LiteUI implementation is NOT defined here. Whoever includes this header
// and wants the implementation compiled in defines LITEUI_IMPLEMENTATION before
// the first include of liteui.hpp (main.cpp and the first ODR unit do; the
// second ODR unit does not).
#pragma once

#include "liteui.hpp"

#include "app/app.hpp"                    // App: owns state, workers, controller
#include "app/canvas/canvas_view.hpp"     // ViewGeo, paintViewBars
#include "app/controller/controller.hpp"  // controller, pumpFrame()
#include "app/services/saved_edits.hpp"    // sidecarPath, pictureLabel
#include "app/services/startup_checks.hpp" // verifyAdjustmentSpecs
#include "app/services/workers.hpp"        // Workers
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp" // applyClickCursors

#include "app/shell/activity_bar.hpp"         // buildActivityBar
#include "app/shell/center_column.hpp"        // buildCenterColumn
#include "app/shell/mask_panel.hpp"           // addMaskPanel
#include "app/shell/no_image_placeholder.hpp" // buildNoImagePlaceholder
#include "app/shell/shortcuts.hpp"            // installShortcuts
#include "app/shell/sidebar.hpp"              // buildSidebar
#include "app/shell/sidebar_divider.hpp"      // buildSidebarDivider
#include "app/shell/status_bar.hpp"           // buildStatusBar
#include "app/shell/titlebar.hpp"             // buildTitlebar