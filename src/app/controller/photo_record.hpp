// app/controller/photo_record.hpp: what the editor records ABOUT a picture
//
// The user's own marks (rating, flag, colour label, named snapshots) and what the
// file says about itself (camera data, colour-space tag), plus the two commands
// that carry marks and settings to other selected pictures (a batch rating, Sync
// Settings). All of it is saved in the sidecar (see SidecarSession) but none of it
// is an edit: no undo step, and adjust.version() does not move. The one exception,
// RESTORING a snapshot, is an edit and stays with EditorController.
//
//   rating, flag, label   ratePhoto, flagPhoto, labelPhoto, setPhotoMeta, applyMetaPatch
//   snapshots (the list)  addSnapshot, deleteSelectedSnapshot
//   other pictures        syncSettings, collectSyncJob (polled every frame by the editor's pump)
//   the file's own data   currentPhotoInfo, currentColorTag, announceColorTag
//   "Interpret as"        setColorAssign, currentColorProfile, currentColorNote
//
// Needs `state`, `workers` (the Sync Settings worker), `library` (the strip mirrors
// the open picture's marks), `ui` (the status line, the snapshot name field) and
// `sidecar` (to mark the rating / snapshots changed so the next autosave writes
// them). It never touches the pixel pipeline.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <algorithm> // std::clamp
#include <cstddef>   // size_t
#include <string>    // std::string, std::to_string
#include <utility>   // std::move
#include <vector>    // std::vector

#include "engine/color/color_assign.hpp" // color::Assign, effectiveProfile
#include "engine/io/color_tag.hpp"   // color_tag::ColorTag, colorTagOf
#include "engine/io/exif.hpp"        // exif::PhotoInfo
#include "engine/io/image_meta.hpp"  // photoInfoOf
#include "engine/io/photo_meta.hpp"  // PhotoMeta, PhotoFlag, MetaPatch, kMaxRating,
                                     // kLabelCount, photoMetaSanitized
#include "engine/io/sidecar.hpp"     // NamedSnapshot, SnapshotList, kMaxSnapshots,
                                     // kSnapshotsMaxBytes, sanitizeSnapshotName,
                                     // sidecarSnapshotsToJson
#include "engine/io/virtual_copy.hpp" // vcImageOf
#include "engine/workers/sync_job.hpp" // SyncJob, SyncOutcome

#include "app/controller/library_controller.hpp" // LibraryController
#include "app/controller/sidecar_session.hpp"    // SidecarSession::markMetaDirty
#include "app/controller/ui_controller.hpp"      // UiController::setStatus
#include "app/services/display_color.hpp"         // ensureColorTag, currentProfileOf, displayTransformOf
#include "app/services/saved_edits.hpp"          // pictureLabel
#include "app/services/sync_busy.hpp"            // syncBusy
#include "app/services/workers.hpp"              // Workers
#include "app/shared/film_list.hpp"              // starsText, kLabelDisplay
#include "app/state/state.hpp"                   // State

class PhotoRecord {
public:
  PhotoRecord(State &state, Workers &workers, LibraryController &library, UiController &ui,
              SidecarSession &sidecar)
      : state_(state), workers_(workers), library_(library), ui_(ui), sidecar_(sidecar) {}

  // ---------------- Snapshots ----------------
  // A snapshot is a named, complete copy of the picture's edits (sliders,
  // curves, Color Mix, Color Grading, crop, rotation, straighten AND masks; see
  // NamedSnapshot in engine/io/sidecar.hpp). They live in `snapshots`, are saved in the
  // picture's sidecar (snapshotsDirty makes autosave write when only the list
  // changed), and are not edits themselves: adding or deleting one is not an
  // undo step. Restoring one IS: one step, "Snapshot: <n>"; that is an edit, so
  // EditorController::applySnapshotEntry does it.

