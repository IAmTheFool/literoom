// camera_profile.hpp - a camera's starting look (plan.md Phase 1 step 6): the BASE CURVE.
//
// The camera matrix (what the sensor's colors mean) comes from every RAW file already. What a file
// cannot tell us is the camera's *look*: how its own JPEGs turn scene light into display brightness
// (a gentle toe, a little contrast, a long shoulder). A profile stores that as a monotone curve:
//
//   knots of (stops from middle gray, display-linear output)   e.g. {0, 0.18} = gray stays gray
//
// Profiles are small JSON files. They are looked up by camera make and model in
//   $LITEROOM_PROFILES, else <config folder>/profiles/*.json
// and made with tools/profile_fit (which fits the curve from your own RAW + its embedded JPEG).
// With no profile for a camera nothing changes: the default curve of pv2_tone.hpp is used.
// Not wired to the UI yet: a profile applies automatically; choosing one by hand is a later step.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "engine/io/app_settings.hpp" // appConfigDir
#include "engine/io/minijson.hpp"

namespace camprofile
{
  struct Knot
  {
    double stops; // log2(scene luminance / 0.18)
    double out;   // display-linear brightness, 0..1.5
  };

  struct Profile
  {
    std::string name = "Generic";
    std::string make, model;        // empty model = every model of that make
    double baselineExposure = 0.0;  // stops added to Exposure; used only when the file has no DNG BaselineExposure
    std::vector<Knot> curve;        // empty = this profile has no curve (the default one is used)
  };

  inline constexpr size_t kMaxKnots = 64;

  // "Canon " + "Canon EOS R" and "CANON EOS R" are the same camera: lower case, single spaces,
  // the make's own name dropped from the front of the model.
  inline std::string normalized(std::string s)
  {
    std::string out;
    bool space = true;
    for (char c : s)
    {
      if (std::isspace(static_cast<unsigned char>(c)))
      {
        if (!space)
          out += ' ';
        space = true;
      }
      else
      {
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        space = false;
      }
    }
    while (!out.empty() && out.back() == ' ')
      out.pop_back();
    return out;
  }
  inline std::string modelKey(const std::string &make, const std::string &model)
  {
    const std::string mk = normalized(make);
    std::string m = normalized(model);
    if (!mk.empty() && m.rfind(mk + " ", 0) == 0)
      m.erase(0, mk.size() + 1);
    return m;
  }

  // Knots must rise in stops, never go down in output, and stay in a sane range.
  inline bool valid(const Profile &p, std::string *why = nullptr)
  {
    const auto bad = [&](const char *m)
    {
      if (why)
        *why = m;
      return false;
    };
    if (p.curve.size() == 1 || p.curve.size() > kMaxKnots)
      return bad("a curve needs between 2 and 64 knots");
    for (size_t i = 0; i < p.curve.size(); ++i)
    {
      const Knot &k = p.curve[i];
      if (!std::isfinite(k.stops) || !std::isfinite(k.out) || k.stops < -20 || k.stops > 10 || k.out < 0 || k.out > 1.5)
        return bad("a knot is out of range");
      if (i && (k.stops <= p.curve[i - 1].stops || k.out < p.curve[i - 1].out))
        return bad("knots must rise in stops and never go down in output");
    }
    if (!std::isfinite(p.baselineExposure) || std::fabs(p.baselineExposure) > 3)
      return bad("baselineExposure must be within +-3 stops");
    return true;
  }

  inline mj::Json toJson(const Profile &p)
  {
    mj::Json root = mj::Json::object();
    root.set("name", mj::Json::str(p.name));
    root.set("make", mj::Json::str(p.make));
    root.set("model", mj::Json::str(p.model));
    root.set("baselineExposure", mj::Json::num(p.baselineExposure));
    mj::Json curve = mj::Json::array();
    for (const Knot &k : p.curve)
    {
      mj::Json pair = mj::Json::array();
      pair.push(mj::Json::num(std::round(k.stops * 1000.0) / 1000.0));
      pair.push(mj::Json::num(std::round(k.out * 100000.0) / 100000.0));
      curve.push(std::move(pair));
    }
    root.set("curve", std::move(curve));
    return root;
  }

