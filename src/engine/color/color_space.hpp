// color_space.hpp - What an RGB color space IS, as numbers: primaries, a transfer curve per channel, and
// the name of the well-known space it is, if it is one. Pure math, no file formats, no pixels, no UI.
//
// The color-management work (docs/color-management.md) reads a picture's profile into a `ColorSpace`
// (engine/io/icc.hpp for ICC, engine/io/color_tag.hpp for PNG chunks and EXIF hints) and later converts
// between two of them. This header is the shared vocabulary:
//
//   Transfer     one channel's curve, ENCODED 0..1 -> LINEAR 0..1: a gamma, an ICC parametric curve
//                (types 0..4), or a sampled table. decode() is the only operation; sRGB, gamma and BT.709
//                are made by the named constructors.
//   ColorSpace   toXyz: the 3x3 that takes LINEAR RGB to XYZ relative to D50 (the ICC connection space),
//                and a Transfer per channel. A gray profile is a ColorSpace with `gray` set, one curve
//                three times, and a matrix that sends (1,1,1) to the D50 white.
//   Known        sRGB, Display P3, Adobe RGB (1998), ProPhoto, Rec.2020, or Other. classify() decides by the
//                NUMBERS (matrix and curves), never by a name, so a linear profile called "sRGB linear"
//                is Other.
//   ColorProfile what a file says about its color: where the information came from, the space, the
//                classification, whether we can really use it, and the raw ICC bytes.
//
// All matrices are row-major, 9 doubles. The D50 adaptation is Bradford, as the ICC specifies.
#pragma once
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace color
{
  // ------------------------------------------------------------------ colorimetry
  struct Xy
  {
    double x, y;
  };
  struct Xyz
  {
    double x, y, z;
  };
  using Mat3 = std::array<double, 9>; // row-major: m[row * 3 + col]

  inline constexpr Xy kD65{0.3127, 0.3290};
  inline constexpr Xy kD50xy{0.3457, 0.3585};
  // The ICC profile connection space white, as the ICC writes it (not the CIE xy of D50).
  inline constexpr Xyz kPcsWhite{0.9642, 1.0, 0.8249};

  struct Primaries
  {
    Xy r, g, b, white;
  };
  inline constexpr Primaries kSrgbPrimaries{{0.640, 0.330}, {0.300, 0.600}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kDisplayP3Primaries{{0.680, 0.320}, {0.265, 0.690}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kAdobeRgbPrimaries{{0.640, 0.330}, {0.210, 0.710}, {0.150, 0.060}, kD65};
  inline constexpr Primaries kProPhotoPrimaries{{0.7347, 0.2653}, {0.1596, 0.8404}, {0.0366, 0.0001}, kD50xy};
  inline constexpr Primaries kRec2020Primaries{{0.708, 0.292}, {0.170, 0.797}, {0.131, 0.046}, kD65};

  inline constexpr Mat3 kIdentity{1, 0, 0, 0, 1, 0, 0, 0, 1};

  inline Xyz xyzOf(Xy c) { return {c.x / c.y, 1.0, (1.0 - c.x - c.y) / c.y}; }

  inline Mat3 mul(const Mat3 &a, const Mat3 &b)
  {
    Mat3 o{};
    for (int i = 0; i < 3; ++i)
      for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 3; ++k)
          o[i * 3 + j] += a[i * 3 + k] * b[k * 3 + j];
    return o;
  }
  inline Xyz mulVec(const Mat3 &m, Xyz v)
  {
    return {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z,
            m[6] * v.x + m[7] * v.y + m[8] * v.z};
  }
  inline double det(const Mat3 &m)
  {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
           m[2] * (m[3] * m[7] - m[4] * m[6]);
  }
  // The inverse; the identity if the matrix is singular (callers check det() first where it matters).
  inline Mat3 inverse(const Mat3 &m)
  {
    const double d = det(m);
    if (!(std::fabs(d) > 1e-300))
      return kIdentity;
    const double s = 1.0 / d;
    return {(m[4] * m[8] - m[5] * m[7]) * s, (m[2] * m[7] - m[1] * m[8]) * s, (m[1] * m[5] - m[2] * m[4]) * s,
            (m[5] * m[6] - m[3] * m[8]) * s, (m[0] * m[8] - m[2] * m[6]) * s, (m[2] * m[3] - m[0] * m[5]) * s,
            (m[3] * m[7] - m[4] * m[6]) * s, (m[1] * m[6] - m[0] * m[7]) * s, (m[0] * m[4] - m[1] * m[3]) * s};
  }

  // Bradford adaptation from a source white (XYZ) to the PCS white (D50).
  inline Mat3 bradfordToPcs(Xyz from)
  {
    const Mat3 bfd{0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
    const Xyz cf = mulVec(bfd, from), ct = mulVec(bfd, kPcsWhite);
    const Mat3 scale{ct.x / cf.x, 0, 0, 0, ct.y / cf.y, 0, 0, 0, ct.z / cf.z};
    return mul(inverse(bfd), mul(scale, bfd));
  }

  // LINEAR RGB -> XYZ(D50) for a set of primaries: the columns are the D50-adapted colorants.
  inline Mat3 rgbToXyzD50(const Primaries &p)
  {
    const Xyz pr = xyzOf(p.r), pg = xyzOf(p.g), pb = xyzOf(p.b), w = xyzOf(p.white);
    const Mat3 m{pr.x, pg.x, pb.x, pr.y, pg.y, pb.y, pr.z, pg.z, pb.z};
    const Xyz s = mulVec(inverse(m), w); // the luminance of each primary that makes R = G = B = 1 white
    const Mat3 scaled{pr.x * s.x, pg.x * s.y, pb.x * s.z, pr.y * s.x, pg.y * s.y, pb.y * s.z,
                      pr.z * s.x, pg.z * s.y, pb.z * s.z};
    return mul(bradfordToPcs(w), scaled);
  }

  // ------------------------------------------------------------------ transfer curves
  struct Transfer
  {
    enum class Kind
    {
      Linear,     // the identity
      Gamma,      // linear = encoded ^ gamma
      Parametric, // an ICC parametric curve, funcType 0..4 with parameters g a b c d e f
      Table       // linear = the sampled table, interpolated; entry i is at encoded i / (n - 1)
    } kind = Kind::Linear;
    double gamma = 1.0;
    int funcType = 0;
    std::array<double, 7> p{1, 1, 0, 0, 0, 0, 0}; // g, a, b, c, d, e, f
    std::vector<float> table;

    // x^g for a base that rounding or a damaged profile may push slightly below zero (never NaN).
    static double pow0(double x, double g) { return x > 0.0 ? std::pow(x, g) : 0.0; }

    // Encoded 0..1 -> linear 0..1 (the input is clamped to 0..1; the output is not clamped further).
    double decode(double e) const
    {
      e = e < 0.0 ? 0.0 : (e > 1.0 ? 1.0 : e);
      switch (kind)
      {
      case Kind::Linear:
        return e;
      case Kind::Gamma:
        return std::pow(e, gamma);
      case Kind::Parametric:
      {
        const double g = p[0], a = p[1], b = p[2], c = p[3], d = p[4], ee = p[5], f = p[6];
        switch (funcType)
        {
        case 0:
          return std::pow(e, g);
        case 1:
          return e >= -b / a ? pow0(a * e + b, g) : 0.0;
        case 2:
          return e >= -b / a ? pow0(a * e + b, g) + c : c;
        case 3:
          return e >= d ? pow0(a * e + b, g) : c * e;
        default:
          return e >= d ? pow0(a * e + b, g) + ee : c * e + f;
        }
      }
      case Kind::Table:
      {
        const size_t n = table.size();
        if (n == 0)
          return e;
        if (n == 1)
          return static_cast<double>(table[0]);
        const double pos = e * static_cast<double>(n - 1);
        size_t i = static_cast<size_t>(pos);
        if (i >= n - 1)
          i = n - 2;
        const double t = pos - static_cast<double>(i);
        return static_cast<double>(table[i]) * (1.0 - t) + static_cast<double>(table[i + 1]) * t;
      }
      }
      return e;
    }

    static Transfer linear() { return Transfer{}; }
    static Transfer makeGamma(double g)
    {
      Transfer t;
      if (g == 1.0)
        return t;
      t.kind = Kind::Gamma;
      t.gamma = g;
      return t;
    }
    // IEC 61966-2-1: the sRGB curve (a parametric curve of type 3).
    static Transfer srgb()
    {
      Transfer t;
      t.kind = Kind::Parametric;
      t.funcType = 3;
      t.p = {2.4, 1.0 / 1.055, 0.055 / 1.055, 1.0 / 12.92, 0.04045, 0, 0};
      return t;
    }
    // The ITU-R BT.709 / BT.2020 OETF, inverted.
    static Transfer bt709()
    {
      Transfer t;
      t.kind = Kind::Parametric;
      t.funcType = 3;
      t.p = {1.0 / 0.45, 1.0 / 1.099, 0.099 / 1.099, 1.0 / 4.5, 0.081, 0, 0};
      return t;
    }
  };

  // Whether two curves are the same curve for every practical purpose: the decoded values agree at a set of
  // sample points to 0.0008 + 2.5 %. Wide enough for a profile maker's rounding (a 1024-entry table against
  // the sRGB formula, gamma 2.2 against 563/256), narrow enough to tell sRGB from gamma 2.2.
  inline bool similar(const Transfer &a, const Transfer &b)
  {
    static constexpr double kSamples[] = {0.0,  0.01, 0.02, 0.03, 0.05, 0.08, 0.1, 0.15, 0.2,  0.3,
                                          0.4,  0.5,  0.6,  0.7,  0.8,  0.9,  0.95, 1.0};
    for (const double e : kSamples)
    {
      const double x = a.decode(e), y = b.decode(e);
      if (!(std::fabs(x - y) <= 0.0008 + 0.025 * std::fabs(y))) // also false for NaN
        return false;
    }
    return true;
  }

  // ------------------------------------------------------------------ the space
  struct ColorSpace
  {
    bool gray = false;       // a gray profile: R = G = B, the three curves are the same
    Mat3 toXyz = kIdentity;  // LINEAR RGB -> XYZ (D50)
    std::array<Transfer, 3> trc{};
  };

  enum class Known
  {
    Srgb,
    DisplayP3,
    AdobeRgb,
    ProPhoto,
    Rec2020,
    Other
  };

  inline const char *knownName(Known k)
  {
    switch (k)
    {
    case Known::Srgb:
      return "sRGB";
    case Known::DisplayP3:
      return "Display P3";
    case Known::AdobeRgb:
      return "Adobe RGB (1998)";
    case Known::ProPhoto:
      return "ProPhoto RGB";
    case Known::Rec2020:
      return "Rec. 2020";
    default:
      return "custom";
    }
  }

  inline const Primaries &primariesOf(Known k)
  {
    switch (k)
    {
    case Known::DisplayP3:
      return kDisplayP3Primaries;
    case Known::AdobeRgb:
      return kAdobeRgbPrimaries;
    case Known::ProPhoto:
      return kProPhotoPrimaries;
    case Known::Rec2020:
      return kRec2020Primaries;
    default:
      return kSrgbPrimaries;
    }
  }
  inline Transfer transferOf(Known k)
  {
    switch (k)
    {
    case Known::AdobeRgb:
      return Transfer::makeGamma(563.0 / 256.0);
    case Known::ProPhoto:
      return Transfer::makeGamma(1.8);
    case Known::Rec2020:
      return Transfer::makeGamma(2.4);
    default:
      return Transfer::srgb(); // sRGB and Display P3
    }
  }

  // The reference space for a known name (Other gives sRGB).
  inline ColorSpace makeSpace(Known k)
  {
    ColorSpace s;
    s.toXyz = rgbToXyzD50(primariesOf(k));
    const Transfer t = transferOf(k);
    s.trc = {t, t, t};
    return s;
  }
  // sRGB, built once (a ColorProfile starts out as this).
  inline const ColorSpace &srgbSpace()
  {
    static const ColorSpace s = makeSpace(Known::Srgb);
    return s;
  }
  // Primaries (chromaticities) with a gamma or sRGB curve, for a PNG's gAMA / cHRM.
  inline ColorSpace makeSpace(const Primaries &p, const Transfer &t)
  {
    ColorSpace s;
    s.toXyz = rgbToXyzD50(p);
    s.trc = {t, t, t};
    return s;
  }

  // Whether two matrices are the same primaries (largest element difference <= tol). The known spaces
  // differ from each other by 0.02 or more, a profile maker's rounding by 0.0005.
  inline bool sameMatrix(const Mat3 &a, const Mat3 &b, double tol = 0.005)
  {
    for (size_t i = 0; i < 9; ++i)
      if (!(std::fabs(a[i] - b[i]) <= tol))
        return false;
    return true;
  }

  inline bool allChannelsSimilar(const ColorSpace &s, const Transfer &t)
  {
    return similar(s.trc[0], t) && similar(s.trc[1], t) && similar(s.trc[2], t);
  }

  // Which well-known space `s` is, judged by its primaries and its curves. A gray space is Other.
  inline Known classify(const ColorSpace &s)
  {
    if (s.gray)
      return Known::Other;
    static const Mat3 kSrgbM = rgbToXyzD50(kSrgbPrimaries), kP3M = rgbToXyzD50(kDisplayP3Primaries),
                      kAdobeM = rgbToXyzD50(kAdobeRgbPrimaries), kProM = rgbToXyzD50(kProPhotoPrimaries),
                      kRec2020M = rgbToXyzD50(kRec2020Primaries);
    if (sameMatrix(s.toXyz, kSrgbM) && allChannelsSimilar(s, Transfer::srgb()))
      return Known::Srgb;
    if (sameMatrix(s.toXyz, kP3M) && allChannelsSimilar(s, Transfer::srgb()))
      return Known::DisplayP3;
    if (sameMatrix(s.toXyz, kAdobeM) && allChannelsSimilar(s, transferOf(Known::AdobeRgb)))
      return Known::AdobeRgb;
    if (sameMatrix(s.toXyz, kProM) && allChannelsSimilar(s, transferOf(Known::ProPhoto)))
      return Known::ProPhoto;
    if (sameMatrix(s.toXyz, kRec2020M) &&
        (allChannelsSimilar(s, transferOf(Known::Rec2020)) || allChannelsSimilar(s, Transfer::bt709())))
      return Known::Rec2020;
    return Known::Other;
  }

  // Which known PRIMARIES a matrix has, whatever its curves (Other if none). For a PNG's cHRM, where
  // the curve comes from gAMA, and for a readable description of a "gamma 2.2, P3 primaries" file.
  inline Known classifyPrimaries(const Mat3 &m)
  {
    static const Mat3 kSrgbM = rgbToXyzD50(kSrgbPrimaries), kP3M = rgbToXyzD50(kDisplayP3Primaries),
                      kAdobeM = rgbToXyzD50(kAdobeRgbPrimaries), kProM = rgbToXyzD50(kProPhotoPrimaries),
                      kRec2020M = rgbToXyzD50(kRec2020Primaries);
    if (sameMatrix(m, kSrgbM))
      return Known::Srgb;
    if (sameMatrix(m, kP3M))
      return Known::DisplayP3;
    if (sameMatrix(m, kAdobeM))
      return Known::AdobeRgb;
    if (sameMatrix(m, kProM))
      return Known::ProPhoto;
    if (sameMatrix(m, kRec2020M))
      return Known::Rec2020;
    return Known::Other;
  }

  // ------------------------------------------------------------------ what a file says
  enum class Origin
  {
    Untagged,    // nothing in the file: sRGB is assumed
    Icc,         // an embedded ICC profile that was read (matrix / TRC or gray)
    IccUnread,   // an embedded ICC profile whose colors can't be used (LUT, CMYK, damaged): sRGB is assumed
    PngSrgb,     // a PNG sRGB chunk
    PngChunks,   // a PNG gAMA and / or cHRM chunk
    ExifSrgb,    // a JPEG's EXIF ColorSpace says sRGB
    ExifAdobeRgb, // a JPEG's EXIF says Adobe RGB (ColorSpace, or the Interoperability index R03) with no profile
    Assigned       // not from the file: the user's "Interpret as" choice (color_assign.hpp)
  };

  struct ColorProfile
  {
    Origin origin = Origin::Untagged;
    std::string name;                 // the profile's own name, or empty
    ColorSpace space = srgbSpace();   // what the pixels are (sRGB when the file can't say)
    Known known = Known::Srgb;
    bool supported = true;            // false: the file HAS a profile, but its colors can't be read
    std::string problem;              // why not
    std::vector<uint8_t> icc;         // the raw ICC profile for Icc / IccUnread, else empty

    bool tagged() const { return origin != Origin::Untagged; }
  };
} // namespace color
