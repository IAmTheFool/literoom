// controller/crop.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// crop_cases.
//
// Characterization of the crop tool: CropController (active, press / drag / release,
// setAspect, resetSelection: the selection) and EditorController (applyCrop,
// removeCrop and the rotation that moves a crop: the edits). The rectangle arithmetic itself (cropMove, cropResize, ...) is
// covered, without an App, by tests/cases/crop_geom.inc; what is pinned here is
// the controller's part: when the tool is live, how a press picks Move / Resize /
// New, what a pointer position means at the current zoom, what Apply stores
// (relative to the ORIGINAL, one undo step), and that the selection and the
// picture it measures are rebuilt together afterwards, on the synchronous path
// (a small picture) and on the geometry worker (a large one).
//
// Pointer positions are given in picture pixels and converted to canvas-local
// screen px with the current zoom, as the canvas tool does (cropPointerPx divides
// by zoom), so the cases do not depend on the zoom or the device scale.

#include <string>

namespace crop_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const CropUi &crop(HeadlessApp &r) { return r.state().editor.crop; }
const EditorState &ed(HeadlessApp &r) { return r.state().editor; }

// A picture opened, with the Crop pane showing (the selection is live).
void openCrop(HeadlessApp &r, int w = 64, int h = 48)
{
  const std::string a = r.placePng("a.png", static_cast<uint32_t>(w), static_cast<uint32_t>(h));
  REQUIRE(r.openNow(a));
  r.ctl().ui.showActivity(kCropActivity);
  REQUIRE(r.ctl().crop.active());
}

// The selection set directly: the arrangement for cases about what a press or an
// Apply does with a given rectangle.
void select(HeadlessApp &r, float l, float t, float rr, float b)
{
  CropUi &c = r.state().editor.crop;
  c.l = l;
  c.t = t;
  c.r = rr;
  c.b = b;
}

// Picture px -> canvas-local screen px (what the canvas hands to cropPress).
float scr(HeadlessApp &r, float px) { return px * r.state().editor.view.zoom; }

void press(HeadlessApp &r, float x, float y) { r.ctl().crop.press(scr(r, x), scr(r, y)); }
void dragTo(HeadlessApp &r, float x, float y) { r.ctl().crop.drag(scr(r, x), scr(r, y)); }
void release(HeadlessApp &r) { r.ctl().crop.release(); }

// A whole gesture.
void gesture(HeadlessApp &r, float x0, float y0, float x1, float y1)
{
  press(r, x0, y0);
  dragTo(r, x1, y1);
  release(r);
}

void checkSel(HeadlessApp &r, float l, float t, float rr, float b)
{
  const CropUi &c = crop(r);
  CHECK(c.l == Approx(l).margin(1e-3));
  CHECK(c.t == Approx(t).margin(1e-3));
  CHECK(c.r == Approx(rr).margin(1e-3));
  CHECK(c.b == Approx(b).margin(1e-3));
}

// ---- When the tool is live

TEST_CASE("crop: the tool is live only with a shown picture and the Crop pane open", "[crop_controller]")
{
  HeadlessApp r;
  r.ctl().ui.showActivity(kCropActivity);
  CHECK_FALSE(r.ctl().crop.active()); // the pane is open, but there is no picture

  const std::string a = r.placePng("a.png");
  REQUIRE(r.openNow(a));
  r.ctl().ui.showActivity(kAdjustActivity);
  CHECK_FALSE(r.ctl().crop.active()); // a picture, but another pane

  // A press with the tool not live does nothing to the selection.
  press(r, 10, 10);
  CHECK(crop(r).drag == CropUi::Drag::None);

  r.ctl().ui.showActivity(kCropActivity);
  CHECK(r.ctl().crop.active());
}

TEST_CASE("crop: a new picture starts with the whole picture selected", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r, 64, 48);
  checkSel(r, 0, 0, 64, 48);
  CHECK(crop(r).drag == CropUi::Drag::None);
  CHECK(crop(r).aspectIdx == 0); // Free
  CHECK(r.ctl().crop.aspect() == 0.0f);
}

// ---- Gestures

