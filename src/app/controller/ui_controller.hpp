// app/controller/ui_controller.hpp: everything that CHANGES `state.ui`

#pragma once

#include <algorithm> // std::clamp, std::min
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t
#include <memory>    // std::shared_ptr
#include <string>    // std::string
#include <unordered_map> // std::unordered_map
#include <utility>   // std::exchange, std::move

#include "liteui.hpp" // CanvasImage

#include "app/canvas/canvas_tool.hpp" // CanvasTool
#include "app/constants/activity.hpp" // kColorGradingActivity, kInfoActivity, kNoActivity
#include "app/constants/layout.hpp" // kDividerW, kGradePaneW, kHistTriHitPx, kMaxMaskPanelW,
                                    // kMaxSidebarW, kMinMaskPanelW, kMinSidebarW
#include "app/services/status_fn.hpp"  // StatusFn
#include "app/services/preview.hpp"     // showPreview
#include "app/services/workers.hpp"     // Workers
#include "app/state/state.hpp" // State
#include "engine/color/color_mix.hpp" // MixChan
#include "engine/color/curves.hpp"    // CurveChannel
#include "engine/io/preset.hpp"       // kPresetNameMax
#include "engine/io/sidecar.hpp"      // kSnapshotNameMax
#include "engine/render/histogram.hpp" // histogram::compute, clipOverlay
#include "engine/render/scopes.hpp"    // scopes::render, nextKind, Kind

class UiController {
public:
  // Owns no data: it changes the `state.ui` it is handed and asks `workers` only
  // whether a render is outstanding (showPreview). The one thing it keeps is the
  // active canvas tool (a pointer into the Controller's tools, see below).
  UiController(State &state, Workers &workers)
      : state_(state), workers_(workers) {}

  // ---------------- Shell: tabs, panels, menus ----------------

  // A click on an activity-bar button: opens that tab, or closes the sidebar if
  // it was the open one.
  void selectActivity(int id) {
    UiState &u = state_.ui;
    setActivity(u.activeActivity == id ? kNoActivity : id);
    // The wheels are laid out for a minimum sidebar width.
    if (u.activeActivity == kColorGradingActivity && u.sidebarWidth < kGradePaneW)
      u.sidebarWidth = kGradePaneW;
    state_.editor.invalidate(); // show/hide the active tool's overlay
  }

  // Opens tab `id` without toggling (the white-balance picker lives in Adjust).
  void showActivity(int id) {
    setActivity(id);
    state_.editor.invalidate();
  }

  // View > Toggle Sidebar: closed -> Info, anything else -> closed.
  void toggleSidebar() {
    setActivity(state_.ui.activeActivity == kNoActivity ? kInfoActivity
                                                        : kNoActivity);
    state_.editor.invalidate(); // the tool's overlay shows only while its pane is open
  }

  // ---------------- Canvas tool ----------------
  // The tool the picture canvas hands its gestures to: the one registered for
  // the open tab, or null (a left drag then pans the view). The tabs are
  // changed ONLY through the three functions above, which keep it in step; do
  // not write state.ui.activeActivity from anywhere else.

  // Makes `tool` the one for activity `id`. The Controller registers every tool
  // once, when it is built; the tool must outlive this controller.
  void registerTool(int id, CanvasTool &tool) { tools_[id] = &tool; }

  // The active tool, or null. Safe on a const App: the painters only call
  // paintOverlay(), which is const.
  CanvasTool *activeTool() const { return activeTool_; }

  // The divider right of the sidebar was dragged; `localX` is the pointer's x
  // inside the divider.
  void dragSidebarDivider(float localX) {
    const float next = state_.ui.sidebarWidth + localX - kDividerW / 2.0f;
    state_.ui.sidebarWidth = std::clamp(next, kMinSidebarW, kMaxSidebarW);
  }

  // The divider left of the mask panel was dragged. The panel sits to the
  // right, so it grows as the divider moves LEFT.
  void dragMaskPanelDivider(float localX) {
    const float next = state_.ui.maskPanelW - (localX - kDividerW / 2.0f);
    state_.ui.maskPanelW = std::clamp(next, kMinMaskPanelW, kMaxMaskPanelW);
  }

  // Titlebar dropdowns: one open at a time, -1 = none.
  void toggleMenu(int id) {
    state_.ui.openMenu = (state_.ui.openMenu == id) ? -1 : id;
  }
  // Presses that stopPropagation() never reach the workspace's own "close the
  // menu" handler, so they call this themselves.
  void closeMenus() { state_.ui.openMenu = -1; }

