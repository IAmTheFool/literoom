// app/controller/controller.hpp: the one `controller` of the editor
//
// The counterpart of app/state/state.hpp. Include this where you need to
// change the state; it pulls in all the controllers and owns one of each.
//
//   controller.editor    the open picture: pipeline, edits, crop, view,
//                        sidecar, rating (editor_controller.hpp)
//   controller.ui        shell, pane tabs, histogram, scopes, readout
//                        (ui_controller.hpp)
//   controller.library   the filmstrip: open, select, filter, thumbnails
//                        (library_controller.hpp)
//   controller.exporter  the Export pane's settings and the export actions
//                        (export_controller.hpp)
//   controller.look      the look: tone curves, Color Mixer / Grading,
//                        presets, Copy / Paste Settings, LUTs
//                        (look_controller.hpp)
//   controller.mask      masks: list, parts, canvas tools, object selection
//                        (mask_controller.hpp)
//
// Controllers hold no picture data of their own (that is `state`); the only
// thing they keep is the export run record. The one dependency between them is
// that the editor tells the library when the open picture changes, so
// `editor` is built with a reference to `library`, `exporter` and `look` with
// one to `editor`, and `mask` with `editor` and `ui`. The other direction (the
// library asking the editor to do something) is a handler set in the
// constructor below: adopt a picture that needs no decode, and save the open
// picture's pending edits (a new virtual copy starts from them). Member order
// below matters: `library` is declared (and so constructed) first.
//
// UiController's status line (setStatus / clearStatus) and its selection drops
// (dropCurveSelections, resetForNewPicture, ...) are static: they only touch
// `state.ui`, so the other controllers and the runtime helpers call them
// directly (UiController::setStatus(...)) without holding a UiController.
//
// main() installs pumpFrame() as the window's poll handler (ui.setPollHandler),
// so it runs once per poll, before any canvas: it runs the object segmentation
// poll, the editor's pump, the LUT preview poll and the export batch's poll.
// The state-polled canvases (pollDamage) then run, the histogram's recompute
// (controller.ui.recomputeIfStale()) among them.
//
// Included by app/app_all.hpp, so main() and the shell files (app/shell/*.hpp)
// use it; the panes and the widget headers (widgets, color_ui, curve_editor,
// the mask files, ...) include it too. Everything that changes `state` is in
// a controller now; the free-function headers that remain are painters,
// read-only helpers (selMask, curveHit, lutRowDetail, ...) and widget builders.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include "app/controller/editor_controller.hpp"
#include "app/controller/export_controller.hpp"
#include "app/controller/library_controller.hpp"
#include "app/controller/look_controller.hpp"
#include "app/controller/mask_controller.hpp"
#include "app/controller/ui_controller.hpp"

#include <functional> // std::function
#include <memory>     // std::shared_ptr, std::weak_ptr
#include <utility>    // std::move
#include <vector>

struct Controller {
  LibraryController library;
  EditorController editor{library};
  UiController ui;
  ExportController exporter{editor};
  LookController look{editor};
  MaskController mask{editor, ui};

  // The library asks the editor to adopt a picture that needs no decode (a
  // virtual copy of the open one) and to save the open picture's edits before a
  // virtual copy is made from them; these are the only links in that direction.
  Controller() {
    library.setAdoptHandler([this](DecodeWorker::Result &&r) {
      editor.adoptDecoded(std::move(r));
    });
    library.setFlushHandler([this] { editor.flushSidecar(); });
  }
  Controller(const Controller &) = delete; // the handler captures `this`
  Controller &operator=(const Controller &) = delete;
};

inline Controller controller;

// Canvases whose repaint is decided by comparing state, not by a push from the
// code that changed it (the histogram, the curve editors, the LUT thumbnails,
// the grade wheels). pollDamage() hands back the CanvasDamage to give the
// canvas (View::canvasDamage); pumpFrame() then calls `changed` once per frame
// and invalidateAll()s that damage when it returns true. `changed` has the
// contract of the old canvasDirtySource: true once per change. The registry
// only keeps a weak reference, so a canvas that is destroyed (a rebuilt row)
// drops out on its own. UI thread only.
struct DamagePoll {
  std::weak_ptr<CanvasDamage> damage;
  std::function<bool()> changed;
};
inline std::vector<DamagePoll> &damagePolls() {
  static std::vector<DamagePoll> polls;
  return polls;
}
inline std::shared_ptr<CanvasDamage> pollDamage(std::function<bool()> changed) {
  auto d = std::make_shared<CanvasDamage>();
  damagePolls().push_back({d, std::move(changed)});
  return d;
}
inline void pollCanvasDamage() {
  auto &polls = damagePolls();
  for (size_t i = 0; i < polls.size();) {
    const std::shared_ptr<CanvasDamage> d = polls[i].damage.lock();
    if (!d) {
      polls[i] = std::move(polls.back());
      polls.pop_back();
      continue;
    }
    if (polls[i].changed())
      d->invalidateAll();
    ++i;
  }
}

// The once-per-frame poll: collects every finished background job (render,
// geometry, decode, segmentation, sync, LUT previews, export), saves a finished
// change, and runs the deferred recompute of a slider drag. Idempotent, so a
// stray extra call (a test, a canvas) is harmless.
inline void pumpFrame() {
  controller.mask.clampSelection();    // selMask() / selPart() clamp on read; this
                                       // writes the clamped values back
  controller.mask.collectSegmentJob(); // before the pump, so its edit is
                                       // rendered in this same frame
  controller.editor.pump();
  controller.look.pollLutPreviews();
  controller.exporter.collectExportJob();
  pollCanvasDamage(); // last: reads what the steps above changed
}