#include "hstream/src/libs/program/CalibrationGraphSettings.h"

#include <iostream>
#include <stdexcept>

namespace {
using hm::program::ResolveCalibrationFrameCount;
using hm::program::ResolveCalibrationMaxWidth;

hm::config::ProgramConfiguration Config(const char* user, const char* game, std::vector<std::string> options) {
  const auto baseline = YAML::Load("stitching: {calibration_frame_count: 4, max_output_width: null}");
  const auto native = YAML::Load("hmstitcher: {properties: {max-output-width: 640}}");
  return hm::config::ResolveProgramConfiguration(baseline, YAML::Load(user), YAML::Load(game), native, options).value();
}
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace

int main() {
  try {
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
