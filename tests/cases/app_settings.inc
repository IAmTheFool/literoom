// cases/app_settings.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace app_settings_cases.
//
// engine/io/app_settings.hpp: the editor's own settings file.
// Forgiving to read (missing / unknown = sRGB), strict only about a file that is there and unusable.

#include "engine/io/app_settings.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace app_settings_cases
{
// A throw-away folder under the system temp directory, removed on destruction.
struct TempDir
{
  std::filesystem::path dir;
  TempDir()
  {
    dir = std::filesystem::temp_directory_path() /
          ("literoom_settings_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(dir);
  }
  ~TempDir()
  {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::string path(const std::string &name) const { return (dir / name).string(); }
};

static void writeText(const std::string &path, const std::string &text)
{
  std::ofstream f(path, std::ios::binary);
  f << text;
}

TEST_CASE("app_settings: names round-trip and anything unknown is sRGB", "[app_settings]")
{
  for (DisplaySource s : {DisplaySource::Srgb, DisplaySource::Auto, DisplaySource::File})
    CHECK(displaySourceFromName(displaySourceName(s)) == s);
  CHECK(displaySourceFromName("") == DisplaySource::Srgb);
  CHECK(displaySourceFromName("AUTO") == DisplaySource::Srgb); // case matters: only what we wrote is believed
  CHECK(displaySourceFromName("p3") == DisplaySource::Srgb);
}

TEST_CASE("app_settings: text round trip", "[app_settings]")
{
  AppSettings s;
  s.displaySource = DisplaySource::File;
  s.displayProfile = "C:\\Color\\monitor.icc";
  AppSettings back;
  std::string err;
  REQUIRE(appSettingsFromText(appSettingsToText(s), &back, &err));
  CHECK(back.displaySource == DisplaySource::File);
  CHECK(back.displayProfile == s.displayProfile);

  // A path is only written for the file source: switching away does not leave a stale one in the file.
  s.displaySource = DisplaySource::Auto;
  REQUIRE(appSettingsFromText(appSettingsToText(s), &back, &err));
  CHECK(back.displaySource == DisplaySource::Auto);
  CHECK(back.displayProfile.empty());
  CHECK(appSettingsToText(s).find("monitor.icc") == std::string::npos);
}

TEST_CASE("app_settings: reading forgives, and only a non-object fails", "[app_settings]")
{
  AppSettings s;
  std::string err;

  // Unknown keys and values are ignored; the known part still counts.
  REQUIRE(appSettingsFromText(R"({"future":1,"display":{"source":"file","profile":"a.icc","x":2}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::File);
  CHECK(s.displayProfile == "a.icc");

  REQUIRE(appSettingsFromText(R"({"display":{"source":"mirror"}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Srgb);

  // "file" with no path (or a non-string one) cannot be honored: the default, which is Automatic (D12).
  CHECK(AppSettings{}.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText(R"({"display":{"source":"file"}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText(R"({"display":{"source":"file","profile":5}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);

  // Wrong shapes inside, a missing key, an empty file: the defaults too. Only an unknown NAME is sRGB.
  REQUIRE(appSettingsFromText(R"({"display":"auto"})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText("{}", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText(R"({"display":{}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText(R"({"display":{"source":5}})", &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);
  REQUIRE(appSettingsFromText(R"({"display":{"source":"srgb"}})", &s, &err)); // an explicit choice is kept
  CHECK(s.displaySource == DisplaySource::Srgb);

  // An absurd path is dropped rather than carried.
  REQUIRE(appSettingsFromText(R"({"display":{"source":"file","profile":")" + std::string(kAppSettingsMaxPath + 1, 'x') + R"("}})",
                              &s, &err));
  CHECK(s.displaySource == DisplaySource::Auto);

  // Not an object at all: refused, and the output is untouched.
  s.displaySource = DisplaySource::Srgb;
  CHECK_FALSE(appSettingsFromText("[1,2]", &s, &err));
  CHECK_FALSE(appSettingsFromText("not json", &s, &err));
  CHECK_FALSE(err.empty());
  CHECK(s.displaySource == DisplaySource::Srgb);
}

TEST_CASE("app_settings: load and save through a file", "[app_settings]")
{
  TempDir t;
  AppSettings s;
  std::string err;
  bool existed = true;

  // No file: fine, the defaults, and it says so.
  REQUIRE(loadAppSettings(t.path("settings.json"), &s, &err, &existed));
  CHECK_FALSE(existed);
  CHECK(s.displaySource == DisplaySource::Auto);

  // Saving creates the folder it needs and reads back.
  const std::string nested = t.path("a/b/settings.json");
  AppSettings want;
  want.displaySource = DisplaySource::File;
  want.displayProfile = "/home/me/monitor.icc";
  REQUIRE(saveAppSettings(nested, want, &err));
  REQUIRE(loadAppSettings(nested, &s, &err, &existed));
  CHECK(existed);
  CHECK(s.displaySource == DisplaySource::File);
  CHECK(s.displayProfile == want.displayProfile);

  // A file that is there but is not JSON is reported, and the result is the defaults.
  writeText(t.path("bad.json"), "{ nope");
  CHECK_FALSE(loadAppSettings(t.path("bad.json"), &s, &err, &existed));
  CHECK(existed);
  CHECK_FALSE(err.empty());
  CHECK(s.displaySource == DisplaySource::Auto); // unreadable: the defaults

  // Too large to be a settings file.
  writeText(t.path("huge.json"), std::string(kAppSettingsMaxBytes + 10, ' '));
  CHECK_FALSE(loadAppSettings(t.path("huge.json"), &s, &err));
  CHECK(err == "too large");
}

TEST_CASE("app_settings: the config paths", "[app_settings]")
{
  const std::string p = appSettingsPath();
  if (!p.empty())
  {
    CHECK(p.find("settings.json") != std::string::npos);
    CHECK(p.find(appConfigDir()) == 0);
  }
}
} // namespace app_settings_cases
