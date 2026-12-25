// profile_fit.cpp - make a camera profile (a base curve) from your own RAW files.
//
//   literoom_profile_fit --name "My Canon EOS R" [--install] [--out file.json] photo1.CR3 photo2.CR3 ...
//
// For every RAW file it develops the picture neutrally (as PV2 does before any curve) and compares it
// with the JPEG the camera embedded in the same file, over the parts of the picture that are nearly
// gray (so color tricks of the camera do not leak into a brightness curve). The curve that turns one
// into the other is the camera's own look. --install puts the file where Literoom looks for profiles
// (%APPDATA%\Literoom\profiles); --out writes it wherever you say. Give it a few pictures: one very
// dark and one very bright part of the scene each is worth more than ten similar ones.
#define LITEUI_IMPLEMENTATION // the JPEG decoder lives in LiteUI
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "engine/color/profile_fit.hpp"
#include "engine/io/image_source.hpp"
#include "engine/raw/raw_develop.hpp"

namespace fs = std::filesystem;

static std::string utf8(const fs::path &p)
{
  const auto u = p.u8string();
  return {u.begin(), u.end()};
}

// Box-average a w x h grid of linear RGB triples down to gw x gh.
static std::vector<float> boxDown(const std::vector<float> &rgb, int w, int h, int gw, int gh)
{
  std::vector<float> out(static_cast<size_t>(gw) * gh * 3, 0.0f), n(static_cast<size_t>(gw) * gh, 0.0f);
  for (int y = 0; y < h; ++y)
  {
    const int gy = std::min(gh - 1, y * gh / h);
    for (int x = 0; x < w; ++x)
    {
      const size_t g = static_cast<size_t>(gy) * gw + std::min(gw - 1, x * gw / w);
      for (int c = 0; c < 3; ++c)
        out[g * 3 + c] += rgb[(static_cast<size_t>(y) * w + x) * 3 + c];
      n[g] += 1.0f;
    }
  }
  for (size_t g = 0; g < n.size(); ++g)
    for (int c = 0; c < 3; ++c)
      out[g * 3 + c] /= std::max(1.0f, n[g]);
  return out;
}

// Every camera model gets its own fitter: two cameras must never end up in one curve.
struct Group
{
  camprofile::CurveFitter fit;
  std::string make, model;
  int pictures = 0;
};

