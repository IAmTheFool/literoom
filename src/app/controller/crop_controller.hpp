// app/controller/crop_controller.hpp: the Crop pane's selection tool
//
// The rectangle the user drags out on the canvas, before it is applied: whether the
// tool is live, the aspect lock, the press / drag / release gestures (move, resize,
// new), and putting the selection back to "the whole picture" when the picture
// underneath it is rebuilt. It works on `state` alone (`state.editor.crop`, a CropUi):
// no worker, no other controller. The rectangle arithmetic itself is
// app/shared/crop_geom.hpp.
//
// Applying the selection is NOT here. That is an edit (one undo step, then the
// picture is rebuilt), so EditorController::applyCrop / removeCrop do it, the same
// way restoring a snapshot does; EditorController calls resetSelection() when a
// rebuilt picture lands. The canvas side (painting the rectangle, handing the mouse
// to press / drag / release) is CropTool in app/canvas/tools/.
//
//   active, aspect, setAspect     is the tool live, the locked ratio, changing it
//   press, drag, release          the canvas mouse handlers
//   resetSelection                the whole (new) picture, fitted to the lock
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm> // std::clamp
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <optional>
#include <string>

#include "app/constants/activity.hpp" // kCropActivity
#include "app/constants/layout.hpp"   // kCropHitPx, kCropMinPx
#include "app/shared/crop_geom.hpp"   // CropSel, cropHitTest, cropResize, cropMove, ...
#include "app/state/state.hpp"        // State

// The Crop pane is open on a shown picture: the selection is visible and editable.
// A free function like maskToolActive(), so MaskController can ask without holding
// a CropController.
inline bool cropToolActive(const State &state) {
  return state.ui.activeActivity == kCropActivity && state.editor.chain.image != nullptr;
}

class CropController {
public:
  explicit CropController(State &state) : state_(state) {}

  // The Crop pane is open on a shown picture: the selection is visible and
  // editable.
  bool active() const { return cropToolActive(state_); }

  // Width / height ratio the selection is locked to, or 0 for free-form.
  float aspect() const {
    const EditorState &e = state_.editor;
    if (e.crop.aspectIdx >= kCropAspects.size())
      return e.crop.customRatio;
    return cropAspectRatio(kCropAspects[e.crop.aspectIdx].ratio,
                           e.chain.source ? e.chain.source->width : 0,
                           e.chain.source ? e.chain.source->height : 0);
  }

  void setAspect(size_t idx) {
    state_.editor.crop.aspectIdx = idx;
    cropFitToAspect(state_.editor.crop, aspect());
    state_.editor.invalidate();
  }

  // Locks the selection to a typed ratio ("5:4", "2.35"). False, and nothing
  // else changes, when the text is not a usable ratio.
  bool setCustomAspect(const std::string &typed) {
    CropUi &c = state_.editor.crop;
    const std::optional<float> r = parseCropRatio(typed);
    c.ratioRejected = !r;
    if (!r)
      return false;
    c.customRatio = *r;
    setAspect(kCropCustomAspect);
    return true;
  }

  void setOverlay(CropOverlay kind) {
    state_.editor.crop.overlay = kind;
    state_.editor.invalidate();
  }

  void setOutsideDim(float percent) {
    state_.editor.crop.outsideDim =
        std::clamp(static_cast<int>(std::lround(percent)), 0, 100);
    state_.editor.invalidate();
  }

  // Selection = the whole picture being cropped (then fitted to the aspect lock).
  void resetSelection() {
    EditorState &e = state_.editor;
    CropUi &c = e.crop;
    static_cast<CropSel &>(c) =
        cropWholePicture(e.chain.source ? e.chain.source->width : 0,
                         e.chain.source ? e.chain.source->height : 0, aspect());
    c.drag = CropUi::Drag::None;
  }

  // Canvas mouse handlers. (lx, ly) are canvas-local screen px; dividing by the
  // zoom gives picture pixels.
  void press(float lx, float ly) {
    state_.ui.openMenu = -1; // the canvas swallows presses that used to fall
                            // through to the workspace's "close menu" handler
    if (!active())
      return;
    EditorState &e = state_.editor;
    CropUi &c = e.crop;
    const float px = cropPointerPx(lx, e.view.zoom, e.docWidth());
    const float py = cropPointerPx(ly, e.view.zoom, e.docHeight());
    const int hit = cropHitTest(c, px, py, kCropHitPx / e.view.zoom);
    if (hit == kEdgeMove) {
      c.drag = CropUi::Drag::Move;
      c.grabX = px - c.l;
      c.grabY = py - c.t;
    } else if (hit) {
      c.drag = CropUi::Drag::Resize;
      c.mask = hit;
    } else {
      // Empty area: start a new selection here. The old one stays until the
      // pointer actually moves, so a plain click doesn't wipe it out.
      c.drag = CropUi::Drag::New;
      c.ax = px;
      c.ay = py;
    }
  }

  void drag(float lx, float ly) {
    EditorState &e = state_.editor;
    CropUi &c = e.crop;
    if (!active() || c.drag == CropUi::Drag::None)
      return;
    const float W = e.docWidth(), H = e.docHeight();
    const float px = cropPointerPx(lx, e.view.zoom, W);
    const float py = cropPointerPx(ly, e.view.zoom, H);
    switch (c.drag) {
    case CropUi::Drag::New:
      cropDragCorner(c, c.ax, c.ay, px, py, W, H, aspect());
      break;
    case CropUi::Drag::Resize:
      cropResize(c, c.mask, px, py, W, H, aspect(), kCropMinPx);
      break;
    case CropUi::Drag::Move:
      cropMove(c, px, py, c.grabX, c.grabY, W, H);
      break;
    case CropUi::Drag::None:
      break;
    }
    e.invalidate();
  }

  // The pointer was released (or the press cancelled).
  void release() { state_.editor.crop.drag = CropUi::Drag::None; }

private:
  State &state_;
};
