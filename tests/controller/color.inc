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

// ---- what the screen shows

static std::shared_ptr<const cms::Transform> p3ToSrgb()
{
  return std::make_shared<const cms::Transform>(
      cms::build(color::makeSpace(color::Known::DisplayP3), color::srgbSpace()));
}

TEST_CASE("color: an sRGB picture is shown exactly as before", "[color_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png")));
  REQUIRE(r.settle());
  EditorState &e = r.state().editor;
  CHECK(displayTransformOf(e)->identity);
  REQUIRE(e.chain.image);
  CHECK(e.chain.image->pixels == narrowImage(*e.chain.source).pixels);
  CHECK(r.status().find("Converted") == std::string::npos);
}

TEST_CASE("color: Interpret as converts the picture, the Before view and the notice", "[color_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png")));
  REQUIRE(r.settle());
  EditorState &e = r.state().editor;
  const auto before = e.chain.image;

  r.ctl().photo.setColorAssign(Assign::DisplayP3);
  REQUIRE(r.settle());
  CHECK_FALSE(displayTransformOf(e)->identity);
  REQUIRE(e.chain.image);
  CHECK(e.chain.image != before); // rendered again

  OutputTransform ot;
  ot.cms = p3ToSrgb();
  const auto want = displayCopy(*e.chain.source, ot); // no edits: the render is the conversion alone
  CHECK(e.chain.image->pixels == want->pixels);
  CHECK_FALSE(e.chain.image->pixels == narrowImage(*e.chain.source).pixels);

  // The notice says what is assumed, after the re-render cleared the line.
  CHECK(has(r.status(), "Interpreted as Display P3"));
  CHECK(has(r.status(), "Converted for display"));

  // The Before view (built while comparing, every frame) is in the same colors.
  r.ctl().viewport.toggleBefore();
  REQUIRE(e.view.compare == CompareMode::Before);
  r.ctl().viewport.refreshBeforeView();
  REQUIRE(e.chain.beforeView);
  CHECK(e.chain.beforeView->pixels == want->pixels);

  // Back to the file's own profile: the picture is the file's numbers again, and so is Before.
  r.ctl().photo.setColorAssign(Assign::None);
  REQUIRE(r.settle());
  CHECK(e.chain.image->pixels == narrowImage(*e.chain.source).pixels);
  r.ctl().viewport.refreshBeforeView();
  CHECK(e.chain.beforeView->pixels == narrowImage(*e.chain.source).pixels);
}

TEST_CASE("color: the conversion is cached per picture, choice and display", "[color_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png")));
  EditorState &e = r.state().editor;
  const auto t1 = displayTransformOf(e);
  CHECK(displayTransformOf(e) == t1); // the same object while nothing changes
  const uint64_t builds = e.display.builds;

  r.ctl().photo.setColorAssign(Assign::AdobeRgb);
  CHECK(displayTransformOf(e) != t1);
  CHECK(e.display.builds == builds + 1);

  ++e.display.targetVersion; 
  displayTransformOf(e);
  CHECK(e.display.builds == builds + 2);

  REQUIRE(r.openNow(r.placePng("b.png", 24, 24)));
  displayTransformOf(e);
  CHECK(e.display.builds == builds + 3);
  REQUIRE(r.settle());
}

TEST_CASE("color: the export's color space is a setting, and the open picture is exported with its choice", "[color_controller]")
{
  HeadlessApp r;
  const std::string a = r.placePng("a.png", 24, 16);
  REQUIRE(r.openNow(a));
  auto &x = r.ctl().exporter;
  const auto version = r.state().editor.adjust.version();

  CHECK(x.colorSpace() == color::ExportSpace::KeepSource); // today's behavior is the default
  x.setColorSpace(color::ExportSpace::Srgb);
  CHECK(x.colorSpace() == color::ExportSpace::Srgb);
  CHECK(r.state().editor.adjust.version() == version); // a setting, not an edit
  CHECK_FALSE(r.ctl().editor.canUndo());

  // "Interpret as: Display P3", then export as sRGB: converted FROM Display P3, and the status line says so.
  r.ctl().photo.setColorAssign(Assign::DisplayP3);
  x.setFormat(ExportController::Format::Png);
  r.dlg->saveFileAnswer = r.folder.path("out.png");
  x.exportImage();
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK(has(r.status(), "converted to sRGB"));
  CHECK_FALSE(r.statusIsError());
  color::ColorProfile written;
  REQUIRE(color_tag::profileOfFile(r.folder.path("out.png"), &written));
  CHECK(written.origin == color::Origin::PngSrgb);

  // Keep source with the same choice writes the choice as the file's profile, converting nothing.
  x.setColorSpace(color::ExportSpace::KeepSource);
  r.dlg->saveFileAnswer = r.folder.path("kept.png");
  x.exportImage();
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK(has(r.status(), "Display P3 profile written"));
  REQUIRE(color_tag::profileOfFile(r.folder.path("kept.png"), &written));
  CHECK(written.known == color::Known::DisplayP3);
  REQUIRE(r.settle());
}

} // namespace color_controller_cases
