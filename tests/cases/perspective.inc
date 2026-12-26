// cases/perspective.inc - Transform: the homography, GeoFrame, mask mapping, sidecar, undo.
#include "engine/core/geometry.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/edit/adjustment_set.hpp"

namespace perspective_cases
{
const Perspective kP{-40, 25, 10, 5, 8, -6};

TEST_CASE("perspective: off changes nothing", "[perspective]")
{
  const GeoFrame a = makeGeoFrame(300, 200, {1, true}, 7.0f, false, {});
  const GeoFrame b = makeGeoFrame(300, 200, {1, true}, 7.0f, false, {}, Perspective{});
  CHECK((!b.warped && a.m00 == b.m00 && a.tx == b.tx && a.ty == b.ty));
}

TEST_CASE("perspective: fit mode leaves no empty corner", "[perspective]")
{
  for (float v : {-100.0f, 0.0f, 60.0f})
    for (float h : {-100.0f, 30.0f})
      for (float angle : {0.0f, -20.0f})
      {
        const Perspective p{v, h, -30, -40, 90, -90};
        const Homography back = perspectiveMatrix(300, 200, p, angle, false).inverse();
        const Dims d = rotatedDims(300, 200, angle, false);
        for (int i = 0; i < 4; ++i)
        {
          double x = 0, y = 0;
          REQUIRE(back.map(i & 1 ? d.w - 0.5 : 0.5, i & 2 ? d.h - 0.5 : 0.5, x, y));
          CHECK((x > -1 && x < 301 && y > -1 && y < 201));
        }
      }
}

TEST_CASE("perspective: rotate and flip carry the sliders along", "[perspective]")
{
  for (GeoOp op : {GeoOp::RotateCW, GeoOp::RotateCCW, GeoOp::FlipH, GeoOp::FlipV})
  {
    Orient o;
    float angle = 6.0f;
    CropRect c;
    Perspective p = kP;
    int W = 300, H = 200;
    const GeoFrame before = makeGeoFrame(300, 200, o, angle, true, c, p);
    geoStep(o, angle, c, W, H, op, &p);
    const GeoFrame after = makeGeoFrame(300, 200, o, angle, true, c, p);
    // The same point of the original lands where the turned picture puts it.
    double x0, y0, x1, y1;
    before.toSrc(40, 170, x0, y0);
    after.toSrc(40, 170, x1, y1);
    const double bw = before.srcW, bh = before.srcH;
    const double ex = op == GeoOp::RotateCW ? bh - y0 : op == GeoOp::RotateCCW ? y0
                      : op == GeoOp::FlipH ? bw - x0 : x0;
    const double ey = op == GeoOp::RotateCW ? x0 : op == GeoOp::RotateCCW ? bw - x0
                      : op == GeoOp::FlipV ? bh - y0 : y0;
    CHECK(x1 == within(ex, 1e-6));
    CHECK(y1 == within(ey, 1e-6));
  }
}

TEST_CASE("perspective: GeoFrame round trips points and mask shapes", "[perspective]")
{
  const GeoFrame f = makeGeoFrame(600, 400, {1, false}, 4.0f, false, {10, 20, 200, 300}, kP);
  REQUIRE(f.warped);
  double x, y, bx, by;
  f.toSrc(123, 321, x, y);
  f.toOrig(x, y, bx, by);
  CHECK(bx == within(123, 1e-6));
  CHECK(by == within(321, 1e-6));
  float a = 30, rx = 0.2f, ry = 0.1f;
  f.shapeToSrc(200, 100, a, rx, ry);
  f.shapeToOrig(200, 100, a, rx, ry);
  CHECK(a == within(30, 1e-3));
  CHECK(rx == within(0.2, 1e-5));
  CHECK(ry == within(0.1, 1e-5));
  float dir = 110, len = 0.3f;
  f.rampToSrc(200, 100, dir, len);
  f.rampToOrig(200, 100, dir, len);
  CHECK(dir == within(110, 1e-3));
  CHECK(len == within(0.3, 1e-5));
}

TEST_CASE("perspective: the pixels land where GeoFrame says", "[perspective]")
{
  auto src = std::make_shared<Image16>(300, 200);
  for (int y = 0; y < 200; ++y)
    for (int x = 0; x < 300; ++x)
    {
      uint16_t *p = &src->pixels[(static_cast<size_t>(y) * 300 + x) * 4];
      p[0] = static_cast<uint16_t>(x * 200);
      p[1] = static_cast<uint16_t>(y * 300);
      p[3] = 65535;
    }
  const auto out = straightenImage(src, 5.0f, false, kP);
  const GeoFrame f = makeGeoFrame(300, 200, {}, 5.0f, false, {}, kP);
  double x, y;
  f.toSrc(150.5, 100.5, x, y);
  const uint16_t *p = &out->pixels[(static_cast<size_t>(y) * out->width + static_cast<size_t>(x)) * 4];
  CHECK(p[0] == within(150 * 200, 300));
  CHECK(p[1] == within(100 * 300, 400));
}

TEST_CASE("perspective: undo, sidecar, and the crop stays", "[perspective]")
{
  AdjustmentSet a;
  a.setOriginalSize(300, 200);
  a.setCrop({10, 10, 100, 80});
  a.setPerspective({-20, 0, 0, 0, 0, 0}, 0);
  a.setPerspective(kP, 0); // the same drag
  CHECK(a.historySize() == 3);
  CHECK(!a.crop().empty());
  SidecarEdits e;
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(a.currentEdits()), 300, 200, &e));
  CHECK(e.persp == kP);
  CHECK(e.crop == a.crop());
  a.undo();
  CHECK(a.perspective().neutral());
}
} // namespace perspective_cases
