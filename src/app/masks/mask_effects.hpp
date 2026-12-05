// app/masks/mask_effects.hpp: mask effects: Amount, Color Mix, Grading, Curve
#pragma once

#include <cmath>   // std::round, std::lround
#include <cstddef> // size_t
#include <string>  // std::string, std::to_string

#include "liteui.hpp"            // View
#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kMaskTrackW
#include "app/constants/theme.hpp" // mixBandColor
#include "engine/core/limits.hpp" // kMixBandCount
#include "app/state/state.hpp"
#include "app/controller/controller.hpp" // controller.mask.maskEdit
#include "app/shared/mask_ctl.hpp"      // kMaskCtl* ids, kMaskCurveSizePx
#include "app/masks/masks.hpp"         // selectedMask, selMask
#include "app/widgets/widgets.hpp"       // SliderSpec, buildSliderRow
#include "engine/color/color_grade.hpp" // GradeWheel
#include "engine/color/color_mix.hpp"   // MixChan, kMix*, mixIndex, mixBandName
#include "engine/core/adjustments.hpp"  // AdjId (the static_assert below counts AdjId::Count)
#include "engine/mask/mask.hpp"         // Mask

// ---------------- Mask effects: Amount, Color Mix, Grading, Curve ----------
// The Effect tab of the right-hand mask panel (the control ids are app/shared/mask_ctl.hpp).


inline std::string maskIntText(float v) {
  return std::to_string(static_cast<int>(std::lround(v)));
}
inline std::string maskSignedText(float v) {
  const int i = static_cast<int>(std::lround(v));
  return i > 0 ? "+" + std::to_string(i) : std::to_string(i);
}

// Amount: how strongly all of this mask's adjustments apply (Lightroom's
// mask "Amount"). 100 = full, 0 = the mask does nothing.
inline View buildMaskAmountSlider(App &app) {
  SliderSpec s;
  s.name = "Amount";
  s.lo = 0.0f;
  s.hi = 100.0f;
  s.trackW = kMaskTrackW;
  s.get = [&app] {
    const Mask *m = selectedMask(app.state);
    return m ? m->amount : 100.0f;
  };
  s.set = [&app](float v) {
    app.controller.mask.maskEdit(
        selMask(app.state), [&](Mask &m) { m.amount = std::round(v); }, kMaskCtlAmount);
  };
  s.format = maskIntText;
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return buildSliderRow(app, s);
}

// One Color Mixer slider (a band's Hue / Saturation / Luminance) of the mask.
inline View buildMaskMixSlider(App &app, MixChan chan, size_t band) {
  SliderSpec s;
  s.name = mixBandName(band);
  s.lo = static_cast<float>(kMixMin);
  s.hi = static_cast<float>(kMixMax);
  s.trackW = kMaskTrackW;
  s.get = [chan, band, &app] {
    const Mask *m = selectedMask(app.state);
    return m ? m->mix[mixIndex(chan, band)] : 0.0f;
  };
  s.set = [chan, band, &app](float v) {
    app.controller.mask.maskEdit(
        selMask(app.state),
        [&](Mask &m) { m.mix[mixIndex(chan, band)] = std::round(v); },
        kMaskCtlMix + static_cast<int>(chan) * static_cast<int>(kMixBandCount) +
            static_cast<int>(band));
  };
  s.format = maskSignedText;
  s.hasAccent = true;
  s.accent = mixBandColor(band);
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return buildSliderRow(app, s);
}

// One hue / saturation / luminance slider of one grading range of the mask.
// fieldIdx (0 hue, 1 sat, 2 lum) only keeps the undo keys apart.
inline View buildMaskGradeSlider(App &app, const char *name, int range,
                                 float GradeWheel::*field, int fieldIdx,
                                 float lo, float hi, bool isSigned) {
  SliderSpec s;
  s.name = name;
  s.lo = lo;
  s.hi = hi;
  s.trackW = kMaskTrackW;
  s.get = [range, field, &app] {
    const Mask *m = selectedMask(app.state);
    return m ? m->grade.wheel[static_cast<size_t>(range)].*field : 0.0f;
  };
  s.set = [range, field, fieldIdx, &app](float v) {
    app.controller.mask.maskEdit(
        selMask(app.state),
        [&](Mask &m) {
          m.grade.wheel[static_cast<size_t>(range)].*field = std::round(v);
        },
        kMaskCtlGrade + fieldIdx * 4 + range);
  };
  s.format = [isSigned](float v) {
    return isSigned ? maskSignedText(v) : maskIntText(v);
  };
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return buildSliderRow(app, s);
}

// Blending (0..100) or Balance (-100..100), shared by the mask's ranges.
inline View buildMaskGradeShared(App &app, bool balance) {
  SliderSpec s;
  s.name = balance ? "Balance" : "Blending";
  s.lo = balance ? -100.0f : 0.0f;
  s.hi = 100.0f;
  s.trackW = kMaskTrackW;
  s.get = [balance, &app] {
    const Mask *m = selectedMask(app.state);
    if (!m)
      return 0.0f;
    return balance ? m->grade.balance : m->grade.blending;
  };
  s.set = [balance, &app](float v) {
    app.controller.mask.maskEdit(
        selMask(app.state),
        [&](Mask &m) {
          if (balance)
            m.grade.balance = std::round(v);
          else
            m.grade.blending = std::round(v);
        },
        balance ? kMaskCtlBalance : kMaskCtlBlend);
  };
  s.format = [balance](float v) {
    return balance ? maskSignedText(v) : maskIntText(v);
  };
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return buildSliderRow(app, s);
}