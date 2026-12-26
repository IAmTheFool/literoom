// raw_decode.hpp - Camera RAW files through LibRaw (only with LITEROOM_RAW).
//
// decode() gives LINEAR CAMERA RGB: demosaiced, black level subtracted, scaled so the sensor's
// white level is 1.0. NOT white balanced, no color matrix, no tone curve: those are PV2 pipeline
// stages, and what they need is in Info. The picture is already
// rotated upright.
//
// preview() returns the JPEG the camera stored in the file, for thumbnails.
#pragma once
#ifdef LITEROOM_RAW

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <new>
#include <string>
#include <vector>

// LibRaw includes winsock2.h, and so windows.h: keep its min/max macros and the old winsock out.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif
#include <libraw/libraw.h>

#include "engine/core/image_half.hpp"

namespace raw
{
  struct Info
  {
    std::string make, model;
    std::array<float, 3> wbMul{1, 1, 1};              // as-shot multipliers, green = 1
    std::array<std::array<float, 3>, 3> camFromXyz{}; // XYZ -> camera RGB (LibRaw's table or the DNG's); all 0 = unknown
    float black = 0, white = 0;                       // sensor levels, before scaling
    int flip = 0;                                     // LibRaw's rotation code, already applied
    bool wbKnown = false;                             // false: wbMul is LibRaw's daylight guess
    float baselineExposure = 0;                       // a DNG's BaselineExposure (stops); 0 for other files
  };

  enum class Quality
  {
    full, // demosaic every pixel
    half  // one output pixel per 2x2 sensor cell: about 4x faster, for drag previews
  };

  struct Decoded
  {
    std::shared_ptr<ImageHalf> image; // null on failure or cancel
    Info info;
    std::string error;
  };

  // Lets a worker abandon a decode that a newer request replaced.
  struct Cancel
  {
    const std::atomic<uint64_t> *latest = nullptr;
    uint64_t gen = 0;
    bool cancelled() const { return latest && latest->load() != gen; }
  };

  namespace detail
  {
    // `utf8` path; Windows needs the wide overload for names outside the code page.
    inline int openFile(LibRaw &lr, const std::string &utf8)
    {
#ifdef _WIN32
      const std::filesystem::path p(std::u8string(utf8.begin(), utf8.end()));
      return lr.open_file(p.c_str());
#else
      return lr.open_file(utf8.c_str());
#endif
    }
    inline int progress(void *data, LibRaw_progress, int, int)
    {
      return static_cast<const Cancel *>(data)->cancelled() ? 1 : 0;
    }
    struct FreeMem
    {
      void operator()(libraw_processed_image_t *p) const { LibRaw::dcraw_clear_mem(p); }
    };
    using Mem = std::unique_ptr<libraw_processed_image_t, FreeMem>;

