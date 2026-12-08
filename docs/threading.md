# Threading

Slow work (rendering a big photo, rotating it, decoding a file, running the AI model, making thumbnails, syncing settings onto other pictures, exporting a batch of pictures, previewing 3D LUTs) happens on background threads so the window never freezes. This page explains the one pattern almost all of it uses, the eight workers, and the rules that keep it safe.

## The problem "latest wins" solves

When you drag a slider, the UI asks for a new render many times a second. If each request were queued, the editor would fall further and further behind and then spend seconds drawing results nobody wants. What you actually want is: **only the newest request matters.** Older work should be abandoned as soon as possible.

`latest_worker.hpp` implements exactly that, once, as a reusable class: `LatestWorker<Job, Result>`.

## How `LatestWorker` works

Every request gets a **generation number**. Think of it as a ticket number that only ever goes up.

1. **`submit(job)`** bumps the generation, stores the job (replacing one that was still waiting), and wakes the thread. The thread itself is created lazily, the first time you submit.
2. **The running job can check whether it was superseded.** It receives a `WorkerCancel` with the newest generation number, and calls `cancelled()` (or passes `latest` and `gen` to the routine it calls). If the number has moved on, it returns "abandoned" (`std::nullopt`) and its result is thrown away.
3. **A finished result is re-checked under a lock** before it is parked. If `invalidate()` ran while the job was finishing, the result is dropped instead of delivered. A stale result is never handed to the UI.
4. **`notify()` is called outside the lock** once a result is parked. In the app it calls `ui.wake()`, which is safe from any thread and wakes the otherwise sleeping event loop. A job that returns "abandoned" parks nothing and notifies nothing.
5. **The UI collects the result.** `collect()` is non-blocking and returns the result of the newest request if it is ready. `waitForLatest()` blocks; the app no longer calls it from the UI thread (export used to), and the tests use it.

Other calls you will see:

| Call | Meaning |
|---|---|
| `invalidate()` | Forget whatever is waiting or running; its result will never be taken. |
| `outstanding()` | True from `submit()` until its result is taken or invalidated. |
| `waitForLatest()` | Blocks until the request that is newest *at the time of the call* finishes. Returns a `WaitResult` whose `status` is `completed` (value in `value`), `cancelled` (superseded, invalidated, shut down, or the job returned "abandoned"), or `failed` (the job threw; the exception is in `error`). A newer `submit()` during the wait makes it return `cancelled`; it does not switch to the newer request. With nothing outstanding it returns `cancelled` at once. |
| `shutdown()` | Stop and join the thread. Blocks until a job that ignores cancellation finishes. After it returns, `notify` never runs again. |
| `setNotify(fn)` | May be called at any time. The worker copies the callback under the lock and calls the copy outside it. Normally set once at startup (see "Worker ownership" below). |

An exception thrown by a job is parked like a result and **rethrown from `collect()`** on the UI thread (or returned as `failed` from `waitForLatest()`). Jobs whose callers have no catch site (decode, segment, sync) therefore catch their own exceptions and report them inside the result.

The class has no UI or editor dependency, so it is tested with plain integers.

## The rule that makes it safe

> Everything public is called from **one** thread, the UI thread. The worker thread only runs the job function and touches the parked result.

(`waitForLatest()` may also be called from a helper thread; that is why `outstanding_` is atomic.)

A job must therefore be a **pure function of its inputs**. It gets an immutable picture and a *copy* of the parameters. It never reads `state`, never calls the LiteUI window and widget API, and never touches the `AdjustmentSet`, which the UI thread keeps changing. (The free decoder functions such as `liteui_image::decodeFile` are fine on a worker, and `LiteUI::wake()` is the one LiteUI member that is safe from any thread.)

One qualification: the segmentation job keeps per-image state (the loaded model, which backend is in use, the encoded image embedding) in a `SamEngine` object. Only the segment worker's thread ever calls `SamEngine::segment()`, and the encoder cache is keyed by the image (`imageKey`, which is `state.imageSerial`), so a new picture never reuses a stale one. The one value the UI reads back from the engine, the label shown in the Object panel (`getSegInfo()`), goes through a mutex-guarded string.

