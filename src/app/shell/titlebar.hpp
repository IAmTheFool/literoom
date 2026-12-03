// app/shell/titlebar.hpp: the title bar (buildTitlebar)
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move
#include <vector>     // std::vector

#include "liteui.hpp" // LiteUI, View, Text, Size, Align, Display, FlexDirection,
                      // EdgeInsets, FontWeight, PointerEvent, MouseButton

#include "app/constants/layout.hpp" // kTitlebarH, kZoomStep
#include "app/constants/theme.hpp" // kColorCloseHover, kColorMenuHover, kColorTextDark,
                                   // kColorTitlebarBg
#include "app/controller/controller.hpp" // controller (editor, ui, library,
                                         // exporter)
#include "app/state/state.hpp"
#include "app/widgets/filmstrip.hpp" // starsText, kLabelDisplay
#include "app/widgets/widgets.hpp"   // MenuItem, menuButton, winButton, titlebarIconBtn
#include "engine/core/geometry.hpp" // GeoOp
#include "engine/io/photo_meta.hpp" // PhotoFlag, kMaxRating, kLabelCount

// Titlebar: title, File/View menus, window controls.
// While no image is open only the title and the window controls are shown;
// the menus and undo/redo appear once an image is selected.
inline View buildTitlebar(LiteUI &ui) {
  // Shows the view only while an image is open.
  auto showWithImage = [](View &v) {
    v.style.display = std::function<Display()>(
        [] { return state.editor.image ? Display::Flex : Display::None; });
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
    controller.ui.closeMenus();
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
    View fileMenu = menuButton(
        "File", 0,
        {
            {"Open Image...", [] { controller.library.openImages(); },
             "Ctrl+O"},
            {"Open Folder...", [] { controller.library.openFolder(); },
             "Ctrl+Shift+O"},
            {"Export...", [] { controller.exporter.exportImage(); }, "Ctrl+E"},
            {"Export Selected...",
             [] { controller.exporter.exportSelected(); }, "Ctrl+Shift+E"},
            {"Export All Shown...",
             [] { controller.exporter.exportAllShown(); }},
            {"Stop Export", [] { controller.exporter.stopExport(); }},
            {"Exit", [&] { ui.requestClose(); }, "Ctrl+Q"},
        });
    showWithImage(fileMenu);
    titlebar.addChild(std::move(fileMenu));
  }

  {
    View viewMenu = menuButton(
        "View", 1,
        {
            {"Zoom In",
             [] { controller.editor.setZoom(state.editor.zoomDev * kZoomStep); },
             "Ctrl+="},
            {"Zoom Out",
             [] { controller.editor.setZoom(state.editor.zoomDev / kZoomStep); },
             "Ctrl+-"},
            {"Actual Size (100%)", [] { controller.editor.setZoom(1.0f); },
             "Ctrl+0"},
            {"Toggle Sidebar", [] { controller.ui.toggleSidebar(); }, "Ctrl+B"},
            {"Toggle Filmstrip", [] { controller.library.toggleVisible(); },
             "F6"},
            {"Previous Image", [] { controller.library.step(-1); }, "Left"},
            {"Next Image", [] { controller.library.step(1); }, "Right"},
            {"Before / After", [] { controller.editor.toggleBefore(); }, "\\"},
            {"Before | After Split", [] { controller.editor.toggleSplit(); },
             "Y"},
            {"Clipping Warnings", [] { controller.ui.toggleClipping(); }, "J"},
            {"Clipping: Per-Channel Colors",
             [] { controller.ui.toggleChannelClipping(); }, "Shift+J"},
        });
    showWithImage(viewMenu);
    titlebar.addChild(std::move(viewMenu));
  }

  {
    View imageMenu = menuButton(
        "Image", 2,
        {
            {"Rotate Left 90\u00B0",
             [] { controller.editor.applyGeoOp(GeoOp::RotateCCW); }, "Ctrl+["},
            {"Rotate Right 90\u00B0",
             [] { controller.editor.applyGeoOp(GeoOp::RotateCW); }, "Ctrl+]"},
            {"Flip Horizontal",
             [] { controller.editor.applyGeoOp(GeoOp::FlipH); }},
            {"Flip Vertical",
             [] { controller.editor.applyGeoOp(GeoOp::FlipV); }},
            {"Auto Tone", [] { controller.editor.autoTone(); }, "A"},
            {"Copy Settings", [] { controller.look.copySettings(); },
             "Ctrl+Shift+C"},
            {"Paste Settings", [] { controller.look.pasteSettings(); },
             "Ctrl+Shift+V"},
            {"Select All Photos", [] { controller.library.selectAll(); },
             "Ctrl+A"},
            {"Sync Settings to Selected",
             [] { controller.editor.syncSettings(); }, "Ctrl+Shift+S"},
            {"Create Virtual Copy",
             [] { controller.library.createVirtualCopy(); }, "Ctrl+Shift+N"},
            {"Delete Virtual Copy",
             [] { controller.library.deleteVirtualCopy(); }},
        });
    showWithImage(imageMenu);
    titlebar.addChild(std::move(imageMenu));
  }

  { // Photo: rating, flag and color label of the open picture (see ratePhoto)
    std::vector<MenuItem> photo;
    for (int s = 1; s <= kMaxRating; ++s)
      photo.push_back({"Rate " + starsText(s),
                       [s] { controller.editor.ratePhoto(s); },
                       std::to_string(s)});
    photo.push_back(
        {"Clear Rating", [] { controller.editor.ratePhoto(0); }, "0"});
    photo.push_back({"Flag as Pick",
                     [] { controller.editor.flagPhoto(PhotoFlag::Pick); },
                     "P"});
    photo.push_back({"Flag as Rejected",
                     [] { controller.editor.flagPhoto(PhotoFlag::Reject); },
                     "X"});
    photo.push_back({"Remove Flag",
                     [] { controller.editor.flagPhoto(PhotoFlag::None); },
                     "U"});
    for (int c = 1; c <= kLabelCount; ++c)
      photo.push_back({std::string("Label ") + kLabelDisplay[c - 1],
                       [c] { controller.editor.labelPhoto(c); },
                       c <= 4 ? std::to_string(5 + c) : std::string()});
    photo.push_back(
        {"Clear Label", [] { controller.editor.labelPhoto(0); }});
    View photoMenu = menuButton("Photo", 3, std::move(photo));
    showWithImage(photoMenu);
    titlebar.addChild(std::move(photoMenu));
  }

  View undoRedoGap;
  undoRedoGap.style.width = Size::pixel(8);
  showWithImage(undoRedoGap);
  titlebar.addChild(std::move(undoRedoGap));

  {
    View undoBtn = titlebarIconBtn(
        "\u21B6", [] { controller.editor.undo(); },
        [] { return controller.editor.canUndo(); });
    showWithImage(undoBtn);
    titlebar.addChild(std::move(undoBtn));
  }
  {
    View redoBtn = titlebarIconBtn(
        "\u21B7", [] { controller.editor.redo(); },
        [] { return controller.editor.canRedo(); });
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
    controller.ui.toggleMaximized(); // the window request stays here
  }));
  titlebar.addChild(
      winButton("\u00D7", kColorCloseHover, [&] { ui.requestClose(); }));

  return titlebar;
}