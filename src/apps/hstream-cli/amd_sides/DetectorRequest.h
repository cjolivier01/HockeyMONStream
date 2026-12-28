#pragma once

#include <filesystem>
#include <optional>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_gie.h"
#include "hstream/src/libs/detection/TileInference.h"
#include "yaml-cpp/yaml.h"

// What the detector of an AMD launch is made from. The application holds its `primary-gie` section in two
// forms: the pipeline document, which model preparation is handed before the application parses it, and
// NvDsGieConfig, which the builder of the detector's bin is handed after. Each form has a reading here, and
// the two give one request, so that the detector model preparation made is the one the builder asks for.
//
// Taken from the section: the inference file; its interval and its component where it has them, each in
// place of the inference file's own, as NVIDIA's bin sets them on its element; two-tile inference; the
// device. Passed over, as the AMD launcher passes them over: the batch size, an engine file, the memory
// type, and the colours and labels the on-screen display reads. Refused by name where it is set, because
// AMD's detector does not do it: reading at a size of its own, an input tensor made upstream, raw output
// written to files, an inference server.
// docs/gpu-backend-one-application-plan.md, unit 25.
namespace hm::application::amd {

struct DetectorRequest {
  // The inference file, by the name the file system has for it.
  std::filesystem::path inference_file;
  // How many frames the detector passes by after each one it reads, where the section says.
  std::optional<int> interval;
  // The component its objects carry, where the section says.
  std::optional<int> component;
  // Two full-height crops in one batch, where the section turns them on.
  std::optional<detection::TileInferenceSettings> tiling;
  // The device the section names.
  int device = 0;
};

bool operator==(const DetectorRequest& one, const DetectorRequest& other);
inline bool operator!=(const DetectorRequest& one, const DetectorRequest& other) {
  return !(one == other);
}

// The request of a pipeline document's `primary-gie` section. A file name that is not absolute starts at
// `config_directory`, by the rule the seams read a document's file names with (AssetConfigPath.h). This is
// model preparation's reading: what it refuses, it refuses in the name of hm::application::PrepareModels.
absl::StatusOr<DetectorRequest> DetectorRequestOfSection(
    const YAML::Node& section,
    const std::filesystem::path& config_directory);

// The request of the section as the application parsed it. This is the bin builder's reading: what it
// refuses, it refuses in the name of create_primary_gie_bin.
absl::StatusOr<DetectorRequest> DetectorRequestOfConfig(const NvDsGieConfig& config);

// Writes into the document's section what the application's parser is to read once the detector of
// `request` is prepared. The inference file goes in by the request's own name: the parser resolves a name
// by another rule than the seams' (a name that begins with $HOME, for one), and would otherwise hand the
// builder another file than was prepared. `workspace-size` is taken out: it sizes NVIDIA's engine builder,
// AMD's reads none, and the parser warns of a key it does not know.
void WritePreparedDetector(const DetectorRequest& request, YAML::Node section);

// The request's inference file as a document, with the request's interval and component written into its
// `property` map where the request has them: what the detector is compiled from.
absl::StatusOr<YAML::Node> ReadDetectorInference(const DetectorRequest& request);

} // namespace hm::application::amd
