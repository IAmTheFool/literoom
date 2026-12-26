// pv2_tone.hpp - the PV2 tone engine: scene-referred, in linear light.
//
// PV1 works on finished 0..255 levels, so Exposure, Highlights and Shadows can only bend a display
// curve. PV2 works on the light itself (linear Rec.2020, 1.0 = sensor white, values above 1 allowed):
//
//   1. white balance   a 3x3 matrix; Temperature (Kelvin) and Tint, from the camera's own multipliers
//   2. exposure        x 2^EV: a real change of light, in stops
//   3. tone sliders    Contrast, Highlights, Shadows, Whites, Blacks, moved in STOPS around middle gray
//                      and applied as ONE gain per pixel from its luminance, so colors keep their
//                      hue and saturation (PV1 moves R, G and B separately and shifts hue)
//   4. default curve   a soft shoulder that squeezes the bright end into the display's range
//   5. output          to sRGB and its transfer curve (16-bit)
//
// Steps 1-4 are linear light; only step 5 knows about a display. The pass is split in rows (renderRows)
// so a thread pool can take it later (plan step 7). Not yet wired into the app (plan step 5, part 2).
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include "engine/color/color_space.hpp"
#include "engine/color/white_balance.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/image_half.hpp"

namespace pv2
{
  struct Params
  {
    float exposure = 0;                      // stops, -5 .. +5
    float contrast = 0, highlights = 0, shadows = 0, whites = 0, blacks = 0; // -100 .. +100
    bool asShot = true;                      // false: use kelvin and tint below
    float kelvin = 6500, tint = 0;           // 2000 .. 25000, -150 .. +150
  };

  // A camera profile's base curve as a table: gain[i] = output / input at i / kTableSize of the way from
  // kStopsMin to kStopsMax stops from middle gray (pv2_profile.hpp builds it; see camera_profile.hpp).
  inline constexpr int kTableSize = 2048;
  inline constexpr float kStopsMin = -14.0f, kStopsMax = 6.0f; // the luminance range the tables cover
  struct BaseCurve
  {
    std::array<float, kTableSize + 1> gain{};
  };

  // What the white balance needs to know about the camera.
  struct Camera
  {
    std::shared_ptr<const BaseCurve> base;         // the camera's own look; null = the default curve below
    double baselineExposure = 0;                   // stops added to Exposure (DNG BaselineExposure, or the profile's)
    color::Mat3 camFromXyz = color::kIdentity;     // XYZ -> camera RGB (all 0 in the file = unknown)
    color::wb::Mult asShot{1, 1, 1};               // the multipliers the working picture was made with
    color::Mat3 workingFromCamera = color::kIdentity; // raw::workingFromCamera(info)
  };

  inline constexpr float kMiddleGray = 0.18f;
  inline constexpr float kShoulderStart = 0.75f; // the default curve leaves everything below this alone

  // log2 to ~1e-4, without a library call (this runs once per pixel).
  inline float fastLog2(float x)
  {
    uint32_t i = std::bit_cast<uint32_t>(x);
    const float e = static_cast<float>(static_cast<int>(i >> 23) - 127);
    const float m = std::bit_cast<float>((i & 0x007fffffu) | 0x3f800000u); // 1 <= m < 2
    // the polynomial gives ln(m); times 1/ln 2 it is log2(m)
    const float ln = -1.7417939f + (2.8212026f + (-1.4699568f + (0.44717955f - 0.056570851f * m) * m) * m) * m;
    return e + ln * 1.44269504f;
  }

  inline float smooth(float a, float b, float x)
  {
    const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
  }
  inline float bump(float lo, float peak, float hi, float x) // 0 outside lo..hi, 1 at peak
  {
    return x < peak ? smooth(lo, peak, x) : 1.0f - smooth(peak, hi, x);
  }

