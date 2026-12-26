// export_worker.hpp - Batch export: many pictures, each rendered from its own
// saved edits, written to one folder, off the UI thread.
//
// exportPicture() is the whole per-picture pipeline as a PURE function of its
// inputs: it decodes the file itself, reads the picture's sidecar from disk,
// loads the edits into a LOCAL AdjustmentSet (never the editor's), and runs the
// same chain the geometry worker runs (orient -> straighten -> crop -> render,
// all from the untouched original; the pixel half is renderForExport in
// export_render.hpp), then resizes and encodes. It never reads
// `state`, so it is safe on a worker thread (see threading.md). The open
// picture is exported like any other: the app flushes its sidecar to disk
// before the batch is queued.
//
// Color: the Export pane's "Color space" is ExportSettings::space. Keep
// source (the default) converts nothing and carries the source's own tags, as it always did. A space
// (sRGB / Display P3 / Adobe RGB) converts the picture from what it is (its profile, or the "Interpret as"
// choice in its sidecar) into that space as the last step of the render, and writes a profile for it:
// color::planExport decides, exportRendered carries it out and names what it wrote in ExportOutcome::note.
//
// The open picture is exported the same way from MEMORY (startPicture): the editor
// hands over its decoded original and a snapshot of its edits (ExportInMemory), and
// the worker runs the very same render-and-write path (exportRendered) as a batch
// of one. Nothing is rendered on the UI thread and nothing waits for the editor's
// own render / geometry jobs.
//
// ExportWorker is a FIFO queue like ThumbWorker (no generations: you want ALL
// of them), plus cancel(): it drops what is still queued and abandons the
// picture in flight (renderToDisplay / rotateArbitrary poll an epoch counter, so a
// 24 MP picture stops within a few rows). Every dropped picture still gets an
// outcome (cancelled = true) so the UI can say how many were not exported.
//
// Failure handling: no exception may leave the worker thread (an uncaught one
// in a std::jthread is std::terminate, which would end the whole app in the
// middle of a batch). exportPicture itself still throws (it is a plain
// function, and its tests should see real exceptions); the worker is the
// boundary. A picture whose export throws (bad_alloc on a large 16-bit
// picture is the realistic case) becomes an ordinary failed outcome with a
// reason, and the batch carries on with the next picture. Every picture
// gets exactly one count in done_, whatever happens, or busy() would never
// turn false again.
//
// Thread model: start(), cancel(), busy(), collect(), shutdown() are called
// from the UI thread only. setNotify() may be called at any time: the worker
// takes its own copy of the callback under the lock and calls that copy
// outside it.
#pragma once
#include "engine/color/color_assign.hpp"
#include "engine/color/export_space.hpp"
#include "engine/core/geometry.hpp"
#include "engine/core/image16_convert.hpp"
#include "engine/core/raster_ops.hpp"
#include "engine/edit/adjustment_set.hpp"
#include "engine/io/color_tag.hpp"
#include "engine/io/file_utils.hpp"
#include "engine/io/codec_tiff.hpp"
#include "engine/io/codec_webp.hpp"
#include "engine/io/image_codec16.hpp"
#include "engine/io/image_formats.hpp" // ExportFormat
#include "engine/io/image_meta.hpp"
#include "engine/io/image_source.hpp"
#include "engine/io/lut_library.hpp"
#include "engine/io/minijson.hpp"
#include "engine/io/sidecar.hpp"
#include "engine/render/pv2_adjust.hpp" // Pv2Source
#include "engine/raw/retouch_raw.hpp"   // retouchPv2
#include "engine/io/sidecar_file.hpp"
#include "engine/io/virtual_copy.hpp"
#include "liteui.hpp"
#include "engine/render/render.hpp"
#include "engine/workers/export_render.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// Encodes `img` as a JPEG at `quality` (1..100). The ICC profile of the photo
// at `sourcePath` always rides along: the editor converts no pixels, so without
// it a Display P3 or Adobe RGB picture would be read as sRGB. With
// `keepMetadata` the EXIF block comes too (orientation reset to "upright",
// because the pixels already are; picture size updated; see
// embedSourceMetadata). With `removeGps` as well, the GPS location is cut out
// of that EXIF block. A picture JPEG can't hold (see jpegSizeOk) is refused by
// liteui_image::encodeJpegMemory.
//
// With `iccOverride` (a whole ICC profile), that profile is written instead of the
// source's own, even when the source is not a JPEG (see embedSourceMetadata): an
// export into a chosen color space, or one whose source profile came from a PNG.
inline bool saveJpegFile(const std::string &path, const CanvasImage &img,
                         int quality, bool keepMetadata, bool removeGps,
                         const std::string &sourcePath, std::string *errorOut,
                         const std::vector<uint8_t> *iccOverride = nullptr) {
  const std::optional<ImageBuffer> buf = toImageBuffer(img);
  if (!buf) {
    if (errorOut)
      *errorOut = "nothing to write";
    return false;
  }
  std::vector<uint8_t> jpeg;
  if (!liteui_image::encodeJpegMemory(jpeg, *buf, std::clamp(quality, 1, 100),
                                      errorOut))
    return false;
  // The color profile is not personal data: it is carried even without
  // keepMetadata.
  embedSourceMetadata(&jpeg, sourcePath, img.width, img.height,
                      removeGps && keepMetadata, /*iccOnly=*/!keepMetadata,
                      iccOverride);
  return writeFileAtomic(path, jpeg, errorOut);
}

