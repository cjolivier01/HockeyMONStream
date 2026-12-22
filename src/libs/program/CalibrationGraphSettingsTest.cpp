#include "hstream/src/libs/program/CalibrationGraphSettings.h"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using hm::program::ResolveCalibrationCanvasRenderer;
using hm::program::ResolveCalibrationFrameCount;
using hm::program::ResolveCalibrationMaxWidth;
using hm::program::ResolveCalibrationRotation;

hm::config::ProgramConfiguration Config(
    const char* user,
    const char* game,
    std::vector<std::string> options,
    const char* structural = "hmstitcher: {properties: {max-output-width: 640}}") {
  const auto baseline = YAML::Load(
      "stitching: {calibration_frame_count: 4, max_output_width: null, "
      "post_stitch_rotate_degrees: null, canvas_renderer: native}");
  const auto native = YAML::Load(structural);
  return hm::config::ResolveProgramConfiguration(baseline, YAML::Load(user), YAML::Load(game), native, options).value();
}
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}
void CheckRotation() {
  const auto structural = "hmstitcher: {post_stitch_rotate_degrees: 37}";
  Check(ResolveCalibrationRotation(Config("{}", "{}", {})).value() == 0., "Null baseline rotation");
  Check(ResolveCalibrationRotation(Config("{}", "{}", {}, structural)).value() == 37., "Structural rotation");
  const auto negative_zero =
      ResolveCalibrationRotation(Config("{}", "{}", {"stitching.post_stitch_rotate_degrees=-0.0"}));
  Check(negative_zero.ok() && !std::signbit(*negative_zero), "Output generation requires a normalized zero angle");
  for (const auto* legacy :
       {"stitching.stitch_rotate_degrees",
        "stitching.stitch-rotate-degrees",
        "game.stitching.post_stitch_rotate_degrees",
        "game.stitching.stitch_rotate_degrees",
        "game.stitching.stitch-rotate-degrees"}) {
    auto config = Config("stitching: {post_stitch_rotate_degrees: 10}", "{}", {std::string(legacy) + "=-1.5"});
    Check(ResolveCalibrationRotation(config).value() == -1.5, "Higher-layer legacy rotation");
  }
  const auto config = Config(
      "stitching: {post_stitch_rotate_degrees: 1}",
      "game: {stitching: {stitch_rotate_degrees: 2}}",
      {"pipeline.hmstitcher.post_stitch_rotate_degrees=4,"
       "pipeline.hmstitcher.post-stitch-rotate-degrees=5,stitching.post_stitch_rotate_degrees=3"});
  Check(ResolveCalibrationRotation(config).value() == 5., "Same-layer native dashed rotation");
  Check(
      ResolveCalibrationRotation(Config(
                                     "pipeline: {hmstitcher: {post-stitch-rotate-degrees: invalid}}",
                                     "{}",
                                     {"pipeline.hmstitcher.post_stitch_rotate_degrees=4"}))
              .value() == 4.,
      "Higher-layer native underscore rotation");
  Check(
      ResolveCalibrationRotation(
          Config("{}", "{}", {"stitching.post_stitch_rotate_degrees=3,stitching.stitch_rotate_degrees=5"}))
              .value() == 3.,
      "Same-layer canonical rotation");
  Check(
      ResolveCalibrationRotation(Config("{}", "stitching: {post_stitch_rotate_degrees: null}", {}, structural))
              .value() == 0.,
      "Explicit canonical reset suppresses the structural rotation");
  Check(
      ResolveCalibrationRotation(Config(
                                     "stitching: {post_stitch_rotate_degrees: 2.5}",
                                     "pipeline: {hmstitcher: {post-stitch-rotate-degrees: null}}",
                                     {}))
              .value() == 2.5,
      "Null native rotation inherits the canonical angle");
  Check(
      !ResolveCalibrationRotation(Config(
                                      "stitching: {post_stitch_rotate_degrees: 0}",
                                      "{}",
                                      {"pipeline.hmstitcher.post-stitch-rotate-degrees=.inf"}))
           .ok(),
      "Nonfinite native rotation accepted");
  // An option's value is text, and `null` or `~` there clears a saved rotation as a null in a file does.
  for (const auto* cleared : {"null", "~"}) {
    Check(
        ResolveCalibrationRotation(Config(
                                       "stitching: {post_stitch_rotate_degrees: 10}",
                                       "{}",
                                       {std::string("stitching.post_stitch_rotate_degrees=") + cleared}))
                .value() == 0.,
        "An option did not clear a saved rotation");
    // The native property cleared the same way leaves the canonical angle, as a null one in a file does.
    Check(
        ResolveCalibrationRotation(Config(
                                       "stitching: {post_stitch_rotate_degrees: 2.5}",
                                       "{}",
                                       {std::string("pipeline.hmstitcher.post-stitch-rotate-degrees=") + cleared}))
                .value() == 2.5,
        "An option that clears the native rotation hid the canonical angle");
  }
  Check(
      !ResolveCalibrationRotation(Config("{}", "{}", {"stitching.post_stitch_rotate_degrees=none"})).ok(),
      "A rotation that is no number was read");
}

