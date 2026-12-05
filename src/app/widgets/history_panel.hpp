// app/widgets/history_panel.hpp: the History panel
#pragma once

#include <cmath>      // std::lround, std::round
#include <cstddef>    // size_t
#include <functional> // std::function
#include <optional>   // std::nullopt
#include <string>     // std::string, std::to_string
#include <utility>    // std::move

#include "liteui.hpp" // View, Text, Size, Align, EdgeInsets, Overflow,
                      // TextWrap, Display, Color

#include "app/app.hpp" // App
#include "app/constants/activity.hpp" // kHistoryActivity
#include "app/constants/layout.hpp" // kMaskTrackW
#include "app/constants/theme.hpp" // kColorActivityBarBg, kColorActivityHover, kColorDividerHover,
                                   // kColorDropdownRowHover, kColorTextDark, kColorTextMuted
#include "app/state/state.hpp"
#include "app/masks/masks.hpp" // selectedMask, selectedPart, selMask, selPart,
                         // shapeInView, editShapeInView, kMaskCtlAdj
#include "app/controller/controller.hpp" // controller.editor
#include "app/widgets/widgets.hpp"       // SliderSpec, buildSliderRow
#include "engine/core/adjustments.hpp"  // AdjustmentSpec, AdjId
#include "engine/core/geometry.hpp"     // GeoFrame
#include "engine/mask/mask.hpp"         // Mask, MaskPart, maskOpName, maskTypeName
#include "engine/mask/mask_geom.hpp"    // RadialShape, LinearShape
// ---------------- History panel ----------------
// Row r shows step (n - 1 - r): newest at the top, the untouched picture at
// the bottom. There are kMaxUndoSteps + 1 rows, shown only for steps that
// exist (the view tree is built once, like the mask list).
// (The row -> step mapping and the jump are controller.editor.
// historyStepForRow / jumpToHistory.)

