// app/controller/export_controller.hpp: everything the Export pane DOES

#pragma once

#include <algorithm> // std::clamp
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <string>    // std::string, std::to_string
#include <utility>   // std::move
#include <vector>    // std::vector

#include "app/controller/sidecar_session.hpp" // SidecarSession
                                    // (SidecarSession::flush)
#include "app/services/saved_edits.hpp"     // pictureLabel
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/platform/dialogs.hpp"       // Dialogs
#include "app/state/state.hpp"     // State
#include "app/services/lut_queries.hpp"     // resolveCurrentLut
#include "app/services/workers.hpp"         // Workers (.exporter)
#include "engine/core/geometry.hpp"       // Dims
#include "engine/io/color_tag.hpp"        // color_tag::colorTagOf, carryColorToPng,
                                   // dropEncoderColor
#include "engine/io/file_utils.hpp"       // baseName, fileExtLower, isJpegPath
#include "engine/io/image_formats.hpp"   // ExportFormat, exportFormatForPath
#include "app/constants/layout.hpp"           // kExportLongEdgeMin / Max / Step
#include "engine/workers/export_worker.hpp" // ExportSettings, ExportOutcome,
                                     // exportStemOf, saveJpegFile

class ExportController {
public:
  // The editor is only asked to put the open picture's latest edits on disk
  // before a batch (the single export works from memory). (Controller builds it
  // after `editor`.)
  ExportController(State &state, Workers &workers, SidecarSession &sidecar,
                   UiController &ui, Dialogs &dialogs)
      : state_(state), workers_(workers), sidecar_(sidecar), ui_(ui),
        dialogs_(dialogs) {}

  // ---------------- Format ----------------
  // The pane's buttons: PNG (8 / 16 bit), JPEG, TIFF (8 / 16 bit), WebP. The
  // enum is image_formats.hpp's ExportFormat.
  using Format = ExportFormat;

  Format format() const { return state_.exportCfg.format; }

  void setFormat(Format f) { state_.exportCfg.format = f; }

  // The Quality slider of the current format (JPEG or WebP lossy).
  int quality() const {
    return state_.exportCfg.format == Format::WebP ? state_.exportCfg.webpQuality
                                                   : state_.exportCfg.jpegQuality;
  }
  void setWebpLossless(bool on) { state_.exportCfg.webpLossless = on; }

  // ---------------- Settings ----------------
  // These are settings, not edits: no undo step, no re-render, the picture is
  // not touched.

  // The Quality slider hands over a float; it is rounded and kept in 1..100.
  void setJpegQuality(float v) {
    state_.exportCfg.jpegQuality =
        std::clamp(static_cast<int>(std::lround(v)), kJpegQualityMin,
                   kJpegQualityMax);
  }
  void setWebpQuality(float v) {
    state_.exportCfg.webpQuality =
        std::clamp(static_cast<int>(std::lround(v)), kJpegQualityMin,
                   kJpegQualityMax);
  }
  // The Quality slider: the one of the chosen format.
  void setQuality(float v) {
    if (state_.exportCfg.format == Format::WebP)
      setWebpQuality(v);
    else
      setJpegQuality(v);
  }

  void toggleKeepMetadata() {
    state_.exportCfg.keepMetadata = !state_.exportCfg.keepMetadata;
  }

  // Only means something while the metadata is kept (without it there is no
  // GPS block to carry); the pane dims the button otherwise, and the export
  // itself ignores the flag in that case (see makeSettings).
  void toggleRemoveGps() { state_.exportCfg.removeGps = !state_.exportCfg.removeGps; }

  void toggleResize() { state_.exportCfg.resize = !state_.exportCfg.resize; }

  // The Long edge slider: snapped to the step, kept in the allowed range.
  void setLongEdge(float v) {
    const int stepped =
        static_cast<int>(std::lround(v / kExportLongEdgeStep)) *
        kExportLongEdgeStep;
    state_.exportCfg.longEdge = clampLongEdge(stepped);
  }

  void toggleOverwrite() { state_.exportCfg.overwrite = !state_.exportCfg.overwrite; }

  // The Color space choice (Keep source / sRGB / Display P3 / Adobe RGB). A
  // setting like the rest: no undo step, no re-render, the picture is not
  // touched; the conversion happens in the export's own render.
  color::ExportSpace colorSpace() const { return state_.exportCfg.space; }
  void setColorSpace(color::ExportSpace s) { state_.exportCfg.space = s; }

