// app/controller/look_controller.hpp: the look of the open picture
//
// What the Tone Curve, Color Mixer, Color Grading and Presets panes change,
// and Copy / Paste Settings: the same data in every case, the adjustment set
// (state.editor.adjust) plus the pane state in state.ui (curve, presets,
// clipboard). The picture itself is EditorController's; this controller only
// asks it to enter and leave the low-resolution drag preview (beginDrag /
// endDrag), exactly as the old free functions did.
//
//   curves    curvePress / curveDrag / curveEnd / curveRightPress, resetCurve,
//             resetAllCurves   (the geometry is app/widgets/curve_geom.hpp)
//   color     setMix, resetColorMix, editGrade / endGradeEdit / endGradeDrag,
//             resetColorGrade
//   presets   refreshPresets, applyPreset, saveCurrentPreset,
//             deleteSelectedPreset, copySettings, pasteSettings
//   LUTs      refreshLuts, pollLutPreviews, applyLutRow, removeLut,
//             setLutAmount, importLutPaths, importLuts   (the rows and the
//             preview bookkeeping are app/runtime/lut_queries.hpp)
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <cstddef>    // size_t
#include <cstdint>    // uint64_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp"                    // openFilesPicker

#include "app/constants/activity.hpp" // kLutsActivity
#include "app/constants/layout.hpp" // kPresetRows
#include "app/constants/pane_sizes.hpp" // kLutRows
#include "app/controller/editor_controller.hpp" // EditorController
#include "app/widgets/curve_geom.hpp"          // curveActiveCurve, curveFromLocal, curveHit
#include "app/runtime/lut_queries.hpp"           // lutPreviewsCurrent,
                                       // dropLutCache, lutReason
#include "app/runtime/saved_edits.hpp"         // pictureLabel
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/state/state.hpp"         // state (state.lut)
#include "app/runtime/workers.hpp"             // workers().lutPreview
#include "engine/color/color_grade.hpp"       // ColorGrade
#include "engine/color/lut3d.hpp"             // LutRef
#include "engine/core/adjustments.hpp"        // AdjId
#include "engine/color/curves.hpp"            // CurvePoint(s), kCurveMaxPoints, curveInsert,
                                       // curveMovePoint, curveRemove, identityCurve
#include "engine/io/file_utils.hpp"           // baseName
#include "engine/io/lut_library.hpp"          // LutEntry, LutResolved, acquireLut, importLutFile,
                                       // listLutEntries, lutDir
#include "engine/workers/lut_preview_worker.hpp" // LutPreviewJob, LutPreviewResult
#include "engine/io/preset.hpp"               // Preset, presetDir, listPresetFiles,
                                       // loadPresetFile, savePresetFile,
                                       // deletePresetFile, sanitizePresetName

class LookController {
public:
  explicit LookController(EditorController &editor) : editor_(editor) {}

  // ---------------- Tone curve (canvas side) ----------------

  void curvePress(float lx, float ly) {
    if (!state.editor.original)
      return;
    CurvePoints pts = curveActiveCurve();
    int hit = curveHit(pts, lx, ly);
    state.ui.curve.grabDx = state.ui.curve.grabDy = 0.0f;
    if (hit >= 0) {
      const CurvePoint m = curveFromLocal(lx, ly);
      state.ui.curve.grabDx = pts[hit].x - m.x;
      state.ui.curve.grabDy = pts[hit].y - m.y;
    } else {
      if (pts.size() >= kCurveMaxPoints)
        return;
      const CurvePoint m = curveFromLocal(lx, ly);
      hit = curveInsert(pts, m.x, m.y);
      if (hit < 0)
        return;
      // coalesce = true: the drag that follows folds into this same undo step.
      state.editor.adjust.setCurve(state.ui.curve.channel, pts, true);
      // One full-resolution recompute for the click itself; the preview path
      // only starts once the point actually moves (see curveDrag), so a plain
      // click can never leave the view stuck on the low-res preview.
      state.editor.adjustDirty = true;
    }
    state.ui.curve.active = hit;
    state.ui.curve.uiDirty = true; // show the selected point
  }

  void curveDrag(float lx, float ly) {
    if (state.ui.curve.active < 0 || !state.editor.original)
      return;
    CurvePoints pts = curveActiveCurve();
    if (state.ui.curve.active >= static_cast<int>(pts.size()))
      return;
    const CurvePoint m = curveFromLocal(lx, ly);
    curveMovePoint(pts, state.ui.curve.active, m.x + state.ui.curve.grabDx,
                   m.y + state.ui.curve.grabDy);
    if (pts == curveActiveCurve())
      return;
    state.editor.adjust.setCurve(state.ui.curve.channel, pts, true);
    editor_.beginDrag(false); // switches recompute+paint to the preview path
    state.editor.adjustDirty = true;
  }

