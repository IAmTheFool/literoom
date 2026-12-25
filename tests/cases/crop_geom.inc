// cases/crop_geom.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace crop_geom_cases
// so they cannot collide with other cases.
//
// app/shared/crop_geom.hpp is plain arithmetic on a CropSel (l, t, r, b), so every
// case builds the selection by hand and checks the numbers; no App, no controller.

#include "app/shared/crop_geom.hpp"

#include <cmath>
#include <random>

namespace crop_geom_cases
{
// A selection as a value, for brevity.
inline CropSel sel(float l, float t, float r, float b) { return CropSel{l, t, r, b}; }

inline void checkSel(const CropSel &c, float l, float t, float r, float b, double tol = 1e-4)
{
  CHECK(c.l == within(l, tol));
  CHECK(c.t == within(t, tol));
  CHECK(c.r == within(r, tol));
  CHECK(c.b == within(b, tol));
}

TEST_CASE("crop_geom: cropAspectRatio", "[crop_geom]")
{
  // A fixed preset is returned as is; 0 means free-form.
  CHECK(cropAspectRatio(4.0f / 3.0f, 300, 200) == within(4.0 / 3.0, 1e-6));
  CHECK(cropAspectRatio(0.0f, 300, 200) == 0.0f);
  // A negative preset is "same as the picture being cropped".
  CHECK(cropAspectRatio(-1.0f, 300, 200) == within(1.5, 1e-6));
  CHECK(cropAspectRatio(-1.0f, 200, 300) == within(2.0 / 3.0, 1e-6));
  // ... and free when that picture is not known.
  CHECK(cropAspectRatio(-1.0f, 0, 0) == 0.0f);
  CHECK(cropAspectRatio(-1.0f, 300, 0) == 0.0f);
}

TEST_CASE("crop_geom: cropFitToAspect", "[crop_geom]")
{
  // Too wide for a square: width shrinks to the height, about the center.
  CropSel c = sel(0, 0, 400, 300);
  cropFitToAspect(c, 1.0f);
  checkSel(c, 50, 0, 350, 300);

  // Too tall for 2:1: height shrinks to half the width.
  c = sel(0, 0, 400, 300);
  cropFitToAspect(c, 2.0f);
  checkSel(c, 0, 50, 400, 250);

  // Already the right shape: unchanged.
  c = sel(10, 10, 110, 60);
  cropFitToAspect(c, 2.0f);
  checkSel(c, 10, 10, 110, 60);

  // Free-form (a <= 0) and an empty selection are left alone.
  c = sel(0, 0, 400, 300);
  cropFitToAspect(c, 0.0f);
  checkSel(c, 0, 0, 400, 300);
  c = sel(5, 5, 5, 50);
  cropFitToAspect(c, 1.0f);
  checkSel(c, 5, 5, 5, 50);
}

TEST_CASE("crop_geom: cropWholePicture", "[crop_geom]")
{
  checkSel(cropWholePicture(400, 300, 0.0f), 0, 0, 400, 300);
  // 16:9 inside 4:3: full width, height 225, centered.
  checkSel(cropWholePicture(400, 300, 16.0f / 9.0f), 0, 37.5f, 400, 262.5f);
  // No picture yet: an empty selection, whatever the lock.
  checkSel(cropWholePicture(0, 0, 1.0f), 0, 0, 0, 0);
}

TEST_CASE("crop_geom: cropPointerPx", "[crop_geom]")
{
  CHECK(cropPointerPx(100.0f, 2.0f, 400.0f) == within(50.0, 1e-6)); // 2 screen px per picture px
  CHECK(cropPointerPx(-30.0f, 2.0f, 400.0f) == 0.0f);               // left of the picture
  CHECK(cropPointerPx(5000.0f, 2.0f, 400.0f) == 400.0f);           // right of it
}

TEST_CASE("crop_geom: cropHitTest", "[crop_geom]")
{
  const CropSel c = sel(100, 100, 200, 200);
  const float tol = 5.0f;

  // Edges.
  CHECK(cropHitTest(c, 100, 150, tol) == kEdgeL);
  CHECK(cropHitTest(c, 200, 150, tol) == kEdgeR);
  CHECK(cropHitTest(c, 150, 100, tol) == kEdgeT);
  CHECK(cropHitTest(c, 150, 200, tol) == kEdgeB);
  // Corners are two bits.
  CHECK(cropHitTest(c, 100, 100, tol) == (kEdgeL | kEdgeT));
  CHECK(cropHitTest(c, 200, 100, tol) == (kEdgeR | kEdgeT));
  CHECK(cropHitTest(c, 100, 200, tol) == (kEdgeL | kEdgeB));
  CHECK(cropHitTest(c, 200, 200, tol) == (kEdgeR | kEdgeB));
  // The tolerance reaches both sides of an edge, and a corner from outside.
  CHECK(cropHitTest(c, 95, 150, tol) == kEdgeL);
  CHECK(cropHitTest(c, 105, 150, tol) == kEdgeL);
  CHECK(cropHitTest(c, 97, 97, tol) == (kEdgeL | kEdgeT));
  // Just past the tolerance: the interior, or nothing.
  CHECK(cropHitTest(c, 106, 150, tol) == kEdgeMove);
  CHECK(cropHitTest(c, 94, 150, tol) == 0);
  // Interior and far outside.
  CHECK(cropHitTest(c, 150, 150, tol) == kEdgeMove);
  CHECK(cropHitTest(c, 20, 20, tol) == 0);
  CHECK(cropHitTest(c, 150, 400, tol) == 0);
  // A larger tolerance (zoomed out: kCropHitPx / zoom grows) grabs from farther.
  CHECK(cropHitTest(c, 80, 150, 25.0f) == kEdgeL);
}

TEST_CASE("crop_geom: cropMove", "[crop_geom]")
{
  // The pointer keeps its grab offset; the size is kept.
  CropSel c = sel(100, 100, 200, 200);
  cropMove(c, 250, 150, 50, 50, 400, 300);
  checkSel(c, 200, 100, 300, 200);

  // Pushed past the left / top edge: stops at 0.
  c = sel(100, 100, 200, 200);
  cropMove(c, 10, 10, 50, 50, 400, 300);
  checkSel(c, 0, 0, 100, 100);

  // Pushed past the right / bottom edge: stops with the far side on the border.
  c = sel(100, 100, 200, 200);
  cropMove(c, 399, 299, 50, 50, 400, 300);
  checkSel(c, 300, 200, 400, 300);
}

TEST_CASE("crop_geom: cropDragCorner", "[crop_geom]")
{
  const float W = 400, H = 300;

  // Free-form: the rectangle spanned by the anchor and the pointer, any direction.
  CropSel c;
  cropDragCorner(c, 100, 100, 250, 220, W, H, 0.0f);
  checkSel(c, 100, 100, 250, 220);
  cropDragCorner(c, 100, 100, 50, 200, W, H, 0.0f);
  checkSel(c, 50, 100, 100, 200);
  cropDragCorner(c, 100, 100, 40, 30, W, H, 0.0f);
  checkSel(c, 40, 30, 100, 100);

  // Locked square: grows to whichever dimension asks for more.
  cropDragCorner(c, 100, 100, 160, 120, W, H, 1.0f);
  checkSel(c, 100, 100, 160, 160);
  cropDragCorner(c, 100, 100, 120, 190, W, H, 1.0f);
  checkSel(c, 100, 100, 190, 190);

  // Locked ratio, dragged toward the bottom-right border: stops at the border.
  cropDragCorner(c, 350, 250, 400, 300, W, H, 1.0f);
  checkSel(c, 350, 250, 400, 300);
  cropDragCorner(c, 350, 250, 400, 260, W, H, 1.0f); // wants 50 x 50: fits
  checkSel(c, 350, 250, 400, 300);

  // Locked 2:1, dragged toward the top-left: width is limited by the room (50).
  cropDragCorner(c, 50, 50, 0, 0, W, H, 2.0f);
  checkSel(c, 0, 25, 50, 50);

  // Locked 1:2 (tall), dragged toward the bottom: height is limited by the room.
  cropDragCorner(c, 100, 200, 130, 300, W, H, 0.5f);
  checkSel(c, 100, 200, 150, 300);
}

TEST_CASE("crop_geom: cropResize free-form edges", "[crop_geom]")
{
  const float W = 400, H = 300, minSz = 16;
  CropSel c = sel(100, 100, 200, 200);

  cropResize(c, kEdgeL, 150, 0, W, H, 0.0f, minSz);
  checkSel(c, 150, 100, 200, 200);
  cropResize(c, kEdgeL, 195, 0, W, H, 0.0f, minSz); // not thinner than minSz
  checkSel(c, 184, 100, 200, 200);
  cropResize(c, kEdgeL, -20, 0, W, H, 0.0f, minSz); // not outside the picture
  checkSel(c, 0, 100, 200, 200);

  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR, 500, 0, W, H, 0.0f, minSz);
  checkSel(c, 100, 100, 400, 200);
  cropResize(c, kEdgeR, 105, 0, W, H, 0.0f, minSz);
  checkSel(c, 100, 100, 116, 200);

  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeT, 0, 120, W, H, 0.0f, minSz);
  checkSel(c, 100, 120, 200, 200);
  cropResize(c, kEdgeT, 0, 999, W, H, 0.0f, minSz);
  checkSel(c, 100, 184, 200, 200);

  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeB, 0, 999, W, H, 0.0f, minSz);
  checkSel(c, 100, 100, 200, 300);
  cropResize(c, kEdgeB, 0, 0, W, H, 0.0f, minSz);
  checkSel(c, 100, 100, 200, 116);

  // A picture smaller than minSz: the minimum shrinks to the picture.
  c = sel(0, 0, 10, 10);
  cropResize(c, kEdgeR, 0, 0, 10, 10, 0.0f, minSz);
  checkSel(c, 0, 0, 10, 10);
}

