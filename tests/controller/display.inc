// controller/display.inc - included from controller_test.cpp. The display's color space
// (DisplayController): the choice, what follows a change (the re-render, the thumbnails, the status line), what is
// refused, and the settings file. Nothing here touches the person's own settings: a test names a file in its folder.

#include "icc_fixture.hpp"
#include "engine/io/app_settings.hpp"
#include "app/platform/monitor_profile.hpp"
#include "app/services/os_display.hpp"

namespace display_controller_cases
{
using fixture::HeadlessApp;

bool has(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

std::string placeIcc(HeadlessApp &r, const std::string &name, const std::vector<uint8_t> &bytes)
{
  return r.folder.write(name, bytes);
}

TEST_CASE("display: sRGB is the default and asking for it again changes nothing", "[display_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png")));
  EditorState &e = r.state().editor;
  const uint64_t version = e.display.targetVersion;
  const auto image = e.chain.image;

  CHECK(e.display.source == DisplaySource::Srgb);
  CHECK(r.ctl().display.targetName() == "sRGB");
  CHECK_FALSE(r.ctl().display.autoAvailable()); // nothing reports a system profile yet

  r.ctl().display.setSource(DisplaySource::Srgb);
  CHECK(e.display.targetVersion == version);
  CHECK_FALSE(e.chain.adjustDirty);

  // "File" with no file picked has nothing to return to.
  r.ctl().display.setSource(DisplaySource::File);
  CHECK(e.display.source == DisplaySource::Srgb);
  CHECK(e.display.targetVersion == version);
  CHECK(e.chain.image == image);
}

TEST_CASE("display: a profile file changes the target, re-renders, and going back restores the picture",
          "[display_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 48, 32)));
  EditorState &e = r.state().editor;
  const uint64_t version = e.display.targetVersion;
  const auto before = e.chain.image->pixels; // sRGB picture on an sRGB display: the file's own numbers
  CHECK(before == narrowImage(*e.chain.source).pixels);

  REQUIRE(r.ctl().display.useProfileFile(placeIcc(r, "p3.icc", icc_fixture::displayP3())));
  CHECK(e.display.source == DisplaySource::File);
  CHECK(e.display.targetVersion == version + 1);
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(e.chain.adjustDirty); // a re-render is wanted, through the normal path
  REQUIRE(r.settle());

  // The same sRGB numbers on a P3 monitor are different numbers to send it: the picture was converted.
  CHECK_FALSE(e.chain.image->pixels == before);
  CHECK_FALSE(displayTransformOf(e)->identity);
  CHECK(has(r.status(), "Display profile:")); // said again after the re-render cleared the line
  CHECK_FALSE(r.statusIsError());

  // Back to sRGB: bit-exact the original picture again (identity transform, D3).
  r.ctl().display.setSource(DisplaySource::Srgb);
  REQUIRE(r.settle());
  CHECK(e.display.targetVersion == version + 2);
  CHECK(e.chain.image->pixels == before);
  CHECK(displayTransformOf(e)->identity);

  // The profile file is remembered for this session: "file" returns to it.
  r.ctl().display.setSource(DisplaySource::File);
  REQUIRE(r.settle());
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK_FALSE(e.chain.image->pixels == before);
  REQUIRE(r.settle());
}

TEST_CASE("display: a profile that can't be a display is refused and nothing changes (D10)", "[display_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png")));
  EditorState &e = r.state().editor;
  REQUIRE(r.ctl().display.useProfileFile(placeIcc(r, "p3.icc", icc_fixture::displayP3())));
  REQUIRE(r.settle());
  const uint64_t version = e.display.targetVersion;
  const auto image = e.chain.image;

  CHECK_FALSE(r.ctl().display.useProfileFile(placeIcc(r, "gray.icc", icc_fixture::gray(2.2))));
  CHECK(r.statusIsError());
  CHECK(has(r.status(), "gray.icc"));
  CHECK(has(r.status(), "gray"));

  CHECK_FALSE(r.ctl().display.useProfileFile(placeIcc(r, "lut.icc", icc_fixture::lutOnly())));
  CHECK_FALSE(r.ctl().display.useProfileFile(r.folder.path("missing.icc")));
  CHECK_FALSE(r.ctl().display.useProfileFile(r.folder.writeText("notes.icc", "not a profile")));

  // The P3 monitor is still what is used, and the picture was not re-rendered.
  CHECK(e.display.source == DisplaySource::File);
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(e.display.targetVersion == version);
  CHECK_FALSE(e.chain.adjustDirty);
  CHECK(e.chain.image == image);
}

