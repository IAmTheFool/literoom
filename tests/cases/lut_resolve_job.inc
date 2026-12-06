// engine/workers/lut_resolve_job.hpp: the LUT is read on the worker thread, the answer comes
// back to the caller, and the library's cache is filled as a side effect.
#include "engine/workers/lut_resolve_job.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>

namespace lut_resolve_job_cases
{
namespace fs = std::filesystem;

// Waits (bounded) for the worker's one result.
static std::optional<LutResolveResult> waitFor(LutResolveWorker &w)
{
  const auto t0 = std::chrono::steady_clock::now();
  while (std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20))
  {
    if (auto r = w.collect())
      return r;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return std::nullopt;
}

struct Folder
{
  fs::path dir;
  Folder()
  {
    static int n = 0;
    dir = fs::temp_directory_path() /
          ("literoom_resolve_job_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
           "_" + std::to_string(n++));
    fs::create_directories(dir);
    lutDirOverride() = u8ToString(dir);
    clearLutCache();
  }
  ~Folder()
  {
    lutDirOverride().clear();
    clearLutCache();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  void put(const std::string &name, const std::string &text) const
  {
    std::ofstream f(dir / (name + ".cube"), std::ios::binary);
    f << text;
  }
};
} // namespace lut_resolve_job_cases

TEST_CASE("lut_resolve_job: readsOnTheWorkerAndFillsTheCache", "[lut_resolve_job][threaded]")
{
  using namespace lut_resolve_job_cases;
  Folder f;
  f.put("Id", "LUT_3D_SIZE 2\n0 0 0\n1 0 0\n0 1 0\n1 1 0\n0 0 1\n1 0 1\n0 1 1\n1 1 1\n");
  LutResolveWorker w{runLutResolveJob};

  CHECK(!peekLut(LutRef{"Id", 0}).has_value()); // cold: nothing read yet
  w.submit(LutResolveJob{LutRef{"Id", 0}, 9});
  const auto r = waitFor(w);
  REQUIRE(r.has_value());
  CHECK((r->ref.name == "Id" && r->epoch == 9)); // the caller's bookkeeping comes back untouched
  CHECK((r->resolved.status == LutStatus::Ok && r->resolved.lut && r->resolved.lut->size == 2 && r->resolved.hash != 0));
  // ...and the cache holds the very same table, so a peek on the UI thread finds it.
  const auto hit = peekLut(LutRef{"Id", 0});
  CHECK((hit && hit->lut == r->resolved.lut));
  w.shutdown();
}

TEST_CASE("lut_resolve_job: failuresAreAnswersToo", "[lut_resolve_job][threaded]")
{
  using namespace lut_resolve_job_cases;
  Folder f;
  f.put("Bad", "LUT_3D_SIZE 2\n1 2\n");
  LutResolveWorker w{runLutResolveJob};

  w.submit(LutResolveJob{LutRef{"nowhere", 0}, 1});
  auto r = waitFor(w);
  REQUIRE(r.has_value());
  CHECK((r->resolved.status == LutStatus::Missing && !r->resolved.lut));

  w.submit(LutResolveJob{LutRef{"Bad", 0}, 2});
  r = waitFor(w);
  REQUIRE(r.has_value());
  CHECK((r->resolved.status == LutStatus::Unreadable && !r->resolved.lut && r->epoch == 2));

  w.submit(LutResolveJob{LutRef{}, 3}); // an empty reference resolves to nothing
  r = waitFor(w);
  REQUIRE(r.has_value());
  CHECK((r->resolved.status == LutStatus::None && !r->resolved.lut));
  w.shutdown();
}
