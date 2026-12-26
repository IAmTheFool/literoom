// cases/upright.inc - line detection and the Upright solver.
#include "engine/detail/upright.hpp"

namespace upright_cases
{
// Lines that are upright / level in the world, seen through a known transform.
inline std::vector<LineSeg> tilted(const Perspective &p, float angle)
{
  const Homography m = perspectiveMatrix(600, 400, p, angle, true).inverse();
  const Dims d = rotatedDims(600, 400, angle, true);
  std::vector<LineSeg> out;
  for (int i = 1; i < 6; ++i)
    for (bool vertical : {true, false})
    {
      const double k = i / 6.0;
      double ax, ay, bx, by;
      m.map(vertical ? k * d.w : 0.2 * d.w, vertical ? 0.2 * d.h : k * d.h, ax, ay);
      m.map(vertical ? k * d.w : 0.8 * d.w, vertical ? 0.8 * d.h : k * d.h, bx, by);
      out.push_back({float(ax), float(ay), float(bx), float(by)});
    }
  return out;
}

TEST_CASE("upright: recovers a known correction", "[upright]")
{
  const Perspective truth{-35, 20, 0, 0, 0, 0};
  const UprightResult r = solveUpright(tilted(truth, 4.0f), 600, 400, UprightMode::Full);
  REQUIRE(r.found);
  CHECK(r.persp.vertical == within(-35, 4));
  CHECK(r.persp.horizontal == within(20, 4));
  CHECK(r.angle == within(4.0, 0.7));
}

TEST_CASE("upright: level turns only, and nothing to go on finds nothing", "[upright]")
{
  const UprightResult r = solveUpright(tilted({}, -3.0f), 600, 400, UprightMode::Level);
  REQUIRE(r.found);
  CHECK(r.persp.neutral());
  CHECK(r.angle == within(-3.0, 0.3));
  CHECK(!solveUpright({}, 600, 400, UprightMode::Auto).found);
  CHECK(!solveUpright({{10, 10, 10, 300}}, 600, 400, UprightMode::Vertical).found);
}

TEST_CASE("upright: finds the edges in a picture", "[upright]")
{
  Image16 img(400, 300);
  for (int y = 0; y < 300; ++y)
    for (int x = 0; x < 400; ++x)
    {
      const uint16_t v = x > 100 + y / 10 && x < 260 ? 50000 : 8000; // one edge leans
      uint16_t *p = &img.pixels[(static_cast<size_t>(y) * 400 + x) * 4];
      p[0] = p[1] = p[2] = v;
      p[3] = 65535;
    }
  CHECK(detectLines(img).size() >= 2);
}
} // namespace upright_cases
