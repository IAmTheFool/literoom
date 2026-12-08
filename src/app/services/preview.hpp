// app/services/preview.hpp: is the drag preview standing in for the real picture?
//
// It asks the render worker, so it lives here and not in state/ (state must
// not depend on workers).
#pragma once

#include "app/state/state.hpp"
#include "app/services/workers.hpp" // Workers

// True while `previewImage` stands in for `image`: during a drag, and after it
// until the background full-resolution render lands.
inline bool showPreview(const State &state, const Workers &workers) {
  return state.editor.chain.previewImage &&
         (state.editor.chain.dragging || workers.render.outstanding());
}

