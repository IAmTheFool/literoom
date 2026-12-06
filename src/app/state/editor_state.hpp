// app/state/editor_state.hpp: the open picture and its editing tools
// (`state.editor`)
//
// The image pipeline (original -> oriented -> rotated -> source -> image), the
// edits (`adjust`), the open picture's sidecar data (meta, snapshots), zoom and
// scroll, before/after, the live crop and mask tool state.

#pragma once

#include <algorithm> // std::clamp
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "liteui.hpp" // CanvasImage

#include "engine/core/geometry.hpp"       // Orient, CropRect
#include "engine/core/image16.hpp"        // Image16
#include "engine/edit/adjustment_set.hpp" // AdjustmentSet
#include "engine/io/color_tag.hpp"        // color_tag::ColorTag
#include "engine/io/exif.hpp"             // exif::PhotoInfo
#include "engine/io/photo_meta.hpp"       // PhotoMeta
#include "engine/io/sidecar.hpp"          // SnapshotList
#include "engine/mask/mask.hpp"           // MaskPart
#include "engine/mask/mask_brush.hpp"     // BrushShape, kBrushDefaultSize
#include "engine/mask/mask_object.hpp"    // ObjectPrompt
#include "engine/mask/mask_polygon.hpp"   // PolyPt
#include "engine/mask/mask_range.hpp"     // LuminosityShape

#include "app/constants/layout.hpp" // kPlaceholderW/H
#include "app/shared/crop_geom.hpp"  // CropSel, kEdge* (the crop math lives there)

// ---------------- Crop tool state ----------------

// (The selection-drag handle bits kEdgeL ... kEdgeMove and the selection
// rectangle CropSel are in app/shared/crop_geom.hpp.)

// Aspect-ratio presets in the Crop pane. ratio (width / height): 0 = free,
// negative = "same as the image being cropped".
struct CropAspect {
  const char *label;
  float ratio;
};
inline const std::array<CropAspect, 6> kCropAspects = {{
    {"Free", 0.0f},
    {"Original", -1.0f},
    {"1:1", 1.0f},
    {"4:3", 4.0f / 3.0f},
    {"3:2", 3.0f / 2.0f},
    {"16:9", 16.0f / 9.0f},
}};

// The live (not yet applied) selection rectangle (CropSel: l, t, r, b) and the
// drag currently editing it. Coordinates are in pixels of the picture being
// cropped (EditorState::source), not the original.
struct CropUi : CropSel {
  size_t aspectIdx = 0; // index into kCropAspects

  enum class Drag { None, New, Move, Resize } drag = Drag::None;
  int mask = 0;               // Resize: which edges (kEdge* bits)
  float ax = 0, ay = 0;       // New: the fixed anchor corner
  float grabX = 0, grabY = 0; // Move: pointer offset from selection's l/t
};

// Mask-overlay drag in progress (see MaskController::maskPress / maskDrag).
struct MaskUi {
  enum class Drag {
    None,
    Move,
    ResizeX,
    ResizeY,
    LinEnd,
    LinStart,
    Paint,      // a brush stroke is being painted
    PolyVertex, // a polygon vertex is being dragged (see polyIdx)
    PolyMove,   // the whole polygon is being dragged
    Lasso       // a freehand lasso is being drawn
  } drag = Drag::None;
  float grabX = 0, grabY = 0; // Move: pointer offset from the mask's center

  // Brush tool. These settings apply to the NEXT stroke; every stroke keeps
  // the values it was painted with. Size is a radius, as a fraction of the
  // SHORTER side of the picture on screen.
  float brushSize = kBrushDefaultSize;
  float brushFeather = 0.5f;
  float brushDensity = 1.0f;
  float brushFlow = 1.0f;
  bool brushErase = false;
  bool brushTint =
      true; // paint the selected brush's coverage in the overlay color
  float lastX = 0, lastY = 0; // Paint: last recorded point, document px
  float curX = 0, curY = 0;   // Paint: pointer, document px (cursor ring)

  // Object tool.
  bool objBg = false; // plain clicks add BACKGROUND points (touchpad-friendly
                      // alternative to right-click)
  struct ObjPending {
    int mask = -1, part = -1;
    std::vector<ObjectPrompt> prompts; // original-picture fractions
  } objPending;

  // Polygon tool. Clicks place / drag / insert vertices; with polyLasso on, a
  // drag draws a freehand outline instead (simplified live while it is drawn).
  bool polyLasso = false;
  int polyIdx = -1;             // PolyVertex: the vertex being dragged
  std::vector<PolyPt> lassoRaw; // Lasso: the pointer's path, document px

  // The red coverage bitmap of the selected brush mask, rebuilt only when the
  // strokes (or the picture's size) change.
  std::shared_ptr<CanvasImage> tint;
  BrushShape tintShape;
  bool tintInvert = false;

