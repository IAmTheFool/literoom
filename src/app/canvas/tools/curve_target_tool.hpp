// app/canvas/tools/curve_target_tool.hpp: the Curve pane's "Adjust on Picture"
//
// Registered for the Curve activity, engaged only while armed (the pane's
// button); otherwise a drag on the canvas pans as usual. The state changes live
// in LookController.
#pragma once

#include "app/canvas/canvas_tool.hpp"         // CanvasTool
#include "app/controller/look_controller.hpp" // LookController

class CurveTargetTool final : public CanvasTool {
public:
  explicit CurveTargetTool(LookController &look) : look_(look) {}

  bool engaged() override { return look_.curveTargetActive(); }
  void press(float lx, float ly) override { look_.curveTargetPress(lx, ly); }
  void drag(float lx, float ly) override { look_.curveTargetDrag(lx, ly); }
  void release() override { look_.curveTargetRelease(); }
  Cursor cursor() const override { return Cursor::ResizeNS; }
  void deactivated() override { look_.cancelCurveTarget(); }

private:
  LookController &look_;
};
