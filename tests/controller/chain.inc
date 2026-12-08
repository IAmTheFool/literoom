// controller/chain.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// chain_cases.
//
// Characterization of the picture pipeline in EditorController (refreshImage,
// refreshPreview, refreshAnglePreview, syncSource, the geometry and render
// workers, beginDrag / endDrag): how `state.editor.chain` is built and rebuilt
// from the edits. The maths of each stage is the engine's (orientImage,
// rotateArbitrary, renderAdjusted); what is pinned here is the controller's part:
// which stages are reused and which are rebuilt, what runs synchronously and what
// goes to a worker, what the canvas shows meanwhile (the preview), and that a
// result belonging to a previous picture is never adopted.
//
// "Large" means a long side over 1536 px (isLargeImage / makePreviewBase), the size
// from which the preview base and the geometry worker exist.

#include <string>

namespace chain_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const ChainState &chain(HeadlessApp &r) { return r.state().editor.chain; }
const EditorState &ed(HeadlessApp &r) { return r.state().editor; }

void openPic(HeadlessApp &r, int w, int h) { REQUIRE(r.openNow(r.placePng("a.png", static_cast<uint32_t>(w), static_cast<uint32_t>(h)))); }

void setExposure(HeadlessApp &r, float v)
{
  r.ctl().editor.setAdjustment(AdjId::Exposure, v);
  r.ctl().editor.adjustChanged();
}

// ---- Stages after opening

TEST_CASE("chain: opening a small picture builds every stage, sharing what did not change", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  const ChainState &c = chain(r);

  REQUIRE(c.original != nullptr);
  CHECK(c.oriented == c.original); // identity orientation: the same pixels, not a copy
  CHECK(c.rotated == c.oriented);  // no angle
  CHECK(c.source == c.rotated);    // no crop
  REQUIRE(c.image != nullptr);
  CHECK(c.image->width == 64);
  CHECK(c.image->height == 48);
  CHECK(c.previewBase == nullptr);    // small enough that a preview would not be cheaper
  CHECK(c.orientedPreview == nullptr);
  CHECK(c.previewImage == nullptr);
  CHECK_FALSE(c.dragging);
  CHECK_FALSE(c.adjustDirty);
  CHECK_FALSE(r.ctl().chain.geometryDirty());
  CHECK_FALSE(r.ctl().chain.geometryBusy());
}

TEST_CASE("chain: opening a large picture also builds the preview base", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  const ChainState &c = chain(r);
  REQUIRE(c.original != nullptr);
  CHECK(c.source == c.original);
  REQUIRE(c.previewBase != nullptr);
  CHECK(c.previewBase->width < c.source->width); // box-downsampled
  REQUIRE(c.orientedPreview != nullptr);
  REQUIRE(c.image != nullptr);
  CHECK(c.image->width == 1700); // the shown picture is full resolution
}

// ---- Adjustments only

TEST_CASE("chain: on a small picture an adjustment rebuilds the shown picture and nothing else", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  const auto source = chain(r).source;
  const auto oriented = chain(r).oriented;
  const auto before = chain(r).image;

  setExposure(r, 0.5f);
  CHECK(chain(r).adjustDirty); // asked for, done at the next pump
  CHECK(chain(r).image == before);
  r.ctl().editor.pump(); // the editor's pump alone: pumpFrame() would also run the prepare stage...

  CHECK_FALSE(chain(r).adjustDirty);
  CHECK(chain(r).image != before);      // a new shown picture, built synchronously
  CHECK(chain(r).source == source);     // the stages below it are reused
  CHECK(chain(r).oriented == oriented);
  CHECK(ed(r).adjust.get(AdjId::Exposure) == Approx(0.5f));
  CHECK(r.state().ui.analysis.histStale); // the histogram is marked out of date...
  pumpFrame(r.app);
  CHECK_FALSE(r.state().ui.analysis.histStale); // ...and the frame's prepare stage rebuilds it
}

