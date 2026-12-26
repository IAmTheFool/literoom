// app/controller/editor_controller.hpp: the open picture's lifecycle and its edit commands
//
// What is left of the editor once every part with a job of its own has its own class.
// It is the facade the shell and the panes call for:
//
//   opening        adoptDecoded, collectDecodeJob
//   the frame      pump (collects every finished job, autosaves, refreshes what is pending)
//   edits          setAdjustment, sliderMoved, adjustChanged, repaint; rotate / flip /
//                  straighten (applyGeoOp, resetOrientation, setAngle*, setCornerMode);
//                  applyCrop, removeCrop; applySnapshotEntry
//   history        undo, redo, jumpToHistory, historyStepForRow
//
// Every command that changes the picture ends in PictureChain::refreshImage(). The
// rest of what used to live here, each with its own header and its own tests:
//
//   PictureChain     the pixel pipeline: stages, drag preview, render / geometry jobs
//   CropController   the Crop pane's selection tool (applying it stays here: an edit)
//   Viewport         the canvas view: zoom, scroll, Before / After
//   SidecarSession   the saved-edits file
//   PhotoRecord      rating / flag / label, snapshots, Sync Settings, Info
//   PickerTools      Auto Tone and the white-balance picker
//
// Thread model: UI thread only, like `state`.
#pragma once
#include "engine/detail/upright.hpp" // detectLines, solveUpright

#include <cmath> // std::round

#include <cstddef>  // size_t
#include <optional> // std::optional
#include <string>   // std::string
#include <utility>  // std::move

#include "engine/core/geometry.hpp"        // GeoOp, geoStep, Orient, CropRect, snapAngle
#include "engine/io/sidecar.hpp"           // NamedSnapshot
#include "engine/workers/decode_job.hpp"   // DecodeWorker

#include "app/services/lens_profiles.hpp" // lensProfileFor
#include "app/controller/library_controller.hpp" // LibraryController
#include "app/controller/photo_record.hpp"       // PhotoRecord
#include "app/controller/picture_chain.hpp"      // PictureChain
#include "app/controller/sidecar_session.hpp"    // SidecarSession
#include "app/controller/ui_controller.hpp"      // UiController::setStatus, clearStatus
#include "app/controller/viewport.hpp"           // Viewport
#include "app/services/lut_queries.hpp"          // collectLutResolve
#include "app/services/saved_edits.hpp"          // pictureLabel
#include "app/services/workers.hpp"              // Workers
#include "app/shared/crop_geom.hpp"              // cropToPixels, CropPx
#include "app/state/state.hpp"                   // State

class EditorController {
public:
  EditorController(State &state, Workers &workers, LibraryController &library,
                   UiController &ui, Viewport &viewport, SidecarSession &sidecar,
                   PhotoRecord &photo, PictureChain &chain)
      : state_(state), workers_(workers), library_(library), ui_(ui),
        viewport_(viewport), sidecar_(sidecar), photo_(photo), chain_(chain) {}

  // ---------------- Queries ----------------

  bool hasPicture() const { return state_.editor.chain.original != nullptr; }
  bool canUndo() const { return state_.editor.adjust.canUndo(); }
  bool canRedo() const { return state_.editor.adjust.canRedo(); }

  // ---------------- Opening a picture ----------------

