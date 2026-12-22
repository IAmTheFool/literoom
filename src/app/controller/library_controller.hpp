// app/controller/library_controller.hpp: everything that CHANGES the filmstrip

#pragma once

#include <algorithm> // std::min, std::max, std::clamp, std::lower_bound,
                     // std::any_of, std::remove_if, std::sort
#include <cmath>     // std::floor
#include <cstddef>   // size_t, std::ptrdiff_t
#include <filesystem> // std::filesystem::path
#include <functional> // std::function
#include <memory>    // std::shared_ptr
#include <string>    // std::string
#include <system_error> // std::error_code
#include <utility>   // std::move
#include <vector>    // std::vector

#include "liteui.hpp" // KeyModifiers, CanvasImage

#include "app/shared/film_list.hpp"   // kFilmBarH, kFilmCellW, kFilmMaxFiles,
                               // filmBarItems, FilmBarItem, VcMap,
                               // filmListFolder, filmPushWithCopies
#include "app/services/saved_edits.hpp" // sidecarPath
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/platform/dialogs.hpp"       // Dialogs
#include "app/state/state.hpp" // State
#include "app/services/sync_busy.hpp"   // syncBusy
#include "app/services/workers.hpp"     // Workers (.thumb, .decode)
#include "engine/io/image_formats.hpp" // openDialogPattern, isReadablePath
#include "engine/io/file_utils.hpp"   // baseName, fsPath, u8ToString, filmLower,
                               // fileExtLower, naturalLess
#include "engine/io/photo_meta.hpp"   // PhotoMeta, PhotoFlag, MetaFilter
#include "engine/io/sidecar.hpp"      // sidecarFileText, sidecarScan
#include "engine/io/virtual_copy.hpp" // vcImageOf, vcPath, vcFreeId, vcCopyOf,
                               // kMaxVirtualCopies, listVirtualCopies
#include "engine/workers/decode_job.hpp" // DecodeWorker
#include "engine/workers/sync_job.hpp"   // writeTextAtomic
#include "engine/workers/thumb_worker.hpp" // makeThumb

class LibraryController {
public:
  LibraryController(State &state, Workers &workers, UiController &ui,
                    Dialogs &dialogs)
      : state_(state), workers_(workers), ui_(ui), dialogs_(dialogs) {}

  // Who swaps a decoded picture into the editor. Set once at startup (see
  // controller.hpp).
  using AdoptHandler = std::function<void(DecodeWorker::Result &&)>;
  void setAdoptHandler(AdoptHandler h) { adopt_ = std::move(h); }

  // Who saves the open picture's pending edits to its sidecar (a new virtual
  // copy starts from them). Set once at startup, like the adopt handler: the
  // library does not know the editor.
  using FlushHandler = std::function<void()>;
  void setFlushHandler(FlushHandler h) { flush_ = std::move(h); }

  // ---------------- Queries ----------------

  bool hasPictures() const { return !film().files.empty(); }

  // The strip is on screen: the user has not hidden it and there is something
  // in it.
  bool shown() const { return film().visible && !film().files.empty(); }

  void markDirty() { film().invalidate(); }

  // Where file `i` sits in the strip, or -1 if the filter hides it.
  int viewPos(int i) const {
    const std::vector<int> &v = film().view;
    const auto it = std::lower_bound(v.begin(), v.end(), i);
    return it != v.end() && *it == i ? static_cast<int>(it - v.begin()) : -1;
  }

  // The selected pictures other than the open one that the strip shows. This is
  // who a Sync Settings or a batch rating reaches: never the open picture (its
  // own edits are the editor's), never one the filter hides.
  std::vector<std::string> selectedOthers() const {
    const FilmStrip &f = film();
    std::vector<std::string> paths;
    for (size_t i = 0; i < f.files.size(); ++i)
      if (f.files[i].selected && static_cast<int>(i) != f.current &&
          viewPos(static_cast<int>(i)) >= 0)
        paths.push_back(f.files[i].path);
    return paths;
  }

  // ---------------- Visibility ----------------