  void curveEnd() {
    state.ui.curve.active = -1;
    state.ui.curve.uiDirty = true;
    state.editor.adjust.endCurveEdit();
    editor_.endDrag(); // leave preview mode: one full-resolution recompute
  }

  void curveRightPress(float lx, float ly) {
    if (!state.editor.original)
      return;
    CurvePoints pts = curveActiveCurve();
    if (curveRemove(pts, curveHit(pts, lx, ly))) {
      state.editor.adjust.setCurve(state.ui.curve.channel, pts, false);
      state.editor.adjustDirty = true;
    }
  }

  // Resets the curve being edited (one undo step).
  void resetCurve() {
    state.ui.curve.active = -1;
    state.editor.adjust.setCurve(state.ui.curve.channel, identityCurve(), false);
    state.ui.curve.uiDirty = true;
    state.editor.adjustDirty = true;
  }

  // Resets all four curves (one undo step).
  void resetAllCurves() {
    state.ui.curve.active = -1;
    state.editor.adjust.resetAllCurves();
    state.ui.curve.uiDirty = true;
    state.editor.adjustDirty = true;
  }

  // ---------------- Color Mixer and Color Grading ----------------

  // Zeroes all 24 mixer sliders (one undo step).
  void resetColorMix() {
    state.editor.adjust.resetMix();
    state.editor.adjustDirty = true;
  }

  // Applies `fn` to a copy of the current grade and commits it (key: see
  // AdjustmentSet::setGrade).
  void editGrade(const std::function<void(ColorGrade &)> &fn, int key) {
    ColorGrade g = state.editor.adjust.grade();
    fn(g);
    state.editor.adjust.setGrade(g, key);
  }

  // A Color Mixer slider's setter: band `band`'s Hue / Saturation / Luminance
  // (`chan`) becomes `v` (one undo step per drag; see AdjustmentSet::setMix).
  void setMix(MixChan chan, size_t band, float v) {
    state.editor.adjust.setMix(chan, band, v);
  }

  // Closes the Color Grading undo step (a slider's drag ended, or a wheel was
  // let go). Does not leave the preview path: that is endGradeDrag / endDrag.
  void endGradeEdit() { state.editor.adjust.endGradeEdit(); }

  // Leaves the low-res drag preview and asks for one full-resolution render.
  void endGradeDrag() {
    endGradeEdit();
    editor_.endDrag();
  }

  // Resets every wheel, Blending and Balance (one undo step).
  void resetColorGrade() {
    state.editor.adjust.setGrade(ColorGrade{}, -1);
    state.editor.adjustDirty = true;
  }

  // ---------------- Presets ----------------
  // A preset is a saved look (sliders, curves, Color Mixer, Color Grading; see
  // engine/io/preset.hpp). They live as small files in presetDir(); the list
  // (state.ui.presets.list) is a cache of what is there, re-read when the pane
  // is opened and after every save or delete (never per frame).

  void refreshPresets(const std::string &select = std::string()) {
    state.ui.presets.list.clear();
    state.ui.presets.sel = -1;
    const std::string dir = presetDir();
    for (const std::string &fn : listPresetFiles(dir)) {
      if (state.ui.presets.list.size() >= kPresetRows)
        break;
      Preset p;
      std::string err;
      if (!loadPresetFile(dir + "/" + fn, &p, &err))
        continue; // a damaged file is skipped, not fatal
      state.ui.presets.list.push_back({p.name, dir + "/" + fn, std::move(p)});
      if (!select.empty() && state.ui.presets.list.back().name == select)
        state.ui.presets.sel =
            static_cast<int>(state.ui.presets.list.size()) - 1;
    }
  }

  // Replaces the look with preset i: one undo step, "Preset: <n>" in History.
  // Crop, rotation and masks are not touched.
  void applyPreset(size_t i) {
    if (state.editor.dragging || !state.editor.original ||
        i >= state.ui.presets.list.size())
      return;
    state.ui.presets.sel = static_cast<int>(i);
    const PresetEntry &e = state.ui.presets.list[i];
    if (!state.editor.adjust.applyPreset(e.preset)) {
      UiController::setStatus("Already looks like \"" + e.name + "\"", false);
      return;
    }
    UiController::dropCurveSelection();  // the preset replaced the curves
    state.editor.adjustDirty = true; // re-render through the normal (drag-safe) path
    state.editor.invalidate();
    UiController::setStatus("Applied preset: " + e.name, false);
  }

