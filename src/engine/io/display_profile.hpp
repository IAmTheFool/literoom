// engine/io/display_profile.hpp - what color space the monitor is taken to have
//
// Pure: bytes and numbers in, a color::ColorSpace
// and a note out. No window, no operating system call: the platform code only
// fills an OsDisplay, and everything after that is here.
//
//   fromBytes / fromFile   an ICC profile as a display space, or the reason it can't be one (D10): only a
//                          matrix / TRC RGB profile is accepted, and only if a conversion to it can be built.
//                          Gray, lookup-table-only, CMYK and damaged profiles are refused.
//   resolve                the space to show pictures in, for a DisplaySource (app_settings.hpp):
//                            Srgb  sRGB.
//                            File  the profile; sRGB with a note when it can't be used.
//                            Auto  what the system says, BUT only when the system is not already converting
//                                  this window itself (D9): Windows Advanced Color / Auto Color Management and
//                                  a color-managed Wayland compositor treat an untagged window as sRGB and
//                                  convert it, so converting here too would correct the colors twice. Then
//                                  it is sRGB. With nothing to ask (a platform that cannot report, a failed
//                                  query) it is sRGB too, silently: that is the default (D12), so it must not
//                                  be noise on every start.
#pragma once

#include <cmath>   // std::round
#include <cstdint>
#include <cstdio>   // std::snprintf
#include <string>
#include <vector>

#include "engine/color/cms.hpp"         // cms::build
#include "engine/color/color_space.hpp" // color::ColorSpace, srgbSpace
#include "engine/io/app_settings.hpp"   // DisplaySource
#include "engine/io/file_utils.hpp"     // baseName, readFilePrefix
#include "engine/io/icc.hpp"            // icc::parse

namespace display_profile
{
  // What the operating system reports about the window's monitor, as `fromQuery` builds it from a platform's raw
  // answer (7.2 Windows; 7.3 Wayland fills it from the protocol's parametric description instead).
  struct OsDisplay
  {
    bool available = false;    // the platform could say something
    bool managedByOs = false;  // the OS converts this window to the monitor itself (D9)
    color::ColorSpace space = color::srgbSpace();
    std::string name;
    std::string problem; // available, but the monitor's profile can't be used (D10): why. Empty otherwise.
  };

  // A monitor described by numbers instead of a profile (the Wayland color-management protocol: what KWin and
  // Mutter send, as they do not offer an ICC file).
  struct Parametric
  {
    enum class Tf
    {
      None,       // not given
      Srgb,       // the sRGB curve (also the extended-range sRGB, over 0..1)
      Gamma,      // a power curve: `gamma`
      Unsupported // a curve this program does not render in: an HDR (PQ, HLG) or log or linear output
    };
    bool present = false;
    double xy[8] = {}; // CIE 1931 xy of the red, green and blue primaries and the white point: rx ry gx gy bx by wx wy
    Tf tf = Tf::None;
    double gamma = 0;
    bool operator==(const Parametric &) const = default;
  };

  // The platform's raw answer about one monitor. Plain values, so everything after it is testable anywhere.
  struct Query
  {
    bool ok = false;           // the platform could answer at all (false: no API, no such monitor, an error)
    bool managedByOs = false;  // Windows Advanced Color / Auto Color Management, a color-managed compositor
    std::string profilePath;   // the monitor's ICC profile file; empty: none is set, which by convention is sRGB
    std::vector<uint8_t> icc;  // or the profile itself, when the platform hands over bytes (Wayland)
    Parametric parametric;     // or numbers, when it describes the monitor that way (Wayland)
    bool operator==(const Query &) const = default;
  };

  struct Loaded
  {
    bool ok = false;
    color::ColorSpace space = color::srgbSpace();
    std::string name;    // the profile's own name, else `fallbackName`
    std::string problem; // why not, when !ok
  };

  inline constexpr size_t kMaxProfileBytes = 8u << 20;

  inline Loaded fromBytes(const std::vector<uint8_t> &bytes, const std::string &fallbackName)
  {
    Loaded r;
    const icc::Profile q = icc::parse(bytes.data(), bytes.size());
    r.name = q.name.empty() ? fallbackName : q.name;
    switch (q.kind)
    {
    case icc::Kind::Matrix:
      break;
    case icc::Kind::Gray:
      r.problem = "a gray profile can't describe a color display";
      return r;
    case icc::Kind::Lut:
      r.problem = "it holds only lookup tables, which are not supported";
      return r;
    case icc::Kind::Invalid:
    case icc::Kind::Unsupported:
      r.problem = q.problem.empty() ? "not a usable RGB display profile" : q.problem;
      return r;
    }
    const cms::Transform t = cms::build(color::srgbSpace(), q.space);
    if (!t.ok)
    {
      r.problem = t.problem;
      return r;
    }
    r.ok = true;
    r.space = q.space;
    return r;
  }

