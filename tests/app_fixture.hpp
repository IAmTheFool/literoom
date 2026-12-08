// tests/app_fixture.hpp - a whole App (state, workers, controllers) with no
// window.
//
// Lives in tests/, NOT tests/cases/, like image_fixture.hpp, so CMake's "every
// case file must be #included" check does not apply to it. Include it from a
// case file AFTER the test program has defined LITEUI_IMPLEMENTATION and pulled
// in Catch2 (it uses REQUIRE through image_fixture.hpp).
//
// What a controller test needs, in one place:
//
//   * ScriptedDialogs - answers File > Open, Export, Import LUTs from a script
//                       and records every title it was asked for;
//   * Folder          - a throw-away folder under the system temp directory,
//                       removed again when the test ends; a picture's sidecar
//                       lives beside it, so tests need a real folder;
//   * HeadlessApp     - one Folder, one ScriptedDialogs and one real App. It
//                       opens pictures the way the program does (open) or on
//                       the calling thread (openNow), and pumps frames until
//                       every background job has landed (settle / pumpUntil).
//
// Why a struct and not a function: App is neither copyable nor movable (its
// parts hold references to each other), so a factory cannot hand one back by
// value. Declare `fixture::HeadlessApp rig;` at the top of the case instead.
//
// Member order matters: `folder` is declared first, so it is destroyed LAST,
// after the App has joined its worker threads. No thread can still be writing
// a thumbnail or a sidecar into a folder that is already gone.
//
// Thread model: like the App itself, UI thread only. Assert on the main thread.
#pragma once

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "image_fixture.hpp" // fixture::makePng, uniquePath, Bytes (and Catch2)
#include "liteui.hpp"        // u8ToString, fsPath, FileFilter

#include "app/app.hpp"              // App, pumpFrame
#include "app/platform/dialogs.hpp" // Dialogs

namespace fixture {
// ------------------------------------------------------------ scripted dialogs

// Records every request and answers from what the test set. The test keeps a
// raw pointer to it; the App owns it.
struct ScriptedDialogs final : Dialogs {
  std::vector<std::string> titles; // every dialog asked for, in order
  std::vector<std::string>
      openFilesAnswer; // what openFiles returns (empty = cancel)
  std::optional<std::string>
      saveFileAnswer; // what saveFile returns (nullopt = cancel)
  std::optional<std::string>
      openFolderAnswer; // what openFolder returns (nullopt = cancel)
  std::string lastDefaultName, lastDefaultExt; // of the last saveFile

  std::vector<std::string> openFiles(const std::string &title,
                                     const std::vector<FileFilter> &) override {
    titles.push_back(title);
    return openFilesAnswer;
  }
  std::optional<std::string> saveFile(const std::string &title,
                                      const std::string &defaultName,
                                      const std::vector<FileFilter> &,
                                      const std::string &defaultExt) override {
    titles.push_back(title);
    lastDefaultName = defaultName;
    lastDefaultExt = defaultExt;
    return saveFileAnswer;
  }
  std::optional<std::string> openFolder(const std::string &title) override {
    titles.push_back(title);
    return openFolderAnswer;
  }
};

// ------------------------------------------------------------------ temp
// folder

class Folder {
public:
  Folder() : dir_(uniquePath(".d")) {
    std::filesystem::create_directories(dir_);
  }
  ~Folder() {
    std::error_code ec;
    std::filesystem::remove_all(dir_, ec);
  }
  Folder(const Folder &) = delete;
  Folder &operator=(const Folder &) = delete;

  // The folder itself, and a file in it, as the UTF-8 strings the app passes
  // around.
  std::string root() const { return u8ToString(dir_); }
  std::string path(const std::string &name) const {
    std::filesystem::path p = dir_ / fsPath(name);
#ifdef _WIN32
    // Past MAX_PATH, Win32 needs the extended-length form (\\?\C:\...). Only
    // done for long paths so every other test keeps its ordinary paths.
    if (p.native().size() >= 240 && !p.native().starts_with(L"\\\\?\\")) {
      std::filesystem::path abs =
          std::filesystem::absolute(p).lexically_normal();
      p = std::filesystem::path(L"\\\\?\\" + abs.native());
    }
#endif
    return u8ToString(p);
  }

