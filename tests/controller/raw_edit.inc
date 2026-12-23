// controller/raw_edit.inc - included from controller_test.cpp. A RAW picture in the editor (needs
// LITEROOM_RAW): PV2 drives Exposure, tone and white balance; the other sliders and the rest of the
// editor behave as for any picture. The pictures are tiny DNGs written here (dng_fixture.hpp).
#ifdef LITEROOM_RAW
#include "dng_fixture.hpp"

namespace raw_edit_cases
{
using fixture::HeadlessApp;
using Catch::Approx;

const EditorState &ed(HeadlessApp &r) { return r.state().editor; }

// The green sample, 0..255, in the middle of the shown picture.
int shownG(HeadlessApp &r)
{
  const CanvasImage &img = *ed(r).chain.image;
  return img.pixels[(static_cast<size_t>(img.height / 2) * img.width + img.width / 2) * 4 + 1];
}
int shownR(HeadlessApp &r)
{
  const CanvasImage &img = *ed(r).chain.image;
  return img.pixels[(static_cast<size_t>(img.height / 2) * img.width + img.width / 2) * 4];
}
int shownB(HeadlessApp &r)
{
  const CanvasImage &img = *ed(r).chain.image;
  return img.pixels[(static_cast<size_t>(img.height / 2) * img.width + img.width / 2) * 4 + 2];
}

// Camera values for a neutral gray at half of sensor white (white balance is (2, 1, 1.25)).
void openGray(HeadlessApp &r, raw_test::Temp &f)
{
  raw_test::writeDng(f.path, 4480, 8448, 6860);
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
}

void set(HeadlessApp &r, AdjId id, float v)
{
  r.ctl().editor.setAdjustment(id, v);
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
}

TEST_CASE("raw edit: a RAW opens as a PV2 picture and keeps its linear pixels", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_open.dng");
  openGray(r, f);
  REQUIRE(ed(r).chain.pv2);
  CHECK(ed(r).adjust.pv2());
  CHECK(ed(r).chain.pv2->full->width == 64);
  CHECK(ed(r).chain.image->width == 64);
  CHECK(std::abs(shownR(r) - shownG(r)) <= 2); // white balance made the gray gray
  CHECK(std::abs(shownB(r) - shownG(r)) <= 2);
  CHECK(shownG(r) == Approx(188).margin(4)); // linear 0.5 in sRGB
}

TEST_CASE("raw edit: Exposure is applied by PV2 (once)", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_exp.dng");
  openGray(r, f);
  const int before = shownG(r);
  set(r, AdjId::Exposure, -20.0f); // -1 stop: linear 0.5 -> 0.25
  CHECK(shownG(r) == Approx(137).margin(4));
  CHECK(shownG(r) < before);
  set(r, AdjId::Exposure, 0.0f);
  CHECK(shownG(r) == before);
}

TEST_CASE("raw edit: Temperature warms or cools the picture", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_temp.dng");
  openGray(r, f);
  set(r, AdjId::Temperature, 60.0f);
  CHECK(shownR(r) > shownB(r)); // warmer
  set(r, AdjId::Temperature, -60.0f);
  CHECK(shownB(r) > shownR(r)); // cooler
}

TEST_CASE("raw edit: the PV1 sliders still work after PV2", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_sat.dng");
  openGray(r, f);
  set(r, AdjId::Temperature, 50.0f);
  const int spread = std::abs(shownR(r) - shownB(r));
  set(r, AdjId::Saturation, 100.0f);
  CHECK(std::abs(shownR(r) - shownB(r)) > spread); // PV1's Saturation acts on top of the PV2 picture
}

TEST_CASE("raw edit: undo returns to the picture before", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_undo.dng");
  openGray(r, f);
  const int before = shownG(r);
  set(r, AdjId::Exposure, 40.0f);
  CHECK(shownG(r) > before);
  r.ctl().editor.undo();
  REQUIRE(r.settle());
  CHECK(shownG(r) == before);
}

TEST_CASE("raw edit: one stop up lands under the shoulder of the default curve", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_stop.dng");
  openGray(r, f);
  set(r, AdjId::Exposure, 20.0f);
  CHECK(shownG(r) == Approx(244).margin(4)); // linear 1.0 -> the shoulder gives 0.908 -> sRGB 244, not 255
}

TEST_CASE("raw edit: on a large RAW a drag runs on the PV2 preview and ends with the full picture",
          "[raw][threaded]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_big.dng");
  raw_test::writeDng(f.path, 4480, 8448, 6860, 1, 1700, 400);
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
  REQUIRE(ed(r).chain.pv2);
  CHECK(ed(r).chain.pv2->preview);      // large: a small linear copy for drags
  CHECK(ed(r).chain.previewBase);
  const auto before = ed(r).chain.image;
  const int g0 = shownG(r);

  r.ctl().editor.setAdjustment(AdjId::Exposure, -20.0f);
  r.ctl().editor.sliderMoved(true, false); // thumb down
  pumpFrame(r.app);
  REQUIRE(ed(r).chain.previewImage != nullptr);
  const CanvasImage &p = *ed(r).chain.previewImage;
  const int pg = p.pixels[(static_cast<size_t>(p.height / 2) * p.width + p.width / 2) * 4 + 1];
  CHECK(pg < g0 - 20);                       // the preview already shows the darker picture
  CHECK(ed(r).chain.image == before);        // the full picture waits for the drag to end

  r.ctl().chain.endDrag();
  REQUIRE(r.settle());
  CHECK(shownG(r) == Approx(pg).margin(3));  // the full render agrees with the preview
  CHECK(ed(r).chain.previewImage == nullptr);
}

TEST_CASE("raw edit: crop and rotate are refused, Auto Tone and the picker say so", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_geo.dng");
  openGray(r, f);
  const CropRect c{4, 4, 20, 20};
  r.state().editor.adjust.setCrop(c);
  CHECK(r.state().editor.adjust.crop().empty());
  r.state().editor.adjust.setAngle(10.0f, false);
  CHECK(r.state().editor.adjust.angle() == 0.0f);
  r.ctl().picker.autoTone();
  CHECK(r.state().editor.adjust.get(AdjId::Exposure) == 0.0f);
}

TEST_CASE("raw edit: nothing is written next to a RAW", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_nosave.dng");
  openGray(r, f);
  set(r, AdjId::Exposure, 20.0f);
  r.ctl().sidecar.flush();
  CHECK_FALSE(std::filesystem::exists(f.path.string() + kSidecarExt));
}
} // namespace raw_edit_cases
#endif
