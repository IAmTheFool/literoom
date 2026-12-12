// lut_space.hpp - The color space a LUT is applied in.
//
// A 3D LUT (.cube) is written for an sRGB / Rec.709 picture: its table expects sRGB-encoded numbers
// (lut3d.hpp). The editor works in the picture's OWN space (decision D1), so for a Display P3, Adobe RGB
// or ProPhoto picture the LUT would be fed numbers it was never made for. LutSpace holds the two
// conversions that fix it; the LUT stage uses them (applyLutPixel, lut3d.hpp):
//
//   file space --toSrgb--> sRGB --LUT--> sRGB --fromSrgb--> file space
//
// Both are the ordinary cms::Transform (per-channel clip at 0..255, decision D4). An sRGB picture, or one
// that converts to sRGB without changing a level, has NO LutSpace (any() is false) and the LUT runs on the
// picture's numbers exactly as before, bit for bit.
//
// The clip would lose a wide-gamut color's extra saturation on the way in and could not give it back, so
// the stage applies only what the LUT CHANGED, not the converted-back color (see applyLutPixel).
#pragma once
#include <memory>

#include "engine/color/cms.hpp"
#include "engine/color/color_space.hpp"

struct LutSpace
{
  std::shared_ptr<const cms::Transform> toSrgb;   // the picture's space -> sRGB
  std::shared_ptr<const cms::Transform> fromSrgb; // sRGB -> the picture's space
  bool any() const { return toSrgb && fromSrgb; }
};

// The LutSpace of a picture in `file`: empty when the picture is already sRGB (or converts to it without
// a visible change), when it is gray (a gray profile keeps its RGB, so there is no way back), or when
// either conversion cannot be built.
inline LutSpace makeLutSpace(const color::ColorSpace &file)
{
  if (file.gray)
    return {};
  const color::ColorSpace &srgb = color::srgbSpace();
  cms::Transform to = cms::build(file, srgb);
  if (!to.ok || to.identity)
    return {};
  cms::Transform from = cms::build(srgb, file);
  if (!from.ok || from.identity)
    return {};
  LutSpace s;
  s.toSrgb = std::make_shared<const cms::Transform>(std::move(to));
  s.fromSrgb = std::make_shared<const cms::Transform>(std::move(from));
  return s;
}