TEST_CASE("crop_geom: cropResize corners", "[crop_geom]")
{
  const float W = 400, H = 300, minSz = 16;

  // Free corner: the opposite corner stays put.
  CropSel c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeL | kEdgeT, 50, 60, W, H, 0.0f, minSz);
  checkSel(c, 50, 60, 200, 200);
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR | kEdgeB, 260, 230, W, H, 0.0f, minSz);
  checkSel(c, 100, 100, 260, 230);
  // Dragged across the opposite corner: the selection flips, it does not collapse.
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR | kEdgeB, 40, 30, W, H, 0.0f, minSz);
  checkSel(c, 40, 30, 100, 100);

  // Locked square: the corner follows the larger dimension.
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR | kEdgeB, 260, 230, W, H, 1.0f, minSz);
  checkSel(c, 100, 100, 260, 260);
}

TEST_CASE("crop_geom: cropResize aspect-locked edges", "[crop_geom]")
{
  const float W = 400, H = 300, minSz = 16;

  // Dragging a side edge sets the width; the height follows, centered.
  CropSel c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR, 250, 0, W, H, 1.0f, minSz);
  checkSel(c, 100, 75, 250, 225);

  // Dragging a top / bottom edge sets the height; the width follows, centered.
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeB, 0, 250, W, H, 1.0f, minSz);
  checkSel(c, 75, 100, 225, 250);

  // Far past the border: limited by the room on the width side (300) and, for
  // the centered height, by the room above and below (so the height tops out at 300).
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR, 1000, 0, W, H, 1.0f, minSz);
  checkSel(c, 100, 0, 400, 300);

  // The left edge anchors the right one.
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeL, 50, 0, W, H, 1.0f, minSz);
  checkSel(c, 50, 75, 200, 225);

  // Not smaller than minSz.
  c = sel(100, 100, 200, 200);
  cropResize(c, kEdgeR, 0, 0, W, H, 1.0f, minSz);
  CHECK((c.r - c.l) == within(minSz, 1e-4));
  CHECK((c.b - c.t) == within(minSz, 1e-4));
}

