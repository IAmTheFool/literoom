// app/runtime/lut_queries.hpp: 3D LUT list, previews and cache
//
// Read-only helpers over state.lut and the picture's LUT: where it stands in
// the library, the pane's texts, the cache drop. What changes the rows (refresh,
// apply, remove, import, the per-frame preview poll) is LookController
// (controller.look).
// It includes only UiController (for the status line), no controller that
// depends on the editor, so EditorController can use it. Every function takes
// the State (and UiController) it works on: nothing here reaches a global.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "liteui.hpp" // CanvasImage

#include "engine/color/lut3d.hpp"      // LutRef
#include "engine/core/adjustments.hpp" // AdjId
#include "engine/io/lut_library.hpp" // LutEntry, LutStatus, LutResolved, clearLutCache,
// lutDir, listLutEntries, acquireLut, importLutFile
#include "engine/workers/lut_preview_worker.hpp" // LutPreviewJob, LutPreviewResult

#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/state/state.hpp"
#include "app/runtime/workers.hpp"      // Workers (.lutPreview)

// ---------------- 3D LUTs ----------------
// The LUTs pane (see "LUTs" in main): the library's .cube files as a list, each
// with a preview of the open picture under that LUT. The picture's own LUT is
// part of its edits (AdjustmentSet::lut(), with LUT Amount as its strength);
// everything here is the UI around it. The library and its cache are
// engine/io/lut_library.hpp, the previews are engine/workers/lut_preview_worker.hpp.
// (The rows and the preview bookkeeping are state.lut: app/state/lut_state.hpp.)

// Empties the library's cache: a LUT file may have changed (an import, another
// picture).
inline void dropLutCache(State &state) {
  clearLutCache();
  ++state.lut.cacheEpoch;
}

// Where the open picture's LUT stands in the library. Looked up again only when
// the edit state or the cache changed (the pane's text asks every frame).
inline LutStatus currentLutStatus(State &state) {
  LutState &l = state.lut;
  if (l.statusForVersion != state.editor.adjust.version() ||
      l.statusForEpoch != l.cacheEpoch) {
    l.statusCached = state.editor.adjust.lutStatus();
    l.statusForVersion = state.editor.adjust.version();
    l.statusForEpoch = l.cacheEpoch;
  }
  return l.statusCached;
}

// Says so in the status bar when the picture's LUT can't be used as it was
// chosen: gone from the library, damaged, or a file that has changed since.
// True if it said something.
inline bool noteLutProblem(State &state, UiController &ui) {
  const std::string name = "\"" + state.editor.adjust.lut().name + "\"";
  switch (currentLutStatus(state)) {
  case LutStatus::Missing:
    ui.setStatus("LUT " + name +
                  " is not in the LUT library: the picture shows without it",
              true);
    return true;
  case LutStatus::Unreadable:
    ui.setStatus("LUT " + name + " can't be read: the picture shows without it",
              true);
    return true;
  case LutStatus::HashChanged:
    ui.setStatus("LUT " + name + " has changed since it was chosen", false);
    return true;
  default:
    return false;
  }
}

// "line 3: ..." out of "file.cube: line 3: ..." (the row already names the
// file).
inline std::string lutReason(const std::string &error) {
  const size_t k = error.find(": ");
  return k == std::string::npos ? error : error.substr(k + 2);
}

// The previews match the picture and its edits as they are right now.
inline bool lutPreviewsCurrent(const State &state) {
  return state.lut.built.valid && state.lut.built.source == state.editor.source.get() &&
         state.lut.built.version == state.editor.adjust.version();
}

// The line under a row's name: the table size, or why the file can't be used.
inline std::string lutRowDetail(const State &state, size_t i) {
  if (i >= state.lut.rows.size())
    return std::string();
  const LutRow &r = state.lut.rows[i];
  if (!r.error.empty())
    return "Can't be read: " + lutReason(r.error);
  std::string s;
  if (r.entry.size > 0)
    s = std::to_string(r.entry.size) + "\u00B3 points";
  if (!r.warning.empty())
    s += std::string(s.empty() ? "" : "  \u2022  ") +
         "may expect camera-log input";
  return s;
}

// What the pane says about the picture's own LUT.
inline std::string lutCurrentText(State &state) {
  const LutRef &r = state.editor.adjust.lut();
  if (r.empty())
    return "No LUT on this picture";
  switch (currentLutStatus(state)) {
  case LutStatus::Missing:
    return "LUT \"" + r.name + "\" is not in the library, so it has no effect";
  case LutStatus::Unreadable:
    return "LUT \"" + r.name + "\" can't be read, so it has no effect";
  case LutStatus::HashChanged:
    return "LUT: " + r.name + " (the file has changed since it was chosen)";
  default:
    return "LUT: " + r.name;
  }
}

// Keeps a copy of a saved-edits file that is about to be ignored, as
// "<sidecar>.bak", so that the edits the next autosave replaces it with can't
// destroy what was in it. An existing .bak is left alone (the first copy is the
// one worth keeping). True if the copy exists afterwards.
inline bool backUpIgnoredSidecar(const std::filesystem::path &sidecar) {
  std::filesystem::path bak = sidecar;
  bak += ".bak";
  std::error_code ec;
  std::filesystem::copy_file(sidecar, bak,
                             std::filesystem::copy_options::skip_existing, ec);
  return !ec;
}