// What one batch writes. A copy of the Export pane's settings plus the folder.
struct ExportSettings {
  // PNG (8 / 16 bit), JPEG, TIFF (8 / 16 bit) or WebP; see image_formats.hpp.
  ExportFormat format = ExportFormat::Jpeg;
  int quality = 92; // JPEG quality, or the WebP quality (lossy) / effort (lossless)
  bool webpLossless = false; // WebP only
  // EXIF carrying (keepMetadata / removeGps) is JPEG only; the color profile is
  // carried into every format.
  bool keepMetadata = true;
  bool removeGps = false;
  bool resize = false;
  int longEdge = 2048;
  // The color space the pictures are written in. KeepSource converts nothing and carries
  // each source's own tags.
  color::ExportSpace space = color::ExportSpace::KeepSource;
  std::string folder;     // the destination folder (UTF-8)
  bool overwrite = false; // false: a taken name gets "-2", "-3", ...
  std::string targetFile; // set: write exactly this file (the single export,
                          // where the user picked the name) and ignore
                          // `folder` / `overwrite`
};

// What the single export hands the worker: the open picture as it is in memory,
// with a snapshot of its edits. No file is read and no sidecar is consulted, so
// the job needs no flush and no wait for the editor's own render / geometry
// jobs: it renders from the untouched original with the edits as they were
// when the button was pressed.
struct ExportInMemory {
  std::shared_ptr<Image16> original; // upright, untouched (EditorState::original)
  ExportGeometry geometry;
  RenderParams params;
  // The picture's "Interpret as" choice (it belongs to the file: see readColorAssign).
  // The file's own profile is read from the picture's file by exportRendered.
  color::Assign assign = color::Assign::None;
  // A RAW: `original` is left empty and the worker renders the linear picture first, with these settings
  // (see pv2_adjust.hpp), so the UI thread never does that work.
  std::shared_ptr<const Pv2Source> pv2;
  pv2::Params pv2Params;
};

struct ExportOutcome {
  std::string path; // the picture's path (a virtual copy's path included)
  bool ok = false;
  bool cancelled = false;    // dropped or abandoned by cancel(): not a failure
  std::string outFile;       // the file written (ok only)
  std::string error;         // why it was skipped (not ok, not cancelled)
  int width = 0, height = 0; // size written (ok only)
  int fullWidth = 0, fullHeight = 0; // size before "Resize" (ok only)
  std::string note;          // what was done about color, for the status line (ok only), e.g.
                             // " [converted to Display P3]" or " [Display P3 (embedded profile, not sRGB) kept]"
};

// "photo" for "photo.jpg"; "photo-copy2" for the virtual copy "photo.jpg|vc2".
inline std::string exportStemOf(const std::string &path) {
  std::string stem = baseName(vcImageOf(path));
  if (const auto dot = stem.find_last_of('.');
      dot != std::string::npos && dot > 0)
    stem.resize(dot);
  if (stem.empty())
    stem = "export";
  if (const int n = vcCopyOf(path); n > 0)
    stem += "-copy" + std::to_string(n);
  return stem;
}