TEST_CASE("display: Profile file... asks the dialog, and cancelling changes nothing", "[display_controller]")
{
  HeadlessApp r;
  EditorState &e = r.state().editor;

  r.dlg->openFilesAnswer = {};
  r.ctl().display.chooseProfileFile(); // cancel
  CHECK(e.display.source == DisplaySource::Srgb);

  r.dlg->openFilesAnswer = {placeIcc(r, "p3.icc", icc_fixture::displayP3())};
  r.ctl().display.chooseProfileFile();
  CHECK(r.dlg->titles.back() == "Display profile");
  CHECK(e.display.source == DisplaySource::File);
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(r.status() == "Display profile: " + r.ctl().display.targetName()); // no picture open: said at once
}

TEST_CASE("display: Automatic follows what the platform reports, and never double-converts", "[display_controller]")
{
  HeadlessApp r;
  EditorState &e = r.state().editor;
  display_profile::OsDisplay os;
  os.available = true;
  os.space = color::makeSpace(color::Known::DisplayP3);
  os.name = "Studio display";

  // Reporting alone changes nothing while the choice is sRGB; the pane may now offer Automatic.
  r.ctl().display.setOsDisplay(os);
  CHECK(r.ctl().display.autoAvailable());
  CHECK(color::classify(e.display.target) == color::Known::Srgb);

  r.ctl().display.setSource(DisplaySource::Auto);
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(r.ctl().display.targetName() == "Studio display");
  const uint64_t version = e.display.targetVersion;

  // The system takes over color management (a window moved to a managed monitor): sRGB again, with the reason.
  os.managedByOs = true;
  r.ctl().display.setOsDisplay(os);
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
  CHECK(e.display.targetVersion == version + 1);
  CHECK(has(r.status(), "already color-manages"));
  CHECK_FALSE(r.statusIsError());

  // The same report again is not a change: no new version, nothing re-rendered.
  r.ctl().display.setOsDisplay(os);
  CHECK(e.display.targetVersion == version + 1);
}

TEST_CASE("display: the thumbnails of the other pictures are made again in the new colors", "[display_controller][threaded]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png", 48, 32), b = r.placePng("b.png", 48, 32);
  r.dlg->openFilesAnswer = {a, b};
  r.ctl().library.openImages();
  REQUIRE(r.pumpUntil([&] { return !r.app.workers.decode.outstanding(); }));
  REQUIRE(r.settle());

  auto &film = r.state().library.film; // the strip
  const auto thumbOf = [&](const std::string &name) -> std::shared_ptr<const CanvasImage> {
    for (const auto &f : film.files)
      if (baseName(f.path) == name)
        return f.thumb;
    return nullptr;
  };
  const auto wait = [&](const std::function<bool()> &done) {
    return r.pumpUntil([&] {
      r.ctl().library.collectThumbJobs();
      return done();
    });
  };
  REQUIRE(wait([&] { return thumbOf("b.png") != nullptr; }));
  const auto plain = thumbOf("b.png")->pixels;

  REQUIRE(r.ctl().display.useProfileFile(placeIcc(r, "p3.icc", icc_fixture::displayP3())));
  CHECK(thumbOf("b.png") == nullptr); // dropped at once: it showed the old colors
  REQUIRE(wait([&] { return thumbOf("b.png") != nullptr; }));
  CHECK_FALSE(thumbOf("b.png")->pixels == plain); // ...and came back converted

  // And back: the original thumbnail, exactly.
  r.ctl().display.setSource(DisplaySource::Srgb);
  REQUIRE(wait([&] { return thumbOf("b.png") != nullptr && thumbOf("b.png")->pixels == plain; }));
  REQUIRE(r.settle());
}

