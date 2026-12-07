// app/controller/controller.hpp: the one `controller` of the editor
//
// The counterpart of app/state/state.hpp. Include this where you need to
// change the state; it pulls in all the controllers and owns one of each.
//
//   controller.editor    the open picture: pipeline, edits, crop, view,
//                        sidecar, rating (editor_controller.hpp)
//   controller.ui        shell, pane tabs, histogram, scopes, readout
//                        (ui_controller.hpp)
//   controller.library   the filmstrip: open, select, filter, thumbnails
//                        (library_controller.hpp)
//   controller.exporter  the Export pane's settings and the export actions
//                        (export_controller.hpp)
//   controller.look      the look: tone curves, Color Mixer / Grading,
//                        presets, Copy / Paste Settings, LUTs
//                        (look_controller.hpp)
//   controller.mask      masks: list, parts, canvas tools, object selection
//                        (mask_controller.hpp)
//   controller.cropTool, .wbTool, .maskTool
//                        the canvas tools (app/canvas/tools/): thin CanvasTool
//                        classes over the controllers above. Each is registered
//                        for its activity with `ui`, which picks the active one
//                        when the tab changes (UiController::registerTool)
//
// Controllers hold no picture data of their own (that is `state`); the only
// thing they keep is the export run record. Each one is handed the `State` and
// `Workers` it works on (and the UiController it reports through) by its
// constructor and reaches nothing by global name. The three that open a native
// dialog (library: Open / Open Folder, exporter: Export, look: Import LUTs)
// are also handed the `Dialogs` to ask (app/platform/dialogs.hpp), never LiteUI's
// pickers by name, so a test can answer them from a script. The links between them:
// `ui` is built first and every other controller reports through it (status
// line, selection drops); `editor` is built with `library`; `exporter`, `look`
// and `mask` with `editor`. The other direction (the library asking the editor
// to do something) is a handler set in the constructor below: adopt a picture
// that needs no decode, and save the open picture's pending edits (a new
// virtual copy starts from them). Member order below matters.
//
// Nothing a controller reaches is global: the read-only helpers it calls
// (app/shared/: mask_select selectors, mask_shapes, curve_geom, ...) take the
// `State &` it holds. The App (app/app.hpp) owns the Controller, the State and the Workers.
//
// main() installs pumpFrame() as the window's poll handler (ui.setPollHandler),
// so it runs once per poll, before any canvas: it runs the object segmentation
// poll, the editor's pump, the LUT preview poll and the export batch's poll.
// Then comes the prepare stage (prepareFrame() in app/app.hpp): the scroll
// clamp, the histogram's recompute (controller.ui.recomputeIfStale()), the
// Before picture and the mask overlay's tint bitmaps, so that the painters,
// which take `const App &` / `const State &`, only read. The state-polled
// canvases (pollDamage) run last.
//
// Included by app/app_all.hpp, so main() and the shell files (app/shell/*.hpp)
// use it; the panes and the widget headers (widgets, color_ui, curve_editor,
// the mask files, ...) include it too. Everything that changes `state` is in
// a controller now; the free-function headers that remain are painters,
// read-only helpers (selMask, curveHit, lutRowDetail, ...) and widget builders.
//
// Thread model: UI thread only, like `state`.
#pragma once

#include "app/canvas/tools/crop_tool.hpp"          // CropTool
#include "app/canvas/tools/mask_tool.hpp"          // MaskTool
#include "app/canvas/tools/wb_picker_tool.hpp"     // WbPickerTool
#include "app/constants/activity.hpp"              // kAdjustActivity, kCropActivity, kMasksActivity
#include "app/controller/editor_controller.hpp"
#include "app/controller/export_controller.hpp"
#include "app/controller/library_controller.hpp"
#include "app/controller/look_controller.hpp"
#include "app/controller/mask_controller.hpp"
#include "app/controller/ui_controller.hpp"
#include "app/platform/dialogs.hpp"     // Dialogs
#include "app/services/workers.hpp" // Workers
#include "app/state/state.hpp"      // State
#include "app/state/ui_runtime.hpp" // UiRuntime, DamagePoll

#include <functional> // std::function
#include <memory>     // std::shared_ptr, std::weak_ptr
#include <utility>    // std::move
#include <vector>

struct Controller {
  // `ui` comes first: every other controller reports through it (status line,
  // selection drops). `library` is built before `editor`, which is built before
  // the three that ask it to settle the picture.
  UiController ui;
  LibraryController library;
  EditorController editor;
  ExportController exporter;
  LookController look;
  MaskController mask;
  // After the controllers they work through (members are destroyed in reverse).
  CropTool cropTool;
  WbPickerTool wbTool;
  MaskTool maskTool;

  // The library asks the editor to adopt a picture that needs no decode (a
  // virtual copy of the open one) and to save the open picture's edits before a
  // virtual copy is made from them; these are the only links in that direction.
  Controller(State &state, Workers &workers, Dialogs &dialogs)
      : ui(state, workers),
        library(state, workers, ui, dialogs),
        editor(state, workers, library, ui),
        exporter(state, workers, editor, ui, dialogs),
        look(state, workers, editor, ui, dialogs),
        mask(state, workers, editor, ui),
        cropTool(state, editor),
        wbTool(editor),
        maskTool(state, mask) {
    ui.registerTool(kCropActivity, cropTool);
    ui.registerTool(kAdjustActivity, wbTool); // engaged only while the picker is armed
    ui.registerTool(kMasksActivity, maskTool);
    library.setAdoptHandler([this](DecodeWorker::Result &&r) {
      editor.adoptDecoded(std::move(r));
    });
    library.setFlushHandler([this] { editor.flushSidecar(); });
  }
  Controller(const Controller &) = delete; // the handler captures `this`
  Controller &operator=(const Controller &) = delete;
};

