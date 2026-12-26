// adjustment_set.hpp - AdjustmentSet: the live value of every edit and the rules for turning
// edits into undo steps, the JSON for the sidecar, and the RenderParams built from it. No UI and
// no pixels.
//
// It is the thin layer over three smaller pieces:
//   * the VALUES: one SidecarEdits (engine/io/sidecar.hpp), a plain struct of everything the
//     user has done;
//   * the HISTORY: UndoHistory<SidecarEdits> (undo_history.hpp), a generic list of states with a
//     position and a cap, that knows nothing about edits;
//   * the LABELS: history_label::describeStep (history_labels.hpp), pure functions that say in
//     words what a step changed.
// What stays here is what only an edit set can know: which calls fold into one step (a drag),
// how values are sanitized, what a preset or a snapshot replaces.
//
// It does no I/O. The picture's LUT is only a reference here (lut(): a name and a hash);
// the table it points at is looked up by the caller (engine/io/lut_library.hpp, on a
// worker thread) and passed to buildRenderParams / buildColorPass.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/color/color_grade.hpp"
#include "engine/color/color_mix.hpp"
#include "engine/color/color_pass.hpp"
#include "engine/color/curves.hpp"
#include "engine/color/lut3d.hpp"
#include "engine/color/point_color.hpp"
#include "engine/core/adjustments.hpp"
#include "engine/core/geometry.hpp"
#include "engine/detail/neighbor_fx.hpp"
#include "engine/edit/history_labels.hpp"
#include "engine/edit/render_params.hpp"
#include "engine/edit/undo_history.hpp"
#include "engine/io/minijson.hpp"
#include "engine/io/preset.hpp"
#include "engine/io/sidecar.hpp"
#include "engine/mask/mask.hpp"

// Undo history: at most this many steps can be undone; older ones are
// dropped as new edits come in. (A drag on one slider is a single step.)
constexpr size_t kMaxUndoSteps = 200;

// Owns the live value of every slider, the committed crop and orientation,
// their undo/redo history, and the logic to freeze them into RenderParams
// A slider drags continuously (many `set()` calls per second while held)
// with no drag-end event from LiteUI to mark "the gesture is over" (curves,
// grading and masks have explicit end*Edit() calls) — so
// `set` coalesces repeated calls for the *same* slider into one history
// entry instead of growing it every frame; touching a different slider (or
// an undo/redo, or a crop) starts a fresh entry. Dragging Exposure from -20
// to +40 is one undo step, not hundreds. A crop is always exactly one step.
class AdjustmentSet
{
public:
  float get(AdjId id) const { return cur_.values[static_cast<size_t>(id)]; }
  const AdjValues &values() const { return cur_.values; }

  // A RAW picture (see engine/render/pv2_adjust.hpp): PV2 applies Exposure, Contrast, Highlights, Shadows,
  // Whites, Blacks, Temperature and Tint, so the PV1 passes must see them as zero.
  void setPv2(bool on) { pv2_ = on; }
  bool pv2() const { return pv2_; }
  // The values the PV1 passes use: all of them, except what PV2 owns when this is a RAW.
  AdjValues pv1Values() const
  {
    AdjValues v = cur_.values;
    if (pv2_)
      for (AdjId id : {AdjId::Exposure, AdjId::Contrast, AdjId::Highlights, AdjId::Shadows, AdjId::Whites,
                       AdjId::Blacks, AdjId::Temperature, AdjId::Tint})
        v[adjIndex(id)] = 0.0f;
    return v;
  }
  const CropRect &crop() const { return cur_.crop; }
  const Orient &orient() const { return cur_.orient; }
  float angle() const { return cur_.angle; }  // straighten angle, degrees CW
  bool expand() const { return cur_.expand; } // straighten: keep the full canvas?
  const Perspective &perspective() const { return cur_.persp; } // Transform
  // One of the four tone curves (default: the master RGB curve).
  const CurvePoints &curve(CurveChannel ch = CurveChannel::Master) const
  {
    return cur_.curves[static_cast<size_t>(ch)];
  }

  void set(AdjId id, float value)
  {
    cur_.values[static_cast<size_t>(id)] = value;
    if (id == lastEdited_ && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag: overwrite
    }
    else
    {
      appendStep();
      lastEdited_ = id;
    }
  }

