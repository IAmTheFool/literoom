// app/panes/presets.hpp: the Presets pane's name field
//
// The presets themselves (list, apply, save, delete, Copy / Paste Settings)
// are LookController (controller.look). Only the text filter of the name field
// stays here: it edits the TextInput, not the picture.
#pragma once

#include <algorithm> // std::min
#include <string>    // std::string

#include "app/state/state.hpp"
#include "engine/io/preset.hpp" // kPresetNameMax

// Keeps the name field to printable ASCII (the TextInput is ASCII-only) and
// the preset name cap. Trimming happens on save, so typing spaces between
// words still works.
inline void filterPresetNameField(const std::string &typed) {
  std::string s;
  for (char c : typed)
    if (c >= 0x20 && c <= 0x7E && s.size() < kPresetNameMax)
      s.push_back(c);
  if (state.ui.names.preset && state.ui.names.preset->text != s) {
    state.ui.names.preset->text = s;
    state.ui.names.preset->cursor = std::min(state.ui.names.preset->cursor, s.size());
    state.ui.names.preset->dirty = true;
  }
}