  // Saves the current edits as a snapshot named like the pane's field (or
  // "Snapshot <n>" when it is blank).
  void addSnapshot() {
    EditorState &e = state_.editor;
    if (!e.chain.original)
      return;
    if (e.photo.snapshots.size() >= kMaxSnapshots) {
      ui_.setStatus("A picture holds at most " + std::to_string(kMaxSnapshots) +
                    " snapshots: delete one first",
                true);
      return;
    }
    std::string name = sanitizeSnapshotName(
        state_.ui.names.snapshot ? state_.ui.names.snapshot->text : std::string());
    if (name.empty())
      name = nextSnapshotName();
    NamedSnapshot s;
    s.name = name;
    s.edits = e.adjust.currentEdits();
    // Every snapshot repeats every mask (object bitmaps included) in the
    // sidecar, so the list is bounded in bytes as well as in count.
    SnapshotList trial = e.photo.snapshots;
    trial.push_back(s);
    if (sidecarSnapshotsToJson(trial).dump().size() > kSnapshotsMaxBytes) {
      ui_.setStatus("Too many masks to keep another snapshot: delete one first",
                true);
      return;
    }
    e.photo.snapshots = std::move(trial);
    sidecar_.markSnapshotsDirty(); // autosave writes it
    state_.ui.snapshots.sel = static_cast<int>(e.photo.snapshots.size()) - 1;
    if (state_.ui.names.snapshot) {
      state_.ui.names.snapshot->text.clear();
      state_.ui.names.snapshot->cursor = 0;
      state_.ui.names.snapshot->scrollOffset = 0.0f;
      state_.ui.names.snapshot->dirty = true;
    }
    e.invalidate();
    ui_.setStatus("Saved snapshot: " + name, false);
  }

  void deleteSelectedSnapshot() {
    EditorState &e = state_.editor;
    const int sel = state_.ui.snapshots.sel;
    if (sel < 0 || static_cast<size_t>(sel) >= e.photo.snapshots.size())
      return;
    const std::string name = e.photo.snapshots[static_cast<size_t>(sel)].name;
    e.photo.snapshots.erase(e.photo.snapshots.begin() + sel);
    state_.ui.snapshots.sel = -1;
    sidecar_.markSnapshotsDirty();
    e.invalidate();
    ui_.setStatus("Deleted snapshot: " + name, false);
  }

  // ---------------- Rating, flag and color label ----------------
  // Not edits: no undo step, no History label, adjust.version() is not touched.
  // The open picture's value lives in `meta`, is mirrored into the strip's entry
  // (LibraryController::mirrorOpenMeta) and is saved in the sidecar's "meta"
  // object (SidecarSession::autosave / flush look at metaDirty).
  //
  // applyMetaPatch changes the open picture at once. If other pictures are
  // selected in the filmstrip it changes them too, on the Sync Settings worker:
  // their sidecars are patched in the background and the strip updates when the
  // batch finishes (collectSyncJob). The open picture is never in that batch, so
  // it cannot race with autosave. "Choose the value it already has to clear it"
  // is decided from the open picture, and the result (set or clear) is then
  // applied to every selected picture alike.

  void setPhotoMeta(const PhotoMeta &in, const std::string &message) {
    const PhotoMeta m = photoMetaSanitized(in);
    if (m == state_.editor.photo.meta)
      return;
    state_.editor.photo.meta = m;
    sidecar_.markMetaDirty();
    library_.mirrorOpenMeta(m); // the strip's entry, the filter, a repaint
    ui_.setStatus(message, false);
  }

  void applyMetaPatch(const MetaPatch &patch, const std::string &message) {
    if (!state_.editor.chain.original || state_.editor.imagePath.empty()) {
      ui_.setStatus("Open a picture first", true);
      return;
    }
    std::vector<std::string> others = library_.selectedOthers();
    if (!others.empty() && syncBusy(workers_, ui_.statusSink())) // one batch at a time; nothing changes yet
      return;
    setPhotoMeta(patch.applyTo(state_.editor.photo.meta), message);
    if (others.empty())
      return;
    SyncJob job;
    job.paths = std::move(others);
    job.metaOnly = true;
    job.patch = patch;
    const size_t n = job.paths.size();
    workers_.sync.submit(std::move(job));
    ui_.setStatus(message + " \u2014 updating " + std::to_string(n) +
                  " selected photo(s)...",
              false);
  }