This is also why the editor never edits images in place: a render job holds a pointer to `source`, and that pointer must stay valid and unchanged for as long as the job runs. The shared neighbor-plane caches (see below) rest on the same promise: they are keyed by the picture's serial (`Image16::serial()`) and size, so a tool that edited pixels in place would have to call `Image16::touch()` on that picture afterwards (and never while a render job is still reading it).

## Worker ownership

All eight workers live in one object, `Workers`, in `app/workers.hpp`, reached through `workers()` (created on first use, thread-safe). Job types and job functions, the pure and testable part, live in `workers/*.hpp`; the UI-thread glue that reads and writes `state` stays in `app/*.hpp`.

- **Member order matters.** Members are destroyed in reverse order and a worker's destructor joins its thread, so `SamEngine sam` is declared *before* the segment worker that borrows it.
- **One callback for all.** `workers().setNotify(fn)` hands the same wake-up to every worker. `main()` wires it to `ui.wake()` right after creating the window.
- **Shutdown.** `LiteUI::wake()` may only be called while the `LiteUI` object exists. `main()` declares a `WorkersShutdownGuard` right after the window and the notify wiring; members are destroyed in reverse order, so the guard's destructor runs first and calls `workers().shutdown()` (every worker's `shutdown()`, idempotent) before the window is destroyed. That covers a normal return and an exception alike. `shutdown()` of the decode worker waits out a decode that is still running (decodes can't be cancelled), the sync worker's finishes the batch it is writing, and the render, geometry, export and LUT preview workers abandon the picture they are on.

## The eight workers

| Worker | Job | Can it be cancelled? | Notes |
|---|---|---|---|
| **Render** | Full-resolution `renderToDisplay()` of `source` (an `Image16`) using a `RenderParams` copy. | Yes, checked between 128-row blocks and while building blur planes. | Started after an adjustment-only change on a large photo whose size hasn't changed: a slider release, undo, redo and so on. |
| **Geometry** | The whole pipeline: orient → straighten → crop → render, from `original` (an `Image16`). | Yes, between stages, every 64 rows of the straighten, and between render blocks. | Used for rotate/straighten/crop on large photos. See below. |
| **Decode** | Open a PNG/JPEG file through `image_source::openUpright` and apply its EXIF rotation. A truncated PNG is refused; every file comes back as an `Image16` (`DecodeResult::image`): a 16-bit PNG at full precision, anything else widened exactly. | **No.** The image libraries have no cancel hook. | A second "open" queues behind a running decode; the first result is simply dropped. The file is decoded **once**, straight into the picture's own memory, so this thread holds the picture once (the whole file is read into memory first, too; see [architecture.md](architecture.md#16-bit-pictures)). A failure (including `std::bad_alloc`) comes back as an empty `image` plus `error`, never as an exception. |
| **Segment** | Object selection: MobileSAM if available, otherwise the color-grow stand-in. | Partly. The stand-in can be cancelled at any time; MobileSAM's encode step can't be interrupted, so a superseded result is discarded after encoding. | Also does a "prefetch" job that only encodes the image, to warm up the model. Which engine is used is decided once, on the first job, and kept (a model load that throws counts as "unavailable"). Per-image state lives in `SamEngine` (see the rule above). Failures come back as `SegmentResult::error`. |
| **Thumbnail** | Decode, orient and shrink each picture of the folder. | Not applicable (it is a queue). | **Different design**, see below. |
| **Sync** | Write one look into the sidecars of the pictures picked in the filmstrip (Sync Settings), or apply one rating / flag / color label change to them (a batch rating). | **No.** It always finishes its batch. | A `LatestWorker` used as a one-shot batch, see below. |
| **Export** | Batch export: render each picked picture from its own saved edits and write it to one folder; or the single export of the open picture, from memory. | **Yes.** Stop Export drops the queue and abandons the picture in flight (checked between render blocks and every 64 rows of the straighten). | A FIFO like Thumbnail, with `cancel()`; see below. |
| **LUT previews** | For each LUT file of the library: parse it and render the open picture, at thumbnail size, with that LUT. | **Yes.** A new job drops the old one and abandons the picture in flight (checked between render blocks). | A FIFO with generations: several results per job, only the newest job counts; see below. |

The first four and Sync are `LatestWorker`s; Thumbnail and Export are FIFO queues, and so is LUT previews (with a generation counter added, see below). Jobs that cannot be cancelled simply always return a value (a failure value, if need be).

**No exception may leave a worker thread.** An uncaught exception in a `std::jthread` is `std::terminate`. Every hand-written worker (Thumbnail, Export, LUT previews) guards each item on its own, so one bad file becomes a failed outcome and the rest of the batch carries on; each also has a backstop `try` around the loop body so its busy flag cannot get stuck.

**Decoding is safe from several workers at once.** The decode, thumbnail, Sync and export workers can all be inside LiteUI's decoders at the same moment (a folder being thumbnailed while a batch exports and a picture opens), and they all reach them through `image_source`. `probeFile`, `decodeFileInto`, `decodeFileBuffer` and `decodeFile` keep no mutable shared state (the allocator a caller passes to `decodeFileInto` runs on the calling worker's own thread, inside the call): every call has its own libpng / libjpeg structures (their error `longjmp` stays inside the call), the only shared data are `const` lookup tables (built on first use, which C++ makes thread-safe), and on Windows each call sets up and releases its own COM apartment for WIC (`WicCom`). None of them can be cancelled or told to stop; that is why the decode job has no cancel hook (see its row above).

