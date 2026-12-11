// app/state/photo_record_state.hpp: what is known about the open PICTURE, as
// opposed to what is being done to it (`state.editor.photo`)
//
// The user's own marks on the picture (rating, flag, colour label, named
// snapshots) are saved in its sidecar but are not edits: no undo step, no change
// to adjust.version(). The camera data and the colour-space tag are read from the
// file itself, once per opened picture, for the Info pane. None of this is
// pixels and none of it is the live edit.
#pragma once

#include <cstdint> // uint64_t

#include "engine/color/color_assign.hpp" // color::Assign, color::ColorProfile
#include "engine/io/color_tag.hpp"  // color_tag::ColorTag
#include "engine/io/exif.hpp"       // exif::PhotoInfo
#include "engine/io/photo_meta.hpp" // PhotoMeta
#include "engine/io/sidecar.hpp"    // SnapshotList

struct PhotoRecordState {
  // The rating / flag / colour label (not an edit: no undo step, see
  // PhotoRecord::ratePhoto). Whether it changed since the last sidecar save
  // is SidecarState::metaDirty.
  PhotoMeta meta;
  // The named snapshots: saved in the sidecar, not edits (see
  // PhotoRecord::addSnapshot). Changes are tracked by
  // SidecarState::snapshotsDirty.
  SnapshotList snapshots;

  // The file's camera data (Info pane); see PhotoRecord::currentPhotoInfo().
  exif::PhotoInfo info;
  uint64_t infoSerial = ~uint64_t{0}; // the imageSerial `info` was read for

  // What the open file says its colour space is (Info pane); see
  // PhotoRecord::currentColorTag().
  color_tag::ColorTag colorTag;
  // The same information as numbers: read together with `colorTag`, so
  // colorTagSerial covers both.
  color::ColorProfile fileProfile;
  uint64_t colorTagSerial = ~uint64_t{0}; // the imageSerial `colorTag` was read for
  // The user's "Interpret as" choice. Unlike the two above it comes from the
  // sidecar (always the original's, also for a virtual copy), and is not an edit.
  color::Assign assign = color::Assign::None;
  // The open's colour notice may still be wiped by a geometry job; show it again
  // when that lands.
  bool colorNoticePending = false;
};
