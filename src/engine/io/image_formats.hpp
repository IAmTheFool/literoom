// image_formats.hpp - Which picture formats Literoom reads and writes (JPEG, PNG, TIFF, WebP), and how a file is
// recognized. Plain C++ (no liteui, no libtiff / libwebp), so every layer may include it.
//
//   sniffBytes / sniffFile            the container of a file from its first bytes, never from its name
//   isReadableExt / openDialogPattern which file names the filmstrip, File > Open and the folder scan take
//   ExportFormat                      what the Export pane can write; its extension, bit depth
//   exportFormatForPath               the format a chosen file NAME asks for
//
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "engine/io/file_utils.hpp"   // fileExtLower, readFilePrefix
#include "engine/io/readable_ext.hpp" // isReadableExt

namespace image_formats
{
  enum class Container
  {
    Unknown,
    Png,
    Jpeg,
    Tiff, // classic TIFF and BigTIFF, either byte order
    WebP
  };

  // The container the first `n` bytes of a file say it is (16 bytes are enough).
  inline Container sniffBytes(const uint8_t *p, size_t n)
  {
    if (!p)
      return Container::Unknown;
    static const uint8_t kPng[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (n >= 8 && std::memcmp(p, kPng, 8) == 0)
      return Container::Png;
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF)
      return Container::Jpeg;
    if (n >= 4)
    {
      const bool ii = p[0] == 'I' && p[1] == 'I';
      const bool mm = p[0] == 'M' && p[1] == 'M';
      if (ii && p[2] == 42 && p[3] == 0)
        return Container::Tiff; // II*\0
      if (mm && p[2] == 0 && p[3] == 42)
        return Container::Tiff; // MM\0*
      if (ii && p[2] == 43 && p[3] == 0)
        return Container::Tiff; // BigTIFF, little endian
      if (mm && p[2] == 0 && p[3] == 43)
        return Container::Tiff; // BigTIFF, big endian
    }
    if (n >= 12 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0)
      return Container::WebP;
    return Container::Unknown;
  }

  inline Container sniffFile(const std::string &path)
  {
    std::vector<uint8_t> head;
    if (!readFilePrefix(path, 16, &head))
      return Container::Unknown;
    return sniffBytes(head.data(), head.size());
  }

  inline const char *containerName(Container c)
  {
    switch (c)
    {
    case Container::Png:
      return "PNG";
    case Container::Jpeg:
      return "JPEG";
    case Container::Tiff:
      return "TIFF";
    case Container::WebP:
      return "WebP";
    case Container::Unknown:
      break;
    }
    return "unknown";
  }

  // ---- file names the app offers (isReadableExt itself is in readable_ext.hpp) ----
  inline bool isReadablePath(const std::string &path) { return isReadableExt(fileExtLower(path)); }

  // The "Images" entry of the Open dialog.
  inline std::string openDialogPattern()
  {
#ifdef LITEROOM_RAW
    return "*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.webp;*.dng;*.cr2;*.cr3;*.nef;*.nrw;*.arw;*.raf;*.orf;*.rw2;*.pef;*.srw";
#else
    return "*.png;*.jpg;*.jpeg;*.tif;*.tiff;*.webp";
#endif
  }

  // The formats for "No JPEG, PNG, TIFF or WebP pictures selected".
#ifdef LITEROOM_RAW
  inline std::string readableFormatsText() { return "JPEG, PNG, TIFF, WebP or RAW"; }
#else
  inline std::string readableFormatsText() { return "JPEG, PNG, TIFF or WebP"; }
#endif
} // namespace image_formats

// ---------------------------------------------------------------------------------------------------
// What the Export pane can write.
// ---------------------------------------------------------------------------------------------------
enum class ExportFormat
{
  Png,    // 8 bits per channel
  Png16,  // 16 bits per channel
  Jpeg,
  Tiff8,  // 8 bits per channel
  Tiff16, // 16 bits per channel
  WebP    // 8 bits per channel (the format has no more)
};

namespace image_formats
{
  inline bool isJpegFormat(ExportFormat f) { return f == ExportFormat::Jpeg; }
  inline bool isPngFormat(ExportFormat f) { return f == ExportFormat::Png || f == ExportFormat::Png16; }
  inline bool isTiffFormat(ExportFormat f) { return f == ExportFormat::Tiff8 || f == ExportFormat::Tiff16; }
  inline bool isWebpFormat(ExportFormat f) { return f == ExportFormat::WebP; }
  // 16 bits per channel in the written file: the render keeps its precision instead of rounding to 8 bits.
  inline bool exportIs16(ExportFormat f) { return f == ExportFormat::Png16 || f == ExportFormat::Tiff16; }
  // Lossy encoders with a Quality setting.
  inline bool exportHasQuality(ExportFormat f) { return f == ExportFormat::Jpeg || f == ExportFormat::WebP; }

  // The extension written (no dot).
  inline const char *exportExtension(ExportFormat f)
  {
    switch (f)
    {
    case ExportFormat::Png:
    case ExportFormat::Png16:
      return "png";
    case ExportFormat::Jpeg:
      return "jpg";
    case ExportFormat::Tiff8:
    case ExportFormat::Tiff16:
      return "tif";
    case ExportFormat::WebP:
      return "webp";
    }
    return "png";
  }

  // "PNG", "PNG (16-bit)": for dialog titles and the status line.
  inline const char *exportName(ExportFormat f)
  {
    switch (f)
    {
    case ExportFormat::Png:
      return "PNG";
    case ExportFormat::Png16:
      return "PNG (16-bit)";
    case ExportFormat::Jpeg:
      return "JPEG";
    case ExportFormat::Tiff8:
      return "TIFF";
    case ExportFormat::Tiff16:
      return "TIFF (16-bit)";
    case ExportFormat::WebP:
      return "WebP";
    }
    return "PNG";
  }

  // The format a chosen file NAME asks for. The extension decides the family (.jpg, .png, .tif, .webp);
  // inside a family the pane's choice decides the bit depth (a .tif is 16-bit when the pane says TIFF 16-bit,
  // a .png when it says PNG 16-bit). nullopt-like result: `*known` false for an extension no format owns, and
  // the caller then uses the pane's format and appends its extension.
  inline ExportFormat exportFormatForPath(const std::string &path, ExportFormat pane, bool *known = nullptr)
  {
    const std::string e = fileExtLower(path);
    bool k = true;
    ExportFormat f = pane;
    if (e == "jpg" || e == "jpeg")
      f = ExportFormat::Jpeg;
    else if (e == "png")
      f = pane == ExportFormat::Png16 ? ExportFormat::Png16 : ExportFormat::Png;
    else if (e == "tif" || e == "tiff")
      f = pane == ExportFormat::Tiff16 ? ExportFormat::Tiff16 : ExportFormat::Tiff8;
    else if (e == "webp")
      f = ExportFormat::WebP;
    else
      k = false;
    if (known)
      *known = k;
    return f;
  }
} // namespace image_formats