TEST_CASE("crop_geom: random drags stay inside the picture", "[crop_geom]")
{
  // Whatever the pointer does, the selection never leaves the picture, never
  // turns inside out, and keeps a locked aspect (corner drags and edge drags).
  std::mt19937 rng(12345);
  std::uniform_real_distribution<float> any(-100.0f, 700.0f);
  const float W = 600, H = 400, minSz = 16;
  const int masks[] = {kEdgeL, kEdgeR, kEdgeT, kEdgeB, kEdgeL | kEdgeT, kEdgeR | kEdgeT,
                       kEdgeL | kEdgeB, kEdgeR | kEdgeB};
  for (float a : {0.0f, 1.0f, 3.0f / 2.0f, 16.0f / 9.0f, 0.5f})
  {
    for (int i = 0; i < 400; ++i)
    {
      CropSel c = cropWholePicture(600, 400, a);
      // Pointer positions as the tool sees them: clamped to the picture.
      const float px = cropPointerPx(any(rng), 1.0f, W), py = cropPointerPx(any(rng), 1.0f, H);
      const int mask = masks[rng() % 8];
      if (i % 3 == 0)
        cropDragCorner(c, cropPointerPx(any(rng), 1.0f, W), cropPointerPx(any(rng), 1.0f, H), px, py, W, H, a);
      else
        cropResize(c, mask, px, py, W, H, a, minSz);

      INFO("a=" << a << " i=" << i << " mask=" << mask << " sel=" << c.l << "," << c.t << "," << c.r << "," << c.b);
      CHECK(c.l >= -1e-3f);
      CHECK(c.t >= -1e-3f);
      CHECK(c.r <= W + 1e-3f);
      CHECK(c.b <= H + 1e-3f);
      CHECK(c.r >= c.l);
      CHECK(c.b >= c.t);
      if (a > 0.0f && c.r - c.l > 1.0f)
        CHECK((c.r - c.l) == within((c.b - c.t) * a, 1e-2));
    }
  }
}