TEST_CASE("display: choices are saved in the settings file and read back at startup", "[display_controller]")
{
  HeadlessApp r;
  const std::string settings = r.folder.path("cfg/settings.json");
  const std::string p3 = placeIcc(r, "p3.icc", icc_fixture::displayP3());

  // Until a file is named nothing is written.
  r.ctl().display.useProfileFile(p3);
  CHECK_FALSE(r.folder.exists("cfg/settings.json"));
  r.ctl().display.setSource(DisplaySource::Srgb);

  r.ctl().display.useSettingsFile(settings);
  REQUIRE(r.ctl().display.useProfileFile(p3));
  REQUIRE(r.folder.exists("cfg/settings.json"));
  AppSettings s;
  std::string err;
  REQUIRE(loadAppSettings(settings, &s, &err));
  CHECK(s.displaySource == DisplaySource::File);
  CHECK(s.displayProfile == p3);

  // A second program run: no picture is open yet, and it starts in the saved colors.
  {
    HeadlessApp next;
    next.ctl().display.useSettingsFile(settings);
    next.ctl().display.loadSettings();
    CHECK(next.state().editor.display.source == DisplaySource::File);
    CHECK(color::classify(next.state().editor.display.target) == color::Known::DisplayP3);
    CHECK(next.status().empty()); // a good profile at startup is not worth a message
  }

  // Back to sRGB is saved too.
  r.ctl().display.setSource(DisplaySource::Srgb);
  REQUIRE(loadAppSettings(settings, &s, &err));
  CHECK(s.displaySource == DisplaySource::Srgb);
}

TEST_CASE("display: a saved profile that has gone missing says so at startup and uses sRGB", "[display_controller]")
{
  HeadlessApp r;
  const std::string settings = r.folder.path("settings.json");
  AppSettings s;
  s.displaySource = DisplaySource::File;
  s.displayProfile = r.folder.path("unplugged-usb/monitor.icc");
  std::string err;
  REQUIRE(saveAppSettings(settings, s, &err));

  r.ctl().display.useSettingsFile(settings);
  r.ctl().display.loadSettings();
  CHECK(color::classify(r.state().editor.display.target) == color::Known::Srgb);
  CHECK(r.statusIsError());
  CHECK(has(r.status(), "monitor.icc"));
  // The choice is kept, so plugging the drive back in and restarting works; the file is not rewritten.
  CHECK(r.state().editor.display.source == DisplaySource::File);
  AppSettings again;
  REQUIRE(loadAppSettings(settings, &again, &err));
  CHECK(again.displayProfile == s.displayProfile);
}

TEST_CASE("display: a missing or damaged settings file is the default", "[display_controller]")
{
  HeadlessApp r;
  r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
  r.ctl().display.loadSettings(); // no file: the default is Automatic (D12), which with nothing to ask is sRGB
  CHECK(r.state().editor.display.source == DisplaySource::Auto);
  CHECK(color::classify(r.state().editor.display.target) == color::Known::Srgb);
  CHECK(r.status().empty());

  r.folder.writeText("settings.json", "{ this is not json");
  r.ctl().display.loadSettings();
  CHECK(r.state().editor.display.source == DisplaySource::Auto);
  CHECK(r.statusIsError());
  CHECK(has(r.status(), "display settings"));
  CHECK(has(r.status(), "defaults"));
}

