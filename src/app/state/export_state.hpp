// app/state/export_state.hpp: the Export pane's settings (`state.exportCfg`)

#pragma once

#include "engine/color/export_space.hpp" // color::ExportSpace

struct ExportState {
  bool jpeg = true;      // the format the Export dialog offers first
  bool png16 = false;    // PNG export writes 16 bits per channel (the pane's
                         // "PNG  16-bit"); never set together with `jpeg`
  int jpegQuality = 92;  // 1..100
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