  // ---------------- Queries for the UI ----------------

  // A batch is running (queued or rendering).
  bool busy() const { return workers_.exporter.busy(); }
  size_t done() const { return workers_.exporter.done(); }
  size_t total() const { return workers_.exporter.total(); }

  // "Export..." needs an open picture and no export already running.
  bool canExportImage() const {
    return state_.editor.chain.image != nullptr && !busy();
  }

  // "Export Selected..." / "Export All Shown..." need pictures in the strip and
  // no batch already running.
  bool canExportBatch() const {
    return !state_.library.film.files.empty() && !busy();
  }

  // "Stop Export" is only live while a batch runs.
  bool canStopExport() const { return busy(); }

  // ---------------- Batch export from the filmstrip ----------------
  // File > Export Selected... / Export All Shown... write every picked picture
  // to one folder with the Export pane's settings. Like Sync Settings, the
  // pictures are not open, so the work is a pure function of each picture's
  // FILE and its sidecar (exportPicture in engine/workers/export_worker.hpp: decode,
  // load the edits into a local AdjustmentSet, orient -> straighten -> crop ->
  // render, resize, encode). The open picture is exported from its sidecar
  // too, so its pending edits are flushed to disk first. Unlike Sync it can be
  // stopped: Stop Export drops what is queued and abandons the picture being
  // rendered. Export only READS sidecars, so it does not block opening
  // pictures or editing; a picture is exported with the edits it has on disk
  // when the batch reaches it.

  // What the last (or current) batch has done so far, for the status line.
  struct Run {
    bool active = false;
    bool single = false; // the open picture's export (one picture, one file)
    bool is16 = false;   // single only: written at 16 bits per channel (PNG or TIFF)
    size_t total = 0, ok = 0, bad = 0, cancelled = 0, shown = 0;
    std::string firstErr, folder;
    color::ExportSpace space = color::ExportSpace::KeepSource; // batch: what was asked for
  };
  const Run &run() const { return run_; }

  // The pictures of the strip in strip order, as the filter shows them: only
  // the selected ones, or all of them.
  std::vector<std::string> exportTargets(bool selectedOnly) const {
    std::vector<std::string> paths;
    const auto &f = state_.library.film;
    for (const int i : f.view)
      if (i >= 0 && static_cast<size_t>(i) < f.files.size() &&
          (!selectedOnly || f.files[static_cast<size_t>(i)].selected))
        paths.push_back(f.files[static_cast<size_t>(i)].path);
    return paths;
  }

  void exportSelected() { startExportBatch(exportTargets(true)); }
  void exportAllShown() { startExportBatch(exportTargets(false)); }

  void startExportBatch(std::vector<std::string> paths) {
    if (state_.editor.chain.dragging || refuseWhileBusy())
      return;
    if (paths.empty()) {
      ui_.setStatus(
          "Select pictures in the filmstrip first (Ctrl+click, Shift+click), "
          "or use Export All Shown",
          true);
      return;
    }
    auto dir = dialogs_.openFolder("Export to Folder");
    if (!dir)
      return;       // user cancelled
    sidecar_.flush(); // the open picture's latest edits must be on disk
    ExportSettings s = makeSettings(*dir);
    const size_t n = paths.size();
    if (!workers_.exporter.start(std::move(paths), std::move(s)))
      return;
    run_ = Run{};
    run_.active = true;
    run_.total = n;
    run_.folder = *dir;
    run_.space = state_.exportCfg.space;
    ui_.setStatus("Exporting " + std::to_string(n) + " photo(s)...", false);
  }

  void stopExport() {
    if (workers_.exporter.busy()) {
      workers_.exporter.cancel();
      ui_.setStatus("Stopping the export...", false);
    }
  }