  void ratePhoto(int n) {
    n = std::clamp(n, 0, kMaxRating);
    const int v = n == state_.editor.photo.meta.rating ? 0 : n;
    MetaPatch p;
    p.rating = v;
    applyMetaPatch(p, v > 0 ? "Rating: " + starsText(v)
                            : std::string("Rating cleared"));
  }

  // Pick or Reject toggles; PhotoFlag::None clears.
  void flagPhoto(PhotoFlag flag) {
    const PhotoFlag v = flag == state_.editor.photo.meta.flag ? PhotoFlag::None : flag;
    MetaPatch p;
    p.flag = v;
    applyMetaPatch(p, v == PhotoFlag::Pick     ? "Flagged as pick"
                      : v == PhotoFlag::Reject ? "Flagged as rejected"
                                               : "Flag cleared");
  }

  // 1..kLabelCount toggles that color; 0 clears.
  void labelPhoto(int c) {
    c = std::clamp(c, 0, kLabelCount);
    const int v = c == state_.editor.photo.meta.label ? 0 : c;
    MetaPatch p;
    p.label = v;
    applyMetaPatch(p, v > 0 ? std::string("Label: ") + kLabelDisplay[v - 1]
                            : std::string("Label cleared"));
  }

  // ---------------- Sync Settings ----------------

  // Image > Sync Settings to Selected.
  void syncSettings() {
    if (state_.editor.chain.dragging || !state_.editor.chain.original || syncBusy(workers_, ui_.statusSink()))
      return;
    SyncJob job;
    job.paths = library_.selectedOthers();
    if (job.paths.empty()) {
      ui_.setStatus(
          "Select other photos in the filmstrip first (Ctrl+click, Shift+click)",
          true);
      return;
    }
    job.look = state_.editor.adjust.currentPreset(std::string());
    const size_t n = job.paths.size();
    workers_.sync.submit(std::move(job));
    ui_.setStatus("Syncing settings to " + std::to_string(n) + " photo(s)...", false);
  }

  // Non-blocking; polled once per frame from pump(). Ends both a Sync Settings
  // batch and a batch rating (metaOnly).
  void collectSyncJob() {
    auto r = workers_.sync.collect();
    if (!r)
      return;
    size_t ok = 0, bad = 0;
    std::string firstErr;
    for (const SyncOutcome &o : r->items) {
      if (o.ok) {
        ++ok;
        if (r->metaOnly)
          library_.applyMeta(o.path, o.meta); // a rating alone sets no "has
                                              // edits" dot
        else
          library_.markEdited(o.path); // the strip's "has edits" dot
      } else if (++bad == 1)
        firstErr = pictureLabel(o.path) + ": " + o.error;
    }
    if (r->metaOnly) {
      if (bad == 0)
        ui_.setStatus("Updated " + std::to_string(ok) + " selected photo(s)", false);
      else
        ui_.setStatus("Updated " + std::to_string(ok) + ", skipped " +
                      std::to_string(bad) + " (" + firstErr + ")",
                  true);
      return;
    }
    if (bad == 0)
      ui_.setStatus("Synced settings to " + std::to_string(ok) + " photo(s)", false);
    else
      ui_.setStatus("Synced " + std::to_string(ok) + ", skipped " +
                    std::to_string(bad) + " (" + firstErr + ")",
                true);
  }

  // ---------------- Info about the open file ----------------

  // The open picture's camera data for the Info pane (make, model, lens, ISO,
  // shutter, ...), read from the file once per opened picture: the first time
  // the pane asks after imageSerial changed. It reads the first 256 KiB of the
  // file on the UI thread, which is a fraction of a millisecond; nothing here
  // touches the render pipeline. A picture with no readable camera data (a PNG,
  // a JPEG without EXIF) gives an empty PhotoInfo.
  const exif::PhotoInfo &currentPhotoInfo() {
    EditorState &e = state_.editor;
    if (e.photo.infoSerial != e.imageSerial) {
      e.photo.infoSerial = e.imageSerial;
      e.photo.info = exif::PhotoInfo{};
      if (!e.imagePath.empty())
        photoInfoOf(e.imagePath, &e.photo.info);
    }
    return e.photo.info;
  }