  // Mirrors the window's maximized state (LiteUI has no getter). The window
  // request itself, ui.requestMaximize(), stays in the titlebar: it needs the
  // window.
  void toggleMaximized() { state_.ui.maximized = !state_.ui.maximized; }

  // ---------------- Status line ----------------
  // The one-line message in the status bar. The other controllers reach these
  // through the UiController they were given; the helpers in app/services/ get
  // statusSink() instead, so they never name UiController.

  // Shows `msg` in the status bar. Kept to one short line: newlines (library
  // error strings sometimes have them) become spaces, and long text is cut on
  // a UTF-8 boundary with an ellipsis.
  void setStatus(std::string msg, bool isError) {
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
    state_.ui.statusMsg = std::move(msg);
    state_.ui.statusIsError = isError;
  }
  void clearStatus() {
    state_.ui.statusMsg.clear();
    state_.ui.statusIsError = false;
  }
  // setStatus as a callback, for the app/services/ helpers (syncBusy,
  // noteLutProblem). It captures `this`, so it must not outlive this controller.
  StatusFn statusSink() {
    return [this](std::string msg, bool isError) {
      setStatus(std::move(msg), isError);
    };
  }

  // ---------------- Pane tabs ----------------
  // Which sub-tab, channel or range a pane is showing. None of these touch the
  // picture. The curve ones also drop the selected point, which belonged to the
  // channel just left, and ask the curve canvas to repaint.

  // Color Mixer: Hue / Sat / Lum.
  void setMixChannel(MixChan c) { state_.ui.mix.chan = c; }

  // Color Grading: 0 = 3-way, 1..4 = Shadows..Global. A single-range mode also
  // makes that range the one the H/S/L readout shows.
  void setGradeMode(int mode) {
    state_.ui.grade.mode = mode;
    if (mode > 0)
      state_.ui.grade.active = mode - 1;
  }
  // The wheel the H/S/L readout shows (set when a slider of that wheel moves).
  void setGradeActive(int range) { state_.ui.grade.active = range; }

  // Tone Curve pane.
  void setCurveChannel(CurveChannel ch) {
    state_.ui.curve.active = -1;
    state_.ui.curve.channel = ch;
    state_.ui.curve.uiDirty = true;
  }

  // Tone Curve pane: point curves or the parametric curve.
  void setCurveParametric(bool on) {
    state_.ui.curve.active = -1;
    state_.ui.curve.parametric = on;
    state_.ui.curve.uiDirty = true;
  }

  // Masks pane: its tab (0 Effect, 1 Shape, 2 Parts) and, on the Effect tab,
  // Basic / Mix / Grade / Curve (0..3).
  void setMaskTab(int tab) { state_.ui.maskTab = tab; }
  void setMaskFx(int fx) { state_.ui.maskFx = fx; }
  void setMaskMixChannel(MixChan c) { state_.ui.maskPane.mixChan = c; }
  void setMaskGradeRange(int range) { state_.ui.maskPane.gradeRange = range; }
  void setMaskCurveChannel(CurveChannel ch) {
    state_.ui.maskPane.curveActive = -1;
    state_.ui.maskPane.curveCh = ch;
    state_.ui.maskPane.curveUiDirty = true;
  }

  // The curve canvases' dirty polls: true if a UI-only change (channel switch,
  // point selection) asked for a repaint since the last call, and clears it.
  bool consumeCurveUiDirty() {
    const bool d = state_.ui.curve.uiDirty;
    state_.ui.curve.uiDirty = false;
    return d;
  }
  bool consumeMaskCurveUiDirty() {
    const bool d = state_.ui.maskPane.curveUiDirty;
    state_.ui.maskPane.curveUiDirty = false;
    return d;
  }

  // ---------------- Selections that point into the picture's edits ----------------
  // A curve editor's selected point is an index into a curve, and a snapshot
  // row is an index into the picture's snapshot list. Both stop meaning
  // anything when the edits they point into are replaced, so the code that
  // replaces them calls these (new picture, undo / redo / History jump, a
  // preset or snapshot, a different mask).

