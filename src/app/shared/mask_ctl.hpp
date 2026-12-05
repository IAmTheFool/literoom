// app/shared/mask_ctl.hpp: the mask controls' undo ids and sizes
//
// The "control" part of the undo key a mask edit folds under (see
// MaskController::maskEdit): the ids of the canvas gestures (kMaskCtlMove ...)
// and of the shape sliders, then the Effect tab's. Controller-free, so both the
// mask widgets and MaskController include it.
#pragma once

#include "engine/color/color_mix.hpp" // kMixChanCount, kMixBandCount
#include "engine/core/adjustments.hpp" // AdjId (the static_assert below counts AdjId::Count)

// The Masks pane (activity 7) edits `state.editor.adjust.masks()`. Sliders go through
// buildSliderRow like everywhere else; the shape can also be dragged on the
// canvas (press inside = move, press a square handle = resize).
// Undo key of a mask edit: (mask * kMaxMaskParts + part) * kMaskCtlStride +
// control. Every control id of one mask must be different and below
// kMaskCtlStride, or two controls would fold into one undo step (a
// static_assert below checks it).
inline constexpr int kMaskCtlStride = 1000;
inline constexpr int kMaskCtlMove = 90; // undo-coalescing control ids (see maskEdit)
inline constexpr int kMaskCtlResizeX = 91;
inline constexpr int kMaskCtlResizeY = 92;
inline constexpr int kMaskCtlLinEnd = 93;
inline constexpr int kMaskCtlLinStart = 94;
inline constexpr int kMaskCtlBrush = 95; // one stroke = one undo step
inline constexpr int kMaskCtlLumLo = 96;
inline constexpr int kMaskCtlLumHi = 97;
inline constexpr int kMaskCtlPolyVertex =
    98; // a vertex placed / dragged = one undo step
inline constexpr int kMaskCtlPolyMove = 99;  // dragging the whole polygon
inline constexpr int kMaskCtlPolyLasso = 87; // one freehand lasso = one undo step
inline constexpr int kMaskCtlRange = 84;
inline constexpr int kMaskCtlFeather = 1;
inline constexpr int kMaskCtlAngle = 2;
inline constexpr int kMaskCtlWidth = 3;
inline constexpr int kMaskCtlHeight = 4;
inline constexpr int kMaskCtlLength = 5;
inline constexpr int kMaskCtlAdj =
    100; // + AdjId (100..100+Count-1, clear of every id below)
inline constexpr int kMaskCtlName = 86;

// ---------------- Mask effects: Amount, Color Mix, Grading, Curve ----------
// The Effect tab of the right-hand mask panel. Everything here edits the
// SELECTED mask through maskEdit, so it is undoable and a drag folds into one
// step. The ids below are the "control" part of that undo key: they must stay
// below kMaskCtlStride and differ from the kMaskCtl* ids above.
inline constexpr int kMaskCtlAmount = 6;
inline constexpr int kMaskCtlMix = 30;   // + chan * kMixBandCount + band   (30..53)
inline constexpr int kMaskCtlGrade = 60; // + field * 4 + range             (60..71)
inline constexpr int kMaskCtlBlend = 72;
inline constexpr int kMaskCtlBalance = 73;
inline constexpr int kMaskCtlCurve = 80; // + channel                       (80..83)

// All control ids of one mask, as inclusive ranges. They must not overlap and
// must stay in 0..kMaskCtlStride-1, or two different controls would fold into
// one undo step. (Adj used to be 10+AdjId, which overlapped the Color Mixer
// ids.)
static_assert(
    [] {
      struct R {
        int lo, hi;
      };
      constexpr int kMixN = static_cast<int>(kMixChanCount * kMixBandCount);
      constexpr R r[] = {
          {kMaskCtlFeather, kMaskCtlFeather},
          {kMaskCtlAngle, kMaskCtlAngle},
          {kMaskCtlWidth, kMaskCtlWidth},
          {kMaskCtlHeight, kMaskCtlHeight},
          {kMaskCtlLength, kMaskCtlLength},
          {kMaskCtlAmount, kMaskCtlAmount},
          {kMaskCtlMix, kMaskCtlMix + kMixN - 1},
          {kMaskCtlGrade, kMaskCtlGrade + 11},
          {kMaskCtlBlend, kMaskCtlBlend},
          {kMaskCtlBalance, kMaskCtlBalance},
          {kMaskCtlCurve, kMaskCtlCurve + 3},
          {kMaskCtlRange, kMaskCtlRange},
          {kMaskCtlName, kMaskCtlName},
          {kMaskCtlMove, kMaskCtlMove},
          {kMaskCtlResizeX, kMaskCtlResizeX},
          {kMaskCtlResizeY, kMaskCtlResizeY},
          {kMaskCtlLinEnd, kMaskCtlLinEnd},
          {kMaskCtlLinStart, kMaskCtlLinStart},
          {kMaskCtlBrush, kMaskCtlBrush},
          {kMaskCtlLumLo, kMaskCtlLumLo},
          {kMaskCtlLumHi, kMaskCtlLumHi},
          {kMaskCtlPolyVertex, kMaskCtlPolyVertex},
          {kMaskCtlPolyMove, kMaskCtlPolyMove},
          {kMaskCtlPolyLasso, kMaskCtlPolyLasso},
          {kMaskCtlAdj, kMaskCtlAdj + static_cast<int>(AdjId::Count) - 1}};
      constexpr int n = static_cast<int>(sizeof(r) / sizeof(r[0]));
      for (int i = 0; i < n; ++i) {
        if (r[i].lo < 0 || r[i].hi >= kMaskCtlStride || r[i].lo > r[i].hi)
          return false;
        for (int j = i + 1; j < n; ++j)
          if (r[i].lo <= r[j].hi && r[j].lo <= r[i].hi)
            return false;
      }
      return true;
    }(),
    "mask control ids overlap or exceed kMaskCtlStride (see MaskController::maskEdit)");
inline constexpr float kMaskCurveSizePx = 240.0f;
