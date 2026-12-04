// app/runtime/sync_busy.hpp: true (with a status message) while a sync is running
#pragma once

#include "app/controller/ui_controller.hpp" // UiController::setStatus, clearStatus
#include "app/state/state.hpp"
#include "app/runtime/workers.hpp"      // workers()

inline bool syncBusy() {
  if (!workers().sync.outstanding())
    return false;
  UiController::setStatus("Wait for the sync to finish", true);
  return true;
}