    inline Info readInfo(const libraw_data_t &d)
    {
      Info i;
      i.make = d.idata.make;
      i.model = d.idata.model;
      const libraw_colordata_t &c = d.color;
      i.wbKnown = c.cam_mul[0] > 0 && c.cam_mul[1] > 0 && c.cam_mul[2] > 0;
      const float *m = i.wbKnown ? c.cam_mul : c.pre_mul;
      if (m[1] > 0)
        for (int k = 0; k < 3; ++k)
          i.wbMul[k] = m[k] / m[1];
      for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 3; ++k)
          i.camFromXyz[r][k] = c.cam_xyz[r][k];
      if (i.camFromXyz[0][0] == 0 && i.camFromXyz[1][1] == 0)
      {
        // A DNG's own ColorMatrix is kept apart. Take the D65 one (EXIF light source 21) of the
        // two a file may carry, else whichever it has.
        int pick = c.dng_color[1].illuminant == 21 || c.dng_color[0].colormatrix[0][0] == 0 ? 1 : 0;
        for (int r = 0; r < 3; ++r)
          for (int k = 0; k < 3; ++k)
            i.camFromXyz[r][k] = c.dng_color[pick].colormatrix[r][k];
      }
      // Before processing, LibRaw may still hold the black level per channel (cblack[0..3]) or as
      // a repeating pattern (cblack[4] x cblack[5] values from [6]). Add the smallest of each.
      unsigned black = c.black + std::min({c.cblack[0], c.cblack[1], c.cblack[2], c.cblack[3]});
      if (const unsigned n = c.cblack[4] * c.cblack[5]; n > 0)
        black += *std::min_element(c.cblack + 6, c.cblack + 6 + n);
      i.black = static_cast<float>(black);
      i.white = static_cast<float>(c.maximum);
      i.flip = d.sizes.flip;
      // LibRaw reports -999 when the file has no BaselineExposure tag (every non-DNG, and many DNGs).
      const float be = c.dng_levels.baseline_exposure;
      i.baselineExposure = std::isfinite(be) && be > -50.0f && be < 50.0f ? be : 0.0f;
      return i;
    }
  } // namespace detail

  inline Decoded decode(const std::string &path, Quality quality = Quality::full, Cancel cancel = {})
  {
    Decoded out;
    const auto fail = [&](int code)
    {
      out.image.reset();
      if (code != LIBRAW_CANCELLED_BY_CALLBACK)
        out.error = libraw_strerror(code);
      return out;
    };
    try
    {
      // LibRaw objects are large: keep this one off the (worker thread's) stack.
      auto lr = std::make_unique<LibRaw>();
      lr->set_progress_handler(detail::progress, &cancel);

      libraw_output_params_t &p = lr->imgdata.params;
      p.output_color = 0;                // stay in camera RGB
      p.output_bps = 16;
      p.gamm[0] = p.gamm[1] = 1.0;       // linear
      p.no_auto_bright = 1;
      p.adjust_maximum_thr = 0;          // white stays the camera's white level
      p.use_camera_wb = p.use_auto_wb = 0;
      for (float &m : p.user_mul)
        m = 1.0f;                        // no white balance here
      p.highlight = 0;
      p.half_size = quality == Quality::half ? 1 : 0;

      if (int e = detail::openFile(*lr, path); e != LIBRAW_SUCCESS)
        return fail(e);
      if (int e = lr->unpack(); e != LIBRAW_SUCCESS)
        return fail(e);
      out.info = detail::readInfo(lr->imgdata); // before processing rewrites the color data
      if (int e = lr->dcraw_process(); e != LIBRAW_SUCCESS)
        return fail(e);
      int e = LIBRAW_SUCCESS;
      detail::Mem mem(lr->dcraw_make_mem_image(&e));
      if (!mem)
        return fail(e);
      lr->recycle(); // free LibRaw's working buffers before allocating ours
      if (mem->type != LIBRAW_IMAGE_BITMAP || mem->bits != 16 || (mem->colors != 3 && mem->colors != 1))
      {
        out.error = "this kind of sensor is not supported yet";
        return out;
      }

      auto img = std::make_shared<ImageHalf>(mem->width, mem->height);
      const uint16_t *src = reinterpret_cast<const uint16_t *>(mem->data);
      const int colors = mem->colors;
      std::vector<float> row(static_cast<size_t>(img->width) * 4);
      for (int y = 0; y < img->height; ++y)
      {
        if (cancel.cancelled())
          return out;
        for (int x = 0; x < img->width; ++x, src += colors)
        {
          for (int k = 0; k < 3; ++k)
            row[x * 4 + k] = static_cast<float>(src[colors == 1 ? 0 : k]) / 65535.0f;
          row[x * 4 + 3] = 1.0f;
        }
        floatToHalfRow(row.data(), img->pixels.data() + static_cast<size_t>(y) * row.size(), row.size());
      }
      out.image = std::move(img);
    }
    catch (const std::bad_alloc &)
    {
      out.image.reset();
      out.error = "not enough memory to open this picture";
    }
    catch (const std::exception &ex)
    {
      out.image.reset();
      out.error = ex.what();
    }
    return out;
  }

  // The camera, lens, focal length and aperture a RAW records (no pixels are decoded).
  struct Capture
  {
    std::string make, model, lens;
    float focalLength = 0.0f, fNumber = 0.0f;
  };
  inline bool capture(const std::string &path, Capture &out)
  {
    auto lr = std::make_unique<LibRaw>(); // large: not on the stack
    if (detail::openFile(*lr, path) != LIBRAW_SUCCESS)
      return false;
    out.make = lr->imgdata.idata.make;
    out.model = lr->imgdata.idata.model;
    out.lens = lr->imgdata.lens.Lens;
    out.focalLength = lr->imgdata.other.focal_len;
    out.fNumber = lr->imgdata.other.aperture;
    return true;
  }

  struct Preview
  {
    std::vector<uint8_t> jpeg; // empty when the file has no JPEG preview
    int flip = 0;              // NOT applied to the JPEG bytes
  };

  inline Preview preview(const std::string &path)
  {
    Preview out;
    try
    {
      auto lr = std::make_unique<LibRaw>();
      if (detail::openFile(*lr, path) != LIBRAW_SUCCESS || lr->unpack_thumb() != LIBRAW_SUCCESS)
        return out;
      int e = LIBRAW_SUCCESS;
      detail::Mem mem(lr->dcraw_make_mem_thumb(&e));
      if (mem && mem->type == LIBRAW_IMAGE_JPEG)
      {
        out.jpeg.assign(mem->data, mem->data + mem->data_size);
        out.flip = lr->imgdata.sizes.flip;
      }
    }
    catch (const std::exception &)
    {
      out = {};
    }
    return out;
  }
} // namespace raw

#endif // LITEROOM_RAW
