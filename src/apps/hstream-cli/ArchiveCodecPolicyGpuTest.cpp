#include "src/apps/hstream-cli/configurator.h"

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>
#include <iostream>

#include "hstream/src/apps/apps-common/deepstream_sinks.h"

GST_DEBUG_CATEGORY(NVDS_APP);

namespace hm {
struct ConfiguratorTestAccess {
  static absl::Status Apply(Configurator& configurator, const YAML::Node& values) {
    configurator.config_ = YAML::Clone(values);
    auto pipeline = configurator.config_["pipeline"];
    return configurator.configure_archive_codecs(pipeline);
  }
};
} // namespace hm

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);
  auto values = YAML::LoadFile("configs/baseline.yaml");
  values["pipeline"] = YAML::LoadFile("configs/ds_hockey_app_config.yaml");
  auto pipeline = values["pipeline"];
  for (const char* key : {"sink2", "sink5", "sink6", "sink7"})
    pipeline[key]["enable"] = 1;
  // Include a stale mobile preset: the route's format policy must win.
  pipeline["sink7"]["codec"] = 2;
  pipeline["sink5"]["codec"] = 1;
  pipeline["sink5"]["profile"] = 4;
  hm::Configurator config("", "configs", hm::Configurator::kUseConfigFileGpu);
  for (const bool web : {false, true}) {
    values["video_out"]["prefer_h264"] = web;
    for (const int width : {1280, 100000}) {
      for (const char* stage : {"hmstitcher", "hmplaycropper"}) {
        pipeline[stage]["output-width"] = width;
        pipeline[stage]["output-height"] = width == 1280 ? 720 : 56250;
      }
      const auto status = hm::ConfiguratorTestAccess::Apply(config, values);
      if (!status.ok()) {
        std::cerr << status << '\n';
        return 1;
      }
      const auto result = config.config()["pipeline"];
      for (const char* key : {"sink2", "sink5", "sink6", "sink7"}) {
        const bool h264 = std::string(key) == "sink7" ||
            (web && std::string(key) != "sink5" && (std::string(key) == "sink6" || width == 1280));
        if (result[key]["codec"].as<int>() != (h264 ? NV_DS_ENCODER_H264 : NV_DS_ENCODER_H265) ||
            (h264 && result[key]["profile"].as<int>() != 4) ||
            result["hmplaycropper"]["output-width"].as<int>() != width ||
            result["hmstitcher"]["output-width"].as<int>() != width)
          return 1;
      }
    }
  }
  values["video_out"]["prefer_h264"] = false;
  pipeline["sink5"]["codec"] = 2;
  pipeline["sink5"]["profile"] = 1;
  if (!hm::ConfiguratorTestAccess::Apply(config, values).ok() ||
      config.config()["pipeline"]["sink5"]["profile"].as<int>() != 1) {
    std::cerr << "Stitched panorama lost its Main10 HEVC profile\n";
    return 1;
  }
  values["video_out"]["prefer_h264"] = true;
  pipeline["application"]["global-gpu-id"] = 1000000;
  if (hm::ConfiguratorTestAccess::Apply(config, values).ok()) {
    std::cerr << "Archive capability probe ignored the inherited GPU ordinal\n";
    return 1;
  }
  for (const char* key : {"sink2", "sink5", "sink6"})
    pipeline[key]["gpu-id"] = 0;
  if (!hm::ConfiguratorTestAccess::Apply(config, values).ok()) {
    std::cerr << "An explicit sink GPU did not override the global ordinal\n";
    return 1;
  }
  std::cout << "Native HEVC, mobile H.264 and web H.264/oversize-HEVC policies passed\n";
}
