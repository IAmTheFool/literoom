// app/panes/export_pane.hpp: the Export pane (buildExportPane)
#pragma once

#include <cmath>      // std::lround
#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display, EdgeInsets

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kExportActivity
#include "app/constants/layout.hpp"   // kExportLongEdgeMax, kExportLongEdgeMin
#include "app/constants/theme.hpp"    // kColorTextMuted
#include "app/controller/controller.hpp" // controller.exporter
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"  // SliderSpec, buildSliderRow, sidebarButton
#include "engine/color/export_space.hpp" // color::ExportSpace, exportLabel
#include "engine/core/geometry.hpp" // Dims
#include "engine/core/raster_ops.hpp" // fitLongEdge

// -- "Export" pane: format, JPEG quality, metadata, color space, and the Export button.
// (The File menu's Export... and Ctrl+E use these same settings.)
inline View buildExportPane(App &app) {
  View exportPane;
  exportPane.style.width = Size::full();
  exportPane.style.direction = FlexDirection::Column;
  exportPane.style.gap = 6.0f;
  exportPane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kExportActivity ? Display::Flex
                                                      : Display::None;
  });

  Text exportHint;

  exportHint.label = "Saves the picture as you see it, with every edit, crop "
                     "and rotation applied.";

  exportHint.fontSize = 12.0f;
  exportHint.color = kColorTextMuted;
  exportHint.style.margin = EdgeInsets{0, 0, 6, 0};
  exportHint.style.width = Size::full();
  exportPane.addChild(std::move(exportHint));

  // One button per export format.
  struct FormatButton {
    ExportFormat format;
    const char *label;
  };
  for (const FormatButton &b : {FormatButton{ExportFormat::Png, "PNG  (lossless)"},
                                FormatButton{ExportFormat::Png16, "PNG  16-bit"},
                                FormatButton{ExportFormat::Jpeg, "JPEG"},
                                FormatButton{ExportFormat::Tiff8, "TIFF"},
                                FormatButton{ExportFormat::Tiff16, "TIFF  16-bit"},
                                FormatButton{ExportFormat::WebP, "WebP"}}) {
    const ExportFormat f = b.format;
    exportPane.addChild(sidebarButton(
        b.label, [&app, f] { app.controller.exporter.setFormat(f); },
        [&app, f] { return app.controller.exporter.format() == f; }));
  }

  Text png16Hint;
  png16Hint.label = std::function<std::string()>([]() -> std::string {
    return "16 bits per channel: smooth gradients survive heavy edits. "
           "Larger files, and not every program opens them.";
  });
  png16Hint.fontSize = 11.0f;
  png16Hint.color = kColorTextMuted;
  png16Hint.style.margin = EdgeInsets{4, 0, 0, 0};
  png16Hint.style.display = std::function<Display()>([&app] {
    return image_formats::exportIs16(app.controller.exporter.format()) ? Display::Flex
                                                                       : Display::None;
  });
  exportPane.addChild(std::move(png16Hint));

  // TIFF and WebP: what travels with the picture.
  Text containerHint;
  containerHint.label = std::function<std::string()>([]() -> std::string {
    return "The color profile is written into the file. EXIF (camera data, "
           "location) is not carried into TIFF and WebP yet; use JPEG for that.";
  });
  containerHint.fontSize = 11.0f;
  containerHint.color = kColorTextMuted;
  containerHint.style.margin = EdgeInsets{4, 0, 0, 0};
  containerHint.style.display = std::function<Display()>([&app] {
    const ExportFormat f = app.controller.exporter.format();
    return image_formats::isTiffFormat(f) || image_formats::isWebpFormat(f)
               ? Display::Flex
               : Display::None;
  });
  exportPane.addChild(std::move(containerHint));

  // WebP: lossless or lossy.
  View webpOptions;
  webpOptions.style.width = Size::full();
  webpOptions.style.direction = FlexDirection::Column;
  webpOptions.style.gap = 6.0f;
  webpOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  webpOptions.style.display = std::function<Display()>([&app] {
    return app.controller.exporter.format() == ExportFormat::WebP ? Display::Flex
                                                                  : Display::None;
  });
  webpOptions.addChild(sidebarButton(
      "Lossless (exact pixels, bigger file)",
      [&app] {
        app.controller.exporter.setWebpLossless(!app.state.exportCfg.webpLossless);
      },
      [&app] { return app.state.exportCfg.webpLossless; }));
  exportPane.addChild(std::move(webpOptions));

  // The Quality slider: JPEG, and lossy WebP.
  View qualityOptions;
  qualityOptions.style.width = Size::full();
  qualityOptions.style.direction = FlexDirection::Column;
  qualityOptions.style.gap = 6.0f;
  qualityOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  qualityOptions.style.display = std::function<Display()>([&app] {
    const ExportFormat f = app.controller.exporter.format();
    const bool lossy = f == ExportFormat::Jpeg ||
                       (f == ExportFormat::WebP && !app.state.exportCfg.webpLossless);
    return lossy ? Display::Flex : Display::None;
  });
  SliderSpec qualitySlider;
  qualitySlider.name = "Quality";
  qualitySlider.lo = 1.0f;
  qualitySlider.hi = 100.0f;
  qualitySlider.get = [&app] {
    return static_cast<float>(app.controller.exporter.quality());
  };
  qualitySlider.set = [&app](float v) { app.controller.exporter.setQuality(v); };
  qualitySlider.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  qualitySlider.affectsPixels = false; // a setting, not an edit: no re-render
  qualityOptions.addChild(buildSliderRow(app, qualitySlider));
  exportPane.addChild(std::move(qualityOptions));

  // JPEG only: the EXIF block.
  View jpegOptions;
  jpegOptions.style.width = Size::full();
  jpegOptions.style.direction = FlexDirection::Column;
  jpegOptions.style.gap = 6.0f;
  jpegOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  jpegOptions.style.display = std::function<Display()>([&app] {
    return app.controller.exporter.format() == ExportFormat::Jpeg ? Display::Flex
                                                                  : Display::None;
  });

  jpegOptions.addChild(sidebarButton(
      "Keep EXIF & color profile",
      [&app] { app.controller.exporter.toggleKeepMetadata(); },
      [&app] { return app.state.exportCfg.keepMetadata; }));
  // Only meaningful with the metadata kept (without it there is no GPS block to
  // carry), so it is dimmed otherwise.
  jpegOptions.addChild(sidebarButton(
      "Remove location (GPS)", [&app] { app.controller.exporter.toggleRemoveGps(); },
      [&app] { return app.state.exportCfg.removeGps && app.state.exportCfg.keepMetadata; },
      false, [&app] { return app.state.exportCfg.keepMetadata; }));
  exportPane.addChild(std::move(jpegOptions));

  // Color space applies to every format. Keep source is today's behavior (nothing
  // converted, the source's own profile travels with the picture); a space converts the
  // colors into it and embeds its profile.
  View colorOptions;
  colorOptions.style.width = Size::full();
  colorOptions.style.direction = FlexDirection::Column;
  colorOptions.style.gap = 6.0f;
  colorOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  Text colorTitle;
  colorTitle.label = "Color space";
  colorTitle.fontSize = 12.0f;
  colorTitle.color = kColorTextMuted;
  colorOptions.addChild(std::move(colorTitle));
  for (const color::ExportSpace space :
       {color::ExportSpace::KeepSource, color::ExportSpace::Srgb,
        color::ExportSpace::DisplayP3, color::ExportSpace::AdobeRgb})
    colorOptions.addChild(sidebarButton(
        color::exportLabel(space),
        [&app, space] { app.controller.exporter.setColorSpace(space); },
        [&app, space] { return app.controller.exporter.colorSpace() == space; }));
  Text colorHint;
  colorHint.label = std::function<std::string()>([&app]() -> std::string {
    const color::ExportSpace space = app.controller.exporter.colorSpace();
    if (space == color::ExportSpace::KeepSource)
      return "Writes the picture as it is, with the color profile it came with.";
    return std::string("Converts the colors to ") + color::exportLabel(space) +
           " and embeds its profile, so other programs show them the same.";
  });
  colorHint.fontSize = 11.0f;
  colorHint.color = kColorTextMuted;
  colorHint.style.width = Size::full();
  colorOptions.addChild(std::move(colorHint));
  exportPane.addChild(std::move(colorOptions));

  // Resize applies to every format, so it sits outside the JPEG-only options.
  View resizeOptions;
  resizeOptions.style.width = Size::full();
  resizeOptions.style.direction = FlexDirection::Column;
  resizeOptions.style.gap = 6.0f;
  resizeOptions.style.margin = EdgeInsets{6, 0, 0, 0};
  resizeOptions.addChild(sidebarButton(
      "Resize to long edge", [&app] { app.controller.exporter.toggleResize(); },
      [&app] { return app.state.exportCfg.resize; }));

  View resizeDetail;
  resizeDetail.style.width = Size::full();
  resizeDetail.style.direction = FlexDirection::Column;
  resizeDetail.style.gap = 6.0f;
  resizeDetail.style.display = std::function<Display()>(
      [&app] { return app.state.exportCfg.resize ? Display::Flex : Display::None; });

  SliderSpec edgeSlider;
  edgeSlider.name = "Long edge";
  edgeSlider.lo = static_cast<float>(kExportLongEdgeMin);
  edgeSlider.hi = static_cast<float>(kExportLongEdgeMax);
  edgeSlider.get = [&app] { return static_cast<float>(app.state.exportCfg.longEdge); };
  edgeSlider.set = [&app](float v) { app.controller.exporter.setLongEdge(v); };
  edgeSlider.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v))) + " px";
  };
  edgeSlider.affectsPixels = false; // a setting, not an edit: no re-render
  resizeDetail.addChild(buildSliderRow(app, edgeSlider));

  Text resizeInfo;
  resizeInfo.label = std::function<std::string()>([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return "";
    const int w = app.state.editor.chain.image->width, h = app.state.editor.chain.image->height;
    const Dims d = fitLongEdge(w, h, app.state.exportCfg.longEdge);
    if (d.w == w && d.h == h)
      return "Already within " + std::to_string(app.state.exportCfg.longEdge) +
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
      "Export...", [&app] { app.controller.exporter.exportImage(); }, {}, true,
      [&app] { return app.controller.exporter.canExportImage(); }));

  // Batch export: the same settings, applied to the filmstrip's pictures.
  View batchOptions;
  batchOptions.style.width = Size::full();
  batchOptions.style.direction = FlexDirection::Column;
  batchOptions.style.gap = 6.0f;
  batchOptions.style.margin = EdgeInsets{12, 0, 0, 0};
  Text batchHint;
  batchHint.label = std::function<std::string()>([&app]() -> std::string {
    if (app.controller.exporter.busy())
      return "Exporting " + std::to_string(app.controller.exporter.done()) +
             " of " + std::to_string(app.controller.exporter.total()) + "...";
    return "Batch: exports the picked filmstrip photos (Ctrl+click, "
           "Shift+click) to one folder, each with its own edits.";
  });
  batchHint.fontSize = 12.0f;
  batchHint.color = kColorTextMuted;
  batchOptions.addChild(std::move(batchHint));
  batchOptions.addChild(sidebarButton(
      "Overwrite existing files", [&app] { app.controller.exporter.toggleOverwrite(); },
      [&app] { return app.state.exportCfg.overwrite; }));
  batchOptions.addChild(sidebarButton(
      "Export Selected...", [&app] { app.controller.exporter.exportSelected(); }, {},
      true, [&app] { return app.controller.exporter.canExportBatch(); }));
  batchOptions.addChild(sidebarButton(
      "Export All Shown...", [&app] { app.controller.exporter.exportAllShown(); }, {},
      false, [&app] { return app.controller.exporter.canExportBatch(); }));
  batchOptions.addChild(sidebarButton(
      "Stop Export", [&app] { app.controller.exporter.stopExport(); }, {}, false,
      [&app] { return app.controller.exporter.canStopExport(); }));
  exportPane.addChild(std::move(batchOptions));

  return exportPane;
}