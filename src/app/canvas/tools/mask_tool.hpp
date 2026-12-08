// app/canvas/tools/mask_tool.hpp: the Masks pane's canvas tool
//
// One tool for every mask part (radial, linear, rectangle, brush, polygon /
// lasso, object, color range): which one a gesture drives is decided by the
// selected part, inside MaskController::maskPress / maskDrag. This only
// connects the gestures to the canvas and paints the overlay.
#pragma once

#include "liteui.hpp"                         // CanvasContext
#include "app/canvas/canvas_tool.hpp"         // CanvasTool
#include "app/controller/mask_controller.hpp" // MaskController
#include "app/masks/mask_overlays.hpp"        // paintMaskOverlay
#include "app/state/state.hpp"                // State, MaskUi

class MaskTool final : public CanvasTool {
public:
  MaskTool(State &state, MaskController &mask) : state_(state), mask_(mask) {}

  bool engaged() override { return state_.editor.chain.image != nullptr; }
  void press(float lx, float ly) override { mask_.maskPress(lx, ly); }
  void drag(float lx, float ly) override { mask_.maskDrag(lx, ly); }
  void release() override {
    // A press that started no drag (a click on nothing) has nothing to end.
    if (state_.editor.mask.drag != MaskUi::Drag::None)
      mask_.maskEndDrag();
  }
  // Object part: a right click adds the opposite kind of point; polygon part:
  // it removes the vertex under the pointer.
  void pressRight(float lx, float ly) override {
    mask_.objectPress(lx, ly, true);
    mask_.polygonRightPress(lx, ly);
  }
  void paintOverlay(const State &state, CanvasContext &ctx) const override {
    paintMaskOverlay(state, ctx);
  }

private:
  State &state_;
  MaskController &mask_;
};
