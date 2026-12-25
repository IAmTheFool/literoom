// raw_develop.hpp - PV2's working space (plan.md Phase 1 step 4): camera RGB -> LINEAR Rec.2020
// (D65, half float, 1.0 = white), and from there to an sRGB picture for the viewer.
//
// Rec.2020 holds nearly all colors a camera records, shares sRGB's and P3's D65 white, and unlike
// ProPhoto has only real primaries.
#pragma once
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "engine/color/color_space.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/image_half.hpp"
#include "engine/raw/raw_decode.hpp"
#include "engine/render/pv2_profile.hpp"
#include "engine/render/pv2_tone.hpp"

#ifdef LITEROOM_RAW
namespace raw
{
  // Linear RGB -> XYZ with the set's own white (rgbToXyzD50 adapted back).
  inline color::Mat3 rgbToXyzNative(const color::Primaries &p)
  {
    return color::mul(color::inverse(color::bradfordToPcs(color::xyzOf(p.white))), color::rgbToXyzD50(p));
  }

  // White-balanced camera RGB -> linear Rec.2020. Each row of camera-from-Rec.2020 is scaled to sum
  // to 1, so a neutral stays neutral: white balance alone decides what gray is.
  inline color::Mat3 workingFromCamera(const Info &info)
  {
    const color::Mat3 xyzFromWork = rgbToXyzNative(color::kRec2020Primaries);
    color::Mat3 camFromXyz{};
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c)
        camFromXyz[r * 3 + c] = info.camFromXyz[r][c];
    color::Mat3 m = color::mul(camFromXyz, xyzFromWork);
    for (int r = 0; r < 3; ++r)
    {
      const double sum = m[r * 3] + m[r * 3 + 1] + m[r * 3 + 2];
      if (!(std::fabs(sum) > 1e-6)) // no matrix for this camera: take it to be sRGB
        return color::mul(color::inverse(xyzFromWork), rgbToXyzNative(color::kSrgbPrimaries));
      for (int c = 0; c < 3; ++c)
        m[r * 3 + c] /= sum;
    }
    return color::inverse(m);
  }

  // What PV2's white balance needs from the camera (see pv2::Camera). A camera with no matrix in its
  // file is treated as sRGB, the same assumption workingFromCamera makes.
  inline pv2::Camera cameraFor(const Info &info)
  {
    pv2::Camera cam;
    cam.workingFromCamera = workingFromCamera(info);
    bool known = false;
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 3; ++c)
      {
        cam.camFromXyz[r * 3 + c] = info.camFromXyz[r][c];
        known = known || info.camFromXyz[r][c] != 0;
      }
    if (!known)
      cam.camFromXyz = color::inverse(rgbToXyzNative(color::kSrgbPrimaries));
    cam.asShot = {info.wbMul[0], info.wbMul[1], info.wbMul[2]};
    // The camera's own look: a DNG says how much to lift (BaselineExposure); a profile (camera_profile.hpp)
    // adds the base curve, and gives the lift for files that do not say.
    const auto profile = camprofile::Registry::get().find(info.make, info.model);
    cam.baselineExposure = info.baselineExposure;
    if (profile)
    {
      cam.base = pv2::baseCurveOf(*profile);
      if (info.baselineExposure == 0.0f)
        cam.baselineExposure = profile->baselineExposure;
    }
    return cam;
  }

  // `clip`: limit every white-balanced channel to the level where the first one saturates, so blown
  // highlights are white and not magenta. PV2's highlight recovery (step 5) will pass false.
  inline std::shared_ptr<ImageHalf> toWorking(const ImageHalf &cam, const Info &info, bool clip = true)
  {
    auto out = std::make_shared<ImageHalf>(cam.width, cam.height);
    const color::Mat3 m = workingFromCamera(info);
    const float limit = clip ? std::min({1.0f, info.wbMul[0], info.wbMul[1], info.wbMul[2]}) : 65504.0f;
    std::vector<float> row(static_cast<size_t>(cam.width) * 4);
    for (int y = 0; y < cam.height; ++y)
    {
      const size_t at = static_cast<size_t>(y) * row.size();
      halfToFloatRow(cam.pixels.data() + at, row.data(), row.size());
      for (size_t i = 0; i < row.size(); i += 4)
      {
        const float r = std::min(row[i] * info.wbMul[0], limit), g = std::min(row[i + 1] * info.wbMul[1], limit),
                    b = std::min(row[i + 2] * info.wbMul[2], limit);
        for (int k = 0; k < 3; ++k)
          row[i + k] = static_cast<float>(m[k * 3] * r + m[k * 3 + 1] * g + m[k * 3 + 2] * b);
      }
      floatToHalfRow(row.data(), out->pixels.data() + at, row.size());
    }
    return out;
  }

  // Output transform for the viewer: linear Rec.2020 -> sRGB, clipped to gamut. No tone curve yet.
  inline std::shared_ptr<Image16> toSrgb(const ImageHalf &work)
  {
    auto out = std::make_shared<Image16>(work.width, work.height);
    const color::Mat3 m = color::mul(color::inverse(rgbToXyzNative(color::kSrgbPrimaries)),
                                     rgbToXyzNative(color::kRec2020Primaries));
    std::vector<uint16_t> curve(65536);
    for (int i = 0; i < 65536; ++i)
    {
      const double v = i / 65535.0;
      curve[i] = static_cast<uint16_t>(
          std::lround(65535.0 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
    }
    std::vector<float> row(static_cast<size_t>(work.width) * 4);
    for (int y = 0; y < work.height; ++y)
    {
      const size_t at = static_cast<size_t>(y) * row.size();
      halfToFloatRow(work.pixels.data() + at, row.data(), row.size());
      for (size_t i = 0; i < row.size(); i += 4)
      {
        for (int k = 0; k < 3; ++k)
        {
          const double v = m[k * 3] * row[i] + m[k * 3 + 1] * row[i + 1] + m[k * 3 + 2] * row[i + 2];
          out->pixels[at + i + k] = curve[static_cast<size_t>(std::clamp(v, 0.0, 1.0) * 65535.0 + 0.5)];
        }
        out->pixels[at + i + 3] = 65535;
      }
    }
    return out;
  }
} // namespace raw
#endif // LITEROOM_RAW
