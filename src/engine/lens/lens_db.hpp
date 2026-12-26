// lens_db.hpp - reads the lensfun lens database (XML), finds the camera and lens a picture's
// EXIF names, and works out the LensProfile for its focal length and aperture.
//
// The database is data only (CC BY-SA 3.0, fetched by cmake/LiteroomLensDb.cmake); the
// lensfun library is not used. The interpolation and coefficient scaling follow lensfun's
// lens.cpp and mod-*.cpp, so a profile corrects as it would there.
#pragma once
#include <algorithm>
#include <array>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "engine/detail/lens_fix.hpp" // LensProfile

namespace lensdb
{
  struct Camera
  {
    std::string maker, model, mount;
    float crop = 1.0f;
  };
  struct Calib // one <distortion>, <tca> or <vignetting>
  {
    int model = 0;
    float focal = 0, aperture = 0, distance = 1000, realFocal = 0;
    float term[6] = {0, 0, 0, 0, 0, 0};
  };
  struct CalibSet // one <calibration>: what was measured on one sensor size
  {
    float crop = 1.0f, aspect = 1.5f;
    std::vector<Calib> dist, tca, vig;
  };
  struct Lens
  {
    std::string maker, model;
    std::vector<std::string> mounts;
    float crop = 1.0f, aspect = 1.5f;
    std::vector<CalibSet> sets;
    float minFocal = 0, maxFocal = 0; // the zoom range: <focal>, else the name, else the data
  };
  struct Database
  {
    std::vector<Camera> cameras;
    std::vector<Lens> lenses;
    std::map<std::string, std::set<std::string>> compat; // mount -> mounts it also takes
    bool empty() const { return lenses.empty(); }
  };

