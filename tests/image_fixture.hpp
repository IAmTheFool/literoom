// tests/image_fixture.hpp - small helpers shared by the worker-job cases
// (decode_job, render_job, geometry_job, segment_job, sync_job).
//
// Lives in tests/, NOT tests/cases/, so CMake's "every cases/*.inc must be
// #included" check does not apply to it. Include it from a case file AFTER
// literoom_test.cpp has defined LITEUI_IMPLEMENTATION and pulled in Catch2.
//
//   * makePng()    - a tiny RGB PNG built in memory (8 or 16 bits per sample,
//                    "stored" deflate blocks, so no compressor is needed);
//   * TempFile     - writes bytes to a unique temp file, deletes it afterwards;
//   * openPng()    - runs the real decode job on such a PNG and hands back a
//                    CanvasImage (+ the 16-bit twin for a 16-bit file);
//   * Latch, grace - the same tiny sync helpers latest_worker.inc uses.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/core/image16.hpp"
#include "liteui.hpp"
#include "engine/workers/decode_job.hpp"

namespace fixture
{
using Bytes = std::vector<unsigned char>;

// ------------------------------------------------------------ tiny PNG writer
inline uint32_t pngCrc32(const unsigned char *d, size_t n)
{
  uint32_t c = 0xFFFFFFFFu;
  for (size_t i = 0; i < n; ++i)
  {
    c ^= d[i];
    for (int k = 0; k < 8; ++k)
      c = (c & 1u) ? (c >> 1) ^ 0xEDB88320u : (c >> 1);
  }
  return ~c;
}

inline uint32_t pngAdler32(const Bytes &d)
{
  uint32_t a = 1, b = 0;
  for (unsigned char x : d)
  {
    a = (a + x) % 65521u;
    b = (b + a) % 65521u;
  }
  return (b << 16) | a;
}

inline void put32(Bytes &v, uint32_t x)
{
  for (int s = 24; s >= 0; s -= 8)
    v.push_back(static_cast<unsigned char>((x >> s) & 0xFF));
}

inline void putChunk(Bytes &out, const char (&type)[5], const Bytes &data)
{
  put32(out, static_cast<uint32_t>(data.size()));
  Bytes body(type, type + 4);
  body.insert(body.end(), data.begin(), data.end());
  out.insert(out.end(), body.begin(), body.end());
  put32(out, pngCrc32(body.data(), body.size()));
}

// An RGB PNG, `depth` = 8 or 16 bits per sample. `flat` = one uniform colour
// (what a wand-style segmenter grows over completely); otherwise a gradient.
inline Bytes makePng(uint32_t w, uint32_t h, int depth, bool flat = false)
{
  Bytes raw;
  raw.reserve(static_cast<size_t>(h) * (1 + static_cast<size_t>(w) * 3 * (depth / 8)));
  for (uint32_t y = 0; y < h; ++y)
  {
    raw.push_back(0); // filter: none
    for (uint32_t x = 0; x < w; ++x)
      for (int c = 0; c < 3; ++c)
      {
        const auto v = static_cast<unsigned char>(flat ? (100 + c * 50) : ((x * 31 + y * 17 + c * 50) & 0xFF));
        raw.push_back(v);
        if (depth == 16)
          raw.push_back(flat ? v : static_cast<unsigned char>(x)); // low byte
      }
  }

  // zlib stream of stored blocks (max 65535 bytes each)
  Bytes z{0x78, 0x01};
  for (size_t off = 0; off < raw.size();)
  {
    const size_t n = (std::min<size_t>)(65535, raw.size() - off);
    const bool last = off + n == raw.size();
    const auto len = static_cast<uint16_t>(n);
    z.push_back(last ? 1 : 0);
    z.push_back(static_cast<unsigned char>(len & 0xFF));
    z.push_back(static_cast<unsigned char>(len >> 8));
    z.push_back(static_cast<unsigned char>(~len & 0xFF));
    z.push_back(static_cast<unsigned char>((~len >> 8) & 0xFF));
    z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(off),
             raw.begin() + static_cast<std::ptrdiff_t>(off + n));
    off += n;
  }
  put32(z, pngAdler32(raw));

  Bytes ihdr;
  put32(ihdr, w);
  put32(ihdr, h);
  ihdr.insert(ihdr.end(), {static_cast<unsigned char>(depth), 2, 0, 0, 0}); // RGB, no interlace

  Bytes png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  putChunk(png, "IHDR", ihdr);
  putChunk(png, "IDAT", z);
  putChunk(png, "IEND", {});
  return png;
}

// ------------------------------------------------------------ temp files
inline std::filesystem::path uniquePath(const char *ext)
{
  static std::atomic<unsigned> n{0};
  std::random_device rd;
  return std::filesystem::temp_directory_path() /
         ("literoom_test_" + std::to_string(rd()) + "_" + std::to_string(n++) + ext);
}

// Writes `bytes` to a unique temp file; removes it again on destruction.
class TempFile
{
public:
  TempFile(const Bytes &bytes, const char *ext) : path_(uniquePath(ext))
  {
    std::ofstream f(path_, std::ios::binary);
    f.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  }
  ~TempFile()
  {
    std::error_code ec;
    std::filesystem::remove(path_, ec);
  }
  TempFile(const TempFile &) = delete;
  TempFile &operator=(const TempFile &) = delete;
  const std::filesystem::path &path() const { return path_; }
  std::string str() const { return path_.string(); }

private:
  std::filesystem::path path_;
};

// A path that is guaranteed not to exist.
inline std::string missingPath() { return uniquePath(".png").string(); }

// ------------------------------------------------------------ real pictures
struct Opened
{
  std::shared_ptr<CanvasImage> image;
  std::shared_ptr<Image16> wide; // non-null only for depth == 16
};

// Decodes a generated PNG with the real decode job.
inline Opened openPng(uint32_t w, uint32_t h, int depth = 8, bool flat = false)
{
  TempFile f(makePng(w, h, depth, flat), ".png");
  auto r = runDecodeJob(DecodeJob{f.str()}, WorkerCancel{});
  REQUIRE(r.has_value());
  REQUIRE(r->image.has_value());
  Opened o;
  o.image = std::make_shared<CanvasImage>(std::move(*r->image));
  o.wide = std::move(r->wide);
  return o;
}

// ------------------------------------------------------------ sync helpers
// Counts events; waitFor(n) blocks until at least n have happened.
class Latch
{
public:
  void signal()
  {
    {
      std::lock_guard lk(m_);
      ++n_;
    }
    cv_.notify_all();
  }
  bool waitFor(int n, std::chrono::milliseconds t = std::chrono::milliseconds(5000))
  {
    std::unique_lock lk(m_);
    return cv_.wait_for(lk, t, [&] { return n_ >= n; });
  }
  int count()
  {
    std::lock_guard lk(m_);
    return n_;
  }

private:
  std::mutex m_;
  std::condition_variable cv_;
  int n_ = 0;
};

// Lets a NEGATIVE check bite (see latest_worker.inc): too short can only hide a
// bug, never fail a correct worker.
inline void grace(std::chrono::milliseconds d = std::chrono::milliseconds(100)) { std::this_thread::sleep_for(d); }

} // namespace fixture
