// readable_ext.hpp - Which file extensions the app takes as pictures. No includes beyond <string>, so
// file_utils.hpp (the folder scan) and image_formats.hpp (everything else about formats) can both use it.
//
//   image_formats::isReadableExt   the file names the filmstrip, File > Open and the folder scan take:
//                                  JPEG, PNG, TIFF and WebP. A file is recognized by its CONTENT when it is
//                                  opened (image_formats.hpp sniffFile); the name only decides what is listed.
#pragma once
#include <string>

namespace image_formats
{
  // `ext` is lower case without the dot (fileExtLower).
  // Camera RAW names (lower case, no dot). Always false without LITEROOM_RAW. View-only for now:
  // PV2 cannot edit them yet, so nothing is saved or exported for these files.
  inline bool isRawExt([[maybe_unused]] const std::string &ext)
  {
#ifdef LITEROOM_RAW
    for (const char *raw : {"dng", "cr2", "cr3", "nef", "nrw", "arw", "raf", "orf", "rw2", "pef", "srw"})
      if (ext == raw)
        return true;
#endif
    return false;
  }

  inline bool isReadableExt(const std::string &ext)
  {
    if (isRawExt(ext))
      return true;
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "tif" || ext == "tiff" || ext == "webp";
  }
} // namespace image_formats