  // What the open file says its color space is, for the Info pane and the status
  // bar: read once per opened picture, like currentPhotoInfo (a PNG's color
  // chunks, or a JPEG's ICC profile). The editor converts nothing: it edits the
  // file's numbers as they are and carries the tag into PNG exports.
  const color_tag::ColorTag &currentColorTag() { return ensureColorTag(state_.editor); }

  // What the editor takes the open picture's pixels to be: the user's choice if
  // there is one, else what the file says (sRGB if that can't be read).
  color::ColorProfile currentColorProfile() { return currentProfileOf(state_.editor); }

  // One line saying what is assumed when that is not simply what the file says;
  // empty otherwise. For the Info pane and the status bar.
  std::string currentColorNote() {
    currentColorTag();
    const PhotoRecordState &p = state_.editor.photo;
    if (p.assign != color::Assign::None)
      return std::string("Interpreted as ") + color::knownName(color::assignKnown(p.assign)) +
             " (your choice)";
    if (!p.fileProfile.supported)
      return "The file's profile can't be read: treated as sRGB";
    return {};
  }

  // The Info pane's "Interpret as". Not an edit: no undo step, and the
  // picture's numbers stay as they are, but what the screen shows changes, so
  // the picture is rendered again (the display conversion is rebuilt for the
  // new choice). It applies to the file, so every virtual copy of it follows.
  void setColorAssign(color::Assign assign) {
    EditorState &e = state_.editor;
    if (!e.chain.original || e.imagePath.empty() || assign == e.photo.assign)
      return;
    // With a copy open the original may be in a running batch, which is
    // rewriting the very file this would patch.
    if (vcCopyOf(e.imagePath) && syncBusy(workers_, ui_.statusSink()))
      return;
    std::string err;
    if (!sidecar_.saveColorAssign(assign, &err)) {
      ui_.setStatus("Couldn't set the color space: " + err, true);
      return;
    }
    e.photo.assign = assign;
    e.display.assignChanged = true; // the strip's thumbnail is re-made on leaving
    e.display.announcePending = true; // after the re-render, which clears the status line
    e.chain.adjustDirty = true;       // re-render through the normal (drag-safe) path
    e.invalidate();
    announceColorTag(); // now, and again once the re-render has cleared the line
  }

  // The status-bar notice for the file just opened: what it says its color space
  // is, for every file (sRGB, untagged, or something else). When the screen
  // shows it converted, or could not convert it, the notice says so.
  // Short on purpose: setStatus cuts a message at 110 characters, so the part
  // that matters comes first and the rest is brief.
  void announceColorTag() {
    const color_tag::ColorTag &tag = currentColorTag();
    if (tag.text.empty())
      return; // the file could not be read
    const std::string note = currentColorNote();
    const std::shared_ptr<const cms::Transform> t = displayTransformOf(state_.editor);
    std::string shown;
    if (!t->ok)
      shown = ". Not converted for display: " + t->problem;
    else if (!t->identity)
      shown = ". Converted for display";
    ui_.setStatus("Color: " + (note.empty() ? tag.text : note) + shown, false);
  }

private:
  // "Snapshot 1", "Snapshot 2", ...: the first one no snapshot already uses.
  std::string nextSnapshotName() const {
    for (size_t n = 1; n <= kMaxSnapshots + 1; ++n) {
      const std::string cand = "Snapshot " + std::to_string(n);
      bool used = false;
      for (const NamedSnapshot &s : state_.editor.photo.snapshots)
        used = used || s.name == cand;
      if (!used)
        return cand;
    }
    return "Snapshot";
  }

  State &state_;
  Workers &workers_;
  LibraryController &library_;
  UiController &ui_;
  SidecarSession &sidecar_;
};
