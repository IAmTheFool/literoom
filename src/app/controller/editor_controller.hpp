// app/controller/editor_controller.hpp: everything that CHANGES `state.editor`

#pragma once

#include <algorithm>   // std::clamp, std::min, std::max, std::remove_if
#include <cmath>       // std::abs, std::lround, std::round
#include <cstddef>     // size_t
#include <cstdint>     // uint8_t
#include <exception>   // std::exception, std::rethrow_exception
#include <filesystem>  // std::filesystem::path, rename, remove
#include <fstream>     // std::ofstream
#include <memory>      // std::shared_ptr, std::make_shared
#include <stdexcept>   // std::logic_error, std::runtime_error
#include <string>      // std::string, std::to_string
#include <system_error> // std::error_code
#include <utility>     // std::move
#include <vector>      // std::vector

#include "liteui.hpp" // CanvasImage

#include "app/constants/activity.hpp" // kAdjustActivity, kCropActivity
#include "app/constants/layout.hpp" // kCropHitPx, kCropMinPx
#include "app/canvas/canvas_view.hpp"      // ViewGeo, ViewThumb, viewThumb, kViewPad,
                                    // kViewBar
#include "app/controller/library_controller.hpp" // LibraryController
#include "app/widgets/filmstrip.hpp"        // starsText, kLabelDisplay
#include "app/runtime/lut_queries.hpp"         // dropLutCache, noteLutProblem,
                                    // backUpIgnoredSidecar
#include "app/runtime/saved_edits.hpp"      // sidecarPath, pictureLabel
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/state/state.hpp"      // state
#include "app/runtime/sync_busy.hpp"        // syncBusy
#include "app/runtime/workers.hpp"          // workers()
#include "engine/color/color_pass.hpp"     // solveWhiteBalance, WbPick, WbPickStatus
#include "engine/core/auto_tone.hpp"       // AutoTone, AutoToneStatus, solveAutoTone
#include "engine/core/geometry.hpp"        // GeoOp, geoStep, Orient, CropRect, Dims,
                                    // rotatedDims, snapAngle
#include "engine/core/raster_ops.hpp"      // isLargeImage, orientImage, rotateArbitrary,
                                    // cropImage, makePreviewBase
#include "engine/io/color_tag.hpp"         // color_tag::ColorTag, colorTagOf
#include "engine/io/exif.hpp"              // exif::PhotoInfo
#include "engine/io/image_meta.hpp"        // photoInfoOf
#include "engine/io/minijson.hpp"          // mj::Json
#include "engine/io/photo_meta.hpp"        // PhotoMeta, PhotoFlag, MetaPatch,
                                    // kMaxRating, kLabelCount,
                                    // photoMetaSanitized
#include "engine/io/sidecar.hpp"           // sidecarFileText, sidecarCheckText,
                                    // sidecarMetaFromRoot,
                                    // sidecarSnapshotsFromJson,
                                    // sidecarNeutralEditsDump, NamedSnapshot,
                                    // kMaxSnapshots, kSnapshotsMaxBytes,
                                    // sanitizeSnapshotName,
                                    // sidecarSnapshotsToJson
#include "engine/io/sidecar_file.hpp"      // SidecarRead, readSidecarFile
#include "engine/io/virtual_copy.hpp"      // vcImageOf, vcCopyOf
#include "engine/render/histogram.hpp"     // histogram::compute
#include "engine/render/render.hpp"        // renderAdjusted
#include "engine/render/render_core.hpp"   // renderToDisplay
#include "engine/workers/decode_job.hpp"   // DecodeWorker
#include "engine/workers/geometry_job.hpp" // GeometryJob, GeometryBundle,
                                    // GeometryWorker
#include "engine/workers/render_job.hpp"   // RenderJob, RenderWorker
#include "engine/workers/sync_job.hpp"     // SyncJob, SyncOutcome

class EditorController {
public:
  explicit EditorController(LibraryController &library) : library_(library) {}

  // ---------------- Queries ----------------

  bool hasPicture() const { return state.editor.original != nullptr; }
  bool canUndo() const { return state.editor.adjust.canUndo(); }
  bool canRedo() const { return state.editor.adjust.canRedo(); }

  // True when the committed orientation / angle / corner mode / crop has not
  // been built into oriented / rotated / source yet. Mirrors syncSource's own
  // checks as a read-only predicate. It also folds in "a geometry job is
  // already running": checking both directly, rather than relying on the
  // invariant that one implies the other, means a bug elsewhere costs one
  // wasted resubmit instead of adopting a stale in-flight job.
  bool geometryDirty() const {
    const EditorState &e = state.editor;
    if (workers().geometry.outstanding())
      return true;
    if (!e.oriented || !e.rotated)
      return true;
    const Orient orient = e.adjust.orient();
    const float angle = e.adjust.angle();
    const bool expand = e.adjust.expand();
    if (orient != e.orientedFor)
      return true;
    if (angle != e.rotatedAngle)
      return true;
    if (angle != 0.0f && expand != e.rotatedExpand)
      return true;
    return e.adjust.crop() != e.sourceCrop;
  }

  // A crop / rotate / flip / straighten rebuild is still running. Until it
  // lands, rotated / source / the crop selection describe the PREVIOUS
  // geometry while `adjust` already holds the new one, so any edit that
  // measures against them (a second rotate, Apply Crop, the white-balance
  // picker) would compute from stale sizes. Those are ignored while this is
  // true; their buttons are dimmed to match.
  bool geometryBusy() const { return workers().geometry.outstanding(); }

  // ---------------- Opening a picture ----------------

  // Swaps a decoded picture into the editor. Also used for a virtual copy of
  // the picture already open (same pixels, no decode). On a failed decode the
  // picture still open is left untouched and the status says what happened.
  void adoptDecoded(DecodeWorker::Result &&r) {
    EditorState &e = state.editor;
    if (!r.image) {
      UiController::setStatus("Couldn't open " + pictureLabel(r.path) + ": " +
                    (r.error.empty() ? std::string("unsupported or damaged image")
                                     : r.error),
                true);
      library_.cancelOpen(); // stay on the picture still open
      e.dirty = true;
      return;
    }
    e.wbPicking = false;           // a new picture: the picker must be armed again
    UiController::resetForNewPicture(); // selections of the previous picture
    UiController::clearStatus();
    flushSidecar();                // the picture being replaced keeps its latest edits
    library_.leaveOpenPicture();   // ...and its filmstrip thumbnail shows them

    // Anything still in flight belongs to the previous picture; its result
    // must never be adopted over the new one.
    workers().render.invalidate();
    workers().geometry.invalidate();
    workers().segment.invalidate();
    e.mask.objPending = {};
    ++e.imageSerial;

    e.original = std::move(r.image); // Image16, whatever the file was
    e.imagePath = std::move(r.path);
    applyZoomDev(1.0f); // every newly opened image starts at 100%
    e.view.scrollX = e.view.scrollY = 0.0f; // centered
    e.adjust.reset();   // no adjustment, crop or rotation applied yet
    e.adjust.setOriginalSize(e.original->width, e.original->height);
    e.maskSel = -1;
    e.mask.part = 0;
    loadSidecar(); // this picture's saved edits, if any (before syncSource: crop
                   // / rotation)
    library_.followOpenPicture(e.imagePath); // folder, selection, thumbnails
    e.dragging = false;
    e.dragIsAngle = false;
    e.image.reset();  // the old file's pixels: force the synchronous path
    syncSource(true); // source = original; builds previewBase, resets selection
    refreshImage();   // builds e.image from e.source
    e.colorNoticePending = true; // a large picture's geometry job would clear
                                 // the notice when it lands
    announceColorTag();
  }

  // Non-blocking; polled once per frame from pump().
  void collectDecodeJob() {
    if (auto r = workers().decode.collect())
      adoptDecoded(std::move(*r));
  }

  // ---------------- The per-frame pump ----------------

  // Runs the deferred, expensive part of a slider drag (rebuilding the shown
  // image) exactly once per pending change, and collects every finished
  // background job. Idempotent: the main canvas and the histogram canvas both
  // call it from their dirty polls; whichever is polled first does the work, so
  // the histogram never lags a frame behind the picture. Call it before
  // UiController::recomputeIfStale(). The object segmentation
  // (MaskController::collectSegmentJob, polled just before), the LUT previews
  // (LookController::pollLutPreviews) and ExportController::collectExportJob()
  // are polled by pumpFrame(), not from here.
  void pump() {
    collectFullRender();  // a finished background render, if any
    collectGeometryJob(); // a finished background geometry rebuild, if any
    collectDecodeJob();   // a finished background file decode, if any
    collectSyncJob();     // a finished Sync Settings / batch rating, if any
    autosaveSidecar();    // a finished change, once the mouse is released

    EditorState &e = state.editor;
    if (!e.adjustDirty)
      return;
    e.adjustDirty = false;
    if (e.dragging && e.dragIsAngle && e.orientedPreview)
      refreshAnglePreview(); // cheap: turns the small preview, mid-drag
    else if (e.dragging && !e.dragIsAngle && e.previewBase)
      refreshPreview(); // cheap: small image, mid-drag
    else
      refreshImage(); // full-res: rebuilds e.image
  }

