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
static bool pump(Pred done)
{
  const auto t0 = std::chrono::steady_clock::now();
  for (;;)
  {
    controller.look.pollLutPreviews();
    if (done())
      return true;
    if (std::chrono::steady_clock::now() - t0 > kWait)
      return false;
    std::this_thread::sleep_for(2ms);
  }
}
static bool allSettled()
{
  for (const LutRow &r : state.lut.rows)
    if (!r.thumb && r.error.empty())
      return false;
  return !state.lut.rows.empty();
}
static const LutRow *rowNamed(const std::string &name)
{
  for (const LutRow &r : state.lut.rows)
    if (r.entry.name == name)
      return &r;
  return nullptr;
}
static size_t indexOf(const std::string &name)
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

// ---------------------------------------------------------------- the test
static void testLutPane()
{
  TempDir lib, other;
  lutDirOverride() = lib.root();
  dropLutCache();
  writeText(lutPath(lib.root(), "A invert"), invertCube());
  writeText(lutPath(lib.root(), "B warm"), warmCube());
  writeText(lutPath(lib.root(), "C SLog3 look"), sameCube()); // the name says log
  writeText(lutPath(lib.root(), "D broken"), "LUT_3D_SIZE 2\n0 0 0\n1 1\n");

  // The open picture.
  const auto pic = makePicture(300, 200);
  state.editor.adjust.reset();
  state.editor.adjust.setOriginalSize(300, 200);
  state.editor.original = pic;
  state.editor.source = pic;
  state.editor.previewBase = nullptr;
  state.editor.dragging = false;
  state.ui.activeActivity = kLutsActivity;
  state.lut.loaded = false;

  // ---- the list ----
  controller.look.refreshLuts();
  CHECK(state.lut.loaded && state.lut.rows.size() == 4);
  CHECK(state.lut.rows.size() == 4 && state.lut.rows[0].entry.name == "A invert" && state.lut.rows[1].entry.name == "B warm" &&
        state.lut.rows[2].entry.name == "C SLog3 look" && state.lut.rows[3].entry.name == "D broken");

  // ---- the previews arrive (the pane is open and a picture is open) ----
  CHECK(pump(allSettled));
  const LutRow *a = rowNamed("A invert"), *b = rowNamed("B warm"), *c = rowNamed("C SLog3 look"), *d = rowNamed("D broken");
  CHECK(a && b && c && d);
  if (!(a && b && c && d))
    return;
  CHECK(a->thumb && b->thumb && c->thumb && a->error.empty() && a->entry.size == 3 && b->entry.size == 5);
  CHECK(a->thumb && b->thumb && a->thumb->pixels != b->thumb->pixels);
  CHECK(a->entry.hash == fileHash(a->entry.path) && a->entry.hash != 0);
  CHECK(!d->thumb && !d->error.empty() && d->entry.size == 0 && d->entry.hash == 0); // a bad file is just a bad row
  CHECK(c->warning.size() > 0 && a->warning.empty() && b->warning.empty());
  CHECK(lutRowDetail(indexOf("A invert")) == "3\u00B3 points");
  CHECK(lutRowDetail(indexOf("B warm")) == "5\u00B3 points");
  CHECK(lutRowDetail(indexOf("C SLog3 look")) == "3\u00B3 points  \u2022  may expect camera-log input");
  CHECK(lutRowDetail(indexOf("D broken")).rfind("Can't be read: ", 0) == 0 &&
        lutRowDetail(indexOf("D broken")).find("D broken") == std::string::npos); // the row already names the file
  CHECK(lutRowDetail(99).empty());

  // Nothing changed: no new batch.
  const uint64_t serial0 = state.lut.serial;
  controller.look.pollLutPreviews();
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial0);

  // ---- applying a LUT ----
  CHECK(lutCurrentText() == "No LUT on this picture");
  state.editor.damage->take(); // drop any pending repaint request
  controller.look.applyLutRow(indexOf("B warm"));
  CHECK(state.editor.adjust.lut().name == "B warm" && state.editor.adjust.lut().hash == fileHash(b->entry.path));
  CHECK(state.editor.adjust.get(AdjId::LutAmount) == 100.0f && state.editor.adjust.lutStatus() == LutStatus::Ok);
  CHECK(state.ui.statusMsg == "Applied LUT: B warm" && !state.ui.statusIsError);
  CHECK(state.editor.adjustDirty && state.editor.damage->take().any); // the render and the repaint are asked for
  CHECK(lutCurrentText() == "LUT: B warm");
  CHECK(state.editor.adjust.buildRenderParams().color.lut.any());
  controller.look.pollLutPreviews(); // the LUTs pane's own change does not make the previews stale
  CHECK(state.lut.serial == serial0);

  // The very same LUT again: nothing happens.
  state.editor.adjustDirty = false;
  controller.look.applyLutRow(indexOf("B warm"));
  CHECK(state.ui.statusMsg == "Already using the LUT B warm" && !state.editor.adjustDirty);
  // A broken row can't be applied, and says why.
  controller.look.applyLutRow(indexOf("D broken"));
  CHECK(state.ui.statusIsError && state.ui.statusMsg.rfind("Can't use D broken: ", 0) == 0 &&
        state.editor.adjust.lut().name == "B warm");
  // Out-of-range rows and a busy drag are ignored.
  controller.look.applyLutRow(1000);
  state.editor.dragging = true;
  controller.look.applyLutRow(indexOf("A invert"));
  state.editor.dragging = false;
  CHECK(state.editor.adjust.lut().name == "B warm");

  // Another LUT replaces it, keeping the amount the user had set.
  controller.look.setLutAmount(60.0f); // as the slider does
  controller.look.applyLutRow(indexOf("A invert"));
  CHECK(state.editor.adjust.lut().name == "A invert" && state.editor.adjust.get(AdjId::LutAmount) == 60.0f);
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial0); // still current: the slider and the pick are the pane's own changes

  // ---- an edit made elsewhere makes the previews stale ----
  state.editor.adjust.set(AdjId::Exposure, 15.0f);
  state.editor.dragging = true; // ...but not in the middle of a drag
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial0);
  state.editor.dragging = false;
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial0 + 1);
  const uint64_t pv = state.lut.rows[0].paintVersion;
  CHECK(pump([&]
             { return state.lut.rows[0].paintVersion != pv; })); // the new previews arrive
  const uint64_t serial1 = state.lut.serial;
  // The pane's own change made BEFORE the stale one was handled does not hide it.
  state.editor.adjust.set(AdjId::Contrast, 10.0f); // elsewhere
  controller.look.applyLutRow(indexOf("B warm"));           // the pane
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial1 + 1);
  CHECK(pump(allSettled));

  // A closed pane or no picture: nothing is started.
  state.editor.adjust.set(AdjId::Contrast, 20.0f);
  state.ui.activeActivity = 0;
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial1 + 1);
  state.ui.activeActivity = kLutsActivity;
  const auto keepOriginal = state.editor.original;
  state.editor.original = nullptr;
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial1 + 1);
  state.editor.original = keepOriginal;
  controller.look.pollLutPreviews(); // back: it catches up
  CHECK(state.lut.serial == serial1 + 2);
  CHECK(pump(allSettled));

  // A different picture: the old previews are dropped at once, new ones come.
  const auto pic2 = makePicture(160, 120);
  state.editor.source = pic2;
  state.editor.original = pic2;
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial1 + 3);
  CHECK(!state.lut.rows[0].thumb && !state.lut.rows[1].thumb);
  CHECK(pump(allSettled));
  CHECK(state.lut.rows[0].thumb && state.lut.rows[0].thumb->width <= kFilmThumbW);
  state.editor.source = pic;
  state.editor.original = pic;
  controller.look.pollLutPreviews();
  CHECK(pump(allSettled));

  // ---- removing it ----
  const size_t before = state.editor.adjust.historySize();
  controller.look.removeLut();
  CHECK(state.editor.adjust.lut().empty() && state.editor.adjust.get(AdjId::LutAmount) == 0.0f);
  CHECK(state.ui.statusMsg == "Removed the LUT" && state.editor.adjust.historySize() == before + 1);
  controller.look.removeLut(); // nothing to remove
  CHECK(state.editor.adjust.historySize() == before + 1);
  state.editor.adjust.undo();
  CHECK(state.editor.adjust.lut().name == "B warm" && state.editor.adjust.get(AdjId::LutAmount) == 60.0f);

  // ---- importing ----
  const std::string good = other.path("D import.cube"), bad = other.path("junk.cube"), log = other.path("E SLog3 to 709.cube");
  writeText(good, warmCube(9));
  writeText(bad, "not a cube");
  writeText(log, invertCube(4));
  const uint64_t serial2 = state.lut.serial;
  controller.look.importLutPaths({});
  CHECK(state.lut.rows.size() == 4 && state.lut.serial == serial2); // nothing chosen: nothing happens
  controller.look.importLutPaths({good});
  CHECK(state.lut.rows.size() == 5 && rowNamed("D import") && state.ui.statusMsg == "Imported LUT: D import" && !state.ui.statusIsError);
  CHECK(fs::exists(fsPath(lutPath(lib.root(), "D import"))));
  controller.look.importLutPaths({bad});
  CHECK(state.ui.statusIsError && state.ui.statusMsg.rfind("Couldn't import: ", 0) == 0 && state.lut.rows.size() == 5);
  controller.look.importLutPaths({other.path("Zed.cube"), other.path("Yee.cube")});
  CHECK(state.ui.statusIsError && state.ui.statusMsg.rfind("Couldn't import: ", 0) == 0);
  writeText(other.path("F second.cube"), sameCube(5));
  controller.look.importLutPaths({other.path("F second.cube"), bad});
  CHECK(!state.ui.statusIsError || state.ui.statusMsg.find("skipped") != std::string::npos);
  CHECK(state.ui.statusMsg.find("Imported LUT: F second") == 0 && state.ui.statusMsg.find("1 skipped") != std::string::npos && state.lut.rows.size() == 6);
  controller.look.importLutPaths({log});
  CHECK(state.ui.statusIsError && state.ui.statusMsg == "E SLog3 to 709 may expect camera-log input and look wrong on this picture");
  CHECK(state.lut.rows.size() == 7 && rowNamed("E SLog3 to 709"));
  // The previews of the new list are made (the list changed, so everything is made again).
  CHECK(pump(allSettled));
  CHECK(rowNamed("D import")->thumb && rowNamed("E SLog3 to 709")->warning.size() > 0);
  // Importing the same file again changes nothing in the list.
  const size_t n = state.lut.rows.size();
  controller.look.importLutPaths({good});
  CHECK(state.lut.rows.size() == n && state.ui.statusMsg == "Imported LUT: D import");

  // ---- re-reading an unchanged folder keeps what is known (the pane is opened again) ----
  const uint64_t serial3 = state.lut.serial;
  const auto thumbBefore = rowNamed("B warm")->thumb;
  const uint64_t paintBefore = rowNamed("B warm")->paintVersion;
  controller.look.refreshLuts();
  CHECK(state.lut.rows.size() == n && rowNamed("B warm")->thumb == thumbBefore && rowNamed("B warm")->paintVersion == paintBefore);
  CHECK(rowNamed("B warm")->entry.size == 5 && rowNamed("B warm")->entry.hash != 0);
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial3); // no new batch: nothing changed
  // A file that comes or goes does start one.
  writeText(lutPath(lib.root(), "G late"), sameCube(2));
  controller.look.refreshLuts();
  CHECK(state.lut.rows.size() == n + 1);
  controller.look.pollLutPreviews();
  CHECK(state.lut.serial == serial3 + 1);
  CHECK(pump(allSettled));
  CHECK(deleteLutFile(lutPath(lib.root(), "G late")));
  controller.look.refreshLuts();
  CHECK(state.lut.rows.size() == n && !rowNamed("G late"));
  CHECK(pump(allSettled));

  // ---- a LUT the library doesn't have (or can't read, or that changed) ----
  AdjustmentSet keep = state.editor.adjust;
  state.editor.adjust.setLut(LutRef{"Gone", 7});
  dropLutCache();
  CHECK(currentLutStatus() == LutStatus::Missing);
  CHECK(lutCurrentText() == "LUT \"Gone\" is not in the library, so it has no effect");
  CHECK(noteLutProblem() && state.ui.statusIsError && state.ui.statusMsg.find("is not in the LUT library") != std::string::npos);
  writeText(lutPath(lib.root(), "Gone"), "LUT_3D_SIZE 2\n1 2\n");
  dropLutCache();
  CHECK(currentLutStatus() == LutStatus::Unreadable);
  CHECK(lutCurrentText().find("can't be read") != std::string::npos);
  CHECK(noteLutProblem() && state.ui.statusMsg.find("can't be read") != std::string::npos);
  state.editor.adjust.setLut(LutRef{"A invert", fileHash(lutPath(lib.root(), "A invert")) + 1});
  dropLutCache();
  CHECK(currentLutStatus() == LutStatus::HashChanged);
  CHECK(lutCurrentText() == "LUT: A invert (the file has changed since it was chosen)");
  CHECK(noteLutProblem() && !state.ui.statusIsError && state.ui.statusMsg.find("has changed since it was chosen") != std::string::npos);
  state.editor.adjust.setLut(LutRef{"A invert", 0});
  dropLutCache();
  CHECK(currentLutStatus() == LutStatus::Ok && !noteLutProblem());
  state.editor.adjust.setLut(LutRef{});
  CHECK(!noteLutProblem() && currentLutStatus() == LutStatus::None);

  // ---- clean up ----
  workers().lutPreview.cancel();
  lutDirOverride().clear();
  dropLutCache();
}

int main()
{
  testLutPane();
  workers().lutPreview.shutdown();
  return finish();
}