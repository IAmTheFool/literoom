// app/canvas/tools/crop_tool.hpp: the Crop pane's canvas tool (the selection rectangle)
//
// The selection, its hit test and the drag math are EditorController's
// (cropPress / cropDrag / cropRelease) and app/shared/crop_geom.hpp; this only
// connects them to the canvas and paints the selection.
#pragma once

#include "liteui.hpp"                         // CanvasContext
#include "app/canvas/canvas_tool.hpp"         // CanvasTool
#include "app/canvas/crop_overlay.hpp"        // paintCropOverlay
#include "app/controller/editor_controller.hpp" // EditorController
#include "app/state/state.hpp"                // State

class CropTool final : public CanvasTool {
public:
  CropTool(State &state, EditorController &editor)
      : state_(state), editor_(editor) {}

  bool engaged() override { return state_.editor.image != nullptr; }
  void press(float lx, float ly) override { editor_.cropPress(lx, ly); }
  void drag(float lx, float ly) override { editor_.cropDrag(lx, ly); }
  void release() override { editor_.cropRelease(); }
  void paintOverlay(const State &state, CanvasContext &ctx) const override {
    paintCropOverlay(state, ctx);
  }

private:
  State &state_;
  EditorController &editor_;
};