  inline bool fromJson(const mj::Json &root, Profile *out, std::string *why)
  {
    if (!root.isObject())
    {
      if (why)
        *why = "not a JSON object";
      return false;
    }
    Profile p;
    if (const mj::Json *v = root.find("name"); v && v->isString())
      p.name = v->asStr();
    if (const mj::Json *v = root.find("make"); v && v->isString())
      p.make = v->asStr();
    if (const mj::Json *v = root.find("model"); v && v->isString())
      p.model = v->asStr();
    p.baselineExposure = root.get("baselineExposure").asNum(0.0);
    if (const mj::Json *c = root.find("curve"); c && c->isArray())
      for (const mj::Json &k : c->items())
      {
        if (!k.isArray() || k.items().size() != 2 || !k.at(0).isNumber() || !k.at(1).isNumber())
        {
          if (why)
            *why = "a knot must be [stops, output]";
          return false;
        }
        p.curve.push_back({k.at(0).asNum(0), k.at(1).asNum(0)});
      }
    if (p.make.empty())
    {
      if (why)
        *why = "no camera make";
      return false;
    }
    if (!valid(p, why))
      return false;
    *out = std::move(p);
    return true;
  }

  // All profiles found in one folder. Files that are not profiles are skipped (and named in `skipped`).
  inline std::vector<Profile> loadDirectory(const std::string &dir, std::vector<std::string> *skipped = nullptr)
  {
    std::vector<Profile> out;
    std::error_code ec;
    std::vector<std::filesystem::path> files;
    for (const auto &e : std::filesystem::directory_iterator(dir, ec))
      if (e.is_regular_file(ec) && e.path().extension() == ".json")
        files.push_back(e.path());
    std::sort(files.begin(), files.end());
    for (const auto &f : files)
    {
      std::ifstream in(f, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(in)), {});
      mj::Json root;
      std::string why;
      Profile p;
      if (text.size() < (1u << 20) && mj::Json::parse(text, &root, &why) && fromJson(root, &p, &why))
        out.push_back(std::move(p));
      else if (skipped)
        skipped->push_back(f.filename().string() + ": " + why);
    }
    return out;
  }

  // The profiles this run knows. Found on first use; reload() re-reads (tests, a future "refresh" button).
  class Registry
  {
  public:
    static Registry &get()
    {
      static Registry r;
      return r;
    }
    // The profile for a camera: its exact model, else a profile for the whole make, else nullptr.
    std::shared_ptr<const Profile> find(const std::string &make, const std::string &model)
    {
      std::lock_guard<std::mutex> lock(m_);
      ensureLoaded();
      const std::string mk = normalized(make), md = modelKey(make, model);
      std::shared_ptr<const Profile> makeOnly;
      for (const auto &p : list_)
      {
        if (normalized(p->make) != mk)
          continue;
        if (!p->model.empty() && modelKey(p->make, p->model) == md)
          return p;
        if (p->model.empty() && !makeOnly)
          makeOnly = p;
      }
      return makeOnly;
    }
    void reload(const std::string &dir)
    {
      std::lock_guard<std::mutex> lock(m_);
      load(dir);
    }

  private:
    void ensureLoaded()
    {
      if (loaded_)
        return;
      std::string dir;
      if (const char *e = std::getenv("LITEROOM_PROFILES"); e && *e)
        dir = e;
      else if (const std::string cfg = appConfigDir(); !cfg.empty())
        dir = cfg + (cfg.find('\\') != std::string::npos ? "\\profiles" : "/profiles");
      load(dir);
    }
    void load(const std::string &dir)
    {
      list_.clear();
      if (!dir.empty())
        for (Profile &p : loadDirectory(dir))
          list_.push_back(std::make_shared<const Profile>(std::move(p)));
      loaded_ = true;
    }
    std::mutex m_;
    bool loaded_ = false;
    std::vector<std::shared_ptr<const Profile>> list_;
  };
} // namespace camprofile
