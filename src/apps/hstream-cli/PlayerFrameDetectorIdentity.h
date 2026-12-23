#pragma once

#include <cstdint>
#include <filesystem>
#include <string>

#include "absl/status/statusor.h"

namespace hm::pipeline {

// Stable model/config/filter identity. An ONNX-backed detector may create its
// engine during preroll, so its engine bytes are bound separately below.
absl::StatusOr<std::string> PlayerFrameDetectorModelIdentity(
    const std::filesystem::path& config_path,
    uint32_t component_id,
    const std::filesystem::path& engine_override = {});

// Called after the first successful inference with nvinfer's actual engine path,
// then again after shutdown with the same saved path. Missing engines/parsers fail.
absl::StatusOr<std::string> PlayerFrameDetectorRuntimeIdentity(
    const std::filesystem::path& config_path,
    const std::filesystem::path& actual_engine_path);

// The same two identities for a detector MIGraphX runs, which has no engine
// file and no parser library. Their material is named for that runtime, so a
// detector of one runtime never has the identity of the other's, whatever
// files the two share.
//
// The stable inputs: the inference configuration, the detector's component,
// the ONNX model that configuration resolved to with its external tensor
// files, the label file where the configuration names one, and `settings`, the
// launch's own choices that change what the model is run on. `config_text` is
// the configuration as the launch read it and prepared the detector from it:
// a file that no longer holds that text has no identity.
absl::StatusOr<std::string> PlayerFrameMigraphxModelIdentity(
    const std::filesystem::path& config_path,
    const std::string& config_text,
    uint32_t component_id,
    const std::filesystem::path& onnx,
    const std::filesystem::path& labels,
    const std::string& settings);

// What was compiled and run: the program's key in the model cache, which names
// the parsed model with its weights, the precision, the GPU and the loaded
// runtime libraries. A detector compiled without a cache has no key.
absl::StatusOr<std::string> PlayerFrameMigraphxRuntimeIdentity(const std::string& program_key);

} // namespace hm::pipeline
