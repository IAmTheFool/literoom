// app/canvas/tools/clone_tool.hpp: the Clone pane's canvas tool
#pragma once

#include "liteui.hpp"                          // CanvasContext
#include "app/canvas/canvas_tool.hpp"          // CanvasTool
#include "app/controller/clone_controller.hpp" // CloneController
#include "app/constants/theme.hpp"             // kColorWhite

class CloneTool final : public CanvasTool {
public:
  explicit CloneTool(CloneController &clone) : clone_(clone) {}

  bool engaged() override { return clone_.active(); }
  void press(float lx, float ly) override { clone_.press(lx, ly); }
  void drag(float lx, float ly) override { clone_.drag(lx, ly); }
  void release() override { clone_.release(); }
  void deactivated() override { clone_.cancel(); }

  // Every spot as a circle; the selected one also shows its source and a line to it.
  void paintOverlay(const State &state, CanvasContext &ctx) const override {
    const EditorState &e = state.editor;
    const CloneList list = clone_.shownSpots();
    const GeoFrame f = e.adjust.geoFrame();
    const float px = 1.0f / e.view.zoom; // one screen pixel, in picture units
    const int selected = e.clone.mode != CloneUi::Mode::Idle && e.clone.index < 0
                             ? static_cast<int>(list.size()) - 1
                             : e.cloneSelected();
    constexpr float kTwoPi = 6.28318530717959f;
    auto stroke = [&] {
      ctx.setStrokeColor(Color{0, 0, 0, 150});
      ctx.setLineWidth(px * 3.0f);
      ctx.stroke();
      ctx.setStrokeColor(kColorWhite);
      ctx.setLineWidth(px * 1.5f);
      ctx.stroke();
    };
    auto circle = [&](float x, float y, float r) {
      ctx.beginPath();
      ctx.arc(x, y, r, 0.0f, kTwoPi);
      stroke();
    };
    for (int i = 0; i < static_cast<int>(list.size()); ++i) {
      const CloneSpot &s = list[static_cast<size_t>(i)];
      float r = s.radius * static_cast<float>(std::min(f.origW, f.origH));
      if (f.warped) // Transform: the size on screen depends on the place
        r *= static_cast<float>(f.radiusScaleAt(s.x * f.origW, s.y * f.origH) / f.radiusScale());
      double x, y, sx, sy;
      f.toSrc(s.x * f.origW, s.y * f.origH, x, y);
      f.toSrc(s.sx * f.origW, s.sy * f.origH, sx, sy);
      const float fx = static_cast<float>(x), fy = static_cast<float>(y);
      if (i != selected) {
        circle(fx, fy, std::max(px * 4.0f, r * 0.25f)); // a small pin
        continue;
      }
      circle(fx, fy, r);
      circle(static_cast<float>(sx), static_cast<float>(sy), r);
      ctx.beginPath();
      ctx.moveTo(fx, fy);
      ctx.lineTo(static_cast<float>(sx), static_cast<float>(sy));
      stroke();
    }
  }

private:
  CloneController &clone_;
};
