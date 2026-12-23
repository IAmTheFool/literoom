// image_source.hpp - The ONE place that knows how a picture file is opened for editing, exporting
// and the filmstrip. Before this header three workers each decided for themselves ("is it a 16-bit
// PNG? then decodeImage16 + orient, else decodeFile + orient"): the editor's decode job, the batch
// export and the sidecar-size read. A new kind of source is one more branch here, not three edits that
// have to agree. TIFF and WebP (engine/io/codec_tiff.hpp, codec_webp.hpp) are such branches; RAW will be the next.
//
//   pngIsTruncated   a PNG that ends before its IEND chunk (a failed copy or download)
//   depthOf          Narrow (8 bits per channel: JPEG, 8-bit PNG, WebP, ...) or Wide (more than 8 bits). Decided
//                    from the file's header, not its extension. A 16-bit PNG or TIFF is Wide. Informational:
//                    the editor and the export no longer branch on it (there is ONE picture type, Image16).
//   openUpright      the picture turned upright, always as an Image16: a Wide file at its full precision, a
//                    Narrow file widened exactly (v * 257, so narrowing it again gives the file's bytes back)
//   uprightSize      the upright size, for a caller that needs only that (the sidecar sync): a header read
//   decodeForThumb   a picture to make a thumbnail from: 8-bit and NOT turned (the caller turns it)
//
// PNG and JPEG sit on liteui_image::probeFile (the header: format, size, bit depth, truncation) and
// decodeFileInto / decodeFile (the pixels, written straight into the picture's own memory). liteui decides the format from the file's CONTENT, refuses a
// truncated PNG or one with a bad chunk CRC on every platform, and keeps 16 bits. TIFF and WebP are recognized
// from their first bytes too (image_formats.hpp), never from the extension, and go to their own codecs.
// What stays here is Literoom's own wording of a truncated file (kTruncatedMessage), the Narrow / Wide
// decision and the turning.
//
// Orientation is passed in (`exifOrientationOf(path)` for now) so this header does not depend on
// image_meta.hpp and the filmstrip worker keeps injecting its own. A translation unit that includes
// this header needs LITEUI_IMPLEMENTATION defined before liteui.hpp (it includes image_codec16.hpp).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "liteui.hpp"
#include "engine/core/geometry.hpp"        // Orient
#include "engine/io/file_utils.hpp"        // fsPath
#include "engine/core/image16.hpp"
#include "engine/core/image16_convert.hpp" // narrowImage
#include "engine/core/raster_ops.hpp"      // orientImage
#include "engine/io/codec_tiff.hpp"         // TIFF
#include "engine/io/codec_webp.hpp"         // WebP
#include "engine/io/image_codec16.hpp"     // decodeImage16 (and the encoders the callers use)
#include "engine/io/image_formats.hpp"     // sniffFile

#include "engine/io/exif.hpp"          // orientationToTransform
#include "engine/io/readable_ext.hpp"  // isRawExt
#include "engine/raw/raw_develop.hpp" // empty without LITEROOM_RAW
#include "engine/render/pv2_adjust.hpp" // Pv2Source

namespace image_source
{
  enum class Depth
  {
    Narrow, // 8 bits per channel (JPEG, 8-bit PNG): widened to Image16 when opened
    Wide    // more than 8 bits (a 16-bit PNG): read into Image16 at full precision
  };

  inline constexpr const char *kTruncatedMessage = "the PNG file is incomplete (it ends before its last chunk)";

  namespace detail
  {
    // 8 (signature) + 21 (IHDR chunk header and data): the least a PNG header probe needs. A file that
    // starts with the PNG signature and is shorter than this was cut off inside its header.
    inline constexpr uint64_t kPngHeaderBytes = 29;