  // ---------------- Drag: preview path ----------------

  // A drag starts (or continues) on the preview path. A full-resolution render
  // still in flight would be for values the drag is about to change, so drop it.
  void beginDrag(bool isAngle) {
    if (!state.editor.dragging)
      workers().render.invalidate();
    state.editor.dragging = true; // recompute + paint switch to the preview path
    state.editor.dragIsAngle = isAngle;
  }

  // The drag ended: leave the preview path and ask for one full-resolution
  // render (deferred to the next pump(), like any other adjustment change).
  // The caller ends its own edit first (adjust.endCurveEdit() etc.).
  void endDrag() {
    if (!state.editor.dragging)
      return;
    state.editor.dragging = false;
    state.editor.dragIsAngle = false;
    state.editor.adjustDirty = true;
  }

  // ---------------- Slider edits ----------------

  // The Adjust pane's slider setter: records `v` as the new value of `id`
  // (one undo step per drag; see AdjustmentSet::set). Only records it: the
  // recompute is asked for by sliderMoved() and done by pump().
  void setAdjustment(AdjId id, float v) { state.editor.adjust.set(id, v); }

  // A slider thumb moved (after its setter ran). A slider that only changes a
  // tool setting (`affectsPixels` false: brush size...) just repaints, since an
  // overlay may show it; any other one switches to the preview path and asks
  // for a recompute before the next frame paints. Cheap: it touches no pixels,
  // so it stays fast however often the drag fires.
  void sliderMoved(bool affectsPixels, bool isAngle) {
    if (!affectsPixels) {
      state.editor.dirty = true;
      return;
    }
    beginDrag(isAngle);
    state.editor.adjustDirty = true;
  }

  // Asks for a repaint without a recompute (an overlay or handle moved).
  void repaint() { state.editor.dirty = true; }

  // The edits changed outside a slider drag (a wheel, a toggle): asks for a
  // recompute through the normal, drag-safe path before the next frame paints.
  void adjustChanged() { state.editor.adjustDirty = true; }

  // The canvas was laid out at w x h (every relayout, window resize included).
  void setViewSize(float w, float h) {
    state.editor.view.w = w;
    state.editor.view.h = h;
    viewGeo(); // keep the scroll offsets in range
  }

  // The canvas's once-per-frame poll: true if anything asked for a repaint
  // since the last call, and clears the request.
  bool takeDirty() {
    const bool d = state.editor.dirty;
    state.editor.dirty = false;
    return d;
  }

  // ---------------- The "Before" picture ----------------

  // `source` as the 8-bit picture the canvas can draw: the nearest byte of
  // every sample, made on first use and kept until `source` is replaced or
  // dropBeforeView() runs. Only the Before / Split views need it, so a picture
  // that is never compared never pays for the copy.
  std::shared_ptr<CanvasImage> beforeImage() {
    EditorState &e = state.editor;
    if (!e.source)
      return nullptr;
    const bool same = !e.beforeViewOf.owner_before(e.source) &&
                      !e.source.owner_before(e.beforeViewOf);
    if (!e.beforeView || !same) {
      e.beforeView = std::make_shared<CanvasImage>(narrowImage(*e.source));
      e.beforeViewOf = e.source;
    }
    return e.beforeView;
  }

  void dropBeforeView() {
    state.editor.beforeView.reset();
    state.editor.beforeViewOf.reset();
  }

  // ---------------- Pipeline: the shown picture ----------------

  // Rebuilds `image` (what is drawn and exported) from the untouched `source`
  // using the current adjustment values. Call it after every change to `adjust`
  // that is not a drag: undo, redo, a crop, a rotation, a new picture.
  //
  // Two paths:
  //  * Deferred (adjustment-only changes on a picture with a preview base):
  //    render the cheap preview now so the picture updates at once, and let the
  //    render worker produce the full-resolution `image` in the background.
  //    The canvas keeps showing the preview (showPreview()) until it arrives.
  //  * Synchronous (everything else): small pictures, where the pass is faster
  //    than the hand-off, and any change that alters the picture's geometry,
  //    because then source, image, the document size and the crop selection
  //    must all change together. Orient / straighten / crop of a LARGE picture
  //    go to the geometry worker instead of blocking here.
  void refreshImage() {
    EditorState &e = state.editor;
    if (!e.original)
      return;
    UiController::clearStatus(); // the image is about to change: an old message is stale
    e.colorNoticePending = false;
    workers().render.invalidate(); // whatever was in flight is now out of date

    // submit() replaces whatever is in flight, so this is safe to call every
    // time (geometryDirty() already folds in "a job is running").
    if (isLargeImage(*e.original) && geometryDirty()) {
      submitGeometryJob();
      return; // keep showing the current picture until the bundle lands
    }

    const std::shared_ptr<Image16> sourceBefore = e.source;
    syncSource(false); // picks up a crop change from apply / undo / redo
    const bool sourceChanged = e.source != sourceBefore;
    const bool canDefer = e.previewBase && !sourceChanged && e.image &&
                          e.image->width == e.source->width &&
                          e.image->height == e.source->height;
    if (canDefer) {
      refreshPreview(); // cheap stand-in, shown immediately
      workers().render.submit(
          RenderJob{e.source, e.adjust.buildRenderParams()});
      return;
    }
    e.image = renderAdjusted(e.adjust, *e.source);
    e.previewImage.reset(); // superseded by the full-resolution result
    e.previewDocW = e.previewDocH = 0.0f;
    markHistogramStale();
    e.dirty = true;
  }

  // Like refreshImage(), but on the small preview. Only touches previewImage:
  // `image` (and so the document size, export and the info labels) is left
  // alone until the drag ends.
  void refreshPreview() {
    EditorState &e = state.editor;
    if (!e.previewBase)
      return;
    e.previewImage = renderAdjusted(e.adjust, *e.previewBase);
    markHistogramStale();
    e.dirty = true;
  }

  // Interactive path for an angle drag on a large picture: turns the small
  // `orientedPreview` instead of the full-resolution one, drawn stretched to the
  // size the full-resolution result will have (previewDocW / H). The
  // full-resolution turn runs once, when the drag ends.
  void refreshAnglePreview() {
    EditorState &e = state.editor;
    if (!e.orientedPreview || !e.oriented)
      return;
    const float a = e.adjust.angle();
    const bool ex = e.adjust.expand();
    auto turned = rotateArbitrary(*e.orientedPreview, a, ex);
    e.previewImage = renderAdjusted(e.adjust, *turned);
    markHistogramStale();
    const Dims d = rotatedDims(e.oriented->width, e.oriented->height, a, ex);
    e.previewDocW = static_cast<float>(d.w);
    e.previewDocH = static_cast<float>(d.h);
    e.dirty = true;
  }

  // Non-blocking; polled once per frame from pump().
  void collectFullRender() {
    try {
      if (auto r = workers().render.collect())
        adoptFullRender(std::move(*r));
    } catch (const std::exception &ex) {
      UiController::setStatus(std::string("Render failed: ") + ex.what(), /*isError=*/true);
    }
  }

  // Blocking: makes `image` current. For the few places that need the real
  // pixels NOW (export). Throws if the render was cancelled or failed.
  void finishFullRender() {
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
      // Do not adopt an obsolete or abandoned render. The caller must not
      // assume state.editor.image was refreshed.
      throw std::runtime_error("Render was cancelled before it completed");

    case RenderWorker::WaitStatus::failed:
      if (result.error)
        std::rethrow_exception(result.error);
      throw std::runtime_error("RenderWorker failed without an exception");
    }

