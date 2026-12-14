#include "src/apps/hstream-cli/DetectionBenchmark.h"

#include <iostream>
#include <set>
#include <string>

#include <yaml-cpp/yaml.h>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

std::set<std::string> enabled_sections(const YAML::Node& pipeline) {
  std::set<std::string> names;
  for (const auto& entry : pipeline) {
    if (entry.second.IsMap() && entry.second["enable"] && entry.second["enable"].as<int>() != 0)
      names.insert(entry.first.as<std::string>());
  }
  return names;
}

} // namespace

int main() {
  using hm::pipeline_internal::configure_detection_benchmark_pipeline;
  using hm::pipeline_internal::prepared_detector_engine;
  using hm::pipeline_internal::requested_detector_precision;
  bool ok = true;

  YAML::Node config = YAML::Load(R"yaml(
pipeline:
  source0: {enable: 1}
  source1: {enable: 1}
  streammux: {batch-size: 2}
  hmstitcher: {enable: 1, show: 1}
  primary-gie: {enable: 0, interval: 4, config-file: detector.yaml}
  secondary-gie0: {enable: 1}
  tracker: {enable: 1}
  player-analytics: {pose: {enable: 1}}
  ds-fieldmask: {enable: 1}
  ds-playtracker: {enable: 1, private-properties: {rink-camera-enable: 1}}
  hmplaycropper: {enable: 1}
  osd: {enable: 1}
  sink0: {enable: 0, type: 3, sync: 1}
  sink1: {enable: 1, type: 2}
  sink2: {enable: 1, type: 3}
  hmaudio: {enable: 1}
  hmaudio0: {enable: 1}
  tests: {file-loop: 1}
)yaml");
  YAML::Node pipeline = config["pipeline"];
  configure_detection_benchmark_pipeline(pipeline);
  ok &= expect(
      enabled_sections(pipeline) == std::set<std::string>({"source0", "source1", "hmstitcher", "primary-gie", "sink0"}),
      "the benchmark graph is the cameras, the stitcher, the detector and one sink");
  ok &= expect(
      pipeline["primary-gie"]["interval"].as<int>() == 0 &&
          pipeline["primary-gie"]["config-file"].as<std::string>() == "detector.yaml",
      "the selected detector must run on every frame");
  ok &= expect(
      pipeline["sink0"]["type"].as<int>() == 1 && pipeline["sink0"]["sync"].as<int>() == 0 &&
          pipeline["hmstitcher"]["show"].as<int>() == 0 && pipeline["tests"]["file-loop"].as<int>() == 0,
      "the one sink must be an unsynchronized fake sink with no window and no looping");
  ok &= expect(
      !pipeline["player-analytics"] &&
          pipeline["ds-playtracker"]["private-properties"]["rink-camera-enable"].as<int>() == 0 &&
          pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 0,
      "nothing that consumes detections, and no rink mask, may be prepared");
  // The policy is applied again after configuration completes; it must hold.
  configure_detection_benchmark_pipeline(pipeline);
  ok &= expect(enabled_sections(pipeline).size() == 5, "applying the benchmark graph twice must not change it");
  configure_detection_benchmark_pipeline(YAML::Node());

  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 0}")) == "fp32", "mode 0 is FP32");
  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 1}")) == "int8", "mode 1 is INT8");
  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 2}")) == "fp16", "mode 2 is FP16");
  ok &= expect(requested_detector_precision(YAML::Load("property: {gpu-id: 0}")) == "fp32", "nvinfer defaults to FP32");
  ok &= expect(
      requested_detector_precision(YAML::Load("{hstream-prebuilt-precision: bf16, property: {network-mode: 0}}")) ==
          "bf16",
      "a declared prebuilt precision wins over the network mode that loads it");
  ok &= expect(
      requested_detector_precision(YAML::Load("{hstream-prebuilt-precision: int8, property: {network-mode: 1}}")) ==
          "int8",
      "a declared INT8 engine is INT8");
  ok &= expect(
      requested_detector_precision(YAML::Load("property: {network-mode: 3}")).empty() &&
          requested_detector_precision(YAML::Load("property: {network-mode: [0]}")).empty() &&
          requested_detector_precision(YAML::Load("hstream-prebuilt-precision: [bf16]")).empty() &&
          requested_detector_precision(YAML::Node()).empty(),
      "a precision the benchmark cannot name must not be reported as one");

  const YAML::Node inference = YAML::Load("property: {model-engine-file: /cache/detector_fp16.engine}");
  ok &= expect(
      prepared_detector_engine(YAML::Load("{enable: 1}"), inference) == "/cache/detector_fp16.engine",
      "without an override the inference file names the engine");
  ok &= expect(
      prepared_detector_engine(YAML::Load("model-engine-file: /prepared/detector_int8.engine"), inference) ==
          "/prepared/detector_int8.engine",
      "the pipeline section's engine overrides the inference file's");
  ok &= expect(
      prepared_detector_engine(YAML::Load("model-engine-file: ''"), YAML::Load("property: {gpu-id: 0}")).empty() &&
          prepared_detector_engine(YAML::Node(), YAML::Node()).empty(),
      "no engine is reported when none is named");
  return ok ? 0 : 1;
}