  // How far a pixel that is s stops from middle gray moves, in stops, for these sliders.
  inline float stopsMoved(const Params &p, float s)
  {
    const float c = p.contrast / 100, h = p.highlights / 100, sh = p.shadows / 100, w = p.whites / 100,
                b = p.blacks / 100;
    float d = 0;
    d += c * 0.45f * s;                                            // contrast: steeper (or flatter) about gray
    d += h * 1.5f * smooth(-0.5f, 3.0f, s);                        // highlights: the upper half, - is darker
    d += sh * 1.5f * (1.0f - smooth(-4.0f, 0.5f, s));              // shadows: the lower half, + is brighter
    d += w * 1.0f * smooth(0.8f, 3.2f, s);                         // whites: just the top
    d += b * 1.0f * (1.0f - smooth(-6.5f, -2.0f, s));              // blacks: just the bottom
    return d;
  }

  struct Frozen
  {
    color::Mat3 matrix = color::kIdentity;      // white balance x 2^exposure, in working space
    std::array<float, kTableSize + 1> gain{};   // luminance gain, indexed by stops from middle gray
    std::array<float, 9> toSrgb{};              // linear Rec.2020 -> linear sRGB
    bool toneActive = false;                    // false: every tone slider is zero (the gain is exactly 1)
    std::shared_ptr<const BaseCurve> base;      // the camera's look, else the shoulder below
  };

  // The default curve: nothing changes up to kShoulderStart, then an exponential shoulder that runs to
  // 1.0 and never reaches it. Smooth where it starts (same slope), and it never goes backwards.
  inline float shoulder(float x)
  {
    if (x <= kShoulderStart)
      return x;
    const float room = 1.0f - kShoulderStart;
    return kShoulderStart + room * (1.0f - std::exp(-(x - kShoulderStart) / room));
  }

  inline Frozen prepare(const Params &p, const Camera &cam)
  {
    using namespace color;
    Frozen f;
    // 1 + 2: white balance, then exposure, as one matrix. The ratio of the new multipliers to the ones the
    // picture already has is applied in CAMERA space, so it is conjugated into working space.
    Mat3 m = kIdentity;
    if (!p.asShot)
    {
      const wb::State want{std::clamp<double>(p.kelvin, wb::kMinKelvin, wb::kMaxKelvin),
                           std::clamp<double>(p.tint, -150.0, 150.0)};
      const wb::Mult now = wb::multOfState(cam.camFromXyz, want);
      const Mat3 ratio{now[0] / cam.asShot[0], 0, 0, 0, now[1] / cam.asShot[1], 0, 0, 0, now[2] / cam.asShot[2]};
      m = mul(cam.workingFromCamera, mul(ratio, inverse(cam.workingFromCamera)));
    }
    const double gain = std::exp2(static_cast<double>(std::clamp(p.exposure, -5.0f, 5.0f)) +
                                  std::clamp(cam.baselineExposure, -3.0, 3.0));
    f.base = cam.base;
    for (double &v : m)
      v *= gain;
    f.matrix = m;

    // 3: the tone sliders, as a table over luminance (in stops). Built so it never goes backwards:
    // a brighter pixel is never made darker than a dimmer one.
    f.toneActive = p.contrast != 0 || p.highlights != 0 || p.shadows != 0 || p.whites != 0 || p.blacks != 0;
    float previous = -1e9f;
    for (int i = 0; i <= kTableSize; ++i)
    {
      const float s = kStopsMin + (kStopsMax - kStopsMin) * static_cast<float>(i) / kTableSize;
      float out = s + stopsMoved(p, s);
      out = std::max(out, previous);
      previous = out;
      f.gain[i] = std::exp2(out - s);
    }

    // 5: Rec.2020 -> sRGB (both D65, so no adaptation).
    const Mat3 to = mul(inverse(rgbToXyzD50(kSrgbPrimaries)), rgbToXyzD50(kRec2020Primaries));
    for (int i = 0; i < 9; ++i)
      f.toSrgb[i] = static_cast<float>(to[i]);
    return f;
  }

