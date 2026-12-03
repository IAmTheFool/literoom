// app/widgets/filmstrip.hpp: the filmstrip: layout, folder listing, filter bar items, paint
#pragma once

#include <algorithm>  // std::min, std::max, std::clamp
#include <array>      // std::array
#include <cmath>      // std::floor
#include <cstddef>    // size_t
#include <filesystem> // std::filesystem::path
#include <map>        // std::map
#include <memory>     // std::shared_ptr, std::make_shared
#include <string>     // std::string, std::to_string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp"            // CanvasContext, CanvasTexture, CanvasImage, Color,
                                 // TextAlign, TextBaseline

#include "app/constants/theme.hpp" // kColorAccent, kColorActivityActive, kColorRootBg,
                                   // kColorTextDark, kColorTextFaint, kColorTextMuted, kColorTrack
#include "engine/core/limits.hpp" // kFilmThumbH, kFilmThumbW
#include "app/state/state.hpp"
#include "engine/io/file_utils.hpp"     // baseName, fsPath, u8ToString, listImageFiles
#include "engine/io/photo_meta.hpp"     // PhotoMeta, PhotoFlag, MetaFilter, kMaxRating, kLabelCount
#include "engine/io/virtual_copy.hpp"   // listVirtualCopies, vcPath, vcImageOf
#include "engine/workers/thumb_worker.hpp" // makeThumb, kFilmThumbW, kFilmThumbH

// BEGIN filmstrip
// ---------------- Filmstrip: the folder's pictures ----------------
// A strip under the canvas with a thumbnail of every JPEG / PNG in the open
// picture's folder. Click one (or press Left / Right) to open it; a dot marks
// pictures that have saved edits. It is one canvas that paints only the cells
// in view, so a folder of thousands costs nothing extra. Thumbnails are made
// by a background thread, nearest-to-the-open-picture first, and the open
// picture's thumbnail is refreshed (edits included) when you leave it.
inline constexpr float kFilmBarH = 26.0f;    // the filter bar on top of the cells
inline constexpr float kFilmCellsH = 104.0f; // the row of thumbnails below it
inline constexpr float kFilmH = kFilmBarH + kFilmCellsH;
inline constexpr float kFilmCellW = 108.0f;
inline constexpr size_t kFilmMaxFiles = 5000; // a bigger folder shows its first 5000

// makeThumb / ThumbWorker / kFilmThumbW,H live in thumb_worker.hpp.
// (the one ThumbWorker is workers().thumb, app/runtime/workers.hpp)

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

// The strip's logic (rebuild the view, scroll, open, select, filter, thumbnail
// jobs, add / remove entries) is LibraryController (app/controller/
// library_controller.hpp). This header keeps what the controller and the
// painter share: the layout constants, the folder listing, the filter bar's
// item list, and the painter.

// ---- The filter bar (top of the strip) ----
// Five stars ("at least N", click the lit one again to switch it off), Pick and
// Reject, five color labels, and "Clear" while a filter is on. Painting and
// clicking both read the same list, so they can't disagree.
inline constexpr float kBarPad = 8.0f, kBarBtn = 22.0f, kBarGap = 14.0f;
inline constexpr float kBarPickW = 38.0f, kBarRejectW = 52.0f, kBarClearW = 44.0f;
inline constexpr std::array<Color, kLabelCount> kLabelColors = {
    Color{225, 70, 70}, Color{232, 196, 60}, Color{80, 185, 100},
    Color{70, 130, 230}, Color{165, 100, 215}};
inline const char *const kLabelDisplay[kLabelCount] = {"Red", "Yellow", "Green",
                                                       "Blue", "Purple"};

struct FilmBarItem {
  enum Kind { None, Star, Pick, Reject, Label, Clear };
  Kind kind = None;
  int n = 0; // the star count or the label number
  float x = 0.0f, w = 0.0f;
};

