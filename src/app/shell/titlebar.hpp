// app/shell/titlebar.hpp: the title bar (buildTitlebar)
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp" // LiteUI, View, Text, Size, Align, Display, FlexDirection,
                      // EdgeInsets, FontWeight, PointerEvent, MouseButton

#include "app/app.hpp" // App
#include "app/constants/layout.hpp" // kTitlebarH, kZoomStep
#include "app/constants/theme.hpp" // kColorCloseHover, kColorMenuHover, kColorTextDark,
                                   // kColorTitlebarBg
#include "app/controller/controller.hpp" // controller (editor, ui, library,
                                         // exporter)
#include "app/state/state.hpp"
#include "app/shared/film_list.hpp"  // starsText, kLabelDisplay
#include "app/widgets/widgets.hpp"   // MenuItem, menuButton, winButton, titlebarIconBtn
#include "engine/core/geometry.hpp" // GeoOp
#include "engine/io/photo_meta.hpp" // PhotoFlag, kMaxRating, kLabelCount

// Titlebar: title, File/View menus, window controls.
// While no image is open only the title and the window controls are shown;
// the menus and undo/redo appear once an image is selected.
inline View buildTitlebar(App &app, LiteUI &ui) {
  // Shows the view only while an image is open.
  auto showWithImage = [&app](View &v) {
    v.style.display = std::function<Display()>(
        [&app] { return app.state.editor.chain.image ? Display::Flex : Display::None; });
  };

  View titlebar;
  titlebar.style.direction = FlexDirection::Row;
  titlebar.style.width = Size::full();
  titlebar.style.height = Size::pixel(kTitlebarH);
  titlebar.style.flexShrink = 0;
  titlebar.style.alignItems = Align::Center;
  titlebar.style.backgroundColor = kColorTitlebarBg;
  titlebar.style.borderWidth = 0.0f;
  // Empty space in the titlebar (i.e. not over a button) drags the
  // window, and also closes any open dropdown menu.
  titlebar.onPointerDown = [&](PointerEvent &e) {
    if (e.button != MouseButton::Left)
      return;
    e.stopPropagation();
    app.controller.ui.closeMenus();
    ui.requestMove();
  };

  Text appTitle;
  appTitle.label = std::string("Lite Room");
  appTitle.fontSize = 13.0f;
  appTitle.fontWeight = FontWeight::SemiBold;
  appTitle.color = kColorTextDark;
  appTitle.style.margin = EdgeInsets{0, 16, 0, 14};
  titlebar.addChild(std::move(appTitle));

  {
    View fileMenu = menuButton(app, 
        "File", 0,
        {
            {"Open Image...", [&app] { app.controller.library.openImages(); },
             "Ctrl+O"},
            {"Open Folder...", [&app] { app.controller.library.openFolder(); },
             "Ctrl+Shift+O"},
            {"Export...", [&app] { app.controller.exporter.exportImage(); }, "Ctrl+E"},
            {"Export Selected...",
             [&app] { app.controller.exporter.exportSelected(); }, "Ctrl+Shift+E"},
            {"Export All Shown...",
             [&app] { app.controller.exporter.exportAllShown(); }},
            {"Stop Export", [&app] { app.controller.exporter.stopExport(); }},
            {"Exit", [&] { ui.requestClose(); }, "Ctrl+Q"},
        });
    showWithImage(fileMenu);
    titlebar.addChild(std::move(fileMenu));
  }

  {
    View viewMenu = menuButton(app, 
        "View", 1,
        {
            {"Zoom In",
             [&app] { app.controller.viewport.setZoom(app.state.editor.view.zoomDev * kZoomStep); },
             "Ctrl+="},
            {"Zoom Out",
             [&app] { app.controller.viewport.setZoom(app.state.editor.view.zoomDev / kZoomStep); },
             "Ctrl+-"},
            {"Actual Size (100%)", [&app] { app.controller.viewport.setZoom(1.0f); },
             "Ctrl+0"},
            {"Toggle Sidebar", [&app] { app.controller.ui.toggleSidebar(); }, "Ctrl+B"},
            {"Toggle Filmstrip", [&app] { app.controller.library.toggleVisible(); },
             "F6"},
            {"Previous Image", [&app] { app.controller.library.step(-1); }, "Left"},
            {"Next Image", [&app] { app.controller.library.step(1); }, "Right"},
            {"Before / After", [&app] { app.controller.viewport.toggleBefore(); }, "\\"},
            {"Before | After Split", [&app] { app.controller.viewport.toggleSplit(); },
             "Y"},
            {"Clipping Warnings", [&app] { app.controller.ui.toggleClipping(); }, "J"},
            {"Clipping: Per-Channel Colors",
             [&app] { app.controller.ui.toggleChannelClipping(); }, "Shift+J"},
        });
    showWithImage(viewMenu);
    titlebar.addChild(std::move(viewMenu));
  }

  {
    View imageMenu = menuButton(app, 
        "Image", 2,
        {
            {"Rotate Left 90\u00B0",
             [&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCCW); }, "Ctrl+["},
            {"Rotate Right 90\u00B0",
             [&app] { app.controller.editor.applyGeoOp(GeoOp::RotateCW); }, "Ctrl+]"},
            {"Flip Horizontal",
             [&app] { app.controller.editor.applyGeoOp(GeoOp::FlipH); }},
            {"Flip Vertical",
             [&app] { app.controller.editor.applyGeoOp(GeoOp::FlipV); }},
            {"Auto Tone", [&app] { app.controller.picker.autoTone(); }, "A"},
            {"Copy Settings", [&app] { app.controller.look.copySettings(); },
             "Ctrl+Shift+C"},
            {"Paste Settings", [&app] { app.controller.look.pasteSettings(); },
             "Ctrl+Shift+V"},
            {"Select All Photos", [&app] { app.controller.library.selectAll(); },
             "Ctrl+A"},
            {"Sync Settings to Selected",
             [&app] { app.controller.photo.syncSettings(); }, "Ctrl+Shift+S"},
            {"Create Virtual Copy",
             [&app] { app.controller.library.createVirtualCopy(); }, "Ctrl+Shift+N"},
            {"Delete Virtual Copy",
             [&app] { app.controller.library.deleteVirtualCopy(); }},
        });
    showWithImage(imageMenu);
    titlebar.addChild(std::move(imageMenu));
  }

  { // Photo: rating, flag and color label of the open picture (see ratePhoto)
    std::vector<MenuItem> photo;
    for (int s = 1; s <= kMaxRating; ++s)
      photo.push_back({"Rate " + starsText(s),
                       [s, &app] { app.controller.photo.ratePhoto(s); },
                       std::to_string(s)});
    photo.push_back(
        {"Clear Rating", [&app] { app.controller.photo.ratePhoto(0); }, "0"});
    photo.push_back({"Flag as Pick",
                     [&app] { app.controller.photo.flagPhoto(PhotoFlag::Pick); },
                     "P"});
    photo.push_back({"Flag as Rejected",
                     [&app] { app.controller.photo.flagPhoto(PhotoFlag::Reject); },
                     "X"});
    photo.push_back({"Remove Flag",
                     [&app] { app.controller.photo.flagPhoto(PhotoFlag::None); },
                     "U"});
    for (int c = 1; c <= kLabelCount; ++c)
      photo.push_back({std::string("Label ") + kLabelDisplay[c - 1],
                       [c, &app] { app.controller.photo.labelPhoto(c); },
                       c <= 4 ? std::to_string(5 + c) : std::string()});
    photo.push_back(
        {"Clear Label", [&app] { app.controller.photo.labelPhoto(0); }});
    View photoMenu = menuButton(app, "Photo", 3, std::move(photo));
    showWithImage(photoMenu);
    titlebar.addChild(std::move(photoMenu));
  }

  View undoRedoGap;
  undoRedoGap.style.width = Size::pixel(8);
  showWithImage(undoRedoGap);
  titlebar.addChild(std::move(undoRedoGap));

  {
    View undoBtn = titlebarIconBtn(
        "\u21B6", [&app] { app.controller.editor.undo(); },
        [&app] { return app.controller.editor.canUndo(); });
    showWithImage(undoBtn);
    titlebar.addChild(std::move(undoBtn));
  }
  {
    View redoBtn = titlebarIconBtn(
        "\u21B7", [&app] { app.controller.editor.redo(); },
        [&app] { return app.controller.editor.canRedo(); });
    showWithImage(redoBtn);
    titlebar.addChild(std::move(redoBtn));
  }

  View titlebarSpacer;
  titlebarSpacer.style.flexGrow = 1;
  titlebarSpacer.style.height = Size::full();
  titlebar.addChild(std::move(titlebarSpacer));

  titlebar.addChild(
      winButton("\u2500", kColorMenuHover, [&] { ui.requestMinimize(); }));
  titlebar.addChild(winButton("\u25A1", kColorMenuHover, [&] {
    ui.requestMaximize();
    app.controller.ui.toggleMaximized(); // the window request stays here
  }));
  titlebar.addChild(
      winButton("\u00D7", kColorCloseHover, [&] { ui.requestClose(); }));

  return titlebar;
}