// app/state/state.hpp: the one `state` of the editor
//
// State only holds data: it never includes workers.hpp, and the logic that
// changes it lives in the controllers.
//
//   state.editor     the open picture, its edits, zoom, crop / mask tools
//   state.ui         shell, tabs, selections, clipboards, status, histogram
//   state.library    the open folder's pictures (filmstrip)
//   state.exportCfg  the Export pane's settings
//   state.lut        the LUTs pane: its rows and preview batch
//
// Thread model: UI thread only. Workers get copies, never `state`.

#pragma once

#include "app/state/editor_state.hpp"
#include "app/state/export_state.hpp"
#include "app/state/library_state.hpp"
#include "app/state/lut_state.hpp"
#include "app/state/ui_state.hpp"

struct State {
  EditorState editor;
  UiState ui;
  LibraryState library;
  ExportState exportCfg;
  LutState lut;
};
