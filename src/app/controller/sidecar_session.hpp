// app/controller/sidecar_session.hpp: the open picture's saved-edits file
//
// photo.jpg's edits live in photo.jpg.literoom.json beside it. This class reads
// that file when a picture is opened and writes it when something changed, and it
// owns `state.editor.sidecar` (what was last saved, the dirty flags, whether the
// file may be written at all). It also fills `state.editor.photo.meta` and
// `.snapshots` from the file on load, because that is where they are stored;
// changing them afterwards is the editor's job, which tells this class through
// markMetaDirty() / markSnapshotsDirty().
//
//   load()      applies the file (loadFile() does the work, announce() says how it went)
//   save()      writes it; flush() saves if anything changed; autosave() is flush()
//               minus "while a drag is in progress", polled every frame
//   saveColorAssign()  records the "Interpret as" choice, which always lives in
//               the ORIGINAL's sidecar, also while a virtual copy is open
//
// Needs `state`, `library` (the strip's "has edits" dot) and `ui` (the status
// line). It never touches the pixel pipeline: EditorController::adoptDecoded calls
// load() between resetting the edits and building the picture, so a saved crop or
// rotation is what gets built.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <filesystem> // std::filesystem::path
#include <string>     // std::string

#include "engine/io/file_utils.hpp"   // baseName, writeBytesAtomic, AtomicWrite
#include "engine/io/photo_meta.hpp"   // PhotoMeta
#include "engine/io/sidecar.hpp"      // sidecarFileText, sidecarCheckText, ...
#include "engine/io/sidecar_file.hpp" // SidecarRead, readSidecarFile
#include "engine/io/virtual_copy.hpp" // vcImageOf, vcCopyOf

#include "app/controller/library_controller.hpp" // LibraryController::markEdited
#include "app/controller/ui_controller.hpp"      // UiController::setStatus
#include "app/services/lut_queries.hpp"          // dropLutCache, backUpIgnoredSidecar
#include "app/services/saved_edits.hpp"          // sidecarPath, pictureLabel
#include "app/state/state.hpp"                   // State

// How loading the saved-edits file ended. The status line is chosen from this
// (announce()); the editor's state is already updated when it is returned.
enum class SidecarLoad {
  Absent,          // no file: the normal case; nothing to say
  Empty,           // an empty file holds nothing to lose: ignored, replaced by the next save
  Restored,        // the file's edits were applied
  RestoredNeutral, // applied, but they are no edits (a rating or snapshots alone): nothing to say
  Ignored,         // read but unusable: copied to "<sidecar>.bak", the picture opens clean
  Blocked,         // unreadable (or the .bak could not be made): nothing may overwrite it
};
struct SidecarLoadResult {
  SidecarLoad kind = SidecarLoad::Absent;
  std::string why; // for Ignored / Blocked: the reason, as shown in the status line
};

class SidecarSession {
public:
  SidecarSession(State &state, LibraryController &library, UiController &ui)
      : state_(state), library_(library), ui_(ui) {}

  // ---------------- Saved edits: the sidecar file ----------------
  // photo.jpg's edits live in photo.jpg.literoom.json beside it. They are
  // written (temp file, then rename, so a crash can't leave half a file)
  //   - after any change, once no mouse drag is in progress (autosave,
  //     polled every frame from pump()),
  //   - when another picture replaces this one (adoptDecoded), and when the app
  //     closes (flush);
  // and read back when the picture is opened (load). A missing file is
  // normal; a damaged one, one from a newer version, or one written for a
  // different-sized picture is ignored (the editor starts clean) and the status
  // bar says so. Opening a picture and touching nothing writes nothing. The undo
  // history is not saved, but what is saved is the NEWEST history step
  // (latestToJson), so stepping back to "Original" and closing the app keeps the
  // edits above it.

  // Reports a rating or the snapshots changed (not edits: no history step, so
  // adjust.version() does not move): the next autosave writes the file.
  void markMetaDirty() { state_.editor.sidecar.metaDirty = true; }
  void markSnapshotsDirty() { state_.editor.sidecar.snapshotsDirty = true; }

  // Applies the picture's saved edits, if it has any, and says how it went in the
  // status line. Call right after adjust.reset() + setOriginalSize() and BEFORE
  // syncSource(), so the saved crop / rotation is what gets built.
  SidecarLoadResult load() {
    const SidecarLoadResult r = loadFile();
    announce(r);
    return r;
  }

