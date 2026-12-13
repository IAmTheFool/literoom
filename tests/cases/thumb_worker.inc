// cases/thumb_worker.inc - included from literoom_test.cpp (no #define LITEUI_IMPLEMENTATION,
// no main, no check.hpp). Helpers live in namespace thumb_worker_cases so they cannot collide
// with other cases; the TEST_CASEs are in it too. Cases that start threads carry the [threaded] tag.
//
// Real files in a temp folder, made with liteui's encoders (cases/encode_helpers.hpp),
// decoded by the real decoder. Every wait has a timeout so a broken worker fails
// instead of hanging; Catch2 assertions are not thread-safe, so assertions only
// run on the main thread.

#include "engine/io/exif.hpp"
#include "engine/io/image_meta.hpp" // exifOrientationOf (the reader the app hands to ThumbWorker)
#include "engine/io/photo_meta.hpp"   // PhotoMeta, PhotoFlag
#include "engine/io/sidecar.hpp"      // sidecarFileOf, sidecarFileText, SidecarEdits
#include "engine/io/virtual_copy.hpp" // vcPath
#include "encode_helpers.hpp"
#include "engine/workers/thumb_worker.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace thumb_worker_cases
{
using namespace std::chrono_literals;
static constexpr auto kWait = 10s;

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
  bool waitFor(int n)
  {
    std::unique_lock lk(m_);
    return cv_.wait_for(lk, kWait, [&] { return n_ >= n; });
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

class Gate
{
public:
  void open()
  {
    {
      std::lock_guard lk(m_);
      open_ = true;
    }
    cv_.notify_all();
  }
  bool wait()
  {
    std::unique_lock lk(m_);
    return cv_.wait_for(lk, kWait, [&] { return open_; });
  }

private:
  std::mutex m_;
  std::condition_variable cv_;
  bool open_ = false;
};

// A scratch folder that removes itself.
struct TempDir
{
  std::filesystem::path dir;
  TempDir()
  {
    static int n = 0;
    dir = std::filesystem::temp_directory_path() /
          ("literoom_thumb_test_" +
           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
           "_" + std::to_string(n++));
    std::filesystem::create_directories(dir);
  }
  ~TempDir()
  {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::string path(const std::string &name) const { return u8ToString(dir / fsPath(name)); }
};

static CanvasImage makeImage(int w, int h)
{
  CanvasImage img(w, h);
  img.pixels.resize(static_cast<size_t>(w) * h * 4);
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x)
    {
      uint8_t *p = &img.pixels[(static_cast<size_t>(y) * w + x) * 4];
      p[0] = static_cast<uint8_t>(x * 255 / std::max(1, w - 1));
      p[1] = static_cast<uint8_t>(y * 255 / std::max(1, h - 1));
      p[2] = 90;
      p[3] = 255;
    }
  return img;
}

static bool writePng(const std::string &path, int w, int h)
{
  std::string err;
  return encode_helpers::writePng8(path, makeImage(w, h), &err);
}

// A JPEG of w x h; `orientation` > 0 adds an EXIF block with that orientation.
static bool writeJpeg(const std::string &path, int w, int h, int orientation)
{
  std::vector<uint8_t> jpeg;
  std::string err;
  if (!encode_helpers::jpegBytes(makeImage(w, h), 90, &jpeg, &err) || jpeg.size() < 2)
    return false;
  if (orientation > 0)
  {
    // APP1 "Exif" segment, big-endian TIFF, one IFD0 entry: Orientation (0x0112).
    const uint8_t o = static_cast<uint8_t>(orientation);
    const std::vector<uint8_t> app1 = {
        0xFF, 0xE1, 0x00, 0x22,                         // marker, length 34
        'E', 'x', 'i', 'f', 0, 0,                       //
        'M', 'M', 0x00, 0x2A, 0, 0, 0, 8,               // TIFF header, IFD0 at 8
        0x00, 0x01,                                     // one entry
        0x01, 0x12, 0x00, 0x03, 0, 0, 0, 1, 0x00, o, 0, 0, // Orientation, SHORT, 1
        0, 0, 0, 0};                                    // no next IFD
    jpeg.insert(jpeg.begin() + 2, app1.begin(), app1.end());
  }
  std::ofstream f(fsPath(path), std::ios::binary);
  f.write(reinterpret_cast<const char *>(jpeg.data()), static_cast<std::streamsize>(jpeg.size()));
  return static_cast<bool>(f);
}

// The app's own EXIF reader isn't reachable from this test; this does the same
// job from exif.hpp (the file's first 256 KB hold every header).
static Orient orientFromExif(const std::string &path)
{
  std::ifstream f(fsPath(path), std::ios::binary);
  std::vector<uint8_t> head(256 * 1024);
  f.read(reinterpret_cast<char *>(head.data()), static_cast<std::streamsize>(head.size()));
  head.resize(static_cast<size_t>(f.gcount()));
  exif::JpegMeta m;
  Orient o;
  if (exif::readJpegMeta(head.data(), head.size(), &m))
  {
    const exif::Transform t = exif::orientationToTransform(m.orientation);
    o.rot = t.rot;
    o.flip = t.flip;
  }
  return o;
}

// Red and green of one pixel (makeImage's red grows with x, its green with y).
static void rg(const CanvasImage &im, int x, int y, int *r, int *g)
{
  const uint8_t *p = &im.pixels[(static_cast<size_t>(y) * im.width + x) * 4];
  *r = p[0];
  *g = p[1];
}

// ------------------------------------------------------------------ makeThumb
TEST_CASE("thumb_worker: makeThumb", "[thumb_worker]")
{
  CHECK(makeThumb(CanvasImage()) == nullptr); // empty picture
  {
    CanvasImage shortBuf(10, 10);
    shortBuf.pixels.assign(10 * 10 * 4 - 1, 0); // one byte too few
    CHECK(makeThumb(shortBuf) == nullptr);
  }
  struct Case { int w, h, ew, eh; };
  const Case cases[] = {{200, 100, 96, 48},  // fit width
                        {100, 200, 36, 72},  // fit height
                        {192, 144, 96, 72},  // exact 2:1 reduction
                        {96, 72, 96, 72},    // already the size
                        {50, 40, 50, 40},    // never enlarged
                        {1, 1, 1, 1},
                        {4000, 10, 96, 1},   // never below 1 px
                        {10, 4000, 1, 72},   // ...in either direction
                        {97, 73, 96, 72},    // just over: uneven block sizes, edge blocks stay inside
                        {150, 100, 96, 64}}; // 1.56:1, blocks of 1 or 2 pixels
  for (const Case &c : cases)
  {
    auto t = makeThumb(makeImage(c.w, c.h));
    CHECK(t != nullptr);
    if (t)
    {
      CHECK(t->width == c.ew);
      CHECK(t->height == c.eh);
      CHECK((t->width <= kFilmThumbW && t->height <= kFilmThumbH));
    }
  }
  { // a flat colour stays that colour
    CanvasImage flat(200, 100);
    flat.pixels.resize(200 * 100 * 4);
    for (size_t i = 0; i < flat.pixels.size(); i += 4)
    {
      flat.pixels[i] = 10;
      flat.pixels[i + 1] = 20;
      flat.pixels[i + 2] = 30;
      flat.pixels[i + 3] = 255;
    }
    auto t = makeThumb(flat);
    CHECK(t != nullptr);
    if (t)
      for (size_t i = 0; i < t->pixels.size(); i += 4)
        if (t->pixels[i] != 10 || t->pixels[i + 1] != 20 || t->pixels[i + 2] != 30 || t->pixels[i + 3] != 255)
        {
          CHECK(false);
          break;
        }
  }
  { // 192x144 -> 96x72: every 2x2 block is averaged ((0 + 100 + 200 + 100) / 4)
    CanvasImage src(192, 144);
    src.pixels.assign(192 * 144 * 4, 255);
    const uint8_t v[4] = {0, 100, 200, 100};
    for (int y = 0; y < 144; ++y)
      for (int x = 0; x < 192; ++x)
        src.pixels[(static_cast<size_t>(y) * 192 + x) * 4] = v[(y & 1) * 2 + (x & 1)];
    auto t = makeThumb(src);
    CHECK((t != nullptr && t->width == 96 && t->height == 72));
    if (t)
      for (int y = 0; y < 72; ++y)
        for (int x = 0; x < 96; ++x)
          if (t->pixels[(static_cast<size_t>(y) * 96 + x) * 4] != 100)
          {
            CHECK(false);
            return;
          }
  }
}

TEST_CASE("thumb_worker: boxAverageRounds", "[thumb_worker]")
{ // each 2x2 block holds {0, 1, 1, 1}: the mean 0.75 rounds to 1 (not down to 0)
  CanvasImage src(192, 144);
  src.pixels.assign(192 * 144 * 4, 255);
  for (int y = 0; y < 144; ++y)
    for (int x = 0; x < 192; ++x)
      src.pixels[(static_cast<size_t>(y) * 192 + x) * 4] = (x & 1) == 0 && (y & 1) == 0 ? 0 : 1;
  auto t = makeThumb(src);
  CHECK((t != nullptr && t->width == 96 && t->height == 72));
  if (t)
    CHECK((t->pixels[0] == 1 && t->pixels[(72 * 96 - 1) * 4] == 1));
}

// ---------------------------------------------------- queue, drain, replacement
TEST_CASE("thumb_worker: drainAndOrder", "[thumb_worker][threaded]")
{
  TempDir td;
  std::vector<std::string> paths;
  for (int i = 0; i < 4; ++i)
  {
    paths.push_back(td.path("p" + std::to_string(i) + ".png"));
    CHECK(writePng(paths.back(), 40 + i * 10, 30));
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  CHECK(w.collect().empty()); // nothing yet, before the thread even exists
  w.setQueue(paths);
  CHECK(notified.waitFor(4)); // notify comes after the result is parked
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 4);
  for (size_t i = 0; i < got.size() && i < paths.size(); ++i)
  {
    CHECK(got[i].path == paths[i]); // FIFO
    CHECK(got[i].thumb != nullptr);
    CHECK(!got[i].edited);
  }
  CHECK(w.collect().empty()); // drained: handed out once
}

TEST_CASE("thumb_worker: queueReplacement", "[thumb_worker][threaded]")
{
  TempDir td;
  std::vector<std::string> first;
  for (int i = 0; i < 6; ++i)
  {
    first.push_back(td.path("a" + std::to_string(i) + ".png"));
    CHECK(writePng(first.back(), 32, 32));
  }
  const std::string z = td.path("z.png");
  CHECK(writePng(z, 32, 32));

  Latch inNotify, notified;
  Gate release;
  std::atomic<int> calls{0};
  std::atomic<bool> timedOut{false};
  ThumbWorker w(orientFromExif);
  w.setNotify([&]
              {
                if (calls++ == 0)
                {
                  inNotify.signal();
                  // Hold the worker right after its first result. The test thread
                  // calls setQueue() meanwhile, which needs the worker's lock: if
                  // notify ran under that lock this wait would time out.
                  if (!release.wait())
                    timedOut = true;
                }
                notified.signal(); });
  w.setQueue(first);
  CHECK(inNotify.waitFor(1)); // a0 is done; a1..a5 are still queued
  w.setQueue({z});            // replaces them
  release.open();
  CHECK(notified.waitFor(2));
  w.shutdown();               // joins: the worker is idle
  auto got = w.collect();
  CHECK(got.size() == 2);
  if (got.size() == 2)
  {
    CHECK(got[0].path == first[0]); // the one in flight finished
    CHECK(got[1].path == z);        // the rest of the old queue was dropped
  }
  CHECK(notified.count() == 2);
  CHECK(!timedOut);
}

// ----------------------------------------------------------- per-file results
TEST_CASE("thumb_worker: failedDecode", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string bad = td.path("bad.png"), missing = td.path("missing.png"),
                    good = td.path("good.png");
  {
    std::ofstream f(fsPath(bad), std::ios::binary);
    f << "this is not a picture";
  }
  CHECK(writePng(good, 30, 20));
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({bad, missing, good});
  CHECK(notified.waitFor(3));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 3);
  if (got.size() == 3)
  {
    CHECK((got[0].path == bad && got[0].thumb == nullptr));
    CHECK((got[1].path == missing && got[1].thumb == nullptr));
    CHECK((got[2].path == good && got[2].thumb != nullptr)); // a failure doesn't stop the queue
    CHECK((!got[0].edited && !got[1].edited && !got[2].edited));
  }
}

TEST_CASE("thumb_worker: editedFlag", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string withEdits = td.path("a.png"), plain = td.path("b.png");
  CHECK(writePng(withEdits, 30, 20));
  CHECK(writePng(plain, 30, 20));
  {
    std::ofstream f(fsPath(sidecarFileOf(withEdits)), std::ios::binary);
    f << "{}";
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({withEdits, plain});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 2);
  if (got.size() == 2)
  {
    CHECK((got[0].path == withEdits && got[0].edited && got[0].thumb));
    CHECK((got[1].path == plain && !got[1].edited && got[1].thumb));
  }
}

// ----------------------------------------------------- rating, flag, color label
static void writeSidecar(const std::string &image, const SidecarEdits &e, const PhotoMeta &m)
{
  const std::string text = sidecarFileText(baseName(image), 30, 20, sidecarEditsToJson(e), m);
  std::ofstream f(fsPath(sidecarFileOf(image)), std::ios::binary);
  f << text;
}

TEST_CASE("thumb_worker: metaAndRealEdits", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string rated = td.path("rated.png"),    // only a rating: no real edits
      both = td.path("both.png"),                    // edits and a rating
      plain = td.path("plain.png"),                  // no sidecar
      broken = td.path("broken.png"),                // not JSON
      oldFile = td.path("old.png");                  // edits, no "meta" (a file from before)
  for (const std::string &p : {rated, both, plain, broken, oldFile})
    CHECK(writePng(p, 30, 20));
  const PhotoMeta m1{4, PhotoFlag::Pick, 3}, m2{1, PhotoFlag::Reject, 5};
  SidecarEdits e;
  e.values[static_cast<size_t>(AdjId::Exposure)] = 10.0f;
  writeSidecar(rated, SidecarEdits{}, m1);
  writeSidecar(both, e, m2);
  writeSidecar(oldFile, e, PhotoMeta{});
  {
    std::ofstream f(fsPath(sidecarFileOf(broken)), std::ios::binary);
    f << "this is not json";
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({rated, both, plain, broken, oldFile});
  CHECK(notified.waitFor(5));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 5);
  if (got.size() == 5)
  {
    CHECK((got[0].path == rated && !got[0].edited && got[0].meta == m1)); // a rated file has no dot
    CHECK((got[1].path == both && got[1].edited && got[1].meta == m2));
    CHECK((got[2].path == plain && !got[2].edited && got[2].meta.isDefault()));
    CHECK((got[3].path == broken && got[3].edited && got[3].meta.isDefault())); // unreadable still counts
    CHECK((got[4].path == oldFile && got[4].edited && got[4].meta.isDefault()));
    for (const auto &r : got)
      CHECK(r.thumb != nullptr);
  }
}

TEST_CASE("thumb_worker: virtualCopy", "[thumb_worker][threaded]")
{ // a virtual copy is read for its sidecar only: no decode, so no thumbnail and
  // no "failed"; its picture is decoded once, for the picture's own entry
  TempDir td;
  const std::string pic = td.path("v.png"), copy2 = vcPath(pic, 2),
                    orphan = vcPath(td.path("none.png"), 1); // its picture doesn't even exist
  CHECK(writePng(pic, 30, 20));
  SidecarEdits e;
  e.values[static_cast<size_t>(AdjId::Exposure)] = 10.0f;
  const PhotoMeta mCopy{3, PhotoFlag::Pick, 2};
  writeSidecar(pic, SidecarEdits{}, PhotoMeta{});
  writeSidecar(copy2, e, mCopy);
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({pic, copy2, orphan});
  CHECK(notified.waitFor(3));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 3);
  if (got.size() == 3)
  {
    CHECK((got[0].path == pic && got[0].thumb && !got[0].thumbSkipped && !got[0].edited));
    CHECK((got[1].path == copy2 && !got[1].thumb && got[1].thumbSkipped));
    CHECK((got[1].edited && got[1].meta == mCopy)); // read from the copy's own file
    CHECK((got[2].path == orphan && !got[2].thumb && got[2].thumbSkipped));
    CHECK((!got[2].edited && got[2].meta.isDefault()));
  }
}

