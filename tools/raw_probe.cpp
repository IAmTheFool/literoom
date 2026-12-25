// raw_probe.cpp - try the RAW decoder on a real camera file, before the app can open one.
//   literoom_raw_probe photo.CR3 [ev=0.5] [kelvin=5200] [tint=10] [contrast=20] [highlights=-40]
//                                [shadows=30] [whites=0] [blacks=0]
// Prints what was read and writes next to the file:
//   photo.CR3.probe.bmp    a ROUGH development: white balance + sRGB curve, no color matrix,
//                          so colors look dull. It checks the data, not the final look.
//   photo.CR3.pv2.bmp      the same picture through the PV2 tone engine, with the settings given
//                          (kelvin/tint omitted = as shot). THIS is the one to judge the tone engine by.
//   photo.CR3.preview.jpg  the camera's embedded JPEG, if there is one (not rotated)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "engine/raw/raw_decode.hpp"
#include "engine/raw/raw_develop.hpp"

namespace fs = std::filesystem;

static std::string toUtf8(const fs::path &p)
{
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}

static void writeBmp(const fs::path &path, const ImageHalf &img, const std::array<float, 3> &wb)
{
  const uint32_t w = img.width, h = img.height, stride = (w * 3 + 3) & ~3u, size = 54 + stride * h;
  std::vector<uint8_t> out(size, 0);
  const auto put = [&](size_t at, uint32_t v)
  {
    for (int i = 0; i < 4; ++i)
      out[at + i] = static_cast<uint8_t>(v >> (8 * i));
  };
  out[0] = 'B';
  out[1] = 'M';
  put(2, size);
  put(10, 54);
  put(14, 40);
  put(18, w);
  put(22, h);
  out[26] = 1;  // planes
  out[28] = 24; // bits per pixel
  std::vector<float> row(static_cast<size_t>(w) * 4);
  for (uint32_t y = 0; y < h; ++y)
  {
    halfToFloatRow(img.pixels.data() + static_cast<size_t>(y) * row.size(), row.data(), row.size());
    uint8_t *dst = out.data() + 54 + static_cast<size_t>(h - 1 - y) * stride; // BMP is bottom-up
    for (uint32_t x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c)
      {
        const float v = std::clamp(row[x * 4 + c] * wb[c], 0.0f, 1.0f);
        const float s = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1 / 2.4f) - 0.055f;
        dst[x * 3 + 2 - c] = static_cast<uint8_t>(s * 255.0f + 0.5f); // BGR
      }
  }
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(out.data()), size);
}

static void writeBmp16(const fs::path &path, const Image16 &img)
{
  const uint32_t w = img.width, h = img.height, stride = (w * 3 + 3) & ~3u, size = 54 + stride * h;
  std::vector<uint8_t> out(size, 0);
  const auto put = [&](size_t at, uint32_t v)
  {
    for (int i = 0; i < 4; ++i)
      out[at + i] = static_cast<uint8_t>(v >> (8 * i));
  };
  out[0] = 'B';
  out[1] = 'M';
  put(2, size);
  put(10, 54);
  put(14, 40);
  put(18, w);
  put(22, h);
  out[26] = 1;
  out[28] = 24;
  for (uint32_t y = 0; y < h; ++y)
  {
    uint8_t *dst = out.data() + 54 + static_cast<size_t>(h - 1 - y) * stride;
    const uint16_t *src = img.pixels.data() + static_cast<size_t>(y) * w * 4;
    for (uint32_t x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c)
        dst[x * 3 + 2 - c] = static_cast<uint8_t>((src[x * 4 + c] + 128) / 257);
  }
  std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(out.data()), size);
}

static int probe(const fs::path &file, const pv2::Params &params)
{
  const std::string name = toUtf8(file);
  const auto t0 = std::chrono::steady_clock::now();
  const raw::Decoded d = raw::decode(name);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
  if (!d.image)
  {
    std::printf("FAILED: %s\n", d.error.c_str());
    return 1;
  }
  const raw::Info &i = d.info;
  std::printf("camera      %s %s\nsize        %d x %d\ndecode      %.0f ms (%zu-bit build)\n", i.make.c_str(),
              i.model.c_str(), d.image->width, d.image->height, ms, sizeof(void *) * 8);
  std::printf("black/white %.0f / %.0f\nwhite bal.  %.3f %.3f %.3f%s\nmatrix      %s\n", i.black, i.white,
              i.wbMul[0], i.wbMul[1], i.wbMul[2], i.wbKnown ? "" : "  (guessed)",
              i.camFromXyz[0][0] != 0 ? "known" : "MISSING");
  fs::path bmp = file, jpg = file;
  bmp += ".probe.bmp";
  writeBmp(bmp, *d.image, i.wbMul);
  {
    const auto t1 = std::chrono::steady_clock::now();
    const auto work = raw::toWorking(*d.image, d.info);
    const pv2::Frozen frozen = pv2::prepare(params, raw::cameraFor(d.info));
    const double prep = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t1).count();
    const auto t2 = std::chrono::steady_clock::now();
    const Image16 shown = pv2::render(*work, frozen);
    const double ms2 = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t2).count();
    fs::path out = file;
    out += ".pv2.bmp";
    writeBmp16(out, shown);
    const color::wb::State shot = color::wb::stateOfMult(raw::cameraFor(d.info).camFromXyz,
                                                         {i.wbMul[0], i.wbMul[1], i.wbMul[2]});
    std::printf("as shot     about %.0f K, tint %.0f\nPV2        convert %.0f ms, tone render %.0f ms (one thread)\n",
                shot.kelvin, shot.tint, prep, ms2);
  }
  const raw::Preview p = raw::preview(name);
  if (!p.jpeg.empty())
  {
    jpg += ".preview.jpg";
    std::ofstream(jpg, std::ios::binary)
        .write(reinterpret_cast<const char *>(p.jpeg.data()), static_cast<std::streamsize>(p.jpeg.size()));
  }
  {
    const auto prof = camprofile::Registry::get().find(i.make, i.model);
    std::printf("profile     %s, baseline exposure %+.2f EV%s\n", prof ? prof->name.c_str() : "none (default curve)",
                static_cast<double>(i.baselineExposure != 0.0f ? i.baselineExposure : (prof ? prof->baselineExposure : 0.0)),
                i.baselineExposure != 0.0f ? " (from the file)" : "");
  }
  std::printf("preview     %s\n", p.jpeg.empty() ? "none" : "written");
  return 0;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
  if (argc < 2)
  {
    std::puts("usage: literoom_raw_probe <raw file> [ev=0.5] [kelvin=5200] [tint=10] [contrast=..] [highlights=..]\n"
              "                                  [shadows=..] [whites=..] [blacks=..]");
    return 2;
  }
  pv2::Params params;
  for (int a = 2; a < argc; ++a)
  {
    const std::string arg = toUtf8(fs::path(argv[a]));
    const size_t eq = arg.find('=');
    if (eq == std::string::npos)
      continue;
    const std::string key = arg.substr(0, eq);
    const float v = std::strtof(arg.c_str() + eq + 1, nullptr);
    if (key == "ev") params.exposure = v;
    else if (key == "kelvin") params.asShot = false, params.kelvin = v;
    else if (key == "tint") params.asShot = false, params.tint = v;
    else if (key == "contrast") params.contrast = v;
    else if (key == "highlights") params.highlights = v;
    else if (key == "shadows") params.shadows = v;
    else if (key == "whites") params.whites = v;
    else if (key == "blacks") params.blacks = v;
    else std::printf("unknown setting: %s\n", key.c_str());
  }
  return probe(fs::path(argv[1]), params);
}
