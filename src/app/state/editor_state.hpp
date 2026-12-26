// app/state/editor_state.hpp: the open picture and its editing tools
// (`state.editor`)
//
// EditorState is the open picture, grouped by what changes it. Each group is a
// struct in its own header:
//
//   chain    ChainState        the pixels, stage by stage (original -> ... -> image)
//   adjust   AdjustmentSet     the edits and their undo history
//   sidecar  SidecarState      the saved-edits file: what was saved, may it be written
//   photo    PhotoRecordState  rating, snapshots, camera data, colour tag
//   view     ViewState         zoom, scroll, before/after compare
//
// plus which file is open (imagePath, imageSerial), the repaint request, and the
// live tool state that has no group of its own yet (crop, masks, WB picker).

#pragma once

#include <algorithm> // std::clamp
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "liteui.hpp" // CanvasImage

#include "app/services/lens_profiles.hpp" // LensChoices
#include "engine/detail/clone_spots.hpp"
#include "engine/core/geometry.hpp"       // Orient, CropRect
#include "engine/core/image16.hpp"        // Image16
#include "engine/edit/adjustment_set.hpp" // AdjustmentSet
#include "engine/mask/mask.hpp"           // MaskPart
#include "engine/mask/mask_brush.hpp"     // BrushShape, kBrushDefaultSize
#include "engine/mask/mask_object.hpp"    // ObjectPrompt
#include "engine/mask/mask_polygon.hpp"   // PolyPt
#include "engine/mask/mask_range.hpp"     // LuminosityShape

#include "app/constants/layout.hpp" // kPlaceholderW/H
#include "app/state/chain_state.hpp"        // ChainState
#include "app/state/display_color_state.hpp" // DisplayColorState
#include "app/state/photo_record_state.hpp" // PhotoRecordState
#include "app/state/sidecar_state.hpp"      // SidecarState
#include "app/state/view_state.hpp"         // ViewState, View2D, CompareMode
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
// CropUi::aspectIdx past the presets: the typed ratio (CropUi::customRatio).
inline constexpr size_t kCropCustomAspect = 6;
inline const std::array<CropAspect, 6> kCropAspects = {{
    {"Free", 0.0f},
    {"Original", -1.0f},
    {"1:1", 1.0f},
    {"4:3", 4.0f / 3.0f},
    {"3:2", 3.0f / 2.0f},
    {"16:9", 16.0f / 9.0f},
}};
static_assert(kCropCustomAspect == std::tuple_size_v<decltype(kCropAspects)>);

inline constexpr int kCropDimDefault = 47; // percent: how dark the cut-off area is

// The live (not yet applied) selection rectangle (CropSel: l, t, r, b) and the
// drag currently editing it. Coordinates are in pixels of the picture being
// cropped (EditorState::source), not the original.
struct CropUi : CropSel {
  size_t aspectIdx = 0; // index into kCropAspects, or kCropCustomAspect

  // Session only, not saved with the picture.
  float customRatio = 0.0f;   // width / height; 0 = none entered yet
  bool ratioRejected = false; // the last typed ratio did not parse
  CropOverlay overlay = CropOverlay::Thirds;
  int outsideDim = kCropDimDefault; // 0 (not dimmed) .. 100 (black)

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


// The Clone pane: the gesture in progress and the settings the next spot gets.
struct CloneUi {
  enum class Mode { Idle, New, MoveSpot, MoveSource };
  Mode mode = Mode::Idle;
  int index = -1;    // the spot being moved (-1: a new one)
  bool draggedSource = false; // a new spot whose source was dragged out by hand
  int selected = -1; // read it through EditorState::cloneSelected()
  CloneSpot draft;
  float grabX = 0.0f, grabY = 0.0f; // where on the circle it was grabbed
  float radius = kCloneDefaultRadius, feather = 0.5f, opacity = 1.0f;
  bool heal = true; // what a new spot does
};

struct EditorState {
  // Which picture is open. Shared by every group below, so it stays here.
  std::string imagePath;    // full path of the opened file
  uint64_t imageSerial = 0; // bumps on every opened file (keys segmenter caches)

  // The open picture, by who changes it (each group has its own header):
  ChainState chain;       // the pixels, stage by stage, and the drag-preview path
  AdjustmentSet adjust;   // current slider values + their undo/redo history
  SidecarState sidecar;   // the saved-edits file: what was last saved, may it be written
  PhotoRecordState photo; // the picture's rating / snapshots / camera data / colour tag
  DisplayColorState display; // the screen's color space and the open picture's conversion to it
  ViewState view;         // zoom, scroll and compare: how the picture is shown

  // Repaint requests for the main canvas. Thread safe (CanvasDamage), but the
  // controllers only ever call invalidate() from the UI thread. The canvas
  // drains it itself (View::canvasDamage); nothing polls a flag any more.
  DamageHandle damage; // LiteUI's: stays with this object (see CanvasDamage)
  void invalidate() { damage->invalidateAll(); } // a repaint is wanted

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

  // White-balance picker (a button in the Adjust pane, key W). While armed, one
  // click on the picture sets Temperature and Tint so that spot turns gray.
  // Read it through PickerTools::wbPickerActive(), which also drops it when
  // it no longer
  // applies.
  bool wbPicking = false;
  // Point Color (Color Mix pane): the eyedropper is armed, and which picked color the sliders
  // edit (read it through pointSelected(): undo can shorten the list under it).
  CloneUi clone;
  // The manual lens list (Rotate pane); empty = closed.
  LensChoices lensChoices;
  // The selected clone spot, or -1 (undo can shorten the list under it).
  int cloneSelected() const {
    return clone.selected >= 0 && clone.selected < static_cast<int>(adjust.spots().size())
               ? clone.selected
               : -1;
  }
  bool pointPicking = false;
  int pointSel = 0;
  int pointSelected() const {
    const int n = static_cast<int>(adjust.pointColors().size());
    return n == 0 ? -1 : (pointSel < 0 ? 0 : (pointSel < n ? pointSel : n - 1));
  }
  // The Curve pane's "Adjust on Picture" is armed: a vertical drag on the picture moves the curve.
  bool curveTargeting = false;

  // The picture's size as the canvas and every tool measure it (see ChainState).
  bool previewDocActive() const { return chain.previewDocActive(); }
  float docWidth() const { return chain.docWidth(); }
  float docHeight() const { return chain.docHeight(); }
};
