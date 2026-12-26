// cases/lens_fix.inc - manual lens correction.

namespace
{
  // Gray, 200x100, with a white column at x = 20.
  std::shared_ptr<Image16> linePicture()
  {
    auto img = std::make_shared<Image16>(200, 100);
    for (size_t i = 0; i < img->pixels.size(); ++i)
      img->pixels[i] = i % 4 == 3 ? 65535 : (i / 4 % 200 == 20 ? 60000 : 20000);
    return img;
  }
}

TEST_CASE("lens_fix: neutral is the same picture; vignetting works from the center", "[lens_fix]")
{
  const auto img = linePicture();
  CHECK(applyLensFix(img, {}) == img);
  LensFix f;
  f.vignetting = 100;
  const auto out = applyLensFix(img, f);
  REQUIRE(out != img);
  CHECK(out->pixels[0] > 30000);                               // corner
  CHECK(std::abs(out->pixels[(50 * 200 + 100) * 4] - 20000) < 10); // center
  CHECK(out->pixels[3] == 65535);
  CHECK(img->pixels[0] == 20000);
}

TEST_CASE("lens_fix: distortion moves lines without leaving empty borders", "[lens_fix]")
{
  const auto img = linePicture();
  for (float d : {100.0f, -100.0f})
  {
    LensFix f;
    f.distortion = d;
    const auto out = applyLensFix(img, f);
    CHECK(out->pixels != img->pixels);
    for (size_t i = 0; i < out->pixels.size(); i += 4)
      REQUIRE(out->pixels[i + 3] == 65535);
  }
}

TEST_CASE("lens_fix: saved, undone and exported", "[lens_fix]")
{
  SidecarEdits e, back;
  e.lens = {20, -30, 40, -50};
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 200, 100, &back));
  CHECK(back.lens == e.lens);
  CHECK(sidecarEditsToJson(SidecarEdits{}).find("lens") == nullptr);

  AdjustmentSet set;
  set.reset();
  set.setLens(e.lens, -1);
  CHECK(set.historyLabel(1) == "Lens Correction");
  set.undo();
  CHECK(set.lens().neutral());

  ExportGeometry g;
  g.lens = e.lens;
  CHECK(export_render_detail::buildSource(linePicture(), g, nullptr, 0)->pixels ==
        applyLensFix(linePicture(), e.lens)->pixels);
}
