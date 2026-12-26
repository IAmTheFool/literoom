// history_labels.hpp - The words the History panel shows for each undo step.
// Pure functions over edit values: no history, no UI, no pixels.
//
// A step is described by diffing its edits against the step before (describeStep),
// so the code that makes an edit doesn't need to know about labels, and a coalesced
// drag that overwrites a step can't leave a stale one behind. The few steps that
// are not just "one control moved" (a preset, a LUT choice, a white-balance pick...)
// carry a label of their own, written with the helpers below.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <string>

#include "engine/color/color_grade.hpp"
#include "engine/color/color_mix.hpp"
#include "engine/color/curves.hpp"
#include "engine/color/lut3d.hpp"
#include "engine/core/adjustments.hpp"
#include "engine/core/geometry.hpp"
#include "engine/io/sidecar.hpp"
#include "engine/mask/mask.hpp"

namespace history_label
{
  constexpr const char *kOriginal = "Original";       // step 0
  constexpr const char *kSavedEdits = "Saved edits";  // the step a sidecar's edits open on
  constexpr const char *kAutoTone = "Auto Tone";

  // A slider value as the panel writes it: "+12", "-4", "+0.5".
  inline std::string signedNum(float v)
  {
    char buf[32];
    if (std::fabs(v - std::round(v)) < 0.05f)
      std::snprintf(buf, sizeof buf, "%+d", static_cast<int>(std::lround(v)));
    else
      std::snprintf(buf, sizeof buf, "%+.1f", v);
    return buf;
  }

  // "LUT: <name>", or "Remove LUT" for an empty reference.
  inline std::string lut(const LutRef &r)
  {
    return r.empty() ? std::string("Remove LUT") : "LUT: " + r.name;
  }
  // The names are the cleaned ones (sanitizePresetName / sanitizeSnapshotName); a
  // blank one gives the bare word.
  inline std::string preset(const std::string &name)
  {
    return name.empty() ? std::string("Preset") : "Preset: " + name;
  }
  inline std::string snapshot(const std::string &name)
  {
    return name.empty() ? std::string("Snapshot") : "Snapshot: " + name;
  }
  // "White Balance +12 / -4"
  inline std::string whiteBalance(float temperature, float tint)
  {
    return "White Balance " + signedNum(temperature) + " / " + signedNum(tint);
  }

