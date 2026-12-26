// app/state/chain_state.hpp: the picture's pixels, stage by stage
// (`state.editor.chain`)
//
// original -> oriented -> rotated -> source -> image, plus the cheaper path the
// canvas takes while a slider is being dragged. Everything here is DERIVED: each
// stage is rebuilt from the one before it and from `adjust` (the edits, which are
// not part of this struct), by the same functions the render uses. Nothing in it
// is saved; it is rebuilt when a picture is opened.
#pragma once

#include <cstdint> // uint64_t
#include <memory> // shared_ptr, weak_ptr

#include "liteui.hpp" // CanvasImage

#include "engine/detail/clone_spots.hpp"
#include "engine/detail/lens_fix.hpp"
#include "engine/core/geometry.hpp" // Orient, CropRect
#include "engine/core/image16.hpp"  // Image16
#include "engine/render/pv2_adjust.hpp" // Pv2Source
#include "engine/raw/retouch_raw.hpp"   // RawRetouch, retouchPv2

#include "app/constants/layout.hpp" // kPlaceholderW/H

struct ChainState {
  // ONE picture chain, all Image16 (16 bits per channel, RGBA, straight alpha).
  // A 16-bit PNG keeps its full precision; any other file is widened exactly
  // when it is opened (v * 257), so an 8-bit file loses nothing and costs twice
  // the memory of its bytes. Every stage is built once, by the same functions,
  // and every tool measures the same pictures the render starts from. Only
  // what is SHOWN (image, previewImage and the textures made of them) is 8-bit.
  // A RAW picture's linear pixels (null for every other file). Every stage below is then the NEUTRAL
  // development of it; the render starts from `pv2` with the current settings (pv2_adjust.hpp).
  std::shared_ptr<Pv2Source> pv2;    // ...framed like `source`: what renders start from
  std::shared_ptr<Pv2Source> pv2Retouched; // ...lens correction and clone spots only
  std::shared_ptr<Pv2Source> pv2Raw; // ...as decoded
  RawRetouch rawRetouch;
  std::shared_ptr<Image16> original; // untouched decoded pixels; null
                                     // until something is opened
  std::shared_ptr<Image16> oriented; // original rotated/flipped per
                                     // adjust.orient() (== original if
                                     // none); crops are measured on this
  Orient orientedFor;                // the orientation `oriented` has
  CloneList spotsFor;                // the clone spots `oriented` has
  std::shared_ptr<Image16> lensed;   // `original` with the lens correction (itself when none)
  LensFix lensFor;
  std::shared_ptr<Image16>
      orientedPreview;                // `oriented` downsampled for
                                      // live angle drags (null if small)
  std::shared_ptr<Image16> rotated;   // oriented, straightened by the
                                      // angle (== oriented at 0 degrees);
                                      // crops are measured on this
  float rotatedAngle = 0.0f;          // the angle `rotated` was built with
  bool rotatedExpand = false;         // ...and its corner mode
  Perspective rotatedPersp;           // ...and its Transform
  std::shared_ptr<Image16> source;    // rotated with the committed crop
                                      // applied (== rotated if none) -
                                      // what adjustments are run on
  CropRect sourceCrop;                // the crop `source` was built with
  // The "Before" picture: `source` as the 8-bit picture the canvas can draw
  // (the nearest byte of every sample), made on first use and dropped when
  // `source` changes. Only the Before / Split views and the pixel readout
  // under them need it; Viewport::refreshBeforeView() keeps it in step
  // (the prepare stage of pumpFrame), the canvas painter only reads it.
  std::shared_ptr<CanvasImage> beforeView;
  std::weak_ptr<Image16> beforeViewOf; // the `source` beforeView was made from
  uint64_t beforeViewConv = ~uint64_t{0}; // DisplayColorState::builds when it was made
  bool beforeViewDither = false;         // and whether it was dithered
  std::shared_ptr<CanvasImage> image;  // source + adjustments applied -
                                       // this is what's drawn and exported
  // `image` in the picture's own color space, before the conversion to the display. Only set when
  // that conversion changes pixels (a Display P3 picture on an sRGB screen); otherwise null, and
  // `image` is itself the picture in its own space. The histogram, scopes, clipping overlay and the
  // RGB readout measure THIS (analysis in the editing space, like Auto Tone and the
  // sliders). Read it through analysisImage(), which also guards against a stale copy.
  std::shared_ptr<CanvasImage> analysis;
  std::weak_ptr<CanvasImage> analysisOf; // the `image` it was made with

  // Set by a slider drag (many events per second while held). The actual
  // pixel recompute is deferred until the next poll (ui.setPollHandler runs
  // pumpFrame()) - which happens at most once per rendered frame - instead of
  // running once per drag event, so a flurry of mouse-move events between two
  // frames only costs one recompute, not one per event.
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
  std::shared_ptr<CanvasImage> previewAnalysis; // `analysis` for previewImage
  std::weak_ptr<CanvasImage> previewAnalysisOf;
  bool dragging = false;

  // While an angle drag shows its low-res preview, the picture's size is
  // changing every frame but `image` (full-res) isn't rebuilt until the drag
  // ends - so the document size comes from these overrides instead.
  float previewDocW = 0.0f, previewDocH = 0.0f;
  bool dragIsAngle = false; // the drag in progress is the angle slider

  // Swap in a finished render: the picture as shown and, when the display conversion changed it, the
  // picture in its own space. Both together, so the two never belong to different renders.
  void setImage(std::shared_ptr<CanvasImage> shown, std::shared_ptr<CanvasImage> own) {
    image = std::move(shown);
    analysis = std::move(own);
    analysisOf = analysis ? image : nullptr;
  }
  void setPreview(std::shared_ptr<CanvasImage> shown, std::shared_ptr<CanvasImage> own) {
    previewImage = std::move(shown);
    previewAnalysis = std::move(own);
    previewAnalysisOf = previewAnalysis ? previewImage : nullptr;
  }
  void dropPreview() { setPreview(nullptr, nullptr); }
  void dropImage() { setImage(nullptr, nullptr); }

  // The picture to MEASURE: the file-space copy when there is one for the current `image` /
  // `previewImage`, else the image itself. Null when there is no image.
  const CanvasImage *analysisImage() const {
    return ownsCopy(analysis, analysisOf, image) ? analysis.get() : image.get();
  }
  const CanvasImage *analysisPreview() const {
    return ownsCopy(previewAnalysis, previewAnalysisOf, previewImage) ? previewAnalysis.get()
                                                                      : previewImage.get();
  }

  bool previewDocActive() const {
    return dragging && previewImage && previewDocW > 0.0f;
  }
  // The size of the picture as the canvas and every tool measure it.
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

private:
  // Is `copy` the file-space copy of `shown`? (Something that assigns `image` directly leaves the old
  // copy behind; it must not be measured.)
  static bool ownsCopy(const std::shared_ptr<CanvasImage> &copy, const std::weak_ptr<CanvasImage> &of,
                       const std::shared_ptr<CanvasImage> &shown) {
    return copy && shown && !of.owner_before(shown) && !shown.owner_before(of) &&
           copy->width == shown->width && copy->height == shown->height;
  }
};