  // The work of load(), without the status line.
  //
  // A saved-edits file this function can't use must not be lost to the next
  // autosave, which would write the picture's (empty) edits over it. Two kinds:
  //  * UNREADABLE: the file is there but can't be opened, read or checked
  //    (locked by another program, no permission, too big). Its content is
  //    unknown and can't be copied either, so the picture is opened with
  //    sidecar.blocked set: nothing may write its sidecar until the picture is
  //    opened again (see save).
  //  * UNUSABLE: the file was read but can't be applied (damaged, written by a
  //    newer Literoom, made for a picture of another size, or its edits don't
  //    parse). It is copied to "<sidecar>.bak" first and the picture opens clean.
  //    Only if even that copy fails does it count as unreadable.
  SidecarLoadResult loadFile() {
    EditorState &e = state_.editor;
    e.sidecar.savedVersion = e.adjust.version(); // pristine unless loaded below
    e.photo.meta = PhotoMeta{};                  // unrated unless the file says so
    e.sidecar.metaDirty = false;
    e.photo.snapshots.clear(); // none unless the file has some
    e.sidecar.snapshotsDirty = false;
    e.sidecar.blocked = false; // set below if the file can't be touched safely
    e.sidecar.colorDirty = false;
    // A virtual copy takes the choice from the original's file, whatever state
    // the copy's own file is in. The original takes it from its own, below.
    e.photo.assign = vcCopyOf(e.imagePath)
                         ? readColorAssign(e.imagePath, e.chain.original->width,
                                           e.chain.original->height)
                         : color::Assign::None;
    dropLutCache(state_); // a LUT file may have changed since the last picture was open

    const std::filesystem::path sidecar = sidecarPath(e.imagePath);

    const auto blocked = [&](const std::string &why) {
      e.sidecar.blocked = true;
      return SidecarLoadResult{SidecarLoad::Blocked, why};
    };
    const auto unusable = [&](const std::string &why) {
      if (backUpIgnoredSidecar(sidecar))
        return SidecarLoadResult{SidecarLoad::Ignored, why};
      return blocked("can't back up the old file");
    };

    std::string text, why;
    switch (readSidecarFile(e.imagePath, &text, &why)) {
    case SidecarRead::Absent:
      return {SidecarLoad::Absent, {}}; // no saved edits: the normal case
    case SidecarRead::Empty:            // an empty file holds nothing to lose
      return {SidecarLoad::Empty, {}};
    case SidecarRead::TooBig:
    case SidecarRead::Unreadable:
      return blocked(why);
    case SidecarRead::Ok:
      break;
    }
    // The reader has closed the file, so the backup below can copy it.
    SidecarHead head;
    switch (sidecarCheckText(text, e.chain.original->width, e.chain.original->height,
                             &head)) {
    case SidecarCheck::Ok:
      break;
    case SidecarCheck::Unparsable:
      return unusable(head.parseError.empty() ? std::string("unreadable")
                                              : head.parseError);
    case SidecarCheck::Newer:
      return unusable("made by a newer Literoom");
    case SidecarCheck::NoSize:
    case SidecarCheck::SizeChanged:
      return unusable("the picture's size has changed");
    }
    // The sliders mean different things for a RAW (process 2) and for any other file (process 1).
    if (head.process != processOf(e))
      return unusable(head.process == kProcessPv2 ? "made for a RAW picture"
                                                  : "made before RAW editing");
    const mj::Json &root = head.root;
    const mj::Json *edits = root.find("edits");
    if (!edits || !e.adjust.loadJson(*edits))
      return unusable("unreadable");
    e.sidecar.savedVersion = e.adjust.version();
    e.photo.meta = sidecarMetaFromRoot(root);
    if (!vcCopyOf(e.imagePath)) // a stray key in a copy's file means nothing
      e.photo.assign = sidecarColorFromRoot(root);
    e.photo.snapshots = sidecarSnapshotsFromJson(root.find("snapshots"),
                                                 e.chain.original->width, e.chain.original->height);
    // a rating alone isn't "edits"
    return {edits->dump() != sidecarNeutralEditsDump() ? SidecarLoad::Restored
                                                       : SidecarLoad::RestoredNeutral,
            {}};
  }

  // The status line for how a load ended. setStatus cuts a message at 110
  // characters, so the part that matters comes first. Returns whether it said
  // anything (Absent and RestoredNeutral are silent), so the caller can tell
  // whether the status line now holds something that must not be replaced.
  bool announce(const SidecarLoadResult &r) {
    switch (r.kind) {
    case SidecarLoad::Absent:
    case SidecarLoad::RestoredNeutral:
      return false;
    case SidecarLoad::Empty:
      ui_.setStatus("Ignored saved edits: the file is empty", true);
      return true;
    case SidecarLoad::Restored:
      ui_.setStatus("Restored saved edits", false);
      return true;
    case SidecarLoad::Ignored:
      ui_.setStatus("Ignored saved edits: " + r.why + " (old file kept as .bak)", true);
      return true;
    case SidecarLoad::Blocked:
      ui_.setStatus("Changes won't be saved: saved edits unreadable (" + r.why + ")", true);
      return true;
    }
    return false;
  }

