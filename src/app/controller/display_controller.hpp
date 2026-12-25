// app/controller/display_controller.hpp: which color space the monitor is taken to have
//
// This is the ONE writer of `state.editor.display.target` (the space every
// screen render converts to, see app/services/display_color.hpp). It decides the target from the person's choice
// (`source`: sRGB / Automatic / a profile file) and what the platform reports (`os`), and when the result
// changes it does everything that has to follow:
//
//   * bumps `targetVersion`, so every cached conversion here and in the workers' jobs is stale;
//   * tells the thumbnail worker, drops the filmstrip's thumbnails and queues them again in the new colors
//     (the open picture's is re-made when it is left);
//   * re-renders the open picture through the normal (drag-safe) path;
//   * says in the status line what is in use, and why it is not what was asked when that is so.
//
//   loadSettings()           startup: read settings.json and apply it (no file or no path set: sRGB)
//   setSource(s)             sRGB / Automatic; File returns to the last profile file picked
//   chooseProfileFile()      the dialog, then useProfileFile
//   useProfileFile(path)     validates first (display_profile::fromFile): a profile that can't be a display is
//                            refused with the reason and nothing changes (D10)
//   setOsDisplay(os)         the platform's report (7.2 Windows, 7.3 Wayland); re-applies when it changed
//
// A choice is a setting, not an edit: no undo step, never in a sidecar (D11). It is saved to the settings file
// named with useSettingsFile(); until one is named nothing is written, so a test or a headless run never
// touches the person's own settings.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <functional> // std::function
#include <string>     // std::string
#include <utility>    // std::move

#include "app/controller/library_controller.hpp" // LibraryController::rethumbForDisplay
#include "app/controller/ui_controller.hpp"      // UiController::setStatus
#include "app/platform/dialogs.hpp"              // Dialogs
#include "app/services/workers.hpp"              // Workers (.thumb)
#include "app/state/state.hpp"                   // State
#include "engine/color/cms.hpp"                  // cms::build
#include "engine/io/app_settings.hpp"            // AppSettings, DisplaySource
#include "engine/io/display_profile.hpp"         // display_profile::resolve, fromFile

class DisplayController {
public:
  DisplayController(State &state, Workers &workers, LibraryController &library,
                    UiController &ui, Dialogs &dialogs)
      : state_(state), workers_(workers), library_(library), ui_(ui),
        dialogs_(dialogs) {}

  // ---------------- Settings file ----------------

  // Where choices are saved. Empty (the default) saves nothing.
  void useSettingsFile(std::string path) { settingsPath_ = std::move(path); }

  // Reads the settings file and applies it. A missing file is the defaults (Automatic, D12); one that exists
  // but can't be read is reported and the defaults are used too (it is not overwritten until the person changes
  // something).
  void loadSettings() {
    if (settingsPath_.empty())
      return;
    AppSettings s;
    std::string err;
    const bool readable = loadAppSettings(settingsPath_, &s, &err);
    DisplayColorState &d = state_.editor.display;
    d.source = s.displaySource;
    d.profilePath = s.displayProfile;
    apply(/*announce=*/false);
    if (!readable)
      ui_.setStatus("Couldn't read the display settings (" + err + "). Using the defaults.", true);
  }

  // ---------------- Choices ----------------

  void setSource(DisplaySource s) {
    DisplayColorState &d = state_.editor.display;
    if (s == d.source || (s == DisplaySource::File && d.profilePath.empty()))
      return;
    d.source = s;
    apply(true);
    save();
  }

  void chooseProfileFile() {
    const auto picked = dialogs_.openFiles(
        "Display profile", {{"ICC profiles", "*.icc;*.icm"}, {"All files", "*"}});
    if (!picked.empty())
      useProfileFile(picked.front());
  }

  // ---------------- Soft proof ----------------

  void setProof(color::ExportSpace space) {
    DisplayColorState &d = state_.editor.display;
    if (d.proof == space)
      return;
    d.proof = space;
    proofChanged();
  }
  void toggleGamutWarning() {
    state_.editor.display.gamutWarning = !state_.editor.display.gamutWarning;
    proofChanged();
  }