TEST_CASE("crop_geom: cropToPixels", "[crop_geom]")
{
  // Rounds each side to the nearest pixel.
  auto px = cropToPixels(sel(10.4f, 20.6f, 110.5f, 120.4f), 200, 200);
  REQUIRE(px.has_value());
  CHECK((px->x == 10 && px->y == 21 && px->w == 101 && px->h == 99));

  // Outside the picture: clamped to it.
  px = cropToPixels(sel(-5, -5, 500, 100), 200, 200);
  REQUIRE(px.has_value());
  CHECK((px->x == 0 && px->y == 0 && px->w == 200 && px->h == 100));

  // The whole picture, an empty selection, a sliver under one pixel and an
  // inside-out one are all "nothing to crop".
  CHECK(!cropToPixels(sel(0, 0, 200, 200), 200, 200).has_value());
  CHECK(!cropToPixels(sel(-10, -10, 300, 300), 200, 200).has_value());
  CHECK(!cropToPixels(sel(50, 50, 50, 120), 200, 200).has_value());
  CHECK(!cropToPixels(sel(50, 50, 50.4f, 120), 200, 200).has_value());
  CHECK(!cropToPixels(sel(120, 50, 60, 100), 200, 200).has_value());

  // One pixel is enough.
  px = cropToPixels(sel(50, 50, 51, 51), 200, 200);
  REQUIRE(px.has_value());
  CHECK((px->w == 1 && px->h == 1));
}
TEST_CASE("crop_geom: parseCropRatio", "[crop_geom]")
{
  CHECK(parseCropRatio("5:4") == 1.25f);
  CHECK(parseCropRatio(" 4 x 5 ") == 0.8f);
  CHECK(parseCropRatio("16/10") == 1.6f);
  CHECK((parseCropRatio("2.35") && std::fabs(*parseCropRatio("2.35") - 2.35f) < 1e-5f));
  CHECK((parseCropRatio("10:1") && parseCropRatio("1:10")));
  for (const char *bad : {"", " ", "a", "4:", ":3", "4:0", "0:4", "-4:3", "4:3:2", "1.2.3", "11:1", "1:11", "1,5"})
    CHECK_FALSE(parseCropRatio(bad));
}

TEST_CASE("crop_geom: cropGuideLines", "[crop_geom]")
{
  const CropSel c{10.0f, 20.0f, 310.0f, 220.0f};
  CHECK(cropGuideLines(c, CropOverlay::Thirds).size() == 4u);
  CHECK(cropGuideLines(c, CropOverlay::Grid).size() == 10u);
  CHECK(cropGuideLines(c, CropOverlay::Golden).size() == 4u);
  CHECK(cropGuideLines(c, CropOverlay::Diagonal).size() == 4u);
  CHECK(cropGuideLines(c, CropOverlay::Center).size() == 2u);
  CHECK(cropGuideLines(c, CropOverlay::None).empty());
  CHECK(cropGuideLines(CropSel{}, CropOverlay::Grid).empty());
  for (CropOverlay k : {CropOverlay::Thirds, CropOverlay::Grid, CropOverlay::Golden,
                        CropOverlay::Diagonal, CropOverlay::Center})
    for (const CropLine &l : cropGuideLines(c, k))
    {
      CHECK((l.x0 >= c.l && l.x0 <= c.r && l.x1 >= c.l && l.x1 <= c.r));
      CHECK((l.y0 >= c.t && l.y0 <= c.b && l.y1 >= c.t && l.y1 <= c.b));
    }
}

} // namespace crop_geom_cases
