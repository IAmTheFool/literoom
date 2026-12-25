// app/state/display_color_state.hpp: what the screen's colors are, and the
// conversion the open picture is shown with (`state.editor.display`)
//
// The target is sRGB reads
// the monitor's own profile; whoever changes it bumps `targetVersion`, which
// makes every cached conversion (here and in the workers' jobs) stale.
//
// The conversion itself is a cache, built by displayTransformOf()
// (app/services/display_color.hpp) the first time a render asks for it, and
// rebuilt when the picture, its "Interpret as" or the target changes.
#pragma once

#include <cstdint> // uint64_t
#include <memory>  // std::shared_ptr

#include "engine/color/cms.hpp"          // cms::Transform
#include "engine/color/color_assign.hpp" // color::Assign
#include "engine/color/color_space.hpp"  // color::ColorSpace, srgbSpace
#include "engine/color/export_space.hpp" // color::ExportSpace
#include "engine/color/lut_space.hpp"    // LutSpace
#include "engine/io/app_settings.hpp"     // DisplaySource
#include "engine/io/display_profile.hpp" // display_profile::OsDisplay
#include <string>

struct DisplayColorState {
  // The display's color space, and a number that changes with it.
  color::ColorSpace target = color::srgbSpace();
  uint64_t targetVersion = 0;

  // Where `target` comes from. `source` and
  // `profilePath` are the person's choice and are saved in settings.json; `os` is what the platform reports
  // (nothing fills it yet); `targetName` / `targetNote` say what is in use and why it is not what was asked.
  DisplaySource source = DisplaySource::Srgb;
  std::string profilePath;
  display_profile::OsDisplay os;
  std::string targetName = "sRGB";
  std::string targetNote;
  // A message for the status line once the re-render that follows a change has cleared it
  // (PictureChain::refreshImage).
  std::string notice;
  bool noticeIsError = false;
  // off unless the user turns it on. Applies to the screen only.
  bool dither = false;
  // Soft proof: show the picture as it will look exported to this space (KeepSource = off).
  // Screen only, for this session; neither the sidecar nor the settings file keeps it.
  color::ExportSpace proof = color::ExportSpace::KeepSource;
  bool gamutWarning = false;
  // Its two conversions (picture -> proof -> display), built for `builds` == proofFor.
  std::shared_ptr<const cms::Transform> proofTransform, proofToTarget;
  uint64_t proofFor = ~uint64_t{0};

  // Set by "Interpret as": the strip's thumbnail of the open picture is re-made when it is left
  // (LibraryController::leaveOpenPicture), and the status line says what is now assumed once the
  // re-render has cleared it (PictureChain::refreshImage).
  bool assignChanged = false;
  bool announcePending = false;

  // The cache: the open picture's file -> target conversion, and what it was built for.
  std::shared_ptr<const cms::Transform> transform;
  uint64_t forSerial = ~uint64_t{0};
  color::Assign forAssign = color::Assign::None;
  uint64_t forTarget = ~uint64_t{0};
  uint64_t builds = 0; // bumps every time `transform` is rebuilt (a key for what was made with it)

  // The cache for the LUT stage: the open picture's space <-> sRGB (see lut_space.hpp). It depends on the
  // picture and its "Interpret as" only, never on the display's target: a LUT is made for sRGB whatever
  // the screen is. Built by lutSpaceOf() (app/services/display_color.hpp).
  LutSpace lutSpace;
  uint64_t lutForSerial = ~uint64_t{0};
  color::Assign lutForAssign = color::Assign::None;
};
