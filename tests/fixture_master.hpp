// tests/fixture_master.hpp - test-only: the 256 x 192 master picture that every generated fixture in
// tests/fixtures/generated decodes to. A line-by-line port of masters() in tools/fixtures.py (integer
// arithmetic only), so the C++ cases compare a decoder's pixels with the picture itself, not with another
// decode. If the generator changes, change this too: `python tools/fixtures.py generate --check` and the
// codec cases fail together.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace fixture_master
{
  inline constexpr int W = 256, H = 192;

  inline uint32_t hash32(uint64_t x, uint64_t y, uint64_t c)
  {
    const uint64_t m = 0xFFFFFFFFull;
    uint64_t n = (x * 374761393ull + y * 668265263ull + c * 2246822519ull) & m;
    n = ((n ^ (n >> 13)) * 1274126177ull) & m;
    return static_cast<uint32_t>((n ^ (n >> 16)) & m);
  }

  struct Master
  {
    std::vector<uint8_t> rgb8;     // W * H * 3
    std::vector<uint8_t> alpha;    // W * H
    std::vector<uint16_t> rgb16;   // W * H * 3
    // RGBA, straight alpha (the 8-bit alpha picture)
    std::vector<uint8_t> rgba8() const { return rgba(true); }
    // RGBA with every alpha 255 (what an RGB file must decode to)
    std::vector<uint8_t> rgba8Opaque() const { return rgba(false); }
    std::vector<uint16_t> rgba16Opaque() const
    {
      std::vector<uint16_t> o(static_cast<size_t>(W) * H * 4);
      for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i)
      {
        for (int c = 0; c < 3; ++c)
          o[i * 4 + c] = rgb16[i * 3 + c];
        o[i * 4 + 3] = 65535;
      }
      return o;
    }
    // A gray picture is the green channel, replicated.
    std::vector<uint8_t> gray8Rgba() const
    {
      std::vector<uint8_t> o(static_cast<size_t>(W) * H * 4);
      for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i)
        o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = rgb8[i * 3 + 1], o[i * 4 + 3] = 255;
      return o;
    }
    std::vector<uint16_t> gray16Rgba() const
    {
      std::vector<uint16_t> o(static_cast<size_t>(W) * H * 4);
      for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i)
        o[i * 4] = o[i * 4 + 1] = o[i * 4 + 2] = rgb16[i * 3 + 1], o[i * 4 + 3] = 65535;
      return o;
    }
    // Is (x, y) inside the full-range noise block (where a lossy codec can't be expected to be close)?
    static bool inNoise(int x, int y) { return x >= W / 3 && x < W * 2 / 3 && y >= H * 5 / 8; }

  private:
    std::vector<uint8_t> rgba(bool withAlpha) const
    {
      std::vector<uint8_t> o(static_cast<size_t>(W) * H * 4);
      for (size_t i = 0; i < static_cast<size_t>(W) * H; ++i)
      {
        for (int c = 0; c < 3; ++c)
          o[i * 4 + c] = rgb8[i * 3 + c];
        o[i * 4 + 3] = withAlpha ? alpha[i] : 255;
      }
      return o;
    }
  };

  inline Master make()
  {
    Master m;
    m.rgb8.resize(static_cast<size_t>(W) * H * 3);
    m.alpha.resize(static_cast<size_t>(W) * H);
    m.rgb16.resize(static_cast<size_t>(W) * H * 3);
    static const int bars[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                                   {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};
    const int r2 = (W / 2) * (W / 2) + (H / 2) * (H / 2);
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x)
      {
        int v[3] = {x * 255 / (W - 1), y * 255 / (H - 1), (x + y) * 255 / (W + H - 2)};
        if (y < H / 4)
        {
          const int idx = std::clamp(x * 8 / W, 0, 7);
          for (int c = 0; c < 3; ++c)
            v[c] = bars[idx][c];
        }
        if (x < W / 3 && y >= H * 5 / 8) // 8-pixel checkerboard
        {
          const int g = (((x / 8) + (y / 8)) % 2) * 255;
          v[0] = v[1] = v[2] = g;
        }
        if (Master::inNoise(x, y))
          for (int c = 0; c < 3; ++c)
            v[c] = static_cast<int>(hash32(static_cast<uint64_t>(x), static_cast<uint64_t>(y), static_cast<uint64_t>(c)) & 255);
        const int dx = x - W * 3 / 4, dy = y - H * 5 / 8;
        if (dx * dx + dy * dy < 40 * 40)
        {
          v[0] = 250;
          v[1] = 200;
          v[2] = 40;
        }
        const size_t i = static_cast<size_t>(y) * W + x;
        for (int c = 0; c < 3; ++c)
        {
          m.rgb8[i * 3 + c] = static_cast<uint8_t>(v[c]);
          const int low = (x * 7 + y * 13 + c * 29) & 255;
          m.rgb16[i * 3 + c] = static_cast<uint16_t>((v[c] << 8) | low);
        }
        const int d2 = (x - W / 2) * (x - W / 2) + (y - H / 2) * (y - H / 2);
        m.alpha[i] = static_cast<uint8_t>(std::clamp(255 - d2 * 255 / r2, 0, 255));
      }
    return m;
  }

  // PSNR (dB) of two RGBA pictures over the pixels `use(x, y, alpha)` accepts; 99 when identical.
  template <class Use>
  inline double psnr(const std::vector<uint8_t> &a, const std::vector<uint8_t> &b, Use use)
  {
    double se = 0;
    size_t n = 0;
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x)
      {
        const size_t i = (static_cast<size_t>(y) * W + x) * 4;
        if (!use(x, y, b[i + 3]))
          continue;
        for (int c = 0; c < 3; ++c)
        {
          const double d = static_cast<double>(a[i + c]) - b[i + c];
          se += d * d;
        }
        n += 3;
      }
    if (n == 0 || se == 0)
      return 99.0;
    return 10.0 * std::log10(255.0 * 255.0 / (se / static_cast<double>(n)));
  }
} // namespace fixture_master