  // View > Toggle Filmstrip.
  void toggleVisible() {
    film().visible = !film().visible;
    film().invalidate();
  }

  // ---------------- What the strip shows: view, scroll ----------------

  // The strip shows `view`: the files that pass the filter. The open picture and
  // the one being opened always stay in, so rating the picture you are looking
  // at under a filter can't make it vanish.
  void rebuildView() {
    FilmStrip &f = film();
    f.view.clear();
    const bool all = !f.filter.active();
    for (size_t i = 0; i < f.files.size(); ++i) {
      const int ii = static_cast<int>(i);
      if (all || ii == f.current || ii == f.target ||
          f.filter.matches(f.files[i].meta))
        f.view.push_back(ii);
    }
    f.invalidate();
  }

  void clampScroll() {
    FilmStrip &f = film();
    const float total = static_cast<float>(f.view.size()) * kFilmCellW;
    f.scrollX = std::clamp(f.scrollX, 0.0f, std::max(0.0f, total - f.viewW));
  }

  // The strip was painted `w` wide: remembers it (ensureVisible and the clamp
  // need it) and keeps the scroll offset inside the strip. The canvas calls this
  // just before paintFilmstrip, which only reads.
  void setFilmViewWidth(float w) {
    film().viewW = w;
    clampScroll();
  }

  void scrollBy(float dx) {
    film().scrollX += dx;
    clampScroll();
    film().invalidate();
  }

  void ensureVisible(int i) {
    FilmStrip &f = film();
    const int pos = i < 0 ? -1 : viewPos(i);
    if (pos < 0)
      return;
    const float x0 = static_cast<float>(pos) * kFilmCellW, x1 = x0 + kFilmCellW;
    const float w = f.viewW > 0.0f ? f.viewW : 800.0f; // before the first paint
    if (x0 < f.scrollX)
      f.scrollX = x0;
    else if (x1 > f.scrollX + w)
      f.scrollX = x1 - w;
    clampScroll();
    f.invalidate();
  }

  // ---------------- Thumbnails ----------------

  // Points the thumbnail worker at the pictures that still lack one, nearest to
  // the target first.
  void queueThumbs() {
    const FilmStrip &f = film();
    const int n = static_cast<int>(f.files.size());
    std::vector<std::string> todo;
    auto want = [&](int i) {
      const FilmEntry &e = f.files[static_cast<size_t>(i)];
      if (!e.thumb && !e.failed)
        todo.push_back(e.path);
    };
    const int mid = std::clamp(f.target >= 0 ? f.target : f.current, 0,
                               std::max(0, n - 1));
    if (n > 0) {
      want(mid);
      for (int d = 1; mid - d >= 0 || mid + d < n; ++d) {
        if (mid + d < n)
          want(mid + d);
        if (mid - d >= 0)
          want(mid - d);
      }
    }
    workers_.thumb.setQueue(std::move(todo));
  }

  // Per frame: takes in the thumbnails the worker has made.
  void collectThumbJobs() {
    bool metaChanged = false;
    bool stale = false;
    const uint64_t epoch = workers_.thumb.displayEpoch();
    for (auto &r : workers_.thumb.collect()) {
      FilmStrip &f = film();
      const auto it = f.byName.find(filmLower(baseName(r.path)));
      if (it == f.byName.end() || f.files[it->second].path != r.path)
        continue; // from a folder we have left
      FilmEntry &e = f.files[it->second];
      if (r.thumb && r.epoch != epoch) {
        r.thumb.reset(); // made for a display we no longer have: queued again below
        stale = true;
      } else if (r.thumb) {
        const std::shared_ptr<const CanvasImage> raw = r.thumb;
        // The open picture's own thumbnail already shows its edits: keep that.
        if (!(static_cast<int>(it->second) == f.current &&
              state_.editor.adjust.version() != f.thumbVersion))
          e.thumb = std::move(r.thumb);
        // The virtual copies right after it show the same picture until opened.
        if (e.copy == 0)
          for (size_t k = it->second + 1;
               k < f.files.size() && f.files[k].copy > 0; ++k)
            if (!f.files[k].thumb)
              f.files[k].thumb = raw;
      } else if (!r.thumbSkipped)
        e.failed = true; // (a virtual copy is skipped on purpose: not a failure)
      e.edited = e.edited || r.edited;
      if (!e.scanned) { // only the first reading counts: after that the
                        // editor's own value is the truth (a late result could
                        // carry what the sidecar said before a rating)
        e.scanned = true;
        e.meta = r.meta;
        metaChanged = metaChanged || !r.meta.isDefault();
      }
      f.invalidate();
    }
    if (metaChanged && film().filter.active())
      rebuildView(); // a filter is waiting for these
    if (stale)
      queueThumbs();
  }

