// cases/clone_spots.inc - clone spots: pixels, persistence, undo, export.

namespace
{
  // Gray 100x100 with a white dot at (25, 50).
  std::shared_ptr<Image16> dotPicture()
  {
    auto img = std::make_shared<Image16>(100, 100);
    for (size_t i = 0; i < img->pixels.size(); i += 4)
    {
      img->pixels[i] = img->pixels[i + 1] = img->pixels[i + 2] = 20000;
      img->pixels[i + 3] = 65535;
    }
    for (int y = 47; y < 53; ++y)
      for (int x = 22; x < 28; ++x)
        for (int c = 0; c < 3; ++c)
          img->pixels[(static_cast<size_t>(y) * 100 + x) * 4 + c] = 65535;
    return img;
  }
  const CloneSpot kCoverDot{0.25f, 0.5f, 0.75f, 0.5f, 0.1f, 0.2f, 1.0f};
}

TEST_CASE("clone_spots: covers the spot and leaves the source picture alone", "[clone_spots]")
{
  const auto img = dotPicture();
  CHECK(applyCloneSpots(img, {}) == img);
  const auto out = applyCloneSpots(img, {kCoverDot});
  REQUIRE(out != img);
  const size_t dot = (static_cast<size_t>(50) * 100 + 25) * 4;
  CHECK(out->pixels[dot] == 20000);
  CHECK(img->pixels[dot] == 65535);
  CHECK(out->pixels[0] == 20000);
  CloneSpot half = kCoverDot;
  half.opacity = 0.5f;
  const auto h = applyCloneSpots(img, {half});
  CHECK(h->pixels[dot] > 40000);
  CHECK(h->pixels[dot] < 45000);
}

TEST_CASE("clone_spots: saved, undone and exported", "[clone_spots]")
{
  SidecarEdits e, back;
  e.spots = {kCoverDot};
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 100, 100, &back));
  CHECK(back.spots == e.spots);
  CHECK(sidecarEditsToJson(SidecarEdits{}).find("clone") == nullptr);

  AdjustmentSet set;
  set.reset();
  set.setSpots(e.spots, -1);
  CHECK(set.historyLabel(1) == "Clone: Add Spot");
  set.undo();
  CHECK(set.spots().empty());

  ExportGeometry g;
  g.spots = e.spots;
  const auto src = export_render_detail::buildSource(dotPicture(), g, nullptr, 0);
  CHECK(src->pixels[(static_cast<size_t>(50) * 100 + 25) * 4] == 20000);
}

TEST_CASE("clone_spots: heal takes the source's detail and the target's tone", "[clone_spots]")
{
  // The right half is brighter than the left, where the dot is.
  const auto img = dotPicture();
  for (int y = 0; y < 100; ++y)
    for (int x = 50; x < 100; ++x)
      for (int c = 0; c < 3; ++c)
        img->pixels[(static_cast<size_t>(y) * 100 + x) * 4 + c] = 40000;
  const size_t dot = (static_cast<size_t>(50) * 100 + 25) * 4;
  CHECK(applyCloneSpots(img, {kCoverDot})->pixels[dot] == 40000);
  CloneSpot heal = kCoverDot;
  heal.heal = true;
  const auto out = applyCloneSpots(img, {heal});
  CHECK(std::abs(static_cast<int>(out->pixels[dot]) - 20000) < 100);

  SidecarEdits e, back;
  e.spots = {heal};
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 100, 100, &back));
  CHECK(back.spots == e.spots);
}

TEST_CASE("clone_spots: the automatic source matches and avoids other blemishes", "[clone_spots]")
{
  // Left half 20000, right half 40000. The spot is just left of the edge.
  auto img = std::make_shared<Image16>(200, 200);
  for (int y = 0; y < 200; ++y)
    for (int x = 0; x < 200; ++x)
      for (int c = 0; c < 4; ++c)
        img->pixels[(static_cast<size_t>(y) * 200 + x) * 4 + c] =
            c == 3 ? 65535 : (x < 100 ? 20000 : 40000);
  CloneSpot s;
  s.x = 0.4f;
  s.y = 0.5f;
  s.radius = 0.04f;
  REQUIRE(findCloneSource(*img, s, {}));
  CHECK(s.sx * 200 + 8 <= 100); // wholly on the same side
  CHECK(std::hypot((s.sx - s.x) * 200, (s.sy - s.y) * 200) >= 16.0f);

  // Another spot sits on the first choice: it is not copied from.
  CloneSpot other = s;
  other.x = s.sx;
  other.y = s.sy;
  CloneSpot again = s;
  REQUIRE(findCloneSource(*img, again, {other}));
  CHECK(std::hypot((again.sx - other.x) * 200, (again.sy - other.y) * 200) >= 16.0f);

  // Too big to fit anywhere: untouched.
  CloneSpot huge = s;
  huge.radius = 0.25f;
  CHECK(!findCloneSource(*img, huge, {}));
  CHECK(huge == CloneSpot{s.x, s.y, s.sx, s.sy, 0.25f});
}
