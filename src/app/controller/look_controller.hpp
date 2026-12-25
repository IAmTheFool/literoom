// app/controller/look_controller.hpp: the look of the open picture
//
// What the Tone Curve, Color Mixer, Color Grading and Presets panes change,
// and Copy / Paste Settings: the same data in every case, the adjustment set
// (state.editor.adjust) plus the pane state in state.ui (curve, presets,
// clipboard). The picture itself is PictureChain's; this controller only
// asks it to enter and leave the low-resolution drag preview (beginDrag /
// endDrag).
//
//   curves    curvePress / curveDrag / curveEnd / curveRightPress, resetCurve,
//             resetAllCurves   (the geometry is app/shared/curve_geom.hpp)
//   color     setMix, resetColorMix, editGrade / endGradeEdit / endGradeDrag,
//             resetColorGrade
//   presets   refreshPresets, applyPreset, saveCurrentPreset,
//             deleteSelectedPreset, copySettings, pasteSettings
//   LUTs      refreshLuts, pollLutPreviews, applyLutRow, removeLut,
//             setLutAmount, importLutPaths, importLuts   (the rows and the
//             preview bookkeeping are app/services/lut_queries.hpp)
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm>  // std::clamp, std::min, std::max
#include <cmath>      // std::round, std::fabs
#include <cstddef>    // size_t
#include <cstdint>    // uint64_t
#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "app/constants/activity.hpp" // kCurveActivity, kLutsActivity
#include "app/constants/layout.hpp" // kPresetRows
#include "app/constants/pane_sizes.hpp" // kLutRows
#include "app/controller/picture_chain.hpp"      // PictureChain
#include "app/shared/curve_geom.hpp"           // curveActiveCurve, curveFromLocal, curveHit
#include "app/services/lut_queries.hpp"           // lutPreviewsCurrent,
                                       // dropLutCache, lutReason
#include "app/services/saved_edits.hpp"         // pictureLabel
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/platform/dialogs.hpp"       // Dialogs
#include "app/state/state.hpp"         // State (state.lut)
#include "app/services/workers.hpp"             // Workers (.lutPreview)
#include "engine/color/color_grade.hpp"       // ColorGrade
#include "engine/color/luma.hpp"              // luma::y709
#include "engine/color/tone_table.hpp"        // ToneTable, toneTableFromValues
#include "engine/render/pv2_adjust.hpp"       // Pv2Source, pv2ParamsFromAdj
#include "engine/color/lut3d.hpp"             // LutRef
#include "engine/core/adjustments.hpp"        // AdjId
#include "engine/color/curves.hpp"            // CurvePoint(s), kCurveMaxPoints, curveInsert,
                                       // curveMovePoint, curveRemove, identityCurve
#include "engine/io/file_utils.hpp"           // baseName
#include "engine/io/lut_library.hpp"          // LutEntry, LutResolved, acquireLut, importLutFile,
                                       // listLutEntries, lutDir
#include "engine/workers/lut_preview_worker.hpp" // LutPreviewJob, LutPreviewResult
#include "app/services/display_color.hpp"         // displayOutput
#include "engine/io/preset.hpp"               // Preset, presetDir, listPresetFiles,
                                       // loadPresetFile, savePresetFile,
                                       // deletePresetFile, sanitizePresetName

class LookController {
public:
  LookController(State &state, Workers &workers, PictureChain &chain,
                 UiController &ui, Dialogs &dialogs)
      : state_(state), workers_(workers), chain_(chain), ui_(ui),
        dialogs_(dialogs) {}

  // ---------------- Tone curve (canvas side) ----------------

  void curvePress(float lx, float ly) {
    if (!state_.editor.chain.original || state_.ui.curve.parametric)
      return; // the parametric curve is moved by its sliders, not on the plot
    CurvePoints pts = curveActiveCurve(state_);
    int hit = curveHit(pts, lx, ly);
    state_.ui.curve.grabDx = state_.ui.curve.grabDy = 0.0f;
    if (hit >= 0) {
      const CurvePoint m = curveFromLocal(lx, ly);
      state_.ui.curve.grabDx = pts[hit].x - m.x;
      state_.ui.curve.grabDy = pts[hit].y - m.y;
    } else {
      if (pts.size() >= kCurveMaxPoints)
        return;
      const CurvePoint m = curveFromLocal(lx, ly);
      hit = curveInsert(pts, m.x, m.y);
      if (hit < 0)
        return;
      // coalesce = true: the drag that follows folds into this same undo step.
      state_.editor.adjust.setCurve(state_.ui.curve.channel, pts, true);
      // One full-resolution recompute for the click itself; the preview path
      // only starts once the point actually moves (see curveDrag), so a plain
      // click can never leave the view stuck on the low-res preview.
      state_.editor.chain.adjustDirty = true;
    }
    state_.ui.curve.active = hit;
    state_.ui.curve.uiDirty = true; // show the selected point
  }

