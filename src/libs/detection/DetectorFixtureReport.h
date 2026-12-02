#pragma once

#include <filesystem>
#include <iomanip>
#include <limits>
#include <ostream>
#include <stdexcept>

#include "hstream/src/libs/assets/AssetManager.h"
#include "yaml-cpp/yaml.h"

namespace hm::detection {
inline void WriteDetectorFixtureRun(
    std::ostream& report,
    const char* backend,
    const YAML::Node& config,
    const std::filesystem::path& onnx,
    const std::filesystem::path& labels,
    unsigned interval,
    bool tiled,
    double overlap,
    float merge_iou) {
  const auto hash = [](const std::filesystem::path& path) {
    const auto digest = assets::AssetManager::Sha256(path);
    if (!digest.ok())
      throw std::runtime_error(digest.status().ToString());
    return *digest;
  };
  const auto attrs = config["class-attrs-all"];
  for (const auto& entry : config) {
    const auto key = entry.first.as<std::string>();
    if (key != "class-attrs-all" && key.rfind("class-attrs-", 0) == 0)
      throw std::runtime_error("The detector comparison requires one common parser threshold");
  }
  const auto precision = report.precision();
  report << std::setprecision(std::numeric_limits<double>::max_digits10) << "run-v1\t" << backend << '\t' << hash(onnx)
         << '\t' << (labels.empty() ? "-" : hash(labels)) << '\t' << config["property"]["network-mode"].as<int>()
         << '\t' << interval << '\t' << attrs["pre-cluster-threshold"].as<float>() << '\t'
         << attrs["nms-iou-threshold"].as<float>() << '\t' << attrs["topk"].as<int>() << '\t' << int(tiled);
  if (tiled)
    report << '\t' << overlap << '\t' << merge_iou;
  else
    report << "\t-\t-";
  report << '\n';
  report.precision(precision);
}
} // namespace hm::detection