TEST_CASE("display: a fresh start uses the system's monitor profile, and says nothing unless something is wrong (D12)",
          "[display_controller]")
{
  display_profile::OsDisplay os;
  os.available = true;
  os.space = color::makeSpace(color::Known::DisplayP3);
  os.name = "Studio display";

  {
    // No settings file yet, the system reports a wide-gamut monitor: Automatic, in its colors, quietly.
    HeadlessApp r;
    r.ctl().display.setOsDisplay(os);
    r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
    r.ctl().display.loadSettings();
    CHECK(r.state().editor.display.source == DisplaySource::Auto);
    CHECK(color::classify(r.state().editor.display.target) == color::Known::DisplayP3);
    CHECK(r.ctl().display.targetName() == "Studio display");
    CHECK(r.status().empty());
    CHECK_FALSE(r.folder.exists("settings.json")); // a default is not written back: only the person's clicks save
  }
  {
    // The system manages the window itself: sRGB, and no explanation at every start (it is still in the pane).
    HeadlessApp r;
    display_profile::OsDisplay managed = os;
    managed.managedByOs = true;
    r.ctl().display.setOsDisplay(managed);
    r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
    r.ctl().display.loadSettings();
    CHECK(color::classify(r.state().editor.display.target) == color::Known::Srgb);
    CHECK(r.status().empty());
    CHECK(has(r.ctl().display.targetNote(), "already color-manages"));
  }
  {
    // The system's profile is unusable: that IS worth saying at start.
    HeadlessApp r;
    display_profile::OsDisplay bad = os;
    bad.problem = "it holds only lookup tables, which are not supported";
    r.ctl().display.setOsDisplay(bad);
    r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
    r.ctl().display.loadSettings();
    CHECK(color::classify(r.state().editor.display.target) == color::Known::Srgb);
    CHECK(r.statusIsError());
    CHECK(has(r.status(), "lookup tables"));
  }
  {
    // An explicit sRGB choice is respected over what the system says.
    HeadlessApp r;
    r.ctl().display.setOsDisplay(os);
    AppSettings s;
    s.displaySource = DisplaySource::Srgb;
    std::string err;
    REQUIRE(saveAppSettings(r.folder.path("settings.json"), s, &err));
    r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
    r.ctl().display.loadSettings();
    CHECK(color::classify(r.state().editor.display.target) == color::Known::Srgb);
  }
}

// A platform that answers from a script: what the monitor is, as the raw Query, and how often it was asked.
struct FakePlatform
{
  display_profile::Query answer;
  int asked = 0;
  std::string lastMonitor;
  OsDisplayWatcher::QueryFn fn()
  {
    return [this](const std::string &monitor) {
      ++asked;
      lastMonitor = monitor;
      return answer;
    };
  }
};

TEST_CASE("display: the watcher asks every time but reads the profile only when something differs", "[display_controller]")
{
  HeadlessApp r;
  const std::string icc = placeIcc(r, "monitor.icc", icc_fixture::displayP3());
  FakePlatform plat;
  plat.answer = {true, false, icc};
  OsDisplayWatcher w(plat.fn());

  const auto &first = w.refresh("\\\\.\\DISPLAY1");
  CHECK(first.available);
  CHECK(color::classify(first.space) == color::Known::DisplayP3);
  CHECK(plat.lastMonitor == "\\\\.\\DISPLAY1");
  CHECK(w.reads() == 1);

  // The same answer (a window move within one monitor, a re-activation): one platform call, nothing re-parsed.
  w.refresh("\\\\.\\DISPLAY1");
  w.refresh("\\\\.\\DISPLAY1");
  CHECK(plat.asked == 3);
  CHECK(w.reads() == 1);

  // Another monitor, a changed answer, or the same file re-calibrated in place: read again.
  w.refresh("\\\\.\\DISPLAY2");
  CHECK(w.reads() == 2);
  plat.answer.managedByOs = true;
  CHECK(w.refresh("\\\\.\\DISPLAY2").managedByOs);
  CHECK(w.reads() == 3);
  plat.answer.managedByOs = false;
  w.refresh("\\\\.\\DISPLAY2");
  CHECK(w.reads() == 4);
  placeIcc(r, "monitor.icc", icc_fixture::displayP3(true)); // other bytes: other size
  w.refresh("\\\\.\\DISPLAY2");
  CHECK(w.reads() == 5);

  // A platform with nothing to ask.
  OsDisplayWatcher none(nullptr);
  CHECK_FALSE(none.refresh("x").available);
}