  void curveDrag(float lx, float ly) {
    if (state_.ui.curve.active < 0 || !state_.editor.chain.original)
      return;
    CurvePoints pts = curveActiveCurve(state_);
    if (state_.ui.curve.active >= static_cast<int>(pts.size()))
      return;
    const CurvePoint m = curveFromLocal(lx, ly);
    curveMovePoint(pts, state_.ui.curve.active, m.x + state_.ui.curve.grabDx,
                   m.y + state_.ui.curve.grabDy);
    if (pts == curveActiveCurve(state_))
      return;
    state_.editor.adjust.setCurve(state_.ui.curve.channel, pts, true);
    chain_.beginDrag(false); // switches recompute+paint to the preview path
    state_.editor.chain.adjustDirty = true;
  }

  void curveEnd() {
    state_.ui.curve.active = -1;
    state_.ui.curve.uiDirty = true;
    state_.editor.adjust.endCurveEdit();
    chain_.endDrag(); // leave preview mode: one full-resolution recompute
  }

  void curveRightPress(float lx, float ly) {
    if (!state_.editor.chain.original || state_.ui.curve.parametric)
      return;
    CurvePoints pts = curveActiveCurve(state_);
    if (curveRemove(pts, curveHit(pts, lx, ly))) {
      state_.editor.adjust.setCurve(state_.ui.curve.channel, pts, false);
      state_.editor.chain.adjustDirty = true;
    }
  }

  // Resets the curve being edited (one undo step).
  void resetCurve() {
    state_.ui.curve.active = -1;
    if (state_.ui.curve.parametric)
      state_.editor.adjust.setParametric(ParamCurve{}, -1);
    else
      state_.editor.adjust.setCurve(state_.ui.curve.channel, identityCurve(), false);
    state_.ui.curve.uiDirty = true;
    state_.editor.chain.adjustDirty = true;
  }

  // Resets all four curves (one undo step).
  void resetAllCurves() {
    state_.ui.curve.active = -1;
    state_.editor.adjust.resetAllCurves();
    state_.ui.curve.uiDirty = true;
    state_.editor.chain.adjustDirty = true;
  }

  // ---------------- Parametric curve ----------------

  // A region slider (0..3) or a split slider (4..6) moved to `v`. A drag is one undo step
  // (closed by endParametricEdit).
  void setParametric(int key, float v) {
    ParamCurve p = state_.editor.adjust.parametric();
    const size_t k = static_cast<size_t>(key);
    if (k < kParamRegions) {
      p.amount[k] = std::round(v);
    } else {
      const size_t i = k - kParamRegions;
      // A split stops at its neighbors; it never pushes them along.
      const float lo = i == 0 ? kParamSplitMin : p.split[i - 1] + kParamSplitGap;
      const float hi = i + 1 == p.split.size() ? kParamSplitMax : p.split[i + 1] - kParamSplitGap;
      p.split[i] = std::clamp(std::round(v), lo, hi);
    }
    state_.editor.adjust.setParametric(p, key);
    state_.ui.curve.uiDirty = true;
  }
  void endParametricEdit() { state_.editor.adjust.endCurveEdit(); }

  // ---------------- Targeted adjustment (drag on the picture) ----------------
  // Press on a tone in the picture, drag up to brighten it or down to darken it. In Point mode this
  // moves the edited channel's curve at that tone; in Parametric mode, the slider of the region the
  // tone falls in. A click without a drag changes nothing.

  // Curve units (point mode) or slider units (parametric) per screen px of vertical drag.
  static constexpr float kTargetGain = 0.5f;
  // A point this close to the tone (in input levels) is moved instead of adding another.
  static constexpr float kTargetSnap = 8.0f;

  // True while armed and still sensible; disarms itself otherwise (like the WB picker).
  bool curveTargetActive() {
    EditorState &e = state_.editor;
    if (!e.curveTargeting)
      return false;
    if (state_.ui.activeActivity != kCurveActivity || !e.chain.image ||
        e.view.compare != CompareMode::Off) {
      e.curveTargeting = false;
      return false;
    }
    return true;
  }

