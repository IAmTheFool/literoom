// codec_webp.hpp - WebP reading and writing on libwebp and libwebpmux (downloaded and built by CMake when they are
// not installed, see cmake/LiteroomCodecs.cmake).
//
//   probe        the header: size and alpha (libwebp's WebPGetFeatures; no pixels)
//   decode       the picture as an 8-bit CanvasImage (WebP holds 8 bits per channel and nothing more), straight
//                alpha. Lossy, lossless and lossy-with-lossless-alpha files all come out the same way.
//   encode       lossy (quality 1..100) or lossless (quality = how hard the encoder works, 0..100), with an ICC
//                profile when one is given. An all-opaque picture is written without an alpha plane.
//   orientationOf / iccProfileOf   from the RIFF container (webp_riff.hpp), without libwebp.
//
// Animated files are refused with a message (the editor works on one picture). WebP pictures are at most
// 16383 x 16383 pixels: kMaxSide, and encode says so instead of failing deep inside the encoder. The EXIF
// block is not carried into a written file (see docs/architecture.md, "Formats"); the ICC profile is.
//
// An ICC profile is attached with libwebpmux (which makes the VP8X container the specification asks for).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "engine/core/image16.hpp"
#include "engine/io/file_utils.hpp" // fsPath, writeFileAtomic
#include "engine/io/webp_riff.hpp"
#include "liteui.hpp" // CanvasImage

#include <webp/decode.h>
#include <webp/encode.h>
#include <webp/mux.h>

namespace webp_codec
{
  struct Info
  {
    uint32_t width = 0, height = 0;
    bool hasAlpha = false;
  };

  struct Decoded
  {
    CanvasImage image;
    int orientation = 1;
    std::vector<uint8_t> icc;
  };

  inline constexpr uint32_t kMaxSide = 16383;

  // True when a picture of this size is something WebP can hold.
  inline bool sizeOk(uint32_t w, uint32_t h) { return w >= 1 && h >= 1 && w <= kMaxSide && h <= kMaxSide; }

  struct EncodeOptions
  {
    bool lossless = false;
    int quality = 85; // lossy: picture quality 1..100; lossless: effort (0 fastest .. 100 smallest)
  };

  inline int orientationOf(const std::string &path) { return webp_riff::orientationOf(path); }
  inline std::vector<uint8_t> iccProfileOf(const std::string &path) { return webp_riff::iccProfileOf(path); }


  namespace detail
  {
    inline bool readWhole(const std::string &path, std::vector<uint8_t> *out, std::string *err)
    {
      std::ifstream in(fsPath(path), std::ios::binary | std::ios::ate);
      if (!in)
      {
        if (err)
          *err = "couldn't open the file";
        return false;
      }
      const std::streamoff n = in.tellg();
      if (n <= 0 || static_cast<uint64_t>(n) > (1ull << 31))
      {
        if (err)
          *err = "the WebP file is empty or too large";
        return false;
      }
      in.seekg(0);
      try
      {
        out->resize(static_cast<size_t>(n));
      }
      catch (const std::bad_alloc &)
      {
        if (err)
          *err = "not enough memory for this picture";
        return false;
      }
      if (!in.read(reinterpret_cast<char *>(out->data()), n))
      {
        if (err)
          *err = "couldn't read the file";
        return false;
      }
      return true;
    }

    inline const char *statusText(VP8StatusCode s)
    {
      switch (s)
      {
      case VP8_STATUS_OUT_OF_MEMORY:
        return "not enough memory for this picture";
      case VP8_STATUS_UNSUPPORTED_FEATURE:
        return "the WebP uses a feature that is not supported";
      case VP8_STATUS_NOT_ENOUGH_DATA:
        return "the WebP file is incomplete (it ends early)";
      case VP8_STATUS_BITSTREAM_ERROR:
      case VP8_STATUS_INVALID_PARAM:
      default:
        return "the WebP file is damaged";
      }
    }

