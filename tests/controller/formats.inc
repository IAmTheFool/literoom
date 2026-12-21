// controller/formats.inc - included from controller_test.cpp. The Export pane's format choice
// (ExportController::setFormat / quality) and the single export's save dialog with TIFF and WebP:
// which formats can be chosen in this build, how the file NAME decides the format, what the dialog
// offers first, and the status line. The pixels and profiles themselves are tested in
// cases/export_formats.inc.

namespace format_controller_cases
{
using fixture::HeadlessApp;
using Format = ExportController::Format;

static bool has(const std::string &text, const char *part) { return text.find(part) != std::string::npos; }

TEST_CASE("formats: JPEG is the default, and the Quality slider follows the format", "[format_controller]")
{
  HeadlessApp r;
  auto &x = r.ctl().exporter;
  CHECK(x.format() == Format::Jpeg);
  CHECK(x.quality() == 92);
  x.setQuality(70.0f);
  CHECK(r.state().exportCfg.jpegQuality == 70);
  CHECK(r.state().exportCfg.webpQuality == 85); // the other format's value is its own
  x.setQuality(500.0f);                         // clamped, as the JPEG slider always was
  CHECK(x.quality() == 100);
  x.setFormat(Format::Png16);
  CHECK(x.format() == Format::Png16);
}

TEST_CASE("formats: every export format can be chosen", "[format_controller]")
{
  HeadlessApp r;
  auto &x = r.ctl().exporter;
  for (const Format f : {Format::Tiff8, Format::Tiff16, Format::WebP, Format::Png, Format::Png16, Format::Jpeg})
  {
    x.setFormat(f);
    CHECK(x.format() == f);
  }
}

TEST_CASE("formats: WebP keeps its own quality, and lossless needs none", "[format_controller]")
{
  HeadlessApp r;
  auto &x = r.ctl().exporter;
  x.setFormat(Format::WebP);
  CHECK(x.quality() == 85);
  x.setQuality(40.0f);
  CHECK(r.state().exportCfg.webpQuality == 40);
  CHECK(r.state().exportCfg.jpegQuality == 92);
  x.setFormat(Format::Jpeg);
  CHECK(x.quality() == 92);
}

TEST_CASE("formats: no extension in the save dialog means the pane's format, named for it", "[format_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 24, 16)));
  auto &x = r.ctl().exporter;
  x.setFormat(Format::WebP);
  x.setWebpLossless(true);
  r.dlg->saveFileAnswer = r.folder.path("plain");
  x.exportImage();
  CHECK(r.dlg->lastDefaultExt == "webp");
  CHECK(r.dlg->lastDefaultName.size() > 10);
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK_FALSE(r.statusIsError());
  CHECK(image_formats::sniffFile(r.folder.path("plain.webp")) == image_formats::Container::WebP);
  REQUIRE(r.settle());
}

TEST_CASE("formats: a 16-bit TIFF export says so, and the file name decides the family", "[format_controller]")
{
  HeadlessApp r;
  REQUIRE(r.openNow(r.placePng("a.png", 24, 16)));
  auto &x = r.ctl().exporter;
  x.setFormat(Format::Tiff16);
  r.dlg->saveFileAnswer = r.folder.path("deep.tif");
  x.exportImage();
  CHECK(r.dlg->lastDefaultExt == "tif");
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK_FALSE(r.statusIsError());
  CHECK(has(r.status(), "[16-bit]"));
  CHECK(has(r.status(), "Exported deep.tif"));
  auto d = tiff_codec::decode(r.folder.path("deep.tif"));
  REQUIRE(d.has_value());
  CHECK(d->wide.has_value()); // 16 bits in the file

  // The pane says PNG, the name says .tif: a TIFF (8-bit, as the pane's choice is not a 16-bit one).
  x.setFormat(Format::Png);
  r.dlg->saveFileAnswer = r.folder.path("by_name.tif");
  x.exportImage();
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK_FALSE(r.statusIsError());
  CHECK_FALSE(has(r.status(), "[16-bit]"));
  d = tiff_codec::decode(r.folder.path("by_name.tif"));
  REQUIRE(d.has_value());
  CHECK(d->narrow.has_value());
  REQUIRE(r.settle());
}

TEST_CASE("formats: a TIFF picture opens in the app and exports as TIFF", "[format_controller]")
{
  HeadlessApp r;
  const std::string src = r.folder.path("in.tif");
  CanvasImage im(20, 12);
  for (size_t i = 0; i < im.pixels.size(); ++i)
    im.pixels[i] = static_cast<uint8_t>(i * 13);
  for (size_t i = 3; i < im.pixels.size(); i += 4)
    im.pixels[i] = 255;
  REQUIRE(tiff_codec::encode(src, im, {}));
  REQUIRE(r.openNow(src));
  CHECK(r.state().editor.chain.image != nullptr);
  CHECK(r.state().editor.chain.image->width == 20);
  auto &x = r.ctl().exporter;
  x.setFormat(Format::Tiff8);
  r.dlg->saveFileAnswer = r.folder.path("out.tif");
  x.exportImage();
  REQUIRE(r.pumpUntil([&] { return !x.run().active; }));
  CHECK_FALSE(r.statusIsError());
  const auto back = tiff_codec::decode(r.folder.path("out.tif"));
  REQUIRE((back && back->narrow));
  CHECK(back->narrow->pixels == im.pixels); // no edits: the same picture
  REQUIRE(r.settle());
}
} // namespace format_controller_cases
