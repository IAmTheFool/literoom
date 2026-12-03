// cases/geometry_job.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace geometry_job_cases
// so they cannot collide with other cases.
//
// Covers runGeometryJob() (orient -> straighten -> crop -> render) and
// GeometryWorker. Pictures come from tests/image_fixture.hpp. Only the default
// Orient and an empty CropRect are used (their members are not needed here);
// straightening is driven through `angle` / `expand`.
// Catch2 assertions only run on the main thread.

#include "engine/workers/geometry_job.hpp"

#include "image_fixture.hpp"

#include <atomic>
#include <memory>
#include <optional>

namespace geometry_job_cases
{
using namespace fixture;

static GeometryJob makeJob(const Opened &o, float angle = 0.0f, bool expand = false)
{
  GeometryJob j;
  j.original = o.image;
  j.original16 = o.wide; // null for an 8-bit file
  j.angle = angle;
  j.expand = expand;
  return j;
}

// A Cancel that has not been superseded.
struct Live
{
  std::atomic<uint64_t> latest{1};
  WorkerCancel cancel() { return WorkerCancel{&latest, 1}; }
};

// ------------------------------------------------------------ runGeometryJob
TEST_CASE("geometry_job: supersededAtStartIsAbandoned", "[geometry_job]")
{ // the very first thing the job does is poll: no stage runs, nothing is built
  const Opened o = openPng(8, 6, 8);
  std::atomic<uint64_t> latest{9};
  auto r = runGeometryJob(makeJob(o), WorkerCancel{&latest, 1});
  CHECK(!r.has_value());
}

TEST_CASE("geometry_job: identityKeepsTheSamePicture", "[geometry_job]")
{ // no rotation, no straighten, no crop: every stage hands the picture on
  // unchanged ("identity: no copy"), only the render makes a new one
  const Opened o = openPng(16, 12, 8);
  Live live;
  auto r = runGeometryJob(makeJob(o), live.cancel());
  REQUIRE(r.has_value());
  const GeometryBundle &b = r->bundle;
  CHECK(b.oriented == o.image);
  CHECK(b.rotated == b.oriented);
  CHECK(b.source == b.rotated);
  CHECK(b.rotatedAngle == 0.0f);
  CHECK(!b.rotatedExpand);
  REQUIRE(b.image != nullptr);
  CHECK(b.image->width == o.image->width);
  CHECK(b.image->height == o.image->height);
}

TEST_CASE("geometry_job: noWideTwinsForAn8BitFile", "[geometry_job]")
{
  const Opened o = openPng(16, 12, 8);
  REQUIRE(o.wide == nullptr);
  Live live;
  auto r = runGeometryJob(makeJob(o, 3.0f, true), live.cancel());
  REQUIRE(r.has_value());
  CHECK(r->bundle.oriented16 == nullptr);
  CHECK(r->bundle.rotated16 == nullptr);
  CHECK(r->bundle.source16 == nullptr);
  CHECK(r->bundle.previewBase16 == nullptr);
  CHECK(r->bundle.image != nullptr);
}

TEST_CASE("geometry_job: straightenWithExpandGrowsTheCanvas", "[geometry_job]")
{
  const Opened o = openPng(64, 48, 8);
  Live live;
  auto r = runGeometryJob(makeJob(o, 5.0f, true), live.cancel());
  REQUIRE(r.has_value());
  const GeometryBundle &b = r->bundle;
  REQUIRE(b.rotated != nullptr);
  CHECK(b.rotated != b.oriented); // a new picture, not the oriented one
  CHECK(b.rotatedAngle == 5.0f);
  CHECK(b.rotatedExpand);
  CHECK(b.rotated->width > o.image->width); // the corners fit: bigger than the original
  CHECK(b.rotated->height > o.image->height);
  CHECK(b.source == b.rotated); // empty crop: the rotated picture is the source
  REQUIRE(b.image != nullptr);
  CHECK(b.image->width == b.source->width);
  CHECK(b.image->height == b.source->height);
}

TEST_CASE("geometry_job: straightenWithoutExpandRecordsItsSettings", "[geometry_job]")
{
  const Opened o = openPng(64, 48, 8);
  Live live;
  auto r = runGeometryJob(makeJob(o, -4.0f, false), live.cancel());
  REQUIRE(r.has_value());
  const GeometryBundle &b = r->bundle;
  REQUIRE(b.rotated != nullptr);
  CHECK(b.rotated != b.oriented);
  CHECK(b.rotatedAngle == -4.0f);
  CHECK(!b.rotatedExpand);
  CHECK(b.image != nullptr);
}

TEST_CASE("geometry_job: wideTwinsFollowTheChain", "[geometry_job]")
{ // a 16-bit file: the 16-bit twin of every stage is built alongside the
  // 8-bit one, and the render starts from it
  const Opened o = openPng(64, 48, 16);
  REQUIRE(o.wide != nullptr);
  Live live;

  auto id = runGeometryJob(makeJob(o), live.cancel());
  REQUIRE(id.has_value());
  CHECK(id->bundle.oriented16 != nullptr);
  CHECK(id->bundle.rotated16 != nullptr);
  CHECK(id->bundle.source16 != nullptr);
  CHECK(id->bundle.image != nullptr);

  auto rot = runGeometryJob(makeJob(o, 6.0f, true), live.cancel());
  REQUIRE(rot.has_value());
  CHECK(rot->bundle.rotated16 != nullptr);
  CHECK(rot->bundle.source16 != nullptr);
  CHECK(rot->bundle.rotated != nullptr);
  CHECK(rot->bundle.image != nullptr);
}

TEST_CASE("geometry_job: supersededMidRunIsAbandoned", "[geometry_job]")
{ // already stale on a big straighten: the job must come back empty-handed
  // (the rotate and the render both poll by row/block), 8-bit and 16-bit alike
  const Opened o8 = openPng(256, 256, 8);
  const Opened o16 = openPng(256, 256, 16);
  std::atomic<uint64_t> latest{3};
  CHECK(!runGeometryJob(makeJob(o8, 7.0f, true), WorkerCancel{&latest, 1}).has_value());
  CHECK(!runGeometryJob(makeJob(o16, 7.0f, true), WorkerCancel{&latest, 1}).has_value());
}

TEST_CASE("geometry_job: isAPureFunctionOfItsInputs", "[geometry_job]")
{ // the whole pipeline is rebuilt from `original` every time: same inputs, same
  // geometry, and `original` is never touched
  const Opened o = openPng(64, 48, 8);
  const auto w = o.image->width, h = o.image->height;
  Live live;
  auto a = runGeometryJob(makeJob(o, 5.0f, true), live.cancel());
  auto b = runGeometryJob(makeJob(o, 5.0f, true), live.cancel());
  REQUIRE((a.has_value() && b.has_value()));
  CHECK(a->bundle.rotated->width == b->bundle.rotated->width);
  CHECK(a->bundle.rotated->height == b->bundle.rotated->height);
  CHECK(a->bundle.image->width == b->bundle.image->width);
  CHECK(a->bundle.image->height == b->bundle.image->height);
  CHECK(o.image->width == w);
  CHECK(o.image->height == h);
}

// ------------------------------------------------------------ GeometryWorker
TEST_CASE("geometry_worker: buildsABundle", "[geometry_job][threaded]")
{
  const Opened o = openPng(32, 24, 8);
  Latch notified;
  GeometryWorker w(runGeometryJob);
  w.setNotify([&] { notified.signal(); });
  w.submit(makeJob(o, 2.0f, true));
  CHECK(notified.waitFor(1));
  auto r = w.collect();
  REQUIRE(r.has_value());
  CHECK(r->bundle.image != nullptr);
  CHECK(r->bundle.rotatedAngle == 2.0f);
  CHECK(!w.outstanding());
  w.shutdown();
  CHECK(notified.count() == 1);
}

TEST_CASE("geometry_worker: newestRequestWins", "[geometry_job][threaded]")
{ // two nudges of the Straighten buttons in a row: the first (a big, slow
  // straighten) is dropped, only the second is delivered (told apart by angle)
  const Opened big = openPng(256, 256, 8);
  const Opened tiny = openPng(8, 6, 8);
  int wrongAngle = 0, notCompleted = 0;
  for (int round = 0; round < 10; ++round)
  {
    GeometryWorker w(runGeometryJob);
    w.submit(makeJob(big, 7.0f, true));
    w.submit(makeJob(tiny, 0.0f, false));
    auto wr = w.waitForLatest();
    if (wr.status != GeometryWorker::WaitStatus::completed || !wr.value)
    {
      ++notCompleted;
      w.shutdown();
      continue;
    }
    if (wr.value->bundle.rotatedAngle != 0.0f)
      ++wrongAngle;
    w.shutdown();
  }
  INFO("wrongAngle=" << wrongAngle << " notCompleted=" << notCompleted);
  CHECK(wrongAngle == 0);
  CHECK(notCompleted == 0);
}

TEST_CASE("geometry_worker: invalidateDropsTheBundle", "[geometry_job][threaded]")
{
  const Opened o = openPng(256, 256, 8);
  GeometryWorker w(runGeometryJob);
  w.submit(makeJob(o, 7.0f, true));
  w.invalidate();
  CHECK(!w.outstanding());
  w.shutdown();
  CHECK(!w.collect().has_value());
  CHECK(w.waitForLatest().status == GeometryWorker::WaitStatus::cancelled);
}

} // namespace geometry_job_cases