  // The Curve pane's selected point.
  void dropCurveSelection() {
    UiState &u = state_.ui;
    u.curve.active = -1;
    u.curve.grabDx = u.curve.grabDy = 0.0f;
    u.curve.uiDirty = true; // repaint without a picture change
  }
  // The Masks pane's Curve tab: its point belongs to the selected mask.
  void dropMaskCurveSelection() {
    UiState &u = state_.ui;
    u.maskPane.curveActive = -1;
    u.maskPane.curveGrabDx = u.maskPane.curveGrabDy = 0.0f;
    u.maskPane.curveUiDirty = true;
  }
  void dropCurveSelections() {
    dropCurveSelection();
    dropMaskCurveSelection();
  }
  // A different picture (or virtual copy) was opened: nothing selected for the
  // previous one applies. The Presets selection stays: presets are files, not
  // part of any picture.
  void resetForNewPicture() {
    dropCurveSelections();
    state_.ui.snapshots.sel = -1;
    state_.ui.vcDeleteArmed.clear();
  }

  // ---------------- Name fields ----------------
  // The TextInput of a name field keeps its text in a shared state; the pane
  // hands it over when it builds the field, so the controllers can follow the
  // selection with it and read and clear it.

  void bindMaskName(std::shared_ptr<TextInputState> s) {
    state_.ui.names.mask = std::move(s);
  }
  void bindPresetName(std::shared_ptr<TextInputState> s) {
    state_.ui.names.preset = std::move(s);
  }
  void bindCropRatio(std::shared_ptr<TextInputState> s) {
    state_.ui.names.cropRatio = std::move(s);
  }
  void bindSnapshotName(std::shared_ptr<TextInputState> s) {
    state_.ui.names.snapshot = std::move(s);
  }

  // Keeps a name field to printable ASCII (the TextInput is ASCII-only) and
  // its name cap. Trimming happens on save, so typing spaces between words
  // still works.
  void filterPresetName(const std::string &typed) {
    filterNameField(state_.ui.names.preset, typed, kPresetNameMax);
  }
  void filterSnapshotName(const std::string &typed) {
    filterNameField(state_.ui.names.snapshot, typed, kSnapshotNameMax);
  }

  // ---------------- Histogram, scopes, clipping ----------------

  // The histogram canvas's width as last laid out (the corner hit test needs it).
  void setHistCanvasWidth(float w) { state_.ui.hist.canvasW = w; }

  // The render code calls this whenever a new picture lands, so the histogram
  // is rebuilt on the next poll.
  void markHistogramStale() { state_.ui.analysis.histStale = true; }

  // The histogram canvas's dirty poll: rebuild only when something marked it
  // stale. Called once per frame by prepareFrame() (app/app.hpp), after the
  // editor's pump, so the painters find the histogram and the clip overlay current.
  void recomputeIfStale() {
    if (state_.ui.analysis.histStale)
      computeHistogram();
  }

  // Rebuilds the R/G/B/luma histograms, the clipping overlay and the scope
  // picture from the image currently on screen (the mid-drag preview, or the
  // full-resolution result), in the picture's own color space. The counting and the overlay are histogram.hpp;
  // this only picks the image and stores the results where the histogram and
  // canvas painters read them.
  void computeHistogram() {
    UiState::Analysis &a = state_.ui.analysis;
    // The picture in its own color space, not the converted one that is on screen: the
    // same numbers Auto Tone and the sliders work on. For an sRGB picture the two are the same image.
    const CanvasImage *img = showPreview(state_, workers_) ? state_.editor.chain.analysisPreview()
                                           : state_.editor.chain.analysisImage();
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
    state_.ui.analysis.clipShadowsOn = shadows;
    state_.ui.analysis.clipHighlightsOn = highlights;
    computeHistogram();
    state_.editor.invalidate();
  }

  // J: both on, or both off if either is currently on.
  void toggleClipping() {
    if (!state_.editor.chain.image)
      return;
    const bool on = !(state_.ui.analysis.clipShadowsOn ||
                      state_.ui.analysis.clipHighlightsOn);
    setClipping(on, on);
  }

  // Shift+J: switch between classic red/blue and per-channel colors. If no
  // overlay is on yet, turn both on so the key always shows something.
  void toggleChannelClipping() {
    if (!state_.editor.chain.image)
      return;
    UiState::Analysis &a = state_.ui.analysis;
    a.clipPerChannel = !a.clipPerChannel;
    if (!a.clipShadowsOn && !a.clipHighlightsOn)
      a.clipShadowsOn = a.clipHighlightsOn = true;
    computeHistogram(); // rebuild the overlay with the new coloring
    state_.editor.invalidate();
  }

