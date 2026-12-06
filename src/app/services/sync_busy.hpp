// app/services/sync_busy.hpp: true (with a status message) while a sync is running
#pragma once

#include "app/services/status_fn.hpp" // StatusFn
#include "app/services/workers.hpp"   // Workers

inline bool syncBusy(const Workers &workers, const StatusFn &status) {
  if (!workers.sync.outstanding())
    return false;
  status("Wait for the sync to finish", true);
  return true;
}
