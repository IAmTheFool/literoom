// app/presets.hpp: presets and Copy / Paste Settings
#pragma once

#include <algorithm> // std::min
#include <cstddef>   // size_t
#include <string>    // std::string
#include <utility>   // std::move

#include "app/constants.hpp"     // kPresetRows
#include "app/state/state.hpp"
#include "app/saved_edits.hpp"   // pictureLabel
#include "io/file_utils.hpp"     // baseName
#include "io/preset.hpp"         // Preset, kPresetNameMax, presetDir, listPresetFiles,
                                 // loadPresetFile, savePresetFile, deletePresetFile,
                                 // sanitizePresetName

// ---------------- Presets ----------------
// A preset is a saved look (sliders, curves, Color Mixer, Color Grading; see
// io/preset.hpp). They live as small files in presetDir(); the list
// (state.ui.presets.list) is a cache of what is there, re-read when the pane is opened and after every save
// or delete (never per frame).
inline void refreshPresets(const std::string &select = std::string()) {
  state.ui.presets.list.clear();
  state.ui.presets.sel = -1;
  const std::string dir = presetDir();
  for (const std::string &fn : listPresetFiles(dir)) {
    if (state.ui.presets.list.size() >= kPresetRows)
      break;
    Preset p;
    std::string err;
    if (!loadPresetFile(dir + "/" + fn, &p, &err))
      continue; // a damaged file is skipped, not fatal
    state.ui.presets.list.push_back({p.name, dir + "/" + fn, std::move(p)});
    if (!select.empty() && state.ui.presets.list.back().name == select)
      state.ui.presets.sel = static_cast<int>(state.ui.presets.list.size()) - 1;
  }
}

// Replaces the look with preset i: one undo step, "Preset: <name>" in History.
// Crop, rotation and masks are not touched.
inline void applyPresetEntry(size_t i) {
  if (state.editor.dragging || !state.editor.original || i >= state.ui.presets.list.size())
    return;
  state.ui.presets.sel = static_cast<int>(i);
  const PresetEntry &e = state.ui.presets.list[i];
  if (!state.editor.adjust.applyPreset(e.preset)) {
    setStatus("Already looks like \"" + e.name + "\"", false);
    return;
  }
  state.ui.dropCurveSelection(); // the preset replaced the curves
  state.editor.markAdjustDirty(); // re-render through the normal (drag-safe) path
  state.editor.markDirty();
  setStatus("Applied preset: " + e.name, false);
}

// Saves the current look under the name typed in the field.
inline void saveCurrentPreset() {
  if (!state.editor.original)
    return;
  const std::string name = sanitizePresetName(
      state.ui.names.preset ? state.ui.names.preset->text : std::string());
  if (name.empty()) {
    setStatus("Type a name for the preset first", true);
    return;
  }
  std::string err;
  if (!savePresetFile(presetDir(), state.editor.adjust.currentPreset(name), &err)) {
    setStatus("Couldn't save preset: " + err, true);
    return;
  }
  refreshPresets(name);
  if (state.ui.names.preset) {
    state.ui.names.preset->text.clear();
    state.ui.names.preset->cursor = 0;
    state.ui.names.preset->scrollOffset = 0.0f;
    state.ui.names.preset->dirty = true;
  }
  setStatus("Saved preset: " + name, false);
}

inline void deleteSelectedPreset() {
  if (state.ui.presets.sel < 0 || static_cast<size_t>(state.ui.presets.sel) >= state.ui.presets.list.size())
    return;
  const PresetEntry e = state.ui.presets.list[static_cast<size_t>(state.ui.presets.sel)];
  if (!deletePresetFile(e.path)) {
    setStatus("Couldn't delete " + baseName(e.path), true);
    return;
  }
  refreshPresets();
  setStatus("Deleted preset: " + e.name, false);
}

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

// ---------------- Copy / Paste Settings ----------------
// Same payload as a preset (the look only), kept in memory instead of a file.

inline void copySettings() {
  if (!state.editor.original)
    return;
  state.ui.clipboard.settings = state.editor.adjust.currentPreset(std::string());
  state.ui.clipboard.settingsFrom = pictureLabel(state.editor.imagePath);
  setStatus("Copied settings from " + state.ui.clipboard.settingsFrom, false);
}

inline void pasteSettings() {
  if (state.editor.dragging || !state.editor.original)
    return;
  if (!state.ui.clipboard.settings) {
    setStatus("Copy settings from a photo first", true);
    return;
  }
  Preset p = *state.ui.clipboard.settings;
  p.name = "Pasted"; // History shows "Preset: Pasted"
  if (!state.editor.adjust.applyPreset(p)) {
    setStatus("Already has these settings", false);
    return;
  }
  state.ui.dropCurveSelection();
  state.editor.markAdjustDirty();
  state.editor.markDirty();
  setStatus("Pasted settings from " + state.ui.clipboard.settingsFrom, false);
}

