// controller/picker.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// picker_cases.
//
// Characterization of the two one-click tools in EditorController: Auto Tone (the A
// key, the Adjust pane's button) and the white-balance picker (the W key, the
// Adjust pane's button, a click on the picture). The maths is solveAutoTone /
// solveWhiteBalance (engine tests); what is pinned here is the controller's part:
// when each is allowed, what it measures (`source`, not the shown picture), what
// it writes (ONE undo step, set absolutely so a second press is a no-op), and the
// status line the user reads for every way it can end.
//
// A white-balance pick needs a picture with a known colour cast, so those cases
// hand the editor an Image16 they built (no file to decode), flat in one colour.

#include <string>

namespace picker_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const EditorState &ed(HeadlessApp &r) { return r.state().editor; }

// A picture of one flat colour (8-bit values, widened exactly as a decoded 8-bit
// file is), adopted the way File > Open adopts a decoded one.
void adoptFlat(HeadlessApp &r, int r8, int g8, int b8, int w = 32, int h = 32)
{
  auto img = std::make_shared<Image16>(w, h);
  for (size_t i = 0; i < img->pixelCount(); ++i)
  {
    img->pixels[i * 4 + 0] = static_cast<uint16_t>(r8 * 257);
    img->pixels[i * 4 + 1] = static_cast<uint16_t>(g8 * 257);
    img->pixels[i * 4 + 2] = static_cast<uint16_t>(b8 * 257);
    img->pixels[i * 4 + 3] = 65535;
  }
  DecodeResult res;
  res.path = r.folder.path("flat.png");
  res.image = img;
  r.ctl().editor.adoptDecoded(std::move(res));
  REQUIRE(r.settle());
  REQUIRE(r.ctl().editor.hasPicture());
}

// The middle of the picture, as the canvas-local position the tool is handed.
void centre(HeadlessApp &r, float &lx, float &ly)
{
  lx = ed(r).docWidth() / 2 * ed(r).view.zoom;
  ly = ed(r).docHeight() / 2 * ed(r).view.zoom;
}

// ---- Auto Tone

TEST_CASE("picker: Auto Tone with no picture does nothing", "[picker_controller]")
{
  HeadlessApp r;
  r.ctl().picker.autoTone();
  CHECK(r.status().empty());
  CHECK_FALSE(r.ctl().editor.canUndo());
}

TEST_CASE("picker: Auto Tone is ONE undo step and pressing it twice is a no-op", "[picker_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.clearStatus();
  const size_t before = ed(r).adjust.historySize();

  r.ctl().picker.autoTone();
  CHECK_FALSE(r.statusIsError());
  CHECK(r.status().find("Auto Tone: Exposure ") == 0);
  CHECK(ed(r).adjust.historySize() == before + 1); // all four sliders in one step
  CHECK(ed(r).chain.adjustDirty);                  // re-rendered through the normal path
  REQUIRE(r.settle());

  r.ctl().picker.autoTone();
  CHECK(r.status() == "Auto Tone: the tone is already set for this picture");
  CHECK_FALSE(r.statusIsError());
  CHECK(ed(r).adjust.historySize() == before + 1); // nothing added
}

TEST_CASE("picker: Auto Tone measures the picture, not the sliders", "[picker_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().picker.autoTone();
  const float e0 = ed(r).adjust.get(AdjId::Exposure);
  const float c0 = ed(r).adjust.get(AdjId::Contrast);
  const float w0 = ed(r).adjust.get(AdjId::Whites);
  const float b0 = ed(r).adjust.get(AdjId::Blacks);
  REQUIRE(r.settle());

  r.ctl().editor.undo(); // back to Original
  r.ctl().editor.setAdjustment(AdjId::Exposure, 2.5f); // a very different slider position
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  r.ctl().picker.autoTone();

  CHECK(ed(r).adjust.get(AdjId::Exposure) == Approx(e0).margin(1e-4)); // same answer: it set the values
  CHECK(ed(r).adjust.get(AdjId::Contrast) == Approx(c0).margin(1e-4)); // absolutely, from `source`
  CHECK(ed(r).adjust.get(AdjId::Whites) == Approx(w0).margin(1e-4));
  CHECK(ed(r).adjust.get(AdjId::Blacks) == Approx(b0).margin(1e-4));
}

TEST_CASE("picker: Auto Tone says so when a picture has no tonal range", "[picker_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("flat.png", 32, 32, 8, true))); // one uniform colour
  const size_t before = ed(r).adjust.historySize();
  r.ctl().picker.autoTone();
  CHECK(r.statusIsError());
  CHECK(r.status() == "Auto Tone: this picture has almost no tonal range to adjust");
  CHECK(ed(r).adjust.historySize() == before);
}