TEST_CASE("thumb_worker: metaOfUndecodablePicture", "[thumb_worker][threaded]")
{ // the rating comes from the sidecar, so it is delivered even if the picture can't be decoded
  TempDir td;
  const std::string bad = td.path("bad.png");
  {
    std::ofstream f(fsPath(bad), std::ios::binary);
    f << "this is not a picture";
  }
  const PhotoMeta m{2, PhotoFlag::None, 1};
  writeSidecar(bad, SidecarEdits{}, m);
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({bad});
  CHECK(notified.waitFor(1));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 1);
  if (got.size() == 1)
    CHECK((got[0].thumb == nullptr && got[0].meta == m && !got[0].edited));
}

// ------------------------------------------------------------ failure containment
TEST_CASE("thumb_worker: throwingOrientKeepsSidecarFacts", "[thumb_worker][threaded]")
{ // an exception while turning the picture upright costs the thumb, not the sidecar facts
  TempDir td;
  const std::string boom = td.path("boom.png"), fine = td.path("fine.png");
  CHECK(writePng(boom, 30, 20));
  CHECK(writePng(fine, 30, 20));
  SidecarEdits e;
  e.values[static_cast<size_t>(AdjId::Exposure)] = 10.0f;
  const PhotoMeta m{4, PhotoFlag::Pick, 3};
  writeSidecar(boom, e, m);
  Latch notified;
  ThumbWorker w([&](const std::string &p) -> Orient
                {
                  if (p == boom)
                    throw std::runtime_error("bad exif");
                  return Orient{}; });
  w.setNotify([&] { notified.signal(); });
  w.setQueue({boom, fine});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 2);
  if (got.size() == 2)
  {
    CHECK((got[0].path == boom && !got[0].thumb && !got[0].thumbSkipped));
    CHECK((got[0].edited && got[0].meta == m));   // the other half survived
    CHECK((got[1].path == fine && got[1].thumb)); // the queue went on
  }
}

