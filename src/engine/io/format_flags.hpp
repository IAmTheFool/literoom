// format_flags.hpp - Which optional picture formats this build has, and which file extensions the app
// takes. No includes of its own beyond <string>, so file_utils.hpp (the folder scan) and
// image_formats.hpp (everything else about formats) can both use it.
//
//   kTiffSupported / kWebpSupported   true when CMake was given -DLITEROOM_TIFF=ON / -DLITEROOM_WEBP=ON
//                                     (libtiff / libwebp are then linked, see CMakeLists.txt). PNG and JPEG
//                                     are always there (liteui reads and writes them).
//   image_formats::isReadableExt      the file names the filmstrip, File > Open and the folder scan take
#pragma once
#include <string>

#if defined(LITEROOM_TIFF)
inline constexpr bool kTiffSupported = true;
#else
inline constexpr bool kTiffSupported = false;
#endif

#if defined(LITEROOM_WEBP)
inline constexpr bool kWebpSupported = true;
#else
inline constexpr bool kWebpSupported = false;
#endif

namespace image_formats
{
  // `ext` is lower case without the dot (fileExtLower).
  inline bool isReadableExt(const std::string &ext)
  {
    if (ext == "jpg" || ext == "jpeg" || ext == "png")
      return true;
    if (kTiffSupported && (ext == "tif" || ext == "tiff"))
      return true;
    if (kWebpSupported && ext == "webp")
      return true;
    return false;
  }
} // namespace image_formats
