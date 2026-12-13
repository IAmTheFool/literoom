// app/platform/monitor_profile.hpp: asks the operating system about a monitor's color (the platform half of
// the rest is engine/io/display_profile.hpp and app/services/os_display.hpp)
//
//   queryMonitorProfile(ui, name)  Windows: the monitor's default ICC profile file, and whether the system is
//                                  color-managing windows on it (Advanced Color / Auto Color Management).
//                                  Wayland: the compositor's description of the window's monitor, through
//                                  LiteUI::monitorColor() (the color-management protocol; an ICC profile when it
//                                  offers one, else the primaries and transfer function). No such protocol:
//                                  ok = false, so Automatic is sRGB.
//   queryFromMonitorColor(c)       the Wayland half as a pure function, so it is testable anywhere.
//
// Windows, in order:
//   1. Find the monitor in the active display configuration by its GDI name (QueryDisplayConfig), which gives its
//      adapter and source ids (for the profile) and its target (for the color mode).
//   2. Advanced Color state of the target (DisplayConfigGetDeviceInfo, GET_ADVANCED_COLOR_INFO): when enabled
//      the system converts windows to the monitor itself and its ICC APIs report sRGB, so `managedByOs` is set
//      and decision D9 makes Literoom use sRGB. Not answering is "not managed": systems that cannot answer have
//      no such mode.
//   3. The default profile: ColorProfileGetDisplayDefault (Windows 10 build 20348 and later), else
//      WcsGetDefaultColorProfile with the monitor's device key. NOT GetICMProfile, which does not return the
//      monitor's profile on Windows 11. A name is turned into a path in the system color directory. When the
//      system has no association (or the call fails after the monitor was found) the profile is empty, which is
//      sRGB by the platform's own convention.
//
// Everything from mscms.dll is loaded by name at run time, so the program starts on a system without it and
// needs no import library. UI thread only (the answers are cheap: a few system calls).
//
// NOT YET RUN ON A REAL SYSTEM: written against Microsoft's documentation (docs/color-management.md, 7.2). The
// device-key fallback in particular is unverified.
#pragma once

#include <string>

#include "engine/io/display_profile.hpp" // display_profile::Query
#include "liteui.hpp"                    // LiteUI, MonitorColor

#if defined(_WIN32)
#include <windows.h>
#include <icm.h>

#include <vector>

namespace monitor_profile_win {

inline std::wstring widen(const std::string &utf8) {
  if (utf8.empty())
    return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                    static_cast<int>(utf8.size()), nullptr, 0);
  if (n <= 0)
    return {};
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      w.data(), n);
  return w;
}

inline std::string narrow(const std::wstring &w) {
  if (w.empty())
    return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(),
                                    static_cast<int>(w.size()), nullptr, 0,
                                    nullptr, nullptr);
  if (n <= 0)
    return {};
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      s.data(), n, nullptr, nullptr);
  return s;
}

// DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO and its layout, spelled out here so an older SDK still builds.
constexpr int kGetAdvancedColorInfo = 9;
struct AdvancedColorInfo {
  DISPLAYCONFIG_DEVICE_INFO_HEADER header;
  UINT32 value; // bit 0: supported, bit 1: enabled, bit 2: wide color enforced, bit 3: force disabled
  UINT32 colorEncoding;
  UINT32 bitsPerColorChannel;
};

// The active path whose source is the GDI monitor `gdiName`.
inline bool findPath(const std::wstring &gdiName, DISPLAYCONFIG_PATH_INFO *out) {
  for (int attempt = 0; attempt < 3; ++attempt) { // the setup can change between the two calls
    UINT32 np = 0, nm = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS)
      return false;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
    const LONG r = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm,
                                      modes.data(), nullptr);
    if (r == ERROR_INSUFFICIENT_BUFFER)
      continue;
    if (r != ERROR_SUCCESS)
      return false;
    paths.resize(np);
    for (const DISPLAYCONFIG_PATH_INFO &p : paths) {
      DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
      sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
      sn.header.size = sizeof(sn);
      sn.header.adapterId = p.sourceInfo.adapterId;
      sn.header.id = p.sourceInfo.id;
      if (DisplayConfigGetDeviceInfo(&sn.header) == ERROR_SUCCESS &&
          gdiName == sn.viewGdiDeviceName) {
        *out = p;
        return true;
      }
    }
    return false;
  }
  return false;
}