TEST_CASE("thumb_worker: throwingNotifyDoesNotEndWorker", "[thumb_worker][threaded]")
{ // a failing wake-up is swallowed: the worker still makes and announces the next file
  TempDir td;
  const std::string a = td.path("a.png"), b = td.path("b.png");
  CHECK(writePng(a, 30, 20));
  CHECK(writePng(b, 30, 20));
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&]
              {
                notified.signal();
                throw std::runtime_error("wake-up failed"); });
  w.setQueue({a, b});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 2);
  if (got.size() == 2)
    CHECK((got[0].path == a && got[1].path == b && got[0].thumb && got[1].thumb));
}

TEST_CASE("thumb_worker: unusableSidecarCountsAsEdited", "[thumb_worker][threaded]")
{ // present but too big or empty: counted as edited, no meta, and the picture still gets its thumb.
  // The size limit exists so a huge sidecar is never read into memory.
  TempDir td;
  const std::string big = td.path("big.png"), empty = td.path("empty.png");
  CHECK(writePng(big, 30, 20));
  CHECK(writePng(empty, 30, 20));
  {
    std::ofstream f(fsPath(sidecarFileOf(big)), std::ios::binary);
    f << "{}";
  }
  {
    std::ofstream f(fsPath(sidecarFileOf(empty)), std::ios::binary); // zero bytes
  }
  std::error_code ec;
  std::filesystem::resize_file(fsPath(sidecarFileOf(big)), kMaxSidecarBytes + 1, ec);
  CHECK(!ec);
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({big, empty});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 2);
  if (got.size() == 2)
    for (const auto &r : got)
      CHECK((r.thumb && r.edited && r.meta.isDefault()));
}