  // Commits a new crop (in pixels of the oriented, straightened image; an empty CropRect
  // removes the crop). Always its own undo step.
  void setCrop(const CropRect &c)
  {
    if (c == cur_.crop)
      return;
    cur_.crop = c;
    appendStep();
    lastEdited_ = AdjId::Count; // never coalesce a slider drag into a crop
  }

  // Commits a new orientation and straighten angle together with the crop
  // rectangle remapped into them (the crop is stored relative to the
  // oriented, straightened image, so all three must change together). One
  // undo step.
  void setGeometry(const Orient &o, float angle, const CropRect &c,
                   const Perspective *turned = nullptr) // Transform, turned with `o`
  {
    const Perspective p = turned ? perspSanitize(*turned) : cur_.persp;
    if (o == cur_.orient && angle == cur_.angle && c == cur_.crop && p == cur_.persp)
      return;
    cur_.persp = p;
    cur_.orient = o;
    cur_.angle = angle;
    cur_.crop = c;
    pushStep();
  }

  // Sets the straighten angle. Changing it changes the size of the picture,
  // so any committed crop is dropped (undo brings it back). `coalesce` = true
  // for a slider drag (many calls per second): repeated calls fold into one
  // undo step. false for a discrete action (a nudge button, reset).
  void setAngle(float deg, bool coalesce)
  {
    if (deg == cur_.angle)
      return;
    cur_.angle = deg;
    cur_.crop = CropRect{};
    if (coalesce && lastEdited_ == kEditAngle && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag: overwrite
      return;
    }
    pushStep();
    lastEdited_ = coalesce ? kEditAngle : AdjId::Count;
  }

  // Straighten's corner handling: false = auto-crop away the empty corners,
  // true = grow the canvas so nothing is lost (corners transparent). Only
  // affects the picture when the angle is non-zero, but is always its own
  // undo step so undo/redo stays predictable.
  void setExpand(bool expand)
  {
    if (expand == cur_.expand)
      return;
    cur_.expand = expand;
    if (cur_.angle != 0.0f)
      cur_.crop = CropRect{}; // the picture just changed size
    pushStep();
  }

  // ---- Transform ----
  // Sets the perspective sliders. The canvas keeps its size, so a crop stays.
  // `key` >= 0 names a slider being dragged: repeated calls fold into one undo
  // step until endPerspectiveEdit(). -1: a discrete action, its own step.
  void setPerspective(const Perspective &persp, int key)
  {
    const Perspective clean = perspSanitize(persp);
    if (clean == cur_.persp)
      return;
    cur_.persp = clean;
    if (key >= 0 && lastEdited_ == kEditPersp && lastPerspKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditPersp;
      lastPerspKey_ = key;
    }
  }
  void endPerspectiveEdit()
  {
    if (lastEdited_ == kEditPersp)
      lastEdited_ = AdjId::Count;
  }
  // An automatic (Upright) result: Transform and straighten angle as ONE step.
  // Like setAngle, a changed angle drops the crop. False if nothing changed.
  bool setUpright(const Perspective &persp, float angle, const std::string &label)
  {
    const Perspective clean = perspSanitize(persp);
    if (clean == cur_.persp && angle == cur_.angle)
      return false;
    if (angle != cur_.angle)
      cur_.crop = CropRect{};
    cur_.persp = clean;
    cur_.angle = angle;
    pushStep(label);
    return true;
  }

  const ParamCurve &parametric() const { return cur_.parametric; }
  // Sets the parametric curve. `key` names the control being dragged (0..3 a region, 4..6 a split):
  // repeated calls with the same key fold into ONE undo step until endCurveEdit(). -1: a discrete
  // action, always its own step.
  void setParametric(const ParamCurve &p, int key)
  {
    const ParamCurve clean = paramSanitize(p);
    if (clean == cur_.parametric)
      return;
    cur_.parametric = clean;
    if (key >= 0 && lastEdited_ == kEditParam && lastParamKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same gesture
      return;
    }
    pushStep();
    lastEdited_ = key >= 0 ? kEditParam : AdjId::Count;
    lastParamKey_ = key;
  }

