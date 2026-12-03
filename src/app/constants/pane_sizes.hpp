// app/constants/pane_sizes.hpp: sizes of the list panes
//
// Plain numbers only: it includes engine/core/limits.hpp (itself just <cstddef>),
// not the library or the workers, so nothing here depends on the engine.
#pragma once

#include <cstddef>

#include "engine/core/limits.hpp" // kLutMaxFiles, kFilmThumbH

inline constexpr size_t kLutRows = kLutMaxFiles;
inline constexpr float kLutRowH =
    kFilmThumbH + 12.0f; // a row with its preview of the picture
inline constexpr float kLutRowNamesH =
    28.0f; // a row with no picture open: just the name