TEST_CASE("crop: a press on a corner resizes it and the pointer is read at the current zoom", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  press(r, 0, 0); // the top-left corner of the whole-picture selection
  CHECK(crop(r).drag == CropUi::Drag::Resize);
  CHECK(crop(r).mask == (kEdgeL | kEdgeT));
  dragTo(r, 16, 12);
  checkSel(r, 16, 12, 64, 48); // the other corner stays put
  release(r);
  CHECK(crop(r).drag == CropUi::Drag::None);

  // The same gesture at 200% still means the same picture pixels.
  r.ctl().viewport.setZoom(2.0f);
  REQUIRE(r.state().editor.view.zoom == Approx(2.0f));
  gesture(r, 16, 12, 24, 20); // top-left corner of the selection, now at 200%
  checkSel(r, 24, 20, 64, 48);
}

TEST_CASE("crop: a press in empty space starts a new selection, but a plain click keeps the old one",
          "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  select(r, 30, 20, 60, 44); // far from the top-left of the picture

  press(r, 4, 4);
  CHECK(crop(r).drag == CropUi::Drag::New);
  release(r); // clicked, never moved
  checkSel(r, 30, 20, 60, 44); // not wiped by a click

  gesture(r, 4, 4, 24, 16);
  checkSel(r, 4, 4, 24, 16); // dragged out from the anchor
}

TEST_CASE("crop: dragging inside moves the selection, keeping its size and staying in the picture", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  select(r, 16, 12, 48, 36); // 32 x 24

  press(r, 32, 24); // the middle
  CHECK(crop(r).drag == CropUi::Drag::Move);
  dragTo(r, 40, 24);
  checkSel(r, 24, 12, 56, 36);
  dragTo(r, 90, 24); // far past the right edge
  checkSel(r, 32, 12, 64, 36); // stopped at the border, same size
  release(r);
}

TEST_CASE("crop: dragging an edge resizes it and never below the minimum size", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  select(r, 16, 12, 48, 36);

  press(r, 48, 24); // the right edge, away from the corners
  CHECK(crop(r).drag == CropUi::Drag::Resize);
  CHECK(crop(r).mask == kEdgeR);
  dragTo(r, 60, 24);
  checkSel(r, 16, 12, 60, 36);
  dragTo(r, 17, 24); // past the left edge, almost
  CHECK((crop(r).r - crop(r).l) >= kCropMinPx - 1e-3f);
  CHECK(crop(r).l == Approx(16.0f)); // the far edge did not move
  release(r);
}

TEST_CASE("crop: an aspect lock fits the selection and holds while dragging", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r, 64, 48);

  r.ctl().crop.setAspect(2); // 1:1
  CHECK(r.ctl().crop.aspect() == Approx(1.0f));
  CHECK((crop(r).r - crop(r).l) == Approx(crop(r).b - crop(r).t).margin(1e-3));
  checkSel(r, 8, 0, 56, 48); // shrunk about the centre, never beyond where it was

  gesture(r, 4, 4, 40, 20); // a 36 x 16 drag...
  CHECK((crop(r).r - crop(r).l) == Approx(crop(r).b - crop(r).t).margin(1e-3)); // ...still square

  r.ctl().crop.setAspect(1); // "Original": the picture's own 64:48
  CHECK(r.ctl().crop.aspect() == Approx(64.0f / 48.0f));
}

// ---- Apply, Remove, undo

TEST_CASE("crop: Apply stores the crop as one undo step and rebuilds the picture and the selection", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  const size_t before = ed(r).adjust.historySize();
  select(r, 16, 12, 48, 36);

  r.ctl().editor.applyCrop();
  const CropRect c = ed(r).adjust.crop();
  CHECK(c.x == 16);
  CHECK(c.y == 12);
  CHECK(c.w == 32);
  CHECK(c.h == 24);
  CHECK(ed(r).adjust.historySize() == before + 1);
  REQUIRE(ed(r).chain.source != nullptr);
  CHECK(ed(r).chain.source->width == 32); // rebuilt at once: a small picture takes the synchronous path
  CHECK(ed(r).chain.source->height == 24);
  checkSel(r, 0, 0, 32, 24);       // the selection is the whole NEW picture
  CHECK_FALSE(r.ctl().chain.geometryBusy());

  r.ctl().editor.undo();
  CHECK(ed(r).adjust.crop().empty());
  CHECK(ed(r).chain.source->width == 64);
  checkSel(r, 0, 0, 64, 48); // and the selection follows the undo
}

