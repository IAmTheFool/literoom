// app/saved_edits.hpp: saved edits: the sidecar file
#pragma once

#include <filesystem>   // std::filesystem::path, remove, rename
#include <fstream>      // std::ofstream, std::ios
#include <string>       // std::string, std::to_string
#include <system_error> // std::error_code

#include "app/state/state.hpp"
#include "io/color_tag.hpp"     // color_tag::ColorTag, colorTagOf
#include "io/exif.hpp"          // exif::PhotoInfo
#include "io/file_utils.hpp"    // baseName
#include "io/image_meta.hpp"    // photoInfoOf
#include "io/sidecar.hpp"       // sidecarFileText
#include "io/sidecar_file.hpp"  // sidecarFilePath
#include "io/virtual_copy.hpp"  // vcImageOf, vcCopyOf

// Defined in app/filmstrip.hpp, which comes after this header (it uses
// flushSidecar / pictureLabel), so it is declared here, not included.
inline void filmMarkEdited(const std::string &path);

// ---------------- Saved edits: the sidecar file ----------------
// photo.jpg's edits live in photo.jpg.literoom.json beside it. They are
// written (temp file, then rename, so a crash can't leave half a file)
//   - after any change, once no mouse drag is in progress (autosaveSidecar,
//     polled every frame from flushPendingAdjust),
//   - when another picture replaces this one, and when the app closes;
// and read back when the picture is opened. A missing file is normal; a
// damaged one, one from a newer version, or one written for a different-sized
// picture is ignored (the editor starts clean) and the status bar says so.
// Opening a picture and touching nothing writes nothing. The undo history is
// not saved, but what is saved is the NEWEST history step (latestToJson), so
// stepping back to "Original" and closing the app keeps the edits above it.

inline std::filesystem::path sidecarPath(const std::string &imagePath) {
  return sidecarFilePath(imagePath); // io/sidecar_file.hpp: the one definition
}

// A picture's name for messages and the title bar: a virtual copy shows as
// "photo.jpg [Copy 2]".
inline std::string pictureLabel(const std::string &path) {
  std::string s = baseName(vcImageOf(path));
  if (const int n = vcCopyOf(path); n > 0)
    s += " [Copy " + std::to_string(n) + "]";
  return s;
}

// The open picture's camera data for the Info pane (make, model, lens, ISO,
// shutter, ...), read from the file once per opened picture: the first time the
// pane asks after imageSerial changed. It reads the first 256 KiB of the file
// on the UI thread, which is a fraction of a millisecond; nothing here touches
// the render pipeline. A picture with no readable camera data (a PNG, a JPEG
// without EXIF) gives an empty PhotoInfo.
inline const exif::PhotoInfo &currentPhotoInfo() {
  if (state.editor.photoInfoSerial != state.editor.imageSerial) {
    state.editor.photoInfoSerial = state.editor.imageSerial;
    state.editor.photoInfo = exif::PhotoInfo{};
    if (!state.editor.imagePath.empty())
      photoInfoOf(state.editor.imagePath, &state.editor.photoInfo);
  }
  return state.editor.photoInfo;
}

// What the open file says its color space is, for the Info pane and the status
// bar: read once per opened picture, like currentPhotoInfo (a PNG's color
// chunks, or a JPEG's ICC profile). The editor converts nothing: it edits the
// file's numbers as they are and carries the tag into PNG exports.
inline const color_tag::ColorTag &currentColorTag() {
  if (state.editor.colorTagSerial != state.editor.imageSerial) {
    state.editor.colorTagSerial = state.editor.imageSerial;
    state.editor.colorTag = color_tag::ColorTag{};
    if (!state.editor.imagePath.empty())
      state.editor.colorTag = color_tag::colorTagOf(vcImageOf(state.editor.imagePath));
  }
  return state.editor.colorTag;
}

// The status-bar notice for the file just opened: what it says its color space
// is, for every file (sRGB, untagged, or something else). A picture tagged as
// something other than sRGB also gets the reminder that nothing is converted.
// Short on purpose: setStatus cuts a message at 110 characters, and "Color:
// <profile> (embedded profile, not sRGB)" is already about 50 to 90 of them, so
// the part that matters comes first and the rest is brief.
inline void announceColorTag() {
  const color_tag::ColorTag &tag = currentColorTag();
  if (tag.text.empty())
    return; // the file could not be read
  setStatus("Color: " + tag.text +
                (tag.srgb ? std::string()
                          : std::string(". Shown as sRGB, not converted")),
            false);
}

// Writes the sidecar for the open picture. On failure (read-only folder...)
// the status bar says so; the change still counts as "seen" so a failing
// disk isn't retried every frame, only on the next edit.
inline void saveSidecar() {
  if (!state.editor.original || state.editor.imagePath.empty())
    return;
  const bool editsChanged = state.editor.adjust.version() != state.editor.sidecarSaved;
  state.editor.sidecarSaved = state.editor.adjust.version();
  state.editor.metaDirty = false;
  state.editor.snapshotsDirty = false;

  // The file is there but loadSidecar could not read it, so what it holds is
  // unknown: writing now would replace it with this picture's (possibly empty)
  // edits. Same policy as a failing disk: the change counts as "seen" (not
  // retried every frame, only on the next edit), and the bar says why.
  if (state.editor.sidecarBlocked) {
    setStatus("Not saved: its saved edits couldn't be read. Reopen the picture",
              true);
    return;
  }

  const std::string text =
      sidecarFileText(baseName(vcImageOf(state.editor.imagePath)),
                      state.editor.original->width, state.editor.original->height,
                      state.editor.adjust.latestToJson(), state.editor.meta, state.editor.snapshots);

  const std::filesystem::path path = sidecarPath(state.editor.imagePath);
  std::filesystem::path tmp = path;
  tmp += ".tmp";
  std::error_code ec;
  {
    std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
    f.write(text.data(), static_cast<std::streamsize>(text.size()));
    f.flush();
    if (!f) {
      f.close();
      std::filesystem::remove(tmp, ec);
      setStatus("Couldn't save edits next to " + pictureLabel(state.editor.imagePath),
                true);
      return;
    }
  }
  std::filesystem::rename(tmp, path, ec); // replaces an existing file
  if (ec) {
    std::error_code ignore;
    std::filesystem::remove(tmp, ignore);
    setStatus("Couldn't save edits: " + ec.message(), true);
  } else if (editsChanged)
    filmMarkEdited(state.editor.imagePath); // the strip's "has edits" dot (a rating
                                     // alone doesn't set it)
}

// Saves now if anything changed since the last save / load.
inline void flushSidecar() {
  if (state.editor.original && (state.editor.adjust.version() != state.editor.sidecarSaved ||
                         state.editor.metaDirty || state.editor.snapshotsDirty))
    saveSidecar();
}

// Per frame: saves a finished change, but not while the mouse is still
// dragging a slider or a mask (that would write on every frame).
inline void autosaveSidecar() {
  if (!state.editor.original || (state.editor.adjust.version() == state.editor.sidecarSaved &&
                          !state.editor.metaDirty && !state.editor.snapshotsDirty))
    return;
  if (state.editor.dragging || state.editor.mask.drag != MaskUi::Drag::None)
    return;
  saveSidecar();
}