  // The display's color space changed (DisplayController): every thumbnail but the open picture's shows the
  // old colors. Drop them and queue them again, converted for the new display. The open picture's own is
  // re-made from the rendered picture when it is left (leaveOpenPicture, `display.assignChanged`).
  void rethumbForDisplay() {
    FilmStrip &f = film();
    for (size_t i = 0; i < f.files.size(); ++i)
      if (static_cast<int>(i) != f.current)
        f.files[i].thumb.reset();
    f.invalidate();
    queueThumbs();
  }

  // ---------------- Opening ----------------

  // File > Open Folder: lists the folder and opens its first picture.
  void openFolder() {
    if (syncBusy(workers_, ui_.statusSink()))
      return;
    auto dir = dialogs_.openFolder("Open Folder");
    if (!dir)
      return; // user cancelled
    if (!adoptFolder(*dir)) {
      ui_.setStatus("No " + image_formats::readableFormatsText() + " pictures in " + baseName(*dir), true);
      return;
    }
    queueThumbs();
    openIndex(0);
  }

  // File > Open: one or several pictures; the strip becomes exactly what was
  // picked.
  void openImages() {
    if (syncBusy(workers_, ui_.statusSink()))
      return;
    auto paths = dialogs_.openFiles(
        "Open Images",
        {{"Images", image_formats::openDialogPattern()}, {"All Files", "*.*"}});
    if (paths.empty())
      return; // user cancelled

    if (paths.size() > 1) {
      // The dialog also offers "All Files": keep only pictures we can show.
      paths.erase(std::remove_if(paths.begin(), paths.end(),
                                 [](const std::string &p) {
                                   return !image_formats::isReadablePath(p);
                                 }),
                  paths.end());
      if (paths.empty()) {
        ui_.setStatus("No " + image_formats::readableFormatsText() + " pictures selected", true);
        return;
      }
      std::sort(paths.begin(), paths.end(),
                [](const std::string &a, const std::string &b) {
                  const std::string x = baseName(a), y = baseName(b);
                  return naturalLess(x, y) || (!naturalLess(y, x) && x < y);
                });
    }

    adoptFiles(paths); // the strip is exactly what was picked
    queueThumbs();
    openIndex(0); // same background decode as before
  }

  // Opens the picture at index `i` (same background decode as File > Open; a
  // virtual copy of the picture that is already open reuses its pixels instead).
  void openIndex(int i) {
    FilmStrip &f = film();
    if (i < 0 || static_cast<size_t>(i) >= f.files.size() || i == f.target ||
        state_.editor.chain.dragging || syncBusy(workers_, ui_.statusSink()))
      return;
    f.target = i;
    if (f.filter.active())
      rebuildView(); // the picture being opened stays in the strip
    f.invalidate();
    ensureVisible(i);
    const std::string &path = f.files[static_cast<size_t>(i)].path;
    if (state_.editor.chain.original && !state_.editor.imagePath.empty() &&
        path != state_.editor.imagePath &&
        vcImageOf(path) == vcImageOf(state_.editor.imagePath)) {
      // Another set of edits for the picture on screen: same file, same pixels,
      // so skip the decode and adopt them exactly as a finished decode would.
      workers_.decode.invalidate(); // a decode of some other file is no longer
                                     // wanted
      if (!adopt_)
        return;
      DecodeWorker::Result r;
      r.path = path; // (copied before the adopt handler can replace the strip)
      r.image = state_.editor.chain.original; // pictures are replaced, never edited in place: shared, not copied
      adopt_(std::move(r)); // flushes the old copy's edits, loads this one's
      return;
    }
    ui_.setStatus("Opening " + f.files[static_cast<size_t>(i)].name + "...", false);
    workers_.decode.submit(path);
    queueThumbs();
  }