TEST_CASE("crop: Apply with nothing to crop adds no history step", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  const size_t before = ed(r).adjust.historySize();

  r.ctl().editor.applyCrop(); // the whole picture is selected
  CHECK(ed(r).adjust.historySize() == before);
  CHECK(ed(r).adjust.crop().empty());

  select(r, 10, 10, 10.4f, 10.4f); // under one pixel
  r.ctl().editor.applyCrop();
  CHECK(ed(r).adjust.historySize() == before);
}

TEST_CASE("crop: a second crop is measured on the cropped picture but stored against the original",
          "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  select(r, 16, 12, 48, 36);
  r.ctl().editor.applyCrop();

  select(r, 4, 4, 20, 16); // in the 32 x 24 picture now showing
  r.ctl().editor.applyCrop();
  const CropRect c = ed(r).adjust.crop();
  CHECK(c.x == 20); // 16 + 4
  CHECK(c.y == 16); // 12 + 4
  CHECK(c.w == 16);
  CHECK(c.h == 12);
  CHECK(ed(r).chain.source->width == 16);
}

TEST_CASE("crop: Remove restores the whole picture as an undoable step, and does nothing without a crop",
          "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  const size_t none = ed(r).adjust.historySize();
  r.ctl().editor.removeCrop();
  CHECK(ed(r).adjust.historySize() == none); // no crop: no step

  select(r, 16, 12, 48, 36);
  r.ctl().editor.applyCrop();
  const size_t cropped = ed(r).adjust.historySize();

  r.ctl().editor.removeCrop();
  CHECK(ed(r).adjust.crop().empty());
  CHECK(ed(r).adjust.historySize() == cropped + 1);
  CHECK(ed(r).chain.source->width == 64);
  checkSel(r, 0, 0, 64, 48);

  r.ctl().editor.undo(); // Remove itself can be undone
  CHECK(ed(r).adjust.crop().w == 32);
}

// ---- With the rest of the editor

TEST_CASE("crop: a rotation carries the crop with it", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  select(r, 16, 12, 48, 36);
  r.ctl().editor.applyCrop(); // 32 x 24
  REQUIRE(ed(r).chain.source->width == 32);

  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  CHECK(ed(r).chain.source->width == 24); // the cropped picture, turned
  CHECK(ed(r).chain.source->height == 32);
  CHECK_FALSE(ed(r).adjust.crop().empty()); // still cropped
  checkSel(r, 0, 0, 24, 32);

  r.ctl().editor.undo();
  CHECK(ed(r).chain.source->width == 32);
  CHECK(ed(r).chain.source->height == 24);
}

TEST_CASE("crop: a saved crop is applied when the picture is opened again", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r);
  const std::string a = r.folder.path("a.png");
  select(r, 16, 12, 48, 36);
  r.ctl().editor.applyCrop();
  REQUIRE(r.settle()); // autosaved

  REQUIRE(r.openNow(r.placePng("zz_other.png", 24, 24)));
  CHECK(ed(r).chain.source->width == 24); // not a's
  REQUIRE(r.openNow(a));
  const CropRect c = ed(r).adjust.crop();
  CHECK(c.x == 16);
  CHECK(c.y == 12);
  CHECK(c.w == 32);
  CHECK(c.h == 24);
  REQUIRE(ed(r).chain.source != nullptr);
  CHECK(ed(r).chain.source->width == 32); // built from the saved crop, before the first frame
  CHECK(ed(r).chain.source->height == 24);
  checkSel(r, 0, 0, 32, 24);
}

// ---- The geometry worker (a picture over the large-image threshold)