    throw std::logic_error("Unknown RenderWorker wait status");
  }

  // ---------------- Pipeline: geometry (orient, straighten, crop) ----------------

  void submitGeometryJob() {
    const EditorState &e = state.editor;
    workers().geometry.submit(GeometryJob{
        e.original, e.adjust.orient(), e.adjust.angle(), e.adjust.expand(),
        e.adjust.crop(), e.adjust.buildRenderParams()});
    UiController::setStatus("Applying changes...", /*isError=*/false);
  }

  // Non-blocking; polled once per frame from pump().
  void collectGeometryJob() {
    try {
      if (auto r = workers().geometry.collect())
        adoptGeometryBundle(std::move(*r));
    } catch (const std::exception &ex) {
      UiController::setStatus(std::string("Rebuild failed: ") + ex.what(), /*isError=*/true);
    }
  }

  // Blocking: makes every field a geometry rebuild touches current. For the one
  // place that needs the real pixels NOW (export). Throws like
  // finishFullRender().
  void finishGeometryJob() {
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
      // The bundle is obsolete or was abandoned. Do not partially update the
      // geometry-related fields.
      throw std::runtime_error(
          "Geometry rebuild was cancelled before completion");

    case GeometryWorker::WaitStatus::failed:
      if (result.error)
        std::rethrow_exception(result.error);
      throw std::runtime_error("GeometryWorker failed without an exception");
    }

    throw std::logic_error("Unknown GeometryWorker wait status");
  }

  // Rebuilds oriented / source (and the preview base derived from it) when the
  // committed crop or orientation no longer matches what they were built with:
  // after applying or removing a crop, a rotate / flip / straighten, an
  // undo / redo across any of them, or (force) when a new picture is opened.
  // Also re-seeds the crop selection, since the picture it is measured against
  // just changed size.
  void syncSource(bool force) {
    EditorState &e = state.editor;
    if (!e.original)
      return;
    const CropRect crop = e.adjust.crop();
    const Orient orient = e.adjust.orient();
    const float angle = e.adjust.angle();
    const bool expand = e.adjust.expand();

    const bool orientChanged = force || !e.oriented || orient != e.orientedFor;
    // The corner mode only matters while there is an angle to straighten.
    const bool rotateChanged = orientChanged || !e.rotated ||
                               angle != e.rotatedAngle ||
                               (angle != 0.0f && expand != e.rotatedExpand);
    if (!force && e.source && !rotateChanged && crop == e.sourceCrop)
      return;

    if (orientChanged) {
      e.oriented = orientImage(e.original, orient);
      e.orientedFor = orient;
      e.orientedPreview = makePreviewBase(*e.oriented);
    }
    if (rotateChanged) {
      e.rotated = angle == 0.0f ? e.oriented
                                : rotateArbitrary(*e.oriented, angle, expand);
      e.rotatedAngle = angle;
      e.rotatedExpand = expand;
    }
    e.sourceCrop = crop;
    e.source = crop.empty() ? e.rotated : cropImage(*e.rotated, crop);
    e.previewBase = makePreviewBase(*e.source);
    e.previewImage.reset();
    resetCropSelection();
  }

  // ---------------- History ----------------

  void undo() {
    if (!state.editor.adjust.canUndo())
      return;
    state.editor.adjust.undo();
    UiController::dropCurveSelections(); // the curves may be different ones now
    refreshImage();
  }

  void redo() {
    if (!state.editor.adjust.canRedo())
      return;
    state.editor.adjust.redo();
    UiController::dropCurveSelections();
    refreshImage();
  }

  // History panel: row r shows step (n - 1 - r), newest at the top and the
  // untouched picture at the bottom. n means "no such step".
  size_t historyStepForRow(size_t r) const {
    const size_t n = state.editor.adjust.historySize();
    return r < n ? n - 1 - r : n;
  }

  void jumpToHistory(size_t step) {
    if (state.editor.dragging || step >= state.editor.adjust.historySize() ||
        step == state.editor.adjust.historyIndex())
      return;
    state.editor.adjust.goToHistory(step);
    UiController::dropCurveSelections();
    refreshImage(); // same follow-up as undo() / redo()
  }

  // ---------------- Rotate / flip / straighten ----------------

  // One undo step. `rotated` is what crops are measured against, so its size is
  // the (W, H) geoStep needs.
  void applyGeoOp(GeoOp op) {
    EditorState &e = state.editor;
    if (!e.original || !e.rotated || geometryBusy())
      return;
    Orient o = e.adjust.orient();
    float angle = e.adjust.angle();
    CropRect c = e.adjust.crop();
    int W = e.rotated->width, H = e.rotated->height;
    geoStep(o, angle, c, W, H, op);
    e.adjust.setGeometry(o, angle, c);
    refreshImage(); // syncSource() rebuilds oriented / rotated / source
  }

  // Undoes every 90-degree turn and flip in one step (the crop follows, staying
  // on the same part of the picture; the straighten angle is kept).
  void resetOrientation() {
    EditorState &e = state.editor;
    if (!e.original || !e.rotated || geometryBusy() ||
        e.adjust.orient().identity())
      return;
    Orient o = e.adjust.orient();
    float angle = e.adjust.angle();
    CropRect c = e.adjust.crop();
    int W = e.rotated->width, H = e.rotated->height;
    if (o.flip)
      geoStep(o, angle, c, W, H, GeoOp::FlipH); // leaves a pure rotation
    while (o.rot != 0)
      geoStep(o, angle, c, W, H, GeoOp::RotateCCW);
    e.adjust.setGeometry(o, angle, c);
    refreshImage();
  }

  // Slider drag: one undo step per drag. Only records the value; the resample
  // is deferred to pump(), once per frame.
  void setAngleFromSlider(float deg) {
    state.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/true);
  }

  // A discrete change (nudge button / reset): its own undo step, resampled at
  // full resolution on the next frame.
  void setAngleDiscrete(float deg) {
    if (!state.editor.original)
      return;
    state.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/false);
    state.editor.adjustDirty = true;
  }

  void nudgeAngle(float delta) {
    setAngleDiscrete(state.editor.adjust.angle() + delta);
  }

  void setCornerMode(bool expand) {
    if (!state.editor.original)
      return;
    state.editor.adjust.setExpand(expand);
    state.editor.adjustDirty = true;
  }

  // ---------------- Crop ----------------

  // The Crop pane is open on a shown picture: the selection is visible and
  // editable.
  bool cropToolActive() const {
    return state.ui.activeActivity == kCropActivity &&
           state.editor.image != nullptr;
  }

  // Width / height ratio the selection is locked to, or 0 for free-form.
  float cropAspect() const {
    const EditorState &e = state.editor;
    const float ratio = kCropAspects[e.crop.aspectIdx].ratio;
    if (ratio >= 0.0f)
      return ratio;
    return (e.source && e.source->height > 0)
               ? static_cast<float>(e.source->width) /
                     static_cast<float>(e.source->height)
               : 0.0f;
  }

  void setCropAspect(size_t idx) {
    state.editor.crop.aspectIdx = idx;
    cropFitToAspect();
    state.editor.dirty = true;
  }

  // Selection = the whole picture being cropped (then fitted to the aspect lock).
  void resetCropSelection() {
    EditorState &e = state.editor;
    CropUi &c = e.crop;
    c.l = 0.0f;
    c.t = 0.0f;
    c.r = e.source ? static_cast<float>(e.source->width) : 0.0f;
    c.b = e.source ? static_cast<float>(e.source->height) : 0.0f;
    c.drag = CropUi::Drag::None;
    cropFitToAspect();
  }

  // Which part of the selection is under (px, py) (picture coordinates)?
  // Returns kEdge* bits for a handle, kEdgeMove for the interior, 0 for none.
  int cropHitTest(float px, float py) const {
    const CropUi &c = state.editor.crop;
    const float tol = kCropHitPx / state.editor.zoom;
    const bool inX = px >= c.l - tol && px <= c.r + tol;
    const bool inY = py >= c.t - tol && py <= c.b + tol;
    int m = 0;
    if (inY) {
      if (std::abs(px - c.l) <= tol)
        m |= kEdgeL;
      else if (std::abs(px - c.r) <= tol)
        m |= kEdgeR;
    }
    if (inX) {
      if (std::abs(py - c.t) <= tol)
        m |= kEdgeT;
      else if (std::abs(py - c.b) <= tol)
        m |= kEdgeB;
    }
    if (m)
      return m;
    if (px > c.l && px < c.r && py > c.t && py < c.b)
      return kEdgeMove;
    return 0;
  }

  // Canvas mouse handlers. (lx, ly) are canvas-local screen px; dividing by the
  // zoom gives picture pixels.
  void cropPress(float lx, float ly) {
    state.ui.openMenu = -1; // the canvas swallows presses that used to fall
                            // through to the workspace's "close menu" handler
    if (!cropToolActive())
      return;
    EditorState &e = state.editor;
    CropUi &c = e.crop;
    const float px = std::clamp(lx / e.zoom, 0.0f, e.docWidth());
    const float py = std::clamp(ly / e.zoom, 0.0f, e.docHeight());
    const int hit = cropHitTest(px, py);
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

  void cropDrag(float lx, float ly) {
    EditorState &e = state.editor;
    CropUi &c = e.crop;
    if (!cropToolActive() || c.drag == CropUi::Drag::None)
      return;
    const float W = e.docWidth(), H = e.docHeight();
    const float px = std::clamp(lx / e.zoom, 0.0f, W);
    const float py = std::clamp(ly / e.zoom, 0.0f, H);
    switch (c.drag) {
    case CropUi::Drag::New:
      cropDragCorner(c.ax, c.ay, px, py);
      break;
    case CropUi::Drag::Resize:
      cropResize(c.mask, px, py);
      break;
    case CropUi::Drag::Move: {
      const float w = c.r - c.l, h = c.b - c.t;
      c.l = std::clamp(px - c.grabX, 0.0f, W - w);
      c.t = std::clamp(py - c.grabY, 0.0f, H - h);
      c.r = c.l + w;
      c.b = c.t + h;
      break;
    }
    case CropUi::Drag::None:
      break;
    }
    e.dirty = true;
  }

  // The pointer was released (or the press cancelled).
  void cropRelease() { state.editor.crop.drag = CropUi::Drag::None; }

  // Commits the current selection as the crop (one undo step).
  void applyCrop() {
    EditorState &e = state.editor;
    if (!e.source || geometryBusy())
      return;
    const CropUi &c = e.crop;
    const int sw = e.source->width, sh = e.source->height;
    const int x0 = std::clamp(static_cast<int>(std::lround(c.l)), 0, sw);
    const int y0 = std::clamp(static_cast<int>(std::lround(c.t)), 0, sh);
    const int x1 = std::clamp(static_cast<int>(std::lround(c.r)), x0, sw);
    const int y1 = std::clamp(static_cast<int>(std::lround(c.b)), y0, sh);
    const int w = x1 - x0, h = y1 - y0;
    if (w < 1 || h < 1)
      return;
    if (w == sw && h == sh)
      return; // selection covers everything: nothing to crop
    // The selection is relative to the already-cropped `source`; the stored
    // crop is relative to the untouched original, so add the existing offset.
    const CropRect base = e.adjust.crop(); // 0,0 when there is no crop yet
    e.adjust.setCrop(CropRect{base.x + x0, base.y + y0, w, h});
    refreshImage(); // syncSource() rebuilds source + selection
  }

  // Drops the committed crop, restoring the full original (one undo step).
  void removeCrop() {
    if (geometryBusy() || state.editor.adjust.crop().empty())
      return;
    state.editor.adjust.setCrop(CropRect{});
    refreshImage();
  }

  // ---------------- Before / After ----------------
  // "Before" is `source`: the picture with its crop and rotation but none of the
  // slider, curve, color or mask edits. Keeping the geometry means the canvas
  // does not change size, so the comparison is pixel for pixel.

  void toggleBefore() {
    if (!state.editor.image)
      return;
    state.editor.compare = state.editor.compare == CompareMode::Before
                               ? CompareMode::Off
                               : CompareMode::Before;
    state.editor.dirty = true;
  }

  void toggleSplit() {
    if (!state.editor.image)
      return;
    state.editor.compare = state.editor.compare == CompareMode::Split
                               ? CompareMode::Off
                               : CompareMode::Split;
    state.editor.dirty = true;
  }

  // Dragging in the canvas moves the split line.
  void splitFromX(float localX) {
    const float w = state.editor.docWidth() * state.editor.zoom;
    if (w <= 0.0f)
      return;
    state.editor.splitPos = std::clamp(localX / w, 0.02f, 0.98f);
    state.editor.dirty = true;
  }

  // ---------------- View: zoom, scroll, scrollbars ----------------
  // The picture is docWidth() x docHeight() pixels shown at `zoom` logical
  // units per pixel, with kViewPad of margin all round. If it fits an axis it is
  // centered there; otherwise that axis scrolls.

  // Geometry of the view; also keeps the scroll offsets inside their range (the
  // picture can change size under us: crop, rotate, a new zoom).
  ViewGeo viewGeo(bool clampScroll = true) {
    View2D &v = state.editor.view;
    ViewGeo g;
    g.W = state.editor.docWidth() * state.editor.zoom;
    g.H = state.editor.docHeight() * state.editor.zoom;
    g.cw = g.W + 2.0f * kViewPad;
    g.ch = g.H + 2.0f * kViewPad;
    g.hbar = g.cw > v.w + 0.5f;
    g.vbar = g.ch > v.h + 0.5f;
    g.maxX = std::max(0.0f, g.cw - v.w);
    g.maxY = std::max(0.0f, g.ch - v.h);
    g.baseX = g.hbar ? kViewPad : (v.w - g.W) / 2.0f;
    g.baseY = g.vbar ? kViewPad : (v.h - g.H) / 2.0f;
    if (clampScroll) {
      v.scrollX = std::clamp(v.scrollX, 0.0f, g.maxX);
      v.scrollY = std::clamp(v.scrollY, 0.0f, g.maxY);
    }
    return g;
  }

  // The picture's top-left corner in canvas coordinates, on a whole device pixel
  // so a 100% picture is drawn pixel-exact at any display scale.
  void viewOrigin(const ViewGeo &g, float &ox, float &oy) const {
    const float d = state.editor.dpr;
    ox = std::round((g.baseX - state.editor.view.scrollX) * d) / d;
    oy = std::round((g.baseY - state.editor.view.scrollY) * d) / d;
  }

  // Canvas coordinates -> picture-local coordinates (what the crop, mask, picker
  // and readout code take: divide by `zoom` to get picture pixels).
  void viewLocal(float x, float y, float &lx, float &ly) {
    float ox, oy;
    viewOrigin(viewGeo(), ox, oy);
    lx = x - ox;
    ly = y - oy;
  }

  // Changes the display scale and / or the device-pixel zoom, keeping the
  // picture point under canvas position (ax, ay) where it is.
  void changeView(float newDpr, float newZoomDev, float ax, float ay) {
    EditorState &e = state.editor;
    View2D &v = e.view;
    const bool have = e.image && e.zoom > 0.0f;
    float ix = 0, iy = 0; // picture-pixel point under the anchor
    if (have) {
      const ViewGeo g = viewGeo();
      ix = (ax - (g.baseX - v.scrollX)) / e.zoom;
      iy = (ay - (g.baseY - v.scrollY)) / e.zoom;
    }
    e.dpr = std::max(1.0f, newDpr);
    applyZoomDev(newZoomDev);
    if (have) {
      const ViewGeo g = viewGeo(false);
      v.scrollX = g.baseX + ix * e.zoom - ax;
      v.scrollY = g.baseY + iy * e.zoom - ay;
    }
    viewGeo(); // clamp
    e.dirty = true;
  }

  void zoomAbout(float zoomDev, float ax, float ay) {
    changeView(state.editor.dpr, zoomDev, ax, ay);
  }

  // Zooms about the middle of the canvas (menus, buttons, shortcuts).
  void setZoom(float zoomDev) {
    zoomAbout(zoomDev, state.editor.view.w / 2.0f, state.editor.view.h / 2.0f);
  }

  // The display scale changed (first known at startup, or the window moved to
  // another monitor): keep the same device zoom, so 100% stays 100%.
  void setDpr(float dpr) {
    changeView(dpr, state.editor.zoomDev, state.editor.view.w / 2.0f,
               state.editor.view.h / 2.0f);
  }

  // A press at canvas position (x, y): starts a scrollbar drag, or pages the
  // view when it lands on a track. Returns true if it landed on a bar.
  bool viewBarPress(float x, float y) {
    if (!state.editor.image)
      return false;
    View2D &v = state.editor.view;
    const ViewGeo g = viewGeo();
    const float availW = v.w - (g.vbar ? kViewBar : 0.0f);
    const float availH = v.h - (g.hbar ? kViewBar : 0.0f);
    if (g.vbar && x >= v.w - kViewBar && y < availH) {
      const ViewThumb t = viewThumb(availH, g.ch, v.scrollY, g.maxY);
      if (y >= t.pos && y <= t.pos + t.len) {
        v.drag = ViewDrag::VThumb;
        v.dragY = y;
        v.dragScrollY = v.scrollY;
      } else {
        v.scrollY += (y < t.pos ? -availH : availH);
        viewGeo();
        state.editor.dirty = true;
      }
      return true;
    }
    if (g.hbar && y >= v.h - kViewBar && x < availW) {
      const ViewThumb t = viewThumb(availW, g.cw, v.scrollX, g.maxX);
      if (x >= t.pos && x <= t.pos + t.len) {
        v.drag = ViewDrag::HThumb;
        v.dragX = x;
        v.dragScrollX = v.scrollX;
      } else {
        v.scrollX += (x < t.pos ? -availW : availW);
        viewGeo();
        state.editor.dirty = true;
      }
      return true;
    }
    return false;
  }

  void viewPanBegin(float x, float y) {
    View2D &v = state.editor.view;
    v.drag = ViewDrag::Pan;
    v.dragX = x;
    v.dragY = y;
    v.dragScrollX = v.scrollX;
    v.dragScrollY = v.scrollY;
  }

  void viewDragTo(float x, float y) {
    View2D &v = state.editor.view;
    if (!state.editor.image || v.drag == ViewDrag::None)
      return;
    const ViewGeo g = viewGeo();
    const float availW = v.w - (g.vbar ? kViewBar : 0.0f);
    const float availH = v.h - (g.hbar ? kViewBar : 0.0f);
    switch (v.drag) {
    case ViewDrag::Pan:
      v.scrollX = v.dragScrollX - (x - v.dragX);
      v.scrollY = v.dragScrollY - (y - v.dragY);
      break;
    case ViewDrag::VThumb: {
      const ViewThumb t = viewThumb(availH, g.ch, v.scrollY, g.maxY);
      const float range = availH - t.len;
      if (range > 0)
        v.scrollY = v.dragScrollY + (y - v.dragY) / range * g.maxY;
      break;
    }
    case ViewDrag::HThumb: {
      const ViewThumb t = viewThumb(availW, g.cw, v.scrollX, g.maxX);
      const float range = availW - t.len;
      if (range > 0)
        v.scrollX = v.dragScrollX + (x - v.dragX) / range * g.maxX;
      break;
    }
    default:
      break;
    }
    viewGeo(); // clamp
    state.editor.dirty = true;
  }

  // The pointer was released (or the press cancelled).
  void viewDragEnd() { state.editor.view.drag = ViewDrag::None; }

  // ---------------- Auto Tone ----------------
  // The Adjust pane's Auto Tone button, the A key and Image > Auto Tone. The
  // math is solveAutoTone (engine/core/auto_tone.hpp); the edit is
  // AdjustmentSet::setAutoTone (Exposure, Contrast, Whites and Blacks in one
  // undo step). Measured on `source`, the picture the adjustments run on, NOT on
  // the shown picture: the shown one already has the tone sliders applied, so
  // its histogram would change every time this ran. Reading `source` makes the
  // answer the same whatever the sliders say, so pressing it twice is a no-op.
  void autoTone() {
    EditorState &e = state.editor;
    if (e.dragging || !e.source)
      return;
    if (geometryBusy()) {
      UiController::setStatus("Wait for the changes to finish applying", true);
      return;
    }
    const histogram::Counts c = histogram::compute(e.source.get());
    const AutoTone at = solveAutoTone(c.l);
    if (at.status == AutoToneStatus::NoPixels) {
      UiController::setStatus("Auto Tone: nothing to measure in this picture", true);
      return;
    }
    if (at.status == AutoToneStatus::Flat) {
      UiController::setStatus("Auto Tone: this picture has almost no tonal range to adjust",
                true);
      return;
    }
    if (!e.adjust.setAutoTone(at.exposure, at.contrast, at.whites, at.blacks)) {
      UiController::setStatus("Auto Tone: the tone is already set for this picture", false);
      return;
    }
    e.adjustDirty = true; // re-render through the normal (drag-safe) path
    e.dirty = true;
    UiController::setStatus("Auto Tone: Exposure " + signedInt(at.exposure) + ", Contrast " +
                  signedInt(at.contrast) + ", Whites " + signedInt(at.whites) +
                  ", Blacks " + signedInt(at.blacks) +
                  (at.status == AutoToneStatus::Limited
                       ? " (the slider ranges are not enough to go further)"
                       : ""),
              false);
  }

  // ---------------- White-balance picker ----------------
  // Armed from the Adjust pane's button or the W key. Its math is
  // solveWhiteBalance (color_pass.hpp); this is the UI side: reading the spot
  // under the click and reporting the result.

  // Half-width of the square patch averaged around the click: 2 = 5 x 5 pixels,
  // so one noisy pixel cannot decide the result. (Same value as kWbPatchRadius in
  // the old app/wb_picker.hpp, which this replaced.)
  static constexpr int kWbPatchRadius = 2;

  // True while the picker is armed and still makes sense. It only works in the
  // Adjust pane on a shown picture, outside Before / After; once any of those
  // stops being true it disarms itself, so it can never wake up later.
  bool wbPickerActive() {
    EditorState &e = state.editor;
    if (!e.wbPicking)
      return false;
    if (state.ui.activeActivity != kAdjustActivity || !e.image ||
        e.compare != CompareMode::Off) {
      e.wbPicking = false;
      return false;
    }
    return true;
  }

  void toggleWbPicker() {
    EditorState &e = state.editor;
    if (e.dragging)
      return;
    if (e.wbPicking) {
      e.wbPicking = false;
      UiController::clearStatus();
      e.dirty = true;
      return;
    }
    if (!e.image)
      return;
    if (e.compare != CompareMode::Off) {
      UiController::setStatus("Leave Before / After to pick a white balance", true);
      return;
    }
    state.ui.activeActivity = kAdjustActivity; // the picker lives in Adjust
    e.wbPicking = true;
    UiController::setStatus("White balance: click a neutral gray in the picture (Esc cancels)",
              false);
    e.dirty = true;
  }

  // Esc: disarms the picker if it is armed. Unlike toggleWbPicker it never
  // arms it, so Esc can always be sent safely.
  void cancelWbPicker() {
    EditorState &e = state.editor;
    if (!e.wbPicking)
      return;
    e.wbPicking = false;
    UiController::clearStatus();
    e.dirty = true;
  }

  // The average color of the patch under canvas point (lx, ly), as the color
  // pass will receive it: `source` through the current tone tables, before any
  // white balance. False if the point is outside the picture or the patch has no
  // visible pixel (straighten's empty corners).
  bool wbSampleSpot(float lx, float ly, float out[3]) const {
    const EditorState &e = state.editor;
    const float docW = e.docWidth(), docH = e.docHeight();
    const Image16 *src = e.source.get();
    if (!src || src->width <= 0 || src->height <= 0 || docW <= 0.0f ||
        docH <= 0.0f || e.zoom <= 0.0f)
      return false;
    const float dx = lx / e.zoom, dy = ly / e.zoom;
    if (dx < 0.0f || dy < 0.0f || dx >= docW || dy >= docH)
      return false;
    const int cx =
        std::clamp(static_cast<int>(dx / docW * src->width), 0, src->width - 1);
    const int cy = std::clamp(static_cast<int>(dy / docH * src->height), 0,
                              src->height - 1);
    const auto luts = e.adjust.buildChannelLuts();
    double sum[3] = {0, 0, 0};
    int count = 0;
    for (int y = std::max(0, cy - kWbPatchRadius);
         y <= std::min(src->height - 1, cy + kWbPatchRadius); ++y)
      for (int x = std::max(0, cx - kWbPatchRadius);
           x <= std::min(src->width - 1, cx + kWbPatchRadius); ++x) {
        const uint16_t *p =
            src->pixels.data() + (static_cast<size_t>(y) * src->width + x) * 4;
        if (p[3] == 0)
          continue;
        // the byte tables are indexed by the nearest byte of each sample
        sum[0] += luts[0][narrow16(p[0])];
        sum[1] += luts[1][narrow16(p[1])];
        sum[2] += luts[2][narrow16(p[2])];
        ++count;
      }
    if (count == 0)
      return false;
    for (int c = 0; c < 3; ++c)
      out[c] = static_cast<float>(sum[c] / count);
    return true;
  }

  // A click while the picker is armed. Returns true if it consumed the press (so
  // the crop and mask tools never see it). A click that cannot be used (outside
  // the picture, too dark, clipped) keeps the picker armed so you can try again;
  // a pick that sets the white balance disarms it.
  bool wbPress(float lx, float ly) {
    if (!wbPickerActive())
      return false;
    if (geometryBusy()) {
      UiController::setStatus("Wait for the changes to finish applying", true);
      return true;
    }
    float c[3];
    if (!wbSampleSpot(lx, ly, c))
      return true;
    const WbPick pick = solveWhiteBalance(c[0], c[1], c[2]);
    if (pick.status == WbPickStatus::Clipped) {
      UiController::setStatus(
          "That spot is clipped (pure white): pick a gray that is not blown out",
          true);
      return true;
    }
    if (!pick.usable()) {
      UiController::setStatus("That spot is too dark to read a color: pick a brighter gray",
                true);
      return true;
    }
    state.editor.wbPicking = false;
    state.editor.dirty = true;
    if (!state.editor.adjust.setWhiteBalance(pick.temperature, pick.tint)) {
      UiController::setStatus("White balance is already set for that spot", false);
      return true;
    }
    state.editor.adjustDirty = true; // re-render through the normal path
    UiController::setStatus("White balance: Temperature " + signedInt(pick.temperature) +
                  ", Tint " + signedInt(pick.tint) +
                  (pick.status == WbPickStatus::Limited
                       ? " (that spot cannot be made fully gray)"
                       : ""),
              false);
    return true;
  }

  // ---------------- Snapshots ----------------
  // A snapshot is a named, complete copy of the picture's edits (sliders,
  // curves, Color Mix, Color Grading, crop, rotation, straighten AND masks; see
  // NamedSnapshot in engine/io/sidecar.hpp). They live in `snapshots`, are saved in the
  // picture's sidecar (snapshotsDirty makes autosave write when only the list
  // changed), and are not edits themselves: adding or deleting one is not an
  // undo step. Restoring one IS: one step, "Snapshot: <n>".

  // Saves the current edits as a snapshot named like the pane's field (or
  // "Snapshot <n>" when it is blank).
  void addSnapshot() {
    EditorState &e = state.editor;
    if (!e.original)
      return;
    if (e.snapshots.size() >= kMaxSnapshots) {
      UiController::setStatus("A picture holds at most " + std::to_string(kMaxSnapshots) +
                    " snapshots: delete one first",
                true);
      return;
    }
    std::string name = sanitizeSnapshotName(
        state.ui.names.snapshot ? state.ui.names.snapshot->text : std::string());
    if (name.empty())
      name = nextSnapshotName();
    NamedSnapshot s;
    s.name = name;
    s.edits = e.adjust.currentEdits();
    // Every snapshot repeats every mask (object bitmaps included) in the
    // sidecar, so the list is bounded in bytes as well as in count.
    SnapshotList trial = e.snapshots;
    trial.push_back(s);
    if (sidecarSnapshotsToJson(trial).dump().size() > kSnapshotsMaxBytes) {
      UiController::setStatus("Too many masks to keep another snapshot: delete one first",
                true);
      return;
    }
    e.snapshots = std::move(trial);
    e.snapshotsDirty = true; // autosave writes it
    state.ui.snapshots.sel = static_cast<int>(e.snapshots.size()) - 1;
    if (state.ui.names.snapshot) {
      state.ui.names.snapshot->text.clear();
      state.ui.names.snapshot->cursor = 0;
      state.ui.names.snapshot->scrollOffset = 0.0f;
      state.ui.names.snapshot->dirty = true;
    }
    e.dirty = true;
    UiController::setStatus("Saved snapshot: " + name, false);
  }

  // Puts the picture back as snapshot i describes it: one undo step. Geometry
  // and masks come back too, so the picture is refreshed exactly as after an
  // undo.
  void applySnapshotEntry(size_t i) {
    EditorState &e = state.editor;
    if (e.dragging || !e.original || i >= e.snapshots.size())
      return;
    state.ui.snapshots.sel = static_cast<int>(i);
    const NamedSnapshot &s = e.snapshots[i];
    if (!e.adjust.restoreEdits(s.edits, s.name)) {
      UiController::setStatus("Already looks like \"" + s.name + "\"", false);
      e.dirty = true;
      return;
    }
    UiController::dropCurveSelections(); // curves and masks may both have changed
    refreshImage();                 // clears the status...
    UiController::setStatus("Restored snapshot: " + s.name, false); // ...so say it after
  }

  void deleteSelectedSnapshot() {
    EditorState &e = state.editor;
    const int sel = state.ui.snapshots.sel;
    if (sel < 0 || static_cast<size_t>(sel) >= e.snapshots.size())
      return;
    const std::string name = e.snapshots[static_cast<size_t>(sel)].name;
    e.snapshots.erase(e.snapshots.begin() + sel);
    state.ui.snapshots.sel = -1;
    e.snapshotsDirty = true;
    e.dirty = true;
    UiController::setStatus("Deleted snapshot: " + name, false);
  }

  // ---------------- Rating, flag and color label ----------------
  // Not edits: no undo step, no History label, adjust.version() is not touched.
  // The open picture's value lives in `meta`, is mirrored into the strip's entry
  // (LibraryController::mirrorOpenMeta) and is saved in the sidecar's "meta"
  // object (autosaveSidecar / flushSidecar look at metaDirty).
  //
  // applyMetaPatch changes the open picture at once. If other pictures are
  // selected in the filmstrip it changes them too, on the Sync Settings worker:
  // their sidecars are patched in the background and the strip updates when the
  // batch finishes (collectSyncJob). The open picture is never in that batch, so
  // it cannot race with autosave. "Choose the value it already has to clear it"
  // is decided from the open picture, and the result (set or clear) is then
  // applied to every selected picture alike.

  void setPhotoMeta(const PhotoMeta &in, const std::string &message) {
    const PhotoMeta m = photoMetaSanitized(in);
    if (m == state.editor.meta)
      return;
    state.editor.meta = m;
    state.editor.metaDirty = true;
    library_.mirrorOpenMeta(m); // the strip's entry, the filter, a repaint
    UiController::setStatus(message, false);
  }

  void applyMetaPatch(const MetaPatch &patch, const std::string &message) {
    if (!state.editor.original || state.editor.imagePath.empty()) {
      UiController::setStatus("Open a picture first", true);
      return;
    }
    std::vector<std::string> others = library_.selectedOthers();
    if (!others.empty() && syncBusy()) // one batch at a time; nothing changes yet
      return;
    setPhotoMeta(patch.applyTo(state.editor.meta), message);
    if (others.empty())
      return;
    SyncJob job;
    job.paths = std::move(others);
    job.metaOnly = true;
    job.patch = patch;
    const size_t n = job.paths.size();
    workers().sync.submit(std::move(job));
    UiController::setStatus(message + " \u2014 updating " + std::to_string(n) +
                  " selected photo(s)...",
              false);
  }

  void ratePhoto(int n) {
    n = std::clamp(n, 0, kMaxRating);
    const int v = n == state.editor.meta.rating ? 0 : n;
    MetaPatch p;
    p.rating = v;
    applyMetaPatch(p, v > 0 ? "Rating: " + starsText(v)
                            : std::string("Rating cleared"));
  }

  // Pick or Reject toggles; PhotoFlag::None clears.
  void flagPhoto(PhotoFlag flag) {
    const PhotoFlag v = flag == state.editor.meta.flag ? PhotoFlag::None : flag;
    MetaPatch p;
    p.flag = v;
    applyMetaPatch(p, v == PhotoFlag::Pick     ? "Flagged as pick"
                      : v == PhotoFlag::Reject ? "Flagged as rejected"
                                               : "Flag cleared");
  }

  // 1..kLabelCount toggles that color; 0 clears.
  void labelPhoto(int c) {
    c = std::clamp(c, 0, kLabelCount);
    const int v = c == state.editor.meta.label ? 0 : c;
    MetaPatch p;
    p.label = v;
    applyMetaPatch(p, v > 0 ? std::string("Label: ") + kLabelDisplay[v - 1]
                            : std::string("Label cleared"));
  }

  // ---------------- Sync Settings ----------------

  // Image > Sync Settings to Selected.
  void syncSettings() {
    if (state.editor.dragging || !state.editor.original || syncBusy())
      return;
    SyncJob job;
    job.paths = library_.selectedOthers();
    if (job.paths.empty()) {
      UiController::setStatus(
          "Select other photos in the filmstrip first (Ctrl+click, Shift+click)",
          true);
      return;
    }
    job.look = state.editor.adjust.currentPreset(std::string());
    const size_t n = job.paths.size();
    workers().sync.submit(std::move(job));
    UiController::setStatus("Syncing settings to " + std::to_string(n) + " photo(s)...", false);
  }

  // Non-blocking; polled once per frame from pump(). Ends both a Sync Settings
  // batch and a batch rating (metaOnly).
  void collectSyncJob() {
    auto r = workers().sync.collect();
    if (!r)
      return;
    size_t ok = 0, bad = 0;
    std::string firstErr;
    for (const SyncOutcome &o : r->items) {
      if (o.ok) {
        ++ok;
        if (r->metaOnly)
          library_.applyMeta(o.path, o.meta); // a rating alone sets no "has
                                              // edits" dot
        else
          library_.markEdited(o.path); // the strip's "has edits" dot
      } else if (++bad == 1)
        firstErr = pictureLabel(o.path) + ": " + o.error;
    }
    if (r->metaOnly) {
      if (bad == 0)
        UiController::setStatus("Updated " + std::to_string(ok) + " selected photo(s)", false);
      else
        UiController::setStatus("Updated " + std::to_string(ok) + ", skipped " +
                      std::to_string(bad) + " (" + firstErr + ")",
                  true);
      return;
    }
    if (bad == 0)
      UiController::setStatus("Synced settings to " + std::to_string(ok) + " photo(s)", false);
    else
      UiController::setStatus("Synced " + std::to_string(ok) + ", skipped " +
                    std::to_string(bad) + " (" + firstErr + ")",
                true);
  }

  // ---------------- Saved edits: the sidecar file ----------------
  // photo.jpg's edits live in photo.jpg.literoom.json beside it. They are
  // written (temp file, then rename, so a crash can't leave half a file)
  //   - after any change, once no mouse drag is in progress (autosaveSidecar,
  //     polled every frame from pump()),
  //   - when another picture replaces this one (adoptDecoded), and when the app
  //     closes (flushSidecar);
  // and read back when the picture is opened (loadSidecar). A missing file is
  // normal; a damaged one, one from a newer version, or one written for a
  // different-sized picture is ignored (the editor starts clean) and the status
  // bar says so. Opening a picture and touching nothing writes nothing. The undo
  // history is not saved, but what is saved is the NEWEST history step
  // (latestToJson), so stepping back to "Original" and closing the app keeps the
  // edits above it.

  // Applies the picture's saved edits, if it has any. Call right after
  // adjust.reset() + setOriginalSize() and BEFORE syncSource(), so the saved
  // crop / rotation is what gets built.
  //
  // A saved-edits file this function can't use must not be lost to the next
  // autosave, which would write the picture's (empty) edits over it. Two kinds:
  //  * UNREADABLE: the file is there but can't be opened, read or checked
  //    (locked by another program, no permission, too big). Its content is
  //    unknown and can't be copied either, so the picture is opened with
  //    sidecarBlocked set: nothing may write its sidecar until the picture is
  //    opened again (see saveSidecar).
  //  * UNUSABLE: the file was read but can't be applied (damaged, written by a
  //    newer Literoom, made for a picture of another size, or its edits don't
  //    parse). It is copied to "<sidecar>.bak" first and the picture opens clean.
  //    Only if even that copy fails does it count as unreadable.
  void loadSidecar() {
    EditorState &e = state.editor;
    e.sidecarSaved = e.adjust.version(); // pristine unless loaded below
    e.meta = PhotoMeta{};                // unrated unless the file says so
    e.metaDirty = false;
    e.snapshots.clear(); // none unless the file has some
    e.snapshotsDirty = false;
    e.sidecarBlocked = false; // set below if the file can't be touched safely
    dropLutCache(); // a LUT file may have changed since the last picture was open

    const std::filesystem::path sidecar = sidecarPath(e.imagePath);

    // setStatus cuts a message at 110 characters, so the part that matters
    // comes first.
    const auto blocked = [&](const std::string &why) {
      e.sidecarBlocked = true;
      UiController::setStatus("Changes won't be saved: saved edits unreadable (" + why + ")",
                true);
    };
    const auto unusable = [&](const std::string &why) {
      if (backUpIgnoredSidecar(sidecar))
        UiController::setStatus("Ignored saved edits: " + why + " (old file kept as .bak)",
                  true);
      else
        blocked("can't back up the old file");
    };

    std::string text, why;
    switch (readSidecarFile(e.imagePath, &text, &why)) {
    case SidecarRead::Absent:
      return;                // no saved edits: the normal case
    case SidecarRead::Empty: // an empty file holds nothing to lose
      UiController::setStatus("Ignored saved edits: the file is empty", true);
      return;
    case SidecarRead::TooBig:
    case SidecarRead::Unreadable:
      blocked(why);
      return;
    case SidecarRead::Ok:
      break;
    }
    // The reader has closed the file, so the backup below can copy it.
    SidecarHead head;
    switch (sidecarCheckText(text, e.original->width, e.original->height,
                             &head)) {
    case SidecarCheck::Ok:
      break;
    case SidecarCheck::Unparsable:
      unusable(head.parseError.empty() ? std::string("unreadable")
                                       : head.parseError);
      return;
    case SidecarCheck::Newer:
      unusable("made by a newer Literoom");
      return;
    case SidecarCheck::NoSize:
    case SidecarCheck::SizeChanged:
      unusable("the picture's size has changed");
      return;
    }
    const mj::Json &root = head.root;
    const mj::Json *edits = root.find("edits");
    if (!edits || !e.adjust.loadJson(*edits)) {
      unusable("unreadable");
      return;
    }
    e.sidecarSaved = e.adjust.version();
    e.meta = sidecarMetaFromRoot(root);
    e.snapshots = sidecarSnapshotsFromJson(root.find("snapshots"),
                                           e.original->width, e.original->height);
    if (edits->dump() != sidecarNeutralEditsDump()) // a rating alone isn't "edits"
      UiController::setStatus("Restored saved edits", false);
    noteLutProblem(); // a LUT the library no longer has (or has changed) is
                      // worth a word
  }

  // Writes the sidecar for the open picture. On failure (read-only folder...)
  // the status bar says so; the change still counts as "seen" so a failing disk
  // isn't retried every frame, only on the next edit.
  void saveSidecar() {
    EditorState &e = state.editor;
    if (!e.original || e.imagePath.empty())
      return;
    const bool editsChanged = e.adjust.version() != e.sidecarSaved;
    e.sidecarSaved = e.adjust.version();
    e.metaDirty = false;
    e.snapshotsDirty = false;

    // The file is there but loadSidecar could not read it, so what it holds is
    // unknown: writing now would replace it with this picture's (possibly empty)
    // edits. Same policy as a failing disk: the change counts as "seen", and the
    // bar says why.
    if (e.sidecarBlocked) {
      UiController::setStatus("Not saved: its saved edits couldn't be read. Reopen the picture",
                true);
      return;
    }

    const std::string text = sidecarFileText(
        baseName(vcImageOf(e.imagePath)), e.original->width, e.original->height,
        e.adjust.latestToJson(), e.meta, e.snapshots);

    const std::filesystem::path path = sidecarPath(e.imagePath);
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    std::error_code ec;
    {
      std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
      f.write(text.data(), static_cast<std::streamsize>(text.size()));
      f.flush();
      if (!f) {
        f.close();
        std::filesystem::remove(tmp, ec);
        UiController::setStatus("Couldn't save edits next to " + pictureLabel(e.imagePath),
                  true);
        return;
      }
    }
    std::filesystem::rename(tmp, path, ec); // replaces an existing file
    if (ec) {
      std::error_code ignore;
      std::filesystem::remove(tmp, ignore);
      UiController::setStatus("Couldn't save edits: " + ec.message(), true);
    } else if (editsChanged)
      library_.markEdited(e.imagePath); // the strip's "has edits" dot (a rating
                                        // alone doesn't set it)
  }

  // Saves now if anything changed since the last save / load.
  void flushSidecar() {
    const EditorState &e = state.editor;
    if (e.original && (e.adjust.version() != e.sidecarSaved || e.metaDirty ||
                       e.snapshotsDirty))
      saveSidecar();
  }

  // Per frame: saves a finished change, but not while the mouse is still
  // dragging a slider or a mask (that would write on every frame).
  void autosaveSidecar() {
    const EditorState &e = state.editor;
    if (!e.original || (e.adjust.version() == e.sidecarSaved && !e.metaDirty &&
                        !e.snapshotsDirty))
      return;
    if (e.dragging || e.mask.drag != MaskUi::Drag::None)
      return;
    saveSidecar();
  }

  // ---------------- Info about the open file ----------------

  // The open picture's camera data for the Info pane (make, model, lens, ISO,
  // shutter, ...), read from the file once per opened picture: the first time
  // the pane asks after imageSerial changed. It reads the first 256 KiB of the
  // file on the UI thread, which is a fraction of a millisecond; nothing here
  // touches the render pipeline. A picture with no readable camera data (a PNG,
  // a JPEG without EXIF) gives an empty PhotoInfo.
  const exif::PhotoInfo &currentPhotoInfo() {
    EditorState &e = state.editor;
    if (e.photoInfoSerial != e.imageSerial) {
      e.photoInfoSerial = e.imageSerial;
      e.photoInfo = exif::PhotoInfo{};
      if (!e.imagePath.empty())
        photoInfoOf(e.imagePath, &e.photoInfo);
    }
    return e.photoInfo;
  }

  // What the open file says its color space is, for the Info pane and the status
  // bar: read once per opened picture, like currentPhotoInfo (a PNG's color
  // chunks, or a JPEG's ICC profile). The editor converts nothing: it edits the
  // file's numbers as they are and carries the tag into PNG exports.
  const color_tag::ColorTag &currentColorTag() {
    EditorState &e = state.editor;
    if (e.colorTagSerial != e.imageSerial) {
      e.colorTagSerial = e.imageSerial;
      e.colorTag = color_tag::ColorTag{};
      if (!e.imagePath.empty())
        e.colorTag = color_tag::colorTagOf(vcImageOf(e.imagePath));
    }
    return e.colorTag;
  }

  // The status-bar notice for the file just opened: what it says its color space
  // is, for every file (sRGB, untagged, or something else). A picture tagged as
  // something other than sRGB also gets the reminder that nothing is converted.
  // Short on purpose: setStatus cuts a message at 110 characters, so the part
  // that matters comes first and the rest is brief.
  void announceColorTag() {
    const color_tag::ColorTag &tag = currentColorTag();
    if (tag.text.empty())
      return; // the file could not be read
    UiController::setStatus("Color: " + tag.text +
                  (tag.srgb ? std::string()
                            : std::string(". Shown as sRGB, not converted")),
              false);
  }

private:
  // Sets the zoom from a device-pixel zoom (1.0 = 100%, pixel-exact) and derives
  // the logical scale everything else uses. Does not mark dirty.
  void applyZoomDev(float zoomDev) {
    EditorState &e = state.editor;
    e.zoomDev = std::clamp(zoomDev, kZoomMin, kZoomMax);
    e.zoom = e.zoomDev / e.dpr;
  }

  LibraryController &library_;

  // "+3", "0", "-12": a slider value as the status line shows it.
  static std::string signedInt(float v) {
    const int i = static_cast<int>(std::lround(v));
    return (i > 0 ? "+" : "") + std::to_string(i);
  }

  // The render code's way of saying "the histogram is out of date"; the rebuild
  // is UiController::recomputeIfStale().
  static void markHistogramStale() { state.ui.analysis.histStale = true; }

  // Swaps in the finished full-resolution render: it replaces the stand-in.
  void adoptFullRender(RenderWorker::Result &&r) {
    state.editor.image = std::move(r.image);
    state.editor.previewImage.reset();
    markHistogramStale();
    state.editor.dirty = true;
  }

  // Swaps in every field of a finished geometry rebuild together, so the
  // picture, its document size and the crop selection never show a combination
  // that belonged to two different requests.
  void adoptGeometryBundle(GeometryWorker::Result &&r) {
    EditorState &e = state.editor;
    GeometryBundle &b = r.bundle;
    e.oriented = std::move(b.oriented);
    e.orientedFor = b.orientedFor;
    e.orientedPreview = std::move(b.orientedPreview);
    e.rotated = std::move(b.rotated);
    e.rotatedAngle = b.rotatedAngle;
    e.rotatedExpand = b.rotatedExpand;
    e.source = std::move(b.source);
    e.sourceCrop = b.sourceCrop;
    e.previewBase = std::move(b.previewBase);
    e.image = std::move(b.image);
    e.previewImage.reset(); // the real thing replaces any stand-in
    e.previewDocW = e.previewDocH = 0.0f;
    resetCropSelection(); // the crop UI must match the new source's size
    markHistogramStale();
    UiController::clearStatus(); // the "Applying changes..." message is no longer true
    if (e.colorNoticePending) {
      e.colorNoticePending = false;
      announceColorTag(); // a freshly opened picture's notice, wiped by the
                          // line above
    }
    e.dirty = true;
  }

  // Shrinks the selection (about its center) to the locked aspect ratio, so it
  // always stays inside where it already was.
  void cropFitToAspect() {
    const float a = cropAspect();
    if (a <= 0.0f)
      return;
    CropUi &c = state.editor.crop;
    float w = c.r - c.l, h = c.b - c.t;
    if (w <= 0.0f || h <= 0.0f)
      return;
    const float cx = (c.l + c.r) / 2.0f, cy = (c.t + c.b) / 2.0f;
    if (w / h > a)
      w = h * a;
    else
      h = w / a;
    c.l = cx - w / 2.0f;
    c.r = cx + w / 2.0f;
    c.t = cy - h / 2.0f;
    c.b = cy + h / 2.0f;
  }

  // Sets the selection to the rectangle spanned by a fixed corner (ax, ay) and
  // the pointer, honoring the aspect lock and the picture bounds. Used for both
  // "drag out a new selection" and "drag a corner handle".
  void cropDragCorner(float ax, float ay, float px, float py) {
    CropUi &c = state.editor.crop;
    const float W = state.editor.docWidth(), H = state.editor.docHeight();
    const float a = cropAspect();
    const float sx = px >= ax ? 1.0f : -1.0f;
    const float sy = py >= ay ? 1.0f : -1.0f;
    float w = std::abs(px - ax), h = std::abs(py - ay);
    if (a > 0.0f) {
      w = std::max(w, h * a); // grow to whichever dimension asks for more
      h = w / a;
      const float maxW = sx > 0.0f ? W - ax : ax;
      const float maxH = sy > 0.0f ? H - ay : ay;
      if (w > maxW) {
        w = maxW;
        h = w / a;
      }
      if (h > maxH) {
        h = maxH;
        w = h * a;
      }
    }
    const float x2 = ax + sx * w, y2 = ay + sy * h;
    c.l = std::min(ax, x2);
    c.r = std::max(ax, x2);
    c.t = std::min(ay, y2);
    c.b = std::max(ay, y2);
  }

  // Drags one edge or corner of the existing selection to the pointer.
  void cropResize(int mask, float px, float py) {
    CropUi &c = state.editor.crop;
    const float W = state.editor.docWidth(), H = state.editor.docHeight();
    const float minSz = std::min({kCropMinPx, W, H});
    const bool horiz = (mask & (kEdgeL | kEdgeR)) != 0;
    const bool vert = (mask & (kEdgeT | kEdgeB)) != 0;

    if (horiz && vert) { // corner: the opposite corner stays put
      cropDragCorner((mask & kEdgeL) ? c.r : c.l, (mask & kEdgeT) ? c.b : c.t,
                     px, py);
      return;
    }

    const float a = cropAspect();
    if (a <= 0.0f) { // free-form edge
      if (mask & kEdgeL)
        c.l = std::clamp(px, 0.0f, c.r - minSz);
      if (mask & kEdgeR)
        c.r = std::clamp(px, c.l + minSz, W);
      if (mask & kEdgeT)
        c.t = std::clamp(py, 0.0f, c.b - minSz);
      if (mask & kEdgeB)
        c.b = std::clamp(py, c.t + minSz, H);
      return;
    }

    // Aspect-locked edge: the dragged edge sets the primary dimension, and the
    // other dimension follows, centered on where the selection was.
    if (horiz) {
      const float cy = (c.t + c.b) / 2.0f;
      const bool left = (mask & kEdgeL) != 0;
      const float room = left ? c.r : W - c.l;
      const float roomByH = 2.0f * std::min(cy, H - cy) * a;
      float w = left ? c.r - px : px - c.l;
      w = std::clamp(w, minSz, std::max(minSz, std::min(room, roomByH)));
      const float h = w / a;
      if (left)
        c.l = c.r - w;
      else
        c.r = c.l + w;
      c.t = cy - h / 2.0f;
      c.b = cy + h / 2.0f;
    } else {
      const float cx = (c.l + c.r) / 2.0f;
      const bool top = (mask & kEdgeT) != 0;
      const float room = top ? c.b : H - c.t;
      const float roomByW = 2.0f * std::min(cx, W - cx) / a;
      float h = top ? c.b - py : py - c.t;
      h = std::clamp(h, minSz, std::max(minSz, std::min(room, roomByW)));
      const float w = h * a;
      if (top)
        c.t = c.b - h;
      else
        c.b = c.t + h;
      c.l = cx - w / 2.0f;
      c.r = cx + w / 2.0f;
    }
  }

  // "Snapshot 1", "Snapshot 2", ...: the first one no snapshot already uses.
  std::string nextSnapshotName() const {
    for (size_t n = 1; n <= kMaxSnapshots + 1; ++n) {
      const std::string cand = "Snapshot " + std::to_string(n);
      bool used = false;
      for (const NamedSnapshot &s : state.editor.snapshots)
        used = used || s.name == cand;
      if (!used)
        return cand;
    }
    return "Snapshot";
  }
};