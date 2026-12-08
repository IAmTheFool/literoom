// app/shell/no_image_placeholder.hpp: the "no image" screen
// (buildNoImagePlaceholder)
#pragma once

#include <filesystem> // std::filesystem
#include <functional> // std::function
#include <optional>   // std::optional
#include <string>     // std::string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Image, ObjectFit, Size, Display, Justify, Align,
                      // FlexDirection, liteui_image::probeFile

#include "app/app.hpp" // App
#include "app/constants/theme.hpp"       // kColorViewportBg, kColorTextFaint
#include "app/controller/controller.hpp" // controller (library)
#include "app/state/state.hpp"
#include "app/widgets/widgets.hpp" // sidebarButton

// Height the logo is drawn at (logical pixels); the width follows its aspect.
inline constexpr float kLogoH = 406.0f;

// Finds docs/media/literoom-logo.png. The path is tried relative to the working
// directory and then up to four parent folders, so it is found whether the app
// is started from the project root or from a build folder inside it.
inline std::optional<std::string> findLogoPath() {
  namespace fs = std::filesystem;
  const fs::path rel = fs::path("docs") / "media" / "literoom-logo.png";
  std::error_code ec;
  fs::path dir = fs::current_path(ec);
  for (int up = 0; up < 5 && !ec && !dir.empty(); ++up) {
    const fs::path candidate = dir / rel;
    if (fs::exists(candidate, ec) && !ec)
      return candidate.string();
    ec.clear();
    if (dir == dir.parent_path())
      break;
    dir = dir.parent_path();
  }
  return std::nullopt;
}

// Shown instead of the workspace and status bar while no image is open:
// logo, "No image selected" and the Open File / Open Folder buttons.
inline View buildNoImagePlaceholder(App &app) {
  View placeholder;
  placeholder.style.width = Size::full();
  placeholder.style.flexGrow = 1;
  placeholder.style.backgroundColor = kColorViewportBg;
  placeholder.style.justifyContent = Justify::Center;
  placeholder.style.alignItems = Align::Center;
  placeholder.style.direction = FlexDirection::Column;
  placeholder.style.gap = 14.0f;
  placeholder.style.display = std::function<Display()>(
      [&app] { return app.state.editor.chain.image ? Display::None : Display::Flex; });

  // Logo. Skipped if the file is missing or its header cannot be read.
  if (const std::optional<std::string> logoPath = findLogoPath()) {
    const std::optional<liteui_image::ImageInfo> info =
        liteui_image::probeFile(*logoPath);
    if (info && info->width > 0 && info->height > 0) {
      Image logo;
      logo.path = *logoPath; // decoded once, when it is added below
      logo.fit = ObjectFit::Contain;
      logo.style.height = Size::pixel(kLogoH);
      logo.style.width = Size::pixel(kLogoH * static_cast<float>(info->width) /
                                     static_cast<float>(info->height));
      logo.style.flexShrink = 0;
      placeholder.addChild(std::move(logo));
    }
  }

  // Same actions as File > Open Image... / Open Folder... (Ctrl+O,
  // Ctrl+Shift+O).
  View openButtons;
  openButtons.style.direction = FlexDirection::Row;
  openButtons.style.alignItems = Align::Center;
  openButtons.style.gap = 10.0f;

  auto openButton = [](const std::string &label, std::function<void()> onClick,
                       bool primary) {
    View b = sidebarButton(label, std::move(onClick), {}, primary);
    b.style.width = Size::pixel(120);
    b.style.justifyContent =
        Justify::Center; // sidebarButton left-aligns its label
    return b;
  };
  openButtons.addChild(
      openButton("Open File", [&app] { app.controller.library.openImages(); }, true));
  openButtons.addChild(openButton(
      "Open Folder", [&app] { app.controller.library.openFolder(); }, false));
  placeholder.addChild(std::move(openButtons));

  return placeholder;
}