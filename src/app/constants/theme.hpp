// app/constants/theme.hpp: the color palette (dark, Lightroom-like)
#pragma once

#include <cstddef>

#include "engine/core/limits.hpp" // kMixBandCount
#include "liteui.hpp"      // Color

// ---------------- Palette (dark, Lightroom-like) ----------------
// Base swatches.
inline constexpr Color kPanelBg{68, 68, 68};
inline constexpr Color kHeaderBg{40, 40, 40};
inline constexpr Color kTitle{176, 176, 176};
inline constexpr Color kLabel{160, 160, 160};
inline constexpr Color kValue{232, 232, 232};
inline constexpr Color kDivider{46, 46, 46};
inline constexpr Color kTrackFill{32, 32, 32};
inline constexpr Color kTrackEdge{104, 104, 104};
inline constexpr Color kThumbFill{196, 196, 196};
inline constexpr Color kThumbEdge{28, 28, 28};
inline constexpr Color kIconRing{205, 205, 205};
inline constexpr Color kIconActiveBg{92, 92, 92};
inline constexpr Color kTransparent{0, 0, 0, 0};

// Semantic names used throughout the UI, mapped onto the swatches above.
inline constexpr Color kColorTransparent = kTransparent;
inline constexpr Color kColorWhite{255, 255, 255, 255}; // real white (image, glyphs)

// Chrome backgrounds.
inline constexpr Color kColorRootBg = kHeaderBg;
inline constexpr Color kColorPanelBg = kPanelBg;         // sidebar
inline constexpr Color kColorTitlebarBg = kHeaderBg;     // titlebar
inline constexpr Color kColorActivityBarBg = kHeaderBg;  // activity bar, idle buttons
inline constexpr Color kColorMenuHover{62, 62, 62, 255}; // menu / win-btn hover
inline constexpr Color kColorActivityHover{84, 84, 84, 255}; // button / tab hover
inline constexpr Color kColorActivityActive = kIconActiveBg; // selected activity btn
inline constexpr Color kColorDivider = kDivider;             // divider bg
inline constexpr Color kColorTrack = kTrackFill;             // slider + scroll track
inline constexpr Color kColorScrollThumb = kTrackEdge;

// Text.
inline constexpr Color kColorTextDark = kValue;    // titles, menu labels
inline constexpr Color kColorTextMid = kTitle;     // info pane, win-btn glyphs
inline constexpr Color kColorTextIcon = kIconRing; // activity bar icons
inline constexpr Color kColorTextMuted = kLabel;   // section titles
inline constexpr Color kColorTextFaint{120, 120, 120, 255}; // placeholders

// Dropdown menu.
inline constexpr Color kColorDropdownBg = kHeaderBg;
inline constexpr Color kColorDropdownBorder = kThumbEdge;
inline constexpr Color kColorDropdownRowHover = kIconActiveBg; // also "selected"

// Window controls / accents.
inline constexpr Color kColorCloseHover{232, 17, 35, 255};
inline constexpr Color kColorDividerHover{100, 140, 220, 255}; // accent (drag, fills)
inline constexpr Color kColorAccent{0, 122, 204, 255};         // primary button
inline constexpr Color kColorAccentHover{30, 140, 220, 255};

// Canvas / viewport.
inline constexpr Color kColorCanvasPlaceholderBg{52, 52, 52, 255};
inline constexpr Color kColorViewportBg{30, 30, 30, 255};
inline constexpr Color kColorCanvasBorder = kTrackEdge;
inline constexpr Color kColorEmptyCorner{50, 50, 50, 255}; // behind transparent
                                                    // corners of a
                                                    // straightened image

// Status bar.
inline constexpr Color kColorStatusBarBg = kHeaderBg;
inline constexpr Color kColorStatusHover = kPanelBg;
inline constexpr Color kColorStatusError{255, 214, 102, 255};

// Display color of each Color Mixer band (UI only; the math is in
// color_mix.hpp).
inline constexpr Color kMixBandColors[kMixBandCount] = {
    {230, 60, 60, 255},  {240, 140, 50, 255}, {225, 195, 40, 255},
    {70, 180, 80, 255},  {50, 185, 190, 255}, {60, 110, 230, 255},
    {140, 80, 210, 255}, {215, 70, 170, 255}};
inline constexpr Color mixBandColor(std::size_t band) {
  return kMixBandColors[band];
}
