#pragma once

#include <string>

#include <yaml-cpp/yaml.h>

#include "StitchingCalibrationMode.h"

namespace hm::pipeline_internal {

// `--benchmark-detection` measures the detector where Program runs it: on each
// stitched frame. It is the stitching-only graph plus primary inference on
// every frame, into the fake sink. The stages that consume detections (rink
// filter, tracker, play tracker, crop, analytics) stay off, so no rink mask is
// needed or made. This also runs during asset discovery, where enabling
// inference provisions the selected detector.
inline void configure_detection_benchmark_pipeline(YAML::Node pipeline) {
  if (!pipeline || !pipeline.IsMap())
    return;
  configure_stitching_calibration_pipeline(pipeline);
  pipeline["primary-gie"]["enable"] = 1;
  pipeline["primary-gie"]["interval"] = 0;
  use_only_fake_sink(pipeline);
  // The measured graph is the cameras, the stitcher, the detector and that sink. A stage the
  // stitching-only list does not name, such as a dewarper a launch switched on, stays out too.
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap() || !entry.second["enable"].IsDefined())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("source", 0) != 0 && name != "hmstitcher" && name != "primary-gie" && name != "sink0")
      pipeline[name]["enable"] = 0;
  }
}

// Whether a pipeline section is switched on. `enable` is 0/1 in the structural files and may be
// a YAML boolean in an override.
inline bool stage_enabled(const YAML::Node& section) {
  if (!section || !section.IsMap())
    return false;
  const YAML::Node enable = section["enable"];
  if (!enable || !enable.IsScalar())
    return false;
  const std::string value = enable.as<std::string>();
  return value != "0" && value != "false";
}

// The precision an inference file asks for: the prebuilt precision it declares,
// as written, else nvinfer's network-mode. Read it before engine preparation,
// which removes the declaration from the runtime copy. Empty for a network mode
// this does not know, for a declaration that is not a scalar and for a file
// with no property map, which nvinfer cannot load either.
inline std::string requested_detector_precision(const YAML::Node& inference) {
  if (!inference || !inference.IsMap())
    return {};
  const YAML::Node prebuilt = inference["hstream-prebuilt-precision"];
  if (prebuilt)
    return prebuilt.IsScalar() ? prebuilt.as<std::string>() : std::string();
  const YAML::Node property = inference["property"];
  const YAML::Node mode = property && property.IsMap() ? property["network-mode"] : YAML::Node();
  if (!mode)
    return "fp32"; // nvinfer's default
  if (!mode.IsScalar())
    return {};
  const std::string value = mode.as<std::string>();
  return value == "0" ? "fp32" : value == "1" ? "int8" : value == "2" ? "fp16" : std::string();
}

// The engine a prepared launch hands nvinfer, to load or to build on a cache
// miss: the pipeline section's override, else the runtime inference file's own.
inline std::string prepared_detector_engine(const YAML::Node& section, const YAML::Node& inference) {
  for (const YAML::Node& owner : {section, inference && inference.IsMap() ? inference["property"] : YAML::Node()}) {
    if (!owner || !owner.IsMap())
      continue;
    const YAML::Node engine = owner["model-engine-file"];
    if (engine && engine.IsScalar() && !engine.as<std::string>().empty())
      return engine.as<std::string>();
  }
  return {};
}

} // namespace hm::pipeline_internal
