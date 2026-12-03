// cases/render_job.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace render_job_cases
// so they cannot collide with other cases.
//
// Covers runRenderJob() (the job function) and RenderWorker. Pictures come from
// tests/image_fixture.hpp (tiny generated PNGs, decoded by the real decode job).
// Catch2 assertions only run on the main thread.

#include "engine/workers/render_job.hpp"

#include "image_fixture.hpp"

#include <atomic>
#include <memory>
#include <optional>

namespace render_job_cases
{
using namespace fixture;

static RenderJob makeJob(const Opened &o)
{
  RenderJob j;
  j.src = o.image; // shared_ptr<const CanvasImage>
  j.src16 = o.wide; // null for an 8-bit file
  return j;
}

// ------------------------------------------------------------ runRenderJob
TEST_CASE("render_job: renders8BitPicture", "[render_job]")
{
  const Opened o = openPng(8, 6, 8);
  std::atomic<uint64_t> latest{7};
  auto r = runRenderJob(makeJob(o), WorkerCancel{&latest, 7}); // gen == latest: not superseded
  REQUIRE(r.has_value());
  REQUIRE(r->image != nullptr);
  CHECK(r->image->width == o.image->width); // default params change no geometry
  CHECK(r->image->height == o.image->height);
}

TEST_CASE("render_job: renders16BitPictureFromWideForm", "[render_job]")
{
  const Opened o = openPng(8, 6, 16);
  REQUIRE(o.wide != nullptr);
  std::atomic<uint64_t> latest{1};
  auto r = runRenderJob(makeJob(o), WorkerCancel{&latest, 1}); // renderToDisplay path
  REQUIRE(r.has_value());
  REQUIRE(r->image != nullptr);
  CHECK(r->image->width == o.image->width);
  CHECK(r->image->height == o.image->height);
}

TEST_CASE("render_job: supersededJobIsAbandoned", "[render_job]")
{ // renderWith polls (latest, gen) by row/block: a job whose generation is
  // already stale returns nullopt, i.e. nothing is parked and nothing notified.
  // The picture is big enough that the render has to reach a poll point.
  const Opened o = openPng(256, 256, 8);
  std::atomic<uint64_t> latest{5};
  auto r = runRenderJob(makeJob(o), WorkerCancel{&latest, 1});
  CHECK(!r.has_value());

  const Opened o16 = openPng(256, 256, 16);
  auto r16 = runRenderJob(makeJob(o16), WorkerCancel{&latest, 1});
  CHECK(!r16.has_value());
}

TEST_CASE("render_job: leavesTheSourceInPlace", "[render_job]")
{ // the job only reads `src`: the same picture can be rendered again with the
  // same result geometry, and its size never changes
  const Opened o = openPng(16, 12, 8);
  const auto w = o.image->width;
  const auto h = o.image->height;
  std::atomic<uint64_t> latest{1};
  for (int i = 0; i < 3; ++i)
  {
    auto r = runRenderJob(makeJob(o), WorkerCancel{&latest, 1});
    REQUIRE(r.has_value());
    CHECK(r->image->width == w);
    CHECK(r->image->height == h);
  }
  CHECK(o.image->width == w);
  CHECK(o.image->height == h);
}

// ------------------------------------------------------------ RenderWorker
TEST_CASE("render_worker: rendersAPicture", "[render_job][threaded]")
{
  const Opened o = openPng(8, 6, 8);
  Latch notified;
  RenderWorker w(runRenderJob);
  w.setNotify([&] { notified.signal(); });
  w.submit(makeJob(o));
  CHECK(notified.waitFor(1));
  auto r = w.collect();
  REQUIRE(r.has_value());
  REQUIRE(r->image != nullptr);
  CHECK(r->image->width == o.image->width);
  CHECK(!w.outstanding());
  w.shutdown();
  CHECK(notified.count() == 1);
}

TEST_CASE("render_worker: newestPictureWins", "[render_job][threaded]")
{ // a slider released twice in a row: whichever the worker was doing with the
  // first picture, only the second one's result is delivered (told apart by size)
  const Opened big = openPng(256, 256, 8);
  const Opened tiny = openPng(8, 6, 8);
  int wrong = 0, notCompleted = 0;
  for (int round = 0; round < 20; ++round)
  {
    RenderWorker w(runRenderJob);
    w.submit(makeJob(big));
    w.submit(makeJob(tiny));
    auto wr = w.waitForLatest();
    if (wr.status != RenderWorker::WaitStatus::completed || !wr.value || !wr.value->image)
    {
      ++notCompleted;
      w.shutdown();
      continue;
    }
    if (wr.value->image->width != tiny.image->width)
      ++wrong;
    w.shutdown();
  }
  INFO("wrong=" << wrong << " notCompleted=" << notCompleted);
  CHECK(wrong == 0);
  CHECK(notCompleted == 0);
}

TEST_CASE("render_worker: invalidateDropsTheResult", "[render_job][threaded]")
{
  const Opened o = openPng(256, 256, 8);
  RenderWorker w(runRenderJob);
  w.submit(makeJob(o));
  w.invalidate();
  CHECK(!w.outstanding());
  w.shutdown(); // joins: a render already running has finished or bailed out
  CHECK(!w.collect().has_value());
  CHECK(w.waitForLatest().status == RenderWorker::WaitStatus::cancelled);
}

} // namespace render_job_cases