TEST_CASE("chain: refreshing the picture clears the status line first", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  r.ctl().ui.setStatus("an old message", false);
  setExposure(r, 0.25f);
  pumpFrame(r.app);
  CHECK(r.status().empty()); // the picture changed: an old message is stale
}

TEST_CASE("chain: on a large picture an adjustment shows a preview at once and the full render lands later",
          "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  const auto before = chain(r).image;
  const auto source = chain(r).source;

  setExposure(r, 0.5f);
  pumpFrame(r.app); // ONE pump: the cheap stand-in now, the real render on the worker
  REQUIRE(chain(r).previewImage != nullptr);
  CHECK(chain(r).image == before); // the full-resolution picture is still the old one
  CHECK(r.app.workers.render.outstanding());

  REQUIRE(r.settle());
  CHECK(chain(r).previewImage == nullptr); // superseded
  CHECK(chain(r).image != before);
  CHECK(chain(r).image->width == 1700);
  CHECK(chain(r).source == source); // the stages were never rebuilt
}

// ---- Drag

TEST_CASE("chain: a slider drag stays on the preview until it ends", "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  const auto before = chain(r).image;

  r.ctl().editor.setAdjustment(AdjId::Exposure, 0.5f);
  r.ctl().editor.sliderMoved(true, false); // thumb down
  CHECK(chain(r).dragging);
  CHECK_FALSE(chain(r).dragIsAngle);
  pumpFrame(r.app);
  REQUIRE(chain(r).previewImage != nullptr);
  CHECK(chain(r).image == before);                    // the full picture is untouched mid-drag
  CHECK_FALSE(r.app.workers.render.outstanding());    // and no full render is wasted on it

  r.ctl().editor.setAdjustment(AdjId::Exposure, 0.8f);
  r.ctl().editor.sliderMoved(true, false);
  pumpFrame(r.app);
  CHECK(chain(r).image == before);

  r.ctl().chain.endDrag(); // thumb up: one full-resolution render
  CHECK_FALSE(chain(r).dragging);
  CHECK(chain(r).adjustDirty);
  REQUIRE(r.settle());
  CHECK(chain(r).image != before);
  CHECK(chain(r).previewImage == nullptr);
}

TEST_CASE("chain: a slider that only changes a tool setting never recomputes", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  r.ctl().editor.sliderMoved(false, false); // e.g. brush size
  CHECK_FALSE(chain(r).dragging);
  CHECK_FALSE(chain(r).adjustDirty);
}

TEST_CASE("chain: dragging the angle turns the small preview, and the picture's size follows it", "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  REQUIRE(chain(r).orientedPreview != nullptr);
  const auto before = chain(r).image;

  r.ctl().chain.beginDrag(true);
  r.ctl().editor.setAngleFromSlider(5.0f);
  r.ctl().editor.adjustChanged();
  pumpFrame(r.app);

  REQUIRE(chain(r).previewImage != nullptr);
  CHECK(chain(r).previewDocW > 0.0f);
  CHECK(chain(r).previewDocActive());
  CHECK(ed(r).docWidth() == Approx(chain(r).previewDocW)); // the canvas measures the preview's size
  CHECK(chain(r).image == before); // the full-resolution turn waits for the drop
  CHECK_FALSE(r.app.workers.geometry.outstanding());

  r.ctl().chain.endDrag();
  REQUIRE(r.settle()); // the geometry worker does the real turn
  CHECK(chain(r).rotatedAngle == Approx(5.0f));
  CHECK(chain(r).image != before);
  CHECK(chain(r).previewDocW == 0.0f); // the override is gone
  CHECK_FALSE(chain(r).previewDocActive());
}

// ---- Geometry: stages rebuilt from the point of change