TEST_CASE("display: Automatic follows the platform from query to screen, and the same report is no news",
          "[display_controller]")
{
  HeadlessApp r;
  EditorState &e = r.state().editor;
  FakePlatform plat;
  plat.answer = {true, false, placeIcc(r, "monitor.icc", icc_fixture::displayP3())};
  OsDisplayWatcher w(plat.fn());
  const auto refresh = [&] { r.ctl().display.setOsDisplay(w.refresh("\\\\.\\DISPLAY1")); };

  // A saved choice of Automatic, loaded when the first report has already arrived (the order main() uses).
  refresh();
  AppSettings s;
  s.displaySource = DisplaySource::Auto;
  std::string err;
  REQUIRE(saveAppSettings(r.folder.path("settings.json"), s, &err));
  r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
  r.ctl().display.loadSettings();
  CHECK(e.display.source == DisplaySource::Auto);
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(r.status().empty()); // nothing to announce at startup

  // The window is dragged around inside the same monitor: no new version, no message.
  const uint64_t version = e.display.targetVersion;
  refresh();
  refresh();
  CHECK(e.display.targetVersion == version);
  CHECK(r.status().empty());

  // The window lands on a monitor the system color-manages: sRGB, and the person is told why.
  plat.answer = {true, true, ""};
  refresh();
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
  CHECK(e.display.targetVersion == version + 1);
  CHECK(has(r.status(), "already color-manages"));

  // A monitor with no profile set is sRGB: nothing to change, and the status says so plainly.
  plat.answer = {true, false, ""};
  refresh();
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
  CHECK(e.display.targetVersion == version + 1);
  CHECK(has(r.status(), "Display profile: sRGB"));

  // The platform fails: sRGB, quietly (nothing to go by is not a problem); the choice (Automatic) is kept.
  plat.answer = {};
  refresh();
  CHECK(e.display.source == DisplaySource::Auto);
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
  CHECK_FALSE(r.statusIsError());

  // The saved choice was never rewritten by any of that: only the person's own clicks save.
  AppSettings back;
  REQUIRE(loadAppSettings(r.folder.path("settings.json"), &back, &err));
  CHECK(back.displaySource == DisplaySource::Auto);
}

// ---- The Wayland half: the compositor's description of the monitor (LiteUI::monitorColor) ----

static MonitorColor monitorColorOf(const color::Primaries &p, MonitorColor::Transfer tf, double power = 0)
{
  MonitorColor c;
  c.known = true;
  c.hasPrimaries = true;
  const double v[8] = {p.r.x, p.r.y, p.g.x, p.g.y, p.b.x, p.b.y, p.white.x, p.white.y};
  for (int i = 0; i < 8; ++i)
    c.primaries[i] = v[i];
  c.transfer = tf;
  c.power = power;
  return c;
}