  void toggleCurveTarget() {
    EditorState &e = state_.editor;
    if (e.chain.dragging)
      return;
    if (e.curveTargeting) {
      cancelCurveTarget();
      return;
    }
    if (!e.chain.image)
      return;
    if (e.view.compare != CompareMode::Off) {
      ui_.setStatus("Leave Before / After to adjust the curve on the picture", true);
      return;
    }
    e.curveTargeting = true;
    ui_.setStatus("Drag up or down on the picture to adjust that tone (Esc cancels)", false);
    e.invalidate();
  }

  void cancelCurveTarget() {
    EditorState &e = state_.editor;
    if (!e.curveTargeting)
      return;
    e.curveTargeting = false;
    ui_.clearStatus();
    e.invalidate();
  }

  // The level that ENTERS the curve being targeted at canvas point (lx, ly): the picture through
  // the Tone sliders and whatever curves run before that one. Luminance for the parametric and
  // master curves, the channel's own value for R / G / B. False outside the picture.
  bool curveSampleLevel(float lx, float ly, float &level) const {
    const EditorState &e = state_.editor;
    const float docW = e.docWidth(), docH = e.docHeight();
    if (docW <= 0.0f || docH <= 0.0f || e.view.zoom <= 0.0f)
      return false;
    const float fx = lx / e.view.zoom / docW, fy = ly / e.view.zoom / docH;
    if (!(fx >= 0.0f && fy >= 0.0f && fx < 1.0f && fy < 1.0f))
      return false;
    // A RAW is developed with the current settings first: its Tone sliders live in PV2.
    std::shared_ptr<const Image16> src = e.chain.source;
    if (e.chain.pv2)
      src = e.chain.pv2->render(true, pv2ParamsFromAdj(e.adjust.values(), *e.chain.pv2));
    if (!src || src->width <= 0 || src->height <= 0)
      return false;
    const int cx = std::min(static_cast<int>(fx * src->width), src->width - 1);
    const int cy = std::min(static_cast<int>(fy * src->height), src->height - 1);

    const bool param = state_.ui.curve.parametric;
    const CurveChannel ch = state_.ui.curve.channel;
    const bool single = !param && ch != CurveChannel::Master;
    const ParamCurve &pc = e.adjust.parametric();
    const CurvePoints paramPts = paramCurvePoints(pc);
    const ToneTable before = toneTableFromValues(
        e.adjust.pv1Values(), single ? &e.adjust.curve(CurveChannel::Master) : nullptr, nullptr,
        !param && !pc.flat() ? &paramPts : nullptr);

    double sum[3] = {0, 0, 0};
    int count = 0;
    constexpr int kRadius = 2; // a 5 x 5 patch, so one noisy pixel cannot decide
    for (int y = std::max(0, cy - kRadius); y <= std::min(src->height - 1, cy + kRadius); ++y)
      for (int x = std::max(0, cx - kRadius); x <= std::min(src->width - 1, cx + kRadius); ++x) {
        const uint16_t *p = src->pixels.data() + (static_cast<size_t>(y) * src->width + x) * 4;
        if (p[3] == 0)
          continue;
        for (int c = 0; c < 3; ++c)
          sum[c] += before.at(static_cast<float>(p[c]) / 257.0f);
        ++count;
      }
    if (count == 0)
      return false;
    for (double &v : sum)
      v /= count;
    level = single ? static_cast<float>(sum[static_cast<int>(ch) - 1])
                   : luma::y709(static_cast<float>(sum[0]), static_cast<float>(sum[1]),
                                static_cast<float>(sum[2]));
    return true;
  }

  void curveTargetPress(float lx, float ly) {
    if (!curveTargetActive() || state_.editor.chain.dragging)
      return;
    if (chain_.geometryBusy()) {
      ui_.setStatus("Wait for the changes to finish applying", true);
      return;
    }
    auto &t = state_.ui.curve.target;
    t = {};
    if (!curveSampleLevel(lx, ly, t.level))
      return;
    t.down = true;
    t.startY = ly;
    if (state_.ui.curve.parametric) {
      const ParamCurve &p = state_.editor.adjust.parametric();
      t.region = static_cast<int>(paramRegionAt(p, t.level));
      t.startValue = p.amount[static_cast<size_t>(t.region)];
    }
  }