TEST_CASE("chain: an angle rebuilds `rotated` and everything after it, but not `oriented`", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  // Start from a real quarter turn: with the identity orientation `oriented` IS the
  // original whether it is rebuilt or not, so a pointer comparison could not tell.
  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  const auto oriented = chain(r).oriented;
  REQUIRE(oriented != chain(r).original);
  const auto rotated = chain(r).rotated;

  r.ctl().editor.setAngleDiscrete(10.0f);
  pumpFrame(r.app);
  CHECK(chain(r).rotatedAngle == Approx(10.0f));
  CHECK(chain(r).oriented == oriented); // the orientation did not change: the same image, not a rebuild
  CHECK(chain(r).rotated != rotated);
  CHECK(chain(r).source == chain(r).rotated);

  r.ctl().editor.undo(); // the angle only
  CHECK(chain(r).rotatedAngle == Approx(0.0f));
  CHECK(chain(r).oriented == oriented);
  CHECK(chain(r).rotated == chain(r).oriented); // no angle again: shared, not a copy
}

TEST_CASE("chain: a quarter turn rebuilds `oriented`, and the picture's size swaps", "[chain_controller]")
{
  HeadlessApp r;
  openPic(r, 64, 48);
  const auto oriented = chain(r).oriented;

  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  CHECK(chain(r).oriented != oriented);
  CHECK(chain(r).orientedFor == ed(r).adjust.orient());
  CHECK_FALSE(chain(r).orientedFor.identity());
  CHECK(chain(r).source->width == 48);
  CHECK(chain(r).source->height == 64);
  CHECK(chain(r).image->width == 48); // all stages changed together
  CHECK(chain(r).image->height == 64);

  r.ctl().editor.undo();
  CHECK(chain(r).source->width == 64);
  CHECK(chain(r).oriented->width == 64);
}

TEST_CASE("chain: geometryDirty() says when the stages lag the edits, and a rebuild clears it", "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  CHECK_FALSE(r.ctl().chain.geometryDirty());

  r.state().editor.adjust.setAngle(4.0f, false); // the edit is recorded, nothing rebuilt yet
  CHECK(r.ctl().chain.geometryDirty());
  CHECK_FALSE(r.ctl().chain.geometryBusy());

  r.ctl().editor.adjustChanged();
  pumpFrame(r.app); // large: goes to the worker
  CHECK(r.ctl().chain.geometryBusy());
  CHECK(r.ctl().chain.geometryDirty()); // a running job counts as dirty
  CHECK(r.status() == "Applying changes...");

  REQUIRE(r.settle());
  CHECK_FALSE(r.ctl().chain.geometryBusy());
  CHECK_FALSE(r.ctl().chain.geometryDirty());
  CHECK(r.status().empty()); // "Applying changes..." is cleared when the result lands
}

// ---- Results that arrive late

TEST_CASE("chain: a geometry result for the previous picture is never adopted", "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  r.ctl().ui.showActivity(kCropActivity);
  CropUi &c = r.state().editor.crop;
  c.l = 100; c.t = 50; c.r = 900; c.b = 350;
  r.ctl().editor.applyCrop();
  REQUIRE(r.ctl().chain.geometryBusy()); // the crop is being built...

  REQUIRE(r.openNow(r.placePng("b.png", 24, 24))); // ...and another picture is opened
  REQUIRE(r.settle());

  CHECK(chain(r).source->width == 24); // the new picture's own stages
  CHECK(chain(r).source->height == 24);
  CHECK(chain(r).image->width == 24);
  CHECK(ed(r).adjust.crop().empty()); // the crop belonged to the old picture
  CHECK(ed(r).crop.r == Approx(24.0f)); // and the selection is the new picture's, whole
}

TEST_CASE("chain: a render for the previous picture is never adopted", "[chain_controller][threaded]")
{
  HeadlessApp r;
  openPic(r, 1700, 400);
  setExposure(r, 0.5f);
  pumpFrame(r.app); // a full-resolution render is now in flight
  REQUIRE(r.app.workers.render.outstanding());

  REQUIRE(r.openNow(r.placePng("b.png", 24, 24)));
  REQUIRE(r.settle());
  CHECK(chain(r).image->width == 24); // not the 1700-wide result of the old picture
  CHECK(chain(r).previewImage == nullptr);
}
} // namespace chain_cases