inline bool advancedColorEnabled(const DISPLAYCONFIG_PATH_INFO &p) {
  AdvancedColorInfo ac{};
  ac.header.type = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(kGetAdvancedColorInfo);
  ac.header.size = sizeof(ac);
  ac.header.adapterId = p.targetInfo.adapterId;
  ac.header.id = p.targetInfo.id;
  return DisplayConfigGetDeviceInfo(&ac.header) == ERROR_SUCCESS && (ac.value & 2u) != 0;
}

// COLORPROFILESUBTYPE CPST_STANDARD_DISPLAY_COLOR_MODE (the SDR display profile), spelled out for the same reason.
constexpr int kStandardDisplayColorMode = 7;

struct Mscms {
  using GetDisplayDefaultFn = HRESULT(WINAPI *)(WCS_PROFILE_MANAGEMENT_SCOPE, LUID, UINT32,
                                                COLORPROFILETYPE, COLORPROFILESUBTYPE, LPWSTR *);
  using GetSizeFn = BOOL(WINAPI *)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, COLORPROFILETYPE,
                                   COLORPROFILESUBTYPE, DWORD, PDWORD);
  using GetFn = BOOL(WINAPI *)(WCS_PROFILE_MANAGEMENT_SCOPE, PCWSTR, COLORPROFILETYPE,
                               COLORPROFILESUBTYPE, DWORD, DWORD, LPWSTR);
  GetDisplayDefaultFn displayDefault = nullptr;
  GetSizeFn defaultSize = nullptr;
  GetFn defaultProfile = nullptr;
  using GetColorDirFn = BOOL(WINAPI *)(PCWSTR, PWSTR, PDWORD);
  GetColorDirFn colorDirectory = nullptr; // GetColorDirectoryW
  Mscms() {
    HMODULE h = LoadLibraryW(L"mscms.dll");
    if (!h)
      return;
    displayDefault = reinterpret_cast<GetDisplayDefaultFn>(
        reinterpret_cast<void *>(GetProcAddress(h, "ColorProfileGetDisplayDefault")));
    defaultSize = reinterpret_cast<GetSizeFn>(
        reinterpret_cast<void *>(GetProcAddress(h, "WcsGetDefaultColorProfileSize")));
    defaultProfile = reinterpret_cast<GetFn>(
        reinterpret_cast<void *>(GetProcAddress(h, "WcsGetDefaultColorProfile")));
    colorDirectory = reinterpret_cast<GetColorDirFn>(
        reinterpret_cast<void *>(GetProcAddress(h, "GetColorDirectoryW")));
  }
};

// A profile name the system returned, as a path: a bare file name lives in the system color directory. (Loaded
// from mscms.dll like the rest: a direct call would need mscms.lib at link time.)
inline std::wstring pathOfProfileName(const Mscms &m, const std::wstring &name) {
  if (name.empty())
    return {};
  const bool absolute = name.size() > 2 && (name[1] == L':' || (name[0] == L'\\' && name[1] == L'\\'));
  if (absolute)
    return name;
  if (!m.colorDirectory)
    return {};
  DWORD n = 0;
  m.colorDirectory(nullptr, nullptr, &n); // the size, in bytes
  if (n < sizeof(wchar_t))
    return {};
  std::wstring dir(n / sizeof(wchar_t), L'\0');
  if (!m.colorDirectory(nullptr, dir.data(), &n))
    return {};
  dir.resize(wcslen(dir.c_str()));
  return dir + L"\\" + name;
}