TEST_CASE("display: the compositor's monitor description becomes a raw query", "[display_controller]")
{
  using T = MonitorColor::Transfer;
  using Tf = display_profile::Parametric::Tf;

  // No protocol, or no answer yet: nothing to say.
  CHECK_FALSE(queryFromMonitorColor(MonitorColor{}).ok);
  MonitorColor empty;
  empty.known = true; // an answer with neither a profile nor primaries says nothing usable
  CHECK_FALSE(queryFromMonitorColor(empty).ok);

  auto q = queryFromMonitorColor(monitorColorOf(color::kDisplayP3Primaries, T::Srgb));
  REQUIRE(q.ok);
  CHECK(q.parametric.present);
  CHECK(q.parametric.tf == Tf::Srgb);
  CHECK(q.parametric.xy[0] == Catch::Approx(0.680));
  CHECK(q.parametric.xy[6] == Catch::Approx(color::kD65.x));
  CHECK_FALSE(q.managedByOs);
  CHECK(q.icc.empty());

  q = queryFromMonitorColor(monitorColorOf(color::kSrgbPrimaries, T::Gamma22));
  CHECK(q.parametric.tf == Tf::Gamma);
  CHECK(q.parametric.gamma == Catch::Approx(2.2));
  q = queryFromMonitorColor(monitorColorOf(color::kSrgbPrimaries, T::Gamma28));
  CHECK(q.parametric.gamma == Catch::Approx(2.8));
  q = queryFromMonitorColor(monitorColorOf(color::kSrgbPrimaries, T::Bt1886));
  CHECK(q.parametric.gamma == Catch::Approx(2.4));
  q = queryFromMonitorColor(monitorColorOf(color::kSrgbPrimaries, T::Power, 2.35));
  CHECK(q.parametric.tf == Tf::Gamma);
  CHECK(q.parametric.gamma == Catch::Approx(2.35));

  // PQ / HLG / linear / not given: an HDR output, left to the compositor.
  for (T bad : {T::Other, T::Unknown})
    CHECK(queryFromMonitorColor(monitorColorOf(color::kRec2020Primaries, bad)).parametric.tf == Tf::Unsupported);

  // A profile the compositor hands over is carried as it is.
  MonitorColor withIcc;
  withIcc.known = true;
  withIcc.icc = icc_fixture::displayP3();
  q = queryFromMonitorColor(withIcc);
  REQUIRE(q.ok);
  CHECK(q.icc == withIcc.icc);
  CHECK_FALSE(q.parametric.present);
}

TEST_CASE("display: a compositor's description drives Automatic, and the window system is told what the pictures are in",
          "[display_controller]")
{
  using T = MonitorColor::Transfer;
  HeadlessApp r;
  EditorState &e = r.state().editor;
  std::vector<bool> told; // every call of the content-color handler: "the pictures are in the system's own space"
  r.ctl().display.setContentColorHandler([&](bool follows) { told.push_back(follows); });

  MonitorColor now = monitorColorOf(color::kDisplayP3Primaries, T::Srgb);
  OsDisplayWatcher w([&](const std::string &) { return queryFromMonitorColor(now); });
  const auto refresh = [&] { r.ctl().display.setOsDisplay(w.refresh("")); };

  // Startup order (main): the report, then the settings (a fresh install: Automatic).
  refresh();
  r.ctl().display.useSettingsFile(r.folder.path("settings.json"));
  r.ctl().display.loadSettings();
  CHECK(color::classify(e.display.target) == color::Known::DisplayP3);
  CHECK(r.ctl().display.targetName() == "Display P3");
  REQUIRE_FALSE(told.empty());
  CHECK(told.back()); // the content is in the monitor's space: declare it, or the compositor converts it again

  // The picture moves to a monitor that is HDR: untagged sRGB is what a compositor maps best, so it is not ours.
  now = monitorColorOf(color::kRec2020Primaries, T::Other);
  refresh();
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
  CHECK_FALSE(told.back());

  // And to a plain sRGB-ish monitor.
  now = monitorColorOf(color::kSrgbPrimaries, T::Gamma22);
  refresh();
  CHECK(r.ctl().display.targetName() == "sRGB, gamma 2.2");
  CHECK(told.back());

  // Choosing sRGB, or a profile file, is not the system's report: the window is declared as nothing in particular.
  r.ctl().display.setSource(DisplaySource::Srgb);
  CHECK_FALSE(told.back());
  r.ctl().display.setSource(DisplaySource::Auto);
  CHECK(told.back());
  REQUIRE(r.ctl().display.useProfileFile(placeIcc(r, "p3.icc", icc_fixture::displayP3())));
  CHECK_FALSE(told.back());

  // The compositor stops answering: sRGB, and nothing is claimed.
  r.ctl().display.setSource(DisplaySource::Auto);
  now = MonitorColor{};
  refresh();
  CHECK_FALSE(told.back());
  CHECK(color::classify(e.display.target) == color::Known::Srgb);
}
} // namespace display_controller_cases
