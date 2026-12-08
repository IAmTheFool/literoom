// lut_pane_test.cpp - the LUTs pane's logic, without a window.
//
// Like golden_render_test.cpp, this compiles the app headers (app/app_all.hpp) into the test and drives the same functions the
// pane's buttons and the per-frame poll call (controller.look): refreshLuts, pollLutPreviews, applyLutRow,
// removeLut, importLutPaths, the status and detail texts. No view is built and nothing is painted; the file
// picker is never opened (importLuts, the thin wrapper around it, is not called).
//
// A real LUT library in a temp folder, the real preview worker, the real renderer. Every wait has a
// timeout, so a stuck worker fails the test instead of hanging it.
#ifdef LUT_PANE_HARNESS // (used only to run the test body against an extract of main.cpp)
#include LUT_PANE_HARNESS
#else
#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"
#include "engine/mask/sam_segmenter.hpp"
#include "engine/io/exif.hpp"
#include "engine/io/minijson.hpp"
#include "engine/detail/detail_layer.hpp"
#include "engine/detail/neighbor_fx.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>
#include "app/app_all.hpp"
#endif

#include "check.hpp"

#include <charconv>
#include <chrono>
#include "app/constants/activity.hpp" // kLutsActivity

using namespace std::chrono_literals;
namespace fs = std::filesystem;
static constexpr auto kWait = 20s;

