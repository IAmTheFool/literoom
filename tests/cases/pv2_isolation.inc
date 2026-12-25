// The PV2 switch (AdjustmentSet::setPv2) must reach only RAW pictures. For a RAW, the sliders PV2 owns must do nothing in
// the PV1 passes (PV2 applies them; applying them twice would double every edit), and every other slider must still work.
// For any other picture nothing may change at all.
#include <random>

namespace pv2_isolation {
inline constexpr AdjId kOwned[] = {AdjId::Exposure, AdjId::Contrast, AdjId::Highlights, AdjId::Shadows,
                                   AdjId::Whites,   AdjId::Blacks,   AdjId::Temperature, AdjId::Tint};
inline AdjustmentSet make(bool pv2, bool owned) {
  AdjustmentSet s;
  s.reset();
  s.setPv2(pv2);
  s.setOriginalSize(300, 200);
  if (owned) {
    s.set(AdjId::Exposure, 50); s.set(AdjId::Contrast, 30); s.set(AdjId::Highlights, -40); s.set(AdjId::Shadows, 40);
    s.set(AdjId::Whites, 20); s.set(AdjId::Blacks, -20); s.set(AdjId::Temperature, 30); s.set(AdjId::Tint, -20);
  }
  s.set(AdjId::Saturation, 25); s.set(AdjId::Vibrance, 15); s.set(AdjId::Clarity, 12); s.set(AdjId::Vignette, -18);
  return s;
}
} // namespace pv2_isolation

TEST_CASE("pv2 isolation: for a RAW the PV2-owned sliders do nothing in the PV1 passes", "[pv2][isolation]") {
  const Image16 src = par_test::noisyPicture(300, 200);
  const auto withOwned = renderAdjustedEx(pv2_isolation::make(true, true), src, nullptr).display;
  const auto without = renderAdjustedEx(pv2_isolation::make(true, false), src, nullptr).display;
  CHECK(withOwned->pixels == without->pixels); // PV2 applies them, in its own pass
  // ... and the sliders that are not PV2's still act
  AdjustmentSet none;
  none.reset(); none.setPv2(true); none.setOriginalSize(300, 200);
  CHECK(renderAdjustedEx(none, src, nullptr).display->pixels != without->pixels);
}

TEST_CASE("pv2 isolation: for any other picture the same sliders still act in the PV1 passes", "[pv2][isolation]") {
  const Image16 src = par_test::noisyPicture(300, 200);
  const auto withOwned = renderAdjustedEx(pv2_isolation::make(false, true), src, nullptr).display;
  const auto without = renderAdjustedEx(pv2_isolation::make(false, false), src, nullptr).display;
  CHECK(withOwned->pixels != without->pixels);
  // a set that was never switched is the same as one switched off
  AdjustmentSet plain = pv2_isolation::make(false, true), toggled = pv2_isolation::make(false, true);
  toggled.setPv2(true);
  toggled.setPv2(false);
  CHECK(renderAdjustedEx(plain, src, nullptr).display->pixels == renderAdjustedEx(toggled, src, nullptr).display->pixels);
}

TEST_CASE("pv2 isolation: the PV1 view of the values is the values, unless the picture is a RAW", "[pv2][isolation]") {
  std::mt19937 rng(3);
  std::uniform_int_distribution<int> any(-100, 100);
  for (int round = 0; round < 20; ++round) {
    AdjustmentSet s;
    s.reset();
    for (const AdjustmentSpec &spec : kAdjustmentSpecs)
      s.set(spec.id, static_cast<float>(any(rng)));
    CHECK(s.pv1Values() == s.values()); // not a RAW: exactly the values
    s.setPv2(true);
    const AdjValues v = s.pv1Values();
    for (AdjId id : pv2_isolation::kOwned)
      CHECK(v[adjIndex(id)] == 0.0f);
    int same = 0, total = 0;
    for (const AdjustmentSpec &spec : kAdjustmentSpecs) {
      bool owned = false;
      for (AdjId id : pv2_isolation::kOwned) owned = owned || id == spec.id;
      if (owned) continue;
      ++total;
      same += v[adjIndex(spec.id)] == s.values()[adjIndex(spec.id)];
    }
    CHECK(same == total); // every other slider is passed through untouched
  }
}
