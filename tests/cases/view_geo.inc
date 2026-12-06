// cases/view_geo.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace view_geo_cases
// so they cannot collide with other cases.
//
// app/shared/view_geo.hpp: where the picture sits in the canvas, the scroll clamp, the
// zoom anchor and the scrollbar hit test, all as numbers in, numbers out.

#include "app/shared/view_geo.hpp"

namespace view_geo_cases
{
TEST_CASE("view_geo: viewGeometry centers a picture that fits", "[view_geo]")
{
  const ViewGeo g = viewGeometry(100, 80, 1.0f, 400, 300);
  CHECK(g.W == 100.0f);
  CHECK(g.H == 80.0f);
  CHECK(g.cw == 100.0f + 2 * kViewPad);
  CHECK(g.ch == 80.0f + 2 * kViewPad);
  CHECK((!g.hbar && !g.vbar));
  CHECK(g.baseX == 150.0f); // (400 - 100) / 2
  CHECK(g.baseY == 110.0f); // (300 - 80) / 2
  CHECK((g.maxX == 0.0f && g.maxY == 0.0f));
}

TEST_CASE("view_geo: viewGeometry scrolls the axis that does not fit", "[view_geo]")
{
  // Wide: only x scrolls; y is still centered.
  ViewGeo g = viewGeometry(1000, 80, 1.0f, 400, 300);
  CHECK((g.hbar && !g.vbar));
  CHECK(g.baseX == kViewPad);
  CHECK(g.baseY == 110.0f);
  CHECK(g.maxX == 1000.0f + 2 * kViewPad - 400.0f);
  CHECK(g.maxY == 0.0f);

  // Zoom scales the picture, not the margin.
  g = viewGeometry(300, 200, 2.0f, 400, 300);
  CHECK((g.W == 600.0f && g.H == 400.0f));
  CHECK((g.hbar && g.vbar));
  CHECK((g.baseX == kViewPad && g.baseY == kViewPad));
  CHECK(g.maxX == 600.0f + 2 * kViewPad - 400.0f);
  CHECK(g.maxY == 400.0f + 2 * kViewPad - 300.0f);
}

TEST_CASE("view_geo: a bar needs more than half a unit of overflow", "[view_geo]")
{
  // cw == viewW + 0.5 is still "fits" (the test is strict); a bit more is not.
  CHECK(!viewGeometry(352.5f, 10, 1.0f, 400, 300).hbar);
  CHECK(viewGeometry(352.6f, 10, 1.0f, 400, 300).hbar);
  // Just under the view size: no bar and a centered picture, no scroll range.
  const ViewGeo g = viewGeometry(352.0f, 10, 1.0f, 400, 300);
  CHECK((!g.hbar && g.maxX == 0.0f));
  CHECK(g.baseX == 24.0f);
}

TEST_CASE("view_geo: viewClampScroll", "[view_geo]")
{
  const ViewGeo g = viewGeometry(1000, 800, 1.0f, 400, 300);
  ViewXY s = viewClampScroll(g, 100, 200);
  CHECK((s.x == 100.0f && s.y == 200.0f)); // inside: unchanged
  s = viewClampScroll(g, -50, -1);
  CHECK((s.x == 0.0f && s.y == 0.0f));
  s = viewClampScroll(g, 1e6f, 1e6f);
  CHECK((s.x == g.maxX && s.y == g.maxY));
  // A picture that fits has no range at all.
  const ViewGeo fit = viewGeometry(100, 80, 1.0f, 400, 300);
  s = viewClampScroll(fit, 30, 40);
  CHECK((s.x == 0.0f && s.y == 0.0f));
}

TEST_CASE("view_geo: viewOriginPx lands on a whole device pixel", "[view_geo]")
{
  ViewGeo g;
  g.baseX = 150.0f;
  g.baseY = 110.0f;
  // dpr 1: whole logical pixels.
  ViewXY o = viewOriginPx(g, 0.3f, 0.6f, 1.0f);
  CHECK((o.x == 150.0f && o.y == 109.0f)); // round(149.7) = 150, round(109.4) = 109
  // dpr 2: half logical pixels.
  o = viewOriginPx(g, 0.3f, 0.0f, 2.0f);
  CHECK((o.x == 149.5f && o.y == 110.0f)); // round(299.4) / 2
  // dpr 1.5 (a common Windows scale): thirds-of-two steps.
  o = viewOriginPx(g, 0.0f, 0.0f, 1.5f);
  CHECK(o.x == 150.0f);
  // Scrolled: the origin moves the other way.
  g.baseX = 24.0f;
  o = viewOriginPx(g, 100.0f, 0.0f, 1.0f);
  CHECK(o.x == -76.0f);
}

TEST_CASE("view_geo: a zoom about an anchor keeps the picture point still", "[view_geo]")
{
  const float docW = 1000, docH = 800, vw = 400, vh = 300;
  for (float z0 : {0.25f, 1.0f, 2.0f})
  {
    for (float z1 : {0.1f, 0.5f, 1.0f, 4.0f})
    {
      const ViewGeo g0 = viewGeometry(docW, docH, z0, vw, vh);
      const ViewXY s0 = viewClampScroll(g0, 123.0f, 77.0f);
      const float ax = 200, ay = 150;
      const ViewXY p = viewPictureAt(g0, s0.x, s0.y, z0, ax, ay);

      const ViewGeo g1 = viewGeometry(docW, docH, z1, vw, vh);
      const ViewXY s1 = viewScrollKeeping(g1, p.x, p.y, z1, ax, ay);
      // Unclamped, the same picture point is back under the anchor.
      const ViewXY q = viewPictureAt(g1, s1.x, s1.y, z1, ax, ay);
      INFO("z0=" << z0 << " z1=" << z1);
      CHECK(q.x == within(p.x, 1e-2));
      CHECK(q.y == within(p.y, 1e-2));
    }
  }
}

TEST_CASE("view_geo: viewPictureAt", "[view_geo]")
{
  ViewGeo g;
  g.baseX = 24.0f;
  g.baseY = 24.0f;
  // Scroll 0, zoom 2: canvas 24 is picture pixel 0; canvas 124 is picture pixel 50.
  ViewXY p = viewPictureAt(g, 0, 0, 2.0f, 124.0f, 24.0f);
  CHECK((p.x == 50.0f && p.y == 0.0f));
  // Scrolled 100: the same canvas point shows 50 picture pixels further on.
  p = viewPictureAt(g, 100, 0, 2.0f, 124.0f, 24.0f);
  CHECK(p.x == 100.0f);
}

TEST_CASE("view_geo: viewThumb", "[view_geo]")
{
  // Thumb length is the visible fraction of the track.
  ViewThumb t = viewThumb(300, 1000, 0, 700);
  CHECK(t.len == within(90.0, 1e-4));
  CHECK(t.pos == 0.0f);
  // At the end of the scroll range the thumb touches the end of the track.
  t = viewThumb(300, 1000, 700, 700);
  CHECK((t.pos + t.len) == within(300.0, 1e-3));
  // Halfway.
  t = viewThumb(300, 1000, 350, 700);
  CHECK(t.pos == within((300.0 - 90.0) / 2, 1e-3));
  // Everything visible: the thumb fills the track.
  t = viewThumb(300, 100, 0, 0);
  CHECK((t.len == 300.0f && t.pos == 0.0f));
  // A huge picture: the thumb stops shrinking at the minimum.
  t = viewThumb(300, 1e6f, 0, 1e6f);
  CHECK(t.len == kViewMinThumb);
}

TEST_CASE("view_geo: viewBarAvail", "[view_geo]")
{
  ViewGeo g;
  ViewXY a = viewBarAvail(g, 500, 300);
  CHECK((a.x == 500.0f && a.y == 300.0f));
  g.vbar = true;
  a = viewBarAvail(g, 500, 300);
  CHECK((a.x == 500.0f - kViewBar && a.y == 300.0f));
  g.hbar = true;
  a = viewBarAvail(g, 500, 300);
  CHECK((a.x == 500.0f - kViewBar && a.y == 300.0f - kViewBar));
}

TEST_CASE("view_geo: viewBarHit on the vertical bar", "[view_geo]")
{
  const float vw = 500, vh = 300;
  const ViewGeo g = viewGeometry(400, 2000, 1.0f, vw, vh); // tall: only the vertical bar
  REQUIRE((g.vbar && !g.hbar));
  const float x = vw - kViewBar / 2; // in the bar's strip

  // Scrolled to the top: the thumb is at the top of the track.
  CHECK(viewBarHit(g, vw, vh, 0, 0, x, 10) == ViewBarHit::VThumb);
  CHECK(viewBarHit(g, vw, vh, 0, 0, x, 200) == ViewBarHit::VPageDown);
  // Scrolled to the bottom: the thumb is at the bottom.
  CHECK(viewBarHit(g, vw, vh, 0, g.maxY, x, 10) == ViewBarHit::VPageUp);
  CHECK(viewBarHit(g, vw, vh, 0, g.maxY, x, vh - 5) == ViewBarHit::VThumb);
  // Left of the strip: the picture, not the bar.
  CHECK(viewBarHit(g, vw, vh, 0, 0, vw - kViewBar - 1, 10) == ViewBarHit::None);
  // The strip's first pixel counts.
  CHECK(viewBarHit(g, vw, vh, 0, 0, vw - kViewBar, 10) == ViewBarHit::VThumb);
}

TEST_CASE("view_geo: viewBarHit on the horizontal bar", "[view_geo]")
{
  const float vw = 300, vh = 400;
  const ViewGeo g = viewGeometry(2000, 100, 1.0f, vw, vh); // wide: only the horizontal bar
  REQUIRE((g.hbar && !g.vbar));
  const float y = vh - kViewBar / 2;

  CHECK(viewBarHit(g, vw, vh, 0, 0, 10, y) == ViewBarHit::HThumb);
  CHECK(viewBarHit(g, vw, vh, 0, 0, 200, y) == ViewBarHit::HPageRight);
  CHECK(viewBarHit(g, vw, vh, g.maxX, 0, 10, y) == ViewBarHit::HPageLeft);
  CHECK(viewBarHit(g, vw, vh, 0, 0, 10, vh - kViewBar - 1) == ViewBarHit::None);
}

TEST_CASE("view_geo: viewBarHit with both bars leaves the corner alone", "[view_geo]")
{
  const float vw = 300, vh = 300;
  const ViewGeo g = viewGeometry(2000, 2000, 1.0f, vw, vh);
  REQUIRE((g.hbar && g.vbar));
  // The square where the bars meet belongs to neither.
  CHECK(viewBarHit(g, vw, vh, 0, 0, vw - 3, vh - 3) == ViewBarHit::None);
  // Each bar stops short of it.
  CHECK(viewBarHit(g, vw, vh, 0, 0, vw - 3, vh - kViewBar - 1) != ViewBarHit::None);
  CHECK(viewBarHit(g, vw, vh, 0, 0, vw - kViewBar - 1, vh - 3) != ViewBarHit::None);
  // No bars, no hits.
  const ViewGeo fit = viewGeometry(100, 100, 1.0f, vw, vh);
  CHECK(viewBarHit(fit, vw, vh, 0, 0, vw - 3, 10) == ViewBarHit::None);
  CHECK(viewBarHit(fit, vw, vh, 0, 0, 10, vh - 3) == ViewBarHit::None);
}

TEST_CASE("view_geo: viewThumbDragScroll", "[view_geo]")
{
  // track 300, content 1000: the thumb is 90 long, so it travels 210. Dragging
  // it half of that moves the scroll half of its range.
  float s = viewThumbDragScroll(300, 1000, 100, 600, 100, 105);
  CHECK(s == within(100.0 + 0.5 * 600.0, 1e-3));
  // Dragged back by the same amount: where it started.
  s = viewThumbDragScroll(300, 1000, 400, 600, 100, 0);
  CHECK(s == within(100.0, 1e-3));
  // The whole track: the whole range.
  s = viewThumbDragScroll(300, 1000, 0, 600, 0, 210);
  CHECK(s == within(600.0, 1e-3));
  // Nothing to drag (the thumb fills the track): the current scroll stays.
  s = viewThumbDragScroll(300, 100, 7, 0, 3, 50);
  CHECK(s == 7.0f);
}
} // namespace view_geo_cases
