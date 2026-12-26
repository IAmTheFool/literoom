// app/controller/picture_chain.hpp: the picture pipeline of the open picture
//
// Builds and rebuilds `state.editor.chain`: original -> oriented -> rotated ->
// source -> image, plus the cheap preview the canvas shows while a slider is being
// dragged. Everything in it is derived from the edits (`state.editor.adjust`) by the
// engine's functions (orientImage, rotateArbitrary, cropImage, renderAdjusted);
// this class decides WHICH stages to rebuild, whether to do it now or on a worker,
// and what is shown meanwhile.
//
//   refreshImage      the one call every edit ends with: rebuild what the edits changed
//   syncSource        the geometry stages (orient / straighten / crop), also on open
//   beginDrag/endDrag enter and leave the low-resolution preview path of a drag
//   refreshIfPending  what pump() does with a deferred change (adjustDirty)
//   collect*          adopt a finished render / geometry rebuild from its worker
//   geometryDirty/Busy  the stages lag the edits / a rebuild is running
//
// A rebuilt picture changes what other parts measure against, so adopting one also
// resets the crop selection (CropController) and, for a freshly opened picture,
// re-announces its colour tag (PhotoRecord). Both are leaves: neither depends on this
// class, so there is no cycle.
//
// Who calls it: EditorController (open, pump, history, rotate, apply crop, snapshot
// restore), MaskController and LookController (they refresh and drag-preview the
// picture they edit), PickerTools (waits out a geometry job) and the panes (dimming
// buttons while one runs).
//
// Thread model: UI thread only, like `state`; the workers it submits to run the
// engine's pure functions and hand a result back through collect().
#pragma once

#include <exception> // std::exception
#include <memory>    // std::shared_ptr
#include <string>    // std::string
#include <utility>   // std::move

#include "engine/core/geometry.hpp"        // Orient, CropRect, Dims, rotatedDims
#include "engine/core/raster_ops.hpp"      // isLargeImage, orientImage, rotateArbitrary,
                                           // cropImage, makePreviewBase
#include "engine/render/render.hpp"        // renderAdjusted
#include "app/services/display_color.hpp" // displayOutput
#include "engine/workers/geometry_job.hpp" // GeometryJob, GeometryBundle, GeometryWorker
#include "engine/workers/render_job.hpp"   // RenderJob, RenderWorker

#include "app/controller/crop_controller.hpp"  // CropController::resetSelection
#include "app/controller/photo_record.hpp"     // PhotoRecord::announceColorTag
#include "app/controller/ui_controller.hpp"    // UiController::setStatus, clearStatus
#include "app/services/lut_queries.hpp"        // resolveCurrentLut
#include "app/services/workers.hpp"            // Workers
#include "app/state/state.hpp"                 // State

class PictureChain {
public:
  PictureChain(State &state, Workers &workers, UiController &ui, CropController &crop,
               PhotoRecord &photo)
      : state_(state), workers_(workers), ui_(ui), crop_(crop), photo_(photo) {}

  // ---------------- Queries ----------------

  // True when the committed orientation / angle / corner mode / crop has not
  // been built into oriented / rotated / source yet. Mirrors syncSource's own
  // checks as a read-only predicate. It also folds in "a geometry job is
  // already running": checking both directly, rather than relying on the
  // invariant that one implies the other, means a bug elsewhere costs one
  // wasted resubmit instead of adopting a stale in-flight job.
  bool geometryDirty() const {
    const EditorState &e = state_.editor;
    if (workers_.geometry.outstanding())
      return true;
    if (!e.chain.oriented || !e.chain.rotated)
      return true;
    const Orient orient = e.adjust.orient();
    const float angle = e.adjust.angle();
    const bool expand = e.adjust.expand();
    if (orient != e.chain.orientedFor || e.adjust.spots() != e.chain.spotsFor ||
        e.adjust.lens() != e.chain.lensFor)
      return true;
    const Perspective persp = e.adjust.perspective();
    if (angle != e.chain.rotatedAngle || persp != e.chain.rotatedPersp)
      return true;
    if ((angle != 0.0f || !persp.neutral()) && expand != e.chain.rotatedExpand)
      return true;
    return e.adjust.crop() != e.chain.sourceCrop;
  }

  // A crop / rotate / flip / straighten rebuild is still running. Until it
  // lands, rotated / source / the crop selection describe the PREVIOUS
  // geometry while `adjust` already holds the new one, so any edit that
  // measures against them (a second rotate, Apply Crop, the white-balance
  // picker) would compute from stale sizes. Those are ignored while this is
  // true; their buttons are dimmed to match.
  bool geometryBusy() const { return workers_.geometry.outstanding(); }

  // ---------------- Drag: preview path ----------------

