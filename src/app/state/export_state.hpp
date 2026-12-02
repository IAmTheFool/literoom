// app/state/export_state.hpp: the Export pane's settings (`state.exportCfg`)
//
// Only the user's choices live here. The export itself runs on
// workers().exporter and is owned by ExportController.
// (The member is called exportCfg because `export` is a C++ keyword.)
#pragma once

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
};