  inline Loaded fromFile(const std::string &path)
  {
    std::vector<uint8_t> bytes;
    if (!readFilePrefix(path, kMaxProfileBytes + 1, &bytes))
    {
      Loaded r;
      r.name = baseName(path);
      r.problem = "can't read the file";
      return r;
    }
    if (bytes.size() > kMaxProfileBytes)
    {
      Loaded r;
      r.name = baseName(path);
      r.problem = "the file is too large for a profile";
      return r;
    }
    return fromBytes(bytes, baseName(path));
  }

  // A readable name for a monitor known only by its numbers: "Display P3", "sRGB, gamma 2.2", "custom, gamma 2.4".
  inline std::string parametricName(const color::Primaries &p, const Parametric &d)
  {
    const color::Known k = color::classifyPrimaries(color::rgbToXyzD50(p));
    std::string n = color::knownName(k);
    if (d.tf == Parametric::Tf::Gamma)
    {
      char buf[32];
      std::snprintf(buf, sizeof buf, ", gamma %g", std::round(d.gamma * 100.0) / 100.0);
      n += buf;
    }
    return n;
  }

  // A monitor described by numbers as an OsDisplay. A curve this program can't render in (an HDR output) is
  // left to the system, as for a managed window: untagged sRGB content is what a compositor maps to HDR best.
  inline OsDisplay fromParametric(const Parametric &d)
  {
    OsDisplay o;
    o.available = true;
    if (d.tf == Parametric::Tf::None || d.tf == Parametric::Tf::Unsupported)
    {
      o.managedByOs = true;
      return o;
    }
    for (double v : d.xy)
      if (!(v > 0.0 && v < 1.0))
      {
        o.name = "Monitor";
        o.problem = "its primaries are not valid chromaticities";
        return o;
      }
    const color::Primaries p{{d.xy[0], d.xy[1]}, {d.xy[2], d.xy[3]}, {d.xy[4], d.xy[5]}, {d.xy[6], d.xy[7]}};
    o.name = parametricName(p, d);
    if (d.tf == Parametric::Tf::Gamma && !(d.gamma > 0.5 && d.gamma < 6.0))
    {
      o.problem = "its transfer curve is not a usable gamma";
      return o;
    }
    const color::Transfer t = d.tf == Parametric::Tf::Srgb ? color::Transfer::srgb() : color::Transfer::makeGamma(d.gamma);
    const color::ColorSpace space = color::makeSpace(p, t);
    const cms::Transform tr = cms::build(color::srgbSpace(), space);
    if (!tr.ok)
    {
      o.problem = tr.problem;
      return o;
    }
    o.space = space;
    return o;
  }

  // A platform's answer as an OsDisplay. A failed query is "nothing to say" (Automatic then means sRGB, quietly).
  // An OS that color-manages the window needs no profile from us (D9): it is not even read. A profile handed
  // over as bytes, or a monitor described by numbers, is used as it is. No profile set is sRGB, by the
  // platforms' own convention. A profile that is set but can't be used is reported, not hidden.
  inline OsDisplay fromQuery(const Query &q)
  {
    OsDisplay o;
    if (!q.ok)
      return o;
    o.available = true;
    if (q.managedByOs)
    {
      o.managedByOs = true;
      return o;
    }
    if (!q.icc.empty())
    {
      const Loaded l = fromBytes(q.icc, "Monitor profile");
      o.name = l.name;
      if (l.ok)
        o.space = l.space;
      else
        o.problem = l.problem;
      return o;
    }
    if (q.parametric.present)
      return fromParametric(q.parametric);
    if (q.profilePath.empty())
    {
      o.name = "sRGB";
      return o;
    }
    const Loaded l = fromFile(q.profilePath);
    o.name = l.name;
    if (l.ok)
      o.space = l.space;
    else
      o.problem = l.problem;
    return o;
  }

  struct Resolved
  {
    color::ColorSpace space = color::srgbSpace();
    std::string name = "sRGB";
    std::string note; // non-empty when what was asked for could not be used (the reason, and what is used)
    bool problem = false; // the note is about a failure rather than a plain explanation
  };

  inline Resolved resolve(DisplaySource source, const std::string &profilePath, const OsDisplay &os)
  {
    Resolved r;
    switch (source)
    {
    case DisplaySource::Srgb:
      break;
    case DisplaySource::File:
    {
      const Loaded l = fromFile(profilePath);
      if (l.ok)
      {
        r.space = l.space;
        r.name = l.name;
      }
      else
      {
        r.note = baseName(profilePath) + ": " + l.problem + ". Using sRGB.";
        r.problem = true;
      }
      break;
    }
    case DisplaySource::Auto:
      if (!os.available)
        break; // nothing to go by: sRGB, quietly
      if (os.managedByOs)
        r.note = "The system already color-manages this window. Using sRGB.";
      else if (!os.problem.empty())
      {
        r.note = (os.name.empty() ? std::string("The system's profile") : os.name) + ": " + os.problem + ". Using sRGB.";
        r.problem = true;
      }
      else if (!cms::build(color::srgbSpace(), os.space).ok)
      {
        r.note = "The system's profile can't be used. Using sRGB.";
        r.problem = true;
      }
      else
      {
        r.space = os.space;
        r.name = os.name.empty() ? "System profile" : os.name;
      }
      break;
    }
    return r;
  }
} // namespace display_profile