inline std::vector<FilmBarItem> filmBarItems() {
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

// The texture paintFilmstrip draws for `e`: built from e.thumb the first time
// and again whenever e.thumb is replaced (the worker delivers a thumbnail, or
// the open picture's own is refreshed with its edits). Every thumbnail keeps
// its own GPU copy across repaints. drawImage has ONE cache slot per canvas,
// so drawing a row of thumbnails with it re-uploaded every visible one on
// every repaint (scroll, hover, selection). thumbTexOf holds the source image
// so its address cannot be reused while it is compared. Null if there is no
// thumbnail or the texture could not be made.
inline const std::shared_ptr<CanvasTexture> &filmThumbTexture(const FilmEntry &e) {
  if (e.thumbTexOf != e.thumb) {
    e.thumbTex.reset();
    e.thumbTexOf = e.thumb;
    if (e.thumb && e.thumb->width > 0 && e.thumb->height > 0) {
      auto t = std::make_shared<CanvasTexture>(e.thumb->width, e.thumb->height);
      if (t->update(0, 0, *e.thumb))
        e.thumbTex = std::move(t);
    }
  }
  return e.thumbTex;
}

inline void paintFilmstrip(CanvasContext &ctx) {
  FilmStrip &f = state.library.film;
  const float W = ctx.width();
  f.viewW = W;
  // Keep the scroll offset inside the strip (the same clamp as
  // LibraryController::clampScroll, which this header cannot call: the
  // controller includes this file).
  f.scrollX = std::clamp(
      f.scrollX, 0.0f,
      std::max(0.0f, static_cast<float>(f.view.size()) * kFilmCellW - W));
  ctx.setFillColor(kColorRootBg);
  ctx.fillRect(0, 0, W, kFilmH);
  if (f.files.empty())
    return;

  // ---- filter bar ----
  {
    const MetaFilter &fl = f.filter;
    const Color gold{255, 205, 60};
    ctx.setFont("", 12.0f);
    ctx.setTextBaseline(TextBaseline::Top);
    ctx.setTextAlign(TextAlign::Center);
    for (const FilmBarItem &it : filmBarItems()) {
      const float cx = it.x + it.w / 2.0f;
      bool on = false;
      switch (it.kind) {
      case FilmBarItem::Star:
        on = it.n <= fl.minRating;
        break;
      case FilmBarItem::Pick:
        on = (fl.flags & (1u << static_cast<unsigned>(PhotoFlag::Pick))) != 0;
        break;
      case FilmBarItem::Reject:
        on = (fl.flags & (1u << static_cast<unsigned>(PhotoFlag::Reject))) != 0;
        break;
      case FilmBarItem::Label:
        on = (fl.labels & (1u << static_cast<unsigned>(it.n))) != 0;
        break;
      default:
        break;
      }
      if (on && it.kind != FilmBarItem::Star) {
        ctx.setFillColor(kColorTrack);
        ctx.fillRect(it.x, 3, it.w, kFilmBarH - 6);
      }
      switch (it.kind) {
      case FilmBarItem::Star:
        ctx.setFillColor(on ? gold : kColorTextFaint);
        ctx.fillText("\xE2\x98\x85", cx, 6);
        break;
      case FilmBarItem::Pick:
        ctx.setFillColor(on ? kColorTextDark : kColorTextMuted);
        ctx.fillText("Pick", cx, 6);
        break;
      case FilmBarItem::Reject:
        ctx.setFillColor(on ? kColorTextDark : kColorTextMuted);
        ctx.fillText("Reject", cx, 6);
        break;
      case FilmBarItem::Label: {
        Color c = kLabelColors[static_cast<size_t>(it.n - 1)];
        if (!on)
          c.a = 140;
        ctx.setFillColor(c);
        ctx.beginPath();
        ctx.roundRect(cx - 6, 7, 12, 12, 6);
        ctx.fill();
        break;
      }
      case FilmBarItem::Clear:
        ctx.setFillColor(kColorAccent);
        ctx.fillText("Clear", cx, 6);
        break;
      default:
        break;
      }
    }
    if (fl.active()) {
      size_t unread = 0;
      for (const FilmEntry &e : f.files)
        unread += e.scanned ? 0 : 1;
      std::string t = std::to_string(f.view.size()) + " of " +
                      std::to_string(f.files.size());
      if (unread > 0)
        t += " (reading ratings\u2026)"; // thumbnails bring each picture's
                                         // rating in
      ctx.setTextAlign(TextAlign::End);
      ctx.setFillColor(kColorTextMuted);
      ctx.fillText(t, W - kBarPad, 6);
    }
  }

  // ---- cells ----
  const float oy = kFilmBarH, H = kFilmCellsH;
  const int n = static_cast<int>(f.view.size());
  if (n == 0) {
    ctx.setFont("", 12.0f);
    ctx.setTextAlign(TextAlign::Center);
    ctx.setTextBaseline(TextBaseline::Top);
    ctx.setFillColor(kColorTextMuted);
    ctx.fillText("No photos match the filter", W / 2.0f, oy + H / 2.0f - 6);
    return;
  }
  const int first = std::max(0, static_cast<int>(f.scrollX / kFilmCellW));
  const int last =
      std::min(n - 1, static_cast<int>((f.scrollX + W) / kFilmCellW));
  for (int p = first; p <= last; ++p) {
    const int i = f.view[static_cast<size_t>(p)];
    const FilmEntry &e = f.files[static_cast<size_t>(i)];
    const float cx = static_cast<float>(p) * kFilmCellW - f.scrollX;
    const bool selected = i == f.target;
    if (selected) {
      ctx.setFillColor(kColorActivityActive);
      ctx.fillRect(cx + 2, oy + 2, kFilmCellW - 4, H - 4);
    } else if (e.selected) { // picked for Sync Settings
      ctx.setFillColor(kColorTrack);
      ctx.fillRect(cx + 2, oy + 2, kFilmCellW - 4, H - 4);
      ctx.setStrokeColor(kColorAccent);
      ctx.setLineWidth(1.0f);
      ctx.strokeRect(cx + 2, oy + 2, kFilmCellW - 4, H - 4);
    }
    const float bx = cx + (kFilmCellW - kFilmThumbW) / 2.0f, by = oy + 6.0f;
    if (e.thumb) {
      const float x = bx + (kFilmThumbW - e.thumb->width) / 2.0f;
      const float y = by + (kFilmThumbH - e.thumb->height) / 2.0f;
      if (const auto &tex = filmThumbTexture(e))
        ctx.drawTexture(tex, std::floor(x), std::floor(y));
      else
        ctx.drawImage(*e.thumb, std::floor(x), std::floor(y)); // fallback
    } else {
      ctx.setFillColor(kColorTrack);
      ctx.fillRect(bx, by, kFilmThumbW, kFilmThumbH);
    }
    if (e.meta.flag ==
        PhotoFlag::Reject) { // dimmed, like a rejected frame on a contact sheet
      ctx.setFillColor(Color{0, 0, 0, 130});
      ctx.fillRect(bx, by, kFilmThumbW, kFilmThumbH);
    }
    if (selected) {
      ctx.setStrokeColor(kColorAccent);
      ctx.setLineWidth(2.0f);
      ctx.strokeRect(cx + 2, oy + 2, kFilmCellW - 4, H - 4);
    }
    if (e.edited) { // a dot in the thumbnail's bottom-right corner
      ctx.setFillColor(kColorAccent);
      ctx.beginPath();
      ctx.roundRect(bx + kFilmThumbW - 12, by + kFilmThumbH - 12, 8, 8, 4);
      ctx.fill();
    }
    if (e.copy >
        0) { // "C2": this cell is virtual copy 2 of the picture before it
      ctx.setFillColor(Color{0, 0, 0, 150});
      ctx.fillRect(bx + kFilmThumbW - 36, by + kFilmThumbH - 15, 20, 13);
      ctx.setFont("", 9.0f);
      ctx.setTextAlign(TextAlign::Center);
      ctx.setTextBaseline(TextBaseline::Top);
      ctx.setFillColor(Color{255, 255, 255});
      ctx.fillText("C" + std::to_string(e.copy), bx + kFilmThumbW - 26,
                   by + kFilmThumbH - 14);
    }
    if (e.meta.rating > 0) { // gold stars on the bottom-left corner
      ctx.setFillColor(Color{0, 0, 0, 150});
      ctx.fillRect(bx + 2, by + kFilmThumbH - 15, 7.0f + 9.0f * e.meta.rating,
                   13);
      ctx.setFont("", 9.0f);
      ctx.setTextAlign(TextAlign::Start);
      ctx.setTextBaseline(TextBaseline::Top);
      ctx.setFillColor(Color{255, 205, 60});
      ctx.fillText(starsText(e.meta.rating), bx + 5, by + kFilmThumbH - 14);
    }
    if (e.meta.label > 0) { // color dot, top-left
      ctx.setFillColor(Color{0, 0, 0, 150});
      ctx.beginPath();
      ctx.roundRect(bx + 3, by + 3, 14, 14, 7);
      ctx.fill();
      ctx.setFillColor(kLabelColors[static_cast<size_t>(e.meta.label - 1)]);
      ctx.beginPath();
      ctx.roundRect(bx + 5, by + 5, 10, 10, 5);
      ctx.fill();
    }
    if (e.meta.flag != PhotoFlag::None) { // "P" / "X" badge, top-right
      const bool pick = e.meta.flag == PhotoFlag::Pick;
      ctx.setFillColor(pick ? Color{70, 165, 90} : Color{205, 60, 60});
      ctx.beginPath();
      ctx.roundRect(bx + kFilmThumbW - 17, by + 3, 14, 14, 3);
      ctx.fill();
      ctx.setFont("", 10.0f);
      ctx.setTextAlign(TextAlign::Center);
      ctx.setTextBaseline(TextBaseline::Top);
      ctx.setFillColor(Color{255, 255, 255});
      ctx.fillText(pick ? "P" : "X", bx + kFilmThumbW - 10, by + 4);
    }
    std::string label = e.name;
    constexpr size_t kMaxChars = 15;
    if (label.size() > kMaxChars) {
      size_t cut = kMaxChars - 1; // never split a UTF-8 character
      while (cut > 0 && (static_cast<unsigned char>(label[cut]) & 0xC0) == 0x80)
        --cut;
      label = label.substr(0, cut) + "\u2026";
    }
    ctx.setFont("", 11.0f);
    ctx.setTextAlign(TextAlign::Center);
    ctx.setTextBaseline(TextBaseline::Top);
    ctx.setFillColor(selected ? kColorTextDark : kColorTextMuted);
    ctx.fillText(label, cx + kFilmCellW / 2.0f, by + kFilmThumbH + 6.0f);
  }
}
// END filmstrip