  // A click on the pinned canvas (outside the clipping corners): Histogram ->
  // Waveform -> Vectorscope -> Histogram. computeHistogram() rebuilds the scope
  // picture for the new view and bumps histVersion, so the canvas repaints; its
  // height follows scopeKind (see where the canvas is built).
  void cycleScope() {
    if (!state_.editor.chain.image)
      return;
    state_.ui.analysis.scopeKind = scopes::nextKind(state_.ui.analysis.scopeKind);
    computeHistogram();
    state_.editor.invalidate();
  }

  // A left click on the pinned canvas at (lx, ly). The top corners toggle the
  // clipping overlays (shadows left, highlights right); anywhere else cycles
  // the view. Does nothing without a picture. (The click's menu closing and
  // stopPropagation stay in the view.)
  void clickHistogram(float lx, float ly) {
    if (!state_.editor.chain.image)
      return;
    const UiState::Analysis &a = state_.ui.analysis;
    if (ly <= kHistTriHitPx && lx <= kHistTriHitPx)
      setClipping(!a.clipShadowsOn, a.clipHighlightsOn);
    else if (ly <= kHistTriHitPx && state_.ui.hist.canvasW > 0.0f && // painted
             lx >= state_.ui.hist.canvasW - kHistTriHitPx)
      setClipping(a.clipShadowsOn, !a.clipHighlightsOn);
    else
      cycleScope();
  }

  // ---------------- RGB readout under the cursor ----------------
  // Both return true only when the readout changed, so LiteUI repaints only
  // then (see View::onPointerMove: a change marks the canvas dirty).

  bool hoverClear() {
    const bool was = state_.ui.analysis.hoverValid;
    state_.ui.analysis.hoverValid = false;
    return was;
  }

  // Samples the picture the canvas is showing: the original in Before (or the
  // left half of Split), else the edited image / mid-drag preview. (lx, ly) is
  // the pointer in canvas pixels.
  bool hoverSample(float lx, float ly) {
    if (state_.editor.chain.dragging)
      return false; // a drag is running: leave the readout alone
    const float docW = state_.editor.docWidth(), docH = state_.editor.docHeight();
    if (!state_.editor.chain.image || docW <= 0.0f || docH <= 0.0f ||
        state_.editor.view.zoom <= 0.0f)
      return hoverClear();
    const float dx = lx / state_.editor.view.zoom, dy = ly / state_.editor.view.zoom;
    if (dx < 0.0f || dy < 0.0f || dx >= docW || dy >= docH)
      return hoverClear();
    const bool before =
        state_.editor.view.compare == CompareMode::Before ||
        (state_.editor.view.compare == CompareMode::Split &&
         dx < docW * state_.editor.view.splitPos);
    // The pixel under the pointer as bytes: the shown picture is 8-bit; the
    // "Before" side is `source` (16-bit), read at the nearest byte.
    uint8_t px[4];
    if (before && state_.editor.chain.source) {
      const Image16 &src = *state_.editor.chain.source;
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
      // In the picture's own color space, like the Before side above and the histogram.
      const CanvasImage *img = showPreview(state_, workers_) ? state_.editor.chain.analysisPreview()
                                             : state_.editor.chain.analysisImage();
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
    UiState::Analysis &a = state_.ui.analysis;
    const bool changed = !a.hoverValid || a.hoverR != px[0] ||
                         a.hoverG != px[1] || a.hoverB != px[2];
    a.hoverValid = true;
    a.hoverR = px[0];
    a.hoverG = px[1];
    a.hoverB = px[2];
    return changed;
  }

private:
  State &state_;
  Workers &workers_;
  std::unordered_map<int, CanvasTool *> tools_; // activity id -> its tool
  CanvasTool *activeTool_ = nullptr;

  // The one place the open tab changes. Picks that tab's tool; the tool being
  // left is told, so it can drop what it armed.
  void setActivity(int id) {
    state_.ui.activeActivity = id;
    const auto it = tools_.find(id);
    CanvasTool *next = it == tools_.end() ? nullptr : it->second;
    if (next == activeTool_)
      return; // same tool (or still none): nothing was left
    if (CanvasTool *prev = std::exchange(activeTool_, next))
      prev->deactivated();
  }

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