TEST_CASE("picker: Auto Tone waits for a drag and for a geometry job", "[picker_controller][threaded]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.clearStatus();
  r.state().editor.chain.dragging = true; // a slider is being dragged
  r.ctl().picker.autoTone();
  CHECK(r.status().empty()); // silently ignored
  CHECK_FALSE(r.ctl().editor.canUndo());
  r.state().editor.chain.dragging = false;

  // A large picture: Apply Crop goes to the geometry worker and takes a moment.
  HeadlessApp big;
  REQUIRE(big.openNow(big.placePng("big.png", 1700, 400)));
  big.ctl().ui.showActivity(kCropActivity);
  CropUi &c = big.state().editor.crop;
  c.l = 100; c.t = 50; c.r = 900; c.b = 350;
  big.ctl().editor.applyCrop();
  REQUIRE(big.ctl().chain.geometryBusy());
  big.ctl().picker.autoTone();
  CHECK(big.statusIsError());
  CHECK(big.status() == "Wait for the changes to finish applying");
  REQUIRE(big.settle());
}

// ---- White-balance picker: arming

TEST_CASE("picker: the picker arms on a shown picture, opens Adjust, and toggles off", "[picker_controller]")
{
  HeadlessApp r;
  r.ctl().picker.toggleWbPicker();
  CHECK_FALSE(ed(r).wbPicking); // no picture: nothing to pick from

  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));
  r.ctl().ui.showActivity(kCropActivity);
  r.ctl().picker.toggleWbPicker();
  CHECK(ed(r).wbPicking);
  CHECK(r.ctl().picker.wbPickerActive());
  CHECK(r.state().ui.activeActivity == kAdjustActivity); // armed from another tab: Adjust opens
  CHECK(r.status() == "White balance: click a neutral gray in the picture (Esc cancels)");
  CHECK_FALSE(r.statusIsError());

  r.ctl().picker.toggleWbPicker(); // second press disarms
  CHECK_FALSE(ed(r).wbPicking);
  CHECK(r.status().empty());
}

TEST_CASE("picker: it will not arm while comparing or while a slider is dragged", "[picker_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));

  r.ctl().viewport.toggleBefore();
  r.ctl().picker.toggleWbPicker();
  CHECK_FALSE(ed(r).wbPicking);
  CHECK(r.statusIsError());
  CHECK(r.status() == "Leave Before / After to pick a white balance");
  r.ctl().viewport.toggleBefore(); // back to the edited picture

  r.ctl().ui.clearStatus();
  r.state().editor.chain.dragging = true;
  r.ctl().picker.toggleWbPicker();
  CHECK_FALSE(ed(r).wbPicking);
  CHECK(r.status().empty());
}

TEST_CASE("picker: an armed picker disarms itself when it stops making sense, and Esc never arms",
          "[picker_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 64, 48)));

  r.ctl().ui.clearStatus(); // (the open's "Color:" notice is still showing)
  r.ctl().picker.cancelWbPicker(); // Esc with nothing armed
  CHECK_FALSE(ed(r).wbPicking);
  CHECK(r.status().empty());

  r.ctl().picker.toggleWbPicker();
  REQUIRE(r.ctl().picker.wbPickerActive());
  r.ctl().viewport.toggleSplit(); // comparing: the picker has no picture to read
  CHECK_FALSE(r.ctl().picker.wbPickerActive());
  CHECK_FALSE(ed(r).wbPicking); // and it stays off when Before / After ends
  r.ctl().viewport.toggleSplit();
  CHECK_FALSE(r.ctl().picker.wbPickerActive());

  r.ctl().picker.toggleWbPicker();
  r.ctl().picker.cancelWbPicker(); // Esc disarms it
  CHECK_FALSE(ed(r).wbPicking);
  CHECK(r.status().empty());
}

// ---- White-balance picker: a click

TEST_CASE("picker: a click is only consumed while armed", "[picker_controller]")
{
  HeadlessApp r;
  adoptFlat(r, 200, 180, 160);
  float lx, ly;
  centre(r, lx, ly);
  CHECK_FALSE(r.ctl().picker.wbPress(lx, ly)); // not armed: the crop and mask tools may have it
}