    // True for a file that begins with the 8-byte PNG signature and is shorter than its IHDR. liteui's
    // probe cannot read such a file at all (it reports a damaged header), but there is nothing damaged
    // about it: it is a PNG that was cut off.
    inline bool pngCutInsideHeader(const std::string &path)
    {
      static const unsigned char kSignature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
      std::ifstream f(fsPath(path), std::ios::binary | std::ios::ate);
      if (!f)
        return false;
      const std::streamoff size = f.tellg();
      if (size < 8 || static_cast<uint64_t>(size) >= kPngHeaderBytes)
        return false;
      unsigned char head[8] = {};
      f.seekg(0);
      f.read(reinterpret_cast<char *>(head), 8);
      return f && std::memcmp(head, kSignature, 8) == 0;
    }

    // What the header of a TIFF or WebP says (liteui's ImageInfo only knows PNG and JPEG).
    struct ExtInfo
    {
      image_formats::Container kind = image_formats::Container::Unknown;
      uint32_t width = 0, height = 0;
      int bitDepth = 8;
    };

    struct Probe
    {
      std::optional<liteui_image::ImageInfo> info; // PNG / JPEG: set when the header could be read (even if truncated)
      std::optional<ExtInfo> ext;                  // TIFF / WebP: set when the header could be read
      bool truncated = false;                      // a PNG that ends early
      std::string error;                           // set when neither info nor ext, or truncated
    };

    // The header of `path`, with a PNG that ends early reported the same way however it ends.
    inline Probe probe(const std::string &path)
    {
      Probe r;
      std::string err;
      const image_formats::Container kind = image_formats::sniffFile(path);
      if (kind == image_formats::Container::Tiff || kind == image_formats::Container::WebP)
      {
        ExtInfo e;
        e.kind = kind;
        if (kind == image_formats::Container::Tiff)
        {
          if (const auto t = tiff_codec::probe(path, &err))
          {
            e.width = t->width;
            e.height = t->height;
            e.bitDepth = t->bitDepth;
            r.ext = e;
          }
        }
        else if (const auto w = webp_codec::probe(path, &err))
        {
          e.width = w->width;
          e.height = w->height;
          r.ext = e;
        }
        if (!r.ext)
          r.error = err;
        return r;
      }
      r.info = liteui_image::probeFile(path, &err);
      if (!r.info)
      {
        r.truncated = pngCutInsideHeader(path);
        r.error = r.truncated ? kTruncatedMessage : err;
        return r;
      }
      if (r.info->format == liteui_image::ImageFileFormat::Png && r.info->truncated)
      {
        r.truncated = true;
        r.error = kTruncatedMessage;
      }
      return r;
    }

    inline bool isWide(const liteui_image::ImageInfo &i)
    {
      return i.format == liteui_image::ImageFileFormat::Png && i.bitDepth == 16;
    }
  } // namespace detail

  // True for a PNG (by its 8-byte signature) that does not end with its IEND chunk: it was cut off.
  // The Windows decoder (WIC) used to hand back a picture with the missing rows blank for such a file,
  // which would have been edited and exported as if it were whole; liteui now refuses it on both
  // platforms, and this says so before a decode is started (and in Literoom's words). A file that is
  // not a PNG, or can't be read, is not truncated as far as this check can tell: the decoder reports
  // what is wrong with it.
  inline bool pngIsTruncated(const std::string &path) { return detail::probe(path).truncated; }

  // How a file is held, from its header. A file that can't be read or isn't recognized is Narrow
  // (the decoder then reports what is wrong with it). A truncated 16-bit PNG still says Wide: its
  // header does.
  inline Depth depthOf(const std::string &realPath)
  {
    const detail::Probe p = detail::probe(realPath);
    if (p.ext)
      return p.ext->bitDepth > 8 ? Depth::Wide : Depth::Narrow;
    return p.info && detail::isWide(*p.info) ? Depth::Wide : Depth::Narrow;
  }

  struct Opened
  {
    std::shared_ptr<Image16> image; // upright, 16 bits per channel; never null in a returned Opened
    std::shared_ptr<Pv2Source> pv2; // a RAW only: the linear picture `image` was developed from
  };

