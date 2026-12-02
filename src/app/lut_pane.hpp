// app/lut_pane.hpp: 3D LUT list, previews and cache
//
// The data (the rows, the preview bookkeeping) and the read-only helpers: where
// the picture's LUT stands, the pane's texts. What changes them (refresh, apply,
// remove, import, the per-frame preview poll) is LookController (controller.look).
// This header includes no controller, so EditorController can use it.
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

#include "color/lut3d.hpp"      // LutRef
#include "core/adjustments.hpp" // AdjId
#include "io/lut_library.hpp" // LutEntry, LutStatus, LutResolved, clearLutCache,
// lutDir, listLutEntries, acquireLut, importLutFile
#include "workers/lut_preview_worker.hpp" // LutPreviewJob, LutPreviewResult

#include "app/constants.hpp"    // kLutRows, kLutsActivity
#include "app/state/state.hpp"
#include "app/workers.hpp"      // workers().lutPreview

// ---------------- 3D LUTs ----------------
// The LUTs pane (see "LUTs" in main): the library's .cube files as a list, each
// with a preview of the open picture under that LUT. The picture's own LUT is
// part of its edits (AdjustmentSet::lut(), with LUT Amount as its strength);
// everything here is the UI around it. The library and its cache are
// io/lut_library.hpp, the previews are workers/lut_preview_worker.hpp.
struct LutRow {
  LutEntry entry; // name + path (hash and size arrive with the preview)
  std::shared_ptr<const CanvasImage>
      thumb;                 // null until made, or with no picture open
  std::string error;         // why the file can't be used; "" if it can
  std::string warning;       // "may expect camera-log input"; "" if not
  uint64_t paintVersion = 0; // changes whenever what the row shows changes
};
inline std::vector<LutRow> gLuts;
inline bool gLutsLoaded =
    false; // the folder was listed since the pane was last opened
inline uint64_t gLutPaintCounter = 0;
inline uint64_t gLutSerial = 0; // the job whose results are taken in

// What the previews were made for: the picture's pixels and the edit state. A
// change of either makes them stale. The LUTs pane's own changes (choosing a
// LUT, its amount) do not, because a preview shows every LUT on the picture
// WITHOUT the one it has now (see lutPreviewsFollow).
struct LutBuilt {
  bool valid = false;
  const CanvasImage *source = nullptr;
  uint64_t version = 0;
};
inline LutBuilt gLutBuilt;
inline uint64_t gLutCacheEpoch =
    1; // bumped when the LUT cache is emptied (see currentLutStatus)

// Empties the library's cache: a LUT file may have changed (an import, another
// picture).
inline void dropLutCache() {
  clearLutCache();
  ++gLutCacheEpoch;
}

// Where the open picture's LUT stands in the library. Looked up again only when
// the edit state or the cache changed (the pane's text asks every frame).
inline LutStatus currentLutStatus() {
  static uint64_t forVersion = 0, forEpoch = 0;
  static LutStatus cached = LutStatus::None;
  if (forVersion != state.editor.adjust.version() || forEpoch != gLutCacheEpoch) {
    cached = state.editor.adjust.lutStatus();
    forVersion = state.editor.adjust.version();
    forEpoch = gLutCacheEpoch;
  }
  return cached;
}

// Says so in the status bar when the picture's LUT can't be used as it was
// chosen: gone from the library, damaged, or a file that has changed since.
// True if it said something.
inline bool noteLutProblem() {
  const std::string name = "\"" + state.editor.adjust.lut().name + "\"";
  switch (currentLutStatus()) {
  case LutStatus::Missing:
    setStatus("LUT " + name +
                  " is not in the LUT library: the picture shows without it",
              true);
    return true;
  case LutStatus::Unreadable:
    setStatus("LUT " + name + " can't be read: the picture shows without it",
              true);
    return true;
  case LutStatus::HashChanged:
    setStatus("LUT " + name + " has changed since it was chosen", false);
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
inline bool lutPreviewsCurrent() {
  return gLutBuilt.valid && gLutBuilt.source == state.editor.source.get() &&
         gLutBuilt.version == state.editor.adjust.version();
}

// The line under a row's name: the table size, or why the file can't be used.
inline std::string lutRowDetail(size_t i) {
  if (i >= gLuts.size())
    return std::string();
  const LutRow &r = gLuts[i];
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
inline std::string lutCurrentText() {
  const LutRef &r = state.editor.adjust.lut();
  if (r.empty())
    return "No LUT on this picture";
  switch (currentLutStatus()) {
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