// <folder>/<stem>-edit.<ext>, or with "-2", "-3", ... when that name is already
// used in this batch (`used`, compared without case, so a.jpg and A.png can't
// collide on a case-insensitive disk) or, unless `overwrite`, already exists.
// The chosen name is added to `used`. "" if 9999 names are all taken.
inline std::string exportTargetPath(const std::string &folder,
                                    const std::string &stem,
                                    const std::string &ext, bool overwrite,
                                    std::set<std::string> &used) {
  for (int k = 1; k <= 9999; ++k) {
    const std::string name =
        stem + "-edit" + (k == 1 ? "" : "-" + std::to_string(k)) + "." + ext;
    const std::filesystem::path p = fsPath(folder) / fsPath(name);
    const std::string full = u8ToString(p);
    if (used.count(filmLower(full)))
      continue;
    std::error_code ec;
    if (!overwrite && std::filesystem::exists(p, ec))
      continue;
    used.insert(filmLower(full));
    return full;
  }
  return std::string();
}

// Loads the saved edits of `path` into `adj` (which must already have
// setOriginalSize(w, h)). No sidecar at all is normal: the picture exports
// unedited. A sidecar that exists but can't be used (damaged, newer, too big,
// written for a different size, or using a LUT the library no longer has) is an
// ERROR here, unlike in the editor, which opens such a picture clean: silently
// exporting an unedited picture in the middle of a batch would be worse than
// skipping it with a reason.
// Worker thread: this reads the picture's LUT from the library (acquireLut), and hands the
// table back in *lut (null when it has none, or none that can be used).
inline bool exportLoadEdits(const std::string &path, int w, int h, 
                            AdjustmentSet *adj, std::shared_ptr<const Lut3D> *lut,
                            std::string *err, int process = kProcessPv1) {
  std::string text;
  switch (readSidecarFile(path, &text)) {
  case SidecarRead::Absent:
    return true; // the file is not there (a file we can't even check is not this)
  case SidecarRead::Ok:
    break;
  case SidecarRead::Empty:
  case SidecarRead::TooBig:
    *err = "its saved edits have an unexpected size";
    return false;
  case SidecarRead::Unreadable:
    *err = "couldn't read its saved edits";
    return false;
  }
  SidecarHead head;
  switch (sidecarCheckText(text, w, h, &head)) {
  case SidecarCheck::Ok:
    break;
  case SidecarCheck::Unparsable:
    *err = "its saved edits are unreadable";
    return false;
  case SidecarCheck::Newer:
    *err = "its saved edits are from a newer Literoom";
    return false;
  case SidecarCheck::NoSize:
  case SidecarCheck::SizeChanged:
    *err = "the picture's size has changed since it was edited";
    return false;
  }
  if (head.process != process) { // a RAW's sliders mean something else (see pv2_adjust.hpp)
    *err = "its saved edits were made for a different kind of picture";
    return false;
  }
  const mj::Json *edits = head.root.find("edits");
  if (!edits || !adj->loadJson(*edits)) {
    *err = "its saved edits are unreadable";
    return false;
  }
  // The same strictness for its LUT: a LUT that is in use (amount above 0) but
  // gone from the library (or damaged) would export the picture without its
  // look. A file that has changed since the LUT was chosen is used as it is.
  if (!adj->lut().empty()) {
    const LutResolved res = acquireLut(adj->lut());
    *lut = res.lut;
    const LutStatus st = adj->get(AdjId::LutAmount) > 0.0f ? res.status : LutStatus::None;
    if (st == LutStatus::Missing) {
      *err = "its LUT \"" + adj->lut().name + "\" is not in the LUT library";
      return false;
    }
    if (st == LutStatus::Unreadable) {
      *err = "its LUT \"" + adj->lut().name + "\" can't be read";
      return false;
    }
  }
  return true;
}

// The status-line remark for a picture whose color was MANAGED (the plan converted it or
// wrote a profile of its own making): what was written, and, if the source's profile
// couldn't be read, that it was taken as sRGB. "" when the plan only carried the source's tags
// (the caller words that one: it knows what the source said).
inline std::string exportColorNote(const color::ExportPlan &plan) {
  if (plan.embed == color::Known::Other)
    return {};
  const std::string name = color::knownName(plan.embed);
  const std::string why = plan.sourceUnreadable
                              ? ", the source's profile can't be read: taken as sRGB"
                              : std::string();
  if (plan.converts())
    return " [converted to " + name + why + "]";
  return " [" + name + " profile written" + why + "]";
}

