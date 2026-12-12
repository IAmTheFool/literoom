// cases/analysis_space.inc - included from literoom_test.cpp: no main(), no check.hpp, no
// #define LITEUI_IMPLEMENTATION. Helpers and TEST_CASEs live in namespace analysis_space_cases so they
// cannot collide with other cases.
//
// The histogram, scopes, clipping overlay and RGB readout measure the picture in
// its OWN color space, not the converted one on screen. The render hands that copy back next to the
// displayed picture (renderToDisplayEx -> DisplayRender), and ChainState keeps both together.

#include "engine/render/render.hpp"    // renderToDisplayEx, DisplayRender
#include "engine/render/histogram.hpp"
#include "app/state/chain_state.hpp"   // ChainState::setImage, analysisImage

#include <atomic>
#include <cstdint>
#include <memory>

namespace analysis_space_cases
{
using color::Known;

static RenderParams noEdits() { return AdjustmentSet{}.buildRenderParams(nullptr); }

// A 4 x 4 picture of one color given in 8-bit levels (widened exactly, v * 257).
static Image16 flat(int r, int g, int b)
{
  Image16 im(4, 4);
  for (size_t i = 0; i < im.pixels.size(); i += 4)
  {
    im.pixels[i] = static_cast<uint16_t>(r * 257);
    im.pixels[i + 1] = static_cast<uint16_t>(g * 257);
    im.pixels[i + 2] = static_cast<uint16_t>(b * 257);
    im.pixels[i + 3] = 65535;
  }
  return im;
}

static std::shared_ptr<const cms::Transform> conv(Known from, Known to)
{
  return std::make_shared<const cms::Transform>(cms::build(color::makeSpace(from), color::makeSpace(to)));
}

TEST_CASE("analysis_space: nothing converts, no copy, and the render is the old render", "[analysis_space]")
{
  const Image16 src = flat(250, 100, 100);
  const RenderParams rp = noEdits();

  const DisplayRender none = renderToDisplayEx(src, rp);
  REQUIRE(none.display);
  CHECK_FALSE(none.analysis);
  CHECK(none.display->pixels == renderToDisplay(src, rp)->pixels);

  OutputTransform id; // an identity (sRGB picture on an sRGB display)
  id.cms = conv(Known::Srgb, Known::Srgb);
  REQUIRE(id.cms->identity);
  const DisplayRender same = renderToDisplayEx(src, rp, nullptr, 0, id);
  CHECK_FALSE(same.analysis); // the shown picture is already the picture in its own space
  CHECK(same.display->pixels == none.display->pixels);
}

TEST_CASE("analysis_space: a converting render keeps the picture in its own space", "[analysis_space]")
{
  const Image16 src = flat(250, 100, 100); // Display P3: a red that sRGB cannot hold
  const RenderParams rp = noEdits();
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  REQUIRE_FALSE(ot.cms->identity);

  const DisplayRender r = renderToDisplayEx(src, rp, nullptr, 0, ot);
  REQUIRE((r.display && r.analysis));
  CHECK((r.analysis->width == r.display->width && r.analysis->height == r.display->height));
  // The shown picture is exactly what renderToDisplay gives with the same transform ...
  CHECK(r.display->pixels == renderToDisplay(src, rp, nullptr, 0, ot)->pixels);
  // ... and the copy is exactly the render with no conversion.
  CHECK(r.analysis->pixels == renderToDisplay(src, rp)->pixels);
  CHECK_FALSE(r.analysis->pixels == r.display->pixels);
}

TEST_CASE("analysis_space: the dither is not in the analysis copy", "[analysis_space]")
{
  const Image16 src = flat(250, 100, 100);
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  ot.dither = true;
  const DisplayRender r = renderToDisplayEx(src, noEdits(), nullptr, 0, ot);
  REQUIRE(r.analysis);
  CHECK(r.analysis->pixels == renderToDisplay(src, noEdits())->pixels);
}

TEST_CASE("analysis_space: a superseded render gives nothing", "[analysis_space]")
{
  const Image16 src = flat(10, 20, 30);
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  std::atomic<uint64_t> latest{2};
  const DisplayRender r = renderToDisplayEx(src, noEdits(), &latest, 1, ot);
  CHECK_FALSE(r.display);
  CHECK_FALSE(r.analysis);
}

TEST_CASE("analysis_space: clipping is judged in the file's space", "[analysis_space]")
{
  // Display P3 (250, 100, 100) is not clipped in the file, but its sRGB value has R above 1, so the
  // converted picture shows R = 255: a clipping overlay on the SHOWN picture would be wrong.
  const Image16 src = flat(250, 100, 100);
  OutputTransform ot;
  ot.cms = conv(Known::DisplayP3, Known::Srgb);
  const DisplayRender r = renderToDisplayEx(src, noEdits(), nullptr, 0, ot);
  REQUIRE((r.display && r.analysis));
  const histogram::Counts shown = histogram::compute(r.display.get());
  const histogram::Counts own = histogram::compute(r.analysis.get());
  CHECK((shown.clipHi & kChanR) != 0); // the screen's R is at 255
  CHECK(own.clipHi == 0);              // the file's is not
  CHECK(own.r[250] == 16);             // all 16 pixels, at the file's own level
}

TEST_CASE("analysis_space: the chain keeps the two pictures together", "[analysis_space]")
{
  ChainState c;
  auto shown = std::make_shared<CanvasImage>(4, 4);
  auto own = std::make_shared<CanvasImage>(4, 4);

  // No copy: the image is what is measured.
  c.setImage(shown, nullptr);
  CHECK(c.analysisImage() == shown.get());

  // With a copy: the copy is.
  c.setImage(shown, own);
  CHECK(c.analysisImage() == own.get());

  // Something assigns `image` directly: the old copy is not the new picture's, so it is not measured.
  auto other = std::make_shared<CanvasImage>(4, 4);
  c.image = other;
  CHECK(c.analysisImage() == other.get());

  // The same for the drag preview, and dropping it.
  c.setPreview(shown, own);
  CHECK(c.analysisPreview() == own.get());
  c.dropPreview();
  CHECK(c.analysisPreview() == nullptr);
  CHECK_FALSE(c.previewAnalysis);

  c.dropImage();
  CHECK(c.analysisImage() == nullptr);
  CHECK_FALSE(c.analysis);
}
} // namespace analysis_space_cases
