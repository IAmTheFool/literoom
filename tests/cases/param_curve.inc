// cases/param_curve.inc - included from literoom_test.cpp. The parametric curve: its maths, where it
// sits in the tone stage, and that every place storing a look carries it.

#include "engine/color/tone_table.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/io/preset.hpp"

#include <random>

namespace param_curve_cases
{
ParamCurve sample()
{
  ParamCurve p;
  p.amount = {40.0f, -25.0f, 15.0f, -60.0f};
  p.split = {20.0f, 45.0f, 80.0f};
  return p;
}

TEST_CASE("param curve: monotone and inside 0..255 for any sliders and splits", "[param_curve]")
{
  std::mt19937 rng(7);
  std::uniform_real_distribution<float> amount(-100.0f, 100.0f), split(0.0f, 100.0f);
  std::vector<float> lut(kToneSize);
  for (int trial = 0; trial < 400; ++trial)
  {
    ParamCurve p;
    for (float &a : p.amount)
      a = trial % 2 ? amount(rng) : (amount(rng) < 0 ? -100.0f : 100.0f);
    for (float &s : p.split)
      s = split(rng);
    curveSample(paramCurvePoints(p), lut.data(), lut.size(), 1.0f / kToneSub);
    CHECK(lut.front() == 0.0f);
    CHECK(lut.back() == 255.0f);
    bool monotone = true;
    for (size_t i = 1; i < lut.size(); ++i)
      monotone = monotone && lut[i] >= lut[i - 1] - 1e-4f;
    CHECK(monotone);
  }
}

TEST_CASE("param curve: the default changes nothing, and each slider lifts its own region", "[param_curve]")
{
  CHECK(makeToneSet(AdjValues{}, identityCurves(), ParamCurve{})->identity);
  ParamCurve moved;
  moved.split = {30.0f, 55.0f, 70.0f}; // splits alone do nothing
  CHECK(makeToneSet(AdjValues{}, identityCurves(), moved)->identity);
  const float mids[kParamRegions] = {32.0f, 96.0f, 160.0f, 223.0f};
  for (size_t i = 0; i < kParamRegions; ++i)
  {
    ParamCurve p;
    p.amount[i] = 100.0f;
    const auto set = makeToneSet(AdjValues{}, identityCurves(), p);
    CHECK(set->ch[0].at(mids[i]) > mids[i] + 15.0f);
    CHECK(paramRegionAt(p, mids[i]) == i);
  }
}

TEST_CASE("param curve: splits are kept in order", "[param_curve]")
{
  ParamCurve p;
  p.split = {95.0f, 0.0f, -3.0f};
  p = paramSanitize(p);
  CHECK(p.split == std::array<float, 3>{70.0f, 80.0f, 90.0f});
}

TEST_CASE("param curve: the byte tables agree with the float ones", "[param_curve]")
{
  AdjustmentSet a;
  a.setParametric(sample(), -1);
  a.setCurve({{0, 0}, {128, 150}, {255, 255}}, false);
  const auto bytes = a.buildChannelLuts();
  const auto rp = a.buildRenderParams(nullptr);
  for (int i = 0; i < 256; ++i)
    CHECK(std::abs(bytes[0][i] - rp.toneF->ch[0].at(static_cast<float>(i))) <= 0.51f);
}

TEST_CASE("param curve: sidecar, preset and Sync Settings carry it", "[param_curve]")
{
  SidecarEdits e;
  CHECK_FALSE(sidecarEditsToJson(e).find("parametricCurve")); // untouched files don't change
  e.parametric = sample();
  SidecarEdits back;
  REQUIRE(sidecarEditsFromJson(sidecarEditsToJson(e), 100, 80, &back));
  CHECK(back.parametric == sample());

  Preset p, q;
  p.parametric = sample();
  REQUIRE(presetFromJson(presetToJson(p), &q));
  CHECK(q.parametric == sample());

  std::string text, err;
  REQUIRE(sidecarSyncLook("", "p.jpg", 100, 80, e.values, e.curves, e.mix, e.grade, e.lut, sample(), e.points, &text, &err));
  CHECK(text.find("parametricCurve") != std::string::npos);
}

TEST_CASE("param curve: undo, coalescing, labels, presets, snapshots and reset", "[param_curve]")
{
  AdjustmentSet a;
  a.reset();
  ParamCurve p;
  p.amount[1] = 10.0f;
  a.setParametric(p, 1);
  p.amount[1] = 20.0f;
  a.setParametric(p, 1); // same drag
  a.endCurveEdit();
  CHECK(a.historySize() == 2);
  CHECK(a.historyLabel(1) == "Parametric Curve: Darks +20");
  const SidecarEdits saved = a.currentEdits();
  const Preset look = a.currentPreset("x");
  a.resetAllCurves();
  CHECK(a.parametric() == ParamCurve{});
  CHECK(a.historyLabel(2) == "Parametric Curve: Reset");
  CHECK(a.applyPreset(look));
  CHECK(a.parametric() == p);
  a.resetAllCurves();
  CHECK(a.restoreEdits(saved, "s"));
  CHECK(a.parametric() == p);
  a.undo();
  CHECK(a.parametric() == ParamCurve{});
}
} // namespace param_curve_cases
