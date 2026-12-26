// controller/raw_edit.inc - included from controller_test.cpp. A RAW picture in the editor (needs
// LITEROOM_RAW): PV2 drives Exposure, tone and white balance; the other sliders and the rest of the
// editor behave as for any picture. The pictures are tiny DNGs written here (dng_fixture.hpp).
#ifdef LITEROOM_RAW
#include <fstream>
#include <iterator>
#include <set>
#include "dng_fixture.hpp"
#include "engine/workers/export_worker.hpp"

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

// Green of the shown picture at a fraction of its width and height.
int greenAt(HeadlessApp &r, float fx, float fy)
{
  const CanvasImage &img = *ed(r).chain.image;
  const int x = static_cast<int>(fx * img.width), y = static_cast<int>(fy * img.height);
  return img.pixels[(static_cast<size_t>(y) * img.width + x) * 4 + 1];
}

// A RAW whose top-left quarter is darker, so a turn or a crop shows where things went.
void openCorner(HeadlessApp &r, raw_test::Temp &f, uint32_t W = 64, uint32_t H = 48)
{
  raw_test::writeDng(f.path, 4480, 8448, 6860, 1, W, H, true);
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
}

TEST_CASE("raw edit: rotate and flip turn the developed picture, edits and all", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_rot.dng");
  openCorner(r, f);
  set(r, AdjId::Exposure, -20.0f);
  const int dark = greenAt(r, 0.25f, 0.25f), light = greenAt(r, 0.75f, 0.75f);
  REQUIRE(dark < light - 30);

  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  REQUIRE(r.settle());
  CHECK(ed(r).chain.image->width == 48);
  CHECK(ed(r).chain.image->height == 64);
  CHECK(greenAt(r, 0.75f, 0.25f) == dark); // top-left went to top-right
  CHECK(greenAt(r, 0.25f, 0.25f) == light);

  r.ctl().editor.applyGeoOp(GeoOp::FlipH);
  REQUIRE(r.settle());
  CHECK(greenAt(r, 0.25f, 0.25f) == dark);

  set(r, AdjId::Exposure, 0.0f); // a later slider move keeps the geometry
  CHECK(ed(r).chain.image->width == 48);
  CHECK(greenAt(r, 0.25f, 0.25f) > dark);
}

TEST_CASE("raw edit: crop applies, can be removed, and survives sliders and reopening", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_crop.dng");
  openCorner(r, f);
  const int dark = greenAt(r, 0.25f, 0.25f);
  r.state().editor.adjust.setCrop(CropRect{0, 0, 20, 16}); // inside the dark quarter
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  CHECK(ed(r).chain.image->width == 20);
  CHECK(ed(r).chain.image->height == 16);
  CHECK(greenAt(r, 0.75f, 0.75f) == dark);
  set(r, AdjId::Exposure, 20.0f);
  CHECK(ed(r).chain.image->width == 20);
  CHECK(greenAt(r, 0.5f, 0.5f) > dark);
  r.ctl().sidecar.flush();

  REQUIRE(r.openNow(r.placePng("zz_other.png", 24, 24)));
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
  CHECK(ed(r).chain.image->width == 20);
  CHECK(ed(r).chain.image->height == 16);

  r.ctl().editor.removeCrop();
  REQUIRE(r.settle());
  CHECK(ed(r).chain.image->width == 64);
}

TEST_CASE("raw edit: an expanded straighten keeps transparent corners", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_expand.dng");
  openCorner(r, f);
  r.ctl().editor.setCornerMode(true);
  r.ctl().editor.setAngleDiscrete(10.0f);
  REQUIRE(r.settle());
  const CanvasImage &img = *ed(r).chain.image;
  CHECK(img.width > 64);
  CHECK(img.pixels[3] == 0);
  CHECK(img.pixels[(static_cast<size_t>(img.height / 2) * img.width + img.width / 2) * 4 + 3] == 255);
}