void CheckRenderer() {
  using hm::stitching::CanvasRenderer;
  const auto structural = "hmstitcher: {canvas-renderer: hugin}";
  Check(
      ResolveCalibrationCanvasRenderer(Config("{}", "{}", {})).value() == CanvasRenderer::kNative, "Baseline renderer");
  Check(
      ResolveCalibrationCanvasRenderer(Config("{}", "{}", {}, structural)).value() == CanvasRenderer::kHugin,
      "Structural renderer");
  Check(
      ResolveCalibrationCanvasRenderer(Config("stitching: {canvas_renderer: native}", "{}", {}, structural)).value() ==
          CanvasRenderer::kNative,
      "Explicit canonical renderer overrides a structural property");
  Check(
      ResolveCalibrationCanvasRenderer(
          Config("{}", "stitching: {canvas_renderer: invalid}", {"pipeline.hmstitcher.canvas-renderer=Hugin"}))
              .value() == CanvasRenderer::kHugin,
      "Higher-layer native renderer");
  Check(
      ResolveCalibrationCanvasRenderer(
          Config("{}", "stitching: {canvas_renderer: hugin}\npipeline: {hmstitcher: {canvas-renderer: native}}", {}))
              .value() == CanvasRenderer::kNative,
      "Same-layer native renderer");
  Check(
      ResolveCalibrationCanvasRenderer(
          Config("{}", "pipeline: {hmstitcher: {canvas-renderer: invalid}}", {"stitching.canvas_renderer=hugin"}))
              .value() == CanvasRenderer::kHugin,
      "Higher-layer canonical renderer");
  for (const auto value : {"invalid", "null", "[hugin]"}) {
    const auto game = std::string("pipeline: {hmstitcher: {canvas-renderer: ") + value + "}}";
    const auto renderer =
        ResolveCalibrationCanvasRenderer(Config("stitching: {canvas_renderer: native}", game.c_str(), {}));
    Check(
        absl::IsInvalidArgument(renderer.status()) &&
            renderer.status().message().find("pipeline.hmstitcher.canvas-renderer") != std::string::npos,
        "Invalid winning native renderer must name its key");
  }
  Check(
      ResolveCalibrationCanvasRenderer(
          Config(
              "{}",
              "{}",
              {"pipeline.hmstitcher.canvas_renderer=hugin,pipeline.hmstitcher.private-properties.canvas-renderer=hugin"}))
              .value() == CanvasRenderer::kNative,
      "Unsupported spellings must not choose the renderer");
}
} // namespace

int main() {
  try {
    CheckRotation();
    CheckRenderer();
    const auto inherited = Config("{}", "hstream_ui: {stitching_calibration: {frame_count: 3}}", {});
    Check(ResolveCalibrationFrameCount(inherited).value() == 3, "Legacy frame count lost");
    Check(ResolveCalibrationMaxWidth(inherited).value() == 640, "Structural width ignored under baseline Auto");
    const auto override = Config(
        "stitching: {max_output_width: 1280}",
        "pipeline: {hmstitcher: {private-properties: {max-output-width: 2048}}}",
        {"pipeline.hmstitcher.calibration-frame-count=6,pipeline.hmstitcher.calibration_frame_count=5,stitching.calibration_frame_count=2"});
    Check(ResolveCalibrationFrameCount(override).value() == 6, "Native CLI frame count lost");
    Check(ResolveCalibrationMaxWidth(override).value() == 2048, "Higher-layer native width lost");
    const auto reset =
        Config("{}", "stitching: {max_output_width: null}", {"pipeline.hmstitcher.calibration-frame-count=0"});
    Check(!ResolveCalibrationFrameCount(reset).ok(), "Invalid count accepted");
    Check(ResolveCalibrationMaxWidth(reset).value() == 0, "Explicit Auto did not reset width");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
