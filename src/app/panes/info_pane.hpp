// app/panes/info_pane.hpp: the Info pane (buildInfoPane)
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display

#include "app/app.hpp" // App
#include "app/constants/activity.hpp"    // kInfoActivity
#include "app/constants/theme.hpp"       // kColorTextMid, kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor.currentPhotoInfo,
                                         // currentColorTag
#include "app/services/saved_edits.hpp"   // pictureLabel
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp"      // sidebarButton
#include "engine/color/color_assign.hpp" // color::Assign
#include "engine/io/app_settings.hpp" // DisplaySource
#include "engine/io/exif.hpp" // exif::describeCamera, describeExposure,
                              // describeFocalLength

// -- "Info" pane: real data about the open image.
inline View buildInfoPane(App &app) {
  View infoPane;
  infoPane.style.direction = FlexDirection::Column;
  infoPane.style.width = Size::full();
  infoPane.style.gap = 6.0f;
  infoPane.style.display = std::function<Display()>([&app] {
    return app.state.ui.activeActivity == kInfoActivity ? Display::Flex
                                                    : Display::None;
  });

  Text infoName;
  infoName.label = std::function<std::string()>([&app] {
    return app.state.editor.chain.image
               ? ("File: " + pictureLabel(app.state.editor.imagePath))
               : std::string("No image open");
  });
  infoName.fontSize = 13.0f;
  infoName.color = kColorTextMid;
  infoName.style.width = Size::full();
  infoPane.addChild(std::move(infoName));

  Text infoDims;
  infoDims.label = std::function<std::string()>([&app] {
    if (!app.state.editor.chain.image)
      return std::string();
    return "Size: " + std::to_string(app.state.editor.chain.image->width) + " x " +
           std::to_string(app.state.editor.chain.image->height) + " px";
  });
  infoDims.fontSize = 13.0f;
  infoDims.color = kColorTextMid;
  infoPane.addChild(std::move(infoDims));

  Text infoZoom;
  infoZoom.label = std::function<std::string()>([&app] {
    return "Zoom: " +
           std::to_string(
               static_cast<int>(app.state.editor.view.zoomDev * 100.0f + 0.5f)) +
           "%";
  });
  infoZoom.fontSize = 13.0f;
  infoZoom.color = kColorTextMid;
  infoPane.addChild(std::move(infoZoom));

  Text infoColor;
  infoColor.label = std::function<std::string()>([&app] {
    if (!app.state.editor.chain.image)
      return std::string();
    const std::string &t = app.controller.photo.currentColorTag().text;
    return t.empty() ? t : "Color: " + t;
  });
  infoColor.fontSize = 13.0f;
  infoColor.color = kColorTextMid;
  infoColor.style.display = std::function<Display()>([&app] {
    return app.state.editor.chain.image &&
                   !app.controller.photo.currentColorTag().text.empty()
               ? Display::Flex
               : Display::None;
  });
  infoPane.addChild(std::move(infoColor));

  // "Interpret as": what to take the file's numbers to mean (Photoshop's Assign
  // Profile). The note under the color line says when that differs from the file.
  Text colorNote;
  colorNote.label = std::function<std::string()>([&app] {
    return app.state.editor.chain.image ? app.controller.photo.currentColorNote()
                                        : std::string();
  });
  colorNote.fontSize = 12.0f;
  colorNote.color = kColorTextMuted;
  colorNote.style.width = Size::full();
  colorNote.style.display = std::function<Display()>([&app] {
    return app.state.editor.chain.image && !app.controller.photo.currentColorNote().empty()
               ? Display::Flex
               : Display::None;
  });
  infoPane.addChild(std::move(colorNote));

  View assign;
  assign.style.direction = FlexDirection::Column;
  assign.style.width = Size::full();
  assign.style.gap = 6.0f;
  assign.style.display = std::function<Display()>([&app] {
    return app.state.editor.chain.image ? Display::Flex : Display::None;
  });
  Text assignTitle;
  assignTitle.label = "Interpret as";
  assignTitle.fontSize = 12.0f;
  assignTitle.color = kColorTextMuted;
  assign.addChild(std::move(assignTitle));
  const auto choice = [&app, &assign](const char *label, color::Assign value) {
    assign.addChild(sidebarButton(
        label, [&app, value] { app.controller.photo.setColorAssign(value); },
        [&app, value] { return app.state.editor.photo.assign == value; }));
  };
  choice("File's profile", color::Assign::None);
  choice("sRGB", color::Assign::Srgb);
  choice("Display P3", color::Assign::DisplayP3);
  choice("Adobe RGB", color::Assign::AdobeRgb);

  Text assignHint;
  assignHint.label = "Saved with the file. Changes how the picture is shown, not its pixels.";
  assignHint.fontSize = 11.0f;
  assignHint.color = kColorTextMuted;
  assignHint.style.width = Size::full();
  assign.addChild(std::move(assignHint));
  infoPane.addChild(std::move(assign));

  // "Display profile": the monitor's color space, for every picture (a setting of this machine, not of the
  // file). Automatic by default (offered once a platform can report one), sRGB, or a profile file.
  View display;
  display.style.direction = FlexDirection::Column;
  display.style.width = Size::full();
  display.style.gap = 6.0f;
  display.style.display = std::function<Display()>([&app] {
    return app.state.editor.chain.image ? Display::Flex : Display::None;
  });
  Text displayTitle;
  displayTitle.label = std::function<std::string()>([&app] {
    return "Display profile: " + app.controller.display.targetName();
  });
  displayTitle.fontSize = 12.0f;
  displayTitle.color = kColorTextMuted;
  displayTitle.style.width = Size::full();
  display.addChild(std::move(displayTitle));
  display.addChild(sidebarButton(
      "sRGB", [&app] { app.controller.display.setSource(DisplaySource::Srgb); },
      [&app] { // Automatic with nothing to ask is sRGB, and the button for it is not there to show it
        const DisplayColorState &d = app.state.editor.display;
        return d.source == DisplaySource::Srgb ||
               (d.source == DisplaySource::Auto && !d.os.available);
      }));
  {
    View autoRow;
    autoRow.style.width = Size::full();
    autoRow.style.display = std::function<Display()>([&app] {
      return app.controller.display.autoAvailable() ? Display::Flex : Display::None;
    });
    autoRow.addChild(sidebarButton(
        "Automatic",
        [&app] { app.controller.display.setSource(DisplaySource::Auto); },
        [&app] { return app.state.editor.display.source == DisplaySource::Auto; }));
    display.addChild(std::move(autoRow));
  }
  display.addChild(sidebarButton(
      "Profile file...", [&app] { app.controller.display.chooseProfileFile(); },
      [&app] { return app.state.editor.display.source == DisplaySource::File; }));
  Text displayNote;
  displayNote.label = std::function<std::string()>(
      [&app] { return app.controller.display.targetNote(); });
  displayNote.fontSize = 11.0f;
  displayNote.color = kColorTextMuted;
  displayNote.style.width = Size::full();
  displayNote.style.display = std::function<Display()>([&app] {
    return app.controller.display.targetNote().empty() ? Display::None : Display::Flex;
  });
  display.addChild(std::move(displayNote));
  // "Soft proof": how an export to another color space will look. Screen only.
  {
    Text proofTitle;
    proofTitle.label = std::string("Soft proof");
    proofTitle.fontSize = 12.0f;
    proofTitle.color = kColorTextMuted;
    display.addChild(std::move(proofTitle));
    auto proofChoice = [&](const char *label, color::ExportSpace space) {
      display.addChild(sidebarButton(
          label, [&app, space] { app.controller.display.setProof(space); },
          [&app, space] { return app.state.editor.display.proof == space; }));
    };
    proofChoice("Off", color::ExportSpace::KeepSource);
    proofChoice("sRGB", color::ExportSpace::Srgb);
    proofChoice("Display P3", color::ExportSpace::DisplayP3);
    proofChoice("Adobe RGB", color::ExportSpace::AdobeRgb);
    display.addChild(sidebarButton(
        "Gamut Warning", [&app] { app.controller.display.toggleGamutWarning(); },
        [&app] { return app.state.editor.display.gamutWarning; }));
  }
  Text displayHint;
  displayHint.label = "How this monitor shows color. Saved for this computer, not with the picture.";
  displayHint.fontSize = 11.0f;
  displayHint.color = kColorTextMuted;
  displayHint.style.width = Size::full();
  display.addChild(std::move(displayHint));
  infoPane.addChild(std::move(display));

  // Camera data from the file's EXIF block. Each row hides itself when the file
  // doesn't say; a picture with none of it gets one muted line instead. GPS is
  // never shown.
  const auto infoRow = [](std::function<std::string()> text,
                          bool muted = false) {
    Text row;
    row.label = text;
    row.fontSize = 13.0f;
    row.color = muted ? kColorTextMuted : kColorTextMid;
    row.style.display = std::function<Display()>(
        [text] { return text().empty() ? Display::None : Display::Flex; });
    return row;
  };
  infoPane.addChild(infoRow([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return {};
    const std::string s =
        exif::describeCamera(app.controller.photo.currentPhotoInfo());
    return s.empty() ? s : "Camera: " + s;
  }));
  infoPane.addChild(infoRow([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return {};
    const std::string &s = app.controller.photo.currentPhotoInfo().lens;
    return s.empty() ? s : "Lens: " + s;
  }));
  infoPane.addChild(infoRow([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return {};
    const std::string s =
        exif::describeExposure(app.controller.photo.currentPhotoInfo());
    return s.empty() ? s : "Exposure: " + s;
  }));
  infoPane.addChild(infoRow([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return {};
    const std::string s = exif::describeFocalLength(
        app.controller.photo.currentPhotoInfo().focalLength);
    return s.empty() ? s : "Focal length: " + s;
  }));
  infoPane.addChild(infoRow([&app]() -> std::string {
    if (!app.state.editor.chain.image)
      return {};
    const std::string &s = app.controller.photo.currentPhotoInfo().dateTaken;
    return s.empty() ? s : "Taken: " + s;
  }));
  infoPane.addChild(infoRow(
      [&app]() -> std::string {
        return app.state.editor.chain.image &&
                       app.controller.photo.currentPhotoInfo().empty()
                   ? "No camera data in this file"
                   : std::string();
      },
      true));

  return infoPane;
}
