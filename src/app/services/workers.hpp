// app/services/workers.hpp - every background worker of the editor, owned in one place.
//
// There is exactly one Workers per App (app/app.hpp), so each worker has one
// thread, one queue and one "busy" answer however many files include this
// header. The job types and job functions (the part that is pure and testable)
// live in engine/workers/*.hpp; the UI-thread glue that collects their results
// is in the controllers.
//
// State must not depend on workers, so anything that needs both (for example
// showPreview, app/services/preview.hpp) lives in app/services/.
#pragma once
#include <functional>
#include <string>

#include "engine/io/image_meta.hpp" // exifOrientationOf
#include "engine/workers/decode_job.hpp"
#include "engine/workers/export_worker.hpp"
#include "engine/workers/geometry_job.hpp"
#include "engine/workers/lut_preview_worker.hpp"
#include "engine/workers/lut_resolve_job.hpp"
#include "engine/workers/render_job.hpp"
#include "engine/workers/segment_job.hpp"
#include "engine/workers/sync_job.hpp"
#include "engine/workers/thumb_worker.hpp"

// Thread model: every worker is driven from the UI thread only (see each
// worker's header); the notify callback is the one thing that crosses threads.
//
// Member order matters. Members are destroyed in reverse order, and a worker's
// destructor joins its thread, so `sam` (declared first) outlives the segment
// worker that borrows it. Anything the notify callback captures (the LiteUI
// window) must outlive these threads: call shutdown() before it goes away.
struct Workers {
  Workers() = default;
  Workers(const Workers &) = delete; // threads, mutexes and a `this` capture
  Workers &operator=(const Workers &) = delete;
  ~Workers() { shutdown(); }

  SamEngine sam; // borrowed by `segment`: keep it declared BEFORE it

  RenderWorker render{runRenderJob};
  GeometryWorker geometry{runGeometryJob};
  DecodeWorker decode;
  SegmentWorker segment{[this](SegmentRequest &&req, WorkerCancel c) {
    return runSegmentJob(sam, std::move(req), c);
  }};
  SyncWorker sync{runSyncJob};
  ExportWorker exporter;
  // Thumbnails are turned upright with the editor's own EXIF reader.
  ThumbWorker thumb{[](const std::string &path) {
    return exifOrientationOf(path);
  }};
  LutPreviewWorker lutPreview;
  LutResolveWorker lutResolve{runLutResolveJob}; // the open picture's LUT table

  // One callback for all nine: a finished job wakes the (otherwise sleeping)
  // event loop. Safe to call at any time (each worker copies it under its own
  // lock); normally once at startup.
  void setNotify(const std::function<void()> &wake) {
    render.setNotify(wake);
    geometry.setNotify(wake);
    decode.setNotify(wake);
    segment.setNotify(wake);
    sync.setNotify(wake);
    exporter.setNotify(wake);
    thumb.setNotify(wake);
    lutPreview.setNotify(wake);
    lutResolve.setNotify(wake);
  }

  // Stops and joins every worker thread. After this no notify callback runs
  // again. Idempotent; the destructor calls it too.
  void shutdown() {
    render.shutdown();     // abandons the render in flight
    geometry.shutdown();   // ditto
    decode.shutdown();     // waits out a decode still running (can't be cancelled)
    thumb.shutdown();
    segment.shutdown();
    sync.shutdown();       // finishes the batch it is writing
    exporter.shutdown();   // abandons the picture it is rendering
    lutPreview.shutdown();
    lutResolve.shutdown(); // finishes the file it is reading
  }
};


// The segmentation engine's label for the Object panel (any thread).