  // Polled once per frame from pumpFrame() (controller.hpp).
  void collectExportJob() {
    if (!run_.active)
      return;
    // Ask BEFORE collecting: if the worker was already done, collect() below
    // returns the last outcomes and nothing more can arrive.
    const bool finished = !workers_.exporter.busy();
    ExportOutcome single;
    for (const ExportOutcome &o : workers_.exporter.collect()) {
      if (run_.single)
        single = o;
      if (o.ok)
        ++run_.ok;
      else if (o.cancelled)
        ++run_.cancelled;
      else if (++run_.bad == 1)
        run_.firstErr = pictureLabel(o.path) + ": " + o.error;
    }
    const size_t handled = run_.ok + run_.bad + run_.cancelled;
    if (run_.single) {
      if (finished)
        finishSingle(single);
      return;
    }
    if (!finished) {
      if (handled != run_.shown && run_.cancelled == 0) {
        run_.shown = handled;
        ui_.setStatus("Exporting " + std::to_string(handled) + " of " +
                      std::to_string(run_.total) + "...",
                  false);
      }
      return;
    }
    run_.active = false;
    const std::string where = baseName(run_.folder);
    if (run_.cancelled > 0)
      ui_.setStatus("Export stopped: " + std::to_string(run_.ok) + " exported" +
                    (run_.bad ? ", " + std::to_string(run_.bad) + " skipped"
                              : std::string()) +
                    ", " + std::to_string(run_.cancelled) + " not exported",
                run_.bad > 0);
    else if (run_.bad > 0)
      ui_.setStatus("Exported " + std::to_string(run_.ok) + ", skipped " +
                    std::to_string(run_.bad) + " (" + run_.firstErr + ")",
                true);
    else
      ui_.setStatus("Exported " + std::to_string(run_.ok) + " photo(s) to " + where +
                    (run_.space != color::ExportSpace::KeepSource
                         ? std::string(" as ") + color::exportLabel(run_.space)
                         : std::string()),
                false);
  }

  // ---------------- Single export: the open picture ----------------
  // Exports the picture as you see it (every edit, crop and rotation applied).
  // The format follows the file name the user picks (.jpg / .jpeg / .png); the
  // Export pane's format choice only decides what the dialog offers first.
  //
  // It is a one-picture job for the ExportWorker, over the picture that is
  // already in memory: the editor's decoded original and a snapshot of its
  // current edits go to the worker, which renders them with the same code as a
  // batch (exportRendered). The UI thread only asks for the file name and
  // queues the job, so it never freezes, and since the job starts from the
  // original and the edits (not from the pixels on screen) there is nothing
  // to wait for: a render or rebuild still in flight cannot make it stale.
  // The result is reported by collectExportJob().
  void exportImage() {
    const EditorState &e = state_.editor;
    if (!e.chain.image || !e.chain.original || refuseWhileBusy())
      return; // nothing open to export, or an export already running

    // "photo", or "photo-copy2" for a virtual copy, so a copy's export is kept
    // apart from the original's. (exportStemOf is the same naming the batch
    // uses.)
    const std::string stem = exportStemOf(e.imagePath);

    // The dialog offers the pane's format first, then the others.
    const ExportFormat paneFormat = state_.exportCfg.format;
    std::vector<FileFilter> filters;
    auto addFilter = [&](ExportFormat f) {
      const char *name = image_formats::isJpegFormat(f)   ? "JPEG Image"
                         : image_formats::isPngFormat(f)  ? "PNG Image"
                         : image_formats::isTiffFormat(f) ? "TIFF Image"
                                                          : "WebP Image";
      const std::string pattern = image_formats::isJpegFormat(f)   ? "*.jpg;*.jpeg"
                                  : image_formats::isPngFormat(f)  ? "*.png"
                                  : image_formats::isTiffFormat(f) ? "*.tif;*.tiff"
                                                                   : "*.webp";
      for (const FileFilter &have : filters)
        if (have.pattern == pattern)
          return;
      filters.push_back({name, pattern});
    };
    addFilter(paneFormat);
    for (ExportFormat f : {ExportFormat::Jpeg, ExportFormat::Png, ExportFormat::Tiff8, ExportFormat::WebP})
      addFilter(f);
    auto path = dialogs_.saveFile(
        std::string("Export as ") + image_formats::exportName(paneFormat),
        stem + "-edit." + image_formats::exportExtension(paneFormat), filters,
        image_formats::exportExtension(paneFormat));
    if (!path)
      return; // user cancelled

    // The file name decides the format; no usable extension: use the pane's
    // format and name the file for it.
    std::string out = *path;
    bool known = false;
    ExportFormat chosen = image_formats::exportFormatForPath(out, paneFormat, &known);
    if (!known) {
      chosen = paneFormat;
      out += std::string(".") + image_formats::exportExtension(chosen);
    }

    // The dialog took time: the picture may have been closed meanwhile.
    if (!e.chain.original) {
      ui_.setStatus("Export failed: the picture was closed", true);
      return;
    }

    // The file name decides the format (the pane's choice only decides the bit
    // depth inside a family: a .tif is 16-bit when the pane says TIFF 16-bit).
    ExportSettings s = makeSettings(std::string());
    s.format = chosen;
    s.quality = chosen == ExportFormat::WebP ? state_.exportCfg.webpQuality
                                             : state_.exportCfg.jpegQuality;
    s.targetFile = out;
    // The LUT's table comes from the resolve worker, never from the file here. If the
    // picture uses a LUT that is still loading, exporting now would leave its look out
    // without a word, so ask for another try (the table arrives within moments).
    const LutNow lutNow = resolveCurrentLut(state_, workers_);
    if (lutNow.pending && e.adjust.get(AdjId::LutAmount) > 0.0f) {
      ui_.setStatus("Export failed: the LUT is still loading, try again in a moment", true);
      return;
    }
    ExportInMemory mem;
    mem.original = e.chain.original;
    mem.geometry = ExportGeometry{e.adjust.orient(), e.adjust.angle(),
                                  e.adjust.expand(), e.adjust.crop(),
                                  e.adjust.spots(), e.adjust.lens()};
      mem.geometry.persp = e.adjust.perspective();
    mem.params = e.adjust.buildRenderParams(lutNow.table);
    if (e.chain.pv2) { // a RAW: the worker renders the linear picture with these settings first
      mem.pv2 = e.chain.pv2Raw; // the worker applies lens and spots itself
      mem.pv2Params = pv2ParamsFromAdj(e.adjust.values(), *e.chain.pv2);
    }
    mem.assign = e.photo.assign; // the live choice: it may not be on disk yet
    const bool is16 = image_formats::exportIs16(s.format);
    if (!workers_.exporter.startPicture(e.imagePath, std::move(mem),
                                        std::move(s))) {
      ui_.setStatus("Export failed: couldn't start it", true);
      return;
    }
    run_ = Run{};
    run_.active = true;
    run_.single = true;
    run_.is16 = is16;
    run_.total = 1;
    run_.folder = out;
    ui_.setStatus("Exporting " + baseName(out) + "...", false);
  }

private:
  State &state_;
  Workers &workers_;
  SidecarSession &sidecar_;
  UiController &ui_;
  Dialogs &dialogs_;

