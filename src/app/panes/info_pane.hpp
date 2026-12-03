// app/panes/info_pane.hpp: the Info pane (buildInfoPane)
#pragma once

#include <functional> // std::function
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, FlexDirection, Display

#include "app/constants/activity.hpp"    // kInfoActivity
#include "app/constants/theme.hpp"       // kColorTextMid, kColorTextMuted
#include "app/controller/controller.hpp" // controller.editor.currentPhotoInfo,
                                         // currentColorTag
#include "app/runtime/saved_edits.hpp"   // pictureLabel
#include "app/state/state.hpp"
#include "engine/io/exif.hpp" // exif::describeCamera, describeExposure,
                              // describeFocalLength

// -- "Info" pane: real data about the open image.
inline View buildInfoPane() {
  View infoPane;
  infoPane.style.direction = FlexDirection::Column;
  infoPane.style.width = Size::full();
  infoPane.style.gap = 6.0f;
  infoPane.style.display = std::function<Display()>([] {
    return state.ui.activeActivity == kInfoActivity ? Display::Flex
                                                    : Display::None;
  });

  Text infoName;
  infoName.label = std::function<std::string()>([] {
    return state.editor.image
               ? ("File: " + pictureLabel(state.editor.imagePath))
               : std::string("No image open");
  });
  infoName.fontSize = 13.0f;
  infoName.color = kColorTextMid;
  infoName.style.width = Size::full();
  infoPane.addChild(std::move(infoName));

  Text infoDims;
  infoDims.label = std::function<std::string()>([] {
    if (!state.editor.image)
      return std::string();
    return "Size: " + std::to_string(state.editor.image->width) + " x " +
           std::to_string(state.editor.image->height) + " px";
  });
  infoDims.fontSize = 13.0f;
  infoDims.color = kColorTextMid;
  infoPane.addChild(std::move(infoDims));

  Text infoZoom;
  infoZoom.label = std::function<std::string()>([] {
    return "Zoom: " +
           std::to_string(
               static_cast<int>(state.editor.zoomDev * 100.0f + 0.5f)) +
           "%";
  });
  infoZoom.fontSize = 13.0f;
  infoZoom.color = kColorTextMid;
  infoPane.addChild(std::move(infoZoom));

  Text infoColor;
  infoColor.label = std::function<std::string()>([] {
    if (!state.editor.image)
      return std::string();
    const std::string &t = controller.editor.currentColorTag().text;
    return t.empty() ? t : "Color: " + t;
  });
  infoColor.fontSize = 13.0f;
  infoColor.color = kColorTextMid;
  infoColor.style.display = std::function<Display()>([] {
    return state.editor.image &&
                   !controller.editor.currentColorTag().text.empty()
               ? Display::Flex
               : Display::None;
  });
  infoPane.addChild(std::move(infoColor));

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
  infoPane.addChild(infoRow([]() -> std::string {
    if (!state.editor.image)
      return {};
    const std::string s =
        exif::describeCamera(controller.editor.currentPhotoInfo());
    return s.empty() ? s : "Camera: " + s;
  }));
  infoPane.addChild(infoRow([]() -> std::string {
    if (!state.editor.image)
      return {};
    const std::string &s = controller.editor.currentPhotoInfo().lens;
    return s.empty() ? s : "Lens: " + s;
  }));
  infoPane.addChild(infoRow([]() -> std::string {
    if (!state.editor.image)
      return {};
    const std::string s =
        exif::describeExposure(controller.editor.currentPhotoInfo());
    return s.empty() ? s : "Exposure: " + s;
  }));
  infoPane.addChild(infoRow([]() -> std::string {
    if (!state.editor.image)
      return {};
    const std::string s = exif::describeFocalLength(
        controller.editor.currentPhotoInfo().focalLength);
    return s.empty() ? s : "Focal length: " + s;
  }));
  infoPane.addChild(infoRow([]() -> std::string {
    if (!state.editor.image)
      return {};
    const std::string &s = controller.editor.currentPhotoInfo().dateTaken;
    return s.empty() ? s : "Taken: " + s;
  }));
  infoPane.addChild(infoRow(
      []() -> std::string {
        return state.editor.image &&
                       controller.editor.currentPhotoInfo().empty()
                   ? "No camera data in this file"
                   : std::string();
      },
      true));

  return infoPane;
}
