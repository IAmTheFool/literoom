// controller/view.inc - included from controller_test.cpp: no main(), no
// check.hpp, no #define LITEUI_IMPLEMENTATION. TEST_CASEs live in namespace
// view_cases.
//
// Characterization of the canvas view in EditorController (the view section: zoom,
// scroll, panning, scrollbars; and Before / After). The pure geometry (viewGeometry,
// viewClampScroll, ...) is covered, without an App, by tests/cases/view_geo.inc; what
// is pinned here is the controller's part: what each command writes into
// `state.editor.view`, what a new picture resets, what needs a picture, and that
// the 8-bit "Before" copy exists only while comparing.

#include <string>

namespace view_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const ViewState &view(HeadlessApp &r) { return r.state().editor.view; }
const ChainState &chain(HeadlessApp &r) { return r.state().editor.chain; }

// A picture opened and a canvas of cw x ch laid out around it.
void openView(HeadlessApp &r, int w, int h, float cw, float ch)
{
  REQUIRE(r.openNow(r.placePng("a.png", static_cast<uint32_t>(w), static_cast<uint32_t>(h))));
  r.ctl().viewport.setViewSize(cw, ch);
}

// The picture pixel under canvas position (x, y), as the crop and mask code get it.
void pixelAt(HeadlessApp &r, float x, float y, float &px, float &py)
{
  float lx = 0, ly = 0;
  r.ctl().viewport.viewLocal(x, y, lx, ly);
  px = lx / view(r).zoom;
  py = ly / view(r).zoom;
}

// ---- Zoom

TEST_CASE("view: a new picture starts at 100%", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200);
  r.ctl().viewport.setZoom(3.0f);
  REQUIRE(view(r).zoomDev == Approx(3.0f));

  REQUIRE(r.openNow(r.placePng("b.png", 32, 32)));
  CHECK(view(r).zoomDev == Approx(1.0f));
  CHECK(view(r).zoom == Approx(1.0f / view(r).dpr));
}

TEST_CASE("view: the zoom is in device pixels and stays inside its range", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200);

  r.ctl().viewport.setZoom(1000.0f);
  CHECK(view(r).zoomDev == Approx(kZoomMax));
  r.ctl().viewport.setZoom(0.0001f);
  CHECK(view(r).zoomDev == Approx(kZoomMin));

  r.ctl().viewport.setZoom(2.0f);
  r.ctl().viewport.setDpr(2.0f); // moved to a 2x display: the same device zoom...
  CHECK(view(r).zoomDev == Approx(2.0f));
  CHECK(view(r).dpr == Approx(2.0f));
  CHECK(view(r).zoom == Approx(1.0f)); // ...is half as many logical units per pixel

  r.ctl().viewport.setDpr(0.25f); // never below 1
  CHECK(view(r).dpr == Approx(1.0f));
  CHECK(view(r).zoom == Approx(view(r).zoomDev));
}

TEST_CASE("view: zooming about a point keeps the picture under it", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 400, 300, 200, 150); // larger than the canvas: it scrolls
  r.ctl().viewport.setZoom(1.0f);
  r.ctl().viewport.viewPanBegin(100, 100); // scroll somewhere that is not the corner
  r.ctl().viewport.viewDragTo(40, 60);
  r.ctl().viewport.viewDragEnd();
  REQUIRE(view(r).scrollX > 0.0f);

  float bx, by, ax, ay;
  pixelAt(r, 150, 40, bx, by);
  r.ctl().viewport.zoomAbout(2.0f, 150, 40);
  REQUIRE(view(r).zoomDev == Approx(2.0f));
  pixelAt(r, 150, 40, ax, ay);
  CHECK(ax == Approx(bx).margin(1.0)); // within a device pixel of rounding
  CHECK(ay == Approx(by).margin(1.0));
}

// ---- Scroll

TEST_CASE("view: the scroll is kept inside its range when the canvas or the picture changes", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 400, 300, 200, 150);
  r.ctl().viewport.setZoom(2.0f); // much bigger than the canvas
  r.ctl().viewport.viewPanBegin(0, 0);
  r.ctl().viewport.viewDragTo(-5000, -5000); // as far as it goes
  r.ctl().viewport.viewDragEnd();
  const float farX = view(r).scrollX;
  REQUIRE(farX > 0.0f);
  REQUIRE(view(r).scrollY > 0.0f);

  r.ctl().viewport.setViewSize(2000, 2000); // the picture now fits: nothing to scroll
  CHECK(view(r).w == 2000.0f);
  CHECK(view(r).scrollX == 0.0f);
  CHECK(view(r).scrollY == 0.0f);

  r.ctl().viewport.setZoom(kZoomMax);
  r.ctl().viewport.viewPanBegin(0, 0);
  r.ctl().viewport.viewDragTo(-100000, 0);
  r.ctl().viewport.viewDragEnd();
  const float atMax = view(r).scrollX;
  r.ctl().viewport.setZoom(kZoomMin); // zoomed right out: back in range
  CHECK(view(r).scrollX <= atMax);
  CHECK(view(r).scrollX == 0.0f);
}

