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
  inline bool isReadableExt(const std::string &ext)
  {
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "tif" || ext == "tiff" || ext == "webp";
  }
} // namespace image_formats