    // Reads the header of `data` (first bytes are enough for the size; the whole file is needed to know that
    // it is complete, which decode checks).
    inline bool features(const uint8_t *data, size_t n, WebPBitstreamFeatures *f, std::string *err)
    {
      const VP8StatusCode s = WebPGetFeatures(data, n, f);
      if (s != VP8_STATUS_OK)
      {
        if (err)
          *err = statusText(s);
        return false;
      }
      if (f->has_animation)
      {
        if (err)
          *err = "animated WebP files are not supported";
        return false;
      }
      return true;
    }
  } // namespace detail

  inline std::optional<Info> probe(const std::string &path, std::string *err = nullptr)
  {
    std::vector<uint8_t> head;
    if (!readFilePrefix(path, 64 << 10, &head)) // VP8X, ICCP and the image header sit at the start
    {
      if (err)
        *err = "couldn't open the file";
      return std::nullopt;
    }
    WebPBitstreamFeatures f;
    if (!detail::features(head.data(), head.size(), &f, err))
      return std::nullopt;
    Info i;
    i.width = static_cast<uint32_t>(f.width);
    i.height = static_cast<uint32_t>(f.height);
    i.hasAlpha = f.has_alpha != 0;
    return i;
  }

  inline std::optional<Decoded> decode(const std::string &path, std::string *err = nullptr)
  {
    std::vector<uint8_t> bytes;
    if (!detail::readWhole(path, &bytes, err))
      return std::nullopt;
    WebPBitstreamFeatures f;
    if (!detail::features(bytes.data(), bytes.size(), &f, err))
      return std::nullopt;
    Decoded d;
    try
    {
      d.image = CanvasImage(f.width, f.height);
    }
    catch (const std::bad_alloc &)
    {
      if (err)
        *err = "not enough memory for this picture";
      return std::nullopt;
    }
    const size_t stride = static_cast<size_t>(f.width) * 4;
    // MODE_RGBA is straight (not premultiplied) alpha, which is what CanvasImage holds.
    if (!WebPDecodeRGBAInto(bytes.data(), bytes.size(), d.image.pixels.data(), d.image.pixels.size(),
                            static_cast<int>(stride)))
    {
      // Say whether the file is cut off or damaged: the second call reports the reason.
      WebPDecoderConfig cfg;
      std::string why = "the WebP file is damaged";
      if (WebPInitDecoderConfig(&cfg))
      {
        cfg.output.colorspace = MODE_RGBA;
        why = detail::statusText(WebPDecode(bytes.data(), bytes.size(), &cfg));
        WebPFreeDecBuffer(&cfg.output);
      }
      if (err)
        *err = why;
      return std::nullopt;
    }
    d.orientation = orientationOf(path);
    d.icc = iccProfileOf(path);
    return d;
  }