// The monitor's default profile, as a name. `found` false: neither API could be asked at all.
inline std::wstring defaultProfileName(const Mscms &m, const DISPLAYCONFIG_PATH_INFO &p,
                                       const std::wstring &gdiName, bool *asked) {
  *asked = false;
  constexpr auto kScope = WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER;
  if (m.displayDefault) {
    *asked = true;
    LPWSTR name = nullptr;
    const HRESULT hr = m.displayDefault(kScope, p.sourceInfo.adapterId, p.sourceInfo.id, CPT_ICC,
                                        static_cast<COLORPROFILESUBTYPE>(kStandardDisplayColorMode), &name);
    std::wstring out;
    if (SUCCEEDED(hr) && name)
      out = name;
    if (name)
      LocalFree(name);
    return out;
  }
  if (m.defaultSize && m.defaultProfile) {
    // Older systems: the monitor's own device key names its associations.
    DISPLAY_DEVICEW dd{};
    dd.cb = sizeof(dd);
    if (!EnumDisplayDevicesW(gdiName.c_str(), 0, &dd, EDD_GET_DEVICE_INTERFACE_NAME))
      return {};
    *asked = true;
    DWORD bytes = 0;
    if (!m.defaultSize(kScope, dd.DeviceKey, CPT_ICC, CPST_NONE, 0, &bytes) || bytes < sizeof(wchar_t))
      return {};
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (!m.defaultProfile(kScope, dd.DeviceKey, CPT_ICC, CPST_NONE, 0, bytes, buf.data()))
      return {};
    buf.resize(wcslen(buf.c_str()));
    return buf;
  }
  return {};
}

inline display_profile::Query query(const std::string &gdiNameUtf8) {
  display_profile::Query q;
  const std::wstring gdiName = widen(gdiNameUtf8);
  DISPLAYCONFIG_PATH_INFO path{};
  if (gdiName.empty() || !findPath(gdiName, &path))
    return q; // nothing to say: not a monitor we can identify
  q.ok = true;
  q.managedByOs = advancedColorEnabled(path);
  if (q.managedByOs)
    return q; // the system corrects this window itself: no profile is needed (D9)
  static const Mscms mscms;
  bool asked = false;
  const std::wstring name = defaultProfileName(mscms, path, gdiName, &asked);
  if (!asked) {
    q.ok = false; // no way to ask: say nothing rather than claim "no profile"
    return q;
  }
  q.profilePath = narrow(pathOfProfileName(mscms, name));
  return q;
}
} // namespace monitor_profile_win
#endif // _WIN32

// What the compositor's monitor description (LiteUI::monitorColor) says, as a raw Query. A description with
// neither a profile nor primaries says nothing usable. The transfer functions that are not an SDR curve we render
// in (PQ, HLG, linear, log: an HDR output) become Tf::Unsupported, which display_profile leaves to the compositor.
inline display_profile::Query queryFromMonitorColor(const MonitorColor &c) {
  using Tf = display_profile::Parametric::Tf;
  display_profile::Query q;
  if (!c.known || (c.icc.empty() && !c.hasPrimaries))
    return q;
  q.ok = true;
  q.icc = c.icc;
  if (c.hasPrimaries) {
    display_profile::Parametric &p = q.parametric;
    p.present = true;
    for (int i = 0; i < 8; ++i)
      p.xy[i] = c.primaries[i];
    switch (c.transfer) {
    case MonitorColor::Transfer::Srgb:
      p.tf = Tf::Srgb;
      break;
    case MonitorColor::Transfer::Power:
      p.tf = Tf::Gamma;
      p.gamma = c.power;
      break;
    case MonitorColor::Transfer::Gamma22:
      p.tf = Tf::Gamma;
      p.gamma = 2.2;
      break;
    case MonitorColor::Transfer::Gamma28:
      p.tf = Tf::Gamma;
      p.gamma = 2.8;
      break;
    case MonitorColor::Transfer::Bt1886:
      p.tf = Tf::Gamma;
      p.gamma = 2.4; // the display curve, without its black-level lift
      break;
    case MonitorColor::Transfer::Unknown:
    case MonitorColor::Transfer::Other:
      p.tf = Tf::Unsupported;
      break;
    }
  }
  return q;
}

// The monitor the window is on: `monitorName` is LiteUI's monitorDeviceName() (Windows). Where the platform has
// nothing to ask, ok is false.
inline display_profile::Query queryMonitorProfile(const LiteUI &ui, const std::string &monitorName) {
#if defined(_WIN32)
  (void)ui;
  return monitor_profile_win::query(monitorName);
#else
  (void)monitorName;
  return queryFromMonitorColor(ui.monitorColor());
#endif
}