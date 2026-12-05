// app/runtime/sync_busy.hpp: true (with a status message) while a sync is running
#pragma once

#include "app/controller/ui_controller.hpp" // UiController::setStatus
#include "app/runtime/workers.hpp"      // Workers

inline bool syncBusy(const Workers &workers, UiController &ui) {
  if (!workers.sync.outstanding())
    return false;
  ui.setStatus("Wait for the sync to finish", true);
  return true;
}