TEST_CASE("raw edit: the export has the screen's geometry", "[raw][threaded]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_geoexp.dng");
  openCorner(r, f);
  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  REQUIRE(r.settle());
  r.ctl().editor.setAngleDiscrete(7.0f);
  REQUIRE(r.settle());
  r.state().editor.adjust.setCrop(CropRect{4, 6, 30, 40});
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  r.ctl().sidecar.flush();

  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "literoom_ctl_geoexp_out";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  ExportSettings s;
  s.format = ExportFormat::Png;
  s.folder = dir.string();
  std::set<std::string> used;
  const ExportOutcome o = exportPicture(f.str(), s, used);
  INFO(o.error);
  REQUIRE(o.ok);
  const auto back = image_source::openUpright(o.outFile, exifOrientationOf(o.outFile));
  REQUIRE(back);
  const CanvasImage &img = *ed(r).chain.image;
  REQUIRE(back->image->width == img.width);
  REQUIRE(back->image->height == img.height);
  int worst = 0;
  for (size_t i = 0; i < img.pixels.size(); ++i)
    worst = std::max(worst, std::abs(int(narrow16(back->image->pixels[i])) - int(img.pixels[i])));
  CHECK(worst <= 1);
  std::filesystem::remove_all(dir);
}

TEST_CASE("raw edit: a large RAW rebuilds its geometry on the worker, and an angle drag keeps the edits",
          "[raw][threaded]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_biggeo.dng");
  openCorner(r, f, 1700, 400);
  set(r, AdjId::Exposure, -20.0f);
  const int light = greenAt(r, 0.75f, 0.75f);
  r.ctl().editor.applyGeoOp(GeoOp::RotateCW);
  REQUIRE(r.settle());
  CHECK(ed(r).chain.image->width == 400);
  CHECK(ed(r).chain.image->height == 1700);
  CHECK(greenAt(r, 0.25f, 0.75f) == light);
  REQUIRE(ed(r).chain.pv2->preview);
  CHECK(ed(r).chain.pv2->preview->height == ed(r).chain.previewBase->height);

  r.ctl().editor.setAngleFromSlider(3.0f);
  r.ctl().editor.sliderMoved(true, true); // thumb down on the angle
  pumpFrame(r.app);
  REQUIRE(ed(r).chain.previewImage != nullptr);
  const CanvasImage &p = *ed(r).chain.previewImage;
  const int pg = p.pixels[(static_cast<size_t>(p.height * 3 / 4) * p.width + p.width / 4) * 4 + 1];
  CHECK(std::abs(pg - light) <= 3); // developed with the current Exposure, not neutral

  r.ctl().chain.endDrag();
  REQUIRE(r.settle());
  CHECK(std::abs(greenAt(r, 0.25f, 0.75f) - light) <= 3);
}

TEST_CASE("raw edit: Auto Tone says it is not available", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_auto.dng");
  openGray(r, f);
  r.ctl().picker.autoTone();
  CHECK(r.state().editor.adjust.get(AdjId::Exposure) == 0.0f);
}