  // A drag starts (or continues) on the preview path. A full-resolution render
  // still in flight would be for values the drag is about to change, so drop it.
  void beginDrag(bool isAngle) {
    if (!state_.editor.chain.dragging)
      workers_.render.invalidate();
    state_.editor.chain.dragging = true; // recompute + paint switch to the preview path
    state_.editor.chain.dragIsAngle = isAngle;
  }

  // The drag ended: leave the preview path and ask for one full-resolution
  // render (deferred to the next pump(), like any other adjustment change).
  // The caller ends its own edit first (adjust.endCurveEdit() etc.).
  void endDrag() {
    if (!state_.editor.chain.dragging)
      return;
    state_.editor.chain.dragging = false;
    state_.editor.chain.dragIsAngle = false;
    state_.editor.chain.adjustDirty = true;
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
  //    The canvas keeps showing the preview (showPreview(state_, workers_)) until it arrives.
  //  * Synchronous (everything else): small pictures, where the pass is faster
  //    than the hand-off, and any change that alters the picture's geometry,
  //    because then source, image, the document size and the crop selection
  //    must all change together. Orient / straighten / crop of a LARGE picture
  //    go to the geometry worker instead of blocking here.
  void refreshImage() {
    EditorState &e = state_.editor;
    if (!e.chain.original)
      return;
    ui_.clearStatus(); // the image is about to change: an old message is stale
    e.photo.colorNoticePending = false;
    if (e.display.announcePending) { // "Interpret as" changed: say what is assumed now
      e.display.announcePending = false;
      photo_.announceColorTag();
    }
    if (!e.display.notice.empty()) { // the display's profile changed: say which one is in use now
      ui_.setStatus(std::move(e.display.notice), e.display.noticeIsError);
      e.display.notice.clear();
    }
    workers_.render.invalidate(); // whatever was in flight is now out of date

    // submit() replaces whatever is in flight, so this is safe to call every
    // time (geometryDirty() already folds in "a job is running").
    if (isLargeImage(*e.chain.original) && geometryDirty()) {
      submitGeometryJob();
      return; // keep showing the current picture until the bundle lands
    }

    const std::shared_ptr<Image16> sourceBefore = e.chain.source;
    syncSource(false); // picks up a crop change from apply / undo / redo
    const bool sourceChanged = e.chain.source != sourceBefore;
    const bool canDefer = e.chain.previewBase && !sourceChanged && e.chain.image &&
                          e.chain.image->width == e.chain.source->width &&
                          e.chain.image->height == e.chain.source->height;
    if (canDefer) {
      refreshPreview(); // cheap stand-in, shown immediately
      workers_.render.submit(
          RenderJob{e.chain.source, e.adjust.buildRenderParams(lutTable(), lutSpaceOf(e)), displayOutput(e),
                    e.chain.pv2, pv2Params()});
      return;
    }
    const std::shared_ptr<const Image16> base = pv2Base(false);
    DisplayRender r = renderAdjustedEx(e.adjust, *base, lutTable(), displayOutput(e), lutSpaceOf(e));
    e.chain.setImage(std::move(r.display), std::move(r.analysis));
    e.chain.dropPreview(); // superseded by the full-resolution result
    e.chain.previewDocW = e.chain.previewDocH = 0.0f;
    markHistogramStale();
    e.invalidate();
  }

  // The table of the picture's LUT for a render being built right now. Never reads a file: while
  // the LUT is still being loaded this is null (the picture renders without it) and pump() renders
  // again when it arrives. See resolveCurrentLut.
  std::shared_ptr<const Lut3D> lutTable() {
    return resolveCurrentLut(state_, workers_).table;
  }

  // Like refreshImage(), but on the small preview. Only touches previewImage:
  // `image` (and so the document size, export and the info labels) is left
  // alone until the drag ends.
  void refreshPreview() {
    EditorState &e = state_.editor;
    if (!e.chain.previewBase)
      return;
    const std::shared_ptr<const Image16> base = pv2Base(true);
    DisplayRender r = renderAdjustedEx(e.adjust, *base, lutTable(), displayOutput(e), lutSpaceOf(e));
    e.chain.setPreview(std::move(r.display), std::move(r.analysis));
    markHistogramStale();
    e.invalidate();
  }

  // Interactive path for an angle drag on a large picture: turns the small
  // `orientedPreview` instead of the full-resolution one, drawn stretched to the
  // size the full-resolution result will have (previewDocW / H). The
  // full-resolution turn runs once, when the drag ends.
  void refreshAnglePreview() {
    EditorState &e = state_.editor;
    if (!e.chain.orientedPreview || !e.chain.oriented)
      return;
    const float a = e.adjust.angle();
    const bool ex = e.adjust.expand();
    std::shared_ptr<const Image16> turned;
    if (e.chain.pv2Retouched) { // a RAW: turn the small linear picture, then develop it
      auto reduced = std::make_shared<Pv2Source>(*e.chain.pv2Retouched);
      if (reduced->preview)
        reduced->full = reduced->preview;
      turned = framePv2(reduced, e.adjust.orient(), a, ex, CropRect{}, nullptr, 0,
                        e.adjust.perspective())
                   ->render(false, pv2Params());
    } else {
      turned = e.adjust.perspective().neutral()
                   ? rotateArbitrary(*e.chain.orientedPreview, a, ex)
                   : warpPerspective(*e.chain.orientedPreview, e.adjust.perspective(), a, ex);
    }
    DisplayRender r = renderAdjustedEx(e.adjust, *turned, lutTable(), displayOutput(e), lutSpaceOf(e));
    e.chain.setPreview(std::move(r.display), std::move(r.analysis));
    markHistogramStale();
    const Dims d = rotatedDims(e.chain.oriented->width, e.chain.oriented->height, a, ex);
    e.chain.previewDocW = static_cast<float>(d.w);
    e.chain.previewDocH = static_cast<float>(d.h);
    e.invalidate();
  }

  // Non-blocking; polled once per frame from pump().
  void collectFullRender() {
    try {
      if (auto r = workers_.render.collect())
        adoptFullRender(std::move(*r));
    } catch (const std::exception &ex) {
      ui_.setStatus(std::string("Render failed: ") + ex.what(), /*isError=*/true);
    }
  }

  // ---------------- Pipeline: geometry (orient, straighten, crop) ----------------

  void submitGeometryJob() {
    EditorState &e = state_.editor;
    workers_.geometry.submit(GeometryJob{
        e.chain.original, e.adjust.orient(), e.adjust.angle(), e.adjust.expand(),
        e.adjust.crop(), e.adjust.buildRenderParams(lutTable(), lutSpaceOf(e)), displayOutput(e),
        e.adjust.spots(), e.adjust.lens(),
        e.adjust.lens() == e.chain.lensFor ? e.chain.lensed : nullptr,
        e.chain.pv2Raw, pv2Params(), e.chain.rawRetouch, e.adjust.perspective()});
    ui_.setStatus("Applying changes...", /*isError=*/false);
  }

  // Non-blocking; polled once per frame from pump().
  void collectGeometryJob() {
    try {
      if (auto r = workers_.geometry.collect())
        adoptGeometryBundle(std::move(*r));
    } catch (const std::exception &ex) {
      ui_.setStatus(std::string("Rebuild failed: ") + ex.what(), /*isError=*/true);
    }
  }

  // Rebuilds oriented / source (and the preview base derived from it) when the
  // committed crop or orientation no longer matches what they were built with:
  // after applying or removing a crop, a rotate / flip / straighten, an
  // undo / redo across any of them, or (force) when a new picture is opened.
  // Also re-seeds the crop selection, since the picture it is measured against
  // just changed size.
  void syncSource(bool force) {
    EditorState &e = state_.editor;
    if (!e.chain.original)
      return;
    const CropRect crop = e.adjust.crop();
    const Orient orient = e.adjust.orient();
    const float angle = e.adjust.angle();
    const bool expand = e.adjust.expand();
    const Perspective persp = e.adjust.perspective();

    const bool orientChanged = force || !e.chain.oriented || orient != e.chain.orientedFor ||
                               e.adjust.spots() != e.chain.spotsFor ||
                               e.adjust.lens() != e.chain.lensFor;
    // The corner mode only matters while there is an angle or a Transform.
    const bool rotateChanged = orientChanged || !e.chain.rotated ||
                               angle != e.chain.rotatedAngle || persp != e.chain.rotatedPersp ||
                               ((angle != 0.0f || !persp.neutral()) && expand != e.chain.rotatedExpand);
    if (!force && e.chain.source && !rotateChanged && crop == e.chain.sourceCrop)
      return;

    if (orientChanged) {
      e.chain.spotsFor = e.adjust.spots();
      if (force || !e.chain.lensed || e.adjust.lens() != e.chain.lensFor) {
        e.chain.lensFor = e.adjust.lens();
        e.chain.lensed = applyLensFix(e.chain.original, e.chain.lensFor);
      }
      e.chain.oriented = orientImage(applyCloneSpots(e.chain.lensed, e.chain.spotsFor), orient);
      e.chain.orientedFor = orient;
      e.chain.orientedPreview = makePreviewBase(*e.chain.oriented);
      if (e.chain.pv2Raw) // the RAW on screen gets the same correction and spots
        e.chain.pv2Retouched = retouchPv2(e.chain.pv2Raw, e.chain.lensFor, e.chain.spotsFor,
                                          &e.chain.rawRetouch);
    }
    if (rotateChanged) {
      e.chain.rotated = straightenImage(e.chain.oriented, angle, expand, persp);
      e.chain.rotatedAngle = angle;
      e.chain.rotatedExpand = expand;
      e.chain.rotatedPersp = persp;
    }
    e.chain.sourceCrop = crop;
    e.chain.source = crop.empty() ? e.chain.rotated : cropImage(*e.chain.rotated, crop);
    e.chain.previewBase = makePreviewBase(*e.chain.source);
    if (e.chain.pv2Raw) // ...and the same geometry as `source`
      e.chain.pv2 = framePv2(e.chain.pv2Retouched, orient, angle, expand, crop, nullptr, 0, persp);
    e.chain.dropPreview();
    crop_.resetSelection();
  }

  // What pump() does with a deferred change (`adjustDirty`, set by a slider move or
  // adjustChanged()): recompute exactly once per pending change, on the cheapest path
  // that is right: the angle preview, the slider preview, or the full-resolution
  // picture.
  void refreshIfPending() {
    EditorState &e = state_.editor;
    if (!e.chain.adjustDirty)
      return;
    e.chain.adjustDirty = false;
    if (e.chain.dragging && e.chain.dragIsAngle && e.chain.orientedPreview)
      refreshAnglePreview(); // cheap: turns the small preview, mid-drag
    else if (e.chain.dragging && !e.chain.dragIsAngle && e.chain.previewBase)
      refreshPreview(); // cheap: small image, mid-drag
    else
      refreshImage(); // full-res: rebuilds e.image
  }

private:
  // A RAW: the settings PV2 applies, from the sliders. Defaults for any other picture.
  pv2::Params pv2Params() const {
    const EditorState &e = state_.editor;
    return e.chain.pv2 ? pv2ParamsFromAdj(e.adjust.values(), *e.chain.pv2) : pv2::Params{};
  }
  // What the PV1 passes run on: for a RAW the linear picture rendered with the current PV2 settings
  // (`reduced`: from its drag preview), else `source` / `previewBase` as they are.
  std::shared_ptr<const Image16> pv2Base(bool reduced) {
    const EditorState &e = state_.editor;
    if (!e.chain.pv2)
      return reduced ? e.chain.previewBase : e.chain.source;
    return e.chain.pv2->render(reduced, pv2Params());
  }

  State &state_;
  Workers &workers_;
  UiController &ui_;
  CropController &crop_;
  PhotoRecord &photo_;

  // The render code's way of saying "the histogram is out of date"; the rebuild
  // is UiController::recomputeIfStale().
  void markHistogramStale() { state_.ui.analysis.histStale = true; }

  // Swaps in the finished full-resolution render: it replaces the stand-in.
  void adoptFullRender(RenderWorker::Result &&r) {
    state_.editor.chain.setImage(std::move(r.image), std::move(r.analysis));
    state_.editor.chain.dropPreview();
    markHistogramStale();
    state_.editor.invalidate();
  }

  // Swaps in every field of a finished geometry rebuild together, so the
  // picture, its document size and the crop selection never show a combination
  // that belonged to two different requests.
  void adoptGeometryBundle(GeometryWorker::Result &&r) {
    EditorState &e = state_.editor;
    GeometryBundle &b = r.bundle;
    e.chain.oriented = std::move(b.oriented);
    e.chain.orientedFor = b.orientedFor;
    e.chain.spotsFor = std::move(b.spotsFor);
    e.chain.lensed = std::move(b.lensed);
    e.chain.lensFor = b.lensFor;
    if (b.pv2) {
      e.chain.pv2 = std::move(b.pv2);
      e.chain.pv2Retouched = std::move(b.pv2Retouched);
      e.chain.rawRetouch = std::move(b.rawRetouch);
    }
    e.chain.orientedPreview = std::move(b.orientedPreview);
    e.chain.rotated = std::move(b.rotated);
    e.chain.rotatedAngle = b.rotatedAngle;
    e.chain.rotatedExpand = b.rotatedExpand;
    e.chain.rotatedPersp = b.rotatedPersp;
    e.chain.source = std::move(b.source);
    e.chain.sourceCrop = b.sourceCrop;
    e.chain.previewBase = std::move(b.previewBase);
    e.chain.setImage(std::move(b.image), std::move(b.analysis));
    e.chain.dropPreview(); // the real thing replaces any stand-in
    e.chain.previewDocW = e.chain.previewDocH = 0.0f;
    crop_.resetSelection(); // the crop UI must match the new source's size
    markHistogramStale();
    ui_.clearStatus(); // the "Applying changes..." message is no longer true
    if (e.photo.colorNoticePending) {
      e.photo.colorNoticePending = false;
      photo_.announceColorTag(); // a freshly opened picture's notice, wiped by the
                          // line above
    }
    e.invalidate();
  }
};