TEST_CASE("picker: a pick on a coloured gray sets the white balance in ONE undo step and disarms", "[picker_controller]")
{
  HeadlessApp r;
  adoptFlat(r, 200, 180, 160); // a warm gray
  const float t0 = ed(r).adjust.get(AdjId::Temperature);
  const float n0 = ed(r).adjust.get(AdjId::Tint);
  const size_t before = ed(r).adjust.historySize();

  r.ctl().picker.toggleWbPicker();
  float lx, ly;
  centre(r, lx, ly);
  CHECK(r.ctl().picker.wbPress(lx, ly));

  CHECK_FALSE(ed(r).wbPicking); // a pick that worked disarms
  CHECK_FALSE(r.statusIsError());
  CHECK(r.status().find("White balance: Temperature ") == 0);
  CHECK(ed(r).adjust.historySize() == before + 1);
  CHECK(ed(r).adjust.get(AdjId::Temperature) != Approx(t0).margin(1e-4)); // it cooled the picture
  CHECK(ed(r).chain.adjustDirty);
  (void)n0;

  // Picking the same spot again changes nothing and says so.
  REQUIRE(r.settle());
  r.ctl().picker.toggleWbPicker();
  CHECK(r.ctl().picker.wbPress(lx, ly));
  CHECK(r.status() == "White balance is already set for that spot");
  CHECK_FALSE(r.statusIsError());
  CHECK(ed(r).adjust.historySize() == before + 1);
}

TEST_CASE("picker: a spot that cannot be used keeps the picker armed so you can try again", "[picker_controller]")
{
  HeadlessApp r;
  float lx, ly;

  adoptFlat(r, 255, 255, 255); // pure white: clipped
  r.ctl().picker.toggleWbPicker();
  centre(r, lx, ly);
  CHECK(r.ctl().picker.wbPress(lx, ly));
  CHECK(r.statusIsError());
  CHECK(r.status() == "That spot is clipped (pure white): pick a gray that is not blown out");
  CHECK(ed(r).wbPicking);
  CHECK_FALSE(r.ctl().editor.canUndo());

  adoptFlat(r, 2, 2, 2); // almost black
  r.ctl().picker.toggleWbPicker();
  centre(r, lx, ly);
  CHECK(r.ctl().picker.wbPress(lx, ly));
  CHECK(r.statusIsError());
  CHECK(r.status() == "That spot is too dark to read a color: pick a brighter gray");
  CHECK(ed(r).wbPicking);
  CHECK_FALSE(r.ctl().editor.canUndo());

  // Outside the picture: consumed, silent, still armed.
  adoptFlat(r, 200, 180, 160);
  r.ctl().picker.toggleWbPicker();
  r.ctl().ui.clearStatus();
  CHECK(r.ctl().picker.wbPress(-5.0f, -5.0f));
  CHECK(r.ctl().picker.wbPress(1.0e6f, 10.0f));
  CHECK(r.status().empty());
  CHECK(ed(r).wbPicking);
  CHECK_FALSE(r.ctl().editor.canUndo());
}

TEST_CASE("picker: the sampled colour is the patch average through the tone tables", "[picker_controller]")
{
  HeadlessApp r;
  adoptFlat(r, 200, 180, 160);
  float lx, ly, c[3] = {0, 0, 0};
  centre(r, lx, ly);

  REQUIRE(r.ctl().picker.wbSampleSpot(lx, ly, c));
  CHECK(c[0] == Approx(200.0f).margin(1.0)); // neutral tone tables: the picture's own bytes
  CHECK(c[1] == Approx(180.0f).margin(1.0));
  CHECK(c[2] == Approx(160.0f).margin(1.0));

  CHECK_FALSE(r.ctl().picker.wbSampleSpot(-1.0f, ly, c)); // outside the picture
  CHECK_FALSE(r.ctl().picker.wbSampleSpot(lx, 1.0e6f, c));

  // The corner is inside too: the 5 x 5 patch is cut to the picture, not rejected.
  CHECK(r.ctl().picker.wbSampleSpot(0.5f, 0.5f, c));
}

TEST_CASE("picker: a click while a geometry job runs is consumed and refused", "[picker_controller][threaded]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("big.png", 1700, 400)));
  r.ctl().ui.showActivity(kCropActivity);
  CropUi &cu = r.state().editor.crop;
  cu.l = 100; cu.t = 50; cu.r = 900; cu.b = 350;
  r.ctl().ui.showActivity(kAdjustActivity);
  r.ctl().picker.toggleWbPicker();
  REQUIRE(ed(r).wbPicking);
  r.ctl().ui.showActivity(kCropActivity); // (applyCrop is a Crop-pane command)
  r.ctl().editor.applyCrop();
  REQUIRE(r.ctl().chain.geometryBusy());

  r.ctl().ui.showActivity(kAdjustActivity);
  r.ctl().picker.toggleWbPicker(); // re-arm: a tab change disarmed it
  const size_t before = ed(r).adjust.historySize();
  CHECK(r.ctl().picker.wbPress(100.0f, 100.0f));
  CHECK(r.statusIsError());
  CHECK(r.status() == "Wait for the changes to finish applying");
  CHECK(ed(r).adjust.historySize() == before);
  REQUIRE(r.settle());
}
} // namespace picker_cases
