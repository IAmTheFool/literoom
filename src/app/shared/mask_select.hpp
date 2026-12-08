// app/shared/mask_select.hpp: which mask / part is selected, a part's shape as it sits in the picture
//
// Read-only helpers over State and the engine's mask types, used by both the
// mask controller and the mask UI: selection (clamped on read), "is the
// selected part a brush / polygon / object", the in-view form of a shape, the
// overlay tint palette. No painting, no controller, no App.
#pragma once

#include <algorithm>  // std::clamp
#include <cstddef>    // size_t
#include <cstdint>    // uint8_t
#include <functional> // std::function
#include <optional>   // std::optional, std::nullopt
#include <variant>    // std::get_if
#include <vector>     // std::vector

#include "app/constants/activity.hpp" // kMasksActivity
#include "app/state/state.hpp"
#include "engine/core/geometry.hpp"     // GeoFrame
#include "engine/mask/mask.hpp"         // Mask, MaskSet, MaskPart, MaskType
#include "engine/mask/mask_brush.hpp"   // BrushShape
#include "engine/mask/mask_geom.hpp"    // RadialShape, LinearShape
#include "engine/mask/mask_object.hpp"  // ObjectShape, ObjectPrompt
#include "engine/mask/mask_polygon.hpp" // PolygonShape
#include "engine/mask/mask_rect.hpp"    // RectShape

// ---- Mask overlay color ----
// The tint painted over the picture for the selected mask (radial / linear
// gradients, brush, luminosity, color range and combined bitmaps). One place,
// so every overlay agrees. Session-only: the choice is not saved anywhere.
struct MaskTintRgb {
  uint8_t r, g, b;
  const char *name;
};
inline constexpr MaskTintRgb kMaskTintPalette[] = {{255, 40, 40, "Red"},
                                            {60, 220, 90, "Green"},
                                            {70, 140, 255, "Blue"},
                                            {255, 210, 40, "Yellow"},
                                            {255, 255, 255, "White"}};
inline constexpr int kMaskTintCount =
    static_cast<int>(sizeof(kMaskTintPalette) / sizeof(kMaskTintPalette[0]));

inline const MaskTintRgb &maskTint(const State &state) {
  const int i = std::clamp(state.editor.maskTintColor, 0, kMaskTintCount - 1);
  return kMaskTintPalette[i];
}
inline bool maskToolActive(const State &state) {
  return state.ui.activeActivity == kMasksActivity && state.editor.chain.image != nullptr;
}

// The selected mask's index, or -1. Clamped on read instead of at every place
// that can shrink the list (undo, redo, open, delete); a pure read, the stored
// index is written back by MaskController::clampSelection() once per frame.
inline int selMask(const State &state) {
  const int n = static_cast<int>(state.editor.adjust.masks().size());
  return std::clamp(state.editor.maskSel, -1, n - 1);
}

inline const Mask *selectedMask(const State &state) {
  const int i = selMask(state);
  return i < 0 ? nullptr : &state.editor.adjust.masks()[static_cast<size_t>(i)];
}

// The mask's radial shape as it sits in the picture being shown (see the
// "masks" block: masks are STORED against the original picture). Everything
// on the canvas — outlines, hit tests, drags — works on this form.
// The selected mask's part that the canvas and the shape sliders work on. A
// mask can hold several parts (see MaskComposite); like selMask() this is
// clamped on read, so undo / delete / open never need to fix it up.
inline int selPart(const State &state) {
  const Mask *m = selectedMask(state);
  if (!m || m->parts.empty())
    return 0;
  const int n = static_cast<int>(m->parts.size());
  return std::clamp(state.editor.mask.part, 0, n - 1);
}
inline const MaskPart *selectedPart(const State &state) {
  const Mask *m = selectedMask(state);
  if (!m || m->parts.empty())
    return nullptr;
  return &m->parts[static_cast<size_t>(selPart(state))];
}
inline MaskType selectedPartType(const State &state) {
  const MaskPart *p = selectedPart(state);
  return p ? p->type() : MaskType::Count;
}
inline bool selectedIsBrush(const State &state) { // the SELECTED PART is a brush
  return selectedPartType(state) == MaskType::Brush;
}
inline bool selectedIsPolygon(const State &state) { // the SELECTED PART is a polygon / lasso
  return selectedPartType(state) == MaskType::Polygon;
}
// "Show mask tint": a brush that stands alone has no outline, so it keeps its
// own switch (on by default); everything else shares the common one.
inline bool tintIsBrushOnly(const State &state) {
  const Mask *m = selectedMask(state);
  return m && m->parts.size() == 1 && m->parts[0].type() == MaskType::Brush;
}
inline bool tintOn(const State &state) {
  return tintIsBrushOnly(state) ? state.editor.mask.brushTint
                           : state.editor.maskShowTint;
}
// (MaskController::toggleMaskTint flips it.)

