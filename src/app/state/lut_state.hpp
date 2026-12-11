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
  uint64_t displayBuild = 0; // DisplayColorState::builds: the previews are in the display's colors
};

struct LutState {
  std::vector<LutRow> rows;
  bool loaded = false; // the folder was listed since the pane was last opened
  uint64_t paintCounter = 0; // source of LutRow::paintVersion
  uint64_t serial = 0;       // the job whose results are taken in
  LutBuilt built;
  uint64_t cacheEpoch = 1; // bumped when the LUT cache is emptied (see
                           // resolveCurrentLut)

  // The open picture's LUT as the library resolved it, so the render paths can use
  // the table without reading a file. Filled from the cache or by the LUT resolve
  // worker (resolveCurrentLut / collectLutResolve in lut_queries.hpp); it keeps the table
  // alive, so the cache pushing it out later changes nothing.
  struct Resolved {
    std::string key;     // lutCacheKey of the reference it was resolved for; "" = nothing
    uint64_t epoch = 0;  // cacheEpoch when it was resolved
    LutResolved lut;
  };
  Resolved current;
  Resolved requested; // the job in flight (key and epoch only): so it is asked for once
};
