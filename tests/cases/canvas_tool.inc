// cases/canvas_tool.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace canvas_tool_cases
// so they cannot collide with other cases.
//
// The canvas asks the ONE active CanvasTool (app/canvas/canvas_tool.hpp) instead of
// asking which pane is open. These cases cover what makes that true: the tab changes
// (UiController::selectActivity / showActivity / toggleSidebar) pick the tool, the
// Controller registers the three real tools, and leaving Adjust disarms the picker.
// The pointer routing itself is in shell/center_column.hpp (it needs a View).

#include "app/app.hpp"
#include "app/canvas/canvas_tool.hpp"
#include "app/constants/activity.hpp"
#include "app/controller/ui_controller.hpp"
#include "app/services/workers.hpp"
#include "app/state/state.hpp"

#include <memory>

namespace canvas_tool_cases
{
// A tool that only counts what it was told.
struct FakeTool final : CanvasTool
{
  int deactivatedCount = 0;
  void press(float, float) override {}
  void drag(float, float) override {}
  void release() override {}
  void deactivated() override { ++deactivatedCount; }
};

TEST_CASE("canvas_tool: the open tab picks the active tool", "[canvas_tool]")
{
  State state;
  Workers workers;
  UiController ui(state, workers);
  FakeTool crop, masks;
  ui.registerTool(kCropActivity, crop);
  ui.registerTool(kMasksActivity, masks);

  CHECK(ui.activeTool() == nullptr); // Info is open at start, and has no tool

  ui.selectActivity(kCropActivity);
  CHECK(ui.activeTool() == &crop);
  ui.selectActivity(kMasksActivity);
  CHECK(ui.activeTool() == &masks);
  CHECK(crop.deactivatedCount == 1);

  // An activity without a tool: no tool, and the one being left is told.
  ui.selectActivity(kHistoryActivity);
  CHECK(ui.activeTool() == nullptr);
  CHECK(masks.deactivatedCount == 1);

  // A second click on the open tab closes the sidebar: no tool.
  ui.selectActivity(kCropActivity);
  CHECK(ui.activeTool() == &crop);
  ui.selectActivity(kCropActivity);
  CHECK(state.ui.activeActivity == kNoActivity);
  CHECK(ui.activeTool() == nullptr);
  CHECK(crop.deactivatedCount == 2);
}

TEST_CASE("canvas_tool: showActivity and toggleSidebar keep the tool in step", "[canvas_tool]")
{
  State state;
  Workers workers;
  UiController ui(state, workers);
  FakeTool crop;
  ui.registerTool(kCropActivity, crop);

  ui.showActivity(kCropActivity);
  CHECK(ui.activeTool() == &crop);
  ui.showActivity(kCropActivity); // the same tab again: nothing was left
  CHECK(ui.activeTool() == &crop);
  CHECK(crop.deactivatedCount == 0);

  ui.toggleSidebar(); // open -> closed
  CHECK(state.ui.activeActivity == kNoActivity);
  CHECK(ui.activeTool() == nullptr);
  CHECK(crop.deactivatedCount == 1);

  ui.toggleSidebar(); // closed -> Info
  CHECK(state.ui.activeActivity == kInfoActivity);
  CHECK(ui.activeTool() == nullptr);
  CHECK(crop.deactivatedCount == 1);
}

TEST_CASE("canvas_tool: the Controller registers the crop, picker, mask and curve tools", "[canvas_tool]")
{
  App app;
  UiController &ui = app.controller.ui;

  ui.selectActivity(kCropActivity);
  CHECK(ui.activeTool() == &app.controller.cropTool);
  ui.selectActivity(kAdjustActivity);
  CHECK(ui.activeTool() == &app.controller.wbTool);
  ui.selectActivity(kMasksActivity);
  CHECK(ui.activeTool() == &app.controller.maskTool);
  ui.selectActivity(kCurveActivity);
  CHECK(ui.activeTool() == &app.controller.curveTool);
  CHECK_FALSE(app.controller.curveTool.engaged()); // not armed: a drag pans
  ui.selectActivity(kColorMixActivity);
  CHECK(ui.activeTool() == &app.controller.pointTool);
  CHECK_FALSE(app.controller.pointTool.engaged()); // not armed: a drag pans
  for (const int id : {kInfoActivity, kRotateActivity, kColorGradingActivity, kExportActivity, kHistoryActivity,
                       kPresetsActivity, kSnapshotsActivity, kLutsActivity})
  {
    ui.selectActivity(id);
    CHECK(ui.activeTool() == nullptr);
  }
}

TEST_CASE("canvas_tool: tools are engaged only with a picture, the picker only while armed", "[canvas_tool]")
{
  App app;
  UiController &ui = app.controller.ui;

  ui.selectActivity(kCropActivity);
  CHECK_FALSE(app.controller.cropTool.engaged()); // no picture: the press pans
  ui.selectActivity(kMasksActivity);
  CHECK_FALSE(app.controller.maskTool.engaged());

  app.state.editor.chain.image = std::make_shared<CanvasImage>(8, 8);
  ui.selectActivity(kCropActivity);
  CHECK(app.controller.cropTool.engaged());
  ui.selectActivity(kMasksActivity);
  CHECK(app.controller.maskTool.engaged());

  ui.selectActivity(kAdjustActivity);
  CHECK(ui.activeTool() == &app.controller.wbTool);
  CHECK_FALSE(app.controller.wbTool.engaged()); // Adjust is open but the picker is not armed
}

TEST_CASE("canvas_tool: the white-balance picker is the tool only while armed, and leaving Adjust disarms it", "[canvas_tool]")
{
  App app;
  app.state.editor.chain.image = std::make_shared<CanvasImage>(8, 8);
  UiController &ui = app.controller.ui;

  // Arming from another tab (the W key) opens Adjust and makes the picker the tool.
  ui.selectActivity(kCropActivity);
  app.controller.picker.toggleWbPicker();
  CHECK(app.state.ui.activeActivity == kAdjustActivity);
  CHECK(ui.activeTool() == &app.controller.wbTool);
  CHECK(app.state.editor.wbPicking);
  CHECK(app.controller.wbTool.engaged());

  // Another tab: the picker is disarmed at once ...
  ui.selectActivity(kCropActivity);
  CHECK_FALSE(app.state.editor.wbPicking);
  // ... so coming back does not wake it up.
  ui.selectActivity(kAdjustActivity);
  CHECK_FALSE(app.controller.wbTool.engaged());

  // Closing the sidebar disarms it too.
  app.controller.picker.toggleWbPicker();
  CHECK(app.controller.wbTool.engaged());
  ui.selectActivity(kAdjustActivity); // second click on the open tab: sidebar closes
  CHECK(ui.activeTool() == nullptr);
  CHECK_FALSE(app.state.editor.wbPicking);
}
} // namespace canvas_tool_cases