  // True when the profile was accepted and is now in use.
  bool useProfileFile(const std::string &path) {
    const display_profile::Loaded l = display_profile::fromFile(path);
    if (!l.ok) {
      ui_.setStatus("Display profile " + baseName(path) + ": " + l.problem, true);
      return false;
    }
    DisplayColorState &d = state_.editor.display;
    d.source = DisplaySource::File;
    d.profilePath = path;
    apply(true);
    save();
    return true;
  }

  // What the platform says about the window's monitor. Applies only when it differs from what is held.
  void setOsDisplay(const display_profile::OsDisplay &os) {
    DisplayColorState &d = state_.editor.display;
    if (sameReport(d.os, os))
      return; // the platform asks often (every window move); only a difference is news
    d.os = os;
    if (d.source == DisplaySource::Auto)
      apply(true);
  }

  // Called whenever the display space is (re)decided, with whether the pictures are now rendered in the system's
  // OWN report of the monitor (Automatic, usable, not managed by the system). main() uses it to tell the window
  // system what colors the window holds (LiteUI::setContentColor): a compositor that manages color then shows
  // them as they are, instead of taking the window for sRGB and converting a second time (D9).
  void setContentColorHandler(std::function<void(bool followsSystem)> fn) {
    contentColor_ = std::move(fn);
  }

  // ---------------- Queries (the Info pane) ----------------
  const std::string &targetName() const { return state_.editor.display.targetName; }
  const std::string &targetNote() const { return state_.editor.display.targetNote; }
  bool autoAvailable() const { return state_.editor.display.os.available; }

private:
  void proofChanged() {
    EditorState &e = state_.editor;
    ++e.display.builds; // the Before view, the LUT previews and the proof cache are stale
    if (e.chain.original)
      e.chain.adjustDirty = true;
    e.invalidate();
  }

  // Resolves the choice and, when the display space really changed, makes everything follow. `announce`: say
  // what is in use (not at startup, where only a problem is worth a message).
  void apply(bool announce) {
    DisplayColorState &d = state_.editor.display;
    const display_profile::Resolved r =
        display_profile::resolve(d.source, d.profilePath, d.os);
    d.targetName = r.name;
    d.targetNote = r.note;

    const cms::Transform same = cms::build(d.target, r.space);
    const bool changed = !(same.ok && same.identity);
    if (changed) {
      d.target = r.space;
      ++d.targetVersion; // every cached conversion is stale now
      workers_.thumb.setDisplayTarget(r.space);
      d.assignChanged = true; // the open picture's strip thumbnail is re-made on leaving it
      library_.rethumbForDisplay();
      EditorState &e = state_.editor;
      if (e.chain.original) {
        e.chain.adjustDirty = true; // re-render through the normal (drag-safe) path
        e.invalidate();
      }
    }

    // A problem is always worth saying. An explanation (the system already manages this window) and the plain
    // "this is what is in use" only when the person just changed something: not at every start (D12).
    if (contentColor_)
      contentColor_(d.source == DisplaySource::Auto && d.os.available && !d.os.managedByOs &&
                    d.os.problem.empty());

    std::string msg;
    if (r.problem || (announce && !r.note.empty()))
      msg = r.note;
    else if (announce)
      msg = "Display profile: " + r.name;
    if (msg.empty())
      return;
    d.noticeIsError = r.problem;
    ui_.setStatus(msg, r.problem);
    if (state_.editor.chain.original)
      d.notice = std::move(msg); // said again once the re-render has cleared the line
  }

  static bool sameReport(const display_profile::OsDisplay &a,
                         const display_profile::OsDisplay &b) {
    if (a.available != b.available || a.managedByOs != b.managedByOs ||
        a.name != b.name || a.problem != b.problem)
      return false;
    const cms::Transform t = cms::build(a.space, b.space);
    return t.ok && t.identity;
  }

  void save() {
    if (settingsPath_.empty())
      return;
    const DisplayColorState &d = state_.editor.display;
    AppSettings s;
    s.displaySource = d.source;
    s.displayProfile = d.profilePath;
    std::string err;
    if (!saveAppSettings(settingsPath_, s, &err))
      ui_.setStatus("Couldn't save the display settings: " + err, true);
  }

  State &state_;
  Workers &workers_;
  LibraryController &library_;
  UiController &ui_;
  Dialogs &dialogs_;
  std::string settingsPath_;
  std::function<void(bool)> contentColor_;
};
