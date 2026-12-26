// cases/retouch_raw.inc - lens correction and clone / heal on a RAW's linear picture.

namespace
{
  // Linear 100x100: 0.1 gray, a dot of 2.0 (above white) at (25, 50), the right half 0.4.
  std::shared_ptr<Pv2Source> rawSample()
  {
    auto img = std::make_shared<ImageHalf>(100, 100);
    for (int y = 0; y < 100; ++y)
      for (int x = 0; x < 100; ++x)
      {
        const bool dot = x >= 22 && x < 28 && y >= 47 && y < 53;
        const float v = dot ? 2.0f : (x < 50 ? 0.1f : 0.4f);
        const size_t i = (static_cast<size_t>(y) * 100 + x) * 4;
        for (size_t c = 0; c < 3; ++c)
          img->pixels[i + c] = toHalf(v);
        img->pixels[i + 3] = toHalf(1.0f);
      }
    auto s = std::make_shared<Pv2Source>();
    s->full = img;
    return s;
  }
  float at(const Pv2Source &s, int x, int y)
  {
    return toFloat(s.full->pixels[(static_cast<size_t>(y) * 100 + x) * 4]);
  }
}

TEST_CASE("retouch_raw: nothing to do keeps the source", "[retouch_raw]")
{
  const auto raw = rawSample();
  CHECK(retouchPv2(raw, {}, {}) == raw);
}

TEST_CASE("retouch_raw: clone and heal work on linear data and leave the decode alone", "[retouch_raw]")
{
  const auto raw = rawSample();
  CloneSpot s{0.25f, 0.5f, 0.75f, 0.5f, 0.1f, 0.2f, 1.0f};
  const auto cloned = retouchPv2(raw, {}, {s});
  CHECK(std::fabs(at(*cloned, 25, 50) - 0.4f) < 0.002f);
  CHECK(std::fabs(at(*cloned, 75, 50) - 0.4f) < 0.002f);
  CHECK(at(*raw, 25, 50) == 2.0f);
  s.heal = true;
  const auto healed = retouchPv2(raw, {}, {s});
  CHECK(std::fabs(at(*healed, 25, 50) - 0.1f) < 0.01f);
}

TEST_CASE("retouch_raw: lens correction, cached across spot edits", "[retouch_raw]")
{
  const auto raw = rawSample();
  LensFix f;
  f.vignetting = 100;
  RawRetouch cache;
  const auto out = retouchPv2(raw, f, {}, &cache);
  CHECK(at(*out, 0, 0) > 0.2f); // corner brightened
  CHECK(std::fabs(at(*out, 50, 50) - 0.4f) < 0.01f);
  CHECK(out->full == cache.lensed);
  const auto again = retouchPv2(raw, f, {CloneSpot{}}, &cache);
  CHECK(cache.lensed == out->full);
}
