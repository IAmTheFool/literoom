// app/controller/ui_controller.hpp: everything that CHANGES `state.ui`

#pragma once

#include <algorithm> // std::clamp, std::min
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t
#include <memory>    // std::shared_ptr
#include <string>    // std::string
#include <utility>   // std::move

#include "liteui.hpp" // CanvasImage

#include "app/constants/activity.hpp" // kColorGradingActivity, kInfoActivity, kNoActivity
#include "app/constants/layout.hpp" // kDividerW, kGradePaneW, kHistTriHitPx, kMaxMaskPanelW,
                                    // kMaxSidebarW, kMinMaskPanelW, kMinSidebarW
#include "app/runtime/preview.hpp"     // showPreview
#include "app/state/state.hpp" // state
#include "engine/color/color_mix.hpp" // MixChan
#include "engine/color/curves.hpp"    // CurveChannel
#include "engine/io/preset.hpp"       // kPresetNameMax
#include "engine/io/sidecar.hpp"      // kSnapshotNameMax
#include "engine/render/histogram.hpp" // histogram::compute, clipOverlay
#include "engine/render/scopes.hpp"    // scopes::render, nextKind, Kind

class UiController {
public:
  // ---------------- Shell: tabs, panels, menus ----------------

  // A click on an activity-bar button: opens that tab, or closes the sidebar if
  // it was the open one.
  void selectActivity(int id) {
    UiState &u = state.ui;
    u.activeActivity = (u.activeActivity == id) ? kNoActivity : id;
    // The wheels are laid out for a minimum sidebar width.
    if (u.activeActivity == kColorGradingActivity && u.sidebarWidth < kGradePaneW)
      u.sidebarWidth = kGradePaneW;
    state.editor.dirty = true; // show/hide the crop overlay
  }

  // Opens tab `id` without toggling (the white-balance picker lives in Adjust).
  void showActivity(int id) { state.ui.activeActivity = id; }

  // View > Toggle Sidebar: closed -> Info, anything else -> closed.
  void toggleSidebar() {
    state.ui.activeActivity =
        (state.ui.activeActivity == kNoActivity) ? kInfoActivity : kNoActivity;
    state.editor.dirty = true; // the crop overlay shows only while the Crop pane is open
  }

  // The divider right of the sidebar was dragged; `localX` is the pointer's x
  // inside the divider.
  void dragSidebarDivider(float localX) {
    const float next = state.ui.sidebarWidth + localX - kDividerW / 2.0f;
    state.ui.sidebarWidth = std::clamp(next, kMinSidebarW, kMaxSidebarW);
  }

  // The divider left of the mask panel was dragged. The panel sits to the
  // right, so it grows as the divider moves LEFT.
  void dragMaskPanelDivider(float localX) {
    const float next = state.ui.maskPanelW - (localX - kDividerW / 2.0f);
    state.ui.maskPanelW = std::clamp(next, kMinMaskPanelW, kMaxMaskPanelW);
  }

  // Titlebar dropdowns: one open at a time, -1 = none.
  void toggleMenu(int id) {
    state.ui.openMenu = (state.ui.openMenu == id) ? -1 : id;
  }
  // Presses that stopPropagation() never reach the workspace's own "close the
  // menu" handler, so they call this themselves.
  void closeMenus() { state.ui.openMenu = -1; }

  // Mirrors the window's maximized state (LiteUI has no getter). The window
  // request itself, ui.requestMaximize(), stays in the titlebar: it needs the
  // window.
  void toggleMaximized() { state.ui.maximized = !state.ui.maximized; }

  // ---------------- Status line ----------------
  // The one-line message in the status bar. These (and the selection helpers
  // further down) are static: they only touch `state.ui`, and the other
  // controllers and the runtime helpers call them without holding a
  // UiController.

  // Shows `msg` in the status bar. Kept to one short line: newlines (library
  // error strings sometimes have them) become spaces, and long text is cut on
  // a UTF-8 boundary with an ellipsis.
  static void setStatus(std::string msg, bool isError) {
    constexpr size_t kMaxLen = 110;
    for (char &c : msg)
      if (c == '\n' || c == '\r')
        c = ' ';
    if (msg.size() > kMaxLen) {
      size_t cut = kMaxLen - 3;
      while (cut > 0 && (static_cast<unsigned char>(msg[cut]) & 0xC0) == 0x80)
        --cut; // don't split a multi-byte character
      msg.resize(cut);
      msg += "...";
    }
    state.ui.statusMsg = std::move(msg);
    state.ui.statusIsError = isError;
  }
  static void clearStatus() {
    state.ui.statusMsg.clear();
    state.ui.statusIsError = false;
  }