// The one render-and-write path, for a batch picture (exportPicture, which
// loads `mem` from the file and its sidecar) and for the single export of the
// open picture (the editor's own in-memory original). `path` names the picture
// (a virtual copy's path included): its file supplies the ICC profile / EXIF /
// color tags and its stem the output name. `mem` is consumed.
//
// May throw, like exportPicture; same cancellation pair.
inline ExportOutcome
exportRendered(const std::string &path, ExportInMemory mem,
               const ExportSettings &s, std::set<std::string> &used,
               const std::atomic<uint64_t> *latest = nullptr, uint64_t gen = 0) {
  ExportOutcome o;
  o.path = path;
  const auto gone = [&] { return latest && latest->load() != gen; };
  const auto cancel = [&]() -> ExportOutcome {
    o.cancelled = true;
    return o;
  };
  const auto fail = [&](std::string m) -> ExportOutcome {
    o.error = std::move(m);
    return o;
  };
  if (gone())
    return cancel();
  if (mem.pv2) { // a RAW: develop it with the edits' PV2 settings here, on the worker
    auto source = std::make_shared<Pv2Source>(*mem.pv2);
    source = retouchPv2(source, mem.geometry.lens, mem.geometry.spots);
    const ExportGeometry &g = mem.geometry;
    source = framePv2(source, g.orient, g.angle, g.expand, g.crop, latest, gen, g.persp);
    if (!source)
      return cancel();
    mem.geometry = ExportGeometry{}; // all done on the linear data, not again on the result
    mem.original = source->render(false, mem.pv2Params);
    mem.pv2.reset();
    if (gone())
      return cancel();
  }
  if (!mem.original)
    return fail("no picture to export");
  const std::string real = vcImageOf(path);
  const ExportFormat fmt = s.format;
  const bool want16 = image_formats::exportIs16(fmt);

  // What the picture is, and what this export makes of it.
  // A file that is gone or unreadable is untagged, which is today's behavior.
  color::ColorProfile fileProfile;
  color_tag::profileOfFile(real, &fileProfile, color_tag::kCarryPrefixBytes);
  const color::ExportPlan plan = color::planExport(fileProfile, mem.assign, s.space);
  if (!plan.problem.empty())
    return fail("can't convert the colors: " + plan.problem);
  OutputTransform ot; // no conversion unless the plan has one: the render is then today's exactly
  ot.cms = plan.transform;
  // The LUT sees the picture the way the screen shows it (sRGB), whatever the export's target is.
  mem.params.color.lutSpace = makeLutSpace(color::effectiveProfile(fileProfile, mem.assign).space);

  // The geometry worker's chain (orient -> straighten -> crop) from the
  // untouched original, then the render: export_render.hpp. The original is
  // handed over, so only what is still needed stays alive.
  ExportPixels px;
  const bool rendered = renderForExport(std::move(mem.original), mem.geometry,
                                        mem.params, want16, latest, gen, &px, ot);
  if (!rendered)
    return cancel();

  o.fullWidth = px.width();
  o.fullHeight = px.height();
  const Dims size =
      fitLongEdge(px.width(), px.height(), s.resize ? s.longEdge : 0);
  if (fmt == ExportFormat::Jpeg &&
      !liteui_image::jpegSizeOk(static_cast<uint32_t>(size.w),
                                static_cast<uint32_t>(size.h)))
    return fail("too large for JPEG (turn on Resize, or export as PNG or TIFF)");
  if (fmt == ExportFormat::WebP &&
      !webp_codec::sizeOk(static_cast<uint32_t>(size.w),
                          static_cast<uint32_t>(size.h)))
    return fail("too large for WebP (at most 16383 pixels per side; turn on Resize)");
  px.resizeToLongEdge(s.resize
                          ? s.longEdge
                          : 0); // < 1 or already small enough: nothing changes
  if (gone())
    return cancel();

  const std::string target =
      !s.targetFile.empty()
          ? s.targetFile // the single export: the user already chose the name
          : exportTargetPath(s.folder, exportStemOf(path),
                             image_formats::exportExtension(fmt), s.overwrite, used);
  if (target.empty())
    return fail("no free file name in the folder");
  std::string err;
  bool wrote = false;
  std::vector<uint8_t> jpegIcc; // the profile a JPEG gets in place of its source's, if any
  std::vector<uint8_t> containerIcc; // the profile a TIFF / WebP is written with, if any
  if (fmt == ExportFormat::Jpeg) {
    if (plan.embed != color::Known::Other)
      jpegIcc = icc_write::synthesize(plan.embed);
    else if (plan.carrySource && !isJpegPath(real))
      jpegIcc = color_tag::profileBytesForJpeg(fileProfile); // a PNG source's profile
    wrote = saveJpegFile(target, *px.img8, s.quality, s.keepMetadata,
                         s.removeGps && s.keepMetadata, real, &err,
                         jpegIcc.empty() ? nullptr : &jpegIcc);
  } else if (image_formats::isTiffFormat(fmt) || image_formats::isWebpFormat(fmt)) {
    // TIFF and WebP carry the color profile inside the file (there are no PNG chunks to splice in
    // afterwards): a space of our choosing is synthesized, else the source's own profile travels.
    if (plan.embed != color::Known::Other)
      containerIcc = icc_write::synthesize(plan.embed);
    else if (plan.carrySource)
      containerIcc = color_tag::profileBytesForContainer(fileProfile);
    if (fmt == ExportFormat::Tiff16)
      wrote = tiff_codec::encode(target, *px.img16, containerIcc, &err);
    else if (fmt == ExportFormat::Tiff8)
      wrote = tiff_codec::encode(target, *px.img8, containerIcc, &err);
    else {
      webp_codec::EncodeOptions wo;
      wo.lossless = s.webpLossless;
      // Lossless: the quality is how hard the encoder works, which the pane does not offer (60 is
      // a good size for the time: a 24 MP picture takes about 5 s, 100 would take minutes).
      wo.quality = s.webpLossless ? 60 : s.quality;
      wrote = webp_codec::encode(target, *px.img8, wo, containerIcc, &err);
    }
  } else {
    // 8 or 16 bits per channel: the buffer's format says which.
    const std::optional<ImageBuffer> buf =
        px.is16() ? toImageBuffer(*px.img16) : toImageBuffer(*px.img8);
    if (!buf)
      err = "nothing to write";
    else
      wrote = liteui_image::encodePng(target, *buf, &err, exportPngOptions());
  }
  if (!wrote)
    return fail(err.empty() ? "couldn't write " + baseName(target) : err);
  if (image_formats::isTiffFormat(fmt) || image_formats::isWebpFormat(fmt)) {
    // The profile went in with the file (above). The status line says what it is.
    if (plan.embed != color::Known::Other) {
      if (!containerIcc.empty())
        o.note = exportColorNote(plan);
    } else if (plan.carrySource) {
      if (!containerIcc.empty())
        o.note = " [" + color_tag::colorTagOf(real).text + " kept]";
      else if (!color_tag::colorTagOf(real).srgb)
        o.note = std::string(" (color profile not carried into ") +
                 (image_formats::isTiffFormat(fmt) ? "TIFF)" : "WebP)");
    }
  } else if (fmt != ExportFormat::Jpeg) {
    // The encoder's own color chunks go first (Windows' WIC writes some), so the tags below are the
    // only ones the file carries; nothing is ever invented.
    color_tag::dropEncoderColor(target);
    if (plan.embed != color::Known::Other) {
      // A space of our choosing: sRGB chunk, or an iCCP with the synthesized profile.
      const color_tag::PngColor c = color_tag::pngColorOfKnown(plan.embed);
      const bool tagged = c.any() && color_tag::insertColorIntoFile(target, c);
      if (!tagged && plan.converts()) {
        // The pixels were converted: without their tag every other program would read them as sRGB
        // and show wrong colors. That is worse than no file.
        std::error_code ec;
        std::filesystem::remove(fsPath(target), ec);
        return fail("couldn't write the color profile");
      }
      if (tagged)
        o.note = exportColorNote(plan);
    } else if (plan.carrySource) {
      // Nothing is converted: the source's own tags travel with the picture (color_tag.hpp).
      const std::string kept = color_tag::carryColorToPng(target, real);
      if (!kept.empty())
        o.note = " [" + kept + " kept]";
    }
  } else if (plan.embed != color::Known::Other) {
    if (!jpegIcc.empty())
      o.note = exportColorNote(plan); // the profile went in with the file (saveJpegFile)
  } else if (plan.carrySource && !isJpegPath(real)) {
    // A PNG source: its profile is carried into the JPEG when there is one to carry (an untagged or
    // sRGB source needs none: an untagged JPEG is sRGB).
    if (!jpegIcc.empty())
      o.note = " [" + color_tag::colorTagOf(real).text + " kept]";
    else if (!color_tag::colorTagOf(real).srgb)
      o.note = " (color profile not carried into JPEG)"; // one that can't be read, or
                                                         // inflated, can't be carried
  }
  o.ok = true;
  o.outFile = target;
  o.width = px.width();
  o.height = px.height();
  return o;
}

