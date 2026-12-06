// app/canvas/canvas_paint.hpp: clipping overlay, GPU copies of the picture, paintCanvas
#pragma once

#include <memory>   // shared_ptr, make_shared

#include "liteui.hpp"            // CanvasContext, CanvasImage, CanvasTexture

#include "app/app.hpp" // App
#include "app/constants/theme.hpp" // kColorCanvasBorder, kColorCanvasPlaceholderBg,
                                   // kColorEmptyCorner, kColorViewportBg, kColorWhite
#include "app/state/state.hpp"
#include "app/state/ui_runtime.hpp" // UiRuntime: the picture textures

#include "app/canvas/canvas_view.hpp"   // ViewGeo, paintViewBars
#include "app/canvas/compare.hpp"       // paintCompareOverlay
#include "app/controller/controller.hpp" // controller.editor (viewGeo, viewOrigin,
                                         // cropToolActive)
#include "app/canvas/crop_overlay.hpp"  // paintCropOverlay
#include "app/masks/masks.hpp"         // maskToolActive
#include "app/masks/mask_overlays.hpp" // paintMaskOverlay
#include "app/services/preview.hpp"   // showPreview

// Red/blue clipping warning over the edited picture. The overlay image is
// in document space (stretched to docW x docH like the preview), so it
// lines up at any zoom. UiController::computeHistogram builds it, from the
// prepare stage of pumpFrame (recomputeIfStale), so it is current when painted.
inline void paintClipOverlay(const App &app, CanvasContext &ctx, float docW, float docH) {
  if (!app.state.ui.analysis.clipShadowsOn && !app.state.ui.analysis.clipHighlightsOn)
    return;
  if (app.state.ui.analysis.clipOverlay)
    ctx.drawImage(*app.state.ui.analysis.clipOverlay, 0, 0, docW, docH);
}

// ---- The picture's GPU copies ----
// The main canvas draws up to three pictures: the edited image, the original
// ("source", for Before and Split) and the mid-drag preview. drawImage keeps
// ONE cached GPU texture per canvas, so alternating between them (Split
// compare, or a drag ending and starting again) re-uploaded the whole picture
// each time. Each one now has a CanvasTexture of its own, made lazily here the
// first time it is painted and replaced when the picture is.
// (PictureTex and the three slots are in app/state/ui_runtime.hpp: app.runtime.imageTex, .sourceTex, .previewTex.)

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
previewTexture(const App &app, const std::shared_ptr<CanvasImage> &img) {
  PictureTex &slot = app.runtime.previewTex; // a mutable GPU cache, see UiRuntime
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

// Reads the App and writes nothing but the GPU texture caches (UiRuntime's
// mutable slots). Everything it draws that has to be derived first (the clip
// overlay, the Before picture, the mask tint bitmaps, the scroll clamp) was
// brought up to date by the prepare stage of pumpFrame().
inline void paintCanvas(const App &app, CanvasContext &ctx) {
  if (!app.state.editor.image || app.state.editor.image->width <= 0 || app.state.editor.image->height <= 0) {
    app.runtime.imageTex = PictureTex{}; // no picture: let go of the GPU copies
    app.runtime.sourceTex = PictureTex{};
    app.runtime.previewTex = PictureTex{};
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
  const ViewGeo vg = app.controller.editor.viewGeo();
  float ox, oy;
  app.controller.editor.viewOrigin(vg, ox, oy);
  ctx.setFillColor(kColorWhite);
  ctx.fillRect(ox, oy, vg.W, vg.H);
  // A straightened image with "Keep full canvas" has transparent corners;
  // a neutral backdrop keeps them from reading as part of a white picture.
  if (app.state.editor.adjust.expand() && app.state.editor.adjust.angle() != 0.0f) {
    ctx.setFillColor(kColorEmptyCorner);
    ctx.fillRect(ox, oy, vg.W, vg.H);
  }

  ctx.save();
  ctx.beginPath();
  ctx.rect(ox, oy, vg.W, vg.H);
  ctx.clip();
  ctx.translate(ox, oy);
  ctx.save();
  ctx.scale(app.state.editor.zoom, app.state.editor.zoom);
  const float docW = app.state.editor.docWidth(), docH = app.state.editor.docHeight();
  // The picture as edited.
  const auto drawAfter = [&]() {
    if (showPreview(app.state, app.workers)) {
      // Mid-drag (or awaiting the background full-res render) preview: smaller
      // image stretched to the full document size
      // (bilinear), so layout/zoom are unaffected by its lower resolution.
      if (const auto &t = previewTexture(app, app.state.editor.previewImage))
        ctx.drawTexture(t, 0, 0, docW, docH);
      else
        ctx.drawImage(*app.state.editor.previewImage, 0, 0, docW, docH);
    } else {
      if (const auto &t = pictureTexture(app.runtime.imageTex, app.state.editor.image))
        ctx.drawTexture(t, 0, 0);
      else
        ctx.drawImage(*app.state.editor.image, 0, 0);
    }
  };
  // The same picture with every edit off (crop and rotation kept).
  const auto drawBefore = [&]() {
    if (const std::shared_ptr<CanvasImage> &before = app.state.editor.beforeView) {
      if (const auto &t = pictureTexture(app.runtime.sourceTex, before))
        ctx.drawTexture(t, 0, 0, docW, docH);
      else
        ctx.drawImage(*before, 0, 0, docW, docH);
    } else {
      drawAfter();
    }
  };
  if (app.state.editor.compare == CompareMode::Before) {
    drawBefore();
  } else if (app.state.editor.compare == CompareMode::Split) {
    const float x = docW * app.state.editor.splitPos;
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
    drawAfter();
    paintClipOverlay(app, ctx, docW, docH);
    if (app.controller.editor.cropToolActive())
      paintCropOverlay(app.state, ctx);
    else if (maskToolActive(app.state))
      paintMaskOverlay(app.state, ctx);
  }
  ctx.restore();
  if (app.state.editor.compare != CompareMode::Off)
    paintCompareOverlay(app.state, ctx); // labels and the split line (screen space)
  ctx.restore(); // the picture clip and offset
  // A hairline (one device pixel) just outside the picture.
  const float hair = 1.0f / app.state.editor.dpr;
  ctx.setStrokeColor(kColorCanvasBorder);
  ctx.setLineWidth(hair);
  ctx.beginPath();
  ctx.rect(ox - hair / 2, oy - hair / 2, vg.W + hair, vg.H + hair);
  ctx.stroke();
  paintViewBars(app.state, ctx, vg);
}