  namespace detail
  {
    inline bool encodeImpl(std::vector<uint8_t> *out, int w, int h, const uint8_t *rgba, bool opaque,
                           const EncodeOptions &o, const std::vector<uint8_t> &icc, std::string *err)
    {
      if (w <= 0 || h <= 0 || !rgba)
      {
        if (err)
          *err = "nothing to write";
        return false;
      }
      if (!sizeOk(static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
      {
        if (err)
          *err = "too large for WebP (at most 16383 pixels per side; turn on Resize)";
        return false;
      }
      WebPConfig cfg;
      const float q = static_cast<float>(std::clamp(o.quality, o.lossless ? 0 : 1, 100));
      if (!WebPConfigPreset(&cfg, WEBP_PRESET_PHOTO, q))
      {
        if (err)
          *err = "couldn't start the WebP encoder";
        return false;
      }
      cfg.lossless = o.lossless ? 1 : 0;
      if (o.lossless)
      {
        cfg.method = 4;
        cfg.exact = 1; // keep the colors under transparent pixels: they are the picture's, and edits may bring them back
      }
      else
        cfg.alpha_quality = 100; // the transparency is not the place to lose bits
      cfg.thread_level = 0;      // the export worker is already a thread of its own
      if (!WebPValidateConfig(&cfg))
      {
        if (err)
          *err = "the WebP settings are not valid";
        return false;
      }
      WebPPicture pic;
      if (!WebPPictureInit(&pic))
      {
        if (err)
          *err = "couldn't start the WebP encoder";
        return false;
      }
      pic.use_argb = o.lossless ? 1 : 0;
      pic.width = w;
      pic.height = h;
      const int stride = w * 4;
      // RGBX ignores the 4th byte: an opaque picture is written without an alpha plane.
      const int imported = opaque ? WebPPictureImportRGBX(&pic, rgba, stride) : WebPPictureImportRGBA(&pic, rgba, stride);
      if (!imported)
      {
        WebPPictureFree(&pic);
        if (err)
          *err = "not enough memory for this picture";
        return false;
      }
      WebPMemoryWriter writer;
      WebPMemoryWriterInit(&writer);
      pic.writer = WebPMemoryWrite;
      pic.custom_ptr = &writer;
      const int ok = WebPEncode(&cfg, &pic);
      const WebPEncodingError code = pic.error_code;
      WebPPictureFree(&pic);
      if (!ok)
      {
        WebPMemoryWriterClear(&writer);
        if (err)
          *err = code == VP8_ENC_ERROR_OUT_OF_MEMORY ? "not enough memory for this picture"
                                                      : "the WebP encoder failed";
        return false;
      }
      if (icc.empty() || icc.size() > (16u << 20))
      {
        out->assign(writer.mem, writer.mem + writer.size);
        WebPMemoryWriterClear(&writer);
        return true;
      }
      // Attach the profile: the mux puts it in the VP8X container where readers look for it.
      WebPData image{writer.mem, writer.size};
      WebPMux *mux = WebPMuxCreate(&image, /*copy_data=*/1);
      WebPMemoryWriterClear(&writer);
      if (!mux)
      {
        if (err)
          *err = "couldn't add the color profile to the WebP";
        return false;
      }
      WebPData iccData{icc.data(), icc.size()};
      WebPData assembled{nullptr, 0};
      const bool set = WebPMuxSetChunk(mux, "ICCP", &iccData, /*copy_data=*/1) == WEBP_MUX_OK;
      const bool built = set && WebPMuxAssemble(mux, &assembled) == WEBP_MUX_OK;
      WebPMuxDelete(mux);
      if (!built)
      {
        WebPDataClear(&assembled);
        if (err)
          *err = "couldn't add the color profile to the WebP";
        return false;
      }
      out->assign(assembled.bytes, assembled.bytes + assembled.size);
      WebPDataClear(&assembled);
      return true;
    }
  } // namespace detail

  inline bool encodeToMemory(std::vector<uint8_t> *out, const CanvasImage &img, const EncodeOptions &o,
                             const std::vector<uint8_t> &icc, std::string *err = nullptr)
  {
    if (img.width <= 0 || img.height <= 0 ||
        img.pixels.size() < static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4)
    {
      if (err)
        *err = "nothing to write";
      return false;
    }
    bool opaque = true;
    for (size_t i = 3; i < static_cast<size_t>(img.width) * img.height * 4 && opaque; i += 4)
      opaque = img.pixels[i] == 255;
    try
    {
      return detail::encodeImpl(out, img.width, img.height, img.pixels.data(), opaque, o, icc, err);
    }
    catch (const std::bad_alloc &)
    {
      if (err)
        *err = "not enough memory for this picture";
      return false;
    }
  }


  inline bool encode(const std::string &path, const CanvasImage &img, const EncodeOptions &o,
                     const std::vector<uint8_t> &icc, std::string *err = nullptr)
  {
    std::vector<uint8_t> bytes;
    return encodeToMemory(&bytes, img, o, icc, err) && writeFileAtomic(path, bytes, err);
  }
} // namespace webp_codec