// Renders and writes one picture from its file and sidecar. `latest` / `gen` are the usual cancellation
// pair (both may be null / 0 for a synchronous call); once superseded the
// outcome is `cancelled` and nothing is written. `used` holds the output names
// already taken by this batch.
//
// May throw (std::bad_alloc, a library exception). ExportWorker::runOne is the
// boundary that turns that into a failed outcome.
inline ExportOutcome
exportPicture(const std::string &path, const ExportSettings &s,
              std::set<std::string> &used,
              const std::atomic<uint64_t> *latest = nullptr, uint64_t gen = 0) {
  ExportOutcome o;
  o.path = path;
  const auto gone = [&] { return latest && latest->load() != gen; };
  const auto cancel = [&]() -> ExportOutcome {
    o.cancelled = true;
    return o;
  };
  const auto fail = [&](std::string m) -> ExportOutcome {
    o.error = std::move(m);
    return o;
  };
  if (gone())
    return cancel();

  const std::string real = vcImageOf(path);
  // Every picture is an Image16 from here on (a 16-bit PNG at full precision,
  // a JPEG or 8-bit PNG widened exactly), so there is one chain; the result is
  // written as 8-bit or, for PNG, 16-bit.
  std::string derr;
  // The "original" the saved edits are stored against: upright (EXIF applied).
  // The editor opens files the same way (image_source.hpp), so what is
  // exported is what the editor shows.
  auto opened = image_source::openUpright(real, exifOrientationOf(real), &derr);
  if (!opened)
    return fail("couldn't open it: " + derr);
  ExportInMemory mem;
  const int ow = opened->image->width;
  const int oh = opened->image->height;
  if (opened->pv2)
    mem.pv2 = std::move(opened->pv2); // a RAW: the neutral development is not needed, only its linear picture
  else
    mem.original = std::move(opened->image);
  opened.reset(); // the original below is handed over to the render, so
                  // nothing else may keep it alive
  if (gone())
    return cancel();

  AdjustmentSet adj; // LOCAL: the editor's set is never touched
  adj.setOriginalSize(ow, oh);
  adj.setPv2(mem.pv2 != nullptr); // a RAW: PV2 owns Exposure, tone and white balance
  std::string eerr;
  std::shared_ptr<const Lut3D> lut; // read here, on the worker thread
  if (!exportLoadEdits(path, ow, oh, &adj, &lut, &eerr, mem.pv2 ? kProcessPv2 : kProcessPv1))
    return fail(eerr);
  if (mem.pv2)
    mem.pv2Params = pv2ParamsFromAdj(adj.values(), *mem.pv2);
  mem.geometry = ExportGeometry{adj.orient(), adj.angle(), adj.expand(), adj.crop(), adj.spots(),
                                adj.lens()};
  mem.geometry.persp = adj.perspective();
  mem.params = adj.buildRenderParams(std::move(lut));
  // "Interpret as" is saved with the picture's file (a virtual copy reads its original's sidecar).
  mem.assign = readColorAssign(real, ow, oh);
  return exportRendered(path, std::move(mem), s, used, latest, gen);
}