  // Left / Right: the previous / next picture (relative to the one asked for
  // last, so quick repeats keep moving). Steps through the pictures the strip
  // shows (all of them with no filter).
  void step(int d) {
    const FilmStrip &f = film();
    if (f.view.empty())
      return;
    const int base = f.target >= 0 ? f.target : f.current;
    int pos = viewPos(base);
    if (pos < 0)
      pos = d > 0 ? -1 : static_cast<int>(f.view.size());
    pos = std::clamp(pos + d, 0, static_cast<int>(f.view.size()) - 1);
    openIndex(f.view[static_cast<size_t>(pos)]);
  }

  // ---------------- Mouse ----------------

  // A click in the filter bar (y above the cells) or on a picture. A plain click
  // on a picture opens it (and clears the selection). Ctrl+click toggles one
  // picture in the selection, Shift+click selects the range from the last one
  // clicked (among the pictures shown). The open picture joins the selection
  // the first time, so it is part of the range.
  void click(float localX, float localY, const KeyModifiers &mods) {
    FilmStrip &f = film();
    if (localY < kFilmBarH) {
      barClick(localX);
      return;
    }
    const int total = static_cast<int>(f.files.size());
    const int n = static_cast<int>(f.view.size());
    const int pos =
        static_cast<int>(std::floor((localX + f.scrollX) / kFilmCellW));
    if (pos < 0 || pos >= n)
      return;
    const int i = f.view[static_cast<size_t>(pos)];
    if (mods.ctrl || mods.shift) {
      const int base = f.current >= 0 ? f.current : i;
      const bool any =
          std::any_of(f.files.begin(), f.files.end(),
                      [](const FilmEntry &e) { return e.selected; });
      if (!any)
        f.files[static_cast<size_t>(base)].selected = true;
      if (mods.shift) {
        const int a = f.anchor >= 0 && f.anchor < total ? f.anchor : base;
        int pa = viewPos(a);
        if (pa < 0)
          pa = viewPos(base);
        if (pa < 0)
          pa = pos;
        for (FilmEntry &e : f.files)
          e.selected = false;
        for (int k = std::min(pa, pos); k <= std::max(pa, pos); ++k)
          f.files[static_cast<size_t>(f.view[static_cast<size_t>(k)])]
              .selected = true;
      } else {
        FilmEntry &e = f.files[static_cast<size_t>(i)];
        e.selected = !e.selected;
        f.anchor = i;
      }
      f.invalidate();
      return;
    }
    clearSelection();
    f.anchor = i;
    openIndex(i);
  }

  void clearSelection() {
    for (FilmEntry &e : film().files)
      e.selected = false;
    film().invalidate();
  }

  // Only what the strip shows: Sync Settings must not reach hidden pictures.
  void selectAll() {
    for (FilmEntry &e : film().files)
      e.selected = false;
    for (int i : film().view)
      film().files[static_cast<size_t>(i)].selected = true;
    film().invalidate();
  }

  // ---------------- The filter bar ----------------

  // The filter changed: re-pick what the strip shows. Nothing hidden stays
  // selected (Sync Settings would write into it unseen).
  void filterChanged() {
    FilmStrip &f = film();
    rebuildView();
    for (size_t i = 0; i < f.files.size(); ++i)
      if (f.files[i].selected && viewPos(static_cast<int>(i)) < 0)
        f.files[i].selected = false;
    clampScroll();
    ensureVisible(f.current);
    f.invalidate();
  }

