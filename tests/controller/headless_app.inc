// controller/headless_app.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// headless_app_cases.
//
// Tests the factory itself (tests/app_fixture.hpp), so that every later controller
// case can trust it: an App builds and shuts down with no window, a picture opens
// through the real dialog -> decode worker -> pump road and through the inline
// road, two Apps do not share anything, and every wait has a timeout.

#include <filesystem>
#include <string>

namespace headless_app_cases
{
using fixture::HeadlessApp;

TEST_CASE("headless_app: an App builds with no window and starts empty", "[headless_app]")
{
  HeadlessApp rig;
  CHECK_FALSE(rig.ctl().editor.hasPicture());
  CHECK_FALSE(rig.ctl().library.hasPictures());
  CHECK(rig.dlg->titles.empty()); // building the App asked for no dialog
  CHECK(rig.idle());
  CHECK(rig.settle()); // nothing to wait for: returns at once
}

TEST_CASE("headless_app: open() runs the dialog, the decode worker and the pump", "[headless_app][threaded]")
{
  HeadlessApp rig;
  const std::string path = rig.placePng("a.png", 64, 48);

  REQUIRE(rig.open(path));

  REQUIRE(rig.dlg->titles.size() == 1);
  CHECK(rig.dlg->titles[0] == "Open Images");
  REQUIRE(rig.ctl().editor.hasPicture());
  CHECK(rig.state().editor.chain.original->width == 64);
  CHECK(rig.state().editor.chain.original->height == 48);
  REQUIRE(rig.state().editor.chain.image != nullptr); // the shown picture was built
  CHECK(rig.state().editor.chain.image->width == 64);
  CHECK(rig.ctl().library.hasPictures());
  CHECK(rig.isOpen(path));
  CHECK(rig.idle());
}

TEST_CASE("headless_app: openNow() adopts on the calling thread", "[headless_app]")
{
  HeadlessApp rig;
  const std::string path = rig.placePng("b.png", 40, 30);

  // Decode and adopt by hand to see the state BEFORE any pump has run.
  auto r = runDecodeJob(DecodeJob{path}, WorkerCancel{});
  REQUIRE(r.has_value());
  REQUIRE(r->image != nullptr);
  rig.ctl().editor.adoptDecoded(std::move(*r));
  CHECK(rig.ctl().editor.hasPicture()); // adopted synchronously: no pump needed
  CHECK(rig.state().editor.chain.original->width == 40);

  // And through the helper, on a second App.
  HeadlessApp other;
  REQUIRE(other.openNow(other.placePng("c.png", 20, 10)));
  CHECK(other.state().editor.chain.original->height == 10);
  CHECK(other.dlg->titles.empty()); // no dialog on this road
}

TEST_CASE("headless_app: a file that cannot be decoded says so and leaves the editor empty", "[headless_app][threaded]")
{
  HeadlessApp rig;
  const std::string bad = rig.folder.writeText("broken.png", "this is not a png");

  CHECK_FALSE(rig.open(bad));
  CHECK_FALSE(rig.ctl().editor.hasPicture());
  CHECK(rig.statusIsError());
  CHECK(rig.status().find("Couldn't open") == 0);
  CHECK(rig.idle()); // the failed job is collected, not left outstanding
}

TEST_CASE("headless_app: one picked file is trusted and the decoder reports what is wrong with it",
          "[headless_app][threaded]")
{
  // The extension filter runs only when SEVERAL files are picked (dialogs.inc covers it);
  // a single pick is sent to the decoder, which says why it cannot open it.
  HeadlessApp rig;
  const std::string txt = rig.folder.writeText("notes.txt", "hello");
  CHECK_FALSE(rig.open(txt));
  CHECK_FALSE(rig.ctl().editor.hasPicture());
  CHECK(rig.statusIsError());
  CHECK(rig.status().find("Couldn't open notes.txt") == 0);
}

TEST_CASE("headless_app: two Apps share nothing", "[headless_app][threaded]")
{
  HeadlessApp a, b;
  CHECK(&a.app.workers != &b.app.workers);
  CHECK(&a.state() != &b.state());

  REQUIRE(a.open(a.placePng("x.png", 32, 32)));
  CHECK(a.ctl().editor.hasPicture());
  CHECK_FALSE(b.ctl().editor.hasPicture()); // b never saw it

  REQUIRE(b.open(b.placePng("y.png", 16, 8)));
  CHECK(a.state().editor.chain.original->width == 32);
  CHECK(b.state().editor.chain.original->width == 16);
}

TEST_CASE("headless_app: pumpUntil and settle give up instead of hanging", "[headless_app]")
{
  HeadlessApp rig;
  const auto t0 = std::chrono::steady_clock::now();
  CHECK_FALSE(rig.pumpUntil([] { return false; }, std::chrono::milliseconds(50)));
  const auto took = std::chrono::steady_clock::now() - t0;
  CHECK(took < std::chrono::seconds(5)); // a bounded wait, not the 20 s default

  rig.state().editor.chain.adjustDirty = true; // a recompute that is "pending"...
  // ...with no picture is dropped by the pump, so settle() still returns. The point
  // is that it returns.
  CHECK(rig.settle(std::chrono::milliseconds(2000)));
}

TEST_CASE("headless_app: the Folder is removed with the rig", "[headless_app]")
{
  std::filesystem::path dir;
  {
    HeadlessApp rig;
    const std::string p = rig.placePng("gone.png");
    dir = fsPath(rig.folder.root());
    CHECK(std::filesystem::exists(fsPath(p)));
  }
  CHECK_FALSE(std::filesystem::exists(dir));
}
} // namespace headless_app_cases
