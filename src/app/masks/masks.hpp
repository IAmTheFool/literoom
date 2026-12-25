// app/masks/masks.hpp: mask UI helpers: overlay color, panel chip width, name-field focus
//
// The selection helpers, the in-view shape helpers and the tint palette are in
// app/shared/mask_select.hpp, the undo control ids in app/shared/mask_ctl.hpp;
// both are included here so the mask UI headers keep seeing them.
#pragma once

#include <algorithm> // std::max
#include <cstdint>   // uint8_t

#include "liteui.hpp" // Color, TextInputState, kScrollbarThickness

#include "app/constants/layout.hpp"  // kMaskPanelPad
#include "app/shared/mask_ctl.hpp"    // kMaskCtl*
#include "app/shared/mask_select.hpp" // selMask, selectedMask, *InView, maskTint, ...
#include "app/state/state.hpp"

// The overlay color with the given alpha.
inline Color maskTintColor(const State &state, uint8_t alpha) {
  const MaskTintRgb &t = maskTint(state);
  return Color{t.r, t.g, t.b, alpha};
}

// Width of one of `n` equal chips / tabs sharing a row of the mask panel.
inline float maskChipW(const State &state, int n) {
  const float inner =
      state.ui.maskPanelW - 2.0f * kMaskPanelPad - kScrollbarThickness;
  return std::max(20.0f, (inner - 4.0f * static_cast<float>(n - 1)) /
                             static_cast<float>(n));
}

// ---- Mask name field ----
// The TextInput keeps its text in a shared state; we hold a pointer to it so
// the field can follow the selected mask (selection change, undo / redo).

// True while a name field has keyboard focus: the global shortcuts that
// would also fire on plain keys (Y, J, Left, Right, Delete...) must stand
// down, or typing a name would toggle views and Delete would delete the mask.
inline bool typingInTextField(const State &state) {
  return (state.ui.names.mask && state.ui.names.mask->focused) ||
         (state.ui.names.preset && state.ui.names.preset->focused) ||
         (state.ui.names.snapshot && state.ui.names.snapshot->focused) ||
         (state.ui.names.cropRatio && state.ui.names.cropRatio->focused);
}
