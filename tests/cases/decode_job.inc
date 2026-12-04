// cases/decode_job.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace decode_job_cases
// so they cannot collide with other cases.
//
// Covers runDecodeJob() (the job function) and DecodeWorker (LatestWorker plus
// pendingPath bookkeeping). Test pictures are tiny PNGs built in memory and
// written to the temp folder, so no fixture files are needed. Catch2 assertions
// are not thread-safe, so they only ever run on the main thread; waiting is done
// with waitForLatest() / latches, every wait has a timeout.

#include "engine/workers/decode_job.hpp"

#include "image_fixture.hpp" // makePng, TempFile, missingPath, Latch, grace

#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace decode_job_cases
{
using namespace std::chrono_literals;
using namespace fixture;

// Runs the job function directly (as the worker thread would).
static DecodeResult decodeNow(const std::string &path, WorkerCancel c = {})
{
  auto r = runDecodeJob(DecodeJob{path}, c);
  REQUIRE(r.has_value()); // a decode is never "abandoned"
  return std::move(*r);
}

// True when some sample is not a widened byte (high byte != low byte): the picture came from a file with
// more than 8 bits (makePng's 16-bit pictures put the column in the low byte).
static bool hasSubByteDetail(const Image16 &im)
{
  for (const uint16_t v : im.pixels)
    if ((v >> 8) != (v & 0xFF))
      return true;
  return false;
}

// The failure shape every caller relies on.
static void checkFailed(const DecodeResult &r)
{
  CHECK(r.image == nullptr);
  CHECK(!r.error.empty());
}

// ------------------------------------------------------------ runDecodeJob
TEST_CASE("decode_job: missingFileIsAFailureResult", "[decode_job]")
{
  const std::string p = missingPath();
  DecodeResult r;
  REQUIRE_NOTHROW(r = decodeNow(p));
  CHECK(r.path == p);
  checkFailed(r);
}

TEST_CASE("decode_job: emptyPathIsAFailureResult", "[decode_job]")
{
  DecodeResult r;
  REQUIRE_NOTHROW(r = decodeNow(""));
  CHECK(r.path.empty());
  checkFailed(r);
}

TEST_CASE("decode_job: notAPictureIsAFailureResult", "[decode_job]")
{
  const std::string text = "this is not a picture";
  TempFile f(Bytes(text.begin(), text.end()), ".png");
  DecodeResult r;
  REQUIRE_NOTHROW(r = decodeNow(f.str()));
  CHECK(r.path == f.str());
  checkFailed(r);
}

TEST_CASE("decode_job: emptyFileIsAFailureResult", "[decode_job]")
{
  TempFile f(Bytes{}, ".png");
  DecodeResult r;
  REQUIRE_NOTHROW(r = decodeNow(f.str()));
  checkFailed(r);
}

TEST_CASE("decode_job: truncatedPngNeverThrows", "[decode_job]")
{ // whatever the image library makes of half a file (an error, or a partial
  // picture), it must come back as an ordinary result with a consistent shape
  Bytes png = makePng(8, 6, 8);
  png.resize(png.size() / 2);
  TempFile f(png, ".png");
  DecodeResult r;
  REQUIRE_NOTHROW(r = decodeNow(f.str()));
  CHECK(r.path == f.str());
  if (r.image == nullptr)
  {
    CHECK(!r.error.empty());
  }
}

TEST_CASE("decode_job: opens8BitPng", "[decode_job]")
{
  TempFile f(makePng(8, 6, 8), ".png");
  DecodeResult r = decodeNow(f.str());
  CHECK(r.path == f.str());
  CHECK(r.image != nullptr);
  CHECK(r.error.empty());
  REQUIRE(r.image != nullptr);
  CHECK((r.image->width == 8 && r.image->height == 6));
  CHECK(!hasSubByteDetail(*r.image)); // an 8-bit file is widened exactly (v * 257)
}

TEST_CASE("decode_job: opens16BitPngAtFullPrecision", "[decode_job]")
{
  TempFile f(makePng(8, 6, 16), ".png");
  DecodeResult r = decodeNow(f.str());
  CHECK(r.path == f.str());
  CHECK(r.error.empty());
  REQUIRE(r.image != nullptr);
  CHECK((r.image->width == 8 && r.image->height == 6));
  CHECK(hasSubByteDetail(*r.image)); // the file's 16-bit samples, not narrowed
}

TEST_CASE("decode_job: cancelIsIgnored", "[decode_job]")
{ // "a decode can't be cancelled part-way": even a job whose generation has
  // already been superseded runs to the end and returns its value
  TempFile f(makePng(8, 6, 8), ".png");
  std::atomic<uint64_t> latest{5};
  WorkerCancel c{&latest, 1};
  REQUIRE(c.cancelled());
  DecodeResult r = decodeNow(f.str(), c);
  CHECK(r.image != nullptr);
  CHECK(r.error.empty());
}

TEST_CASE("decode_job: defaultCancelIsNeverPolled", "[decode_job]")
{ // a default WorkerCancel has latest == nullptr: polling it would crash
  TempFile f(makePng(8, 6, 8), ".png");
  DecodeResult r = decodeNow(f.str(), WorkerCancel{});
  CHECK(r.image != nullptr);
}

// ------------------------------------------------------------ DecodeWorker
TEST_CASE("decode_worker: opensAFile", "[decode_job][threaded]")
{
  TempFile f(makePng(8, 6, 8), ".png");
  Latch notified;
  DecodeWorker w;
  w.setNotify([&] { notified.signal(); });
  CHECK(!w.outstanding());
  w.submit(f.str());
  CHECK(w.outstanding());
  CHECK(notified.waitFor(1));
  auto r = w.collect();
  REQUIRE(r.has_value());
  CHECK(r->path == f.str());
  CHECK(r->image != nullptr);
  CHECK(r->error.empty());
  CHECK(!w.outstanding());
  CHECK(!w.collect().has_value()); // delivered once
  w.shutdown();
  CHECK(notified.count() == 1);
}

TEST_CASE("decode_worker: failureIsAResultNotAnException", "[decode_job][threaded]")
{ // the open-file code expects "couldn't open it" as a value: neither collect()
  // nor waitForLatest() may see an exception for a bad file
  const std::string p = missingPath();
  Latch notified;
  DecodeWorker w;
  w.setNotify([&] { notified.signal(); });
  w.submit(p);
  CHECK(notified.waitFor(1));
  std::optional<DecodeResult> r;
  REQUIRE_NOTHROW(r = w.collect());
  REQUIRE(r.has_value());
  CHECK(r->path == p);
  checkFailed(*r);

  w.submit(p);
  auto wr = w.waitForLatest();
  CHECK(wr.status == DecodeWorker::WaitStatus::completed); // not `failed`
  CHECK(wr.error == nullptr);
  REQUIRE(wr.value.has_value());
  checkFailed(*wr.value);
  w.shutdown();
}

TEST_CASE("decode_worker: pendingPathFollowsNewestSubmit", "[decode_job][threaded]")
{
  TempFile a(makePng(8, 6, 8), ".png"), b(makePng(8, 6, 8), ".png");
  DecodeWorker w;
  w.submit(a.str());
  CHECK(w.pendingPath() == a.str());
  w.submit(b.str());
  CHECK(w.pendingPath() == b.str());
  CHECK(w.outstanding());
  w.shutdown();
}

TEST_CASE("decode_worker: newestFileWins", "[decode_job][threaded]")
{ // opening a second file while the first is still decoding: the first result is
  // dropped, only the second is delivered (many rounds: A may be queued or running)
  TempFile a(makePng(8, 6, 8), ".png"), b(makePng(8, 6, 16), ".png");
  int wrongPath = 0, notCompleted = 0, notWide = 0;
  for (int round = 0; round < 25; ++round)
  {
    DecodeWorker w;
    w.submit(a.str());
    w.submit(b.str());
    auto wr = w.waitForLatest();
    if (wr.status != DecodeWorker::WaitStatus::completed || !wr.value)
    {
      ++notCompleted;
      w.shutdown();
      continue;
    }
    if (wr.value->path != b.str())
      ++wrongPath;
    if (!wr.value->image || !hasSubByteDetail(*wr.value->image)) // b is 16-bit, a is not: tells them apart
      ++notWide;
    CHECK(!w.collect().has_value()); // already taken by waitForLatest()
    w.shutdown();
  }
  INFO("wrongPath=" << wrongPath << " notCompleted=" << notCompleted << " notWide=" << notWide);
  CHECK(wrongPath == 0);
  CHECK(notCompleted == 0);
  CHECK(notWide == 0);
}

TEST_CASE("decode_worker: invalidateDropsTheResult", "[decode_job][threaded]")
{
  TempFile f(makePng(8, 6, 8), ".png");
  DecodeWorker w;
  w.submit(f.str());
  w.invalidate();
  CHECK(!w.outstanding());
  w.shutdown(); // joins: a decode already running has finished
  CHECK(!w.collect().has_value());
  CHECK(w.waitForLatest().status == DecodeWorker::WaitStatus::cancelled);
}

TEST_CASE("decode_worker: failedOpenKeepsWorkerUsable", "[decode_job][threaded]")
{ // a bad file must not poison the worker: the next good file still opens
  TempFile f(makePng(8, 6, 8), ".png");
  DecodeWorker w;
  w.submit(missingPath());
  auto bad = w.waitForLatest();
  REQUIRE(bad.value.has_value());
  CHECK(bad.value->image == nullptr);

  w.submit(f.str());
  auto good = w.waitForLatest();
  REQUIRE(good.value.has_value());
  CHECK(good.value->path == f.str());
  CHECK(good.value->image != nullptr);
  w.shutdown();
}

TEST_CASE("decode_worker: shutdownWithDecodeQueued", "[decode_job][threaded]")
{ // shutdown() right after submit() must join cleanly and deliver nothing
  TempFile f(makePng(8, 6, 8), ".png");
  Latch notified;
  DecodeWorker w;
  w.setNotify([&] { notified.signal(); });
  w.submit(f.str());
  w.shutdown();
  CHECK(!w.outstanding());
  CHECK(!w.collect().has_value());
  const int seen = notified.count();
  grace();
  CHECK(notified.count() == seen); // notify never runs again after shutdown()
}

} // namespace decode_job_cases
