// app/shared/mask_sampling.hpp: the picture the luminosity overlay and the colour picker look at
//
// A downsampled copy of the source for the luminosity tint, and the colour of
// the picture just before a mask (what Color Range sees). Pure reads of State
// plus a render; no painting, no controller.
#pragma once

#include <algorithm> // std::max, std::clamp
#include <array>     // std::array
#include <cstddef>   // size_t
#include <cstdint>   // uint8_t, uint16_t, uint64_t
#include <memory>    // std::shared_ptr, std::weak_ptr, std::make_shared
#include <optional>  // std::optional, std::nullopt

#include "app/constants/layout.hpp" // kLumTintEdge
#include "app/services/display_color.hpp" // lutSpaceCached
#include "app/services/lut_queries.hpp" // knownLutTable
#include "app/state/state.hpp"
#include "engine/core/image16.hpp"      // Image16
#include "engine/edit/render_params.hpp" // RenderParams, buildMaskPasses
#include "engine/mask/mask.hpp"          // MaskSet
#include "engine/render/render_core.hpp" // renderToDisplay

// ---- The picture the luminosity overlay and the colour picker look at ----
template <class Img>
inline bool sameOwner(const std::weak_ptr<Img> &a, const std::shared_ptr<Img> &b) {
  return !a.owner_before(b) && !b.owner_before(a);
}

// `src` box-downsampled by an integer factor to at most kLumTintEdge on its long
// side (`src` itself when already that small). Null if the factor leaves nothing.
inline std::shared_ptr<Image16> makeLumTintBase(const std::shared_ptr<Image16> &src) {
  const int longEdge = std::max(src->width, src->height);
  const int k = std::max(1, (longEdge + kLumTintEdge - 1) / kLumTintEdge);
  if (k <= 1)
    return src;
  const int w = src->width / k, h = src->height / k;
  if (w <= 0 || h <= 0)
    return nullptr;
  auto out = std::make_shared<Image16>(w, h);
  const uint64_t area = static_cast<uint64_t>(k) * k;
  for (int y = 0; y < h; ++y)
    for (int x = 0; x < w; ++x) {
      uint64_t sum[4] = {0, 0, 0, 0};
      for (int dy = 0; dy < k; ++dy) {
        const uint16_t *row =
            &src->pixels[(static_cast<size_t>(y * k + dy) * src->width +
                          static_cast<size_t>(x * k)) *
                         4];
        for (int dx = 0; dx < k; ++dx)
          for (int c = 0; c < 4; ++c)
            sum[c] += row[dx * 4 + c];
      }
      uint16_t *o = &out->pixels[(static_cast<size_t>(y) * w + x) * 4];
      for (int c = 0; c < 4; ++c)
        o[c] = static_cast<uint16_t>((sum[c] + area / 2) / area);
    }
  return out;
}

// The same picture for a caller that is not painting (the colour picker): the
// memo when it is current, else computed afresh and not kept.
inline std::shared_ptr<Image16> lumTintBaseOf(const State &state) {
  const std::shared_ptr<Image16> src = state.editor.chain.source;
  if (!src || src->width <= 0 || src->height <= 0)
    return nullptr;
  const MaskUi &u = state.editor.mask;
  if (u.lumBase && sameOwner(u.lumBaseSrc, src))
    return u.lumBase;
  return makeLumTintBase(src);
}

// Color of the picture at (fx, fy) (fractions of the picture on screen) as
// it stands just BEFORE mask `sel`: the same pixels ColorRangeEval sees.
inline std::optional<std::array<float, 3>> samplePreMaskColor(const State &state, int sel, float fx,
                                                              float fy) {
  const MaskSet &ms = state.editor.adjust.masks();
  const auto base = lumTintBaseOf(state);
  if (!base || sel < 0 || sel >= static_cast<int>(ms.size()))
    return std::nullopt;
  RenderParams rp = state.editor.adjust.buildRenderParams(knownLutTable(state), lutSpaceCached(state.editor));
  rp.film = {}; // the picture BEFORE the mask: no Vignette / Grain (they run
                // after the masks)
  rp.masks = buildMaskPasses(MaskSet(ms.begin(), ms.begin() + sel),
                             state.editor.adjust.geoFrame());
  const auto pre = renderToDisplay(*base, rp);
  const int x =
      std::clamp(static_cast<int>(fx * pre->width), 0, pre->width - 1);
  const int y =
      std::clamp(static_cast<int>(fy * pre->height), 0, pre->height - 1);
  // Average a 5x5 patch so one noisy pixel doesn't pick the color.
  float sum[3] = {0, 0, 0};
  int n = 0;
  for (int dy = -2; dy <= 2; ++dy)
    for (int dx = -2; dx <= 2; ++dx) {
      const int xx = std::clamp(x + dx, 0, pre->width - 1);
      const int yy = std::clamp(y + dy, 0, pre->height - 1);
      const uint8_t *p =
          &pre->pixels[(static_cast<size_t>(yy) * pre->width + xx) * 4];
      for (int c = 0; c < 3; ++c)
        sum[c] += p[c];
      ++n;
    }
  return std::array<float, 3>{sum[0] / (255.0f * n), sum[1] / (255.0f * n),
                              sum[2] / (255.0f * n)};
}
