// engine/workers/geometry_job.hpp - the geometry worker's job: the same pipeline
// syncSource() + renderAdjusted run synchronously (orient -> straighten ->
// crop -> render), off the UI thread, so clicking Rotate or Straighten's nudge
// buttons on a 24-megapixel image doesn't freeze the window.
//
// This part is pure (no editor state); the UI-thread glue (collectGeometryJob,
// adoptGeometryBundle, ...) is EditorController. The one GeometryWorker lives in
// `Workers` (app/services/workers.hpp).
//
// Same thread model and cancellation contract as the render worker (a
// generation number supersedes stale work; the running job polls it and
// abandons within a few scanlines of being superseded). The one real
// difference: the render worker only re-renders pixels for a source that
// hasn't changed, so it can start from the editor's `source`. A geometry job might be
// changing the source itself, so it always rebuilds the WHOLE pipeline from
// `original` - even a job that only changed the crop redoes an unchanged
// straighten. That wastes some work when the angle is non-zero and only the
// crop is edited afterwards, but keeps a job a pure function of its inputs,
// with nothing that can drift out of sync; the cost is latency on a background
// thread, never a UI freeze. `original` must never be modified afterwards (the
// editor's images are replaced, never edited in place).
#pragma once
#include <memory>
#include <optional>

#include "engine/core/geometry.hpp"
#include "engine/raw/retouch_raw.hpp"
#include "engine/detail/clone_spots.hpp"
#include "engine/detail/lens_fix.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/edit/render_params.hpp"
#include "liteui.hpp"
#include "engine/render/render.hpp"
#include "engine/workers/latest_worker.hpp"

// Exactly the geometry-derived EditorState fields, adopted as one atomic swap
// on the UI thread (see adoptGeometryBundle) so the picture, its document
// size, and the crop selection always change together.
struct GeometryBundle {
  std::shared_ptr<Image16> oriented;
  Orient orientedFor;
  std::shared_ptr<Image16> orientedPreview;
  std::shared_ptr<Image16> rotated;
  float rotatedAngle = 0.0f;
  bool rotatedExpand = false;
  Perspective rotatedPersp;
  std::shared_ptr<Image16> source;
  CropRect sourceCrop;
  std::shared_ptr<Image16> previewBase;
  std::shared_ptr<CanvasImage> image;
  std::shared_ptr<CanvasImage> analysis; // `image` in its own color space; null when nothing converted
  CloneList spotsFor; // the clone spots `oriented` has
  std::shared_ptr<Image16> lensed; // the original with the lens correction
  LensFix lensFor;
  std::shared_ptr<Pv2Source> pv2; // a RAW: its corrected and framed source (else null)
  std::shared_ptr<Pv2Source> pv2Retouched; // ...corrected only
  RawRetouch rawRetouch;
};
struct GeometryResult {
  GeometryBundle bundle;
};
struct GeometryJob {
  // Non-const, unlike RenderJob::src: orientImage (identity case) and the rest
  // of this pipeline are written in terms of the same shared_ptr<Image16>
  // type `state.editor.chain.original` already is, so this just carries that type through -
  // never a license to mutate it.
  std::shared_ptr<Image16> original;
  Orient orient;
  float angle = 0.0f;
  bool expand = false;
  CropRect crop;
  RenderParams renderParams;
  OutputTransform output; // the picture -> the display (immutable, shared)
  CloneList spots{};
  LensFix lens{};
  std::shared_ptr<Image16> lensed{}; // already corrected with `lens`, or null
  std::shared_ptr<Pv2Source> pv2Raw{}; // a RAW: as decoded
  pv2::Params pv2Params{};
  RawRetouch rawRetouch{};
  Perspective persp{};
};

// The pipeline itself (worker thread only). Checked for cancellation between
// every stage, and by row/block inside the two per-pixel passes
// (rotateArbitrary, renderToDisplay) - so a job superseded mid-straighten or
// mid-render abandons within a few milliseconds rather than finishing
// unwanted work.
//
// makePreviewBase (used below) must be declared by one of the headers above;
// if the compiler says it isn't, include the header that defines it here.
inline std::optional<GeometryResult> runGeometryJob(GeometryJob &&job,
                                                    WorkerCancel c) {
  if (c.cancelled())
    return std::nullopt;
  GeometryBundle b;
  // No spots and no turn: no copy.
  b.lensed = job.lensed ? job.lensed : applyLensFix(job.original, job.lens);
  b.lensFor = job.lens;
  if (c.cancelled())
    return std::nullopt;
  b.oriented = orientImage(applyCloneSpots(b.lensed, job.spots), job.orient);
  b.spotsFor = job.spots;
  b.orientedFor = job.orient;
  if (c.cancelled())
    return std::nullopt;
  b.orientedPreview = makePreviewBase(*b.oriented);
  if (c.cancelled())
    return std::nullopt;
  b.rotated = straightenImage(b.oriented, job.angle, job.expand, job.persp, c.latest, c.gen);
  if (!b.rotated)
    return std::nullopt; // abandoned mid-straighten
  b.rotatedAngle = job.angle;
  b.rotatedExpand = job.expand;
  b.rotatedPersp = job.persp;
  if (c.cancelled())
    return std::nullopt;
  b.sourceCrop = job.crop;
  b.source = job.crop.empty() ? b.rotated : cropImage(*b.rotated, job.crop);
  if (c.cancelled())
    return std::nullopt;
  b.previewBase = makePreviewBase(*b.source);
  // A RAW is shown from its linear picture, corrected the same way.
  std::shared_ptr<const Image16> shown = b.source;
  if (job.pv2Raw) {
    b.rawRetouch = std::move(job.rawRetouch);
    b.pv2Retouched = retouchPv2(job.pv2Raw, job.lens, job.spots, &b.rawRetouch);
    if (c.cancelled())
      return std::nullopt;
    b.pv2 = framePv2(b.pv2Retouched, job.orient, job.angle, job.expand, job.crop, c.latest, c.gen,
                     job.persp);
    if (!b.pv2 || c.cancelled())
      return std::nullopt;
    shown = b.pv2->render(false, job.pv2Params);
  }
  DisplayRender r = renderToDisplayEx(*shown, job.renderParams, c.latest, c.gen,
                                      job.output);
  if (!r.display)
    return std::nullopt; // abandoned mid-render
  b.image = std::move(r.display);
  b.analysis = std::move(r.analysis);
  return GeometryResult{std::move(b)};
}

using GeometryWorker = LatestWorker<GeometryJob, GeometryResult>;
