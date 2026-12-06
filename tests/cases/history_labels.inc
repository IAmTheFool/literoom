// engine/edit/history_labels.hpp: the words for each undo step, as pure functions over SidecarEdits.
// (The labels as the History panel sees them, through AdjustmentSet, are in adjustment_set.inc.)
#include "engine/edit/history_labels.hpp"

#include <string>

namespace history_labels_cases
{
static std::string step(const SidecarEdits &a, const SidecarEdits &b) { return history_label::describeStep(a, b); }
} // namespace history_labels_cases

TEST_CASE("history_labels: signedNum", "[history_labels]")
{
  using history_label::signedNum;
  CHECK((signedNum(12.0f) == "+12" && signedNum(-4.0f) == "-4" && signedNum(0.0f) == "+0"));
  CHECK((signedNum(0.5f) == "+0.5" && signedNum(-2.5f) == "-2.5"));
  CHECK(signedNum(11.97f) == "+12"); // within 0.05 of a whole number reads as the whole number
  CHECK(signedNum(12.2f) == "+12.2");
}

TEST_CASE("history_labels: namedSteps", "[history_labels]")
{
  namespace hl = history_label;
  CHECK((std::string(hl::kOriginal) == "Original" && std::string(hl::kSavedEdits) == "Saved edits" &&
         std::string(hl::kAutoTone) == "Auto Tone"));
  CHECK((hl::lut(LutRef{"Warm", 7}) == "LUT: Warm" && hl::lut(LutRef{}) == "Remove LUT"));
  CHECK((hl::preset("Vivid") == "Preset: Vivid" && hl::preset("") == "Preset"));
  CHECK((hl::snapshot("Before crop") == "Snapshot: Before crop" && hl::snapshot("") == "Snapshot"));
  CHECK(hl::whiteBalance(12.0f, -4.0f) == "White Balance +12 / -4");
  CHECK(hl::whiteBalance(0.5f, 0.0f) == "White Balance +0.5 / +0");
}

TEST_CASE("history_labels: describeStep", "[history_labels]")
{
  using history_labels_cases::step;
  const SidecarEdits base;
  CHECK(step(base, base) == "Edit"); // nothing differs: an overwritten step can end up like this

  SidecarEdits e = base;
  e.values[adjIndex(AdjId::Exposure)] = 20.0f;
  CHECK(step(base, e) == std::string(kAdjustmentSpecs[adjIndex(AdjId::Exposure)].label) + " +20");

  e = base;
  e.orient = Orient{};
  e.angle = 1.5f;
  CHECK(step(base, e) == "Straighten +1.5\xC2\xB0");
  e.angle = -3.0f;
  CHECK(step(base, e) == "Straighten -3.0\xC2\xB0");

  e = base;
  e.expand = true;
  CHECK(step(base, e) == "Straighten: Keep Canvas");
  CHECK(step(e, base) == "Straighten: Auto-Crop");

  e = base;
  e.curves[2] = CurvePoints{{0, 0}, {90, 110}, {255, 255}};
  CHECK(step(base, e) == "Tone Curve: Green");

  // One Color Mixer slider is named; several at once are a reset.
  e = base;
  e.mix[0] = 5.0f;
  CHECK(step(base, e).rfind("Color Mix: ", 0) == 0);
  CHECK(step(base, e).find("+5") != std::string::npos);
  SidecarEdits two = e;
  two.mix[1] = -3.0f;
  CHECK(step(base, two) == "Color Mix: Reset");

  // The LUT is looked at first, so a step that changes it and a slider is the LUT's.
  e = base;
  e.lut = LutRef{"Warm", 1};
  e.values[adjIndex(AdjId::Exposure)] = 20.0f;
  CHECK(step(base, e) == "LUT: Warm");
  CHECK(step(e, base) == "Remove LUT");
}