TEST_CASE("crop: on a large picture Apply goes to the geometry worker and the selection follows when it lands",
          "[crop_controller][threaded]")
{
  HeadlessApp r;
  // The long side must pass 1536 px for the worker path (isLargeImage).
  openCrop(r, 1700, 400);
  REQUIRE(ed(r).chain.source != nullptr);
  REQUIRE(ed(r).chain.source->width == 1700);
  const size_t before = ed(r).adjust.historySize();

  select(r, 100, 50, 900, 350); // 800 x 300
  r.ctl().editor.applyCrop();
  CHECK(r.ctl().chain.geometryBusy()); // submitted, not done
  CHECK(ed(r).adjust.historySize() == before + 1);
  CHECK(ed(r).adjust.crop().w == 800);

  // While it runs, geometry commands are ignored rather than queued on stale sizes.
  r.ctl().editor.removeCrop();
  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  r.ctl().editor.applyCrop();
  CHECK(ed(r).adjust.historySize() == before + 1);

  REQUIRE(r.settle());
  CHECK_FALSE(r.ctl().chain.geometryBusy());
  REQUIRE(ed(r).chain.source != nullptr);
  CHECK(ed(r).chain.source->width == 800); // the new picture and the selection arrive together
  CHECK(ed(r).chain.source->height == 300);
  checkSel(r, 0, 0, 800, 300);
  CHECK(ed(r).adjust.historySize() == before + 1); // nothing slipped in meanwhile
}
// ---- CropController on its own

TEST_CASE("crop: the selection tool needs only a State, no App and no workers", "[crop_controller]")
{
  State st;
  CropController tool(st);
  CHECK_FALSE(tool.active()); // no picture, no pane

  // A shown 64 x 48 picture and the Crop pane, set up by hand.
  st.editor.chain.image = std::make_shared<CanvasImage>(64, 48);
  st.editor.chain.source = std::make_shared<Image16>(64, 48);
  st.ui.activeActivity = kCropActivity;
  REQUIRE(tool.active());
  CHECK(cropToolActive(st)); // the free function MaskController uses

  tool.resetSelection();
  CHECK(st.editor.crop.l == Approx(0.0f));
  CHECK(st.editor.crop.r == Approx(64.0f));
  CHECK(st.editor.crop.b == Approx(48.0f));

  tool.press(0, 0); // the top-left corner
  tool.drag(16, 12);
  tool.release();
  CHECK(st.editor.crop.l == Approx(16.0f));
  CHECK(st.editor.crop.t == Approx(12.0f));
  CHECK(st.editor.crop.drag == CropUi::Drag::None);
}

TEST_CASE("crop: a press closes an open menu even when the tool is not live", "[crop_controller]")
{
  HeadlessApp r; // no picture: the tool is not live
  r.state().ui.openMenu = 3;
  r.ctl().crop.press(10, 10);
  CHECK(r.state().ui.openMenu == -1); // the canvas swallowed the press: the menu closes
  CHECK(crop(r).drag == CropUi::Drag::None);
}

TEST_CASE("crop: resetting the selection fits the whole picture to the aspect lock", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r, 64, 48);
  r.ctl().crop.setAspect(2); // 1:1
  select(r, 10, 10, 20, 20); // somewhere small
  r.ctl().crop.resetSelection();
  CHECK((crop(r).r - crop(r).l) == Approx(crop(r).b - crop(r).t).margin(1e-3)); // square...
  CHECK((crop(r).b - crop(r).t) == Approx(48.0f).margin(1e-3));                  // ...as big as it can be
  CHECK(crop(r).drag == CropUi::Drag::None);

  // An application resets it too: the new, smaller picture's whole area, still square.
  select(r, 0, 0, 40, 40);
  r.ctl().crop.setAspect(0); // free again
  select(r, 16, 12, 48, 36);
  r.ctl().editor.applyCrop();
  checkSel(r, 0, 0, 32, 24);
}
TEST_CASE("crop: a typed ratio locks the selection, a bad one changes nothing", "[crop_controller]")
{
  HeadlessApp r;
  openCrop(r); // 64 x 48
  REQUIRE(r.ctl().crop.setCustomAspect("2:1"));
  CHECK(crop(r).aspectIdx == kCropCustomAspect);
  checkSel(r, 0, 8, 64, 40);
  CHECK_FALSE(r.ctl().crop.setCustomAspect("2:"));
  CHECK(crop(r).ratioRejected);
  CHECK(crop(r).customRatio == 2.0f);
  checkSel(r, 0, 8, 64, 40);
}

} // namespace crop_cases
