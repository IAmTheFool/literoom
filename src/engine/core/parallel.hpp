// parallel.hpp - run the pieces of one job on several threads (plan.md Phase 1 step 7).
//
//   par::forEach(tasks, workers, [&](int task, int worker) { ... });
//
// Every task runs exactly once; `worker` (0 .. workers-1) names the thread running it, so a body can keep
// its scratch buffers in an array indexed by it, no locking. The calling thread is worker 0. The call
// returns when every task is done, and if a body throws the first exception is rethrown after all
// threads have stopped. Threads are made for the call and joined at its end: a render is tens of
// milliseconds or more, a thread costs about 30 microseconds, and nothing outlives the job.
//
// How many threads: all of the machine's, or the LITEROOM_THREADS environment variable, or par::setThreads(n)
// (tests, benchmarks; 1 = never start a thread). The result of a job must not depend on any of this.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

namespace par
{
  inline std::atomic<int> &threadSetting()
  {
    static std::atomic<int> n{0};
    return n;
  }
  inline void setThreads(int n) { threadSetting().store(n); } // 0 = automatic

  inline int hardwareThreads()
  {
    static const int n = []
    {
      if (const char *e = std::getenv("LITEROOM_THREADS"))
        if (const int v = std::atoi(e); v > 0)
          return std::min(v, 64);
      const unsigned hw = std::thread::hardware_concurrency();
      return hw ? static_cast<int>(std::min(hw, 64u)) : 1;
    }();
    return n;
  }

  // How many workers a job of `tasks` pieces gets: not more than `cap`, the pieces or the threads allowed.
  // Call it once, size per-worker scratch with it, and pass the same number to forEach.
  inline int workersFor(int tasks, int cap = 64)
  {
    const int setting = threadSetting().load();
    const int limit = setting > 0 ? setting : hardwareThreads();
    return std::max(1, std::min({limit, tasks, cap}));
  }

  template <class Body>
  void forEach(int tasks, int workers, Body &&body)
  {
    if (tasks <= 0)
      return;
    workers = std::max(1, std::min(workers, tasks));
    if (workers == 1)
    {
      for (int t = 0; t < tasks; ++t)
        body(t, 0);
      return;
    }
    std::atomic<int> next{0};
    std::atomic<bool> failed{false};
    std::exception_ptr error;
    std::mutex errorMutex;
    const auto run = [&](int worker)
    {
      try
      {
        for (int t = next.fetch_add(1); t < tasks && !failed.load(std::memory_order_relaxed); t = next.fetch_add(1))
          body(t, worker);
      }
      catch (...)
      {
        std::lock_guard<std::mutex> lock(errorMutex);
        if (!error)
          error = std::current_exception();
        failed.store(true);
      }
    };
    std::vector<std::thread> pool;
    pool.reserve(static_cast<size_t>(workers - 1));
    try
    {
      for (int w = 1; w < workers; ++w)
        pool.emplace_back(run, w);
    }
    catch (...) // the system would not start more: the ones that did start, and this thread, do all of it
    {
    }
    run(0);
    for (std::thread &t : pool)
      t.join();
    if (error)
      std::rethrow_exception(error);
  }
} // namespace par