// One batch at a time, one picture at a time, in the order given.
class ExportWorker {
public:
  // What exports one picture. exportPicture itself, unless a test passes
  // something else (a function that throws, say) to exercise the failure
  // boundary in runOne() below.
  using ExportFn = std::function<ExportOutcome(
      const std::string &, const ExportSettings &, std::set<std::string> &,
      const std::atomic<uint64_t> *, uint64_t)>;

  explicit ExportWorker(ExportFn fn = {})
      : exportFn_(fn ? std::move(fn) : ExportFn(&exportPicture)) {}
  ExportWorker(const ExportWorker &) = delete;
  ExportWorker &operator=(const ExportWorker &) = delete;
  ~ExportWorker() { shutdown(); }

  // May be called at any time (see the thread model above). The old callback
  // is destroyed after the lock is released.
  void setNotify(std::function<void()> fn) {
    std::lock_guard lk(m_);
    notify_.swap(fn);
  }

  // Queues `paths` with `settings`. False (nothing changed) while a batch is
  // still running or when `paths` is empty. Everything that can run out of
  // memory (the settings copy, the queue) is built BEFORE anything changes, so
  // a failure leaves the worker as it was and busy() cannot get stuck.
  bool start(std::vector<std::string> paths, ExportSettings settings) {
    return startImpl(std::move(paths), std::move(settings), nullptr);
  }