  // Sets one tone curve. `coalesce` = true while a point is being
  // added/dragged (many calls per second): repeated calls to the SAME channel
  // fold into ONE undo step, until endCurveEdit() closes it. false for a
  // discrete action (delete a point, reset the curve).
  void setCurve(CurveChannel ch, const CurvePoints &c, bool coalesce)
  {
    CurvePoints &cur = cur_.curves[static_cast<size_t>(ch)];
    if (c == cur)
      return;
    cur = c;
    if (coalesce && lastEdited_ == kEditCurve && lastCurveCh_ == ch && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same gesture
      return;
    }
    pushStep();
    lastEdited_ = coalesce ? kEditCurve : AdjId::Count;
    lastCurveCh_ = ch;
  }
  // Master-curve shorthand.
  void setCurve(const CurvePoints &c, bool coalesce)
  {
    setCurve(CurveChannel::Master, c, coalesce);
  }
  // Resets all four point curves and the parametric curve as ONE undo step (no-op if they
  // already are at their defaults).
  void resetAllCurves()
  {
    const CurvePoints id = identityCurve();
    bool any = !(cur_.parametric == ParamCurve{});
    for (const auto &c : cur_.curves)
      any = any || !(c == id);
    if (!any)
      return;
    cur_.curves = identityCurves();
    cur_.parametric = ParamCurve{};
    pushStep();
  }
  // The point drag ended: the next curve edit starts a fresh undo step.
  void endCurveEdit()
  {
    if (lastEdited_ == kEditCurve || lastEdited_ == kEditParam)
      lastEdited_ = AdjId::Count;
  }

  // ---- Color Mixer ----
  float mix(MixChan c, size_t band) const { return cur_.mix[mixIndex(c, band)]; }
  const MixValues &mixValues() const { return cur_.mix; }
  // Sets one Color Mixer slider. Like set(): repeated calls for the SAME
  // slider (a drag) fold into one undo step; touching another slider, or any
  // other edit / undo / redo, starts a fresh one.
  void setMix(MixChan c, size_t band, float value)
  {
    const size_t idx = mixIndex(c, band);
    if (value == cur_.mix[idx])
      return;
    cur_.mix[idx] = value;
    if (lastEdited_ == kEditMix && lastMixIdx_ == idx && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag: overwrite
      return;
    }
    pushStep();
    lastEdited_ = kEditMix;
    lastMixIdx_ = idx;
  }
  // Zeroes all 24 Color Mixer sliders as ONE undo step (no-op if already 0).
  void resetMix()
  {
    if (!mixAnyNonZero(cur_.mix))
      return;
    cur_.mix.fill(0.0f);
    pushStep();
  }

  // ---- Color Grading ----
  const ColorGrade &grade() const { return cur_.grade; }
  // Commits a new grade. `key` identifies the control being dragged: repeated
  // calls with the SAME key fold into one undo step (until endGradeEdit()).
  // key < 0 = a discrete action (eye toggle, reset): always its own step.
  void setGrade(const ColorGrade &g, int key)
  {
    if (g == cur_.grade)
      return;
    cur_.grade = g;
    if (key >= 0 && lastEdited_ == kEditGrade && lastGradeKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag: overwrite
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditGrade;
      lastGradeKey_ = key;
    }
  }
  // The drag ended: the next grading edit starts a fresh undo step.
  void endGradeEdit()
  {
    if (lastEdited_ == kEditGrade)
      lastEdited_ = AdjId::Count;
  }

  // ---- Point Color ----
  const PointColorList &pointColors() const { return cur_.points; }
  // Commits a new list. `key` names the slider being dragged, as in setGrade; -1 = a discrete
  // action (pick, delete, reset): always its own step.
  void setPointColors(const PointColorList &list, int key)
  {
    const PointColorList clean = pointSanitize(list);
    if (clean == cur_.points)
      return;
    cur_.points = clean;
    if (key >= 0 && lastEdited_ == kEditPoint && lastPointKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditPoint;
      lastPointKey_ = key;
    }
  }
  void endPointEdit()
  {
    if (lastEdited_ == kEditPoint)
      lastEdited_ = AdjId::Count;
  }

