// app/canvas/canvas_paint.hpp: clipping overlay, GPU copies of the picture, paintCanvas
#pragma once

#include <memory>   // shared_ptr, make_shared

#include "liteui.hpp"            // CanvasContext, CanvasImage, CanvasTexture

#include "app/constants/theme.hpp" // kColorCanvasBorder, kColorCanvasPlaceholderBg,
                                   // kColorEmptyCorner, kColorViewportBg, kColorWhite
#include "app/state/state.hpp"

#include "app/canvas/canvas_view.hpp"   // ViewGeo, paintViewBars
#include "app/canvas/compare.hpp"       // paintCompareOverlay
#include "app/controller/controller.hpp" // controller.editor (viewGeo, viewOrigin,
                                         // cropToolActive), controller.ui
                                         // (computeHistogram)
#include "app/canvas/crop_overlay.hpp"  // paintCropOverlay
#include "app/masks/masks.hpp"         // maskToolActive
#include "app/masks/mask_overlays.hpp" // paintMaskOverlay
#include "app/runtime/preview.hpp"   // showPreview

// Red/blue clipping warning over the edited picture. The overlay image is
// in document space (stretched to docW x docH like the preview), so it
// lines up at any zoom. UiController::computeHistogram builds it.
inline void paintClipOverlay(CanvasContext &ctx, float docW, float docH) {
  if (!state.ui.analysis.clipShadowsOn && !state.ui.analysis.clipHighlightsOn)
    return;
  if (state.ui.analysis.histStale)
    controller.ui.computeHistogram(); // also rebuilds the overlay
  if (state.ui.analysis.clipOverlay)
    ctx.drawImage(*state.ui.analysis.clipOverlay, 0, 0, docW, docH);
}

// ---- The picture's GPU copies ----
// The main canvas draws up to three pictures: the edited image, the original
// ("source", for Before and Split) and the mid-drag preview. drawImage keeps
// ONE cached GPU texture per canvas, so alternating between them (Split
// compare, or a drag ending and starting again) re-uploaded the whole picture
// each time. Each one now has a CanvasTexture of its own, made lazily here the
// first time it is painted and replaced when the picture is.
struct PictureTex {
  std::shared_ptr<const CanvasImage> of; // the picture `tex` shows (held, so
                                         // its address cannot be reused)
  std::shared_ptr<CanvasTexture> tex;
};
inline PictureTex gImageTex, gSourceTex, gPreviewTex;

// The image and the source are built once and replaced, never edited in place
// (the editor's rule, see architecture.md), so the texture can SHARE their
// pixels: wrap() costs no extra memory. Null if there is no picture or it can't
// be wrapped; the caller then falls back to drawImage.
inline const std::shared_ptr<CanvasTexture> &
pictureTexture(PictureTex &slot, const std::shared_ptr<CanvasImage> &img) {
  if (slot.of != img) {
    slot.of = img;
    slot.tex = img ? CanvasTexture::wrap(img) : nullptr;
    if (slot.tex && !slot.tex->valid())
      slot.tex.reset();
  }
  return slot.tex;
}

// The drag preview is a NEW small image every frame (about 1 MP), so wrapping
// each would still create and delete a GPU texture per frame. One texture of
// the preview's size is kept instead and each new preview is copied into it
// (a few MB), which uploads as a sub-image into the same GPU texture.
inline const std::shared_ptr<CanvasTexture> &
previewTexture(const std::shared_ptr<CanvasImage> &img) {
  PictureTex &slot = gPreviewTex;
  if (slot.of != img) {
    slot.of = img;
    if (!img || img->width <= 0 || img->height <= 0) {
      slot.tex.reset();
    } else {
      if (!slot.tex || slot.tex->width() != img->width ||
          slot.tex->height() != img->height)
        slot.tex = std::make_shared<CanvasTexture>(img->width, img->height);
      if (!slot.tex->update(0, 0, *img))
        slot.tex.reset();
    }
  }
  return slot.tex;
}

