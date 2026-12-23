// engine/workers/decode_job.hpp - opening a file: the background decode job.
//
// Decoding a big PNG/JPEG takes
// long enough to freeze the window, so it runs on its own thread. Same contract
// as the render and geometry workers: submit() supersedes any earlier request,
// the finished result is parked until the UI thread collect()s it, and the
// notify callback wakes the sleeping event loop. Until the result lands the
// previously open image stays fully usable; nothing about the editor state
// changes until EditorController::adoptDecoded() swaps the new file in. The
// one DecodeWorker lives in `Workers` (app/services/workers.hpp).
//
// A decode already running can't be interrupted (the image libraries have no
// cancel hook), so opening a second file queues behind it and the first
// file's result is simply dropped when it finishes.
//
// Failure handling: a decode that throws (std::bad_alloc on a huge picture, a
// library exception on a corrupt one) must not become an exception on the UI
// thread: LatestWorker would park it and rethrow it from collect(), where the
// open-file code expects an ordinary "couldn't open it" result instead. So the
// job catches it and reports it the way every other failure is reported: an
// empty `image` plus `error`. The previously open picture stays open.
#pragma once
#include <exception>
#include <memory>
#include <new>
#include <optional>
#include <string>

#include "engine/core/image16.hpp"
#include "engine/io/image_meta.hpp"   // exifOrientationOf
#include "engine/io/image_source.hpp" // openUpright
#include "engine/io/virtual_copy.hpp" // vcImageOf
#include "engine/render/pv2_adjust.hpp"  // Pv2Source
#include "liteui.hpp"
#include "engine/workers/latest_worker.hpp"

struct DecodeJob {
  std::string path;
};
struct DecodeResult {
  std::string path;
  std::shared_ptr<Image16> image; // upright, 16 bits per channel; null on
                                  // failure (an 8-bit file is widened exactly)
  std::string error;              // library message when image is null
  std::shared_ptr<Pv2Source> pv2; // a RAW: the linear picture behind `image` (else null)
};

// Worker thread only. Always returns a value (a failure is an empty `image`
// plus `error`): a decode can't be cancelled part-way.
inline std::optional<DecodeResult> runDecodeJob(DecodeJob &&job, WorkerCancel) {
  DecodeResult r;
  r.path = job.path;
  try {
    const std::string real = vcImageOf(job.path); // a copy decodes its picture
    // A camera's rotation (EXIF) is applied here, once: from now on the
    // picture is upright everywhere (editor, masks, saved edits, export). Every
    // file comes back as an Image16 (a 16-bit PNG at full precision, anything
    // else widened exactly): the editor has ONE picture chain. See
    // engine/io/image_source.hpp.
    if (auto opened = image_source::openUpright(real, exifOrientationOf(real),
                                                &r.error)) {
      if (opened->image) {
        r.image = std::move(opened->image);
        r.pv2 = std::move(opened->pv2);
      }
      else if (r.error.empty())
        r.error = "couldn't open it"; // opened, but with no picture in it
    }
  } catch (const std::bad_alloc &) {
    r.image.reset();
    r.error = "not enough memory to open this picture";
  } catch (const std::exception &e) {
    r.image.reset();
    r.error = e.what();
    if (r.error.empty())
      r.error = "unexpected error";
  } catch (...) {
    r.image.reset();
    r.error = "unexpected error";
  }
  return r;
}

// LatestWorker plus the UI-thread bookkeeping of which file is being decoded.
class DecodeWorker : public LatestWorker<DecodeJob, DecodeResult> {
public:
  DecodeWorker() : LatestWorker<DecodeJob, DecodeResult>(runDecodeJob) {}

  void submit(std::string path) {
    pendingPath_ = path;
    LatestWorker<DecodeJob, DecodeResult>::submit(DecodeJob{std::move(path)});
  }

  // The file the newest request is decoding (UI thread; valid while
  // outstanding()).
  const std::string &pendingPath() const { return pendingPath_; }

private:
  std::string pendingPath_; // UI thread only
};
