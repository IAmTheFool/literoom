// tests/odr_second_tu.cpp - the SECOND translation unit of the ODR check
// (literoom_odr_test, see CMakeLists.txt). It includes app/app_all.hpp exactly like
// tests/odr_first_tu.cpp does, so it sees the same app headers in the same order
// with no include list to keep in sync, but it must not compile the liteui
// implementation a second time: it never defines LITEUI_IMPLEMENTATION.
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

OdrProbe odrProbeSecondTu() {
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