TEST_CASE("thumb_worker: exifOrientation", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string plain = td.path("plain.jpg"), rot = td.path("rot6.jpg"),
                    half = td.path("rot3.jpg");
  CHECK(writeJpeg(plain, 200, 100, 0)); // no EXIF
  CHECK(writeJpeg(rot, 200, 100, 6));   // "rotate 90 degrees": a portrait once upright
  CHECK(writeJpeg(half, 200, 100, 3));  // 180 degrees: still landscape
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({plain, rot, half});
  CHECK(notified.waitFor(3));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 3);
  if (got.size() == 3 && got[0].thumb && got[1].thumb && got[2].thumb)
  {
    CHECK((got[0].thumb->width == 96 && got[0].thumb->height == 48));
    CHECK((got[1].thumb->width == 36 && got[1].thumb->height == 72)); // turned upright
    CHECK((got[2].thumb->width == 96 && got[2].thumb->height == 48));
  }
  else
    CHECK(false);
}

TEST_CASE("thumb_worker: exifOrientationDirection", "[thumb_worker][threaded]")
{ // dimensions alone can't tell a 180 turn from no turn, or 90 from 270, or a mirror from none:
  // the gradient says which corner ended up top-left (JPEG is lossy, so only high / low is checked).
  // The corner alone is ambiguous for the pairs (1,5) (2,8) (3,7) (4,6); whether width and height
  // swapped (5..8) tells each pair apart, so corner + shape identifies all eight orientations.
  TempDir td;
  struct Case { int orient; bool redHigh, greenHigh, portrait; }; // the top-left pixel once upright
  const Case cases[] = {{1, false, false, false}, // upright already: the gradient's own origin
                        {2, true, false, false},  // mirrored left-right: old top-right
                        {3, true, true, false},   // turned 180 degrees: old bottom-right
                        {4, false, true, false},  // mirrored top-bottom: old bottom-left
                        {5, false, false, true},  // transposed: old top-left, width and height swapped
                        {6, false, true, true},   // 90 clockwise: old bottom-left
                        {7, true, true, true},    // transversed: old bottom-right
                        {8, true, false, true}};  // 90 counter-clockwise: old top-right
  constexpr size_t kCases = sizeof(cases) / sizeof(cases[0]);
  std::vector<std::string> paths;
  for (const Case &c : cases)
  {
    paths.push_back(td.path("o" + std::to_string(c.orient) + ".jpg"));
    CHECK(writeJpeg(paths.back(), 200, 100, c.orient));
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue(paths);
  CHECK(notified.waitFor(static_cast<int>(kCases)));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == kCases);
  for (size_t i = 0; i < got.size() && i < kCases; ++i)
  {
    INFO("EXIF orientation " << cases[i].orient);
    if (!got[i].thumb)
    {
      CHECK(false);
      continue;
    }
    int r = 0, g = 0;
    rg(*got[i].thumb, 0, 0, &r, &g);
    CHECK((r > 128) == cases[i].redHigh);
    CHECK((g > 128) == cases[i].greenHigh);
    CHECK((got[i].thumb->height > got[i].thumb->width) == cases[i].portrait);
  }
}