  // Saves the current look under the name typed in the field.
  void saveCurrentPreset() {
    if (!state.editor.original)
      return;
    const std::string name = sanitizePresetName(
        state.ui.names.preset ? state.ui.names.preset->text : std::string());
    if (name.empty()) {
      UiController::setStatus("Type a name for the preset first", true);
      return;
    }
    std::string err;
    if (!savePresetFile(presetDir(), state.editor.adjust.currentPreset(name),
                        &err)) {
      UiController::setStatus("Couldn't save preset: " + err, true);
      return;
    }
    refreshPresets(name);
    if (state.ui.names.preset) {
      state.ui.names.preset->text.clear();
      state.ui.names.preset->cursor = 0;
      state.ui.names.preset->scrollOffset = 0.0f;
      state.ui.names.preset->dirty = true;
    }
    UiController::setStatus("Saved preset: " + name, false);
  }

  void deleteSelectedPreset() {
    if (state.ui.presets.sel < 0 ||
        static_cast<size_t>(state.ui.presets.sel) >= state.ui.presets.list.size())
      return;
    const PresetEntry e =
        state.ui.presets.list[static_cast<size_t>(state.ui.presets.sel)];
    if (!deletePresetFile(e.path)) {
      UiController::setStatus("Couldn't delete " + baseName(e.path), true);
      return;
    }
    refreshPresets();
    UiController::setStatus("Deleted preset: " + e.name, false);
  }

  // ---------------- Copy / Paste Settings ----------------
  // Same payload as a preset (the look only), kept in memory instead of a file.

  void copySettings() {
    if (!state.editor.original)
      return;
    state.ui.clipboard.settings =
        state.editor.adjust.currentPreset(std::string());
    state.ui.clipboard.settingsFrom = pictureLabel(state.editor.imagePath);
    UiController::setStatus("Copied settings from " + state.ui.clipboard.settingsFrom, false);
  }

  void pasteSettings() {
    if (state.editor.dragging || !state.editor.original)
      return;
    if (!state.ui.clipboard.settings) {
      UiController::setStatus("Copy settings from a photo first", true);
      return;
    }
    Preset p = *state.ui.clipboard.settings;
    p.name = "Pasted"; // History shows "Preset: Pasted"
    if (!state.editor.adjust.applyPreset(p)) {
      UiController::setStatus("Already has these settings", false);
      return;
    }
    UiController::dropCurveSelection();
    state.editor.adjustDirty = true;
    state.editor.invalidate();
    UiController::setStatus("Pasted settings from " + state.ui.clipboard.settingsFrom, false);
  }

  // ---------------- 3D LUTs ----------------
  // The LUTs pane's actions (the data is lut_queries.hpp: state.lut.rows and friends).

  // Lists the library folder afresh. Rows keep what is known about a file that is
  // still there (its preview, size, warning), and the previews are only made
  // again when the list itself changed.
  void refreshLuts() {
    std::vector<std::string>
        oldPaths; // taken before the rows are moved from below
    for (const LutRow &o : state.lut.rows)
      oldPaths.push_back(o.entry.path);
    std::vector<LutRow> old = std::move(state.lut.rows);
    state.lut.rows.clear();
    for (LutEntry &e : listLutEntries(lutDir())) {
      if (state.lut.rows.size() >= kLutRows)
        break;
      LutRow r;
      r.entry = std::move(e);
      r.paintVersion = ++state.lut.paintCounter;
      for (LutRow &o : old)
        if (o.entry.path == r.entry.path) {
          r = std::move(o); // same file: keep its preview, hash and size (and its
                            // paint version)
          break;
        }
      state.lut.rows.push_back(std::move(r));
    }
    bool same = oldPaths.size() == state.lut.rows.size();
    for (size_t i = 0; same && i < state.lut.rows.size(); ++i)
      same = state.lut.rows[i].entry.path == oldPaths[i];
    state.lut.loaded = true;
    if (!same) { // a file came or went (an import, or one removed by hand): make
                 // the previews again
      workers().lutPreview.cancel();
      state.lut.built.valid = false;
    }
    state.editor.invalidate();
  }

  // The LUT Amount slider's setter. The previews show every LUT at 100 %,
  // whatever the amount is, so moving it keeps them current.
  void setLutAmount(float v) {
    const bool current = lutPreviewsCurrent();
    state.editor.adjust.set(AdjId::LutAmount, v);
    lutPreviewsFollow(current);
  }