  // sRGB's transfer curve over 16-bit steps: linear 0..1 -> 0..65535.
  inline const std::vector<uint16_t> &srgbCurve()
  {
    static const std::vector<uint16_t> t = [] {
      std::vector<uint16_t> c(65536);
      for (int i = 0; i < 65536; ++i)
      {
        const double v = i / 65535.0;
        c[i] = static_cast<uint16_t>(
            std::lround(65535.0 * (v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1 / 2.4) - 0.055)));
      }
      return c;
    }();
    return t;
  }

  // One pixel, linear working RGB in, display linear sRGB (0..1) out.
  inline void toDisplay(const Frozen &f, float r, float g, float b, float out[3])
  {
    const auto &m = f.matrix;
    float x = static_cast<float>(m[0] * r + m[1] * g + m[2] * b);
    float y = static_cast<float>(m[3] * r + m[4] * g + m[5] * b);
    float z = static_cast<float>(m[6] * r + m[7] * g + m[8] * b);
    if (f.toneActive)
    {
      const float lum = 0.2627f * x + 0.6780f * y + 0.0593f * z; // Rec.2020 luminance
      if (lum > 1e-6f)
      {
        const float pos = (fastLog2(lum / kMiddleGray) - kStopsMin) * (kTableSize / (kStopsMax - kStopsMin));
        const float at = std::clamp(pos, 0.0f, static_cast<float>(kTableSize) - 0.001f);
        const int i = static_cast<int>(at);
        const float k = at - static_cast<float>(i);
        const float gain = f.gain[i] + (f.gain[i + 1] - f.gain[i]) * k;
        x *= gain, y *= gain, z *= gain;
      }
    }
    const float peak = std::max({x, y, z});
    if (f.base)
    {
      if (peak > 1e-9f) // the camera's curve, applied by the biggest channel: hue and saturation stay
      {
        const float pos = (fastLog2(peak / kMiddleGray) - kStopsMin) * (kTableSize / (kStopsMax - kStopsMin));
        const float at = std::clamp(pos, 0.0f, static_cast<float>(kTableSize) - 0.001f);
        const int i = static_cast<int>(at);
        const float s = f.base->gain[i] + (f.base->gain[i + 1] - f.base->gain[i]) * (at - static_cast<float>(i));
        x *= s, y *= s, z *= s;
      }
    }
    else if (peak > kShoulderStart)
    {
      const float s = shoulder(peak) / peak; // squeeze by the biggest channel: hue and saturation stay
      x *= s, y *= s, z *= s;
    }
    const auto &t = f.toSrgb;
    out[0] = t[0] * x + t[1] * y + t[2] * z;
    out[1] = t[3] * x + t[4] * y + t[5] * z;
    out[2] = t[6] * x + t[7] * y + t[8] * z;
  }

  // Rows y0 .. y1-1 of `src` into `dst` (same size). Safe to call from several threads on different rows.
  inline void renderRows(const ImageHalf &src, int y0, int y1, const Frozen &f, Image16 &dst)
  {
    const std::vector<uint16_t> &curve = srgbCurve();
    std::vector<float> row(static_cast<size_t>(src.width) * 4);
    for (int y = y0; y < y1; ++y)
    {
      const size_t at = static_cast<size_t>(y) * row.size();
      halfToFloatRow(src.pixels.data() + at, row.data(), row.size());
      for (size_t i = 0; i < row.size(); i += 4)
      {
        float o[3];
        toDisplay(f, row[i], row[i + 1], row[i + 2], o);
        for (int k = 0; k < 3; ++k)
          dst.pixels[at + i + k] = curve[static_cast<size_t>(std::clamp(o[k], 0.0f, 1.0f) * 65535.0f + 0.5f)];
        // Alpha passes through: the empty corners of an expanded straighten stay transparent.
        const float a = std::clamp(row[i + 3], 0.0f, 1.0f);
        if (a <= 0.0f)
          dst.pixels[at + i] = dst.pixels[at + i + 1] = dst.pixels[at + i + 2] = 0;
        dst.pixels[at + i + 3] = static_cast<uint16_t>(a * 65535.0f + 0.5f);
      }
    }
  }

  inline Image16 render(const ImageHalf &src, const Frozen &f)
  {
    Image16 out(src.width, src.height);
    renderRows(src, 0, src.height, f, out);
    return out;
  }
} // namespace pv2
