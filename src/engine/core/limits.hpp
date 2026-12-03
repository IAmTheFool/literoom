// engine/core/limits.hpp: numbers that more than one layer needs
//
// Plain numbers only: this header includes nothing but <cstddef>. The IO,
// worker, color and UI layers all include it, so a value is written in one
// place and no layer has to include another just to read it.
//
// RULE for everything in src/app/constants/: include only standard headers, other
// files in this folder, or (theme.hpp only) liteui.hpp for Color. Never an engine, IO or
// worker header. A value that only one module uses stays in that module.
#pragma once

#include <cstddef>

// LUT library (engine/io/lut_library.hpp; the LUTs pane lists this many rows).
inline constexpr std::size_t kLutMaxFiles = 100;

// Filmstrip thumbnail size in px (engine/workers/thumb_worker.hpp; the LUT previews
// use the same size).
inline constexpr int kFilmThumbW = 96;
inline constexpr int kFilmThumbH = 72;

// Hue bands of the Color Mixer (engine/color/color_mix.hpp checks this against
// MixBand; app/constants/theme.hpp has one display color per band).
inline constexpr std::size_t kMixBandCount = 8;