  // ---------------- Pane tabs ----------------
  // Which sub-tab, channel or range a pane is showing. None of these touch the
  // picture. The curve ones also drop the selected point, which belonged to the
  // channel just left, and ask the curve canvas to repaint.

  // Color Mixer: Hue / Sat / Lum.
  void setMixChannel(MixChan c) { state.ui.mix.chan = c; }

  // Color Grading: 0 = 3-way, 1..4 = Shadows..Global. A single-range mode also
  // makes that range the one the H/S/L readout shows.
  void setGradeMode(int mode) {
    state.ui.grade.mode = mode;
    if (mode > 0)
      state.ui.grade.active = mode - 1;
  }
  // The wheel the H/S/L readout shows (set when a slider of that wheel moves).
  void setGradeActive(int range) { state.ui.grade.active = range; }

  // Tone Curve pane.
  void setCurveChannel(CurveChannel ch) {
    state.ui.curve.active = -1;
    state.ui.curve.channel = ch;
    state.ui.curve.uiDirty = true;
  }

  // Masks pane: its tab (0 Effect, 1 Shape, 2 Parts) and, on the Effect tab,
  // Basic / Mix / Grade / Curve (0..3).
  void setMaskTab(int tab) { state.ui.maskTab = tab; }
  void setMaskFx(int fx) { state.ui.maskFx = fx; }
  void setMaskMixChannel(MixChan c) { state.ui.maskPane.mixChan = c; }
  void setMaskGradeRange(int range) { state.ui.maskPane.gradeRange = range; }
  void setMaskCurveChannel(CurveChannel ch) {
    state.ui.maskPane.curveActive = -1;
    state.ui.maskPane.curveCh = ch;
    state.ui.maskPane.curveUiDirty = true;
  }

  // The curve canvases' dirty polls: true if a UI-only change (channel switch,
  // point selection) asked for a repaint since the last call, and clears it.
  bool consumeCurveUiDirty() {
    const bool d = state.ui.curve.uiDirty;
    state.ui.curve.uiDirty = false;
    return d;
  }
  bool consumeMaskCurveUiDirty() {
    const bool d = state.ui.maskPane.curveUiDirty;
    state.ui.maskPane.curveUiDirty = false;
    return d;
  }

  // ---------------- Selections that point into the picture's edits ----------------
  // A curve editor's selected point is an index into a curve, and a snapshot
  // row is an index into the picture's snapshot list. Both stop meaning
  // anything when the edits they point into are replaced, so the code that
  // replaces them calls these (new picture, undo / redo / History jump, a
  // preset or snapshot, a different mask).

  // The Curve pane's selected point.
  static void dropCurveSelection() {
    UiState &u = state.ui;
    u.curve.active = -1;
    u.curve.grabDx = u.curve.grabDy = 0.0f;
    u.curve.uiDirty = true; // repaint without a picture change
  }
  // The Masks pane's Curve tab: its point belongs to the selected mask.
  static void dropMaskCurveSelection() {
    UiState &u = state.ui;
    u.maskPane.curveActive = -1;
    u.maskPane.curveGrabDx = u.maskPane.curveGrabDy = 0.0f;
    u.maskPane.curveUiDirty = true;
  }
  static void dropCurveSelections() {
    dropCurveSelection();
    dropMaskCurveSelection();
  }
  // A different picture (or virtual copy) was opened: nothing selected for the
  // previous one applies. The Presets selection stays: presets are files, not
  // part of any picture.
  static void resetForNewPicture() {
    dropCurveSelections();
    state.ui.snapshots.sel = -1;
    state.ui.vcDeleteArmed.clear();
  }

  // ---------------- Name fields ----------------
  // The TextInput of a name field keeps its text in a shared state; the pane
  // hands it over when it builds the field, so the controllers can follow the
  // selection with it and read and clear it.