  // Five stars ("at least N", click the lit one again to switch it off), Pick
  // and Reject, five color labels, and "Clear" while a filter is on. The
  // buttons and where they sit come from filmBarItems(), the same list the
  // painter draws from, so painting and clicking can't disagree.
  void barClick(float x) {
    FilmStrip &f = film();
    for (const FilmBarItem &it : filmBarItems(state_)) {
      if (x < it.x || x >= it.x + it.w)
        continue;
      switch (it.kind) {
      case FilmBarItem::Star:
        f.filter.toggleRating(it.n);
        break;
      case FilmBarItem::Pick:
        f.filter.toggleFlag(PhotoFlag::Pick);
        break;
      case FilmBarItem::Reject:
        f.filter.toggleFlag(PhotoFlag::Reject);
        break;
      case FilmBarItem::Label:
        f.filter.toggleLabel(it.n);
        break;
      case FilmBarItem::Clear:
        f.filter = MetaFilter{};
        break;
      default:
        return;
      }
      filterChanged();
      return;
    }
  }

  // ---------------- Hooks for the editor ----------------
  // The editor decides WHEN the open picture changes; these keep the strip
  // right when it does.

  // The open picture changed (or was just opened): follow it. Re-lists the
  // folder if it is a different one, selects the picture, scrolls to it and
  // re-aims the thumbnail worker. Call after the picture's sidecar is loaded.
  void followOpenPicture(const std::string &imagePath) {
    FilmStrip &f = film();
    const std::filesystem::path p = fsPath(imagePath);
    {
      const auto it = f.byName.find(filmLower(baseName(imagePath)));
      if (it == f.byName.end() || f.files[it->second].path != imagePath)
        adoptFiles({imagePath});
    }
    FilmStrip &g = film(); // adoptFiles may have replaced the strip
    const auto it = g.byName.find(filmLower(u8ToString(p.filename())));
    g.current = g.target =
        it == g.byName.end() ? -1 : static_cast<int>(it->second);
    if (g.current >= 0) { // the open picture's rating etc. are the editor's own
                          // (loaded with its sidecar)
      FilmEntry &cur = g.files[static_cast<size_t>(g.current)];
      cur.meta = state_.editor.photo.meta;
      cur.scanned = true;
    }
    rebuildView();
    g.thumbVersion = state_.editor.adjust.version();
    ensureVisible(g.current);
    queueThumbs();
    g.invalidate();
  }

  // The open picture is about to be replaced: if it was edited, or its
  // "Interpret as" changed (its colors on screen did), make its thumbnail show
  // what the editor showed.
  void leaveOpenPicture() {
    FilmStrip &f = film();
    const bool recolored = state_.editor.display.assignChanged;
    state_.editor.display.assignChanged = false;
    if (f.current < 0 || static_cast<size_t>(f.current) >= f.files.size() ||
        !state_.editor.chain.image ||
        (state_.editor.adjust.version() == f.thumbVersion && !recolored))
      return;
    FilmEntry &e = f.files[static_cast<size_t>(f.current)];
    if (auto t = makeThumb(*state_.editor.chain.image)) {
      e.thumb = std::move(t);
      e.failed = false;
    }
    if (state_.editor.adjust.version() != f.thumbVersion)
      e.edited = true; // a new "Interpret as" alone is not an edit
    f.invalidate();
  }

  // A picture was asked for but could not be opened: stay on the one that is
  // still open.
  void cancelOpen() {
    film().target = film().current;
    film().invalidate();
  }

  // The open picture's rating / flag / label changed (setPhotoMeta): the strip's
  // entry mirrors it. With a filter on, the open picture stays in and others may
  // come or go.
  void mirrorOpenMeta(const PhotoMeta &m) {
    FilmStrip &f = film();
    if (f.current >= 0 && static_cast<size_t>(f.current) < f.files.size()) {
      FilmEntry &e = f.files[static_cast<size_t>(f.current)];
      e.meta = m;
      e.scanned = true;
    }
    if (f.filter.active())
      rebuildView();
    f.invalidate();
  }

