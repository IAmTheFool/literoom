// engine/color/color_assign.hpp: the user's "Interpret as" choice for a picture
//
// Photoshop calls this Assign Profile: the pixel numbers stay exactly as they
// are, and only what they MEAN changes. It is for a file that says nothing, or
// says the wrong thing, about its own color space (decision D6 in
// docs/color-management.md). Saved in the sidecar of the picture itself, never in
// a virtual copy's, because it describes the file and not one set of edits.
//
// Pure values and functions. Nothing here converts a pixel.
#pragma once

#include <string> // std::string

#include "engine/color/color_space.hpp" // ColorProfile, Known, Origin, makeSpace, knownName

namespace color
{
  enum class Assign
  {
    None, // no choice made: believe the file
    Srgb,
    DisplayP3,
    AdobeRgb
  };

  // The spelling in the sidecar ("color": {"assign": ...}); "" for None, which is never written.
  inline const char *assignKey(Assign a)
  {
    switch (a)
    {
    case Assign::Srgb:
      return "srgb";
    case Assign::DisplayP3:
      return "displayP3";
    case Assign::AdobeRgb:
      return "adobeRgb";
    case Assign::None:
      break;
    }
    return "";
  }

  // Anything that is not one of the spellings above (a typo, a value from a newer version) is None.
  inline Assign assignFromKey(const std::string &key)
  {
    for (Assign a : {Assign::Srgb, Assign::DisplayP3, Assign::AdobeRgb})
      if (key == assignKey(a))
        return a;
    return Assign::None;
  }

  // The well-known space of a choice. Only meaningful when `a` is not None.
  inline Known assignKnown(Assign a)
  {
    if (a == Assign::DisplayP3)
      return Known::DisplayP3;
    if (a == Assign::AdobeRgb)
      return Known::AdobeRgb;
    return Known::Srgb;
  }

  // What the editor should take the pixels to be: the one answer display and export use.
  //   a choice           that space (no ICC bytes: the file's profile no longer applies)
  //   a readable file    what the file says
  //   an unreadable one  sRGB (decision D2); origin and name stay, so the UI can say why
  inline ColorProfile effectiveProfile(const ColorProfile &file, Assign a)
  {
    if (a != Assign::None)
    {
      ColorProfile p;
      p.origin = Origin::Assigned;
      p.known = assignKnown(a);
      p.name = knownName(p.known);
      p.space = makeSpace(p.known);
      return p;
    }
    ColorProfile p = file;
    if (!p.supported)
    {
      p.space = srgbSpace();
      p.known = Known::Srgb;
    }
    return p;
  }
} // namespace color
