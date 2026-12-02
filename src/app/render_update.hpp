// app/render_update.hpp: handing the render worker's result back, drag preview,
// image refresh
#pragma once

#include <exception> // std::exception, std::rethrow_exception
#include <memory>    // std::shared_ptr
#include <stdexcept> // std::logic_error, std::runtime_error
#include <string>    // std::string
#include <utility>   // std::move

#include "app/state/state.hpp"
#include "app/workers.hpp"           // workers()
#include "core/raster_ops.hpp"       // isLargeImage
#include "render/render.hpp"         // renderAdjusted
#include "render/render_core.hpp"    // renderToDisplay
#include "workers/latest_worker.hpp" // LatestWorker
#include "workers/render_job.hpp"    // RenderJob, RenderWorker

// Defined later in the include order (app/geometry_worker.hpp, app/crop.hpp),
// which themselves depend on this header, so they are declared here, not
// included.
inline bool geometryDirty();           // app/geometry_worker.hpp
inline void submitGeometryJob();       // app/geometry_worker.hpp
inline void syncSource(bool force);    // app/crop.hpp
inline void updatePreviewFromAdjustments(); // defined below

// ---- Handing the worker's result back to the UI thread ----
// The event loop sleeps until the OS hands it an event, and a worker finishing
// is not one — so the worker announces itself: setNotify (wired
// in main() to LiteUI::wake, which is safe from any thread) wakes the loop,
// which polls the canvases, and collectFullRender() below picks the result up
// from there. Nothing runs while no render is outstanding, so an idle editor
// costs nothing.

inline void adoptFullRender(RenderWorker::Result &&r) {
  state.editor.image = std::move(r.image);
  state.editor.previewImage.reset(); // the real thing replaces the stand-in
  state.ui.analysis.histStale = true;
  state.editor.markDirty();
}

// Non-blocking; polled once per frame from flushPendingAdjust.
inline void collectFullRender() {
  try {
    if (auto r = workers().render.collect())
      adoptFullRender(std::move(*r));
  } catch (const std::exception &e) {
    setStatus(std::string("Render failed: ") + e.what(), /*isError=*/true);
  }
}

// Blocking: makes `state.editor.image` current. For the few places that need the
// real pixels *now* (export).
inline void finishFullRender() {
  if (!workers().render.outstanding())
    return;

  auto result = workers().render.waitForLatest();

  switch (result.status) {
  case RenderWorker::WaitStatus::completed:
    if (!result.value)
      throw std::logic_error("RenderWorker completed without a result");

    adoptFullRender(std::move(*result.value));
    return;

  case RenderWorker::WaitStatus::cancelled:
    // Do not adopt an obsolete or abandoned render.
    // The caller must not assume state.editor.image was refreshed.
    throw std::runtime_error("Render was cancelled before it completed");

  case RenderWorker::WaitStatus::failed:
    if (result.error)
      std::rethrow_exception(result.error);

    throw std::runtime_error("RenderWorker failed without an exception");
  }

  throw std::logic_error("Unknown RenderWorker wait status");
}
// A drag starts (or continues) on the preview path. A full-resolution render
// still in flight would be for values the drag is about to change, so drop it.
inline void enterDrag(bool isAngle) {
  if (!state.editor.dragging)
    workers().render.invalidate();
  state.editor.dragging = true; // switches recompute+paint to the preview path
  state.editor.dragIsAngle = isAngle;
}

// Rebuilds `state.editor.image` (what's drawn and exported) from the untouched
// `state.editor.source` pixels (the original, cropped if a crop is committed)
// using the current adjustment values. Called after every change to
// `state.editor.adjust` — a slider drag, undo, redo, a crop, or opening a new
// image.
//
// Two paths:
//  * Deferred (large images, adjustment-only changes): render the cheap
//    preview now so the picture updates immediately, and let the worker
//    produce the full-resolution `image` in the background. paintCanvas keeps
//    showing the preview (EditorState::showPreview) until it arrives.
//  * Synchronous (everything else): small images, where the pass is faster
//    than the hand-off, and any change that alters the picture's geometry
//    (crop, rotate, straighten, a newly opened file), because then
//    `source`, `image`, the document size and the crop selection must all
//    change together.
inline void updateImageFromAdjustments() {
  if (!state.editor.original)
    return;
  clearStatus(); // the image is about to change: an old message is stale
  state.editor.colorNoticePending = false;
  workers().render.invalidate(); // whatever was in flight is now out of date

  // Orient/straighten/crop are comparatively expensive at full resolution —
  // the bilinear straighten especially — so on a large photo they run on
  // the geometry worker instead of blocking here. geometryDirty() folds in
  // "a job is already running" (see its definition): either way, submit()
  // replaces whatever's in flight, so this is safe to call every time.
  if (isLargeImage(*state.editor.original) && geometryDirty()) {
    submitGeometryJob();
    return; // keep showing the current picture until the bundle lands
  }

  const std::shared_ptr<CanvasImage> sourceBefore = state.editor.source;
  syncSource(false); // picks up a crop change from apply/undo/redo
  const bool sourceChanged = state.editor.source != sourceBefore;
  const bool canDefer = state.editor.previewBase && !sourceChanged && state.editor.image &&
                        state.editor.image->width == state.editor.source->width &&
                        state.editor.image->height == state.editor.source->height;
  if (canDefer) {
    updatePreviewFromAdjustments(); // cheap stand-in, shown immediately
    workers().render.submit(RenderJob{
        state.editor.source, state.editor.adjust.buildRenderParams(), state.editor.source16});
    return;
  }
  state.editor.image = state.editor.source16
                    ? renderToDisplay(*state.editor.source16, state.editor.source.get(),
                                      state.editor.adjust.buildRenderParams())
                    : renderAdjusted(state.editor.adjust, *state.editor.source);
  state.editor.previewImage.reset(); // superseded by the full-resolution result
  state.editor.previewDocW = state.editor.previewDocH = 0.0f;
  state.ui.analysis.histStale = true;
  state.editor.markDirty();
}

// Like updateImageFromAdjustments(), but applied to the small preview
// instead of the full-resolution original. Only touches state.editor.previewImage;
// state.editor.image (and so the document size, export, and info labels) is left
// alone until the drag ends.
inline void updatePreviewFromAdjustments() {
  if (!state.editor.previewBase)
    return;
  state.editor.previewImage =
      state.editor.previewBase16
          ? renderToDisplay(*state.editor.previewBase16, state.editor.previewBase.get(),
                            state.editor.adjust.buildRenderParams())
          : renderAdjusted(state.editor.adjust, *state.editor.previewBase);
  state.ui.analysis.histStale = true;
  state.editor.markDirty();
}