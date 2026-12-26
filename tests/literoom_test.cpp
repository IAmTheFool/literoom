// The single translation unit of the literoom test executable (literoom_test).
// To add a test file: create cases/<name>.inc and add an #include below.
//
// Cases that need LiteUI (CanvasImage, decoders): put these two lines FIRST in
// this file (the implementation may be compiled into exactly one TU) and link
// liteui::liteui in CMakeLists.txt:
//     #define LITEUI_IMPLEMENTATION
//     #include "liteui.hpp"

#define LITEUI_IMPLEMENTATION
#include "liteui.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "render_fixture.hpp" // renderWith / renderAdjusted / renderToImage16 for an 8-bit CanvasImage (test-only)

// |x - v| <= tol (absolute). Use: CHECK(x == within(v, tol));
inline Catch::Approx within(double v, double tol) { return Catch::Approx(v).margin(tol).epsilon(0.0); }

#include "cases/adjustment_set.inc"
#include "cases/app_settings.inc"
#include "cases/adjustments.inc"
#include "cases/auto_tone.inc"
#include "cases/canvas_tool.inc"
#include "cases/cms.inc"
#include "cases/codec_tiff.inc"
#include "cases/codec_webp.inc"
#include "cases/color_assign.inc"
#include "cases/color_grade.inc"
#include "cases/color_invariants.inc"
#include "cases/color_mix.inc"
#include "cases/point_color.inc"
#include "cases/clone_spots.inc"
#include "cases/lens_fix.inc"
#include "cases/lens_db.inc"
#include "cases/retouch_raw.inc"
#include "cases/color_pass.inc"
#include "cases/color_space.inc"
#include "cases/color_tag.inc"
#include "cases/crop_geom.inc"
#include "cases/curves.inc"
#include "cases/dialogs.inc"
#include "cases/detail_layer.inc"
#include "cases/exif.inc"
#include "cases/export_color.inc"
#include "cases/export_formats.inc"
#include "cases/export_space.inc"
#include "cases/export_render.inc"
#include "cases/export_worker.inc"
#include "cases/file_utils.inc"
#include "cases/film_fx.inc"
#include "cases/geometry.inc"
#include "cases/perspective.inc"
#include "cases/upright.inc"
#include "cases/history_labels.inc"
#include "cases/histogram.inc"
#include "cases/icc.inc"
#include "cases/icc_fixture.inc"
#include "cases/icc_write.inc"
#include "cases/image16.inc"
#include "cases/image_half.inc"
#include "cases/pv2_tone.inc"
#include "cases/raw_decode.inc"
#include "cases/camera_profile.inc"
#include "cases/parallel.inc"
#include "cases/pv2_isolation.inc"
#include "cases/image_formats.inc"
#include "cases/image_codec16.inc"
#include "cases/image_meta.inc"
#include "cases/image_source.inc"
#include "cases/inflate.inc"
#include "cases/latest_worker.inc"
#include "cases/luma.inc"
#include "cases/lut3d.inc"
#include "cases/lut_space.inc"      // after lut3d
#include "cases/wb_space.inc"       // after color_pass
#include "cases/lut_cube.inc"
#include "cases/lut_library.inc"
#include "cases/lut_preview_worker.inc"
#include "cases/lut_resolve_job.inc"
#include "cases/lut_render.inc"
#include "cases/mask.inc"
#include "cases/mask_brush.inc"
#include "cases/mask_geom.inc"
#include "cases/mask_object.inc"
#include "cases/mask_polygon.inc"
#include "cases/mask_range.inc"
#include "cases/mask_raster.inc"
#include "cases/mask_rect.inc"
#include "cases/minijson.inc"
#include "cases/neighbor_fx.inc"
#include "cases/photo_meta.inc"
#include "cases/pixel_math.inc"
#include "cases/preset.inc"
#include "cases/param_curve.inc"
#include "cases/raster_ops.inc"
#include "cases/render.inc"
#include "cases/render_core.inc"
#include "cases/render_params.inc"
#include "cases/sam_segmenter.inc"
#include "cases/scopes.inc"
#include "cases/seg_basic.inc"
#include "cases/sidecar.inc"
#include "cases/sidecar_process.inc"
#include "cases/thumb_worker.inc"
#include "cases/tone_table.inc"
#include "cases/undo_history.inc"
#include "cases/view_geo.inc"
#include "cases/virtual_copy.inc"
#include "cases/image16_convert.inc"
#include "cases/decode_job.inc"    // after curves
#include "cases/geometry_job.inc"  // after geometry
#include "cases/render_job.inc"    // after render_core
#include "cases/output_transform.inc"
#include "cases/display_profile.inc" // after app_settings (its TempDir), icc_fixture, cms
#include "cases/analysis_space.inc"   // after output_transform
#include "cases/segment_job.inc"   // after seg_basic
#include "cases/sync_job.inc"      // after sidecar