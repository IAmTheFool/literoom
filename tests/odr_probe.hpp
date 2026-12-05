// tests/odr_probe.hpp - what the ODR check compares between its two translation
// units (see the literoom_odr_test block in CMakeLists.txt).
//
// Each unit fills one of these with the addresses of shared things in the app
// layer. If they are one object program-wide (`inline`), both units report the
// same addresses; a `static` gives each unit its own copy, so they differ.
// (There is no longer a program-wide State, Workers or Controller to compare:
// the App owns them, see app/app.hpp. What is left is the header-level tables
// and functions.)
//
// Add a field here (and to both tests/odr_*_tu.cpp) when a new shared object
// deserves a guard. The names below are the app's own: if one is renamed, the
// test stops compiling, which is the cue to update it.
#pragma once

struct OdrProbe {
  const void *cropAspects; // kCropAspects: a header-level const table
  void (*syncBusyFn)();    // syncBusy: an inline free function has ONE address
  void (*lutStatusFn)();   // a second one (currentLutStatus)
};

// Defined in tests/odr_second_tu.cpp; the first unit calls it.
OdrProbe odrProbeSecondTu();