  // Swaps a decoded picture into the editor. Also used for a virtual copy of
  // the picture already open (same pixels, no decode). On a failed decode the
  // picture still open is left untouched and the status says what happened.
  void adoptDecoded(DecodeWorker::Result &&r) {
    EditorState &e = state_.editor;
    if (!r.image) {
      ui_.setStatus("Couldn't open " + pictureLabel(r.path) + ": " +
                    (r.error.empty() ? std::string("unsupported or damaged image")
                                     : r.error),
                true);
      library_.cancelOpen(); // stay on the picture still open
      e.invalidate();
      return;
    }
    e.wbPicking = false;           // a new picture: the picker must be armed again
    e.curveTargeting = false;
    e.pointPicking = false;
    e.pointSel = 0;
    e.clone.selected = -1;
    e.lensChoices = LensChoices{};
    e.clone.mode = CloneUi::Mode::Idle;
    ui_.resetForNewPicture(); // selections of the previous picture
    ui_.clearStatus();
    sidecar_.flush(); // the picture being replaced keeps its latest edits
    library_.leaveOpenPicture();   // ...and its filmstrip thumbnail shows them

    // Anything still in flight belongs to the previous picture; its result
    // must never be adopted over the new one.
    workers_.render.invalidate();
    workers_.geometry.invalidate();
    workers_.segment.invalidate();
    e.mask.objPending = {};
    ++e.imageSerial;

    e.chain.original = std::move(r.image); // Image16, whatever the file was
    e.chain.pv2 = std::move(r.pv2);        // a RAW: the linear picture behind it
    e.chain.pv2Retouched = e.chain.pv2;
    e.chain.pv2Raw = e.chain.pv2;
    e.chain.rawRetouch = RawRetouch{};
    e.imagePath = std::move(r.path);
    viewport_.resetZoomForNewPicture(); // every newly opened image starts at 100%
    e.view.scrollX = e.view.scrollY = 0.0f; // centered
    e.adjust.reset();   // no adjustment, crop or rotation applied yet
    e.adjust.setPv2(e.chain.pv2 != nullptr);
    e.adjust.setOriginalSize(e.chain.original->width, e.chain.original->height);
    e.maskSel = -1;
    e.mask.part = 0;
    // This picture's saved edits, if any: loaded BEFORE syncSource so a saved crop /
    // rotation is what gets built, but announced at the end (see below).
    const SidecarLoadResult saved = sidecar_.loadFile();
    library_.followOpenPicture(e.imagePath); // folder, selection, thumbnails
    e.chain.dragging = false;
    e.chain.dragIsAngle = false;
    e.chain.dropImage();    // the old file's pixels: force the synchronous path
    chain_.syncSource(true); // source = original; builds previewBase, resets selection
    chain_.refreshImage();   // builds e.image from e.source
    e.photo.colorNoticePending = true; // a large picture's geometry job would clear
                                 // the notice when it lands
    photo_.announceColorTag();
    // What the sidecar has to say (edits restored, a file ignored, a file that will
    // not be overwritten) outranks the colour notice, so it is said last. The
    // refresh above clears the status and the colour notice replaces it, so saying
    // it earlier would lose it. When the sidecar has nothing to say, the colour
    // notice stays.
    if (sidecar_.announce(saved))
      e.photo.colorNoticePending = false; // nothing may replace it when a geometry job lands
    if (e.chain.pv2)
      e.photo.colorNoticePending = false; // a RAW is developed to sRGB: no file color tag to announce
  }

  // Non-blocking; polled once per frame from pump().
  void collectDecodeJob() {
    if (auto r = workers_.decode.collect())
      adoptDecoded(std::move(*r));
  }

  // ---------------- The per-frame pump ----------------

  // Runs the deferred, expensive part of a slider drag (rebuilding the shown
  // image) exactly once per pending change, and collects every finished
  // background job. Idempotent. Called from pumpFrame(), which main()'s poll
  // handler runs before any canvas is polled, so the histogram never lags a
  // frame behind the picture. pumpFrame() runs it before the prepare stage
  // (prepareFrame), which rebuilds what the painters read. The object segmentation
  // (MaskController::collectSegmentJob, polled just before), the LUT previews
  // (LookController::pollLutPreviews) and ExportController::collectExportJob()
  // are polled by pumpFrame(), not from here.
  void pump() {
    chain_.collectFullRender();  // a finished background render, if any
    chain_.collectGeometryJob(); // a finished background geometry rebuild, if any
    collectDecodeJob();          // a finished background file decode, if any
    photo_.collectSyncJob();     // a finished Sync Settings / batch rating, if any
    if (collectLutResolve(state_, workers_))
      state_.editor.chain.adjustDirty = true; // the LUT's table is in: render with it
    chain_.refreshIfPending(); // the deferred recompute of a drag / an adjustment
    // AFTER the refresh: a refresh clears the status line, and a save that was
    // refused ("Not saved: ...") must still be there when the frame is drawn. The
    // save needs nothing the refresh builds: it reads only the edits.
    sidecar_.autosave(); // a finished change, once the mouse is released
  }

