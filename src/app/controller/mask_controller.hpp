// app/controller/mask_controller.hpp: the masks of the open picture
//
// Everything that changes masks: the list (add, duplicate, move, copy / paste
// effects, rename, delete), their parts, the canvas gestures (mask overlay
// press / drag / end, the polygon, brush, color-range and object tools), the
// Effect tab's tone curve, and the Object tool's segmentation results.
// The data is state.editor.mask / state.editor.adjust.masks(); the read-only
// helpers (selMask, selectedMask, shapeInView, hit tests, sampling) are the
// headers in app/shared/ (mask_select, mask_shapes, polygon_tool,
// mask_curve_geom, mask_sampling, mask_ctl); the painters (mask_overlays,
// brush_tool, mask_curve) are UI and are not included here.
//
// The picture is PictureChain's (chain_: drag preview, refreshImage); the
// shell's menus are UiController's (ui_.closeMenus).
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm>  // std::clamp, std::min, std::max
#include <array>      // std::array
#include <cmath>      // std::hypot, std::fabs, std::atan2, std::lround
#include <cstddef>    // size_t, std::ptrdiff_t
#include <cstdint>    // uint8_t
#include <functional> // std::function
#include <memory>     // std::shared_ptr, std::make_shared
#include <optional>   // std::optional, std::nullopt
#include <string>     // std::string, std::to_string
#include <utility>    // std::move, std::swap
#include <variant>    // std::get_if, std::holds_alternative
#include <vector>     // std::vector

#include "app/constants/layout.hpp" // kMaskHitPx
#include "engine/color/luma.hpp"
#include "app/controller/crop_controller.hpp"   // cropToolActive
#include "app/controller/picture_chain.hpp"      // PictureChain
#include "app/controller/ui_controller.hpp"     // UiController
#include "app/shared/mask_shapes.hpp"       // radialGeom, linearGeom, rectGeom, *Hit, brushPinHit
#include "app/shared/mask_sampling.hpp"     // samplePreMaskColor, sameOwner, makeLumTintBase
#include "app/shared/mask_tint.hpp"         // overlayTintKind, build*Tint, compTintKey
#include "app/shared/mask_ctl.hpp"          // kMaskCtl*, kMaskCurveSizePx
#include "app/shared/mask_curve_geom.hpp"   // mcFromLocal, mcHit, maskCurveCopy
#include "app/shared/polygon_tool.hpp"      // polyClampCoord, polyDocPts, polyVertexAt,
                                     // polygonBodyHit, polygonEditPts
#include "app/shared/mask_select.hpp"       // selMask, selectedMask, *InView, ...
#include "app/state/state.hpp"       // State
#include "app/services/workers.hpp"           // Workers (.segment)
#include "engine/color/curves.hpp"          // CurvePoint(s), curveInsert, curveMovePoint,
                                     // curveRemove
#include "engine/core/geometry.hpp"         // GeoFrame
#include "engine/mask/mask.hpp"             // Mask, MaskSet, MaskPart, MaskOp, MaskType, ...
#include "engine/mask/mask_brush.hpp"       // BrushShape, BrushPt, BrushStroke
#include "engine/mask/mask_geom.hpp"        // RadialShape, LinearShape
#include "engine/mask/mask_object.hpp"      // ObjectShape, ObjectMap, ObjectPrompt
#include "engine/mask/mask_polygon.hpp"     // PolygonShape, PolyPt
#include "engine/mask/mask_range.hpp"       // ColorRangeShape, LuminosityShape
#include "engine/mask/mask_rect.hpp"        // RectShape
#include "engine/workers/segment_job.hpp"   // SegmentWorker, SegmentRequest

class MaskController {
public:
  MaskController(State &state, Workers &workers, PictureChain &chain,
                 UiController &ui)
      : state_(state), workers_(workers), chain_(chain), ui_(ui) {}

  // Picks the overlay color. The cached tint bitmaps carry the old color, so they
  // are dropped here; the prepare stage rebuilds them (refreshOverlayCaches()).
  void setMaskTintColor(int idx) {
    state_.editor.maskTintColor = std::clamp(idx, 0, kMaskTintCount - 1);
    state_.editor.mask.tint.reset();
    state_.editor.mask.lumTint.reset();
    state_.editor.mask.compTint.reset();
    state_.editor.invalidate();
  }

  // ---------------- Tool settings ----------------
  // The Shape tab's tool options. They are not edits (nothing is undoable or
  // saved), so they change state.editor.mask only; the toggles repaint, since
  // the overlay shows the option. The setters take the slider's own value, in
  // percent, and clamp it.

  void toggleLasso() { // Polygon: drag draws a freehand outline
    state_.editor.mask.polyLasso = !state_.editor.mask.polyLasso;
    state_.editor.invalidate();
  }
  void toggleBrushErase() { // Brush: strokes erase instead of paint
    state_.editor.mask.brushErase = !state_.editor.mask.brushErase;
    state_.editor.invalidate();
  }
  void toggleObjBg() { // Object: a click adds background instead of foreground
    state_.editor.mask.objBg = !state_.editor.mask.objBg;
    state_.editor.invalidate();
  }
  void setBrushSizePercent(float pct) {
    state_.editor.mask.brushSize =
        std::clamp(pct / 100.0f, kBrushMinSize, kBrushMaxSize);
  }
  void setBrushFeatherPercent(float pct) {
    state_.editor.mask.brushFeather = std::clamp(pct / 100.0f, 0.0f, 1.0f);
  }
  void setBrushDensityPercent(float pct) {
    state_.editor.mask.brushDensity = std::clamp(pct / 100.0f, 0.01f, 1.0f);
  }
  void setBrushFlowPercent(float pct) {
    state_.editor.mask.brushFlow = std::clamp(pct / 100.0f, 0.01f, 1.0f);
  }

  // Closes the mask undo step (a slider's drag ended, a name was submitted).
  void endMaskEdit() { state_.editor.adjust.endMaskEdit(); }

  // ---------------- Selection ----------------

  // A click on a row of the mask list: a different mask starts on its first
  // part. Moves the overlay to it.
  void pickMask(int i) {
    if (state_.editor.maskSel != i)
      state_.editor.mask.part = 0;
    selectMask(i);
    state_.editor.invalidate();
  }

  // A click on a part of the selected mask. Moves the handles to it.
  void pickPart(int j) {
    state_.editor.mask.part = j;
    state_.editor.invalidate();
  }

  // selMask() / selPart() clamp what they read without writing; this writes the
  // clamped values back (pumpFrame() calls it once per frame), so a list that
  // shrank (undo, delete, open) never leaves a stale index behind. A part is
  // only written back while a mask with parts is selected, as before.
  void clampSelection() {
    state_.editor.maskSel = selMask(state_);
    const Mask *m = selectedMask(state_);
    if (m && !m->parts.empty())
      state_.editor.mask.part = selPart(state_);
  }

