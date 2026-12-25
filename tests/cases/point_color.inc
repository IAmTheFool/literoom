// cases/point_color.inc - Point Color: the math, persistence and undo.

namespace
{
  // A point sampled from (r, g, b) with the given shifts.
  PointColor pointAt(float r, float g, float b, float hs, float ss = 0, float ls = 0)
  {
    PointColor p;
    pointRgbToHsl(r, g, b, p.hue, p.sat, p.lum);
    p.hueShift = hs;
    p.satShift = ss;
    p.lumShift = ls;
    return p;
  }
  std::array<float, 3> throughPoints(const PointColorList &list, float r, float g, float b)
  {
    const PointColorPass pc = makePointColorPass(list);
    applyPointColorPixel(pc, r, g, b);
    return {r, g, b};
  }
}

TEST_CASE("point_color: no shift is off", "[point_color]")
{
  const PointColorList list{pointAt(200, 60, 40, 0)};
  CHECK(makePointColorPass(list).count == 0);
  CHECK(!makeColorPass(0, 0, 0, 0, MixValues{}, ColorGrade{}, 0, 0, 0, FilterValues{}, LutPass{}, list).active);
}

TEST_CASE("point_color: reach", "[point_color]")
{
  PointColorList list{pointAt(200, 60, 40, 0, -100)};
  const auto hit = throughPoints(list, 200, 60, 40);
  CHECK(std::fabs(hit[0] - hit[1]) < 0.5f); // fully desaturated
  CHECK((throughPoints(list, 40, 60, 200) == std::array<float, 3>{40, 60, 200}));
  CHECK((throughPoints(list, 90, 90, 90) == std::array<float, 3>{90, 90, 90}));
  // An orange is out of reach at Range 0 and inside it at Range 100.
  list[0].range = 0;
  CHECK((throughPoints(list, 200, 140, 40) == std::array<float, 3>{200, 140, 40}));
  list[0].range = 100;
  CHECK(throughPoints(list, 200, 140, 40)[1] != 140.0f);
}

TEST_CASE("point_color: order does not matter", "[point_color]")
{
  const PointColor a = pointAt(200, 60, 40, 50), b = pointAt(200, 100, 40, -20, 30, 10);
  const auto ab = throughPoints({a, b}, 190, 80, 45), ba = throughPoints({b, a}, 190, 80, 45);
  for (int c = 0; c < 3; ++c)
    CHECK(std::fabs(ab[c] - ba[c]) < 0.01f);
}

TEST_CASE("point_color: saved, restored, undone", "[point_color]")
{
  const PointColorList list{pointAt(200, 60, 40, 25, -10, 5)};
  SidecarEdits e, back;
  e.points = list;
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 10, 10, &back));
  CHECK(back.points == list);
  CHECK(sidecarEditsToJson(SidecarEdits{}).find("pointColor") == nullptr);

  AdjustmentSet set;
  set.reset();
  set.setPointColors(list, -1);
  Preset p = set.currentPreset("x"), q;
  REQUIRE(presetFromJson(presetToJson(p), &q));
  CHECK(q.points == list);
  PointColorList moved = list;
  moved[0].hueShift = 40;
  set.setPointColors(moved, 0);
  moved[0].hueShift = 60;
  set.setPointColors(moved, 0); // same drag: one step
  set.undo();
  CHECK(set.pointColors() == list);
  set.undo();
  CHECK(set.pointColors().empty());
}

TEST_CASE("point_color: a LUT preview keeps the points", "[point_color]")
{
  const ColorPass cp = makeColorPass(0, 0, 0, 0, MixValues{}, ColorGrade{}, 0, 0, 0, FilterValues{},
                                     LutPass{}, {pointAt(200, 60, 40, 50)});
  const ColorPass o = colorPassWithLut(cp, LutPass{});
  CHECK(o.active);
  CHECK(o.points.count == 1);
}
