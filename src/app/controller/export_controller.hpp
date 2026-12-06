// app/controller/export_controller.hpp: everything the Export pane DOES

#pragma once

#include <algorithm> // std::clamp
#include <cmath>     // std::lround
#include <cstddef>   // size_t
#include <cstdint>   // uint32_t
#include <exception> // std::exception
#include <memory>    // std::shared_ptr
#include <optional>  // std::optional
#include <string>    // std::string, std::to_string
#include <utility>   // std::move
#include <vector>    // std::vector

#include "liteui.hpp" // openFolderPicker, saveFilePicker, CanvasImage,
                      // ImageBuffer, liteui_image::encodePng / jpegSizeOk /
                      // kJpegMaxSide

#include "app/controller/editor_controller.hpp" // EditorController
                                    // (finishGeometryJob, finishFullRender,
                                    // flushSidecar)
#include "app/services/saved_edits.hpp"     // pictureLabel
#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/state/state.hpp"     // State
#include "app/services/workers.hpp"         // Workers (.exporter)
#include "engine/core/geometry.hpp"       // Dims
#include "engine/core/image16.hpp"        // Image16
#include "engine/core/image16_convert.hpp" // toImageBuffer, exportPngOptions
#include "engine/core/raster_ops.hpp"     // fitLongEdge, resizeToLongEdge
#include "engine/io/color_tag.hpp"        // color_tag::colorTagOf, carryColorToPng,
                                   // dropEncoderColor
#include "engine/io/file_utils.hpp"       // baseName, fileExtLower, isJpegPath
#include "engine/io/virtual_copy.hpp"     // vcImageOf
#include "engine/render/render_core.hpp"  // renderToImage16
#include "app/constants/layout.hpp"           // kExportLongEdgeMin / Max / Step
#include "engine/workers/export_worker.hpp" // ExportSettings, ExportOutcome,
                                     // exportStemOf, saveJpegFile

class ExportController {
public:
  // The editor is asked to settle the picture before an export: finish the
  // geometry / render jobs still in flight, and put the open picture's latest
  // edits on disk for a batch. (Controller builds it after `editor`.)
  ExportController(State &state, Workers &workers, EditorController &editor,
                   UiController &ui)
      : state_(state), workers_(workers), editor_(editor), ui_(ui) {}

  // ---------------- Format ----------------
  // The pane's three buttons. State keeps this as two bools (`jpeg`, `png16`)
  // that must never both be true; the enum hides that rule from the UI.
  enum class Format { Png, Png16, Jpeg };

  Format format() const {
    const ExportState &c = state_.exportCfg;
    return c.jpeg ? Format::Jpeg : (c.png16 ? Format::Png16 : Format::Png);
  }

  void setFormat(Format f) {
    state_.exportCfg.jpeg = (f == Format::Jpeg);
    state_.exportCfg.png16 = (f == Format::Png16);
  }

  // ---------------- Settings ----------------
  // These are settings, not edits: no undo step, no re-render, the picture is
  // not touched.

  // The Quality slider hands over a float; it is rounded and kept in 1..100.
  void setJpegQuality(float v) {
    state_.exportCfg.jpegQuality =
        std::clamp(static_cast<int>(std::lround(v)), kJpegQualityMin,
                   kJpegQualityMax);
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

  // ---------------- Queries for the UI ----------------

  // A batch is running (queued or rendering).
  bool busy() const { return workers_.exporter.busy(); }
  size_t done() const { return workers_.exporter.done(); }
  size_t total() const { return workers_.exporter.total(); }

  // "Export..." needs an open picture.
  bool canExportImage() const { return state_.editor.image != nullptr; }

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
    size_t total = 0, ok = 0, bad = 0, cancelled = 0, shown = 0;
    std::string firstErr, folder;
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
    if (state_.editor.dragging || refuseWhileBusy())
      return;
    if (paths.empty()) {
      ui_.setStatus(
          "Select pictures in the filmstrip first (Ctrl+click, Shift+click), "
          "or use Export All Shown",
          true);
      return;
    }
    auto dir = openFolderPicker("Export to Folder");
    if (!dir)
      return;       // user cancelled
    editor_.flushSidecar(); // the open picture's latest edits must be on disk
    ExportSettings s = makeSettings(*dir);
    const size_t n = paths.size();
    if (!workers_.exporter.start(std::move(paths), std::move(s)))
      return;
    run_ = Run{};
    run_.active = true;
    run_.total = n;
    run_.folder = *dir;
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
    for (const ExportOutcome &o : workers_.exporter.collect()) {
      if (o.ok)
        ++run_.ok;
      else if (o.cancelled)
        ++run_.cancelled;
      else if (++run_.bad == 1)
        run_.firstErr = pictureLabel(o.path) + ": " + o.error;
    }
    const size_t handled = run_.ok + run_.bad + run_.cancelled;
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
      ui_.setStatus("Exported " + std::to_string(run_.ok) + " photo(s) to " + where,
                false);
  }

