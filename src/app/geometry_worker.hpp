// app/geometry_worker.hpp: the UI-thread glue of the geometry worker
//
// The job itself (GeometryJob, GeometryBundle, runGeometryJob) is pure and lives
// in workers/geometry_job.hpp; the worker object is workers().geometry
// (app/workers.hpp). What is left here reads and writes `state`: deciding
// whether a rebuild is needed, submitting it, and adopting the finished bundle
// as one atomic swap.
#pragma once

#include <exception> // std::exception, std::rethrow_exception
#include <stdexcept> // std::logic_error, std::runtime_error
#include <string>    // std::string
#include <utility>   // std::move

#include "app/crop.hpp"             // resetCropSelection
#include "app/state/state.hpp"
#include "app/saved_edits.hpp"      // announceColorTag
#include "app/workers.hpp"          // workers()
#include "workers/geometry_job.hpp" // GeometryJob, GeometryBundle, GeometryWorker

// True when state.editor.adjust's committed orientation/angle/expand/crop hasn't
// been rendered into state.editor.oriented/rotated/source yet — mirrors syncSource's
// own dirty checks, but as a read-only predicate (no rebuilding). Folds in
// "a geometry job is already running" too: that can only be true right after
// this function itself returned true and a submit followed, so the two are
// never actually independent — but checking both directly, rather than
// relying on that invariant, means a bug elsewhere fails safe (one wasted
// resubmit) instead of silently letting a stale in-flight job get adopted.
inline bool geometryDirty() {
  if (workers().geometry.outstanding())
    return true;
  if (!state.editor.oriented || !state.editor.rotated)
    return true;
  const Orient orient = state.editor.adjust.orient();
  const float angle = state.editor.adjust.angle();
  const bool expand = state.editor.adjust.expand();
  if (orient != state.editor.orientedFor)
    return true;
  if (angle != state.editor.rotatedAngle)
    return true;
  if (angle != 0.0f && expand != state.editor.rotatedExpand)
    return true;
  return state.editor.adjust.crop() != state.editor.sourceCrop;
}

inline void submitGeometryJob() {
  workers().geometry.submit(
      GeometryJob{state.editor.original, state.editor.adjust.orient(), state.editor.adjust.angle(),
                  state.editor.adjust.expand(), state.editor.adjust.crop(),
                  state.editor.adjust.buildRenderParams(), state.editor.original16});
  setStatus("Applying changes...", /*isError=*/false);
}

// Swaps in every field of a finished geometry rebuild together, so the
// picture, its document size, and the crop selection never show a
// combination that belonged to two different requests.
inline void adoptGeometryBundle(GeometryWorker::Result &&r) {
  GeometryBundle &b = r.bundle;
  state.editor.oriented = std::move(b.oriented);
  state.editor.orientedFor = b.orientedFor;
  state.editor.orientedPreview = std::move(b.orientedPreview);
  state.editor.rotated = std::move(b.rotated);
  state.editor.rotatedAngle = b.rotatedAngle;
  state.editor.rotatedExpand = b.rotatedExpand;
  state.editor.source = std::move(b.source);
  state.editor.sourceCrop = b.sourceCrop;
  state.editor.previewBase = std::move(b.previewBase);
  state.editor.previewBase16 = std::move(b.previewBase16);
  state.editor.oriented16 = std::move(b.oriented16);
  state.editor.rotated16 = std::move(b.rotated16);
  state.editor.source16 = std::move(b.source16);
  state.editor.image = std::move(b.image);
  state.editor.previewImage.reset(); // the real thing replaces any stand-in
  state.editor.previewDocW = state.editor.previewDocH = 0.0f;
  resetCropSelection(); // the crop UI must match the new source's dimensions
  state.ui.analysis.histStale = true;
  clearStatus(); // the "Applying changes..." message is no longer true
  if (state.editor.colorNoticePending) {
    state.editor.colorNoticePending = false;
    announceColorTag(); // a freshly opened picture's color notice, wiped by the
                        // line above
  }
  state.editor.markDirty();
}

// Non-blocking; polled once per frame from flushPendingAdjust, alongside
// collectFullRender.
inline void collectGeometryJob() {
  try {
    if (auto r = workers().geometry.collect())
      adoptGeometryBundle(std::move(*r));
  } catch (const std::exception &e) {
    setStatus(std::string("Rebuild failed: ") + e.what(), /*isError=*/true);
  }
}
// Blocking: makes every field a geometry rebuild touches current. For the
// one place that needs the real pixels *now* (export).
inline void finishGeometryJob() {
  if (!workers().geometry.outstanding())
    return;

  auto result = workers().geometry.waitForLatest();

  switch (result.status) {
  case GeometryWorker::WaitStatus::completed:
    if (!result.value)
      throw std::logic_error("GeometryWorker completed without a result");

    adoptGeometryBundle(std::move(*result.value));
    return;

  case GeometryWorker::WaitStatus::cancelled:
    // The bundle is obsolete or was abandoned. Do not partially
    // update geometry-related EditorState fields.
    throw std::runtime_error(
        "Geometry rebuild was cancelled before completion");

  case GeometryWorker::WaitStatus::failed:
    if (result.error)
      std::rethrow_exception(result.error);

    throw std::runtime_error("GeometryWorker failed without an exception");
  }

  throw std::logic_error("Unknown GeometryWorker wait status");
}

// True while a crop/rotate/flip/straighten rebuild is still running. Until
// it lands, state.editor.rotated / state.editor.source / the crop selection describe the
// PREVIOUS geometry while state.editor.adjust already holds the new one, so any
// edit that measures against them (a second rotate remapping the crop rect,
// Apply Crop reading the selection) would compute from stale sizes. Those
// edits are ignored while this is true; their buttons are dimmed to match.
inline bool geometryBusy() { return workers().geometry.outstanding(); }