  namespace detail
  {
    // A decoded TIFF or WebP: 8-bit (narrow) or 16-bit (wide), exactly one set.
    struct ExtPixels
    {
      std::optional<CanvasImage> narrow;
      std::optional<Image16> wide;
    };

    inline std::optional<ExtPixels> decodeExt(const std::string &path, image_formats::Container kind,
                                              std::string *errorOut)
    {
      ExtPixels px;
      if (kind == image_formats::Container::Tiff)
      {
        std::optional<tiff_codec::Decoded> d = tiff_codec::decode(path, errorOut);
        if (!d)
          return std::nullopt;
        px.narrow = std::move(d->narrow);
        px.wide = std::move(d->wide);
        return px;
      }
      std::optional<webp_codec::Decoded> d = webp_codec::decode(path, errorOut);
      if (!d)
        return std::nullopt;
      px.narrow = std::move(d->image);
      return px;
    }
  } // namespace detail

  // Opens `realPath` (a virtual copy's picture file, not the copy's own path) and turns it upright by
  // `orient`. EVERY picture comes back as an Image16, so the editor and the export hold one kind of
  // picture and run one chain: a Wide file is read at full precision; a Narrow file is turned while it
  // is still 8-bit (half the memory) and then widened (v * 257: exact, see widen8).
  // The file is decoded once.
  //
  // nullopt with `*errorOut` set when nothing could be read.
  inline std::optional<Opened> openUpright(const std::string &realPath, const Orient &orient,
                                           std::string *errorOut = nullptr)
  {
#ifdef LITEROOM_RAW
    if (image_formats::isRawExt(fileExtLower(realPath))) // by name: a DNG's content says TIFF
    {
      raw::Decoded d = raw::decode(realPath);
      if (!d.image)
      {
        if (errorOut)
          *errorOut = d.error;
        return std::nullopt;
      }
      std::shared_ptr<const ImageHalf> work = raw::toWorking(*d.image, d.info);
      d.image.reset(); // one full-size copy less while the last one is made
      auto src = std::make_shared<Pv2Source>();
      src->full = std::move(work);
      src->preview = makeHalfPreview(*src->full);
      src->cam = raw::cameraFor(d.info);
      src->asShot = color::wb::stateOfMult(src->cam.camFromXyz, src->cam.asShot);
      Opened o;
      o.image = src->render(false, pv2::Params{}); // the neutral development: the picture's `source`
      o.pv2 = std::move(src);
      return o;
    }
#endif
    const detail::Probe p = detail::probe(realPath);
    if ((!p.info && !p.ext) || p.truncated)
    {
      if (errorOut)
        *errorOut = p.error;
      return std::nullopt;
    }
    std::string error;
    Opened o;
    if (p.ext)
    {
      std::optional<detail::ExtPixels> px = detail::decodeExt(realPath, p.ext->kind, &error);
      if (!px)
      {
        if (errorOut)
          *errorOut = error;
        return std::nullopt;
      }
      if (px->wide) // 16 bits: kept as they are
        o.image = orientImage(std::make_shared<Image16>(std::move(*px->wide)), orient);
      else // 8 bits: turned while 8-bit (half the memory), then widened exactly
      {
        const std::shared_ptr<CanvasImage> turned =
            orientImage(std::make_shared<CanvasImage>(std::move(*px->narrow)), orient);
        o.image = std::make_shared<Image16>(widenImage(*turned));
      }
      return o;
    }
    if (detail::isWide(*p.info))
    {
      // Decoded straight into the Image16's own samples: the picture exists once while it is read.
      std::optional<Image16> w = decodeImage16(realPath, &error);
      if (!w)
      {
        if (errorOut)
          *errorOut = error;
        return std::nullopt;
      }
      o.image = orientImage(std::make_shared<Image16>(std::move(*w)), orient);
      return o;
    }
    std::optional<CanvasImage> raw = liteui_image::decodeFile(realPath, &error);
    if (!raw)
    {
      if (errorOut)
        *errorOut = error;
      return std::nullopt;
    }
    const std::shared_ptr<CanvasImage> turned = orientImage(std::make_shared<CanvasImage>(std::move(*raw)), orient);
    o.image = std::make_shared<Image16>(widenImage(*turned));
    return o;
  }

