// app/state/library_state.hpp: the open folder's pictures (`state.library`)
//
// The filmstrip: one FilmEntry per picture, the multi-selection, the filter,
// the scroll position. UI thread only.
//
// NOT here: the OPEN picture's rating / flag / label (`state.editor.meta`) and
// its snapshots. They are saved in the open picture's sidecar together with
// its edits, so they stay with the editor; the strip's FilmEntry::meta is only
// a mirror of them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "liteui.hpp" // CanvasImage, CanvasTexture

#include "io/photo_meta.hpp" // PhotoMeta, MetaFilter

// One picture in the open folder, as the filmstrip shows it.
struct FilmEntry {
  std::string path;                         // full path (UTF-8)
  std::string name;                         // file name only
  std::shared_ptr<const CanvasImage> thumb; // null until made
  // The GPU-side copy of `thumb` that paintFilmstrip draws (see
  // filmThumbTexture). Made lazily while painting, hence mutable.
  mutable std::shared_ptr<CanvasTexture> thumbTex;
  mutable std::shared_ptr<const CanvasImage> thumbTexOf; // what thumbTex shows
  bool failed = false;   // couldn't be decoded: plain box
  bool edited = false;   // has saved edits (a sidecar file)
  bool selected = false; // in the multi-selection (Sync Settings)
  PhotoMeta meta;        // rating / flag / color label
  bool scanned = false;  // `meta` has been read from the sidecar
  int copy = 0;          // 0: the picture's own edits; n: virtual
                         // copy n (its `path` is "<file>|vc<n>",
                         // see virtual_copy.hpp; `name` is the file's)
};

// The pictures of the folder the open picture lives in (JPEG / PNG, natural
// name order), plus the strip's scroll position.
struct FilmStrip {
  std::vector<FilmEntry> files;
  std::unordered_map<std::string, size_t> byName; // lower-case name -> index
  std::string folder;
  int current = -1;          // index of the picture that is open
  int target = -1;           // the one last asked for (== current when idle)
  int anchor = -1;           // where a Shift-click range starts
  float scrollX = 0.0f;      // pixels scrolled
  float viewW = 0.0f;        // strip width at the last paint
  bool visible = true;       // View > Toggle Filmstrip
  bool dirty = true;         // repaint wanted
  uint64_t thumbVersion = 0; // adjust.version() when the open picture's
                             // thumbnail was last (re)made
  MetaFilter filter;         // the filter bar's state (rating / flag / label)
  std::vector<int> view;     // indices into `files` the strip shows, ascending
                             // (see filmRebuildView)
};

struct LibraryState {
  FilmStrip film;
};