  // The name field shows the selected mask's name. Cheap; the field's display
  // lambda polls it, so it also follows undo / redo.
  void syncNameField() {
    if (!state_.ui.names.mask)
      return;
    const Mask *m = selectedMask(state_);
    const std::string want = m ? m->name : std::string();
    TextInputState &t = *state_.ui.names.mask;
    if (t.text == want)
      return;
    t.text = want;
    t.cursor = want.size();
    t.scrollOffset = 0.0f;
    t.dirty = true;
  }

  // ---------------- Effect tab: tint switch and curve reset ----------------

  // "Show mask tint": a lone brush has its own switch, everything else shares
  // the common one (see tintOn()).
  void toggleMaskTint() {
    bool &flag = tintIsBrushOnly(state_) ? state_.editor.mask.brushTint
                                   : state_.editor.maskShowTint;
    flag = !flag;
    state_.editor.invalidate();
  }

  // The Curve tab's buttons: the point selected on the curve is dropped, and the
  // curve (the shown channel, or all of them) goes back to the identity.
  void resetMaskCurve() {
    ui_.dropMaskCurveSelection();
    maskEditDiscrete([this](Mask &m) {
      m.curves[static_cast<size_t>(state_.ui.maskPane.curveCh)] = identityCurve();
    });
  }
  void resetAllMaskCurves() {
    ui_.dropMaskCurveSelection();
    maskEditDiscrete([](Mask &m) { m.curves = identityCurves(); });
  }

  // ---------------- Overlay caches (the prepare stage) ----------------
  // The red tint bitmaps of the selected mask's overlay. pumpFrame()'s prepare
  // stage calls refreshOverlayCaches() once per frame, after the picture has
  // settled; it builds a bitmap (app/shared/mask_tint.hpp) only when the one
  // stored in state.editor.mask no longer matches its key. The overlay painters
  // (app/masks/mask_overlays.hpp) just draw what is stored, so painting writes
  // nothing. setMaskTintColor() drops them.

  void refreshOverlayCaches() {
    // The same condition paintCanvas() uses to paint the mask overlay.
    if (!maskToolActive(state_) || cropToolActive(state_) ||
        state_.editor.view.compare != CompareMode::Off)
      return;
    const OverlayTint kind = overlayTintKind(state_);
    if (kind == OverlayTint::None)
      return;
    const int sel = selMask(state_);
    const Mask &m = state_.editor.adjust.masks()[static_cast<size_t>(sel)];
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    switch (kind) {
    case OverlayTint::Brush:
      if (const auto b = brushInView(m.parts[0], frame))
        refreshBrushTint(*b, m.invert);
      break;
    case OverlayTint::Luminosity:
      if (const auto lm = shapeInView<LuminosityShape>(m.parts[0], frame))
        refreshLumTint(*lm, m.invert, sel);
      break;
    case OverlayTint::Composite:
      refreshCompTint(m, sel);
      break;
    case OverlayTint::None:
      break;
    }
  }

  // Selects mask `i` (-1 = none). The Curve tab's selected point belongs to the
  // mask it was picked on, so it is dropped when another mask is selected.
  // `force` = the list changed under the selection, so the same index can now
  // be a different mask (delete); a plain click on the mask already selected
  // keeps its point.
  void selectMask(int i, bool force = false) {
    if (force || state_.editor.maskSel != i)
      ui_.dropMaskCurveSelection();
    state_.editor.maskSel = i;
  }

  // Edits mask `idx` in a copy of the list and commits it. `control` >= 0 names
  // the control being dragged: repeated edits of the same control of the same
  // mask (and, for the selected mask, the same part) fold into one undo step
  // (see AdjustmentSet::setMasks). -1 = discrete.
  // Does NOT recompute the picture — slider / canvas drags do that through the
  // usual adjustDirty path; discrete actions call maskCommitDiscrete.
  void maskEdit(int idx, const std::function<void(Mask &)> &fn,
                       int control) {
    MaskSet ms = state_.editor.adjust.masks();
    if (idx < 0 || idx >= static_cast<int>(ms.size()))
      return;
    const int part = idx == selMask(state_) ? selPart(state_) : 0;
    fn(ms[static_cast<size_t>(idx)]);
    state_.editor.adjust.setMasks(ms, control < 0
                                  ? -1
                                  : (idx * static_cast<int>(kMaxMaskParts) +
                                     part) * kMaskCtlStride +
                                        control);
  }