  // ---- Lens correction ----
  const LensFix &lens() const { return cur_.lens; }
  void setLens(const LensFix &lens, int key) // `key` as in setSpots
  {
    const LensFix clean = lensSanitize(lens);
    if (clean == cur_.lens)
      return;
    cur_.lens = clean;
    if (key >= 0 && lastEdited_ == kEditLens && lastLensKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture());
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditLens;
      lastLensKey_ = key;
    }
  }
  void endLensEdit()
  {
    if (lastEdited_ == kEditLens)
      lastEdited_ = AdjId::Count;
  }

  // ---- Clone spots ----
  const CloneList &spots() const { return cur_.spots; }
  // As setPointColors: `key` names a slider being dragged, -1 = always its own step.
  void setSpots(const CloneList &list, int key)
  {
    const CloneList clean = cloneSanitize(list);
    if (clean == cur_.spots)
      return;
    cur_.spots = clean;
    if (key >= 0 && lastEdited_ == kEditSpot && lastSpotKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditSpot;
      lastSpotKey_ = key;
    }
  }
  void endSpotEdit()
  {
    if (lastEdited_ == kEditSpot)
      lastEdited_ = AdjId::Count;
  }

  // ---- Masks ----
  // The untouched picture's size: masks are stored against it, and mapped
  // into the current orient / straighten / crop through geoFrame(). Set once
  // per opened file, after reset().
  void setOriginalSize(int w, int h)
  {
    origW_ = w;
    origH_ = h;
  }
  GeoFrame geoFrame() const
  {
    return makeGeoFrame(origW_, origH_, cur_.orient, cur_.angle, cur_.expand, cur_.crop,
                        cur_.persp);
  }
  const MaskSet &masks() const { return cur_.masks; }

  // Bumped by every change to the edit state (an edit, undo, redo, reset).
  // The app compares it with its value at the last save / load to know
  // whether the sidecar file is stale. It is not part of the undo history.
  uint64_t version() const { return version_; }

  // Everything the user has done, as JSON for the sidecar file (the undo
  // history is not included).
  mj::Json toJson() const { return sidecarEditsToJson(cur_); }
  // What the SIDECAR stores: the edits of the NEWEST history step, which is the
  // current state unless the user has stepped back (undo, a History click).
  // Stepping back is only a way of looking: closing the app on "Original" must
  // not lose the edits above it. The first new edit after stepping back
  // discards those newer steps (appendStep), and from then on the newest
  // step is that new edit, so it is what gets saved.
  SidecarEdits latestEdits() const
  {
    return history_.atNewest() ? cur_ : history_.newest();
  }
  mj::Json latestToJson() const { return sidecarEditsToJson(latestEdits()); }
  // The whole edit state as a plain value: what toJson writes, and what a named
  // snapshot stores. Does not touch the history or version().
  SidecarEdits currentEdits() const { return cur_; }
  // Replaces every edit with the saved ones in `j` (call after reset() and
  // setOriginalSize()); undo history restarts from them. False, with nothing
  // changed, if `j` isn't usable.
  bool loadJson(const mj::Json &j)
  {
    SidecarEdits e;
    if (!sidecarEditsFromJson(j, origW_, origH_, &e))
      return false;
    cur_ = std::move(e);
    // Step 0 is the untouched picture. If the file holds real edits, step 1 is
    // "Saved edits" and the picture opens on it. A file with only a rating or
    // snapshots (neutral edits) stays a single step.
    if (toJson().dump() == sidecarNeutralEditsDump())
      history_.reset(capture());
    else
    {
      history_.reset(SidecarEdits{});
      history_.push(capture(), history_label::kSavedEdits);
    }
    lastEdited_ = AdjId::Count;
    return true;
  }
  // Commits a new mask list (add, delete, move, edit a slider...). `key`
  // identifies the control being dragged, as in setGrade: repeated calls with
  // the SAME key fold into one undo step (until endMaskEdit()); key < 0 = a
  // discrete action (add, delete, toggle): always its own step. Callers pack
  // the mask index into the key so two masks never share a step.
  void setMasks(const MaskSet &m, int key)
  {
    if (m == cur_.masks)
      return;
    cur_.masks = m;
    if (key >= 0 && lastEdited_ == kEditMask && lastMaskKey_ == key && history_.atNewest())
    {
      history_.replaceCurrent(capture()); // still the same drag: overwrite
      return;
    }
    pushStep();
    if (key >= 0)
    {
      lastEdited_ = kEditMask;
      lastMaskKey_ = key;
    }
  }
  // The drag ended: the next mask edit starts a fresh undo step.
  void endMaskEdit()
  {
    if (lastEdited_ == kEditMask)
      lastEdited_ = AdjId::Count;
  }

  // ---- Presets ----
  // The current look (sliders, curves, Color Mixer, Color Grading, 3D LUT) as a Preset.
  // Crop, orientation, straighten and masks are not part of a preset.
  Preset currentPreset(const std::string &name) const
  {
    Preset p;
    p.name = sanitizePresetName(name);
    p.values = cur_.values;
    p.curves = cur_.curves;
    p.parametric = cur_.parametric;
    p.mix = cur_.mix;
    p.grade = cur_.grade;
    p.lut = cur_.lut;
    p.points = cur_.points;
    return p;
  }
  // Replaces the whole look with `p` as ONE undo step labelled "Preset: <name>".
  // Crop, orientation, straighten and masks are left alone. Returns false (and
  // adds no step) if the look is already identical. Values are sanitized again
  // here, so a Preset built by hand can't put an out-of-range slider in.
  bool applyPreset(const Preset &p)
  {
    AdjValues v = p.values;
    for (const auto &spec : kAdjustmentSpecs)
    {
      const size_t k = static_cast<size_t>(spec.id);
      v[k] = sanitizedValue(spec, v[k]);
    }
    const LutRef lut = cleanLut(p.lut);
    if (v == cur_.values && p.curves == cur_.curves && p.mix == cur_.mix &&
        p.grade == cur_.grade && lut == cur_.lut &&
        paramSanitize(p.parametric) == cur_.parametric && pointSanitize(p.points) == cur_.points)
      return false;
    cur_.values = v;
    cur_.curves = p.curves;
    cur_.parametric = paramSanitize(p.parametric);
    cur_.mix = p.mix;
    cur_.grade = p.grade;
    cur_.points = pointSanitize(p.points);
    cur_.lut = lut; // a preset without a LUT clears the picture's LUT
    pushStep(history_label::preset(sanitizePresetName(p.name)));
    return true;
  }

  // ---- 3D LUT ----
  // The picture's LUT: a name (and the hash of the file's bytes when it was
  // chosen) that the LUT library resolves to a table (engine/io/lut_library.hpp; the caller
  // does that and passes the table to buildRenderParams). How
  // much of it is used is the LUT Amount slider (AdjId::LutAmount). Part of the
  // look: presets, Copy / Paste and Sync Settings carry both.
  const LutRef &lut() const { return cur_.lut; }
  // Chooses the LUT (an empty ref, or a name with nothing left after cleaning,
  // removes it) as ONE undo step labelled "LUT: <name>" / "Remove LUT". Choosing
  // one while LUT Amount is 0 sets the amount to 100, so the pick is visible at
  // once; removing it sets the amount back to 0, so a picture without a LUT is
  // untouched again. Returns false, adding no step, if nothing would change.
  bool setLut(const LutRef &ref)
  {
    const LutRef r = cleanLut(ref);
    const size_t k = static_cast<size_t>(AdjId::LutAmount);
    float amount = cur_.values[k];
    if (r.empty())
      amount = 0.0f;
    else if (amount <= 0.0f)
      amount = 100.0f;
    if (r == cur_.lut && amount == cur_.values[k])
      return false;
    cur_.lut = r;
    cur_.values[k] = amount;
    pushStep(history_label::lut(r));
    return true;
  }

  // ---- Named snapshots ----
  // Puts the picture back exactly as `e` describes it (every slider, curve, the
  // Mixer, Color Grading, 3D LUT, crop, rotation, straighten, corner mode and all masks)
  // as ONE undo step labelled "Snapshot: <name>" (or "Snapshot" for a blank
  // name). Unlike applyPreset this replaces the geometry and the masks too, so
  // the caller must refresh the picture the way it does after an undo. Returns
  // false, adding no step, if the picture already looks exactly like `e`.
  // Slider values are sanitized again; everything else is taken as given, so `e`
  // must come from currentEdits() or sidecarSnapshotsFromJson (which checks the
  // crop against the picture's size). Ends any drag in progress, like
  // applyPreset.
  bool restoreEdits(const SidecarEdits &e, const std::string &name)
  {
    AdjValues v = e.values;
    for (const auto &spec : kAdjustmentSpecs)
    {
      const size_t k = static_cast<size_t>(spec.id);
      v[k] = sanitizedValue(spec, v[k]);
    }
    const LutRef lut = cleanLut(e.lut);
    if (v == cur_.values && e.crop == cur_.crop && e.orient == cur_.orient &&
        e.angle == cur_.angle && e.expand == cur_.expand && e.curves == cur_.curves &&
        e.mix == cur_.mix && e.grade == cur_.grade && e.masks == cur_.masks && lut == cur_.lut &&
        e.parametric == cur_.parametric && e.points == cur_.points && e.spots == cur_.spots && e.lens == cur_.lens &&
        e.persp == cur_.persp)
      return false;
    cur_ = e;
    cur_.values = v;
    cur_.lut = lut;
    pushStep(history_label::snapshot(sanitizeSnapshotName(name)));
    return true;
  }

  // ---- White balance picker ----
  // Sets Temperature and Tint together as ONE undo step labelled
  // "White Balance +12 / -4" (two set() calls would be two steps). Values are
  // sanitized like a preset's. Returns false, adding no step, if both already
  // have these values. Ends any drag in progress, like applyPreset.
  bool setWhiteBalance(float temperature, float tint)
  {
    const float t = sanitizedValue(kAdjustmentSpecs[adjIndex(AdjId::Temperature)], temperature);
    const float n = sanitizedValue(kAdjustmentSpecs[adjIndex(AdjId::Tint)], tint);
    if (t == get(AdjId::Temperature) && n == get(AdjId::Tint))
      return false;
    cur_.values[adjIndex(AdjId::Temperature)] = t;
    cur_.values[adjIndex(AdjId::Tint)] = n;
    pushStep(history_label::whiteBalance(t, n));
    return true;
  }

  // ---- Auto Tone ----
  // Sets Exposure, Contrast, Whites and Blacks together as ONE undo step
  // labelled "Auto Tone" (four set() calls would be four steps). Only those four
  // sliders move: Brightness, Highlights, Shadows, the curves and everything
  // else are left alone. Values are sanitized like a preset's. Returns false,
  // adding no step, if all four already have these values. Ends any drag in
  // progress, like applyPreset. The numbers come from solveAutoTone
  // (engine/core/auto_tone.hpp).
  bool setAutoTone(float exposure, float contrast, float whites, float blacks)
  {
    const AdjId ids[4] = {AdjId::Exposure, AdjId::Contrast, AdjId::Whites,
                          AdjId::Blacks};
    const float in[4] = {exposure, contrast, whites, blacks};
    float v[4];
    bool changed = false;
    for (int i = 0; i < 4; ++i)
    {
      v[i] = sanitizedValue(kAdjustmentSpecs[adjIndex(ids[i])], in[i]);
      changed = changed || v[i] != get(ids[i]);
    }
    if (!changed)
      return false;
    for (int i = 0; i < 4; ++i)
      cur_.values[adjIndex(ids[i])] = v[i];
    pushStep(history_label::kAutoTone);
    return true;
  }

  // Fresh baseline for a newly opened image: every slider back to 0, no
  // crop, no rotation/flip, no history to undo into.
  void reset()
  {
    cur_ = SidecarEdits{};
    history_.reset(capture());
    lastEdited_ = AdjId::Count; // sentinel: no in-progress edit
  }

  bool canUndo() const { return history_.canUndo(); }
  bool canRedo() const { return history_.canRedo(); }

  void undo()
  {
    if (!history_.stepBack())
      return;
    restore(history_.current());
    lastEdited_ = AdjId::Count; // next slider touch starts a new entry
  }
  void redo()
  {
    if (!history_.stepForward())
      return;
    restore(history_.current());
    lastEdited_ = AdjId::Count;
  }

  // ---- History panel ----
  size_t historySize() const { return history_.size(); }
  size_t historyIndex() const { return history_.index(); }
  // What step `i` changed compared with step i-1 (history_label::kOriginal for step 0).
  // Cached per version(), so polling it every frame is cheap.
  const std::string &historyLabel(size_t i) const
  {
    refreshLabels();
    static const std::string none;
    return i < labels_.size() ? labels_[i] : none;
  }
  // Jumps to step `i`: the same as pressing Undo / Redo until you get there.
  void goToHistory(size_t i)
  {
    if (!history_.goTo(i))
      return;
    restore(history_.current());
    lastEdited_ = AdjId::Count; // next slider touch starts a new entry
  }

  // The byte pipeline's tone table: every non-zero Tone adjustment composed into a
  // single 256-entry lookup table, applied identically to R/G/B (the float pipeline
  // uses makeToneSet, tone_table.hpp). Building the
  // table is O(256) regardless of image size — the expensive part of a
  // slider drag is applying it, and that's now one array lookup per
  // channel instead of a float multiply/add + lround + clamp per spec per
  // channel.
  std::array<uint8_t, 256> buildLut() const
  {
    // The master curve runs after the tone sliders (Lightroom's order). It's
    // skipped outright when it rounds to identity, so the untouched-curve
    // result stays bit-identical to before the curve existed.
    auto curveLut = curveToLut(cur_.curves[0]);
    bool useCurve = !curveIsIdentity(curveLut);
    if (!cur_.parametric.flat()) // parametric first, then the master point curve
    {
      const auto param = curveToLut(paramCurvePoints(cur_.parametric));
      std::vector<float> master(kToneSize);
      curveSample(cur_.curves[0], master.data(), kToneSize, 1.0f / static_cast<float>(kToneSub));
      for (size_t i = 0; i < curveLut.size(); ++i)
        curveLut[i] = useCurve ? toneLookup(master.data(), param[i]) : param[i];
      useCurve = !curveIsIdentity(curveLut);
    }
    return toneLutFromValues(pv1Values(), useCurve ? &curveLut : nullptr);
  }

  // Per-channel R/G/B tables: buildLut() (tone sliders + master curve), then
  // each channel's own curve on top. A channel whose curve is a straight line
  // just reuses the shared table, so with no per-channel curves all three
  // tables are identical (see renderWithBytes' fast path).
  std::array<std::array<uint8_t, 256>, 3> buildChannelLuts() const
  {
    const auto base = buildLut();
    std::array<std::array<uint8_t, 256>, 3> out{};
    for (size_t c = 0; c < 3; ++c)
    {
      const auto cl = curveToLut(cur_.curves[1 + c]);
      if (curveIsIdentity(cl))
      {
        out[c] = base;
        continue;
      }
      for (int i = 0; i < 256; ++i)
        out[c][i] = static_cast<uint8_t>(
            std::clamp(static_cast<int>(std::lround(cl[base[i]])), 0, 255));
    }
    return out;
  }

  // Freezes the current edit state (sliders, curves, Mixer, Grading, 3D LUT, masks) into a self-contained value that
  // another thread can use (see RenderParams). `lut` is the table lut() resolves to (null: none,
  // or not available: the picture then shows without it); it is used with the LUT Amount slider.
  // `space`: the picture's color space as the LUT stage needs it (see lut_space.hpp); empty for an sRGB
  // picture, which is also what a caller with no picture in hand passes.
  RenderParams buildRenderParams(std::shared_ptr<const Lut3D> lut, const LutSpace &space = {}) const
  {
    RenderParams rp;
    rp.luts = buildChannelLuts();
    rp.toneF = makeToneSet(pv1Values(), cur_.curves, cur_.parametric); // the float pipeline's tone tables
    rp.color = buildColorPass(std::move(lut), space);
    rp.fx = neighbor_fx::gainsFromValues(get(AdjId::Texture), get(AdjId::Clarity),
                                         get(AdjId::Sharpness), get(AdjId::Dehaze),
                                         get(AdjId::NoiseLuma),
                                         get(AdjId::NoiseColor),
                                         get(AdjId::Blur),
                                         get(AdjId::SharpenRadius),
                                         get(AdjId::SharpenDetail),
                                         get(AdjId::SharpenMasking),
                                         get(AdjId::NoiseDetail),
                                         get(AdjId::NoiseContrast),
                                         get(AdjId::Glow));
    if (!cur_.masks.empty())
      rp.masks = buildMaskPasses(cur_.masks, geoFrame());
    rp.film = filmFromAdj(cur_.values); // Vignette / Grain: global, after the masks
    return rp;
  }

  ColorPass buildColorPass(std::shared_ptr<const Lut3D> lut, const LutSpace &space = {}) const
  {
    const AdjValues pv = pv1Values();
    ColorPass cp = makeColorPass(pv[adjIndex(AdjId::Temperature)], pv[adjIndex(AdjId::Tint)],
                                 get(AdjId::Vibrance), get(AdjId::Saturation), cur_.mix,
                                 cur_.grade, get(AdjId::Hue), get(AdjId::ColorizeHue),
                                 get(AdjId::ColorizeAmount),
                                 filterValuesFromAdj(cur_.values),
                                 makeLutPass(std::move(lut), get(AdjId::LutAmount)),
                                 cur_.points,
                                 Calibration{get(AdjId::ShadowTint),
                                             {get(AdjId::RedPrimaryHue), get(AdjId::GreenPrimaryHue),
                                              get(AdjId::BluePrimaryHue)},
                                             {get(AdjId::RedPrimarySat), get(AdjId::GreenPrimarySat),
                                              get(AdjId::BluePrimarySat)}});
    cp.lutSpace = space; // kept even when no LUT is on: a LUT preview swaps one in later
    return cp;
  }

