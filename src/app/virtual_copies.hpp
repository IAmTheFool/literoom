// app/virtual_copies.hpp: virtual copies, object masks, adding / deleting masks
#pragma once

#include <algorithm>    // std::min, std::max
#include <cmath>        // std::hypot
#include <cstddef>      // size_t, std::ptrdiff_t
#include <cstdint>      // uint8_t
#include <filesystem>   // std::filesystem::remove
#include <memory>       // std::shared_ptr, std::make_shared
#include <optional>     // std::optional, std::nullopt
#include <string>       // std::string, std::to_string
#include <system_error> // std::error_code
#include <utility>      // std::move
#include <variant>      // std::get_if
#include <vector>       // std::vector

#include "app/constants.hpp"    // kMaskHitPx
#include "app/state/state.hpp"
                                // MaskUi, setStatus
#include "app/controller/controller.hpp" // controller.library (insertEntry,
                                         // removeEntry, openIndex),
                                         // controller.editor (flushSidecar),
                                         // controller.ui
#include "app/masks.hpp" // selMask, selPart, selectMask, maskEditDiscrete,
                         // maskToolActive, selectedPartType
#include "app/saved_edits.hpp"   // sidecarPath
#include "app/sync_busy.hpp"          // syncBusy
#include "app/workers.hpp"       // workers()
#include "core/geometry.hpp"     // GeoFrame
#include "io/file_utils.hpp"     // baseName, filmLower
#include "io/photo_meta.hpp"     // PhotoMeta
#include "io/sidecar.hpp"        // sidecarFileText, sidecarScan
#include "io/virtual_copy.hpp"   // vcImageOf, vcPath, vcFreeId, vcCopyOf,
                                 // kMaxVirtualCopies
#include "mask/mask.hpp" // Mask, MaskSet, MaskPart, MaskOp, MaskType, MaskShape,
                         // kMaxMasks
#include "mask/mask_brush.hpp"      // BrushShape
#include "mask/mask_geom.hpp"       // RadialShape, LinearShape
#include "mask/mask_object.hpp"     // ObjectShape, ObjectMap, ObjectPrompt,
                                    // kObjectMapEdge, nextObjectMapId
#include "mask/mask_polygon.hpp"    // PolygonShape
#include "mask/mask_range.hpp"      // ColorRangeShape, LuminosityShape
#include "mask/mask_rect.hpp"       // RectShape
#include "workers/segment_job.hpp"  // SegmentRequest
#include "workers/sync_job.hpp"     // writeTextAtomic
#include "workers/thumb_worker.hpp" // makeThumb

// ---------------- Virtual copies ----------------
// A virtual copy is another set of edits for the same picture file: its own
// sidecar ("photo.jpg.vc2.literoom.json"), its own filmstrip cell right after
// the picture's, its own rating, flag, label and snapshots. See
// virtual_copy.hpp. Opening one of the open picture's copies reuses the pixels
// (see LibraryController::openIndex), so switching is instant. The strip's own
// bookkeeping (insertEntry / removeEntry) is the library controller's.

// A new virtual copy of the open picture, starting from its current edits
// (snapshots and the rating are not copied), opened at once.
inline void createVirtualCopy() {
  FilmStrip &f = state.library.film;
  if (!state.editor.original || state.editor.imagePath.empty() || state.editor.dragging ||
      syncBusy())
    return;
  const std::string real = vcImageOf(state.editor.imagePath);
  std::vector<int> used;
  size_t last =
      f.files.size(); // the last cell of this picture (it and its copies)
  for (size_t i = 0; i < f.files.size(); ++i)
    if (vcImageOf(f.files[i].path) == real) {
      last = i;
      if (f.files[i].copy > 0)
        used.push_back(f.files[i].copy);
    }
  if (last == f.files.size()) {
    setStatus("This picture is not in the filmstrip", true);
    return;
  }
  const int id = vcFreeId(used);
  if (id == 0) {
    setStatus("A picture holds at most " + std::to_string(kMaxVirtualCopies) +
                  " virtual copies",
              true);
    return;
  }
  controller.editor.flushSidecar(); // the picture being copied keeps its latest
                                    // edits too
  const std::string path = vcPath(real, id);
  const std::string text = sidecarFileText(
      baseName(real), state.editor.original->width, state.editor.original->height,
      state.editor.adjust.toJson(), PhotoMeta{});
  std::string err;
  if (!writeTextAtomic(sidecarPath(path), text, &err)) {
    setStatus("Couldn't create the virtual copy: " + err, true);
    return;
  }
  FilmEntry e;
  e.path = path;
  e.name = baseName(real);
  e.copy = id;
  e.scanned = true; // default rating, flag and label: nothing to read
  e.edited = sidecarScan(text).edited;
  if (state.editor.image)
    e.thumb = makeThumb(*state.editor.image); // it starts out looking like the source
  controller.library.insertEntry(last + 1, std::move(e));
  controller.library.openIndex(static_cast<int>(last) + 1);
  setStatus("Created virtual copy " + std::to_string(id), false);
}

// Deletes the open virtual copy's edits file (the picture and its other copies
// are untouched) and goes back to the original. Asks to be chosen twice.
inline void deleteVirtualCopy() {
  FilmStrip &f = state.library.film;
  if (!state.editor.original || state.editor.imagePath.empty() || state.editor.dragging ||
      syncBusy())
    return;
  const int n = vcCopyOf(state.editor.imagePath);
  if (n == 0) {
    setStatus("Only a virtual copy can be deleted: this is the original", true);
    return;
  }
  if (state.ui.vcDeleteArmed != state.editor.imagePath) {
    state.ui.vcDeleteArmed = state.editor.imagePath;
    setStatus("Choose Delete Virtual Copy again to delete copy " +
                  std::to_string(n) + " and its edits",
              false);
    return;
  }
  state.ui.vcDeleteArmed.clear();
  const std::string path = state.editor.imagePath;
  std::error_code ec;
  std::filesystem::remove(sidecarPath(path), ec);
  if (ec) {
    setStatus("Couldn't delete the virtual copy: " + ec.message(), true);
    return;
  }
  // Nothing of it may be written back when the editor moves on.
  state.editor.sidecarSaved = state.editor.adjust.version();
  state.editor.metaDirty = false;
  state.editor.snapshotsDirty = false;
  const std::string real = vcImageOf(path);
  const auto it = f.byName.find(filmLower(baseName(path)));
  if (it != f.byName.end())
    controller.library.removeEntry(it->second);
  const auto master = f.byName.find(filmLower(baseName(real)));
  if (master != f.byName.end())
    controller.library.openIndex(static_cast<int>(master->second));
  setStatus("Deleted virtual copy " + std::to_string(n), false);
}

