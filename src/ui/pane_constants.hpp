// ui/pane_constants.hpp: constants that need engine or worker headers
//
// Row counts and sizes of the list panes (they come from library limits), and
// the Color Mixer band colors (they follow the engine's band count). Kept apart
// from ui/layout.hpp so that layout stays free of those includes.
#pragma once

#include <cstddef>

#include "liteui.hpp"               // Color
#include "color/color_mix.hpp"      // kMixBandCount
#include "io/lut_library.hpp"       // kLutMaxFiles
#include "workers/thumb_worker.hpp" // kFilmThumbW, kFilmThumbH 

inline constexpr size_t kLutRows = kLutMaxFiles; 
inline constexpr float kLutRowH =
    kFilmThumbH + 12.0f; // a row with its preview of the picture
inline constexpr float kLutRowNamesH =
    28.0f; // a row with no picture open: just the name

// Display color of each Color Mixer band (UI only; the math is in
// color_mix.hpp).
inline Color mixBandColor(size_t band) {
  static const Color colors[kMixBandCount] = {
      {230, 60, 60, 255},  {240, 140, 50, 255}, {225, 195, 40, 255},
      {70, 180, 80, 255},  {50, 185, 190, 255}, {60, 110, 230, 255},
      {140, 80, 210, 255}, {215, 70, 170, 255}};
  return colors[band];
}