// Same pictures, turned by the editor's own reader (the one Workers hands to
// ThumbWorker) instead of the helper above: a divergence between the two would
// otherwise go unnoticed.
TEST_CASE("thumb_worker: productionExifReader", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string plain = td.path("p1.jpg"), rot = td.path("p6.jpg"), half = td.path("p3.jpg");
  CHECK(writeJpeg(plain, 200, 100, 1));
  CHECK(writeJpeg(rot, 200, 100, 6));
  CHECK(writeJpeg(half, 200, 100, 3));
  Latch notified;
  ThumbWorker w([](const std::string &p) { return exifOrientationOf(p); });
  w.setNotify([&] { notified.signal(); });
  w.setQueue({plain, rot, half});
  CHECK(notified.waitFor(3));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 3);
  if (got.size() == 3 && got[0].thumb && got[1].thumb && got[2].thumb)
  {
    CHECK((got[0].thumb->width == 96 && got[0].thumb->height == 48));
    CHECK((got[1].thumb->width == 36 && got[1].thumb->height == 72)); // turned upright
    CHECK((got[2].thumb->width == 96 && got[2].thumb->height == 48));
    int r = 0, g = 0;
    rg(*got[2].thumb, 0, 0, &r, &g); // 180: the old bottom-right is now top-left
    CHECK((r > 128 && g > 128));
  }
  else
    CHECK(false);
}