private:
  bool pv2_ = false; // see setPv2

  // A copy of the live value, for the history. Every state change passes through
  // here or restore(), which is what moves version().
  SidecarEdits capture() const
  {
    ++version_;
    return cur_;
  }
  void restore(const SidecarEdits &s)
  {
    ++version_;
    cur_ = s;
  }

  // A LutRef as the edit stores it: the name cleaned to a safe file-name stem
  // (see sanitizeLutName), no LUT at all when nothing is left of it.
  static LutRef cleanLut(const LutRef &r)
  {
    LutRef o{sanitizeLutName(r.name), r.hash};
    return o.name.empty() ? LutRef{} : o;
  }

  // Rebuilds the label cache when anything changed since it was built.
  // version_ moves on every capture / restore, so this covers edits,
  // undo / redo, jumps, reset and trimming of the oldest steps.
  void refreshLabels() const
  {
    if (labelsVersion_ == version_ && labels_.size() == history_.size())
      return;
    labels_.resize(history_.size());
    for (size_t i = 0; i < history_.size(); ++i)
    {
      const auto &step = history_.step(i);
      if (i == 0)
        labels_[i] = history_label::kOriginal;
      else if (!step.label.empty())
        labels_[i] = step.label;
      else
        labels_[i] = history_label::describeStep(history_.step(i - 1).state, step.state);
    }
    labelsVersion_ = version_;
  }
  // The single place a new undo step is added: drops any redo tail, appends
  // the current state, and (inside UndoHistory) forgets the oldest steps beyond
  // kMaxUndoSteps. Leaves lastEdited_ to the caller, since slider drags set it and
  // everything else clears it. `label` is for a step that names itself.
  void appendStep(std::string label = std::string())
  {
    history_.push(capture(), std::move(label));
  }
  // Appends the current state as a new undo step (dropping any redo tail)
  // and ends any in-progress slider/angle drag coalescing.
  void pushStep(std::string label = std::string())
  {
    appendStep(std::move(label));
    lastEdited_ = AdjId::Count;
  }

  // Pseudo-AdjId for `lastEdited_` marking an in-progress angle drag (the
  // angle isn't a slider in kAdjustmentSpecs).
  static constexpr AdjId kEditAngle =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 1);
  // ...and an in-progress tone-curve point drag.
  static constexpr AdjId kEditCurve =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 2);
  // ...and an in-progress Color Mixer slider drag (which one: lastMixIdx_).
  static constexpr AdjId kEditMix =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 3);

  // ...and an in-progress Color Grading drag (which control: lastGradeKey_).
  static constexpr AdjId kEditGrade =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 4);
  // ...and an in-progress mask edit (which control: lastMaskKey_).
  static constexpr AdjId kEditMask =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 5);

  static constexpr AdjId kEditParam =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 6);

  static constexpr AdjId kEditPoint =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 7);

  static constexpr AdjId kEditSpot =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 8);

  static constexpr AdjId kEditLens =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 9);

  static constexpr AdjId kEditPersp =
      static_cast<AdjId>(static_cast<int>(AdjId::Count) + 10);

  SidecarEdits cur_;                          // the live value of every edit
  UndoHistory<SidecarEdits> history_{kMaxUndoSteps};
  CurveChannel lastCurveCh_ =
      CurveChannel::Master; // channel of the open curve drag
  int lastParamKey_ = -1;   // control of the open parametric-curve drag
  size_t lastMixIdx_ = 0;   // slider of the open Color Mixer drag
  int lastGradeKey_ = -1;   // control of the open Color Grading drag
  int lastMaskKey_ = -1;    // control of the open mask drag
  int lastPointKey_ = -1;   // control of the open Point Color drag
  int lastSpotKey_ = -1;    // control of the open clone slider drag
  int lastLensKey_ = -1;    // control of the open lens slider drag
  int lastPerspKey_ = -1;   // control of the open Transform slider drag
  int origW_ = 0, origH_ = 0; // see setOriginalSize
  mutable uint64_t version_ = 0;
  mutable std::vector<std::string> labels_; // historyLabel() cache
  mutable uint64_t labelsVersion_ = ~uint64_t{0};
  AdjId lastEdited_ = AdjId::Count;
};