  // The red selection bitmap of the selected luminosity mask. It is built
  // from the picture as it stands just BEFORE that mask (see
  // luminosityTintImage), so it is rebuilt when the shape, the mask's place in
  // the list, or the pixels change. The pixels are keyed by the identity of
  // the images on screen; weak pointers, so no picture is kept alive and no
  // address can be mistaken for a newer image that reuses it.
  std::shared_ptr<CanvasImage> lumTint;
  LuminosityShape lumShape;
  bool lumInvert = false;
  int lumSel = -1;
  std::weak_ptr<CanvasImage> lumKeyImage, lumKeyPreview;
  // Small stand-in for `source` the tint is computed on.
  std::shared_ptr<Image16> lumBase;
  std::weak_ptr<Image16> lumBaseSrc;

  // Which part of the selected mask the canvas and the shape sliders edit.
  // Read it through selPart(), which keeps it in range.
  int part = 0;

  // The red bitmap of a selected mask with SEVERAL parts: the whole
  // combination, evaluated like the renderer does (see compositeTintImage).
  std::shared_ptr<CanvasImage> compTint;
  std::vector<MaskPart> compParts; // in-view form, the cache key
  bool compInvert = false;
  bool compUsesPix = false;
  int compSel = -1, compW = 0, compH = 0;
  std::weak_ptr<CanvasImage> compKeyImage, compKeyPreview;
  uint64_t encodedKey = 0; // imageSerial the segmenter has already analyzed
};

// ---------------- Canvas view state ----------------

// What the pointer is doing to the canvas view (not to the picture's edits).
enum class ViewDrag { None, Pan, VThumb, HThumb };

// The canvas is as big as the area it fills (not as big as the zoomed
// picture), so its texture stays window-sized at any zoom. The picture is
// drawn into it at an offset that we compute: centered when it fits, scrolled
// by scrollX/scrollY (logical units, in the padded picture) when it doesn't.
struct View2D {
  float w = 0, h = 0; // canvas size, from onLayout
  float scrollX = 0, scrollY = 0;
  ViewDrag drag = ViewDrag::None;
  float dragX = 0, dragY = 0;             // pointer at press
  float dragScrollX = 0, dragScrollY = 0; // scroll at press
};

// What the canvas shows: the edited picture, the same picture with every
// edit switched off (crop and rotation stay), or both side by side.
enum class CompareMode { Off, Before, Split };

struct EditorState {
  // ONE picture chain, all Image16 (16 bits per channel, RGBA, straight alpha).
  // A 16-bit PNG keeps its full precision; any other file is widened exactly
  // when it is opened (v * 257), so an 8-bit file loses nothing and costs twice
  // the memory of its bytes. Every stage is built once, by the same functions,
  // and every tool measures the same pictures the render starts from. Only
  // what is SHOWN (image, previewImage and the textures made of them) is 8-bit.
  std::shared_ptr<Image16> original; // untouched decoded pixels; null
                                     // until something is opened
  std::shared_ptr<Image16> oriented; // original rotated/flipped per
                                     // adjust.orient() (== original if
                                     // none); crops are measured on this
  Orient orientedFor;                // the orientation `oriented` has
  std::shared_ptr<Image16>
      orientedPreview;                // `oriented` downsampled for
                                      // live angle drags (null if small)
  std::shared_ptr<Image16> rotated;   // oriented, straightened by the
                                      // angle (== oriented at 0 degrees);
                                      // crops are measured on this
  float rotatedAngle = 0.0f;          // the angle `rotated` was built with
  bool rotatedExpand = false;         // ...and its corner mode
  std::shared_ptr<Image16> source;    // rotated with the committed crop
                                      // applied (== rotated if none) -
                                      // what adjustments are run on
  CropRect sourceCrop;                // the crop `source` was built with
  // The "Before" picture: `source` as the 8-bit picture the canvas can draw
  // (the nearest byte of every sample), made on first use and dropped when
  // `source` changes. Only the Before / Split views and the pixel readout
  // under them need it; EditorController::refreshBeforeView() keeps it in step
  // (the prepare stage of pumpFrame), the canvas painter only reads it.
  std::shared_ptr<CanvasImage> beforeView;
  std::weak_ptr<Image16> beforeViewOf; // the `source` beforeView was made from
  std::shared_ptr<CanvasImage> image; // source + adjustments applied —
                                      // this is what's drawn and exported
  std::string imagePath;              // full path of the opened file
  exif::PhotoInfo
      photoInfo; // its camera data (Info pane); see
                 // EditorController::currentPhotoInfo()
  uint64_t photoInfoSerial =
      ~uint64_t{0};             // the imageSerial photoInfo was read for
  color_tag::ColorTag colorTag; // what the open file says its color space is
                                // (Info pane); see
                                // EditorController::currentColorTag()
  uint64_t colorTagSerial =
      ~uint64_t{0}; // the imageSerial colorTag was read for
  bool colorNoticePending =
      false; // the open's color notice may still be wiped by a geometry job;
             // show it again when that lands
  // Zoom. Everything on screen (the canvas size, overlays, hit-testing) is in
  // LOGICAL units, so `zoom` is logical units per image pixel, and every use of
  // it (lx / state.zoom, ctx.scale(state.zoom), ...) stays correct on a HiDPI
  // display. What the user sees ("100%") is device-based: zoomDev is device
  // pixels per image pixel, so 100% really is one image pixel per physical
  // pixel (pixel-exact), and zoom = zoomDev / dpr. Change them only through
  // EditorController::setZoom() / setDpr().
  float zoom = 1.0f;
  float zoomDev = 1.0f;
  float dpr = 1.0f; // device pixels per logical unit (LiteUI::contentScale())
  View2D view; // where the picture sits in the canvas (see View2D above)
  AdjustmentSet adjust;      // current slider values + their undo/redo history
  uint64_t sidecarSaved = 0; // adjust.version() at the last sidecar save / load
  PhotoMeta meta;            // the open picture's rating / flag / color label
                             // (not an edit: no undo step, see EditorController::ratePhoto)
  bool metaDirty = false;    // meta changed since the last sidecar save / load
  SnapshotList snapshots;    // the open picture's named snapshots: saved in its
                             // sidecar, not edits (see EditorController::addSnapshot)
  bool snapshotsDirty =
      false; // snapshots changed since the last sidecar save / load
  bool sidecarBlocked =
      false; // the open picture's saved-edits file exists but could not be
             // read (see EditorController::loadSidecar): saveSidecar
             // must not replace it

