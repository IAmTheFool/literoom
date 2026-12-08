// app/shell/center_column.hpp: canvas and filmstrip
// (the "no image" placeholder now lives in main.cpp, under the titlebar)
#pragma once

#include <cmath>      // std::pow, std::abs
#include <cstdint>    // uint32_t
#include <functional> // std::function
#include <memory>     // std::make_shared
#include <optional>   // std::optional
#include <utility>    // std::move

#include "liteui.hpp" // View, Size, Display, Cursor, CanvasContext,
                      // PointerEvent, WheelEvent, MouseButton, FlexDirection

#include "app/app.hpp" // App
#include "app/canvas/canvas_paint.hpp"   // paintCanvas
#include "app/canvas/canvas_tool.hpp"    // CanvasTool
#include "app/constants/layout.hpp" // kZoomStep
#include "app/controller/controller.hpp" // controller (incl. controller.ui.activeTool)
#include "app/state/state.hpp"
#include "app/widgets/filmstrip.hpp" // kFilmH, kFilmCellW, paintFilmstrip

// ---- Center column: canvas viewport on top, filmstrip underneath ----
// Keeps the filmstrip under the picture only, so the sidebar keeps its
// full height. The whole workspace (this column included) is only shown while
// an image is open.
inline View buildCenterColumn(App &app) {
  View centerColumn;
  centerColumn.style.direction = FlexDirection::Column;
  centerColumn.style.height = Size::full();
  centerColumn.style.flexGrow = 1;

  // ---- Canvas: fills the whole area under the toolbar ----
  // The canvas is as big as that area, whatever the zoom; paintCanvas draws the
  // picture into it, centered or scrolled (see ViewGeo).
  View canvas;
  canvas.isCanvas = true;
  canvas.style.width = Size::full();
  canvas.style.flexGrow = 1;
  // The final size, on every relayout (window resize included).
  canvas.onLayout = [&app](float, float, float w, float h) {
    app.controller.viewport.setViewSize(w, h); // keeps the scroll offsets in range
  };

  canvas.onPaint = [&app = std::as_const(app)](CanvasContext &ctx) { paintCanvas(app, ctx); };
  // Repaint requests (state.editor.invalidate(), from any thread) arrive
  // through the damage handle; LiteUI drains it on every poll. The per-frame
  // pump itself runs from main()'s ui.setPollHandler.
  canvas.canvasDamage = app.state.editor.damage.shared();
  // RGB readout under the cursor. Pointer moves have no return value; a
  // change just marks the canvas dirty so the next poll repaints it.
  canvas.onPointerLeave = [&app](PointerEvent &) {
    if (app.controller.ui.hoverClear())
      app.controller.editor.repaint();
  };
  // Left-button gestures go to the active CanvasTool (the crop selection, the
  // white-balance picker, the mask tools: see app/canvas/canvas_tool.hpp); this
  // file knows none of them. While comparing, the canvas does nothing but move
  // the split line.
  // `pressed` marks a left press that started on this canvas, so moves and
  // the release of some other gesture crossing it are not taken for a drag.
  // (one pointer owns the gesture, as in bindDrag: a second finger is ignored)
  auto pressed = std::make_shared<std::optional<uint32_t>>();
  // The tool that took that press: it gets the drag and the release even if
  // the open tab changes in between. Null when no tool took it.
  auto dragTool = std::make_shared<CanvasTool *>(nullptr);
  // The pointer that owns a view drag (scrollbar thumb, or panning with the
  // middle button / the left one while no tool is active).
  auto viewPointer = std::make_shared<std::optional<uint32_t>>();
  canvas.onPointerDown = [pressed, dragTool, viewPointer, &app](PointerEvent &e) {
    e.stopPropagation();
    if (e.button == MouseButton::Left)
      app.controller.ui.closeMenus(); // this press never reaches the workspace's handler
    if (*viewPointer)
      return; // another pointer is already moving the view
    if (e.button == MouseButton::Left && app.controller.viewport.viewBarPress(e.x, e.y)) {
      if (app.state.editor.view.drag != ViewDrag::None)
        *viewPointer = e.pointerId;
      return;
    }
    if (e.button == MouseButton::Middle) {
      app.controller.viewport.viewPanBegin(e.x, e.y);
      *viewPointer = e.pointerId;
      return;
    }
    // The tools work in picture-local coordinates (divide by the zoom for
    // image pixels): the canvas coordinates minus the picture's corner.
    float lx, ly;
    app.controller.viewport.viewLocal(e.x, e.y, lx, ly);
    if (e.button == MouseButton::Right) {
      app.controller.ui.closeMenus(); // as for a left press
      if (app.state.editor.view.compare == CompareMode::Off)
        if (CanvasTool *tool = app.controller.ui.activeTool(); tool && tool->engaged())
          tool->pressRight(lx, ly);
      return;
    }
    if (e.button != MouseButton::Left)
      return;
    if (*pressed)
      return; // another pointer is already dragging on the canvas
    *pressed = e.pointerId;
    if (app.state.editor.view.compare != CompareMode::Off) {
      if (app.state.editor.view.compare == CompareMode::Split)
        app.controller.viewport.splitFromX(lx);
      return;
    }
    CanvasTool *tool = app.controller.ui.activeTool();
    if (!tool || !tool->engaged()) {
      // No tool wants the drag: it pans the view.
      pressed->reset();
      app.controller.viewport.viewPanBegin(e.x, e.y);
      *viewPointer = e.pointerId;
      return;
    }
    *dragTool = tool;
    tool->press(lx, ly);
  };
  canvas.onPointerMove = [pressed, dragTool, viewPointer, &app](PointerEvent &e) {
    if (*viewPointer == e.pointerId) {
      app.controller.viewport.viewDragTo(e.x, e.y);
      return;
    }
    float lx, ly;
    app.controller.viewport.viewLocal(e.x, e.y, lx, ly);
    if (app.controller.ui.hoverSample(lx, ly))
      app.controller.editor.repaint();
    if (*pressed != e.pointerId || !e.held(MouseButton::Left))
      return;
    if (app.state.editor.view.compare != CompareMode::Off) {
      if (app.state.editor.view.compare == CompareMode::Split)
        app.controller.viewport.splitFromX(lx);
      return;
    }
    if (CanvasTool *tool = *dragTool)
      tool->drag(lx, ly);
  };
  auto endCanvasDrag = [pressed, dragTool](const PointerEvent &e) {
    if (*pressed != e.pointerId)
      return;
    pressed->reset();
    if (CanvasTool *tool = std::exchange(*dragTool, nullptr))
      tool->release();
  };
  auto endViewDrag = [viewPointer, &app](const PointerEvent &e) {
    if (*viewPointer != e.pointerId)
      return;
    viewPointer->reset();
    app.controller.viewport.viewDragEnd();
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
  // Cursor: the split line drags sideways; an engaged tool picks its own.
  canvas.style.cursor = std::function<Cursor()>([&app]() -> Cursor {
    if (app.state.editor.view.compare == CompareMode::Split)
      return Cursor::ResizeEW;
    if (app.state.editor.view.compare != CompareMode::Off)
      return Cursor::Default;
    if (CanvasTool *tool = app.controller.ui.activeTool(); tool && tool->engaged())
      return tool->cursor();
    return Cursor::Default;
  });
  // Wheel zoom. A notched wheel steps by kZoomStep; a trackpad (precise
  // pixel deltas) zooms continuously. +dy = wheel down = zoom out.
  canvas.onWheel = [&app](WheelEvent &e) {
    if (e.dy == 0.0f)
      return;
    const float f = e.precise ? std::pow(kZoomStep, -e.dy / 40.0f)
                              : (e.dy < 0.0f ? kZoomStep : 1.0f / kZoomStep);
    app.controller.viewport.zoomAbout(app.state.editor.view.zoomDev * f, e.x,
                                e.y); // the point under the pointer stays
    e.stopPropagation();
  };

  centerColumn.addChild(std::move(canvas));

  // Filmstrip: the open folder's pictures, under the canvas.
  View filmstrip;
  filmstrip.isCanvas = true;
  filmstrip.style.width = Size::full();
  filmstrip.style.flexShrink = 0;
  filmstrip.style.height = std::function<Size()>(
      [&app] { return Size::pixel(app.controller.library.shown() ? kFilmH : 0.0f); });
  filmstrip.style.display = std::function<Display()>(
      [&app] {
        return app.controller.library.shown() ? Display::Flex : Display::None;
      });
  // The strip's width (the scroll clamp and ensureVisible need it) comes from
  // layout, so painting only reads.
  filmstrip.onLayout = [&app](float, float, float w, float) {
    app.controller.library.setFilmViewWidth(w);
  };
  filmstrip.onPaint = [&app](CanvasContext &ctx) {
    paintFilmstrip(app.state, app.runtime, ctx);
  };
  filmstrip.style.cursor = Cursor::Pointer;
  filmstrip.canvasDamage = app.state.library.film.damage.shared();
  filmstrip.onPointerDown = [&app](PointerEvent &e) {
    if (e.button != MouseButton::Left)
      return;
    e.stopPropagation();
    app.controller.ui.closeMenus();
    app.controller.library.click(e.x, e.y, e.mods); // modifiers now come with the event
  };
  // Wheel: two cells per notch; a trackpad scrolls by its pixel delta (and
  // honours sideways swipes).
  filmstrip.onWheel = [&app](WheelEvent &e) {
    if (e.precise)
      app.controller.library.scrollBy(std::abs(e.dx) > std::abs(e.dy) ? e.dx : e.dy);
    else if (e.dy != 0.0f)
      app.controller.library.scrollBy((e.dy < 0.0f ? -2.0f : 2.0f) * kFilmCellW);
    else
      return;
    e.stopPropagation();
  };
  centerColumn.addChild(std::move(filmstrip));

  return centerColumn;
}