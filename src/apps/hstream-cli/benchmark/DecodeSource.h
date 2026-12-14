#pragma once

#include <gst/gst.h>
#include <filesystem>
#include "absl/status/status.h"
#include "yaml-cpp/yaml.h"

namespace hm::benchmark {
// Add one native hardware decoder and link its GPU output directly to the sink.
// The pipeline is in NULL and owns all added elements, including on error.
absl::Status LinkDecodeSource(
    GstElement* pipeline,
    GstElement* sink,
    const std::filesystem::path& path,
    const YAML::Node& config,
    size_t camera);
} // namespace hm::benchmark
