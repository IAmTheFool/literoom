// app/controller/clone_controller.hpp: the Clone pane's gestures and sliders
//
//   press on empty picture   a new spot; drag to choose its source (a plain click searches for one)
//   press on a circle        move that spot, or its source
// The picture is rebuilt once, when the button or slider is released.
#pragma once

#include <algorithm> // std::clamp
#include <cmath>     // std::hypot

#include "engine/detail/clone_spots.hpp"      // CloneSpot, CloneList
#include "app/constants/activity.hpp"         // kCloneActivity
#include "app/controller/ui_controller.hpp"   // UiController::setStatus
#include "app/state/state.hpp"                // State

class CloneController {
public:
  CloneController(State &state, UiController &ui) : state_(state), ui_(ui) {}

  bool active() const {
    const EditorState &e = state_.editor;
    return state_.ui.activeActivity == kCloneActivity && e.chain.image &&
           e.view.compare == CompareMode::Off;
  }

  // The list as it looks right now: the committed spots, with the gesture in progress.
  CloneList shownSpots() const {
    const EditorState &e = state_.editor;
    CloneList list = e.adjust.spots();
    if (e.clone.mode != CloneUi::Mode::Idle) {
      if (e.clone.index < 0)
        list.push_back(e.clone.draft);
      else if (e.clone.index < static_cast<int>(list.size()))
        list[static_cast<size_t>(e.clone.index)] = e.clone.draft;
    }
    return list;
  }

  void press(float lx, float ly) {
    EditorState &e = state_.editor;
    float x, y;
    if (!active() || !toOriginal(lx, ly, x, y))
      return;
    // The canvas still shows the old crop / rotation: a click would land somewhere else.
    if (e.adjust.orient() != e.chain.orientedFor || e.adjust.angle() != e.chain.rotatedAngle ||
        e.adjust.perspective() != e.chain.rotatedPersp ||
        e.adjust.crop() != e.chain.sourceCrop) {
      ui_.setStatus("Wait for the changes to finish applying", true);
      return;
    }
    CloneUi &u = e.clone;
    const CloneList &list = e.adjust.spots();
    // Topmost first; the spot's own circle before its source circle.
    for (int i = static_cast<int>(list.size()) - 1; i >= 0; --i) {
      const CloneSpot &s = list[static_cast<size_t>(i)];
      const bool onSpot = within(x, y, s.x, s.y, s.radius);
      const bool onSource = i == e.cloneSelected() && within(x, y, s.sx, s.sy, s.radius);
      if (!onSpot && !onSource)
        continue;
      u.mode = onSpot ? CloneUi::Mode::MoveSpot : CloneUi::Mode::MoveSource;
      u.index = u.selected = i;
      u.draft = s;
      u.grabX = x - (onSpot ? s.x : s.sx);
      u.grabY = y - (onSpot ? s.y : s.sy);
      e.invalidate();
      return;
    }
    if (list.size() >= kMaxCloneSpots) {
      ui_.setStatus("No room for more clone spots: delete one first", true);
      return;
    }
    u.mode = CloneUi::Mode::New;
    u.index = -1;
    u.draggedSource = false;
    u.draft = CloneSpot{x, y, x, y, u.radius, u.feather, u.opacity};
    u.draft.heal = u.heal;
    placeSource(u.draft);
    e.invalidate();
  }

  void drag(float lx, float ly) {
    EditorState &e = state_.editor;
    CloneUi &u = e.clone;
    float x, y;
    if (u.mode == CloneUi::Mode::Idle || !toOriginal(lx, ly, x, y, /*clampToPicture=*/true))
      return;
    if (u.mode == CloneUi::Mode::New) {
      if (within(x, y, u.draft.x, u.draft.y, u.draft.radius * 0.5f))
        return; // still a click
      u.draft.sx = x;
      u.draft.sy = y;
      u.draggedSource = true;
    } else if (u.mode == CloneUi::Mode::MoveSpot) {
      u.draft.x = std::clamp(x - u.grabX, 0.0f, 1.0f);
      u.draft.y = std::clamp(y - u.grabY, 0.0f, 1.0f);
    } else {
      u.draft.sx = std::clamp(x - u.grabX, 0.0f, 1.0f);
      u.draft.sy = std::clamp(y - u.grabY, 0.0f, 1.0f);
    }
    e.invalidate();
  }

  void release() {
    EditorState &e = state_.editor;
    if (e.clone.mode == CloneUi::Mode::Idle)
      return;
    // A plain click: look for the best source (the one beside it stays if none fits).
    if (e.clone.mode == CloneUi::Mode::New && !e.clone.draggedSource && e.chain.original)
      findCloneSource(*searchImage(), e.clone.draft, e.adjust.spots());
    const CloneList list = shownSpots();
    if (e.clone.index < 0)
      e.clone.selected = static_cast<int>(list.size()) - 1;
    e.clone.mode = CloneUi::Mode::Idle;
    commit(list, -1);
    rebuild();
  }