  void bindMaskName(std::shared_ptr<TextInputState> s) {
    state.ui.names.mask = std::move(s);
  }
  void bindPresetName(std::shared_ptr<TextInputState> s) {
    state.ui.names.preset = std::move(s);
  }
  void bindSnapshotName(std::shared_ptr<TextInputState> s) {
    state.ui.names.snapshot = std::move(s);
  }

  // Keeps a name field to printable ASCII (the TextInput is ASCII-only) and
  // its name cap. Trimming happens on save, so typing spaces between words
  // still works.
  void filterPresetName(const std::string &typed) {
    filterNameField(state.ui.names.preset, typed, kPresetNameMax);
  }
  void filterSnapshotName(const std::string &typed) {
    filterNameField(state.ui.names.snapshot, typed, kSnapshotNameMax);
  }

  // ---------------- Histogram, scopes, clipping ----------------

  // The histogram canvas's width as last painted (the corner hit test needs it).
  void setHistCanvasWidth(float w) { state.ui.hist.canvasW = w; }

  // The render code calls this whenever a new picture lands, so the histogram
  // is rebuilt on the next poll.
  void markHistogramStale() { state.ui.analysis.histStale = true; }

  // The histogram canvas's dirty poll: rebuild only when something marked it
  // stale. (Call the editor's per-frame pump before this, see the header.)
  void recomputeIfStale() {
    if (state.ui.analysis.histStale)
      computeHistogram();
  }

  // Rebuilds the R/G/B/luma histograms, the clipping overlay and the scope
  // picture from the image currently on screen (the mid-drag preview, or the
  // full-resolution result). The counting and the overlay are histogram.hpp;
  // this only picks the image and stores the results where the histogram and
  // canvas painters read them.
  void computeHistogram() {
    UiState::Analysis &a = state.ui.analysis;
    const CanvasImage *img = showPreview() ? state.editor.previewImage.get()
                                           : state.editor.image.get();
    const histogram::Counts c = histogram::compute(img);
    a.histR = c.r;
    a.histG = c.g;
    a.histB = c.b;
    a.histL = c.l;
    a.histClipLo = c.clipLo;
    a.histClipHi = c.clipHi;
    a.clipOverlay = histogram::clipOverlay(
        img, {a.clipShadowsOn, a.clipHighlightsOn, a.clipPerChannel});
    a.scopeImage = scopes::render(a.scopeKind, img);
    a.histStale = false;
    ++a.histVersion; // tells the canvas to repaint
  }

  // Turns the shadow / highlight overlays on or off. Recomputing right away
  // rebuilds the overlay, bumps histVersion (so the histogram repaints its
  // triangles) and the canvas is told to repaint.
  void setClipping(bool shadows, bool highlights) {
    state.ui.analysis.clipShadowsOn = shadows;
    state.ui.analysis.clipHighlightsOn = highlights;
    computeHistogram();
    state.editor.dirty = true;
  }

  // J: both on, or both off if either is currently on.
  void toggleClipping() {
    if (!state.editor.image)
      return;
    const bool on = !(state.ui.analysis.clipShadowsOn ||
                      state.ui.analysis.clipHighlightsOn);
    setClipping(on, on);
  }

  // Shift+J: switch between classic red/blue and per-channel colors. If no
  // overlay is on yet, turn both on so the key always shows something.
  void toggleChannelClipping() {
    if (!state.editor.image)
      return;
    UiState::Analysis &a = state.ui.analysis;
    a.clipPerChannel = !a.clipPerChannel;
    if (!a.clipShadowsOn && !a.clipHighlightsOn)
      a.clipShadowsOn = a.clipHighlightsOn = true;
    computeHistogram(); // rebuild the overlay with the new coloring
    state.editor.dirty = true;
  }

  // A click on the pinned canvas (outside the clipping corners): Histogram ->
  // Waveform -> Vectorscope -> Histogram. computeHistogram() rebuilds the scope
  // picture for the new view and bumps histVersion, so the canvas repaints; its
  // height follows scopeKind (see where the canvas is built).
  void cycleScope() {
    if (!state.editor.image)
      return;
    state.ui.analysis.scopeKind = scopes::nextKind(state.ui.analysis.scopeKind);
    computeHistogram();
    state.editor.dirty = true;
  }

