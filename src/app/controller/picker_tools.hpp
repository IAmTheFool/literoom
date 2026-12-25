// app/controller/picker_tools.hpp: the two one-click tools of the Adjust pane
//
// Auto Tone (the A key, the button, Image > Auto Tone) and the white-balance
// picker (the W key, the button, a click on the picture). Each measures the open
// picture, hands the answer to AdjustmentSet as ONE undo step, and reports how it
// ended in the status line. The maths is in the engine (solveAutoTone,
// solveWhiteBalance); this is the UI side: when a tool is allowed, where it reads,
// and what the user is told.
//
// Needs `state` (the picture, the edits), `chain` (to wait out a geometry job:
// a measurement on a size that is about to change would be stale) and `ui` (the
// status line, switching to the Adjust pane). It does not touch the pixel
// pipeline itself: it sets `adjustDirty` and the editor's pump re-renders.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm> // std::clamp, std::min, std::max
#include <memory>    // std::shared_ptr
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <cstdint>   // uint16_t
#include <string>    // std::string, std::to_string

#include "engine/color/color_pass.hpp"       // solveWhiteBalance, WbPick, WbPickStatus
#include "engine/color/point_color.hpp"      // PointColor, pointRgbToHsl
#include "engine/core/auto_tone.hpp"         // AutoTone, AutoToneStatus, solveAutoTone
#include "engine/core/image16.hpp"           // Image16, narrow16
#include "engine/render/histogram.hpp"       // histogram::compute
#include "engine/render/pv2_adjust.hpp"      // pv2ParamsFromAdj

#include "app/constants/activity.hpp"        // kAdjustActivity, kColorMixActivity
#include "app/controller/picture_chain.hpp" // PictureChain::geometryBusy
#include "app/controller/ui_controller.hpp"  // UiController
#include "app/state/state.hpp"               // State

class PickerTools {
public:
  PickerTools(State &state, PictureChain &chain, UiController &ui)
      : state_(state), chain_(chain), ui_(ui) {}

  // ---------------- Auto Tone ----------------
  // The Adjust pane's Auto Tone button, the A key and Image > Auto Tone. The
  // math is solveAutoTone (engine/core/auto_tone.hpp); the edit is
  // AdjustmentSet::setAutoTone (Exposure, Contrast, Whites and Blacks in one
  // undo step). Measured on `source`, the picture the adjustments run on, NOT on
  // the shown picture: the shown one already has the tone sliders applied, so
  // its histogram would change every time this ran. Reading `source` makes the
  // answer the same whatever the sliders say, so pressing it twice is a no-op.
  void autoTone() {
    EditorState &e = state_.editor;
    if (e.chain.dragging || !e.chain.source)
      return;
    if (e.chain.pv2) {
      ui_.setStatus("Auto Tone is not available for RAW pictures yet", true);
      return;
    }
    if (chain_.geometryBusy()) {
      ui_.setStatus("Wait for the changes to finish applying", true);
      return;
    }
    const histogram::Counts c = histogram::compute(e.chain.source.get());
    const AutoTone at = solveAutoTone(c.l);
    if (at.status == AutoToneStatus::NoPixels) {
      ui_.setStatus("Auto Tone: nothing to measure in this picture", true);
      return;
    }
    if (at.status == AutoToneStatus::Flat) {
      ui_.setStatus("Auto Tone: this picture has almost no tonal range to adjust",
                true);
      return;
    }
    if (!e.adjust.setAutoTone(at.exposure, at.contrast, at.whites, at.blacks)) {
      ui_.setStatus("Auto Tone: the tone is already set for this picture", false);
      return;
    }
    e.chain.adjustDirty = true; // re-render through the normal (drag-safe) path
    e.invalidate();
    ui_.setStatus("Auto Tone: Exposure " + signedInt(at.exposure) + ", Contrast " +
                  signedInt(at.contrast) + ", Whites " + signedInt(at.whites) +
                  ", Blacks " + signedInt(at.blacks) +
                  (at.status == AutoToneStatus::Limited
                       ? " (the slider ranges are not enough to go further)"
                       : ""),
              false);
  }

  // ---------------- White-balance picker ----------------
  // Armed from the Adjust pane's button or the W key. Its math is
  // solveWhiteBalance (color_pass.hpp); this is the UI side: reading the spot
  // under the click and reporting the result.

  // Half-width of the square patch averaged around the click: 2 = 5 x 5 pixels,
  // so one noisy pixel cannot decide the result.
  static constexpr int kWbPatchRadius = 2;

  // True while the picker is armed and still makes sense. It only works in the
  // Adjust pane on a shown picture, outside Before / After; once any of those
  // stops being true it disarms itself, so it can never wake up later.
  bool wbPickerActive() {
    EditorState &e = state_.editor;
    if (!e.wbPicking)
      return false;
    if (state_.ui.activeActivity != kAdjustActivity || !e.chain.image ||
        e.view.compare != CompareMode::Off) {
      e.wbPicking = false;
      return false;
    }
    return true;
  }