static bool addFile(const fs::path &file, std::map<std::string, Group> &groups)
{
  const std::string name = utf8(file);
  std::error_code ec;
  if (!fs::is_regular_file(file, ec))
  {
    std::printf("  %s: file not found (give the real path of the RAW file)\n", name.c_str());
    return false;
  }
  const raw::Decoded d = raw::decode(name, raw::Quality::half); // first: so a bad file says why
  if (!d.image)
  {
    std::printf("  %s: cannot open it as a RAW: %s\n", name.c_str(), d.error.c_str());
    return false;
  }
  // A file that does not say which camera made it (LibRaw then calls it "TIFF", or leaves it empty) cannot get a
  // profile: it would be filed under a name that every such file shares.
  if (camprofile::normalized(d.info.make).empty() || camprofile::normalized(d.info.make) == "tiff" ||
      camprofile::modelKey(d.info.make, d.info.model).empty())
  {
    std::printf("  %s: the file does not say which camera made it (make \"%s\", model \"%s\"), skipped\n", name.c_str(),
                d.info.make.c_str(), d.info.model.c_str());
    return false;
  }
  if (raw::preview(name).jpeg.empty())
  {
    std::printf("  %s: this RAW has no embedded JPEG to compare with, skipped\n", name.c_str());
    return false;
  }
  const auto shown = image_source::decodeForThumb(name); // the camera's JPEG, turned upright
  if (!shown)
  {
    std::printf("  %s: could not read the embedded JPEG\n", name.c_str());
    return false;
  }
  const auto work = raw::toWorking(*d.image, d.info); // as shot, no curve, no baseline: what the curve starts from
  const double aw = double(work->width) / work->height, ap = double(shown->width) / shown->height;
  if (std::fabs(aw / ap - 1.0) > 0.03)
  {
    std::printf("  %s: the JPEG is framed differently from the RAW (%.2f vs %.2f), skipped\n", name.c_str(), ap, aw);
    return false;
  }
  Group &group = groups[camprofile::normalized(d.info.make) + "|" + camprofile::modelKey(d.info.make, d.info.model)];
  group.make = d.info.make;
  group.model = d.info.model;
  ++group.pictures;

  std::vector<float> sceneRgb(work->pixelCount() * 3), jpegRgb(static_cast<size_t>(shown->width) * shown->height * 3);
  std::vector<float> row(static_cast<size_t>(work->width) * 4);
  for (int y = 0; y < work->height; ++y)
  {
    halfToFloatRow(work->pixels.data() + static_cast<size_t>(y) * row.size(), row.data(), row.size());
    for (int x = 0; x < work->width; ++x)
      for (int c = 0; c < 3; ++c)
        sceneRgb[(static_cast<size_t>(y) * work->width + x) * 3 + c] = row[static_cast<size_t>(x) * 4 + c];
  }
  std::vector<float> lin(256);
  for (int i = 0; i < 256; ++i)
  {
    const double v = i / 255.0;
    lin[i] = static_cast<float>(v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4));
  }
  for (size_t i = 0; i < jpegRgb.size() / 3; ++i)
    for (int c = 0; c < 3; ++c)
      jpegRgb[i * 3 + c] = lin[shown->pixels[i * 4 + c]];

  const int gw = 192, gh = std::max(8, static_cast<int>(std::lround(gw / aw)));
  const auto s = boxDown(sceneRgb, work->width, work->height, gw, gh);
  const auto j = boxDown(jpegRgb, shown->width, shown->height, gw, gh);
  size_t used = 0;
  for (size_t g = 0; g < static_cast<size_t>(gw) * gh; ++g)
  {
    const float jm = std::max({j[g * 3], j[g * 3 + 1], j[g * 3 + 2]}), jn = std::min({j[g * 3], j[g * 3 + 1], j[g * 3 + 2]});
    if (jm <= 0.0f || (jm - jn) / jm > 0.25f) // only nearly-gray spots: color is not what a brightness curve is about
      continue;
    group.fit.add(std::max({s[g * 3], s[g * 3 + 1], s[g * 3 + 2]}), jm);
    ++used;
  }
  std::printf("  %s: %s %s, %zu gray-ish spots used\n", name.c_str(), d.info.make.c_str(), d.info.model.c_str(), used);
  return true;
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
  std::string name, outPath;
  bool install = false;
  std::vector<fs::path> files;
  for (int a = 1; a < argc; ++a)
  {
    const fs::path arg(argv[a]);
    const std::string s = utf8(arg);
    if (s == "--install")
      install = true;
    else if (s == "--name" && a + 1 < argc)
      name = utf8(fs::path(argv[++a]));
    else if (s == "--out" && a + 1 < argc)
      outPath = utf8(fs::path(argv[++a]));
    else
      files.push_back(arg);
  }
  if (files.empty())
  {
    std::puts("usage: literoom_profile_fit [--name \"...\"] [--install] [--out file.json] <raw file> [<raw file> ...]");
    return 2;
  }
  std::map<std::string, Group> groups;
  int ok = 0;
  for (const fs::path &f : files)
    ok += addFile(f, groups) ? 1 : 0;
  if (!ok)
  {
    std::puts("no usable files");
    return 1;
  }
  if (groups.size() > 1)
    std::printf("\n%zu different cameras were given: one profile is made for each (--name and --out are ignored).\n",
                groups.size());
  int made = 0;
  for (auto &entry : groups)
  {
    Group &g = entry.second;
    camprofile::Profile p;
    p.make = g.make;
    p.model = g.model;
    p.name = (name.empty() || groups.size() > 1) ? g.make + " " + g.model + " (fitted to the camera JPEG)" : name;
    std::string why;
    std::printf("\n%s %s (%d picture(s)):\n", g.make.c_str(), g.model.c_str(), g.pictures);
    std::printf("  brightness covered, in stops from middle gray: %s   (sensor white is about +2.5)\n",
                g.fit.coverage().empty() ? "nothing" : g.fit.coverage().c_str());
    if (!g.fit.result(&p, &why))
    {
      std::printf("  cannot make a profile: %s\n", why.c_str());
      continue;
    }
    std::printf("  curve of %zu knots from %zu pixels\n", p.curve.size(), g.fit.samples());
    for (const camprofile::Knot &k : p.curve)
      std::printf("    %+5.2f stops -> %.4f\n", k.stops, k.out);
    const std::string text = camprofile::toJson(p).dump();
    fs::path dest;
    if (!outPath.empty() && groups.size() == 1)
      dest = fs::path(std::u8string(outPath.begin(), outPath.end()));
    else if (install)
    {
      const std::string cfg = appConfigDir();
      if (cfg.empty())
      {
        std::puts("  no config folder found; use --out instead");
        continue;
      }
      std::error_code ec;
      fs::create_directories(fs::path(cfg) / "profiles", ec);
      std::string stem = camprofile::normalized(g.make + "_" + g.model);
      std::replace_if(stem.begin(), stem.end(), [](char c) { return !std::isalnum(static_cast<unsigned char>(c)); }, '_');
      dest = fs::path(cfg) / "profiles" / (stem + ".json");
    }
    if (dest.empty())
    {
      std::puts("  (not saved: add --install or --out)");
      ++made;
      continue;
    }
    std::ofstream(dest, std::ios::binary) << text;
    std::printf("  written: %s\n", utf8(dest).c_str());
    ++made;
  }
  return made ? 0 : 1;
}