// ---------------------------------------------------------------- helpers
struct TempDir
{
  fs::path dir;
  TempDir()
  {
    static int n = 0;
    dir = fs::temp_directory_path() /
          ("literoom_lutpane_test_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "_" +
           std::to_string(n++));
    fs::create_directories(dir);
  }
  ~TempDir()
  {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  std::string root() const { return u8ToString(dir); }
  std::string path(const std::string &name) const { return u8ToString(dir / fsPath(name)); }
};

static void writeText(const std::string &path, const std::string &text)
{
  fs::create_directories(fsPath(path).parent_path());
  std::ofstream f(fsPath(path), std::ios::binary);
  f << text;
}

template <class F>
static std::string cubeOf(int n, F f)
{
  std::string s = "LUT_3D_SIZE " + std::to_string(n) + "\n";
  char buf[40];
  const auto num = [&](double v)
  {
    const auto r = std::to_chars(buf, buf + sizeof buf, v, std::chars_format::fixed, 6);
    s.append(buf, r.ptr);
  };
  for (int b = 0; b < n; ++b)
    for (int g = 0; g < n; ++g)
      for (int r = 0; r < n; ++r)
      {
        double o[3];
        f(r / double(n - 1), g / double(n - 1), b / double(n - 1), o);
        num(o[0]);
        s += ' ';
        num(o[1]);
        s += ' ';
        num(o[2]);
        s += '\n';
      }
  return s;
}
static std::string invertCube(int n = 3)
{
  return cubeOf(n, [](double r, double g, double b, double *o)
                { o[0] = 1 - r; o[1] = 1 - g; o[2] = 1 - b; });
}
static std::string warmCube(int n = 5)
{
  return cubeOf(n, [](double r, double g, double b, double *o)
                { o[0] = std::min(1.0, r * 1.1 + 0.05); o[1] = g; o[2] = b * 0.8; });
}
static std::string sameCube(int n = 3)
{
  return cubeOf(n, [](double r, double g, double b, double *o)
                { o[0] = r; o[1] = g; o[2] = b; });
}

static std::shared_ptr<Image16> makePicture(int w, int h)
{ // the editor's picture type: an 8-bit test picture, widened exactly
  auto img = std::make_shared<CanvasImage>(w, h);
  img->pixels.resize(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &img->pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / std::max(1, w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / std::max(1, h - 1));
      p[2] = static_cast<uint8_t>((x * 5 + y * 2) % 256);
      p[3] = 255;
    }
  return std::make_shared<Image16>(widenImage(*img));
}

// Calls the per-frame poll until `done()` holds (the worker needs a moment); false on timeout.
template <class Pred>
static bool pump(App &app, Pred done)
{
  const auto t0 = std::chrono::steady_clock::now();
  for (;;)
  {
    app.controller.look.pollLutPreviews();
    if (done())
      return true;
    if (std::chrono::steady_clock::now() - t0 > kWait)
      return false;
    std::this_thread::sleep_for(2ms);
  }
}
static bool allSettled(State &state)
{
  for (const LutRow &r : state.lut.rows)
    if (!r.thumb && r.error.empty())
      return false;
  return !state.lut.rows.empty();
}
static const LutRow *rowNamed(State &state, const std::string &name)
{
  for (const LutRow &r : state.lut.rows)
    if (r.entry.name == name)
      return &r;
  return nullptr;
}
static size_t indexOf(State &state, const std::string &name)
{
  for (size_t i = 0; i < state.lut.rows.size(); ++i)
    if (state.lut.rows[i].entry.name == name)
      return i;
  return ~size_t{0};
}
static uint64_t fileHash(const std::string &path)
{
  std::vector<uint8_t> b;
  std::string err;
  return readLutBytes(path, &b, &err) ? lutHashBytes(b.data(), b.size()) : 0;
}

// What the frame pump does for the picture's LUT: asks, lets the worker read the file, takes the answer in.
static LutNow resolveNow(App &app)
{
  const auto t0 = std::chrono::steady_clock::now();
  for (;;)
  {
    const LutNow n = resolveCurrentLut(app.state, app.workers);
    if (!n.pending || std::chrono::steady_clock::now() - t0 > kWait)
      return n;
    collectLutResolve(app.state, app.workers);
    std::this_thread::sleep_for(2ms);
  }
}

// ---------------------------------------------------------------- the test
static void testLutPane(App &app)
{
  TempDir lib, other;
  lutDirOverride() = lib.root();
  dropLutCache(app.state);
  writeText(lutPath(lib.root(), "A invert"), invertCube());
  writeText(lutPath(lib.root(), "B warm"), warmCube());
  writeText(lutPath(lib.root(), "C SLog3 look"), sameCube()); // the name says log
  writeText(lutPath(lib.root(), "D broken"), "LUT_3D_SIZE 2\n0 0 0\n1 1\n");

  // The open picture.
  const auto pic = makePicture(300, 200);
  app.state.editor.adjust.reset();
  app.state.editor.adjust.setOriginalSize(300, 200);
  app.state.editor.chain.original = pic;
  app.state.editor.chain.source = pic;
  app.state.editor.chain.previewBase = nullptr;
  app.state.editor.chain.dragging = false;
  app.state.ui.activeActivity = kLutsActivity;
  app.state.lut.loaded = false;

  // ---- the list ----
  app.controller.look.refreshLuts();
  CHECK(app.state.lut.loaded && app.state.lut.rows.size() == 4);
  CHECK(app.state.lut.rows.size() == 4 && app.state.lut.rows[0].entry.name == "A invert" && app.state.lut.rows[1].entry.name == "B warm" &&
        app.state.lut.rows[2].entry.name == "C SLog3 look" && app.state.lut.rows[3].entry.name == "D broken");

  // ---- the previews arrive (the pane is open and a picture is open) ----
  CHECK(pump(app, [&app] { return allSettled(app.state); }));
  const LutRow *a = rowNamed(app.state, "A invert"), *b = rowNamed(app.state, "B warm"), *c = rowNamed(app.state, "C SLog3 look"), *d = rowNamed(app.state, "D broken");
  CHECK(a && b && c && d);
  if (!(a && b && c && d))
    return;
  CHECK(a->thumb && b->thumb && c->thumb && a->error.empty() && a->entry.size == 3 && b->entry.size == 5);
  CHECK(a->thumb && b->thumb && a->thumb->pixels != b->thumb->pixels);
  CHECK(a->entry.hash == fileHash(a->entry.path) && a->entry.hash != 0);
  CHECK(!d->thumb && !d->error.empty() && d->entry.size == 0 && d->entry.hash == 0); // a bad file is just a bad row
  CHECK(c->warning.size() > 0 && a->warning.empty() && b->warning.empty());
  CHECK(lutRowDetail(app.state, indexOf(app.state, "A invert")) == "3\u00B3 points");
  CHECK(lutRowDetail(app.state, indexOf(app.state, "B warm")) == "5\u00B3 points");
  CHECK(lutRowDetail(app.state, indexOf(app.state, "C SLog3 look")) == "3\u00B3 points  \u2022  may expect camera-log input");
  CHECK(lutRowDetail(app.state, indexOf(app.state, "D broken")).rfind("Can't be read: ", 0) == 0 &&
        lutRowDetail(app.state, indexOf(app.state, "D broken")).find("D broken") == std::string::npos); // the row already names the file
  CHECK(lutRowDetail(app.state, 99).empty());

  // Nothing changed: no new batch.
  const uint64_t serial0 = app.state.lut.serial;
  app.controller.look.pollLutPreviews();
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial0);

