// app/canvas/tools/crop_tool.hpp: the Crop pane's canvas tool (the selection rectangle)
//
// The selection, its hit test and the drag math are CropController's
// (press / drag / release) and app/shared/crop_geom.hpp; this only connects
// them to the canvas and paints the selection.
#pragma once

#include "liteui.hpp"                         // CanvasContext
#include "app/canvas/canvas_tool.hpp"         // CanvasTool
#include "app/canvas/crop_overlay.hpp"        // paintCropOverlay
#include "app/controller/crop_controller.hpp"  // CropController
#include "app/state/state.hpp"                // State

class CropTool final : public CanvasTool {
public:
  CropTool(State &state, CropController &crop)
      : state_(state), crop_(crop) {}

  bool engaged() override { return state_.editor.chain.image != nullptr; }
  void press(float lx, float ly) override { crop_.press(lx, ly); }
  void drag(float lx, float ly) override { crop_.drag(lx, ly); }
  void release() override { crop_.release(); }
  void paintOverlay(const State &state, CanvasContext &ctx) const override {
    paintCropOverlay(state, ctx);
  }

private:
  State &state_;
  CropController &crop_;
};