  namespace detail
  {
    struct Tag
    {
      std::string name, text; // text: what follows the opening tag
      std::map<std::string, std::string> attr;
      bool closing = false, selfClosing = false;
    };
    inline std::string unescape(const std::string &s)
    {
      static const std::pair<const char *, char> kEnt[] = {
          {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
      std::string out;
      for (size_t i = 0; i < s.size(); ++i)
      {
        bool hit = false;
        if (s[i] == '&')
          for (const auto &[name, ch] : kEnt)
            if (s.compare(i, std::char_traits<char>::length(name), name) == 0)
            {
              out += ch;
              i += std::char_traits<char>::length(name) - 1;
              hit = true;
              break;
            }
        if (!hit)
          out += s[i];
      }
      return out;
    }
    // The next element tag from `pos`. Comments, declarations and DOCTYPE are skipped.
    inline bool nextTag(const std::string &x, size_t &pos, Tag &t)
    {
      for (;;)
      {
        pos = x.find('<', pos);
        if (pos == std::string::npos)
          return false;
        if (x.compare(pos, 4, "<!--") == 0)
        {
          pos = x.find("-->", pos + 4);
          if (pos == std::string::npos)
            return false;
          continue;
        }
        if (pos + 1 < x.size() && (x[pos + 1] == '!' || x[pos + 1] == '?'))
        {
          ++pos;
          continue;
        }
        break;
      }
      t = Tag{};
      size_t i = pos + 1;
      auto space = [&](size_t k) { return std::isspace(static_cast<unsigned char>(x[k])) != 0; };
      if (i < x.size() && x[i] == '/')
      {
        t.closing = true;
        ++i;
      }
      while (i < x.size() && !space(i) && x[i] != '>' && x[i] != '/')
        t.name += x[i++];
      while (i < x.size() && x[i] != '>')
      {
        if (space(i) || x[i] == '/')
        {
          t.selfClosing = t.selfClosing || x[i] == '/';
          ++i;
          continue;
        }
        const size_t eq = x.find('=', i);
        if (eq == std::string::npos || eq + 1 >= x.size())
          return false;
        const char q = x[eq + 1];
        const size_t end = x.find(q, eq + 2);
        if ((q != '"' && q != '\'') || end == std::string::npos)
          return false;
        std::string key = x.substr(i, eq - i);
        while (!key.empty() && std::isspace(static_cast<unsigned char>(key.back())))
          key.pop_back();
        t.attr[key] = unescape(x.substr(eq + 2, end - eq - 2));
        i = end + 1;
      }
      if (i >= x.size())
        return false;
      pos = i + 1;
      const size_t next = x.find('<', pos);
      std::string text = x.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
      const size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
      t.text = a == std::string::npos ? std::string() : unescape(text.substr(a, b - a + 1));
      return true;
    }
    inline float number(const std::map<std::string, std::string> &a, const char *key, float def)
    {
      const auto it = a.find(key);
      return it == a.end() ? def : std::strtof(it->second.c_str(), nullptr);
    }
    inline float ratio(const std::string &s) // "3:2" or "1.5"
    {
      const size_t colon = s.find(':');
      const float a = std::strtof(s.c_str(), nullptr);
      const float b = colon == std::string::npos ? 1.0f : std::strtof(s.c_str() + colon + 1, nullptr);
      return a > 0 && b > 0 ? a / b : 1.5f;
    }
    inline std::string lower(std::string s)
    {
      for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      return s;
    }
    inline std::string squash(const std::string &s) // letters and digits only, lower case
    {
      std::string out;
      for (char c : lower(s))
        if (std::isalnum(static_cast<unsigned char>(c)))
          out += c;
      return out;
    }
    // The range a name states: "... 17-40mm ..." or "... 50mm ...".
    inline bool focalFromName(const std::string &name, float &lo, float &hi)
    {
      const std::string s = lower(name);
      auto digit = [&](size_t i)
      { return std::isdigit(static_cast<unsigned char>(s[i])) || s[i] == '.'; };
      for (size_t mm = s.find("mm"); mm != std::string::npos; mm = s.find("mm", mm + 2))
      {
        size_t a = mm;
        while (a > 0 && s[a - 1] == ' ')
          --a;
        const size_t end = a;
        while (a > 0 && digit(a - 1))
          --a;
        if (a == end)
          continue;
        hi = std::strtof(s.c_str() + a, nullptr);
        lo = hi;
        if (a > 1 && s[a - 1] == '-')
        {
          size_t b = a - 1;
          while (b > 0 && digit(b - 1))
            --b;
          if (b < a - 1)
            lo = std::strtof(s.c_str() + b, nullptr);
        }
        return lo > 0 && hi >= lo;
      }
      return false;
    }
    inline void setFocalRange(Lens &l)
    {
      if (l.minFocal > 0 || focalFromName(l.model, l.minFocal, l.maxFocal))
        return;
      float lo = FLT_MAX, hi = 0;
      for (const CalibSet &s : l.sets)
        for (const auto *list : {&s.dist, &s.tca, &s.vig})
          for (const Calib &c : *list)
            lo = std::min(lo, c.focal), hi = std::max(hi, c.focal);
      if (hi > 0)
        l.minFocal = lo, l.maxFocal = hi;
    }
  } // namespace detail

  // Adds the contents of one database file.
  inline void addXml(Database &db, const std::string &xml)
  {
    using namespace detail;
    size_t pos = 0;
    Tag t;
    Camera cam;
    Lens lens;
    CalibSet set;
    std::string in, mountName;
    bool inSet = false;
    while (nextTag(xml, pos, t))
    {
      const std::string &n = t.name;
      if (t.closing)
      {
        if (n == "camera" && in == "camera")
          db.cameras.push_back(cam), in.clear();
        else if (n == "lens" && in == "lens")
          setFocalRange(lens), db.lenses.push_back(lens), in.clear();
        else if (n == "mount" && in == "mount")
          in.clear();
        else if (n == "calibration" && inSet)
          lens.sets.push_back(set), inSet = false;
        continue;
      }
      if (in.empty())
      {
        if (n == "camera")
          cam = Camera{}, in = "camera";
        else if (n == "lens")
          lens = Lens{}, in = "lens";
        else if (n == "mount")
          mountName.clear(), in = "mount";
        continue;
      }
      const bool localized = t.attr.count("lang") != 0; // the plain one is what EXIF says
      if (in == "mount")
      {
        if (n == "name" && !localized)
          mountName = t.text;
        else if (n == "compat")
          db.compat[mountName].insert(t.text);
      }
      else if (in == "camera")
      {
        if (n == "maker" && !localized)
          cam.maker = t.text;
        else if (n == "model" && !localized)
          cam.model = t.text;
        else if (n == "mount")
          cam.mount = t.text;
        else if (n == "cropfactor")
          cam.crop = std::strtof(t.text.c_str(), nullptr);
      }
      else if (n == "maker" && !localized)
        lens.maker = t.text;
      else if (n == "model" && !localized)
        lens.model = t.text;
      else if (n == "mount")
        lens.mounts.push_back(t.text);
      else if (n == "cropfactor")
        lens.crop = std::strtof(t.text.c_str(), nullptr);
      else if (n == "focal")
      {
        lens.minFocal = number(t.attr, "min", number(t.attr, "value", 0));
        lens.maxFocal = number(t.attr, "max", number(t.attr, "value", lens.minFocal));
      }
      else if (n == "aspect-ratio")
        lens.aspect = ratio(t.text);
      else if (n == "calibration")
      {
        set = CalibSet{};
        set.crop = number(t.attr, "cropfactor", lens.crop);
        const auto a = t.attr.find("aspect-ratio");
        set.aspect = a == t.attr.end() ? lens.aspect : ratio(a->second);
        inSet = !t.selfClosing;
      }
      else if (inSet && (n == "distortion" || n == "tca" || n == "vignetting"))
      {
        Calib c;
        const std::string model = t.attr["model"];
        c.focal = number(t.attr, "focal", 0);
        if (n == "distortion")
        {
          c.model = model == "poly3"    ? LensProfile::kPoly3
                    : model == "poly5"  ? LensProfile::kPoly5
                    : model == "ptlens" ? LensProfile::kPtLens
                                        : 0;
          const bool pt = c.model == LensProfile::kPtLens;
          c.term[0] = number(t.attr, pt ? "a" : "k1", 0);
          c.term[1] = number(t.attr, pt ? "b" : "k2", 0);
          c.term[2] = number(t.attr, pt ? "c" : "k3", 0);
          c.realFocal = number(t.attr, "real-focal", 0);
          if (!(c.realFocal > 0))
            c.realFocal = c.focal * (pt ? 1 - c.term[0] - c.term[1] - c.term[2]
                                        : (c.model == LensProfile::kPoly3 ? 1 - c.term[0] : 1.0f));
          if (c.model)
            set.dist.push_back(c);
        }
        else if (n == "tca")
        {
          c.model = model == "linear"  ? LensProfile::kLinear
                    : model == "poly3" ? LensProfile::kTcaPoly3
                                       : 0;
          const bool lin = c.model == LensProfile::kLinear;
          c.term[0] = number(t.attr, lin ? "kr" : "vr", 1);
          c.term[1] = number(t.attr, lin ? "kb" : "vb", 1);
          c.term[2] = number(t.attr, "cr", 0);
          c.term[3] = number(t.attr, "cb", 0);
          c.term[4] = number(t.attr, "br", 0);
          c.term[5] = number(t.attr, "bb", 0);
          if (c.model)
            set.tca.push_back(c);
        }
        else if (model == "pa")
        {
          c.aperture = number(t.attr, "aperture", 0);
          c.distance = number(t.attr, "distance", 1000);
          c.term[0] = number(t.attr, "k1", 0);
          c.term[1] = number(t.attr, "k2", 0);
          c.term[2] = number(t.attr, "k3", 0);
          if (c.aperture > 0 && c.distance > 0)
            set.vig.push_back(c);
        }
      }
    }
  }

  // Every *.xml in `dir`. An unreadable folder gives an empty database.
  inline Database load(const std::string &dir)
  {
    Database db;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto &e : std::filesystem::directory_iterator(dir, ec))
      if (e.path().extension() == ".xml")
        files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto &f : files)
    {
      std::ifstream in(f, std::ios::binary);
      std::ostringstream ss;
      ss << in.rdbuf();
      addXml(db, ss.str());
    }
    return db;
  }