  // A one-off change to the selected mask (toggle, reset): its own undo step and
  // an immediate recompute.
  void maskEditDiscrete(const std::function<void(Mask &)> &fn) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    maskEdit(i, fn, -1);
    chain_.refreshImage();
    state_.editor.invalidate();
  }

  void renameSelectedMask(const std::string &typed) {
    const std::string s = sanitizeMaskName(typed);
    if (state_.ui.names.mask &&
        state_.ui.names.mask->text !=
            s) { // the cap (or a stripped character) changed what was typed
      state_.ui.names.mask->text = s;
      state_.ui.names.mask->cursor = std::min(state_.ui.names.mask->cursor, s.size());
      state_.ui.names.mask->dirty = true;
    }
    // Typing folds into one undo step (until Enter / another edit).
    maskEdit(selMask(state_), [&](Mask &m) { m.name = s; }, kMaskCtlName);
    state_.editor.invalidate();
  }

  // ---- Mask list operations: duplicate, reorder, copy / paste effects ----
  // A copy of the selected mask (shapes and effects) right after it, selected.
  void duplicateSelectedMask() { 
    const int i = selMask(state_);
    if (i < 0)
      return;
    MaskSet ms = state_.editor.adjust.masks();
    if (ms.size() >= kMaxMasks) {
      ui_.setStatus("Mask limit reached (" + std::to_string(kMaxMasks) + ")", true);
      return;
    }
    Mask copy = ms[static_cast<size_t>(i)];
    if (!maskNameBlank(copy.name))
      copy.name = sanitizeMaskName(copy.name + " copy");
    ms.insert(ms.begin() + i + 1, copy);
    state_.editor.adjust.setMasks(ms, -1);
    selectMask(i + 1);
    state_.editor.mask.part = 0;
    chain_.refreshImage();
    state_.editor.invalidate();
  }

  // Masks apply in list order (later ones on top, and a luminosity range sees
  // the result of the masks before it), so order matters. dir = -1 up, +1 down.
  void moveSelectedMask(int dir) {
    const int i = selMask(state_);
    const int j = i + dir;
    MaskSet ms = state_.editor.adjust.masks();
    if (i < 0 || j < 0 || j >= static_cast<int>(ms.size()))
      return;
    std::swap(ms[static_cast<size_t>(i)], ms[static_cast<size_t>(j)]);
    state_.editor.adjust.setMasks(ms, -1);
    selectMask(j);
    chain_.refreshImage();
    state_.editor.invalidate();
  }

  void copyMaskEffects() {
    const Mask *m = selectedMask(state_);
    if (!m)
      return;
    state_.ui.clipboard.maskEffects =
        MaskEffects{m->amount, m->adj, m->mix, m->grade, m->curves};
    ui_.setStatus("Mask effects copied", false);
  }

  void pasteMaskEffects() {
    if (!state_.ui.clipboard.maskEffects) {
      ui_.setStatus("Copy a mask's effects first", true);
      return;
    }
    const MaskEffects fx = *state_.ui.clipboard.maskEffects;
    maskEditDiscrete([&](Mask &m) {
      m.amount = fx.amount;
      m.adj = fx.adj;
      m.mix = fx.mix;
      m.grade = fx.grade;
      m.curves = fx.curves;
    });
  }

  // ---- Parts: combining shapes inside the selected mask ----
  // Adds a part of kind `t` (joined with Add; change it with setPartOp) and
  // selects it. The combined result is what matters from here on, so the tint
  // is switched on.
  void addPart(MaskType t) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    const auto shape = newMaskShape(t);
    if (!shape)
      return;
    MaskSet ms = state_.editor.adjust.masks();
    Mask &m = ms[static_cast<size_t>(i)];
    if (m.parts.size() >= kMaxMaskParts) {
      ui_.setStatus("Part limit reached (" + std::to_string(kMaxMaskParts) + ")",
                true);
      return;
    }
    m.parts.push_back(MaskPart{*shape, MaskOp::Add});
    state_.editor.adjust.setMasks(ms, -1);
    state_.editor.mask.part = static_cast<int>(m.parts.size()) - 1;
    state_.editor.maskShowTint = true;
    chain_.refreshImage();
    state_.editor.invalidate();

    if (t == MaskType::Object)
      objectPrefetch();
  }

  // How the selected part joins the ones before it (the first part has none).
  void setPartOp(MaskOp op) {
    const size_t j = static_cast<size_t>(selPart(state_));
    if (j == 0)
      return;
    maskEditDiscrete([&](Mask &m) {
      if (j < m.parts.size())
        m.parts[j].op = op;
    });
  }

  void removeSelectedPart() {
    const Mask *sm = selectedMask(state_);
    if (!sm || sm->parts.size() <= 1)
      return;
    const size_t j = static_cast<size_t>(selPart(state_));
    maskEditDiscrete([&](Mask &m) {
      if (m.parts.size() > 1 && j < m.parts.size())
        m.parts.erase(m.parts.begin() + static_cast<std::ptrdiff_t>(j));
    });
    state_.editor.mask.part = static_cast<int>(j) - 1; // the one before; selPart clamps
    state_.editor.invalidate();
  }

  // A drag on the canvas or a mask slider ended: leave the low-res preview and
  // ask for one full-resolution render (PictureChain::endDrag, as LookController::endGradeDrag).
  void maskEndDrag() {
    state_.editor.mask.drag = MaskUi::Drag::None;
    state_.editor.adjust.endMaskEdit();
    chain_.endDrag();
  }

  void maskCurvePress(float lx, float ly) {
    if (!state_.editor.chain.original || !selectedMask(state_))
      return;
    CurvePoints pts = maskCurveCopy(state_);
    int hit = mcHit(pts, lx, ly);
    state_.ui.maskPane.curveGrabDx = state_.ui.maskPane.curveGrabDy = 0.0f;
    if (hit >= 0) {
      const CurvePoint m = mcFromLocal(lx, ly);
      state_.ui.maskPane.curveGrabDx = pts[static_cast<size_t>(hit)].x - m.x;
      state_.ui.maskPane.curveGrabDy = pts[static_cast<size_t>(hit)].y - m.y;
    } else {
      if (pts.size() >= kCurveMaxPoints)
        return;
      const CurvePoint m = mcFromLocal(lx, ly);
      hit = curveInsert(pts, m.x, m.y);
      if (hit < 0)
        return;
      maskCurveCommit(pts, true); // the drag that follows folds into this step
      state_.editor.chain.adjustDirty = true;
    }
    state_.ui.maskPane.curveActive = hit;
    state_.ui.maskPane.curveUiDirty = true;
  }

  void maskCurveDrag(float lx, float ly) {
    if (state_.ui.maskPane.curveActive < 0 || !state_.editor.chain.original || !selectedMask(state_))
      return;
    CurvePoints pts = maskCurveCopy(state_);
    if (state_.ui.maskPane.curveActive >= static_cast<int>(pts.size()))
      return;
    const CurvePoint m = mcFromLocal(lx, ly);
    const CurvePoints before = pts;
    curveMovePoint(pts, state_.ui.maskPane.curveActive, m.x + state_.ui.maskPane.curveGrabDx,
                   m.y + state_.ui.maskPane.curveGrabDy);
    if (pts == before)
      return;
    maskCurveCommit(pts, true);
    chain_.beginDrag(false); // switches recompute+paint to the preview
                                        // path
    state_.editor.chain.adjustDirty = true;
  }

  void maskCurveEnd() {
    state_.ui.maskPane.curveActive = -1;
    state_.ui.maskPane.curveUiDirty = true;
    state_.editor.adjust.endMaskEdit();
    chain_.endDrag(); // leave preview mode: one full-resolution recompute
  }

  void maskCurveRightPress(float lx, float ly) {
    if (!state_.editor.chain.original || !selectedMask(state_))
      return;
    CurvePoints pts = maskCurveCopy(state_);
    if (curveRemove(pts, mcHit(pts, lx, ly))) {
      maskCurveCommit(pts, false);
      state_.editor.chain.adjustDirty = true;
    }
  }

  void maskPress(float lx, float ly) {
    if (!maskToolActive(state_))
      return;
    state_.editor.mask.drag = MaskUi::Drag::None;
    const MaskSet &ms = state_.editor.adjust.masks();
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    const float px = lx / state_.editor.view.zoom, py = ly / state_.editor.view.zoom;
    const int sel = selMask(state_);
    const int selP = selPart(state_);
    const int nMasks = static_cast<int>(ms.size());
    const auto partCount = [&](int i) {
      return static_cast<int>(ms[static_cast<size_t>(i)].parts.size());
    };
    const auto partAt = [&](int i, int j) -> const MaskPart & {
      return ms[static_cast<size_t>(i)].parts[static_cast<size_t>(j)];
    };
    // With a brush part selected every press paints (pick another part from
    // the list, or its pin if it is a brush).
    if (sel >= 0 && partCount(sel) > 0 &&
        std::holds_alternative<BrushShape>(partAt(sel, selP).shape)) {
      bool picked = false;
      for (int i = nMasks - 1; i >= 0 && !picked; --i)
        for (int j = partCount(i) - 1; j >= 0 && !picked; --j) {
          if (i == sel && j == selP)
            continue;
          if (const auto bv = brushInView(partAt(i, j), frame))
            if (brushPinHit(state_, *bv, px, py)) {
              selectMask(i);
              state_.editor.mask.part = j;
              state_.editor.invalidate();
              picked = true;
            }
        }
      if (!picked)
        brushBegin(px, py);
      return;
    }

    if (sel >= 0 && partCount(sel) > 0 &&
        std::holds_alternative<ObjectShape>(partAt(sel, selP).shape)) {
      objectPress(lx, ly, false); // every press is a prompt, like a brush
      return;
    }
    // Polygon: every press edits the outline (see "Polygon / lasso tool").
    if (sel >= 0 && partCount(sel) > 0 &&
        std::holds_alternative<PolygonShape>(partAt(sel, selP).shape)) {
      polygonBegin(px, py);
      return;
    }
    // Color Range: every press samples a new color (like a brush, no handles).
    if (sel >= 0 && partCount(sel) > 0 &&
        std::holds_alternative<ColorRangeShape>(partAt(sel, selP).shape)) {
      colorRangePress(px, py);
      return;
    }
    // Tries part `j` of mask `i`; on a hit selects it and starts the matching
    // drag.
    auto tryPart = [&](int i, int j, bool isSelected) -> bool {
      const MaskPart &m = partAt(i, j);
      int hit = kMaskHitNone;
      float shapeCx = 0, shapeCy = 0; // center, fraction of the picture
      if (const auto rv = radialInView(m, frame)) {
        hit = maskHit(state_, *rv, px, py, isSelected);
        shapeCx = rv->cx;
        shapeCy = rv->cy;
      } else if (const auto lv = linearInView(m, frame)) {
        hit = linearHit(state_, *lv, px, py, isSelected);
        shapeCx = lv->cx;
        shapeCy = lv->cy;
      } else if (const auto bv = brushInView(m, frame)) {
        // Nothing to grab on a brush: its pin only selects it.
        if (!brushPinHit(state_, *bv, px, py))
          return false;
        selectMask(i);
        state_.editor.mask.part = j;
        state_.editor.invalidate();
        return true;
      } else if (const auto qv = rectInView(m, frame)) {
        hit = rectHit(state_, *qv, px, py, isSelected);
        shapeCx = qv->cx;
        shapeCy = qv->cy;
      } else if (const auto pv = polygonInView(m, frame)) {
        // An unselected polygon is only picked (its vertices are edited once
        // it is selected).
        if (!polygonBodyHit(state_, *pv, px, py))
          return false;
        selectMask(i);
        state_.editor.mask.part = j;
        state_.editor.invalidate();
        return true;
      }
      if (hit == kMaskHitNone)
        return false;
      selectMask(i);
      state_.editor.mask.part = j;
      if (hit == kMaskHitX) {
        state_.editor.mask.drag = MaskUi::Drag::ResizeX;
      } else if (hit == kMaskHitY) {
        state_.editor.mask.drag = MaskUi::Drag::ResizeY;
      } else if (hit == kMaskHitLinEnd) {
        state_.editor.mask.drag = MaskUi::Drag::LinEnd;
      } else if (hit == kMaskHitLinStart) {
        state_.editor.mask.drag = MaskUi::Drag::LinStart;
      } else {
        state_.editor.mask.drag = MaskUi::Drag::Move;
        state_.editor.mask.grabX = px - shapeCx * state_.editor.docWidth();
        state_.editor.mask.grabY = py - shapeCy * state_.editor.docHeight();
      }
      state_.editor.invalidate();
      return true;
    };
    if (sel >= 0 && partCount(sel) > 0 && tryPart(sel, selP, true))
      return;
    // The selected mask's other parts next (last part first), so a click on one
    // of them picks that part rather than a mask underneath.
    if (sel >= 0)
      for (int j = partCount(sel) - 1; j >= 0; --j)
        if (j != selP && tryPart(sel, j, false))
          return;
    // Otherwise clicking inside another mask selects it (topmost first).
    for (int i = nMasks - 1; i >= 0; --i) {
      if (i == sel)
        continue;
      for (int j = partCount(i) - 1; j >= 0; --j)
        if (tryPart(i, j, false))
          return;
    }
  }

  void maskDrag(float lx, float ly) {
    if (!maskToolActive(state_) || state_.editor.mask.drag == MaskUi::Drag::None)
      return;
    const int i = selMask(state_);
    if (i < 0)
      return;
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    const float px = lx / state_.editor.view.zoom, py = ly / state_.editor.view.zoom;
    const MaskUi::Drag d = state_.editor.mask.drag;
    if (d == MaskUi::Drag::Paint) {
      brushDragTo(px, py);
      return;
    }
    if (d == MaskUi::Drag::PolyVertex || d == MaskUi::Drag::PolyMove ||
        d == MaskUi::Drag::Lasso) {
      polygonDragTo(px, py, d);
      return;
    }
    const float grabX = state_.editor.mask.grabX, grabY = state_.editor.mask.grabY;
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    const size_t part = static_cast<size_t>(selPart(state_));
    maskEdit(
        i,
        [&](Mask &m) {
          editRadialInView(m, part, frame, [&](RadialShape &r) {
            if (d == MaskUi::Drag::Move) {
              r.cx = std::clamp((px - grabX) / W, 0.0f, 1.0f);
              r.cy = std::clamp((py - grabY) / H, 0.0f, 1.0f);
            } else {
              // Distance of the pointer from the center along the rotated axis.
              const MaskGeom g = radialGeom(state_, r);
              const float dx = px - g.cx, dy = py - g.cy;
              if (d == MaskUi::Drag::ResizeX)
                r.rx = std::clamp(std::fabs(dx * g.c + dy * g.s) / g.S,
                                  kMaskMinRadius, kMaskMaxRadius);
              else
                r.ry = std::clamp(std::fabs(-dx * g.s + dy * g.c) / g.S,
                                  kMaskMinRadius, kMaskMaxRadius);
            }
          });
          editShapeInView<RectShape>(m, part, frame, [&](RectShape &r) {
            if (d == MaskUi::Drag::Move) {
              r.cx = std::clamp((px - grabX) / W, 0.0f, 1.0f);
              r.cy = std::clamp((py - grabY) / H, 0.0f, 1.0f);
            } else {
              // Distance of the pointer from the center along the rotated axis.
              const MaskGeom g = rectGeom(state_, r);
              const float dx = px - g.cx, dy = py - g.cy;
              if (d == MaskUi::Drag::ResizeX)
                r.rx = std::clamp(std::fabs(dx * g.c + dy * g.s) / g.S,
                                  kMaskMinRadius, kMaskMaxRadius);
              else if (d == MaskUi::Drag::ResizeY)
                r.ry = std::clamp(std::fabs(-dx * g.s + dy * g.c) / g.S,
                                  kMaskMinRadius, kMaskMaxRadius);
            }
          });
          editLinearInView(m, part, frame, [&](LinearShape &l) {
            if (d == MaskUi::Drag::Move) {
              l.cx = std::clamp((px - grabX) / W, 0.0f, 1.0f);
              l.cy = std::clamp((py - grabY) / H, 0.0f, 1.0f);
            } else {
              // Dragging a line's handle sets the half length AND turns the
              // axis so the handle stays under the pointer (the start handle
              // is on the opposite side of the center, so its pull is negated).
              const LinGeom g = linearGeom(state_, l);
              const float sign = d == MaskUi::Drag::LinEnd ? 1.0f : -1.0f;
              const float dx = (px - g.cx) * sign, dy = (py - g.cy) * sign;
              const float dist = std::hypot(dx, dy);
              l.len = std::clamp(dist / g.S, kMaskMinRadius, kMaskMaxRadius);
              if (dist > 1e-3f)
                l.angle = std::atan2(dy, dx) * (180.0f / 3.14159265358979f);
            }
          });
        },
        d == MaskUi::Drag::Move      ? kMaskCtlMove
        : d == MaskUi::Drag::ResizeX ? kMaskCtlResizeX
        : d == MaskUi::Drag::ResizeY ? kMaskCtlResizeY
        : d == MaskUi::Drag::LinEnd  ? kMaskCtlLinEnd
                                     : kMaskCtlLinStart);
    chain_.beginDrag(false); // recompute on the cheap preview path while
                                        // held
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate(); // the overlay follows the pointer
  }

  // Right-click on a vertex of the selected polygon removes it.
  void polygonRightPress(float lx, float ly) {
    if (!maskToolActive(state_) || !selectedIsPolygon(state_))
      return;
    const int i = selMask(state_);
    if (i < 0)
      return;
    const size_t part = static_cast<size_t>(selPart(state_));
    const MaskSet &ms = state_.editor.adjust.masks();
    if (part >= ms[static_cast<size_t>(i)].parts.size())
      return;
    const auto view = polygonInView(ms[static_cast<size_t>(i)].parts[part],
                                    state_.editor.adjust.geoFrame());
    if (!view)
      return;
    const float px = lx / state_.editor.view.zoom, py = ly / state_.editor.view.zoom;
    const int vi = polyVertexAt(state_, polyDocPts(state_, *view), px, py);
    if (vi < 0)
      return;
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    maskEditDiscrete([&](Mask &m) {
      editShapeInView<PolygonShape>(m, part, frame, [&](PolygonShape &s) {
        if (static_cast<size_t>(vi) < s.pts.size())
          s.pts.erase(s.pts.begin() + vi);
      });
    });
  }

  // Polled once per frame from EditorController::pump().
  void collectSegmentJob() {
    if (auto r = workers_.segment.collect())
      adoptSegment(std::move(*r));
  }

  void setSelectedObjectMap(std::shared_ptr<const ObjectMap> m) {
    const size_t part = static_cast<size_t>(selPart(state_));
    maskEditDiscrete([&](Mask &mk) {
      if (part < mk.parts.size())
        if (auto *o = std::get_if<ObjectShape>(&mk.parts[part].shape))
          o->map = m;
    });
    state_.editor.maskShowTint = true;
    state_.editor.invalidate();
  }

  // The "Set test map" button's selection (not a segmenter): pixels brighter than
  // the picture's mean.
  std::shared_ptr<const ObjectMap> makeTestObjectMap() {
    if (!state_.editor.chain.original)
      return nullptr;
    const Image16 &im = *state_.editor.chain.original;
    const int k = std::max(
        1, (std::max(im.width, im.height) + kObjectMapEdge - 1) / kObjectMapEdge);
    const int w = std::max(1, im.width / k), h = std::max(1, im.height / k);
    std::vector<int> luma(static_cast<size_t>(w) * h);
    double sum = 0;
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const uint16_t *p =
            &im.pixels[(static_cast<size_t>(y * k) * im.width + x * k) * 4];
        const int l = luma::y709Q8Round(narrow16(p[0]), narrow16(p[1]), narrow16(p[2]));
        luma[static_cast<size_t>(y) * w + x] = l;
        sum += l;
      }
    const double mean = sum / static_cast<double>(luma.size());
    auto m = std::make_shared<ObjectMap>();
    m->w = w;
    m->h = h;
    m->id = nextObjectMapId();
    m->a.resize(luma.size());
    for (size_t i = 0; i < luma.size(); ++i)
      m->a[i] = luma[i] > mean ? 255 : 0;
    return m;
  }

  void clearSelectedObject() {
    workers_.segment.invalidate();
    state_.editor.mask.objPending = {};
    const size_t part = static_cast<size_t>(selPart(state_));
    maskEditDiscrete([part](Mask &m) {
      if (part < m.parts.size())
        if (auto *o = std::get_if<ObjectShape>(&m.parts[part].shape)) {
          o->map.reset();
          o->prompts.clear();
        }
    });
  }

  // A click on the picture with an object part selected. Left click adds a
  // point (foreground, or background if "Click adds Background" is on);
  // right click adds the opposite kind; clicking an existing dot removes it.
  void objectPress(float lx, float ly, bool rightClick) {
    ui_.closeMenus();
    if (!maskToolActive(state_) || !selectedIsObject(state_) || !state_.editor.chain.original)
      return;
    const int mask = selMask(state_), part = selPart(state_);
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    const float px = lx / state_.editor.view.zoom, py = ly / state_.editor.view.zoom;
    std::vector<ObjectPrompt> prompts = objectCurrentPrompts(state_, mask, part);

    // Existing dot under the pointer -> remove it.
    const float tol = kMaskHitPx / state_.editor.view.zoom;
    bool removed = false;
    for (size_t k = 0; k < prompts.size(); ++k) {
      double sx, sy;
      frame.toSrc(prompts[k].x * frame.origW, prompts[k].y * frame.origH, sx, sy);
      if (std::hypot(sx / frame.srcW * W - px, sy / frame.srcH * H - py) <= tol) {
        prompts.erase(prompts.begin() + static_cast<std::ptrdiff_t>(k));
        removed = true;
        break;
      }
    }
    if (!removed) {
      double ox, oy; // view -> original
      frame.toOrig(px / W * frame.srcW, py / H * frame.srcH, ox, oy);
      if (ox < 0 || oy < 0 || ox >= frame.origW || oy >= frame.origH)
        return; // outside the picture (straighten's empty corners)
      ObjectPrompt p;
      p.x = static_cast<float>(ox / frame.origW);
      p.y = static_cast<float>(oy / frame.origH);
      p.fg = (rightClick != state_.editor.mask.objBg) ? false : true;
      // left + objBg=false -> fg; left + objBg=true -> bg;
      // right + objBg=false -> bg; right + objBg=true -> fg
      prompts.push_back(p);
    }
    if (prompts.empty()) { // last dot removed: nothing selected any more
      clearSelectedObject();
      return;
    }
    SegmentRequest req;
    req.image = state_.editor.chain.original;
    req.imageKey = state_.editor.imageSerial;
    req.prompts = prompts;
    req.maskIdx = mask;
    req.part = part;
    state_.editor.mask.objPending = {mask, part, std::move(prompts)};
    workers_.segment.submit(std::move(req));
    ui_.setStatus(state_.editor.mask.encodedKey == state_.editor.imageSerial
                  ? "Selecting object..."
                  : "Analyzing image (first selection takes a moment)...",
              false);
    state_.editor.invalidate();
  }

  void addMask(MaskType t) {
    if (!state_.editor.chain.original)
      return;
    MaskSet ms = state_.editor.adjust.masks();
    if (ms.size() >= kMaxMasks) {
      ui_.setStatus("Mask limit reached (" + std::to_string(kMaxMasks) + ")", true);
      return;
    }
    const auto shape = newMaskShape(t);
    if (!shape)
      return;
    Mask m;
    m.parts.push_back(MaskPart{*shape, MaskOp::Add});
    ms.push_back(std::move(m));
    state_.editor.adjust.setMasks(ms, -1);
    selectMask(static_cast<int>(ms.size()) - 1);
    state_.editor.mask.part = 0;
    // A new mask has no sliders moved yet, so no pixels change: overlay only.
    state_.editor.invalidate();

    if (t == MaskType::Object)
      objectPrefetch();
  }

  void deleteSelectedMask() {
    const int i = selMask(state_);
    if (i < 0)
      return;
    MaskSet ms = state_.editor.adjust.masks();
    ms.erase(ms.begin() + i);
    state_.editor.adjust.setMasks(ms, -1);
    selectMask(std::min(i, static_cast<int>(ms.size()) - 1),
               /*force=*/true); // the next mask slid into index i
    state_.editor.mask.part = 0;
    chain_.refreshImage();
    state_.editor.invalidate();
  }

