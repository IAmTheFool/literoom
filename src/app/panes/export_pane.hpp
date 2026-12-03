// app/panes/export_pane.hpp: the Export pane (buildExportPane)
#pragma once

#include <cmath>      // std::lround
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display, EdgeInsets

#include "app/constants/activity.hpp" // kExportActivity
#include "app/constants/layout.hpp" // kExportLongEdgeMax, kExportLongEdgeMin
#include "app/constants/theme.hpp" // kColorTextMuted
#include "app/controller/controller.hpp" // controller.exporter
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"       // SliderSpec, buildSliderRow, sidebarButton
#include "engine/core/geometry.hpp"     // Dims
#include "engine/core/raster_ops.hpp"   // fitLongEdge

// -- "Export" pane: format, JPEG quality, metadata, and the Export button.
// (The File menu's Export... and Ctrl+E use these same settings.)
inline View buildExportPane() {
  View exportPane;
  exportPane.style.width = Size::full();
  exportPane.style.direction = FlexDirection::Column;
  exportPane.style.gap = 6.0f;
  exportPane.style.display = std::function<Display()>([] {
    return state.ui.activeActivity == kExportActivity ? Display::Flex
                                                   : Display::None;
  });

  Text exportHint;
  exportHint.label = std::function<std::string()>([]() -> std::string {
    return state.editor.image ? "Saves the picture as you see it, with every edit, "
                         "crop and rotation applied."
                       : "Open an image to export it.";
  });
  exportHint.fontSize = 12.0f;
  exportHint.color = kColorTextMuted;
  exportHint.style.margin = EdgeInsets{0, 0, 6, 0};
  exportPane.addChild(std::move(exportHint));

  exportPane.addChild(sidebarButton(
      "PNG  (lossless)",
      [] { controller.exporter.setFormat(ExportController::Format::Png); },
      [] { return !state.exportCfg.jpeg && !state.exportCfg.png16; }));
  exportPane.addChild(sidebarButton(
      "PNG  16-bit",
      [] { controller.exporter.setFormat(ExportController::Format::Png16); },
      [] { return !state.exportCfg.jpeg && state.exportCfg.png16; }));
  exportPane.addChild(sidebarButton(
      "JPEG",
      [] { controller.exporter.setFormat(ExportController::Format::Jpeg); },
      [] { return state.exportCfg.jpeg; }));

  Text png16Hint;
  png16Hint.label = std::function<std::string()>([]() -> std::string {
    return "16 bits per channel: smooth gradients survive heavy edits. "
           "Larger files, and not every program opens them.";
  });
  png16Hint.fontSize = 11.0f;
  png16Hint.color = kColorTextMuted;
  png16Hint.style.margin = EdgeInsets{4, 0, 0, 0};
  png16Hint.style.display = std::function<Display()>([] {
    return !state.exportCfg.jpeg && state.exportCfg.png16 ? Display::Flex
                                                  : Display::None;
  });
  exportPane.addChild(std::move(png16Hint));

  View jpegOptions;
  jpegOptions.style.width = Size::full();
  jpegOptions.style.direction = FlexDirection::Column;
  jpegOptions.style.gap = 6.0f;
  jpegOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  jpegOptions.style.display = std::function<Display()>(
      [] { return state.exportCfg.jpeg ? Display::Flex : Display::None; });

  SliderSpec qualitySlider;
  qualitySlider.name = "Quality";
  qualitySlider.lo = 1.0f;
  qualitySlider.hi = 100.0f;
  qualitySlider.get = [] { return static_cast<float>(state.exportCfg.jpegQuality); };
  qualitySlider.set = [](float v) { controller.exporter.setJpegQuality(v); };
  qualitySlider.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  qualitySlider.affectsPixels = false; // a setting, not an edit: no re-render
  jpegOptions.addChild(buildSliderRow(qualitySlider));

  jpegOptions.addChild(sidebarButton(
      "Keep EXIF & color profile",
      [] { controller.exporter.toggleKeepMetadata(); },
      [] { return state.exportCfg.keepMetadata; }));
  // Only meaningful with the metadata kept (without it there is no GPS block to
  // carry), so it is dimmed otherwise.
  jpegOptions.addChild(sidebarButton(
      "Remove location (GPS)", [] { controller.exporter.toggleRemoveGps(); },
      [] { return state.exportCfg.removeGps && state.exportCfg.keepMetadata; }, false,
      [] { return state.exportCfg.keepMetadata; }));
  exportPane.addChild(std::move(jpegOptions));

  // Resize applies to both formats, so it sits outside the JPEG-only options.
  View resizeOptions;
  resizeOptions.style.width = Size::full();
  resizeOptions.style.direction = FlexDirection::Column;
  resizeOptions.style.gap = 6.0f;
  resizeOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  resizeOptions.addChild(sidebarButton(
      "Resize to long edge", [] { controller.exporter.toggleResize(); },
      [] { return state.exportCfg.resize; }));

  View resizeDetail;
  resizeDetail.style.width = Size::full();
  resizeDetail.style.direction = FlexDirection::Column;
  resizeDetail.style.gap = 6.0f;
  resizeDetail.style.display = std::function<Display()>(
      [] { return state.exportCfg.resize ? Display::Flex : Display::None; });

  SliderSpec edgeSlider;
  edgeSlider.name = "Long edge";
  edgeSlider.lo = static_cast<float>(kExportLongEdgeMin);
  edgeSlider.hi = static_cast<float>(kExportLongEdgeMax);
  edgeSlider.get = [] { return static_cast<float>(state.exportCfg.longEdge); };
  edgeSlider.set = [](float v) { controller.exporter.setLongEdge(v); };
  edgeSlider.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v))) + " px";
  };
  edgeSlider.affectsPixels = false; // a setting, not an edit: no re-render
  resizeDetail.addChild(buildSliderRow(edgeSlider));

  Text resizeInfo;
  resizeInfo.label = std::function<std::string()>([]() -> std::string {
    if (!state.editor.image)
      return "";
    const int w = state.editor.image->width, h = state.editor.image->height;
    const Dims d = fitLongEdge(w, h, state.exportCfg.longEdge);
    if (d.w == w && d.h == h)
      return "Already within " + std::to_string(state.exportCfg.longEdge) +
             " px: exported at full size (" + std::to_string(w) + " × " +
             std::to_string(h) + ").";
    return "Exports at " + std::to_string(d.w) + " × " + std::to_string(d.h) +
           " px (from " + std::to_string(w) + " × " + std::to_string(h) + ").";
  });
  resizeInfo.fontSize = 12.0f;
  resizeInfo.color = kColorTextMuted;
  resizeDetail.addChild(std::move(resizeInfo));
  resizeOptions.addChild(std::move(resizeDetail));
  exportPane.addChild(std::move(resizeOptions));

  View exportGap;
  exportGap.style.height = Size::pixel(6);
  exportPane.addChild(std::move(exportGap));
  exportPane.addChild(sidebarButton(
      "Export...", [] { controller.exporter.exportImage(); }, {}, true,
      [] { return controller.exporter.canExportImage(); }));

  // Batch export: the same settings, applied to the filmstrip's pictures.
  View batchOptions;
  batchOptions.style.width = Size::full();
  batchOptions.style.direction = FlexDirection::Column;
  batchOptions.style.gap = 6.0f;
  batchOptions.style.margin = EdgeInsets{12, 0, 0, 0};
  Text batchHint;
  batchHint.label = std::function<std::string()>([]() -> std::string {
    if (controller.exporter.busy())
      return "Exporting " + std::to_string(controller.exporter.done()) + " of " +
             std::to_string(controller.exporter.total()) + "...";
    return "Batch: exports the picked filmstrip photos (Ctrl+click, "
           "Shift+click) to one folder, each with its own edits.";
  });
  batchHint.fontSize = 12.0f;
  batchHint.color = kColorTextMuted;
  batchOptions.addChild(std::move(batchHint));
  batchOptions.addChild(sidebarButton(
      "Overwrite existing files",
      [] { controller.exporter.toggleOverwrite(); },
      [] { return state.exportCfg.overwrite; }));
  batchOptions.addChild(sidebarButton(
      "Export Selected...", [] { controller.exporter.exportSelected(); }, {},
      true, [] { return controller.exporter.canExportBatch(); }));
  batchOptions.addChild(sidebarButton(
      "Export All Shown...", [] { controller.exporter.exportAllShown(); }, {},
      false, [] { return controller.exporter.canExportBatch(); }));
  batchOptions.addChild(sidebarButton(
      "Stop Export", [] { controller.exporter.stopExport(); }, {}, false,
      [] { return controller.exporter.canStopExport(); }));
  exportPane.addChild(std::move(batchOptions));

  return exportPane;
}