  // ---------------- Single export: the open picture ----------------
  // Exports the picture as you see it (every edit, crop and rotation applied).
  // The format follows the file name the user picks (.jpg / .jpeg / .png); the
  // Export pane's format choice only decides what the dialog offers first.
  void exportImage() {
    if (!state_.editor.image)
      return;            // nothing open to export
    // Never export the stale (pre-rebuild) picture or the stale frame of a
    // pending render. Both throw if the job was cancelled or failed; that is
    // reported here instead of escaping from a menu handler.
    try {
      editor_.finishGeometryJob();
      editor_.finishFullRender();
    } catch (const std::exception &ex) {
      ui_.setStatus(std::string("Export failed: ") + ex.what(), true);
      return;
    }

    // "photo", or "photo-copy2" for a virtual copy, so a copy's export is kept
    // apart from the original's. (exportStemOf is the same naming the batch
    // uses.)
    const std::string stem = exportStemOf(state_.editor.imagePath);

    const bool wantJpeg = state_.exportCfg.jpeg;
    auto path =
        wantJpeg
            ? saveFilePicker(
                  "Export as JPEG", stem + "-edit.jpg",
                  {{"JPEG Image", "*.jpg;*.jpeg"}, {"PNG Image", "*.png"}},
                  "jpg")
            : saveFilePicker(
                  state_.exportCfg.png16 ? "Export as PNG (16-bit)"
                                        : "Export as PNG",
                  stem + "-edit.png",
                  {{"PNG Image", "*.png"}, {"JPEG Image", "*.jpg;*.jpeg"}},
                  "png");
    if (!path)
      return; // user cancelled

    std::string out = *path;
    bool jpeg = isJpegPath(out);
    if (!jpeg && fileExtLower(out) != "png") { // no usable extension: use the
                                               // pane's format and name the
                                               // file for it
      jpeg = wantJpeg;
      out += jpeg ? ".jpg" : ".png";
    }
    // The file name decides the format; 16 bits only means something for PNG.
    const bool png16 = !jpeg && state_.exportCfg.png16;

    // The size that will be written: with "Resize", the long side is shrunk to
    // the chosen length (never enlarged). Checked here, before any work, so a
    // picture JPEG can't hold gets a message that says what to do about it.
    const Dims outSize = fitLongEdge(
        state_.editor.image->width, state_.editor.image->height,
        state_.exportCfg.resize ? state_.exportCfg.longEdge : 0);
    if (jpeg && !liteui_image::jpegSizeOk(static_cast<uint32_t>(outSize.w),
                                          static_cast<uint32_t>(outSize.h))) {
      ui_.setStatus("Too large for JPEG (" +
                    std::to_string(liteui_image::kJpegMaxSide) +
                    " px per side at most): turn on Resize, or export as PNG",
                true);
      return;
    }
    const bool resized = outSize.w != state_.editor.image->width ||
                         outSize.h != state_.editor.image->height;

    std::string err;
    const bool ok = png16 ? writePng16(out, resized, err)
                          : writeEightBit(out, jpeg, resized, err);

    // A PNG export carries its source's color tags (engine/io/color_tag.hpp). A PNG
    // source's profile can't go into a JPEG (it is deflate-compressed), which
    // the status says.
    const std::string source = vcImageOf(state_.editor.imagePath);
    std::string tagNote;
    if (ok && !jpeg) {
      color_tag::dropEncoderColor(out); // only the source's tags may stay
      const std::string kept = color_tag::carryColorToPng(out, source);
      if (!kept.empty())
        tagNote = " [" + kept + " kept]";
    } else if (ok && jpeg && !isJpegPath(source) &&
               !color_tag::colorTagOf(source).srgb)
      tagNote = " (color profile not carried into JPEG)";

    if (ok)
      ui_.setStatus("Exported " + baseName(out) +
                    std::string(png16 ? " [16-bit]" : "") + tagNote +
                    (resized ? " (" + std::to_string(outSize.w) + " × " +
                                   std::to_string(outSize.h) + ")"
                             : std::string()),
                false);
    else
      ui_.setStatus("Export failed: " +
                    (err.empty() ? "couldn't write " + baseName(out) : err),
                true);
  }

private:
  State &state_;
  Workers &workers_;
  EditorController &editor_;
  UiController &ui_;