  // ---------------- Slider edits ----------------

  // The Adjust pane's slider setter: records `v` as the new value of `id`
  // (one undo step per drag; see AdjustmentSet::set). Only records it: the
  // recompute is asked for by sliderMoved() and done by pump().
  void setAdjustment(AdjId id, float v) { state_.editor.adjust.set(id, v); }

  // A slider thumb moved (after its setter ran). A slider that only changes a
  // tool setting (`affectsPixels` false: brush size...) just repaints, since an
  // overlay may show it; any other one switches to the preview path and asks
  // for a recompute before the next frame paints. Cheap: it touches no pixels,
  // so it stays fast however often the drag fires.
  void sliderMoved(bool affectsPixels, bool isAngle) {
    if (!affectsPixels) {
      state_.editor.invalidate();
      return;
    }
    chain_.beginDrag(isAngle);
    state_.editor.chain.adjustDirty = true;
  }

  // Asks for a repaint without a recompute (an overlay or handle moved).
  void repaint() { state_.editor.invalidate(); }

  // The edits changed outside a slider drag (a wheel, a toggle): asks for a
  // recompute through the normal, drag-safe path before the next frame paints.
  void adjustChanged() { state_.editor.chain.adjustDirty = true; }

  // ---------------- History ----------------

  void undo() {
    if (!state_.editor.adjust.canUndo())
      return;
    state_.editor.adjust.undo();
    ui_.dropCurveSelections(); // the curves may be different ones now
    chain_.refreshImage();
  }

  void redo() {
    if (!state_.editor.adjust.canRedo())
      return;
    state_.editor.adjust.redo();
    ui_.dropCurveSelections();
    chain_.refreshImage();
  }

  // ---------------- Lens correction ----------------
  // A slider: the picture is rebuilt when it is released (endLensEdit).
  void setLensValue(float LensFix::*field, float v, int key) {
    LensFix f = state_.editor.adjust.lens();
    f.*field = std::round(v);
    state_.editor.adjust.setLens(f, key);
  }
  void endLensEdit() {
    state_.editor.adjust.endLensEdit();
    state_.editor.chain.adjustDirty = true;
  }
  // Reads the camera, lens, focal length and aperture from the picture's EXIF and takes the
  // matching correction from the lens database (loaded the first time).
  void applyLensProfile() {
    EditorState &e = state_.editor;
    if (!e.chain.original || e.chain.dragging)
      return;
    LensFix f = e.adjust.lens();
    std::string error;
    if (!lensProfileFor(vcImageOf(e.imagePath), f.profile, error)) {
      ui_.setStatus(error, true);
      return;
    }
    e.adjust.setLens(f, -1);
    e.chain.adjustDirty = true;
    ui_.setStatus("Lens profile: " + f.profile.name, false);
    e.invalidate();
  }
  // ---- Choosing the lens by hand ----
  void toggleLensList() {
    EditorState &e = state_.editor;
    if (!e.lensChoices.lenses.empty()) {
      e.lensChoices = LensChoices{};
    } else if (e.chain.original) {
      std::string error;
      if (!lensChoicesFor(vcImageOf(e.imagePath), e.lensChoices, error))
        ui_.setStatus(error, true);
    }
    e.invalidate();
  }
  void pageLensList(int step, int perPage) {
    LensChoices &c = state_.editor.lensChoices;
    const int pages = (static_cast<int>(c.lenses.size()) + perPage - 1) / perPage;
    if (pages > 0)
      c.page = (c.page + step + pages) % pages;
    state_.editor.invalidate();
  }
  void chooseLens(size_t index) {
    EditorState &e = state_.editor;
    if (index >= e.lensChoices.lenses.size() || e.chain.dragging)
      return;
    LensFix f = e.adjust.lens();
    std::string error;
    if (!lensProfileFromChoice(e.lensChoices, *e.lensChoices.lenses[index], f.profile, error)) {
      ui_.setStatus(error, true);
      return;
    }
    e.adjust.setLens(f, -1);
    e.lensChoices = LensChoices{};
    e.chain.adjustDirty = true;
    ui_.setStatus("Lens profile: " + f.profile.name, false);
    e.invalidate();
  }
  void removeLensProfile() {
    EditorState &e = state_.editor;
    if (e.chain.dragging)
      return;
    LensFix f = e.adjust.lens();
    f.profile = LensProfile{};
    e.adjust.setLens(f, -1);
    e.chain.adjustDirty = true;
    e.invalidate();
  }
  void resetLens() {
    if (state_.editor.chain.dragging)
      return;
    state_.editor.adjust.setLens(LensFix{}, -1);
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate();
  }

