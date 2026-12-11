// app/state/sidecar_state.hpp: the open picture's standing with its saved-edits
// file (`state.editor.sidecar`)
//
// photo.jpg's edits live in photo.jpg.literoom.json beside it (see the "Saved
// edits" section of EditorController). These few values are all the editor needs
// to know about that file between loading it and writing it again: what was last
// saved, whether the rating or the snapshots changed since, and whether the file
// may be written at all. The saved data itself (the rating, the snapshots) is in
// PhotoRecordState; the edits are in EditorState::adjust.
#pragma once

#include <cstdint> // uint64_t

struct SidecarState {
  // adjust.version() at the last sidecar save / load. Different from the current
  // version = there are edits not saved yet.
  uint64_t savedVersion = 0;
  bool metaDirty = false;      // the rating / flag / label changed since the last save / load
  bool snapshotsDirty = false; // the snapshots changed since the last save / load
  bool colorDirty = false;     // the "Interpret as" choice changed (original only; see saveColorAssign)
  // The picture's saved-edits file exists but could not be read (see
  // SidecarSession::load): SidecarSession::save must not replace it.
  bool blocked = false;
};