  // Writes `name` (parent folders are created) and returns its path.
  std::string write(const std::string &name, const Bytes &bytes) const {
    const std::string p = path(name);
    std::filesystem::create_directories(fsPath(p).parent_path());
    std::ofstream f(fsPath(p), std::ios::binary);
    f.write(reinterpret_cast<const char *>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p;
  }
  std::string writeText(const std::string &name,
                        const std::string &text) const {
    return write(name, Bytes(text.begin(), text.end()));
  }

  bool exists(const std::string &name) const {
    std::error_code ec;
    return std::filesystem::exists(fsPath(path(name)), ec);
  }
  // The whole file; empty when it is missing (use exists() to tell the two
  // apart).
  std::string read(const std::string &name) const {
    std::ifstream f(fsPath(path(name)), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f),
                       std::istreambuf_iterator<char>());
  }

private:
  std::filesystem::path dir_;
};

// ----------------------------------------------------------------- the App

struct HeadlessApp {
  using Ms = std::chrono::milliseconds;
  static constexpr Ms kWait{
      20000}; // every wait has a timeout: a stuck worker fails, never hangs

  Folder folder;        // FIRST: destroyed last (see the header comment)
  ScriptedDialogs *dlg; // owned by `app`
  App app;

  HeadlessApp() : dlg(nullptr), app(make(dlg)) {}
  HeadlessApp(const HeadlessApp &) = delete;
  HeadlessApp &operator=(const HeadlessApp &) = delete;

  // ---- shortcuts
  State &state() { return app.state; }
  Controller &ctl() { return app.controller; }
  const std::string &status() const { return app.state.ui.statusMsg; }
  bool statusIsError() const { return app.state.ui.statusIsError; }

  // ---- pictures

  // Writes a small PNG into the folder and returns its path. Nothing is opened.
  // (A gradient, or one flat colour with `flat`; see fixture::makePng.)
  std::string placePng(const std::string &name, uint32_t w = 64,
                       uint32_t h = 48, int depth = 8,
                       bool flat = false) const {
    return folder.write(name, makePng(w, h, depth, flat));
  }

  // File > Open through the scripted dialog, then the real decode worker, then
  // the pump: the same road the program takes. Returns true when `path` is the
  // open picture and everything has settled.
  bool open(const std::string &path, Ms timeout = kWait) {
    dlg->openFilesAnswer = {path};
    app.controller.library.openImages();
    // submit() marks the decode outstanding at once; the pump collects it,
    // which adopts the picture (or reports why not) and clears the flag.
    if (!pumpUntil([&] { return !app.workers.decode.outstanding(); }, timeout))
      return false;
    return isOpen(path) && settle(timeout);
  }

  // The same adoption without a worker thread: decodes on the calling thread
  // and hands the result to the editor. Deterministic, so the cases that only
  // care about what a loaded picture looks like (sidecar, crop) use this one.
  bool openNow(const std::string &path, Ms timeout = kWait) {
    auto r = runDecodeJob(DecodeJob{path}, WorkerCancel{});
    if (!r)
      return false;
    app.controller.editor.adoptDecoded(std::move(*r));
    return isOpen(path) && settle(timeout);
  }

  bool isOpen(const std::string &path) const {
    const EditorState &e = app.state.editor;
    if (!e.chain.original)
      return false;
    std::error_code ec;
    return e.imagePath == path ||
           std::filesystem::equivalent(fsPath(e.imagePath), fsPath(path), ec);
  }

  // ---- time

  // True when no background job is in flight and no recompute is pending.
  bool idle() const {
    const Workers &w = app.workers;
    return !w.decode.outstanding() && !w.render.outstanding() &&
           !w.geometry.outstanding() && !w.segment.outstanding() &&
           !w.sync.outstanding() && !w.lutResolve.outstanding() &&
           !w.lutPreview.busy() && !w.exporter.busy() &&
           !app.state.editor.chain.adjustDirty;
  }

  // Calls pumpFrame() until `done` holds. False on timeout.
  template <class Pred> bool pumpUntil(Pred done, Ms timeout = kWait) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    for (;;) {
      pumpFrame(app);
      if (done())
        return true;
      if (std::chrono::steady_clock::now() >= end)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  // Pumps until idle, then twice more: a job that lands on one pump can submit
  // the next (a geometry rebuild is followed by a render), and the second look
  // is what sees that. False on timeout.
  bool settle(Ms timeout = kWait) {
    int quiet = 0;
    return pumpUntil(
        [&] {
          quiet = idle() ? quiet + 1 : 0;
          return quiet >= 3;
        },
        timeout);
  }

private:
  static std::unique_ptr<Dialogs> make(ScriptedDialogs *&out) {
    auto d = std::make_unique<ScriptedDialogs>();
    out = d.get();
    return d;
  }
};
} // namespace fixture