  void curveTargetDrag(float, float ly) {
    auto &t = state_.ui.curve.target;
    if (!t.down || !state_.editor.chain.original)
      return;
    const float delta = (t.startY - ly) * kTargetGain;
    if (state_.ui.curve.parametric) {
      const float before = state_.editor.adjust.parametric().amount[static_cast<size_t>(t.region)];
      const float next = std::round(std::clamp(t.startValue + delta, -100.0f, 100.0f));
      if (next == before)
        return;
      setParametric(t.region, next);
      ui_.setStatus(std::string(paramRegionName(static_cast<size_t>(t.region))) + " " +
                        (next > 0 ? "+" : "") + std::to_string(static_cast<int>(next)),
                    false);
    } else {
      if (delta == 0.0f && t.point < 0)
        return;
      CurvePoints pts = curveActiveCurve(state_);
      if (t.point < 0 && !grabTargetPoint(pts))
        return;
      if (t.point >= static_cast<int>(pts.size()))
        return;
      curveMovePoint(pts, t.point, pts[static_cast<size_t>(t.point)].x, t.startValue + delta);
      state_.ui.curve.active = t.point;
      state_.ui.curve.uiDirty = true;
      if (pts == curveActiveCurve(state_))
        return;
      state_.editor.adjust.setCurve(state_.ui.curve.channel, pts, true);
    }
    chain_.beginDrag(false);
    state_.editor.chain.adjustDirty = true;
  }

  void curveTargetRelease() {
    if (!state_.ui.curve.target.down)
      return;
    state_.ui.curve.target = {};
    state_.ui.curve.active = -1;
    state_.ui.curve.uiDirty = true;
    state_.editor.adjust.endCurveEdit();
    chain_.endDrag();
  }

  // ---------------- Color Mixer and Color Grading ----------------

  // Zeroes all 24 mixer sliders (one undo step).
  void resetColorMix() {
    state_.editor.adjust.resetMix();
    state_.editor.chain.adjustDirty = true;
  }

  // ---------------- Point Color ----------------
  // Changes one field of the selected color (one undo step per slider drag).
  void editPoint(float PointColor::*field, float v, int fieldKey) {
    EditorState &e = state_.editor;
    const int i = e.pointSelected();
    if (i < 0)
      return;
    PointColorList list = e.adjust.pointColors();
    list[static_cast<size_t>(i)].*field = std::round(v);
    e.adjust.setPointColors(list, i * 4 + fieldKey);
    e.chain.adjustDirty = true;
  }
  void endPointEdit() { state_.editor.adjust.endPointEdit(); }
  void selectPoint(int i) {
    state_.editor.pointSel = i;
    state_.editor.invalidate();
  }
  void deleteSelectedPoint() {
    EditorState &e = state_.editor;
    const int i = e.pointSelected();
    if (i < 0 || e.chain.dragging)
      return;
    PointColorList list = e.adjust.pointColors();
    list.erase(list.begin() + i);
    e.adjust.setPointColors(list, -1);
    e.pointSel = i > 0 ? i - 1 : 0;
    e.chain.adjustDirty = true;
  }
  void resetPointColors() {
    if (state_.editor.chain.dragging)
      return;
    state_.editor.adjust.setPointColors({}, -1);
    state_.editor.chain.adjustDirty = true;
  }

  // Applies `fn` to a copy of the current grade and commits it (key: see
  // AdjustmentSet::setGrade).
  void editGrade(const std::function<void(ColorGrade &)> &fn, int key) {
    ColorGrade g = state_.editor.adjust.grade();
    fn(g);
    state_.editor.adjust.setGrade(g, key);
  }

  // A Color Mixer slider's setter: band `band`'s Hue / Saturation / Luminance
  // (`chan`) becomes `v` (one undo step per drag; see AdjustmentSet::setMix).
  void setMix(MixChan chan, size_t band, float v) {
    state_.editor.adjust.setMix(chan, band, v);
  }

  // Closes the Color Grading undo step (a slider's drag ended, or a wheel was
  // let go). Does not leave the preview path: that is endGradeDrag / endDrag.
  void endGradeEdit() { state_.editor.adjust.endGradeEdit(); }

  // Leaves the low-res drag preview and asks for one full-resolution render.
  void endGradeDrag() {
    endGradeEdit();
    chain_.endDrag();
  }

