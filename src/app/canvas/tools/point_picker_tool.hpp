// app/canvas/tools/point_picker_tool.hpp: the Point Color eyedropper (Color Mix pane)
//
// Registered for the Color Mix activity, engaged only while armed. A single click, like
// the white-balance picker (wb_picker_tool.hpp).
#pragma once

#include "app/canvas/canvas_tool.hpp"      // CanvasTool
#include "app/controller/picker_tools.hpp" // PickerTools

class PointPickerTool final : public CanvasTool {
public:
  explicit PointPickerTool(PickerTools &picker) : picker_(picker) {}

  bool engaged() override { return picker_.pointPickerActive(); }
  void press(float lx, float ly) override { picker_.pointPress(lx, ly); }
  void drag(float, float) override {}
  void release() override {}
  void deactivated() override { picker_.cancelPointPicker(); }

private:
  PickerTools &picker_;
};