  void toggleWbPicker() {
    EditorState &e = state_.editor;
    if (e.chain.dragging)
      return;
    if (e.chain.pv2 && !e.wbPicking) {
      ui_.setStatus("The white-balance picker is not available for RAW pictures yet", true);
      return;
    }
    if (e.wbPicking) {
      e.wbPicking = false;
      ui_.clearStatus();
      e.invalidate();
      return;
    }
    if (!e.chain.image)
      return;
    if (e.view.compare != CompareMode::Off) {
      ui_.setStatus("Leave Before / After to pick a white balance", true);
      return;
    }
    ui_.showActivity(kAdjustActivity); // the picker lives in Adjust (this also makes the picker the canvas tool)
    e.wbPicking = true;
    ui_.setStatus("White balance: click a neutral gray in the picture (Esc cancels)",
              false);
    e.invalidate();
  }

  // Esc: disarms the picker if it is armed. Unlike toggleWbPicker it never
  // arms it, so Esc can always be sent safely.
  void cancelWbPicker() {
    EditorState &e = state_.editor;
    if (!e.wbPicking)
      return;
    e.wbPicking = false;
    ui_.clearStatus();
    e.invalidate();
  }

  // The average color of the patch under canvas point (lx, ly), as the color
  // pass will receive it: `source` through the current tone tables, before any
  // white balance. False if the point is outside the picture or the patch has no
  // visible pixel (straighten's empty corners).
  // It is read in the picture's OWN color space, and the gains are applied there too, so there is
  // nothing to convert: a neutral (v, v, v) of any space is a neutral on screen, so a spot made gray in
  // the file's numbers is gray on the display.
  bool wbSampleSpot(float lx, float ly, float out[3]) const {
    const EditorState &e = state_.editor;
    const float docW = e.docWidth(), docH = e.docHeight();
    const Image16 *src = e.chain.source.get();
    if (!src || src->width <= 0 || src->height <= 0 || docW <= 0.0f ||
        docH <= 0.0f || e.view.zoom <= 0.0f)
      return false;
    const float dx = lx / e.view.zoom, dy = ly / e.view.zoom;
    if (dx < 0.0f || dy < 0.0f || dx >= docW || dy >= docH)
      return false;
    const int cx =
        std::clamp(static_cast<int>(dx / docW * src->width), 0, src->width - 1);
    const int cy = std::clamp(static_cast<int>(dy / docH * src->height), 0,
                              src->height - 1);
    const auto luts = e.adjust.buildChannelLuts();
    double sum[3] = {0, 0, 0};
    int count = 0;
    for (int y = std::max(0, cy - kWbPatchRadius);
         y <= std::min(src->height - 1, cy + kWbPatchRadius); ++y)
      for (int x = std::max(0, cx - kWbPatchRadius);
           x <= std::min(src->width - 1, cx + kWbPatchRadius); ++x) {
        const uint16_t *p =
            src->pixels.data() + (static_cast<size_t>(y) * src->width + x) * 4;
        if (p[3] == 0)
          continue;
        // the byte tables are indexed by the nearest byte of each sample
        sum[0] += luts[0][narrow16(p[0])];
        sum[1] += luts[1][narrow16(p[1])];
        sum[2] += luts[2][narrow16(p[2])];
        ++count;
      }
    if (count == 0)
      return false;
    for (int c = 0; c < 3; ++c)
      out[c] = static_cast<float>(sum[c] / count);
    return true;
  }

  // A click while the picker is armed. Returns true if it consumed the press (so
  // the crop and mask tools never see it). A click that cannot be used (outside
  // the picture, too dark, clipped) keeps the picker armed so you can try again;
  // a pick that sets the white balance disarms it.
  bool wbPress(float lx, float ly) {
    if (!wbPickerActive())
      return false;
    if (chain_.geometryBusy()) {
      ui_.setStatus("Wait for the changes to finish applying", true);
      return true;
    }
    float c[3];
    if (!wbSampleSpot(lx, ly, c))
      return true;
    const WbPick pick = solveWhiteBalance(c[0], c[1], c[2]);
    if (pick.status == WbPickStatus::Clipped) {
      ui_.setStatus(
          "That spot is clipped (pure white): pick a gray that is not blown out",
          true);
      return true;
    }
    if (!pick.usable()) {
      ui_.setStatus("That spot is too dark to read a color: pick a brighter gray",
                true);
      return true;
    }
    state_.editor.wbPicking = false;
    state_.editor.invalidate();
    if (!state_.editor.adjust.setWhiteBalance(pick.temperature, pick.tint)) {
      ui_.setStatus("White balance is already set for that spot", false);
      return true;
    }
    state_.editor.chain.adjustDirty = true; // re-render through the normal path
    ui_.setStatus("White balance: Temperature " + signedInt(pick.temperature) +
                  ", Tint " + signedInt(pick.tint) +
                  (pick.status == WbPickStatus::Limited
                       ? " (that spot cannot be made fully gray)"
                       : ""),
              false);
    return true;
  }

  // ---------------- Point Color picker ----------------
  // Armed from the Color Mix pane. One click adds the color under it to the list.

