// app/shared/film_list.hpp: the filmstrip's layout numbers, folder listing and filter-bar items
//
// What LibraryController and the filmstrip painter (app/widgets/filmstrip.hpp)
// share: the layout constants, listing a folder's pictures (with their virtual
// copies), the filter bar's item list (painting and clicking both read it, so
// they can't disagree), and the label / star texts. No painting, no controller.
// makeThumb / ThumbWorker / kFilmThumbW,H live in thumb_worker.hpp.
#pragma once

#include <cstddef>    // size_t
#include <filesystem> // std::filesystem::path
#include <map>        // std::map
#include <string>     // std::string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "app/state/state.hpp"
#include "engine/io/file_utils.hpp"   // baseName, fsPath, u8ToString, listImageFiles
#include "engine/io/photo_meta.hpp"   // PhotoMeta, PhotoFlag, MetaFilter, kMaxRating, kLabelCount
#include "engine/io/virtual_copy.hpp" // listVirtualCopies, vcPath, vcImageOf

// ---------------- Filmstrip: the folder's pictures ----------------
inline constexpr float kFilmBarH = 26.0f;    // the filter bar on top of the cells
inline constexpr float kFilmCellsH = 104.0f; // the row of thumbnails below it
inline constexpr float kFilmH = kFilmBarH + kFilmCellsH;
inline constexpr float kFilmCellW = 108.0f;
inline constexpr size_t kFilmMaxFiles = 5000; // a bigger folder shows its first 5000

// A folder's virtual copies, by lower-case picture name.
using VcMap = std::map<std::string, std::vector<int>>; // see listVirtualCopies

// Adds one entry. The name index is keyed by the path's own last part, so a
// virtual copy ("photo.jpg|vc2") never collides with its picture.
inline void filmPushEntry(FilmStrip &f, const std::string &path,
                          const std::string &name, int copy) {
  FilmEntry e;
  e.path = path;
  e.name = name;
  e.copy = copy;
  f.byName[filmLower(baseName(path))] = f.files.size();
  f.files.push_back(std::move(e));
}

// A picture, then its virtual copies (`copies`: the folder's, by lower-case
// name).
inline void filmPushWithCopies(FilmStrip &f, const std::string &path,
                               const std::string &name, const VcMap &copies) {
  filmPushEntry(f, path, name, 0);
  if (const auto it = copies.find(filmLower(name)); it != copies.end())
    for (const int n : it->second)
      filmPushEntry(f, vcPath(path, n), name, n);
}

// Lists the JPEG / PNG files of `folder` into a new strip (not yet shown).
inline FilmStrip filmListFolder(const std::string &folder) {
  FilmStrip f;
  f.folder = folder;
  const std::filesystem::path base = fsPath(folder);
  const VcMap copies = listVirtualCopies(folder, kFilmMaxFiles);
  for (auto &name : listImageFiles(folder, kFilmMaxFiles))
    filmPushWithCopies(f, u8ToString(base / fsPath(name)), name, copies);
  return f;
}

// ---- The filter bar (top of the strip) ----
// Five stars ("at least N", click the lit one again to switch it off), Pick and
// Reject, five color labels, and "Clear" while a filter is on. Painting and
// clicking both read the same list, so they can't disagree.
inline constexpr float kBarPad = 8.0f, kBarBtn = 22.0f, kBarGap = 14.0f;
inline constexpr float kBarPickW = 38.0f, kBarRejectW = 52.0f, kBarClearW = 44.0f;
inline const char *const kLabelDisplay[kLabelCount] = {"Red", "Yellow", "Green",
                                                       "Blue", "Purple"};

struct FilmBarItem {
  enum Kind { None, Star, Pick, Reject, Label, Clear };
  Kind kind = None;
  int n = 0; // the star count or the label number
  float x = 0.0f, w = 0.0f;
};

inline std::vector<FilmBarItem> filmBarItems(const State &state) {
  std::vector<FilmBarItem> v;
  float x = kBarPad;
  auto add = [&](FilmBarItem::Kind k, int n, float w) {
    FilmBarItem it;
    it.kind = k;
    it.n = n;
    it.x = x;
    it.w = w;
    v.push_back(it);
    x += w;
  };
  for (int s = 1; s <= kMaxRating; ++s)
    add(FilmBarItem::Star, s, kBarBtn);
  x += kBarGap;
  add(FilmBarItem::Pick, 0, kBarPickW);
  add(FilmBarItem::Reject, 0, kBarRejectW);
  x += kBarGap;
  for (int c = 1; c <= kLabelCount; ++c)
    add(FilmBarItem::Label, c, kBarBtn);
  if (state.library.film.filter.active()) {
    x += kBarGap;
    add(FilmBarItem::Clear, 0, kBarClearW);
  }
  return v;
}

inline std::string starsText(int n) {
  std::string s;
  for (int i = 0; i < n; ++i)
    s += "\xE2\x98\x85"; // U+2605 BLACK STAR
  return s;
}
