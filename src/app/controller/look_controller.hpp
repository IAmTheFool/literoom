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
//             resetAllCurves   (the geometry is app/curve_geom.hpp)
//   color     resetColorMix, editGrade / endGradeDrag, resetColorGrade
//   presets   refreshPresets, applyPreset, saveCurrentPreset,
//             deleteSelectedPreset, copySettings, pasteSettings
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <cstddef>    // size_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "app/constants.hpp"           // kPresetRows
#include "app/controller/editor_controller.hpp" // EditorController
#include "app/curve_geom.hpp"          // curveActiveCurve, curveFromLocal, curveHit
#include "app/saved_edits.hpp"         // pictureLabel
#include "app/state/state.hpp"         // state, setStatus
#include "color/color_grade.hpp"       // ColorGrade
#include "color/curves.hpp"            // CurvePoint(s), kCurveMaxPoints, curveInsert,
                                       // curveMovePoint, curveRemove, identityCurve
#include "io/file_utils.hpp"           // baseName
#include "io/preset.hpp"               // Preset, presetDir, listPresetFiles,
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
      state.editor.markAdjustDirty();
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
    state.editor.markAdjustDirty();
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
      state.editor.markAdjustDirty();
    }
  }

  // Resets the curve being edited (one undo step).
  void resetCurve() {
    state.ui.curve.active = -1;
    state.editor.adjust.setCurve(state.ui.curve.channel, identityCurve(), false);
    state.ui.curve.uiDirty = true;
    state.editor.markAdjustDirty();
  }

  // Resets all four curves (one undo step).
  void resetAllCurves() {
    state.ui.curve.active = -1;
    state.editor.adjust.resetAllCurves();
    state.ui.curve.uiDirty = true;
    state.editor.markAdjustDirty();
  }

  // ---------------- Color Mixer and Color Grading ----------------

  // Zeroes all 24 mixer sliders (one undo step).
  void resetColorMix() {
    state.editor.adjust.resetMix();
    state.editor.markAdjustDirty();
  }

  // Applies `fn` to a copy of the current grade and commits it (key: see
  // AdjustmentSet::setGrade).
  void editGrade(const std::function<void(ColorGrade &)> &fn, int key) {
    ColorGrade g = state.editor.adjust.grade();
    fn(g);
    state.editor.adjust.setGrade(g, key);
  }

  // Leaves the low-res drag preview and asks for one full-resolution render.
  void endGradeDrag() {
    state.editor.adjust.endGradeEdit();
    editor_.endDrag();
  }

  // Resets every wheel, Blending and Balance (one undo step).
  void resetColorGrade() {
    state.editor.adjust.setGrade(ColorGrade{}, -1);
    state.editor.markAdjustDirty();
  }

  // ---------------- Presets ----------------
  // A preset is a saved look (sliders, curves, Color Mixer, Color Grading; see
  // io/preset.hpp). They live as small files in presetDir(); the list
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
      setStatus("Already looks like \"" + e.name + "\"", false);
      return;
    }
    state.ui.dropCurveSelection();  // the preset replaced the curves
    state.editor.markAdjustDirty(); // re-render through the normal (drag-safe) path
    state.editor.markDirty();
    setStatus("Applied preset: " + e.name, false);
  }

  // Saves the current look under the name typed in the field.
  void saveCurrentPreset() {
    if (!state.editor.original)
      return;
    const std::string name = sanitizePresetName(
        state.ui.names.preset ? state.ui.names.preset->text : std::string());
    if (name.empty()) {
      setStatus("Type a name for the preset first", true);
      return;
    }
    std::string err;
    if (!savePresetFile(presetDir(), state.editor.adjust.currentPreset(name),
                        &err)) {
      setStatus("Couldn't save preset: " + err, true);
      return;
    }
    refreshPresets(name);
    if (state.ui.names.preset) {
      state.ui.names.preset->text.clear();
      state.ui.names.preset->cursor = 0;
      state.ui.names.preset->scrollOffset = 0.0f;
      state.ui.names.preset->dirty = true;
    }
    setStatus("Saved preset: " + name, false);
  }

  void deleteSelectedPreset() {
    if (state.ui.presets.sel < 0 ||
        static_cast<size_t>(state.ui.presets.sel) >= state.ui.presets.list.size())
      return;
    const PresetEntry e =
        state.ui.presets.list[static_cast<size_t>(state.ui.presets.sel)];
    if (!deletePresetFile(e.path)) {
      setStatus("Couldn't delete " + baseName(e.path), true);
      return;
    }
    refreshPresets();
    setStatus("Deleted preset: " + e.name, false);
  }

  // ---------------- Copy / Paste Settings ----------------
  // Same payload as a preset (the look only), kept in memory instead of a file.

  void copySettings() {
    if (!state.editor.original)
      return;
    state.ui.clipboard.settings =
        state.editor.adjust.currentPreset(std::string());
    state.ui.clipboard.settingsFrom = pictureLabel(state.editor.imagePath);
    setStatus("Copied settings from " + state.ui.clipboard.settingsFrom, false);
  }

  void pasteSettings() {
    if (state.editor.dragging || !state.editor.original)
      return;
    if (!state.ui.clipboard.settings) {
      setStatus("Copy settings from a photo first", true);
      return;
    }
    Preset p = *state.ui.clipboard.settings;
    p.name = "Pasted"; // History shows "Preset: Pasted"
    if (!state.editor.adjust.applyPreset(p)) {
      setStatus("Already has these settings", false);
      return;
    }
    state.ui.dropCurveSelection();
    state.editor.markAdjustDirty();
    state.editor.markDirty();
    setStatus("Pasted settings from " + state.ui.clipboard.settingsFrom, false);
  }

private:
  EditorController &editor_;
};