inline void paintCanvas(CanvasContext &ctx) {
  if (!state.editor.image || state.editor.image->width <= 0 || state.editor.image->height <= 0) {
    gImageTex = PictureTex{}; // no picture: let go of the GPU copies
    gSourceTex = PictureTex{};
    gPreviewTex = PictureTex{};
    ctx.setFillColor(kColorCanvasPlaceholderBg);
    ctx.fillRect(0, 0, ctx.width(), ctx.height());
    return;
  }
  // The canvas is the whole viewport; the picture is a W x H rectangle inside
  // it at (ox, oy), on a whole device pixel. Everything picture-related below
  // is drawn into that rectangle (clipped to it, as the canvas used to do by
  // being exactly that size), in the same coordinates as before.
  ctx.setFillColor(kColorViewportBg);
  ctx.fillRect(0, 0, ctx.width(), ctx.height());
  const ViewGeo vg = controller.editor.viewGeo();
  float ox, oy;
  controller.editor.viewOrigin(vg, ox, oy);
  ctx.setFillColor(kColorWhite);
  ctx.fillRect(ox, oy, vg.W, vg.H);
  // A straightened image with "Keep full canvas" has transparent corners;
  // a neutral backdrop keeps them from reading as part of a white picture.
  if (state.editor.adjust.expand() && state.editor.adjust.angle() != 0.0f) {
    ctx.setFillColor(kColorEmptyCorner);
    ctx.fillRect(ox, oy, vg.W, vg.H);
  }

  ctx.save();
  ctx.beginPath();
  ctx.rect(ox, oy, vg.W, vg.H);
  ctx.clip();
  ctx.translate(ox, oy);
  ctx.save();
  ctx.scale(state.editor.zoom, state.editor.zoom);
  const float docW = state.editor.docWidth(), docH = state.editor.docHeight();
  // The picture as edited.
  const auto drawAfter = [&]() {
    if (showPreview()) {
      // Mid-drag (or awaiting the background full-res render) preview: smaller
      // image stretched to the full document size
      // (bilinear), so layout/zoom are unaffected by its lower resolution.
      if (const auto &t = previewTexture(state.editor.previewImage))
        ctx.drawTexture(t, 0, 0, docW, docH);
      else
        ctx.drawImage(*state.editor.previewImage, 0, 0, docW, docH);
    } else {
      if (const auto &t = pictureTexture(gImageTex, state.editor.image))
        ctx.drawTexture(t, 0, 0);
      else
        ctx.drawImage(*state.editor.image, 0, 0);
    }
  };
  // The same picture with every edit off (crop and rotation kept).
  const auto drawBefore = [&]() {
    if (const std::shared_ptr<CanvasImage> before =
            controller.editor.beforeImage()) {
      if (const auto &t = pictureTexture(gSourceTex, before))
        ctx.drawTexture(t, 0, 0, docW, docH);
      else
        ctx.drawImage(*before, 0, 0, docW, docH);
    } else {
      drawAfter();
    }
  };
  if (state.editor.compare == CompareMode::Before) {
    drawBefore();
  } else if (state.editor.compare == CompareMode::Split) {
    const float x = docW * state.editor.splitPos;
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, 0, x, docH);
    ctx.clip();
    drawBefore();
    ctx.restore();
    ctx.save();
    ctx.beginPath();
    ctx.rect(x, 0, docW - x, docH);
    ctx.clip();
    drawAfter();
    ctx.restore();
  } else {
    if (state.editor.beforeView)
      controller.editor.dropBeforeView(); // not comparing: give the copy back
    drawAfter();
    paintClipOverlay(ctx, docW, docH);
    if (controller.editor.cropToolActive())
      paintCropOverlay(ctx);
    else if (maskToolActive())
      paintMaskOverlay(ctx);
  }
  ctx.restore();
  if (state.editor.compare != CompareMode::Off)
    paintCompareOverlay(ctx); // labels and the split line (screen space)
  ctx.restore(); // the picture clip and offset
  // A hairline (one device pixel) just outside the picture.
  const float hair = 1.0f / state.editor.dpr;
  ctx.setStrokeColor(kColorCanvasBorder);
  ctx.setLineWidth(hair);
  ctx.beginPath();
  ctx.rect(ox - hair / 2, oy - hair / 2, vg.W + hair, vg.H + hair);
  ctx.stroke();
  paintViewBars(ctx, vg);
}