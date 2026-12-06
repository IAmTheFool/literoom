// app/services/saved_edits.hpp: saved edits: where the sidecar file is, and a picture's name
//
// photo.jpg's edits live in photo.jpg.literoom.json beside it. Reading, writing
// and autosaving it, and the Info pane's camera data and color tag, are
// EditorController (loadSidecar, saveSidecar, flushSidecar, autosaveSidecar,
// currentPhotoInfo, currentColorTag, announceColorTag). This header keeps the
// two helpers the controllers, the presets and the virtual copies share.
#pragma once

#include <filesystem> // std::filesystem::path
#include <string>     // std::string, std::to_string

#include "app/state/state.hpp"
#include "engine/io/file_utils.hpp"    // baseName
#include "engine/io/sidecar_file.hpp"  // sidecarFilePath
#include "engine/io/virtual_copy.hpp"  // vcImageOf, vcCopyOf

inline std::filesystem::path sidecarPath(const std::string &imagePath) {
  return sidecarFilePath(imagePath); // engine/io/sidecar_file.hpp: the one definition
}

// A picture's name for messages and the title bar: a virtual copy shows as
// "photo.jpg [Copy 2]".
inline std::string pictureLabel(const std::string &path) {
  std::string s = baseName(vcImageOf(path));
  if (const int n = vcCopyOf(path); n > 0)
    s += " [Copy " + std::to_string(n) + "]";
  return s;
}