  // Resets every wheel, Blending and Balance (one undo step).
  void resetColorGrade() {
    state_.editor.adjust.setGrade(ColorGrade{}, -1);
    state_.editor.chain.adjustDirty = true;
  }

  // ---------------- Presets ----------------
  // A preset is a saved look (sliders, curves, Color Mixer, Color Grading; see
  // engine/io/preset.hpp). They live as small files in presetDir(); the list
  // (state.ui.presets.list) is a cache of what is there, re-read when the pane
  // is opened and after every save or delete (never per frame).

  void refreshPresets(const std::string &select = std::string()) {
    state_.ui.presets.list.clear();
    state_.ui.presets.sel = -1;
    const std::string dir = presetDir();
    for (const std::string &fn : listPresetFiles(dir)) {
      if (state_.ui.presets.list.size() >= kPresetRows)
        break;
      Preset p;
      std::string err;
      if (!loadPresetFile(dir + "/" + fn, &p, &err))
        continue; // a damaged file is skipped, not fatal
      state_.ui.presets.list.push_back({p.name, dir + "/" + fn, std::move(p)});
      if (!select.empty() && state_.ui.presets.list.back().name == select)
        state_.ui.presets.sel =
            static_cast<int>(state_.ui.presets.list.size()) - 1;
    }
  }

  // Replaces the look with preset i: one undo step, "Preset: <n>" in History.
  // Crop, rotation and masks are not touched.
  void applyPreset(size_t i) {
    if (state_.editor.chain.dragging || !state_.editor.chain.original ||
        i >= state_.ui.presets.list.size())
      return;
    state_.ui.presets.sel = static_cast<int>(i);
    const PresetEntry &e = state_.ui.presets.list[i];
    if (!state_.editor.adjust.applyPreset(e.preset)) {
      ui_.setStatus("Already looks like \"" + e.name + "\"", false);
      return;
    }
    ui_.dropCurveSelection();  // the preset replaced the curves
    state_.editor.chain.adjustDirty = true; // re-render through the normal (drag-safe) path
    state_.editor.invalidate();
    ui_.setStatus("Applied preset: " + e.name, false);
  }

  // Saves the current look under the name typed in the field.
  void saveCurrentPreset() {
    if (!state_.editor.chain.original)
      return;
    const std::string name = sanitizePresetName(
        state_.ui.names.preset ? state_.ui.names.preset->text : std::string());
    if (name.empty()) {
      ui_.setStatus("Type a name for the preset first", true);
      return;
    }
    std::string err;
    if (!savePresetFile(presetDir(), state_.editor.adjust.currentPreset(name),
                        &err)) {
      ui_.setStatus("Couldn't save preset: " + err, true);
      return;
    }
    refreshPresets(name);
    if (state_.ui.names.preset) {
      state_.ui.names.preset->text.clear();
      state_.ui.names.preset->cursor = 0;
      state_.ui.names.preset->scrollOffset = 0.0f;
      state_.ui.names.preset->dirty = true;
    }
    ui_.setStatus("Saved preset: " + name, false);
  }

  void deleteSelectedPreset() {
    if (state_.ui.presets.sel < 0 ||
        static_cast<size_t>(state_.ui.presets.sel) >= state_.ui.presets.list.size())
      return;
    const PresetEntry e =
        state_.ui.presets.list[static_cast<size_t>(state_.ui.presets.sel)];
    if (!deletePresetFile(e.path)) {
      ui_.setStatus("Couldn't delete " + baseName(e.path), true);
      return;
    }
    refreshPresets();
    ui_.setStatus("Deleted preset: " + e.name, false);
  }

  // ---------------- Copy / Paste Settings ----------------
  // Same payload as a preset (the look only), kept in memory instead of a file.

  void copySettings() {
    if (!state_.editor.chain.original)
      return;
    state_.ui.clipboard.settings =
        state_.editor.adjust.currentPreset(std::string());
    state_.ui.clipboard.settingsFrom = pictureLabel(state_.editor.imagePath);
    ui_.setStatus("Copied settings from " + state_.ui.clipboard.settingsFrom, false);
  }

  void pasteSettings() {
    if (state_.editor.chain.dragging || !state_.editor.chain.original)
      return;
    if (!state_.ui.clipboard.settings) {
      ui_.setStatus("Copy settings from a photo first", true);
      return;
    }
    Preset p = *state_.ui.clipboard.settings;
    p.name = "Pasted"; // History shows "Preset: Pasted"
    if (!state_.editor.adjust.applyPreset(p)) {
      ui_.setStatus("Already has these settings", false);
      return;
    }
    ui_.dropCurveSelection();
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate();
    ui_.setStatus("Pasted settings from " + state_.ui.clipboard.settingsFrom, false);
  }

