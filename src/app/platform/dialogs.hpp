// app/platform/dialogs.hpp: the native dialogs the controllers ask for
//
// The controllers never call LiteUI's pickers (openFilesPicker, saveFilePicker,
// openFolderPicker) by name: they hold a `Dialogs &` and ask that. The real
// one (LiteUiDialogs) blocks on the operating system's dialog; a test hands
// the App a Dialogs of its own that answers from a script, so File > Open,
// Export and Import LUTs can run without a window or a person to click.
//
// A dialog blocks the UI thread until it closes, and every method returns
// "nothing" when the user cancels (an empty optional or an empty vector), so a
// caller has one cancel path and no error path.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include <memory>   // std::unique_ptr
#include <optional> // std::optional
#include <string>   // std::string
#include <vector>   // std::vector

#include "liteui.hpp" // FileFilter, openFilesPicker, saveFilePicker,
                      // openFolderPicker

class Dialogs {
public:
  virtual ~Dialogs() = default;

  // One or several existing files (Ctrl / Shift to select more). Empty when
  // the user cancels.
  virtual std::vector<std::string>
  openFiles(const std::string &title, const std::vector<FileFilter> &filters) = 0;

  // One file to write. `defaultName` is pre-filled; `defaultExt` (no leading
  // dot) is appended when the typed name has no extension from `filters`.
  // Nothing when the user cancels.
  virtual std::optional<std::string>
  saveFile(const std::string &title, const std::string &defaultName,
           const std::vector<FileFilter> &filters,
           const std::string &defaultExt) = 0;

  // One existing folder. Nothing when the user cancels.
  virtual std::optional<std::string> openFolder(const std::string &title) = 0;
};

// The real thing: LiteUI's native pickers (the Windows common item dialogs;
// zenity, then kdialog, on Linux).
class LiteUiDialogs final : public Dialogs {
public:
  std::vector<std::string>
  openFiles(const std::string &title,
            const std::vector<FileFilter> &filters) override {
    return openFilesPicker(title, filters);
  }
  std::optional<std::string>
  saveFile(const std::string &title, const std::string &defaultName,
           const std::vector<FileFilter> &filters,
           const std::string &defaultExt) override {
    return saveFilePicker(title, defaultName, filters, defaultExt);
  }
  std::optional<std::string> openFolder(const std::string &title) override {
    return openFolderPicker(title);
  }
};

// A Dialogs that always cancels: for an App that must never open a dialog (a
// headless run). A test that wants answers writes its own subclass.
class CancelDialogs final : public Dialogs {
public:
  std::vector<std::string> openFiles(const std::string &,
                                     const std::vector<FileFilter> &) override {
    return {};
  }
  std::optional<std::string> saveFile(const std::string &, const std::string &,
                                      const std::vector<FileFilter> &,
                                      const std::string &) override {
    return std::nullopt;
  }
  std::optional<std::string> openFolder(const std::string &) override {
    return std::nullopt;
  }
};