  // Called when a sidecar file was written for `path`: shows the "has edits" dot.
  void markEdited(const std::string &path) {
    FilmStrip &f = film();
    const auto it = f.byName.find(filmLower(baseName(path)));
    if (it == f.byName.end())
      return;
    FilmEntry &e = f.files[it->second];
    if (!e.edited) {
      e.edited = true;
      f.invalidate();
    }
  }

  // A batch rating finished for `path`: the strip shows its new rating, flag and
  // label. (If a filter is on, the picture may now appear or disappear.)
  void applyMeta(const std::string &path, const PhotoMeta &m) {
    FilmStrip &f = film();
    const auto it = f.byName.find(filmLower(baseName(path)));
    if (it == f.byName.end() || static_cast<int>(it->second) == f.current)
      return; // the open picture's value is the editor's own
    FilmEntry &e = f.files[it->second];
    e.meta = m;
    e.scanned = true;
    if (f.filter.active())
      rebuildView();
    f.invalidate();
  }

  // ---------------- Entries (virtual copies) ----------------

  // Puts `e` at index `at` of the strip and keeps every stored index right.
  void insertEntry(size_t at, FilmEntry e) {
    FilmStrip &f = film();
    f.files.insert(f.files.begin() + static_cast<std::ptrdiff_t>(at),
                   std::move(e));
    for (int *i : {&f.current, &f.target, &f.anchor})
      if (*i >= static_cast<int>(at))
        ++*i;
    rebuildNameIndex();
    rebuildView();
  }

  // Takes entry `at` out of the strip. The open picture's index is forgotten
  // (-1) when it was the one removed; the caller opens something else.
  void removeEntry(size_t at) {
    FilmStrip &f = film();
    f.files.erase(f.files.begin() + static_cast<std::ptrdiff_t>(at));
    for (int *i : {&f.current, &f.target, &f.anchor}) {
      if (*i == static_cast<int>(at))
        *i = -1;
      else if (*i > static_cast<int>(at))
        --*i;
    }
    rebuildNameIndex();
    rebuildView();
  }

  // ---------------- Virtual copies ----------------
  // A virtual copy is another set of edits for the same picture file: its own
  // sidecar ("photo.jpg.vc2.literoom.json"), its own filmstrip cell right after
  // the picture's, its own rating, flag, label and snapshots. See
  // virtual_copy.hpp. Opening one of the open picture's copies reuses the pixels
  // (see openIndex), so switching is instant. The strip's own bookkeeping is
  // insertEntry / removeEntry above.

