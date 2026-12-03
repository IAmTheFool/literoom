// app/app_all.hpp - every app header the editor's main() uses, in the order
// main.cpp used to include them.
//
// Why this file exists: the golden render test, the LUT pane test and both
// translation units of the ODR test used to #include "main.cpp" with `main`
// renamed by a macro (and a hand-kept list of standard headers pulled in first
// so the macro could not touch them). They include this header instead: the
// same app headers, no main(), no macro.
//
// The LiteUI implementation is NOT defined here. Whoever includes this header
// and wants the implementation compiled in defines LITEUI_IMPLEMENTATION before
// the first include of liteui.hpp (main.cpp and the first ODR unit do; the
// second ODR unit does not).
#pragma once

#include "liteui.hpp"

#include "app/canvas/canvas_view.hpp"     // ViewGeo, paintViewBars
#include "app/controller/controller.hpp"  // controller, pumpFrame()
#include "app/runtime/saved_edits.hpp"    // sidecarPath, pictureLabel
#include "app/runtime/startup_checks.hpp" // verifyAdjustmentSpecs
#include "app/runtime/workers.hpp"        // workers(), WorkersShutdownGuard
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