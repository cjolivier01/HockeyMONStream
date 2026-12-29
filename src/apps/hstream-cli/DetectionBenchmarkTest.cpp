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
    if (entry.first.IsScalar() && entry.second.IsMap() && entry.second["enable"] &&
        entry.second["enable"].as<int>() != 0)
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
  source2: {enable: 1}
  streammux: {batch-size: 2}
  hmstitcher: {enable: 1, show: 1}
  primary-gie: {enable: 0, interval: 4, config-file: detector.yaml}
  secondary-gie0: {enable: 1}
  secondary-preprocess0: {enable: 1}
  pre-process: {enable: 1}
  nvds-analytics: {enable: 1}
  tracker: {enable: 1}
  player-analytics: {pose: {enable: 1}}
  ds-fieldmask: {enable: 1}
  ds-playtracker: {enable: 1, private-properties: {rink-camera-enable: 1}}
  hmplaycropper: {enable: 1}
  osd: {enable: 1}
  dewarper0: {enable: 1}
  tiled-display: {enable: true}
  some-later-stage: {enable: 1}
  resource-monitor: {enable: 1}
  hmnew-stage: {enable: 1}
  ? [not, a, name]
  : {enable: 1}
  label: a scalar, not a section
  notes: [not, a, section]
  sink0: {enable: 0, type: 3, sync: 1, sink-id: 4}
  sink1: {enable: 1, type: 2}
  sink2: {enable: 1, type: 3}
  hmaudio: {enable: 1}
  hmaudio0: {enable: 1}
  tests: {file-loop: 1, pipeline-recreate-sec: 5}
)yaml");
  // Both benchmarks must override the resolved sink settings, even when the
  // launch requested FAKE and a later option re-enabled pacing or publication.
  YAML::Node repeated = YAML::Clone(config["pipeline"]);
  repeated["primary-gie"]["enable"] = 1;
  hm::pipeline_internal::configure_stitching_benchmark_pipeline(repeated);
  repeated["sink0"]["sync"] = 1;
  repeated["sink5"]["enable"] = 1;
  repeated["hmstitcher"]["configure_only"] = 1;
  repeated["hmstitcher"]["one-pass-mode"] = 1;
  repeated["hmstitcher"]["ui-preview"] = 1;
  repeated["hmstitcher"]["ui_preview"] = 1;
  repeated["hmstitcher"]["private-properties"] = YAML::Load(
      "{configure-only: 1, one_pass_mode: 1, show: 1, calibrate_field_mask: 1, emit-frame-pair-meta: 1, "
      "compact-workspace: 1}");
  hm::pipeline_internal::configure_stitching_benchmark_pipeline(repeated);
  ok &= expect(
      enabled_sections(repeated) == std::set<std::string>({"source0", "source1", "source2", "hmstitcher", "sink0"}) &&
          repeated["sink0"]["type"].as<int>() == 1 && repeated["sink0"]["sync"].as<int>() == 0 &&
          repeated["hmstitcher"]["show"].as<int>() == 0 && repeated["tests"]["file-loop"].as<int>() == 0 &&
          repeated["tests"]["pipeline-recreate-sec"].as<int>() == 0,
      "the repeated pair must reach only the stitcher and an unpaced fake sink");

  const auto stitcher = repeated["hmstitcher"];
  const auto properties = stitcher["private-properties"];
  ok &= expect(
      !stitcher["configure_only"] && stitcher["configure-only"].as<int>() == 0 &&
          stitcher["one-pass-mode"].as<int>() == 0 && !properties["configure-only"] && !properties["one_pass_mode"] &&
          properties["compact-workspace"].as<int>() == 1,
      "saved private settings cannot put the repeated pair through a calibration solve");

  ok &= expect(
      !stitcher["ui_preview"] && stitcher["ui-preview"].as<int>() == 0 && !properties["show"] &&
          !properties["calibrate_field_mask"] && properties["calibrate-field-mask"].as<int>() == 0 &&
          !properties["emit-frame-pair-meta"],
      "the benchmark suppresses preview, diagnostic drawing and mask or scan work inside the stitcher bin");

  YAML::Node pipeline = config["pipeline"];
  configure_detection_benchmark_pipeline(pipeline);
  ok &= expect(
      enabled_sections(pipeline) ==
          std::set<std::string>({"source0", "source1", "source2", "hmstitcher", "primary-gie", "sink0"}),
      "the benchmark graph is the cameras as configured, the stitcher, the detector and one sink");
  ok &= expect(
      pipeline["primary-gie"]["interval"].as<int>() == 0 &&
          pipeline["primary-gie"]["config-file"].as<std::string>() == "detector.yaml",
      "the selected detector must run on every frame");
  ok &= expect(
      pipeline["sink0"]["type"].as<int>() == 1 && pipeline["sink0"]["sync"].as<int>() == 0 &&
          pipeline["sink0"]["sink-id"].as<int>() == 0 && pipeline["hmstitcher"]["show"].as<int>() == 0 &&
          pipeline["tests"]["file-loop"].as<int>() == 0 && pipeline["tests"]["pipeline-recreate-sec"].as<int>() == 0,
      "the one sink must be an unsynchronized fake sink with no window, no looping and no rebuilt graph");
  ok &= expect(
      !pipeline["player-analytics"] &&
          pipeline["ds-playtracker"]["private-properties"]["rink-camera-enable"].as<int>() == 0 &&
          pipeline["hmstitcher"]["private-properties"]["calibrate-field-mask"].as<int>() == 0,
      "nothing that consumes detections, and no rink mask, may be prepared");
  ok &= expect(
      pipeline["dewarper0"]["enable"].as<int>() == 0 && pipeline["tiled-display"]["enable"].as<int>() == 0 &&
          pipeline["some-later-stage"]["enable"].as<int>() == 0,
      "a stage the stitching-only list does not name stays out of the measured graph too");
  ok &= expect(
      pipeline["resource-monitor"]["enable"].as<int>() == 0,
      "only a name that begins with `source` is a camera source");
  ok &= expect(pipeline["hmnew-stage"]["enable"].as<int>() == 0, "only the stitcher itself is kept among `hm` stages");
  bool unnamed = false;
  for (const auto& entry : pipeline)
    unnamed |= entry.first.IsSequence() && entry.second["enable"].as<int>() == 1;
  ok &= expect(unnamed, "an entry whose key is not a name is left as it is");
  ok &= expect(
      !pipeline["streammux"]["enable"] && !pipeline["tests"]["enable"] &&
          pipeline["streammux"]["batch-size"].as<int>() == 2,
      "a section with no switch of its own is left as it is");
  ok &= expect(
      pipeline["label"].as<std::string>() == "a scalar, not a section" && pipeline["notes"].size() == 3,
      "an entry that is not a section is left as it is");
  // The policy is applied again after configuration completes; it must hold.
  configure_detection_benchmark_pipeline(pipeline);
  ok &= expect(enabled_sections(pipeline).size() == 6, "applying the benchmark graph twice must not change it");
  YAML::Node none;
  configure_detection_benchmark_pipeline(none);
  ok &= expect(!none.IsMap(), "a pipeline that is not a map is left as it is");

  using hm::pipeline_internal::stage_enabled;
  ok &= expect(
      stage_enabled(YAML::Load("enable: 1")) && stage_enabled(YAML::Load("enable: true")) &&
          stage_enabled(pipeline["hmstitcher"]),
      "a section switched on by number or by boolean is on");
  ok &= expect(
      !stage_enabled(YAML::Load("enable: 0")) && !stage_enabled(YAML::Load("enable: false")) &&
          !stage_enabled(YAML::Load("show: 1")) && !stage_enabled(YAML::Load("enable: [1]")) &&
          !stage_enabled(YAML::Node()) && !stage_enabled(YAML::Load("1")),
      "a section switched off, without a switch or missing is off");

  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 0}")) == "fp32", "mode 0 is FP32");
  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 1}")) == "int8", "mode 1 is INT8");
  ok &= expect(requested_detector_precision(YAML::Load("property: {network-mode: 2}")) == "fp16", "mode 2 is FP16");
  ok &= expect(requested_detector_precision(YAML::Load("property: {gpu-id: 0}")) == "fp32", "nvinfer defaults to FP32");
  ok &= expect(
      requested_detector_precision(YAML::Load("other: 1")).empty() &&
          requested_detector_precision(YAML::Load("property: 5")).empty(),
      "an inference file without a property map names no precision");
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
      prepared_detector_engine(YAML::Load("model-engine-file: ''"), inference) == "/cache/detector_fp16.engine",
      "an empty override falls through to the inference file's engine");
  ok &= expect(
      prepared_detector_engine(YAML::Load("model-engine-file: ''"), YAML::Load("property: {gpu-id: 0}")).empty() &&
          prepared_detector_engine(YAML::Node(), YAML::Node()).empty(),
      "no engine is reported when none is named");
  return ok ? 0 : 1;
}
