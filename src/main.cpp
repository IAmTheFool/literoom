// Literoom - the photo editor: UI and glue around the engine headers.
//
// Every header lives behind app/app_all.hpp; this file only holds main().

// The LiteUI implementation is compiled into exactly one translation unit of a
// program: this one. The define and the include after it must stay the FIRST
// thing in the file, because liteui.hpp turns into the library's implementation
// only if the define is already visible the first time the header is included.
#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"

#include <functional> // std::function
#include <utility>    // std::move
#include <vector>     // std::vector<Activity>

#include "app/app.hpp"
#include "app/app_all.hpp"
#include "app/constants/activity.hpp" // Activity, kAdjustActivity, kColorGradingActivity,
    // kColorMixActivity, kCropActivity, kCurveActivity,
    // kExportActivity, kHistoryActivity, kInfoActivity,
    // kLutsActivity, kMasksActivity, kPresetsActivity,
    // kRotateActivity, kSnapshotsActivity
#include "app/constants/theme.hpp" // kColorRootBg
#include "app/platform/monitor_profile.hpp" // queryMonitorProfile
#include "app/services/os_display.hpp"       // OsDisplayWatcher
#include "engine/io/app_settings.hpp"        // appSettingsPath

int main() {
  verifyAdjustmentSpecs();
  LiteUI ui("Literoom", -1, -1, /*hideTitlebar=*/true);
  // Owns the state, the workers and the controller. Declared AFTER the window
  // so it is destroyed BEFORE it: the worker threads are joined (a decode
  // still running is waited out) before the window their notify callback
  // captured goes away.
  App app;
  // The monitor's color space. First what the system says about the window's monitor (and again
  // whenever the window moves to another one, the display setup changes or the program is re-activated), then
  // the saved choice, so that a saved "Automatic" resolves against a real report. Both before the first picture
  // opens, so it is shown in the right colors from the start.
  OsDisplayWatcher osDisplay([&ui](const std::string &monitor) { return queryMonitorProfile(ui, monitor); });
  const auto refreshOsDisplay = [&ui, &app, &osDisplay] {
    app.controller.display.setOsDisplay(osDisplay.refresh(ui.monitorDeviceName()));
  };
  // When the pictures are shown in the system's own report of the monitor, say so to the window system.
  app.controller.display.setContentColorHandler([&ui](bool followsSystem) {
    ui.setContentColor(followsSystem ? ContentColor::Monitor : ContentColor::Unspecified);
  });
  ui.setDisplayChangedHandler(refreshOsDisplay);
  refreshOsDisplay();
  app.controller.display.useSettingsFile(appSettingsPath());
  app.controller.display.loadSettings();
  // Zoom is in device pixels (100% = one image pixel per physical pixel), so
  // the display scale must be known before the first layout and follow the
  // window between monitors. The handler runs before LiteUI relayouts and
  // repaints.
  app.controller.viewport.setDpr(ui.contentScale());
  ui.setScaleChangedHandler(
      [&ui, &app] { app.controller.viewport.setDpr(ui.contentScale()); });
  // A finished background job wakes the (otherwise sleeping) event loop.
  app.workers.setNotify([&ui] { ui.wake(); });
  // Once per poll (after every event, interval tick and wake), before any
  // canvas is polled: collect finished jobs and run the deferred recompute.
  // What this invalidates is drained in the same pass. Repaint requests from
  // other threads need no wiring: LiteUI wakes itself for a canvas's damage.
  ui.setPollHandler([&app] {
    pumpFrame(app);
    app.controller.library.collectThumbJobs();
  });

  installShortcuts(app, ui);

  const std::vector<Activity> activities = {
      {kInfoActivity, "Info", "I"},
      {kHistoryActivity, "History", "H"},
      {kSnapshotsActivity, "Snapshots", "S"},
      {kAdjustActivity, "Adjust", "A"},
      {kPresetsActivity, "Presets", "P"},
      {kLutsActivity, "LUTs", "L"},
      {kCloneActivity, "Clone", "C"},
      {kCurveActivity, "Curve", "~"},
      {kColorMixActivity, "Color Mix", "M"},
      {kColorGradingActivity, "Color Grading", "G"},
      {kMasksActivity, "Masks", "\u25D0"},
      {kCropActivity, "Crop", "C"},
      {kRotateActivity, "Rotate", "R"},
      {kExportActivity, "Export", "E"},
  };

  View root;
  root.style.direction = FlexDirection::Column;
  root.style.width = Size::full();
  root.style.height = Size::full();
  root.style.backgroundColor = kColorRootBg;

  // The titlebar hides its menus itself while no image is open.
  root.addChild(buildTitlebar(app, ui));

  // No image: the placeholder fills everything under the titlebar.
  root.addChild(buildNoImagePlaceholder(app));

  // Workspace: activity bar, sidebar, divider, canvas viewport.
  // Only shown while an image is open.

  View workspace;
  workspace.style.direction = FlexDirection::Row;
  workspace.style.width = Size::full();
  workspace.style.flexGrow = 1;
  workspace.style.display = std::function<Display()>(
      [&app] { return app.state.editor.chain.image ? Display::Flex : Display::None; });
  // Clicking anywhere in the workspace that isn't itself a button
  // (e.g. the canvas, or blank sidebar space) closes an open menu too.
  workspace.onPointerDown = [&app](PointerEvent &e) {
    if (e.button == MouseButton::Left)
      app.controller.ui.closeMenus();
  };

  workspace.addChild(buildActivityBar(app, activities));

  // The selected mask's editor is built together with the Masks pane (in the
  // sidebar) but lives in the right-hand panel, added below.
  View maskEditor;
  workspace.addChild(buildSidebar(app, activities, maskEditor));
  workspace.addChild(buildSidebarDivider(app));
  workspace.addChild(buildCenterColumn(app));
  addMaskPanel(app, workspace, std::move(maskEditor));

  root.addChild(std::move(workspace));

  View statusBar = buildStatusBar(app);
  statusBar.style.display = std::function<Display()>(
      [&app] { return app.state.editor.chain.image ? Display::Flex : Display::None; });
  root.addChild(std::move(statusBar));

  applyClickCursors(root);
  ui.setRoot(std::move(root));
  ui.run();
  ui.setDisplayChangedHandler(nullptr); // it reaches `app` and `osDisplay`, which go first
  app.controller.sidecar.flush(); // edits made since the last autosave
  // `app` is destroyed as main() returns, before `ui`: see above.
  return 0;
}