std::string sidecarOf(const raw_test::Temp &f) {
  std::ifstream in(f.path.string() + kSidecarExt, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

TEST_CASE("raw edit: edits are saved as process 2 and come back", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_save.dng");
  openGray(r, f);
  set(r, AdjId::Exposure, 20.0f);
  set(r, AdjId::Temperature, 30.0f);
  r.ctl().sidecar.flush();
  const std::string text = sidecarOf(f);
  REQUIRE_FALSE(text.empty());
  CHECK(text.find("\"process\": 2") != std::string::npos);
  const int edited = shownG(r);

  // another picture, then this one again: the edits are read back
  REQUIRE(r.openNow(r.placePng("zz_other.png", 24, 24)));
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
  CHECK(ed(r).adjust.get(AdjId::Exposure) == 20.0f);
  CHECK(ed(r).adjust.get(AdjId::Temperature) == 30.0f);
  CHECK(shownG(r) == edited);
  std::filesystem::remove(f.path.string() + kSidecarExt);
}

TEST_CASE("raw edit: a file made for another kind of picture is not applied", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_wrongkind.dng");
  openGray(r, f);
  set(r, AdjId::Exposure, 20.0f);
  r.ctl().sidecar.flush();
  std::string text = sidecarOf(f);
  const size_t at = text.find("\"process\": 2");
  REQUIRE(at != std::string::npos);
  text[at + std::string("\"process\": ").size()] = '1'; // now it claims to be a PV1 file
  { std::ofstream(f.path.string() + kSidecarExt, std::ios::binary) << text; }
  REQUIRE(r.openNow(r.placePng("zz_other.png", 24, 24)));
  REQUIRE(r.openNow(f.str()));
  REQUIRE(r.settle());
  CHECK(ed(r).adjust.get(AdjId::Exposure) == 0.0f); // not applied...
  CHECK(std::filesystem::exists(f.path.string() + kSidecarExt + ".bak")); // ...and kept, not lost
  std::filesystem::remove(f.path.string() + kSidecarExt);
  std::filesystem::remove(f.path.string() + kSidecarExt + ".bak");
}

TEST_CASE("raw edit: the export carries the edits", "[raw][threaded]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_export.dng");
  openGray(r, f);
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "literoom_ctl_export_out";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  ExportSettings s;
  s.format = ExportFormat::Png16;
  s.folder = dir.string();
  const auto green = [&](const ExportOutcome &o) {
    const auto back = image_source::openUpright(o.outFile, exifOrientationOf(o.outFile));
    return int(back->image->pixels[(24 * 64 + 32) * 4 + 1]);
  };
  std::set<std::string> used;
  const ExportOutcome plain = exportPicture(f.str(), s, used);
  REQUIRE(plain.ok);

  set(r, AdjId::Exposure, -20.0f); // one stop down
  r.ctl().sidecar.flush();
  const ExportOutcome dark = exportPicture(f.str(), s, used); // from the file and its sidecar
  REQUIRE(dark.ok);
  CHECK(green(dark) < green(plain) - 5000);
  std::filesystem::remove_all(dir);
  std::filesystem::remove(f.path.string() + kSidecarExt);
}

TEST_CASE("raw edit: the sliders read in stops, Kelvin and tint", "[raw]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_units.dng");
  openGray(r, f);
  const Pv2Source &src = *ed(r).chain.pv2;
  CHECK(pv2KelvinOfSlider(src, 0.0f) == Approx(src.asShot.kelvin).epsilon(1e-6));
  CHECK(pv2KelvinOfSlider(src, 50.0f) > pv2KelvinOfSlider(src, 0.0f)); // warmer = a higher Kelvin setting
  CHECK(pv2KelvinOfSlider(src, -50.0f) < pv2KelvinOfSlider(src, 0.0f));
  CHECK(pv2TintOfSlider(src, 100.0f) == Approx(std::min(150.0, src.asShot.tint + 150.0)));
}
TEST_CASE("raw edit: open a RAW, edit it, export it as 16-bit TIFF and as JPEG", "[raw][threaded]")
{
  HeadlessApp r;
  raw_test::Temp f("literoom_ctl_exit.dng");
  openGray(r, f);
  set(r, AdjId::Exposure, -20.0f); // one stop down: linear 0.5 -> 0.25
  r.ctl().sidecar.flush();
  const std::filesystem::path dir = std::filesystem::temp_directory_path() / "literoom_ctl_exit_out";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  ExportSettings s;
  s.folder = dir.string();
  std::set<std::string> used;

  s.format = ExportFormat::Tiff16;
  const ExportOutcome tiff = exportPicture(f.str(), s, used);
  INFO(tiff.error);
  REQUIRE(tiff.ok);
  const auto t = image_source::openUpright(tiff.outFile, exifOrientationOf(tiff.outFile));
  REQUIRE(t);
  CHECK(std::abs(int(t->image->pixels[(24 * 64 + 32) * 4 + 1]) - 35209) < 600); // 137/255 in 16 bits

  s.format = ExportFormat::Jpeg;
  const ExportOutcome jpeg = exportPicture(f.str(), s, used);
  INFO(jpeg.error);
  REQUIRE(jpeg.ok);
  const auto j = image_source::openUpright(jpeg.outFile, exifOrientationOf(jpeg.outFile));
  REQUIRE(j);
  CHECK(std::abs(int(j->image->pixels[(24 * 64 + 32) * 4 + 1]) - 35209) < 1500); // lossy: a little looser
  std::filesystem::remove_all(dir);
}

TEST_CASE("raw edit: an ordinary picture's saved edits are still PV1 (no process key)", "[raw]")
{
  HeadlessApp r;
  const std::string png = r.placePng("zz_pv1.png", 48, 48);
  REQUIRE(r.openNow(png));
  REQUIRE(r.settle());
  r.ctl().editor.setAdjustment(AdjId::Exposure, 30.0f);
  r.ctl().editor.adjustChanged();
  REQUIRE(r.settle());
  r.ctl().sidecar.flush();
  std::ifstream in(png + kSidecarExt, std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)), {});
  REQUIRE_FALSE(text.empty());
  CHECK(text.find("\"process\"") == std::string::npos); // PV1 is never written: old builds read these files too
  CHECK(text.find("\"Exposure\": 30") != std::string::npos);
}
} // namespace raw_edit_cases
#endif
