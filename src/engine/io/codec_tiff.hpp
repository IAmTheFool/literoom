// codec_tiff.hpp - TIFF reading and writing on libtiff (downloaded and built by CMake when it is not installed,
// see cmake/LiteroomCodecs.cmake).
//
//   probe        the header: size, bits per channel, alpha. No pixels are read.
//   decode       the first page as a picture: 8-bit files come back as a CanvasImage (so they can be turned at
//                half the memory, like a JPEG), 16-bit files as an Image16 at full precision. Also the file's
//                orientation tag and embedded ICC profile.
//   orientationOf / iccProfileOf   the same two facts without the pixels (the filmstrip, the Info pane)
//   encode       a CanvasImage (8 bits per channel) or an Image16 (16 bits) as a TIFF, Deflate-compressed with
//                the horizontal predictor, upright (Orientation = 1), with an ICC profile when one is given.
//
// What is read exactly (every other file goes through libtiff's own RGBA reader, 8 bits, or is refused):
//   * 8 or 16 bits per sample, unsigned integers; gray or RGB, with or without one alpha channel;
//     strips or tiles; interleaved or planar; any compression libtiff has; either byte order; BigTIFF.
//   * MinIsWhite grays are inverted. Associated (premultiplied) alpha is turned into straight alpha, which
//     is what Image16 and CanvasImage hold. An extra channel whose type is "unspecified" is NOT alpha (a
//     photo with a spare channel would otherwise come out transparent): it is ignored.
//   * Palette, CMYK, YCbCr, CIELab and 1 to 4 bit pictures: libtiff's RGBA reader, 8 bits.
//   * Floating point and 32-bit pictures are refused with a message (they need the linear pipeline).
//   * Only the first image of a multi-page file is read.
//
// What is written: RGB, or RGBA with straight alpha when some pixel is not opaque (an all-opaque picture gets
// no alpha channel, because photo programs expect a plain RGB TIFF). EXIF is not carried (see
// docs/architecture.md, "Formats"); the ICC profile is.
//
// Files are opened through libtiff's client I/O on a std::ifstream / an in-memory buffer, so a UTF-8 path
// works on Windows and a written file appears atomically (writeFileAtomic).
//
// libtiff reports problems through ONE process-wide handler; installHandlers() points it at a thread-local
// buffer, so the decode job, the thumbnail worker and the export worker can each read their own message.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "engine/core/image16.hpp"
#include "engine/io/file_utils.hpp" // fsPath, writeFileAtomic
#include "liteui.hpp"               // CanvasImage

#include <cstdarg>
#include <tiffio.h>

namespace tiff_codec
{
  struct Info
  {
    uint32_t width = 0, height = 0;
    int bitDepth = 8; // bits per sample in the file
    bool hasAlpha = false;
  };

  struct Decoded
  {
    std::optional<CanvasImage> narrow; // set for an 8-bit result
    std::optional<Image16> wide;       // set for a 16-bit result; exactly one of the two is set
    int orientation = 1;               // the file's Orientation tag, 1..8
    std::vector<uint8_t> icc;          // the embedded ICC profile, empty if none
  };

  // Pictures bigger than this are refused before any pixel memory is allocated (a 24 MP picture is 24e6).
  inline constexpr uint64_t kMaxPixels = 400ull * 1000 * 1000;



  namespace detail
  {
    // ---- libtiff's messages -> a thread-local string ----
    inline std::string &message()
    {
      static thread_local std::string s;
      return s;
    }
    inline void captureError(const char * /*module*/, const char *fmt, va_list ap)
    {
      char buf[400];
      std::vsnprintf(buf, sizeof buf, fmt, ap);
      std::string &m = message();
      if (m.size() < 800)
      {
        if (!m.empty())
          m += "; ";
        m += buf;
      }
    }
    inline void dropWarning(const char *, const char *, va_list) {}
    inline void installHandlers()
    {
      static const bool once = []
      {
        TIFFSetErrorHandler(captureError);
        TIFFSetWarningHandler(dropWarning);
        return true;
      }();
      (void)once;
    }
    // "libtiff's text" or `fallback` when it said nothing.
    inline std::string why(const char *fallback)
    {
      std::string m = message();
      return m.empty() ? std::string(fallback) : m;
    }