  bool pointPickerActive() {
    EditorState &e = state_.editor;
    if (!e.pointPicking)
      return false;
    if (state_.ui.activeActivity != kColorMixActivity || !e.chain.image ||
        e.view.compare != CompareMode::Off) {
      e.pointPicking = false;
      return false;
    }
    return true;
  }

  void togglePointPicker() {
    EditorState &e = state_.editor;
    if (e.chain.dragging)
      return;
    if (e.pointPicking) {
      cancelPointPicker();
      return;
    }
    if (!e.chain.image)
      return;
    if (e.view.compare != CompareMode::Off) {
      ui_.setStatus("Leave Before / After to pick a color", true);
      return;
    }
    if (e.adjust.pointColors().size() >= kMaxPointColors) {
      ui_.setStatus("Point Color holds " + std::to_string(kMaxPointColors) +
                        " colors: delete one first",
                    true);
      return;
    }
    ui_.showActivity(kColorMixActivity);
    e.pointPicking = true;
    ui_.setStatus("Point Color: click a color in the picture (Esc cancels)", false);
    e.invalidate();
  }

  void cancelPointPicker() {
    EditorState &e = state_.editor;
    if (!e.pointPicking)
      return;
    e.pointPicking = false;
    ui_.clearStatus();
    e.invalidate();
  }

  // The average color of the patch under canvas point (lx, ly) as the Point Color stage
  // receives it: tone tables, then the color pass up to and including the Color Mixer.
  // A RAW is developed with the current settings first. False outside the picture.
  bool pointSampleSpot(float lx, float ly, float out[3]) const {
    const EditorState &e = state_.editor;
    const float docW = e.docWidth(), docH = e.docHeight();
    if (docW <= 0.0f || docH <= 0.0f || e.view.zoom <= 0.0f)
      return false;
    const float fx = lx / e.view.zoom / docW, fy = ly / e.view.zoom / docH;
    if (!(fx >= 0.0f && fy >= 0.0f && fx < 1.0f && fy < 1.0f))
      return false;
    std::shared_ptr<const Image16> src = e.chain.source;
    if (e.chain.pv2)
      src = e.chain.pv2->render(true, pv2ParamsFromAdj(e.adjust.values(), *e.chain.pv2));
    if (!src || src->width <= 0 || src->height <= 0)
      return false;
    const int cx = std::min(static_cast<int>(fx * src->width), src->width - 1);
    const int cy = std::min(static_cast<int>(fy * src->height), src->height - 1);
    const auto luts = e.adjust.buildChannelLuts();
    double sum[3] = {0, 0, 0};
    int count = 0;
    for (int y = std::max(0, cy - kWbPatchRadius);
         y <= std::min(src->height - 1, cy + kWbPatchRadius); ++y)
      for (int x = std::max(0, cx - kWbPatchRadius);
           x <= std::min(src->width - 1, cx + kWbPatchRadius); ++x) {
        const uint16_t *p =
            src->pixels.data() + (static_cast<size_t>(y) * src->width + x) * 4;
        if (p[3] == 0)
          continue;
        for (int c = 0; c < 3; ++c)
          sum[c] += luts[static_cast<size_t>(c)][narrow16(p[c])];
        ++count;
      }
    if (count == 0)
      return false;
    float px[4] = {0, 0, 0, 255};
    for (int c = 0; c < 3; ++c)
      px[c] = static_cast<float>(sum[c] / count);
    // The global pass with everything from Point Color onwards switched off.
    ColorPass before = e.adjust.buildColorPass(nullptr);
    before.points = PointColorPass{};
    before.colorize = false;
    before.grade = false;
    before.filters = FilterPass{};
    applyColorPassF(before, px, 4); // does nothing when no color slider is set
    for (int c = 0; c < 3; ++c)
      out[c] = std::clamp(px[c], 0.0f, 255.0f);
    return true;
  }

  bool pointPress(float lx, float ly) {
    if (!pointPickerActive())
      return false;
    if (chain_.geometryBusy()) {
      ui_.setStatus("Wait for the changes to finish applying", true);
      return true;
    }
    float c[3];
    if (!pointSampleSpot(lx, ly, c))
      return true;
    PointColor p;
    pointRgbToHsl(c[0], c[1], c[2], p.hue, p.sat, p.lum);
    if ((std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]})) / 255.0f < kPointMinChroma) {
      ui_.setStatus("That spot is nearly gray: pick a more colorful one", true);
      return true;
    }
    EditorState &e = state_.editor;
    PointColorList list = e.adjust.pointColors();
    if (list.size() >= kMaxPointColors)
      return true;
    list.push_back(p); // no shifts yet, so the picture does not change
    e.adjust.setPointColors(list, -1);
    e.pointSel = static_cast<int>(list.size()) - 1;
    e.pointPicking = false;
    e.invalidate();
    ui_.setStatus("Point Color: color picked, now move its sliders", false);
    return true;
  }

private:
  // "+3", "0", "-12": a slider value as the status line shows it.
  static std::string signedInt(float v) {
    const int i = static_cast<int>(std::lround(v));
    return (i > 0 ? "+" : "") + std::to_string(i);
  }

  State &state_;
  PictureChain &chain_;
  UiController &ui_;
};
