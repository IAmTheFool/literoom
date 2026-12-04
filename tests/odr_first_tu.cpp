// tests/odr_first_tu.cpp - the FIRST translation unit of the ODR check
// (literoom_odr_test, see CMakeLists.txt): the app headers (app/app_all.hpp, the
// include list of main.cpp) compiled into the test, like golden_render_test.cpp
// and lut_pane_test.cpp do, plus the real main() of this executable.
//
// The test never starts the editor. It asks both translation units for the
// addresses of the app's shared objects and functions (tests/odr_probe.hpp) and
// fails if any differ: that is a `static` that came back into an app header.
// (A definition that is neither `static` nor `inline` does not get this far: it
// is a "multiple definition" link error.)
#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"
#include "engine/mask/sam_segmenter.hpp"
#include "engine/io/exif.hpp"
#include "engine/io/minijson.hpp"
#include "engine/detail/detail_layer.hpp"
#include "engine/detail/neighbor_fx.hpp"
// Standard headers the app headers use (kept for the probes below).
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <condition_variable>
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <unordered_map>
#include <variant>
#include <vector>
#include "app/app_all.hpp"

#include "odr_probe.hpp"

static OdrProbe odrProbeFirstTu() {
  return OdrProbe{&state,
                  &workers(),
                  &state.lut,
                  &controller,
                  &kCropAspects,
                  reinterpret_cast<void (*)()>(&UiController::setStatus),
                  reinterpret_cast<void (*)()>(&currentLutStatus),
                  &state.ui,
                  &gAdjustTab,
                  &gTextFields};
}

int main() {
  const OdrProbe a = odrProbeFirstTu();
  const OdrProbe b = odrProbeSecondTu();

  int bad = 0;
  const auto check = [&bad](const char *what, bool same) {
    std::printf("%-22s %s\n", what, same ? "one object" : "TWO COPIES");
    if (!same)
      ++bad;
  };
  check("editor state", a.state == b.state);
  check("Workers", a.workers == b.workers);
  check("LUT state", a.luts == b.luts);
  check("controller", a.controller == b.controller);
  check("crop aspects table", a.cropAspects == b.cropAspects);
  check("UiController::setStatus", a.setStatusFn == b.setStatusFn);
  check("currentLutStatus()", a.lutStatusFn == b.lutStatusFn);
  check("UI state", a.uiState == b.uiState);
  check("Adjust tab (gAdjustTab)", a.adjustTab == b.adjustTab);
  check("text-field list", a.textFields == b.textFields);

  if (bad != 0) {
    std::fprintf(stderr,
                 "\nODR check failed: %d shared thing(s) exist once per .cpp. "
                 "Something in src/app/ is `static` again: make it `inline`\n",
                 bad);
    return 1;
  }
  return 0;
}