  // ---------------- 3D LUTs ----------------
  // The LUTs pane's actions (the data is lut_queries.hpp: state.lut.rows and friends).

  // Lists the library folder afresh. Rows keep what is known about a file that is
  // still there (its preview, size, warning), and the previews are only made
  // again when the list itself changed.
  void refreshLuts() {
    std::vector<std::string>
        oldPaths; // taken before the rows are moved from below
    for (const LutRow &o : state_.lut.rows)
      oldPaths.push_back(o.entry.path);
    std::vector<LutRow> old = std::move(state_.lut.rows);
    state_.lut.rows.clear();
    for (LutEntry &e : listLutEntries(lutDir())) {
      if (state_.lut.rows.size() >= kLutRows)
        break;
      LutRow r;
      r.entry = std::move(e);
      r.paintVersion = ++state_.lut.paintCounter;
      for (LutRow &o : old)
        if (o.entry.path == r.entry.path) {
          r = std::move(o); // same file: keep its preview, hash and size (and its
                            // paint version)
          break;
        }
      state_.lut.rows.push_back(std::move(r));
    }
    bool same = oldPaths.size() == state_.lut.rows.size();
    for (size_t i = 0; same && i < state_.lut.rows.size(); ++i)
      same = state_.lut.rows[i].entry.path == oldPaths[i];
    state_.lut.loaded = true;
    if (!same) { // a file came or went (an import, or one removed by hand): make
                 // the previews again
      workers_.lutPreview.cancel();
      state_.lut.built.valid = false;
    }
    state_.editor.invalidate();
  }

  // The LUT Amount slider's setter. The previews show every LUT at 100 %,
  // whatever the amount is, so moving it keeps them current.
  void setLutAmount(float v) {
    const bool current = lutPreviewsCurrent(state_);
    state_.editor.adjust.set(AdjId::LutAmount, v);
    lutPreviewsFollow(current);
  }

  // Once per frame (pumpFrame() calls it right after the editor's pump): takes
  // in the previews the worker has made, and, with the pane open, starts a new batch when the list or the
  // picture's look has changed since the last.
  void pollLutPreviews() {
    for (LutPreviewResult &r : workers_.lutPreview.collect()) {
      if (r.serial != state_.lut.serial)
        continue; // a batch that was replaced
      for (LutRow &row : state_.lut.rows)
        if (row.entry.path == r.path) {
          row.entry.hash = r.hash;
          row.entry.size = r.size;
          row.thumb = std::move(r.thumb);
          row.error = std::move(r.error);
          row.warning = std::move(r.warning);
          row.paintVersion = ++state_.lut.paintCounter;
          state_.editor.invalidate();
          break;
        }
    }
    if (state_.ui.activeActivity != kLutsActivity)
      return;
    if (!state_.lut.loaded)
      refreshLuts();
    if (!state_.editor.chain.original || !state_.editor.chain.source || state_.editor.chain.dragging || state_.lut.rows.empty())
      return; // no picture: the list is just names
    // First, so a changed "Interpret as" has rebuilt the conversion (and moved
    // display.builds) before the previews are judged current.
    OutputTransform output = displayOutput(state_.editor);
    if (lutPreviewsCurrent(state_))
      return;
    if (state_.lut.built.valid && state_.lut.built.source != state_.editor.chain.source.get())
      for (LutRow &row : state_.lut.rows) { // another picture: what is shown is wrong until
                                  // the new previews arrive
        row.thumb.reset();
        row.paintVersion = ++state_.lut.paintCounter;
      }
    LutPreviewJob job;
    job.serial = ++state_.lut.serial;
    job.base = state_.editor.chain.previewBase ? state_.editor.chain.previewBase : state_.editor.chain.source;
    // No table: every row's preview brings its own (lutPreviewParams replaces the LUT).
    job.params = state_.editor.adjust.buildRenderParams(nullptr, lutSpaceOf(state_.editor));
    job.output = std::move(output); // shown beside the picture: the same colors as the canvas
    for (const LutRow &row : state_.lut.rows)
      job.items.push_back(row.entry);
    workers_.lutPreview.submit(std::move(job));
    state_.lut.built = LutBuilt{true, state_.editor.chain.source.get(), state_.editor.adjust.version(),
                                state_.editor.display.builds};
    state_.editor.invalidate();
  }