  // A left click on the pinned canvas at (lx, ly). The top corners toggle the
  // clipping overlays (shadows left, highlights right); anywhere else cycles
  // the view. Does nothing without a picture. (The click's menu closing and
  // stopPropagation stay in the view.)
  void clickHistogram(float lx, float ly) {
    if (!state.editor.image)
      return;
    const UiState::Analysis &a = state.ui.analysis;
    if (ly <= kHistTriHitPx && lx <= kHistTriHitPx)
      setClipping(!a.clipShadowsOn, a.clipHighlightsOn);
    else if (ly <= kHistTriHitPx && state.ui.hist.canvasW > 0.0f && // painted
             lx >= state.ui.hist.canvasW - kHistTriHitPx)
      setClipping(a.clipShadowsOn, !a.clipHighlightsOn);
    else
      cycleScope();
  }

  // ---------------- RGB readout under the cursor ----------------
  // Both return true only when the readout changed, so LiteUI repaints only
  // then (see View::onPointerMove: a change marks the canvas dirty).

  bool hoverClear() {
    const bool was = state.ui.analysis.hoverValid;
    state.ui.analysis.hoverValid = false;
    return was;
  }

  // Samples the picture the canvas is showing: the original in Before (or the
  // left half of Split), else the edited image / mid-drag preview. (lx, ly) is
  // the pointer in canvas pixels.
  bool hoverSample(float lx, float ly) {
    if (state.editor.dragging)
      return false; // a drag is running: leave the readout alone
    const float docW = state.editor.docWidth(), docH = state.editor.docHeight();
    if (!state.editor.image || docW <= 0.0f || docH <= 0.0f ||
        state.editor.zoom <= 0.0f)
      return hoverClear();
    const float dx = lx / state.editor.zoom, dy = ly / state.editor.zoom;
    if (dx < 0.0f || dy < 0.0f || dx >= docW || dy >= docH)
      return hoverClear();
    const bool before =
        state.editor.compare == CompareMode::Before ||
        (state.editor.compare == CompareMode::Split &&
         dx < docW * state.editor.splitPos);
    // The pixel under the pointer as bytes: the shown picture is 8-bit; the
    // "Before" side is `source` (16-bit), read at the nearest byte.
    uint8_t px[4];
    if (before && state.editor.source) {
      const Image16 &src = *state.editor.source;
      if (src.width <= 0 || src.height <= 0)
        return hoverClear();
      const int ix = std::clamp(static_cast<int>(dx / docW * src.width), 0,
                                src.width - 1);
      const int iy = std::clamp(static_cast<int>(dy / docH * src.height), 0,
                                src.height - 1);
      const uint16_t *q =
          src.pixels.data() + (static_cast<size_t>(iy) * src.width + ix) * 4;
      for (int c = 0; c < 4; ++c)
        px[c] = narrow16(q[c]);
    } else {
      const CanvasImage *img = showPreview() ? state.editor.previewImage.get()
                                             : state.editor.image.get();
      if (!img || img->width <= 0 || img->height <= 0)
        return hoverClear();
      const int ix = std::clamp(static_cast<int>(dx / docW * img->width), 0,
                                img->width - 1);
      const int iy = std::clamp(static_cast<int>(dy / docH * img->height), 0,
                                img->height - 1);
      const uint8_t *q =
          img->pixels.data() + (static_cast<size_t>(iy) * img->width + ix) * 4;
      for (int c = 0; c < 4; ++c)
        px[c] = q[c];
    }
    if (px[3] == 0)
      return hoverClear(); // straighten's empty corner
    UiState::Analysis &a = state.ui.analysis;
    const bool changed = !a.hoverValid || a.hoverR != px[0] ||
                         a.hoverG != px[1] || a.hoverB != px[2];
    a.hoverValid = true;
    a.hoverR = px[0];
    a.hoverG = px[1];
    a.hoverB = px[2];
    return changed;
  }

private:
  static void filterNameField(const std::shared_ptr<TextInputState> &field,
                              const std::string &typed, size_t maxLen) {
    std::string s;
    for (char c : typed)
      if (c >= 0x20 && c <= 0x7E && s.size() < maxLen)
        s.push_back(c);
    if (field && field->text != s) {
      field->text = s;
      field->cursor = std::min(field->cursor, s.size());
      field->dirty = true;
    }
  }
};