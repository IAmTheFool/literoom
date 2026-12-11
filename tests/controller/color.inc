// controller/color.inc - included from controller_test.cpp. The Info pane's
// "Interpret as" (PhotoRecord::setColorAssign), and where it is saved: always
// the ORIGINAL's sidecar, also while a virtual copy is open.

namespace color_controller_cases
{
using color::Assign;
using fixture::HeadlessApp;

std::string side(const std::string &img) { return img + kSidecarExt; }
Assign shown(HeadlessApp &r) { return r.state().editor.photo.assign; }
bool has(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

TEST_CASE("color: the choice is saved, survives reopening and is not an edit", "[color_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  const std::string b = r.placePng("b.png", 24, 24);
  REQUIRE(r.openNow(a));
  const auto version = r.state().editor.adjust.version();

  r.ctl().photo.setColorAssign(Assign::DisplayP3);
  CHECK(has(r.status(), "Interpreted as Display P3"));
  CHECK(r.state().editor.adjust.version() == version);
  CHECK_FALSE(r.ctl().editor.canUndo());
  CHECK(r.ctl().photo.currentColorProfile().known == color::Known::DisplayP3);
  REQUIRE(r.settle());
  CHECK(has(r.folder.read(side("a.png")), "displayP3"));

  REQUIRE(r.openNow(b));
  CHECK(shown(r) == Assign::None); // does not leak to the next picture
  REQUIRE(r.openNow(a));
  CHECK(shown(r) == Assign::DisplayP3);

  r.ctl().photo.setColorAssign(Assign::None);
  REQUIRE(r.settle());
  CHECK_FALSE(has(r.folder.read(side("a.png")), "displayP3"));
}

TEST_CASE("color: a virtual copy reads and writes the original's sidecar", "[color_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.open(a));
  r.ctl().photo.setColorAssign(Assign::AdobeRgb);
  r.ctl().photo.ratePhoto(3);

  r.ctl().library.createVirtualCopy();
  REQUIRE(r.settle());
  REQUIRE(vcCopyOf(r.state().editor.imagePath) == 1);
  CHECK(shown(r) == Assign::AdobeRgb); // inherited from the file
  CHECK_FALSE(has(r.folder.read("a.png.vc1.literoom.json"), "\"color\""));

  r.ctl().photo.setColorAssign(Assign::Srgb);
  CHECK(shown(r) == Assign::Srgb);
  const std::string original = r.folder.read(side("a.png"));
  CHECK(readColorAssign(a) == Assign::Srgb);
  CHECK(sidecarScan(original).meta.rating == 3); // the rest of the file is kept
  r.ctl().photo.ratePhoto(1); // saves the copy's own file
  REQUIRE(r.settle());
  CHECK_FALSE(has(r.folder.read("a.png.vc1.literoom.json"), "\"color\""));

  REQUIRE(r.openNow(a));
  CHECK(shown(r) == Assign::Srgb);
}

TEST_CASE("color: a copy never overwrites an original's file it cannot read", "[color_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png");
  REQUIRE(r.open(a));
  r.ctl().library.createVirtualCopy();
  REQUIRE(r.settle());
  r.folder.writeText(side("a.png"), "not json");

  r.ctl().photo.setColorAssign(Assign::DisplayP3);
  CHECK(r.statusIsError());
  CHECK(shown(r) == Assign::None);
  CHECK(r.folder.read(side("a.png")) == "not json");
}
} // namespace color_controller_cases