### Virtual copies and the workers

A virtual copy is another set of edits for the same file, identified by a path with a `|vc<n>` marker (see [sidecar-format.md](sidecar-format.md#virtual-copies)). Workers see only that string, so the rule is: **a worker that needs the real file calls `vcImageOf(path)` first.** The decode worker does (`runDecodeJob`), as does the Sync batch when it must learn a picture's size. The thumbnail worker skips decoding for copies altogether (see below), and the other workers never touch files.

Switching between copies of the picture that is already open needs **no decode**: `filmOpenIndex` invalidates the decode worker (a decode of some other file is no longer wanted) and calls `adoptDecoded` directly with a copy of `state.editor.chain.original`, so the usual consequences follow synchronously: the old copy's edits are saved, the render, geometry and segmentation workers are invalidated, and `imageSerial` is bumped. This is safe because the editor never edits images in place and `state.editor.chain.original` is the untouched decoded picture.

### The geometry worker rebuilds everything

A render job can start from `source`, because the source has not changed. A geometry job might be *changing* the source, so it always rebuilds the entire chain from `original`. That wastes some work (an unchanged straighten is redone when only the crop moved), but it keeps a job a pure function of its inputs with nothing that can drift out of sync, and the cost is only latency on a background thread, never a frozen window.

Its result is a `GeometryBundle` containing every geometry-derived field, The UI thread adopts it as **one atomic swap** (`adoptGeometryBundle`), so the picture, the document size and the crop selection always change together.

While a geometry job is running, `state.editor.chain.rotated`, `state.editor.chain.source` and the crop selection still describe the *previous* geometry although the edit state already holds the new one. So `geometryBusy()` is true until the bundle lands, and any edit that measures against those (a second rotate that remaps the crop, Apply Crop) is ignored; their buttons are dimmed to match. The status bar shows "Applying changes..." meanwhile.

### The thumbnail worker is not a `LatestWorker`

Thumbnails are a different kind of work: you want *all* of them, not just the newest. `ThumbWorker` is a plain first-in-first-out queue with no generation numbers:

- `setQueue()` **replaces** what is still to do (the app calls it again whenever the open picture changes, so work always starts next to it).
- The item already in flight finishes.
- Results accumulate until `collect()` drains them.
- `setNotify()` may be called at any time.
- For each file it also reads the saved-edits sidecar (up to 64 MiB, like the editor): whether it holds real edits is what puts the dot on a thumbnail, and the rating, flag and color label in it are what the filmstrip filter uses. A picture that can't be decoded still gets those: the picture and the sidecar are guarded separately, so a failure in one does not cost the facts of the other, and a sidecar that is present but unusable counts as edited. The picture is always decoded as 8-bit (`image_source::decodeForThumb`, which also refuses a truncated PNG or one with a damaged chunk, so such a file gets no thumbnail; a 16-bit PNG is narrowed to the nearest byte, the same 8-bit form the editor shows), and the worker turns it with the orientation function the app injects, so a thumbnail is upright exactly like the editor's picture. A 16-bit PNG is narrowed by the decoder while it is read, so a thumbnail never holds the 16-bit picture (peak about 97 MB for 24 MP, one file at a time).
- **A virtual copy is read for its sidecar only.** Its path carries the `|vc<n>` marker (see [sidecar-format.md](sidecar-format.md#virtual-copies)), so `sidecarFileOf` finds the copy's own file. The worker never decodes it (`Result::thumbSkipped`), because it shows the same picture as its original: `collectThumbJobs` hands the original's raw thumbnail to the copies that follow it, and a failed original is the only failure that counts. A copy that is opened and left gets its own thumbnail like any picture.
- **Stale results are dropped by path.** `collectThumbJobs` looks the result up by file name and compares the full path, so a result for a folder that has been left is ignored.

### The sync worker is a batch that is never superseded

Sync Settings copies the open picture's look onto the other pictures selected in the filmstrip. Those pictures are not open, so there is no `AdjustmentSet` to edit. The job rewrites each one's sidecar file directly (see [sidecar-format.md](sidecar-format.md#syncing-a-look-onto-other-pictures)). A picture with no sidecar yet has its size read once (`image_source::uprightSize`, which reads only the file's header: no pixels are decoded, unless LiteUI's header probe can't read the file, in which case it falls back to a full decode). It is still background work: a batch touches many files, each with a header read, a sidecar read and a sidecar write, possibly on a slow or network disk.

It uses `LatestWorker` for the thread, the parking slot and the wake-up, but not for "newest wins", because dropping a half-finished batch would leave some pictures synced and others not:

- **The job ignores cancellation** and always returns a result: one `SyncOutcome` (path, ok, reason) per picture. A failure on one picture (an unreadable sidecar, a different size, a read-only folder, an exception such as `std::bad_alloc`) is recorded and the batch carries on; every picture the loop has finished is already on disk, so its outcome must not be lost.
- **A sidecar that exists but can't be opened is "unreadable", never "absent".** Treating it as absent would rebuild the sidecar from nothing and rename it over the real file, losing that picture's crop, rotation and masks, so the picture is skipped with a reason.
- **A second sync is refused while one is outstanding**, and `syncBusy()` (`app/sync_busy.hpp`) also makes opening a picture (File > Open, a filmstrip click, the arrow keys), creating or deleting a virtual copy, or opening a folder wait ("Wait for the sync to finish"). Nothing reads a sidecar that is about to be replaced.
- **The open picture is never in the batch.** Its edits live in memory and autosave writes its sidecar; syncing onto it would race with that. It is the *source* of the look, copied on the UI thread by `currentPreset()` when the job is built, so the job holds a plain value and never touches `state`.
- **Writes are temp-file-then-rename** (`writeTextAtomic`), as in `saveSidecar`, so a crash or a full disk cannot leave half a sidecar.
- **Snapshots and copies.** The job rewrites a sidecar through `sidecarReadForRewrite` and `sidecarFileText`, so the picture's named snapshots are carried through unchanged. A selected virtual copy is just another path: its own sidecar is rewritten. The open picture is never in the batch, but its original and its other copies can be, since they are different files.
- **The same worker does batch ratings.** When pictures are selected, a rating / flag / color label command changes the open picture on the UI thread and submits a `metaOnly` job for the other selected pictures: `sidecarPatchMeta` instead of `sidecarSyncLook`, with the same refusals and the same one-batch-at-a-time rule. Its outcomes carry each picture's new meta, so `collectSyncJob()` updates the strip's entries (and sets no "has edits" dot). The choice between setting and clearing is made from the open picture and then applied to every selected picture alike.
- `collectSyncJob()` runs once per frame from `flushPendingAdjust`. It sets the "has edits" dot on each synced picture and shows "Synced N" or "Synced N, skipped M (file: reason)" in the status bar.

### The export worker is a cancellable FIFO of whole pipelines

Batch export (File > Export Selected... / Export All Shown..., or the same buttons in the Export pane) writes many pictures to one folder with the Export pane's settings. The pictures are not open, so like Sync there is no `AdjustmentSet` to read. Unlike Sync, the job needs the *pixels* too, so `exportPicture()` (in `export_worker.hpp`) is the whole per-picture pipeline as a pure function of the path and the settings:

1. Open `vcImageOf(path)` through `image_source::openUpright` with its EXIF rotation (the same call the decode worker makes: a truncated or corrupt PNG is refused, with the message the editor shows, and every file comes back as an `Image16`), so the picture is the same upright "original" the saved edits were made against.
2. Read the picture's sidecar from disk into a **local** `AdjustmentSet` (`setOriginalSize`, then `loadJson`; see `exportLoadEdits`). The editor's set is never touched. A missing sidecar is normal (the picture exports unedited); one that exists but can't be used (damaged, newer, too big, written for a different size, or using a LUT that the LUT library no longer has) **skips that picture with a reason**, where the editor would open it clean. Silently exporting an unedited picture in the middle of a batch would be worse.
3. The geometry worker's chain from the original: `orientImage`, `rotateArbitrary`, `cropImage`, then `renderForExport()` (`workers/export_render.hpp`) with `buildRenderParams()`: `renderToDisplay` for 8-bit output, or `renderToImage16` when 16-bit output is wanted (a PNG with the 16-bit option on). Intermediate pictures are released before the render so the peak stays near one picture.
4. Resize to the long edge (never enlarging), check the JPEG size limit, pick a free file name, encode (`saveJpegFile`, or `liteui_image::encodePng` for 8- and 16-bit PNG). A JPEG gets the source's ICC profile always and its EXIF only with Keep Metadata; after a PNG is written, `carryColorToPng` copies the source's color tags into it (see [Color-space tags](architecture.md#color-space-tags)). Names are `<stem>-edit.<ext>` (a virtual copy is `<stem>-copy2-edit.<ext>`); a taken name gets `-2`, `-3`, ... unless Overwrite is on, and a name already used *in this batch* is never reused (compared without case).

`ExportWorker` queues the pictures in strip order:

- **A FIFO with no generations**, like `ThumbWorker`: you want all of them. `start()` is refused while a batch is running, so there is never more than one. Everything that can run out of memory is built before anything changes, so a failed `start()` leaves the worker as it was.
- **`cancel()`** bumps an epoch counter that `renderToDisplay` and `rotateArbitrary` poll (the same `latest` / `gen` pair as the other workers), drops the queue, and gives every dropped picture an outcome with `cancelled = true`. The picture in flight is abandoned at its next poll, so a 24 MP picture stops within a few rows. A cancelled picture writes nothing. The worker reads the epoch in the same locked step that takes a picture off the queue, so a `cancel()` can never fall between the two.
- **Every picture gets exactly one count.** An `ExportOutcome` (ok / cancelled / skipped with a reason) is appended to the result list in the same locked step that counts the picture as done. A failure on one picture, including an exception such as `std::bad_alloc`, becomes a failed outcome with a reason and never stops the batch. A picture that dies because of a cancel is reported as cancelled, not as a failure. `busy()` is simply "done < total", so it cannot stay true.
- **The UI asks `busy()` *before* `collect()`.** `collectExportJob()` (once per frame from `flushPendingAdjust`) does it in that order: if the worker was already idle, the `collect()` that follows returns the last outcomes and nothing more can arrive, so the summary ("Exported N photo(s) to ...", "Exported N, skipped M (file: reason)", "Export stopped: ...") never misses one. Asking after could drop the final result. The Export pane's progress text reads `done()` and `total()`, which are atomics.
- **The open picture, in a batch, is exported from its sidecar like any other**, so `startExportBatch` calls `flushSidecar()` first (and refuses to start mid-drag, like Sync). Its in-memory edits and the file then agree.
- **The single export (File > Export...) is a batch of one over the picture in memory.** `startPicture(path, ExportInMemory, settings)` queues one entry and keeps an `ExportInMemory` (`original`, an `ExportGeometry` and a `RenderParams` copy, taken on the UI thread when the file name was chosen) next to the queue. `exportRendered` (the second half of `exportPicture`) renders it: no decode, no sidecar, and `settings.targetFile` names the file, so `folder`, `overwrite` and the used-names set are not involved. The job is a pure function of values the UI thread copied (the `original` is immutable, like every picture a worker holds), so it follows the rules above, and it shares the worker's boundaries: one at a time (`startPicture` is refused while anything runs, and the Export button dims), `cancel()` / Stop Export abandons it, a throw becomes a failed outcome, and `shutdown()` drops it. Because it starts from the original and the edits, it needs no `finishGeometryJob` / `finishFullRender` and cannot export a stale frame. The outcome carries the colour-tag note and the size before Resize, so `collectExportJob` can word the status line.
- **It does not block opening pictures or editing**, unlike Sync, because it only *reads* sidecars (a rewrite is temp-file-then-rename, so a read sees the old or the new file, never half of one). A picture is exported with the edits it has on disk when the batch reaches it.
- **Vignette and Grain need no cache and no lock.** `film_fx` keeps no state: the grain is a hash of the pixel position and the vignette a formula of it, both computed from the `RenderParams` copy the worker already holds. So the render worker, the batch export and the UI's fast preview can all run them at once, and they give the same bytes for the same picture (the preview renders a smaller picture, so its grain is the same kind but not the same pixels).
- **Shared caches.** `renderToDisplay` goes through the same neighbor-plane caches as the UI. They are keyed by the picture's serial and size, so there is no stale hit, but a batch of large pictures pushes the open picture's blur planes out of the cache and its next slider drag may rebuild them. The picture's 3D LUT is resolved on this thread through the LUT library's mutex-guarded cache (see [below](#the-lut-cache-is-the-one-shared-global)): a table the open picture already uses is usually cached, and a `clearLutCache()` on the UI thread while a batch runs only makes the worker read a table again.
- `shutdown()` abandons the picture in flight (so closing the app mid-batch is quick), counts the dropped pictures as done, and joins.

### The LUT preview worker streams results for the newest job

The LUTs pane shows each LUT of the library applied to the open picture. That means reading and parsing up to 100 `.cube` files (a 65³ one takes on the order of 150 ms) and rendering a small picture for each, so it cannot run on the UI thread. `LutPreviewWorker` (`workers/lut_preview_worker.hpp`) is a FIFO like the thumbnail worker with the generation counter of `LatestWorker`, because the UI wants both *several results per request* and *only the newest request*:

- **One job, many results.** A job is the picture, its look (a `RenderParams` copy) and the list of files. The worker posts one `LutPreviewResult` per file, in the order given, and `collect()` drains what has arrived. Each result carries the job's serial (`gLutSerial` in `app/lut_pane.hpp`), and `pollLutPreviews()` ignores any result whose serial is not the current one.
- **A new job replaces the old one.** `submit()` bumps a generation, drops the waiting job and every uncollected result, and the picture in flight stops within a few rows (`renderToDisplay` polls the generation like every other cancellable render). A result is pushed under the lock after re-checking the generation, so **nothing from a replaced job is delivered once `submit()` has returned**.
- **Each LUT is guarded on its own.** A file that throws while being read or parsed becomes an unusable file with an `error`; a LUT that reads fine but throws while the preview is rendered keeps its hash, size and warning and simply has no thumbnail; if the shared thumbnail can't be made, every row just has no thumbnail. Whatever happens, `running_` is reset, so `busy()` cannot get stuck on true.
- **Work is shared where it can be.** The picture is box-averaged to thumbnail size once per job, not once per LUT. Neighbor effects are left out of previews (invisible at that size), so the worker never builds or touches the shared detail-plane caches. The look's own LUT is replaced by the one being previewed, never stacked on it (`lutPreviewParams`).
- **Previews never use the LUT cache.** They call `loadLutFile`, which parses without caching: a hundred previews would otherwise push out the table the open picture is using. The worker only reads the job's own copies; it never touches `state` or the `AdjustmentSet`.
- **Who polls, and when.** `pollLutPreviews()` (in `app/lut_pane.hpp`, once per frame from `flushPendingAdjust`) collects results at any time, and starts a new job only while the LUTs pane is open, a picture is open, nothing is being dragged, and the previews are stale: the folder's list changed, the picture changed, or its look changed. The pane's own changes (choosing a LUT, moving LUT Amount) do not make them stale (`lutPreviewsFollow`).
- `busy()` is true from `submit()` until the last result of the job was made. `cancel()` forgets the job. `shutdown()` abandons the picture in flight and joins.

#### The LUT cache is the one shared global

Besides the mask and detail-plane caches, one more global is shared between threads: the LUT library's table cache (`io/lut_library.hpp`). `acquireLut()` is called by `buildRenderParams()` on the UI thread and by the export worker (through `exportLoadEdits` and its own `buildRenderParams()`). A mutex guards the four-entry list; a miss is parsed *outside* the lock on the calling thread, and if two threads miss together both parse and the first to finish wins. Failures are cached too, so a missing file costs one check, not one per slider frame. The first use of a big table on the UI thread is the one place where a LUT costs noticeable time there; the render workers never read files, because `RenderParams` holds the finished table (a `shared_ptr` to an immutable `Lut3D`).

## How the UI picks results up

The event loop sleeps until the OS gives it an event, and a worker finishing is not an OS event. So each worker's `notify` is wired in `main()` to `ui.wake()`. When the loop wakes, it polls and adopts any finished result. Once per frame, `flushPendingAdjust` calls `collectFullRender()`, `collectGeometryJob()`, `collectDecodeJob()`, `collectSegmentJob()`, `collectSyncJob()`, `collectExportJob()` and `pollLutPreviews()` (which also starts the next LUT preview batch when one is due). Thumbnails are collected separately: `collectThumbJobs()` runs from the filmstrip canvas's `canvasDirtySource`.

Nothing runs while nothing is outstanding, so an idle editor costs nothing.

The `collect…` functions that can see a rethrown job exception (`collectFullRender`, `collectGeometryJob`) catch it and show "Render failed: ..." or "Rebuild failed: ..." in the status bar.

## Practical consequences

- **Nothing on the UI thread waits for a worker.** The single export used to wait for the geometry and render jobs and then render a 16-bit PNG itself; it is now a one-picture job for the export worker (below), so exporting never freezes the window and there is one render path.
- **A drag cancels the full render.** `enterDrag()` invalidates the render worker, because the render in flight would be for values the drag is about to change.
- **A result for something that no longer exists is dropped.** For example, a finished object segmentation for a mask you deleted in the meantime (`adoptSegment` checks the mask and part still exist), or a thumbnail for a folder you have left.
- **A new picture invalidates everything in flight.** When a decode lands, `adoptDecoded` invalidates the render, geometry and segmentation workers and bumps `imageSerial`, so nothing made for the old picture can be adopted over the new one. LUT previews are guarded separately, by their serial and by `lutPreviewsCurrent()` comparing the picture they were made for.
- **Shutdown order matters.** See "Worker ownership" above: `WorkersShutdownGuard` joins every worker before the window is destroyed.
- **Small photos skip all of this.** For small images the pass is faster than the hand-off, so the render is synchronous.

## When you add a worker

1. If "newest wins" is the right behavior, use `LatestWorker`. Define a `Job` struct, a `Result` struct and a job function `std::optional<Result>(Job&&, WorkerCancel)`.
2. Give the job **only immutable inputs**. Do not capture `state`.
3. Pass `c.latest` and `c.gen` to any long loop, and return `std::nullopt` only if it was superseded (an abandoned job is neither parked nor notified). If the job can fail for other reasons, return a failure value instead.
4. A job whose caller has no catch site must catch its own exceptions and report them inside the result.
5. Add the worker to `Workers` in `app/workers.hpp` (mind the member order if it borrows something), and to `Workers::setNotify()` and `Workers::shutdown()`.
6. Poll with `collect()` each frame from `flushPendingAdjust`, and drop results that no longer apply.
7. Test it, and tag its Catch2 cases `[threaded]` so that `ctest -C Release -L threaded --repeat until-fail:50` shakes out timing flakiness (see [testing.md](testing.md)).