  // A new virtual copy of the open picture, starting from its current edits
  // (snapshots and the rating are not copied), opened at once.
  void createVirtualCopy() {
    FilmStrip &f = state_.library.film;
    if (!state_.editor.chain.original || state_.editor.imagePath.empty() || state_.editor.chain.dragging ||
        syncBusy(workers_, ui_.statusSink()))
      return;
    const std::string real = vcImageOf(state_.editor.imagePath);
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
      ui_.setStatus("This picture is not in the filmstrip", true);
      return;
    }
    const int id = vcFreeId(used);
    if (id == 0) {
      ui_.setStatus("A picture holds at most " + std::to_string(kMaxVirtualCopies) +
                    " virtual copies",
                true);
      return;
    }
    if (flush_)
      flush_(); // the picture being copied keeps its latest edits too
    if (image_formats::isRawExt(fileExtLower(real))) {
      ui_.setStatus("RAW files are view-only for now", true);
      return;
    }
    const std::string path = vcPath(real, id);
    const std::string text = sidecarFileText(
        baseName(real), state_.editor.chain.original->width, state_.editor.chain.original->height,
        state_.editor.adjust.toJson(), PhotoMeta{});
    std::string err;
    if (!writeTextAtomic(sidecarPath(path), text, &err)) {
      ui_.setStatus("Couldn't create the virtual copy: " + err, true);
      return;
    }
    FilmEntry e;
    e.path = path;
    e.name = baseName(real);
    e.copy = id;
    e.scanned = true; // default rating, flag and label: nothing to read
    e.edited = sidecarScan(text).edited;
    if (state_.editor.chain.image)
      e.thumb = makeThumb(*state_.editor.chain.image); // it starts out looking like the source
    insertEntry(last + 1, std::move(e));
    openIndex(static_cast<int>(last) + 1);
    ui_.setStatus("Created virtual copy " + std::to_string(id), false);
  }

  // Deletes the open virtual copy's edits file (the picture and its other copies
  // are untouched) and goes back to the original. Asks to be chosen twice.
  void deleteVirtualCopy() {
    FilmStrip &f = state_.library.film;
    if (!state_.editor.chain.original || state_.editor.imagePath.empty() || state_.editor.chain.dragging ||
        syncBusy(workers_, ui_.statusSink()))
      return;
    const int n = vcCopyOf(state_.editor.imagePath);
    if (n == 0) {
      ui_.setStatus("Only a virtual copy can be deleted: this is the original", true);
      return;
    }
    if (state_.ui.vcDeleteArmed != state_.editor.imagePath) {
      state_.ui.vcDeleteArmed = state_.editor.imagePath;
      ui_.setStatus("Choose Delete Virtual Copy again to delete copy " +
                    std::to_string(n) + " and its edits",
                false);
      return;
    }
    state_.ui.vcDeleteArmed.clear();
    const std::string path = state_.editor.imagePath;
    std::error_code ec;
    std::filesystem::remove(sidecarPath(path), ec);
    if (ec) {
      ui_.setStatus("Couldn't delete the virtual copy: " + ec.message(), true);
      return;
    }
    // Nothing of it may be written back when the editor moves on.
    state_.editor.sidecar.savedVersion = state_.editor.adjust.version();
    state_.editor.sidecar.metaDirty = false;
    state_.editor.sidecar.snapshotsDirty = false;
    const std::string real = vcImageOf(path);
    const auto it = f.byName.find(filmLower(baseName(path)));
    if (it != f.byName.end())
      removeEntry(it->second);
    const auto master = f.byName.find(filmLower(baseName(real)));
    if (master != f.byName.end())
      openIndex(static_cast<int>(master->second));
    ui_.setStatus("Deleted virtual copy " + std::to_string(n), false);
  }

private:
  State &state_;
  Workers &workers_;
  UiController &ui_;
  Dialogs &dialogs_;

  AdoptHandler adopt_;
  FlushHandler flush_;

  FilmStrip &film() const { return state_.library.film; }

  // `byName` maps a lower-case file name to its index; every insert or remove
  // shifts indices, so it is rebuilt from scratch.
  void rebuildNameIndex() {
    FilmStrip &f = film();
    f.byName.clear();
    for (size_t i = 0; i < f.files.size(); ++i)
      f.byName[filmLower(baseName(f.files[i].path))] = i;
  }

  // A strip holding exactly `paths` (already sorted). All come from one folder.
  // A new strip starts with no filter and no selection; only "visible" carries
  // over.
  void adoptFiles(const std::vector<std::string> &paths) {
    FilmStrip next;
    next.visible = film().visible;
    VcMap copies;
    for (const std::string &p : paths) {
      // A virtual copy's path adopts its picture and all of that picture's
      // copies.
      const std::string real = vcImageOf(p);
      if (next.folder.empty()) {
        std::string dir = u8ToString(fsPath(real).parent_path());
        next.folder = dir.empty() ? "." : dir;
        copies = listVirtualCopies(next.folder, kFilmMaxFiles);
      }
      if (next.byName.count(filmLower(baseName(real))))
        continue; // already in
      filmPushWithCopies(next, real, baseName(real), copies);
    }
    film() = std::move(next);
    rebuildView();
    film().invalidate();
  }

  // Makes the folder `folder` the filmstrip's. False (nothing changed) if it
  // holds no JPEG / PNG pictures.
  bool adoptFolder(const std::string &folder) {
    FilmStrip next = filmListFolder(folder);
    if (next.files.empty())
      return false;
    next.visible = film().visible;
    film() = std::move(next);
    rebuildView();
    film().invalidate();
    return true;
  }
};