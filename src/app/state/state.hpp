// app/state/state.hpp: the one `state` of the editor
//
// Include this where you used to include app/editor_state.hpp and
// app/ui_state.hpp. State only holds data: it never includes workers.hpp, and
// the logic that changes it lives in the controllers.
//
//   state.editor     the open picture, its edits, zoom, crop / mask tools
//   state.ui         shell, tabs, selections, clipboards, status, histogram
//   state.library    the open folder's pictures (filmstrip)
//   state.exportCfg  the Export pane's settings
//   state.lut        the LUTs pane: its rows and preview batch
//
// Thread model: UI thread only. Workers get copies, never `state`.
#pragma once

#include <algorithm> // std::clamp
#include <cstddef>   // size_t
#include <string>    // std::string
#include <utility>   // std::move

#include "app/state/editor_state.hpp"
#include "app/state/export_state.hpp"
#include "app/state/library_state.hpp"
#include "app/state/lut_state.hpp"
#include "app/state/ui_state.hpp"

#include "app/constants/layout.hpp" // kZoomMin, kZoomMax

struct State {
  EditorState editor;
  UiState ui;
  LibraryState library;
  ExportState exportCfg;
  LutState lut;
};

inline State state;

// showPreview() (the old EditorState::showPreview) needs the render worker, so
// it is NOT here: include app/runtime/preview.hpp where you call it.

// Shows `msg` in the status bar. Kept to one short line: newlines (library
// error strings sometimes have them) become spaces, and long text is cut on
// a UTF-8 boundary with an ellipsis.
inline void setStatus(std::string msg, bool isError) {
  constexpr size_t kMaxLen = 110;
  for (char &c : msg)
    if (c == '\n' || c == '\r')
      c = ' ';
  if (msg.size() > kMaxLen) {
    size_t cut = kMaxLen - 3;
    while (cut > 0 && (static_cast<unsigned char>(msg[cut]) & 0xC0) == 0x80)
      --cut; // don't split a multi-byte character
    msg.resize(cut);
    msg += "...";
  }
  state.ui.statusMsg = std::move(msg);
  state.ui.statusIsError = isError;
}
inline void clearStatus() {
  state.ui.statusMsg.clear();
  state.ui.statusIsError = false;
}

// Sets the zoom from a device-pixel zoom (1.0 = 100%, pixel-exact) and derives
// the logical scale everything else uses. Does not mark dirty.
inline void applyZoomDev(float zoomDev) {
  EditorState &e = state.editor;
  e.zoomDev = std::clamp(zoomDev, kZoomMin, kZoomMax);
  e.zoom = e.zoomDev / e.dpr;
}