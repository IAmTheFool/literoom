// cases/sync_job.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace sync_job_cases
// so they cannot collide with other cases.
//
// Covers writeTextAtomic(), runSyncJob() / syncOne() and SyncWorker.
//
// Everything happens in the temp folder: pictures are generated PNGs (or paths
// that do not exist), sidecars are whatever sidecarFilePath() says for them, and
// a guard removes the sidecar (and a stray .tmp) when the test ends.
// Only default Preset / MetaPatch values are used, so the tests do not depend on
// the sidecar's file format.
// Catch2 assertions only run on the main thread.

#include "engine/workers/sync_job.hpp"

#include "image_fixture.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>

namespace sync_job_cases
{
using namespace fixture;
namespace fs = std::filesystem;

static std::string slurp(const fs::path &p)
{
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

static fs::path withTmp(fs::path p)
{
  p += ".tmp";
  return p;
}

// Removes the sidecar of `picture` (and its .tmp) when it goes out of scope.
class SidecarCleanup
{
public:
  explicit SidecarCleanup(const std::string &picture) : sidecar_(sidecarFilePath(picture)) {}
  ~SidecarCleanup()
  {
    std::error_code ec;
    fs::remove(sidecar_, ec);
    fs::remove(withTmp(sidecar_), ec);
  }
  SidecarCleanup(const SidecarCleanup &) = delete;
  SidecarCleanup &operator=(const SidecarCleanup &) = delete;
  const fs::path &path() const { return sidecar_; }

private:
  fs::path sidecar_;
};

static SyncJob makeJob(std::vector<std::string> paths, bool metaOnly = false)
{
  SyncJob j;
  j.paths = std::move(paths);
  j.metaOnly = metaOnly;
  return j;
}

// ------------------------------------------------------------ writeTextAtomic
TEST_CASE("sync_job: writeTextAtomicWritesAndOverwrites", "[sync_job]")
{
  const fs::path p = uniquePath(".json");
  std::string err;
  REQUIRE(writeTextAtomic(p, "hello", &err));
  CHECK(slurp(p) == "hello");
  CHECK(!fs::exists(withTmp(p))); // the temp file was renamed over the target

  REQUIRE(writeTextAtomic(p, "a second, longer text", &err));
  CHECK(slurp(p) == "a second, longer text");
  CHECK(!fs::exists(withTmp(p)));

  std::error_code ec;
  fs::remove(p, ec);
}

TEST_CASE("sync_job: writeTextAtomicFailsWhenTheFolderIsMissing", "[sync_job]")
{
  const fs::path p = uniquePath("_no_such_folder") / "edits.json";
  std::string err;
  CHECK(!writeTextAtomic(p, "x", &err));
  CHECK(err == "couldn't write its saved edits");
  CHECK(!fs::exists(p));
  CHECK(!fs::exists(withTmp(p)));
}

TEST_CASE("sync_job: writeTextAtomicFailsWhenTheTargetIsAFolder", "[sync_job]")
{ // the rename cannot replace a directory: the call fails, says why, and
  // leaves no .tmp behind
  const fs::path dir = uniquePath("_dir");
  REQUIRE(fs::create_directory(dir));
  std::string err;
  CHECK(!writeTextAtomic(dir, "x", &err));
  CHECK(!err.empty());
  CHECK(fs::is_directory(dir));
  CHECK(!fs::exists(withTmp(dir)));
  std::error_code ec;
  fs::remove_all(dir, ec);
}

// ------------------------------------------------------------ runSyncJob
TEST_CASE("sync_job: emptyBatchGivesNoItems", "[sync_job]")
{
  auto look = runSyncJob(makeJob({}), WorkerCancel{});
  REQUIRE(look.has_value());
  CHECK(look->items.empty());
  CHECK(!look->metaOnly);

  auto meta = runSyncJob(makeJob({}, /*metaOnly=*/true), WorkerCancel{});
  REQUIRE(meta.has_value());
  CHECK(meta->items.empty());
  CHECK(meta->metaOnly);
}

TEST_CASE("sync_job: unopenablePictureIsSkippedWithAReason", "[sync_job]")
{ // no sidecar and no readable picture: the size can't be learned, so the
  // picture is skipped; one outcome per path, in order, nothing written
  const std::string a = missingPath(), b = missingPath();
  SidecarCleanup ca(a), cb(b);
  auto res = runSyncJob(makeJob({a, b}), WorkerCancel{});
  REQUIRE(res.has_value());
  REQUIRE(res->items.size() == 2);
  CHECK(res->items[0].path == a);
  CHECK(res->items[1].path == b);
  for (const SyncOutcome &o : res->items)
  {
    CHECK(!o.ok);
    CHECK(o.error.starts_with("couldn't open it: "));
  }
  CHECK(!fs::exists(ca.path()));
  CHECK(!fs::exists(cb.path()));
}

TEST_CASE("sync_job: emptyMetaPatchWithoutSidecarIsANoOp", "[sync_job]")
{ // nothing to record and no file to change: succeeds without even decoding
  // (the picture does not exist here), and creates no sidecar
  const std::string p = missingPath();
  SidecarCleanup c(p);
  auto res = runSyncJob(makeJob({p}, /*metaOnly=*/true), WorkerCancel{});
  REQUIRE(res.has_value());
  REQUIRE(res->items.size() == 1);
  CHECK(res->items[0].path == p);
  CHECK(res->items[0].ok);
  CHECK(res->items[0].error.empty());
  CHECK(!fs::exists(c.path()));
}

TEST_CASE("sync_job: emptySidecarIsSkippedAndKept", "[sync_job]")
{ // a sidecar that exists but is unusable is never "absent": rebuilding it from
  // nothing would lose that picture's crop and masks. It is skipped with a
  // reason, the file is left alone, and the rest of the batch carries on.
  TempFile pic(makePng(8, 6, 8), ".png");
  const std::string good = pic.str();
  SidecarCleanup c(good);
  { std::ofstream(c.path(), std::ios::binary | std::ios::trunc); } // zero bytes

  const std::string before = missingPath(), after = missingPath();
  SidecarCleanup cb(before), ca(after);
  auto res = runSyncJob(makeJob({before, good, after}), WorkerCancel{});
  REQUIRE(res.has_value());
  REQUIRE(res->items.size() == 3); // the middle one did not end the batch
  CHECK(res->items[0].path == before);
  CHECK(res->items[1].path == good);
  CHECK(res->items[2].path == after);
  CHECK(!res->items[1].ok);
  CHECK(res->items[1].error == "its saved edits file is empty");
  CHECK(res->items[0].error.starts_with("couldn't open it: "));
  CHECK(res->items[2].error.starts_with("couldn't open it: "));
  CHECK(fs::exists(c.path()));
  CHECK(fs::file_size(c.path()) == 0); // not replaced
  CHECK(!fs::exists(withTmp(c.path())));
}

TEST_CASE("sync_job: syncsALookIntoANewSidecar", "[sync_job]")
{
  TempFile pic(makePng(8, 6, 8), ".png");
  const std::string p = pic.str();
  SidecarCleanup c(p);
  REQUIRE(!fs::exists(c.path()));

  auto first = runSyncJob(makeJob({p}), WorkerCancel{}); // decodes once to learn the size
  REQUIRE(first.has_value());
  REQUIRE(first->items.size() == 1);
  INFO("error: " << first->items[0].error);
  CHECK(first->items[0].ok);
  CHECK(first->items[0].error.empty());
  REQUIRE(fs::exists(c.path()));
  CHECK(fs::file_size(c.path()) > 0);
  CHECK(!fs::exists(withTmp(c.path())));

  // with a sidecar in place the picture is not needed any more: delete it and
  // sync again, the saved edits are rewritten from the sidecar alone
  std::error_code ec;
  fs::remove(pic.path(), ec);
  auto second = runSyncJob(makeJob({p}), WorkerCancel{});
  REQUIRE(second.has_value());
  REQUIRE(second->items.size() == 1);
  INFO("error: " << second->items[0].error);
  CHECK(second->items[0].ok);
  CHECK(fs::file_size(c.path()) > 0);
}

TEST_CASE("sync_job: supersededBatchStillRunsToTheEnd", "[sync_job]")
{ // "a LatestWorker but never cancelled": the job ignores its Cancel, so a stale
  // generation does not cut the batch short
  std::atomic<uint64_t> latest{9};
  const std::string a = missingPath(), b = missingPath(), c = missingPath();
  SidecarCleanup ca(a), cb(b), cc(c);
  auto res = runSyncJob(makeJob({a, b, c}), WorkerCancel{&latest, 1});
  REQUIRE(res.has_value());
  CHECK(res->items.size() == 3);
}

// ------------------------------------------------------------ SyncWorker
TEST_CASE("sync_worker: runsABatch", "[sync_job][threaded]")
{
  const std::string a = missingPath(), b = missingPath();
  SidecarCleanup ca(a), cb(b);
  Latch notified;
  SyncWorker w(runSyncJob);
  w.setNotify([&] { notified.signal(); });
  w.submit(makeJob({a, b}));
  CHECK(w.outstanding());
  CHECK(notified.waitFor(1));
  auto r = w.collect();
  REQUIRE(r.has_value());
  REQUIRE(r->items.size() == 2);
  CHECK(r->items[0].path == a);
  CHECK(r->items[1].path == b);
  CHECK(!r->items[0].ok);
  CHECK(!w.outstanding());
  CHECK(!w.collect().has_value()); // delivered once
  w.shutdown();
  CHECK(notified.count() == 1);
}

TEST_CASE("sync_worker: metaOnlyFlagTravelsWithTheResult", "[sync_job][threaded]")
{
  const std::string p = missingPath();
  SidecarCleanup c(p);
  SyncWorker w(runSyncJob);
  w.submit(makeJob({p}, /*metaOnly=*/true));
  auto wr = w.waitForLatest();
  CHECK(wr.status == SyncWorker::WaitStatus::completed);
  REQUIRE(wr.value.has_value());
  CHECK(wr.value->metaOnly);
  REQUIRE(wr.value->items.size() == 1);
  CHECK(wr.value->items[0].ok);
  w.shutdown();
}

} // namespace sync_job_cases