  // What step `b` changed compared with the step `a` before it: the first difference found, looking
  // at the LUT, then the sliders, orientation, straighten, crop, curves, Color Mixer, Color Grading
  // and masks in that order. "Edit" if the two are equal (an overwritten step can end up that way).
  inline std::string describeStep(const SidecarEdits &a, const SidecarEdits &b)
  {
    if (!(a.lut == b.lut))
      return lut(b.lut);
    for (const auto &s : kAdjustmentSpecs)
    {
      const size_t k = static_cast<size_t>(s.id);
      if (a.values[k] != b.values[k])
        return std::string(s.label) + " " + signedNum(b.values[k]);
    }
    if (!(a.orient == b.orient))
      return "Rotate / Flip";
    if (!(a.persp == b.persp))
      return b.persp.neutral() ? "Reset Transform" : "Transform";
    if (a.angle != b.angle)
    {
      char buf[40];
      std::snprintf(buf, sizeof buf, "Straighten %+.1f\xC2\xB0", b.angle);
      return buf;
    }
    if (a.expand != b.expand)
      return b.expand ? "Straighten: Keep Canvas" : "Straighten: Auto-Crop";
    if (!(a.crop == b.crop))
      return b.crop.empty() ? "Remove Crop" : "Crop";
    static const char *const chn[kCurveChannelCount] = {"RGB", "Red", "Green", "Blue"};
    for (size_t c = 0; c < kCurveChannelCount; ++c)
      if (!(a.curves[c] == b.curves[c]))
        return std::string("Tone Curve: ") + chn[c];
    if (!(a.parametric == b.parametric))
    {
      int diffs = 0;
      size_t region = 0;
      for (size_t i = 0; i < kParamRegions; ++i)
        if (a.parametric.amount[i] != b.parametric.amount[i])
        {
          region = i;
          ++diffs;
        }
      if (b.parametric == ParamCurve{} || diffs > 1)
        return "Parametric Curve: Reset";
      if (diffs == 0)
        return "Parametric Curve: Split";
      return std::string("Parametric Curve: ") + paramRegionName(region) + " " +
             signedNum(b.parametric.amount[region]);
    }
    int mixDiffs = 0;
    size_t mixIdx = 0;
    for (size_t k = 0; k < b.mix.size(); ++k)
      if (a.mix[k] != b.mix[k])
      {
        if (!mixDiffs)
          mixIdx = k;
        ++mixDiffs;
      }
    if (mixDiffs > 1)
      return "Color Mix: Reset";
    if (mixDiffs == 1)
    {
      static const char *const cn[kMixChanCount] = {"Hue", "Saturation", "Luminance"};
      return std::string("Color Mix: ") + mixBandName(mixIdx % kMixBandCount) +
             " " + cn[mixIdx / kMixBandCount] + " " + signedNum(b.mix[mixIdx]);
    }
    if (!(a.grade == b.grade))
    {
      static const char *const rn[kGradeRangeCount] = {"Shadows", "Midtones", "Highlights", "Global"};
      for (size_t w = 0; w < kGradeRangeCount; ++w)
        if (!(a.grade.wheel[w] == b.grade.wheel[w]))
          return std::string("Color Grading: ") + rn[w];
      return a.grade.blending != b.grade.blending ? "Color Grading: Blending"
                                                  : "Color Grading: Balance";
    }
    if (!(a.lens == b.lens))
      return "Lens Correction";
    if (b.spots.size() > a.spots.size())
      return "Clone: Add Spot";
    if (b.spots.size() < a.spots.size())
      return "Clone: Delete Spot";
    if (!(a.spots == b.spots))
      return "Clone: Edit Spot";
    if (b.points.size() > a.points.size())
      return "Point Color: Add";
    if (b.points.size() < a.points.size())
      return "Point Color: Remove";
    for (size_t i = 0; i < b.points.size(); ++i)
      if (!(a.points[i] == b.points[i]))
        return "Point Color " + std::to_string(i + 1);
    if (b.masks.size() > a.masks.size())
      return std::string("Add ") + maskTypeName(b.masks.back().type()) + " Mask";
    if (b.masks.size() < a.masks.size())
      return "Delete Mask";
    // Reorder: exactly two positions differ and each mask now sits where the
    // other was (moveSelectedMask swaps neighbors). Checked before the
    // per-mask loop, which would blame the first differing mask's sliders.
    {
      size_t d[3] = {0, 0, 0};
      size_t nd = 0;
      for (size_t m = 0; m < b.masks.size() && nd < 3; ++m)
        if (!(a.masks[m] == b.masks[m]))
          d[nd++] = m;
      if (nd == 2 && a.masks[d[0]] == b.masks[d[1]] &&
          a.masks[d[1]] == b.masks[d[0]])
        return "Reorder Masks";
    }
    for (size_t m = 0; m < b.masks.size(); ++m)
    {
      const Mask &x = a.masks[m], &y = b.masks[m];
      if (x == y)
        continue;
      const std::string n = "Mask " + std::to_string(m + 1) + ": ";
      if (x.name != y.name)
        return n + "Rename";
      for (const auto &s : kAdjustmentSpecs)
      {
        const size_t k = static_cast<size_t>(s.id);
        if (x.adj[k] != y.adj[k])
          return n + std::string(s.label) + " " + signedNum(y.adj[k]);
      }
      if (x.amount != y.amount)
        return n + "Amount " + std::to_string(static_cast<int>(std::lround(y.amount)));
      if (!(x.mix == y.mix))
        return n + "Color Mix";
      if (!(x.grade == y.grade))
        return n + "Color Grading";
      if (!(x.curves == y.curves))
        return n + "Curve";
      if (x.enabled != y.enabled)
        return n + (y.enabled ? "On" : "Off");
      if (x.invert != y.invert)
        return n + "Invert";
      if (x.parts.size() != y.parts.size())
        return n + "Parts";
      return n + "Edit";
    }
    return "Edit";
  }
} // namespace history_label
