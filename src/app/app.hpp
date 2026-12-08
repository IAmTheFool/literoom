// app/app.hpp: the App: the one owner of everything the editor keeps
//
// The App owns every part of the editor in one place, so their order of
// construction and destruction is written down here and not left to the order
// of the headers:
//
//   state       the data (editor, ui, library, exportCfg, lut)
//   runtime     the UI objects that are not data: GPU textures, name fields,
//               the canvases that poll for damage (state/ui_runtime.hpp)
//   workers     the eight background threads
//   dialogs     the native open / save / folder pickers the controllers ask
//               (app/platform/dialogs.hpp); LiteUI's by default, a test's own
//               (or CancelDialogs) when one is passed in
//   controller  everything that changes `state`; holds references to the three
//               above
//
// Members are destroyed in reverse order: the controller first, then the
// workers (their destructor joins every thread, so no thread can call back into
// a window that is gone), then the runtime, then the state. Declare the App in
// main() AFTER the window: it is then destroyed BEFORE it, so the worker threads
// are joined before the window goes away, and the GPU textures are let go while
// the window still exists.
//
// Nothing finds the App by name: there is no global, no accessor. The code that
// builds the UI (the shell, the panes, the widgets, the painters) takes
// `App &app` as its first parameter, and a lambda that outlives the call
// captures `&app` (the App outlives every view). The helpers that only read the
// data take `State &state`, which is also what the controllers hand them
// (`state_`). So a test builds an App of its own, and two Apps can exist at
// once.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <functional> // std::function
#include <memory>     // std::make_shared, std::make_unique, std::shared_ptr,
                       // std::unique_ptr
#include <utility>    // std::move

#include "app/controller/controller.hpp" // Controller
#include "app/platform/dialogs.hpp"       // Dialogs, LiteUiDialogs
#include "app/services/workers.hpp"       // Workers
#include "app/state/state.hpp"           // State
#include "app/state/ui_runtime.hpp"      // UiRuntime

struct App {
  State state;
  UiRuntime runtime;
  Workers workers;
  // Before `controller`, which holds a reference to it.
  std::unique_ptr<Dialogs> dialogs;
  Controller controller;

  // The real pickers unless the caller passes its own (a test's scripted
  // Dialogs, or CancelDialogs). A null pointer is read as "the real ones".
  explicit App(std::unique_ptr<Dialogs> d = std::make_unique<LiteUiDialogs>())
      : dialogs(d ? std::move(d) : std::make_unique<LiteUiDialogs>()),
        controller(state, workers, *dialogs) {}
  App(const App &) = delete; // the parts hold references to each other
  App &operator=(const App &) = delete;
};

// Canvases whose repaint is decided by comparing state, not by a push from the
// code that changed it (the histogram, the curve editors, the LUT thumbnails,
// the grade wheels). pollDamage() hands back the CanvasDamage to give the
// canvas (View::canvasDamage); pumpFrame() then calls `changed` once per frame
// and invalidateAll()s that damage when it returns true. `changed` must return
// true once per change (not once per frame while it holds). The registry
// only keeps a weak reference, so a canvas that is destroyed (a rebuilt row)
// drops out on its own. UI thread only. The registry is
// `app.runtime.damagePolls` (app/state/ui_runtime.hpp).
inline std::shared_ptr<CanvasDamage> pollDamage(App &app, std::function<bool()> changed) {
  auto d = std::make_shared<CanvasDamage>();
  app.runtime.damagePolls.push_back({d, std::move(changed)});
  return d;
}
inline void pollCanvasDamage(App &app) {
  auto &polls = app.runtime.damagePolls;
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

// The prepare stage of pumpFrame(): brings everything a painter reads but does
// not own up to date, so that painting writes nothing (the painters take
// `const App &` / `const State &`). It runs after every step that can change the
// picture and before pollCanvasDamage(), in this order:
//   1. the scroll offsets, clamped to the (possibly new) picture size;
//   2. the histogram, scopes and clipping overlay, rebuilt if the picture on
//      screen changed (they read `image` / `previewImage`);
//   3. the Before picture, built while comparing and given back otherwise;
//   4. the mask overlay's tint bitmaps (they read the picture and the masks).
// Idempotent: each step compares a key and does nothing when it still holds.
inline void prepareFrame(App &app) {
  app.controller.viewport.clampView();
  app.controller.ui.recomputeIfStale();
  app.controller.viewport.refreshBeforeView();
  app.controller.mask.refreshOverlayCaches();
}

// The once-per-frame poll: collects every finished background job (render,
// geometry, decode, segmentation, sync, LUT previews, export), saves a finished
// change, and runs the deferred recompute of a slider drag; then prepareFrame()
// refreshes what the painters read, and the state-polled canvases are checked.
// Idempotent, so a stray extra call (a test, a canvas) is harmless.
inline void pumpFrame(App &app) {
  app.controller.mask.clampSelection();    // selMask() / selPart() clamp on read; this
                                       // writes the clamped values back
  app.controller.mask.collectSegmentJob(); // before the pump, so its edit is
                                       // rendered in this same frame
  app.controller.editor.pump();
  app.controller.look.pollLutPreviews();
  app.controller.exporter.collectExportJob();
  prepareFrame(app);     // after every step that changes the picture
  pollCanvasDamage(app); // last: reads what the steps above changed
}