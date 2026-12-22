// engine/workers/raw_decode_job.hpp - background RAW decode (only with LITEROOM_RAW). Same "latest
// request wins" contract as decode_job.hpp; unlike that one, a running decode can be cancelled.
// Not used by the app yet: PV2 cannot render an ImageHalf until plan.md Phase 1 steps 4 and 5.
#pragma once
#ifdef LITEROOM_RAW

#include <optional>
#include <string>
#include <utility>

#include "engine/raw/raw_decode.hpp"
#include "engine/workers/latest_worker.hpp"

struct RawDecodeJob
{
  std::string path;
  raw::Quality quality = raw::Quality::full;
};
struct RawDecodeResult
{
  std::string path;
  raw::Quality quality = raw::Quality::full;
  raw::Decoded decoded;
};

inline std::optional<RawDecodeResult> runRawDecodeJob(RawDecodeJob &&job, WorkerCancel c)
{
  RawDecodeResult r;
  r.decoded = raw::decode(job.path, job.quality, raw::Cancel{c.latest, c.gen});
  if (c.cancelled())
    return std::nullopt;
  r.path = std::move(job.path);
  r.quality = job.quality;
  return r;
}

class RawDecodeWorker : public LatestWorker<RawDecodeJob, RawDecodeResult>
{
public:
  RawDecodeWorker() : LatestWorker<RawDecodeJob, RawDecodeResult>(runRawDecodeJob) {}
};

#endif // LITEROOM_RAW