  // Once per frame (pumpFrame() calls it right after the editor's pump): takes
  // in the previews the worker has made, and, with the pane open, starts a new batch when the list or the
  // picture's look has changed since the last.
  void pollLutPreviews() {
    for (LutPreviewResult &r : workers().lutPreview.collect()) {
      if (r.serial != state.lut.serial)
        continue; // a batch that was replaced
      for (LutRow &row : state.lut.rows)
        if (row.entry.path == r.path) {
          row.entry.hash = r.hash;
          row.entry.size = r.size;
          row.thumb = std::move(r.thumb);
          row.error = std::move(r.error);
          row.warning = std::move(r.warning);
          row.paintVersion = ++state.lut.paintCounter;
          state.editor.invalidate();
          break;
        }
    }
    if (state.ui.activeActivity != kLutsActivity)
      return;
    if (!state.lut.loaded)
      refreshLuts();
    if (!state.editor.original || !state.editor.source || state.editor.dragging || state.lut.rows.empty())
      return; // no picture: the list is just names
    if (lutPreviewsCurrent())
      return;
    if (state.lut.built.valid && state.lut.built.source != state.editor.source.get())
      for (LutRow &row : state.lut.rows) { // another picture: what is shown is wrong until
                                  // the new previews arrive
        row.thumb.reset();
        row.paintVersion = ++state.lut.paintCounter;
      }
    LutPreviewJob job;
    job.serial = ++state.lut.serial;
    job.base = state.editor.previewBase ? state.editor.previewBase : state.editor.source;
    job.params = state.editor.adjust.buildRenderParams();
    for (const LutRow &row : state.lut.rows)
      job.items.push_back(row.entry);
    workers().lutPreview.submit(std::move(job));
    state.lut.built = LutBuilt{true, state.editor.source.get(), state.editor.adjust.version()};
    state.editor.invalidate();
  }

  // Gives the picture the LUT of list row i: one undo step, "LUT: <name>" in
  // History.
  void applyLutRow(size_t i) {
    if (state.editor.dragging || !state.editor.original || i >= state.lut.rows.size())
      return;
    const LutRow &row = state.lut.rows[i];
    if (!row.error.empty()) {
      UiController::setStatus("Can't use " + row.entry.name + ": " + lutReason(row.error),
                true);
      return;
    }
    // The hash that goes into the edit is the file's own, as the library reads it
    // now.
    const LutResolved res = acquireLut(LutRef{row.entry.name, 0});
    if (!res.lut) {
      UiController::setStatus("Couldn't read the LUT " + row.entry.name, true);
      return;
    }
    const bool current = lutPreviewsCurrent();
    if (!state.editor.adjust.setLut(LutRef{row.entry.name, res.hash})) {
      UiController::setStatus("Already using the LUT " + row.entry.name, false);
      return;
    }
    lutPreviewsFollow(current);
    state.editor.adjustDirty = true; // re-render through the normal (drag-safe) path
    state.editor.invalidate();
    UiController::setStatus("Applied LUT: " + row.entry.name, false);
  }

  // Takes the LUT off the picture (and its amount back to 0): one undo step,
  // "Remove LUT".
  void removeLut() {
    if (state.editor.dragging || !state.editor.original)
      return;
    const bool current = lutPreviewsCurrent();
    if (!state.editor.adjust.setLut(LutRef{}))
      return;
    lutPreviewsFollow(current);
    state.editor.adjustDirty = true;
    state.editor.invalidate();
    UiController::setStatus("Removed the LUT", false);
  }

  // Copies .cube files into the library (see importLutFile) and re-lists it; says
  // what happened in the status bar.
  void importLutPaths(const std::vector<std::string> &files) {
    if (files.empty())
      return;
    size_t ok = 0, bad = 0;
    std::string lastName, firstError, logName;
    for (const std::string &f : files) {
      LutEntry e;
      std::string warning, err;
      if (importLutFile(f, lutDir(), &e, &warning, &err)) {
        ++ok;
        lastName = e.name;
        if (!warning.empty() && logName.empty())
          logName = e.name;
      } else {
        ++bad;
        if (firstError.empty())
          firstError = err;
      }
    }
    dropLutCache();
    refreshLuts();
    if (ok == 0) {
      UiController::setStatus("Couldn't import: " + firstError, true);
      return;
    }
    if (!logName.empty()) // not a refusal: it is imported, it may just look wrong
                          // on this kind of picture
    {
      UiController::setStatus(logName +
                    " may expect camera-log input and look wrong on this picture",
                true);
      return;
    }
    std::string msg = ok == 1 ? "Imported LUT: " + lastName
                              : "Imported " + std::to_string(ok) + " LUTs";
    if (bad > 0)
      msg += " (" + std::to_string(bad) + " skipped: " + firstError + ")";
    UiController::setStatus(msg, bad > 0);
  }

  void importLuts() {
    importLutPaths(openFilesPicker(
        "Import LUTs", {{"3D LUTs", "*.cube"}, {"All Files", "*.*"}}));
  }

private:
  EditorController &editor_;

  // Call after a change made by the LUTs pane itself (`wasCurrent` =
  // lutPreviewsCurrent() just before it): the previews do not depend on it, so
  // they stay current. An unrelated edit made in between keeps them stale.
  void lutPreviewsFollow(bool wasCurrent) {
    if (wasCurrent)
      state.lut.built.version = state.editor.adjust.version();
  }
};