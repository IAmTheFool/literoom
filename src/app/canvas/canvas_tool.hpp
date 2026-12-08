// app/canvas/canvas_tool.hpp: the interface of a tool that works on the picture canvas
//
// The canvas used to ask "is the Crop pane open? is the picker armed? is the
// Masks pane open?" in four places (press, drag, release, cursor, overlay).
// Now it asks the ONE active tool. UiController::selectActivity (and the other
// ways the open tab changes) sets which tool that is, from the table the
// Controller fills in (UiController::registerTool): an activity without a
// tool has none, and then a left drag on the canvas pans the view.
//
// To add a tool: write one class that derives from CanvasTool (see
// app/canvas/tools/), make one of it in `Controller`, and register it for its
// activity. Nothing in the canvas, the cursor or the painter changes.
//
// All coordinates are canvas-local screen px in the PICTURE's frame (the view's
// scroll and margin already taken off, see EditorController::viewLocal); divide
// by state.editor.view.zoom for picture pixels. UI thread only, like `state`.
#pragma once

#include "liteui.hpp"               // CanvasContext, Cursor
#include "app/state/state.hpp"      // State

class CanvasTool {
public:
  virtual ~CanvasTool() = default;

  // True while the tool has something to do with a press. The canvas hands a
  // left press to the active tool only then; otherwise (no picture, the picker
  // not armed) the press pans the view and the cursor stays the arrow. May
  // drop the tool's own armed state when it no longer makes sense.
  virtual bool engaged() { return true; }

  // A left press at (lx, ly) that starts a gesture. The canvas remembers this
  // tool and sends it the matching drag() and release(), even if the open tab
  // changes in between.
  virtual void press(float lx, float ly) = 0;

  // The pointer that pressed moved with the left button held.
  virtual void drag(float lx, float ly) = 0;

  // The gesture ended (button up or cancelled). Always follows a press().
  virtual void release() = 0;

  // A right press. Most tools have no use for one.
  virtual void pressRight(float /*lx*/, float /*ly*/) {}

  // The cursor over the canvas while the tool is engaged.
  virtual Cursor cursor() const { return Cursor::Crosshair; }

  // Paints the tool's overlay. `ctx` is already scaled by state.editor.view.zoom
  // (picture pixels). Reads state, writes nothing: whatever it draws that has to
  // be derived first belongs in the prepare stage (see prepareFrame()).
  virtual void paintOverlay(const State & /*state*/, CanvasContext & /*ctx*/) const {}

  // The tool stopped being the active one (another tab, the sidebar closed).
  virtual void deactivated() {}
};