    // ---- client I/O: reading a file ----
    struct FileSource
    {
      std::ifstream in;
      uint64_t size = 0;
    };
    inline tmsize_t fileRead(thandle_t h, void *buf, tmsize_t n)
    {
      auto *s = static_cast<FileSource *>(h);
      s->in.read(static_cast<char *>(buf), static_cast<std::streamsize>(n));
      return static_cast<tmsize_t>(s->in.gcount());
    }
    inline tmsize_t refuseWrite(thandle_t, void *, tmsize_t) { return -1; }
    inline uint64_t fileSeek(thandle_t h, uint64_t off, int whence)
    {
      auto *s = static_cast<FileSource *>(h);
      s->in.clear();
      uint64_t target = 0;
      if (whence == SEEK_SET)
        target = off;
      else if (whence == SEEK_CUR)
        target = static_cast<uint64_t>(s->in.tellg()) + off;
      else
        target = s->size + off;
      s->in.seekg(static_cast<std::streamoff>(target));
      return s->in ? target : static_cast<uint64_t>(-1);
    }
    inline int noClose(thandle_t) { return 0; }
    inline uint64_t fileSize(thandle_t h) { return static_cast<FileSource *>(h)->size; }
    inline int noMap(thandle_t, void **, toff_t *) { return 0; }
    inline void noUnmap(thandle_t, void *, toff_t) {}

    // A TIFF open for reading; closes itself.
    struct Reader
    {
      FileSource src;
      TIFF *tif = nullptr;
      Reader() = default;
      Reader(const Reader &) = delete;
      Reader &operator=(const Reader &) = delete;
      ~Reader()
      {
        if (tif)
          TIFFClose(tif);
      }
    };
    inline bool openRead(const std::string &path, Reader *r, std::string *err)
    {
      installHandlers();
      message().clear();
      r->src.in.open(fsPath(path), std::ios::binary | std::ios::ate);
      if (!r->src.in)
      {
        if (err)
          *err = "couldn't open the file";
        return false;
      }
      r->src.size = static_cast<uint64_t>(r->src.in.tellg());
      r->src.in.seekg(0);
      r->tif = TIFFClientOpen("literoom", "r", &r->src, fileRead, refuseWrite, fileSeek, noClose, fileSize,
                              noMap, noUnmap);
      if (!r->tif)
      {
        if (err)
          *err = "not a readable TIFF file: " + why("the header is damaged");
        return false;
      }
      return true;
    }

    // ---- client I/O: writing into memory ----
    struct MemSink
    {
      std::vector<uint8_t> bytes;
      uint64_t pos = 0;
    };
    inline tmsize_t memWrite(thandle_t h, void *buf, tmsize_t n)
    {
      auto *s = static_cast<MemSink *>(h);
      if (n < 0)
        return -1;
      const uint64_t need = s->pos + static_cast<uint64_t>(n);
      try
      {
        if (need > s->bytes.capacity())
          s->bytes.reserve(static_cast<size_t>(std::max<uint64_t>(need, s->bytes.capacity() * 2)));
        if (need > s->bytes.size())
          s->bytes.resize(static_cast<size_t>(need), 0);
      }
      catch (const std::bad_alloc &)
      {
        return -1;
      }
      std::memcpy(s->bytes.data() + s->pos, buf, static_cast<size_t>(n));
      s->pos = need;
      return n;
    }
    inline tmsize_t memRead(thandle_t h, void *buf, tmsize_t n)
    {
      auto *s = static_cast<MemSink *>(h);
      if (s->pos >= s->bytes.size())
        return 0;
      const uint64_t k = std::min<uint64_t>(static_cast<uint64_t>(n), s->bytes.size() - s->pos);
      std::memcpy(buf, s->bytes.data() + s->pos, static_cast<size_t>(k));
      s->pos += k;
      return static_cast<tmsize_t>(k);
    }
    inline uint64_t memSeek(thandle_t h, uint64_t off, int whence)
    {
      auto *s = static_cast<MemSink *>(h);
      if (whence == SEEK_SET)
        s->pos = off;
      else if (whence == SEEK_CUR)
        s->pos += off;
      else
        s->pos = s->bytes.size() + off;
      return s->pos;
    }
    inline uint64_t memSize(thandle_t h) { return static_cast<MemSink *>(h)->bytes.size(); }

