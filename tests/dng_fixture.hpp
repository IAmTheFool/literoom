// dng_fixture.hpp - writes tiny RGGB DNG files for tests (no camera files needed).
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace raw_test {
// A 64x48 RGGB mosaic DNG, every R/G/B site holding one value each. Black 512, white 16383.
inline void writeDng(const std::filesystem::path &path, uint16_t r, uint16_t g, uint16_t b,
                     int orientation = 1, uint32_t W = 64, uint32_t H = 48,
                     bool darkCorner = false) { // the top-left quarter at a quarter of the light
  struct Tag { uint16_t id, type; uint32_t count; std::vector<uint8_t> data; };
  const auto le = [](std::vector<uint8_t> &v, uint32_t x, int n) {
    for (int i = 0; i < n; ++i)
      v.push_back(static_cast<uint8_t>(x >> (8 * i)));
  };
  const auto num = [&](uint16_t id, uint16_t type, std::initializer_list<uint32_t> xs) {
    Tag t{id, type, static_cast<uint32_t>(xs.size()), {}};
    for (uint32_t x : xs)
      le(t.data, x, type == 1 ? 1 : type == 3 ? 2 : 4);
    return t;
  };
  const auto rat = [&](uint16_t id, uint16_t type, std::initializer_list<int> numerators) {
    Tag t{id, type, static_cast<uint32_t>(numerators.size()), {}};
    for (int n : numerators) { le(t.data, static_cast<uint32_t>(n), 4); le(t.data, 10000, 4); }
    return t;
  };
  Tag name{50708, 2, 9, {'T', 'e', 's', 't', ' ', 'C', 'a', 'm', 0}};
  std::vector<Tag> tags = {
      num(254, 4, {0}), num(256, 4, {W}), num(257, 4, {H}), num(258, 3, {16}), num(259, 3, {1}),
      num(262, 3, {32803}), num(273, 4, {0}), num(274, 3, {static_cast<uint32_t>(orientation)}),
      num(277, 3, {1}), num(278, 4, {H}), num(279, 4, {W * H * 2}), num(33421, 3, {2, 2}),
      num(33422, 1, {0, 1, 1, 2}), num(50706, 1, {1, 4, 0, 0}), name, num(50714, 3, {512}),
      num(50717, 4, {16383}), rat(50721, 10, {10000, 0, 0, 0, 10000, 0, 0, 0, 10000}),
      rat(50728, 5, {5000, 10000, 8000}), num(50778, 3, {21})};
  uint32_t dataAt = 8 + 2 + static_cast<uint32_t>(tags.size()) * 12 + 4;
  uint32_t stripAt = dataAt;
  for (const Tag &t : tags)
    if (t.data.size() > 4)
      stripAt += static_cast<uint32_t>(t.data.size() + 1) & ~1u;
  std::vector<uint8_t> head{'I', 'I', 42, 0, 8, 0, 0, 0}, extra;
  le(head, static_cast<uint32_t>(tags.size()), 2);
  for (Tag &t : tags) {
    if (t.id == 273) { t.data.clear(); le(t.data, stripAt, 4); }
    le(head, t.id, 2); le(head, t.type, 2); le(head, t.count, 4);
    if (t.data.size() <= 4) {
      auto d = t.data;
      d.resize(4);
      head.insert(head.end(), d.begin(), d.end());
    } else {
      le(head, dataAt + static_cast<uint32_t>(extra.size()), 4);
      extra.insert(extra.end(), t.data.begin(), t.data.end());
      if (extra.size() & 1) extra.push_back(0);
    }
  }
  le(head, 0, 4);
  head.insert(head.end(), extra.begin(), extra.end());
  for (uint32_t y = 0; y < H; ++y)
    for (uint32_t x = 0; x < W; ++x) {
      uint32_t v = (y & 1) == 0 ? ((x & 1) == 0 ? r : g) : ((x & 1) == 0 ? g : b);
      if (darkCorner && x < W / 2 && y < H / 2)
        v = 512 + (v - 512) / 4;
      le(head, v, 2);
    }
  std::ofstream(path, std::ios::binary)
      .write(reinterpret_cast<const char *>(head.data()), static_cast<std::streamsize>(head.size()));
}

struct Temp {
  std::filesystem::path path;
  // The file and anything the app saved beside it (saved edits, their .bak): removed before the test
  // too, so a crashed earlier run can't leak its edits into this one.
  static void wipe(const std::filesystem::path &p) {
    std::error_code ec;
    const std::string stem = p.filename().string();
    for (const auto &entry : std::filesystem::directory_iterator(p.parent_path(), ec))
      if (entry.path().filename().string().rfind(stem, 0) == 0)
        std::filesystem::remove(entry.path(), ec);
  }
  explicit Temp(const char *name) : path(std::filesystem::temp_directory_path() / name) { wipe(path); }
  ~Temp() { wipe(path); }
  std::string str() const { const auto u = path.u8string(); return {u.begin(), u.end()}; }
};
} // namespace raw_test