// A part's shape as it sits in the picture being shown (see the "masks" block:
// masks are STORED against the original picture). Everything on the canvas —
// outlines, hit tests, drags — works on this form.
template <class Shape>
inline std::optional<Shape> shapeInView(const MaskPart &p, const GeoFrame &f) {
  if (const auto *r = std::get_if<Shape>(&p.shape))
    return r->toSource(f);
  return std::nullopt;
}
inline std::optional<RadialShape> radialInView(const MaskPart &p,
                                               const GeoFrame &f) {
  return shapeInView<RadialShape>(p, f);
}
inline std::optional<LinearShape> linearInView(const MaskPart &p,
                                               const GeoFrame &f) {
  return shapeInView<LinearShape>(p, f);
}
inline std::optional<BrushShape> brushInView(const MaskPart &p,
                                             const GeoFrame &f) {
  return shapeInView<BrushShape>(p, f);
}
inline std::optional<RectShape> rectInView(const MaskPart &p,
                                           const GeoFrame &f) {
  return shapeInView<RectShape>(p, f);
}
inline std::optional<PolygonShape> polygonInView(const MaskPart &p,
                                                 const GeoFrame &f) {
  return shapeInView<PolygonShape>(p, f);
}

// Edits part `part` of a mask on its in-view form and stores the result back
// (only the fields `fn` changed; see RadialShape::applySourceEdit).
template <class Shape>
inline void editShapeInView(Mask &m, size_t part, const GeoFrame &f,
                            const std::function<void(Shape &)> &fn) {
  if (part >= m.parts.size())
    return;
  auto *stored = std::get_if<Shape>(&m.parts[part].shape);
  if (!stored)
    return;
  const Shape before = stored->toSource(f);
  Shape after = before;
  fn(after);
  stored->applySourceEdit(before, after, f);
}
inline void editRadialInView(Mask &m, size_t part, const GeoFrame &f,
                             const std::function<void(RadialShape &)> &fn) {
  editShapeInView<RadialShape>(m, part, f, fn);
}
inline void editLinearInView(Mask &m, size_t part, const GeoFrame &f,
                             const std::function<void(LinearShape &)> &fn) {
  editShapeInView<LinearShape>(m, part, f, fn);
}

// ---- Object part ----
inline bool selectedIsObject(const State &state) {
  return selectedPartType(state) == MaskType::Object;
}
// The prompts a new click builds on: the ones still being segmented for this
// part, else the committed ones. Original-picture fractions.
inline std::vector<ObjectPrompt> objectCurrentPrompts(const State &state, int mask, int part) {
  const MaskUi::ObjPending &p = state.editor.mask.objPending;
  if (p.mask == mask && p.part == part)
    return p.prompts;
  const MaskSet &ms = state.editor.adjust.masks();
  if (mask < 0 || mask >= static_cast<int>(ms.size()))
    return {};
  const Mask &m = ms[static_cast<size_t>(mask)];
  if (part < 0 || part >= static_cast<int>(m.parts.size()))
    return {};
  if (const auto *o =
          std::get_if<ObjectShape>(&m.parts[static_cast<size_t>(part)].shape))
    return o->prompts;
  return {};
}