  // ---- applying a LUT ----
  CHECK(lutCurrentText(app.state) == "No LUT on this picture");
  app.state.editor.damage->take(); // drop any pending repaint request
  app.controller.look.applyLutRow(indexOf(app.state, "B warm"));
  CHECK(app.state.editor.adjust.lut().name == "B warm" && app.state.editor.adjust.lut().hash == fileHash(b->entry.path));
  CHECK(app.state.editor.adjust.get(AdjId::LutAmount) == 100.0f && acquireLut(app.state.editor.adjust.lut()).status == LutStatus::Ok);
  CHECK(app.state.ui.statusMsg == "Applied LUT: B warm" && !app.state.ui.statusIsError);
  CHECK(app.state.editor.chain.adjustDirty && app.state.editor.damage->take().any); // the render and the repaint are asked for
  CHECK(lutCurrentText(app.state) == "LUT: B warm");
  CHECK(resolveNow(app).table != nullptr);
  app.controller.look.pollLutPreviews(); // the LUTs pane's own change does not make the previews stale
  CHECK(app.state.lut.serial == serial0);

  // The very same LUT again: nothing happens.
  app.state.editor.chain.adjustDirty = false;
  app.controller.look.applyLutRow(indexOf(app.state, "B warm"));
  CHECK(app.state.ui.statusMsg == "Already using the LUT B warm" && !app.state.editor.chain.adjustDirty);
  // A broken row can't be applied, and says why.
  app.controller.look.applyLutRow(indexOf(app.state, "D broken"));
  CHECK(app.state.ui.statusIsError && app.state.ui.statusMsg.rfind("Can't use D broken: ", 0) == 0 &&
        app.state.editor.adjust.lut().name == "B warm");
  // A row whose preview has not come back has no hash yet: nothing is applied (the UI thread reads no file).
  {
    const size_t ia = indexOf(app.state, "A invert");
    const uint64_t keepHash = app.state.lut.rows[ia].entry.hash;
    app.state.lut.rows[ia].entry.hash = 0;
    app.controller.look.applyLutRow(ia);
    CHECK(app.state.ui.statusMsg.find("still loading") != std::string::npos && app.state.editor.adjust.lut().name == "B warm");
    app.state.lut.rows[ia].entry.hash = keepHash;
  }
  // Out-of-range rows and a busy drag are ignored.
  app.controller.look.applyLutRow(1000);
  app.state.editor.chain.dragging = true;
  app.controller.look.applyLutRow(indexOf(app.state, "A invert"));
  app.state.editor.chain.dragging = false;
  CHECK(app.state.editor.adjust.lut().name == "B warm");

