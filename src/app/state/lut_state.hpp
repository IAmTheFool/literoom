// app/state/lut_state.hpp: the LUTs pane's data (`state.lut`)
//
// The library's .cube files as rows (with their preview thumbnails) and the
// bookkeeping of the background preview batch. State only holds data: what
// changes it is LookController (refresh, apply, import, the per-frame poll),
// what reads it is app/services/lut_queries.hpp.
#pragma once

#include <cstdint> // uint64_t
#include <memory>  // std::shared_ptr
#include <string>  // std::string
#include <vector>  // std::vector

#include "liteui.hpp" // CanvasImage
#include "engine/core/image16.hpp" // Image16

#include "engine/io/lut_library.hpp" // LutEntry

struct LutRow {
  LutEntry entry; // name + path (hash and size arrive with the preview)
  std::shared_ptr<const CanvasImage>
      thumb;                 // null until made, or with no picture open
  std::string error;         // why the file can't be used; "" if it can
  std::string warning;       // "may expect camera-log input"; "" if not
  uint64_t paintVersion = 0; // changes whenever what the row shows changes
};

// What the previews were made for: the picture's pixels and the edit state. A
// change of either makes them stale. The LUTs pane's own changes (choosing a
// LUT, its amount) do not, because a preview shows every LUT on the picture
// WITHOUT the one it has now (see lutPreviewsFollow).
struct LutBuilt {
  bool valid = false;
  const Image16 *source = nullptr;
  uint64_t version = 0;
};

struct LutState {
  std::vector<LutRow> rows;
  bool loaded = false; // the folder was listed since the pane was last opened
  uint64_t paintCounter = 0; // source of LutRow::paintVersion
  uint64_t serial = 0;       // the job whose results are taken in
  LutBuilt built;
  uint64_t cacheEpoch = 1; // bumped when the LUT cache is emptied (see
                           // currentLutStatus)

  // currentLutStatus()'s memo: the edit version and cache epoch the answer was
  // looked up for, and the answer. (Function statics before: one memo per
  // program, whatever State it was asked about.)
  uint64_t statusForVersion = 0;
  uint64_t statusForEpoch = 0;
  LutStatus statusCached = LutStatus::None;
};
