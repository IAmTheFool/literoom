// cases/segment_job.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace segment_job_cases
// so they cannot collide with other cases.
//
// Covers samModelDir(), SamEngine, runSegmentJob() and SegmentWorker.
//
// The tests never depend on a model being installed: LITEROOM_MODELS is pointed
// at a folder that does not exist, so MobileSAM cannot load (with or without
// LITEROOM_ONNX) and the engine takes its color-grow fallback. The variable is
// restored when the guard goes out of scope.
// Catch2 assertions only run on the main thread.

#include "engine/workers/segment_job.hpp"

#include "image_fixture.hpp"

#include <atomic>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>

namespace segment_job_cases
{
using namespace fixture;

// Sets an environment variable for one scope and puts it back afterwards.
class EnvVar
{
public:
  EnvVar(const char *name, const std::string &value) : name_(name)
  {
    if (const char *old = std::getenv(name))
    {
      had_ = true;
      old_ = old;
    }
    set(value.c_str());
  }
  ~EnvVar()
  {
    if (had_)
      set(old_.c_str());
    else
      unset();
  }
  EnvVar(const EnvVar &) = delete;
  EnvVar &operator=(const EnvVar &) = delete;

private:
  void set(const char *v)
  {
#if defined(_WIN32)
    _putenv_s(name_.c_str(), v);
#else
    setenv(name_.c_str(), v, 1);
#endif
  }
  void unset()
  {
#if defined(_WIN32)
    _putenv_s(name_.c_str(), "");
#else
    unsetenv(name_.c_str());
#endif
  }
  std::string name_, old_;
  bool had_ = false;
};

// A models folder that does not exist: SAM cannot load from it.
static std::string noModels() { return uniquePath("_no_models").string(); }

static SegmentRequest makeRequest(const Opened &o, uint64_t key, bool prefetch)
{
  SegmentRequest r;
  r.image = o.image;
  r.imageKey = key;
  r.maskIdx = 3;
  r.part = 2;
  r.prefetch = prefetch;
  if (!prefetch)
  {
    ObjectPrompt p;
    p.x = 0.5f;
    p.y = 0.5f;
    p.fg = true;
    r.prompts.push_back(p);
  }
  return r;
}

// A Cancel that has not been superseded.
struct Live
{
  std::atomic<uint64_t> latest{1};
  WorkerCancel cancel() { return WorkerCancel{&latest, 1}; }
};

// ------------------------------------------------------------ samModelDir
TEST_CASE("segment_job: modelDirHonoursTheEnvironment", "[segment_job]")
{
  const std::string dir = noModels();
  EnvVar env("LITEROOM_MODELS", dir);
  CHECK(samModelDir() == dir);
}

TEST_CASE("segment_job: modelDirDefaultsToAModelsFolder", "[segment_job]")
{ // an empty variable counts as unset: "models" next to the executable (or plain "models")
  EnvVar env("LITEROOM_MODELS", "");
  const std::string dir = samModelDir();
  CHECK(!dir.empty());
  CHECK(dir.ends_with("models"));
}

// ------------------------------------------------------------ runSegmentJob
TEST_CASE("segment_job: noPictureIsAnErrorResult", "[segment_job]")
{
  SamEngine engine;
  SegmentRequest req;
  req.imageKey = 42;
  req.maskIdx = 5;
  req.part = 1;
  Live live;
  auto r = runSegmentJob(engine, std::move(req), live.cancel());
  REQUIRE(r.has_value()); // always a value, never "abandoned"
  CHECK(r->map == nullptr);
  CHECK(r->error == "no picture to analyze");
  CHECK(r->req.imageKey == 42);
  CHECK(r->req.maskIdx == 5);
  CHECK(r->req.part == 1);
  CHECK(engine.info().find("loads on first use") != std::string::npos); // the engine was never touched
}

TEST_CASE("segment_job: prefetchFallsBackToTheWand", "[segment_job]")
{ // prefetch = load + encode, no result; with no model that means the fallback
  // engine, announced in the label with the reason and where it looked
  const std::string dir = noModels();
  EnvVar env("LITEROOM_MODELS", dir);
  const Opened o = openPng(32, 32, 8, /*flat=*/true);
  SamEngine engine;
  CHECK(engine.info().find("loads on first use") != std::string::npos);

  Live live;
  auto r = runSegmentJob(engine, makeRequest(o, 1, /*prefetch=*/true), live.cancel());
  REQUIRE(r.has_value());
  CHECK(r->map == nullptr);
  CHECK(r->error.empty()); // a prefetch has no result and no error
  CHECK(r->req.prefetch);
  CHECK(r->req.prompts.empty());
  CHECK(r->req.image == nullptr); // the picture is dropped from the result

  const std::string info = engine.info();
  CHECK(info.starts_with("Engine: basic color grow"));
  CHECK(info.find(dir) != std::string::npos);

  // the failed load is remembered: a second job does not try (and report) it again
  auto again = runSegmentJob(engine, makeRequest(o, 1, /*prefetch=*/true), live.cancel());
  REQUIRE(again.has_value());
  CHECK(engine.info() == info);
}

TEST_CASE("segment_job: wandJobKeepsItsTarget", "[segment_job]")
{ // with a prompt the fallback wand runs: either a map or an error comes back,
  // and the request's target (mask / part / key / prompts) is carried through
  EnvVar env("LITEROOM_MODELS", noModels());
  const Opened o = openPng(32, 32, 8, /*flat=*/true);
  SamEngine engine;
  Live live;
  auto r = runSegmentJob(engine, makeRequest(o, 77, /*prefetch=*/false), live.cancel());
  REQUIRE(r.has_value());
  CHECK((r->map != nullptr || !r->error.empty()));
  if (r->map)
  {
    CHECK(r->map->w > 0);
    CHECK(r->map->h > 0);
    CHECK(r->map->a.size() == static_cast<size_t>(r->map->w) * static_cast<size_t>(r->map->h));
    CHECK(r->error.empty());
  }
  CHECK(r->req.imageKey == 77);
  CHECK(r->req.maskIdx == 3);
  CHECK(r->req.part == 2);
  CHECK(!r->req.prefetch);
  CHECK(r->req.prompts.size() == 1);
  CHECK(r->req.image == nullptr);
}

TEST_CASE("segment_job: supersededPrefetchStillAnswers", "[segment_job]")
{ // even with a stale generation the job returns a (null, error-free) result
  // rather than nothing: nothing in a prefetch polls, and there is no prompt to run
  EnvVar env("LITEROOM_MODELS", noModels());
  const Opened o = openPng(32, 32, 8, /*flat=*/true);
  SamEngine engine;
  std::atomic<uint64_t> latest{9};
  auto r = runSegmentJob(engine, makeRequest(o, 1, /*prefetch=*/true), WorkerCancel{&latest, 1});
  REQUIRE(r.has_value());
  CHECK(r->map == nullptr);
  CHECK(r->error.empty());
}

// ------------------------------------------------------------ SegmentWorker
// The engine is declared BEFORE the worker, so it is destroyed after the worker
// thread that borrows it has been joined (the order Workers uses).
TEST_CASE("segment_worker: prefetchThroughTheWorker", "[segment_job][threaded]")
{
  EnvVar env("LITEROOM_MODELS", noModels());
  const Opened o = openPng(32, 32, 8, /*flat=*/true);
  SamEngine engine;
  Latch notified;
  SegmentWorker w([&](SegmentRequest &&r, WorkerCancel c)
                  { return runSegmentJob(engine, std::move(r), c); });
  w.setNotify([&] { notified.signal(); });
  w.submit(makeRequest(o, 1, /*prefetch=*/true));
  CHECK(notified.waitFor(1));
  auto r = w.collect();
  REQUIRE(r.has_value());
  CHECK(r->map == nullptr);
  CHECK(r->error.empty());
  CHECK(r->req.prefetch);
  w.shutdown();
  CHECK(engine.info().starts_with("Engine: basic color grow"));
}

TEST_CASE("segment_worker: newestRequestWins", "[segment_job][threaded]")
{ // two clicks on the picture: only the second request's target comes back
  EnvVar env("LITEROOM_MODELS", noModels());
  const Opened o = openPng(32, 32, 8, /*flat=*/true);
  SamEngine engine;
  SegmentWorker w([&](SegmentRequest &&r, WorkerCancel c)
                  { return runSegmentJob(engine, std::move(r), c); });
  int wrong = 0, notCompleted = 0;
  for (int round = 0; round < 10; ++round)
  {
    SegmentRequest a = makeRequest(o, 1, false);
    a.maskIdx = 100 + round;
    SegmentRequest b = makeRequest(o, 1, false);
    b.maskIdx = 200 + round;
    w.submit(std::move(a));
    w.submit(std::move(b));
    auto wr = w.waitForLatest();
    if (wr.status != SegmentWorker::WaitStatus::completed || !wr.value)
    {
      ++notCompleted;
      continue;
    }
    if (wr.value->req.maskIdx != 200 + round)
      ++wrong;
  }
  w.shutdown();
  INFO("wrong=" << wrong << " notCompleted=" << notCompleted);
  CHECK(wrong == 0);
  CHECK(notCompleted == 0);
}

TEST_CASE("segment_worker: infoIsReadableWhileTheWorkerRuns", "[segment_job][threaded]")
{ // info() takes its own lock: the UI thread polls it while the worker thread
  // loads the backend and changes it (run under ThreadSanitizer to see the point)
  EnvVar env("LITEROOM_MODELS", noModels());
  const Opened o = openPng(16, 16, 8, /*flat=*/true);
  SamEngine engine;
  SegmentWorker w([&](SegmentRequest &&r, WorkerCancel c)
                  { return runSegmentJob(engine, std::move(r), c); });
  for (int i = 0; i < 200; ++i)
  {
    w.submit(makeRequest(o, 1, /*prefetch=*/true));
    CHECK(!engine.info().empty());
  }
  auto last = w.waitForLatest();
  CHECK(last.status == SegmentWorker::WaitStatus::completed);
  w.shutdown();
  CHECK(engine.info().starts_with("Engine: "));
}

} // namespace segment_job_cases
