// controller/curve_target.inc - included from controller_test.cpp AFTER picker.inc (it uses its
// flat-picture helpers). The Curve pane's "Adjust on Picture": what it samples, what a drag moves,
// and that one gesture is one undo step.

namespace curve_target_cases
{
using fixture::HeadlessApp;
using picker_cases::adoptFlat;
using picker_cases::centre;

// Opens a flat gray picture, shows the Curve tab and arms the tool.
void arm(HeadlessApp &r, int gray, bool parametric)
{
  adoptFlat(r, gray, gray, gray);
  r.ctl().ui.showActivity(kCurveActivity);
  r.ctl().ui.setCurveParametric(parametric);
  r.ctl().look.toggleCurveTarget();
  REQUIRE(r.ctl().look.curveTargetActive());
}

// One whole gesture on the middle of the picture: `up` screen px (negative = down).
void drag(HeadlessApp &r, float up)
{
  CanvasTool *tool = r.ctl().ui.activeTool();
  REQUIRE(tool);
  REQUIRE(tool->engaged());
  float lx, ly;
  centre(r, lx, ly);
  tool->press(lx, ly);
  tool->drag(lx, ly - up / 2);
  tool->drag(lx, ly - up);
  tool->release();
  REQUIRE(r.settle());
}

TEST_CASE("curve target: a parametric drag moves the region under the pointer, one step", "[curve_controller]")
{
  struct Case { int gray; size_t region; };
  for (const Case c : {Case{30, 0}, Case{100, 1}, Case{160, 2}, Case{230, 3}})
  {
    HeadlessApp r;
    arm(r, c.gray, true);
    const size_t steps = r.state().editor.adjust.historySize();
    drag(r, 60.0f);
    const ParamCurve &p = r.state().editor.adjust.parametric();
    for (size_t i = 0; i < kParamRegions; ++i)
      CHECK(p.amount[i] == (i == c.region ? 30.0f : 0.0f));
    CHECK(r.state().editor.adjust.historySize() == steps + 1);
    drag(r, -60.0f); // a second gesture is its own step
    CHECK(r.state().editor.adjust.parametric().amount[c.region] == 0.0f);
    CHECK(r.state().editor.adjust.historySize() == steps + 2);
  }
}

TEST_CASE("curve target: a point drag adds a point at the tone and moves it", "[curve_controller]")
{
  HeadlessApp r;
  arm(r, 100, false);
  const size_t steps = r.state().editor.adjust.historySize();
  drag(r, 40.0f);
  const CurvePoints &pts = r.state().editor.adjust.curve();
  REQUIRE(pts.size() == 3);
  CHECK(pts[1].x == Catch::Approx(100.0f).margin(0.01));
  CHECK(pts[1].y == Catch::Approx(120.0f).margin(0.01));
  CHECK(r.state().editor.adjust.historySize() == steps + 1);
  drag(r, 20.0f); // the same tone again: the same point, no new one
  REQUIRE(r.state().editor.adjust.curve().size() == 3);
  CHECK(r.state().editor.adjust.curve()[1].y == Catch::Approx(130.0f).margin(0.01));
}

TEST_CASE("curve target: the level is sampled after the tone sliders", "[curve_controller]")
{
  HeadlessApp r;
  arm(r, 100, false);
  float lx, ly, before = 0, after = 0;
  centre(r, lx, ly);
  REQUIRE(r.ctl().look.curveSampleLevel(lx, ly, before));
  r.state().editor.adjust.set(AdjId::Exposure, 40.0f);
  REQUIRE(r.ctl().look.curveSampleLevel(lx, ly, after));
  CHECK(before == Catch::Approx(100.0f).margin(0.01));
  CHECK(after > before + 5.0f);
  CHECK_FALSE(r.ctl().look.curveSampleLevel(-5.0f, -5.0f, after));
}

TEST_CASE("curve target: a click without a drag changes nothing", "[curve_controller]")
{
  for (const bool parametric : {false, true})
  {
    HeadlessApp r;
    arm(r, 100, parametric);
    const size_t steps = r.state().editor.adjust.historySize();
    drag(r, 0.0f);
    CHECK(r.state().editor.adjust.historySize() == steps);
    CHECK(r.state().editor.adjust.curve() == identityCurve());
  }
}

TEST_CASE("curve target: leaving the tab, Before / After and Esc disarm it", "[curve_controller]")
{
  HeadlessApp r;
  arm(r, 100, true);
  r.ctl().ui.showActivity(kAdjustActivity);
  CHECK_FALSE(r.state().editor.curveTargeting);
  r.ctl().ui.showActivity(kCurveActivity);
  r.ctl().look.toggleCurveTarget();
  r.ctl().viewport.toggleSplit();
  CHECK_FALSE(r.ctl().look.curveTargetActive());
  r.ctl().viewport.toggleSplit();
  r.ctl().look.toggleCurveTarget();
  r.ctl().look.cancelCurveTarget();
  CHECK_FALSE(r.state().editor.curveTargeting);
}
} // namespace curve_target_cases