TEST_CASE("view: dragging the picture pans it and ending the drag releases it", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 400, 300, 200, 150);
  r.ctl().viewport.setZoom(1.0f);
  REQUIRE(view(r).scrollX == Approx(0.0f));
  CHECK(view(r).drag == ViewDrag::None);

  r.ctl().viewport.viewPanBegin(100, 100);
  CHECK(view(r).drag == ViewDrag::Pan);
  r.ctl().viewport.viewDragTo(80, 70); // the mouse moved up-left: the picture follows, the view moves right-down
  CHECK(view(r).scrollX == Approx(20.0f));
  CHECK(view(r).scrollY == Approx(30.0f));
  r.ctl().viewport.viewDragEnd();
  CHECK(view(r).drag == ViewDrag::None);

  r.ctl().viewport.viewDragTo(0, 0); // not dragging: a stray move changes nothing
  CHECK(view(r).scrollX == Approx(20.0f));
}

TEST_CASE("view: with no picture there is nothing to drag or press", "[view_controller]")
{
  HeadlessApp r;
  r.ctl().viewport.setViewSize(300, 200);
  CHECK_FALSE(r.ctl().viewport.viewBarPress(150, 100));

  r.ctl().viewport.viewPanBegin(10, 10); // the press itself is recorded...
  r.ctl().viewport.viewDragTo(0, 0);     // ...but a move scrolls nothing
  CHECK(view(r).scrollX == 0.0f);
  CHECK(view(r).scrollY == 0.0f);
  r.ctl().viewport.viewDragEnd();
}

TEST_CASE("view: a press on the middle of a picture that fits is not on a scrollbar", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200); // fits: no bars
  CHECK_FALSE(r.ctl().viewport.viewBarPress(150, 100));
  CHECK(view(r).drag == ViewDrag::None);
}

TEST_CASE("view: canvas positions become picture-local ones from the picture's origin", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200); // smaller than the canvas: centred
  const ViewGeo g = r.ctl().viewport.viewGeo();
  float ox = 0, oy = 0;
  r.ctl().viewport.viewOrigin(g, ox, oy);
  CHECK(ox > 0.0f); // centred, so away from the corner
  CHECK(oy > 0.0f);

  float lx = -1, ly = -1;
  r.ctl().viewport.viewLocal(ox, oy, lx, ly);
  CHECK(lx == Approx(0.0f).margin(1e-3));
  CHECK(ly == Approx(0.0f).margin(1e-3));
  r.ctl().viewport.viewLocal(ox + 10, oy + 20, lx, ly);
  CHECK(lx == Approx(10.0f).margin(1e-3));
  CHECK(ly == Approx(20.0f).margin(1e-3));
}

// ---- Before / After

TEST_CASE("view: Before and Split need a picture, replace each other and toggle off", "[view_controller]")
{
  HeadlessApp r;
  r.ctl().viewport.toggleBefore();
  r.ctl().viewport.toggleSplit();
  CHECK(view(r).compare == CompareMode::Off); // nothing to compare

  openView(r, 64, 48, 300, 200);
  r.ctl().viewport.toggleBefore();
  CHECK(view(r).compare == CompareMode::Before);
  r.ctl().viewport.toggleSplit(); // switches, it does not stack
  CHECK(view(r).compare == CompareMode::Split);
  r.ctl().viewport.toggleSplit();
  CHECK(view(r).compare == CompareMode::Off);
  r.ctl().viewport.toggleBefore();
  r.ctl().viewport.toggleBefore();
  CHECK(view(r).compare == CompareMode::Off);
}

TEST_CASE("view: the split line follows the pointer and stays off the edges", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200);
  const float w = r.state().editor.docWidth() * view(r).zoom;
  REQUIRE(w > 0.0f);

  r.ctl().viewport.splitFromX(w / 2);
  CHECK(view(r).splitPos == Approx(0.5f));
  r.ctl().viewport.splitFromX(w / 4);
  CHECK(view(r).splitPos == Approx(0.25f));
  r.ctl().viewport.splitFromX(-50);
  CHECK(view(r).splitPos == Approx(0.02f));
  r.ctl().viewport.splitFromX(w * 10);
  CHECK(view(r).splitPos == Approx(0.98f));
}

TEST_CASE("view: the 8-bit Before copy exists only while comparing and follows the picture", "[view_controller]")
{
  HeadlessApp r;
  openView(r, 64, 48, 300, 200);

  r.ctl().viewport.refreshBeforeView();
  CHECK(chain(r).beforeView == nullptr); // never compared: never paid for

  r.ctl().viewport.toggleBefore();
  r.ctl().viewport.refreshBeforeView(); // the prepare stage of the frame
  REQUIRE(chain(r).beforeView != nullptr);
  CHECK(chain(r).beforeView->width == 64);
  CHECK(chain(r).beforeView->height == 48);
  const auto first = chain(r).beforeView;
  r.ctl().viewport.refreshBeforeView();
  CHECK(chain(r).beforeView == first); // kept while `source` is the same

  // A crop replaces `source`: the copy is made again from the new one.
  r.ctl().ui.showActivity(kCropActivity);
  CropUi &c = r.state().editor.crop;
  c.l = 16; c.t = 12; c.r = 48; c.b = 36;
  r.ctl().editor.applyCrop();
  r.ctl().viewport.refreshBeforeView();
  REQUIRE(chain(r).beforeView != nullptr);
  CHECK(chain(r).beforeView != first);
  CHECK(chain(r).beforeView->width == 32);
  CHECK(chain(r).beforeView->height == 24);

  r.ctl().viewport.toggleBefore(); // off
  r.ctl().viewport.refreshBeforeView();
  CHECK(chain(r).beforeView == nullptr); // given back
  CHECK(chain(r).beforeViewOf.expired());
}
} // namespace view_cases