  // A batch of ONE: the open picture, from memory (see ExportInMemory). `path`
  // is its path key (a virtual copy's included); `settings.targetFile` is the
  // file to write. Same contract as start(): false (nothing changed) while a
  // batch is running, and the result arrives through collect() like any other.
  bool startPicture(std::string path, ExportInMemory mem,
                    ExportSettings settings) {
    if (!mem.original)
      return false;
    std::vector<std::string> paths;
    paths.push_back(std::move(path));
    return startImpl(std::move(paths), std::move(settings),
                     std::make_shared<ExportInMemory>(std::move(mem)));
  }

  // Drops what is still queued (each gets a `cancelled` outcome) and abandons
  // the picture in flight. Returns at once; busy() turns false when the worker
  // has let go of the picture it was on.
  void cancel() {
    std::lock_guard lk(m_);
    epoch_.fetch_add(1); // the render / straighten in flight sees this
    for (std::string &p : queue_) {
      ExportOutcome o;
      o.path = std::move(p);
      o.cancelled = true;
      try {
        results_.push_back(std::move(o));
      } catch (...) {
        // Out of memory: the picture is still counted below, like in run().
      }
    }
    done_.fetch_add(queue_.size());
    queue_.clear();
    mem_.reset(); // a queued in-memory picture is dropped with its queue entry
  }

  // True from start() until every picture has an outcome.
  bool busy() const { return done_.load() < total_.load(); }
  size_t total() const { return total_.load(); }
  size_t done() const { return done_.load(); }

  // Every outcome made since the last call, in the order they finished.
  // Check busy() BEFORE calling this: if it was already false, nothing more
  // can arrive, so these are the last ones.
  std::vector<ExportOutcome> collect() {
    std::lock_guard lk(m_);
    std::vector<ExportOutcome> out;
    out.swap(results_);
    return out;
  }

  // Stops and joins. The picture in flight is abandoned, the queue dropped.
  // The dropped pictures are counted as done, so busy() is false afterwards
  // and a new start() works again.
  void shutdown() {
    {
      std::lock_guard lk(m_);
      queue_.clear();
      mem_.reset();
      epoch_.store(~uint64_t{0});
    }
    if (thread_.joinable()) {
      thread_.request_stop();
      thread_.join();
    }
    std::lock_guard lk(m_); // the worker is gone: nothing else counts now
    done_.store(total_.load());
  }

private:
  bool startImpl(std::vector<std::string> paths, ExportSettings settings,
                 std::shared_ptr<ExportInMemory> mem) {
    if (paths.empty() || busy())
      return false;
    auto shared = std::make_shared<const ExportSettings>(std::move(settings));
    std::deque<std::string> q(std::make_move_iterator(paths.begin()),
                              std::make_move_iterator(paths.end()));
    const size_t n = q.size();
    if (!thread_.joinable())
      thread_ = std::jthread([this](std::stop_token st) { run(st); });
    {
      std::lock_guard lk(m_);
      settings_ = std::move(shared);
      mem_ = std::move(mem);
      used_.clear(); // the worker is idle (busy() was false), so this is safe
      queue_ = std::move(q);
      total_.store(n);
      done_.store(0);
    }
    cv_.notify_one();
    return true;
  }

