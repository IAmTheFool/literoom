// app/constants/activity.hpp: the sidebar tabs (Activity) and their ids (ActivityId)
#pragma once

#include <string>

// A sidebar tab in the activity bar.
struct Activity {
  int id;
  std::string title;
  std::string icon; // single glyph
};

enum ActivityId : int {
  kNeverSeenActivity = -2, // sentinel for "no tab observed yet"; never a real state
  kNoActivity = -1,
  kInfoActivity = 0,
  kAdjustActivity = 1,
  kCropActivity = 2,
  kRotateActivity = 3,
  kCurveActivity = 4,
  kColorMixActivity = 5,
  kColorGradingActivity = 6,
  kMasksActivity = 7,
  kExportActivity = 8,
  kHistoryActivity = 9,
  kPresetsActivity = 10,
  kSnapshotsActivity = 11,
  kLutsActivity = 12,
  kCloneActivity = 13,
};
