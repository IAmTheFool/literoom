// engine/workers/lut_resolve_job.hpp - the LUT resolve worker's job: turn a LutRef into its
// table (reading and parsing the .cube file the first time) off the UI thread.
//
// The engine never reads files: AdjustmentSet::buildRenderParams is handed the table. The
// UI thread cannot read it either (a 65^3 cube is ~6 MB of text), so it asks this worker
// and renders without the LUT until the answer comes back (see resolveCurrentLut in
// app/services/lut_queries.hpp). The answer also lands in the library's cache
// (acquireLut), so a later peekLut sees it.
//
// Pure: no editor state, no LiteUI calls. The one LutResolveWorker lives in `Workers`.
#pragma once
#include <cstdint>
#include <optional>
#include <utility>

#include "engine/color/lut3d.hpp"
#include "engine/io/lut_library.hpp"
#include "engine/workers/latest_worker.hpp"

struct LutResolveJob
{
  LutRef ref;
  uint64_t epoch = 0; // the caller's cache epoch when it asked; handed back untouched
};
struct LutResolveResult
{
  LutRef ref;
  uint64_t epoch = 0;
  LutResolved resolved;
};

// Worker thread only. A newer request supersedes this one (LatestWorker drops its
// result), but a file read cannot be interrupted, so it always runs to the end.
inline std::optional<LutResolveResult> runLutResolveJob(LutResolveJob &&job, WorkerCancel)
{
  LutResolved r = acquireLut(job.ref);
  return LutResolveResult{std::move(job.ref), job.epoch, std::move(r)};
}

using LutResolveWorker = LatestWorker<LutResolveJob, LutResolveResult>;
