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

#include "app/app_all.hpp"
#include "app/constants/activity.hpp" // Activity, kAdjustActivity, kColorGradingActivity,
    // kColorMixActivity, kCropActivity, kCurveActivity,
    // kExportActivity, kHistoryActivity, kInfoActivity,
    // kLutsActivity, kMasksActivity, kPresetsActivity,
    // kRotateActivity, kSnapshotsActivity
#include "app/constants/theme.hpp" // kColorRootBg

int main() {
  verifyAdjustmentSpecs();
  LiteUI ui("Literoom", -1, -1, /*hideTitlebar=*/true);
  // Zoom is in device pixels (100% = one image pixel per physical pixel), so
  // the display scale must be known before the first layout and follow the
  // window between monitors. The handler runs before LiteUI relayouts and
  // repaints.
  controller.editor.setDpr(ui.contentScale());
  ui.setScaleChangedHandler(
      [&ui] { controller.editor.setDpr(ui.contentScale()); });
  // A finished background job wakes the (otherwise sleeping) event loop.
  workers().setNotify([&ui] { ui.wake(); });
  // Once per poll (after every event, interval tick and wake), before any
  // canvas is polled: collect finished jobs and run the deferred recompute.
  // What this invalidates is drained in the same pass. Repaint requests from
  // other threads need no wiring: LiteUI wakes itself for a canvas's damage.
  ui.setPollHandler([] {
    pumpFrame();
    controller.library.collectThumbJobs();
  });
  // Joins every worker thread when main() is left, before `ui` is destroyed.
  const WorkersShutdownGuard workersGuard;

  installShortcuts(ui);

  const std::vector<Activity> activities = {
      {kInfoActivity, "Info", "I"},
      {kHistoryActivity, "History", "H"},
      {kSnapshotsActivity, "Snapshots", "S"},
      {kAdjustActivity, "Adjust", "A"},
      {kPresetsActivity, "Presets", "P"},
      {kLutsActivity, "LUTs", "L"},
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
  root.addChild(buildTitlebar(ui));

  // No image: the placeholder fills everything under the titlebar.
  root.addChild(buildNoImagePlaceholder());

  // Workspace: activity bar, sidebar, divider, canvas viewport.
  // Only shown while an image is open.

  View workspace;
  workspace.style.direction = FlexDirection::Row;
  workspace.style.width = Size::full();
  workspace.style.flexGrow = 1;
  workspace.style.display = std::function<Display()>(
      [] { return state.editor.image ? Display::Flex : Display::None; });
  // Clicking anywhere in the workspace that isn't itself a button
  // (e.g. the canvas, or blank sidebar space) closes an open menu too.
  workspace.onPointerDown = [](PointerEvent &e) {
    if (e.button == MouseButton::Left)
      controller.ui.closeMenus();
  };

  workspace.addChild(buildActivityBar(activities));

  // The selected mask's editor is built together with the Masks pane (in the
  // sidebar) but lives in the right-hand panel, added below.
  View maskEditor;
  workspace.addChild(buildSidebar(activities, maskEditor));
  workspace.addChild(buildSidebarDivider());
  workspace.addChild(buildCenterColumn());
  addMaskPanel(workspace, std::move(maskEditor));

  root.addChild(std::move(workspace));

  View statusBar = buildStatusBar();
  statusBar.style.display = std::function<Display()>(
      [] { return state.editor.image ? Display::Flex : Display::None; });
  root.addChild(std::move(statusBar));

  applyClickCursors(root);
  ui.setRoot(std::move(root));
  ui.run();
  controller.editor.flushSidecar(); // edits made since the last autosave
  // workersGuard joins the worker threads as main() returns, before `ui` is
  // destroyed (a decode still running is waited out).
  return 0;
}