  CompareMode compare = CompareMode::Off; // Before / After view
  float splitPos = 0.5f; // Split view: line position, 0..1 of width
  // Repaint requests for the main canvas. Thread safe (CanvasDamage), but the
  // controllers only ever call invalidate() from the UI thread. The canvas
  // drains it itself (View::canvasDamage); nothing polls a flag any more.
  DamageHandle damage; // LiteUI's: stays with this object (see CanvasDamage)
  void invalidate() { damage->invalidateAll(); } // a repaint is wanted

  // Set by a slider drag (many events per second while held). The actual
  // pixel recompute is deferred until the next poll (ui.setPollHandler runs
  // pumpFrame()) — which happens at most once per rendered frame — instead of running once per
  // drag event, so a flurry of mouse-move events between two frames only
  // costs one recompute, not one per event.
  bool adjustDirty = false;

  // Interactive-preview path for large images. While a slider is being
  // dragged, adjustments are applied to `previewBase` (`source`
  // box-downsampled to roughly kPreviewMaxEdge on its long side) instead
  // of the full-resolution original, and the result (`previewImage`) is
  // drawn stretched to the document's full size. One full-resolution
  // recompute runs when the drag ends (pointer up / cancel). `previewBase` is
  // null for images already small enough that a preview wouldn't be
  // cheaper, in which case dragging just uses the full-resolution path.
  std::shared_ptr<Image16> previewBase;
  std::shared_ptr<CanvasImage> previewImage;
  bool dragging = false;

  CropUi crop; // live crop selection; only shown/editable while the Crop pane
               // (activity 2) is open

  // Masks pane (activity 7). The masks themselves live in `adjust` (so they
  // are undoable); this is only which one is selected and how it is shown.
  int maskSel = -1; // index into adjust.masks(); read it through selMask()
  bool maskShowTint =
      false; // paint the selected mask's weight in the overlay color
  int maskTintColor =
      0; // index into kMaskTintPalette (session only, not saved)
  MaskUi mask;

  // While an angle drag shows its low-res preview, the picture's size is
  // changing every frame but `image` (full-res) isn't rebuilt until the drag
  // ends — so the document size comes from these overrides instead.
  float previewDocW = 0.0f, previewDocH = 0.0f;
  bool dragIsAngle = false; // the drag in progress is the angle slider

  uint64_t imageSerial =
      0; // bumps on every opened file (keys segmenter caches)

  bool previewDocActive() const {
    return dragging && previewImage && previewDocW > 0.0f;
  }
  float docWidth() const {
    if (previewDocActive())
      return previewDocW;
    return image ? static_cast<float>(image->width) : kPlaceholderW;
  }
  float docHeight() const {
    if (previewDocActive())
      return previewDocH;
    return image ? static_cast<float>(image->height) : kPlaceholderH;
  }

  // White-balance picker (a button in the Adjust pane, key W). While armed, one
  // click on the picture sets Temperature and Tint so that spot turns gray.
  // Read it through EditorController::wbPickerActive(), which also drops it when
  // it no longer
  // applies.
  bool wbPicking = false;
};