    // ---- what a file's header says ----
    struct Layout
    {
      uint32_t w = 0, h = 0;
      uint16_t bps = 1, spp = 1, photo = 0, planar = PLANARCONFIG_CONTIG, sampleFormat = SAMPLEFORMAT_UINT;
      uint16_t nExtra = 0;
      const uint16_t *extra = nullptr;
      bool hasAlpha = false; // the first extra channel is alpha
      bool premult = false;  // ... and it is associated (premultiplied)
      bool tiled = false;
    };
    inline bool readLayout(TIFF *tif, Layout *L, std::string *err)
    {
      if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &L->w) || !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &L->h) ||
          L->w == 0 || L->h == 0)
      {
        if (err)
          *err = "the TIFF has no picture size";
        return false;
      }
      TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &L->bps);
      TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &L->spp);
      TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &L->planar);
      TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &L->sampleFormat);
      if (!TIFFGetField(tif, TIFFTAG_PHOTOMETRIC, &L->photo))
        L->photo = PHOTOMETRIC_MINISBLACK;
      if (TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &L->nExtra, &L->extra) && L->nExtra > 0 && L->extra)
      {
        L->hasAlpha = L->extra[0] == EXTRASAMPLE_ASSOCALPHA || L->extra[0] == EXTRASAMPLE_UNASSALPHA;
        L->premult = L->extra[0] == EXTRASAMPLE_ASSOCALPHA;
      }
      L->tiled = TIFFIsTiled(tif) != 0;
      return true;
    }
    inline bool isGrayOrRgb(const Layout &L)
    {
      return L.photo == PHOTOMETRIC_RGB || L.photo == PHOTOMETRIC_MINISBLACK || L.photo == PHOTOMETRIC_MINISWHITE;
    }
    // The exact reader handles it (see the header comment).
    inline bool exactPath(const Layout &L)
    {
      if (L.sampleFormat != SAMPLEFORMAT_UINT || (L.bps != 8 && L.bps != 16) || !isGrayOrRgb(L))
        return false;
      const int colors = L.photo == PHOTOMETRIC_RGB ? 3 : 1;
      if (L.spp < colors || L.spp > 16)
        return false;
      if (L.hasAlpha && L.spp < colors + 1)
        return false;
      return true;
    }

    // Which output channels a sample feeds: bit 0..2 = R, G, B (a gray sample feeds all three), bit 3 = alpha.
    inline void channelMasks(const Layout &L, uint8_t mask[16])
    {
      std::memset(mask, 0, 16);
      if (L.photo == PHOTOMETRIC_RGB)
      {
        mask[0] = 1;
        mask[1] = 2;
        mask[2] = 4;
        if (L.hasAlpha)
          mask[3] = 8;
      }
      else
      {
        mask[0] = 7;
        if (L.hasAlpha)
          mask[1] = 8;
      }
    }

    // Copies a decoded block (a strip or a tile) into the picture. `chunk` holds `rows` rows of `cols` pixels
    // with `rowStride` samples per row; `sampleStep` is the samples per pixel in the block (spp when
    // interleaved, 1 for one plane of a planar file) and `firstSample` the sample the block starts with.
    template <class T>
    inline void scatter(const Layout &L, const uint8_t mask[16], T *dst, const T *chunk, size_t rowStride,
                        int sampleStep, int firstSample, uint32_t x0, uint32_t y0, uint32_t cols, uint32_t rows)
    {
      const T maxv = static_cast<T>(std::numeric_limits<T>::max());
      const bool invert = L.photo == PHOTOMETRIC_MINISWHITE;
      for (uint32_t r = 0; r < rows; ++r)
      {
        const T *src = chunk + r * rowStride;
        T *px = dst + (static_cast<size_t>(y0 + r) * L.w + x0) * 4;
        for (uint32_t c = 0; c < cols; ++c, src += sampleStep, px += 4)
          for (int s = 0; s < sampleStep; ++s)
          {
            const uint8_t m = mask[firstSample + s];
            if (!m)
              continue;
            T v = src[s];
            if (invert && (m & 7))
              v = static_cast<T>(maxv - v);
            if (m & 1)
              px[0] = v;
            if (m & 2)
              px[1] = v;
            if (m & 4)
              px[2] = v;
            if (m & 8)
              px[3] = v;
          }
      }
    }

    template <class T>
    inline void unpremultiply(T *px, size_t pixels)
    {
      const uint64_t maxv = std::numeric_limits<T>::max();
      for (size_t i = 0; i < pixels; ++i, px += 4)
      {
        const uint64_t a = px[3];
        if (a == maxv)
          continue;
        for (int c = 0; c < 3; ++c)
          px[c] = a == 0 ? T(0) : static_cast<T>(std::min<uint64_t>(maxv, (px[c] * maxv + a / 2) / a));
      }
    }

    // The exact reader. `dst` is w * h * 4 samples, already allocated.
    template <class T>
    inline bool readExact(TIFF *tif, const Layout &L, T *dst, std::string *err)
    {
      uint8_t mask[16];
      channelMasks(L, mask);
      const T maxv = static_cast<T>(std::numeric_limits<T>::max());
      // Alpha is opaque unless a channel overwrites it below.
      const size_t pixels = static_cast<size_t>(L.w) * L.h;
      for (size_t i = 0; i < pixels; ++i)
        dst[i * 4 + 3] = maxv;

      const bool planar = L.planar == PLANARCONFIG_SEPARATE && L.spp > 1;
      const int step = planar ? 1 : L.spp;
      const int planes = planar ? L.spp : 1;
      std::vector<T> buf;
      auto fail = [&](const char *what)
      {
        if (err)
          *err = std::string(what) + ": " + why("the picture data is damaged or cut off");
        return false;
      };

      if (L.tiled)
      {
        uint32_t tw = 0, th = 0;
        TIFFGetField(tif, TIFFTAG_TILEWIDTH, &tw);
        TIFFGetField(tif, TIFFTAG_TILELENGTH, &th);
        if (tw == 0 || th == 0)
        {
          if (err)
            *err = "the TIFF has no tile size";
          return false;
        }
        const uint64_t tileBytes = TIFFTileSize64(tif);
        buf.assign(static_cast<size_t>(tileBytes / sizeof(T)) + 1, T(0));
        for (int p = 0; p < planes; ++p)
          for (uint32_t y = 0; y < L.h; y += th)
            for (uint32_t x = 0; x < L.w; x += tw)
            {
              const ttile_t t = TIFFComputeTile(tif, x, y, 0, static_cast<tsample_t>(p));
              const tmsize_t got = TIFFReadEncodedTile(tif, t, buf.data(), static_cast<tmsize_t>(tileBytes));
              if (got < 0)
                return fail("couldn't read a tile");
              scatter<T>(L, mask, dst, buf.data(), static_cast<size_t>(tw) * step, step, p, x, y,
                         std::min(tw, L.w - x), std::min(th, L.h - y));
            }
      }
      else
      {
        uint32_t rps = 0;
        TIFFGetFieldDefaulted(tif, TIFFTAG_ROWSPERSTRIP, &rps);
        rps = std::max<uint32_t>(1, std::min(rps, L.h));
        const uint32_t perPlane = (L.h + rps - 1) / rps;
        const uint64_t stripBytes = TIFFStripSize64(tif);
        buf.assign(static_cast<size_t>(stripBytes / sizeof(T)) + 1, T(0));
        for (int p = 0; p < planes; ++p)
          for (uint32_t s = 0; s < perPlane; ++s)
          {
            const uint32_t y0 = s * rps;
            const uint32_t rows = std::min(rps, L.h - y0);
            const tmsize_t got = TIFFReadEncodedStrip(tif, static_cast<tstrip_t>(p * perPlane + s), buf.data(),
                                                      static_cast<tmsize_t>(stripBytes));
            if (got < 0)
              return fail("couldn't read a strip");
            const uint64_t need = static_cast<uint64_t>(rows) * L.w * step * sizeof(T);
            if (static_cast<uint64_t>(got) < need)
            {
              if (err)
                *err = "a strip of the TIFF is shorter than it should be (the file is cut off)";
              return false;
            }
            scatter<T>(L, mask, dst, buf.data(), static_cast<size_t>(L.w) * step, step, p, 0, y0, L.w, rows);
          }
      }
      if (L.premult)
        unpremultiply<T>(dst, pixels);
      return true;
    }

    // Everything else: libtiff's RGBA reader (8 bits, stored order, no orientation applied).
    inline bool readViaRgba(TIFF *tif, const Layout &L, CanvasImage *out, std::string *err)
    {
      char emsg[1024] = {};
      if (!TIFFRGBAImageOK(tif, emsg))
      {
        if (err)
          *err = std::string("this kind of TIFF is not supported: ") + emsg;
        return false;
      }
      TIFFRGBAImage img;
      if (!TIFFRGBAImageBegin(&img, tif, 0, emsg))
      {
        if (err)
          *err = std::string("couldn't read the TIFF: ") + emsg;
        return false;
      }
      // Stored order: the caller turns the picture by the Orientation tag, like it does for a JPEG.
      img.orientation = ORIENTATION_TOPLEFT;
      img.req_orientation = ORIENTATION_TOPLEFT;
      std::vector<uint32_t> raster;
      bool ok = false;
      try
      {
        raster.resize(static_cast<size_t>(L.w) * L.h);
        ok = TIFFRGBAImageGet(&img, raster.data(), L.w, L.h) != 0;
      }
      catch (const std::bad_alloc &)
      {
        TIFFRGBAImageEnd(&img);
        if (err)
          *err = "not enough memory for this picture";
        return false;
      }
      TIFFRGBAImageEnd(&img);
      if (!ok)
      {
        if (err)
          *err = "couldn't read the TIFF: " + why("the picture data is damaged or cut off");
        return false;
      }
      *out = CanvasImage(static_cast<int>(L.w), static_cast<int>(L.h));
      uint8_t *d = out->pixels.data();
      for (size_t i = 0; i < raster.size(); ++i, d += 4)
      {
        const uint32_t p = raster[i];
        d[0] = static_cast<uint8_t>(TIFFGetR(p));
        d[1] = static_cast<uint8_t>(TIFFGetG(p));
        d[2] = static_cast<uint8_t>(TIFFGetB(p));
        d[3] = static_cast<uint8_t>(TIFFGetA(p));
      }
      if (L.premult) // libtiff hands associated alpha back as stored
        unpremultiply<uint8_t>(out->pixels.data(), raster.size());
      return true;
    }

    inline int orientationOfTiff(TIFF *tif)
    {
      uint16_t o = ORIENTATION_TOPLEFT;
      TIFFGetFieldDefaulted(tif, TIFFTAG_ORIENTATION, &o);
      return o >= 1 && o <= 8 ? static_cast<int>(o) : 1;
    }
    inline std::vector<uint8_t> iccOfTiff(TIFF *tif)
    {
      uint32_t n = 0;
      void *p = nullptr;
      if (TIFFGetField(tif, TIFFTAG_ICCPROFILE, &n, &p) && p && n > 0 && n <= (16u << 20))
        return std::vector<uint8_t>(static_cast<const uint8_t *>(p), static_cast<const uint8_t *>(p) + n);
      return {};
    }
  } // namespace detail

  inline std::optional<Info> probe(const std::string &path, std::string *err = nullptr)
  {
    detail::Reader r;
    if (!detail::openRead(path, &r, err))
      return std::nullopt;
    detail::Layout L;
    if (!detail::readLayout(r.tif, &L, err))
      return std::nullopt;
    Info i;
    i.width = L.w;
    i.height = L.h;
    i.bitDepth = L.bps;
    i.hasAlpha = L.hasAlpha;
    return i;
  }

  inline int orientationOf(const std::string &path)
  {
    detail::Reader r;
    if (!detail::openRead(path, &r, nullptr))
      return 1;
    return detail::orientationOfTiff(r.tif);
  }

  inline std::vector<uint8_t> iccProfileOf(const std::string &path)
  {
    detail::Reader r;
    if (!detail::openRead(path, &r, nullptr))
      return {};
    return detail::iccOfTiff(r.tif);
  }

  inline std::optional<Decoded> decode(const std::string &path, std::string *err = nullptr)
  {
    detail::Reader r;
    if (!detail::openRead(path, &r, err))
      return std::nullopt;
    detail::Layout L;
    if (!detail::readLayout(r.tif, &L, err))
      return std::nullopt;
    if (L.w > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        L.h > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        static_cast<uint64_t>(L.w) * L.h > kMaxPixels)
    {
      if (err)
        *err = "image is too large";
      return std::nullopt;
    }
    if (L.sampleFormat == SAMPLEFORMAT_IEEEFP || L.bps == 32 || L.bps == 64)
    {
      if (err)
        *err = "floating-point and 32-bit TIFFs are not supported yet";
      return std::nullopt;
    }
    Decoded d;
    d.orientation = detail::orientationOfTiff(r.tif);
    d.icc = detail::iccOfTiff(r.tif);
    try
    {
      if (detail::exactPath(L))
      {
        if (L.bps == 16)
        {
          Image16 im(static_cast<int>(L.w), static_cast<int>(L.h));
          if (!detail::readExact<uint16_t>(r.tif, L, im.pixels.data(), err))
            return std::nullopt;
          d.wide = std::move(im);
        }
        else
        {
          CanvasImage im(static_cast<int>(L.w), static_cast<int>(L.h));
          if (!detail::readExact<uint8_t>(r.tif, L, im.pixels.data(), err))
            return std::nullopt;
          d.narrow = std::move(im);
        }
      }
      else
      {
        CanvasImage im;
        if (!detail::readViaRgba(r.tif, L, &im, err))
          return std::nullopt;
        d.narrow = std::move(im);
      }
    }
    catch (const std::bad_alloc &)
    {
      if (err)
        *err = "not enough memory for this picture";
      return std::nullopt;
    }
    return d;
  }

  namespace detail
  {
    template <class T>
    inline bool encodeImpl(std::vector<uint8_t> *out, int w, int h, const T *px, const std::vector<uint8_t> &icc,
                           std::string *err)
    {
      installHandlers();
      message().clear();
      if (w <= 0 || h <= 0 || !px)
      {
        if (err)
          *err = "nothing to write";
        return false;
      }
      const size_t pixels = static_cast<size_t>(w) * static_cast<size_t>(h);
      const T maxv = static_cast<T>(std::numeric_limits<T>::max());
      bool alpha = false;
      for (size_t i = 0; i < pixels && !alpha; ++i)
        alpha = px[i * 4 + 3] != maxv;
      const int spp = alpha ? 4 : 3;
      const int bits = static_cast<int>(sizeof(T) * 8);
      const uint64_t rawBytes = static_cast<uint64_t>(pixels) * spp * sizeof(T);

      MemSink sink;
      // Classic TIFF offsets are 32-bit: a picture whose raw size nears 4 GiB is written as BigTIFF.
      const char *mode = rawBytes > (3500ull << 20) ? "w8" : "w";
      TIFF *tif = TIFFClientOpen("literoom", mode, &sink, memRead, memWrite, memSeek, noClose, memSize, noMap, noUnmap);
      if (!tif)
      {
        if (err)
          *err = "couldn't start the TIFF: " + why("out of memory");
        return false;
      }
      const uint64_t rowBytes = static_cast<uint64_t>(w) * spp * sizeof(T);
      const uint32_t rps = static_cast<uint32_t>(std::clamp<uint64_t>((256u << 10) / rowBytes, 1, static_cast<uint64_t>(h)));
      TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(w));
      TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(h));
      TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, static_cast<uint16_t>(spp));
      TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, static_cast<uint16_t>(bits));
      TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, static_cast<uint16_t>(SAMPLEFORMAT_UINT));
      TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, static_cast<uint16_t>(PHOTOMETRIC_RGB));
      TIFFSetField(tif, TIFFTAG_PLANARCONFIG, static_cast<uint16_t>(PLANARCONFIG_CONTIG));
      TIFFSetField(tif, TIFFTAG_ORIENTATION, static_cast<uint16_t>(ORIENTATION_TOPLEFT)); // the pixels are upright
      TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, rps);
      if (alpha)
      {
        const uint16_t extra[1] = {EXTRASAMPLE_UNASSALPHA};
        TIFFSetField(tif, TIFFTAG_EXTRASAMPLES, static_cast<uint16_t>(1), extra);
      }
      if (TIFFIsCODECConfigured(COMPRESSION_ADOBE_DEFLATE))
      {
        TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_ADOBE_DEFLATE));
        TIFFSetField(tif, TIFFTAG_PREDICTOR, static_cast<uint16_t>(PREDICTOR_HORIZONTAL));
        TIFFSetField(tif, TIFFTAG_ZIPQUALITY, 4); // level 4: a 24 MP picture in seconds, not a minute
      }
      else if (TIFFIsCODECConfigured(COMPRESSION_LZW))
      {
        TIFFSetField(tif, TIFFTAG_COMPRESSION, static_cast<uint16_t>(COMPRESSION_LZW));
        TIFFSetField(tif, TIFFTAG_PREDICTOR, static_cast<uint16_t>(PREDICTOR_HORIZONTAL));
      }
      TIFFSetField(tif, TIFFTAG_SOFTWARE, "Literoom");
      if (!icc.empty() && icc.size() <= (16u << 20))
        TIFFSetField(tif, TIFFTAG_ICCPROFILE, static_cast<uint32_t>(icc.size()), icc.data());

      std::vector<T> row(static_cast<size_t>(w) * spp);
      bool ok = true;
      for (int y = 0; y < h && ok; ++y)
      {
        const T *s = px + static_cast<size_t>(y) * w * 4;
        T *d = row.data();
        for (int x = 0; x < w; ++x, s += 4, d += spp)
        {
          d[0] = s[0];
          d[1] = s[1];
          d[2] = s[2];
          if (alpha)
            d[3] = s[3];
        }
        ok = TIFFWriteScanline(tif, row.data(), static_cast<uint32_t>(y), 0) == 1;
      }
      if (ok)
        ok = TIFFFlush(tif) != 0;
      TIFFClose(tif);
      if (!ok)
      {
        if (err)
          *err = "couldn't write the TIFF: " + why("out of memory or disk");
        return false;
      }
      *out = std::move(sink.bytes);
      return true;
    }
  } // namespace detail

  // The file's bytes; `encode` writes them atomically.
  inline bool encodeToMemory(std::vector<uint8_t> *out, const CanvasImage &img, const std::vector<uint8_t> &icc,
                             std::string *err = nullptr)
  {
    return detail::encodeImpl<uint8_t>(out, img.width, img.height, img.pixels.data(), icc, err);
  }
  inline bool encodeToMemory(std::vector<uint8_t> *out, const Image16 &img, const std::vector<uint8_t> &icc,
                             std::string *err = nullptr)
  {
    return detail::encodeImpl<uint16_t>(out, img.width, img.height, img.pixels.data(), icc, err);
  }

  inline bool encode(const std::string &path, const CanvasImage &img, const std::vector<uint8_t> &icc,
                     std::string *err = nullptr)
  {
    std::vector<uint8_t> bytes;
    return encodeToMemory(&bytes, img, icc, err) && writeFileAtomic(path, bytes, err);
  }
  inline bool encode(const std::string &path, const Image16 &img, const std::vector<uint8_t> &icc,
                     std::string *err = nullptr)
  {
    std::vector<uint8_t> bytes;
    return encodeToMemory(&bytes, img, icc, err) && writeFileAtomic(path, bytes, err);
  }

} // namespace tiff_codec
