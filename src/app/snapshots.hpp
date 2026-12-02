// app/snapshots.hpp: named snapshots
#pragma once

#include <algorithm> // std::min
#include <cstddef>   // size_t
#include <string>    // std::string, std::to_string
#include <utility>   // std::move

#include "app/state/state.hpp"
#include "app/render_update.hpp" // updateImageFromAdjustments
#include "io/sidecar.hpp"        // NamedSnapshot, SnapshotList, kMaxSnapshots,
                                 // kSnapshotNameMax, kSnapshotsMaxBytes,
                                 // sanitizeSnapshotName, sidecarSnapshotsToJson
// ---------------- Snapshots ----------------
// A snapshot is a named, complete copy of the picture's edits (sliders, curves,
// Color Mix, Color Grading, crop, rotation, straighten AND masks; see
// NamedSnapshot in io/sidecar.hpp). They live in state.editor.snapshots, are saved in
// the picture's sidecar with everything else (snapshotsDirty makes autosave
// write when only the list changed), and are not edits themselves: adding or
// deleting one is not an undo step. Restoring one IS: one step, "Snapshot:
// <n>".

// "Snapshot 1", "Snapshot 2", ...: the first one no snapshot already uses.
inline std::string nextSnapshotName() {
  for (size_t n = 1; n <= kMaxSnapshots + 1; ++n) {
    const std::string cand = "Snapshot " + std::to_string(n);
    bool used = false;
    for (const NamedSnapshot &s : state.editor.snapshots)
      used = used || s.name == cand;
    if (!used)
      return cand;
  }
  return "Snapshot";
}

// Keeps the name field to printable ASCII and the name cap (trimming happens
// on save, so typing spaces between words still works).
inline void filterSnapshotNameField(const std::string &typed) {
  std::string s;
  for (char c : typed)
    if (c >= 0x20 && c <= 0x7E && s.size() < kSnapshotNameMax)
      s.push_back(c);
  if (state.ui.names.snapshot && state.ui.names.snapshot->text != s) {
    state.ui.names.snapshot->text = s;
    state.ui.names.snapshot->cursor =
        std::min(state.ui.names.snapshot->cursor, s.size());
    state.ui.names.snapshot->dirty = true;
  }
}

// Saves the picture's current edits as a snapshot named like the field (or
// "Snapshot <n>" when it is blank).
inline void addSnapshot() {
  if (!state.editor.original)
    return;
  if (state.editor.snapshots.size() >= kMaxSnapshots) {
    setStatus("A picture holds at most " + std::to_string(kMaxSnapshots) +
                  " snapshots: delete one first",
              true);
    return;
  }
  std::string name = sanitizeSnapshotName(
      state.ui.names.snapshot ? state.ui.names.snapshot->text : std::string());
  if (name.empty())
    name = nextSnapshotName();
  NamedSnapshot s;
  s.name = name;
  s.edits = state.editor.adjust.currentEdits();
  // Every snapshot repeats every mask (object bitmaps included) in the
  // sidecar, so the list is bounded in bytes as well as in count.
  SnapshotList trial = state.editor.snapshots;
  trial.push_back(s);
  if (sidecarSnapshotsToJson(trial).dump().size() > kSnapshotsMaxBytes) {
    setStatus("Too many masks to keep another snapshot: delete one first",
              true);
    return;
  }
  state.editor.snapshots = std::move(trial);
  state.editor.snapshotsDirty = true; // autosave writes it
  state.ui.snapshots.sel = static_cast<int>(state.editor.snapshots.size()) - 1;
  if (state.ui.names.snapshot) {
    state.ui.names.snapshot->text.clear();
    state.ui.names.snapshot->cursor = 0;
    state.ui.names.snapshot->scrollOffset = 0.0f;
    state.ui.names.snapshot->dirty = true;
  }
  state.editor.markDirty();
  setStatus("Saved snapshot: " + name, false);
}

// Puts the picture back as snapshot i describes it: one undo step. Geometry and
// masks come back too, so the picture is refreshed exactly as after an undo.
inline void applySnapshotEntry(size_t i) {
  if (state.editor.dragging || !state.editor.original || i >= state.editor.snapshots.size())
    return;
  state.ui.snapshots.sel = static_cast<int>(i);
  const NamedSnapshot &s = state.editor.snapshots[i];
  if (!state.editor.adjust.restoreEdits(s.edits, s.name)) {
    setStatus("Already looks like \"" + s.name + "\"", false);
    state.editor.markDirty();
    return;
  }
  state.ui.dropCurveSelections(); // curves and masks may both have changed
  updateImageFromAdjustments(); // same follow-up as undo() / redo(); clears the
                                // status
  setStatus("Restored snapshot: " + s.name, false);
}

inline void deleteSelectedSnapshot() {
  if (state.ui.snapshots.sel < 0 ||
      static_cast<size_t>(state.ui.snapshots.sel) >= state.editor.snapshots.size())
    return;
  const std::string name =
      state.editor.snapshots[static_cast<size_t>(state.ui.snapshots.sel)].name;
  state.editor.snapshots.erase(state.editor.snapshots.begin() + state.ui.snapshots.sel);
  state.ui.snapshots.sel = -1;
  state.editor.snapshotsDirty = true;
  state.editor.markDirty();
  setStatus("Deleted snapshot: " + name, false);
}
