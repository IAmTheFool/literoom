// app/services/lut_queries.hpp: 3D LUT list, previews and cache
//
// Read-only helpers over state.lut and the picture's LUT: where it stands in
// the library, the pane's texts, the cache drop. What changes the rows (refresh,
// apply, remove, import, the per-frame preview poll) is LookController
// (controller.look).
// It includes no controller: the one function that speaks (noteLutProblem) takes
// a StatusFn, so EditorController can use this header without a folder cycle.
// Every function takes the State (and StatusFn) it works on: nothing here
// reaches a global.
#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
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
#include "engine/workers/lut_resolve_job.hpp"   // LutResolveJob, LutResolveResult

#include "app/services/status_fn.hpp" // StatusFn
#include "app/state/state.hpp"
#include "app/services/workers.hpp"      // Workers (.lutPreview)

// ---------------- 3D LUTs ----------------
// The LUTs pane (see "LUTs" in main): the library's .cube files as a list, each
// with a preview of the open picture under that LUT. The picture's own LUT is
// part of its edits (AdjustmentSet::lut(), with LUT Amount as its strength);
// everything here is the UI around it. The library and its cache are
// engine/io/lut_library.hpp, the previews are engine/workers/lut_preview_worker.hpp.
// (The rows and the preview bookkeeping are state.lut: app/state/lut_state.hpp.)

// Empties the library's cache: a LUT file may have changed (an import, another
// picture). What the UI had resolved is forgotten with it.
inline void dropLutCache(State &state) {
  clearLutCache();
  ++state.lut.cacheEpoch;
  state.lut.current = LutState::Resolved{};
  state.lut.requested = LutState::Resolved{};
}

// What the UI thread knows of the open picture's LUT right now.
struct LutNow {
  std::shared_ptr<const Lut3D> table; // null: no LUT, one that can't be used, or not loaded yet
  LutStatus status = LutStatus::None; // meaningful unless `pending`
  bool pending = false;               // being loaded: the table will arrive, and the picture
                                      // is rendered again then (collectLutResolve)
};

// The table for the open picture's LUT. NEVER READS A FILE: it uses what is already
// resolved, or the library's cache (peekLut), and otherwise asks the LUT resolve worker
// once and says `pending`. Until the answer comes the picture is rendered without the
// LUT; collectLutResolve brings it in and the caller renders again.
inline LutNow resolveCurrentLut(State &state, Workers &workers) {
  const LutRef &ref = state.editor.adjust.lut();
  LutState &l = state.lut;
  LutNow now;
  if (ref.empty())
    return now;
  const std::string key = lutCacheKey(ref);
  if (l.current.key != key || l.current.epoch != l.cacheEpoch) {
    if (const auto hit = peekLut(ref)) {
      l.current = LutState::Resolved{key, l.cacheEpoch, *hit};
    } else {
      if (l.requested.key != key || l.requested.epoch != l.cacheEpoch) {
        workers.lutResolve.submit(LutResolveJob{ref, l.cacheEpoch});
        l.requested = LutState::Resolved{key, l.cacheEpoch, LutResolved{}};
      }
      now.pending = true;
      return now;
    }
  }
  now.table = l.current.lut.lut;
  now.status = lutStatusFor(l.current.lut, ref);
  return now;
}

// Takes in a finished LUT resolve (once per frame, UI thread). True if the picture has to be
// rendered again, now that its table is known.
inline bool collectLutResolve(State &state, Workers &workers) {
  LutState &l = state.lut;
  std::optional<LutResolveResult> r;
  try {
    r = workers.lutResolve.collect();
  } catch (const std::exception &) {
    // Loading failed outright: count the LUT as unreadable rather than asking again forever.
    if (l.requested.epoch == l.cacheEpoch && !l.requested.key.empty()) {
      LutResolved bad;
      bad.status = LutStatus::Unreadable;
      l.current = LutState::Resolved{l.requested.key, l.cacheEpoch, bad};
      l.requested = LutState::Resolved{};
      return true;
    }
    return false;
  }
  if (!r)
    return false;
  l.requested = LutState::Resolved{};
  if (r->epoch != l.cacheEpoch)
    return true; // the cache was emptied meanwhile: ask again
  l.current = LutState::Resolved{lutCacheKey(r->ref), r->epoch, std::move(r->resolved)};
  return true;
}

// The table of the open picture's LUT if the UI already has it (resolved, or in the library's
// cache), else null. Reads nothing and asks for nothing: for the code that only looks at the
// picture (the mask samplers), which can do without the LUT for a moment.
inline std::shared_ptr<const Lut3D> knownLutTable(const State &state) {
  const LutRef &ref = state.editor.adjust.lut();
  if (ref.empty())
    return nullptr;
  const LutState &l = state.lut;
  if (l.current.key == lutCacheKey(ref) && l.current.epoch == l.cacheEpoch)
    return l.current.lut.lut;
  if (const auto hit = peekLut(ref))
    return hit->lut;
  return nullptr;
}

// Where the open picture's LUT stands in the library, as far as the UI knows: nothing is read
// and nothing is asked for. Empty while the answer is not in yet (the caller treats that as "no
// problem known").
inline std::optional<LutStatus> currentLutStatus(const State &state) {
  const LutRef &ref = state.editor.adjust.lut();
  if (ref.empty())
    return LutStatus::None;
  const LutState &l = state.lut;
  if (l.current.key == lutCacheKey(ref) && l.current.epoch == l.cacheEpoch)
    return lutStatusFor(l.current.lut, ref);
  if (const auto hit = peekLut(ref))
    return lutStatusFor(*hit, ref);
  return std::nullopt;
}

// Says so in the status bar when the picture's LUT can't be used as it was
// chosen: gone from the library, damaged, or a file that has changed since.
// True if it said something.
inline bool noteLutProblem(State &state, const StatusFn &status) {
  const std::string name = "\"" + state.editor.adjust.lut().name + "\"";
  switch (currentLutStatus(state).value_or(LutStatus::None)) {
  case LutStatus::Missing:
    status("LUT " + name +
               " is not in the LUT library: the picture shows without it",
           true);
    return true;
  case LutStatus::Unreadable:
    status("LUT " + name + " can't be read: the picture shows without it",
           true);
    return true;
  case LutStatus::HashChanged:
    status("LUT " + name + " has changed since it was chosen", false);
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
  return state.lut.built.valid && state.lut.built.source == state.editor.chain.source.get() &&
         state.lut.built.version == state.editor.adjust.version() &&
         state.lut.built.displayBuild == state.editor.display.builds;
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
  switch (currentLutStatus(state).value_or(LutStatus::None)) {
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
