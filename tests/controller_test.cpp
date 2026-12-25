
// The single translation unit of the controller test executable
// (literoom_controller_test).
//
// literoom_test (tests/literoom_test.cpp) covers the engine headers one by one.
// This program covers the controllers: it builds a whole App with no window
// (tests/app_fixture.hpp), opens real pictures in a temp folder, drives the same
// controller methods the panes and the canvas tools call, and pumps frames the
// way main() does. It is a separate program so the app headers are compiled into
// this one translation unit and not into the 56-file unit-test program.
//
// To add a test file: create controller/<n>.inc and add an #include below.
// Nothing to change in CMake; forgetting the #include is caught at configure time.

#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "app_fixture.hpp" // fixture::HeadlessApp, ScriptedDialogs, Folder

#include "controller/headless_app.inc"
#include "controller/sidecar.inc"
#include "controller/crop.inc"
#include "controller/view.inc"
#include "controller/picker.inc"
#include "controller/curve_target.inc"
#include "controller/photo.inc"
#include "controller/chain.inc"
#include "controller/color.inc"
#include "controller/formats.inc"
#include "controller/display.inc"
#include "controller/raw_edit.inc"
