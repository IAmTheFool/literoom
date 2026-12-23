// engine/workers/render_job.hpp - the render worker's job: the full-resolution pixel
// pass, run off the UI thread so releasing a slider on a 24-megapixel photo
// doesn't freeze the window.
//
// This part is pure: no editor state, no LiteUI
// calls. Its only inputs are an immutable source image and a RenderParams copy;
// its only output is the result LatestWorker parks. Because nothing here
// defines an object, any file may include it; the one RenderWorker lives in
// `Workers` (app/services/workers.hpp). The UI-thread glue (adoptFullRender,
// collectFullRender, ...) is EditorController.
//
// Stale work is handled by LatestWorker's generation number: the running render
// polls it (see renderToDisplay) and abandons itself within a few milliseconds of
// being superseded, so jobs are never queued up.
#pragma once
#include <memory>
#include <optional>

#include "engine/core/image16.hpp"
#include "engine/edit/render_params.hpp"
#include "liteui.hpp"
#include "engine/render/pv2_adjust.hpp"
#include "engine/render/render.hpp"
#include "engine/workers/latest_worker.hpp"

struct RenderJob {
  std::shared_ptr<const Image16> src; // EditorState::source (never modified)
  RenderParams params;
  OutputTransform output; // the picture -> the display (immutable, shared)
  // A RAW: `src` is only its neutral development. The job renders the linear picture with these
  // settings first (on the worker, so the UI never waits for it) and runs `params` on the result.
  std::shared_ptr<const Pv2Source> pv2;
  pv2::Params pv2Params;
};
struct RenderResult {
  std::shared_ptr<CanvasImage> image;
  std::shared_ptr<CanvasImage> analysis; // the same picture in its own space; null when nothing converted
};

// Worker thread only. A render that throws is stored by LatestWorker and
// rethrown from collect(); collectFullRender catches it there.
inline std::optional<RenderResult> runRenderJob(RenderJob &&job,
                                                WorkerCancel c) {
  if (!job.src)
    return std::nullopt; // nothing to render (never superseded: no result)
  std::shared_ptr<const Image16> src = job.src;
  if (job.pv2)
  {
    src = job.pv2->render(false, job.pv2Params);
    if (c.cancelled())
      return std::nullopt; // superseded while PV2 ran
  }
  DisplayRender r = renderToDisplayEx(*src, job.params, c.latest, c.gen, job.output);
  if (!r.display)
    return std::nullopt; // abandoned part-way: superseded
  return RenderResult{std::move(r.display), std::move(r.analysis)};
}

// `src` in a submitted RenderJob must never be modified afterwards (the
// editor's source images are replaced, never edited in place).
using RenderWorker = LatestWorker<RenderJob, RenderResult>;