  // Writes the sidecar for the open picture. On failure (read-only folder...)
  // the status bar says so; the change still counts as "seen" so a failing disk
  // isn't retried every frame, only on the next edit.
  void save() {
    EditorState &e = state_.editor;
    if (!e.chain.original || e.imagePath.empty())
      return;
    const bool editsChanged = e.adjust.version() != e.sidecar.savedVersion;
    e.sidecar.savedVersion = e.adjust.version();
    e.sidecar.metaDirty = false;
    e.sidecar.snapshotsDirty = false;
    e.sidecar.colorDirty = false;

    // The file is there but load() could not read it, so what it holds is
    // unknown: writing now would replace it with this picture's (possibly empty)
    // edits. Same policy as a failing disk: the change counts as "seen", and the
    // bar says why.
    if (e.sidecar.blocked) {
      ui_.setStatus("Not saved: its saved edits couldn't be read. Reopen the picture",
                true);
      return;
    }

    const std::string text = sidecarFileText(
        baseName(vcImageOf(e.imagePath)), e.chain.original->width, e.chain.original->height,
        e.adjust.latestToJson(), e.photo.meta, e.photo.snapshots,
        vcCopyOf(e.imagePath) ? color::Assign::None : e.photo.assign, processOf(e));

    std::string renameErr;
    switch (writeBytesAtomic(sidecarPath(e.imagePath), text.data(), text.size(),
                             &renameErr)) {
    case AtomicWrite::Ok:
      if (editsChanged)
        library_.markEdited(e.imagePath); // the strip's "has edits" dot (a rating
                                          // alone doesn't set it)
      break;
    case AtomicWrite::WriteFailed:
      ui_.setStatus("Couldn't save edits next to " + pictureLabel(e.imagePath),
                true);
      break;
    case AtomicWrite::RenameFailed:
      ui_.setStatus("Couldn't save edits: " + renameErr, true);
      break;
    }
  }

  // Saves now if anything changed since the last save / load.
  void flush() {
    const EditorState &e = state_.editor;
    if (e.chain.original && (e.adjust.version() != e.sidecar.savedVersion || e.sidecar.metaDirty ||
                       e.sidecar.snapshotsDirty || e.sidecar.colorDirty))
      save();
  }

  // Per frame: saves a finished change, but not while the mouse is still
  // dragging a slider or a mask (that would write on every frame).
  void autosave() {
    const EditorState &e = state_.editor;
    if (!e.chain.original || (e.adjust.version() == e.sidecar.savedVersion && !e.sidecar.metaDirty &&
                        !e.sidecar.snapshotsDirty && !e.sidecar.colorDirty))
      return;
    if (e.chain.dragging || e.mask.drag != MaskUi::Drag::None)
      return;
    save();
  }

  // Records a new "Interpret as" choice for the open picture's FILE. The caller
  // updates state.editor.photo.assign afterwards, and only on success.
  //  * The original is open: its sidecar is ours, so this only marks it dirty.
  //  * A virtual copy is open: the original's sidecar is patched on disk now,
  //    keeping its edits, rating and snapshots. A file that can't be read or
  //    trusted is left alone: false, with the reason in *err.
  bool saveColorAssign(color::Assign assign, std::string *err) {
    EditorState &e = state_.editor;
    if (!vcCopyOf(e.imagePath)) {
      e.sidecar.colorDirty = true;
      return true;
    }
    const std::string original = vcImageOf(e.imagePath);
    if (image_formats::isRawExt(fileExtLower(original)))
      return true; // view-only
    std::string old, text, why;
    switch (readSidecarFile(original, &old, &why)) {
    case SidecarRead::Absent:
      if (assign == color::Assign::None)
        return true; // nothing recorded and nothing to record
      break;
    case SidecarRead::Empty: // holds nothing to lose
    case SidecarRead::Ok:
      break;
    case SidecarRead::TooBig:
    case SidecarRead::Unreadable:
      *err = why;
      return false;
    }
    if (!sidecarPatchColor(old, baseName(original), e.chain.original->width,
                           e.chain.original->height, assign, &text, err))
      return false;
    if (writeBytesAtomic(sidecarPath(original), text.data(), text.size(), &why) !=
        AtomicWrite::Ok) {
      *err = why.empty() ? std::string("couldn't write the file") : why;
      return false;
    }
    return true;
  }

private:
  // The process this picture's edits are made for: a RAW is PV2, everything else PV1.
  static int processOf(const EditorState &e) { return e.chain.pv2 ? kProcessPv2 : kProcessPv1; }

  State &state_;
  LibraryController &library_;
  UiController &ui_;
};