  inline const Camera *findCamera(const Database &db, const std::string &make,
                                  const std::string &model)
  {
    using detail::squash;
    const std::string mk = squash(make.substr(0, make.find(' '))), md = squash(model);
    if (md.empty())
      return nullptr;
    for (const Camera &c : db.cameras)
    {
      const std::string cm = squash(c.model), cmk = squash(c.maker);
      if (cmk.find(mk) == std::string::npos && mk.find(cmk) == std::string::npos)
        continue;
      if (cm == md || cm == mk + md || mk + cm == md)
        return &c;
    }
    return nullptr;
  }

  namespace detail
  {
    struct Name
    {
      std::vector<float> numbers;
      std::set<std::string> words;
    };
    // "E 18-55mm f/3.5-5.6 OSS" -> {18, 55, 3.5, 5.6} {e, oss}
    inline Name parseName(const std::string &text, const std::string &maker)
    {
      Name out;
      const std::string s = lower(text), mk = lower(maker.substr(0, maker.find(' ')));
      for (size_t i = 0; i < s.size();)
      {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t j = i;
        if (std::isdigit(c))
        {
          while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == '.'))
            ++j;
          out.numbers.push_back(std::strtof(s.substr(i, j - i).c_str(), nullptr));
        }
        else if (std::isalpha(c))
        {
          while (j < s.size() && std::isalpha(static_cast<unsigned char>(s[j])))
            ++j;
          const std::string w = s.substr(i, j - i);
          if (w != "mm" && w != "f" && w != mk)
            out.words.insert(w);
        }
        else
          ++j;
        i = j;
      }
      std::sort(out.numbers.begin(), out.numbers.end());
      return out;
    }
    inline bool fits(const Database &db, const Lens &lens, const Camera &cam)
    {
      if (!(lens.crop > 0) || cam.crop / lens.crop < 0.96f)
        return false;
      const auto extra = db.compat.find(cam.mount);
      return std::any_of(lens.mounts.begin(), lens.mounts.end(), [&](const std::string &m)
                         { return m == cam.mount || (extra != db.compat.end() && extra->second.count(m)); });
    }
  } // namespace detail

  // The lens that EXIF's LensModel names, among those that fit the camera. The focal lengths
  // and apertures in the name must agree exactly. A compact with one fixed lens needs no name.
  inline const Lens *findLens(const Database &db, const Camera &cam, const std::string &exifLens)
  {
    const detail::Name want = detail::parseName(exifLens, cam.maker);
    const Lens *best = nullptr;
    float bestScore = 0.0f;
    if (!want.numbers.empty())
      for (const Lens &l : db.lenses)
      {
        if (!detail::fits(db, l, cam))
          continue;
        detail::Name have = detail::parseName(l.model, l.maker);
        // "... I/II" is one entry for both generations.
        const bool either = have.words.count("i") && have.words.count("ii");
        if (either)
        {
          have.words.erase("i");
          have.words.erase("ii");
          if (want.words.count("ii"))
            have.words.insert("ii");
        }
        if (have.numbers != want.numbers)
          continue;
        size_t common = 0;
        bool generation = true; // "II" and "III" are different lenses
        for (const std::string &w : want.words)
          common += have.words.count(w);
        for (const char *roman : {"ii", "iii", "iv"})
          generation = generation && have.words.count(roman) == want.words.count(roman);
        const size_t all = have.words.size() + want.words.size() - common;
        const float score = all == 0 ? 1.0f : static_cast<float>(common) / static_cast<float>(all);
        if (generation && score >= 0.5f && score > bestScore)
        {
          best = &l;
          bestScore = score;
        }
      }
    if (best)
      return best;
    // Fixed-lens cameras have a mount of their own, named in lower case in the database.
    if (cam.mount.empty() || !std::islower(static_cast<unsigned char>(cam.mount[0])))
      return nullptr;
    const Lens *only = nullptr;
    for (const Lens &l : db.lenses)
      if (std::find(l.mounts.begin(), l.mounts.end(), cam.mount) != l.mounts.end())
      {
        if (only)
          return nullptr;
        only = &l;
      }
    return only;
  }

  // For choosing by hand: every lens that fits the camera (all of them when the camera is
  // unknown) and covers the focal length (0 = any), the closest name first.
  inline std::vector<const Lens *> candidates(const Database &db, const Camera *cam,
                                              const std::string &exifLens, float focal)
  {
    const detail::Name want = detail::parseName(exifLens, cam ? cam->maker : std::string());
    std::vector<std::pair<int, const Lens *>> found;
    for (const Lens &l : db.lenses)
    {
      if (cam && !detail::fits(db, l, *cam))
        continue;
      if (focal > 0 && (focal < l.minFocal - 0.5f || focal > l.maxFocal + 0.5f))
        continue;
      const detail::Name have = detail::parseName(l.model, l.maker);
      int score = 0;
      for (const float n : want.numbers)
        score += std::find(have.numbers.begin(), have.numbers.end(), n) != have.numbers.end() ? 3 : 0;
      for (const std::string &w : want.words)
        score += static_cast<int>(have.words.count(w));
      if (cam && detail::lower(l.maker) == detail::lower(cam->maker))
        ++score;
      found.emplace_back(score, &l);
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b)
              { return a.first != b.first ? a.first > b.first : a.second->model < b.second->model; });
    std::vector<const Lens *> out;
    for (const auto &f : found)
      out.push_back(f.second);
    return out;
  }

  namespace detail
  {
    // lensfun's Hermite spline; FLT_MAX marks a missing outer point.
    inline float spline(float y1, float y2, float y3, float y4, float t)
    {
      const float t2 = t * t, t3 = t2 * t;
      const float g2 = y1 == FLT_MAX ? y3 - y2 : (y3 - y1) * 0.5f;
      const float g3 = y4 == FLT_MAX ? y3 - y2 : (y4 - y2) * 0.5f;
      return (2 * t3 - 3 * t2 + 1) * y2 + (t3 - 2 * t2 + t) * g2 + (-2 * t3 + 3 * t2) * y3 +
             (t3 - t2) * g3;
    }
    // Distortion and TCA between focal lengths. Terms from `unscaled` on are interpolated
    // times the focal length (they fall off as 1/f).
    inline bool atFocal(const std::vector<Calib> &list, float focal, int unscaled, Calib &out)
    {
      std::vector<const Calib *> s;
      for (const Calib &c : list)
        if (s.empty() || c.model == s.front()->model)
          s.push_back(&c);
      if (s.empty())
        return false;
      std::sort(s.begin(), s.end(), [](const Calib *a, const Calib *b) { return a->focal < b->focal; });
      size_t hi = 0;
      while (hi < s.size() && s[hi]->focal < focal)
        ++hi;
      if (hi == s.size() || hi == 0 || s[hi]->focal == focal)
      {
        out = *s[std::min(hi, s.size() - 1)];
        return true;
      }
      const Calib *p0 = hi >= 2 ? s[hi - 2] : nullptr, *p1 = s[hi - 1], *p2 = s[hi],
                  *p3 = hi + 1 < s.size() ? s[hi + 1] : nullptr;
      const float t = (focal - p1->focal) / (p2->focal - p1->focal);
      out = *p1;
      out.focal = focal;
      out.realFocal = spline(p0 ? p0->realFocal : FLT_MAX, p1->realFocal, p2->realFocal,
                             p3 ? p3->realFocal : FLT_MAX, t);
      for (int i = 0; i < 6; ++i)
      {
        auto scaled = [&](const Calib *c)
        { return c ? c->term[i] * (i < unscaled ? 1.0f : c->focal) : FLT_MAX; };
        out.term[i] = spline(scaled(p0), scaled(p1), scaled(p2), scaled(p3), t) /
                      (i < unscaled ? 1.0f : focal);
      }
      return true;
    }
    // Vignetting depends on focal length, aperture and distance: inverse-distance weighting.
    inline bool vignettingAt(const std::vector<Calib> &list, float minF, float maxF, float focal,
                             float aperture, float distance, float out[3])
    {
      if (list.empty() || !(aperture > 0))
        return false;
      const float span = maxF - minF;
      float total = 0, sum[3] = {0, 0, 0}, nearest = FLT_MAX;
      for (const Calib &c : list)
      {
        const float df = span > 0 ? (c.focal - focal) / span : focal - c.focal;
        const float da = 4.0f / c.aperture - 4.0f / aperture;
        const float dd = 0.1f / c.distance - 0.1f / distance;
        const float dist = std::sqrt(df * df + da * da + dd * dd);
        if (dist < 0.0001f)
        {
          std::copy(c.term, c.term + 3, out);
          return true;
        }
        nearest = std::min(nearest, dist);
        const float w = 1.0f / std::pow(dist, 3.5f);
        for (int i = 0; i < 3; ++i)
          sum[i] += w * c.term[i];
        total += w;
      }
      if (nearest > 1.0f || !(total > 0))
        return false;
      for (int i = 0; i < 3; ++i)
        out[i] = sum[i] / total;
      return true;
    }
  } // namespace detail

  // The correction for `lens` on a camera with `crop`, at this focal length and aperture
  // (0 = unknown: no vignetting). False: nothing measured applies.
  inline bool makeProfile(const Lens &lens, float crop, float focal, float aperture,
                          LensProfile &out, float distance = 1000.0f)
  {
    if (!(focal > 0) || !(crop > 0))
      return false;
    // For each kind: the set measured on the closest sensor size that still covers ours.
    auto pick = [&](std::vector<Calib> CalibSet::*kind) -> const CalibSet *
    {
      const CalibSet *best = nullptr;
      float bestRatio = 1e6f;
      for (const CalibSet &s : lens.sets)
      {
        const float r = crop / s.crop;
        if (!(s.*kind).empty() && r >= 0.96f && r < bestRatio)
          best = &s, bestRatio = r;
      }
      return best;
    };
    const float diag35 = std::hypot(36.0f, 24.0f);
    LensProfile p;
    p.name = lens.maker + " " + lens.model;
    float realFocal = focal;
    Calib c;
    if (const CalibSet *s = pick(&CalibSet::dist); s && detail::atFocal(s->dist, focal, 0, c))
    {
      realFocal = c.realFocal;
      const float k = realFocal / (diag35 / s->crop / std::hypot(s->aspect, 1.0f) / 2.0f);
      p.dist = c.model;
      if (c.model == LensProfile::kPoly3)
      {
        const float d = 1 - c.term[0];
        p.d[0] = c.term[0] * k * k / (d * d * d);
      }
      else if (c.model == LensProfile::kPoly5)
      {
        p.d[0] = c.term[0] * k * k;
        p.d[1] = c.term[1] * k * k * k * k;
      }
      else
      {
        const float d = 1 - c.term[0] - c.term[1] - c.term[2];
        p.d[0] = c.term[0] * k * k * k / (d * d * d * d);
        p.d[1] = c.term[1] * k * k / (d * d * d);
        p.d[2] = c.term[2] * k / (d * d);
      }
    }
    if (const CalibSet *s = pick(&CalibSet::tca); s && detail::atFocal(s->tca, focal, 2, c))
    {
      const float k = realFocal / (diag35 / s->crop / std::hypot(s->aspect, 1.0f) / 2.0f);
      p.tca = c.model;
      std::copy(c.term, c.term + 6, p.t);
      p.t[2] *= k;
      p.t[3] *= k;
      p.t[4] *= k * k;
      p.t[5] *= k * k;
    }
    if (const CalibSet *s = pick(&CalibSet::vig))
    {
      float v[3];
      if (detail::vignettingAt(s->vig, lens.minFocal, lens.maxFocal, focal, aperture,
                               distance, v))
      {
        const float k = realFocal / (diag35 / s->crop / 2.0f);
        p.vignette = true;
        p.v[0] = v[0] * k * k;
        p.v[1] = v[1] * k * k * k * k;
        p.v[2] = v[2] * k * k * k * k * k * k;
      }
    }
    if (p.dist == LensProfile::kNoDist && p.tca == LensProfile::kNoTca && !p.vignette)
      return false;
    p.unit = diag35 / crop / realFocal;
    out = std::move(p);
    return true;
  }
} // namespace lensdb