inline View buildHistoryRow(App &app, size_t r) {
  View b;
  b.style.width = Size::full();
  b.style.height = Size::pixel(26);
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.alignItems = Align::Center;
  b.style.padding = EdgeInsets{0, 10, 0, 10};
  b.style.overflowX = Overflow::Hidden;
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([r, &app] {
    return app.state.ui.activeActivity == kHistoryActivity &&
                   r < app.state.editor.adjust.historySize()
               ? Display::Flex
               : Display::None;
  });
  const auto isCur = [r, &app] {
    return app.controller.editor.historyStepForRow(r) ==
           app.state.editor.adjust.historyIndex();
  };
  b.style.backgroundColor = std::function<Color()>([isCur]() -> Color {
    return isCur() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isCur] { return isCur() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [r, &app] {
    app.controller.editor.jumpToHistory(app.controller.editor.historyStepForRow(r));
  };

  Text t;
  t.label = std::function<std::string()>([r, &app]() -> std::string {
    // Skip the diffing entirely while the pane is closed.
    if (app.state.ui.activeActivity != kHistoryActivity)
      return std::string();
    const size_t s = app.controller.editor.historyStepForRow(r);
    return s < app.state.editor.adjust.historySize() ? app.state.editor.adjust.historyLabel(s)
                                          : std::string();
  });
  t.fontSize = 13.0f;
  t.wrap = TextWrap::NoWrap;
  // Steps ahead of the current one (what Redo would bring back) are dimmed.
  t.color = std::function<Color()>([r, &app]() -> Color {
    return app.controller.editor.historyStepForRow(r) >
                   app.state.editor.adjust.historyIndex()
               ? kColorTextMuted
               : kColorTextDark;
  });
  b.addChild(std::move(t));
  return b;
}

// One row of the selected mask's PART list: "1   Radial", "2   Subtract:
// Brush". Shown only while the mask has more than one part (a one-part mask
// looks exactly as it always did).
inline View buildPartRow(App &app, size_t j) {
  View b;
  b.style.width = Size::full();
  b.style.height = Size::pixel(26);
  b.style.flexShrink = 0;
  b.style.borderRadius = 4.0f;
  b.style.alignItems = Align::Center;
  b.style.padding = EdgeInsets{0, 10, 0, 18};
  b.style.hoverColor = kColorActivityHover;
  b.style.display = std::function<Display()>([j, &app] {
    const Mask *m = selectedMask(app.state);
    return m && m->parts.size() > 1 && j < m->parts.size() ? Display::Flex
                                                           : Display::None;
  });
  const auto isSel = [j, &app] {
    return selMask(app.state) >= 0 && static_cast<size_t>(selPart(app.state)) == j;
  };
  b.style.backgroundColor = std::function<Color()>([isSel]() -> Color {
    return isSel() ? kColorDropdownRowHover : kColorActivityBarBg;
  });
  b.style.borderWidth =
      std::function<float()>([isSel] { return isSel() ? 1.0f : 0.0f; });
  b.style.borderColor = kColorDividerHover;
  b.onClick = [j, &app] {
    app.controller.mask.pickPart(static_cast<int>(j)); // moves the handles to it
  };

  Text t;
  t.label = std::function<std::string()>([j, &app]() -> std::string {
    const Mask *m = selectedMask(app.state);
    if (!m || j >= m->parts.size())
      return std::string();
    std::string s = std::to_string(j + 1) + "   ";
    if (j > 0)
      s += std::string(maskOpName(m->parts[j].op)) + ": ";
    s += maskTypeName(m->parts[j].type());
    return s;
  });
  t.fontSize = 12.0f;
  t.color = kColorTextDark;
  b.addChild(std::move(t));
  return b;
}

// A shape slider for the selected part. `get` / `set` see the shape
// itself; `control` names the undo-coalescing control.
template <class Shape>
inline SliderSpec maskShapeSlider(App &app, const char *name, float lo, float hi,
                                  std::function<float(const Shape &)> get,
                                  std::function<void(Shape &, float)> set,
                                  int control) {
  SliderSpec s;
  s.name = name;
  s.lo = lo;
  s.hi = hi;
  s.trackW = kMaskTrackW;
  // The sliders show and edit the shape as it sits in the picture on screen.
  s.get = [get, &app] {
    const MaskPart *p = selectedPart(app.state);
    const auto r =
        p ? shapeInView<Shape>(*p, app.state.editor.adjust.geoFrame()) : std::nullopt;
    return r ? get(*r) : 0.0f;
  };
  s.set = [set, control, &app](float v) {
    const GeoFrame frame = app.state.editor.adjust.geoFrame();
    const size_t part = static_cast<size_t>(selPart(app.state));
    app.controller.mask.maskEdit(
        selMask(app.state),
        [&](Mask &m) {
          editShapeInView<Shape>(m, part, frame, [&](Shape &r) { set(r, v); });
        },
        control);
  };
  s.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return s;
}
inline SliderSpec
maskRadialSlider(App &app, const char *name, float lo, float hi,
                 std::function<float(const RadialShape &)> get,
                 std::function<void(RadialShape &, float)> set, int control) {
  return maskShapeSlider<RadialShape>(app, name, lo, hi, std::move(get),
                                      std::move(set), control);
}
inline SliderSpec
maskLinearSlider(App &app, const char *name, float lo, float hi,
                 std::function<float(const LinearShape &)> get,
                 std::function<void(LinearShape &, float)> set, int control) {
  return maskShapeSlider<LinearShape>(app, name, lo, hi, std::move(get),
                                      std::move(set), control);
}

// The mask's own copy of one Adjust slider (Exposure, Contrast, ...): one per
// kAdjustmentSpecs entry, so a new global adjustment appears here too.
inline View buildMaskAdjustmentSlider(App &app, const AdjustmentSpec &spec) {
  const AdjId id = spec.id;
  SliderSpec s;
  s.name = spec.label;
  s.lo = spec.min;
  s.hi = spec.max;
  s.trackW = kMaskTrackW;
  s.get = [id, &app] {
    const Mask *m = selectedMask(app.state);
    return m ? m->adj[static_cast<size_t>(id)] : 0.0f;
  };
  s.set = [id, &app](float v) {
    app.controller.mask.maskEdit(
        selMask(app.state),
        [&](Mask &m) { m.adj[static_cast<size_t>(id)] = std::round(v); },
        kMaskCtlAdj + static_cast<int>(id));
  };
  s.format = [](float v) {
    return std::to_string(static_cast<int>(std::lround(v)));
  };
  s.onEnd = [&app] { app.controller.mask.endMaskEdit(); };
  return buildSliderRow(app, s);
}