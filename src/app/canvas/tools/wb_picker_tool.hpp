// app/canvas/tools/wb_picker_tool.hpp: the white-balance picker (Adjust pane)
//
// Registered for the Adjust activity, but only engaged while the picker is
// armed (the Adjust button or the W key, EditorController::toggleWbPicker);
// otherwise a drag on the canvas pans as usual. A single click, so there is
// nothing to drag or release, and no overlay.
#pragma once

#include "app/canvas/canvas_tool.hpp"           // CanvasTool
#include "app/controller/editor_controller.hpp" // EditorController

class WbPickerTool final : public CanvasTool {
public:
  explicit WbPickerTool(EditorController &editor) : editor_(editor) {}

  // Also disarms the picker when it stopped making sense (Before / After, no
  // picture).
  bool engaged() override { return editor_.wbPickerActive(); }
  void press(float lx, float ly) override { editor_.wbPress(lx, ly); }
  void drag(float, float) override {}
  void release() override {}
  // Leaving Adjust disarms the picker, so it cannot wake up on a later visit.
  void deactivated() override { editor_.cancelWbPicker(); }

private:
  EditorController &editor_;
};
