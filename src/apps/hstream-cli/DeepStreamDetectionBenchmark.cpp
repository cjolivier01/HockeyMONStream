// NVIDIA's side of the detection benchmark's two questions (ModelPreparation.h): what a benchmark is asked
// to measure, in the words of its record, and the record itself, which names the TensorRT engine the
// prepared launch gives nvinfer. The two helpers stood in PipelineApp.cpp, and the record's line was
// printed there.
//
// A library's source and none of the application's own (BUILD.bazel says why: the link's order).
#include "ModelPreparation.h"

#include <glib.h>

#include "AssetConfigPath.h"
#include "DetectionBenchmark.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"

namespace {

namespace fs = std::filesystem;
using hm::pipeline_internal::resolve_asset_config_path;

// What the detection benchmark was asked to measure: the selected inference
// file, the precision it requests and whether two-tile inference is on.
absl::StatusOr<std::string> selected_benchmark_detector(const YAML::Node& section, const fs::path& config_directory) {
  if (!section || !section.IsMap() || !section["config-file"] || !section["config-file"].IsScalar())
    return absl::InvalidArgumentError("The detection benchmark requires pipeline.primary-gie.config-file");
  const fs::path selected = resolve_asset_config_path(section["config-file"].as<std::string>(), config_directory);
  const auto tiling = hm::detection::ReadTileInferenceSettings(section["tiled-inference"]);
  if (!tiling.ok())
    return tiling.status();
  try {
    const std::string precision =
        hm::pipeline_internal::requested_detector_precision(YAML::LoadFile(selected.string()));
    if (precision.empty())
      return absl::InvalidArgumentError("Cannot tell the detector precision of " + selected.string());
    return "config=" + selected.filename().string() + " precision=" + precision +
        " tiled=" + (tiling->has_value() ? "1" : "0");
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Cannot read " + selected.string() + ": " + error.what());
  }
}

// The engine the prepared launch gives nvinfer for that detector.
absl::StatusOr<std::string> prepared_benchmark_engine(const YAML::Node& section, const fs::path& config_directory) {
  try {
    const fs::path runtime = resolve_asset_config_path(section["config-file"].as<std::string>(), config_directory);
    const std::string engine =
        hm::pipeline_internal::prepared_detector_engine(section, YAML::LoadFile(runtime.string()));
    if (engine.empty())
      return absl::FailedPreconditionError("The prepared detector names no engine: " + runtime.string());
    return engine;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot read the prepared detector configuration: ") + error.what());
  }
}

} // namespace

namespace hm::application {

// The two functions each run once in a launch, and only in a detection benchmark's. The compiler is told
// so, and takes it for the two helpers they alone call: in the application's large file it inlined
// little into those, and in a file of their own it would inline every lookup of a key, for a speed
// nothing here needs.
[[gnu::cold]] absl::StatusOr<std::string> SelectedBenchmarkDetector(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory) {
  return selected_benchmark_detector(detector, config_directory);
}

[[gnu::cold]] absl::Status ReportDetectionBenchmark(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory,
    const std::string& selected) {
  std::string engine;
  HM_ASSIGN_OR_RETURN(engine, prepared_benchmark_engine(detector, config_directory));
  g_print(
      "HSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists %s sink=fake engine=%s\n",
      selected.c_str(),
      engine.c_str());
  return absl::OkStatus();
}

} // namespace hm::application