  static constexpr int kJpegQualityMin = 1;
  static constexpr int kJpegQualityMax = 100;

  // kExportLongEdgeMin / Max / Step come from app/constants/layout.hpp (plain numbers, so
  // this controller needs no UI header for them).
  static int clampLongEdge(int px) {
    return std::clamp(px, kExportLongEdgeMin, kExportLongEdgeMax);
  }

  // The status line for the finished single export. `o` is its outcome (empty
  // if none arrived, which only an out-of-memory worker can cause).
  void finishSingle(const ExportOutcome &o) {
    run_.active = false;
    const std::string name = baseName(run_.folder);
    if (o.ok) {
      const bool resized = o.width != o.fullWidth || o.height != o.fullHeight;
      ui_.setStatus("Exported " + baseName(o.outFile) +
                    std::string(run_.is16 ? " [16-bit]" : "") + o.note +
                    (resized ? " (" + std::to_string(o.width) + " × " +
                                   std::to_string(o.height) + ")"
                             : std::string()),
                false);
    } else if (o.cancelled)
      ui_.setStatus("Export stopped", false);
    else
      ui_.setStatus("Export failed: " +
                    (o.error.empty() ? "couldn't write " + name : o.error),
                true);
  }

  // While a batch runs, a second one can't start. Says so in the status bar.
  bool refuseWhileBusy() const {
    if (!workers_.exporter.busy())
      return false;
    ui_.setStatus("Wait for the export to finish (or use Stop Export)", true);
    return true;
  }

  // The pane's settings as the worker wants them. `removeGps` only counts
  // together with `keepMetadata`.
  ExportSettings makeSettings(const std::string &folder) const {
    const ExportState &c = state_.exportCfg;
    ExportSettings s;
    s.format = c.format;
    s.quality = c.format == ExportFormat::WebP ? c.webpQuality : c.jpegQuality;
    s.webpLossless = c.webpLossless;
    s.keepMetadata = c.keepMetadata;
    s.removeGps = c.removeGps && c.keepMetadata;
    s.resize = c.resize;
    s.longEdge = c.longEdge;
    s.overwrite = c.overwrite;
    s.space = c.space;
    s.folder = folder;
    return s;
  }

  Run run_;
};