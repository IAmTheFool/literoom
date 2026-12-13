// engine/io/app_settings.hpp - the editor's own settings file (settings.json), not a picture's sidecar
//
// which color space the monitor is taken to have is a
// property of the machine, not of a picture, so it lives in one app-level file next to the presets and the
// LUT library: %APPDATA%\Literoom\settings.json on Windows, $XDG_CONFIG_HOME/literoom/settings.json or
// ~/.config/literoom/settings.json elsewhere.
//
//   { "version": 1, "display": { "source": "srgb" | "auto" | "file", "profile": "<path of an .icc file>" } }
//
// Reading is forgiving, like the sidecar: a missing file or key is the default, which is Automatic (decision
// D12: the system's own report of the monitor, used only when it is safe to, see display_profile.hpp). An
// unknown source name is sRGB (only what we wrote is believed, and sRGB is always safe). A "file" source with no
// path is the default. Only a file that exists and cannot be read or parsed is reported. Writing is atomic
// (file_utils.hpp). Pure: no UI, no threads.
#pragma once

#include <cstdint>
#include <cstdlib> // std::getenv
#include <filesystem>
#include <string>
#include <vector>

#include "engine/io/file_utils.hpp" // fsPath, readFilePrefix, writeFileAtomic
#include "engine/io/minijson.hpp"   // mj::Json

// Where the display's color space comes from.
enum class DisplaySource
{
  Srgb, // assume an sRGB monitor (today's behavior)
  Auto, // what the system says, when it is safe to use (display_profile.hpp: resolve)
  File  // an ICC profile file the person picked
};

inline const char *displaySourceName(DisplaySource s)
{
  switch (s)
  {
  case DisplaySource::Auto:
    return "auto";
  case DisplaySource::File:
    return "file";
  case DisplaySource::Srgb:
    break;
  }
  return "srgb";
}

// Anything unknown is sRGB.
inline DisplaySource displaySourceFromName(const std::string &s)
{
  if (s == "auto")
    return DisplaySource::Auto;
  if (s == "file")
    return DisplaySource::File;
  return DisplaySource::Srgb;
}

struct AppSettings
{
  DisplaySource displaySource = DisplaySource::Auto; // D12: a fresh install asks the system
  std::string displayProfile; // the .icc path for DisplaySource::File, else empty or ignored
};

inline constexpr int kAppSettingsVersion = 1;
inline constexpr size_t kAppSettingsMaxBytes = 1u << 20;
inline constexpr size_t kAppSettingsMaxPath = 4096;

inline std::string appSettingsToText(const AppSettings &s)
{
  mj::Json root = mj::Json::object();
  root.set("version", mj::Json::num(kAppSettingsVersion));
  mj::Json display = mj::Json::object();
  display.set("source", mj::Json::str(displaySourceName(s.displaySource)));
  if (s.displaySource == DisplaySource::File && !s.displayProfile.empty())
    display.set("profile", mj::Json::str(s.displayProfile));
  root.set("display", std::move(display));
  return root.dump();
}

// False (and *out untouched) only when the text is not a JSON object. Unknown keys and values are ignored.
inline bool appSettingsFromText(const std::string &text, AppSettings *out, std::string *err)
{
  mj::Json root;
  std::string perr;
  if (!mj::Json::parse(text, &root, &perr) || !root.isObject())
  {
    if (err)
      *err = perr.empty() ? "not a JSON object" : perr;
    return false;
  }
  AppSettings s;
  if (const mj::Json *d = root.find("display"); d && d->isObject())
  {
    const mj::Json *src = d->find("source");
    const mj::Json *prof = d->find("profile");
    if (src && src->isString())
      s.displaySource = displaySourceFromName(src->asStr()); // unknown: sRGB
    if (prof && prof->isString() && prof->asStr().size() <= kAppSettingsMaxPath)
      s.displayProfile = prof->asStr();
    if (s.displaySource == DisplaySource::File && s.displayProfile.empty())
      s.displaySource = AppSettings{}.displaySource; // a profile file with no path: the default
  }
  *out = std::move(s);
  return true;
}

// The folder the editor keeps its own files in. Empty when no home can be found (then nothing is saved).
inline std::string appConfigDir()
{
#ifdef _WIN32
  if (const char *a = std::getenv("APPDATA"); a && *a)
    return std::string(a) + "\\Literoom";
#else
  if (const char *x = std::getenv("XDG_CONFIG_HOME"); x && *x)
    return std::string(x) + "/literoom";
  if (const char *h = std::getenv("HOME"); h && *h)
    return std::string(h) + "/.config/literoom";
#endif
  return {};
}

inline std::string appSettingsPath()
{
  const std::string dir = appConfigDir();
  if (dir.empty())
    return {};
#ifdef _WIN32
  return dir + "\\settings.json";
#else
  return dir + "/settings.json";
#endif
}

// Reads `path`. A file that does not exist is fine (the defaults, *existed = false). True means *out is
// valid; false means the file is there but unusable, and *err says why.
inline bool loadAppSettings(const std::string &path, AppSettings *out, std::string *err, bool *existed = nullptr)
{
  *out = AppSettings{};
  std::error_code ec;
  const bool there = std::filesystem::exists(fsPath(path), ec);
  if (existed)
    *existed = there;
  if (!there)
    return true;
  std::vector<uint8_t> bytes;
  if (!readFilePrefix(path, kAppSettingsMaxBytes + 1, &bytes) || bytes.size() > kAppSettingsMaxBytes)
  {
    if (err)
      *err = bytes.size() > kAppSettingsMaxBytes ? "too large" : "unreadable";
    return false;
  }
  return appSettingsFromText(std::string(bytes.begin(), bytes.end()), out, err);
}

// Writes `s` to `path`, creating the folder. On failure *err (optional) says why.
inline bool saveAppSettings(const std::string &path, const AppSettings &s, std::string *err)
{
  std::error_code ec;
  std::filesystem::create_directories(fsPath(path).parent_path(), ec);
  const std::string text = appSettingsToText(s);
  return writeFileAtomic(path, std::vector<uint8_t>(text.begin(), text.end()), err);
}