// The orient callback is documented to run on the worker thread, with the
// picture file's path, and a virtual copy is never decoded, so never asked.
TEST_CASE("thumb_worker: orientCallback", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string pic = td.path("c.png"), copy1 = vcPath(pic, 1);
  CHECK(writePng(pic, 30, 20));
  std::mutex m;
  std::vector<std::string> asked;
  std::vector<std::thread::id> threads;
  Latch notified;
  ThumbWorker w([&](const std::string &p) -> Orient
                {
                  std::lock_guard lk(m);
                  asked.push_back(p);
                  threads.push_back(std::this_thread::get_id());
                  return Orient{}; });
  w.setNotify([&] { notified.signal(); });
  w.setQueue({pic, copy1});
  CHECK(notified.waitFor(2));
  w.shutdown();
  std::lock_guard lk(m);
  CHECK(asked.size() == 1); // the copy was not decoded, so not asked
  if (asked.size() == 1)
  {
    CHECK(asked[0] == pic);
    CHECK(threads[0] != std::this_thread::get_id());
  }
  auto got = w.collect();
  CHECK(got.size() == 2);
}

// ------------------------------------------------------------------- shutdown
TEST_CASE("thumb_worker: shutdown", "[thumb_worker][threaded]")
{
  { // before the first setQueue, and twice
    ThumbWorker w(orientFromExif);
    w.shutdown();
    w.shutdown();
    CHECK(w.collect().empty());
  }
  { // shutdown drops what is still queued; nothing is notified afterwards
    TempDir td;
    std::vector<std::string> paths;
    for (int i = 0; i < 20; ++i)
    {
      paths.push_back(td.path("s" + std::to_string(i) + ".png"));
      CHECK(writePng(paths.back(), 64, 48));
    }
    Latch inNotify, notified;
    Gate release;
    std::atomic<int> calls{0};
    ThumbWorker w(orientFromExif);
    w.setNotify([&]
                {
                  if (calls++ == 0)
                  {
                    inNotify.signal();
                    release.wait(); // the worker sits here, 19 files still queued
                  }
                  notified.signal(); });
    w.setQueue(paths);
    CHECK(inNotify.waitFor(1));
    // shutdown() clears the queue first, then joins; a helper lets the worker
    // out of notify only after that has had time to happen.
    std::thread opener([&]
                       {
                         std::this_thread::sleep_for(100ms);
                         release.open(); });
    w.shutdown();
    opener.join();
    CHECK(notified.count() == 1); // the one in flight finished; the queue was dropped
    w.shutdown();
    CHECK(notified.count() == 1);
    auto got = w.collect();
    CHECK(got.size() == 1);
    if (!got.empty())
      CHECK(got[0].path == paths[0]);
    CHECK(w.collect().empty());
  }
  { // destruction with work queued doesn't hang
    TempDir td;
    std::vector<std::string> paths;
    for (int i = 0; i < 20; ++i)
    {
      paths.push_back(td.path("d" + std::to_string(i) + ".png"));
      CHECK(writePng(paths.back(), 64, 48));
    }
    const auto t0 = std::chrono::steady_clock::now();
    {
      ThumbWorker w(orientFromExif);
      w.setQueue(paths);
    }
    CHECK(std::chrono::steady_clock::now() - t0 < 10s);
  }
}
TEST_CASE("thumb_worker: restartAfterShutdown", "[thumb_worker][threaded]")
{ // shutdown() joins the thread; the next setQueue() starts a fresh one
  TempDir td;
  const std::string a = td.path("a.png"), b = td.path("b.png");
  CHECK(writePng(a, 30, 20));
  CHECK(writePng(b, 30, 20));
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({a});
  CHECK(notified.waitFor(1));
  w.shutdown();
  {
    auto first = w.collect();
    CHECK(first.size() == 1);
  }
  w.setQueue({b});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  CHECK(got.size() == 1);
  if (got.size() == 1)
    CHECK((got[0].path == b && got[0].thumb));
}

