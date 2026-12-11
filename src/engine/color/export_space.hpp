// engine/color/export_space.hpp: the Export pane's "Color space" choice, and what it means for one picture
//
// An export either keeps what the picture was (today's behavior:
// nothing is converted and the source's own tags travel with it) or is converted into a space the person
// picked, and then says so with a profile of that space.
//
//   ExportSpace   Keep source / sRGB / Display P3 / Adobe RGB (the pane's four buttons)
//   ExportPlan    what to do for ONE picture: the conversion (if any) and which tags to write
//   planExport    the one decision, from the file's profile, the "Interpret as" choice and the pane's pick
//
// Pure values and functions: no file, no thread, no editor state. The worker (engine/workers/export_worker.hpp)
// reads the file's profile and the sidecar's choice, asks for a plan, renders with its transform and writes
// the tags it names.
//
// What the plan says, by case (`file` is what the file declares, `assign` the "Interpret as" choice):
//
//   Keep source, no choice, no hint-only tag   carrySource: today's code path, bit for bit. The source's own
//                                              tags are copied; no pixel moves.
//   Keep source, "Interpret as" chosen         embed: that space. The pixels are not converted (nothing was
//                                              asked for), but the file's profile no longer describes them,
//                                              so the chosen space is written instead.
//   Keep source, JPEG with only EXIF Adobe RGB embed: Adobe RGB. The camera wrote the marker (R03) instead of
//                                              a profile; the export writes the profile it stands for.
//   A target space                             converts the picture from what it IS (the choice, else the
//                                              file's profile, else sRGB) to the target (relative
//                                              colorimetric, per-channel clip: decision D4) and embeds the
//                                              target. One exception: when the picture already is the target
//                                              and its own embedded profile says so (an ICC profile that
//                                              classifies as the target, or a PNG sRGB chunk), that profile
//                                              is carried as it is rather than swapped for ours.
//
// A file whose profile can't be read (lookup tables only, CMYK, damaged) is taken as sRGB for a conversion
// (decision D2), and says so (`sourceUnreadable`); with Keep source it is carried as it always was.
#pragma once

#include <memory> // std::shared_ptr
#include <string> // std::string

#include "engine/color/cms.hpp"
#include "engine/color/color_assign.hpp"
#include "engine/color/color_space.hpp"

namespace color
{
  enum class ExportSpace
  {
    KeepSource, // the default: what the picture was, tags and all
    Srgb,
    DisplayP3,
    AdobeRgb
  };

  // The well-known space of a pick. Other for KeepSource (there is none).
  inline Known exportKnown(ExportSpace s)
  {
    switch (s)
    {
    case ExportSpace::Srgb:
      return Known::Srgb;
    case ExportSpace::DisplayP3:
      return Known::DisplayP3;
    case ExportSpace::AdobeRgb:
      return Known::AdobeRgb;
    case ExportSpace::KeepSource:
      break;
    }
    return Known::Other;
  }

  // The pane's wording.
  inline const char *exportLabel(ExportSpace s)
  {
    switch (s)
    {
    case ExportSpace::Srgb:
      return "sRGB";
    case ExportSpace::DisplayP3:
      return "Display P3";
    case ExportSpace::AdobeRgb:
      return "Adobe RGB";
    case ExportSpace::KeepSource:
      break;
    }
    return "Keep source";
  }

  struct ExportPlan
  {
    // Non-empty: the conversion could not be built (a damaged source profile); the export must fail with
    // this, since writing the pixels under the wrong tag is worse than writing nothing.
    std::string problem;
    // The conversion the render ends with, or null when no pixel moves (Keep source; or the picture already
    // is the target, which `cms::build` recognizes).
    std::shared_ptr<const cms::Transform> transform;
    // Which profile to write, synthesized (icc_write.hpp): sRGB, Display P3 or Adobe RGB. Other: none is
    // synthesized (see carrySource).
    Known embed = Known::Other;
    // True: write the source's own tags as they are (today's behavior). Never together with `embed`.
    bool carrySource = false;
    // For the status line: a conversion was made from a file whose profile can't be read, taken as sRGB.
    bool sourceUnreadable = false;

    bool converts() const { return transform != nullptr; }
  };

  inline ExportPlan planExport(const ColorProfile &file, Assign assign, ExportSpace space)
  {
    ExportPlan plan;
    const ColorProfile eff = effectiveProfile(file, assign);

    if (space == ExportSpace::KeepSource)
    {
      if (assign != Assign::None)
        plan.embed = eff.known; // sRGB, Display P3 or Adobe RGB: all an assignment can be
      else if (file.origin == Origin::ExifAdobeRgb)
        plan.embed = Known::AdobeRgb;
      else
        plan.carrySource = true;
      return plan;
    }

    const Known target = exportKnown(space);
    cms::Transform t = cms::build(eff.space, makeSpace(target));
    if (!t.ok)
    {
      plan.problem = t.problem;
      return plan;
    }
    if (!t.identity)
      plan.transform = std::make_shared<const cms::Transform>(std::move(t));
    plan.sourceUnreadable = assign == Assign::None && !file.supported;

    // The picture already is the target, and the file's own embedded profile says so: keep that one.
    const bool ownProfile = file.origin == Origin::Icc || file.origin == Origin::PngSrgb;
    if (assign == Assign::None && file.supported && ownProfile && eff.known == target)
      plan.carrySource = true;
    else
      plan.embed = target;
    return plan;
  }
} // namespace color
