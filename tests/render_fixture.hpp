// tests/render_fixture.hpp - 8-bit render helpers for tests.
//
// The editor has ONE picture type, Image16, and the engine's render entry points take only that
// (renderToDisplay, renderToImage16, renderAdjusted). Many tests build small RGBA8 pictures by hand, so
// these helpers widen them first (v * 257: exact) and then call the engine's real entry points. A test that
// renders a CanvasImage therefore runs exactly the path the editor runs, and the result is the same bytes
// the old 8-bit entry points gave (widening and narrowing are exact; the float levels are identical).
//
// Lives in tests/, not src/: nothing in the app or the engine may call these. Included once by
// literoom_test.cpp (before the cases) and by golden_render_test.cpp.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>

#include "liteui.hpp"
#include "engine/core/image16.hpp"
#include "engine/core/image16_convert.hpp"
#include "engine/io/lut_library.hpp"
#include "engine/render/render.hpp"

// An RGBA8 picture to RGBA8 through the Image16 pipeline.
inline std::shared_ptr<CanvasImage> renderWith(const CanvasImage &src, const RenderParams &rp,
                                               const std::atomic<uint64_t> *latest = nullptr, uint64_t gen = 0)
{
  return renderToDisplay(widenImage(src), rp, latest, gen);
}

// The parameters of an edit set, with its LUT's table looked up in the library the way a worker
// does (acquireLut: it reads the file, or the test's lutCachePut entry). The engine's
// buildRenderParams / buildColorPass take the table and do no I/O themselves.
inline RenderParams paramsOf(const AdjustmentSet &set)
{
  return set.buildRenderParams(acquireLut(set.lut()).lut);
}
inline ColorPass colorPassOf(const AdjustmentSet &set)
{
  return set.buildColorPass(acquireLut(set.lut()).lut);
}

// The same with the parameters taken from an edit set.
inline std::shared_ptr<CanvasImage> renderAdjusted(const AdjustmentSet &set, const CanvasImage &src)
{
  return renderWith(src, paramsOf(set));
}

// An RGBA8 picture to 16 bits.
inline std::shared_ptr<Image16> renderToImage16(const CanvasImage &src, const RenderParams &rp,
                                                const std::atomic<uint64_t> *latest = nullptr, uint64_t gen = 0)
{
  return renderToImage16(widenImage(src), rp, latest, gen);
}