  // The size the picture has once it is upright (a quarter turn swaps the sides). Read from the file's
  // header, no pixels are decoded: a corrupt picture whose header is fine reports its size here and
  // fails when it is opened. A header liteui's probe can't read (e.g. a JPEG whose frame header holds no
  // height) falls back to a full decode, which is what this always did. false with `*errorOut` on failure.
  inline bool uprightSize(const std::string &realPath, const Orient &orient, int *w, int *h,
                          std::string *errorOut = nullptr)
  {
    const detail::Probe p = detail::probe(realPath);
    if (p.truncated)
    {
      if (errorOut)
        *errorOut = p.error;
      return false;
    }
    constexpr uint32_t kMax = static_cast<uint32_t>(std::numeric_limits<int>::max());
    if (p.ext)
    {
      if (p.ext->width > kMax || p.ext->height > kMax)
      {
        if (errorOut)
          *errorOut = "image is too large";
        return false;
      }
      *w = static_cast<int>(p.ext->width);
      *h = static_cast<int>(p.ext->height);
    }
    else if (p.info && p.info->width <= kMax && p.info->height <= kMax)
    {
      *w = static_cast<int>(p.info->width);
      *h = static_cast<int>(p.info->height);
    }
    else
    {
      std::string error;
      std::optional<CanvasImage> img = liteui_image::decodeFile(realPath, &error);
      if (!img)
      {
        if (errorOut)
          *errorOut = error;
        return false;
      }
      *w = img->width;
      *h = img->height;
    }
    if (orient.rot & 1)
      std::swap(*w, *h);
    return true;
  }

  // The picture a thumbnail is made from: always 8-bit (a Wide file's 8-bit form, the nearest byte of
  // every sample, the same as the editor's), and not turned: the thumbnail worker turns it with its own
  // orientation function.
  inline std::optional<CanvasImage> decodeForThumb(const std::string &realPath, std::string *errorOut = nullptr)
  {
#ifdef LITEROOM_RAW
    if (image_formats::isRawExt(fileExtLower(realPath)))
    {
      // The camera's JPEG, turned here (exifOrientationOf says nothing for a RAW).
      const raw::Preview pre = raw::preview(realPath);
      if (!pre.jpeg.empty())
        if (auto img = liteui_image::decodeMemory(pre.jpeg.data(), pre.jpeg.size()))
        {
          const exif::Transform t =
              exif::orientationToTransform(pre.flip == 3 ? 3 : pre.flip == 5 ? 8 : pre.flip == 6 ? 6 : 1);
          Orient turn;
          turn.rot = t.rot;
          turn.flip = t.flip;
          if (!turn.identity())
            return std::move(*orientImage(std::make_shared<CanvasImage>(std::move(*img)), turn));
          return img;
        }
      raw::Decoded d = raw::decode(realPath, raw::Quality::half); // no preview in the file
      if (d.image)
        return narrowImage(*raw::toSrgb(*raw::toWorking(*d.image, d.info)));
      if (errorOut)
        *errorOut = d.error;
      return std::nullopt;
    }
#endif
    const detail::Probe p = detail::probe(realPath);
    if (p.truncated)
    {
      if (errorOut)
        *errorOut = p.error;
      return std::nullopt;
    }
    if (p.ext)
    {
      std::string error;
      std::optional<detail::ExtPixels> px = detail::decodeExt(realPath, p.ext->kind, &error);
      if (!px)
      {
        if (errorOut)
          *errorOut = error;
        return std::nullopt;
      }
      if (px->wide)
        return narrowImage(*px->wide);
      return std::move(px->narrow);
    }
    return liteui_image::decodeFile(realPath, errorOut);
  }

} // namespace image_source