  // ---------------- Transform ----------------
  // A slider drag: previewed like the angle, rebuilt on release.
  void setPerspectiveValue(float Perspective::*field, float v, int key) {
    Perspective p = state_.editor.adjust.perspective();
    p.*field = std::round(v);
    state_.editor.adjust.setPerspective(p, key);
  }
  void endPerspectiveEdit() { state_.editor.adjust.endPerspectiveEdit(); }
  void resetTransform() {
    EditorState &e = state_.editor;
    if (!e.chain.original || e.chain.dragging)
      return;
    e.adjust.setPerspective(Perspective{}, -1);
    e.chain.adjustDirty = true;
    e.invalidate();
  }
  // Finds the lines in the picture and sets Vertical, Horizontal and Angle.
  void applyUpright(UprightMode mode) {
    EditorState &e = state_.editor;
    if (!e.chain.original || !e.chain.oriented || e.chain.dragging || chain_.geometryBusy())
      return;
    const Image16 &img =
        e.chain.orientedPreview ? *e.chain.orientedPreview : *e.chain.oriented;
    const UprightResult r = solveUpright(detectLines(img), img.width, img.height, mode,
                                         e.adjust.perspective());
    if (!r.found) {
      ui_.setStatus("Upright found too few straight lines; use the sliders", true);
      return;
    }
    if (!e.adjust.setUpright(r.persp, snapAngle(r.angle),
                             std::string("Upright: ") + uprightName(mode))) {
      ui_.setStatus("The picture is already upright", false);
      return;
    }
    e.chain.adjustDirty = true;
    e.invalidate();
  }

  // History panel: row r shows step (n - 1 - r), newest at the top and the
  // untouched picture at the bottom. n means "no such step".
  size_t historyStepForRow(size_t r) const {
    const size_t n = state_.editor.adjust.historySize();
    return r < n ? n - 1 - r : n;
  }

  void jumpToHistory(size_t step) {
    if (state_.editor.chain.dragging || step >= state_.editor.adjust.historySize() ||
        step == state_.editor.adjust.historyIndex())
      return;
    state_.editor.adjust.goToHistory(step);
    ui_.dropCurveSelections();
    chain_.refreshImage(); // same follow-up as undo() / redo()
  }

  // ---------------- Rotate / flip / straighten ----------------

  // One undo step. `rotated` is what crops are measured against, so its size is
  // the (W, H) geoStep needs.
  void applyGeoOp(GeoOp op) {
    EditorState &e = state_.editor;
    if (!e.chain.original || !e.chain.rotated || chain_.geometryBusy())
      return;
    Orient o = e.adjust.orient();
    float angle = e.adjust.angle();
    CropRect c = e.adjust.crop();
    int W = e.chain.rotated->width, H = e.chain.rotated->height;
    Perspective persp = e.adjust.perspective();
    geoStep(o, angle, c, W, H, op, &persp);
    e.adjust.setGeometry(o, angle, c, &persp);
    chain_.refreshImage(); // syncSource() rebuilds oriented / rotated / source
  }

  // Undoes every 90-degree turn and flip in one step (the crop follows, staying
  // on the same part of the picture; the straighten angle is kept).
  void resetOrientation() {
    EditorState &e = state_.editor;
    if (!e.chain.original || !e.chain.rotated || chain_.geometryBusy() ||
        e.adjust.orient().identity())
      return;
    Orient o = e.adjust.orient();
    float angle = e.adjust.angle();
    CropRect c = e.adjust.crop();
    int W = e.chain.rotated->width, H = e.chain.rotated->height;
    Perspective persp = e.adjust.perspective();
    if (o.flip)
      geoStep(o, angle, c, W, H, GeoOp::FlipH, &persp); // leaves a pure rotation
    while (o.rot != 0)
      geoStep(o, angle, c, W, H, GeoOp::RotateCCW, &persp);
    e.adjust.setGeometry(o, angle, c, &persp);
    chain_.refreshImage();
  }