private:
  State &state_;
  Workers &workers_;
  PictureChain &chain_;
  UiController &ui_;

  // ---- Overlay cache steps: each compares its key and rebuilds only on a miss.
  // On a picture that cannot be built they drop the stored bitmap, so the
  // painter draws nothing rather than a stale one.

  // The small stand-in for `source` the luminosity tints are computed on.
  std::shared_ptr<Image16> refreshLumBase() {
    const std::shared_ptr<Image16> src = state_.editor.chain.source;
    MaskUi &u = state_.editor.mask;
    if (!src || src->width <= 0 || src->height <= 0)
      return nullptr;
    if (u.lumBase && sameOwner(u.lumBaseSrc, src))
      return u.lumBase;
    std::shared_ptr<Image16> base = makeLumTintBase(src);
    if (!base)
      return nullptr;
    u.lumBase = base;
    u.lumBaseSrc = src;
    return base;
  }

  // Cached until the strokes or the picture's size change (the shape is
  // compared, which is cheap next to rasterizing it).
  void refreshBrushTint(const BrushShape &b, bool invert) {
    MaskUi &u = state_.editor.mask;
    int tw = 0, th = 0;
    brushTintSize(state_, tw, th);
    if (u.tint && u.tint->width == tw && u.tint->height == th && u.tintInvert == invert &&
        u.tintShape == b)
      return;
    u.tint = buildBrushTint(state_, b, invert, tw, th);
    u.tintShape = b;
    u.tintInvert = invert;
  }

  // Cached until the shape, the picture's pixels or the mask's place in the
  // list change.
  void refreshLumTint(const LuminosityShape &s, bool invert, int sel) {
    MaskUi &u = state_.editor.mask;
    if (u.lumTint && u.lumSel == sel && u.lumInvert == invert && u.lumShape == s &&
        sameOwner(u.lumKeyImage, state_.editor.chain.image) &&
        sameOwner(u.lumKeyPreview, state_.editor.chain.previewImage))
      return;
    const auto base = refreshLumBase();
    u.lumTint = base ? buildLumTint(state_, *base, s, invert, sel) : nullptr;
    if (!u.lumTint)
      return;
    u.lumShape = s;
    u.lumInvert = invert;
    u.lumSel = sel;
    u.lumKeyImage = state_.editor.chain.image;
    u.lumKeyPreview = state_.editor.chain.previewImage;
  }

  // Cached on the parts in their in-view form.
  void refreshCompTint(const Mask &m, int sel) {
    MaskUi &u = state_.editor.mask;
    CompTintKey k = compTintKey(state_, m);
    if (u.compTint && u.compSel == sel && u.compInvert == m.invert &&
        u.compUsesPix == k.usesPix && u.compParts == k.view &&
        (k.usesPix ? (sameOwner(u.compKeyImage, state_.editor.chain.image) &&
                      sameOwner(u.compKeyPreview, state_.editor.chain.previewImage))
                   : (u.compW == k.tw && u.compH == k.th)))
      return;
    const std::shared_ptr<Image16> base = k.usesPix ? refreshLumBase() : nullptr;
    u.compTint = buildCompTint(state_, m, k, sel, base.get());
    if (!u.compTint)
      return;
    u.compParts = std::move(k.view);
    u.compInvert = m.invert;
    u.compUsesPix = k.usesPix;
    u.compSel = sel;
    u.compW = k.tw;
    u.compH = k.th;
    u.compKeyImage = state_.editor.chain.image;
    u.compKeyPreview = state_.editor.chain.previewImage;
  }

  // coalesce = true folds a drag into one undo step; false = its own step.
  void maskCurveCommit(const CurvePoints &pts, bool coalesce) {
    const CurveChannel ch = state_.ui.maskPane.curveCh;
    maskEdit(
        selMask(state_), [&](Mask &m) { m.curves[static_cast<size_t>(ch)] = pts; },
        coalesce ? kMaskCtlCurve + static_cast<int>(ch) : -1);
  }

  void brushBegin(float px, float py) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    const size_t part = static_cast<size_t>(selPart(state_));
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    const MaskUi &u = state_.editor.mask;
    BrushStroke st;
    st.erase = u.brushErase;
    st.size = BrushShape::sizeFromSource(
        u.brushSize, frame, BrushShape::pointFromSource(BrushPt{px / W, py / H}, frame));
    st.feather = u.brushFeather;
    st.density = u.brushDensity;
    st.flow = u.brushFlow;
    st.pts.push_back(BrushShape::pointFromSource(BrushPt{px / W, py / H}, frame));
    bool full = false;
    maskEdit(
        i,
        [&](Mask &m) {
          auto *b = part < m.parts.size()
                        ? std::get_if<BrushShape>(&m.parts[part].shape)
                        : nullptr;
          if (!b)
            return;
          if (b->strokes.size() >= kBrushMaxStrokes) {
            full = true;
            return;
          }
          b->strokes.push_back(std::move(st));
        },
        kMaskCtlBrush);
    if (full) {
      ui_.setStatus("Brush stroke limit reached (" +
                    std::to_string(kBrushMaxStrokes) + ")",
                true);
      return;
    }
    state_.editor.mask.drag = MaskUi::Drag::Paint;
    state_.editor.mask.lastX = state_.editor.mask.curX = px;
    state_.editor.mask.lastY = state_.editor.mask.curY = py;
    chain_.beginDrag(false); // recompute on the cheap preview path while
                                        // held
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate();
  }

  void brushDragTo(float px, float py) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    MaskUi &u = state_.editor.mask;
    const size_t part = static_cast<size_t>(selPart(state_));
    u.curX = px;
    u.curY = py;
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    const float rad = u.brushSize * std::min(W, H);
    // Skip points closer than a fraction of the radius: they add nothing to the
    // rendered stroke and would only bloat it (and every undo snapshot).
    const float gap = std::max(rad * kBrushPointGap, 0.5f / state_.editor.view.zoom);
    if (std::hypot(px - u.lastX, py - u.lastY) >= gap) {
      const GeoFrame frame = state_.editor.adjust.geoFrame();
      const BrushPt pt =
          BrushShape::pointFromSource(BrushPt{px / W, py / H}, frame);
      maskEdit(
          i,
          [&](Mask &m) {
            auto *b = part < m.parts.size()
                          ? std::get_if<BrushShape>(&m.parts[part].shape)
                          : nullptr;
            if (!b || b->strokes.empty())
              return;
            auto &pts = b->strokes.back().pts;
            if (pts.size() < kBrushMaxPoints)
              pts.push_back(pt);
          },
          kMaskCtlBrush);
      u.lastX = px;
      u.lastY = py;
      chain_.beginDrag(false);
      state_.editor.chain.adjustDirty = true;
    }
    state_.editor.invalidate(); // the cursor ring follows the pointer
  }

  void colorRangePress(float px, float py) {
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    if (W <= 0 || H <= 0)
      return;
    const auto c = samplePreMaskColor(state_, selMask(state_), px / W, py / H);
    if (!c)
      return;
    const size_t part = static_cast<size_t>(selPart(state_));
    maskEditDiscrete([&](Mask &m) {
      if (part < m.parts.size())
        if (auto *s = std::get_if<ColorRangeShape>(&m.parts[part].shape)) {
          s->set = true;
          s->r = (*c)[0];
          s->g = (*c)[1];
          s->b = (*c)[2];
        }
    });
  }

  void polygonEditPts(int mask, size_t part, int control,
                 const std::function<void(std::vector<PolyPt> &)> &fn) {
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    maskEdit(
        mask,
        [&](Mask &m) {
          editShapeInView<PolygonShape>(m, part, frame,
                                        [&](PolygonShape &s) { fn(s.pts); });
        },
        control);
  }

  void polygonDirty() {
    chain_.beginDrag(false); // recompute on the cheap preview path while
                                        // held
    state_.editor.chain.adjustDirty = true;
    state_.editor.invalidate();
  }

  void polygonBegin(float px, float py) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    const size_t part = static_cast<size_t>(selPart(state_));
    const MaskSet &ms = state_.editor.adjust.masks();
    if (part >= ms[static_cast<size_t>(i)].parts.size())
      return;
    const GeoFrame frame = state_.editor.adjust.geoFrame();
    const auto view =
        polygonInView(ms[static_cast<size_t>(i)].parts[part], frame);
    if (!view)
      return;
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    if (W <= 0 || H <= 0)
      return;
    MaskUi &u = state_.editor.mask;
    const std::vector<PolyPt> dp = polyDocPts(state_, *view);
    const PolyPt here{polyClampCoord(px / W), polyClampCoord(py / H)};

    if (u.polyLasso) { // a new outline, drawn by dragging
      u.lassoRaw.clear();
      u.lassoRaw.push_back(PolyPt{px, py});
      polygonEditPts(i, part, kMaskCtlPolyLasso,
                     [&](std::vector<PolyPt> &pts) { pts.assign(1, here); });
      u.drag = MaskUi::Drag::Lasso;
      polygonDirty();
      return;
    }

    const int vi = polyVertexAt(state_, dp, px, py);
    if (vi >= 0) { // grab a vertex
      u.drag = MaskUi::Drag::PolyVertex;
      u.polyIdx = vi;
      state_.editor.invalidate();
      return;
    }

    // Where would a new vertex go? Into the nearest side of a closed outline,
    // else at the end.
    int edge = -1;
    float qx = 0, qy = 0;
    const float dist = polyNearestEdge(dp, px, py, &edge, &qx, &qy);
    const bool closed = dp.size() >= 3;
    const float tol = kMaskHitPx / state_.editor.view.zoom;
    const auto insertAt = [&](size_t at, PolyPt p) {
      bool full = false;
      polygonEditPts(i, part, kMaskCtlPolyVertex, [&](std::vector<PolyPt> &pts) {
        if (pts.size() >= kPolyMaxPoints) {
          full = true;
          return;
        }
        pts.insert(pts.begin() +
                       static_cast<std::ptrdiff_t>(std::min(at, pts.size())),
                   p);
      });
      if (full) {
        ui_.setStatus("Polygon point limit reached (" +
                      std::to_string(kPolyMaxPoints) + ")",
                  true);
        return;
      }
      u.drag = MaskUi::Drag::PolyVertex;
      u.polyIdx = static_cast<int>(at);
      polygonDirty();
    };
    if (closed && edge >= 0 && dist <= tol) { // on a side: split it there
      insertAt(static_cast<size_t>(edge) + 1,
               PolyPt{polyClampCoord(qx / W), polyClampCoord(qy / H)});
      return;
    }
    if (closed && polyContains(dp, px, py)) { // inside: move the whole polygon
      u.drag = MaskUi::Drag::PolyMove;
      u.lastX = px;
      u.lastY = py;
      state_.editor.invalidate();
      return;
    }
    if (closed && edge >= 0)
      insertAt(static_cast<size_t>(edge) + 1, here); // outside: grow toward it
    else
      insertAt(view->pts.size(), here); // fewer than 3 points: append
  }

  void polygonDragTo(float px, float py, MaskUi::Drag d) {
    const int i = selMask(state_);
    if (i < 0)
      return;
    MaskUi &u = state_.editor.mask;
    const size_t part = static_cast<size_t>(selPart(state_));
    const float W = state_.editor.docWidth(), H = state_.editor.docHeight();
    if (W <= 0 || H <= 0)
      return;
    if (d == MaskUi::Drag::PolyVertex) {
      const size_t k = static_cast<size_t>(std::max(u.polyIdx, 0));
      const PolyPt p{polyClampCoord(px / W), polyClampCoord(py / H)};
      polygonEditPts(i, part, kMaskCtlPolyVertex, [&](std::vector<PolyPt> &pts) {
        if (k < pts.size())
          pts[k] = p;
      });
    } else if (d == MaskUi::Drag::PolyMove) {
      float dx = (px - u.lastX) / W, dy = (py - u.lastY) / H;
      polygonEditPts(i, part, kMaskCtlPolyMove, [&](std::vector<PolyPt> &pts) {
        if (pts.empty())
          return;
        float x0 = pts[0].x, x1 = x0, y0 = pts[0].y, y1 = y0;
        for (const PolyPt &p : pts) {
          x0 = std::min(x0, p.x);
          x1 = std::max(x1, p.x);
          y0 = std::min(y0, p.y);
          y1 = std::max(y1, p.y);
        }
        // Keep the whole outline within reach of the picture.
        dx = std::clamp(dx, kPolyClampLo - x0, kPolyClampHi - x1);
        dy = std::clamp(dy, kPolyClampLo - y0, kPolyClampHi - y1);
        for (PolyPt &p : pts) {
          p.x += dx;
          p.y += dy;
        }
      });
      u.lastX += dx * W; // by what was really applied, so a clamped edge
      u.lastY += dy * H; // does not build up a debt
    } else if (d == MaskUi::Drag::Lasso) {
      const float gap = kLassoTolPx / state_.editor.view.zoom;
      if (!u.lassoRaw.empty() &&
          std::hypot(px - u.lassoRaw.back().x, py - u.lassoRaw.back().y) < gap) {
        state_.editor.invalidate();
        return;
      }
      if (u.lassoRaw.size() < kPolyMaxPoints * 8)
        u.lassoRaw.push_back(PolyPt{px, py});
      // Simplify the path so far; loosen the tolerance until it fits.
      float tol = kLassoTolPx / state_.editor.view.zoom;
      std::vector<PolyPt> simple = polySimplify(u.lassoRaw, tol);
      for (int guard = 0; simple.size() > kPolyMaxPoints && guard < 16; ++guard) {
        tol *= 2.0f;
        simple = polySimplify(u.lassoRaw, tol);
      }
      polygonEditPts(i, part, kMaskCtlPolyLasso, [&](std::vector<PolyPt> &pts) {
        pts.clear();
        for (const PolyPt &p : simple)
          pts.push_back(PolyPt{polyClampCoord(p.x / W), polyClampCoord(p.y / H)});
      });
    } else
      return;
    polygonDirty();
  }

  // UI thread: commits a finished segmentation. Prompts and map land in ONE
  // undo step. A result for a mask/part that is gone (deleted, undone away) is
  // dropped.
  void adoptSegment(SegmentWorker::Result &&r) {

    if (r.req.prefetch) {
      if (!r.error.empty())
        ui_.setStatus("Object selection unavailable: " + r.error, true);
      else {
        state_.editor.mask.encodedKey = r.req.imageKey;
        ui_.clearStatus();
      }
      state_.editor.invalidate();
      return;
    }
    state_.editor.mask.objPending = {};
    state_.editor.invalidate();
    if (!r.map) {
      ui_.setStatus("Object selection failed" +
                    (r.error.empty() ? std::string() : ": " + r.error),
                true);
      return;
    }
    MaskSet ms = state_.editor.adjust.masks();
    if (r.req.maskIdx < 0 || r.req.maskIdx >= static_cast<int>(ms.size()))
      return;
    Mask &m = ms[static_cast<size_t>(r.req.maskIdx)];
    if (r.req.part < 0 || r.req.part >= static_cast<int>(m.parts.size()))
      return;
    auto *o =
        std::get_if<ObjectShape>(&m.parts[static_cast<size_t>(r.req.part)].shape);
    if (!o)
      return;
    o->map = r.map;
    o->prompts = std::move(r.req.prompts);
    state_.editor.mask.encodedKey = r.req.imageKey;
    state_.editor.adjust.setMasks(ms, -1);
    ui_.clearStatus();
    state_.editor.chain.adjustDirty = true; // re-render through the normal (drag-safe) path
  }

  void objectPrefetch() {
    if (!state_.editor.chain.original || workers_.segment.outstanding() ||
        state_.editor.mask.encodedKey == state_.editor.imageSerial)
      return;
    SegmentRequest req;
    req.image = state_.editor.chain.original;
    req.imageKey = state_.editor.imageSerial;
    req.prefetch = true;
    workers_.segment.submit(std::move(req));
    ui_.setStatus("Preparing object selection...", false);
  }

  // The starting shape of each kind of mask (nullopt for an unknown kind).
  std::optional<MaskShape> newMaskShape(MaskType t) {
    switch (t) {
    case MaskType::Radial:
      // Centered on the picture as it is shown now.
      return RadialShape::fromSource(RadialShape{}, state_.editor.adjust.geoFrame());
    case MaskType::Linear:
      return LinearShape::fromSource(LinearShape{}, state_.editor.adjust.geoFrame());
    case MaskType::Brush:
      return BrushShape{}; // empty: the first drag on the image paints
    case MaskType::Luminosity:
      return LuminosityShape{}; // not spatial: nothing to place
    case MaskType::Object:
      return ObjectShape{};
    case MaskType::ColorRange:
      return ColorRangeShape{}; // nothing selected until a color is clicked
    case MaskType::Rectangle:
      // Centered on the picture as it is shown now.
      return RectShape::fromSource(RectShape{}, state_.editor.adjust.geoFrame());
    case MaskType::Polygon:
      return PolygonShape{}; // empty: clicks on the image place the vertices
    default:
      return std::nullopt;
    }
  }
};