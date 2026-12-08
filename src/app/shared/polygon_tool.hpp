// app/shared/polygon_tool.hpp: polygon / lasso tool (canvas side)
#pragma once

#include <algorithm>  // std::clamp, std::min, std::max
#include <cmath>      // std::hypot
#include <cstddef>    // size_t, std::ptrdiff_t
#include <functional> // std::function
#include <string>     // std::to_string
#include <vector>     // std::vector

#include "app/constants/layout.hpp" // kMaskHitPx
#include "app/state/state.hpp"
#include "app/shared/mask_select.hpp" // selMask, selPart, maskToolActive, selectedIsPolygon,
                                 // maskEdit, maskEditDiscrete, editShapeInView,
                                 // polygonInView, kMaskCtlPolyVertex,
                                 // kMaskCtlPolyMove, kMaskCtlPolyLasso
#include "engine/core/geometry.hpp"     // GeoFrame
#include "engine/mask/mask.hpp"         // Mask, MaskSet
#include "engine/mask/mask_polygon.hpp" // PolyPt, PolygonShape, kPolyMaxPoints, polyContains,
                                 // polyNearestEdge, polySimplify

// ---- Polygon / lasso tool ----
// With a polygon part selected every press edits its outline (like a brush,
// pick another part from the list):
//   click empty space    adds a vertex (on a closed outline: into the nearest
//                        side), and dragging before release places it
//   press on a vertex    drags it; right-click on it removes it
//   press on a side      inserts a vertex there and drags it
//   press inside         moves the whole polygon
// With "Freehand lasso" on, a press starts a new outline and the drag draws it
// (simplified while you draw). The outline is always closed.
inline constexpr float kPolyClampLo = -0.25f; // vertices stay near the picture
inline constexpr float kPolyClampHi = 1.25f;
inline constexpr float kLassoTolPx = 1.5f; // simplification tolerance, screen px

inline float polyClampCoord(float v) {
  return std::clamp(v, kPolyClampLo, kPolyClampHi);
}
// The polygon's vertices in document pixels (what the pointer is measured in).
inline std::vector<PolyPt> polyDocPts(const State &state, const PolygonShape &view) {
  const float W = state.editor.docWidth(), H = state.editor.docHeight();
  std::vector<PolyPt> out;
  out.reserve(view.pts.size());
  for (const PolyPt &p : view.pts)
    out.push_back(PolyPt{p.x * W, p.y * H});
  return out;
}
// The vertex under (px, py), the closest one within the grab tolerance, or -1.
inline int polyVertexAt(const State &state, const std::vector<PolyPt> &dp, float px, float py) {
  const float tol = kMaskHitPx / state.editor.view.zoom;
  int best = -1;
  float bestD = tol;
  for (size_t i = 0; i < dp.size(); ++i) {
    const float d = std::hypot(px - dp[i].x, py - dp[i].y);
    if (d <= bestD) {
      bestD = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}
// What picks an UNSELECTED polygon: a vertex, or inside a closed outline.
inline bool polygonBodyHit(const State &state, const PolygonShape &view, float px, float py) {
  const std::vector<PolyPt> dp = polyDocPts(state, view);
  return polyVertexAt(state, dp, px, py) >= 0 || polyContains(dp, px, py);
}