  // Slider drag: one undo step per drag. Only records the value; the resample
  // is deferred to pump(), once per frame.
  void setAngleFromSlider(float deg) {
    state_.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/true);
  }

  // A discrete change (nudge button / reset): its own undo step, resampled at
  // full resolution on the next frame.
  void setAngleDiscrete(float deg) {
    if (!state_.editor.chain.original)
      return;
    state_.editor.adjust.setAngle(snapAngle(deg), /*coalesce=*/false);
    state_.editor.chain.adjustDirty = true;
  }

  void nudgeAngle(float delta) {
    setAngleDiscrete(state_.editor.adjust.angle() + delta);
  }

  void setCornerMode(bool expand) {
    if (!state_.editor.chain.original)
      return;
    state_.editor.adjust.setExpand(expand);
    state_.editor.chain.adjustDirty = true;
  }

  // ---------------- Crop: Apply and Remove ----------------
  // The selection (its gestures, the aspect lock, resetting it) is CropController's.
  // Committing it is an edit: one undo step, then the picture is rebuilt, so it
  // stays here, with the other commands that end in refreshImage().

  // Commits the current selection as the crop (one undo step).
  void applyCrop() {
    EditorState &e = state_.editor;
    if (!e.chain.source || chain_.geometryBusy())
      return;
    const std::optional<CropPx> px =
        cropToPixels(e.crop, e.chain.source->width, e.chain.source->height);
    if (!px)
      return; // nothing to crop (under a pixel, or the whole picture)
    // The selection is relative to the already-cropped `source`; the stored
    // crop is relative to the untouched original, so add the existing offset.
    const CropRect base = e.adjust.crop(); // 0,0 when there is no crop yet
    e.adjust.setCrop(CropRect{base.x + px->x, base.y + px->y, px->w, px->h});
    chain_.refreshImage(); // syncSource() rebuilds source + selection
  }

  // Drops the committed crop, restoring the full original (one undo step).
  void removeCrop() {
    if (chain_.geometryBusy() || state_.editor.adjust.crop().empty())
      return;
    state_.editor.adjust.setCrop(CropRect{});
    chain_.refreshImage();
  }

  // ---------------- Restoring a snapshot ----------------
  // The snapshot LIST (adding, deleting, the names) is PhotoRecord's. Restoring one
  // is an edit, so it stays here: one undo step, then the picture is refreshed
  // exactly as after an undo.

  // Puts the picture back as snapshot i describes it: one undo step. Geometry
  // and masks come back too, so the picture is refreshed exactly as after an
  // undo.
  void applySnapshotEntry(size_t i) {
    EditorState &e = state_.editor;
    if (e.chain.dragging || !e.chain.original || i >= e.photo.snapshots.size())
      return;
    state_.ui.snapshots.sel = static_cast<int>(i);
    const NamedSnapshot &s = e.photo.snapshots[i];
    if (!e.adjust.restoreEdits(s.edits, s.name)) {
      ui_.setStatus("Already looks like \"" + s.name + "\"", false);
      e.invalidate();
      return;
    }
    ui_.dropCurveSelections(); // curves and masks may both have changed
    chain_.refreshImage();                 // clears the status...
    ui_.setStatus("Restored snapshot: " + s.name, false); // ...so say it after
  }

private:
  State &state_;
  Workers &workers_;
  LibraryController &library_;
  UiController &ui_;
  Viewport &viewport_; // adoptDecoded resets the zoom through it
  SidecarSession &sidecar_; // adoptDecoded flushes / loads; pump autosaves
  PhotoRecord &photo_;      // adoptDecoded announces the colour tag; pump collects Sync Settings batches
  PictureChain &chain_;     // every edit ends in chain_.refreshImage(); open builds the stages
};