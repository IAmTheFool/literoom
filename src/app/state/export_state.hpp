// app/state/export_state.hpp: the Export pane's settings (`state.exportCfg`)

#pragma once

#include "engine/color/export_space.hpp" // color::ExportSpace
#include "engine/io/image_formats.hpp"   // ExportFormat

struct ExportState {
  // The format the Export dialog offers first (the pane's buttons): PNG 8 / 16
  // bit, JPEG, TIFF 8 / 16 bit or WebP.
  ExportFormat format = ExportFormat::Jpeg;
  int jpegQuality = 92;  // 1..100
  int webpQuality = 85;  // 1..100 (lossy: picture quality; lossless: effort)
  bool webpLossless = false; // WebP: exact pixels, bigger files
  bool keepMetadata = true; // carry the photo's EXIF + ICC profile into a JPEG
  bool removeGps = false;   // ...but without the GPS location (JPEG only;
                            // needs keepMetadata)
  bool resize = false;      // shrink the export so its long side is longEdge
  int longEdge = 2048;      // px, kExportLongEdgeMin..kExportLongEdgeMax;
                            // never enlarges
  bool overwrite = false;   // batch export: replace files that exist (else
                            // "-2", "-3"...)
  // The color space written (the pane's "Color space"): Keep source writes what
  // the picture was, tags and all; a space converts the colors into it and
  // embeds its profile. A setting, not an edit.
  color::ExportSpace space = color::ExportSpace::KeepSource;
};