TEST_CASE("thumb_worker: setNotifyWhileRunning", "[thumb_worker][threaded]")
{ // swapping the callback while the worker is busy is safe, and nothing is lost
  TempDir td;
  std::vector<std::string> paths;
  for (int i = 0; i < 20; ++i)
  {
    paths.push_back(td.path("n" + std::to_string(i) + ".png"));
    CHECK(writePng(paths.back(), 64, 48));
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setQueue(paths); // the thread is already running, with no callback yet
  for (int i = 0; i < 200; ++i)
    w.setNotify([&] { notified.signal(); });
  // the callback may have been missing for the first files: wait for the worker to finish
  // by draining until every file has arrived
  size_t total = 0;
  const auto t0 = std::chrono::steady_clock::now();
  while (total < paths.size() && std::chrono::steady_clock::now() - t0 < kWait)
  {
    total += w.collect().size();
    std::this_thread::sleep_for(5ms);
  }
  w.shutdown();
  total += w.collect().size();
  CHECK(total == paths.size());
}

// collect() must not wait for a notify callback that is still running: the
// callback is called outside the lock (queueReplacement checks setQueue, this
// checks collect).
TEST_CASE("thumb_worker: collectWhileNotifying", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string a = td.path("a.png"), b = td.path("b.png");
  CHECK(writePng(a, 30, 20));
  CHECK(writePng(b, 30, 20));
  Latch inNotify, notified;
  Gate release;
  std::atomic<int> calls{0};
  std::atomic<bool> timedOut{false};
  ThumbWorker w(orientFromExif);
  w.setNotify([&]
              {
                if (calls++ == 0)
                {
                  inNotify.signal();
                  if (!release.wait())
                    timedOut = true;
                }
                notified.signal(); });
  w.setQueue({a, b});
  CHECK(inNotify.waitFor(1)); // a is parked; the worker is held inside notify
  auto first = w.collect();   // needs the lock the worker must not be holding
  CHECK(first.size() == 1);
  if (first.size() == 1)
    CHECK(first[0].path == a);
  release.open();
  CHECK(notified.waitFor(2)); // b is made and announced after the release
  w.shutdown();
  auto rest = w.collect();
  CHECK(rest.size() == 1);
  if (rest.size() == 1)
    CHECK(rest[0].path == b);
  CHECK(!timedOut);
}

TEST_CASE("thumb_worker: emptyQueue", "[thumb_worker][threaded]")
{
  { // an empty queue on a fresh worker starts a thread with nothing to do
    ThumbWorker w(orientFromExif);
    w.setQueue({});
    w.shutdown();
    CHECK(w.collect().empty());
  }
  { // ...and replaces a long queue: only the file in flight is finished
    TempDir td;
    std::vector<std::string> paths;
    for (int i = 0; i < 20; ++i)
    {
      paths.push_back(td.path("e" + std::to_string(i) + ".png"));
      CHECK(writePng(paths.back(), 64, 48));
    }
    Latch inNotify;
    Gate release;
    std::atomic<int> calls{0};
    std::atomic<bool> timedOut{false};
    ThumbWorker w(orientFromExif);
    w.setNotify([&]
                {
                  if (calls++ == 0)
                  {
                    inNotify.signal();
                    if (!release.wait())
                      timedOut = true;
                  } });
    w.setQueue(paths);
    CHECK(inNotify.waitFor(1)); // the first is done, 19 are queued
    w.setQueue({});             // drops all 19
    release.open();
    w.shutdown();
    auto got = w.collect();
    CHECK(got.size() == 1);
    if (!got.empty())
      CHECK(got[0].path == paths[0]);
    CHECK(!timedOut);
  }
}
// ----------------------------------------------------- colors
// A thumbnail is shown in the display's colors: a file "interpreted as" Display
// P3 is converted to sRGB, one with no choice (and no profile: sRGB) is not.
TEST_CASE("thumb_worker: thumbnailsAreConvertedToTheDisplay", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string p3 = td.path("p3.png"), plain = td.path("plain.png");
  CHECK(writePng(p3, 30, 20));
  CHECK(writePng(plain, 30, 20));
  {
    const std::string text = sidecarFileText(baseName(p3), 30, 20, sidecarEditsToJson(SidecarEdits{}),
                                             PhotoMeta{}, {}, color::Assign::DisplayP3);
    std::ofstream f(fsPath(sidecarFileOf(p3)), std::ios::binary);
    f << text;
  }
  Latch notified;
  ThumbWorker w(orientFromExif);
  w.setNotify([&] { notified.signal(); });
  w.setQueue({p3, plain});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto got = w.collect();
  REQUIRE(got.size() == 2);
  REQUIRE(got[0].thumb);
  REQUIRE(got[1].thumb);

  const auto unconverted = makeThumb(makeImage(30, 20));
  REQUIRE(unconverted);
  CHECK(got[1].thumb->pixels == unconverted->pixels);

  CanvasImage want = *unconverted;
  convertImage8(cms::build(color::makeSpace(color::Known::DisplayP3), color::srgbSpace()), want);
  CHECK(got[0].thumb->pixels == want.pixels);
  CHECK_FALSE(got[0].thumb->pixels == unconverted->pixels);

  // The choice is the original's: a sidecar for another size is not believed (nothing converts).
  CHECK(thumbTransform(p3, 30, 20, color::srgbSpace()).identity == false);
  CHECK(thumbTransform(p3, 31, 20, color::srgbSpace()).identity);
}

// A thumbnail records which display target it was converted for, so a result still in flight when the target
// changes can be told apart from a fresh one and made again.
TEST_CASE("thumb_worker: a result carries the display epoch it was made for", "[thumb_worker][threaded]")
{
  TempDir td;
  const std::string a = td.path("a.png");
  CHECK(writePng(a, 30, 20));
  ThumbWorker w(orientFromExif);
  const uint64_t e0 = w.displayEpoch();

  w.setDisplayTarget(color::srgbSpace());
  CHECK(w.displayEpoch() == e0 + 1); // every call counts, even for an unchanged space: it is the caller's judge

  Latch notified;
  w.setNotify([&] { notified.signal(); });
  w.setQueue({a});
  CHECK(notified.waitFor(1));
  auto first = w.collect();
  REQUIRE(first.size() == 1);
  REQUIRE(first[0].thumb);
  CHECK(first[0].epoch == w.displayEpoch()); // current

  w.setDisplayTarget(color::makeSpace(color::Known::DisplayP3));
  CHECK(first[0].epoch != w.displayEpoch()); // the one collected earlier is now out of date
  w.setQueue({a});
  CHECK(notified.waitFor(2));
  w.shutdown();
  auto second = w.collect();
  REQUIRE(second.size() == 1);
  CHECK(second[0].epoch == w.displayEpoch());
}

} // namespace thumb_worker_cases
