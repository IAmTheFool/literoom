// tests/odr_probe.hpp - what the ODR check compares between its two translation
// units (see the literoom_odr_test block in CMakeLists.txt).
//
// Each unit fills one of these with the addresses of shared things in the app
// layer. If they are one object program-wide (`inline`), both units report the
// same addresses; a `static` gives each unit its own copy, so they differ.
//
// Add a field here (and to both tests/odr_*_tu.cpp) when a new shared object
// deserves a guard. The names below are the app's own: if one is renamed, the
// test stops compiling, which is the cue to update it.
#pragma once

struct OdrProbe {
  const void *state;       // the editor state
  const void *workers;     // the one Workers (all eight background threads)
  const void *luts;        // state.lut: the LUTs pane's data (state/lut_state.hpp)
  const void *controller;  // controller: the one Controller (app/controller/controller.hpp)
  const void *cropAspects; // kCropAspects: a header-level const table
  void (*setStatusFn)();   // UiController::setStatus: an inline member function has ONE address
  void (*lutStatusFn)();   // a second one, whose body holds function-local statics
  const void *uiState;     // state.ui: UI-only state (state/ui_state.hpp)
  const void *adjustTab;   // gAdjustTab: the Adjust pane's remembered tab (adjust_pane.hpp)
  const void *textFields;  // gTextFields: the registered name fields (widgets.hpp)
};

// Defined in tests/odr_second_tu.cpp; the first unit calls it.
OdrProbe odrProbeSecondTu();