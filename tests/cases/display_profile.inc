// cases/display_profile.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace display_profile_cases.
//
// engine/io/display_profile.hpp: an ICC profile as the monitor's color space (decision D10: matrix / TRC RGB only),
// and the rule that decides which space the screen is shown in (D9: never convert to the monitor if the system
// already does). The profiles come from tests/icc_fixture.hpp, which does not share code with the reader.

#include "engine/io/display_profile.hpp"
#include "icc_fixture.hpp"

#include <fstream>
#include <string>

namespace display_profile_cases
{
using display_profile::OsDisplay;

static color::ColorSpace p3Space() { return color::makeSpace(color::Known::DisplayP3); }

static std::string writeBytes(const app_settings_cases::TempDir &t, const std::string &name,
                              const std::vector<uint8_t> &bytes)
{
  const std::string path = t.path(name);
  std::ofstream f(path, std::ios::binary);
  f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return path;
}

TEST_CASE("display_profile: matrix profiles are display spaces", "[display_profile]")
{
  const auto p3 = display_profile::fromBytes(icc_fixture::displayP3(), "fallback");
  REQUIRE(p3.ok);
  CHECK(color::classify(p3.space) == color::Known::DisplayP3);
  CHECK(p3.problem.empty());

  const auto adobe = display_profile::fromBytes(icc_fixture::adobeRgb(), "fallback");
  REQUIRE(adobe.ok);
  CHECK(color::classify(adobe.space) == color::Known::AdobeRgb);

  // A v4 parametric one, and a gamma-2.2 one with custom primaries (what a calibrated monitor looks like).
  CHECK(display_profile::fromBytes(icc_fixture::srgb(true), "x").ok);
  icc_fixture::Spec custom;
  custom.name = "Calibrated monitor";
  custom.primaries = {{0.675, 0.315}, {0.205, 0.715}, {0.150, 0.045}, icc_fixture::kD65};
  custom.trc = icc_fixture::trcGamma(2.2);
  const auto mon = display_profile::fromBytes(icc_fixture::build(custom), "fallback");
  REQUIRE(mon.ok);
  CHECK(mon.name == "Calibrated monitor");
  CHECK(color::classify(mon.space) == color::Known::Other);
}

TEST_CASE("display_profile: what can't be a display is refused with a reason", "[display_profile]")
{
  const auto gray = display_profile::fromBytes(icc_fixture::gray(2.2), "g");
  CHECK_FALSE(gray.ok);
  CHECK(gray.problem.find("gray") != std::string::npos);

  const auto lut = display_profile::fromBytes(icc_fixture::lutOnly(), "l");
  CHECK_FALSE(lut.ok);
  CHECK(lut.problem.find("lookup") != std::string::npos);

  CHECK_FALSE(display_profile::fromBytes(icc_fixture::cmyk(), "c").ok);

  // Damaged: not a profile at all, empty, truncated.
  CHECK_FALSE(display_profile::fromBytes({}, "e").ok);
  CHECK_FALSE(display_profile::fromBytes(std::vector<uint8_t>(500, 0x41), "junk").ok);
  auto cut = icc_fixture::displayP3();
  cut.resize(cut.size() / 2);
  const auto truncated = display_profile::fromBytes(cut, "t");
  CHECK_FALSE(truncated.ok);
  CHECK_FALSE(truncated.problem.empty());

  // Primaries that do not span a color space can't be converted to, so they are refused too.
  icc_fixture::Spec flat;
  flat.primaries = {{0.640, 0.330}, {0.640, 0.330}, {0.640, 0.330}, icc_fixture::kD65};
  CHECK_FALSE(display_profile::fromBytes(icc_fixture::build(flat), "flat").ok);
}

TEST_CASE("display_profile: a matrix profile that also carries tables is read by its matrix", "[display_profile]")
{
  icc_fixture::Spec both;
  both.primaries = icc_fixture::kDisplayP3;
  both.lutTag = true;
  const auto r = display_profile::fromBytes(icc_fixture::build(both), "both");
  REQUIRE(r.ok);
  CHECK(color::classify(r.space) == color::Known::DisplayP3);
}

TEST_CASE("display_profile: from a file", "[display_profile]")
{
  app_settings_cases::TempDir t;
  const std::string good = writeBytes(t, "p3.icc", icc_fixture::displayP3());
  const auto r = display_profile::fromFile(good);
  REQUIRE(r.ok);
  CHECK(color::classify(r.space) == color::Known::DisplayP3);
  CHECK_FALSE(r.name.empty());

  const auto missing = display_profile::fromFile(t.path("nope.icc"));
  CHECK_FALSE(missing.ok);
  CHECK(missing.problem == "can't read the file");

  // A file with no profile description is named after the file.
  icc_fixture::Spec unnamed;
  unnamed.name = "";
  const std::string anon = writeBytes(t, "monitor.icc", icc_fixture::build(unnamed));
  const auto a = display_profile::fromFile(anon);
  if (a.ok)
    CHECK_FALSE(a.name.empty());

  CHECK_FALSE(display_profile::fromFile(writeBytes(t, "gray.icc", icc_fixture::gray(2.2))).ok);
}

TEST_CASE("display_profile: resolve: sRGB and a profile file", "[display_profile]")
{
  const OsDisplay none;
  auto r = display_profile::resolve(DisplaySource::Srgb, "ignored.icc", none);
  CHECK(r.name == "sRGB");
  CHECK(r.note.empty());
  CHECK_FALSE(r.problem);
  CHECK(cms::build(r.space, color::srgbSpace()).identity);

  app_settings_cases::TempDir t;
  const std::string good = writeBytes(t, "p3.icc", icc_fixture::displayP3());
  r = display_profile::resolve(DisplaySource::File, good, none);
  CHECK(color::classify(r.space) == color::Known::DisplayP3);
  CHECK(r.note.empty());
  CHECK_FALSE(r.problem);

  // A profile that can't be used falls back to sRGB and says why (D10): never a silent wrong color.
  r = display_profile::resolve(DisplaySource::File, writeBytes(t, "gray.icc", icc_fixture::gray(2.2)), none);
  CHECK(r.name == "sRGB");
  CHECK(r.problem);
  CHECK(r.note.find("gray.icc") == 0);
  CHECK(r.note.find("Using sRGB") != std::string::npos);
  r = display_profile::resolve(DisplaySource::File, t.path("gone.icc"), none);
  CHECK(r.problem);
  CHECK(cms::build(r.space, color::srgbSpace()).identity);
}

TEST_CASE("display_profile: resolve: Automatic never converts to a monitor the system already corrects (D9)",
          "[display_profile]")
{
  OsDisplay os;

  // Nothing reported (a platform that can't say, a failed query): sRGB, and quiet about it. Automatic is the
  // default (D12), so this is what every start on such a platform looks like.
  auto r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK(r.name == "sRGB");
  CHECK(r.note.empty());
  CHECK_FALSE(r.problem);

  // The system reports a wide-gamut monitor but is converting this window itself: sRGB, or colors are corrected twice.
  os.available = true;
  os.space = p3Space();
  os.name = "Studio display";
  os.managedByOs = true;
  r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK(r.name == "sRGB");
  CHECK(cms::build(r.space, color::srgbSpace()).identity);
  CHECK(r.note.find("already color-manages") != std::string::npos);
  CHECK_FALSE(r.problem); // an explanation, not a failure

  // The system leaves the window alone: the monitor's own space, by name.
  os.managedByOs = false;
  r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK(r.name == "Studio display");
  CHECK(color::classify(r.space) == color::Known::DisplayP3);
  CHECK(r.note.empty());

  os.name.clear();
  CHECK(display_profile::resolve(DisplaySource::Auto, "", os).name == "System profile");

  // A reported space that can't be converted to (gray) is a failure, and sRGB is used.
  os.space = color::ColorSpace{};
  os.space.gray = true;
  r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK(r.name == "sRGB");
  CHECK(r.problem);

  // The OS report is irrelevant to the other sources.
  os.space = p3Space();
  CHECK(display_profile::resolve(DisplaySource::Srgb, "", os).name == "sRGB");
}

TEST_CASE("display_profile: fromQuery turns a platform's raw answer into a report", "[display_profile]")
{
  app_settings_cases::TempDir t;
  display_profile::Query q;

  // The platform could not answer: nothing to say.
  auto o = display_profile::fromQuery(q);
  CHECK_FALSE(o.available);

  // The system manages the window itself: that is all that matters, and the profile is not even read (D9).
  q.ok = true;
  q.managedByOs = true;
  q.profilePath = t.path("does-not-exist.icc");
  o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK(o.managedByOs);
  CHECK(o.problem.empty());

  // No profile set is sRGB, by the platforms' own convention.
  q.managedByOs = false;
  q.profilePath.clear();
  o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK_FALSE(o.managedByOs);
  CHECK(o.name == "sRGB");
  CHECK(cms::build(o.space, color::srgbSpace()).identity);

  // A usable profile file.
  q.profilePath = writeBytes(t, "monitor.icc", icc_fixture::displayP3());
  o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK(o.problem.empty());
  CHECK(color::classify(o.space) == color::Known::DisplayP3);
  CHECK_FALSE(o.name.empty());

  // One that is set but can't be used is reported with the reason, not hidden (D10).
  q.profilePath = writeBytes(t, "lut.icc", icc_fixture::lutOnly());
  o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK_FALSE(o.problem.empty());
  q.profilePath = t.path("gone.icc");
  o = display_profile::fromQuery(q);
  CHECK(o.problem == "can't read the file");
  CHECK(o.name == "gone.icc");
}

TEST_CASE("display_profile: Automatic with an unusable system profile says why and uses sRGB", "[display_profile]")
{
  OsDisplay os;
  os.available = true;
  os.name = "Office monitor.icm";
  os.problem = "it holds only lookup tables, which are not supported";
  auto r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK(r.name == "sRGB");
  CHECK(r.problem);
  CHECK(r.note.find("Office monitor.icm") == 0);
  CHECK(r.note.find("lookup tables") != std::string::npos);
  CHECK(cms::build(r.space, color::srgbSpace()).identity);

  // Managed by the OS still wins: the profile is irrelevant, and it is not a failure.
  os.managedByOs = true;
  r = display_profile::resolve(DisplaySource::Auto, "", os);
  CHECK_FALSE(r.problem);
  CHECK(r.note.find("already color-manages") != std::string::npos);
}

// A monitor as the Wayland color-management protocol describes it: chromaticities and a transfer function.
static display_profile::Parametric parametricOf(const color::Primaries &p, display_profile::Parametric::Tf tf,
                                                double gamma = 0)
{
  display_profile::Parametric d;
  d.present = true;
  const double v[8] = {p.r.x, p.r.y, p.g.x, p.g.y, p.b.x, p.b.y, p.white.x, p.white.y};
  for (int i = 0; i < 8; ++i)
    d.xy[i] = v[i];
  d.tf = tf;
  d.gamma = gamma;
  return d;
}

TEST_CASE("display_profile: a monitor described by numbers is a display space", "[display_profile]")
{
  using Tf = display_profile::Parametric::Tf;
  display_profile::Query q;
  q.ok = true;

  // Wide-gamut primaries with the sRGB curve: what a P3 monitor looks like to a compositor.
  q.parametric = parametricOf(color::kDisplayP3Primaries, Tf::Srgb);
  auto o = display_profile::fromQuery(q);
  REQUIRE(o.available);
  CHECK_FALSE(o.managedByOs);
  CHECK(o.problem.empty());
  CHECK(o.name == "Display P3");
  CHECK(color::classify(o.space) == color::Known::DisplayP3);

  // sRGB primaries with a 2.2 power curve: close to sRGB, but not the same curve, and it says which.
  q.parametric = parametricOf(color::kSrgbPrimaries, Tf::Gamma, 2.2);
  o = display_profile::fromQuery(q);
  REQUIRE(o.available);
  CHECK(o.name == "sRGB, gamma 2.2");
  CHECK(o.problem.empty());
  CHECK_FALSE(cms::build(color::srgbSpace(), o.space).identity); // 2.2 is not the sRGB curve in the shadows
  CHECK(color::classifyPrimaries(o.space.toXyz) == color::Known::Srgb);

  // Custom primaries (a calibrated panel): usable, named as custom.
  color::Primaries panel{{0.675, 0.315}, {0.205, 0.715}, {0.150, 0.045}, color::kD65};
  q.parametric = parametricOf(panel, Tf::Gamma, 2.4);
  o = display_profile::fromQuery(q);
  CHECK(o.problem.empty());
  CHECK(o.name == "custom, gamma 2.4");

  // A curve this program does not render in is an HDR (or log) output: left to the compositor, not a failure.
  for (Tf bad : {Tf::Unsupported, Tf::None})
  {
    q.parametric = parametricOf(color::kRec2020Primaries, bad);
    o = display_profile::fromQuery(q);
    CHECK(o.available);
    CHECK(o.managedByOs);
    CHECK(o.problem.empty());
  }
}

TEST_CASE("display_profile: numbers that can't make a display space are reported, not guessed", "[display_profile]")
{
  using Tf = display_profile::Parametric::Tf;
  display_profile::Query q;
  q.ok = true;

  q.parametric = parametricOf(color::kSrgbPrimaries, Tf::Srgb);
  q.parametric.xy[3] = 0.0; // a chromaticity of zero
  auto o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK_FALSE(o.problem.empty());
  CHECK(cms::build(color::srgbSpace(), o.space).identity); // untouched: sRGB

  for (double g : {0.0, 0.2, 7.0, -2.2})
  {
    q.parametric = parametricOf(color::kSrgbPrimaries, Tf::Gamma, g);
    CHECK_FALSE(display_profile::fromQuery(q).problem.empty());
  }

  // Three identical primaries span nothing: no conversion can be built.
  color::Primaries flat{{0.64, 0.33}, {0.64, 0.33}, {0.64, 0.33}, color::kD65};
  q.parametric = parametricOf(flat, Tf::Srgb);
  o = display_profile::fromQuery(q);
  CHECK_FALSE(o.problem.empty());
}

TEST_CASE("display_profile: a profile handed over as bytes, and what wins when there are several", "[display_profile]")
{
  using Tf = display_profile::Parametric::Tf;
  display_profile::Query q;
  q.ok = true;

  q.icc = icc_fixture::displayP3();
  auto o = display_profile::fromQuery(q);
  REQUIRE(o.available);
  CHECK(o.problem.empty());
  CHECK(color::classify(o.space) == color::Known::DisplayP3);

  q.icc = icc_fixture::lutOnly();
  o = display_profile::fromQuery(q);
  CHECK(o.available);
  CHECK_FALSE(o.problem.empty());
  q.icc = std::vector<uint8_t>(300, 0x41); // not a profile
  CHECK_FALSE(display_profile::fromQuery(q).problem.empty());

  // Bytes beat numbers beat a file path; and a managed window needs none of them.
  q.icc = icc_fixture::displayP3();
  q.parametric = parametricOf(color::kAdobeRgbPrimaries, Tf::Srgb);
  q.profilePath = "gone.icc";
  CHECK(color::classify(display_profile::fromQuery(q).space) == color::Known::DisplayP3);
  q.icc.clear();
  CHECK(color::classifyPrimaries(display_profile::fromQuery(q).space.toXyz) == color::Known::AdobeRgb);
  q.parametric = {};
  CHECK(display_profile::fromQuery(q).problem == "can't read the file");
  q.icc = icc_fixture::displayP3();
  q.managedByOs = true;
  o = display_profile::fromQuery(q);
  CHECK(o.managedByOs);
  CHECK(o.problem.empty());

  // Two queries are the same only when everything in them is (the watcher's cache depends on it).
  display_profile::Query a, b;
  a.ok = b.ok = true;
  a.icc = b.icc = icc_fixture::displayP3();
  CHECK(a == b);
  b.icc.back() ^= 1;
  CHECK_FALSE(a == b);
  b = a;
  b.parametric = parametricOf(color::kSrgbPrimaries, Tf::Srgb);
  CHECK_FALSE(a == b);
}
} // namespace display_profile_cases
