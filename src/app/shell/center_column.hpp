// app/shell/center_column.hpp: canvas, "no image" placeholder and filmstrip
#pragma once

#include <cmath>      // std::pow, std::abs
#include <cstdint>    // uint32_t
#include <functional> // std::function
#include <memory>     // std::make_shared
#include <optional>   // std::optional
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, Display, Cursor, CanvasContext,
                      // PointerEvent, WheelEvent, MouseButton, Justify, Align,
                      // FlexDirection

#include "app/canvas/canvas_paint.hpp"   // paintCanvas
#include "app/constants/layout.hpp" // kZoomStep
#include "app/constants/theme.hpp" // kColorTextFaint, kColorViewportBg
#include "app/controller/controller.hpp" // controller (incl. controller.mask: maskPress,
                                         // maskDrag, maskEndDrag, objectPress,
                                         // polygonRightPress), pumpFrame()
#include "app/state/state.hpp"
#include "app/widgets/filmstrip.hpp" // kFilmH, kFilmCellW, paintFilmstrip
#include "app/widgets/widgets.hpp"   // sidebarButton
#include "app/masks/masks.hpp"          // maskToolActive

// ---- Center column: canvas viewport on top, filmstrip underneath ----
// Keeps the filmstrip under the picture only, so the sidebar keeps its
// full height.
inline View buildCenterColumn() {
  View centerColumn;
  centerColumn.style.direction = FlexDirection::Column;
  centerColumn.style.height = Size::full();
  centerColumn.style.flexGrow = 1;

  // ---- Canvas: fills the whole area under the toolbar ----
  // The canvas is as big as that area, whatever the zoom; paintCanvas draws the
  // picture into it, centered or scrolled (see ViewGeo). Only occupies the slot
  // while an image is open; the "no image" placeholder below is the other child
  // for that same slot.
  View canvas;
  canvas.isCanvas = true;
  canvas.style.width = Size::full();
  canvas.style.flexGrow = 1;
  canvas.style.display = std::function<Display()>(
      [] { return state.editor.image ? Display::Flex : Display::None; });
  // The final size, on every relayout (window resize included).
  canvas.onLayout = [](float, float, float w, float h) {
    state.editor.view.w = w;
    state.editor.view.h = h;
    controller.editor.viewGeo(); // keep the scroll offsets in range
  };

  canvas.onPaint = [](CanvasContext &ctx) { paintCanvas(ctx); };
  canvas.canvasDirtySource = [] {
    // Polled once per frame (see liteui.hpp's checkForUpdates) — the right
    // place to do the deferred, expensive part of a slider drag exactly
    // once per frame, no matter how many pointer-move events fired since the
    // last poll.
    pumpFrame();
    bool d = state.editor.dirty;
    state.editor.dirty = false;
    return d;
  };
  // RGB readout under the cursor. Pointer moves have no return value; a
  // change just marks the canvas dirty so the next poll repaints it.
  canvas.onPointerLeave = [](PointerEvent &) {
    if (controller.ui.hoverClear())
      state.editor.dirty = true;
  };
  // Crop-selection dragging (no-ops unless the Crop pane is open).
  // Each is a no-op unless its own pane is open (crop: 2, masks: 7).
  // While comparing, the canvas does nothing but move the split line.
  // `pressed` marks a left press that started on this canvas, so moves and
  // the release of some other gesture crossing it are not taken for a drag.
  // (one pointer owns the gesture, as in bindDrag: a second finger is ignored)
  auto pressed = std::make_shared<std::optional<uint32_t>>();
  // The pointer that owns a view drag (scrollbar thumb, or panning with the
  // middle button / the left one while no tool is active).
  auto viewPointer = std::make_shared<std::optional<uint32_t>>();
  canvas.onPointerDown = [pressed, viewPointer](PointerEvent &e) {
    e.stopPropagation();
    if (e.button == MouseButton::Left)
      controller.ui.closeMenus(); // this press never reaches the workspace's handler
    if (*viewPointer)
      return; // another pointer is already moving the view
    if (e.button == MouseButton::Left && controller.editor.viewBarPress(e.x, e.y)) {
      if (state.editor.view.drag != ViewDrag::None)
        *viewPointer = e.pointerId;
      return;
    }
    if (e.button == MouseButton::Middle) {
      controller.editor.viewPanBegin(e.x, e.y);
      *viewPointer = e.pointerId;
      return;
    }
    // The tools work in picture-local coordinates (divide by the zoom for
    // image pixels): the canvas coordinates minus the picture's corner.
    float lx, ly;
    controller.editor.viewLocal(e.x, e.y, lx, ly);
    if (e.button == MouseButton::Right) {
      if (state.editor.compare == CompareMode::Off) {
        controller.mask.objectPress(lx, ly, true);
        controller.mask.polygonRightPress(lx, ly);
      }
      return;
    }
    if (e.button != MouseButton::Left)
      return;
    if (*pressed)
      return; // another pointer is already dragging on the canvas
    *pressed = e.pointerId;
    if (state.editor.compare != CompareMode::Off) {
      if (state.editor.compare == CompareMode::Split)
        controller.editor.splitFromX(lx);
      return;
    }
    if (!controller.editor.wbPickerActive() &&
        !controller.editor.cropToolActive() && !maskToolActive()) {
      // No tool wants the drag: it pans the view.
      pressed->reset();
      controller.editor.viewPanBegin(e.x, e.y);
      *viewPointer = e.pointerId;
      return;
    }
    if (controller.editor.wbPress(lx, ly)) {
      controller.ui.closeMenus(); // same as cropPress: a canvas press closes any menu
      return;
    }
    controller.editor.cropPress(lx, ly);
    controller.mask.maskPress(lx, ly);
  };
  canvas.onPointerMove = [pressed, viewPointer](PointerEvent &e) {
    if (*viewPointer == e.pointerId) {
      controller.editor.viewDragTo(e.x, e.y);
      return;
    }
    float lx, ly;
    controller.editor.viewLocal(e.x, e.y, lx, ly);
    if (controller.ui.hoverSample(lx, ly))
      state.editor.dirty = true;
    if (*pressed != e.pointerId || !e.held(MouseButton::Left))
      return;
    if (state.editor.compare != CompareMode::Off) {
      if (state.editor.compare == CompareMode::Split)
        controller.editor.splitFromX(lx);
      return;
    }
    controller.editor.cropDrag(lx, ly);
    controller.mask.maskDrag(lx, ly);
  };
  auto endCanvasDrag = [pressed](const PointerEvent &e) {
    if (*pressed != e.pointerId)
      return;
    pressed->reset();
    controller.editor.cropRelease();
    if (state.editor.mask.drag != MaskUi::Drag::None)
      controller.mask.maskEndDrag();
  };
  auto endViewDrag = [viewPointer](const PointerEvent &e) {
    if (*viewPointer != e.pointerId)
      return;
    viewPointer->reset();
    controller.editor.viewDragEnd();
  };
  canvas.onPointerUp = [endCanvasDrag, endViewDrag](PointerEvent &e) {
    endViewDrag(e);
    if (e.button == MouseButton::Left)
      endCanvasDrag(e);
  };
  canvas.onPointerCancel = [endCanvasDrag, endViewDrag](PointerEvent &e) {
    endViewDrag(e);
    endCanvasDrag(e);
  };
  // Cursor: the split line drags sideways; the tools and the picker aim.
  canvas.style.cursor = std::function<Cursor()>([]() -> Cursor {
    if (state.editor.compare == CompareMode::Split)
      return Cursor::ResizeEW;
    if (state.editor.compare != CompareMode::Off)
      return Cursor::Default;
    if (controller.editor.wbPickerActive() ||
        controller.editor.cropToolActive() || maskToolActive())
      return Cursor::Crosshair;
    return Cursor::Default;
  });
  // Wheel zoom. A notched wheel steps by kZoomStep; a trackpad (precise
  // pixel deltas) zooms continuously. +dy = wheel down = zoom out.
  canvas.onWheel = [](WheelEvent &e) {
    if (e.dy == 0.0f)
      return;
    const float f = e.precise ? std::pow(kZoomStep, -e.dy / 40.0f)
                              : (e.dy < 0.0f ? kZoomStep : 1.0f / kZoomStep);
    controller.editor.zoomAbout(state.editor.zoomDev * f, e.x,
                                e.y); // the point under the pointer stays
    e.stopPropagation();
  };

  centerColumn.addChild(std::move(canvas));

  View noImagePlaceholder;
  noImagePlaceholder.style.width = Size::full();
  noImagePlaceholder.style.flexGrow = 1;
  noImagePlaceholder.style.backgroundColor = kColorViewportBg;
  noImagePlaceholder.style.justifyContent = Justify::Center;
  noImagePlaceholder.style.alignItems = Align::Center;
  noImagePlaceholder.style.direction = FlexDirection::Column;
  noImagePlaceholder.style.gap = 14.0f;
  noImagePlaceholder.style.display = std::function<Display()>(
      [] { return state.editor.image ? Display::None : Display::Flex; });

  Text noImageText;
  noImageText.label = std::string("No image selected");
  noImageText.fontSize = 14.0f;
  noImageText.color = kColorTextFaint;
  noImagePlaceholder.addChild(std::move(noImageText));

  // Same actions as File > Open Image... / Open Folder... (Ctrl+O, Ctrl+Shift+O).
  View openButtons;
  openButtons.style.direction = FlexDirection::Row;
  openButtons.style.alignItems = Align::Center;
  openButtons.style.gap = 10.0f;

  auto openButton = [](const std::string &label, std::function<void()> onClick,
                       bool primary) {
    View b = sidebarButton(label, std::move(onClick), {}, primary);
    b.style.width = Size::pixel(120);
    b.style.justifyContent = Justify::Center; // sidebarButton left-aligns its label
    return b;
  };
  openButtons.addChild(openButton(
      "Open File", [] { controller.library.openImages(); }, true));
  openButtons.addChild(openButton(
      "Open Folder", [] { controller.library.openFolder(); }, false));
  noImagePlaceholder.addChild(std::move(openButtons));

  centerColumn.addChild(std::move(noImagePlaceholder));

  // Filmstrip: the open folder's pictures, under the canvas.
  View filmstrip;
  filmstrip.isCanvas = true;
  filmstrip.style.width = Size::full();
  filmstrip.style.flexShrink = 0;
  filmstrip.style.height = std::function<Size()>(
      [] { return Size::pixel(controller.library.shown() ? kFilmH : 0.0f); });
  filmstrip.style.display = std::function<Display()>(
      [] {
        return controller.library.shown() ? Display::Flex : Display::None;
      });
  filmstrip.onPaint = [](CanvasContext &ctx) { paintFilmstrip(ctx); };
  filmstrip.style.cursor = Cursor::Pointer;
  filmstrip.canvasDirtySource = [] {
    controller.library.collectThumbJobs(); // pumpFrame() does not collect thumbnails
    return controller.library.takeDirty();
  };
  filmstrip.onPointerDown = [](PointerEvent &e) {
    if (e.button != MouseButton::Left)
      return;
    e.stopPropagation();
    controller.ui.closeMenus();
    controller.library.click(e.x, e.y, e.mods); // modifiers now come with the event
  };
  // Wheel: two cells per notch; a trackpad scrolls by its pixel delta (and
  // honours sideways swipes).
  filmstrip.onWheel = [](WheelEvent &e) {
    if (e.precise)
      controller.library.scrollBy(std::abs(e.dx) > std::abs(e.dy) ? e.dx : e.dy);
    else if (e.dy != 0.0f)
      controller.library.scrollBy((e.dy < 0.0f ? -2.0f : 2.0f) * kFilmCellW);
    else
      return;
    e.stopPropagation();
  };
  centerColumn.addChild(std::move(filmstrip));

  return centerColumn;
}