  // Gives the picture the LUT of list row i: one undo step, "LUT: <name>" in
  // History.
  void applyLutRow(size_t i) {
    if (state_.editor.chain.dragging || !state_.editor.chain.original || i >= state_.lut.rows.size())
      return;
    const LutRow &row = state_.lut.rows[i];
    if (!row.error.empty()) {
      ui_.setStatus("Can't use " + row.entry.name + ": " + lutReason(row.error),
                true);
      return;
    }
    // The hash that goes into the edit is the file's own, which the row's preview worker
    // computed when it read the file (the UI thread reads no LUT). No hash yet means
    // that preview has not come back, so there is nothing to apply for a moment.
    if (row.entry.hash == 0) {
      ui_.setStatus("The LUT " + row.entry.name + " is still loading, try again in a moment",
                false);
      return;
    }
    const bool current = lutPreviewsCurrent(state_);
    if (!state_.editor.adjust.setLut(LutRef{row.entry.name, row.entry.hash})) {
      ui_.setStatus("Already using the LUT " + row.entry.name, false);
      return;
    }
    lutPreviewsFollow(current);
    state_.editor.chain.adjustDirty = true; // re-render through the normal (drag-safe) path
    state_.editor.invalidate();
    ui_.setStatus("Applied LUT: " + row.entry.name, false);
  }

  // Takes the LUT off the picture (and its amount back to 0): one undo step,
  // "Remove LUT".
  void removeLut() {
    if (state_.editor.chain.dragging || !state_.editor.chain.original)
      return;
    const bool current = lutPreviewsCurrent(state_);
    if (!state_.editor.adjust.setLut(LutRef{}))
      return;
    lutPreviewsFollow(current);
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate();
    ui_.setStatus("Removed the LUT", false);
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
    dropLutCache(state_);
    refreshLuts();
    if (ok == 0) {
      ui_.setStatus("Couldn't import: " + firstError, true);
      return;
    }
    if (!logName.empty()) // not a refusal: it is imported, it may just look wrong
                          // on this kind of picture
    {
      ui_.setStatus(logName +
                    " may expect camera-log input and look wrong on this picture",
                true);
      return;
    }
    std::string msg = ok == 1 ? "Imported LUT: " + lastName
                              : "Imported " + std::to_string(ok) + " LUTs";
    if (bad > 0)
      msg += " (" + std::to_string(bad) + " skipped: " + firstError + ")";
    ui_.setStatus(msg, bad > 0);
  }

  void importLuts() {
    importLutPaths(dialogs_.openFiles(
        "Import LUTs", {{"3D LUTs", "*.cube"}, {"All Files", "*.*"}}));
  }

private:
  // The first movement of a targeted drag on a point curve: takes the point near the sampled tone,
  // or adds one on the curve there. With a full curve, takes the nearest one.
  bool grabTargetPoint(CurvePoints &pts) {
    auto &t = state_.ui.curve.target;
    int nearest = 0;
    for (size_t i = 1; i < pts.size(); ++i)
      if (std::fabs(pts[i].x - t.level) < std::fabs(pts[static_cast<size_t>(nearest)].x - t.level))
        nearest = static_cast<int>(i);
    if (std::fabs(pts[static_cast<size_t>(nearest)].x - t.level) > kTargetSnap &&
        pts.size() < kCurveMaxPoints) {
      std::vector<float> fine(kToneSize);
      curveSample(pts, fine.data(), kToneSize, 1.0f / static_cast<float>(kToneSub));
      const int added = curveInsert(pts, t.level, toneLookup(fine.data(), t.level));
      if (added >= 0)
        nearest = added;
    }
    t.point = nearest;
    t.startValue = pts[static_cast<size_t>(nearest)].y;
    return true;
  }

  State &state_;
  Workers &workers_;
  PictureChain &chain_;
  UiController &ui_;
  Dialogs &dialogs_;

  // Call after a change made by the LUTs pane itself (`wasCurrent` =
  // lutPreviewsCurrent(state_) just before it): the previews do not depend on it, so
  // they stay current. An unrelated edit made in between keeps them stale.
  void lutPreviewsFollow(bool wasCurrent) {
    if (wasCurrent)
      state_.lut.built.version = state_.editor.adjust.version();
  }
};