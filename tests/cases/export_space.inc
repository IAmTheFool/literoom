// cases/export_space.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace export_space_cases so they
// cannot collide with other cases.
//
// engine/color/export_space.hpp: what one picture's export does about color, decided from the file's profile,
// the "Interpret as" choice and the pane's pick. Pure values: no file is read or written here.

#include "engine/color/export_space.hpp"
#include "engine/io/icc_write.hpp"

#include <array>
#include <cmath>
#include <limits>
#include <string>

namespace export_space_cases
{
using namespace color;

// A profile as the reader would hand it over for a well-known space (with its ICC bytes when `o` is Icc).
static ColorProfile profileOf(Known k, Origin o = Origin::Icc)
{
  ColorProfile p;
  p.origin = o;
  p.known = k;
  p.space = makeSpace(k);
  p.name = knownName(k);
  if (o == Origin::Icc)
    p.icc = icc_write::synthesize(k);
  return p;
}

// A profile that is there but whose colors can't be read (lookup tables only, CMYK, damaged).
static ColorProfile unreadable()
{
  ColorProfile p;
  p.origin = Origin::IccUnread;
  p.supported = false;
  p.name = "LUT profile";
  p.known = Known::Other;
  p.icc = {1, 2, 3, 4};
  return p;
}

static std::array<float, 3> through(const ExportPlan &plan, float r, float g, float b)
{
  std::array<float, 3> v{r, g, b};
  REQUIRE(plan.transform != nullptr);
  plan.transform->convert(v[0], v[1], v[2]);
  return v;
}

TEST_CASE("export_space: names", "[export_space]")
{
  CHECK(exportKnown(ExportSpace::KeepSource) == Known::Other);
  CHECK(exportKnown(ExportSpace::Srgb) == Known::Srgb);
  CHECK(exportKnown(ExportSpace::DisplayP3) == Known::DisplayP3);
  CHECK(exportKnown(ExportSpace::AdobeRgb) == Known::AdobeRgb);
  CHECK(std::string(exportLabel(ExportSpace::KeepSource)) == "Keep source");
  CHECK(std::string(exportLabel(ExportSpace::Srgb)) == "sRGB");
  CHECK(std::string(exportLabel(ExportSpace::DisplayP3)) == "Display P3");
  CHECK(std::string(exportLabel(ExportSpace::AdobeRgb)) == "Adobe RGB");
}

TEST_CASE("export_space: keepSourceIsToday", "[export_space]")
{
  // The default changes nothing: no conversion, nothing made up, the source's own tags travel.
  for (const ColorProfile &file :
       {ColorProfile{}, profileOf(Known::DisplayP3), profileOf(Known::Srgb, Origin::PngSrgb), unreadable(),
        profileOf(Known::Srgb, Origin::ExifSrgb)})
  {
    const ExportPlan plan = planExport(file, Assign::None, ExportSpace::KeepSource);
    CHECK(plan.carrySource);
    CHECK(plan.embed == Known::Other);
    CHECK(plan.transform == nullptr);
    CHECK(plan.problem.empty());
    CHECK(!plan.sourceUnreadable);
  }
}

TEST_CASE("export_space: keepSourceWritesWhatWasAssignedOrMeant", "[export_space]")
{
  {
    // "Interpret as" says what the pixels are: no conversion (none was asked for), but the file's profile
    // (or its silence) no longer describes them.
    const ExportPlan plan = planExport(ColorProfile{}, Assign::DisplayP3, ExportSpace::KeepSource);
    CHECK(plan.embed == Known::DisplayP3);
    CHECK(!plan.carrySource);
    CHECK(plan.transform == nullptr);
  }
  {
    const ExportPlan plan = planExport(profileOf(Known::DisplayP3), Assign::Srgb, ExportSpace::KeepSource);
    CHECK(plan.embed == Known::Srgb); // the assignment beats the file's own profile
    CHECK(!plan.carrySource);
  }
  {
    // A camera's EXIF Adobe RGB marker, with no profile: the profile it stands for is written.
    const ExportPlan plan = planExport(profileOf(Known::AdobeRgb, Origin::ExifAdobeRgb), Assign::None, ExportSpace::KeepSource);
    CHECK(plan.embed == Known::AdobeRgb);
    CHECK(!plan.carrySource);
    CHECK(plan.transform == nullptr);
  }
}

TEST_CASE("export_space: aTargetConverts", "[export_space]")
{
  {
    // sRGB -> Display P3: the published numbers (CSS Color 4) for sRGB red.
    const ExportPlan plan = planExport(ColorProfile{}, Assign::None, ExportSpace::DisplayP3);
    CHECK(plan.problem.empty());
    CHECK(plan.embed == Known::DisplayP3);
    CHECK(!plan.carrySource);
    REQUIRE(plan.converts());
    const auto v = through(plan, 255.0f, 0.0f, 0.0f);
    CHECK(v[0] == Catch::Approx(0.9175 * 255.0).margin(0.6));
    CHECK(v[1] == Catch::Approx(0.2003 * 255.0).margin(0.6));
    CHECK(v[2] == Catch::Approx(0.1386 * 255.0).margin(0.6));
  }
  {
    // sRGB -> Adobe RGB: Photoshop's 219, 0, 0.
    const ExportPlan plan = planExport(ColorProfile{}, Assign::None, ExportSpace::AdobeRgb);
    REQUIRE(plan.converts());
    const auto v = through(plan, 255.0f, 0.0f, 0.0f);
    CHECK(v[0] == Catch::Approx(219.0).margin(0.6));
    CHECK(v[1] == Catch::Approx(0.0).margin(0.6));
    CHECK(v[2] == Catch::Approx(0.0).margin(0.6));
  }
  {
    // Display P3 file -> sRGB: a conversion, the sRGB profile written.
    const ExportPlan plan = planExport(profileOf(Known::DisplayP3), Assign::None, ExportSpace::Srgb);
    CHECK(plan.converts());
    CHECK(plan.embed == Known::Srgb);
    CHECK(!plan.carrySource);
  }
}

TEST_CASE("export_space: aPictureThatIsAlreadyTheTargetIsNotConverted", "[export_space]")
{
  {
    // Untagged is sRGB: nothing to convert, but a person who picked sRGB gets an sRGB file that says so.
    const ExportPlan plan = planExport(ColorProfile{}, Assign::None, ExportSpace::Srgb);
    CHECK(!plan.converts());
    CHECK(plan.embed == Known::Srgb);
    CHECK(!plan.carrySource);
  }
  for (const ColorProfile &own : {profileOf(Known::DisplayP3), profileOf(Known::Srgb, Origin::PngSrgb)})
  {
    // Its own embedded profile already says so: kept as it is rather than swapped for ours.
    const ExportSpace space = own.known == Known::Srgb ? ExportSpace::Srgb : ExportSpace::DisplayP3;
    const ExportPlan plan = planExport(own, Assign::None, space);
    CHECK(!plan.converts());
    CHECK(plan.carrySource);
    CHECK(plan.embed == Known::Other);
  }
  {
    // A hint (EXIF) is not a profile: that one is written.
    const ExportPlan plan = planExport(profileOf(Known::Srgb, Origin::ExifSrgb), Assign::None, ExportSpace::Srgb);
    CHECK(plan.embed == Known::Srgb);
    CHECK(!plan.carrySource);
  }
  {
    // An assignment is not a profile either, even when it matches the target.
    const ExportPlan plan = planExport(ColorProfile{}, Assign::DisplayP3, ExportSpace::DisplayP3);
    CHECK(!plan.converts());
    CHECK(plan.embed == Known::DisplayP3);
    CHECK(!plan.carrySource);
  }
}

TEST_CASE("export_space: interpretAsDecidesWhatIsConverted", "[export_space]")
{
  // The same Adobe RGB file, taken as itself or assigned Display P3, converts differently into sRGB.
  const ColorProfile file = profileOf(Known::AdobeRgb);
  const ExportPlan asIs = planExport(file, Assign::None, ExportSpace::Srgb);
  const ExportPlan assigned = planExport(file, Assign::DisplayP3, ExportSpace::Srgb);
  REQUIRE(asIs.converts());
  REQUIRE(assigned.converts());
  const auto a = through(asIs, 200.0f, 100.0f, 50.0f);
  const auto b = through(assigned, 200.0f, 100.0f, 50.0f);
  CHECK(std::fabs(a[0] - b[0]) + std::fabs(a[1] - b[1]) + std::fabs(a[2] - b[2]) > 5.0f);
  // And an assignment of the target's own kind on a file of another kind converts FROM the assignment.
  const ExportPlan same = planExport(file, Assign::Srgb, ExportSpace::Srgb);
  CHECK(!same.converts()); // taken as sRGB, written as sRGB
  CHECK(same.embed == Known::Srgb);
}

TEST_CASE("export_space: anUnreadableProfileIsTakenAsSrgb", "[export_space]")
{
  const ExportPlan p3 = planExport(unreadable(), Assign::None, ExportSpace::DisplayP3);
  CHECK(p3.sourceUnreadable);
  REQUIRE(p3.converts());
  const auto v = through(p3, 255.0f, 0.0f, 0.0f); // the same numbers as sRGB red
  CHECK(v[0] == Catch::Approx(0.9175 * 255.0).margin(0.6));

  const ExportPlan srgb = planExport(unreadable(), Assign::None, ExportSpace::Srgb);
  CHECK(srgb.sourceUnreadable);
  CHECK(!srgb.converts());
  CHECK(srgb.embed == Known::Srgb); // its bytes are not carried as "sRGB": nobody knows what they are
  CHECK(!srgb.carrySource);

  // The person said what it is: nothing is unreadable about the picture any more.
  CHECK(!planExport(unreadable(), Assign::DisplayP3, ExportSpace::Srgb).sourceUnreadable);
}

TEST_CASE("export_space: aBrokenSourceIsAProblemNotAMislabeledFile", "[export_space]")
{
  ColorProfile broken = profileOf(Known::DisplayP3);
  broken.space.toXyz[0] = std::numeric_limits<double>::quiet_NaN();
  const ExportPlan plan = planExport(broken, Assign::None, ExportSpace::Srgb);
  CHECK(!plan.problem.empty());
  CHECK(plan.transform == nullptr);
  // Keep source never builds a conversion, so it has nothing to fail at.
  CHECK(planExport(broken, Assign::None, ExportSpace::KeepSource).problem.empty());
}
} // namespace export_space_cases
