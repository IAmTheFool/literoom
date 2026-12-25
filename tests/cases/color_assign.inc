// cases/color_assign.inc: the "Interpret as" choice as pure values and sidecar text
// (color/color_assign.hpp, and the "color" key in io/sidecar.hpp).

namespace color_assign_cases
{
using color::Assign;

static std::string fileWith(Assign a)
{
  return sidecarFileText("p.jpg", 100, 80, sidecarEditsToJson(SidecarEdits{}), PhotoMeta{}, SnapshotList{}, a);
}
static Assign assignIn(const std::string &text)
{
  SidecarHead head;
  REQUIRE(sidecarCheckText(text, 100, 80, &head) == SidecarCheck::Ok);
  return sidecarColorFromRoot(head.root);
}

TEST_CASE("color_assign: everyChoiceRoundTripsAndNoneWritesNothing", "[color_assign]")
{
  for (Assign a : {Assign::Srgb, Assign::DisplayP3, Assign::AdobeRgb})
    CHECK(assignIn(fileWith(a)) == a);
  CHECK(fileWith(Assign::None).find("\"color\"") == std::string::npos);
}

TEST_CASE("color_assign: anythingUnknownLoadsAsNone", "[color_assign]")
{
  for (const char *value : {"\"color\":{\"assign\":\"proPhoto\"}", "\"color\":{\"assign\":3}",
                            "\"color\":{}", "\"color\":\"srgb\""})
  {
    std::string text = fileWith(Assign::None);
    text.insert(1, std::string(value) + ",");
    INFO(text);
    CHECK(assignIn(text) == Assign::None);
  }
}

TEST_CASE("color_assign: syncAndBatchRatingKeepIt", "[color_assign]")
{
  const std::string old = fileWith(Assign::AdobeRgb);
  std::string out, err;
  const SidecarEdits look;
  REQUIRE(sidecarSyncLook(old, "p.jpg", 100, 80, look.values, look.curves, look.mix, look.grade, look.lut, look.parametric, look.points, &out, &err));
  CHECK(assignIn(out) == Assign::AdobeRgb);
  MetaPatch patch;
  patch.rating = 4;
  PhotoMeta after;
  REQUIRE(sidecarPatchMeta(old, "p.jpg", 100, 80, patch, &out, &after, &err));
  CHECK(assignIn(out) == Assign::AdobeRgb);
}

TEST_CASE("color_assign: patchingTheChoiceKeepsTheRest", "[color_assign]")
{
  PhotoMeta meta;
  meta.rating = 5;
  const std::string old = sidecarFileText("p.jpg", 100, 80, sidecarEditsToJson(SidecarEdits{}), meta);
  std::string out, err;
  REQUIRE(sidecarPatchColor(old, "p.jpg", 100, 80, Assign::DisplayP3, &out, &err));
  CHECK(assignIn(out) == Assign::DisplayP3);
  CHECK(sidecarScan(out).meta.rating == 5);
  CHECK_FALSE(sidecarScan(out).edited); // a choice alone is not an edit
  CHECK_FALSE(sidecarPatchColor("not json", "p.jpg", 100, 80, Assign::Srgb, &out, &err));
}

TEST_CASE("color_assign: effectiveProfile", "[color_assign]")
{
  color::ColorProfile unread;
  unread.origin = color::Origin::IccUnread;
  unread.known = color::Known::Other;
  unread.supported = false;
  CHECK(color::effectiveProfile(unread, Assign::None).known == color::Known::Srgb);
  const color::ColorProfile chosen = color::effectiveProfile(unread, Assign::AdobeRgb);
  CHECK(chosen.known == color::Known::AdobeRgb);
  CHECK(chosen.origin == color::Origin::Assigned);
  CHECK(chosen.supported);
  CHECK(chosen.icc.empty());
}
} // namespace color_assign_cases
