// cases/lens_db.inc - the lens database reader (on a made-up lens, so no download is needed).

namespace
{
  lensdb::Database sampleLensDb()
  {
    lensdb::Database db;
    lensdb::addXml(db, R"(<!DOCTYPE lensdatabase SYSTEM "x.dtd"><lensdatabase version="2">
      <!-- comment --> <mount><name>Test M</name></mount>
      <camera><maker>Acme</maker><model>Acme One</model><mount>Test M</mount><cropfactor>1.5</cropfactor></camera>
      <lens><maker>Acme</maker><model>18-55mm f/3.5-5.6 II</model><mount>Test M</mount><cropfactor>1.5</cropfactor>
        <calibration>
          <distortion model="ptlens" focal="18" a="0.02" b="-0.06" c="0.01"/>
          <distortion model="ptlens" focal="55" a="0" b="0.01" c="0"/>
          <tca model="linear" focal="18" kr="1.001" kb="0.999"/>
          <vignetting model="pa" focal="18" aperture="3.5" distance="1000" k1="-1" k2="0.5" k3="-0.1"/>
        </calibration></lens></lensdatabase>)");
    return db;
  }
}

TEST_CASE("lens_db: reads, matches and makes a profile", "[lens_db]")
{
  const lensdb::Database db = sampleLensDb();
  REQUIRE(db.lenses.size() == 1);
  CHECK(db.lenses[0].minFocal == 18.0f);
  CHECK(db.lenses[0].maxFocal == 55.0f);
  const lensdb::Camera *cam = lensdb::findCamera(db, "ACME CORPORATION", "Acme One");
  REQUIRE(cam);
  CHECK(!lensdb::findCamera(db, "Acme", "Two"));
  const lensdb::Lens *lens = lensdb::findLens(db, *cam, "18-55mm F3.5-5.6 II");
  REQUIRE(lens);
  CHECK(!lensdb::findLens(db, *cam, "18-55mm F3.5-5.6"));  // another generation
  CHECK(!lensdb::findLens(db, *cam, "18-135mm F3.5-5.6 II"));

  LensProfile p;
  REQUIRE(lensdb::makeProfile(*lens, cam->crop, 24, 3.5f, p));
  CHECK(p.dist == LensProfile::kPtLens);
  CHECK(p.tca == LensProfile::kLinear);
  CHECK(p.vignette);
  CHECK(p.devignette(0.5f) > 1.0f);
  CHECK(!lensdb::makeProfile(*lens, 1.0f, 24, 3.5f, p)); // measured on a smaller sensor

  SidecarEdits e, back;
  e.lens.profile = p;
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 200, 100, &back));
  CHECK(back.lens == e.lens);

  LensFix f;
  f.profile = p;
  const auto img = linePicture();
  const auto out = applyLensFix(img, f);
  CHECK(out->pixels != img->pixels);
  for (size_t i = 3; i < out->pixels.size(); i += 4)
    REQUIRE(out->pixels[i] == 65535);
}

TEST_CASE("lens_db: the manual list, and camera data from a TIFF block", "[lens_db]")
{
  const lensdb::Database db = sampleLensDb();
  const lensdb::Camera *cam = lensdb::findCamera(db, "Acme", "Acme One");
  // A name that matches nothing still lists what fits.
  CHECK(lensdb::candidates(db, cam, "18.0-55.0 mm", 24).size() == 1);
  CHECK(lensdb::candidates(db, nullptr, "", 0).size() == 1);
  CHECK(lensdb::candidates(db, cam, "", 200).empty());

  LensChoices c;
  c.crop = cam->crop;
  LensProfile p;
  std::string error;
  CHECK(!lensProfileFromChoice(c, db.lenses[0], p, error)); // a zoom with no focal length
  c.focal = 30;
  CHECK(lensProfileFromChoice(c, db.lenses[0], p, error));

  // Little-endian TIFF with one tag: Model = "Cam".
  std::vector<uint8_t> tiff = {'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x10, 1,
                               2,   0,   4,  0, 0, 0, 'C', 'a', 'm', 0, 0, 0, 0, 0};
  exif::PhotoInfo info;
  REQUIRE(exif::readPhotoInfoTiff(tiff, &info));
  CHECK(info.model == "Cam");
  std::vector<uint8_t> junk = {1, 2, 3};
  CHECK(!exif::readPhotoInfoTiff(junk, &info));
}
