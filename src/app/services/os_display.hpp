// app/services/os_display.hpp: what the platform says about the window's monitor, read only when it changed
//
// A QueryFn asks the platform about one monitor (by the name LiteUI gives it, `monitorDeviceName()`)
// and returns the raw Query (engine/io/display_profile.hpp). The watcher turns it into an OsDisplay for
// DisplayController::setOsDisplay, and keeps the last answer so that the often-repeated asks (every window move,
// every re-activation of the application) cost one platform call and no profile parsing unless something differs:
// the monitor, the answer, or the profile file itself (its size and time stamp: a profile re-calibrated in place).
//
// The platform functions are app/platform/monitor_profile.hpp (Windows: the system's profile and Advanced Color
// state; elsewhere nothing, so every answer is "nothing to say" and Automatic is sRGB).
//
// UI thread only.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>

#include "engine/io/display_profile.hpp" // Query, OsDisplay, fromQuery
#include "engine/io/file_utils.hpp"      // fsPath

class OsDisplayWatcher {
public:
  using QueryFn = std::function<display_profile::Query(const std::string &monitor)>;

  explicit OsDisplayWatcher(QueryFn query) : query_(std::move(query)) {}

  // The current report for `monitor`. The same object content as last time when nothing changed.
  const display_profile::OsDisplay &refresh(const std::string &monitor) {
    const display_profile::Query q = query_ ? query_(monitor) : display_profile::Query{};
    const Stamp now = stampOf(q.profilePath);
    if (have_ && monitor == monitor_ && q == last_ && now == stamp_)
      return os_;
    monitor_ = monitor;
    last_ = q;
    stamp_ = now;
    have_ = true;
    os_ = display_profile::fromQuery(q);
    ++reads_;
    return os_;
  }

  // How many times a report was built (not served from the last one): for tests.
  uint64_t reads() const { return reads_; }

private:
  struct Stamp {
    bool exists = false;
    uintmax_t size = 0;
    int64_t time = 0;
    bool operator==(const Stamp &) const = default;
  };
  static Stamp stampOf(const std::string &path) {
    Stamp s;
    if (path.empty())
      return s;
    std::error_code ec;
    const std::filesystem::path p = fsPath(path);
    s.size = std::filesystem::file_size(p, ec);
    if (ec)
      return s;
    const auto t = std::filesystem::last_write_time(p, ec);
    if (ec)
      return s;
    s.exists = true;
    s.time = static_cast<int64_t>(t.time_since_epoch().count());
    return s;
  }

  QueryFn query_;
  bool have_ = false;
  std::string monitor_;
  display_profile::Query last_;
  Stamp stamp_;
  display_profile::OsDisplay os_;
  uint64_t reads_ = 0;
};