  // Wakes the UI. The callback is copied under the lock (setNotify may run at
  // any time) and called outside it, so a slow or re-entrant callback never
  // blocks start() / cancel() / collect(). Copying a std::function can throw,
  // so it sits inside the try with the call. A failing wake-up must not end the
  // worker (same rule as LatestWorker).
  void wake() {
    try {
      std::function<void()> fn;
      {
        std::lock_guard lk(m_);
        fn = notify_;
      }
      if (fn)
        fn();
    } catch (...) {
    }
  }

  // Exports one picture and never throws: whatever exportPicture throws
  // becomes a failed outcome carrying the reason. Worker thread only.
  ExportOutcome runOne(const std::string &path, const ExportSettings &s,
                       uint64_t gen, std::shared_ptr<ExportInMemory> mem) {
    ExportOutcome o;
    try {
      if (mem)
        return exportRendered(path, std::move(*mem), s, used_, &epoch_, gen);
      return exportFn_(path, s, used_, &epoch_, gen);
    } catch (const std::bad_alloc &) {
      o = ExportOutcome{};
      o.path = path;
      o.error = "ran out of memory";
      if (!s.resize)
        o.error += " (try turning on Resize";
      if (image_formats::exportIs16(s.format))
        o.error += s.resize ? " (try exporting as 8-bit)"
                            : ", or export as 8-bit)";
      else if (!s.resize)
        o.error += ")";
    } catch (const std::exception &e) {
      o = ExportOutcome{};
      o.path = path;
      o.error = e.what();
      if (o.error.empty())
        o.error = "unexpected error";
    } catch (...) {
      o = ExportOutcome{};
      o.path = path;
      o.error = "unexpected error";
    }
    // A picture that died because cancel() / shutdown() was pressed
    // mid-flight is not a failure: it is "not exported", like the rest of
    // the queue.
    if (epoch_.load() != gen) {
      o.cancelled = true;
      o.error.clear();
    }
    return o;
  }

  void run(std::stop_token st) {
    for (;;) {
      std::string path;
      std::shared_ptr<const ExportSettings> s; // a copy of the pointer: cannot throw
      std::shared_ptr<ExportInMemory> mem;     // the single export's picture
      uint64_t gen = 0;
      {
        std::unique_lock lk(m_);
        if (!cv_.wait(lk, st, [this] { return !queue_.empty(); }))
          return;
        path = std::move(queue_.front());
        queue_.pop_front();
        s = settings_;
        mem = std::move(mem_); // null for a batch; only one picture ever has it
        gen = epoch_.load();
      }
      ExportOutcome o;
      try {
        o = runOne(path, *s, gen, std::move(mem));
      } catch (...) {
        // runOne builds strings in its handlers; if even that runs out of
        // memory the picture is still counted, with whatever fits.
        o = ExportOutcome{};
        try {
          o.path = path;
          o.error = "unexpected error";
        } catch (...) {
        }
      }
      {
        std::lock_guard lk(m_);
        // The outcome and the count go in together, under the lock: see
        // collect(). If storing the outcome fails (out of memory), the
        // picture is still counted as done, so busy() cannot get stuck;
        // the UI then sees fewer outcomes than pictures, which only makes
        // its tallies short, never hangs it.
        try {
          results_.push_back(std::move(o));
        } catch (...) {
        }
        done_.fetch_add(1);
      }
      wake();
    }
  }

  ExportFn exportFn_; // set once, in the constructor
  std::mutex m_;      // guards queue_, results_, settings_, mem_, notify_
  std::condition_variable_any cv_;
  std::deque<std::string> queue_;
  std::vector<ExportOutcome> results_;
  std::shared_ptr<const ExportSettings> settings_;
  std::shared_ptr<ExportInMemory> mem_; // the single export's picture (queued)
  std::set<std::string> used_; // worker thread only (cleared while idle)
  std::function<void()> notify_;
  std::atomic<uint64_t> epoch_{1}; // bumped by cancel(); polled by the render
  std::atomic<size_t> total_{0}, done_{0};
  std::jthread thread_; // last: joined first
};