  static constexpr int kJpegQualityMin = 1;
  static constexpr int kJpegQualityMax = 100;

  // kExportLongEdgeMin / Max / Step come from app/constants/layout.hpp (plain numbers, so
  // this controller needs no UI header for them).
  static int clampLongEdge(int px) {
    return std::clamp(px, kExportLongEdgeMin, kExportLongEdgeMax);
  }

  // While a batch runs, a second one can't start. Says so in the status bar.
  bool refuseWhileBusy() const {
    if (!workers_.exporter.busy())
      return false;
    ui_.setStatus("Wait for the export to finish (or use Stop Export)", true);
    return true;
  }

  // The pane's settings as the worker wants them. `removeGps` only counts
  // together with `keepMetadata`, and `png16` only for PNG.
  ExportSettings makeSettings(const std::string &folder) const {
    const ExportState &c = state_.exportCfg;
    ExportSettings s;
    s.jpeg = c.jpeg;
    s.png16 = !c.jpeg && c.png16;
    s.quality = c.jpegQuality;
    s.keepMetadata = c.keepMetadata;
    s.removeGps = c.removeGps && c.keepMetadata;
    s.resize = c.resize;
    s.longEdge = c.longEdge;
    s.overwrite = c.overwrite;
    s.folder = folder;
    return s;
  }

  // 16-bit PNG. The picture on screen is 8-bit, so the current source is
  // rendered again with the same edits, rounded to 16 bits once at the end
  // (render_core.hpp), and scaled the same way.
  bool writePng16(const std::string &out, bool resized, std::string &err) const {
    std::shared_ptr<Image16> big =
        state_.editor.source
            ? renderToImage16(*state_.editor.source,
                              state_.editor.adjust.buildRenderParams())
            : nullptr;
    if (big && resized)
      big = resizeToLongEdge(big, state_.exportCfg.longEdge);
    if (!big) {
      err = "couldn't render the picture";
      return false;
    }
    const std::optional<ImageBuffer> buf = toImageBuffer(*big);
    if (!buf) {
      err = "nothing to write";
      return false;
    }
    return liteui_image::encodePng(out, *buf, &err, exportPngOptions());
  }

  // JPEG or 8-bit PNG, from the picture that is on screen.
  bool writeEightBit(const std::string &out, bool jpeg, bool resized,
                     std::string &err) const {
    const std::shared_ptr<CanvasImage> outImage =
        resized ? resizeToLongEdge(state_.editor.image, state_.exportCfg.longEdge)
                : state_.editor.image;
    if (jpeg)
      return saveJpegFile(out, *outImage, state_.exportCfg.jpegQuality,
                          state_.exportCfg.keepMetadata,
                          state_.exportCfg.removeGps,
                          vcImageOf(state_.editor.imagePath), &err);
    const std::optional<ImageBuffer> buf = toImageBuffer(*outImage);
    if (!buf) {
      err = "nothing to write";
      return false;
    }
    return liteui_image::encodePng(out, *buf, &err, exportPngOptions());
  }

  Run run_;
};