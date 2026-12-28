#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"

#include <limits>
#include <string>
#include <system_error>

#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "src/apps/hstream-cli/AssetConfigPath.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"

namespace hm::application::amd {
namespace {
namespace fs = std::filesystem;

constexpr char kPreparation[] = "hm::application::PrepareModels";
constexpr char kBuilder[] = "create_primary_gie_bin";

std::string Key(const char* key) {
  return std::string("pipeline.primary-gie.") + key;
}

// The numbers of a section, in whichever of its two forms: each is a count of something, so none is
// negative and each fits the number the detector takes. The first that is neither is kept, and the
// reading it belongs to hands that back once it has read them all.
class Counts {
 public:
  // A key of the document's section. No value where the section has no such key.
  std::optional<int> Of(const YAML::Node& section, const char* key) {
    const YAML::Node value = section[key];
    if (!value.IsDefined())
      return std::nullopt;
    int count = 0;
    try {
      count = value.as<int>();
    } catch (const YAML::Exception&) {
      return Refuse(key, " is not a whole number");
    }
    if (count < 0)
      return Refuse(key, " must not be negative");
    return count;
  }
  // A member the application parsed that key into.
  std::optional<int> Of(guint value, const char* key) {
    if (value > static_cast<guint>(std::numeric_limits<int>::max()))
      return Refuse(key, " is out of range");
    return static_cast<int>(value);
  }
  const absl::Status& unread() const {
    return unread_;
  }

 private:
  std::optional<int> Refuse(const char* key, const char* why) {
    if (unread_.ok())
      unread_ = absl::InvalidArgumentError(Key(key) + why);
    return std::nullopt;
  }
  absl::Status unread_;
};

// What a section asks for that AMD's detector does not do, as either reading found it.
struct Asked {
  bool server = false;
  bool tensor = false;
  bool own_size = false;
  bool raw_output = false;
};

absl::Status Refused(const char* function, const Asked& asked) {
  if (asked.server)
    return Unsupported(function, "a detector on an inference server (plugin-type)");
  if (asked.tensor)
    return Unsupported(function, "a detector that is handed its input as a tensor (input-tensor-meta)");
  if (asked.own_size)
    return Unsupported(function, "a detector that reads at a size of its own (processing-width, processing-height)");
  if (asked.raw_output)
    return Unsupported(function, "writing a detector's raw output to files (infer-raw-output-dir)");
  return absl::OkStatus();
}

// The name the file system has for the inference file a section names.
absl::StatusOr<fs::path> Named(const fs::path& file) {
  std::error_code error;
  fs::path named = fs::canonical(file, error);
  if (error)
    return absl::NotFoundError("The detector's inference file " + file.string() + ": " + error.message());
  return named;
}
} // namespace

bool operator==(const DetectorRequest& one, const DetectorRequest& other) {
  if (one.tiling.has_value() != other.tiling.has_value())
    return false;
  if (one.tiling && (one.tiling->overlap != other.tiling->overlap || one.tiling->merge_iou != other.tiling->merge_iou))
    return false;
  return one.inference_file == other.inference_file && one.interval == other.interval &&
      one.component == other.component && one.device == other.device;
}

absl::StatusOr<DetectorRequest> DetectorRequestOfSection(const YAML::Node& section, const fs::path& config_directory) {
  if (!section.IsMap())
    return absl::InvalidArgumentError("pipeline.primary-gie is not a map");
  Counts counts;
  DetectorRequest request;
  const auto server = counts.Of(section, "plugin-type");
  const auto tensor = counts.Of(section, "input-tensor-meta");
  const auto width = counts.Of(section, "processing-width");
  const auto height = counts.Of(section, "processing-height");
  request.interval = counts.Of(section, "interval");
  request.component = counts.Of(section, "gie-unique-id");
  request.device = counts.Of(section, "gpu-id").value_or(0);
  if (!counts.unread().ok())
    return counts.unread();
  Asked asked;
  asked.server = server.value_or(NV_DS_GIE_PLUGIN_INFER) != NV_DS_GIE_PLUGIN_INFER;
  asked.tensor = tensor.value_or(0) != 0;
  asked.own_size = width.value_or(0) != 0 || height.value_or(0) != 0;
  asked.raw_output = section["infer-raw-output-dir"].IsDefined();
  if (const absl::Status refused = Refused(kPreparation, asked); !refused.ok())
    return refused;
  if (const YAML::Node tiles = section["tiled-inference"]; tiles.IsDefined()) {
    auto read = hm::detection::ReadTileInferenceSettings(tiles);
    if (!read.ok())
      return read.status();
    request.tiling = *read;
  }
  const YAML::Node file = section["config-file"];
  if (!file.IsDefined() || !file.IsScalar() || file.Scalar().empty())
    return absl::InvalidArgumentError(Key("config-file") + " names no inference file");
  auto named = Named(hm::pipeline_internal::resolve_asset_config_path(file.Scalar(), config_directory));
  if (!named.ok())
    return named.status();
  request.inference_file = *named;
  return request;
}

absl::StatusOr<DetectorRequest> DetectorRequestOfConfig(const NvDsGieConfig& config) {
  Counts counts;
  DetectorRequest request;
  if (config.is_interval_set)
    request.interval = counts.Of(config.interval, "interval");
  if (config.is_unique_id_set)
    request.component = counts.Of(config.unique_id, "gie-unique-id");
  request.device = counts.Of(config.gpu_id, "gpu-id").value_or(0);
  if (!counts.unread().ok())
    return counts.unread();
  Asked asked;
  asked.server = config.plugin_type != NV_DS_GIE_PLUGIN_INFER;
  asked.tensor = config.input_tensor_meta != FALSE;
  asked.own_size = config.processing_width != 0 || config.processing_height != 0;
  asked.raw_output = config.raw_output_directory != nullptr;
  if (const absl::Status refused = Refused(kBuilder, asked); !refused.ok())
    return refused;
  if (config.tiled_inference) {
    const hm::detection::TileInferenceSettings tiles{config.tile_overlap, config.tile_merge_iou};
    if (const absl::Status valid = hm::detection::ValidateTileInference(tiles); !valid.ok())
      return valid;
    request.tiling = tiles;
  }
  if (!config.config_file_path || !*config.config_file_path)
    return absl::InvalidArgumentError(Key("config-file") + " names no inference file");
  auto named = Named(config.config_file_path);
  if (!named.ok())
    return named.status();
  request.inference_file = *named;
  return request;
}

void WritePreparedDetector(const DetectorRequest& request, YAML::Node section) {
  section["config-file"] = request.inference_file.string();
  section.remove("workspace-size");
}

absl::StatusOr<YAML::Node> ReadDetectorInference(const DetectorRequest& request) {
  YAML::Node inference;
  try {
    inference = YAML::LoadFile(request.inference_file.string());
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(
        "The detector's inference file " + request.inference_file.string() + ": " + error.what());
  }
  if (!inference.IsMap() || !inference["property"].IsMap())
    return absl::InvalidArgumentError(
        "The detector's inference file " + request.inference_file.string() + " has no property map");
  if (request.interval)
    inference["property"]["interval"] = *request.interval;
  if (request.component)
    inference["property"]["gie-unique-id"] = *request.component;
  return inference;
}

} // namespace hm::application::amd
