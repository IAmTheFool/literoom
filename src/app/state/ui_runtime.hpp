// app/state/ui_runtime.hpp: UI objects that are not editor data (`app.runtime`)
//
// The GPU copies of the pictures and of the filmstrip thumbnails, the registry of name fields, and the list of
// canvases that decide their own repaint. None of it is an edit or a picture, and some of
// it holds GPU objects, so it is not part of `State` (which is data only). The
// App owns the one instance and destroys it before the window goes away.
//
// Thread model: UI thread only.
#pragma once

#include <functional> // std::function
#include <memory>     // std::shared_ptr, std::weak_ptr
#include <string>     // std::string
#include <unordered_map> // std::unordered_map
#include <vector>     // std::vector

#include "liteui.hpp" // CanvasDamage, CanvasImage, CanvasTexture, KeyEvent, TextInputState

// A GPU texture (`tex`) and the image it was made from (`of`): the texture is
// replaced when `of` changes. (See pictureTexture in canvas_paint.hpp.)
struct PictureTex {
  std::shared_ptr<const CanvasImage> of; // the picture `tex` shows (held, so
                                         // its address cannot be reused)
  std::shared_ptr<CanvasTexture> tex;
};

// A registered name field: its shared `TextInputState` and the `onKeyDown` the
// `TextInput` was built with. A global shortcut is matched BEFORE the focused
// view's onKeyDown and a match ends the dispatch, so a plain-key shortcut
// (Left, Right, Delete, Enter) would starve a focused text input of that key
// even when the shortcut stands down. Fields are registered so those shortcuts
// can hand the key to the field instead. (See registerTextField in widgets.hpp.)
struct TextFieldKeys {
  std::shared_ptr<TextInputState> state;
  std::function<void(KeyEvent)> onKeyDown;
};

// A canvas whose repaint is decided by comparing state, not by a push from the
// code that changed it. The registry only keeps a weak reference, so a canvas
// that is destroyed (a rebuilt row) drops out on its own. (See pollDamage in
// controller.hpp.)
struct DamagePoll {
  std::weak_ptr<CanvasDamage> damage;
  std::function<bool()> changed;
};

struct UiRuntime {
  // The main canvas draws up to three pictures: the edited image, the original
  // ("source", for Before and Split) and the mid-drag preview. Each has a
  // CanvasTexture of its own, made lazily when first painted.
  // `mutable`: these are caches of GPU copies of state, filled by the first
  // draw (a texture needs the canvas it is drawn on), not state themselves. They
  // are what lets the canvas painter take a `const App &`.
  mutable PictureTex imageTex, sourceTex, previewTex;
  // The filmstrip's thumbnails on the GPU, by FilmEntry::path (a virtual copy's
  // path is its own). Made while painting, dropped when the folder changes (see
  // filmThumbTexture in widgets/filmstrip.hpp).
  std::unordered_map<std::string, PictureTex> filmTex;
  std::string filmTexFolder; // the folder `filmTex` was made for
  std::vector<TextFieldKeys> textFields; // only ever appended to
  std::vector<DamagePoll> damagePolls;
};