  void cancel() {
    if (state_.editor.clone.mode == CloneUi::Mode::Idle)
      return;
    state_.editor.clone.mode = CloneUi::Mode::Idle;
    state_.editor.invalidate();
  }

  // A slider: the selected spot, or the settings the next one gets.
  void setValue(float CloneSpot::*field, float CloneUi::*next, float v, int fieldKey) {
    EditorState &e = state_.editor;
    e.clone.*next = v;
    const int i = e.cloneSelected();
    if (i >= 0) {
      CloneList list = e.adjust.spots();
      list[static_cast<size_t>(i)].*field = v;
      commit(list, i * 4 + fieldKey);
    }
    e.invalidate();
  }
  float value(float CloneSpot::*field, float CloneUi::*next) const {
    const EditorState &e = state_.editor;
    const int i = e.cloneSelected();
    return i < 0 ? e.clone.*next : e.adjust.spots()[static_cast<size_t>(i)].*field;
  }
  // Clone or heal: for the selected spot, and for the ones placed from now on.
  bool healing() const {
    const EditorState &e = state_.editor;
    const int i = e.cloneSelected();
    return i < 0 ? e.clone.heal : e.adjust.spots()[static_cast<size_t>(i)].heal;
  }
  void setHealing(bool heal) {
    EditorState &e = state_.editor;
    e.clone.heal = heal;
    const int i = e.cloneSelected();
    if (i >= 0) {
      CloneList list = e.adjust.spots();
      list[static_cast<size_t>(i)].heal = heal;
      commit(list, -1);
      rebuild();
    }
    e.invalidate();
  }
  void endEdit() {
    state_.editor.adjust.endSpotEdit();
    rebuild();
  }

  // Another source for the selected spot.
  void findAnotherSource() {
    EditorState &e = state_.editor;
    const int i = e.cloneSelected();
    if (i < 0 || !e.chain.original) {
      ui_.setStatus("Select a spot first", true);
      return;
    }
    CloneList list = e.adjust.spots();
    CloneList others = list;
    others.erase(others.begin() + i);
    if (!findCloneSource(*searchImage(), list[static_cast<size_t>(i)], others, true)) {
      ui_.setStatus("No other source fits for this spot", true);
      return;
    }
    commit(list, -1);
    rebuild();
  }
  void deselect() {
    state_.editor.clone.selected = -1;
    state_.editor.invalidate();
  }
  void deleteSelected() {
    EditorState &e = state_.editor;
    const int i = e.cloneSelected();
    if (i < 0)
      return;
    CloneList list = e.adjust.spots();
    list.erase(list.begin() + i);
    e.clone.selected = -1;
    commit(list, -1);
    rebuild();
  }
  void deleteAll() {
    state_.editor.clone.selected = -1;
    commit({}, -1);
    rebuild();
  }

private:
  // The picture the spots are placed on.
  std::shared_ptr<Image16> searchImage() const {
    const ChainState &c = state_.editor.chain;
    return c.lensed ? c.lensed : c.original;
  }
  void commit(const CloneList &list, int key) { state_.editor.adjust.setSpots(list, key); }
  void rebuild() {
    state_.editor.chain.adjustDirty = true; // the chain sees the spots changed
    state_.editor.invalidate();
  }

  // Canvas point -> 0..1 of the original picture. False outside the shown picture.
  bool toOriginal(float lx, float ly, float &x, float &y, bool clampToPicture = false) const {
    const EditorState &e = state_.editor;
    if (e.view.zoom <= 0.0f)
      return false;
    float px = lx / e.view.zoom, py = ly / e.view.zoom;
    const float w = e.docWidth(), h = e.docHeight();
    if (!clampToPicture && !(px >= 0.0f && py >= 0.0f && px < w && py < h))
      return false;
    const GeoFrame f = e.adjust.geoFrame();
    double ox, oy;
    f.toOrig(std::clamp(px, 0.0f, w), std::clamp(py, 0.0f, h), ox, oy);
    x = std::clamp(static_cast<float>(ox / f.origW), 0.0f, 1.0f);
    y = std::clamp(static_cast<float>(oy / f.origH), 0.0f, 1.0f);
    return true;
  }

  bool within(float x, float y, float cx, float cy, float radius) const {
    const GeoFrame f = state_.editor.adjust.geoFrame();
    const double r = radius * std::min(f.origW, f.origH);
    return std::hypot((x - cx) * f.origW, (y - cy) * f.origH) <= r;
  }

  // The default source of a plain click: 2.5 radii to the right, else to the left.
  void placeSource(CloneSpot &s) const {
    const GeoFrame f = state_.editor.adjust.geoFrame();
    const float step =
        static_cast<float>(2.5 * s.radius * std::min(f.origW, f.origH) / f.origW);
    s.sx = std::clamp(s.x + step + s.radius < 1.0f ? s.x + step : s.x - step, 0.0f, 1.0f);
    s.sy = s.y;
  }

  State &state_;
  UiController &ui_;
};