  // Another LUT replaces it, keeping the amount the user had set.
  app.controller.look.setLutAmount(60.0f); // as the slider does
  app.controller.look.applyLutRow(indexOf(app.state, "A invert"));
  CHECK(app.state.editor.adjust.lut().name == "A invert" && app.state.editor.adjust.get(AdjId::LutAmount) == 60.0f);
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial0); // still current: the slider and the pick are the pane's own changes

  // ---- an edit made elsewhere makes the previews stale ----
  app.state.editor.adjust.set(AdjId::Exposure, 15.0f);
  app.state.editor.chain.dragging = true; // ...but not in the middle of a drag
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial0);
  app.state.editor.chain.dragging = false;
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial0 + 1);
  const uint64_t pv = app.state.lut.rows[0].paintVersion;
  CHECK(pump(app, [&]
             { return app.state.lut.rows[0].paintVersion != pv; })); // the new previews arrive
  const uint64_t serial1 = app.state.lut.serial;
  // The pane's own change made BEFORE the stale one was handled does not hide it.
  app.state.editor.adjust.set(AdjId::Contrast, 10.0f); // elsewhere
  app.controller.look.applyLutRow(indexOf(app.state, "B warm"));           // the pane
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial1 + 1);
  CHECK(pump(app, [&app] { return allSettled(app.state); }));

  // A closed pane or no picture: nothing is started.
  app.state.editor.adjust.set(AdjId::Contrast, 20.0f);
  app.state.ui.activeActivity = 0;
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial1 + 1);
  app.state.ui.activeActivity = kLutsActivity;
  const auto keepOriginal = app.state.editor.chain.original;
  app.state.editor.chain.original = nullptr;
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial1 + 1);
  app.state.editor.chain.original = keepOriginal;
  app.controller.look.pollLutPreviews(); // back: it catches up
  CHECK(app.state.lut.serial == serial1 + 2);
  CHECK(pump(app, [&app] { return allSettled(app.state); }));

  // A different picture: the old previews are dropped at once, new ones come.
  const auto pic2 = makePicture(160, 120);
  app.state.editor.chain.source = pic2;
  app.state.editor.chain.original = pic2;
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial1 + 3);
  CHECK(!app.state.lut.rows[0].thumb && !app.state.lut.rows[1].thumb);
  CHECK(pump(app, [&app] { return allSettled(app.state); }));
  CHECK(app.state.lut.rows[0].thumb && app.state.lut.rows[0].thumb->width <= kFilmThumbW);
  app.state.editor.chain.source = pic;
  app.state.editor.chain.original = pic;
  app.controller.look.pollLutPreviews();
  CHECK(pump(app, [&app] { return allSettled(app.state); }));

  // ---- removing it ----
  const size_t before = app.state.editor.adjust.historySize();
  app.controller.look.removeLut();
  CHECK(app.state.editor.adjust.lut().empty() && app.state.editor.adjust.get(AdjId::LutAmount) == 0.0f);
  CHECK(app.state.ui.statusMsg == "Removed the LUT" && app.state.editor.adjust.historySize() == before + 1);
  app.controller.look.removeLut(); // nothing to remove
  CHECK(app.state.editor.adjust.historySize() == before + 1);
  app.state.editor.adjust.undo();
  CHECK(app.state.editor.adjust.lut().name == "B warm" && app.state.editor.adjust.get(AdjId::LutAmount) == 60.0f);

  // ---- importing ----
  const std::string good = other.path("D import.cube"), bad = other.path("junk.cube"), log = other.path("E SLog3 to 709.cube");
  writeText(good, warmCube(9));
  writeText(bad, "not a cube");
  writeText(log, invertCube(4));
  const uint64_t serial2 = app.state.lut.serial;
  app.controller.look.importLutPaths({});
  CHECK(app.state.lut.rows.size() == 4 && app.state.lut.serial == serial2); // nothing chosen: nothing happens
  app.controller.look.importLutPaths({good});
  CHECK(app.state.lut.rows.size() == 5 && rowNamed(app.state, "D import") && app.state.ui.statusMsg == "Imported LUT: D import" && !app.state.ui.statusIsError);
  CHECK(fs::exists(fsPath(lutPath(lib.root(), "D import"))));
  app.controller.look.importLutPaths({bad});
  CHECK(app.state.ui.statusIsError && app.state.ui.statusMsg.rfind("Couldn't import: ", 0) == 0 && app.state.lut.rows.size() == 5);
  app.controller.look.importLutPaths({other.path("Zed.cube"), other.path("Yee.cube")});
  CHECK(app.state.ui.statusIsError && app.state.ui.statusMsg.rfind("Couldn't import: ", 0) == 0);
  writeText(other.path("F second.cube"), sameCube(5));
  app.controller.look.importLutPaths({other.path("F second.cube"), bad});
  CHECK(!app.state.ui.statusIsError || app.state.ui.statusMsg.find("skipped") != std::string::npos);
  CHECK(app.state.ui.statusMsg.find("Imported LUT: F second") == 0 && app.state.ui.statusMsg.find("1 skipped") != std::string::npos && app.state.lut.rows.size() == 6);
  app.controller.look.importLutPaths({log});
  CHECK(app.state.ui.statusIsError && app.state.ui.statusMsg == "E SLog3 to 709 may expect camera-log input and look wrong on this picture");
  CHECK(app.state.lut.rows.size() == 7 && rowNamed(app.state, "E SLog3 to 709"));
  // The previews of the new list are made (the list changed, so everything is made again).
  CHECK(pump(app, [&app] { return allSettled(app.state); }));
  CHECK(rowNamed(app.state, "D import")->thumb && rowNamed(app.state, "E SLog3 to 709")->warning.size() > 0);
  // Importing the same file again changes nothing in the list.
  const size_t n = app.state.lut.rows.size();
  app.controller.look.importLutPaths({good});
  CHECK(app.state.lut.rows.size() == n && app.state.ui.statusMsg == "Imported LUT: D import");

  // ---- re-reading an unchanged folder keeps what is known (the pane is opened again) ----
  const uint64_t serial3 = app.state.lut.serial;
  const auto thumbBefore = rowNamed(app.state, "B warm")->thumb;
  const uint64_t paintBefore = rowNamed(app.state, "B warm")->paintVersion;
  app.controller.look.refreshLuts();
  CHECK(app.state.lut.rows.size() == n && rowNamed(app.state, "B warm")->thumb == thumbBefore && rowNamed(app.state, "B warm")->paintVersion == paintBefore);
  CHECK(rowNamed(app.state, "B warm")->entry.size == 5 && rowNamed(app.state, "B warm")->entry.hash != 0);
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial3); // no new batch: nothing changed
  // A file that comes or goes does start one.
  writeText(lutPath(lib.root(), "G late"), sameCube(2));
  app.controller.look.refreshLuts();
  CHECK(app.state.lut.rows.size() == n + 1);
  app.controller.look.pollLutPreviews();
  CHECK(app.state.lut.serial == serial3 + 1);
  CHECK(pump(app, [&app] { return allSettled(app.state); }));
  CHECK(deleteLutFile(lutPath(lib.root(), "G late")));
  app.controller.look.refreshLuts();
  CHECK(app.state.lut.rows.size() == n && !rowNamed(app.state, "G late"));
  CHECK(pump(app, [&app] { return allSettled(app.state); }));

  // ---- a LUT the library doesn't have (or can't read, or that changed) ----
  AdjustmentSet keep = app.state.editor.adjust;
  app.state.editor.adjust.setLut(LutRef{"Gone", 7});
  dropLutCache(app.state);
  CHECK(resolveNow(app).status == LutStatus::Missing && currentLutStatus(app.state) == LutStatus::Missing);
  CHECK(lutCurrentText(app.state) == "LUT \"Gone\" is not in the library, so it has no effect");
  CHECK(noteLutProblem(app.state, app.controller.ui.statusSink()) && app.state.ui.statusIsError && app.state.ui.statusMsg.find("is not in the LUT library") != std::string::npos);
  writeText(lutPath(lib.root(), "Gone"), "LUT_3D_SIZE 2\n1 2\n");
  dropLutCache(app.state);
  CHECK(resolveNow(app).status == LutStatus::Unreadable && currentLutStatus(app.state) == LutStatus::Unreadable);
  CHECK(lutCurrentText(app.state).find("can't be read") != std::string::npos);
  CHECK(noteLutProblem(app.state, app.controller.ui.statusSink()) && app.state.ui.statusMsg.find("can't be read") != std::string::npos);
  app.state.editor.adjust.setLut(LutRef{"A invert", fileHash(lutPath(lib.root(), "A invert")) + 1});
  dropLutCache(app.state);
  CHECK(resolveNow(app).status == LutStatus::HashChanged && currentLutStatus(app.state) == LutStatus::HashChanged);
  CHECK(lutCurrentText(app.state) == "LUT: A invert (the file has changed since it was chosen)");
  CHECK(noteLutProblem(app.state, app.controller.ui.statusSink()) && !app.state.ui.statusIsError && app.state.ui.statusMsg.find("has changed since it was chosen") != std::string::npos);
  app.state.editor.adjust.setLut(LutRef{"A invert", 0});
  dropLutCache(app.state);
  CHECK(resolveNow(app).status == LutStatus::Ok && currentLutStatus(app.state) == LutStatus::Ok && !noteLutProblem(app.state, app.controller.ui.statusSink()));
  app.state.editor.adjust.setLut(LutRef{});
  CHECK(!noteLutProblem(app.state, app.controller.ui.statusSink()) && currentLutStatus(app.state) == LutStatus::None);

  // ---- the render path never reads a LUT: it renders without, then the table arrives ----
  {
    EditorState &e = app.state.editor;
    e.adjust.setLut(LutRef{"A invert", 0}); // the amount becomes 100
    const AdjustmentSet adj = e.adjust;
    const auto with = renderAdjusted(adj, *e.chain.source, acquireLut(adj.lut()).lut); // (reads it here: the test is no UI)
    const auto without = renderAdjusted(adj, *e.chain.source, nullptr);
    CHECK(with && without && with->pixels != without->pixels);

    dropLutCache(app.state); // as opening another picture does
    CHECK(!peekLut(adj.lut()).has_value());
    e.chain.image.reset();
    app.controller.chain.refreshImage(); // the first render after that
    CHECK(e.chain.image && e.chain.image->pixels == without->pixels); // shown without the LUT: it was not in memory, and not read here
    // The pump takes the worker's answer in and renders again with the table.
    const auto t0 = std::chrono::steady_clock::now();
    while ((!e.chain.image || e.chain.image->pixels != with->pixels) && std::chrono::steady_clock::now() - t0 < kWait)
    {
      app.controller.editor.pump();
      std::this_thread::sleep_for(2ms);
    }
    CHECK(e.chain.image && e.chain.image->pixels == with->pixels);
    CHECK(currentLutStatus(app.state) == LutStatus::Ok);
    CHECK(knownLutTable(app.state) != nullptr);
    // What the UI resolved survives the cache being pushed out (it keeps its own reference).
    clearLutCache();
    CHECK(resolveCurrentLut(app.state, app.workers).table != nullptr);
    e.adjust.setLut(LutRef{});
  }

  // ---- clean up ----
  app.workers.lutPreview.cancel();
  lutDirOverride().clear();
  dropLutCache(app.state);
}

int main()
{
  App app; // owns the state and controller the pane's functions are handed
  testLutPane(app);
  app.workers.lutPreview.shutdown();
  return finish();
}