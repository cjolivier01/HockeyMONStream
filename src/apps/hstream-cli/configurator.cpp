#include "configurator.h"
#include "hstream/src/apps/apps-common/EncoderDimensions.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/common/PinnedFile.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/program/ProgramBlendSettings.h"
#include "hstream/src/libs/program/RuntimeSettingsOverlay.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/stitching/AutoInputLens.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "hstream/src/libs/tracking/ProgramCameraMapping.h"

#include <dirent.h>
#include <fcntl.h>
#include <gstreamer-1.0/gst/gstelement.h>
#include <gstreamer-1.0/gst/gstpipeline.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <yaml-cpp/node/parse.h>

#include <opencv2/opencv.hpp>
#include <opencv2/videoio.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <vector>

#include "StitcherOnePassConfig.h"
#include "WebPreviewOptions.h"
#include "absl/cleanup/cleanup.h"
#include "absl/status/status.h"
#include "absl/strings/match.h"
#include "absl/strings/str_split.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigYaml.h"
#include "hstream/src/libs/common/KeyframeInterval.h"
#include "hstream/src/libs/common/PlayTrackerConfigRoles.h"
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/VideoBitrate.h"
#include "hstream/src/libs/common/filesystem.h"
#include "hstream/src/libs/common/pipeline_utils.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/player_analytics/Config.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/Orientation.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace fs = std::filesystem;

namespace hm {

namespace {

constexpr long kMaxPlayCropperOutputWidth = 7680;
constexpr long kMaxPlayCropperOutputHeight = 4320;

constexpr const char* kRinkMaskFilename = "rink_mask_0.png";

constexpr const char* kDefaultDetectorConfigPrefix = "config_infer_yolov8_hockey";

// Inference-config prefixes the UI offers in Program Controls -> Detection, from
// the hstream_ui.detector_models catalog. A detector outside the catalog is the
// user's own and keeps whatever batch and workspace sizing it declares.
std::vector<std::string> bundled_detector_prefixes(const YAML::Node& config) {
  std::vector<std::string> prefixes;
  if (const auto catalog = get_node(config, "hstream_ui.detector_models");
      catalog.has_value() && catalog->IsSequence()) {
    for (const YAML::Node& entry : *catalog) {
      if (!entry.IsMap() || !entry["config_prefix"] || !entry["config_prefix"].IsScalar())
        continue;
      try {
        std::string prefix = entry["config_prefix"].as<std::string>();
        if (!prefix.empty())
          prefixes.push_back(std::move(prefix));
      } catch (const YAML::Exception&) {
        // A malformed catalog entry must not unsize the other detectors.
      }
    }
  }
  if (prefixes.empty())
    prefixes.emplace_back(kDefaultDetectorConfigPrefix);
  return prefixes;
}

// Matches "<prefix>.yaml" (FP32) and the "<prefix>_<precision>.yaml" variants.
bool is_bundled_detector_config(const std::vector<std::string>& prefixes, const std::string& detector_name) {
  for (const std::string& prefix : prefixes) {
    if (detector_name == prefix + ".yaml")
      return true;
    for (const char* precision : {"fp16", "bf16", "int8"}) {
      if (detector_name == prefix + "_" + precision + ".yaml")
        return true;
    }
  }
  return false;
}

constexpr const char* kEnableFlagField = "enable";

constexpr const char* kDefaultOutputVideoName = "program_8k_output.mkv";
constexpr const char* kLegacyDefaultOutputName = "out.mkv";
constexpr size_t kDefaultStitchingCalibrationFrameCount = 4;
bool is_enabled(YAML::Node n);
std::optional<std::string> local_video_path_from_uri(const std::string& uri);

absl::StatusOr<int64_t> private_stitch_frame_time(const YAML::Node& config) {
  const auto value = get_node(config, "stitching.stitch_frame_time");
  if (!value.has_value())
    return 0;
  if (!value->IsScalar()) {
    return absl::InvalidArgumentError("stitching.stitch_frame_time must be a scalar HH:MM:SS[.mmm] value");
  }
  try {
    return stitch_frame_time_to_nanoseconds(value->as<std::string>());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid stitching.stitch_frame_time: " + std::string(error.what()));
  }
}

absl::Status apply_hmstitcher_calibration_sample_span(YAML::Node& pipeline, const YAML::Node& config) {
  if (!get_node(pipeline, "hmstitcher")->IsDefined()) {
    return absl::OkStatus();
  }
  int64_t stitch_frame_time_ns = 0;
  HM_ASSIGN_OR_RETURN(stitch_frame_time_ns, private_stitch_frame_time(config));
  // hstream's one-pass path reaches calibration frames by normal forward decode,
  // not by video-stitcher's source-side keyframe seek/extract pass. A zero stitch
  // time must therefore calibrate from the first synchronized pairs so playback
  // can begin promptly and no pre-calibration content is consumed.
  if (stitch_frame_time_ns != 0)
    return absl::OkStatus();
  pipeline["hmstitcher"].remove("calibration-sample-span-ns");
  pipeline["hmstitcher"].remove("calibration_sample_span_ns");
  YAML::Node private_properties = pipeline["hmstitcher"]["private-properties"];
  if (private_properties && private_properties.IsMap()) {
    private_properties.remove("calibration-sample-span-ns");
    private_properties.remove("calibration_sample_span_ns");
  }
  return absl::OkStatus();
}

absl::StatusOr<size_t> persisted_stitching_control_points(const YAML::Node& config) {
  const auto value = get_node(config, "hstream_ui.stitching_calibration.control_points");
  if (!value.has_value() || !value->IsScalar()) {
    return absl::InvalidArgumentError("Stitching calibration must persist a positive control_points value");
  }
  try {
    const uint64_t control_points = value->as<uint64_t>();
    if (control_points == 0 || control_points > std::numeric_limits<size_t>::max()) {
      return absl::InvalidArgumentError(
          "Stitching calibration control_points must be a positive platform-sized integer");
    }
    return static_cast<size_t>(control_points);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid stitching calibration control_points: " + std::string(error.what()));
  }
}

absl::StatusOr<size_t> persisted_stitching_calibration_frame_count(const YAML::Node& config) {
  auto parse_frame_count = [](const YAML::Node& value, const char* path) -> absl::StatusOr<size_t> {
    if (!value.IsScalar()) {
      return absl::InvalidArgumentError(std::string(path) + " must be a positive scalar value");
    }
    try {
      const uint64_t frame_count = value.as<uint64_t>();
      if (frame_count == 0 || frame_count > 64) {
        return absl::InvalidArgumentError(std::string(path) + " must be in the range 1..64");
      }
      return static_cast<size_t>(frame_count);
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + std::string(path) + ": " + std::string(error.what()));
    }
  };
  const auto ui_value = get_node(config, "hstream_ui.stitching_calibration.frame_count");
  const auto canonical_value = get_node(config, "stitching.calibration_frame_count");
  if (!ui_value.has_value() && !canonical_value.has_value()) {
    return kDefaultStitchingCalibrationFrameCount;
  }
  std::optional<size_t> ui_frame_count;
  if (ui_value.has_value()) {
    HM_ASSIGN_OR_RETURN(ui_frame_count, parse_frame_count(*ui_value, "hstream_ui.stitching_calibration.frame_count"));
  }
  std::optional<size_t> canonical_frame_count;
  if (canonical_value.has_value()) {
    HM_ASSIGN_OR_RETURN(
        canonical_frame_count, parse_frame_count(*canonical_value, "stitching.calibration_frame_count"));
  }
  if (ui_frame_count.has_value() && canonical_frame_count.has_value() && *ui_frame_count != *canonical_frame_count) {
    return absl::InvalidArgumentError(
        "hstream_ui.stitching_calibration.frame_count conflicts with stitching.calibration_frame_count");
  }
  return ui_frame_count.has_value() ? *ui_frame_count : *canonical_frame_count;
}

absl::StatusOr<size_t> configured_stitching_calibration_frame_count_from_environment() {
  const char* configured = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (!configured || !*configured) {
    return kDefaultStitchingCalibrationFrameCount;
  }
  if (!std::all_of(configured, configured + std::strlen(configured), [](unsigned char character) {
        return std::isdigit(character);
      })) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be a positive integer");
  }
  size_t consumed = 0;
  unsigned long long parsed = 0;
  try {
    parsed = std::stoull(configured, &consumed);
  } catch (const std::exception&) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be a positive integer");
  }
  if (consumed != std::strlen(configured) || parsed == 0 || parsed > 64) {
    return absl::InvalidArgumentError("HM_STITCH_CALIBRATION_FRAME_COUNT must be in the range 1..64");
  }
  return static_cast<size_t>(parsed);
}

absl::StatusOr<size_t> saved_or_environment_stitching_calibration_frame_count(const YAML::Node& config) {
  if (get_node(config, "hstream_ui.stitching_calibration.frame_count").has_value() ||
      get_node(config, "stitching.calibration_frame_count").has_value()) {
    return persisted_stitching_calibration_frame_count(config);
  }
  return configured_stitching_calibration_frame_count_from_environment();
}

absl::Status enforce_stitching_control_points_environment(size_t control_points) {
  const char* configured = g_getenv("HM_MAX_CONTROL_POINTS");
  if (configured && *configured) {
    if (!std::all_of(configured, configured + std::strlen(configured), [](unsigned char character) {
          return std::isdigit(character);
        })) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
    }
    size_t consumed = 0;
    unsigned long long runtime_control_points = 0;
    try {
      runtime_control_points = std::stoull(configured, &consumed);
    } catch (const std::exception&) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
    }
    if (consumed != std::strlen(configured) || runtime_control_points == 0 ||
        runtime_control_points > std::numeric_limits<size_t>::max()) {
      return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive platform-sized integer");
    }
    if (runtime_control_points != control_points) {
      return absl::InvalidArgumentError(TO_STRING(
          "HM_MAX_CONTROL_POINTS=" << runtime_control_points
                                   << " conflicts with pending stitching calibration control_points="
                                   << control_points));
    }
  } else if (!g_setenv("HM_MAX_CONTROL_POINTS", std::to_string(control_points).c_str(), /*overwrite=*/TRUE)) {
    return absl::InternalError("Unable to publish saved stitching control points to calibration workers");
  }
  std::cout << "Using persisted stitching calibration control-point limit " << control_points << std::endl;
  return absl::OkStatus();
}

absl::Status enforce_stitching_calibration_frame_count_environment(size_t frame_count) {
  const char* configured = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (configured && *configured) {
    auto runtime_frame_count_or = configured_stitching_calibration_frame_count_from_environment();
    if (!runtime_frame_count_or.ok())
      return runtime_frame_count_or.status();
    const size_t runtime_frame_count = *runtime_frame_count_or;
    if (runtime_frame_count != frame_count) {
      return absl::InvalidArgumentError(TO_STRING(
          "HM_STITCH_CALIBRATION_FRAME_COUNT="
          << runtime_frame_count << " conflicts with pending stitching calibration frame_count=" << frame_count));
    }
  } else if (!g_setenv(
                 "HM_STITCH_CALIBRATION_FRAME_COUNT",
                 std::to_string(frame_count).c_str(),
                 /*overwrite=*/TRUE)) {
    return absl::InternalError("Unable to publish saved stitching calibration frame count to calibration workers");
  }
  std::cout << "Using persisted stitching calibration frame count " << frame_count << std::endl;
  return absl::OkStatus();
}

struct SourceBitrateReference {
  std::string path;
  uint64_t bitrate{0};
  uint64_t width{0};
  uint64_t height{0};
  BitratePerPixel bitrate_per_pixel;
};

std::optional<SourceBitrateReference> select_source_bitrate_reference(
    const std::vector<std::string>& source_video_paths) {
  std::optional<SourceBitrateReference> selected;
  std::unordered_set<std::string> visited;
  for (const std::string& path : source_video_paths) {
    const std::string normalized_path = fs::path(path).lexically_normal().string();
    if (normalized_path.empty() || !visited.insert(normalized_path).second) {
      continue;
    }

    const Videoinfo info = getVideoInfo(normalized_path);
    if (info.video_bit_rate == 0 || info.width <= 0 || info.height <= 0) {
      continue;
    }
    const uint64_t width = static_cast<uint64_t>(info.width);
    const uint64_t height = static_cast<uint64_t>(info.height);
    const uint64_t bitrate = static_cast<uint64_t>(info.video_bit_rate);
    const std::optional<BitratePerPixel> bitrate_per_pixel = make_bitrate_per_pixel(bitrate, width, height);
    if (!bitrate_per_pixel.has_value()) {
      continue;
    }

    const bool higher_bitrate_per_pixel = selected.has_value() &&
        configurator_internal::bitrate_density_greater(
                                              bitrate_per_pixel->numerator,
                                              bitrate_per_pixel->denominator,
                                              selected->bitrate_per_pixel.numerator,
                                              selected->bitrate_per_pixel.denominator);
    if (!selected.has_value() || higher_bitrate_per_pixel ||
        (bitrate_per_pixel->numerator == selected->bitrate_per_pixel.numerator &&
         bitrate_per_pixel->denominator == selected->bitrate_per_pixel.denominator && bitrate > selected->bitrate)) {
      selected = SourceBitrateReference{normalized_path, bitrate, width, height, *bitrate_per_pixel};
    }
  }
  return selected;
}

std::optional<SourceBitrateReference> select_program_source_bitrate_reference(
    const std::vector<std::string>& source_video_paths) {
  std::optional<SourceBitrateReference> selected;
  std::unordered_set<std::string> visited;
  for (const std::string& path : source_video_paths) {
    const std::string normalized_path = fs::path(path).lexically_normal().string();
    if (normalized_path.empty() || !visited.insert(normalized_path).second)
      continue;
    const Videoinfo info = getVideoInfo(normalized_path);
    if (info.video_bit_rate == 0 || info.width <= 0 || info.height <= 0)
      continue;
    const uint64_t width = static_cast<uint64_t>(info.width);
    const uint64_t height = static_cast<uint64_t>(info.height);
    const uint64_t bitrate = static_cast<uint64_t>(info.video_bit_rate);
    const std::optional<BitratePerPixel> bitrate_per_pixel = make_bitrate_per_pixel(bitrate, width, height);
    if (!bitrate_per_pixel.has_value())
      continue;
    const uint64_t pixels = width * height;
    const uint64_t selected_pixels = selected.has_value() ? selected->width * selected->height : 0;
    if (!selected.has_value() || bitrate > selected->bitrate ||
        (bitrate == selected->bitrate && pixels < selected_pixels)) {
      selected = SourceBitrateReference{normalized_path, bitrate, width, height, *bitrate_per_pixel};
    }
  }
  return selected;
}

// Nothing in the graph retimes video, so the Program copies run at the source
// rate. Chapters of one recording share it; across cameras the output cannot
// outrun the fastest input, so take the maximum.
std::optional<double> select_source_frame_rate(const std::vector<std::string>& source_video_paths) {
  std::optional<double> selected, lowest;
  std::unordered_set<std::string> visited;
  for (const std::string& path : source_video_paths) {
    const std::string normalized_path = fs::path(path).lexically_normal().string();
    if (normalized_path.empty() || !visited.insert(normalized_path).second)
      continue;
    const Videoinfo info = getVideoInfo(normalized_path);
    if (!(info.fps > 0.0) || !std::isfinite(info.fps))
      continue;
    selected = selected.has_value() ? std::max(*selected, info.fps) : info.fps;
    lowest = lowest.has_value() ? std::min(*lowest, info.fps) : info.fps;
  }
  // An interval configured in seconds becomes a frame count, so it only holds
  // at one rate. Chapters recorded at different rates, or a variable-rate
  // source whose container reports an average, get an interval that is right
  // on average and wrong in the parts that run faster or slower. Say so rather
  // than let the configured seconds look exact.
  if (selected && lowest && *selected != *lowest) {
    g_printerr(
        "Warning: selected sources report %g to %g fps; a keyframe interval configured in seconds "
        "resolves to one frame count and will not hold exactly across them\n",
        *lowest,
        *selected);
  }
  return selected;
}

std::optional<std::string> local_video_path_from_uri(const std::string& uri) {
  if (uri.empty()) {
    return std::nullopt;
  }
  if (!absl::StartsWith(uri, "file://")) {
    return uri.find("://") == std::string::npos ? std::optional<std::string>(uri) : std::nullopt;
  }

  GError* error = nullptr;
  gchar* filename = g_filename_from_uri(uri.c_str(), nullptr, &error);
  if (error) {
    g_error_free(error);
  }
  if (!filename) {
    return uri.substr(std::strlen("file://"));
  }
  std::string path(filename);
  g_free(filename);
  return path;
}

absl::Status sync_parent_directory(const fs::path& path) {
  const int directory_fd = ::open(path.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory_fd < 0) {
    return absl::InternalError(TO_STRING(
        "Failed to open archive directory \"" << path.parent_path().string()
                                              << "\" for durability sync: " << std::strerror(errno)));
  }
  if (::fsync(directory_fd) != 0) {
    const int saved_errno = errno;
    ::close(directory_fd);
    return absl::InternalError(TO_STRING(
        "Failed to sync archive directory \"" << path.parent_path().string() << "\": " << std::strerror(saved_errno)));
  }
  if (::close(directory_fd) != 0) {
    return absl::InternalError(TO_STRING(
        "Failed to close archive directory \"" << path.parent_path().string()
                                               << "\" after sync: " << std::strerror(errno)));
  }
  return absl::OkStatus();
}

absl::Status sync_archive_and_parent(
    const fs::path& path,
    const struct stat* expected_stat = nullptr,
    const char* description = "retained archive") {
  const int archive_fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
  if (archive_fd < 0) {
    return absl::InternalError(TO_STRING(
        "Failed to open " << description << " \"" << path.string()
                          << "\" for durability sync: " << std::strerror(errno)));
  }
  struct stat opened_stat{};
  if (::fstat(archive_fd, &opened_stat) != 0 ||
      (expected_stat && (opened_stat.st_dev != expected_stat->st_dev || opened_stat.st_ino != expected_stat->st_ino))) {
    const int saved_errno = errno;
    ::close(archive_fd);
    return absl::FailedPreconditionError(
        expected_stat ? TO_STRING("Refusing to sync replaced " << description << " \"" << path.string() << "\"")
                      : TO_STRING(
                            "Failed to inspect " << description << " \"" << path.string()
                                                 << "\": " << std::strerror(saved_errno)));
  }
  if (::fsync(archive_fd) != 0) {
    const int saved_errno = errno;
    ::close(archive_fd);
    return absl::InternalError(
        TO_STRING("Failed to sync " << description << " \"" << path.string() << "\": " << std::strerror(saved_errno)));
  }
  if (::close(archive_fd) != 0) {
    return absl::InternalError(TO_STRING(
        "Failed to close " << description << " \"" << path.string() << "\" after sync: " << std::strerror(errno)));
  }
  return sync_parent_directory(path);
}

fs::path archive_recovery_candidate(const fs::path& output_path, int suffix) {
  const std::string suffix_text = "-" + std::to_string(suffix);
  return output_path.parent_path() /
      (output_path.stem().string() + "-finalization-failed" + suffix_text + output_path.extension().string());
}

fs::path archive_log_sidecar(const fs::path& output_path) {
  fs::path log_path = output_path;
  log_path += ".log";
  return log_path;
}

bool is_archive_recovery_path(const fs::path& candidate, const fs::path& configured_path) {
  if (candidate.parent_path() != configured_path.parent_path() || candidate.extension() != configured_path.extension())
    return false;
  const std::string candidate_stem = candidate.stem().string();
  const std::string prefix = configured_path.stem().string() + "-finalization-failed";
  if (!absl::StartsWith(candidate_stem, prefix))
    return false;
  const std::string suffix = candidate_stem.substr(prefix.size());
  return suffix.empty() ||
      (suffix.front() == '-' && suffix.size() > 1 &&
       std::all_of(suffix.begin() + 1, suffix.end(), [](unsigned char value) { return std::isdigit(value) != 0; }));
}

int as_int(const YAML::Node& node) {
  // be less asserty than YAML-CPP
  // std::cout << node << std::endl;
  if (!node.IsDefined()) {
    return 0;
  }
  std::string s = node.as<std::string>();
  return std::atoi(s.c_str());
}

bool is_enabled(const YAML::Node& config, const std::string& dot_string) {
  auto opt_node = get_node(config, dot_string);
  if (!opt_node.has_value()) {
    return false;
  }
  YAML::Node& node = *opt_node;
  if (!node.IsDefined()) {
    return false;
  }
  return get_node_value(node, kEnableFlagField, static_cast<int>(false));
}

void remove_whitespace_in_place(std::string& input) {
  int index = 0; // This will keep track of the position in the original string
  for (char c : input) {
    if (!std::isspace(static_cast<unsigned char>(c))) {
      input[index++] = c;
    }
  }
  input.resize(index); // Resize the string to the new length, removing the
                       // trailing whitespace
}

bool is_valid_yaml_value_string(std::string s) {
  remove_whitespace_in_place(s);
  if (s.empty()) {
    return false;
  }
  if (s[0] == '#') {
    // Comment
    return false;
  }
  return true;
}

bool is_empty_yaml_document(const YAML::Node& node) {
  return !node.IsDefined() || node.IsNull() || ((node.IsMap() || node.IsSequence()) && node.size() == 0);
}

bool is_enabled(YAML::Node n) {
  if (!n.IsDefined()) {
    return false;
  }
  if (!n.IsMap()) {
    return false;
  }
  YAML::Node enabled = n[kEnableFlagField];
  if (enabled.IsDefined()) {
    std::string as_str = enabled.as<std::string>();
    if (as_str == "true") {
      return true;
    } else if (as_str == "false") {
      return false;
    }
    if (enabled.as<int>()) {
      return true;
    }
  }
  return false;
}

std::optional<YAML::Node> map_child(const YAML::Node& node, const std::string& key) {
  if (!node.IsMap()) {
    return std::nullopt;
  }
  for (const auto& item : node) {
    if (item.first.as<std::string>() == key) {
      return item.second;
    }
  }
  return std::nullopt;
}

bool remove_yaml_key_path(YAML::Node& root, const std::initializer_list<std::string>& path) {
  if (!root.IsMap() || path.size() == 0) {
    return false;
  }
  std::vector<std::string> keys(path.begin(), path.end());
  YAML::Node current = root;
  std::vector<std::pair<YAML::Node, std::string>> path_nodes;
  for (size_t i = 0, n = keys.size(); i + 1 < n; ++i) {
    if (!current.IsMap()) {
      return false;
    }
    std::optional<YAML::Node> next = map_child(current, keys.at(i));
    if (!next.has_value() || !next->IsDefined()) {
      return false;
    }
    path_nodes.emplace_back(current, keys.at(i));
    // YAML::Node assignment writes through the current handle and can replace
    // the node it aliases (including the config root). reset() only rebinds
    // this traversal handle to the selected child.
    current.reset(*next);
  }
  if (!current.IsMap()) {
    return false;
  }
  const std::string& leaf_key = keys.back();
  std::optional<YAML::Node> leaf = map_child(current, leaf_key);
  if (!leaf.has_value() || !leaf->IsDefined()) {
    return false;
  }
  current.remove(leaf_key);
  for (auto it = path_nodes.rbegin(); it != path_nodes.rend(); ++it) {
    YAML::Node parent = it->first;
    const std::string& key = it->second;
    YAML::Node child = parent[key];
    if (!child.IsMap() || child.size() != 0) {
      break;
    }
    parent.remove(key);
  }
  return true;
}

bool restore_generated_worker_choices(YAML::Node& config) {
  const bool provider = stitching::restore_generated_control_point_execution_provider(config);
  const bool selection = stitching::restore_generated_control_point_selection(config);
  const bool resolution = stitching::restore_generated_control_point_resolution(config);
  const bool filtering = stitching::restore_generated_control_point_filtering(config);
  const bool rink = stitching::restore_generated_stitch_rink_context(config);
  const bool mask_time = stitching::restore_generated_rink_mask_frame_time(config);
  return stitching::restore_generated_stitching_backend_choices(config) || selection || provider || resolution ||
      filtering || rink || mask_time;
}

bool is_cam_video_key(const std::string& key) {
  static const std::regex cam_pattern(R"(cam[0-9]+)", std::regex::icase);
  return std::regex_match(key, cam_pattern);
}

std::vector<std::string> sequence_path_values(const YAML::Node& root, const std::initializer_list<std::string>& path) {
  YAML::Node current = root;
  for (const std::string& key : path) {
    if (!current.IsMap()) {
      return {};
    }
    std::optional<YAML::Node> next = map_child(current, key);
    if (!next.has_value() || !next->IsDefined()) {
      return {};
    }
    current.reset(*next);
  }
  if (!current.IsSequence()) {
    return {};
  }
  return current.as<std::vector<std::string>>();
}

std::string explicit_file_chapter_key(const std::string& file) {
  const std::string filename = fs::path(file).filename().string();
  std::smatch match;
  static const std::regex gopro_pattern(R"(^G[A-Z]([0-9]{2})([0-9]{4})\.(MP4|mp4)$)");
  static const std::regex insta360_pattern(R"(^VID_([0-9]{8})_([0-9]{6})_([0-9]{3})\.(MP4|mp4)$)");
  static const std::regex left_right_pattern(R"((left|right)(?:-([0-9]+))?\.(mp4|mkv|m4v)$)", std::regex::icase);
  if (std::regex_search(filename, match, gopro_pattern)) {
    return "gopro:" + match[2].str() + ":" + match[1].str();
  }
  if (std::regex_search(filename, match, insta360_pattern)) {
    return "insta360:" + match[1].str() + ":" + match[2].str() + ":" + match[3].str();
  }
  if (std::regex_search(filename, match, left_right_pattern)) {
    std::string part = match[2].matched ? match[2].str() : "1";
    const size_t first_nonzero = part.find_first_not_of('0');
    part = first_nonzero == std::string::npos ? "0" : part.substr(first_nonzero);
    const std::string digits = std::to_string(part.size());
    return "lr:" + std::string(10 - std::min<size_t>(digits.size(), 10), '0') + digits + ":" + part;
  }
  return {};
}

void remove_rotation_dependent_rink_cache_keys(YAML::Node& config);
void remove_control_point_dependent_stitching_cache_keys(YAML::Node& config);

void remove_cleanable_stitching_cache_keys(YAML::Node& config) {
  remove_yaml_key_path(config, {"stitching", "frame_offsets"});
  remove_yaml_key_path(config, {"game", "stitching", "frame_offsets"});
  remove_control_point_dependent_stitching_cache_keys(config);
}

void remove_control_point_dependent_stitching_cache_keys(YAML::Node& config) {
  remove_yaml_key_path(config, {"stitching", "control_points"});
  remove_yaml_key_path(config, {"game", "stitching", "control_points"});
  remove_rotation_dependent_rink_cache_keys(config);
}

void remove_rotation_dependent_rink_cache_keys(YAML::Node& config) {
  remove_yaml_key_path(config, {"rink", "stitched_output_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_persisted_rotation_degrees"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_authorization_id"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_previous_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_previous_authorization_id"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_completed_scoreboard_polygon"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_scoreboard_polygon_invalidated"});
  config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  if (config["pipeline"]["hmplaycropper"].IsMap())
    config["pipeline"]["hmplaycropper"].remove("scoreboard-perspective-polygon");
  remove_yaml_key_path(config, {"rink", "ice_contours_mask_count"});
  remove_yaml_key_path(config, {"rink", "ice_contours_mask_centroid"});
  remove_yaml_key_path(config, {"rink", "ice_contours_combined_bbox"});
}

std::optional<double> get_optional_double(const YAML::Node& node, const std::string& key) {
  std::optional<YAML::Node> value = get_node(node, key);
  if (!value.has_value() || !value->IsDefined() || value->IsNull()) {
    return std::nullopt;
  }
  return value->as<double>();
}

double get_rotation_or_default(const YAML::Node& node, const std::string& key, double default_value) {
  std::optional<double> value = get_optional_double(node, key);
  return value.value_or(default_value);
}

absl::StatusOr<bool> get_yaml_bool_value(const YAML::Node& node, const std::string& key, bool default_value) {
  const auto value = get_node(node, key);
  if (!value.has_value())
    return default_value;
  try {
    if (value->IsScalar()) {
      const auto text = value->as<std::string>();
      if (text == "0" || text == "1")
        return text == "1";
    }
    return value->as<bool>();
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Invalid boolean config value for " + key + ": " + exception.what());
  }
}

bool is_render_sink_type(int sink_type) {
  return sink_type == sink_schema::kRender || sink_type == sink_schema::kRenderDrm;
}

absl::StatusOr<std::string> validated_video_converter_element(const YAML::Node& value, const std::string& path) {
  if (value.IsNull() || !value.IsScalar()) {
    return absl::InvalidArgumentError(path + " must be nvvideoconvert or dsxvideoconvert");
  }
  const std::string element_name = value.as<std::string>();
  if (!hm::deepstream::is_supported_video_converter_element_name(element_name.c_str())) {
    return absl::InvalidArgumentError(path + " must be nvvideoconvert or dsxvideoconvert");
  }
  return element_name;
}

bool is_video_converter_config_option(const std::string& key) {
  std::string normalized = key;
  std::replace(normalized.begin(), normalized.end(), '-', '_');
  return normalized == "runtime.video_converter" || normalized == "pipeline.application.video_converter";
}

std::optional<size_t> get_sink_index(const std::string& key) {
  if (!absl::StartsWith(key, "sink")) {
    return std::nullopt;
  }
  if (key.size() == 4) {
    return std::nullopt;
  }

  std::string suffix = key.substr(4);
  if (suffix.find_first_not_of("0123456789") != std::string::npos) {
    return std::nullopt;
  }
  try {
    return std::stoull(suffix);
  } catch (const std::exception&) {
    return std::nullopt;
  }
}

long round_down_even(long value) {
  if (value <= 2) {
    return 2;
  }
  return (value / 2) * 2;
}

long scaled_render_dimension(long value, double scale) {
  if (value <= 0 || scale <= 0.0) {
    return value;
  }
  long scaled = std::llround(static_cast<double>(value) * scale);
  return round_down_even(std::max<long>(scaled, 2));
}

std::optional<configurator_internal::RenderSinkDimensions> get_render_size_from_section(
    const YAML::Node& pipeline,
    const std::string& section_name,
    const std::string& width_name,
    const std::string& height_name,
    bool require_enabled) {
  if (require_enabled && !is_enabled(pipeline, section_name)) {
    return std::nullopt;
  }
  const long width = get_node_value<long>(pipeline, section_name + "." + width_name, -1);
  const long height = get_node_value<long>(pipeline, section_name + "." + height_name, -1);
  if (width > 0 && height > 0) {
    return configurator_internal::RenderSinkDimensions{width, height};
  }
  return std::nullopt;
}

std::optional<configurator_internal::RenderSinkDimensions> get_render_scale_box_size(const YAML::Node& pipeline) {
  if (auto size = get_render_size_from_section(
          pipeline, "hmplaycropper", "output-width", "output-height", /*require_enabled=*/true);
      size.has_value()) {
    return size;
  }
  if (auto size = get_render_size_from_section(pipeline, "streammux", "width", "height", /*require_enabled=*/false);
      size.has_value()) {
    return size;
  }
  return get_render_size_from_section(
      pipeline, "hmstitcher", "output-width", "output-height", /*require_enabled=*/true);
}

std::optional<configurator_internal::RenderSinkDimensions> get_render_aspect_size(const YAML::Node& pipeline) {
  if (auto size = get_render_size_from_section(
          pipeline, "hmplaycropper", "output-width", "output-height", /*require_enabled=*/true);
      size.has_value()) {
    return size;
  }
  if (auto size = get_render_size_from_section(
          pipeline, "hmstitcher", "output-width", "output-height", /*require_enabled=*/true);
      size.has_value()) {
    return size;
  }
  return get_render_size_from_section(pipeline, "streammux", "width", "height", /*require_enabled=*/false);
}

absl::Status ensure_render_sink_with_scale(YAML::Node& pipeline, double show_render_scale) {
  constexpr const char* kSinkKeyPrefix = "sink";

  bool has_render_sink = false;
  size_t max_sink_index = 0;
  int max_sink_id = -1;

  const bool show_render_sink = show_render_scale != 0.0;
  const bool has_render_scale = show_render_scale > 0.0;
  std::optional<configurator_internal::RenderSinkDimensions> scaled_size;
  if (has_render_scale) {
    scaled_size = configurator_internal::scaled_render_sink_dimensions(pipeline, show_render_scale);
    if (!scaled_size.has_value()) {
      std::cerr << "Warning: --show-scaled requested but no base render dimensions found; using defaults\n";
    }
  }

  for (auto kv : pipeline) {
    const std::string key = kv.first.as<std::string>();
    if (!absl::StartsWith(key, kSinkKeyPrefix)) {
      continue;
    }
    std::optional<size_t> index = get_sink_index(key);
    if (index.has_value()) {
      max_sink_index = std::max(max_sink_index, *index + 1);
    }

    YAML::Node sink_node = kv.second;
    int sink_id = get_node_value(sink_node, "sink-id", -1);
    if (sink_id >= 0) {
      max_sink_id = std::max<int>(max_sink_id, sink_id);
    }

    int sink_type = get_node_value(sink_node, "type", 0);
    if (!is_render_sink_type(sink_type)) {
      continue;
    }

    has_render_sink = true;

    if (!show_render_sink) {
      sink_node[kEnableFlagField] = "0";
      continue;
    }

    sink_node[kEnableFlagField] = "1";
    if (has_render_scale && scaled_size.has_value()) {
      sink_node["width"] = std::to_string(scaled_size->width);
      sink_node["height"] = std::to_string(scaled_size->height);
    }
  }

  if (!show_render_sink) {
    return absl::OkStatus();
  }

  if (has_render_sink) {
    return absl::OkStatus();
  }

  std::string new_key = kSinkKeyPrefix + std::to_string(max_sink_index);
  YAML::Node render_sink = pipeline[new_key];
  render_sink = YAML::Node(YAML::NodeType::Map);

  render_sink[kEnableFlagField] = "1";
  render_sink["sink-id"] = std::to_string(std::max<int>(max_sink_id, 0) + 1);
  render_sink["type"] = sink_schema::kRender;
  render_sink["sync"] = "1";
  if (has_render_scale && scaled_size.has_value()) {
    render_sink["width"] = std::to_string(scaled_size->width);
    render_sink["height"] = std::to_string(scaled_size->height);
  }

  return absl::OkStatus();
}

std::string to_lower_ascii(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

std::string add_audio_suffix_to_output_path(const std::string& output_path) {
  if (output_path.empty()) {
    return output_path;
  }
  fs::path p(output_path);
  std::string stem = p.stem().string();
  if (!absl::EndsWith(stem, "-with-audio")) {
    stem += "-with-audio";
    p = p.parent_path() / (stem + p.extension().string());
  }
  return p.string();
}

void set_container_from_output_extension(YAML::Node& sink_node, const fs::path& output_path) {
  const std::string ext = to_lower_ascii(output_path.extension().string());
  if (ext == ".mp4") {
    sink_node["container"] = sink_schema::kContainerMp4;
  } else if (ext == ".mkv") {
    sink_node["container"] = sink_schema::kContainerMkv;
  }
}

YAML::Node ensure_game_frame_offsets_node(YAML::Node& config) {
  std::optional<YAML::Node> game_offsets = get_node(config, "game.stitching.frame_offsets");
  if (!game_offsets.has_value() || !game_offsets->IsMap()) {
    std::optional<YAML::Node> legacy_offsets = get_node(config, "stitching.frame_offsets");
    config["game"]["stitching"]["frame_offsets"] =
        legacy_offsets.has_value() && legacy_offsets->IsMap() ? *legacy_offsets : YAML::Node(YAML::NodeType::Map);
  }
  return config["game"]["stitching"]["frame_offsets"];
}

void set_all_field_values(
    const YAML::Node& parent,
    const std::string& field_name,
    const std::string& field_value,
    bool only_if_exists) {
  for (auto& item : parent) {
    if (!item.second.IsMap()) {
      continue;
    }
    YAML::Node field_node = item.second[field_name];
    if (only_if_exists && !field_node.IsDefined()) {
      continue;
    }
    field_node = field_value;
  }
}

absl::StatusOr<int> read_stitch_max_output_width_node(const YAML::Node& node, const std::string& path) {
  if (!node.IsDefined() || node.IsNull())
    return 0;
  if (!node.IsScalar())
    return absl::InvalidArgumentError(path + " must be a non-negative integer");
  try {
    const int value = node.as<int>();
    if (value < 0)
      return absl::InvalidArgumentError(path + " must be a non-negative integer");
    return value;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid " + path + ": " + std::string(error.what()));
  }
}

absl::StatusOr<int> effective_hmstitcher_max_output_width(const YAML::Node& pipeline) {
  if (!pipeline.IsMap())
    return 0;
  YAML::Node stitcher = pipeline["hmstitcher"];
  if (!stitcher.IsMap())
    return 0;
  for (const auto& [node, prefix] : {
           std::pair<YAML::Node, std::string>{stitcher["properties"], "pipeline.hmstitcher.properties."},
           std::pair<YAML::Node, std::string>{
               stitcher["private-properties"], "pipeline.hmstitcher.private-properties."},
       }) {
    if (!node.IsMap())
      continue;
    for (const char* alias :
         {"max-output-width", "max_output_width", "stitch-max-output-width", "stitch_max_output_width"}) {
      if (node[alias].IsDefined()) {
        return read_stitch_max_output_width_node(node[alias], prefix + alias);
      }
    }
  }
  return 0;
}

std::optional<YAML::Node> get_node_if_enabled(const YAML::Node& pipeline, const std::string& name) {
  if (pipeline.IsDefined() && pipeline.IsMap()) {
    YAML::Node n = pipeline[name];
    if (is_enabled(n)) {
      return n;
    }
  }
  return std::nullopt;
}

absl::Status ready_camera(const std::string device_name) {
  auto v4l2_ctl = findExecutable("v4l2-ctl", {"PATH"});
  if (!v4l2_ctl) {
    v4l2_ctl = "/usr/bin/v4l2-ctl";
  }

  std::vector<std::string> cmd{*v4l2_ctl, "--device", device_name, "--all"};

  int exitcode = hm::run_command(cmd, ".", {}, [](const std::string& stderr, const std::string& stdout) -> void {
    if (!stderr.empty()) {
      std::cerr << "Failed to execute 'v4l2-ctl': " << stderr << std::endl;
    }
    if (!stdout.empty()) {
      std::cerr << stdout << std::endl;
    }
  });
  if (exitcode) {
    return absl::InternalError("Failed to contact camera.");
  }
  return absl::OkStatus();
}

[[maybe_unused]] std::map<size_t, YAML::Node> get_enabled_indexed_sections_with_prefix(
    const YAML::Node& parent_node,
    const std::string& section_prefix,
    size_t max_indexes = 10) {
  std::map<size_t, YAML::Node> results;
  for (size_t index = 0; index < max_indexes; ++index) {
    std::string source_key = section_prefix + std::to_string(index);
    YAML::Node section_node = parent_node[source_key];
    if (!section_node.IsDefined()) {
      continue;
    }
    if (section_node[kEnableFlagField].IsDefined() && section_node[kEnableFlagField].as<int>()) {
      results.emplace(index, section_node);
    }
  };
  return results;
}

std::optional<YAML::Node> get_enabled_audio_uri(const YAML::Node& pipeline) {
  size_t index = 0;
  const std::string source_base = "source";
  do {
    std::string source_key = source_base + std::to_string(index);
    if (!pipeline[source_key].IsDefined()) {
      break;
    }
    YAML::Node audio = pipeline[source_key];
    if (audio[kEnableFlagField].IsDefined() && audio[kEnableFlagField].as<int>() &&
        audio["type"].as<int>() == NV_DS_SOURCE_AUDIO_URI) {
      return audio;
    }
    ++index;
  } while (true);
  return std::nullopt;
}

// src-id -> source node
std::map<int, YAML::Node> get_enabled_sources(const YAML::Node& pipeline) {
  std::map<int, YAML::Node> sources;
  for (auto kv : pipeline) {
    std::string key = kv.first.as<std::string>();
    if (absl::StartsWith(key, "source")) {
      YAML::Node src_node = kv.second;
      if (!get_node_value(src_node, kEnableFlagField, 0)) {
        continue;
      }
      if (!has_node(src_node, "source-id", /*non_null=*/true)) {
        std::cerr << "No source-id in enabled source section: " << key << std::endl;
        continue;
      }
      sources.emplace(src_node["source-id"].as<int>(), src_node);
    }
  }
  return sources;
}

absl::StatusOr<std::map<int, YAML::Node>> get_camera_sources(const YAML::Node& pipeline) {
  std::map<int, YAML::Node> cameras;
  std::map<int, YAML::Node> sources = get_enabled_sources(pipeline);
  for (const auto& src_iter_item : sources) {
    NvDsSourceType type = (NvDsSourceType)(src_iter_item.second["type"].as<int>());
    if (type == NvDsSourceType::NV_DS_SOURCE_CAMERA_CSI || type == NvDsSourceType::NV_DS_SOURCE_CAMERA_V4L2) {
      if (type == NvDsSourceType::NV_DS_SOURCE_CAMERA_V4L2) {
        HM_RETURN_IF_ERROR(
            ready_camera(TO_STRING("/dev/video" << src_iter_item.second["camera-v4l2-dev-node"].as<int>())));
      }
      cameras.emplace(src_iter_item.first, src_iter_item.second);
    }
  }
  return cameras;
}

struct SimpleConfig {
  gboolean enable{false};
  char* config_file{nullptr};
  ~SimpleConfig() {
    if (config_file) {
      g_free(config_file);
    }
  }
};

std::optional<YAML::Node> maybe_get_config_file(const YAML::Node& yaml_node, const std::string& config_dir) {
  hm::utils::ConfigLocator locator;
  SimpleConfig config;
  SET_LOCATOR(locator, config, enable); // kEnableFlagField
  SET_LOCATOR_CHAR_PTR(locator, config, config_file);
  hm::utils::set_config_from_yaml(yaml_node, locator, /*quiet=*/true);

  if (config.enable && config.config_file && *config.config_file) {
    fs::path subconfig_file = fs::path(config_dir) / config.config_file;
    YAML::Node subnode = YAML::LoadFile(subconfig_file.string());
    return subnode;
  }
  return std::nullopt;
}

} // namespace

std::optional<configurator_internal::RenderSinkDimensions> configurator_internal::scaled_render_sink_dimensions(
    const YAML::Node& pipeline,
    double show_render_scale) {
  if (show_render_scale <= 0.0) {
    return std::nullopt;
  }
  auto box_size = get_render_scale_box_size(pipeline);
  if (!box_size.has_value()) {
    return std::nullopt;
  }

  configurator_internal::RenderSinkDimensions scaled{
      scaled_render_dimension(box_size->width, show_render_scale),
      scaled_render_dimension(box_size->height, show_render_scale),
  };
  const auto aspect_size = get_render_aspect_size(pipeline);
  if (!aspect_size.has_value() || aspect_size->width <= 0 || aspect_size->height <= 0 ||
      (aspect_size->width == box_size->width && aspect_size->height == box_size->height)) {
    return scaled;
  }

  const long height_from_width = round_down_even(
      std::max<long>(std::llround(static_cast<double>(scaled.width) * aspect_size->height / aspect_size->width), 2));
  if (height_from_width <= scaled.height) {
    scaled.height = height_from_width;
    return scaled;
  }

  scaled.width = round_down_even(
      std::max<long>(std::llround(static_cast<double>(scaled.height) * aspect_size->width / aspect_size->height), 2));
  return scaled;
}

bool configurator_internal::bitrate_density_greater(
    uint64_t candidate_numerator,
    uint64_t candidate_denominator,
    uint64_t selected_numerator,
    uint64_t selected_denominator) {
  if (candidate_denominator == 0 || selected_denominator == 0)
    return false;
  return static_cast<unsigned __int128>(candidate_numerator) * selected_denominator >
      static_cast<unsigned __int128>(selected_numerator) * candidate_denominator;
}

bool configurator_internal::hmstitcher_owns_stitching_cleanup(const YAML::Node& config) {
  const auto stitcher = get_node(config, "pipeline.hmstitcher");
  if (!stitcher.has_value() || !stitcher->IsMap()) {
    return false;
  }
  auto bool_at = [&](const std::string& path) {
    const auto value = get_node(config, path);
    return value.has_value() && parse_one_pass_bool(*value, false);
  };
  if (bool_at("pipeline.hmstitcher.enable") || bool_at("pipeline.hmstitcher.configure-only") ||
      bool_at("pipeline.hmstitcher.one-pass-mode")) {
    return true;
  }
  if (get_node(config, "pipeline.hmstitcher.enable").has_value()) {
    return false;
  }
  return bool_at("stitching.enabled");
}

std::vector<std::optional<std::string>> configurator_internal::enabled_source_video_paths(const YAML::Node& pipeline) {
  std::vector<std::optional<std::string>> paths;
  for (const auto& item : pipeline) {
    const std::string key = item.first.as<std::string>();
    if (!absl::StartsWith(key, "source") || !is_enabled(item.second)) {
      continue;
    }
    const NvDsSourceType source_type = static_cast<NvDsSourceType>(get_node_value<int>(item.second, "type", 0));
    if (source_type == NV_DS_SOURCE_AUDIO_WAV || source_type == NV_DS_SOURCE_AUDIO_URI ||
        source_type == NV_DS_SOURCE_ALSA_SRC) {
      continue;
    }
    if (source_type != NV_DS_SOURCE_URI && source_type != NV_DS_SOURCE_URI_MULTIPLE) {
      paths.push_back(std::nullopt);
      continue;
    }

    const size_t initial_size = paths.size();
    std::optional<YAML::Node> uri_list = get_node(item.second, "uri-list");
    if (!uri_list.has_value() || !uri_list->IsDefined()) {
      uri_list = get_node(item.second, "uri_list");
    }
    if (uri_list.has_value() && uri_list->IsSequence()) {
      for (const YAML::Node& uri : *uri_list) {
        paths.push_back(local_video_path_from_uri(uri.as<std::string>()));
      }
    } else if (uri_list.has_value() && uri_list->IsScalar()) {
      for (const absl::string_view uri : absl::StrSplit(uri_list->as<std::string>(), ';', absl::SkipEmpty())) {
        paths.push_back(local_video_path_from_uri(std::string(uri)));
      }
    }
    const std::optional<YAML::Node> uri = get_node(item.second, "uri");
    if (uri.has_value() && uri->IsScalar()) {
      paths.push_back(local_video_path_from_uri(uri->as<std::string>()));
    }
    if (paths.size() == initial_size)
      paths.push_back(std::nullopt);
  }
  return paths;
}

configurator_internal::AutomaticHighBitDepthDecision configurator_internal::decide_automatic_high_bit_depth(
    const std::vector<std::optional<unsigned int>>& source_bit_depths) {
  AutomaticHighBitDepthDecision decision;
  decision.source_count = source_bit_depths.size();
  for (const std::optional<unsigned int>& depth : source_bit_depths) {
    if (!depth.has_value() || *depth == 0) {
      ++decision.unknown_source_count;
      continue;
    }
    decision.minimum_source_bit_depth =
        decision.minimum_source_bit_depth == 0 ? *depth : std::min(decision.minimum_source_bit_depth, *depth);
  }
  decision.enabled =
      decision.source_count > 0 && decision.unknown_source_count == 0 && decision.minimum_source_bit_depth >= 10;
  return decision;
}

bool configurator_internal::refresh_generated_camera_roles(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const stitching::VideosDict& discovered) {
  if (selection.ui_roles_are_authoritative || (!selection.left_is_explicit && !selection.right_is_explicit) ||
      discovered.empty() || discovered.count("left") || discovered.count("right"))
    return false;
  if (std::any_of(discovered.begin(), discovered.end(), [](const auto& item) { return is_cam_video_key(item.first); }))
    return true;
  // Root GoPro and Insta360 recordings use numeric group IDs. Their generated
  // roles also expire when a source edit changes the pixels used to infer them.
  return discovered.size() == 2 && !discovered.count("stitched") &&
      get_node_value<std::string>(config, "hstream_ui.stitching_calibration.stale_from", "") == "input";
}

namespace {

// The record of what the given Left and Right playlists would be inferred and
// synchronized from, with the starts, flips and method the configuration has,
// and of the frame offsets given, Left then Right.
absl::StatusOr<stitching::SourceIdentity> current_source_identity(
    const YAML::Node& config,
    const fs::path& game_dir,
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const std::string& rink_model,
    const std::array<double, 2>& frame_offsets) {
  try {
    stitching::CameraSourceStarts starts;
    HM_ASSIGN_OR_RETURN(
        starts,
        stitching::ReadCameraSourceStarts(get_node(config, "stitching.input_start_times").value_or(YAML::Node())));
    stitching::CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips, stitching::ReadCameraFrameFlips(get_node(config, "stitching.input_cameras").value_or(YAML::Node())));
    const auto method = get_node(config, "stitching.sync_method");
    if (!method.has_value() || !method->IsScalar())
      return absl::InvalidArgumentError("stitching.sync_method is not set");
    return stitching::CurrentSourceIdentity(
        game_dir, left, right, starts, flips, method->as<std::string>(), rink_model, frame_offsets);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Cannot read the game's source identity inputs: " + std::string(error.what()));
  }
}

// Saved frame offsets, Left then Right, as they read back; nothing unless both are numbers.
std::optional<std::array<double, 2>> read_frame_offsets(const YAML::Node& offsets) {
  try {
    return std::array<double, 2>{offsets["left"].as<double>(), offsets["right"].as<double>()};
  } catch (const YAML::Exception&) {
    return std::nullopt;
  }
}

// One playlist for each camera found in the game. A pre-stitched recording is
// not a camera.
std::vector<std::vector<std::string>> camera_playlists(const stitching::VideosDict& discovered) {
  std::vector<std::vector<std::string>> cameras;
  for (const auto& [camera, chapters] : discovered) {
    if (camera == "stitched")
      continue;
    auto& playlist = cameras.emplace_back();
    for (const auto& [number, file] : chapters)
      playlist.push_back(file);
  }
  return cameras;
}

// The name a record gives the rink model. The model store names the model by
// its content hash, so that name stands for the model. A model a developer
// names in HM_RINK_ONNX_MODEL is called whatever its file is called, and a
// start that cannot find the model cannot name it: neither has a name here,
// which means no record, and roles that are inferred as before.
std::string recorded_rink_model() {
  const char* named_by_hand = std::getenv("HM_RINK_ONNX_MODEL");
  if (named_by_hand && *named_by_hand)
    return {};
  const auto file = stitching::rink_model_path();
  return file.ok() ? file->filename().string() : std::string();
}

} // namespace

bool configurator_internal::saved_camera_roles_are_current(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const stitching::VideosDict& discovered,
    const fs::path& game_dir,
    const std::string& rink_model) {
  // Only generated roles are inferred, and only an inference leaves a record.
  if (selection.ui_roles_are_authoritative || selection.left.empty() || selection.right.empty() ||
      discovered.count("left") || discovered.count("right") || rink_model.empty())
    return false;
  const auto saved =
      stitching::ParseSourceIdentity(get_node(config, "game.stitching.source_identity").value_or(YAML::Node()));
  if (!saved.has_value())
    return false;
  // A camera that gained or lost a chapter, or a third camera, is another set of sources.
  if (!stitching::SameCameraPlaylists(game_dir, camera_playlists(discovered), selection.left, selection.right))
    return false;
  // The record vouches for the offsets it holds and for no others: offsets
  // that another writer saved are not the recorded synchronization's. A game
  // without both offsets, after a cleanup that removed them, has none to
  // differ: its roles are kept and gather_stitching_videos synchronizes again.
  const bool has_offsets = has_node(config, "game.stitching.frame_offsets.left", /*non_null=*/true) &&
      has_node(config, "game.stitching.frame_offsets.right", /*non_null=*/true);
  const auto offsets = has_offsets
      ? read_frame_offsets(get_node(config, "game.stitching.frame_offsets").value_or(YAML::Node()))
      : std::optional<std::array<double, 2>>(saved->frame_offsets);
  if (!offsets)
    return false;
  const auto current = current_source_identity(config, game_dir, selection.left, selection.right, rink_model, *offsets);
  return current.ok() && *current == *saved;
}

bool configurator_internal::generated_camera_roles_expired(
    const YAML::Node& config,
    const ExplicitStitchingVideoSelection& selection,
    const stitching::VideosDict& discovered,
    const fs::path& game_dir,
    const std::string& rink_model) {
  // The record is read only for roles that would expire: its answer costs a
  // stat() of every chapter.
  return refresh_generated_camera_roles(config, selection, discovered) &&
      !saved_camera_roles_are_current(config, selection, discovered, game_dir, rink_model);
}

configurator_internal::ExplicitStitchingVideoSelection configurator_internal::select_explicit_stitching_videos(
    const YAML::Node& config,
    bool force) {
  ExplicitStitchingVideoSelection selection;
  const std::vector<std::string> ui_left = sequence_path_values(config, {"hstream_ui", "video_roles", "left"});
  const std::vector<std::string> ui_right = sequence_path_values(config, {"hstream_ui", "video_roles", "right"});
  selection.ui_roles_are_authoritative = !ui_left.empty() || !ui_right.empty();

  auto normalize_playlist = [](const std::vector<std::string>& files, std::vector<std::string>& normalized) {
    std::map<std::string, std::string> indexed;
    std::set<std::string> schemes;
    std::set<std::string> unique_paths;
    for (const std::string& file : files) {
      if (!unique_paths.insert(file).second) {
        return false;
      }
      const std::string chapter = explicit_file_chapter_key(file);
      if (!chapter.empty() && !indexed.emplace(chapter, file).second) {
        return false;
      }
      if (!chapter.empty()) {
        schemes.insert(chapter.substr(0, chapter.find(':')));
      }
    }
    if (indexed.size() == files.size() && schemes.size() == 1) {
      for (const auto& [_, file] : indexed) {
        normalized.emplace_back(file);
      }
    } else {
      normalized = files;
    }
    return true;
  };
  if ((!ui_left.empty() && !normalize_playlist(ui_left, selection.left)) ||
      (!ui_right.empty() && !normalize_playlist(ui_right, selection.right))) {
    selection.error = "Explicit UI Left/Right roles have incompatible or duplicate chapter names";
    return selection;
  }

  if (!ui_left.empty() && !ui_right.empty()) {
    // Chapter gaps are advisory: the UI confirms them and unattended launches log a warning.
    selection.left_is_explicit = true;
    selection.right_is_explicit = true;
  } else if (!ui_left.empty()) {
    selection.left_is_explicit = true;
  } else if (!ui_right.empty()) {
    selection.right_is_explicit = true;
  } else if (!force) {
    selection.left = sequence_path_values(config, {"game", "videos", "left"});
    selection.right = sequence_path_values(config, {"game", "videos", "right"});
    auto has_duplicate_path = [](const std::vector<std::string>& files) {
      std::set<std::string> unique;
      return std::any_of(
          files.begin(), files.end(), [&](const std::string& file) { return !unique.insert(file).second; });
    };
    if (has_duplicate_path(selection.left) || has_duplicate_path(selection.right)) {
      selection.error = "Persisted Left/Right camera playlists contain a duplicate path";
      return selection;
    }
    selection.left_is_explicit = !selection.left.empty();
    selection.right_is_explicit = !selection.right.empty();
  }
  return selection;
}

absl::StatusOr<YAML::Node> configurator_internal::build_effective_playtracker_config(
    const YAML::Node& effective_config,
    const ConfigLeafRanks& canonical_value_ranks,
    int native_base_rank,
    const YAML::Node& base_playtracker_config) {
  return tracking::ResolveProgramCameraConfig(
      effective_config, canonical_value_ranks, native_base_rank, base_playtracker_config);
}

absl::Status configurator_internal::validate_mixed_explicit_auto_playlists(
    bool left_is_explicit,
    bool right_is_explicit,
    size_t auto_left_chapters,
    size_t auto_right_chapters) {
  if (left_is_explicit == right_is_explicit) {
    return absl::OkStatus();
  }
  const size_t auto_chapters = left_is_explicit ? auto_right_chapters : auto_left_chapters;
  if (auto_chapters <= 1) {
    return absl::OkStatus();
  }
  return absl::InvalidArgumentError(
      "Mixed Explicit/Auto camera selection is ambiguous when the Auto side has multiple physical chapter files. "
      "Select both Left and Right explicitly, or use Auto for both cameras.");
}

absl::StatusOr<double> configurator_internal::effective_stitch_output_rotation(const YAML::Node& config) {
  for (const char* path : {
           "pipeline.hmstitcher.post-stitch-rotate-degrees",
           "pipeline.hmstitcher.post_stitch_rotate_degrees",
           "stitching.post_stitch_rotate_degrees",
       }) {
    const auto value = get_node(config, path);
    if (!value.has_value() || value->IsNull()) {
      continue;
    }
    try {
      const double rotation = value->as<double>();
      if (!std::isfinite(rotation)) {
        return absl::InvalidArgumentError(std::string(path) + " must be finite");
      }
      return rotation == 0.0 ? 0.0 : rotation;
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError("Invalid " + std::string(path) + ": " + error.what());
    }
  }
  return 0.0;
}

namespace {

bool same_file_identity(const struct stat& left, const struct stat& right) {
  return left.st_dev == right.st_dev && left.st_ino == right.st_ino;
}

bool same_file_snapshot(const struct stat& left, const struct stat& right) {
  return same_file_identity(left, right) && left.st_mode == right.st_mode && left.st_size == right.st_size &&
      left.st_mtim.tv_sec == right.st_mtim.tv_sec && left.st_mtim.tv_nsec == right.st_mtim.tv_nsec &&
      left.st_ctim.tv_sec == right.st_ctim.tv_sec && left.st_ctim.tv_nsec == right.st_ctim.tv_nsec;
}

absl::StatusOr<std::optional<struct stat>> inspect_archive_entry(const fs::path& path, const char* description) {
  struct stat entry_stat{};
  if (::lstat(path.c_str(), &entry_stat) == 0)
    return std::optional<struct stat>(entry_stat);
  const int saved_errno = errno;
  if (saved_errno == ENOENT)
    return std::optional<struct stat>();
  return absl::InternalError(
      TO_STRING("Failed to inspect " << description << " \"" << path.string() << "\": " << std::strerror(saved_errno)));
}

absl::StatusOr<int> open_verified_archive_publication(const fs::path& path, const struct stat& expected_stat) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  struct stat current_stat{};
  if (fd < 0 || ::fstat(fd, &current_stat) != 0 || !S_ISREG(current_stat.st_mode) ||
      !same_file_identity(current_stat, expected_stat)) {
    if (fd >= 0)
      ::close(fd);
    return absl::FailedPreconditionError(TO_STRING("Published archive changed at \"" << path.string() << "\""));
  }
  return fd;
}

int rename_archive_entry_no_replace(
    int source_directory_fd,
    const char* source_name,
    int destination_directory_fd,
    const char* destination_name) {
  constexpr unsigned int kRenameNoReplace = 1;
  const bool force_unsupported = g_getenv("HSTREAM_CONFIGURATOR_TEST_FORCE_RENAME_NOREPLACE_UNSUPPORTED") != nullptr;
  if (!force_unsupported &&
      ::syscall(
          SYS_renameat2,
          source_directory_fd,
          source_name,
          destination_directory_fd,
          destination_name,
          kRenameNoReplace) == 0)
    return 0;
  const int rename_errno = force_unsupported ? EINVAL : errno;
  if (rename_errno != EINVAL && rename_errno != EOPNOTSUPP && rename_errno != ENOSYS) {
    errno = rename_errno;
    return -1;
  }

  // NFS commonly rejects renameat2 flags. Moves from a public source into our
  // locked, private cleanup directory must remain atomic: link then unlink
  // could delete a foreign source that replaces the original between calls.
  const bool private_destination = std::strcmp(destination_name, "entry") == 0 ||
      std::strcmp(destination_name, "fallback") == 0 || std::strcmp(destination_name, "committed") == 0;
  if (private_destination) {
    struct stat destination_stat{};
    if (::fstatat(destination_directory_fd, destination_name, &destination_stat, AT_SYMLINK_NOFOLLOW) == 0) {
      errno = EEXIST;
      return -1;
    }
    if (errno != ENOENT)
      return -1;
    return ::renameat(source_directory_fd, source_name, destination_directory_fd, destination_name);
  }

  // Public restoration starts from a transaction-owned private name. A hard
  // link gives its public destination atomic no-replace publication.
  if (::linkat(source_directory_fd, source_name, destination_directory_fd, destination_name, 0) != 0)
    return -1;
  struct stat source_stat{}, linked_stat{};
  if (::fstatat(source_directory_fd, source_name, &source_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
      ::fstatat(destination_directory_fd, destination_name, &linked_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
      !same_file_identity(source_stat, linked_stat)) {
    errno = ESTALE;
    return -1;
  }
  return ::unlinkat(source_directory_fd, source_name, 0);
}

constexpr char kArchiveCleanupDirectoryPrefix[] = "hstream-cleanup-v2-";
constexpr char kArchiveCleanupOwnerName[] = "owner";
constexpr char kArchiveCleanupOwnerMagic[] = "hstream-cleanup-v2\n";
constexpr char kArchiveCleanupCommittedName[] = "committed";
constexpr char kArchiveCleanupCommittedStagingName[] = "committed.pending";
constexpr char kArchiveCleanupCommittedMagic[] = "hstream-cleanup-committed-v1\n";

struct ArchiveCleanupCommittedIdentity {
  uintmax_t device = 0;
  uintmax_t inode = 0;
};

bool archive_cleanup_identity_matches(
    const ArchiveCleanupCommittedIdentity& committed_identity,
    const struct stat& entry_stat) {
  return committed_identity.device == static_cast<uintmax_t>(entry_stat.st_dev) &&
      committed_identity.inode == static_cast<uintmax_t>(entry_stat.st_ino);
}

absl::Status create_archive_cleanup_committed(int cleanup_fd, const struct stat& expected_stat) {
  struct stat guard_stat{};
  if (::fstatat(cleanup_fd, "guard", &guard_stat, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(guard_stat.st_mode) ||
      !same_file_identity(guard_stat, expected_stat)) {
    return absl::FailedPreconditionError("archive cleanup guard changed before deletion commit");
  }
  const int committed_fd = ::openat(
      cleanup_fd,
      kArchiveCleanupCommittedStagingName,
      O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
      S_IRUSR | S_IWUSR);
  if (committed_fd < 0) {
    return absl::InternalError(TO_STRING("Failed to create archive cleanup commit record: " << std::strerror(errno)));
  }
  const std::string record = std::string(kArchiveCleanupCommittedMagic) +
      std::to_string(static_cast<uintmax_t>(expected_stat.st_dev)) + "\n" +
      std::to_string(static_cast<uintmax_t>(expected_stat.st_ino)) + "\n";
  size_t written = 0;
  int saved_errno = 0;
  while (written < record.size()) {
    const ssize_t result = ::write(committed_fd, record.data() + written, record.size() - written);
    if (result < 0 && errno == EINTR)
      continue;
    if (result <= 0) {
      saved_errno = result < 0 ? errno : EIO;
      break;
    }
    written += static_cast<size_t>(result);
  }
  if (saved_errno == 0 && ::fsync(committed_fd) != 0)
    saved_errno = errno;
  if (::close(committed_fd) != 0 && saved_errno == 0)
    saved_errno = errno;
  if (saved_errno != 0) {
    ::unlinkat(cleanup_fd, kArchiveCleanupCommittedStagingName, 0);
    ::fsync(cleanup_fd);
    return absl::InternalError(
        TO_STRING("Failed to persist archive cleanup commit record: " << std::strerror(saved_errno)));
  }
  if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BEFORE_CLEANUP_COMMIT_PUBLISH")) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BEFORE_CLEANUP_COMMIT_PUBLISH");
    return absl::UnavailableError("archive cleanup interruption requested before commit publication");
  }
  if (rename_archive_entry_no_replace(
          cleanup_fd, kArchiveCleanupCommittedStagingName, cleanup_fd, kArchiveCleanupCommittedName) != 0) {
    const int rename_errno = errno;
    ::unlinkat(cleanup_fd, kArchiveCleanupCommittedStagingName, 0);
    ::fsync(cleanup_fd);
    return absl::InternalError(
        TO_STRING("Failed to publish archive cleanup commit record: " << std::strerror(rename_errno)));
  }
  if (::fsync(cleanup_fd) != 0) {
    return absl::InternalError(
        TO_STRING("Failed to make archive cleanup commit publication durable: " << std::strerror(errno)));
  }
  return absl::OkStatus();
}

absl::Status discard_archive_cleanup_committed_staging(int cleanup_fd) {
  struct stat staging_stat{};
  if (::fstatat(cleanup_fd, kArchiveCleanupCommittedStagingName, &staging_stat, AT_SYMLINK_NOFOLLOW) != 0) {
    if (errno == ENOENT)
      return absl::OkStatus();
    return absl::InternalError(
        TO_STRING("Failed to inspect archive cleanup commit staging file: " << std::strerror(errno)));
  }
  if (!S_ISREG(staging_stat.st_mode)) {
    return absl::FailedPreconditionError("archive cleanup commit staging entry is not a regular file");
  }
  if (::unlinkat(cleanup_fd, kArchiveCleanupCommittedStagingName, 0) != 0 || ::fsync(cleanup_fd) != 0) {
    return absl::InternalError(
        TO_STRING("Failed to discard archive cleanup commit staging file: " << std::strerror(errno)));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::optional<ArchiveCleanupCommittedIdentity>> read_archive_cleanup_committed(int cleanup_fd) {
  const int committed_fd =
      ::openat(cleanup_fd, kArchiveCleanupCommittedName, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (committed_fd < 0) {
    if (errno == ENOENT)
      return std::optional<ArchiveCleanupCommittedIdentity>();
    return absl::InternalError(TO_STRING("Failed to open archive cleanup commit record: " << std::strerror(errno)));
  }
  struct stat committed_stat{};
  std::string record;
  int saved_errno = 0;
  if (::fstat(committed_fd, &committed_stat) != 0) {
    saved_errno = errno;
  } else if (!S_ISREG(committed_stat.st_mode) || committed_stat.st_size <= 0 || committed_stat.st_size > 1024) {
    saved_errno = EINVAL;
  } else {
    record.resize(static_cast<size_t>(committed_stat.st_size));
    size_t read_bytes = 0;
    while (read_bytes < record.size()) {
      const ssize_t result = ::read(committed_fd, record.data() + read_bytes, record.size() - read_bytes);
      if (result < 0 && errno == EINTR)
        continue;
      if (result <= 0) {
        saved_errno = result < 0 ? errno : EIO;
        break;
      }
      read_bytes += static_cast<size_t>(result);
    }
  }
  if (::close(committed_fd) != 0 && saved_errno == 0)
    saved_errno = errno;
  const std::string magic = kArchiveCleanupCommittedMagic;
  if (saved_errno != 0 || record.compare(0, magic.size(), magic) != 0) {
    return absl::FailedPreconditionError("archive cleanup commit record is invalid");
  }
  const std::string values = record.substr(magic.size());
  const size_t separator = values.find('\n');
  if (separator == std::string::npos || separator == 0 || values.back() != '\n' ||
      values.find('\n', separator + 1) != values.size() - 1) {
    return absl::FailedPreconditionError("archive cleanup commit identity is invalid");
  }
  try {
    size_t device_end = 0;
    size_t inode_end = 0;
    const std::string device = values.substr(0, separator);
    const std::string inode = values.substr(separator + 1, values.size() - separator - 2);
    const uintmax_t parsed_device = std::stoull(device, &device_end, 10);
    const uintmax_t parsed_inode = std::stoull(inode, &inode_end, 10);
    if (device_end != device.size() || inode_end != inode.size())
      throw std::invalid_argument("trailing commit identity data");
    return std::optional<ArchiveCleanupCommittedIdentity>(ArchiveCleanupCommittedIdentity{parsed_device, parsed_inode});
  } catch (const std::exception&) {
    return absl::FailedPreconditionError("archive cleanup commit identity is invalid");
  }
}

absl::Status create_archive_cleanup_owner(int cleanup_fd, int parent_fd, const std::string& target_name) {
  const int owner_fd = ::openat(
      cleanup_fd, kArchiveCleanupOwnerName, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
  if (owner_fd < 0)
    return absl::InternalError(TO_STRING("Failed to create archive cleanup owner: " << std::strerror(errno)));
  gchar* encoded_target =
      g_base64_encode(reinterpret_cast<const guchar*>(target_name.data()), static_cast<gsize>(target_name.size()));
  const std::string record = std::string(kArchiveCleanupOwnerMagic) + encoded_target;
  g_free(encoded_target);
  size_t written = 0;
  int saved_errno = 0;
  while (written < record.size()) {
    const ssize_t result = ::write(owner_fd, record.data() + written, record.size() - written);
    if (result < 0 && errno == EINTR)
      continue;
    if (result <= 0) {
      saved_errno = result < 0 ? errno : EIO;
      break;
    }
    written += static_cast<size_t>(result);
  }
  if (saved_errno == 0 && ::fsync(owner_fd) != 0)
    saved_errno = errno;
  if (::close(owner_fd) != 0 && saved_errno == 0)
    saved_errno = errno;
  if (saved_errno == 0 && ::fsync(cleanup_fd) != 0)
    saved_errno = errno;
  if (saved_errno == 0 && ::fsync(parent_fd) != 0)
    saved_errno = errno;
  if (saved_errno == 0)
    return absl::OkStatus();
  ::unlinkat(cleanup_fd, kArchiveCleanupOwnerName, 0);
  ::fsync(cleanup_fd);
  ::fsync(parent_fd);
  return absl::InternalError(TO_STRING("Failed to persist archive cleanup owner: " << std::strerror(saved_errno)));
}

absl::StatusOr<std::string> read_archive_cleanup_owner(int cleanup_fd) {
  const int owner_fd = ::openat(cleanup_fd, kArchiveCleanupOwnerName, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (owner_fd < 0)
    return absl::NotFoundError("archive cleanup owner is unavailable");
  struct stat owner_stat{};
  std::string record;
  int saved_errno = 0;
  if (::fstat(owner_fd, &owner_stat) != 0) {
    saved_errno = errno;
  } else if (!S_ISREG(owner_stat.st_mode) || owner_stat.st_size <= 0 || owner_stat.st_size > 64 * 1024) {
    saved_errno = EINVAL;
  } else {
    record.resize(static_cast<size_t>(owner_stat.st_size));
    size_t read_bytes = 0;
    while (read_bytes < record.size()) {
      const ssize_t result = ::read(owner_fd, record.data() + read_bytes, record.size() - read_bytes);
      if (result < 0 && errno == EINTR)
        continue;
      if (result <= 0) {
        saved_errno = result < 0 ? errno : EIO;
        break;
      }
      read_bytes += static_cast<size_t>(result);
    }
  }
  if (::close(owner_fd) != 0 && saved_errno == 0)
    saved_errno = errno;
  const std::string magic = kArchiveCleanupOwnerMagic;
  if (saved_errno != 0 || record.compare(0, magic.size(), magic) != 0)
    return absl::FailedPreconditionError("archive cleanup owner record is invalid");
  const std::string encoded_target = record.substr(magic.size());
  gsize decoded_size = 0;
  guchar* decoded_data = g_base64_decode(encoded_target.c_str(), &decoded_size);
  const std::string decoded_target(reinterpret_cast<const char*>(decoded_data), decoded_size);
  gchar* canonical_target = g_base64_encode(decoded_data, decoded_size);
  const bool canonical = encoded_target == canonical_target;
  g_free(canonical_target);
  g_free(decoded_data);
  if (!canonical || decoded_target.empty() || decoded_target == "." || decoded_target == ".." ||
      decoded_target.find('/') != std::string::npos || decoded_target.find('\0') != std::string::npos) {
    return absl::FailedPreconditionError("archive cleanup owner target is invalid");
  }
  return decoded_target;
}

absl::StatusOr<bool> archive_cleanup_target_has_pending_transaction(
    int parent_fd,
    const std::string& target_name,
    const struct stat& expected_stat) {
  const std::string fallback_name = target_name + ".hstream-cleanup-pin";
  struct stat fallback_stat{};
  if (::fstatat(parent_fd, fallback_name.c_str(), &fallback_stat, AT_SYMLINK_NOFOLLOW) == 0) {
    if (same_file_identity(fallback_stat, expected_stat))
      return true;
    return absl::FailedPreconditionError(
        TO_STRING("Archive cleanup fallback for \"" << target_name << "\" belongs to another file"));
  }
  if (errno != ENOENT) {
    return absl::InternalError(TO_STRING(
        "Failed to inspect archive cleanup fallback for \"" << target_name << "\": " << std::strerror(errno)));
  }

  const int scan_fd = ::dup(parent_fd);
  if (scan_fd < 0) {
    return absl::InternalError(TO_STRING("Failed to scan archive cleanup transactions: " << std::strerror(errno)));
  }
  DIR* directory = ::fdopendir(scan_fd);
  if (!directory) {
    const int saved_errno = errno;
    ::close(scan_fd);
    return absl::InternalError(
        TO_STRING("Failed to scan archive cleanup transactions: " << std::strerror(saved_errno)));
  }
  static const std::regex cleanup_name_pattern(
      R"(^\.?hstream-cleanup-v2-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
  bool pending = false;
  absl::Status scan_status = absl::OkStatus();
  int scan_errno = 0;
  while (true) {
    errno = 0;
    const dirent* entry = ::readdir(directory);
    if (!entry) {
      scan_errno = errno;
      break;
    }
    const std::string cleanup_name(entry->d_name);
    if (!std::regex_match(cleanup_name, cleanup_name_pattern))
      continue;
    const int cleanup_fd = ::openat(parent_fd, cleanup_name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (cleanup_fd < 0) {
      if (errno == ENOENT)
        continue;
      scan_status =
          absl::InternalError(TO_STRING("Failed to inspect archive cleanup transaction: " << std::strerror(errno)));
      break;
    }
    const auto owned_target_name = read_archive_cleanup_owner(cleanup_fd);
    pending = owned_target_name.ok() && *owned_target_name == target_name;
    for (const char* private_name : {"entry", "guard", "fallback"}) {
      struct stat private_stat{};
      if (::fstatat(cleanup_fd, private_name, &private_stat, AT_SYMLINK_NOFOLLOW) == 0) {
        pending |= same_file_identity(private_stat, expected_stat);
      } else if (errno != ENOENT) {
        scan_status = absl::InternalError(
            TO_STRING("Failed to inspect archive cleanup transaction entry: " << std::strerror(errno)));
        break;
      }
    }
    ::close(cleanup_fd);
    if (pending || !scan_status.ok())
      break;
  }
  if (::closedir(directory) != 0 && scan_status.ok()) {
    scan_status = absl::InternalError(TO_STRING("Failed to close archive cleanup scan: " << std::strerror(errno)));
  } else if (scan_errno != 0 && scan_status.ok()) {
    scan_status =
        absl::InternalError(TO_STRING("Failed to scan archive cleanup transactions: " << std::strerror(scan_errno)));
  }
  HM_RETURN_IF_ERROR(scan_status);
  return pending;
}

bool archive_cleanup_name_matches_fd(int cleanup_fd, int parent_fd, const std::string& cleanup_name) {
  struct stat cleanup_stat{};
  struct stat named_stat{};
  return ::fstat(cleanup_fd, &cleanup_stat) == 0 && S_ISDIR(cleanup_stat.st_mode) &&
      ::fstatat(parent_fd, cleanup_name.c_str(), &named_stat, AT_SYMLINK_NOFOLLOW) == 0 &&
      S_ISDIR(named_stat.st_mode) && same_file_identity(cleanup_stat, named_stat);
}

int remove_named_archive_cleanup_directory(int cleanup_fd, int parent_fd, const std::string& cleanup_name) {
  if (!archive_cleanup_name_matches_fd(cleanup_fd, parent_fd, cleanup_name)) {
    errno = ESTALE;
    return -1;
  }
  return ::unlinkat(parent_fd, cleanup_name.c_str(), AT_REMOVEDIR);
}

bool archive_cleanup_directory_contains_only_metadata(int cleanup_fd) {
  // Open a fresh file description so a second retirement attempt cannot inherit
  // the offset left behind by the first one and report an emptied directory.
  const int scan_fd = ::openat(cleanup_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (scan_fd < 0)
    return false;
  DIR* directory = ::fdopendir(scan_fd);
  if (!directory) {
    const int saved_errno = errno;
    ::close(scan_fd);
    errno = saved_errno;
    return false;
  }
  errno = 0;
  while (const dirent* entry = ::readdir(directory)) {
    const std::string_view name(entry->d_name);
    if (name == "." || name == ".." || name == kArchiveCleanupOwnerName || name == kArchiveCleanupCommittedName) {
      continue;
    }
    ::closedir(directory);
    errno = ENOTEMPTY;
    return false;
  }
  const int saved_errno = errno;
  if (::closedir(directory) != 0 && saved_errno == 0)
    return false;
  errno = saved_errno;
  return saved_errno == 0;
}

int retire_archive_cleanup_directory(int cleanup_fd, int parent_fd, const std::string& cleanup_name) {
  if (!archive_cleanup_name_matches_fd(cleanup_fd, parent_fd, cleanup_name)) {
    errno = ESTALE;
    return -1;
  }
  if (!archive_cleanup_directory_contains_only_metadata(cleanup_fd))
    return -1;
  if (::unlinkat(cleanup_fd, kArchiveCleanupCommittedName, 0) != 0 && errno != ENOENT)
    return -1;
  if (::fsync(cleanup_fd) != 0)
    return -1;
  if (::unlinkat(cleanup_fd, kArchiveCleanupOwnerName, 0) != 0 || ::fsync(cleanup_fd) != 0)
    return -1;
  return remove_named_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
}

absl::StatusOr<std::string> durably_publish_archive_cleanup_fallback(
    int cleanup_fd,
    const char* cleanup_entry,
    int parent_fd,
    const std::string& filename,
    const struct stat& expected_stat,
    const char* description) {
  const std::array<std::string, 2> candidates = {filename, filename + ".hstream-pin"};
  int saved_errno = EEXIST;
  for (const std::string& candidate : candidates) {
    bool published = ::linkat(cleanup_fd, cleanup_entry, parent_fd, candidate.c_str(), 0) == 0;
    if (!published) {
      saved_errno = errno;
      if (saved_errno == EEXIST) {
        struct stat existing_stat{};
        published = ::fstatat(parent_fd, candidate.c_str(), &existing_stat, AT_SYMLINK_NOFOLLOW) == 0 &&
            same_file_identity(existing_stat, expected_stat);
      }
    }
    if (!published)
      continue;
    if (::fsync(parent_fd) != 0) {
      return absl::InternalError(TO_STRING(
          "Failed to make retained " << description << " pathname durable at \"" << candidate
                                     << "\": " << std::strerror(errno)));
    }
    struct stat published_stat{};
    if (::fstatat(parent_fd, candidate.c_str(), &published_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
        !same_file_identity(published_stat, expected_stat)) {
      return absl::FailedPreconditionError(
          TO_STRING("Retained " << description << " pathname changed at \"" << candidate << "\""));
    }
    return candidate;
  }
  return absl::InternalError(
      TO_STRING("Failed to retain " << description << " pathname: " << std::strerror(saved_errno)));
}

struct DurableArchiveRemovalFallback {
  std::string name;
  bool retire_on_success = false;
};

absl::StatusOr<DurableArchiveRemovalFallback> ensure_durable_archive_removal_fallback(
    int pinned_fd,
    int parent_fd,
    const std::string& filename,
    const struct stat& expected_stat,
    const char* description) {
  const std::string fallback_name = filename + ".hstream-cleanup-pin";
  bool created = hm::link_pinned_file(pinned_fd, parent_fd, fallback_name.c_str()) == 0;
  if (!created) {
    const int link_errno = errno;
    struct stat fallback_stat{};
    if (link_errno != EEXIST || ::fstatat(parent_fd, fallback_name.c_str(), &fallback_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
        !same_file_identity(fallback_stat, expected_stat)) {
      return absl::FailedPreconditionError(TO_STRING(
          "Could not establish a public fallback for " << description << " at \"" << fallback_name
                                                       << "\": " << std::strerror(link_errno)));
    }
  }
  if (::fsync(parent_fd) != 0) {
    return absl::InternalError(TO_STRING(
        "Could not make the public fallback for " << description << " durable at \"" << fallback_name
                                                  << "\": " << std::strerror(errno)));
  }
  struct stat durable_fallback_stat{};
  if (::fstatat(parent_fd, fallback_name.c_str(), &durable_fallback_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
      !same_file_identity(durable_fallback_stat, expected_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Public fallback for " << description << " changed at \"" << fallback_name << "\""));
  }
  return DurableArchiveRemovalFallback{fallback_name, true};
}

absl::Status retire_durable_archive_removal_fallback(
    int cleanup_fd,
    int parent_fd,
    const DurableArchiveRemovalFallback& fallback,
    const struct stat& expected_stat,
    bool commit_deletion = false) {
  if (!fallback.retire_on_success)
    return absl::OkStatus();
  if (rename_archive_entry_no_replace(parent_fd, fallback.name.c_str(), cleanup_fd, "fallback") != 0) {
    const int saved_errno = errno;
    return absl::InternalError(TO_STRING(
        "Failed to quarantine redundant archive cleanup fallback \"" << fallback.name
                                                                     << "\": " << std::strerror(saved_errno)));
  }
  if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE")) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_QUARANTINE");
    return absl::UnavailableError("archive cleanup interruption requested after fallback quarantine");
  }
  struct stat quarantined_stat{};
  if (::fstatat(cleanup_fd, "fallback", &quarantined_stat, AT_SYMLINK_NOFOLLOW) != 0) {
    const int inspect_errno = errno;
    const int restore_result =
        rename_archive_entry_no_replace(cleanup_fd, "fallback", parent_fd, fallback.name.c_str());
    const int restore_errno = errno;
    if (restore_result == 0)
      ::fsync(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to inspect redundant archive cleanup fallback \""
        << fallback.name << "\": " << std::strerror(inspect_errno)
        << (restore_result == 0 ? "" : TO_STRING("; restore failed: " << std::strerror(restore_errno)))));
  }
  if (!same_file_identity(quarantined_stat, expected_stat)) {
    const auto restored = durably_publish_archive_cleanup_fallback(
        cleanup_fd, "fallback", parent_fd, fallback.name, quarantined_stat, "replaced archive cleanup fallback");
    if (restored.ok()) {
      ::unlinkat(cleanup_fd, "fallback", 0);
      ::fsync(cleanup_fd);
    }
    return absl::FailedPreconditionError(TO_STRING(
        "Redundant archive cleanup fallback was replaced at \""
        << fallback.name << "\"" << (restored.ok() ? "" : TO_STRING("; " << restored.status().message()))));
  }
  if (commit_deletion) {
    if (::fsync(cleanup_fd) != 0 || ::fsync(parent_fd) != 0) {
      return absl::InternalError(
          TO_STRING("Failed to make archive cleanup deletion durable before commit: " << std::strerror(errno)));
    }
    const absl::Status committed_status = create_archive_cleanup_committed(cleanup_fd, expected_stat);
    if (!committed_status.ok())
      return committed_status;
  }
  if (::unlinkat(cleanup_fd, "fallback", 0) != 0 || ::fsync(cleanup_fd) != 0) {
    return absl::InternalError(TO_STRING(
        "Failed to retire redundant archive cleanup fallback \"" << fallback.name << "\": " << std::strerror(errno)));
  }
  if (commit_deletion && g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_RETIREMENT")) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_FALLBACK_RETIREMENT");
    return absl::UnavailableError("archive cleanup interruption requested after fallback retirement");
  }
  return absl::OkStatus();
}

absl::Status remove_archive_entry_if_owned(
    const fs::path& path,
    const struct stat& expected_stat,
    const char* description,
    const fs::path* required_published_path = nullptr,
    const struct stat* required_published_stat = nullptr,
    const fs::path* second_required_published_path = nullptr,
    const struct stat* second_required_published_stat = nullptr,
    bool require_unchanged_snapshot = false) {
  const auto validate_required_publications = [&]() -> absl::Status {
    const std::array<std::pair<const fs::path*, const struct stat*>, 2> required = {
        std::make_pair(required_published_path, required_published_stat),
        std::make_pair(second_required_published_path, second_required_published_stat)};
    for (const auto& [required_path, required_stat] : required) {
      if (!required_path || !required_stat)
        continue;
      auto published_stat = inspect_archive_entry(*required_path, "published recovery entry");
      if (!published_stat.ok())
        return published_stat.status();
      if (!published_stat->has_value() || !same_file_identity(published_stat->value(), *required_stat)) {
        return absl::FailedPreconditionError(
            TO_STRING("Published recovery identity changed at \"" << required_path->string() << "\""));
      }
    }
    return absl::OkStatus();
  };
  const fs::path parent_path = path.parent_path().empty() ? fs::path(".") : path.parent_path();
  const std::string filename = path.filename().string();
  auto current_stat = inspect_archive_entry(path, description);
  if (!current_stat.ok())
    return current_stat.status();
  if (!current_stat->has_value()) {
    const int parent_fd = ::open(parent_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (parent_fd < 0) {
      return absl::InternalError(TO_STRING("Failed to open archive cleanup parent: " << std::strerror(errno)));
    }
    if (::flock(parent_fd, LOCK_EX) != 0) {
      const int saved_errno = errno;
      ::close(parent_fd);
      return absl::InternalError(
          TO_STRING("Failed to serialize missing archive cleanup: " << std::strerror(saved_errno)));
    }
    auto pending = archive_cleanup_target_has_pending_transaction(parent_fd, filename, expected_stat);
    auto rechecked_stat = inspect_archive_entry(path, description);
    ::close(parent_fd);
    HM_RETURN_IF_ERROR(pending.status());
    HM_RETURN_IF_ERROR(rechecked_stat.status());
    if (*pending) {
      return absl::FailedPreconditionError(
          TO_STRING("Cleanup of \"" << path.string() << "\" is still pending recovery"));
    }
    if (rechecked_stat->has_value()) {
      return absl::FailedPreconditionError(
          TO_STRING("Cleanup path reappeared while checking recovery at \"" << path.string() << "\""));
    }
    return absl::OkStatus();
  }
  const auto matches_expected = [&](const struct stat& value, const struct stat& expected) {
    return require_unchanged_snapshot ? same_file_snapshot(value, expected) : same_file_identity(value, expected);
  };
  if (!matches_expected(current_stat->value(), expected_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Refusing to remove replaced " << description << " \"" << path.string() << "\""));
  }

  int pinned_fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  struct stat pinned_stat{};
  if (pinned_fd < 0 || ::fstat(pinned_fd, &pinned_stat) != 0 || !S_ISREG(pinned_stat.st_mode) ||
      !matches_expected(pinned_stat, expected_stat)) {
    const int saved_errno = pinned_fd < 0 ? errno : ESTALE;
    if (pinned_fd >= 0)
      ::close(pinned_fd);
    return absl::FailedPreconditionError(
        TO_STRING("Failed to pin " << description << " \"" << path.string() << "\": " << std::strerror(saved_errno)));
  }
  const char* serialization_delay = g_getenv("HSTREAM_CONFIGURATOR_TEST_DELAY_BEFORE_CLEANUP_SERIALIZATION");
  if (serialization_delay && (std::strcmp(serialization_delay, "1") == 0 || path.string() == serialization_delay)) {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }

  const int parent_fd = ::open(parent_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (parent_fd < 0) {
    ::close(pinned_fd);
    return absl::InternalError(TO_STRING(
        "Failed to open parent directory for " << description << " \"" << path.string()
                                               << "\": " << std::strerror(errno)));
  }
  if (::flock(parent_fd, LOCK_EX) != 0) {
    const int saved_errno = errno;
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to serialize cleanup for " << description << " \"" << path.string()
                                           << "\": " << std::strerror(saved_errno)));
  }
  auto locked_current_stat = inspect_archive_entry(path, description);
  if (!locked_current_stat.ok()) {
    ::close(pinned_fd);
    ::close(parent_fd);
    return locked_current_stat.status();
  }
  if (!locked_current_stat->has_value()) {
    auto pending = archive_cleanup_target_has_pending_transaction(parent_fd, filename, pinned_stat);
    auto rechecked_stat = inspect_archive_entry(path, description);
    ::close(pinned_fd);
    ::close(parent_fd);
    HM_RETURN_IF_ERROR(pending.status());
    HM_RETURN_IF_ERROR(rechecked_stat.status());
    if (*pending) {
      return absl::FailedPreconditionError(
          TO_STRING("Cleanup of \"" << path.string() << "\" is still pending recovery"));
    }
    if (rechecked_stat->has_value()) {
      return absl::FailedPreconditionError(
          TO_STRING("Cleanup path reappeared while checking recovery at \"" << path.string() << "\""));
    }
    return absl::OkStatus();
  }
  if (!matches_expected(locked_current_stat->value(), pinned_stat)) {
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::FailedPreconditionError(
        TO_STRING("Refusing to remove replaced " << description << " \"" << path.string() << "\""));
  }

  std::string cleanup_name;
  for (int attempt = 0; attempt < 10; ++attempt) {
    gchar* uuid = g_uuid_string_random();
    cleanup_name = std::string(kArchiveCleanupDirectoryPrefix) + uuid;
    g_free(uuid);
    if (::mkdirat(parent_fd, cleanup_name.c_str(), S_IRWXU) == 0)
      break;
    if (errno != EEXIST) {
      const int saved_errno = errno;
      ::close(pinned_fd);
      ::close(parent_fd);
      return absl::InternalError(TO_STRING(
          "Failed to create protected cleanup directory for " << description << " \"" << path.string()
                                                              << "\": " << std::strerror(saved_errno)));
    }
    cleanup_name.clear();
  }
  if (cleanup_name.empty()) {
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::ResourceExhaustedError(TO_STRING(
        "Failed to choose protected cleanup directory for " << description << " \"" << path.string() << "\""));
  }

  const int cleanup_fd = ::openat(parent_fd, cleanup_name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
  if (cleanup_fd < 0) {
    const int saved_errno = errno;
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to open protected cleanup directory for " << description << " \"" << path.string()
                                                          << "\": " << std::strerror(saved_errno)));
  }
  if (::flock(cleanup_fd, LOCK_EX | LOCK_NB) != 0) {
    const int saved_errno = errno;
    remove_named_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING("Failed to lock protected cleanup directory: " << std::strerror(saved_errno)));
  }
  const absl::Status cleanup_owner_status = create_archive_cleanup_owner(cleanup_fd, parent_fd, filename);
  if (!cleanup_owner_status.ok()) {
    remove_named_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
    ::close(cleanup_fd);
    ::fsync(parent_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return cleanup_owner_status;
  }

  const auto durable_removal_fallback =
      ensure_durable_archive_removal_fallback(pinned_fd, parent_fd, filename, pinned_stat, description);
  if (!durable_removal_fallback.ok()) {
    retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
    ::close(cleanup_fd);
    ::fsync(parent_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return durable_removal_fallback.status();
  }

  // The durable fallback now pins the inode. An open descriptor on the name
  // being removed makes NFS create a hidden .nfs* file in the cleanup directory,
  // which prevents that directory from being retired.
  ::close(pinned_fd);
  pinned_fd = -1;

  const char* remove_source_before_quarantine =
      g_getenv("HSTREAM_CONFIGURATOR_TEST_REMOVE_SOURCE_BEFORE_ARCHIVE_QUARANTINE");
  if (remove_source_before_quarantine && path.string() == remove_source_before_quarantine) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REMOVE_SOURCE_BEFORE_ARCHIVE_QUARANTINE");
    ::unlinkat(parent_fd, filename.c_str(), 0);
  }

  if (rename_archive_entry_no_replace(parent_fd, filename.c_str(), cleanup_fd, "entry") != 0) {
    const int saved_errno = errno;
    // An absent source may leave the public fallback as the inode's only
    // remaining name. Keep it and its cleanup record for restart recovery.
    ::close(cleanup_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to quarantine " << description << " \"" << path.string() << "\": " << std::strerror(saved_errno)
                                << "; cleanup fallback retained"));
  }
  const char* quarantine_interrupt = g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
  if (quarantine_interrupt && (std::strcmp(quarantine_interrupt, "1") == 0 || path.string() == quarantine_interrupt)) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_QUARANTINE");
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::UnavailableError("archive cleanup interruption requested after quarantine");
  }

  struct stat quarantined_stat{};
  const int inspect_result = ::fstatat(cleanup_fd, "entry", &quarantined_stat, AT_SYMLINK_NOFOLLOW);
  if (inspect_result != 0 || !same_file_identity(quarantined_stat, expected_stat)) {
    const int inspect_errno = inspect_result != 0 ? errno : 0;
    absl::Status restore_status = absl::OkStatus();
    if (inspect_result == 0) {
      auto restored = durably_publish_archive_cleanup_fallback(
          cleanup_fd, "entry", parent_fd, filename, quarantined_stat, "replaced quarantined archive entry");
      restore_status = restored.status();
      if (restored.ok()) {
        if (::unlinkat(cleanup_fd, "entry", 0) != 0 || ::fsync(cleanup_fd) != 0) {
          restore_status =
              absl::InternalError(TO_STRING("Failed to retire restored quarantine entry: " << std::strerror(errno)));
        }
      }
    } else {
      const int restore_result = rename_archive_entry_no_replace(cleanup_fd, "entry", parent_fd, filename.c_str());
      const int restore_errno = errno;
      if (restore_result != 0 || ::fsync(parent_fd) != 0 || ::fsync(cleanup_fd) != 0) {
        restore_status = absl::InternalError(TO_STRING(
            "Could not restore uninspectable quarantine entry: "
            << std::strerror(restore_result != 0 ? restore_errno : errno)));
      }
    }
    if (restore_status.ok()) {
      retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
      ::fsync(parent_fd);
    }
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    if (!restore_status.ok()) {
      return absl::FailedPreconditionError(TO_STRING(
          "Quarantined a replaced " << description << " from \"" << path.string() << "\" and could not restore it: "
                                    << restore_status.message() << "; trusted fallback retained at \""
                                    << (parent_path / durable_removal_fallback->name).string() << "\""));
    }
    return absl::FailedPreconditionError(
        inspect_errno != 0
            ? TO_STRING(
                  "Failed to inspect quarantined " << description << " \"" << path.string()
                                                   << "\": " << std::strerror(inspect_errno))
            : TO_STRING("Refusing to remove replaced " << description << " \"" << path.string() << "\""));
  }

  {
    if (required_published_path && std::strcmp(description, "archive work file") == 0 &&
        g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLICATION_AND_SOURCE_DURING_QUARANTINE")) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLICATION_AND_SOURCE_DURING_QUARANTINE");
      ::unlink(required_published_path->c_str());
      const int replacement_publication_fd =
          ::open(required_published_path->c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_publication_fd >= 0) {
        constexpr char kReplacementPublication[] = "injected foreign publication during quarantine";
        const ssize_t replacement_bytes =
            ::write(replacement_publication_fd, kReplacementPublication, sizeof(kReplacementPublication) - 1);
        (void)replacement_bytes;
        ::close(replacement_publication_fd);
      }
      const int replacement_source_fd =
          ::openat(parent_fd, filename.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_source_fd >= 0) {
        constexpr char kReplacementSource[] = "injected foreign source during quarantine";
        const ssize_t replacement_bytes =
            ::write(replacement_source_fd, kReplacementSource, sizeof(kReplacementSource) - 1);
        (void)replacement_bytes;
        ::close(replacement_source_fd);
      }
    }
    const absl::Status required_status = validate_required_publications();
    if (!required_status.ok()) {
      const auto retained_path =
          durably_publish_archive_cleanup_fallback(cleanup_fd, "entry", parent_fd, filename, pinned_stat, description);
      int cleanup_result = -1;
      int cleanup_errno = 0;
      if (retained_path.ok()) {
        cleanup_result = ::unlinkat(cleanup_fd, "entry", 0);
        cleanup_errno = errno;
        if (cleanup_result == 0) {
          cleanup_result = ::fsync(cleanup_fd);
          cleanup_errno = errno;
        }
      }
      if (cleanup_result == 0) {
        cleanup_result = retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
        cleanup_errno = errno;
        if (cleanup_result == 0) {
          cleanup_result = ::fsync(parent_fd);
          cleanup_errno = errno;
        }
      }
      ::close(cleanup_fd);
      ::close(pinned_fd);
      ::close(parent_fd);
      return absl::FailedPreconditionError(TO_STRING(
          "Published recovery was replaced while quarantining "
          << description << " \"" << path.string() << "\": " << required_status.message()
          << (retained_path.ok()
                  ? TO_STRING("; retained the pinned inode at \"" << (parent_path / *retained_path).string() << "\"")
                  : TO_STRING("; " << retained_path.status().message()))
          << (!retained_path.ok()
                  ? "; cleanup fallback retained"
                  : (cleanup_result == 0
                         ? ""
                         : TO_STRING("; cleanup fallback remains: " << std::strerror(cleanup_errno))))));
    }
  }

  if (::linkat(cleanup_fd, "entry", cleanup_fd, "guard", 0) != 0) {
    const int saved_errno = errno;
    const auto restored =
        durably_publish_archive_cleanup_fallback(cleanup_fd, "entry", parent_fd, filename, pinned_stat, description);
    int cleanup_result = -1;
    if (restored.ok()) {
      cleanup_result = ::unlinkat(cleanup_fd, "entry", 0);
      if (cleanup_result == 0)
        cleanup_result = ::fsync(cleanup_fd);
    }
    if (cleanup_result == 0) {
      cleanup_result = retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
      if (cleanup_result == 0)
        cleanup_result = ::fsync(parent_fd);
    }
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to guard quarantined " << description << " \"" << path.string() << "\": " << std::strerror(saved_errno)
                                       << (restored.ok() ? "" : TO_STRING("; " << restored.status().message()))));
  }

  const char* forced_entry_unlink_failure = g_getenv("HSTREAM_CONFIGURATOR_TEST_ARCHIVE_PRIVATE_ENTRY_UNLINK_FAILURE");
  const bool fail_entry_unlink = forced_entry_unlink_failure &&
      (std::strcmp(forced_entry_unlink_failure, "1") == 0 || path.string() == forced_entry_unlink_failure);
  if (fail_entry_unlink)
    errno = EIO;
  if (fail_entry_unlink || ::unlinkat(cleanup_fd, "entry", 0) != 0) {
    const int saved_errno = errno;
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to remove quarantined " << description << " \"" << path.string()
                                        << "\": " << std::strerror(saved_errno)));
  }
  if (::fsync(cleanup_fd) != 0) {
    const int saved_errno = errno;
    ::close(cleanup_fd);
    ::close(pinned_fd);
    ::close(parent_fd);
    return absl::InternalError(TO_STRING(
        "Failed to make private cleanup guard durable for " << description << " \"" << path.string()
                                                            << "\": " << std::strerror(saved_errno)));
  }

  if ((required_published_path && required_published_stat) ||
      (second_required_published_path && second_required_published_stat)) {
    if (std::strcmp(description, "archive work file") == 0 &&
        g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_AFTER_QUARANTINE")) {
      ::unlink(required_published_path->c_str());
      const int replacement_fd =
          ::open(required_published_path->c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_fd >= 0) {
        constexpr char kReplacement[] = "injected foreign archive after quarantine";
        const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
        (void)replacement_bytes;
        ::close(replacement_fd);
      }
    }
    const absl::Status required_status = validate_required_publications();
    if (!required_status.ok()) {
      const auto retained_path =
          durably_publish_archive_cleanup_fallback(cleanup_fd, "guard", parent_fd, filename, pinned_stat, description);
      int cleanup_result = -1;
      int cleanup_errno = 0;
      if (retained_path.ok()) {
        cleanup_result = ::unlinkat(cleanup_fd, "guard", 0);
        cleanup_errno = errno;
        if (cleanup_result == 0) {
          cleanup_result = ::fsync(cleanup_fd);
          cleanup_errno = errno;
        }
      }
      if (cleanup_result == 0) {
        cleanup_result = retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name);
        cleanup_errno = errno;
        if (cleanup_result == 0) {
          cleanup_result = ::fsync(parent_fd);
          cleanup_errno = errno;
        }
      }
      ::close(cleanup_fd);
      ::close(pinned_fd);
      ::close(parent_fd);
      return absl::FailedPreconditionError(TO_STRING(
          "Published recovery was replaced after quarantining "
          << description << " \"" << path.string() << "\"; " << required_status.message()
          << (retained_path.ok()
                  ? TO_STRING("; retained the pinned inode at \"" << (parent_path / *retained_path).string() << "\"")
                  : TO_STRING("; " << retained_path.status().message()))
          << (!retained_path.ok()
                  ? "; cleanup fallback retained"
                  : (cleanup_result == 0
                         ? ""
                         : TO_STRING("; cleanup fallback remains: " << std::strerror(cleanup_errno))))));
    }
  }
  const absl::Status fallback_retirement =
      retire_durable_archive_removal_fallback(cleanup_fd, parent_fd, *durable_removal_fallback, pinned_stat, true);
  const char* forced_guard_unlink_failure = g_getenv("HSTREAM_CONFIGURATOR_TEST_ARCHIVE_PRIVATE_GUARD_UNLINK_FAILURE");
  const bool fail_guard_unlink = forced_guard_unlink_failure &&
      (std::strcmp(forced_guard_unlink_failure, "1") == 0 || path.string() == forced_guard_unlink_failure);
  if (fallback_retirement.ok() && fail_guard_unlink)
    errno = EIO;
  const int remove_guard_result =
      fallback_retirement.ok() && !fail_guard_unlink ? ::unlinkat(cleanup_fd, "guard", 0) : -1;
  const int remove_guard_errno = errno;
  const int remove_cleanup_result = fallback_retirement.ok() && remove_guard_result == 0
      ? retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name)
      : -1;
  const int remove_cleanup_errno = errno;
  const int close_cleanup_result = ::close(cleanup_fd);
  const int close_cleanup_errno = errno;
  int directory_sync_result = 0;
  int directory_sync_errno = 0;
  if (remove_guard_result == 0 && fallback_retirement.ok() && close_cleanup_result == 0 && remove_cleanup_result == 0) {
    directory_sync_result = ::fsync(parent_fd);
    directory_sync_errno = errno;
  }
  const int close_parent_result = ::close(parent_fd);
  const int close_parent_errno = errno;
  const int close_pinned_result = pinned_fd >= 0 ? ::close(pinned_fd) : 0;
  const int close_pinned_errno = errno;
  if (remove_guard_result != 0 || !fallback_retirement.ok() || close_cleanup_result != 0 ||
      remove_cleanup_result != 0 || directory_sync_result != 0 || close_parent_result != 0 ||
      close_pinned_result != 0) {
    const int saved_errno = remove_guard_result != 0
        ? remove_guard_errno
        : (!fallback_retirement.ok()
               ? 0
               : (close_cleanup_result != 0
                      ? close_cleanup_errno
                      : (remove_cleanup_result != 0
                             ? remove_cleanup_errno
                             : (directory_sync_result != 0
                                    ? directory_sync_errno
                                    : (close_parent_result != 0 ? close_parent_errno : close_pinned_errno)))));
    return absl::InternalError(TO_STRING(
        "Removed " << description << " \"" << path.string() << "\" but failed to make cleanup durable: "
                   << (fallback_retirement.ok() ? std::strerror(saved_errno) : fallback_retirement.message())));
  }
  return absl::OkStatus();
}

absl::Status create_archive_recovery_link(
    int source_fd,
    const fs::path& source,
    const struct stat& expected_source_stat,
    const fs::path& destination,
    const char* description) {
  struct stat pinned_source_stat{};
  if (source_fd < 0 || ::fstat(source_fd, &pinned_source_stat) != 0 || !S_ISREG(pinned_source_stat.st_mode) ||
      !same_file_identity(pinned_source_stat, expected_source_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Refusing to link replaced " << description << " \"" << source.string() << "\""));
  }
  if (hm::link_pinned_file(source_fd, AT_FDCWD, destination.c_str()) != 0) {
    const int saved_errno = errno;
    if (saved_errno == EEXIST)
      return absl::AlreadyExistsError(
          TO_STRING(description << " already exists at \"" << destination.string() << "\""));
    return absl::InternalError(TO_STRING(
        "Failed to publish " << description << " at \"" << destination.string()
                             << "\": " << std::strerror(saved_errno)));
  }
  auto destination_stat = inspect_archive_entry(destination, description);
  if (!destination_stat.ok())
    return destination_stat.status();
  if (!destination_stat->has_value() || !same_file_identity(destination_stat->value(), expected_source_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Published " << description << " was replaced at \"" << destination.string() << "\""));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> publish_unique_archive_reconciliation_guard(
    int source_fd,
    int parent_fd,
    const std::string& public_name,
    const std::string& cleanup_id,
    const struct stat& expected_stat) {
  const std::string guard_kind = absl::EndsWith(public_name, ".hstream-cleanup-pin") ? "fallback" : "target";
  for (int attempt = 0; attempt < 1000; ++attempt) {
    gchar* uuid = g_uuid_string_random();
    const std::string candidate = ".hstream-reconcile-" + cleanup_id + "-" + guard_kind + "-" + uuid;
    g_free(uuid);
    if (hm::link_pinned_file(source_fd, parent_fd, candidate.c_str()) != 0) {
      if (errno == EEXIST)
        continue;
      return absl::InternalError(TO_STRING("Failed to publish archive reconciliation guard: " << std::strerror(errno)));
    }
    if (::fsync(parent_fd) != 0) {
      return absl::InternalError(TO_STRING(
          "Failed to make archive reconciliation guard durable at \"" << candidate << "\": " << std::strerror(errno)));
    }
    struct stat guard_stat{};
    if (::fstatat(parent_fd, candidate.c_str(), &guard_stat, AT_SYMLINK_NOFOLLOW) == 0 &&
        same_file_identity(guard_stat, expected_stat)) {
      return candidate;
    }
  }
  return absl::ResourceExhaustedError("No unused archive reconciliation guard name remained");
}

struct ArchiveCleanupReconciliationPass {
  bool deferred = false;
  bool made_progress = false;
};

absl::StatusOr<ArchiveCleanupReconciliationPass> reconcile_scoped_archive_cleanup_directories_pass(
    const fs::path& parent_path) {
  struct ReconciledEntry {
    fs::path public_path;
    fs::path guard_path;
    fs::path required_path;
    struct stat identity{};
  };
  const auto prepare_reconciled_entry = [](ReconciledEntry* reconciled_entry) -> absl::Status {
    ReconciledEntry& entry = *reconciled_entry;
    constexpr absl::string_view kFallbackSuffix = ".hstream-cleanup-pin";
    fs::path required_path = entry.public_path;
    if (absl::EndsWith(entry.public_path.string(), kFallbackSuffix)) {
      const std::string public_string = entry.public_path.string();
      const fs::path original_path = public_string.substr(0, public_string.size() - kFallbackSuffix.size());
      bool retire_interrupted_guard = false;
      if (absl::EndsWith(original_path.string(), ".hstream-pin")) {
        const std::string original_string = original_path.string();
        const fs::path guarded_path = original_string.substr(0, original_string.size() - std::strlen(".hstream-pin"));
        auto guarded_stat = inspect_archive_entry(guarded_path, "guarded archive cleanup entry");
        if (!guarded_stat.ok())
          return guarded_stat.status();
        retire_interrupted_guard =
            guarded_stat->has_value() && same_file_identity(guarded_stat->value(), entry.identity);
        if (retire_interrupted_guard)
          required_path = guarded_path;
      }
      if (!retire_interrupted_guard) {
        auto original_stat = inspect_archive_entry(original_path, "restored archive cleanup entry");
        if (!original_stat.ok())
          return original_stat.status();
        if (!original_stat->has_value()) {
          const int guard_fd = ::open(entry.guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
          if (guard_fd < 0)
            return absl::InternalError(
                TO_STRING("Failed to open archive reconciliation guard: " << std::strerror(errno)));
          const absl::Status publish_status = create_archive_recovery_link(
              guard_fd, entry.guard_path, entry.identity, original_path, "restored archive cleanup entry");
          ::close(guard_fd);
          HM_RETURN_IF_ERROR(publish_status);
          HM_RETURN_IF_ERROR(sync_archive_and_parent(original_path, &entry.identity, "restored archive cleanup entry"));
        } else if (!same_file_identity(original_stat->value(), entry.identity)) {
          return absl::FailedPreconditionError(TO_STRING(
              "Archive cleanup restoration conflicts with \""
              << original_path.string() << "\"; trusted inode retained at \"" << entry.guard_path.string() << "\""));
        }
        required_path = original_path;
      }
      auto current_fallback = inspect_archive_entry(entry.public_path, "archive cleanup fallback");
      if (!current_fallback.ok())
        return current_fallback.status();
      if (current_fallback->has_value()) {
        if (!same_file_identity(current_fallback->value(), entry.identity)) {
          return absl::FailedPreconditionError(TO_STRING(
              "Archive cleanup fallback was replaced at \""
              << entry.public_path.string() << "\"; trusted inode retained at \"" << entry.guard_path.string()
              << "\""));
        }
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            entry.public_path, entry.identity, "reconciled archive cleanup fallback", &required_path, &entry.identity));
      }
    } else {
      auto public_stat = inspect_archive_entry(required_path, "public archive cleanup identity");
      if (!public_stat.ok())
        return public_stat.status();
      if (!public_stat->has_value() || !same_file_identity(public_stat->value(), entry.identity)) {
        return absl::FailedPreconditionError(TO_STRING(
            "Public archive cleanup identity changed at \""
            << required_path.string() << "\"; trusted inode retained at \"" << entry.guard_path.string() << "\""));
      }
    }
    entry.required_path = required_path;
    return absl::OkStatus();
  };
  const auto retire_reconciled_entry = [](const ReconciledEntry& entry) -> absl::Status {
    return remove_archive_entry_if_owned(
        entry.guard_path, entry.identity, "archive reconciliation guard", &entry.required_path, &entry.identity);
  };
  const int parent_fd = ::open(parent_path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (parent_fd < 0) {
    return absl::InternalError(TO_STRING(
        "Failed to open archive directory for scoped cleanup reconciliation \"" << parent_path.string()
                                                                                << "\": " << std::strerror(errno)));
  }
  const auto list_parent_entries = [&]() -> absl::StatusOr<std::vector<fs::path>> {
    std::error_code iterator_error;
    std::vector<fs::path> current_entries;
    for (fs::directory_iterator it(parent_path, iterator_error), end; it != end; it.increment(iterator_error)) {
      if (iterator_error) {
        return absl::InternalError(TO_STRING(
            "Failed to inspect archive cleanup directory \"" << parent_path.string()
                                                             << "\": " << iterator_error.message()));
      }
      current_entries.push_back(it->path());
    }
    std::sort(current_entries.begin(), current_entries.end());
    return current_entries;
  };
  static const std::regex cleanup_name_pattern(
      R"(^\.?hstream-cleanup-v2-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
  static const std::regex reconciliation_guard_name_pattern(
      R"(^\.hstream-reconcile-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}-(target|fallback)-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
  const auto is_cleanup_directory_name = [&](const std::string& name) {
    return std::regex_match(name, cleanup_name_pattern);
  };
  const auto is_reconciliation_guard_name = [&](const std::string& name) {
    return std::regex_match(name, reconciliation_guard_name_pattern);
  };
  auto entries_status = list_parent_entries();
  if (!entries_status.ok()) {
    ::close(parent_fd);
    return entries_status.status();
  }
  const std::vector<fs::path> entries = std::move(*entries_status);
  bool deferred_cleanup = false;
  bool made_progress = false;
  for (const fs::path& cleanup_path : entries) {
    const std::string cleanup_name = cleanup_path.filename().string();
    if (!is_cleanup_directory_name(cleanup_name))
      continue;
    const std::string cleanup_id = cleanup_name.substr(cleanup_name.size() - 36);
    const int cleanup_fd = ::openat(parent_fd, cleanup_name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (cleanup_fd < 0) {
      const int saved_errno = errno;
      if (saved_errno == ENOENT)
        continue;
      ::close(parent_fd);
      return absl::InternalError(TO_STRING(
          "Failed to open HStream cleanup directory \"" << cleanup_path.string()
                                                        << "\": " << std::strerror(saved_errno)));
    }
    if (::flock(cleanup_fd, LOCK_EX | LOCK_NB) != 0) {
      const int saved_errno = errno;
      ::close(cleanup_fd);
      if (saved_errno == EWOULDBLOCK || saved_errno == EAGAIN)
        continue;
      ::close(parent_fd);
      return absl::InternalError(TO_STRING("Failed to lock archive cleanup directory: " << std::strerror(saved_errno)));
    }
    const auto owned_target_name = read_archive_cleanup_owner(cleanup_fd);
    if (!owned_target_name.ok()) {
      ::close(cleanup_fd);
      continue;
    }
    const absl::Status staging_status = discard_archive_cleanup_committed_staging(cleanup_fd);
    if (!staging_status.ok()) {
      ::close(cleanup_fd);
      ::close(parent_fd);
      return staging_status;
    }
    const auto committed_identity = read_archive_cleanup_committed(cleanup_fd);
    if (!committed_identity.ok()) {
      ::close(cleanup_fd);
      ::close(parent_fd);
      return committed_identity.status();
    }
    const std::array<fs::path, 2> owned_public_paths = {
        parent_path / (*owned_target_name + ".hstream-cleanup-pin"), parent_path / *owned_target_name};
    const std::string reconciliation_guard_prefix = ".hstream-reconcile-" + cleanup_id + "-";
    const auto reconciliation_has_live_blocker = [&]() -> absl::StatusOr<bool> {
      auto current_entries = list_parent_entries();
      if (!current_entries.ok())
        return current_entries.status();
      for (const fs::path& candidate : *current_entries) {
        const std::string candidate_name = candidate.filename().string();
        if (candidate_name.rfind(reconciliation_guard_prefix, 0) == 0)
          return true;
        if (candidate_name == cleanup_name || !is_cleanup_directory_name(candidate_name))
          continue;
        const int candidate_fd =
            ::openat(parent_fd, candidate_name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (candidate_fd < 0) {
          if (errno == ENOENT)
            continue;
          return absl::InternalError(
              TO_STRING("Failed to inspect dependent archive cleanup transaction: " << std::strerror(errno)));
        }
        const auto candidate_owner = read_archive_cleanup_owner(candidate_fd);
        ::close(candidate_fd);
        if (candidate_owner.ok() && candidate_owner->rfind(reconciliation_guard_prefix, 0) == 0)
          return true;
      }
      return false;
    };
    const auto retire_uncommitted_cleanup_if_unblocked = [&]() -> absl::StatusOr<bool> {
      if (::flock(parent_fd, LOCK_EX) != 0) {
        return absl::InternalError(
            TO_STRING("Failed to serialize archive cleanup retirement: " << std::strerror(errno)));
      }
      auto blocked = reconciliation_has_live_blocker();
      if (!blocked.ok()) {
        ::flock(parent_fd, LOCK_UN);
        return blocked.status();
      }
      if (*blocked) {
        ::flock(parent_fd, LOCK_UN);
        return false;
      }
      if (retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name) != 0 || ::fsync(parent_fd) != 0) {
        const int saved_errno = errno;
        ::flock(parent_fd, LOCK_UN);
        return absl::InternalError(
            TO_STRING("Failed to retire archive cleanup transaction: " << std::strerror(saved_errno)));
      }
      if (::flock(parent_fd, LOCK_UN) != 0) {
        return absl::InternalError(
            TO_STRING("Failed to release archive cleanup retirement lock: " << std::strerror(errno)));
      }
      return true;
    };
    std::vector<ReconciledEntry> reconciled;
    struct PrivateEntry {
      const char* name;
      struct stat identity{};
    };
    std::vector<PrivateEntry> private_entries;
    for (const char* private_name : {"entry", "guard", "fallback"}) {
      struct stat private_stat{};
      if (::fstatat(cleanup_fd, private_name, &private_stat, AT_SYMLINK_NOFOLLOW) == 0) {
        private_entries.push_back({private_name, private_stat});
      } else if (errno != ENOENT) {
        const int saved_errno = errno;
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::InternalError(TO_STRING(
            "Failed to inspect HStream cleanup entry \"" << cleanup_path.string() << "/" << private_name
                                                         << "\": " << std::strerror(saved_errno)));
      }
    }
    const bool has_quarantined_entry =
        std::any_of(private_entries.begin(), private_entries.end(), [](const auto& entry) {
          return std::strcmp(entry.name, "entry") == 0;
        });
    const auto guard_entry = std::find_if(private_entries.begin(), private_entries.end(), [](const auto& entry) {
      return std::strcmp(entry.name, "guard") == 0;
    });
    const auto fallback_entry = std::find_if(private_entries.begin(), private_entries.end(), [](const auto& entry) {
      return std::strcmp(entry.name, "fallback") == 0;
    });
    if (committed_identity->has_value()) {
      if (has_quarantined_entry) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::FailedPreconditionError(
            TO_STRING("Committed archive cleanup still contains an entry at \"" << cleanup_path.string() << "\""));
      }
      for (const PrivateEntry& private_entry : private_entries) {
        if (!S_ISREG(private_entry.identity.st_mode) ||
            !archive_cleanup_identity_matches(committed_identity->value(), private_entry.identity)) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return absl::FailedPreconditionError(TO_STRING(
              "Committed archive cleanup identity mismatch at \"" << cleanup_path.string() << "/" << private_entry.name
                                                                  << "\""));
        }
      }
      for (const PrivateEntry& private_entry : private_entries) {
        struct stat current_stat{};
        if (::fstatat(cleanup_fd, private_entry.name, &current_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
            !same_file_identity(current_stat, private_entry.identity) ||
            ::unlinkat(cleanup_fd, private_entry.name, 0) != 0) {
          const int saved_errno = errno;
          ::close(cleanup_fd);
          ::close(parent_fd);
          return absl::InternalError(TO_STRING(
              "Failed to finish committed archive cleanup at \"" << cleanup_path.string() << "/" << private_entry.name
                                                                 << "\": " << std::strerror(saved_errno)));
        }
      }
      if (::fsync(cleanup_fd) != 0 || retire_archive_cleanup_directory(cleanup_fd, parent_fd, cleanup_name) != 0 ||
          ::fsync(parent_fd) != 0) {
        const int saved_errno = errno;
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::InternalError(TO_STRING(
            "Failed to retire committed archive cleanup transaction \"" << cleanup_path.string()
                                                                        << "\": " << std::strerror(saved_errno)));
      }
      made_progress = true;
      ::close(cleanup_fd);
      continue;
    }
    if (private_entries.empty()) {
      auto live_entries_status = list_parent_entries();
      if (!live_entries_status.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return live_entries_status.status();
      }
      for (const fs::path& candidate : *live_entries_status) {
        const std::string candidate_name = candidate.filename().string();
        if (!is_reconciliation_guard_name(candidate_name))
          continue;
        const std::string guard_prefix = ".hstream-reconcile-" + cleanup_id + "-";
        fs::path guarded_public_path;
        if (candidate_name.rfind(guard_prefix + "fallback-", 0) == 0)
          guarded_public_path = owned_public_paths[0];
        else if (candidate_name.rfind(guard_prefix + "target-", 0) == 0)
          guarded_public_path = owned_public_paths[1];
        if (guarded_public_path.empty())
          continue;
        auto candidate_stat = inspect_archive_entry(candidate, "interrupted archive reconciliation guard");
        if (!candidate_stat.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return candidate_stat.status();
        }
        if (!candidate_stat->has_value())
          continue;
        ReconciledEntry interrupted{guarded_public_path, candidate, fs::path(), candidate_stat->value()};
        const absl::Status prepare_status = prepare_reconciled_entry(&interrupted);
        if (!prepare_status.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return prepare_status;
        }
        const absl::Status retire_status = retire_reconciled_entry(interrupted);
        if (!retire_status.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return retire_status;
        }
      }
      const fs::path original_path = parent_path / *owned_target_name;
      const fs::path fallback_path = original_path.string() + ".hstream-cleanup-pin";
      auto fallback_stat = inspect_archive_entry(fallback_path, "empty archive cleanup fallback");
      if (!fallback_stat.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return fallback_stat.status();
      }
      if (fallback_stat->has_value()) {
        auto original_stat = inspect_archive_entry(original_path, "empty archive cleanup original");
        if (!original_stat.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return original_stat.status();
        }
        if (original_stat->has_value()) {
          if (!same_file_identity(original_stat->value(), fallback_stat->value())) {
            ::close(cleanup_fd);
            ::close(parent_fd);
            return absl::FailedPreconditionError(
                TO_STRING("Archive cleanup fallback conflicts with \"" << original_path.string() << "\""));
          }
        } else {
          const int fallback_fd = ::open(fallback_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
          if (fallback_fd < 0) {
            const int saved_errno = errno;
            ::close(cleanup_fd);
            ::close(parent_fd);
            return absl::InternalError(
                TO_STRING("Failed to open empty archive cleanup fallback: " << std::strerror(saved_errno)));
          }
          const absl::Status restore_status = create_archive_recovery_link(
              fallback_fd, fallback_path, fallback_stat->value(), original_path, "empty archive cleanup original");
          ::close(fallback_fd);
          if (!restore_status.ok()) {
            ::close(cleanup_fd);
            ::close(parent_fd);
            return restore_status;
          }
          const absl::Status sync_status =
              sync_archive_and_parent(original_path, &fallback_stat->value(), "empty archive cleanup original");
          if (!sync_status.ok()) {
            ::close(cleanup_fd);
            ::close(parent_fd);
            return sync_status;
          }
        }
        const absl::Status fallback_cleanup = remove_archive_entry_if_owned(
            fallback_path,
            fallback_stat->value(),
            "empty archive cleanup fallback",
            &original_path,
            &fallback_stat->value());
        if (!fallback_cleanup.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return fallback_cleanup;
        }
      }
      auto retirement = retire_uncommitted_cleanup_if_unblocked();
      if (!retirement.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return retirement.status();
      }
      if (!*retirement) {
        deferred_cleanup = true;
        ::close(cleanup_fd);
        continue;
      }
      made_progress = true;
      ::close(cleanup_fd);
      continue;
    }
    if (!has_quarantined_entry && guard_entry != private_entries.end()) {
      if (fallback_entry != private_entries.end() &&
          !same_file_identity(guard_entry->identity, fallback_entry->identity)) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::FailedPreconditionError(TO_STRING(
            "Uncommitted archive cleanup fallback does not match its trusted guard at \"" << cleanup_path.string()
                                                                                          << "\""));
      }
      bool guard_is_public = false;
      for (const fs::path& candidate : owned_public_paths) {
        auto candidate_stat = inspect_archive_entry(candidate, "uncommitted archive cleanup publication");
        if (!candidate_stat.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return candidate_stat.status();
        }
        guard_is_public = guard_is_public ||
            (candidate_stat->has_value() && same_file_identity(candidate_stat->value(), guard_entry->identity));
      }
      if (!guard_is_public && fallback_entry != private_entries.end()) {
        const std::string fallback_name = *owned_target_name + ".hstream-cleanup-pin";
        if (rename_archive_entry_no_replace(cleanup_fd, "fallback", parent_fd, fallback_name.c_str()) == 0) {
          if (::fsync(cleanup_fd) != 0 || ::fsync(parent_fd) != 0) {
            const int saved_errno = errno;
            ::close(cleanup_fd);
            ::close(parent_fd);
            return absl::InternalError(
                TO_STRING("Failed to restore uncommitted archive cleanup fallback: " << std::strerror(saved_errno)));
          }
          private_entries.erase(
              std::remove_if(
                  private_entries.begin(),
                  private_entries.end(),
                  [](const auto& entry) { return std::strcmp(entry.name, "fallback") == 0; }),
              private_entries.end());
          guard_is_public = true;
        } else if (errno != EEXIST) {
          const int saved_errno = errno;
          ::close(cleanup_fd);
          ::close(parent_fd);
          return absl::InternalError(
              TO_STRING("Failed to restore uncommitted archive cleanup fallback: " << std::strerror(saved_errno)));
        }
      }
      if (!guard_is_public) {
        const int guard_fd = ::openat(cleanup_fd, "guard", O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        struct stat pinned_guard_stat{};
        const bool guard_pinned = guard_fd >= 0 && ::fstat(guard_fd, &pinned_guard_stat) == 0 &&
            same_file_identity(pinned_guard_stat, guard_entry->identity);
        const int publish_result =
            guard_pinned ? hm::link_pinned_file(guard_fd, parent_fd, owned_target_name->c_str()) : -1;
        const int publish_errno = guard_pinned ? errno : (guard_fd < 0 ? errno : ESTALE);
        if (guard_fd >= 0)
          ::close(guard_fd);
        if (publish_result != 0 || ::fsync(parent_fd) != 0) {
          const int saved_errno = publish_result != 0 ? publish_errno : errno;
          ::close(cleanup_fd);
          ::close(parent_fd);
          return absl::InternalError(
              TO_STRING("Failed to restore uncommitted archive cleanup guard: " << std::strerror(saved_errno)));
        }
      }
    }
    for (const PrivateEntry& private_entry : private_entries) {
      fs::path public_path;
      for (const fs::path& candidate : owned_public_paths) {
        auto candidate_stat = inspect_archive_entry(candidate, "owned archive cleanup publication");
        if (!candidate_stat.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return candidate_stat.status();
        }
        if (candidate_stat->has_value() && same_file_identity(candidate_stat->value(), private_entry.identity)) {
          public_path = candidate;
          break;
        }
      }
      fs::path guard_path;
      if (!public_path.empty()) {
        const int private_fd = ::openat(cleanup_fd, private_entry.name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        struct stat pinned_stat{};
        if (private_fd < 0 || ::fstat(private_fd, &pinned_stat) != 0 ||
            !same_file_identity(pinned_stat, private_entry.identity)) {
          const int saved_errno = private_fd < 0 ? errno : ESTALE;
          if (private_fd >= 0)
            ::close(private_fd);
          ::close(cleanup_fd);
          ::close(parent_fd);
          return absl::FailedPreconditionError(TO_STRING(
              "Failed to pin HStream cleanup entry \"" << cleanup_path.string() << "/" << private_entry.name
                                                       << "\": " << std::strerror(saved_errno)));
        }
        auto guard_name = publish_unique_archive_reconciliation_guard(
            private_fd, parent_fd, public_path.filename().string(), cleanup_id, pinned_stat);
        ::close(private_fd);
        if (!guard_name.ok()) {
          ::close(cleanup_fd);
          ::close(parent_fd);
          return guard_name.status();
        }
        guard_path = parent_path / *guard_name;
      } else {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::FailedPreconditionError(TO_STRING(
            "HStream cleanup entry has no public identity at \"" << cleanup_path.string() << "/" << private_entry.name
                                                                 << "\""));
      }
      struct stat current_stat{};
      if (::fstatat(cleanup_fd, private_entry.name, &current_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
          !same_file_identity(current_stat, private_entry.identity)) {
        const int saved_errno = errno;
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::InternalError(TO_STRING(
            "Failed to retire reconciled cleanup entry \"" << cleanup_path.string() << "/" << private_entry.name
                                                           << "\": " << std::strerror(saved_errno)));
      }
      if (!guard_path.empty())
        reconciled.push_back({public_path, guard_path, fs::path(), private_entry.identity});
    }
    auto live_entries_status = list_parent_entries();
    if (!live_entries_status.ok()) {
      ::close(cleanup_fd);
      ::close(parent_fd);
      return live_entries_status.status();
    }
    for (const fs::path& candidate : *live_entries_status) {
      const std::string candidate_name = candidate.filename().string();
      if (!is_reconciliation_guard_name(candidate_name))
        continue;
      const std::string guard_prefix = ".hstream-reconcile-" + cleanup_id + "-";
      fs::path guarded_public_path;
      if (candidate_name.rfind(guard_prefix + "fallback-", 0) == 0)
        guarded_public_path = owned_public_paths[0];
      else if (candidate_name.rfind(guard_prefix + "target-", 0) == 0)
        guarded_public_path = owned_public_paths[1];
      if (guarded_public_path.empty())
        continue;
      auto candidate_stat = inspect_archive_entry(candidate, "stale archive reconciliation guard");
      if (!candidate_stat.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return candidate_stat.status();
      }
      if (!candidate_stat->has_value())
        continue;
      const auto reconciled_identity = std::find_if(reconciled.begin(), reconciled.end(), [&](const auto& entry) {
        return same_file_identity(candidate_stat->value(), entry.identity);
      });
      if (reconciled_identity == reconciled.end()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::FailedPreconditionError(TO_STRING(
            "Archive reconciliation guard identity does not match its cleanup transaction at \"" << candidate.string()
                                                                                                 << "\""));
      }
      reconciled.push_back({guarded_public_path, candidate, fs::path(), candidate_stat->value()});
    }
    for (ReconciledEntry& entry : reconciled) {
      const absl::Status prepare_status = prepare_reconciled_entry(&entry);
      if (!prepare_status.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return prepare_status;
      }
    }
    for (const PrivateEntry& private_entry : private_entries) {
      struct stat current_stat{};
      if (::fstatat(cleanup_fd, private_entry.name, &current_stat, AT_SYMLINK_NOFOLLOW) != 0 ||
          !same_file_identity(current_stat, private_entry.identity) ||
          ::unlinkat(cleanup_fd, private_entry.name, 0) != 0) {
        const int saved_errno = errno;
        ::close(cleanup_fd);
        ::close(parent_fd);
        return absl::InternalError(TO_STRING(
            "Failed to retire reconciled cleanup entry \"" << cleanup_path.string() << "/" << private_entry.name
                                                           << "\": " << std::strerror(saved_errno)));
      }
    }
    if (::fsync(cleanup_fd) != 0) {
      const int saved_errno = errno;
      ::close(cleanup_fd);
      ::close(parent_fd);
      return absl::InternalError(TO_STRING(
          "Failed to sync reconciled cleanup directory \"" << cleanup_path.string()
                                                           << "\": " << std::strerror(saved_errno)));
    }
    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLIC_DURING_CLEANUP_RECONCILIATION") && !reconciled.empty()) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_PUBLIC_DURING_CLEANUP_RECONCILIATION");
      const fs::path& public_path = reconciled.front().required_path;
      ::unlink(public_path.c_str());
      const int replacement_fd =
          ::open(public_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_fd >= 0) {
        constexpr char kReplacement[] = "foreign public cleanup identity";
        const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
        (void)replacement_bytes;
        ::close(replacement_fd);
      }
    }
    for (const ReconciledEntry& entry : reconciled) {
      const absl::Status retire_status = retire_reconciled_entry(entry);
      if (!retire_status.ok()) {
        ::close(cleanup_fd);
        ::close(parent_fd);
        return retire_status;
      }
    }
    auto retirement = retire_uncommitted_cleanup_if_unblocked();
    if (!retirement.ok()) {
      ::close(cleanup_fd);
      ::close(parent_fd);
      return retirement.status();
    }
    if (!*retirement) {
      deferred_cleanup = true;
      ::close(cleanup_fd);
      continue;
    }
    made_progress = true;
    ::close(cleanup_fd);
  }
  ::close(parent_fd);
  return ArchiveCleanupReconciliationPass{deferred_cleanup, made_progress};
}

absl::Status reconcile_scoped_archive_cleanup_directories(const fs::path& parent_path) {
  while (true) {
    auto pass = reconcile_scoped_archive_cleanup_directories_pass(parent_path);
    if (!pass.ok())
      return pass.status();
    if (!pass->deferred)
      return absl::OkStatus();
    if (!pass->made_progress) {
      return absl::FailedPreconditionError(TO_STRING(
          "Archive cleanup reconciliation made no progress while dependent transactions remained in \""
          << parent_path.string() << "\""));
    }
  }
}

absl::Status retire_archive_recovery_guards(
    const fs::path& recovery_path,
    const struct stat& recovery_stat,
    int recovery_fd,
    const fs::path& recovery_log_path,
    const struct stat* recovery_log_stat,
    int recovery_log_fd,
    const fs::path* video_guard_override = nullptr,
    const fs::path* log_guard_override = nullptr,
    bool allow_test_injection = true) {
  const fs::path default_recovery_guard_path = recovery_path.string() + ".hstream-pin";
  const fs::path default_recovery_log_guard_path = recovery_log_path.string() + ".hstream-pin";
  const fs::path& recovery_guard_path = video_guard_override ? *video_guard_override : default_recovery_guard_path;
  const fs::path& recovery_log_guard_path = log_guard_override ? *log_guard_override : default_recovery_log_guard_path;
  const auto validate_pair = [&]() -> absl::Status {
    auto visible_video = inspect_archive_entry(recovery_path, "committed archive recovery file");
    if (!visible_video.ok())
      return visible_video.status();
    if (!visible_video->has_value() || !same_file_identity(visible_video->value(), recovery_stat)) {
      return absl::FailedPreconditionError(
          TO_STRING("Committed archive recovery video was replaced at \"" << recovery_path.string() << "\""));
    }
    if (recovery_log_stat) {
      auto visible_log = inspect_archive_entry(recovery_log_path, "committed archive recovery log");
      if (!visible_log.ok())
        return visible_log.status();
      if (!visible_log->has_value() || !same_file_identity(visible_log->value(), *recovery_log_stat)) {
        return absl::FailedPreconditionError(
            TO_STRING("Committed archive recovery log was replaced at \"" << recovery_log_path.string() << "\""));
      }
    }
    return absl::OkStatus();
  };
  const auto restore_missing_guard = [&](int fd,
                                         const fs::path& source,
                                         const struct stat& expected_stat,
                                         const fs::path& guard,
                                         const char* description) -> absl::Status {
    auto current_guard = inspect_archive_entry(guard, description);
    if (!current_guard.ok())
      return current_guard.status();
    if (current_guard->has_value()) {
      return same_file_identity(current_guard->value(), expected_stat)
          ? absl::OkStatus()
          : absl::FailedPreconditionError(
                TO_STRING("Could not restore " << description << " because \"" << guard.string() << "\" is occupied"));
    }
    HM_RETURN_IF_ERROR(create_archive_recovery_link(fd, source, expected_stat, guard, description));
    return sync_parent_directory(guard);
  };

  HM_RETURN_IF_ERROR(validate_pair());
  const absl::Status video_guard_cleanup = remove_archive_entry_if_owned(
      recovery_guard_path,
      recovery_stat,
      "committed archive recovery identity guard",
      &recovery_path,
      &recovery_stat,
      recovery_log_stat ? &recovery_log_path : nullptr,
      recovery_log_stat);
  if (!video_guard_cleanup.ok()) {
    return video_guard_cleanup;
  }
  if (allow_test_injection && g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_DURING_ARCHIVE_GUARD_RETIREMENT")) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_DURING_ARCHIVE_GUARD_RETIREMENT");
    return absl::UnavailableError("archive recovery interruption requested during guard retirement");
  }
  if (allow_test_injection && recovery_log_stat &&
      g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_LOG_BETWEEN_GUARDS")) {
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_LOG_BETWEEN_GUARDS");
    ::unlink(recovery_log_path.c_str());
    const int replacement_fd =
        ::open(recovery_log_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (replacement_fd >= 0) {
      constexpr char kReplacement[] = "injected foreign archive log between guard retirements";
      const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
      (void)replacement_bytes;
      ::close(replacement_fd);
    }
  }
  const absl::Status pair_after_video_guard = validate_pair();
  if (!pair_after_video_guard.ok()) {
    const absl::Status video_guard_restored = restore_missing_guard(
        recovery_fd, recovery_path, recovery_stat, recovery_guard_path, "archive recovery identity guard");
    if (!video_guard_restored.ok())
      return video_guard_restored;
    return pair_after_video_guard;
  }
  if (recovery_log_stat) {
    const absl::Status log_guard_cleanup = remove_archive_entry_if_owned(
        recovery_log_guard_path,
        *recovery_log_stat,
        "committed archive log recovery identity guard",
        &recovery_path,
        &recovery_stat,
        &recovery_log_path,
        recovery_log_stat);
    if (!log_guard_cleanup.ok()) {
      const absl::Status restored = restore_missing_guard(
          recovery_fd, recovery_path, recovery_stat, recovery_guard_path, "archive recovery identity guard");
      return restored.ok() ? log_guard_cleanup : restored;
    }
  }
  const absl::Status committed_pair = validate_pair();
  if (!committed_pair.ok()) {
    const absl::Status video_guard_restored = restore_missing_guard(
        recovery_fd, recovery_path, recovery_stat, recovery_guard_path, "archive recovery identity guard");
    if (!video_guard_restored.ok())
      return video_guard_restored;
    if (recovery_log_stat) {
      const absl::Status log_guard_restored = restore_missing_guard(
          recovery_log_fd,
          recovery_log_path,
          *recovery_log_stat,
          recovery_log_guard_path,
          "archive log recovery identity guard");
      if (!log_guard_restored.ok())
        return log_guard_restored;
    }
    return committed_pair;
  }
  return sync_parent_directory(recovery_path);
}

std::optional<fs::path> provisional_archive_log_sidecar(
    const fs::path& output_path,
    const fs::path& recovery_name_base) {
  if (output_path.parent_path() != recovery_name_base.parent_path() ||
      output_path.extension() != recovery_name_base.extension()) {
    return std::nullopt;
  }
  const std::string filename = output_path.filename().string();
  const std::string prefix = recovery_name_base.stem().string() + ".hstream-run-";
  const std::string extension = recovery_name_base.extension().string();
  if (filename.size() <= prefix.size() + extension.size() || !absl::StartsWith(filename, prefix) ||
      !absl::EndsWith(filename, extension)) {
    return std::nullopt;
  }
  const std::string ownership = filename.substr(prefix.size(), filename.size() - prefix.size() - extension.size());
  std::smatch ownership_match;
  static const std::regex versioned_backend_and_ui_owner(
      R"(^v3-[0-9]+-([0-9]+-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12})$)");
  if (!std::regex_match(ownership, ownership_match, versioned_backend_and_ui_owner))
    return std::nullopt;
  return recovery_name_base.parent_path() /
      (recovery_name_base.stem().string() + ".hstream-run-ui-" + ownership_match[1].str() + extension + ".log");
}

absl::StatusOr<std::optional<fs::path>> preserve_archive_work_file(
    const fs::path& output_path,
    const fs::path& recovery_name_base) {
  struct stat output_stat{};
  int output_fd = ::open(output_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (output_fd < 0) {
    if (errno == ENOENT)
      return std::optional<fs::path>();
    return absl::InternalError(
        TO_STRING("Failed to inspect archive work file \"" << output_path.string() << "\": " << std::strerror(errno)));
  }
  absl::Cleanup close_output = [&output_fd]() {
    if (output_fd >= 0)
      ::close(output_fd);
  };
  struct stat named_output_stat{};
  if (::fstat(output_fd, &output_stat) != 0 || ::lstat(output_path.c_str(), &named_output_stat) != 0 ||
      !same_file_identity(output_stat, named_output_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Archive work file was replaced while being pinned: \"" << output_path.string() << "\""));
  }
  if (!S_ISREG(output_stat.st_mode) || output_stat.st_size <= 0)
    return std::optional<fs::path>();

  const fs::path resolved_output_log_path = archive_log_sidecar(output_path);
  const std::optional<fs::path> provisional_log = provisional_archive_log_sidecar(output_path, recovery_name_base);
  const auto restore_guarded_log_name = [](const fs::path& log_path) -> absl::Status {
    auto visible_log = inspect_archive_entry(log_path, "guarded archive log sidecar");
    if (!visible_log.ok())
      return visible_log.status();
    if (visible_log->has_value())
      return absl::OkStatus();
    const fs::path guard_path = log_path.string() + ".hstream-pin";
    auto guard_stat = inspect_archive_entry(guard_path, "guard-only archive log sidecar");
    if (!guard_stat.ok())
      return guard_stat.status();
    if (!guard_stat->has_value())
      return absl::OkStatus();
    if (!S_ISREG(guard_stat->value().st_mode)) {
      return absl::FailedPreconditionError(
          TO_STRING("Archive log identity guard is not a regular file: \"" << guard_path.string() << "\""));
    }
    const int guard_fd = ::open(guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat pinned_guard_stat{};
    if (guard_fd < 0 || ::fstat(guard_fd, &pinned_guard_stat) != 0 ||
        !same_file_identity(pinned_guard_stat, guard_stat->value())) {
      if (guard_fd >= 0)
        ::close(guard_fd);
      return absl::FailedPreconditionError(
          TO_STRING("Archive log identity guard changed at \"" << guard_path.string() << "\""));
    }
    const absl::Status restored = create_archive_recovery_link(
        guard_fd, guard_path, pinned_guard_stat, log_path, "restored guarded archive log sidecar");
    ::close(guard_fd);
    HM_RETURN_IF_ERROR(restored);
    return sync_archive_and_parent(log_path, &pinned_guard_stat, "restored guarded archive log sidecar");
  };
  HM_RETURN_IF_ERROR(restore_guarded_log_name(resolved_output_log_path));
  if (provisional_log.has_value())
    HM_RETURN_IF_ERROR(restore_guarded_log_name(*provisional_log));
  struct stat resolved_output_log_stat{};
  const bool has_resolved_output_log = ::lstat(resolved_output_log_path.c_str(), &resolved_output_log_stat) == 0;
  const int resolved_output_log_errno = has_resolved_output_log ? 0 : errno;
  if (!has_resolved_output_log && resolved_output_log_errno != ENOENT) {
    return absl::InternalError(TO_STRING(
        "Failed to inspect archive log sidecar \"" << resolved_output_log_path.string()
                                                   << "\": " << std::strerror(resolved_output_log_errno)));
  }

  fs::path output_log_path = resolved_output_log_path;
  struct stat output_log_stat = resolved_output_log_stat;
  bool has_output_log = has_resolved_output_log;
  int output_log_inspection_errno = resolved_output_log_errno;
  bool resolved_log_is_guarded = false;
  if (has_resolved_output_log && S_ISREG(resolved_output_log_stat.st_mode)) {
    const fs::path resolved_guard = resolved_output_log_path.string() + ".hstream-pin";
    auto resolved_guard_stat = inspect_archive_entry(resolved_guard, "resolved archive log identity guard");
    if (!resolved_guard_stat.ok())
      return resolved_guard_stat.status();
    resolved_log_is_guarded =
        resolved_guard_stat->has_value() && same_file_identity(resolved_guard_stat->value(), resolved_output_log_stat);
  }
  if (provisional_log.has_value()) {
    struct stat provisional_log_stat{};
    const bool has_provisional_log = ::lstat(provisional_log->c_str(), &provisional_log_stat) == 0;
    const int provisional_log_errno = has_provisional_log ? 0 : errno;
    if (!has_provisional_log && provisional_log_errno != ENOENT) {
      return absl::InternalError(TO_STRING(
          "Failed to inspect provisional archive log sidecar \"" << provisional_log->string()
                                                                 << "\": " << std::strerror(provisional_log_errno)));
    }
    bool provisional_log_is_guarded = false;
    if (has_provisional_log && S_ISREG(provisional_log_stat.st_mode)) {
      const fs::path provisional_guard = provisional_log->string() + ".hstream-pin";
      auto provisional_guard_stat = inspect_archive_entry(provisional_guard, "provisional archive log identity guard");
      if (!provisional_guard_stat.ok())
        return provisional_guard_stat.status();
      provisional_log_is_guarded = provisional_guard_stat->has_value() &&
          same_file_identity(provisional_guard_stat->value(), provisional_log_stat);
    }
    if (provisional_log_is_guarded && resolved_log_is_guarded &&
        !same_file_identity(provisional_log_stat, resolved_output_log_stat)) {
      return absl::FailedPreconditionError(TO_STRING(
          "Archive recovery found distinct guarded provisional and resolved logs at \""
          << provisional_log->string() << "\" and \"" << resolved_output_log_path.string() << "\""));
    }
    if (provisional_log_is_guarded && !resolved_log_is_guarded) {
      output_log_path = *provisional_log;
      output_log_stat = provisional_log_stat;
      has_output_log = true;
      output_log_inspection_errno = 0;
    } else if (!provisional_log_is_guarded && !resolved_log_is_guarded) {
      // Versioned UI jobs always protect their active log before publishing
      // its pathname.  Do not turn an arbitrary unguarded sidecar into a
      // trusted recovery log merely because it occupies a conventional name.
      has_output_log = false;
      output_log_inspection_errno = ENOENT;
    }
  }
  if (!has_output_log && output_log_inspection_errno != ENOENT) {
    return absl::InternalError(TO_STRING(
        "Failed to inspect archive log sidecar \"" << output_log_path.string()
                                                   << "\": " << std::strerror(output_log_inspection_errno)));
  }
  if (has_output_log && !S_ISREG(output_log_stat.st_mode)) {
    return absl::FailedPreconditionError(
        TO_STRING("Archive log sidecar is not a regular file: \"" << output_log_path.string() << "\""));
  }
  int output_log_fd = -1;
  if (has_output_log) {
    output_log_fd = ::open(output_log_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat pinned_output_log_stat{};
    if (output_log_fd < 0 || ::fstat(output_log_fd, &pinned_output_log_stat) != 0 ||
        !S_ISREG(pinned_output_log_stat.st_mode) || !same_file_identity(pinned_output_log_stat, output_log_stat)) {
      if (output_log_fd >= 0)
        ::close(output_log_fd);
      return absl::FailedPreconditionError(
          TO_STRING("Archive log sidecar was replaced while being pinned: \"" << output_log_path.string() << "\""));
    }
  }
  absl::Cleanup close_output_log = [&output_log_fd]() {
    if (output_log_fd >= 0)
      ::close(output_log_fd);
  };
  const fs::path output_guard_path = output_path.string() + ".hstream-pin";
  const fs::path output_log_guard_path = output_log_path.string() + ".hstream-pin";
  auto output_guard_stat = inspect_archive_entry(output_guard_path, "archive work-file identity guard");
  if (!output_guard_stat.ok())
    return output_guard_stat.status();
  if (!output_guard_stat->has_value()) {
    HM_RETURN_IF_ERROR(create_archive_recovery_link(
        output_fd, output_path, output_stat, output_guard_path, "archive work-file identity guard"));
    output_guard_stat = std::optional<struct stat>(output_stat);
  }
  if (output_guard_stat->has_value() && !same_file_identity(output_guard_stat->value(), output_stat)) {
    return absl::FailedPreconditionError(
        TO_STRING("Archive work-file identity guard was replaced: \"" << output_guard_path.string() << "\""));
  }
  absl::StatusOr<std::optional<struct stat>> output_log_guard_stat = std::optional<struct stat>();
  if (has_output_log) {
    output_log_guard_stat = inspect_archive_entry(output_log_guard_path, "archive log identity guard");
    if (!output_log_guard_stat.ok())
      return output_log_guard_stat.status();
    if (!output_log_guard_stat->has_value()) {
      HM_RETURN_IF_ERROR(create_archive_recovery_link(
          output_log_fd, output_log_path, output_log_stat, output_log_guard_path, "archive log identity guard"));
      output_log_guard_stat = std::optional<struct stat>(output_log_stat);
    }
    if (output_log_guard_stat->has_value() && !same_file_identity(output_log_guard_stat->value(), output_log_stat)) {
      return absl::FailedPreconditionError(
          TO_STRING("Archive log identity guard was replaced: \"" << output_log_guard_path.string() << "\""));
    }
  }
  if (g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_SOURCE_BEFORE_LINK")) {
    ::unlink(output_path.c_str());
    const int replacement_fd = ::open(output_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (replacement_fd >= 0) {
      constexpr char kReplacement[] = "injected foreign archive source before link";
      const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
      (void)replacement_bytes;
      ::close(replacement_fd);
    }
    g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_SOURCE_BEFORE_LINK");
  }

  const auto complete_recovery = [&](const fs::path& recovery_path, const fs::path& recovery_log_path) -> absl::Status {
    const fs::path recovery_guard_path = recovery_path.string() + ".hstream-pin";
    const fs::path recovery_log_guard_path = recovery_log_path.string() + ".hstream-pin";
    HM_RETURN_IF_ERROR(sync_archive_and_parent(recovery_path, &output_stat, "archive recovery file"));
    if (has_output_log)
      HM_RETURN_IF_ERROR(sync_archive_and_parent(recovery_log_path, &output_log_stat, "archive log recovery file"));
    else
      HM_RETURN_IF_ERROR(sync_archive_and_parent(recovery_log_path, &output_stat, "archive no-log recovery marker"));

    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY")) {
      ::unlink(recovery_path.c_str());
      const int replacement_fd =
          ::open(recovery_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_fd >= 0) {
        constexpr char kReplacement[] = "injected foreign archive recovery";
        const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
        (void)replacement_bytes;
        ::close(replacement_fd);
      }
    }
    if (!has_output_log && g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RECOVERY_MARKER")) {
      ::unlink(recovery_log_path.c_str());
      const int replacement_fd =
          ::open(recovery_log_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
      if (replacement_fd >= 0) {
        constexpr char kReplacement[] = "injected foreign archive recovery marker";
        const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
        (void)replacement_bytes;
        ::close(replacement_fd);
      }
    }

    auto published_video_stat = inspect_archive_entry(recovery_path, "published archive recovery file");
    auto published_log_stat = inspect_archive_entry(recovery_log_path, "published archive log recovery file");
    const bool published_video_is_ours = published_video_stat.ok() && published_video_stat->has_value() &&
        same_file_identity(published_video_stat->value(), output_stat);
    const struct stat& expected_published_log_stat = has_output_log ? output_log_stat : output_stat;
    const bool published_log_is_ours = published_log_stat.ok() && published_log_stat->has_value() &&
        same_file_identity(published_log_stat->value(), expected_published_log_stat);
    if (!published_video_is_ours || !published_log_is_ours) {
      if (published_video_is_ours)
        HM_RETURN_IF_ERROR(
            remove_archive_entry_if_owned(recovery_path, output_stat, "partial archive video recovery link"));
      if (published_log_is_ours) {
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_log_path,
            expected_published_log_stat,
            has_output_log ? "partial archive log recovery link" : "archive no-log recovery marker"));
      }
      if (!published_video_stat.ok())
        return published_video_stat.status();
      if (!published_log_stat.ok())
        return published_log_stat.status();
      return absl::FailedPreconditionError(TO_STRING(
          "Published archive recovery pair was replaced before source cleanup at \"" << recovery_path.string()
                                                                                     << "\""));
    }

    auto recovery_guard_stat = inspect_archive_entry(recovery_guard_path, "archive recovery identity guard");
    if (!recovery_guard_stat.ok())
      return recovery_guard_stat.status();
    if (!recovery_guard_stat->has_value()) {
      HM_RETURN_IF_ERROR(create_archive_recovery_link(
          output_fd, output_path, output_stat, recovery_guard_path, "archive recovery identity guard"));
    } else if (!same_file_identity(recovery_guard_stat->value(), output_stat)) {
      return absl::FailedPreconditionError(
          TO_STRING("Archive recovery identity guard was replaced: \"" << recovery_guard_path.string() << "\""));
    }
    if (has_output_log) {
      auto recovery_log_guard_stat =
          inspect_archive_entry(recovery_log_guard_path, "archive log recovery identity guard");
      if (!recovery_log_guard_stat.ok())
        return recovery_log_guard_stat.status();
      if (!recovery_log_guard_stat->has_value()) {
        HM_RETURN_IF_ERROR(create_archive_recovery_link(
            output_log_fd,
            output_log_path,
            output_log_stat,
            recovery_log_guard_path,
            "archive log recovery identity guard"));
      } else if (!same_file_identity(recovery_log_guard_stat->value(), output_log_stat)) {
        return absl::FailedPreconditionError(TO_STRING(
            "Archive log recovery identity guard was replaced: \"" << recovery_log_guard_path.string() << "\""));
      }
    }
    // The recovery guards are the durable transaction record once the source
    // pathnames are retired.  Persist them before crossing that boundary.
    HM_RETURN_IF_ERROR(sync_parent_directory(recovery_path));
    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_GUARD_PUBLICATION")) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_GUARD_PUBLICATION");
      return absl::UnavailableError("archive recovery interruption requested after guard publication");
    }

    // NFS keeps an unlinked pathname as a hidden .nfs* entry while a descriptor
    // still resolves through it. Reopen the durable published names before
    // retiring the source names, while retaining the same inode identities.
    auto published_video_fd = open_verified_archive_publication(recovery_path, output_stat);
    if (!published_video_fd.ok())
      return published_video_fd.status();
    absl::StatusOr<int> published_log_fd = -1;
    if (has_output_log) {
      published_log_fd = open_verified_archive_publication(recovery_log_path, output_log_stat);
      if (!published_log_fd.ok()) {
        ::close(*published_video_fd);
        return published_log_fd.status();
      }
    }
    ::close(output_fd);
    output_fd = *published_video_fd;
    if (has_output_log) {
      ::close(output_log_fd);
      output_log_fd = *published_log_fd;
    }

    const absl::Status source_cleanup =
        remove_archive_entry_if_owned(output_path, output_stat, "archive work file", &recovery_path, &output_stat);
    if (!source_cleanup.ok()) {
      // Rollback may remove the published log link. Release the descriptors
      // rebound to published names first so NFS can retire those names.
      ::close(output_fd);
      output_fd = -1;
      if (output_log_fd >= 0) {
        ::close(output_log_fd);
        output_log_fd = -1;
      }
      auto current_source = inspect_archive_entry(output_path, "archive work file after failed cleanup");
      if (!current_source.ok())
        return current_source.status();
      // Cleanup can report a durability or close failure after retiring the
      // source name. Keep the published pair and guards for restart then.
      if (!current_source->has_value() || !same_file_identity(current_source->value(), output_stat))
        return source_cleanup;
      auto current_recovery_log = inspect_archive_entry(recovery_log_path, "partial recovery sidecar after cleanup");
      if (current_recovery_log.ok() && current_recovery_log->has_value() &&
          same_file_identity(current_recovery_log->value(), expected_published_log_stat)) {
        const absl::Status sidecar_cleanup = remove_archive_entry_if_owned(
            recovery_log_path,
            expected_published_log_stat,
            has_output_log ? "partial archive log recovery link" : "archive no-log recovery marker");
        if (!sidecar_cleanup.ok())
          return sidecar_cleanup;
      }
      auto current_recovery_guard = inspect_archive_entry(recovery_guard_path, "partial recovery identity guard");
      if (current_recovery_guard.ok() && current_recovery_guard->has_value() &&
          same_file_identity(current_recovery_guard->value(), output_stat)) {
        HM_RETURN_IF_ERROR(
            remove_archive_entry_if_owned(recovery_guard_path, output_stat, "partial archive recovery identity guard"));
      }
      if (has_output_log) {
        auto current_log_guard = inspect_archive_entry(recovery_log_guard_path, "partial log recovery identity guard");
        if (current_log_guard.ok() && current_log_guard->has_value() &&
            same_file_identity(current_log_guard->value(), output_log_stat)) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_guard_path, output_log_stat, "partial archive log recovery identity guard"));
        }
      }
      return source_cleanup;
    }
    HM_RETURN_IF_ERROR(sync_parent_directory(output_path));
    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP")) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_SOURCE_CLEANUP");
      return absl::UnavailableError("archive recovery interruption requested after source cleanup");
    }
    if (has_output_log) {
      HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
          output_log_path, output_log_stat, "archive log sidecar", &recovery_log_path, &output_log_stat));
      HM_RETURN_IF_ERROR(sync_parent_directory(output_log_path));
    } else {
      HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
          recovery_log_path, output_stat, "archive no-log recovery marker", &recovery_path, &output_stat));
      HM_RETURN_IF_ERROR(sync_parent_directory(recovery_log_path));
    }
    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_LOG_CLEANUP")) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_LOG_CLEANUP");
      return absl::UnavailableError("archive recovery interruption requested after log cleanup");
    }
    // Retire the source transaction record while the recovery guards still
    // protect both identities.  The recovery video guard is then retired
    // before its log guard, so a crash never leaves a discoverable video
    // transaction without a durable log identity.
    if (output_guard_stat->has_value()) {
      HM_RETURN_IF_ERROR(retire_archive_recovery_guards(
          recovery_path,
          output_stat,
          output_fd,
          recovery_log_path,
          has_output_log ? &output_log_stat : nullptr,
          output_log_fd,
          &output_guard_path,
          has_output_log ? &output_log_guard_path : nullptr,
          false));
    }
    if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_RECOVERY_GUARD_RETIREMENT")) {
      g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_ARCHIVE_RECOVERY_GUARD_RETIREMENT");
      return absl::UnavailableError("archive recovery interruption requested between guard-pair retirements");
    }
    HM_RETURN_IF_ERROR(retire_archive_recovery_guards(
        recovery_path,
        output_stat,
        output_fd,
        recovery_log_path,
        has_output_log ? &output_log_stat : nullptr,
        output_log_fd));
    HM_RETURN_IF_ERROR(sync_parent_directory(recovery_path));
    return absl::OkStatus();
  };

  for (int suffix = 1; suffix <= 1000; ++suffix) {
    const fs::path recovery_path = archive_recovery_candidate(recovery_name_base, suffix);
    const fs::path recovery_log_path = archive_log_sidecar(recovery_path);
    const fs::path recovery_guard_path = recovery_path.string() + ".hstream-pin";
    const fs::path recovery_log_guard_path = recovery_log_path.string() + ".hstream-pin";
    auto recovery_stat = inspect_archive_entry(recovery_path, "archive recovery path");
    if (!recovery_stat.ok())
      return recovery_stat.status();
    auto recovery_log_stat = inspect_archive_entry(recovery_log_path, "archive log recovery path");
    if (!recovery_log_stat.ok())
      return recovery_log_stat.status();
    auto recovery_guard_stat = inspect_archive_entry(recovery_guard_path, "archive recovery identity guard");
    if (!recovery_guard_stat.ok())
      return recovery_guard_stat.status();
    auto recovery_log_guard_stat =
        inspect_archive_entry(recovery_log_guard_path, "archive log recovery identity guard");
    if (!recovery_log_guard_stat.ok())
      return recovery_log_guard_stat.status();
    const bool recovery_guard_is_ours =
        recovery_guard_stat->has_value() && same_file_identity(recovery_guard_stat->value(), output_stat);
    const bool recovery_log_guard_is_ours = has_output_log && recovery_log_guard_stat->has_value() &&
        same_file_identity(recovery_log_guard_stat->value(), output_log_stat);
    if ((recovery_guard_stat->has_value() && !recovery_guard_is_ours) ||
        (recovery_log_guard_stat->has_value() && !recovery_log_guard_is_ours)) {
      continue;
    }
    const auto retire_owned_candidate_guards = [&]() -> absl::Status {
      if (recovery_log_guard_is_ours) {
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_log_guard_path,
            output_log_stat,
            "superseded archive log recovery guard",
            &output_path,
            &output_stat,
            &output_log_path,
            &output_log_stat));
      }
      if (recovery_guard_is_ours) {
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_guard_path,
            output_stat,
            "superseded archive recovery guard",
            &output_path,
            &output_stat,
            has_output_log ? &output_log_path : nullptr,
            has_output_log ? &output_log_stat : nullptr));
      }
      return absl::OkStatus();
    };

    if (has_output_log) {
      const bool recovery_is_ours =
          recovery_stat->has_value() && same_file_identity(recovery_stat->value(), output_stat);
      const bool recovery_log_is_ours =
          recovery_log_stat->has_value() && same_file_identity(recovery_log_stat->value(), output_log_stat);
      const bool recovery_is_foreign = recovery_stat->has_value() && !recovery_is_ours;
      const bool recovery_log_is_foreign = recovery_log_stat->has_value() && !recovery_log_is_ours;
      if (recovery_is_foreign) {
        if (recovery_log_is_ours) {
          HM_RETURN_IF_ERROR(
              remove_archive_entry_if_owned(recovery_log_path, output_log_stat, "partial archive log recovery link"));
        }
        HM_RETURN_IF_ERROR(retire_owned_candidate_guards());
        continue;
      }
      if (recovery_log_is_foreign) {
        if (recovery_is_ours) {
          HM_RETURN_IF_ERROR(
              remove_archive_entry_if_owned(recovery_path, output_stat, "partial archive video recovery link"));
        }
        HM_RETURN_IF_ERROR(retire_owned_candidate_guards());
        continue;
      }
      if (recovery_log_is_ours && !recovery_is_ours) {
        HM_RETURN_IF_ERROR(
            remove_archive_entry_if_owned(recovery_log_path, output_log_stat, "partial archive log recovery link"));
        recovery_log_stat = std::optional<struct stat>();
      }
      if (recovery_is_ours && !recovery_log_stat->has_value()) {
        const absl::Status log_link = create_archive_recovery_link(
            output_log_fd, output_log_path, output_log_stat, recovery_log_path, "archive log sidecar");
        if (!log_link.ok()) {
          if (absl::IsAlreadyExists(log_link))
            continue;
          return log_link;
        }
      }
      if (recovery_is_ours) {
        HM_RETURN_IF_ERROR(complete_recovery(recovery_path, recovery_log_path));
        return std::optional<fs::path>(recovery_path);
      }

      const absl::Status log_link = create_archive_recovery_link(
          output_log_fd, output_log_path, output_log_stat, recovery_log_path, "archive log sidecar");
      if (!log_link.ok()) {
        if (absl::IsAlreadyExists(log_link))
          continue;
        return log_link;
      }
      const absl::Status video_link =
          create_archive_recovery_link(output_fd, output_path, output_stat, recovery_path, "archive work file");
      if (!video_link.ok()) {
        HM_RETURN_IF_ERROR(
            remove_archive_entry_if_owned(recovery_log_path, output_log_stat, "partial archive log recovery link"));
        if (absl::IsAlreadyExists(video_link))
          continue;
        return video_link;
      }
    } else {
      const bool recovery_is_ours =
          recovery_stat->has_value() && same_file_identity(recovery_stat->value(), output_stat);
      const bool recovery_log_is_marker =
          recovery_log_stat->has_value() && same_file_identity(recovery_log_stat->value(), output_stat);
      const bool recovery_is_foreign = recovery_stat->has_value() && !recovery_is_ours;
      const bool recovery_log_is_foreign = recovery_log_stat->has_value() && !recovery_log_is_marker;
      if (recovery_is_foreign) {
        if (recovery_log_is_marker) {
          HM_RETURN_IF_ERROR(
              remove_archive_entry_if_owned(recovery_log_path, output_stat, "archive no-log recovery marker"));
        }
        HM_RETURN_IF_ERROR(retire_owned_candidate_guards());
        continue;
      }
      if (recovery_log_is_foreign) {
        if (recovery_is_ours) {
          HM_RETURN_IF_ERROR(
              remove_archive_entry_if_owned(recovery_path, output_stat, "partial archive video recovery link"));
        }
        HM_RETURN_IF_ERROR(retire_owned_candidate_guards());
        continue;
      }
      if (recovery_is_ours) {
        if (!recovery_log_is_marker) {
          const absl::Status marker_link = create_archive_recovery_link(
              output_fd, output_path, output_stat, recovery_log_path, "archive no-log recovery marker");
          if (!marker_link.ok()) {
            if (absl::IsAlreadyExists(marker_link))
              continue;
            return marker_link;
          }
        }
        HM_RETURN_IF_ERROR(complete_recovery(recovery_path, recovery_log_path));
        return std::optional<fs::path>(recovery_path);
      }

      if (recovery_log_is_marker) {
        const absl::Status video_link =
            create_archive_recovery_link(output_fd, output_path, output_stat, recovery_path, "archive work file");
        if (!video_link.ok()) {
          if (absl::IsAlreadyExists(video_link))
            continue;
          return video_link;
        }
        HM_RETURN_IF_ERROR(complete_recovery(recovery_path, recovery_log_path));
        return std::optional<fs::path>(recovery_path);
      }

      const absl::Status marker_link = create_archive_recovery_link(
          output_fd, output_path, output_stat, recovery_log_path, "archive no-log recovery marker");
      if (!marker_link.ok()) {
        if (absl::IsAlreadyExists(marker_link))
          continue;
        return marker_link;
      }
      const absl::Status video_link =
          create_archive_recovery_link(output_fd, output_path, output_stat, recovery_path, "archive work file");
      if (!video_link.ok()) {
        HM_RETURN_IF_ERROR(
            remove_archive_entry_if_owned(recovery_log_path, output_stat, "archive no-log recovery marker"));
        if (absl::IsAlreadyExists(video_link))
          continue;
        return video_link;
      }
    }

    HM_RETURN_IF_ERROR(complete_recovery(recovery_path, recovery_log_path));
    return std::optional<fs::path>(recovery_path);
  }
  return absl::ResourceExhaustedError(
      TO_STRING("No recovery filename is available for existing archive \"" << output_path.string() << "\""));
}

} // namespace

absl::Status configurator_internal::remove_archive_entry_if_owned_for_test(
    const fs::path& path,
    uintmax_t expected_device,
    uintmax_t expected_inode) {
  auto current_stat = inspect_archive_entry(path, "test archive entry");
  if (!current_stat.ok())
    return current_stat.status();
  if (!current_stat->has_value())
    return absl::OkStatus();
  if (static_cast<uintmax_t>(current_stat->value().st_dev) != expected_device ||
      static_cast<uintmax_t>(current_stat->value().st_ino) != expected_inode) {
    return absl::FailedPreconditionError("test archive entry identity changed");
  }
  return remove_archive_entry_if_owned(path, current_stat->value(), "test archive entry");
}

absl::StatusOr<std::optional<fs::path>> configurator_internal::preserve_existing_archive_work_file(
    const fs::path& output_path) {
  return preserve_archive_work_file(output_path, output_path);
}

absl::StatusOr<fs::path> configurator_internal::reserve_unique_archive_work_file(
    const fs::path& configured_path,
    const std::string& run_id,
    bool managed) {
  static const std::regex safe_run_id(R"(^[A-Za-z0-9_-]{1,128}$)");
  if (!std::regex_match(run_id, safe_run_id))
    return absl::InvalidArgumentError("HSTREAM_ARCHIVE_RUN_ID contains unsafe characters");
  const fs::path run_path = configured_path.parent_path() /
      (configured_path.stem().string() + (managed ? ".hstream-managed-" : ".hstream-run-") + run_id +
       configured_path.extension().string());
  const int reservation_fd = ::open(run_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
  if (reservation_fd < 0) {
    const int saved_errno = errno;
    if (saved_errno == EEXIST) {
      return absl::AlreadyExistsError(TO_STRING(
          "Unique archive work path already exists; refusing to share or overwrite \"" << run_path.string() << "\""));
    }
    return absl::InternalError(TO_STRING(
        "Failed to reserve unique archive work path \"" << run_path.string() << "\": " << std::strerror(saved_errno)));
  }
  if (::close(reservation_fd) != 0) {
    const int saved_errno = errno;
    ::unlink(run_path.c_str());
    return absl::InternalError(TO_STRING(
        "Failed to close unique archive work reservation \"" << run_path.string()
                                                             << "\": " << std::strerror(saved_errno)));
  }
  return run_path;
}

fs::path configurator_internal::archive_work_owner_lock_path(const fs::path& work_path) {
  fs::path lock_path = work_path;
  lock_path += ".hstream-owner-lock";
  return lock_path;
}

absl::StatusOr<int> configurator_internal::acquire_archive_work_owner_lock(const fs::path& work_path) {
  const fs::path lock_path = archive_work_owner_lock_path(work_path);
  const int lock_fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
  if (lock_fd < 0) {
    return absl::InternalError(TO_STRING(
        "Failed to open archive work ownership lock \"" << lock_path.string() << "\": " << std::strerror(errno)));
  }
  if (::flock(lock_fd, LOCK_SH | LOCK_NB) != 0) {
    const int saved_errno = errno;
    ::close(lock_fd);
    return absl::InternalError(TO_STRING(
        "Failed to claim archive work ownership lock \"" << lock_path.string()
                                                         << "\": " << std::strerror(saved_errno)));
  }
  return lock_fd;
}

absl::StatusOr<int> configurator_internal::acquire_archive_output_lock(const fs::path& configured_path) {
  fs::path lock_path = configured_path;
  lock_path += ".hstream-lock";
  const int lock_fd = ::open(lock_path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, S_IRUSR | S_IWUSR);
  if (lock_fd < 0) {
    return absl::InternalError(
        TO_STRING("Failed to open archive ownership lock \"" << lock_path.string() << "\": " << std::strerror(errno)));
  }
  if (::flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
    const int saved_errno = errno;
    ::close(lock_fd);
    if (saved_errno == EWOULDBLOCK || saved_errno == EAGAIN) {
      return absl::AlreadyExistsError(
          TO_STRING("Another HStream process owns archive output \"" << configured_path.string() << "\""));
    }
    return absl::InternalError(TO_STRING(
        "Failed to lock archive output \"" << configured_path.string() << "\": " << std::strerror(saved_errno)));
  }
  return lock_fd;
}

absl::Status configurator_internal::claim_unique_archive_output_path(
    std::map<std::string, std::string>& claimed_paths,
    const fs::path& configured_path,
    const std::string& sink_name) {
  const std::string normalized_path = configured_path.lexically_normal().string();
  const auto [existing, inserted] = claimed_paths.emplace(normalized_path, sink_name);
  if (!inserted) {
    return absl::InvalidArgumentError(TO_STRING(
        "Enabled encode sinks \"" << existing->second << "\" and \"" << sink_name
                                  << "\" resolve to the same archive output \"" << normalized_path
                                  << "\"; concurrent writers are forbidden"));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::vector<fs::path>> configurator_internal::recover_stale_archive_work_files(
    const fs::path& configured_path) {
  std::vector<fs::path> recovered;
  const std::string prefix = configured_path.stem().string() + ".hstream-run-";
  const std::string extension = configured_path.extension().string();
  HM_RETURN_IF_ERROR(reconcile_scoped_archive_cleanup_directories(configured_path.parent_path()));
  std::vector<fs::path> directory_entries;
  std::error_code iterator_error;
  for (fs::directory_iterator it(configured_path.parent_path(), iterator_error), end; it != end;
       it.increment(iterator_error)) {
    if (iterator_error) {
      return absl::InternalError(TO_STRING(
          "Failed to inspect archive work directory \"" << configured_path.parent_path().string()
                                                        << "\": " << iterator_error.message()));
    }
    directory_entries.push_back(it->path());
  }

  // Recovery guards normally remain authoritative until the older source
  // guards are retired.  If a process stops after retiring the recovery
  // guards and the visible recovery name is then lost, restore the absent
  // .hstream-run-* source name from its still-durable guard so the normal
  // stale-source pass below can preserve it again.
  const std::string source_video_guard_suffix = extension + ".hstream-pin";
  for (const fs::path& source_guard_path : directory_entries) {
    const std::string guard_name = source_guard_path.filename().string();
    if (!absl::StartsWith(guard_name, prefix) || !absl::EndsWith(guard_name, source_video_guard_suffix))
      continue;
    const std::string guard_string = source_guard_path.string();
    const fs::path source_path = guard_string.substr(0, guard_string.size() - std::strlen(".hstream-pin"));
    auto source_stat = inspect_archive_entry(source_path, "guarded interrupted archive source");
    auto source_guard_stat = inspect_archive_entry(source_guard_path, "orphan interrupted source video guard");
    if (!source_stat.ok())
      return source_stat.status();
    if (!source_guard_stat.ok())
      return source_guard_stat.status();
    if (source_stat->has_value() || !source_guard_stat->has_value() || !S_ISREG(source_guard_stat->value().st_mode) ||
        source_guard_stat->value().st_size <= 0) {
      continue;
    }

    bool matching_recovery_transaction_exists = false;
    for (const fs::path& entry : directory_entries) {
      fs::path possible_recovery = entry;
      const std::string entry_string = entry.string();
      if (absl::EndsWith(entry_string, ".hstream-pin")) {
        possible_recovery = entry_string.substr(0, entry_string.size() - std::strlen(".hstream-pin"));
      }
      if (!is_archive_recovery_path(possible_recovery, configured_path))
        continue;
      auto possible_recovery_stat = inspect_archive_entry(entry, "guarded interrupted recovery transaction");
      if (!possible_recovery_stat.ok())
        return possible_recovery_stat.status();
      if (possible_recovery_stat->has_value() &&
          same_file_identity(possible_recovery_stat->value(), source_guard_stat->value())) {
        matching_recovery_transaction_exists = true;
        break;
      }
    }
    if (matching_recovery_transaction_exists)
      continue;

    const int source_guard_fd = ::open(source_guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat pinned_source_guard_stat{};
    if (source_guard_fd < 0 || ::fstat(source_guard_fd, &pinned_source_guard_stat) != 0 ||
        !same_file_identity(pinned_source_guard_stat, source_guard_stat->value())) {
      if (source_guard_fd >= 0)
        ::close(source_guard_fd);
      return absl::FailedPreconditionError(
          TO_STRING("Interrupted source video guard changed at \"" << source_guard_path.string() << "\""));
    }
    const absl::Status source_link = create_archive_recovery_link(
        source_guard_fd,
        source_guard_path,
        pinned_source_guard_stat,
        source_path,
        "restored interrupted archive source");
    ::close(source_guard_fd);
    HM_RETURN_IF_ERROR(source_link);
    HM_RETURN_IF_ERROR(
        sync_archive_and_parent(source_path, &pinned_source_guard_stat, "restored interrupted archive source"));

    std::vector<fs::path> possible_log_guards{source_path.string() + ".log.hstream-pin"};
    const std::optional<fs::path> provisional_log = provisional_archive_log_sidecar(source_path, configured_path);
    if (provisional_log.has_value()) {
      const fs::path provisional_guard = provisional_log->string() + ".hstream-pin";
      if (provisional_guard != possible_log_guards.front())
        possible_log_guards.push_back(provisional_guard);
    }
    std::optional<struct stat> restored_log_stat;
    for (const fs::path& log_guard_path : possible_log_guards) {
      auto log_guard_stat = inspect_archive_entry(log_guard_path, "orphan interrupted source log guard");
      if (!log_guard_stat.ok())
        return log_guard_stat.status();
      if (!log_guard_stat->has_value())
        continue;
      if (!S_ISREG(log_guard_stat->value().st_mode)) {
        return absl::FailedPreconditionError(
            TO_STRING("Interrupted source log guard is not a regular file: \"" << log_guard_path.string() << "\""));
      }
      if (restored_log_stat.has_value() && !same_file_identity(restored_log_stat.value(), log_guard_stat->value())) {
        return absl::FailedPreconditionError(
            TO_STRING("Interrupted archive source has distinct log guards at \"" << source_path.string() << "\""));
      }
      restored_log_stat = log_guard_stat->value();
      const std::string log_guard_string = log_guard_path.string();
      const fs::path log_path = log_guard_string.substr(0, log_guard_string.size() - std::strlen(".hstream-pin"));
      auto visible_log = inspect_archive_entry(log_path, "restored interrupted source log");
      if (!visible_log.ok())
        return visible_log.status();
      if (visible_log->has_value()) {
        if (!same_file_identity(visible_log->value(), log_guard_stat->value())) {
          return absl::FailedPreconditionError(
              TO_STRING("Interrupted source log path is occupied at \"" << log_path.string() << "\""));
        }
        continue;
      }
      const int log_guard_fd = ::open(log_guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      struct stat pinned_log_guard_stat{};
      if (log_guard_fd < 0 || ::fstat(log_guard_fd, &pinned_log_guard_stat) != 0 ||
          !same_file_identity(pinned_log_guard_stat, log_guard_stat->value())) {
        if (log_guard_fd >= 0)
          ::close(log_guard_fd);
        return absl::FailedPreconditionError(
            TO_STRING("Interrupted source log guard changed at \"" << log_guard_path.string() << "\""));
      }
      const absl::Status log_link = create_archive_recovery_link(
          log_guard_fd, log_guard_path, pinned_log_guard_stat, log_path, "restored interrupted archive source log");
      ::close(log_guard_fd);
      HM_RETURN_IF_ERROR(log_link);
      HM_RETURN_IF_ERROR(
          sync_archive_and_parent(log_path, &pinned_log_guard_stat, "restored interrupted archive source log"));
    }
  }

  // Once a source pathname is retired, matching recovery guards are the
  // transaction record.  Discover a transaction from either its visible
  // video or its video guard: a crash or later pathname replacement can leave
  // the guard as the only surviving trusted name.
  std::set<fs::path> recovery_path_set;
  for (const fs::path& entry : directory_entries) {
    if (is_archive_recovery_path(entry, configured_path)) {
      recovery_path_set.insert(entry);
      continue;
    }
    constexpr absl::string_view kGuardSuffix = ".hstream-pin";
    const std::string entry_string = entry.string();
    if (!absl::EndsWith(entry_string, kGuardSuffix))
      continue;
    const fs::path guarded_path = entry_string.substr(0, entry_string.size() - kGuardSuffix.size());
    if (is_archive_recovery_path(guarded_path, configured_path))
      recovery_path_set.insert(guarded_path);
  }
  std::vector<fs::path> recovery_paths(recovery_path_set.begin(), recovery_path_set.end());
  const std::string recovery_stem_prefix = configured_path.stem().string() + "-finalization-failed";
  std::sort(recovery_paths.begin(), recovery_paths.end(), [&](const fs::path& left, const fs::path& right) {
    const auto recovery_index = [&](const fs::path& path) {
      const std::string suffix = path.stem().string().substr(recovery_stem_prefix.size());
      return suffix.empty() ? uint64_t{0} : std::strtoull(suffix.c_str() + 1, nullptr, 10) + 1;
    };
    return recovery_index(left) < recovery_index(right);
  });

  // Never infer ownership from an unguarded visible recovery pair, and use
  // the guards to rescue a pair whose visible names were replaced while the
  // previous process was committing it.
  for (const fs::path& recovery_path : recovery_paths) {
    const fs::path recovery_log_path = archive_log_sidecar(recovery_path);
    const fs::path recovery_guard_path = recovery_path.string() + ".hstream-pin";
    const fs::path recovery_log_guard_path = recovery_log_path.string() + ".hstream-pin";
    auto recovery_guard_stat = inspect_archive_entry(recovery_guard_path, "interrupted archive recovery guard");
    if (!recovery_guard_stat.ok())
      return recovery_guard_stat.status();
    auto recovery_log_guard_stat =
        inspect_archive_entry(recovery_log_guard_path, "interrupted archive log recovery guard");
    if (!recovery_log_guard_stat.ok())
      return recovery_log_guard_stat.status();
    if (recovery_guard_stat->has_value()) {
      auto visible_recovery_video = inspect_archive_entry(recovery_path, "interrupted archive recovery video");
      if (!visible_recovery_video.ok())
        return visible_recovery_video.status();
      for (const fs::path& possible_source_guard : directory_entries) {
        const std::string source_guard_name = possible_source_guard.filename().string();
        if (!absl::StartsWith(source_guard_name, prefix) ||
            !absl::EndsWith(source_guard_name, source_video_guard_suffix)) {
          continue;
        }
        auto source_guard_stat = inspect_archive_entry(possible_source_guard, "surviving source video guard");
        if (!source_guard_stat.ok())
          return source_guard_stat.status();
        if (!source_guard_stat->has_value())
          continue;
        bool source_log_guard_exists = false;
        bool source_log_matches_recovery = false;
        if (recovery_log_guard_stat->has_value()) {
          const std::string source_guard_string = possible_source_guard.string();
          const fs::path source_path =
              source_guard_string.substr(0, source_guard_string.size() - std::strlen(".hstream-pin"));
          std::vector<fs::path> possible_log_guards{source_path.string() + ".log.hstream-pin"};
          const std::optional<fs::path> provisional_log = provisional_archive_log_sidecar(source_path, configured_path);
          if (provisional_log.has_value()) {
            const fs::path provisional_guard = provisional_log->string() + ".hstream-pin";
            if (provisional_guard != possible_log_guards.front())
              possible_log_guards.push_back(provisional_guard);
          }
          for (const fs::path& possible_log_guard : possible_log_guards) {
            auto source_log_guard_stat = inspect_archive_entry(possible_log_guard, "surviving source log guard");
            if (!source_log_guard_stat.ok())
              return source_log_guard_stat.status();
            if (source_log_guard_stat->has_value()) {
              source_log_guard_exists = true;
              if (same_file_identity(source_log_guard_stat->value(), recovery_log_guard_stat->value())) {
                source_log_matches_recovery = true;
                break;
              }
            }
          }
        }
        const bool source_video_matches_guard =
            same_file_identity(source_guard_stat->value(), recovery_guard_stat->value());
        const bool source_video_matches_visible = visible_recovery_video->has_value() &&
            same_file_identity(source_guard_stat->value(), visible_recovery_video->value());
        if ((source_video_matches_visible || source_log_matches_recovery) && !source_video_matches_guard) {
          return absl::FailedPreconditionError(TO_STRING(
              "Archive recovery video guard conflicts with the surviving source transaction at \""
              << recovery_guard_path.string() << "\""));
        }
        if (source_video_matches_guard && recovery_log_guard_stat->has_value() &&
            (!source_log_guard_exists || !source_log_matches_recovery)) {
          return absl::FailedPreconditionError(TO_STRING(
              "Archive recovery log guard conflicts with the surviving source transaction at \""
              << recovery_log_guard_path.string() << "\""));
        }
      }
    }
    if (!recovery_guard_stat->has_value() || !recovery_log_guard_stat->has_value()) {
      // A process can stop while retiring either guard pair.  Recreate every
      // missing recovery identity from the still-durable source pair before
      // validating the visible recovery names below.  In particular, do not
      // interpret a surviving video guard as a no-log transaction merely
      // because its log guard was the last unlink persisted before a crash.
      auto visible_video = inspect_archive_entry(recovery_path, "unguarded interrupted archive recovery file");
      auto visible_log = inspect_archive_entry(recovery_log_path, "unguarded interrupted archive recovery log");
      if (!visible_video.ok())
        return visible_video.status();
      if (!visible_log.ok())
        return visible_log.status();

      const std::string source_video_guard_suffix = extension + ".hstream-pin";
      for (const fs::path& possible_source_guard : directory_entries) {
        const std::string guard_name = possible_source_guard.filename().string();
        if (!absl::StartsWith(guard_name, prefix) || !absl::EndsWith(guard_name, source_video_guard_suffix))
          continue;
        auto source_guard_stat = inspect_archive_entry(possible_source_guard, "interrupted source video guard");
        if (!source_guard_stat.ok())
          return source_guard_stat.status();
        if (!source_guard_stat->has_value() || !S_ISREG(source_guard_stat->value().st_mode) ||
            source_guard_stat->value().st_size <= 0) {
          continue;
        }
        if (recovery_guard_stat->has_value() &&
            !same_file_identity(recovery_guard_stat->value(), source_guard_stat->value())) {
          continue;
        }

        const std::string source_guard_string = possible_source_guard.string();
        const fs::path source_path =
            source_guard_string.substr(0, source_guard_string.size() - std::strlen(".hstream-pin"));
        std::vector<fs::path> possible_log_guards{source_path.string() + ".log.hstream-pin"};
        const std::optional<fs::path> provisional_log = provisional_archive_log_sidecar(source_path, configured_path);
        if (provisional_log.has_value()) {
          const fs::path provisional_guard = provisional_log->string() + ".hstream-pin";
          if (provisional_guard != possible_log_guards.front())
            possible_log_guards.push_back(provisional_guard);
        }

        std::optional<fs::path> source_log_guard_path;
        std::optional<struct stat> source_log_guard_stat;
        for (const fs::path& possible_log_guard : possible_log_guards) {
          auto possible_log_stat = inspect_archive_entry(possible_log_guard, "interrupted source log guard");
          if (!possible_log_stat.ok())
            return possible_log_stat.status();
          if (!possible_log_stat->has_value())
            continue;
          if (!S_ISREG(possible_log_stat->value().st_mode)) {
            return absl::FailedPreconditionError(TO_STRING(
                "Interrupted source log guard is not a regular file: \"" << possible_log_guard.string() << "\""));
          }
          if (source_log_guard_stat.has_value() &&
              !same_file_identity(source_log_guard_stat.value(), possible_log_stat->value())) {
            return absl::FailedPreconditionError(TO_STRING(
                "Interrupted archive recovery has distinct source log guards for \"" << source_path.string() << "\""));
          }
          if (!source_log_guard_stat.has_value()) {
            source_log_guard_path = possible_log_guard;
            source_log_guard_stat = possible_log_stat->value();
          }
        }
        const bool visible_video_matches =
            visible_video->has_value() && same_file_identity(source_guard_stat->value(), visible_video->value());
        const bool visible_log_matches = source_log_guard_stat.has_value() && visible_log->has_value() &&
            same_file_identity(source_log_guard_stat.value(), visible_log->value());
        const bool recovery_video_matches = recovery_guard_stat->has_value() &&
            same_file_identity(recovery_guard_stat->value(), source_guard_stat->value());
        if (!visible_video_matches && !visible_log_matches && !recovery_video_matches) {
          continue;
        }
        if (recovery_log_guard_stat->has_value() &&
            (!source_log_guard_stat.has_value() ||
             !same_file_identity(recovery_log_guard_stat->value(), source_log_guard_stat.value()))) {
          return absl::FailedPreconditionError(TO_STRING(
              "Interrupted archive recovery has mismatched recovery and source log guards at \""
              << recovery_log_guard_path.string() << "\""));
        }

        int source_log_guard_fd = -1;
        if (source_log_guard_path.has_value() && !recovery_log_guard_stat->has_value()) {
          source_log_guard_fd = ::open(source_log_guard_path->c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
          struct stat pinned_source_log_guard_stat{};
          if (source_log_guard_fd < 0 || ::fstat(source_log_guard_fd, &pinned_source_log_guard_stat) != 0 ||
              !same_file_identity(pinned_source_log_guard_stat, source_log_guard_stat.value())) {
            if (source_log_guard_fd >= 0)
              ::close(source_log_guard_fd);
            return absl::FailedPreconditionError(
                TO_STRING("Interrupted source log guard changed at \"" << source_log_guard_path->string() << "\""));
          }
          const absl::Status log_guard_link = create_archive_recovery_link(
              source_log_guard_fd,
              *source_log_guard_path,
              source_log_guard_stat.value(),
              recovery_log_guard_path,
              "restored archive log recovery guard");
          ::close(source_log_guard_fd);
          HM_RETURN_IF_ERROR(log_guard_link);
          recovery_log_guard_stat = source_log_guard_stat;
        }

        if (!recovery_guard_stat->has_value()) {
          const int source_guard_fd =
              ::open(possible_source_guard.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
          struct stat pinned_source_guard_stat{};
          if (source_guard_fd < 0 || ::fstat(source_guard_fd, &pinned_source_guard_stat) != 0 ||
              !same_file_identity(pinned_source_guard_stat, source_guard_stat->value())) {
            if (source_guard_fd >= 0)
              ::close(source_guard_fd);
            return absl::FailedPreconditionError(
                TO_STRING("Interrupted source video guard changed at \"" << possible_source_guard.string() << "\""));
          }
          const absl::Status video_guard_link = create_archive_recovery_link(
              source_guard_fd,
              possible_source_guard,
              source_guard_stat->value(),
              recovery_guard_path,
              "restored archive recovery guard");
          ::close(source_guard_fd);
          HM_RETURN_IF_ERROR(video_guard_link);
          recovery_guard_stat = source_guard_stat;
        }
        HM_RETURN_IF_ERROR(sync_parent_directory(recovery_path));
        break;
      }
    }
    if (!recovery_guard_stat->has_value() && recovery_log_guard_stat->has_value() &&
        S_ISREG(recovery_log_guard_stat->value().st_mode)) {
      // The video guard is retired first.  A lone log guard therefore records
      // a committed visible pair whose final guard cleanup was interrupted.
      // It can also be the superseded half of a rescue transaction; in that
      // case, prefer the other fully guarded pair and retire only this guard.
      const struct stat retired_log_stat = recovery_log_guard_stat->value();
      bool superseded_by_guarded_pair = false;
      for (const fs::path& other_path : recovery_paths) {
        if (other_path == recovery_path)
          continue;
        const fs::path other_log_path = archive_log_sidecar(other_path);
        const fs::path other_guard_path = other_path.string() + ".hstream-pin";
        const fs::path other_log_guard_path = other_log_path.string() + ".hstream-pin";
        auto other_video = inspect_archive_entry(other_path, "completed guarded recovery video");
        auto other_video_guard = inspect_archive_entry(other_guard_path, "completed recovery video guard");
        auto other_log = inspect_archive_entry(other_log_path, "completed guarded recovery log");
        auto other_log_guard = inspect_archive_entry(other_log_guard_path, "completed recovery log guard");
        if (!other_video.ok())
          return other_video.status();
        if (!other_video_guard.ok())
          return other_video_guard.status();
        if (!other_log.ok())
          return other_log.status();
        if (!other_log_guard.ok())
          return other_log_guard.status();
        if (!other_video->has_value() || !other_video_guard->has_value() ||
            !same_file_identity(other_video->value(), other_video_guard->value()) || !other_log->has_value() ||
            !other_log_guard->has_value() || !same_file_identity(other_log->value(), retired_log_stat) ||
            !same_file_identity(other_log_guard->value(), retired_log_stat)) {
          continue;
        }
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_log_guard_path,
            retired_log_stat,
            "superseded retired archive log guard",
            &other_path,
            &other_video_guard->value(),
            &other_log_path,
            &retired_log_stat));
        superseded_by_guarded_pair = true;
        break;
      }
      if (superseded_by_guarded_pair)
        continue;

      auto visible_log = inspect_archive_entry(recovery_log_path, "committed recovery log after guard retirement");
      if (!visible_log.ok())
        return visible_log.status();
      if (visible_log->has_value() && same_file_identity(visible_log->value(), retired_log_stat)) {
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_log_guard_path,
            retired_log_stat,
            "retired archive log recovery guard",
            &recovery_log_path,
            &retired_log_stat));
        // Removing the video guard is the transaction's commit point.  This
        // remaining log guard is cleanup-only: it must never authenticate or
        // report whatever inode currently occupies the visible video name.
        continue;
      }
    }
    if (!recovery_guard_stat->has_value() || !S_ISREG(recovery_guard_stat->value().st_mode) ||
        recovery_guard_stat->value().st_size <= 0) {
      continue;
    }
    const struct stat trusted_video_stat = recovery_guard_stat->value();
    const bool has_trusted_log = recovery_log_guard_stat->has_value();
    if (has_trusted_log && !S_ISREG(recovery_log_guard_stat->value().st_mode))
      continue;
    struct stat trusted_log_stat{};
    if (has_trusted_log)
      trusted_log_stat = recovery_log_guard_stat->value();

    bool source_video_still_exists = false;
    for (const fs::path& possible_source : directory_entries) {
      const std::string source_name = possible_source.filename().string();
      if (source_name != configured_path.filename().string() &&
          (!absl::StartsWith(source_name, prefix) || !absl::EndsWith(source_name, extension)))
        continue;
      auto source_stat = inspect_archive_entry(possible_source, "active interrupted archive source");
      if (!source_stat.ok())
        return source_stat.status();
      if (source_stat->has_value() && same_file_identity(source_stat->value(), trusted_video_stat)) {
        source_video_still_exists = true;
        break;
      }
    }
    if (source_video_still_exists)
      continue;

    int trusted_video_fd = ::open(recovery_guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    struct stat pinned_video_stat{};
    if (trusted_video_fd < 0 || ::fstat(trusted_video_fd, &pinned_video_stat) != 0 ||
        !same_file_identity(pinned_video_stat, trusted_video_stat)) {
      if (trusted_video_fd >= 0)
        ::close(trusted_video_fd);
      return absl::FailedPreconditionError(
          TO_STRING("Interrupted archive recovery guard changed at \"" << recovery_guard_path.string() << "\""));
    }
    absl::Cleanup close_trusted_video = [&trusted_video_fd]() { ::close(trusted_video_fd); };
    int trusted_log_fd = -1;
    if (has_trusted_log) {
      trusted_log_fd = ::open(recovery_log_guard_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
      struct stat pinned_log_stat{};
      if (trusted_log_fd < 0 || ::fstat(trusted_log_fd, &pinned_log_stat) != 0 ||
          !same_file_identity(pinned_log_stat, trusted_log_stat)) {
        if (trusted_log_fd >= 0)
          ::close(trusted_log_fd);
        return absl::FailedPreconditionError(TO_STRING(
            "Interrupted archive log recovery guard changed at \"" << recovery_log_guard_path.string() << "\""));
      }
    }
    absl::Cleanup close_trusted_log = [&trusted_log_fd]() {
      if (trusted_log_fd >= 0)
        ::close(trusted_log_fd);
    };
    const auto bind_trusted_publications = [&](const fs::path& video_path, const fs::path& log_path) -> absl::Status {
      auto published_video_fd = open_verified_archive_publication(video_path, trusted_video_stat);
      if (!published_video_fd.ok())
        return published_video_fd.status();
      absl::StatusOr<int> published_log_fd = -1;
      if (has_trusted_log) {
        published_log_fd = open_verified_archive_publication(log_path, trusted_log_stat);
        if (!published_log_fd.ok()) {
          ::close(*published_video_fd);
          return published_log_fd.status();
        }
      }
      ::close(trusted_video_fd);
      trusted_video_fd = *published_video_fd;
      if (has_trusted_log) {
        ::close(trusted_log_fd);
        trusted_log_fd = *published_log_fd;
      }
      return absl::OkStatus();
    };

    auto visible_video = inspect_archive_entry(recovery_path, "interrupted archive recovery file");
    auto visible_log = inspect_archive_entry(recovery_log_path, "interrupted archive recovery log");
    if (!visible_video.ok())
      return visible_video.status();
    if (!visible_log.ok())
      return visible_log.status();
    const bool visible_video_is_trusted =
        visible_video->has_value() && same_file_identity(visible_video->value(), trusted_video_stat);
    const bool visible_log_is_trusted = has_trusted_log
        ? (visible_log->has_value() && same_file_identity(visible_log->value(), trusted_log_stat))
        : !visible_log->has_value() || same_file_identity(visible_log->value(), trusted_video_stat);

    bool duplicate_committed_elsewhere = false;
    if (!visible_video_is_trusted || !visible_log_is_trusted) {
      for (const fs::path& other_path : recovery_paths) {
        if (other_path == recovery_path)
          continue;
        const fs::path other_log_path = archive_log_sidecar(other_path);
        const fs::path other_guard_path = other_path.string() + ".hstream-pin";
        const fs::path other_log_guard_path = other_log_path.string() + ".hstream-pin";
        auto other_guard = inspect_archive_entry(other_guard_path, "duplicate archive recovery guard");
        auto other_visible_video = inspect_archive_entry(other_path, "duplicate archive recovery file");
        auto other_log_guard = inspect_archive_entry(other_log_guard_path, "duplicate archive log recovery guard");
        auto other_visible_log = inspect_archive_entry(other_log_path, "duplicate archive recovery log");
        if (!other_guard.ok())
          return other_guard.status();
        if (!other_visible_video.ok())
          return other_visible_video.status();
        if (!other_log_guard.ok())
          return other_log_guard.status();
        if (!other_visible_log.ok())
          return other_visible_log.status();
        if (!other_guard->has_value() || !other_visible_video->has_value() ||
            !same_file_identity(other_guard->value(), trusted_video_stat) ||
            !same_file_identity(other_visible_video->value(), trusted_video_stat)) {
          continue;
        }

        std::optional<struct stat> duplicate_log_stat;
        if (has_trusted_log) {
          if (!other_log_guard->has_value() || !other_visible_log->has_value() ||
              !same_file_identity(other_log_guard->value(), trusted_log_stat) ||
              !same_file_identity(other_visible_log->value(), trusted_log_stat)) {
            continue;
          }
          duplicate_log_stat = trusted_log_stat;
        } else if (visible_log->has_value() && !same_file_identity(visible_log->value(), trusted_video_stat)) {
          if (!other_log_guard->has_value() || !other_visible_log->has_value() ||
              !same_file_identity(other_log_guard->value(), visible_log->value()) ||
              !same_file_identity(other_visible_log->value(), visible_log->value())) {
            continue;
          }
          duplicate_log_stat = visible_log->value();
        } else if (other_log_guard->has_value() || other_visible_log->has_value()) {
          continue;
        }

        HM_RETURN_IF_ERROR(bind_trusted_publications(other_path, other_log_path));

        if (visible_log->has_value() &&
            ((duplicate_log_stat.has_value() && same_file_identity(visible_log->value(), duplicate_log_stat.value())) ||
             (!duplicate_log_stat.has_value() && same_file_identity(visible_log->value(), trusted_video_stat)))) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_path,
              visible_log->value(),
              "superseded duplicate archive recovery log",
              &other_path,
              &trusted_video_stat,
              duplicate_log_stat.has_value() ? &other_log_path : nullptr,
              duplicate_log_stat.has_value() ? &duplicate_log_stat.value() : nullptr));
        }
        if (visible_video_is_trusted) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_path,
              trusted_video_stat,
              "superseded duplicate archive recovery file",
              &other_path,
              &trusted_video_stat,
              duplicate_log_stat.has_value() ? &other_log_path : nullptr,
              duplicate_log_stat.has_value() ? &duplicate_log_stat.value() : nullptr));
        }
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_guard_path,
            trusted_video_stat,
            "superseded duplicate archive recovery guard",
            &other_path,
            &trusted_video_stat,
            duplicate_log_stat.has_value() ? &other_log_path : nullptr,
            duplicate_log_stat.has_value() ? &duplicate_log_stat.value() : nullptr));
        if (has_trusted_log) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_guard_path,
              trusted_log_stat,
              "superseded duplicate archive log recovery guard",
              &other_path,
              &trusted_video_stat,
              &other_log_path,
              &trusted_log_stat));
        }
        duplicate_committed_elsewhere = true;
        break;
      }
    }
    if (duplicate_committed_elsewhere)
      continue;

    fs::path committed_path = recovery_path;
    fs::path committed_log_path = recovery_log_path;
    if (!visible_video_is_trusted || !visible_log_is_trusted) {
      bool rescued = false;
      for (int suffix = 1; suffix <= 1000; ++suffix) {
        const fs::path candidate = archive_recovery_candidate(configured_path, suffix);
        const fs::path candidate_log = archive_log_sidecar(candidate);
        const fs::path candidate_guard = candidate.string() + ".hstream-pin";
        const fs::path candidate_log_guard = candidate_log.string() + ".hstream-pin";
        auto candidate_stat = inspect_archive_entry(candidate, "archive recovery rescue path");
        auto candidate_log_stat = inspect_archive_entry(candidate_log, "archive log recovery rescue path");
        auto candidate_guard_stat = inspect_archive_entry(candidate_guard, "archive recovery rescue guard");
        auto candidate_log_guard_stat = inspect_archive_entry(candidate_log_guard, "archive log rescue guard");
        if (!candidate_stat.ok())
          return candidate_stat.status();
        if (!candidate_log_stat.ok())
          return candidate_log_stat.status();
        if (!candidate_guard_stat.ok())
          return candidate_guard_stat.status();
        if (!candidate_log_guard_stat.ok())
          return candidate_log_guard_stat.status();
        const bool candidate_is_ours =
            candidate_stat->has_value() && same_file_identity(candidate_stat->value(), trusted_video_stat);
        const bool candidate_guard_is_ours =
            candidate_guard_stat->has_value() && same_file_identity(candidate_guard_stat->value(), trusted_video_stat);
        const bool candidate_log_is_ours = has_trusted_log && candidate_log_stat->has_value() &&
            same_file_identity(candidate_log_stat->value(), trusted_log_stat);
        const bool candidate_log_guard_is_ours = has_trusted_log && candidate_log_guard_stat->has_value() &&
            same_file_identity(candidate_log_guard_stat->value(), trusted_log_stat);
        const bool candidate_is_foreign = candidate_stat->has_value() && !candidate_is_ours;
        const bool candidate_guard_is_foreign = candidate_guard_stat->has_value() && !candidate_guard_is_ours;
        const bool candidate_log_is_foreign =
            candidate_log_stat->has_value() && (!has_trusted_log || !candidate_log_is_ours);
        const bool candidate_log_guard_is_foreign =
            candidate_log_guard_stat->has_value() && (!has_trusted_log || !candidate_log_guard_is_ours);
        if (candidate_is_foreign || candidate_guard_is_foreign || candidate_log_is_foreign ||
            candidate_log_guard_is_foreign) {
          continue;
        }

        if (has_trusted_log && !candidate_log_guard_is_ours) {
          HM_RETURN_IF_ERROR(create_archive_recovery_link(
              trusted_log_fd,
              recovery_log_guard_path,
              trusted_log_stat,
              candidate_log_guard,
              "rescued log recovery guard"));
          if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_GUARD")) {
            g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_GUARD");
            return absl::UnavailableError("archive recovery interruption requested after rescue log guard");
          }
        }
        if (!candidate_guard_is_ours) {
          HM_RETURN_IF_ERROR(create_archive_recovery_link(
              trusted_video_fd, recovery_guard_path, trusted_video_stat, candidate_guard, "rescued recovery guard"));
          if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_GUARD")) {
            g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_GUARD");
            return absl::UnavailableError("archive recovery interruption requested after rescue video guard");
          }
        }
        // The video guard is the transaction-discovery record.  Persist it
        // only after the optional log guard exists, then fill the visible
        // names.  Restart can safely complete any partial owned candidate.
        HM_RETURN_IF_ERROR(sync_parent_directory(candidate));
        if (has_trusted_log && !candidate_log_is_ours) {
          HM_RETURN_IF_ERROR(create_archive_recovery_link(
              trusted_log_fd,
              recovery_log_guard_path,
              trusted_log_stat,
              candidate_log,
              "rescued archive recovery log"));
          if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_LINK")) {
            g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_LOG_LINK");
            return absl::UnavailableError("archive recovery interruption requested after rescue log link");
          }
        }
        if (!candidate_is_ours) {
          HM_RETURN_IF_ERROR(create_archive_recovery_link(
              trusted_video_fd, recovery_guard_path, trusted_video_stat, candidate, "rescued archive recovery file"));
          if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_LINK")) {
            g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_AFTER_RESCUE_VIDEO_LINK");
            return absl::UnavailableError("archive recovery interruption requested after rescue video link");
          }
        }
        HM_RETURN_IF_ERROR(sync_archive_and_parent(candidate, &trusted_video_stat, "rescued archive recovery file"));
        if (has_trusted_log)
          HM_RETURN_IF_ERROR(sync_archive_and_parent(candidate_log, &trusted_log_stat, "rescued archive recovery log"));
        HM_RETURN_IF_ERROR(sync_parent_directory(candidate));
        HM_RETURN_IF_ERROR(bind_trusted_publications(candidate, candidate_log));
        if (!has_trusted_log && visible_log->has_value() &&
            same_file_identity(visible_log->value(), trusted_video_stat)) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_path,
              trusted_video_stat,
              "superseded archive no-log recovery marker",
              &candidate,
              &trusted_video_stat));
        }
        if (candidate != recovery_path && has_trusted_log && visible_log->has_value() &&
            same_file_identity(visible_log->value(), trusted_log_stat)) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_path,
              trusted_log_stat,
              "superseded archive recovery log",
              &candidate,
              &trusted_video_stat,
              &candidate_log,
              &trusted_log_stat));
        }
        if (candidate != recovery_path && visible_video_is_trusted) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_path,
              trusted_video_stat,
              "superseded archive recovery video",
              &candidate,
              &trusted_video_stat,
              has_trusted_log ? &candidate_log : nullptr,
              has_trusted_log ? &trusted_log_stat : nullptr));
        }
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            recovery_guard_path,
            trusted_video_stat,
            "superseded archive recovery guard",
            &candidate,
            &trusted_video_stat,
            has_trusted_log ? &candidate_log : nullptr,
            has_trusted_log ? &trusted_log_stat : nullptr));
        if (has_trusted_log) {
          if (g_getenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BETWEEN_SUPERSEDED_GUARD_REMOVALS")) {
            g_unsetenv("HSTREAM_CONFIGURATOR_TEST_INTERRUPT_BETWEEN_SUPERSEDED_GUARD_REMOVALS");
            return absl::UnavailableError("archive recovery interruption requested between superseded guard removals");
          }
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              recovery_log_guard_path,
              trusted_log_stat,
              "superseded archive log recovery guard",
              &candidate,
              &trusted_video_stat,
              &candidate_log,
              &trusted_log_stat));
        }
        committed_path = candidate;
        committed_log_path = candidate_log;
        rescued = true;
        break;
      }
      if (!rescued) {
        return absl::ResourceExhaustedError(TO_STRING(
            "Could not rescue interrupted archive recovery guarded at \"" << recovery_guard_path.string() << "\""));
      }
    } else if (!has_trusted_log && visible_log->has_value()) {
      HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
          recovery_log_path,
          trusted_video_stat,
          "completed archive no-log recovery marker",
          &recovery_path,
          &trusted_video_stat));
    }

    HM_RETURN_IF_ERROR(bind_trusted_publications(committed_path, committed_log_path));

    if (has_trusted_log) {
      const std::string source_log_suffix = extension + ".log";
      const std::string configured_log_name = configured_path.filename().string() + ".log";
      for (const fs::path& possible_source_log : directory_entries) {
        const std::string source_log_name = possible_source_log.filename().string();
        if (source_log_name != configured_log_name &&
            (!absl::StartsWith(source_log_name, prefix) || !absl::EndsWith(source_log_name, source_log_suffix)))
          continue;
        auto source_log_stat = inspect_archive_entry(possible_source_log, "interrupted archive source log");
        if (!source_log_stat.ok())
          return source_log_stat.status();
        if (source_log_stat->has_value() && same_file_identity(source_log_stat->value(), trusted_log_stat)) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              possible_source_log,
              trusted_log_stat,
              "interrupted archive source log",
              &committed_path,
              &trusted_video_stat,
              &committed_log_path,
              &trusted_log_stat));
        }
      }
    }
    if (has_trusted_log) {
      const std::string source_log_guard_suffix = extension + ".log.hstream-pin";
      const std::string configured_log_guard_name = configured_path.filename().string() + ".log.hstream-pin";
      for (const fs::path& possible_source_log_guard : directory_entries) {
        const std::string guard_name = possible_source_log_guard.filename().string();
        if (guard_name != configured_log_guard_name &&
            (!absl::StartsWith(guard_name, prefix) || !absl::EndsWith(guard_name, source_log_guard_suffix)))
          continue;
        auto source_log_guard = inspect_archive_entry(possible_source_log_guard, "interrupted source log guard");
        if (!source_log_guard.ok())
          return source_log_guard.status();
        if (source_log_guard->has_value() && same_file_identity(source_log_guard->value(), trusted_log_stat)) {
          HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
              possible_source_log_guard,
              trusted_log_stat,
              "interrupted source log guard",
              &committed_path,
              &trusted_video_stat,
              &committed_log_path,
              &trusted_log_stat));
        }
      }
    }
    const std::string source_video_guard_suffix = extension + ".hstream-pin";
    const std::string configured_video_guard_name = configured_path.filename().string() + ".hstream-pin";
    for (const fs::path& possible_source_guard : directory_entries) {
      const std::string guard_name = possible_source_guard.filename().string();
      if (guard_name != configured_video_guard_name &&
          (!absl::StartsWith(guard_name, prefix) || !absl::EndsWith(guard_name, source_video_guard_suffix)))
        continue;
      auto source_guard = inspect_archive_entry(possible_source_guard, "interrupted source video guard");
      if (!source_guard.ok())
        return source_guard.status();
      if (source_guard->has_value() && same_file_identity(source_guard->value(), trusted_video_stat)) {
        HM_RETURN_IF_ERROR(remove_archive_entry_if_owned(
            possible_source_guard,
            trusted_video_stat,
            "interrupted source video guard",
            &committed_path,
            &trusted_video_stat,
            has_trusted_log ? &committed_log_path : nullptr,
            has_trusted_log ? &trusted_log_stat : nullptr));
      }
    }
    HM_RETURN_IF_ERROR(retire_archive_recovery_guards(
        committed_path,
        trusted_video_stat,
        trusted_video_fd,
        committed_log_path,
        has_trusted_log ? &trusted_log_stat : nullptr,
        trusted_log_fd));
    recovered.push_back(committed_path);
  }

  iterator_error.clear();
  for (fs::directory_iterator it(configured_path.parent_path(), iterator_error), end; it != end;
       it.increment(iterator_error)) {
    if (iterator_error) {
      return absl::InternalError(TO_STRING(
          "Failed to inspect archive work directory \"" << configured_path.parent_path().string()
                                                        << "\": " << iterator_error.message()));
    }
    const fs::path candidate = it->path();
    const std::string filename = candidate.filename().string();
    if (filename.size() <= prefix.size() + extension.size() || !absl::StartsWith(filename, prefix) ||
        !absl::EndsWith(filename, extension)) {
      continue;
    }

    const std::string ownership = filename.substr(prefix.size(), filename.size() - prefix.size() - extension.size());
    bool owner_is_live = false;
    const bool has_v3_ownership = absl::StartsWith(ownership, "v3-");
    int recovery_lock_fd = -1;
    struct stat recovery_lock_stat{};
    bool have_recovery_lock_identity = false;
    bool recovery_lock_is_absent = false;
    fs::path recovery_lock_path;
    if (has_v3_ownership) {
      recovery_lock_path = archive_work_owner_lock_path(candidate);
      recovery_lock_fd = ::open(recovery_lock_path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
      if (recovery_lock_fd >= 0) {
        have_recovery_lock_identity =
            ::fstat(recovery_lock_fd, &recovery_lock_stat) == 0 && S_ISREG(recovery_lock_stat.st_mode);
        if (!have_recovery_lock_identity) {
          const int saved_errno = errno;
          ::close(recovery_lock_fd);
          return absl::InternalError(TO_STRING(
              "Failed to pin archive work ownership lock \"" << recovery_lock_path.string()
                                                             << "\": " << std::strerror(saved_errno)));
        }
        if (::flock(recovery_lock_fd, LOCK_EX | LOCK_NB) != 0) {
          const int saved_errno = errno;
          ::close(recovery_lock_fd);
          recovery_lock_fd = -1;
          if (saved_errno == EWOULDBLOCK || saved_errno == EAGAIN) {
            owner_is_live = true;
          } else {
            return absl::InternalError(TO_STRING(
                "Failed to inspect archive work ownership lock \"" << recovery_lock_path.string()
                                                                   << "\": " << std::strerror(saved_errno)));
          }
        } else {
          std::smatch versioned_match;
          static const std::regex versioned_backend_and_ui_owner(
              R"(^v3-[0-9]+-([0-9]+)-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
          if (std::regex_match(ownership, versioned_match, versioned_backend_and_ui_owner)) {
            const long long ui_pid = std::strtoll(versioned_match[1].str().c_str(), nullptr, 10);
            if (ui_pid > 0 && ui_pid <= std::numeric_limits<pid_t>::max())
              owner_is_live = ::kill(static_cast<pid_t>(ui_pid), 0) == 0 || errno == EPERM;
          }
        }
      } else {
        recovery_lock_is_absent = errno == ENOENT;
        if (!recovery_lock_is_absent) {
          return absl::InternalError(TO_STRING(
              "Failed to open archive work ownership lock \"" << recovery_lock_path.string()
                                                              << "\": " << std::strerror(errno)));
        }
      }
    } else {
      std::smatch ownership_match;
      static const std::regex versioned_backend_and_ui_owner(
          R"(^v2-([0-9]+)-([0-9]+)-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
      static const std::regex pre_version_backend_and_ui_owner(
          R"(^([0-9]+)-([0-9]+)-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
      static const std::regex legacy_ui_owner(
          R"(^([0-9]+)-[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}$)");
      static const std::regex fallback_owner(R"(^([0-9]+)(?:-|$).*$)");
      const bool has_backend_and_ui = std::regex_match(ownership, ownership_match, versioned_backend_and_ui_owner) ||
          std::regex_match(ownership, ownership_match, pre_version_backend_and_ui_owner);
      if (has_backend_and_ui || std::regex_match(ownership, ownership_match, legacy_ui_owner) ||
          std::regex_match(ownership, ownership_match, fallback_owner)) {
        const long long parsed_pid = std::strtoll(ownership_match[1].str().c_str(), nullptr, 10);
        if (parsed_pid > 0 && parsed_pid <= std::numeric_limits<pid_t>::max())
          owner_is_live = ::kill(static_cast<pid_t>(parsed_pid), 0) == 0 || errno == EPERM;
        if (!owner_is_live && has_backend_and_ui) {
          const long long ui_pid = std::strtoll(ownership_match[2].str().c_str(), nullptr, 10);
          if (ui_pid > 0 && ui_pid <= std::numeric_limits<pid_t>::max())
            owner_is_live = ::kill(static_cast<pid_t>(ui_pid), 0) == 0 || errno == EPERM;
        }
      }
    }

    struct stat candidate_stat{};
    if (::lstat(candidate.c_str(), &candidate_stat) != 0) {
      const int saved_errno = errno;
      if (recovery_lock_fd >= 0)
        ::close(recovery_lock_fd);
      if (saved_errno == ENOENT)
        continue;
      return absl::InternalError(TO_STRING(
          "Failed to inspect stale archive work file \"" << candidate.string()
                                                         << "\": " << std::strerror(saved_errno)));
    }
    if (has_v3_ownership && (recovery_lock_fd >= 0 || recovery_lock_is_absent) && S_ISREG(candidate_stat.st_mode) &&
        candidate_stat.st_size == 0) {
      int cleanup_errno = 0;
      if (g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RESERVATION_BEFORE_CLEANUP")) {
        ::unlink(candidate.c_str());
        const int replacement_fd =
            ::open(candidate.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
        if (replacement_fd >= 0) {
          constexpr char kReplacement[] = "injected foreign archive reservation";
          const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
          (void)replacement_bytes;
          ::close(replacement_fd);
        }
        g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_RESERVATION_BEFORE_CLEANUP");
      }
      const absl::Status candidate_cleanup = remove_archive_entry_if_owned(
          candidate,
          candidate_stat,
          "abandoned archive work reservation",
          nullptr,
          nullptr,
          nullptr,
          nullptr,
          /*require_unchanged_snapshot=*/true);
      if (!candidate_cleanup.ok()) {
        if (recovery_lock_fd >= 0)
          ::close(recovery_lock_fd);
        recovery_lock_fd = -1;
        return candidate_cleanup;
      }
      // The work pathname is gone. Release its ownership lock descriptor
      // before unlinking the lock name, or NFS leaves a private .nfs* entry.
      if (recovery_lock_fd >= 0 && ::close(recovery_lock_fd) != 0)
        cleanup_errno = errno;
      recovery_lock_fd = -1;
      if (cleanup_errno != 0) {
        return absl::InternalError(
            TO_STRING("Failed to close archive work ownership lock: " << std::strerror(cleanup_errno)));
      }
      absl::Status lock_cleanup = absl::OkStatus();
      if (have_recovery_lock_identity) {
        if (g_getenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_OWNER_LOCK")) {
          // Retain the old inode while constructing the foreign replacement;
          // immediate inode reuse would not exercise the identity mismatch.
          const int original_fd = ::open(recovery_lock_path.c_str(), O_RDONLY | O_CLOEXEC);
          ::unlink(recovery_lock_path.c_str());
          const int replacement_fd =
              ::open(recovery_lock_path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, S_IRUSR | S_IWUSR);
          if (replacement_fd >= 0) {
            constexpr char kReplacement[] = "injected foreign archive owner lock";
            const ssize_t replacement_bytes = ::write(replacement_fd, kReplacement, sizeof(kReplacement) - 1);
            (void)replacement_bytes;
            ::close(replacement_fd);
          }
          if (original_fd >= 0)
            ::close(original_fd);
          g_unsetenv("HSTREAM_CONFIGURATOR_TEST_REPLACE_ARCHIVE_OWNER_LOCK");
        }
        lock_cleanup =
            remove_archive_entry_if_owned(recovery_lock_path, recovery_lock_stat, "archive work ownership lock");
      }
      HM_RETURN_IF_ERROR(sync_parent_directory(candidate));
      if (!lock_cleanup.ok())
        return lock_cleanup;
      if (cleanup_errno != 0) {
        return absl::InternalError(TO_STRING(
            "Failed to remove abandoned archive work reservation \"" << candidate.string()
                                                                     << "\": " << std::strerror(cleanup_errno)));
      }
      continue;
    }
    if (owner_is_live) {
      if (recovery_lock_fd >= 0)
        ::close(recovery_lock_fd);
      continue;
    }
    if (!S_ISREG(candidate_stat.st_mode) || candidate_stat.st_size <= 0) {
      if (recovery_lock_fd >= 0)
        ::close(recovery_lock_fd);
      continue;
    }
    // Publish outside the .hstream-run-* namespace so subsequent startups do
    // not repeatedly recover and rename the same durable file.
    auto recovery = preserve_archive_work_file(candidate, configured_path);
    if (!recovery.ok()) {
      if (recovery_lock_fd >= 0)
        ::close(recovery_lock_fd);
      return recovery.status();
    }
    if (recovery_lock_fd >= 0) {
      // The video has been published under its recovery name. No writer may
      // still own this stale run; close the lock's old pathname before removal.
      const int lock_close_result = ::close(recovery_lock_fd);
      const int lock_close_errno = errno;
      recovery_lock_fd = -1;
      if (lock_close_result != 0) {
        return absl::InternalError(
            TO_STRING("Failed to close archive work ownership lock: " << std::strerror(lock_close_errno)));
      }
      if (have_recovery_lock_identity) {
        const absl::Status lock_cleanup =
            remove_archive_entry_if_owned(recovery_lock_path, recovery_lock_stat, "archive work ownership lock");
        if (!lock_cleanup.ok())
          return lock_cleanup;
      }
    }
    if (recovery->has_value())
      recovered.push_back(recovery->value());
  }
  if (iterator_error) {
    return absl::InternalError(TO_STRING(
        "Failed to inspect archive work directory \"" << configured_path.parent_path().string()
                                                      << "\": " << iterator_error.message()));
  }
  return recovered;
}

void Configurator::apply_gpu_override(YAML::Node& pipeline) {
  if (override_gpu_id_ != kUseConfigFileGpu) {
    pipeline["application"]["global-gpu-id"] = override_gpu_id_;
    set_all_field_values(pipeline, "gpu-id", std::to_string(override_gpu_id_), /*only_if_exists=*/true);
  }
}

absl::Status Configurator::apply_gpu_memory_profile(
    YAML::Node& pipeline,
    std::optional<uint64_t> detected_total_memory_bytes) {
  struct ProfileAlias {
    int rank{-1};
    YAML::Node value;
  } dashed, underscored;
  auto capture_layer = [&](const YAML::Node& layer, int rank) {
    const auto runtime = get_node(layer, "runtime");
    if (runtime && !runtime->IsMap()) {
      dashed = {};
      underscored = {};
      return;
    }
    if (const auto value = get_node(layer, "runtime.gpu-memory-profile"))
      dashed = {rank, YAML::Clone(*value)};
    if (const auto value = get_node(layer, "runtime.gpu_memory_profile"))
      underscored = {rank, YAML::Clone(*value)};
  };
  const YAML::Node baseline_layer = recording_config_layers_["baseline"];
  if (baseline_layer && baseline_layer.IsDefined()) {
    capture_layer(baseline_layer, 0);
    capture_layer(recording_config_layers_["user"], 1);
  } else {
    // Unit callers and embedders that supply an already-resolved config have
    // no recorded input layers. Treat that config as the baseline.
    capture_layer(config_, 0);
  }
  auto capture_cli = [&](const char* path, ProfileAlias* candidate) {
    if (explicit_value_rank(path) < 3)
      return;
    const auto value = get_node(config_, path);
    *candidate = {3, value ? YAML::Clone(*value) : YAML::Node()};
  };
  capture_cli("runtime.gpu-memory-profile", &dashed);
  capture_cli("runtime.gpu_memory_profile", &underscored);

  auto profile_value = [](const ProfileAlias& candidate) -> std::optional<std::string> {
    if (candidate.rank < 0 || !candidate.value.IsScalar())
      return std::nullopt;
    try {
      return candidate.value.as<std::string>();
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const ProfileAlias& preferred = dashed.rank >= underscored.rank ? dashed : underscored;
  const ProfileAlias& fallback = dashed.rank >= underscored.rank ? underscored : dashed;
  std::optional<std::string> configured_profile = profile_value(preferred);
  if (!configured_profile) {
    configured_profile = profile_value(fallback);
  }
  std::string profile = configured_profile.value_or("auto");
  std::transform(profile.begin(), profile.end(), profile.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  std::replace(profile.begin(), profile.end(), '_', '-');
  if (profile == "low-memory")
    profile = "low";
  if (profile == "full" || profile == "normal")
    profile = "standard";
  if (profile != "auto" && profile != "low" && profile != "standard") {
    return absl::InvalidArgumentError(
        "runtime.gpu_memory_profile must be auto, low, or standard (got '" + profile + "')");
  }

  int gpu_id = 0;
  try {
    if (pipeline["application"]["global-gpu-id"])
      gpu_id = pipeline["application"]["global-gpu-id"].as<int>();
    else if (pipeline["hmstitcher"]["gpu-id"])
      gpu_id = pipeline["hmstitcher"]["gpu-id"].as<int>();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(
        "Invalid GPU id while selecting the memory profile: " + std::string(error.what()));
  }

  if (!detected_total_memory_bytes) {
    const auto total_memory_bytes = hm::inference::CudaGpuTotalMemoryBytes(gpu_id);
    if (total_memory_bytes.ok()) {
      detected_total_memory_bytes = *total_memory_bytes;
    } else if (profile == "auto") {
      std::cerr << "Warning: Cannot query GPU " << gpu_id
                << " memory for the automatic profile: " << total_memory_bytes.status().message()
                << "; retaining standard buffer sizes\n";
    }
  }
  const bool low_memory = profile == "low" ||
      (profile == "auto" && detected_total_memory_bytes &&
       hm::inference::UseLowMemoryProfile(*detected_total_memory_bytes));
  config_["runtime"]["resolved_gpu_memory_profile"] = low_memory ? "low" : "standard";
  if (detected_total_memory_bytes)
    config_["runtime"]["detected_gpu_memory_mib"] = *detected_total_memory_bytes / (1024ULL * 1024ULL);
  if (!low_memory)
    return absl::OkStatus();

  auto explicitly_set = [&](std::initializer_list<const char*> paths) {
    return std::any_of(paths.begin(), paths.end(), [&](const char* path) { return explicit_value_rank(path) >= 1; });
  };
  auto set_default =
      [&](YAML::Node parent, const char* key, std::initializer_list<const char*> paths, const YAML::Node& value) {
        if (!explicitly_set(paths))
          parent[key] = YAML::Clone(value);
      };
  const YAML::Node zero(0);
  const YAML::Node one(1);
  const YAML::Node enabled("true");
  const std::regex source_section("source[0-9]+");

  for (const auto& entry : pipeline) {
    const std::string section = entry.first.as<std::string>();
    if (!std::regex_match(section, source_section) || !entry.second.IsMap())
      continue;
    const std::string prefix = "pipeline." + section + ".";
    if (explicit_value_rank(prefix + "num-extra-surfaces") < 1 &&
        explicit_value_rank(prefix + "num_extra_surfaces") < 1)
      pipeline[section]["num-extra-surfaces"] = zero;
    if (explicit_value_rank(prefix + "low-latency-mode") < 1 && explicit_value_rank(prefix + "low_latency_mode") < 1)
      pipeline[section]["low-latency-mode"] = one;
  }

  YAML::Node stitcher = pipeline["hmstitcher"];
  if (stitcher.IsMap()) {
    set_default(
        stitcher,
        "num-output-buffers",
        {"pipeline.hmstitcher.num-output-buffers", "pipeline.hmstitcher.num_output_buffers"},
        one);
    set_default(
        stitcher,
        "pre-converter-output-buffers",
        {"pipeline.hmstitcher.pre-converter-output-buffers", "pipeline.hmstitcher.pre_converter_output_buffers"},
        one);
    if (!stitcher["properties"] || stitcher["properties"].IsNull())
      stitcher["properties"] = YAML::Node(YAML::NodeType::Map);
    set_default(
        stitcher["properties"],
        "output-pool-extra-buffers",
        {"pipeline.hmstitcher.properties.output-pool-extra-buffers",
         "pipeline.hmstitcher.properties.output_pool_extra_buffers"},
        zero);
    if (!stitcher["private-properties"] || stitcher["private-properties"].IsNull())
      stitcher["private-properties"] = YAML::Node(YAML::NodeType::Map);
    set_default(
        stitcher["private-properties"],
        "compact-workspace",
        {"pipeline.hmstitcher.private-properties.compact-workspace",
         "pipeline.hmstitcher.private-properties.compact_workspace"},
        enabled);
  }

  YAML::Node cropper = pipeline["hmplaycropper"];
  if (cropper.IsMap()) {
    set_default(
        cropper,
        "num-output-buffers",
        {"pipeline.hmplaycropper.num-output-buffers", "pipeline.hmplaycropper.num_output_buffers"},
        one);
    if (!cropper["properties"] || cropper["properties"].IsNull())
      cropper["properties"] = YAML::Node(YAML::NodeType::Map);
    set_default(
        cropper["properties"],
        "output-pool-extra-buffers",
        {"pipeline.hmplaycropper.properties.output-pool-extra-buffers",
         "pipeline.hmplaycropper.properties.output_pool_extra_buffers"},
        zero);
  }

  YAML::Node primary_gie = pipeline["primary-gie"];
  if (primary_gie.IsMap()) {
    fs::path detector_config;
    if (primary_gie["config-file"] && primary_gie["config-file"].IsScalar())
      detector_config = primary_gie["config-file"].as<std::string>();
    const std::string detector_name = detector_config.filename().string();
    const std::vector<std::string> detector_prefixes = bundled_detector_prefixes(config_);
    const bool bundled_detector = is_bundled_detector_config(detector_prefixes, detector_name);
    const bool explicit_detector_config = explicit_value_rank("pipeline.primary-gie.config-file") >= 1;
    const bool explicit_detector_engine = explicit_value_rank("pipeline.primary-gie.model-engine-file") >= 1;
    const bool bundled_detector_selection = bundled_detector && (!explicit_detector_engine || explicit_detector_config);
    if ((!explicit_detector_config && !explicit_detector_engine) || bundled_detector_selection) {
      set_default(primary_gie, "batch-size", {"pipeline.primary-gie.batch-size"}, one);
      set_default(primary_gie, "workspace-size", {"pipeline.primary-gie.workspace-size"}, YAML::Node(64));
    }
    if (explicit_value_rank("pipeline.primary-gie.config-file") < 1 && primary_gie["config-file"] &&
        primary_gie["config-file"].IsScalar()) {
      // Upgrade whichever bundled detector is in force to its FP16 variant.
      for (const std::string& prefix : detector_prefixes) {
        if (detector_name != prefix + ".yaml")
          continue;
        primary_gie["config-file"] = (detector_config.parent_path() / (prefix + "_fp16.yaml")).string();
        break;
      }
    }
  }

  std::cout << "GPU memory profile: low (GPU " << gpu_id;
  if (detected_total_memory_bytes)
    std::cout << ", " << *detected_total_memory_bytes / (1024ULL * 1024ULL) << " MiB";
  std::cout << ")\n";
  return absl::OkStatus();
}

absl::Status Configurator::setup_stitcher_and_masks(
    YAML::Node& pipeline,
    const fs::path& game_dir,
    bool force,
    bool& has_hmstitcher) {
  const bool has_hmstitcher_section = get_node(pipeline, "hmstitcher")->IsDefined();
  has_hmstitcher = has_hmstitcher_section && get_node_value(pipeline, "hmstitcher.enable", FALSE);
  if (has_hmstitcher_section) {
    auto calibration_frame_count_or = saved_or_environment_stitching_calibration_frame_count(config_);
    if (!calibration_frame_count_or.ok())
      return calibration_frame_count_or.status();
    const size_t calibration_frame_count = *calibration_frame_count_or;
    pipeline["hmstitcher"]["calibration-frame-count"] = calibration_frame_count;
    const bool enabled = get_node_value(pipeline, "hmstitcher.enable", FALSE);
    const bool configure_only = get_node_value(pipeline, "hmstitcher.configure-only", FALSE);
    const bool one_pass_mode = get_node_value(pipeline, "hmstitcher.one-pass-mode", FALSE);
    if (enabled && stitching::HasStitchingReframeIntent(config_)) {
      if (!configure_only && !one_pass_mode)
        return absl::FailedPreconditionError("The pending view edit requires a calibration-capable stitcher");
      // Keep the old maps untouched until the worker commits their replacement.
      // Reframing needs neither matcher models nor decoded calibration samples.
      stitching_matcher_model_required_ = false;
      stitching_calibration_required_ = true;
      stitching_calibration_start_stage_ = "canvas";
      rink_mask_required_ = StitcherCalibratesFieldMask(pipeline);
      validated_stitching_artifacts_.reset();
    } else if (enabled && (configure_only || one_pass_mode)) {
      int max_output_width = 0;
      HM_ASSIGN_OR_RETURN(max_output_width, effective_hmstitcher_max_output_width(pipeline));
      stitching::LockedStitchingArtifacts artifacts;
      HM_ASSIGN_OR_RETURN(artifacts, lock_current_stitching_artifacts(game_dir, static_cast<size_t>(max_output_width)));
      bool is_configured = artifacts.artifact_lock != nullptr;
      artifacts.artifact_lock.reset();
      if ((configure_only || one_pass_mode) && is_configured && !force) {
        stitching::LockedStitchingArtifacts validated_artifacts;
        HM_ASSIGN_OR_RETURN(
            validated_artifacts,
            stitching::lock_validated_stitching_artifacts(game_dir.string(), static_cast<size_t>(max_output_width)));
        is_configured = validated_artifacts.artifact_lock != nullptr;
        validated_artifacts.artifact_lock.reset();
        if (!is_configured)
          validated_stitching_artifacts_.reset();
      }
      const bool calibrate_field_mask = StitcherCalibratesFieldMask(pipeline);
      double post_stitch_rotate_degrees = 0.0;
      HM_ASSIGN_OR_RETURN(post_stitch_rotate_degrees, configurator_internal::effective_stitch_output_rotation(config_));
      bool field_mask_configured = false;
      if (calibrate_field_mask && is_configured) {
        field_mask_configured = stitching::is_field_mask_configured_for_stitching_config(
            game_dir.string(), max_output_width, post_stitch_rotate_degrees, {}, validated_stitching_artifacts_);
      }
      std::string mask_time;
      HM_ASSIGN_OR_RETURN(mask_time, stitching::read_rink_mask_frame_time(config_));
      if (calibrate_field_mask && mask_time != "auto") {
        stitching::RinkMaskInputLimits input_limits;
        HM_ASSIGN_OR_RETURN(input_limits, stitching::ReadRinkMaskInputLimits(config_));
        pipeline["hmstitcher"]["private-properties"]["rink-mask-input-max-raw-bytes"] = input_limits.max_raw_bytes;
        pipeline["hmstitcher"]["private-properties"]["rink-mask-input-max-file-bytes"] = input_limits.max_file_bytes;
        if (field_mask_configured) {
          auto lock = stitching::HuginProject::RecoverAndLock(game_dir);
          if (!lock.ok())
            return lock.status();
          // One pass over the artifacts gives the generation and its fingerprint.
          stitching::StitchArtifactContentIdentity identity;
          HM_ASSIGN_OR_RETURN(identity, stitching::stitch_artifact_identity_locked(game_dir));
          auto retained =
              stitching::LoadRinkMaskInputForConfig(game_dir, config_, identity.generation_id, identity.fingerprint);
          if (retained.ok())
            retained_rink_mask_input_format_ = retained->description.format;
          if (!retained.ok()) {
            // A legacy mask can remain valid for its old view, but cannot
            // regenerate a timed mask after live rotation. Prepare the actual
            // selected frame before normal playback makes controls available.
            std::cout << "Preparing selected rink-mask input: " << retained.status() << "\n";
            field_mask_configured = false;
          }
        }
      }
      rink_mask_required_ = calibrate_field_mask && !field_mask_configured;
      const bool timed_mask_preparation = configure_only && rink_mask_required_ && mask_time != "auto";
      if (timed_mask_preparation) {
        // Legacy calibration stages must reach the bounded preparation path
        // even when their alignment maps already exist.
        pipeline["hmstitcher"]["configure-only"] = 0;
        pipeline["hmstitcher"]["one-pass-mode"] = 1;
      }
      const char* calibration_pending = g_getenv("HSTREAM_CALIBRATION_PENDING");
      const bool calibration_completion_requested =
          calibration_pending && *calibration_pending && g_strcmp0(calibration_pending, "0") != 0;
      stitching_matcher_model_required_ =
          StitcherMatcherModelRequired(configure_only, one_pass_mode, is_configured, force);
      stitching_calibration_required_ = OnePassCalibrationRequiredForMode(
          one_pass_mode || timed_mask_preparation,
          is_configured,
          field_mask_configured,
          calibrate_field_mask,
          calibration_completion_requested);
      if (stitching_calibration_required_)
        stitching_calibration_start_stage_ = is_configured ? "rink-mask" : "input";
      if (configure_only && is_configured && !force && !timed_mask_preparation) {
        if (!retained_rink_mask_input_format_)
          return absl::CancelledError("Stitching is already configured.");
        // Auto depth and UI/native precedence are resolved after source discovery.
        // Do not skip a selected-frame preparation that a precision change needs.
        retained_rink_mask_skip_pending_ = true;
      }
    }
    pipeline["hmstitcher"]["config-file"] = std::string(game_dir);
  }
  if (pipeline["ds-fieldmask"].IsDefined()) {
    pipeline["ds-fieldmask"]["detection-mask"] = std::string(hm::game_storage::StatePath(game_dir, kRinkMaskFilename));
  }
  return absl::OkStatus();
}

absl::Status Configurator::finalize_rink_mask_input_precision(YAML::Node& pipeline) {
  if (!retained_rink_mask_input_format_)
    return absl::OkStatus();
  // configure_source_bit_depth has already applied source probing and ranked
  // UI/native overrides, and owns the final numeric property used by the graph.
  const int high_bit_depth = pipeline["hmstitcher"]["properties"]["high-bit-depth"].as<int>();
  const std::string expected_format = high_bit_depth ? "half4-bits" : "rgba8";
  const bool changed = *retained_rink_mask_input_format_ != expected_format;
  retained_rink_mask_input_format_.reset();
  if (changed) {
    std::cout << "Preparing selected rink-mask input: resolved precision requires " << expected_format << "\n";
    rink_mask_required_ = true;
    stitching_calibration_required_ = true;
    stitching_calibration_start_stage_ = "rink-mask";
    stitching_matcher_model_required_ = false;
    if (get_node_value(pipeline, "hmstitcher.configure-only", FALSE)) {
      pipeline["hmstitcher"]["configure-only"] = 0;
      pipeline["hmstitcher"]["one-pass-mode"] = 1;
    }
  }
  const bool skip = retained_rink_mask_skip_pending_ && !changed;
  retained_rink_mask_skip_pending_ = false;
  return skip ? absl::CancelledError("Stitching is already configured.") : absl::OkStatus();
}

absl::Status Configurator::map_stitch_max_output_width() {
  YAML::Node stitcher = config_["pipeline"]["hmstitcher"];
  if (!stitcher.IsMap())
    return absl::OkStatus();
  if (!stitcher["properties"].IsDefined() || stitcher["properties"].IsNull())
    stitcher["properties"] = YAML::Node(YAML::NodeType::Map);
  else if (!stitcher["properties"].IsMap())
    return absl::InvalidArgumentError("pipeline.hmstitcher.properties must be a map");
  YAML::Node stitcher_properties = stitcher["properties"];
  YAML::Node stitcher_private_properties = stitcher["private-properties"];
  struct MaxOutputWidthCandidate {
    std::string path;
    YAML::Node node;
    YAML::Node container;
    std::string key;
    int rank;
    int effective_rank;
    int priority;
    bool canonical;
    bool private_property;
  };
  std::vector<MaxOutputWidthCandidate> max_output_width_candidates;
  auto add_max_output_width_candidate = [&](const std::string& path,
                                            const YAML::Node& node,
                                            YAML::Node container,
                                            const std::string& key,
                                            int priority,
                                            bool canonical,
                                            bool private_property) {
    if (!node.IsDefined())
      return;
    const int rank = explicit_value_rank(path);
    if (rank < 1 && node.IsNull())
      priority = -1;
    max_output_width_candidates.push_back(
        {path, node, container, key, rank, std::max(0, rank), priority, canonical, private_property});
  };
  if (const std::optional<YAML::Node> canonical = get_node(config_, "stitching.max_output_width");
      canonical.has_value() && canonical->IsDefined()) {
    add_max_output_width_candidate("stitching.max_output_width", *canonical, YAML::Node(), "", 4, true, false);
  }
  for (const char* alias :
       {"max-output-width", "max_output_width", "stitch-max-output-width", "stitch_max_output_width"}) {
    const std::string path = std::string("pipeline.hmstitcher.properties.") + alias;
    const std::optional<YAML::Node> node = get_node(config_, path);
    if (!node.has_value() || !node->IsDefined())
      continue;
    add_max_output_width_candidate(
        path, *node, stitcher_properties, alias, std::string(alias) == "max-output-width" ? 3 : 2, false, false);
  }
  if (stitcher_private_properties.IsMap()) {
    for (const char* alias :
         {"max-output-width", "max_output_width", "stitch-max-output-width", "stitch_max_output_width"}) {
      const std::string path = std::string("pipeline.hmstitcher.private-properties.") + alias;
      const std::optional<YAML::Node> node = get_node(config_, path);
      if (!node.has_value() || !node->IsDefined())
        continue;
      add_max_output_width_candidate(path, *node, stitcher_private_properties, alias, 1, false, true);
    }
  }
  auto parse_max_output_width = [](const YAML::Node& node,
                                   const std::string& path) -> absl::StatusOr<std::optional<int>> {
    if (node.IsNull())
      return std::optional<int>();
    if (!node.IsScalar())
      return absl::InvalidArgumentError(path + " must be null or a non-negative integer");
    try {
      const int value = node.as<int>();
      if (value < 0)
        return absl::InvalidArgumentError(path + " must be null or a non-negative integer");
      return value;
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + path + ": " + std::string(error.what()));
    }
  };
  if (!max_output_width_candidates.empty()) {
    const MaxOutputWidthCandidate* winner = &max_output_width_candidates.front();
    for (const MaxOutputWidthCandidate& candidate : max_output_width_candidates) {
      if (candidate.effective_rank > winner->effective_rank ||
          (candidate.effective_rank == winner->effective_rank && candidate.priority > winner->priority)) {
        winner = &candidate;
      }
    }
    std::optional<int> value;
    HM_ASSIGN_OR_RETURN(value, parse_max_output_width(winner->node, winner->path));
    auto remove_lower_ranked_aliases = [&](bool preserve_public_property) {
      for (MaxOutputWidthCandidate& candidate : max_output_width_candidates) {
        if (candidate.canonical || !candidate.container.IsMap()) {
          continue;
        }
        if (preserve_public_property && !candidate.private_property && candidate.key == "max-output-width")
          continue;
        if (candidate.effective_rank <= winner->effective_rank)
          candidate.container.remove(candidate.key);
      }
    };
    if (!value.has_value()) {
      stitcher_properties.remove("max-output-width");
      remove_lower_ranked_aliases(false);
    } else if (winner->private_property && winner->rank < 1) {
      for (MaxOutputWidthCandidate& candidate : max_output_width_candidates) {
        if (&candidate != winner && !candidate.canonical && candidate.container.IsMap() &&
            candidate.effective_rank <= winner->effective_rank) {
          candidate.container.remove(candidate.key);
        }
      }
    } else {
      stitcher_properties["max-output-width"] = *value;
      if (winner->rank >= 1)
        explicit_value_ranks_["pipeline.hmstitcher.properties.max-output-width"] = winner->rank;
      remove_lower_ranked_aliases(true);
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::map_common_config_keys() {
  YAML::Node pipeline = config_["pipeline"];
  if (!pipeline.IsMap())
    return absl::OkStatus();

  auto canonical_source = [&](const std::string& source_path,
                              const std::string& destination_path,
                              const YAML::Node& destination,
                              bool required) -> absl::StatusOr<std::optional<YAML::Node>> {
    const std::optional<YAML::Node> source = get_node(config_, source_path);
    if (!source.has_value() || !source->IsDefined()) {
      if (required)
        return absl::InvalidArgumentError("Effective baseline is missing supported key " + source_path);
      return std::nullopt;
    }
    const int source_rank = std::max(0, explicit_value_rank(source_path));
    const int destination_rank = explicit_value_rank(destination_path);
    if (destination_rank >= source_rank && destination_rank >= 1)
      return std::nullopt;
    if (destination.IsDefined() && !destination.IsNull() && source_rank == 0 && destination_rank < 0)
      return std::nullopt;
    return YAML::Clone(*source);
  };

  auto map_bool = [&](const std::string& source_path,
                      const std::string& destination_path,
                      YAML::Node destination,
                      const char* key,
                      bool invert = false) -> absl::Status {
    std::optional<YAML::Node> source;
    HM_ASSIGN_OR_RETURN(source, canonical_source(source_path, destination_path, destination[key], true));
    if (!source.has_value())
      return absl::OkStatus();
    if ((*source).IsNull() || !(*source).IsScalar())
      return absl::InvalidArgumentError(source_path + " must be a non-null boolean");
    try {
      const bool value = (*source).as<bool>();
      destination[key] = (invert ? !value : value) ? 1 : 0;
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + source_path + ": " + error.what());
    }
    return absl::OkStatus();
  };

  auto map_bool_or = [&](const std::string& first_source_path,
                         const std::string& second_source_path,
                         const std::string& destination_path,
                         YAML::Node destination,
                         const char* key) -> absl::Status {
    const std::optional<YAML::Node> first = get_node(config_, first_source_path);
    const std::optional<YAML::Node> second = get_node(config_, second_source_path);
    if (!first.has_value() || !first->IsDefined())
      return absl::InvalidArgumentError("Effective baseline is missing supported key " + first_source_path);
    if (!second.has_value() || !second->IsDefined())
      return absl::InvalidArgumentError("Effective baseline is missing supported key " + second_source_path);

    const int first_rank = std::max(0, explicit_value_rank(first_source_path));
    const int second_rank = std::max(0, explicit_value_rank(second_source_path));
    const int destination_rank = explicit_value_rank(destination_path);
    const int maximum_source_rank = std::max(first_rank, second_rank);
    if (destination_rank >= maximum_source_rank && destination_rank >= 1)
      return absl::OkStatus();
    if (destination[key].IsDefined() && !destination[key].IsNull() && maximum_source_rank == 0 &&
        destination_rank < 0) {
      return absl::OkStatus();
    }

    auto parse = [](const YAML::Node& value, const std::string& path) -> absl::StatusOr<bool> {
      if (value.IsNull() || !value.IsScalar())
        return absl::InvalidArgumentError(path + " must be a non-null boolean");
      try {
        return value.as<bool>();
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid " + path + ": " + error.what());
      }
    };
    bool first_value = false;
    bool second_value = false;
    HM_ASSIGN_OR_RETURN(first_value, parse(*first, first_source_path));
    HM_ASSIGN_OR_RETURN(second_value, parse(*second, second_source_path));
    const bool mapped_value = first_value || second_value;
    const int mapped_rank =
        mapped_value ? std::max(first_value ? first_rank : -1, second_value ? second_rank : -1) : maximum_source_rank;
    if (destination_rank >= mapped_rank && destination_rank >= 1)
      return absl::OkStatus();
    if (destination[key].IsDefined() && !destination[key].IsNull() && mapped_rank == 0 && destination_rank < 0)
      return absl::OkStatus();
    destination[key] = mapped_value ? 1 : 0;
    return absl::OkStatus();
  };

  const std::optional<YAML::Node> configured_video_converter = get_node(config_, "runtime.video_converter");
  if (pipeline["application"].IsMap() ||
      (configured_video_converter.has_value() && configured_video_converter->IsDefined())) {
    if (!pipeline["application"].IsDefined() || pipeline["application"].IsNull()) {
      pipeline["application"] = YAML::Node(YAML::NodeType::Map);
    } else if (!pipeline["application"].IsMap()) {
      return absl::InvalidArgumentError("pipeline.application must be a map");
    }
    YAML::Node app = pipeline["application"];
    const int dashed_rank = explicit_value_rank("pipeline.application.video-converter");
    const int underscored_rank = explicit_value_rank("pipeline.application.video_converter");
    if (app["video_converter"].IsDefined() && (!app["video-converter"].IsDefined() || underscored_rank > dashed_rank)) {
      app["video-converter"] = YAML::Clone(app["video_converter"]);
      if (underscored_rank >= 0)
        explicit_value_ranks_["pipeline.application.video-converter"] = underscored_rank;
    }

    std::optional<YAML::Node> video_converter;
    HM_ASSIGN_OR_RETURN(
        video_converter,
        canonical_source(
            "runtime.video_converter", "pipeline.application.video-converter", app["video-converter"], true));
    if (video_converter.has_value()) {
      std::string element_name;
      HM_ASSIGN_OR_RETURN(element_name, validated_video_converter_element(*video_converter, "runtime.video_converter"));
      app["video-converter"] = element_name;
      app.remove("video_converter");
      const int source_rank = explicit_value_rank("runtime.video_converter");
      if (source_rank >= 1)
        explicit_value_ranks_["pipeline.application.video-converter"] = source_rank;
    } else if (app["video-converter"].IsDefined()) {
      std::string element_name;
      HM_ASSIGN_OR_RETURN(
          element_name,
          validated_video_converter_element(app["video-converter"], "pipeline.application.video-converter"));
      app["video-converter"] = element_name;
      app.remove("video_converter");
    }
  }

  if (pipeline["hmstitcher"].IsMap()) {
    YAML::Node stitcher = pipeline["hmstitcher"];
    if (!stitcher["properties"].IsDefined() || stitcher["properties"].IsNull()) {
      stitcher["properties"] = YAML::Node(YAML::NodeType::Map);
    } else if (!stitcher["properties"].IsMap()) {
      return absl::InvalidArgumentError("pipeline.hmstitcher.properties must be a map");
    }
    YAML::Node stitcher_properties = stitcher["properties"];
    HM_RETURN_IF_ERROR(map_bool("stitching.enabled", "pipeline.hmstitcher.enable", stitcher, "enable"));
    hm::program::RankedMinimizeBlendSettings minimize;
    HM_ASSIGN_OR_RETURN(
        minimize,
        hm::program::ResolveProgramMinimizeBlendSettings(
            {recording_config_layers_["baseline"], recording_config_layers_["user"], recording_config_layers_["game"]},
            config_,
            explicit_value_ranks_));
    for (const char* key : {"minimize-blend", "minimize_blend"}) {
      stitcher.remove(key);
      if (stitcher["private-properties"].IsMap())
        stitcher["private-properties"].remove(key);
    }
    stitcher["minimize-blend"] = minimize.enabled ? 1 : 0;
    explicit_value_ranks_["pipeline.hmstitcher.minimize-blend"] = minimize.rank;
    HM_RETURN_IF_ERROR(map_stitch_max_output_width());

    std::optional<YAML::Node> dtype;
    HM_ASSIGN_OR_RETURN(
        dtype,
        canonical_source(
            "stitching.dtype",
            "pipeline.hmstitcher.stitch-compute-precision",
            stitcher["stitch-compute-precision"],
            true));
    if (dtype.has_value()) {
      if ((*dtype).IsNull() || !(*dtype).IsScalar())
        return absl::InvalidArgumentError("stitching.dtype must be float32 or float16");
      const std::string value = (*dtype).as<std::string>();
      if (value == "float32" || value == "fp32")
        stitcher["stitch-compute-precision"] = "fp32";
      else if (value == "float16" || value == "fp16" || value == "half")
        stitcher["stitch-compute-precision"] = "fp16";
      else
        return absl::InvalidArgumentError("stitching.dtype must be float32 or float16");
    }

    // Resolve each spelling in its explicit layer before validating the winner. Private
    // properties are serialized last by the bin builder, so leaving a losing alias there
    // would bypass both CLI precedence and validation.
    hm::program::RankedBlendSettings blend;
    HM_ASSIGN_OR_RETURN(
        blend,
        hm::program::ResolveProgramBlendSettings(
            {recording_config_layers_["baseline"], recording_config_layers_["user"], recording_config_layers_["game"]},
            config_,
            explicit_value_ranks_));
    const auto parsed_blend = hm::stitching::ParseBlendMode(blend.settings.mode);
    HM_RETURN_IF_ERROR(parsed_blend.status());
    for (const char* key : {"blend-mode", "blend_mode", "blend-feather-fraction", "blend_feather_fraction"}) {
      stitcher.remove(key);
      if (stitcher["private-properties"].IsMap())
        stitcher["private-properties"].remove(key);
    }
    stitcher["blend-mode"] = hm::stitching::BlendModeName(*parsed_blend);
    stitcher["blend-feather-fraction"] = blend.settings.feather_fraction;
    // Startup maps twice. Retain ownership after removing the original CLI aliases so
    // a later pass cannot reclassify the normalized values as structural defaults.
    explicit_value_ranks_["pipeline.hmstitcher.blend-mode"] = blend.mode_rank;
    explicit_value_ranks_["pipeline.hmstitcher.blend-feather-fraction"] = blend.feather_rank;

    // Promote the highest-ranked legacy canonical spelling before mapping it
    // to the native stitcher property.
    const char* canonical_rotation_path = "stitching.post_stitch_rotate_degrees";
    int rotation_rank = explicit_value_rank(canonical_rotation_path);
    std::optional<YAML::Node> rotation = get_node(config_, canonical_rotation_path);
    for (const char* alias : {
             "stitching.stitch_rotate_degrees",
             "stitching.stitch-rotate-degrees",
             "game.stitching.post_stitch_rotate_degrees",
             "game.stitching.stitch_rotate_degrees",
             "game.stitching.stitch-rotate-degrees",
         }) {
      const int alias_rank = explicit_value_rank(alias);
      const std::optional<YAML::Node> alias_value = get_node(config_, alias);
      if (alias_value.has_value() && alias_rank > rotation_rank) {
        rotation = YAML::Clone(*alias_value);
        rotation_rank = alias_rank;
      }
    }
    if (rotation.has_value() && rotation_rank >= 0) {
      config_["stitching"]["post_stitch_rotate_degrees"] = YAML::Clone(*rotation);
      explicit_value_ranks_[canonical_rotation_path] = rotation_rank;
    }
    const int dashed_rank = explicit_value_rank("pipeline.hmstitcher.post-stitch-rotate-degrees");
    const int underscored_rank = explicit_value_rank("pipeline.hmstitcher.post_stitch_rotate_degrees");
    if (stitcher["post_stitch_rotate_degrees"].IsDefined() &&
        (!stitcher["post-stitch-rotate-degrees"].IsDefined() || underscored_rank > dashed_rank)) {
      stitcher["post-stitch-rotate-degrees"] = YAML::Clone(stitcher["post_stitch_rotate_degrees"]);
      if (underscored_rank >= 0)
        explicit_value_ranks_["pipeline.hmstitcher.post-stitch-rotate-degrees"] = underscored_rank;
    }
    std::optional<YAML::Node> mapped_rotation;
    HM_ASSIGN_OR_RETURN(
        mapped_rotation,
        canonical_source(
            canonical_rotation_path,
            "pipeline.hmstitcher.post-stitch-rotate-degrees",
            stitcher["post-stitch-rotate-degrees"],
            false));
    if (mapped_rotation.has_value()) {
      if ((*mapped_rotation).IsNull()) {
        stitcher.remove("post-stitch-rotate-degrees");
        stitcher.remove("post_stitch_rotate_degrees");
      } else {
        if (!(*mapped_rotation).IsScalar())
          return absl::InvalidArgumentError("stitching.post_stitch_rotate_degrees must be null or numeric");
        try {
          const double value = (*mapped_rotation).as<double>();
          if (!std::isfinite(value))
            return absl::InvalidArgumentError("stitching.post_stitch_rotate_degrees must be finite");
          stitcher["post-stitch-rotate-degrees"] = value;
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError(
              "Invalid stitching.post_stitch_rotate_degrees: " + std::string(error.what()));
        }
      }
    }
  }

  // Drawing preferences preserve normal explicit-layer precedence and never
  // enable models. Null suppresses optional canonical mapping, retaining native.
  if (!pipeline["player-analytics"] || pipeline["player-analytics"].IsNull())
    pipeline["player-analytics"] = YAML::Node(YAML::NodeType::Map);
  if (pipeline["player-analytics"].IsMap()) {
    YAML::Node analytics = pipeline["player-analytics"];
    for (const auto& [canonical, native] :
         {std::pair<const char*, const char*>("plot.plot_pose", "draw-pose"),
          {"plot.plot_jersey_numbers", "draw-jerseys"},
          {"plot.plot_actions", "draw-actions"},
          {"plot.plot_teams", "draw-teams"}}) {
      std::optional<YAML::Node> source;
      HM_ASSIGN_OR_RETURN(
          source,
          canonical_source(canonical, std::string("pipeline.player-analytics.") + native, analytics[native], true));
      if (!source || source->IsNull())
        continue;
      try {
        analytics[native] = source->as<bool>() ? 1 : 0;
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(std::string("Invalid ") + canonical + ": " + error.what());
      }
    }
    // Which sweater the home side wore belongs to the game, not to the
    // analytics block, so it is mapped rather than duplicated. Null is the
    // honest answer "nobody said", and leaving the native key unset is how
    // that reaches the overlay as DARK/LIGHT instead of a guessed side.
    {
      std::optional<YAML::Node> source;
      HM_ASSIGN_OR_RETURN(
          source,
          canonical_source(
              "game.home_is_dark", "pipeline.player-analytics.home-is-dark", analytics["home-is-dark"], true));
      if (source && !source->IsNull()) {
        // 1/0 as well as true/false: that is the spelling every mapped flag is
        // written in, and ParseConfig accepts it, so rejecting it here would
        // let a game config validate in the UI and then abort the run.
        if (!source->IsScalar())
          return absl::InvalidArgumentError("game.home_is_dark must be a boolean or 0/1");
        const std::string value = source->Scalar();
        if (value == "null" || value == "~") {
          // A CLI override is always a string, so this is how a run says
          // nobody named the sides. Leave the native key unset, which is the
          // same thing a YAML null means.
          analytics.remove("home-is-dark");
        } else if (value == "1" || value == "0") {
          analytics["home-is-dark"] = value == "1" ? 1 : 0;
        } else {
          try {
            analytics["home-is-dark"] = source->as<bool>() ? 1 : 0;
          } catch (const YAML::Exception& error) {
            return absl::InvalidArgumentError(std::string("Invalid game.home_is_dark: ") + error.what());
          }
        }
      }
    }
    // Team affiliation carries no compiled-in tuning for its clustering: the
    // clusterer refuses to run without those values and ParseConfig refuses to
    // build a config that omits them, so the baseline is the only place the
    // shipped behavior is stated. `model` is the exception -- its default is
    // the catalog's, because a model id is an asset identity rather than a
    // tuning knob. Structural YAML still wins at the same explicit layer.
    if (!analytics["team"] || analytics["team"].IsNull())
      analytics["team"] = YAML::Node(YAML::NodeType::Map);
    if (!analytics["team"].IsMap())
      return absl::InvalidArgumentError("pipeline.player-analytics.team must be a mapping");
    YAML::Node team = analytics["team"];
    HM_RETURN_IF_ERROR(map_bool("team.enabled", "pipeline.player-analytics.team.enable", team, "enable"));
    for (const auto& [canonical, native] : player_analytics::kTeamCanonicalKeys) {
      const std::string canonical_path = std::string("team.") + canonical;
      std::optional<YAML::Node> source;
      HM_ASSIGN_OR_RETURN(
          source,
          canonical_source(
              canonical_path, std::string("pipeline.player-analytics.team.") + native, team[native], true));
      if (!source || source->IsNull())
        continue;
      if (!source->IsScalar())
        return absl::InvalidArgumentError(canonical_path + " must be a scalar");
      team[native] = source->Scalar();
    }
  }

  if (pipeline["hmplaycropper"].IsMap()) {
    YAML::Node cropper = pipeline["hmplaycropper"];
    HM_RETURN_IF_ERROR(
        map_bool("apply_camera.crop_output_image", "pipeline.hmplaycropper.no-crop", cropper, "no-crop", true));
    HM_RETURN_IF_ERROR(map_bool_or(
        "plot.debug_play_tracker",
        "plot.plot_moving_boxes",
        "pipeline.hmplaycropper.plot-play-tracking",
        cropper,
        "plot-play-tracking"));
    HM_RETURN_IF_ERROR(map_bool_or(
        "plot.debug_play_tracker",
        "plot.plot_individual_player_tracking",
        "pipeline.hmplaycropper.plot-player-tracking",
        cropper,
        "plot-player-tracking"));
  }

  if (pipeline["ds-playtracker"].IsMap()) {
    YAML::Node tracker = pipeline["ds-playtracker"];
    HM_RETURN_IF_ERROR(map_bool_or(
        "plot.debug_play_tracker", "plot.plot_moving_boxes", "pipeline.ds-playtracker.draw", tracker, "draw"));
  }

  if (pipeline["ds-fieldmask"].IsMap()) {
    YAML::Node fieldmask = pipeline["ds-fieldmask"];
    if (!fieldmask["properties"].IsMap())
      fieldmask["properties"] = YAML::Node(YAML::NodeType::Map);
    YAML::Node properties = fieldmask["properties"];
    for (const auto& [canonical_key, native_key] : {
             std::pair<const char*, const char*>(
                 "raise_bbox_center_by_height_ratio", "raise-bbox-center-by-height-ratio"),
             std::pair<const char*, const char*>(
                 "lower_bbox_bottom_by_height_ratio", "lower-bbox-bottom-by-height-ratio"),
         }) {
      const std::string source_path = std::string("ice_boundaries.") + canonical_key;
      const std::string destination_path = std::string("pipeline.ds-fieldmask.properties.") + native_key;
      std::optional<YAML::Node> source;
      HM_ASSIGN_OR_RETURN(source, canonical_source(source_path, destination_path, properties[native_key], true));
      if (!source.has_value())
        continue;
      if ((*source).IsNull() || !(*source).IsScalar())
        return absl::InvalidArgumentError(source_path + " must be a finite number");
      try {
        const double value = (*source).as<double>();
        if (!std::isfinite(value))
          return absl::InvalidArgumentError(source_path + " must be finite");
        properties[native_key] = value;
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid " + source_path + ": " + error.what());
      }
    }
  }

  for (const auto& entry : pipeline) {
    const std::string section_name = entry.first.as<std::string>();
    YAML::Node sink = entry.second;
    if (!absl::StartsWith(section_name, "sink") || !sink.IsMap() || !sink["type"].IsScalar())
      continue;
    int sink_type = 0;
    try {
      sink_type = sink["type"].as<int>();
    } catch (const YAML::Exception&) {
      continue;
    }
    const std::string sink_path = "pipeline." + section_name + ".";
    // Both derived Program copies resize inside their own branch, so both
    // select a scaling filter the same way; only the canonical key differs.
    if (sink_type == sink_schema::kEncodeProgram4KFile || sink_type == sink_schema::kEncodeProgramMobileFile) {
      const char* const kCanonicalPath = sink_type == sink_schema::kEncodeProgram4KFile
          ? "video_out.program_4k_interpolation"
          : "video_out.program_mobile.interpolation";
      constexpr const char* kNativeKey = "interpolation-method";
      const std::string destination_path = sink_path + kNativeKey;
      std::optional<YAML::Node> interpolation;
      HM_ASSIGN_OR_RETURN(interpolation, canonical_source(kCanonicalPath, destination_path, sink[kNativeKey], true));
      const YAML::Node selected = interpolation.has_value() ? *interpolation : sink[kNativeKey];
      if (!selected.IsDefined() || selected.IsNull() || !selected.IsScalar()) {
        return absl::InvalidArgumentError(
            std::string(interpolation.has_value() ? kCanonicalPath : destination_path) +
            " must be default, nearest, bilinear, algo1-algo4, cubic/bicubic, super, lanczos, nicest, or 0-6");
      }
      const std::string value = selected.as<std::string>();
      const std::optional<gint> parsed = interpolation_method_from_string(value);
      if (!parsed.has_value()) {
        return absl::InvalidArgumentError(
            "Invalid " + std::string(interpolation.has_value() ? kCanonicalPath : destination_path) + ": " + value);
      }
      sink[kNativeKey] = *parsed;
      if (interpolation.has_value()) {
        const int source_rank = explicit_value_rank(kCanonicalPath);
        if (source_rank >= 1)
          explicit_value_ranks_[destination_path] = source_rank;
      }
    }
    if (sink_type == sink_schema::kEncodeProgramMobileFile) {
      // Mobile is a distribution format, including when an older preset says HEVC.
      sink["codec"] = sink_schema::kCodecH264;
      sink["enc-type"] = sink_schema::kHardwareEncoder;
      sink["profile"] = 4; // H.264 High, 8-bit 4:2:0.
      // Size and bitrate are the whole point of this route, so unlike the
      // other archives it takes none of them from the camera or from a
      // structural fallback. Each one resolves from the baseline and fails
      // closed; keyframe-interval needs the source frame rate and is resolved
      // later, in configure_encode_file_outputs.
      const std::pair<const char*, const char*> mapped[] = {
          {"video_out.program_mobile.max_width", "max-output-width"},
          {"video_out.program_mobile.max_height", "max-output-height"},
          {"video_out.program_mobile.bitrate", "bitrate"},
      };
      for (const auto& [canonical, native] : mapped) {
        const std::string destination_path = sink_path + native;
        std::optional<YAML::Node> source;
        HM_ASSIGN_OR_RETURN(source, canonical_source(canonical, destination_path, sink[native], true));
        if (!source.has_value())
          continue;
        if (!source->IsScalar())
          return absl::InvalidArgumentError(std::string(canonical) + " must be a positive integer");
        try {
          const int64_t value = source->as<int64_t>();
          if (value <= 0 || value > G_MAXINT)
            return absl::InvalidArgumentError(
                std::string(canonical) + " must fit a positive native integer: " + source->Scalar());
          sink[native] = value;
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError("Invalid " + std::string(canonical) + ": " + error.what());
        }
        const int source_rank = explicit_value_rank(canonical);
        if (source_rank >= 1)
          explicit_value_ranks_[destination_path] = source_rank;
      }
    }
    if (sink_type != sink_schema::kEncodeFile)
      continue;

    std::optional<YAML::Node> bitrate;
    HM_ASSIGN_OR_RETURN(bitrate, canonical_source("video_out.bit_rate", sink_path + "bitrate", sink["bitrate"], true));
    if (bitrate.has_value() && bitrate->IsNull()) {
      sink.remove("bitrate");
    } else if (bitrate.has_value()) {
      if (!(*bitrate).IsScalar())
        return absl::InvalidArgumentError("video_out.bit_rate must be null or a positive integer");
      try {
        const int64_t value = (*bitrate).as<int64_t>();
        if (value <= 0 || value > G_MAXINT)
          return absl::InvalidArgumentError("video_out.bit_rate must fit a positive native encoder bitrate");
        sink["bitrate"] = value;
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid video_out.bit_rate: " + std::string(error.what()));
      }
    }

    std::optional<YAML::Node> output_path;
    HM_ASSIGN_OR_RETURN(
        output_path,
        canonical_source("video_out.output_video_path", sink_path + "output-file", sink["output-file"], false));
    if (output_path.has_value()) {
      if ((*output_path).IsNull()) {
        if (explicit_value_rank("video_out.output_video_path") >= 1)
          sink.remove("output-file");
      } else {
        if (!(*output_path).IsScalar() || (*output_path).as<std::string>().empty())
          return absl::InvalidArgumentError("video_out.output_video_path must be null or a non-empty path");
        sink["output-file"] = (*output_path).as<std::string>();
      }
    }

    for (const auto& [canonical_key, native_key] : {
             std::pair<const char*, const char*>("output_width", "width"),
             std::pair<const char*, const char*>("output_height", "height"),
         }) {
      const std::string source_path = std::string("video_out.") + canonical_key;
      const std::string destination_path = sink_path + native_key;
      std::optional<YAML::Node> dimension;
      HM_ASSIGN_OR_RETURN(dimension, canonical_source(source_path, destination_path, sink[native_key], false));
      if (!dimension.has_value())
        continue;
      const int source_rank = explicit_value_rank(source_path);
      if ((*dimension).IsNull() || ((*dimension).IsScalar() && (*dimension).as<std::string>() == "auto")) {
        if (source_rank >= 1)
          sink.remove(native_key);
        continue;
      }
      if (!(*dimension).IsScalar())
        return absl::InvalidArgumentError(source_path + " must be auto, null, or a positive integer");
      try {
        const int value = (*dimension).as<int>();
        if (value <= 0)
          return absl::InvalidArgumentError(source_path + " must be auto, null, or a positive integer");
        sink[native_key] = value;
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid " + source_path + ": " + error.what());
      }
    }
  }

  const std::optional<YAML::Node> fixed_edge_rotation = get_node(config_, "rink.camera.fixed_edge_rotation_angle");
  if (!fixed_edge_rotation.has_value() || !fixed_edge_rotation->IsDefined())
    return absl::InvalidArgumentError(
        "Effective baseline is missing supported key rink.camera.fixed_edge_rotation_angle");
  auto validate_fixed_edge_value = [](const YAML::Node& value, const std::string& path) -> absl::Status {
    if (!value.IsScalar())
      return absl::InvalidArgumentError(path + " must be numeric");
    try {
      if (!std::isfinite(value.as<double>()))
        return absl::InvalidArgumentError(path + " must be finite");
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + path + ": " + error.what());
    }
    return absl::OkStatus();
  };
  if (!fixed_edge_rotation->IsNull()) {
    if (fixed_edge_rotation->IsSequence()) {
      if (fixed_edge_rotation->size() != 2)
        return absl::InvalidArgumentError("rink.camera.fixed_edge_rotation_angle must be numeric or [left, right]");
      HM_RETURN_IF_ERROR(
          validate_fixed_edge_value((*fixed_edge_rotation)[0], "rink.camera.fixed_edge_rotation_angle[0]"));
      HM_RETURN_IF_ERROR(
          validate_fixed_edge_value((*fixed_edge_rotation)[1], "rink.camera.fixed_edge_rotation_angle[1]"));
    } else {
      HM_RETURN_IF_ERROR(validate_fixed_edge_value(*fixed_edge_rotation, "rink.camera.fixed_edge_rotation_angle"));
    }
  }
  stitching::MappingBackend crop_rotation_backend;
  HM_ASSIGN_OR_RETURN(
      crop_rotation_backend,
      stitching::ParseMappingBackend(get_node_value(config_, "stitching.mapping_backend", std::string("nona"))));
  bool suppress_crop_rotation = false;
  if (crop_rotation_backend == stitching::MappingBackend::kNona) {
    stitching::StitchProjectionFraming framing;
    HM_ASSIGN_OR_RETURN(framing, stitching::read_stitch_projection_framing(config_));
    suppress_crop_rotation = framing.has_leveling_rotation();
  }
  for (const char* stage : {"hmplaycropper", "ds-playtracker"}) {
    YAML::Node stage_config = pipeline[stage];
    if (!stage_config.IsMap())
      continue;
    if (suppress_crop_rotation) {
      // NONA already levels the camera rays. A second, position-dependent tilt
      // must be disabled in both the cropper and the tracker's matching geometry.
      // Generic property bags are applied after the typed native properties.
      for (const char* key :
           {"fixed-edge-rotation-angle", "fixed-edge-rotation-angle-left", "fixed-edge-rotation-angle-right"}) {
        stage_config[key] = 0.0;
        std::string legacy_key(key);
        std::replace(legacy_key.begin(), legacy_key.end(), '-', '_');
        stage_config.remove(legacy_key);
        for (const char* bag : {"properties", "private-properties"}) {
          YAML::Node properties = stage_config[bag];
          if (properties.IsMap()) {
            properties.remove(key);
            properties.remove(legacy_key);
          }
        }
      }
      continue;
    }
    const std::string prefix = std::string("pipeline.") + stage + ".";
    const int source_rank = std::max(0, explicit_value_rank("rink.camera.fixed_edge_rotation_angle"));
    auto may_replace = [&](const char* key) {
      const int destination_rank = explicit_value_rank(prefix + key);
      return destination_rank < source_rank &&
          !(destination_rank < 0 && source_rank == 0 && stage_config[key].IsDefined());
    };
    if (fixed_edge_rotation->IsNull()) {
      if (source_rank >= 1) {
        for (const char* key : {
                 "fixed-edge-rotation-angle",
                 "fixed-edge-rotation-angle-left",
                 "fixed-edge-rotation-angle-right",
             }) {
          if (may_replace(key))
            stage_config.remove(key);
        }
      }
    } else if (fixed_edge_rotation->IsSequence()) {
      const char* generic_key = "fixed-edge-rotation-angle";
      const int generic_rank = explicit_value_rank(prefix + generic_key);
      const bool generic_native_wins = !may_replace(generic_key);
      if (generic_native_wins) {
        // The native parser applies the generic property before side-specific
        // properties. A winning generic value therefore owns both sides; any
        // lower-ranked side values must be removed rather than allowed to
        // override it by parser order.
        if (generic_rank >= 1) {
          for (const char* side_key : {"fixed-edge-rotation-angle-left", "fixed-edge-rotation-angle-right"}) {
            if (explicit_value_rank(prefix + side_key) < generic_rank)
              stage_config.remove(side_key);
          }
        }
        continue;
      }
      stage_config.remove(generic_key);
      if (may_replace("fixed-edge-rotation-angle-left"))
        stage_config["fixed-edge-rotation-angle-left"] = (*fixed_edge_rotation)[0];
      if (may_replace("fixed-edge-rotation-angle-right"))
        stage_config["fixed-edge-rotation-angle-right"] = (*fixed_edge_rotation)[1];
    } else if (fixed_edge_rotation->IsScalar()) {
      if (may_replace("fixed-edge-rotation-angle"))
        stage_config["fixed-edge-rotation-angle"] = YAML::Clone(*fixed_edge_rotation);
      if (source_rank >= 1) {
        if (may_replace("fixed-edge-rotation-angle-left"))
          stage_config.remove("fixed-edge-rotation-angle-left");
        if (may_replace("fixed-edge-rotation-angle-right"))
          stage_config.remove("fixed-edge-rotation-angle-right");
      }
    } else {
      return absl::InvalidArgumentError("rink.camera.fixed_edge_rotation_angle must be numeric or [left, right]");
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::apply_supported_baseline_mappings() {
  HM_RETURN_IF_ERROR(map_common_config_keys());
  YAML::Node pipeline = config_["pipeline"];
  if (pipeline.IsMap())
    HM_RETURN_IF_ERROR(apply_scoreboard_perspective(pipeline));
  return absl::OkStatus();
}

namespace {

constexpr size_t kPlaytrackerRuntimeRetentionCount = 8;
constexpr auto kPlaytrackerRuntimeGracePeriod = std::chrono::hours(24);

fs::path playtracker_runtime_directory(const fs::path& game_dir) {
  if (const auto managed_work = hm::publication::EnvironmentWorkingDirectory(); !managed_work.empty())
    return managed_work / "playtracker-runtime";
  if (!game_dir.empty())
    return hm::game_storage::StatePath(game_dir, "hstream-runtime");
  if (const char* runtime_root = std::getenv("XDG_RUNTIME_DIR"); runtime_root && *runtime_root) {
    const fs::path configured(runtime_root);
    if (configured.is_absolute())
      return configured / "hstream";
  }
  std::error_code error;
  fs::path temporary = fs::temp_directory_path(error);
  if (error)
    temporary = "/tmp";
  return temporary / ("hstream-" + std::to_string(::getuid()));
}

absl::StatusOr<int> acquire_playtracker_runtime_lock(const fs::path& path) {
  // The YAML file itself is the lock object. Cleanup verifies inode identity
  // after locking, so an opener racing an unlink will retry the published path
  // instead of retaining a lock on an unreachable inode.
  for (int attempt = 0; attempt < 4; ++attempt) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
      if (errno == ENOENT)
        continue;
      return absl::InternalError(
          "Could not open playtracker runtime config " + path.string() + ": " + std::strerror(errno));
    }
    if (::flock(fd, LOCK_SH) != 0) {
      const int saved_errno = errno;
      ::close(fd);
      return absl::InternalError(
          "Could not lock playtracker runtime config " + path.string() + ": " + std::strerror(saved_errno));
    }
    struct stat opened_stat{};
    struct stat path_stat{};
    const bool current_inode = ::fstat(fd, &opened_stat) == 0 && ::lstat(path.c_str(), &path_stat) == 0 &&
        opened_stat.st_dev == path_stat.st_dev && opened_stat.st_ino == path_stat.st_ino &&
        S_ISREG(opened_stat.st_mode);
    if (current_inode)
      return fd;
    ::close(fd);
  }
  return absl::UnavailableError("Playtracker runtime config changed repeatedly while acquiring its reader lock");
}

absl::Status prune_playtracker_runtime_configs(const fs::path& runtime_dir, const fs::path& current_path) {
  struct Candidate {
    fs::path path;
    fs::file_time_type modified;
  };
  std::vector<Candidate> candidates;
  const std::regex generated_name(R"(^play_tracker_config-[0-9a-f]+\.yaml$)");
  std::error_code error;
  for (fs::directory_iterator it(runtime_dir, error), end; !error && it != end; it.increment(error)) {
    const fs::path path = it->path();
    if (!std::regex_match(path.filename().string(), generated_name) || !it->is_regular_file(error)) {
      error.clear();
      continue;
    }
    const fs::file_time_type modified = fs::last_write_time(path, error);
    if (error) {
      error.clear();
      continue;
    }
    candidates.push_back({path, modified});
  }
  if (error)
    return absl::InternalError("Could not inspect playtracker runtime configs: " + error.message());
  std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) {
    return left.modified > right.modified;
  });
  const fs::file_time_type stale_before = fs::file_time_type::clock::now() - kPlaytrackerRuntimeGracePeriod;
  for (size_t index = 0; index < candidates.size(); ++index) {
    const Candidate& candidate = candidates[index];
    if (candidate.path == current_path || index < kPlaytrackerRuntimeRetentionCount ||
        candidate.modified > stale_before) {
      continue;
    }
    const int fd = ::open(candidate.path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
      if (errno == ENOENT)
        continue;
      return absl::InternalError(
          "Could not inspect stale playtracker runtime config " + candidate.path.string() + ": " +
          std::strerror(errno));
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
      const int saved_errno = errno;
      ::close(fd);
      if (saved_errno == EWOULDBLOCK || saved_errno == EAGAIN)
        continue;
      return absl::InternalError(
          "Could not lock stale playtracker runtime config " + candidate.path.string() + ": " +
          std::strerror(saved_errno));
    }
    struct stat opened_stat{};
    struct stat path_stat{};
    const bool current_inode = ::fstat(fd, &opened_stat) == 0 && ::lstat(candidate.path.c_str(), &path_stat) == 0 &&
        opened_stat.st_dev == path_stat.st_dev && opened_stat.st_ino == path_stat.st_ino &&
        S_ISREG(opened_stat.st_mode);
    if (current_inode && ::unlink(candidate.path.c_str()) != 0 && errno != ENOENT) {
      const int saved_errno = errno;
      ::close(fd);
      return absl::InternalError(
          "Could not remove stale playtracker runtime config " + candidate.path.string() + ": " +
          std::strerror(saved_errno));
    }
    ::close(fd);
  }
  return absl::OkStatus();
}

} // namespace

absl::Status Configurator::materialize_playtracker_config(
    YAML::Node& pipeline,
    const fs::path& game_dir,
    const fs::path& pipeline_config_dir) {
  YAML::Node section = pipeline["ds-playtracker"];
  if (!section.IsDefined())
    return absl::OkStatus();
  bool enabled = false;
  try {
    enabled = get_node_value(section, "enable", false);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid pipeline.ds-playtracker.enable: " + std::string(error.what()));
  }
  if (!enabled)
    return absl::OkStatus();
  // Resolve on the execution host, including exported jobs. Never freeze a
  // workstation's game path into the portable framing options.
  section["private-properties"]["rink-camera-game-directory"] = game_dir.string();
  YAML::Node configured_file = section["config-file"];
  if (!configured_file.IsScalar())
    return absl::InvalidArgumentError("pipeline.ds-playtracker.config-file must name a base YAML file");

  const int configured_file_rank = explicit_value_rank("pipeline.ds-playtracker.config-file");
  fs::path user_directory;
  if (configured_file_rank == 1) {
    user_directory = user_config_snapshot_path_.parent_path();
  }
  fs::path base_path;
  HM_ASSIGN_OR_RETURN(
      base_path,
      hm::config::ResolveReference(
          configured_file.as<std::string>(),
          configured_file_rank,
          {pipeline_config_dir, config_root_dir_, game_dir, user_directory, fs::current_path()},
          "pipeline.ds-playtracker.config-file"));

  YAML::Node base;
  try {
    base = YAML::LoadFile(base_path.string());
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(
        "Failed to load playtracker base config " + base_path.string() + ": " + error.what());
  }
  YAML::Node effective;
  const int native_base_rank = std::max(0, explicit_value_rank("pipeline.ds-playtracker.config-file"));
  HM_ASSIGN_OR_RETURN(
      effective,
      configurator_internal::build_effective_playtracker_config(
          config_, explicit_value_ranks_, native_base_rank, base));
  const std::string contents = YAML::Dump(effective) + "\n";

  uint64_t hash = 1469598103934665603ULL;
  for (const unsigned char byte : contents) {
    hash ^= byte;
    hash *= 1099511628211ULL;
  }
  std::ostringstream filename;
  filename << "play_tracker_config-" << std::hex << hash << ".yaml";
  const fs::path runtime_dir = playtracker_runtime_directory(game_dir);
  if (!game_dir.empty() && runtime_dir == hm::game_storage::StatePath(game_dir, "hstream-runtime"))
    HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(game_dir));
  std::error_code directory_error;
  fs::create_directories(runtime_dir, directory_error);
  if (directory_error) {
    return absl::InternalError(
        "Could not create playtracker runtime config directory " + runtime_dir.string() + ": " +
        directory_error.message());
  }
  const fs::path effective_path = runtime_dir / filename.str();
  const std::string effective_path_key = effective_path.string();
  if (playtracker_runtime_lock_fds_.find(effective_path_key) == playtracker_runtime_lock_fds_.end()) {
    absl::StatusOr<int> reader_lock = absl::UnavailableError("Playtracker runtime config was not published");
    for (int attempt = 0; attempt < 4 && !reader_lock.ok(); ++attempt) {
      bool already_current = false;
      {
        std::ifstream existing(effective_path, std::ios::binary);
        if (existing) {
          const std::string existing_contents(
              (std::istreambuf_iterator<char>(existing)), std::istreambuf_iterator<char>());
          already_current = existing_contents == contents;
        }
      }
      if (!already_current)
        HM_RETURN_IF_ERROR(stitching::publish_named_file(effective_path, contents));
      reader_lock = acquire_playtracker_runtime_lock(effective_path);
    }
    if (!reader_lock.ok())
      return reader_lock.status();
    playtracker_runtime_lock_fds_.emplace(effective_path_key, *reader_lock);
  }
  const absl::Status prune_status = prune_playtracker_runtime_configs(runtime_dir, effective_path);
  if (!prune_status.ok())
    std::cerr << "Warning: " << prune_status << '\n';
  section["config-file"] = effective_path.string();
  if (!game_dir.empty() && runtime_dir == hm::game_storage::StatePath(game_dir, "hstream-runtime"))
    HM_RETURN_IF_ERROR(hm::game_storage::RefreshManifest(game_dir, "playtracker-runtime"));
  return absl::OkStatus();
}

absl::Status Configurator::invalidate_rotation_dependent_cache_if_needed(const fs::path& game_dir) {
  double desired_rotation = 0.0;
  HM_ASSIGN_OR_RETURN(desired_rotation, configurator_internal::effective_stitch_output_rotation(config_));
  constexpr double kRotationEpsilon = 1e-6;
  const bool has_marker = has_node(private_config_, "stitching.generated_field_mask_post_stitch_rotate_degrees", true);
  bool should_invalidate = std::abs(desired_rotation) > kRotationEpsilon;
  if (has_marker) {
    const double generated_rotation =
        get_rotation_or_default(private_config_, "stitching.generated_field_mask_post_stitch_rotate_degrees", 0.0);
    should_invalidate = std::abs(desired_rotation - generated_rotation) > kRotationEpsilon;
  } else if (std::abs(desired_rotation) <= kRotationEpsilon) {
    const std::optional<double> previous_rotation =
        get_optional_double(private_config_, "stitching.post_stitch_rotate_degrees");
    should_invalidate = previous_rotation.has_value() && std::abs(*previous_rotation) > kRotationEpsilon;
  }
  if (!should_invalidate) {
    return absl::OkStatus();
  }

  remove_rotation_dependent_rink_cache_keys(config_);
  remove_rotation_dependent_rink_cache_keys(private_config_);
  clear_materialized_scoreboard_perspective();
  private_config_["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = desired_rotation;
  auto save_status =
      save_private_config(private_config_, active_stitching_invalidation_id_, /*remove_canvas_artifacts=*/true);
  if (!save_status.ok()) {
    if (!active_stitching_invalidation_id_.empty())
      return save_status;
    std::cerr << "Warning: failed to save post-stitch rotation cache marker: " << save_status << std::endl;
  }
  return absl::OkStatus();
}

absl::Status Configurator::invalidate_canvas_dependent_cache_if_needed(const fs::path& game_dir) {
  int max_output_width = 0;
  HM_ASSIGN_OR_RETURN(max_output_width, effective_hmstitcher_max_output_width(config_["pipeline"]));
  stitching::LockedStitchingArtifacts artifacts;
  HM_ASSIGN_OR_RETURN(artifacts, lock_current_stitching_artifacts(game_dir, static_cast<size_t>(max_output_width)));
  if (artifacts.artifact_lock) {
    return absl::OkStatus();
  }

  stitching::LockedCanvasRegenerationCheck regeneration_check;
  HM_ASSIGN_OR_RETURN(
      regeneration_check, stitching::lock_canvas_regeneration_check(game_dir.string(), max_output_width));
  if (!regeneration_check.requires_regeneration) {
    return absl::OkStatus();
  }

  std::cout << "Stitching artifacts failed reuse validation (see preceding diagnostics); clearing canvas-dependent "
               "cached rink geometry"
            << std::endl;
  remove_rotation_dependent_rink_cache_keys(config_);
  remove_rotation_dependent_rink_cache_keys(private_config_);
  clear_materialized_scoreboard_perspective();
  if (private_config_.IsDefined()) {
    // regeneration_check retains the reviewed Hugin generation until the
    // config transaction has durably removed its canvas-relative geometry and
    // stitched snapshot.
    HM_RETURN_IF_ERROR(
        save_private_config(private_config_, active_stitching_invalidation_id_, /*remove_canvas_artifacts=*/true));
  }
  return absl::OkStatus();
}

absl::StatusOr<stitching::LockedStitchingArtifacts> Configurator::lock_current_stitching_artifacts(
    const fs::path& game_dir,
    size_t max_output_width) {
  std::optional<stitching::ValidatedStitchingArtifacts> previously_validated;
  if (validated_stitching_artifacts_.has_value()) {
    previously_validated = validated_stitching_artifacts_;
  }
  auto artifacts =
      stitching::lock_preflight_stitching_artifacts(game_dir.string(), max_output_width, previously_validated);
  if (!artifacts.ok()) {
    validated_stitching_artifacts_.reset();
    return artifacts.status();
  }
  if (artifacts->artifact_lock) {
    validated_stitching_artifacts_ = stitching::ValidatedStitchingArtifacts{
        .canvas_size = artifacts->canvas_size,
        .generation_id = artifacts->generation_id,
        .artifact_revision = artifacts->artifact_revision,
        .content_validated = artifacts->content_validated,
        .max_output_width = max_output_width,
        .max_canvas_dimension = stitching::live_stitch_max_canvas_dimension(),
    };
  } else {
    validated_stitching_artifacts_.reset();
  }
  return artifacts;
}

void Configurator::clear_materialized_scoreboard_perspective() {
  if (!scoreboard_perspective_materialized_from_rink_)
    return;
  YAML::Node playcropper = config_["pipeline"]["hmplaycropper"];
  if (playcropper.IsMap())
    playcropper.remove("scoreboard-perspective-polygon");
  scoreboard_perspective_materialized_from_rink_ = false;
}

absl::Status Configurator::apply_scoreboard_perspective(YAML::Node& pipeline) {
  scoreboard_perspective_materialized_from_rink_ = false;
  if (!pipeline["hmplaycropper"].IsDefined()) {
    return absl::OkStatus();
  }
  const auto camera = get_node(config_, "rink.scoreboard.camera");
  if (!camera || !camera->IsMap() || !(*camera)["enabled"].IsScalar())
    return absl::InvalidArgumentError("Effective baseline is missing rink.scoreboard.camera.enabled");
  auto private_properties = pipeline["hmplaycropper"]["private-properties"];
  if ((*camera)["enabled"].as<bool>()) {
    YAML::Node prepared;
    prepared["camera"] = YAML::Clone(*camera);
    prepared["resize_filter"] = config_["rink"]["scoreboard"]["resize_filter"];
    prepared["sharpen_amount"] = config_["rink"]["scoreboard"]["sharpen_amount"];
    prepared["game_directory"] = resolved_game_dir().string();
    const auto serialized = YAML::Dump(prepared);
    auto* encoded = g_base64_encode(reinterpret_cast<const guchar*>(serialized.data()), serialized.size());
    std::string property(encoded);
    while (!property.empty() && property.back() == '=')
      property.pop_back();
    pipeline["hmplaycropper"]["private-properties"]["scoreboard-camera"] = property;
    g_free(encoded);
  } else if (private_properties.IsMap()) {
    private_properties.remove("scoreboard-camera");
  }
  const auto map_playcropper_scalar = [&](const std::string& dest_key, const std::string& src_key) -> absl::Status {
    std::optional<YAML::Node> src_node = get_node(config_, src_key);
    if (!src_node || !src_node->IsDefined())
      return absl::InvalidArgumentError("Effective baseline is missing supported key " + src_key);
    const std::string destination_path = "pipeline.hmplaycropper." + dest_key;
    const int source_rank = std::max(0, explicit_value_rank(src_key));
    const int destination_rank = explicit_value_rank(destination_path);
    YAML::Node destination = pipeline["hmplaycropper"][dest_key];
    if (destination_rank >= source_rank && destination_rank >= 1)
      return absl::OkStatus();
    if (destination.IsDefined() && !destination.IsNull() && source_rank == 0 && destination_rank < 0)
      return absl::OkStatus();
    if (src_node->IsNull()) {
      if (source_rank >= 1)
        pipeline["hmplaycropper"].remove(dest_key);
      return absl::OkStatus();
    }
    if (!src_node->IsScalar())
      return absl::InvalidArgumentError(src_key + " must be a scalar");
    pipeline["hmplaycropper"][dest_key] = YAML::Clone(*src_node);
    return absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(map_playcropper_scalar("scoreboard-projected-width", "rink.scoreboard.projected_width"));
  HM_RETURN_IF_ERROR(map_playcropper_scalar("scoreboard-projected-height", "rink.scoreboard.projected_height"));
  YAML::Node scale;
  int scale_rank = -1;
  for (const char* path : hm::scoreboard::kScalePaths) {
    const auto value = get_node(config_, path);
    if (!value || !value->IsDefined())
      continue;
    const int rank = std::max(0, explicit_value_rank(path));
    if (rank >= scale_rank) {
      scale.reset(YAML::Clone(*value));
      scale_rank = rank;
    }
  }
  if (scale.IsNull()) {
    const auto baseline = get_node(recording_config_layers_, "baseline.rink.scoreboard.scoreboard_scale");
    if (!baseline)
      return absl::InvalidArgumentError("Scoreboard scale reset requires its baseline value");
    scale.reset(YAML::Clone(*baseline));
  }
  if (!scale.IsScalar())
    return absl::InvalidArgumentError("Scoreboard scale must be finite and positive");
  try {
    const double value = scale.as<double>();
    if (!std::isfinite(value) || value <= 0)
      return absl::InvalidArgumentError("Scoreboard scale must be finite and positive");
  } catch (const YAML::Exception&) {
    return absl::InvalidArgumentError("Scoreboard scale must be finite and positive");
  }
  // Resolve before removing native aliases so game and CLI choices outrank
  // inherited settings, including private property bags applied by the bin.
  std::string position = "upper-left";
  int position_rank = -1;
  for (const char* path : hm::scoreboard::kPositionPaths) {
    const auto value = get_node(config_, path);
    if (!value || !value->IsDefined())
      continue;
    const int rank = std::max(0, explicit_value_rank(path));
    if (rank < position_rank)
      continue;
    if (!value->IsNull() && (!value->IsScalar() || !hm::scoreboard::ParsePosition(value->Scalar())))
      return absl::InvalidArgumentError("Scoreboard position must be upper-left, upper-center or upper-right");
    position = value->IsNull() ? "upper-left" : value->Scalar();
    position_rank = rank;
  }
  auto cropper = pipeline["hmplaycropper"];
  cropper.remove("scoreboard_position");
  cropper.remove("scoreboard_scale");
  for (const char* bag : {"properties", "private-properties"}) {
    auto values = cropper[bag];
    if (values.IsMap()) {
      values.remove("scoreboard-position");
      values.remove("scoreboard_position");
      values.remove("scoreboard-scale");
      values.remove("scoreboard_scale");
    }
  }
  for (const std::string axis : {"horizontal", "vertical"}) {
    const std::string path = "rink.scoreboard.flip_" + axis;
    auto value = get_node(config_, path);
    if (!value || value->IsNull())
      value = get_node(recording_config_layers_, "baseline." + path);
    if (!value || !value->IsScalar())
      return absl::InvalidArgumentError(path + " requires a boolean");
    try {
      cropper["private-properties"]["scoreboard-flip-" + axis] = value->as<bool>() ? "1" : "0";
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError(path + " requires a boolean");
    }
  }
  cropper["scoreboard-position"] = position;
  explicit_value_ranks_["pipeline.hmplaycropper.scoreboard-position"] = std::max(0, position_rank);
  cropper["scoreboard-scale"] = scale;
  explicit_value_ranks_["pipeline.hmplaycropper.scoreboard-scale"] = std::max(0, scale_rank);

  const std::string source_path = "rink.scoreboard.perspective_polygon";
  const std::string destination_path = "pipeline.hmplaycropper.scoreboard-perspective-polygon";
  const std::optional<YAML::Node> polygon = get_node(config_, source_path);
  if (!polygon.has_value() || !polygon->IsDefined())
    return absl::InvalidArgumentError("Effective baseline is missing supported key " + source_path);
  const int source_rank = std::max(0, explicit_value_rank(source_path));
  const int destination_rank = explicit_value_rank(destination_path);
  YAML::Node destination = pipeline["hmplaycropper"]["scoreboard-perspective-polygon"];
  const bool source_wins = !(destination_rank >= source_rank && destination_rank >= 1) &&
      !(destination.IsDefined() && !destination.IsNull() && source_rank == 0 && destination_rank < 0);
  if (source_wins && polygon->IsNull()) {
    if (source_rank >= 1)
      pipeline["hmplaycropper"].remove("scoreboard-perspective-polygon");
  } else if (source_wins) {
    if (!polygon->IsSequence())
      return absl::InvalidArgumentError(source_path + " must be null or four [x, y] points");
    std::vector<std::vector<int>> points;
    try {
      points = polygon->as<std::vector<std::vector<int>>>();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + source_path + ": " + error.what());
    }
    const bool disabled = points.size() == 4 && std::all_of(points.begin(), points.end(), [](const auto& point) {
                            return point.size() == 2 && point[0] == 0 && point[1] == 0;
                          });
    if (!points.empty() && !disabled) {
      if (points.size() != 4 ||
          !std::all_of(points.begin(), points.end(), [](const auto& point) { return point.size() == 2; })) {
        return absl::InvalidArgumentError(source_path + " must contain four [x, y] points");
      }
      std::stringstream ss;
      for (size_t i = 0, n = points.size(); i < n; ++i) {
        if (i)
          ss << ',';
        ss << std::to_string(points[i].at(0)) << ',' << points[i].at(1);
      }
      pipeline["hmplaycropper"]["scoreboard-perspective-polygon"] = ss.str();
      scoreboard_perspective_materialized_from_rink_ = true;
    } else if (source_rank >= 1) {
      pipeline["hmplaycropper"].remove("scoreboard-perspective-polygon");
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::import_stitching_orientation(const fs::path& game_dir) {
  const fs::path config_path = hm::game_storage::StatePath(game_dir, "config.yaml");
  auto saved = stitching::load_game_config_file(config_path);
  if (!saved.ok())
    return saved.status();
  if (!saved->has_value())
    return absl::NotFoundError("Missing camera orientation config: " + config_path.string());
  HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(**saved, active_stitching_invalidation_id_));

  std::vector<std::string> left;
  std::vector<std::string> right;
  try {
    const YAML::Node& persisted = **saved;
    left = persisted["game"]["videos"]["left"].as<std::vector<std::string>>();
    right = persisted["game"]["videos"]["right"].as<std::vector<std::string>>();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid camera orientation in " + config_path.string() + ": " + error.what());
  }
  if (left.empty() || right.empty())
    return absl::InvalidArgumentError("Both camera orientations need at least one chapter in " + config_path.string());

  // Orientation publishes only these assignments. Re-overlaying the entire game
  // here would undo CLI overrides and already-materialized runtime paths, notably
  // ds-playtracker.config-file, whose saved relative path cannot reach the plugin.
  config_["game"]["videos"]["left"] = left;
  config_["game"]["videos"]["right"] = right;
  private_config_["game"]["videos"]["left"] = left;
  private_config_["game"]["videos"]["right"] = right;
  return absl::OkStatus();
}

absl::Status Configurator::gather_stitching_videos(
    const fs::path& game_dir,
    bool force,
    std::vector<std::string>& left_files,
    std::vector<std::string>& right_files,
    YAML::Node& offsets) {
  stitching::SynchronizationMethod sync_method;
  std::string sync_method_name;
  try {
    sync_method_name = get_node_value<std::string>(config_, "stitching.sync_method", "audio");
    HM_ASSIGN_OR_RETURN(sync_method, stitching::parse_synchronization_method(sync_method_name));
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid stitching.sync_method: " + std::string(error.what()));
  }
  const configurator_internal::ExplicitStitchingVideoSelection explicit_selection =
      configurator_internal::select_explicit_stitching_videos(config_, force);
  if (!explicit_selection.error.empty())
    return absl::InvalidArgumentError(explicit_selection.error);
  left_files = explicit_selection.left;
  right_files = explicit_selection.right;
  bool explicit_left = explicit_selection.left_is_explicit;
  bool explicit_right = explicit_selection.right_is_explicit;
  hm::ScopedStepTimer roles_timer("startup", "roles", explicit_left || explicit_right ? "explicit" : "reused");

  stitching::CameraSourceStarts source_starts;
  HM_ASSIGN_OR_RETURN(
      source_starts,
      stitching::ReadCameraSourceStarts(get_node(config_, "stitching.input_start_times").value_or(YAML::Node())));
  stitching::VideosDict videos;
  HM_ASSIGN_OR_RETURN(videos, stitching::get_available_videos(game_dir, false, &config_));
  const bool has_cam_auto =
      std::any_of(videos.begin(), videos.end(), [](const auto& item) { return is_cam_video_key(item.first); });
  // Roles the operator chose are explicit. Saved ones that a start keeps are reused.
  if (!explicit_selection.ui_roles_are_authoritative && explicit_left && explicit_right)
    roles_timer.set_detail("reused");
  const std::string rink_model = recorded_rink_model();
  bool roles_inferred = false;
  // Generated roles expire when the frames they were inferred from may have
  // changed. A record that still describes these sources says they did not.
  if (configurator_internal::generated_camera_roles_expired(
          config_, explicit_selection, videos, game_dir, rink_model)) {
    std::cerr << "Redetecting generated Left/Right assignments from the Auto camera recordings" << std::endl;
    left_files.clear();
    right_files.clear();
    explicit_left = false;
    explicit_right = false;
    remove_yaml_key_path(config_, {"game", "videos", "left"});
    remove_yaml_key_path(config_, {"game", "videos", "right"});
    remove_yaml_key_path(config_, {"game", "stitching", "frame_offsets"});
    remove_yaml_key_path(config_, {"stitching", "frame_offsets"});
    // The record vouched for the roles and offsets being dropped.
    remove_yaml_key_path(config_, {"game", "stitching", "source_identity"});
    bool private_changed = remove_yaml_key_path(private_config_, {"game", "videos", "left"});
    private_changed = remove_yaml_key_path(private_config_, {"game", "videos", "right"}) || private_changed;
    private_changed = remove_yaml_key_path(private_config_, {"game", "stitching", "frame_offsets"}) || private_changed;
    private_changed = remove_yaml_key_path(private_config_, {"stitching", "frame_offsets"}) || private_changed;
    private_changed =
        remove_yaml_key_path(private_config_, {"game", "stitching", "source_identity"}) || private_changed;
    if (private_changed) {
      auto spp_status = save_private_config(private_config_, active_stitching_invalidation_id_);
      if (!spp_status.ok()) {
        if (!active_stitching_invalidation_id_.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
  }

  HM_RETURN_IF_ERROR(
      configurator_internal::validate_mixed_explicit_auto_playlists(
          explicit_left,
          explicit_right,
          videos.count("left") ? videos.at("left").size() : 0,
          videos.count("right") ? videos.at("right").size() : 0));

  auto append_chapters = [](const stitching::VideoChapter& chapters, std::vector<std::string>& files) {
    for (const auto& item : chapters) {
      files.emplace_back(item.second);
    }
  };

  if ((explicit_left || explicit_right) && left_files.empty() && videos.count("left")) {
    // Preserve the complete independently segmented camera playlist. The lossless mux pairs decoded sequence numbers,
    // not physical filenames, after both playlists have been constructed.
    append_chapters(videos.at("left"), left_files);
  }
  if ((explicit_left || explicit_right) && right_files.empty() && videos.count("right")) {
    append_chapters(videos.at("right"), right_files);
  }

  if ((explicit_left || explicit_right) && (left_files.empty() || right_files.empty())) {
    if (has_cam_auto && !videos.count("left") && !videos.count("right")) {
      return absl::InvalidArgumentError(
          "Mixed explicit/Auto video selection cannot infer Left/Right sides from camN Auto video sets. Select both Left and Right explicitly, or use Auto for all video sets.");
    }
    return absl::InvalidArgumentError(
        "Mixed explicit/Auto video selection could not resolve both sides. Select both Left and Right explicitly, or use Auto for all video sets.");
  }

  const auto chapter_warning = !left_files.empty() && !right_files.empty()
      ? stitching::ValidateCameraChapters({{"left", left_files}, {"right", right_files}})
      : stitching::ValidateDiscoveredCameraChapters(videos);
  if (!chapter_warning.ok())
    std::cerr << "Warning: " << chapter_warning.message() << " Continuing with the selected inputs.\n";

  if ((explicit_left || explicit_right) && !left_files.empty() && !right_files.empty()) {
    private_config_["game"]["videos"]["left"] = left_files;
    private_config_["game"]["videos"]["right"] = right_files;
    auto spp_status = save_private_config(private_config_, active_stitching_invalidation_id_);
    if (!spp_status.ok()) {
      if (!active_stitching_invalidation_id_.empty())
        return spp_status;
      std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
    }
  }

  // What each recording is before the inference reads a frame of it.
  std::vector<stitching::SourceIdentityChapter> sources_read;
  // The cameras' audio for synchronization, read while their roles are inferred.
  stitching::SynchronizationAudioAhead audio_ahead;
  // Every chapter's track format, read meanwhile too.
  std::future<void> formats_ahead;
  if (left_files.empty() && right_files.empty() && !videos.count("left") && !videos.count("right")) {
    roles_timer.set_detail("inferred");
    const auto cameras = camera_playlists(videos);
    sources_read = stitching::BindSourceChapters(game_dir, cameras);
    // Only a pair of cameras can be given roles, and only a pair is read
    // ahead of them: a folder of any other number of recordings fails at the
    // inference, and nothing more of it is read than the inference reads.
    const bool read_ahead = cameras.size() == 2;
    // Two cameras whose roles are inferred are synchronized next, unless the
    // game holds offsets for them. What audio synchronization reads of a
    // camera does not depend on its side, so both are read meanwhile.
    if (read_ahead && sync_method == stitching::SynchronizationMethod::kAudio &&
        (force || !has_node(config_, "game.stitching.frame_offsets.left", /*non_null=*/true) ||
         !has_node(config_, "game.stitching.frame_offsets.right", /*non_null=*/true))) {
      for (const auto& playlist : cameras) {
        std::vector<std::string> paths;
        for (const auto& file : playlist)
          paths.push_back(file_maybe_in_game_dir(file));
        audio_ahead.Begin(std::move(paths), stitching::CameraSourceStart(source_starts, game_dir, playlist.front()));
      }
    }
    if (read_ahead) {
      // The start reads every chapter's track format next, and a chapter read
      // once is remembered for the process (ReadCameraTrackFormat). Whatever a
      // chapter's read fails on is found again, and reported, by that pass.
      std::vector<std::string> chapters;
      for (const auto& playlist : cameras)
        for (const auto& file : playlist)
          chapters.push_back(file_maybe_in_game_dir(file));
      formats_ahead = hm::RunAhead([chapters = std::move(chapters)] {
        hm::ScopedStepTimer timer("startup", "source-format-ahead");
        for (const auto& chapter : chapters)
          (void)stitching::ReadCameraTrackFormat(chapter);
      });
    }
    stitching::CameraFrameFlips flips;
    HM_ASSIGN_OR_RETURN(
        flips, stitching::ReadCameraFrameFlips(get_node(config_, "stitching.input_cameras").value_or(YAML::Node())));
    HM_RETURN_IF_ERROR(
        create_rink_inference_for_test_
            ? stitching::configure_game_orientation(
                  game_dir,
                  create_rink_inference_for_test_,
                  active_stitching_invalidation_id_,
                  {},
                  source_starts,
                  flips,
                  &config_)
            : stitching::configure_orientation(
                  game_dir, active_stitching_invalidation_id_, {}, source_starts, flips, &config_));
    HM_RETURN_IF_ERROR(import_stitching_orientation(game_dir));
    left_files = config_["game"]["videos"]["left"].as<std::vector<std::string>>();
    right_files = config_["game"]["videos"]["right"].as<std::vector<std::string>>();
    roles_inferred = true;
  }

  if (left_files.empty() && right_files.empty() && videos.count("left") && videos.count("right")) {
    roles_timer.set_detail("named");
    const stitching::VideoChapter& left_chapter = videos.at("left");
    const stitching::VideoChapter& right_chapter = videos.at("right");
    // Never intersect chapter-number keys here. Doing so drops whole files when camera chapter boundaries differ.
    append_chapters(left_chapter, left_files);
    append_chapters(right_chapter, right_files);
    if (!left_files.empty() && !right_files.empty()) {
      private_config_["game"]["videos"]["left"] = left_files;
      private_config_["game"]["videos"]["right"] = right_files;
      auto spp_status = save_private_config(private_config_, active_stitching_invalidation_id_);
      if (!spp_status.ok()) {
        if (!active_stitching_invalidation_id_.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
  }

  roles_timer.Stop();
  hm::ScopedStepTimer sync_timer("startup", "sync", "reused");
  if (!left_files.empty() && !right_files.empty()) {
    HM_RETURN_IF_ERROR(
        stitching::ValidateCameraSourceStarts(source_starts, game_dir, {left_files.front(), right_files.front()}));
    stitching::CameraSourceStarts synchronized_starts;
    HM_ASSIGN_OR_RETURN(
        synchronized_starts,
        stitching::ReadCameraSourceStarts(
            get_node(config_, "game.stitching.input_start_times").value_or(YAML::Node())));
    if (source_starts != synchronized_starts ||
        !has_node(config_, "game.stitching.frame_offsets.left", /*non_null=*/true) ||
        !has_node(config_, "game.stitching.frame_offsets.right", /*non_null=*/true) || force) {
      sync_timer.set_detail(sync_method_name);
      std::vector<std::string> left_paths, right_paths;
      for (const auto& file : left_files)
        left_paths.push_back(file_maybe_in_game_dir(file));
      for (const auto& file : right_files)
        right_paths.push_back(file_maybe_in_game_dir(file));
      stitching::Synchronization sync;
      HM_ASSIGN_OR_RETURN(
          sync,
          stitching::calculate_stitching_synchronization(
              left_paths,
              right_paths,
              {stitching::CameraSourceStart(source_starts, game_dir, left_files.front()),
               stitching::CameraSourceStart(source_starts, game_dir, right_files.front())},
              sync_method,
              &audio_ahead));
      private_config_["game"]["stitching"]["input_start_times"] = stitching::WriteCameraSourceStarts(source_starts);
      config_["game"]["stitching"]["input_start_times"] = stitching::WriteCameraSourceStarts(source_starts);
      offsets["left"] = std::to_string(sync.video1_frame_offset);
      offsets["right"] = std::to_string(sync.video2_frame_offset);
      private_config_["game"]["stitching"]["frame_offsets"]["left"] = std::to_string(sync.video1_frame_offset);
      private_config_["game"]["stitching"]["frame_offsets"]["right"] = std::to_string(sync.video2_frame_offset);
      // The offsets just saved, as their saved text reads back.
      const auto saved_offsets = read_frame_offsets(offsets);
      if (roles_inferred && !rink_model.empty() && saved_offsets) {
        // This start inferred the roles and synchronized the cameras. Record
        // from which sources, with those offsets, so that a later start whose
        // sources and offsets are the same keeps both. The record names the
        // files as they are now, so it is written only if they still are what
        // they were before the first frame was read.
        const auto identity =
            current_source_identity(config_, game_dir, left_files, right_files, rink_model, *saved_offsets);
        if (!identity.ok()) {
          std::cerr << "Camera roles will be inferred again next time: " << identity.status() << std::endl;
        } else if (!stitching::RecordedSourcesAre(game_dir, *identity, sources_read)) {
          std::cerr << "Camera roles will be inferred again next time: a recording changed while this start read it"
                    << std::endl;
        } else {
          const YAML::Node record = stitching::WriteSourceIdentity(*identity);
          private_config_["game"]["stitching"]["source_identity"] = record;
          config_["game"]["stitching"]["source_identity"] = YAML::Clone(record);
        }
      }
      auto spp_status = save_private_config(private_config_, active_stitching_invalidation_id_);
      if (!spp_status.ok()) {
        if (!active_stitching_invalidation_id_.empty())
          return spp_status;
        std::cerr << "Warnings: failed to save private config: " << spp_status << std::endl;
      }
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::apply_frame_offsets_and_sizes(
    const std::vector<std::string>& left_files,
    const std::vector<std::string>& right_files,
    const YAML::Node& offsets,
    size_t& ww,
    size_t& hh,
    size_t& area,
    YAML::Node& pipeline) {
  stitching::CameraFrameFlips flips;
  HM_ASSIGN_OR_RETURN(
      flips, stitching::ReadCameraFrameFlips(get_node(config_, "stitching.input_cameras").value_or(YAML::Node())));
  std::array<stitching::CameraTrackFormat, 2> formats{};
  const std::array<const std::vector<std::string>*, 2> playlists{&left_files, &right_files};
  for (size_t camera = 0; camera < playlists.size(); ++camera) {
    if (playlists[camera]->empty())
      continue;
    media::FrameFlip flip;
    HM_ASSIGN_OR_RETURN(flip, stitching::SourceFrameFlip(flips, resolved_game_dir(), *playlists[camera]));
    if (flip.enabled())
      pipeline["source" + std::to_string(camera)]["camera-input-flip"] = flip.nvFlipMethod();
    auto& format = formats[camera];
    HM_ASSIGN_OR_RETURN(format, stitching::ReadCameraTrackFormat(file_maybe_in_game_dir(playlists[camera]->front())));
    for (size_t chapter = 1; chapter < playlists[camera]->size(); ++chapter) {
      const auto path = file_maybe_in_game_dir((*playlists[camera])[chapter]);
      const auto next = stitching::ReadCameraTrackFormat(path);
      if (!next.ok())
        return next.status();
      if (next->width != format.width || next->height != format.height ||
          int64_t(next->fps_n) * format.fps_d != int64_t(format.fps_n) * next->fps_d)
        return absl::InvalidArgumentError("Camera chapter changes dimensions or frame rate: " + path);
      format.constant_rate &= next->constant_rate;
      format.timebase_tick_ns = std::max(format.timebase_tick_ns, next->timebase_tick_ns);
    }
    // The final compositor needs this clock before decodebin prerolls. Mixed
    // rates below replace it with the shared, decimated game-camera clock.
    pipeline["source" + std::to_string(camera)]["camera-fps-n"] = format.fps_n;
    pipeline["source" + std::to_string(camera)]["camera-fps-d"] = format.fps_d;
    const std::string side = camera ? "right" : "left";
    const auto frames = get_node_value<double>(offsets, side, 0.0);
    const long double ns = static_cast<long double>(frames) * format.fps_d * GST_SECOND / format.fps_n;
    if (!std::isfinite(ns) || ns < 0 || ns >= GST_CLOCK_TIME_NONE)
      return absl::InvalidArgumentError("Invalid " + side + " camera frame offset");
    set_stream_offsets_ |= frames != 0;
    pipeline["hmstitcher"][side + "-frame-offset-ns"] = std::to_string(static_cast<uint64_t>(ns));
    const size_t pixels = size_t(format.width) * format.height;
    if (pixels > area) {
      area = pixels;
      ww = format.width;
      hh = format.height;
    }
  }
  if (!left_files.empty() && !right_files.empty()) {
    if (formats[0].width != formats[1].width || formats[0].height != formats[1].height) {
      for (size_t camera = 0; camera < formats.size(); ++camera) {
        auto source = pipeline["source" + std::to_string(camera)];
        source["stitch-input-width"] = formats[camera].width;
        source["stitch-input-height"] = formats[camera].height;
      }
    }
    auto rates = media::ResolveStereoFrameRates(formats[0].fps_n, formats[0].fps_d, formats[1].fps_n, formats[1].fps_d);
    if (!rates.ok())
      return rates.status();
    if (rates->step[0] != rates->step[1]) {
      for (size_t camera = 0; camera < playlists.size(); ++camera) {
        if (!formats[camera].constant_rate)
          return absl::InvalidArgumentError("Mixed-rate stitching requires constant-rate cameras");
        auto source = pipeline["source" + std::to_string(camera)];
        source["frame-decimation"] = rates->step[camera];
        source["frame-clock-tick-ns"] = formats[camera].timebase_tick_ns;
        source["camera-fps-n"] = rates->fps_n;
        source["camera-fps-d"] = rates->fps_d;
      }
    }
  }
  return absl::OkStatus();
}

std::tuple<long, long> Configurator::cap_playcropper_output(long width, long height) const {
  return resize_to_fit(width, height, kMaxPlayCropperOutputWidth, kMaxPlayCropperOutputHeight);
}

absl::Status Configurator::set_output_dimensions(
    YAML::Node& pipeline,
    bool is_camera_source,
    const std::map<int, YAML::Node>& camera_sources,
    const std::vector<std::string>& left_files,
    const std::vector<std::string>& right_files,
    bool has_hmstitcher,
    const fs::path& game_dir,
    size_t& ww,
    size_t& hh,
    size_t& area,
    size_t& num_video_sources) {
  auto cap_output = [this](long width, long height) { return this->cap_playcropper_output(width, height); };
  auto round_down_even = [](long value) -> long {
    if (value <= 2) {
      return 2;
    }
    return (value / 2) * 2;
  };

  if (is_camera_source) {
    size_t cam_count = 0;
    for (const auto& cam_src_item : camera_sources) {
      if (!cam_count) {
        ww = cam_src_item.second["camera-width"].as<int>();
        hh = cam_src_item.second["camera-height"].as<int>();
        area = ww * hh;
      } else {
        size_t w2 = cam_src_item.second["camera-width"].as<int>();
        size_t h2 = cam_src_item.second["camera-height"].as<int>();
        if (w2 != ww || h2 != hh) {
          return absl::InvalidArgumentError("Camera widths and heights differ");
        }
      }
      ++num_video_sources;
    }
    if (ww && hh) {
      auto wh_tuple = cap_output(ww, hh);
      pipeline["hmplaycropper"]["output-width"] = std::to_string(round_down_even(std::get<0>(wh_tuple)));
      pipeline["hmplaycropper"]["output-height"] = std::to_string(round_down_even(std::get<1>(wh_tuple)));
    }
  } else if (!left_files.empty() && !right_files.empty() && has_hmstitcher) {
    StitcherSizingConfig sizing_cfg = ParseStitcherSizingConfig(pipeline);
    int max_output_width = 0;
    HM_ASSIGN_OR_RETURN(max_output_width, effective_hmstitcher_max_output_width(pipeline));
    std::optional<std::tuple<int, int>> canvas_size_result;
    auto artifacts = lock_current_stitching_artifacts(game_dir, static_cast<size_t>(max_output_width));
    if (!artifacts.ok()) {
      return artifacts.status();
    }
    if (artifacts->artifact_lock) {
      canvas_size_result = std::make_tuple(
          static_cast<int>(artifacts->canvas_size.width), static_cast<int>(artifacts->canvas_size.height));
    }
    if (canvas_size_result) {
      size_t canvas_width = std::get<0>(*canvas_size_result);
      size_t canvas_height = std::get<1>(*canvas_size_result);
      pipeline["hmstitcher"]["output-width"] = std::to_string(canvas_width);
      pipeline["hmstitcher"]["output-height"] = std::to_string(canvas_height);
      const bool no_crop = get_node_value(pipeline, "hmplaycropper.no-crop", false);
      const auto even_canvas_height = static_cast<long>(round_down_even(static_cast<long>(canvas_height)));
      auto wh_tuple = no_crop ? cap_output(static_cast<long>(canvas_width), even_canvas_height)
                              : cap_output(static_cast<long>((16.0 / 9.0) * even_canvas_height), even_canvas_height);
      pipeline["hmplaycropper"]["output-width"] = std::to_string(round_down_even(std::get<0>(wh_tuple)));
      pipeline["hmplaycropper"]["output-height"] = std::to_string(round_down_even(std::get<1>(wh_tuple)));
    } else {
      if (!sizing_cfg.allow_runtime_canvas()) {
        return absl::FailedPreconditionError(
            "Unable to determine the canvas size and runtime stitching configuration is disabled");
      }
      if (sizing_cfg.one_pass_mode) {
        std::cout << "hmstitcher one-pass mode enabled: deferring stitched canvas sizing to runtime" << std::endl;
        pipeline["hmplaycropper"]["runtime-output-max-width"] = std::to_string(kMaxPlayCropperOutputWidth);
        pipeline["hmplaycropper"]["runtime-output-max-height"] = std::to_string(kMaxPlayCropperOutputHeight);
      } else {
        std::cout << "The stitched canvas size is not yet known, will determine in the ensuing pipeline run"
                  << std::endl;
      }
    }
  } else {
    // If we don't have left/right files, we may still know dimensions from a stitched output
    if (ww == 0 || hh == 0) {
      stitching::VideosDict videos;
      HM_ASSIGN_OR_RETURN(videos, stitching::get_available_videos(game_dir, false, &config_));
      if (videos.count("stitched")) {
        const auto& stitched_chapters = videos.at("stitched");
        bool all_exist = true;
        for (const auto& stitched_item : stitched_chapters) {
          if (!fs::exists(stitched_item.second)) {
            all_exist = false;
            break;
          }
        }
        if (all_exist && !stitched_chapters.empty()) {
          auto stitched_file = stitched_chapters.begin()->second;
          Videoinfo stitched_info = getVideoInfo(file_maybe_in_game_dir(stitched_file));
          ww = stitched_info.width;
          hh = stitched_info.height;
          area = ww * hh;
          num_video_sources = 1;
        }
      }
    }
    if (ww && hh) {
      auto wh_tuple = cap_output(ww, hh);
      pipeline["hmplaycropper"]["output-width"] = std::to_string(round_down_even(std::get<0>(wh_tuple)));
      pipeline["hmplaycropper"]["output-height"] = std::to_string(round_down_even(std::get<1>(wh_tuple)));
    }
  }

  if (area) {
    pipeline["streammux"]["width"] = std::to_string(ww);
    pipeline["streammux"]["height"] = std::to_string(hh);
  }
  return absl::OkStatus();
}

void Configurator::configure_audio(
    YAML::Node& pipeline,
    const std::vector<std::string>& left_files,
    const std::vector<std::string>& right_files,
    size_t& num_video_sources) {
  std::string possible_audio_uri;
  size_t audio_source_id = std::numeric_limits<size_t>::max();
  static const std::string ff = "file://";

  if (!left_files.empty() && !right_files.empty()) {
    auto src0 = pipeline["source0"];
    auto src1 = pipeline["source1"];
    if (src0.IsDefined() && as_int(src0[kEnableFlagField]) && as_int(src0["type"]) == NV_DS_SOURCE_URI_MULTIPLE &&
        src1.IsDefined() && as_int(src1[kEnableFlagField]) && as_int(src1["type"]) == NV_DS_SOURCE_URI_MULTIPLE) {
      src0["uri"] = ff + file_maybe_in_game_dir(left_files[0]);
      src1["uri"] = ff + file_maybe_in_game_dir(right_files[0]);
      std::vector<std::string> left_uri_list;
      left_uri_list.reserve(left_files.size());
      for (const auto& f : left_files) {
        left_uri_list.emplace_back(ff + file_maybe_in_game_dir(f));
      }
      src0["uri-list"] = left_uri_list;
      std::vector<std::string> right_uri_list;
      right_uri_list.reserve(right_files.size());
      for (const auto& f : right_files) {
        right_uri_list.emplace_back(ff + file_maybe_in_game_dir(f));
      }
      src1["uri-list"] = right_uri_list;
      // URI-MULTIPLE stitching is the lossless file path: metadata attached at decoder output must survive every
      // conversion and nvstreammux. Requiring it makes total metadata loss a hard error instead of silently trusting
      // a mux-local frame counter that cannot reveal an upstream drop.
      pipeline["hmstitcher"]["private-properties"]["require-decoded-frame-sequence-meta"] = "1";
      if (pipeline["hmstitcher"]["left-frame-offset-ns"].as<uint64_t>() <=
          pipeline["hmstitcher"]["right-frame-offset-ns"].as<uint64_t>()) {
        possible_audio_uri = src0["uri"].as<std::string>();
        audio_source_id = src0["source-id"].as<int>();
      } else {
        possible_audio_uri = src1["uri"].as<std::string>();
        audio_source_id = src1["source-id"].as<int>();
      }
      num_video_sources += 2;
    } else if (src0.IsDefined() && get_node_value<int>(src0, kEnableFlagField, false)) {
      possible_audio_uri = get_node_value<std::string>(src0, "uri", "");
      audio_source_id = src0["source-id"].as<int>();
    } else {
      assert(false);
    }
  } else {
    auto src0 = pipeline["source0"];
    if (is_enabled(config_, "pipeline.source0") && as_int(src0["type"]) == NvDsSourceType::NV_DS_SOURCE_URI_MULTIPLE) {
      if (!src0["uri"].IsDefined() || src0["uri"].IsNull() || src0["uri"].as<std::string>().empty()) {
        std::string stiched_output = file_maybe_in_game_dir("stitched_output-with-audio.mp4");
        if (std::filesystem::exists(stiched_output)) {
          src0["uri"] = ff + stiched_output;
          disable_source_types({NvDsSourceType::NV_DS_SOURCE_URI, NvDsSourceType::NV_DS_SOURCE_URI_MULTIPLE});
          src0[kEnableFlagField] = "1";
        }
      }
      if (src0["uri"].IsDefined() && !src0["uri"].IsNull()) {
        possible_audio_uri = src0["uri"].as<std::string>();
      }
      if (src0["source-id"].IsDefined() && !src0["source-id"].IsNull()) {
        audio_source_id = src0["source-id"].as<int>();
      }
      ++num_video_sources;
    }
  }

  if (num_video_sources < 2 && get_node(pipeline, "hmstitcher")->IsDefined()) {
    pipeline["hmstitcher"][kEnableFlagField] = "0";
  }

  if (!possible_audio_uri.empty() || audio_source_id != std::numeric_limits<size_t>::max()) {
    std::optional<YAML::Node> audio_uri_opt = get_enabled_audio_uri(pipeline);
    if (audio_uri_opt.has_value()) {
      YAML::Node audio_uri = *audio_uri_opt;
      if (!audio_uri["uri"].IsDefined() || !is_valid_yaml_value_string(audio_uri["uri"].as<std::string>())) {
        audio_uri["uri"] = possible_audio_uri;
      }
    }
    for (size_t hmaudio_index = 0; hmaudio_index < INT_MAX; ++hmaudio_index) {
      std::string hmaudio_name = "hmaudio" + std::to_string(hmaudio_index);
      if (!pipeline[hmaudio_name].IsDefined())
        break;
      audio_uri_opt = get_node_if_enabled(pipeline, hmaudio_name);
      if (!audio_uri_opt)
        continue;
      if (audio_source_id != std::numeric_limits<size_t>::max() &&
          (*audio_uri_opt)["src"].as<int>() == SRC_SOURCE_BIN) {
        if (!(*audio_uri_opt)["source-id"].IsDefined() ||
            !is_valid_yaml_value_string((*audio_uri_opt)["source-id"].as<std::string>())) {
          (*audio_uri_opt)["source-id"] = audio_source_id;
        }
      } else {
        YAML::Node audio_uri = *audio_uri_opt;
        const std::string key = "audio-location";
        const bool is_defined = audio_uri[key].IsDefined();
        if (!is_defined || !is_valid_yaml_value_string(audio_uri[key].as<std::string>())) {
          audio_uri[key] = possible_audio_uri;
        }
      }
    }
  }
}

absl::Status Configurator::configure_stitching_calibration_archive_name(YAML::Node& pipeline) {
  // Jobs select archives independently. Reusing the calibration graph must not
  // redirect Stitched output to a Program archive's path or bitrate.
  if (encode_job_)
    return absl::OkStatus();
  enum class ArchiveOverrideSource {
    kLegacyProgram,
    kCanonical,
    kStitchedSink,
  };
  struct LegacyArchiveValue {
    YAML::Node value;
    int rank{-1};
  };
  struct ArchiveOverride {
    YAML::Node value;
    int rank;
    ArchiveOverrideSource source;
  };
  const auto select_override = [](const YAML::Node& native_value,
                                  int native_rank,
                                  const std::optional<YAML::Node>& canonical_value,
                                  int canonical_rank,
                                  const LegacyArchiveValue& legacy_value) -> std::optional<ArchiveOverride> {
    std::optional<ArchiveOverride> selected;
    const auto consider = [&selected](const YAML::Node& value, int rank, ArchiveOverrideSource source) {
      if (rank < 1)
        return;
      if (!selected.has_value() || rank > selected->rank ||
          (rank == selected->rank && static_cast<int>(source) > static_cast<int>(selected->source))) {
        selected = ArchiveOverride{YAML::Clone(value), rank, source};
      }
    };
    consider(legacy_value.value, legacy_value.rank, ArchiveOverrideSource::kLegacyProgram);
    if (canonical_value.has_value())
      consider(*canonical_value, canonical_rank, ArchiveOverrideSource::kCanonical);
    consider(native_value, native_rank, ArchiveOverrideSource::kStitchedSink);
    return selected;
  };
  LegacyArchiveValue legacy_output_file;
  LegacyArchiveValue legacy_bitrate;
  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string key = entry.first.as<std::string>();
    YAML::Node sink = entry.second;
    if (!absl::StartsWith(key, "sink") ||
        get_node_value<int>(sink, "type", 0) != sink_schema::kEncodeFile) {
      continue;
    }
    const std::string sink_path = "pipeline." + key + ".";
    const int output_rank = explicit_value_rank(sink_path + "output-file");
    if (output_rank > legacy_output_file.rank) {
      legacy_output_file = {YAML::Clone(sink["output-file"]), output_rank};
    }
    const int bitrate_rank = explicit_value_rank(sink_path + "bitrate");
    if (bitrate_rank > legacy_bitrate.rank) {
      legacy_bitrate = {YAML::Clone(sink["bitrate"]), bitrate_rank};
    }
  }

  const std::optional<YAML::Node> canonical_output_file = get_node(config_, "video_out.output_video_path");
  const int canonical_output_rank = explicit_value_rank("video_out.output_video_path");
  const std::optional<YAML::Node> canonical_bitrate = get_node(config_, "video_out.bit_rate");
  const int canonical_bitrate_rank = explicit_value_rank("video_out.bit_rate");

  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string key = entry.first.as<std::string>();
    YAML::Node sink = entry.second;
    if (!absl::StartsWith(key, "sink") || !is_enabled(sink) ||
        get_node_value<int>(sink, "type", 0) != sink_schema::kEncodeStitchedFile) {
      continue;
    }
    const std::string sink_path = "pipeline." + key + ".";
    const int native_output_rank = explicit_value_rank(sink_path + "output-file");
    const std::optional<ArchiveOverride> selected_output = select_override(
        sink["output-file"], native_output_rank, canonical_output_file, canonical_output_rank, legacy_output_file);
    if (selected_output.has_value()) {
      if (selected_output->value.IsNull()) {
        sink["output-file"] = "stitched_output.mkv";
      } else if (!selected_output->value.IsScalar() || selected_output->value.as<std::string>().empty()) {
        switch (selected_output->source) {
          case ArchiveOverrideSource::kCanonical:
            return absl::InvalidArgumentError("video_out.output_video_path must be null or a non-empty path");
          case ArchiveOverrideSource::kLegacyProgram:
            return absl::InvalidArgumentError(
                "The Program archive output-file override must be null or a non-empty path");
          case ArchiveOverrideSource::kStitchedSink:
            return absl::InvalidArgumentError(
                "The stitched archive output-file override must be null or a non-empty path");
        }
      } else {
        sink["output-file"] = selected_output->value.as<std::string>();
      }
      explicit_value_ranks_[sink_path + "output-file"] = selected_output->rank;
    } else {
      const std::string configured = get_node_value<std::string>(sink, "output-file", "");
      const fs::path configured_path(configured);
      if (configured.empty() ||
          (!configured_path.has_parent_path() &&
           (configured == kDefaultOutputVideoName || configured == "tracking_output.mkv" ||
            configured == kLegacyDefaultOutputName))) {
        sink["output-file"] = "stitched_output.mkv";
      }
    }

    const int native_bitrate_rank = explicit_value_rank(sink_path + "bitrate");
    const std::optional<ArchiveOverride> selected_bitrate = select_override(
        sink["bitrate"], native_bitrate_rank, canonical_bitrate, canonical_bitrate_rank, legacy_bitrate);
    if (selected_bitrate.has_value()) {
      if (selected_bitrate->value.IsNull() && selected_bitrate->source == ArchiveOverrideSource::kCanonical) {
        sink.remove("bitrate");
        explicit_value_ranks_.erase(sink_path + "bitrate");
        continue;
      }
      if (selected_bitrate->value.IsNull() || !selected_bitrate->value.IsScalar())
        return absl::InvalidArgumentError("The calibration archive bitrate override must be a positive integer");
      try {
        const int64_t value = selected_bitrate->value.as<int64_t>();
        if (value <= 0 || value > G_MAXINT)
          return absl::InvalidArgumentError(
              "The calibration archive bitrate override must fit a positive native encoder bitrate");
        sink["bitrate"] = value;
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError("Invalid calibration archive bitrate override: " + std::string(error.what()));
      }
      explicit_value_ranks_[sink_path + "bitrate"] = selected_bitrate->rank;
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::configure_source_bit_depth(
    YAML::Node& pipeline,
    const std::vector<std::optional<std::string>>& source_video_paths,
    bool stitching_calibration_only,
    hm::ScopedStepTimer* timing) {
  YAML::Node stitcher = pipeline["hmstitcher"];
  if (!stitcher.IsMap()) {
    if (timing)
      timing->Cancel();
    return absl::OkStatus();
  }
  if (!stitcher["properties"].IsDefined() || stitcher["properties"].IsNull())
    stitcher["properties"] = YAML::Node(YAML::NodeType::Map);
  if (!stitcher["properties"].IsMap())
    return absl::InvalidArgumentError("pipeline.hmstitcher.properties must be a map");
  YAML::Node stitcher_properties = stitcher["properties"];

  struct ModeCandidate {
    YAML::Node value;
    std::string path;
    int rank;
    int priority;
  };
  std::vector<ModeCandidate> mode_candidates;
  const auto add_mode_candidate = [&](const char* path, int priority) {
    const std::optional<YAML::Node> value = get_node(config_, path);
    if (value.has_value() && value->IsDefined() && !value->IsNull())
      mode_candidates.push_back({YAML::Clone(*value), path, std::max(0, explicit_value_rank(path)), priority});
  };
  add_mode_candidate("pipeline.hmstitcher.properties.high-bit-depth", 2);
  add_mode_candidate("hstream_ui.camera_controls.Use_10_Bit_Grading", 1);
  const ModeCandidate* selected_mode = nullptr;
  for (const ModeCandidate& candidate : mode_candidates) {
    if (!selected_mode || candidate.rank > selected_mode->rank ||
        (candidate.rank == selected_mode->rank && candidate.priority > selected_mode->priority)) {
      selected_mode = &candidate;
    }
  }

  std::optional<bool> forced_high_bit_depth;
  if (selected_mode) {
    if (!selected_mode->value.IsScalar())
      return absl::InvalidArgumentError(selected_mode->path + " must be auto or a boolean");
    std::string normalized = selected_mode->value.as<std::string>();
    std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character) {
      return static_cast<char>(std::tolower(character));
    });
    if (normalized == "auto") {
      forced_high_bit_depth.reset();
    } else if (normalized == "true" || normalized == "1") {
      forced_high_bit_depth = true;
    } else if (normalized == "false" || normalized == "0") {
      forced_high_bit_depth = false;
    } else {
      return absl::InvalidArgumentError(selected_mode->path + " must be auto, true, false, 1, or 0");
    }
  }

  const bool stitcher_enabled = get_node_value<int>(stitcher, "enable", false) != 0;
  configurator_internal::AutomaticHighBitDepthDecision automatic_decision;
  // What the caller's timing record says of the decision.
  std::string decided_by = "forced";
  bool high_bit_depth = forced_high_bit_depth.value_or(false);
  const char* selection_mode =
      forced_high_bit_depth.has_value() ? (*forced_high_bit_depth ? "forced-on" : "forced-off") : "auto";
  if (!stitcher_enabled) {
    high_bit_depth = false;
    selection_mode = "stitcher-disabled";
    if (timing)
      timing->Cancel();
  } else if (!forced_high_bit_depth.has_value()) {
    std::vector<std::optional<unsigned int>> source_depths;
    std::unordered_set<std::string> visited;
    size_t probed = 0;
    for (const std::optional<std::string>& source_path : source_video_paths) {
      if (!source_path.has_value()) {
        source_depths.push_back(std::nullopt);
        continue;
      }
      const std::string normalized_path = fs::path(*source_path).lexically_normal().string();
      if (normalized_path.empty() || !visited.insert(normalized_path).second)
        continue;
      // The track header already read for this chapter's format says how deep
      // its samples are. Only a file whose header does not is opened by the
      // discoverer, which builds a decoder to find out.
      const auto format = stitching::ReadCameraTrackFormat(normalized_path);
      if (format.ok() && format->bit_depth > 0) {
        source_depths.push_back(static_cast<unsigned int>(format->bit_depth));
      } else {
        ++probed;
        source_depths.push_back(getVideoBitDepth(normalized_path));
      }
    }
    decided_by = probed ? "probed " + std::to_string(probed) : std::string("header");
    automatic_decision = configurator_internal::decide_automatic_high_bit_depth(source_depths);
    high_bit_depth = automatic_decision.enabled;
  }
  if (timing)
    timing->set_detail(decided_by);
  stitcher_properties["high-bit-depth"] = high_bit_depth ? 1 : 0;
  for (const char* name : {"source0", "source1"}) {
    auto source = static_cast<const YAML::Node&>(pipeline)[name];
    if (source.IsDefined() && source.IsMap() && get_node_value<int>(source, "stitch-input-width", 0) > 0)
      source["video-format"] = high_bit_depth ? "RGB10A2_LE" : "RGBA";
  }
  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    YAML::Node sink = entry.second;
    if (!absl::StartsWith(entry.first.as<std::string>(), "sink") ||
        get_node_value<int>(sink, "type", 0) != sink_schema::kEncodeStitchedFile) {
      continue;
    }
    sink["codec"] = sink_schema::kCodecH265;
    sink["enc-type"] = sink_schema::kHardwareEncoder;
    sink["profile"] = high_bit_depth ? 1 : 0;
  }

  struct ToneSpec {
    const char* ui_name;
    const char* native_name;
    double minimum;
    double maximum;
    bool boolean;
    bool ui_hundredths;
  };
  constexpr ToneSpec tone_specs[] = {
      {"Bring_Up_Shadows", "shadow-lift", 0.0, 100.0, false, false},
      {"Lift_Shadow_Black_Point", "shadow-lift-black-point", 0.0, 1.0, true, false},
      {"Exposure_x100", "exposure", 0.0, 1.3, false, true},
  };
  if (!pipeline["hmplaycropper"].IsDefined() || pipeline["hmplaycropper"].IsNull())
    pipeline["hmplaycropper"] = YAML::Node(YAML::NodeType::Map);
  if (!pipeline["hmplaycropper"].IsMap())
    return absl::InvalidArgumentError("pipeline.hmplaycropper must be a map");
  YAML::Node cropper = pipeline["hmplaycropper"];
  if (!cropper["properties"].IsDefined() || cropper["properties"].IsNull())
    cropper["properties"] = YAML::Node(YAML::NodeType::Map);
  if (!cropper["properties"].IsMap())
    return absl::InvalidArgumentError("pipeline.hmplaycropper.properties must be a map");
  YAML::Node cropper_properties = cropper["properties"];

  struct ToneCandidate {
    YAML::Node value;
    std::string path;
    int rank;
    int priority;
    bool ui_value;
  };
  for (const ToneSpec& spec : tone_specs) {
    const std::string ui_path = std::string("hstream_ui.camera_controls.") + spec.ui_name;
    const std::string stitcher_path = std::string("pipeline.hmstitcher.properties.") + spec.native_name;
    const std::string cropper_path = std::string("pipeline.hmplaycropper.properties.") + spec.native_name;
    std::vector<ToneCandidate> candidates;
    const auto add_candidate = [&](const std::string& path, int priority, bool ui_value) {
      const std::optional<YAML::Node> value = get_node(config_, path);
      if (value.has_value() && value->IsDefined() && !value->IsNull()) {
        candidates.push_back({YAML::Clone(*value), path, std::max(0, explicit_value_rank(path)), priority, ui_value});
      }
    };
    const std::string tone_key = std::string("video_out.tone.") +
        (std::string(spec.ui_name) == "Bring_Up_Shadows"              ? "shadow_lift_percent"
             : std::string(spec.ui_name) == "Lift_Shadow_Black_Point" ? "lift_shadow_black_point"
                                                                      : "exposure");
    add_candidate(tone_key, 4, false);
    add_candidate(ui_path, 3, true);
    add_candidate(stitcher_path, high_bit_depth ? 2 : 1, false);
    add_candidate(cropper_path, high_bit_depth ? 1 : 2, false);
    if (candidates.empty())
      continue;
    const ToneCandidate* selected = &candidates.front();
    for (const ToneCandidate& candidate : candidates) {
      if (candidate.rank > selected->rank ||
          (candidate.rank == selected->rank && candidate.priority > selected->priority)) {
        selected = &candidate;
      }
    }

    YAML::Node normalized_value;
    try {
      if (spec.boolean) {
        const std::string raw = selected->value.as<std::string>();
        std::string normalized = raw;
        std::transform(normalized.begin(), normalized.end(), normalized.begin(), [](unsigned char character) {
          return static_cast<char>(std::tolower(character));
        });
        if (normalized == "true" || normalized == "1")
          normalized_value = 1;
        else if (normalized == "false" || normalized == "0")
          normalized_value = 0;
        else
          return absl::InvalidArgumentError(selected->path + " must be true, false, 1, or 0");
      } else {
        double value = selected->value.as<double>();
        if (selected->ui_value && spec.ui_hundredths)
          value /= 100.0;
        if (!std::isfinite(value) || value < spec.minimum || value > spec.maximum) {
          return absl::InvalidArgumentError(
              TO_STRING(selected->path << " must be from " << spec.minimum << " through " << spec.maximum));
        }
        normalized_value = value;
      }
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + selected->path + ": " + error.what());
    }

    YAML::Node active_properties = high_bit_depth ? stitcher_properties : cropper_properties;
    YAML::Node inactive_properties = high_bit_depth ? cropper_properties : stitcher_properties;
    if (stitching_calibration_only && !high_bit_depth) {
      stitcher_properties[spec.native_name] = 0;
      cropper_properties[spec.native_name] = 0;
    } else {
      active_properties[spec.native_name] = normalized_value;
      inactive_properties[spec.native_name] = 0;
    }
  }

  g_print(
      "HSTREAM_HIGH_BIT_DEPTH mode=%s enabled=%d sources=%zu unknown=%zu minimum-source-bit-depth=%u\n",
      selection_mode,
      high_bit_depth ? 1 : 0,
      automatic_decision.source_count,
      automatic_decision.unknown_source_count,
      automatic_decision.minimum_source_bit_depth);
  std::fflush(stdout);
  return absl::OkStatus();
}

absl::Status Configurator::configure_program_watch(YAML::Node& pipeline) {
  for (auto entry : pipeline) {
    const auto section = entry.first.as<std::string>();
    auto sink = entry.second;
    if (!absl::StartsWith(section, "sink") || !is_enabled(sink) ||
        get_node_value<int>(sink, "type", 0) != sink_schema::kWebRtc)
      continue;
    auto video = YAML::Clone(config_["web_preview"]);
    const auto overlay = [&](const char* field, const char* canonical) {
      const int rank = explicit_value_rank("pipeline." + section + "." + field);
      if (rank >= 1 && rank >= explicit_value_rank(std::string("web_preview.") + canonical) && sink[field] &&
          !sink[field].IsNull())
        video[canonical] = sink[field];
    };
    overlay("width", "width");
    overlay("height", "height");
    overlay("bitrate", "bitrate");
    overlay("iframeinterval", "idr_interval");
    overlay("profile", "h264_profile");
    auto options = hm::preview::ReadWebPreviewVideoOptions(video);
    if (!options.ok())
      return options.status();
    sink["width"] = options->width;
    sink["height"] = options->height;
    sink["bitrate"] = options->bitrate;
    sink["iframeinterval"] = options->idr_interval;
    sink["profile"] = options->h264_profile;
    sink["watch-rate-numerator"] = options->rate_numerator;
    sink["watch-rate-denominator"] = options->rate_denominator;
    sink["watch-pending-frames"] = options->pending_frames;
    sink["watch-max-age-ms"] = options->browser_max_age_ms;
  }
  return absl::OkStatus();
}

absl::Status Configurator::configure_encode_job(YAML::Node& pipeline, bool stitching_calibration_only) {
  const bool watch = std::getenv("HSTREAM_BATCH_PREVIEW_DIR") != nullptr;
  bool have_preview = false;
  bool have_encoder = false;
  for (auto entry : pipeline) {
    const std::string name = entry.first.as<std::string>();
    if (!absl::StartsWith(name, "sink"))
      continue;
    auto sink = entry.second;
    const int type = get_node_value<int>(sink, "type", 0);
    const bool encoder = type == sink_schema::kEncodeFile || type == sink_schema::kEncodeStitchedFile ||
        type == sink_schema::kEncodeProgram4KFile || type == sink_schema::kEncodeProgramMobileFile;
    if (watch && type == sink_schema::kWebRtc) {
      if (stitching_calibration_only || have_preview)
        return absl::InvalidArgumentError("Watch Program needs one Program preview output");
      sink["enable"] = 1;
      sink["sync"] = 0;
      have_preview = true;
    } else if (!encoder)
      sink["enable"] = 0;
    else {
      if (stitching_calibration_only && is_enabled(sink) && type != sink_schema::kEncodeStitchedFile)
        return absl::InvalidArgumentError("Stitching Calibration encoding jobs can only save Archive Stitched");
      have_encoder |= is_enabled(sink);
    }
  }
  if (watch && !have_preview)
    return absl::InvalidArgumentError("The compute installation has no Program WebRTC output");
  if (!have_encoder)
    return absl::InvalidArgumentError("An encoding job requires at least one enabled file encoder");
  if (game_id_.empty() || !get_node_value(config_, "pipeline.application.complete-configuration", false))
    return absl::InvalidArgumentError("An encoding job requires a game and complete configuration");
  for (const char* name : {"hmstitcher", "ds-playtracker", "hmplaycropper"}) {
    auto element = pipeline[name];
    if (!element.IsMap())
      continue;
    element["show"] = 0;
    if (element["private-properties"].IsMap() && element["private-properties"]["show"].IsDefined())
      element["private-properties"]["show"] = 0;
    auto typed = element["properties"];
    if (!typed.IsMap())
      continue;
    for (auto entry : typed) {
      auto key = entry.first.as<std::string>();
      std::replace(key.begin(), key.end(), '_', '-');
      if (key == "plugin-private-config")
        entry.second = entry.second.as<std::string>() + ";show=0";
    }
  }
  return configure_job_telemetry(pipeline, stitching_calibration_only);
}

absl::Status Configurator::configure_job_telemetry(YAML::Node& pipeline, bool stitching_calibration_only) {
  bool capture = true;
  HM_ASSIGN_OR_RETURN(capture, get_yaml_bool_value(config_, "telemetry.enabled", true));
  HM_ASSIGN_OR_RETURN(capture, get_yaml_bool_value(config_, "hstream_ui.job.capture_telemetry", capture));
  if (stitching_calibration_only)
    capture = false;
  auto properties = pipeline["ds-playtracker"]["private-properties"];
  const auto normalized_key = [](std::string key) {
    std::replace(key.begin(), key.end(), '_', '-');
    return key;
  };
  const auto is_telemetry_directory = [&](const std::string& key) {
    const auto normalized = normalized_key(key);
    return normalized == "telemetry-db-dir" || normalized == "telemetry-csv-dir";
  };
  // Both spellings assign the same runtime field, in YAML insertion order.
  // Resolve that value before replacing the aliases with one canonical key.
  std::string telemetry_directory;
  std::vector<std::string> directory_keys;
  if (properties.IsMap()) {
    for (auto entry : properties) {
      const auto key = entry.first.as<std::string>();
      if (is_telemetry_directory(key)) {
        telemetry_directory = entry.second.as<std::string>();
        directory_keys.push_back(key);
      }
    }
  }
  for (const auto& key : directory_keys)
    properties.remove(key);
  // A typed plugin-private-config replaces the entire serialized private map.
  // Its final directory wins; a string without a directory needs the default.
  const auto typed_properties = pipeline["ds-playtracker"]["properties"];
  if (typed_properties.IsMap()) {
    for (auto entry : typed_properties) {
      if (normalized_key(entry.first.as<std::string>()) != "plugin-private-config")
        continue;
      telemetry_directory.clear();
      for (const auto pair : absl::StrSplit(entry.second.as<std::string>(), ';')) {
        const std::vector<std::string> tokens = absl::StrSplit(pair, '=');
        if (tokens.size() == 2 && is_telemetry_directory(tokens[0]))
          telemetry_directory = tokens[1];
      }
    }
  }
  if (capture) {
    if (!get_node_value(pipeline, "ds-playtracker.enable", false))
      return absl::InvalidArgumentError("DriveGPT capture requires the Program camera tracker in a managed job");
    if (telemetry_directory.empty()) {
      auto root = user_config::output_root(config_);
      if (!root.ok())
        return root.status();
      const auto managed_work = hm::publication::EnvironmentWorkingDirectory();
      telemetry_directory = managed_work.empty() ? (*root / game_id_).string() : managed_work.string();
    }
    fs::path confined_telemetry;
    HM_ASSIGN_OR_RETURN(
        confined_telemetry, hm::game_storage::ConfineWorkDirectory(resolved_game_dir(), telemetry_directory));
    telemetry_directory = confined_telemetry.string();
    properties["telemetry-game-id"] = game_id_;
  } else {
    telemetry_directory.clear();
  }
  try {
    hm::publication::RequireTelemetry(capture);
  } catch (const std::exception& error) {
    return absl::InternalError(error.what());
  }
  properties["telemetry-db-dir"] = telemetry_directory;
  // Typed private strings are applied last by the bin builders. Reassert the
  // telemetry selection without changing a live session's preview controls.
  auto typed = pipeline["ds-playtracker"]["properties"];
  if (typed.IsMap()) {
    for (auto entry : typed) {
      if (normalized_key(entry.first.as<std::string>()) != "plugin-private-config")
        continue;
      entry.second = entry.second.as<std::string>() + ";telemetry-db-dir=" + telemetry_directory +
          ";telemetry-game-id=" + game_id_;
    }
  }
  return absl::OkStatus();
}

absl::Status Configurator::configure_archive_codecs(YAML::Node& pipeline) const {
  const auto preference = get_node(config_, "video_out.prefer_h264");
  if (!preference || !preference->IsScalar())
    return absl::InvalidArgumentError("Effective baseline requires video_out.prefer_h264");
  bool prefer_h264;
  try {
    prefer_h264 = preference->as<bool>();
  } catch (const YAML::Exception&) {
    return absl::InvalidArgumentError("video_out.prefer_h264 must be a boolean");
  }
  for (auto entry : pipeline) {
    if (!entry.first.IsScalar() || !absl::StartsWith(entry.first.Scalar(), "sink") || !entry.second.IsMap())
      continue;
    auto sink = entry.second;
    const auto type = get_node_value<int>(sink, "type", 0);
    if (type == sink_schema::kEncodeStitchedFile) {
      // Panoramas retain HEVC, including 10-bit output when resolved above.
      const bool main10 = get_node_value<int>(sink, "codec", 0) == sink_schema::kCodecH265 &&
          get_node_value<int>(sink, "profile", 0) == 1;
      sink["codec"] = sink_schema::kCodecH265;
      sink["enc-type"] = sink_schema::kHardwareEncoder;
      sink["profile"] = main10 ? 1 : 0;
      continue;
    }
    const bool mobile = type == sink_schema::kEncodeProgramMobileFile;
    if (!mobile && (!prefer_h264 || !is_enabled(sink)))
      continue;
    if (!mobile && type != sink_schema::kEncodeFile && type != sink_schema::kEncodeProgram4KFile)
      continue;
    bool h264 = mobile;
    if (!mobile) {
      const auto geometry = pipeline["hmplaycropper"];
      guint width = get_node_value<guint>(geometry, "output-width", 0);
      guint height = get_node_value<guint>(geometry, "output-height", 0);
      if (type == sink_schema::kEncodeProgram4KFile) {
        // This route already promises a UHD bound regardless of the canvas.
        // Use its actual fitted aspect when known, so a small output is not
        // rejected just because the full UHD box exceeds an older GPU's limit.
        const auto uhd = hm::fit_encoder_dimensions(width, height, {2, 2, 3840, 2160});
        width = uhd ? uhd->first : 3840;
        height = uhd ? uhd->second : 2160;
      }
      const int global_gpu_id = get_node_value<int>(pipeline, "application.global-gpu-id", -1);
      const guint gpu_id = get_node_value<guint>(sink, "gpu-id", global_gpu_id < 0 ? 0U : guint(global_gpu_id));
      GstElement* encoder = gst_element_factory_make("nvv4l2h264enc", nullptr);
      const auto limits = encoder
          ? hm::query_encoder_dimensions(encoder, false, gpu_id)
          : std::nullopt;
      if (encoder)
        gst_object_unref(encoder);
      if (!limits)
        return absl::UnavailableError("Could not query the selected GPU's H.264 archive limits");
      const auto fitted = hm::fit_encoder_dimensions(width, height, *limits);
      h264 = fitted && fitted->first == width && fitted->second == height;
      // An unresolved one-pass canvas cannot establish that H.264 fits. Keep
      // HEVC rather than resize the eventual recording to make it fit H.264.
      g_print(
          "HSTREAM_ARCHIVE_CODEC sink=%s width=%u height=%u codec=%s\n",
          entry.first.Scalar().c_str(),
          width,
          height,
          h264 ? "h264" : "hevc");
    }
    sink["codec"] = h264 ? sink_schema::kCodecH264 : sink_schema::kCodecH265;
    sink["enc-type"] = sink_schema::kHardwareEncoder;
    if (h264)
      sink["profile"] = 4;
    else
      sink["profile"] = 0;
  }
  return absl::OkStatus();
}

absl::Status Configurator::configure_encode_file_outputs(
    YAML::Node& pipeline,
    const std::vector<std::string>& source_video_paths) const {
  if (game_id_.empty()) {
    return absl::OkStatus();
  }

  fs::path game_directory;
  if (resolved_game_dir_.has_value()) {
    game_directory = *resolved_game_dir_;
  } else {
    fs::path game_root;
    HM_ASSIGN_OR_RETURN(game_root, hm::user_config::game_root(config_));
    game_directory = game_root / game_id_;
  }

  const auto has_audio_for_sink = [&](int sink_id) {
    for (auto kv : pipeline) {
      const std::string key = kv.first.as<std::string>();
      if (!absl::StartsWith(key, "hmaudio")) {
        continue;
      }
      YAML::Node audio_node = kv.second;
      if (!is_enabled(audio_node)) {
        continue;
      }
      const int dest = get_node_value<int>(audio_node, "dest", static_cast<int>(DEST_INDEPENDENT));
      if (dest != static_cast<int>(DEST_SINK) && dest != static_cast<int>(DEST_MULTI_SINK)) {
        continue;
      }
      const int audio_sink_id = get_node_value<int>(audio_node, "sink-id", -1);
      if (audio_sink_id == sink_id) {
        return true;
      }
      if (dest == static_cast<int>(DEST_MULTI_SINK) && audio_node["multi-sink-ids"].IsDefined()) {
        const std::string multi_sink_ids = get_node_value<std::string>(audio_node, "multi-sink-ids", "");
        for (const absl::string_view token : absl::StrSplit(multi_sink_ids, ',', absl::SkipWhitespace())) {
          if (!token.empty() && std::stoi(std::string(token)) == sink_id) {
            return true;
          }
        }
        continue;
      }
      if (audio_sink_id == -1) {
        return true;
      }
    }
    return false;
  };

  struct ArchiveOutput {
    YAML::Node sink_node;
    std::string section;
    int sink_id;
    int codec;
    fs::path configured_path;
    bool bitrate_is_explicit;
    bool stitched;
    bool program_4k;
    bool program_mobile;
  };

  std::optional<fs::path> output_work_dir;
  std::map<std::string, std::string> claimed_output_paths;
  std::vector<ArchiveOutput> archive_outputs;

  for (auto kv : pipeline) {
    const std::string key = kv.first.as<std::string>();
    if (!absl::StartsWith(key, "sink")) {
      continue;
    }
    YAML::Node sink_node = kv.second;
    if (!is_enabled(sink_node)) {
      continue;
    }
    const int sink_type = get_node_value<int>(sink_node, "type", 0);
    if (sink_type != sink_schema::kEncodeFile && sink_type != sink_schema::kEncodeStitchedFile &&
        sink_type != sink_schema::kEncodeProgram4KFile && sink_type != sink_schema::kEncodeProgramMobileFile) {
      continue;
    }

    if (!output_work_dir.has_value()) {
      auto configured_output_root = user_config::output_root(config_);
      if (!configured_output_root.ok())
        return configured_output_root.status();
      output_work_dir = hm::publication::EnvironmentWorkingDirectory();
      if (output_work_dir->empty())
        output_work_dir = *configured_output_root / game_id_;
    }

    const int sink_id = get_node_value<int>(sink_node, "sink-id", -1);
    const int codec = get_node_value<int>(sink_node, "codec", 0);
    std::string output_file = get_node_value<std::string>(sink_node, "output-file", "");
    if (!is_valid_yaml_value_string(output_file) || output_file == kLegacyDefaultOutputName) {
      // Each route falls back to its own name. Handing them all the Program
      // master's would resolve two archives to one file.
      output_file = sink_type == sink_schema::kEncodeProgram4KFile ? "program_4k_output.mkv"
          : sink_type == sink_schema::kEncodeProgramMobileFile     ? "program_mobile_output.mkv"
          : sink_type == sink_schema::kEncodeStitchedFile           ? "stitched_output.mkv"
                                                                   : kDefaultOutputVideoName;
    }

    fs::path output_path(output_file);
    if (encode_job_ && hm::publication::EnvironmentManifest().empty())
      output_path.replace_extension(".mp4");
    const bool output_was_rebased = !output_path.has_parent_path();
    if (output_was_rebased) {
      output_path = *output_work_dir / output_path;
    }
    if (output_was_rebased && has_audio_for_sink(sink_id)) {
      output_path = add_audio_suffix_to_output_path(output_path.string());
    }
    if (hm::publication::EnvironmentManifest().empty())
      output_path = hm::output_label::WorkingPath(output_path, config_["output"]["label"].as<std::string>());
    if (output_path.is_relative()) {
      output_path = fs::absolute(output_path);
    }

    fs::path confined_output_parent;
    HM_ASSIGN_OR_RETURN(
        confined_output_parent, hm::game_storage::ConfineWorkDirectory(game_directory, output_path.parent_path()));
    output_path = confined_output_parent / output_path.filename();
    HM_RETURN_IF_ERROR(configurator_internal::claim_unique_archive_output_path(claimed_output_paths, output_path, key));
    const int canonical_bitrate_rank = explicit_value_rank("video_out.bit_rate");
    const int native_bitrate_rank = explicit_value_rank("pipeline." + key + ".bitrate");
    const auto canonical_bitrate = get_node(config_, "video_out.bit_rate");
    const bool canonical_bitrate_is_fixed =
        canonical_bitrate.has_value() && !canonical_bitrate->IsNull() && canonical_bitrate_rank >= 1;
    const bool native_bitrate_is_fixed =
        sink_node["bitrate"].IsDefined() && !sink_node["bitrate"].IsNull() && native_bitrate_rank >= 1;
    // The mobile copy always carries its own resolved bitrate. Letting it fall
    // through to source-bits-per-pixel would hand a phone the camera's
    // acquisition rate, which is the thing this route exists to not do.
    const bool mobile = sink_type == sink_schema::kEncodeProgramMobileFile;
    archive_outputs.push_back(
        {sink_node,
         key,
         sink_id,
         codec,
         std::move(output_path),
         mobile || (sink_type == sink_schema::kEncodeFile && canonical_bitrate_is_fixed) || native_bitrate_is_fixed,
         sink_type == sink_schema::kEncodeStitchedFile,
         sink_type == sink_schema::kEncodeProgram4KFile,
         mobile});
  }

  const bool has_auto_program_bitrate =
      std::any_of(archive_outputs.begin(), archive_outputs.end(), [](const ArchiveOutput& output) {
        return !output.stitched && !output.bitrate_is_explicit;
      });
  const bool has_auto_stitched_bitrate =
      std::any_of(archive_outputs.begin(), archive_outputs.end(), [](const ArchiveOutput& output) {
        return output.stitched && !output.bitrate_is_explicit;
      });
  const std::optional<SourceBitrateReference> program_bitrate_reference =
      has_auto_program_bitrate ? select_program_source_bitrate_reference(source_video_paths) : std::nullopt;
  const std::optional<SourceBitrateReference> stitched_bitrate_reference =
      has_auto_stitched_bitrate ? select_source_bitrate_reference(source_video_paths) : std::nullopt;
  if ((has_auto_program_bitrate && !program_bitrate_reference.has_value()) ||
      (has_auto_stitched_bitrate && !stitched_bitrate_reference.has_value())) {
    g_printerr(
        "Warning: source video bitrate metadata is unavailable; encode-file sinks will retain their configured "
        "bitrate\n");
  }
  const auto log_bitrate_reference = [](const char* route, const std::optional<SourceBitrateReference>& reference) {
    if (!reference.has_value())
      return;
    g_print(
        "HSTREAM_ARCHIVE_BITRATE_REFERENCE route=%s bitrate=%" G_GUINT64_FORMAT " width=%" G_GUINT64_FORMAT
        " height=%" G_GUINT64_FORMAT " ratio=%" G_GUINT64_FORMAT "/%" G_GUINT64_FORMAT " source=%s\n",
        route,
        reference->bitrate,
        reference->width,
        reference->height,
        reference->bitrate_per_pixel.numerator,
        reference->bitrate_per_pixel.denominator,
        reference->path.c_str());
    std::fflush(stdout);
  };
  log_bitrate_reference("program", program_bitrate_reference);
  log_bitrate_reference("stitched", stitched_bitrate_reference);

  // The mobile copy's keyframe interval is configured in seconds but set on the
  // encoder in frames, so it needs the source rate. Refuse rather than fall
  // back: the DeepStream default is 30 frames, which on 59.94 fps hockey is a
  // keyframe twice a second and is most of what this route is avoiding.
  std::optional<guint> mobile_iframeinterval;
  // Only resolve the canonical seconds when they are going to be used. A
  // sink-local interval at an equal or higher layer wins outright, and a value
  // that lost must not be able to fail the run.
  const auto mobile_uses_canonical_seconds = [&](const ArchiveOutput& output) {
    if (!output.program_mobile)
      return false;
    const int native_rank = explicit_value_rank("pipeline." + output.section + ".iframeinterval");
    return native_rank < 1 ||
        native_rank < explicit_value_rank("video_out.program_mobile.keyframe_interval_seconds");
  };
  if (std::any_of(archive_outputs.begin(), archive_outputs.end(), mobile_uses_canonical_seconds)) {
    constexpr const char* kSecondsPath = "video_out.program_mobile.keyframe_interval_seconds";
    const auto seconds_node = get_node(config_, kSecondsPath);
    if (!seconds_node.has_value() || !seconds_node->IsScalar())
      return absl::InvalidArgumentError(std::string("Effective baseline is missing supported key ") + kSecondsPath);
    double seconds = 0.0;
    try {
      seconds = seconds_node->as<double>();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid " + std::string(kSecondsPath) + ": " + error.what());
    }
    if (!(seconds > 0.0) || !std::isfinite(seconds))
      return absl::InvalidArgumentError(std::string(kSecondsPath) + " must be a positive number of seconds");
    const auto frame_rate = get_node_value<int>(pipeline, "source0.frame-decimation", 0) > 0
        ? std::optional<double>(
              pipeline["source0"]["camera-fps-n"].as<double>() / pipeline["source0"]["camera-fps-d"].as<double>())
        : select_source_frame_rate(source_video_paths);
    if (!frame_rate.has_value())
      return absl::InvalidArgumentError(
          "The mobile Program archive needs the source frame rate to resolve " + std::string(kSecondsPath) +
          ", and no selected source reported one");
    const auto frames = hm::keyframe_interval_frames(seconds, *frame_rate);
    if (!frames)
      return absl::InvalidArgumentError(
          TO_STRING(kSecondsPath << "=" << seconds << " at " << *frame_rate << " fps is not a usable keyframe interval"));
    mobile_iframeinterval = static_cast<guint>(*frames);
    g_print(
        "HSTREAM_ARCHIVE_KEYFRAME_INTERVAL route=program-mobile seconds=%g fps=%g frames=%u\n",
        seconds,
        *frame_rate,
        *mobile_iframeinterval);
    std::fflush(stdout);
  }

  // Do not reserve, recover, or mutate any output until the complete sink set
  // has passed the duplicate-writer preflight above.
  for (ArchiveOutput& archive_output : archive_outputs) {
    YAML::Node sink_node = archive_output.sink_node;
    const int sink_id = archive_output.sink_id;
    const int codec = archive_output.codec;
    fs::path output_path = archive_output.configured_path;
    const char* const route_kind = archive_output.program_4k ? "program-4k"
        : archive_output.program_mobile                      ? "program-mobile"
        : archive_output.stitched                            ? "stitched"
                                                             : "program";

    const std::optional<SourceBitrateReference>& bitrate_reference =
        archive_output.stitched ? stitched_bitrate_reference : program_bitrate_reference;
    if (bitrate_reference.has_value() && !archive_output.bitrate_is_explicit) {
      sink_node["bitrate"] =
          std::to_string(std::min<uint64_t>(bitrate_reference->bitrate, static_cast<uint64_t>(G_MAXINT)));
      sink_node["bitrate-per-pixel-numerator"] = std::to_string(bitrate_reference->bitrate_per_pixel.numerator);
      sink_node["bitrate-per-pixel-denominator"] = std::to_string(bitrate_reference->bitrate_per_pixel.denominator);
    }
    // A direct native property wins only at the same or a higher explicit
    // layer, as everywhere else. Testing merely whether one exists would let a
    // saved per-sink value defeat a CLI override of the canonical seconds.
    if (mobile_uses_canonical_seconds(archive_output) && mobile_iframeinterval.has_value())
      sink_node["iframeinterval"] = static_cast<int>(*mobile_iframeinterval);
    if (archive_output.program_mobile) {
      // This route's bitrate is a fixed target. Per-pixel scaling fields left
      // in a saved config would reach the encoder's caps probe and replace it.
      sink_node.remove("bitrate-per-pixel-numerator");
      sink_node.remove("bitrate-per-pixel-denominator");
      // A native override that won still has to be a usable value; these reach
      // unsigned encoder properties, where -1 becomes 4294967295.
      for (const char* key : {"bitrate", "iframeinterval"}) {
        const auto node = sink_node[key];
        if (!node.IsDefined() || node.IsNull())
          continue;
        int64_t value = 0;
        try {
          value = node.as<int64_t>();
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError(
              TO_STRING("Invalid pipeline." << archive_output.section << "." << key << ": " << error.what()));
        }
        if (value <= 0 || value > G_MAXINT)
          return absl::InvalidArgumentError(TO_STRING(
              "pipeline." << archive_output.section << "." << key
                          << " must be a positive native integer for the mobile Program archive"));
      }
    }

    const fs::path parent = output_path.parent_path();
    if (!parent.empty()) {
      std::error_code ec;
      fs::create_directories(parent, ec);
      if (ec) {
        return absl::InternalError(
            TO_STRING("Failed to create output directory \"" << parent.string() << "\": " << ec.message()));
      }
    }

    const std::string configured_output_path = output_path.lexically_normal().string();
    if (archive_lock_fds_.find(configured_output_path) == archive_lock_fds_.end()) {
      auto archive_lock = configurator_internal::acquire_archive_output_lock(output_path);
      if (!archive_lock.ok())
        return archive_lock.status();
      archive_lock_fds_.emplace(configured_output_path, *archive_lock);
    }

    auto stale_recoveries = configurator_internal::recover_stale_archive_work_files(output_path);
    if (!stale_recoveries.ok())
      return stale_recoveries.status();
    for (const fs::path& recovery_path : *stale_recoveries) {
      g_print(
          "HSTREAM_OUTPUT_RECOVERY type=archive sink=%d kind=%s path=%s\n",
          sink_id,
          route_kind,
          recovery_path.string().c_str());
    }
    if (!stale_recoveries->empty())
      std::fflush(stdout);

    auto recovered_output = configurator_internal::preserve_existing_archive_work_file(output_path);
    if (!recovered_output.ok())
      return recovered_output.status();
    if (recovered_output->has_value()) {
      g_print(
          "HSTREAM_OUTPUT_RECOVERY type=archive sink=%d kind=%s path=%s\n",
          sink_id,
          route_kind,
          recovered_output->value().string().c_str());
      std::fflush(stdout);
    }

    const char* archive_run_id = g_getenv("HSTREAM_ARCHIVE_RUN_ID");
    if (archive_run_id && *archive_run_id) {
      auto existing_run_path = archive_run_paths_.find(configured_output_path);
      if (existing_run_path != archive_run_paths_.end()) {
        output_path = existing_run_path->second;
      } else {
        const bool managed = !hm::publication::EnvironmentManifest().empty();
        std::string owned_run_id;
        try {
          // A managed manifest owns these paths across failed publication and
          // later jobs. Keep them outside legacy stale-run recovery, and give
          // each replacement calibration Configurator a fresh reservation.
          owned_run_id = managed ? hm::recording::NewGuid() : "v3-" + std::to_string(::getpid()) + "-" + archive_run_id;
        } catch (const std::exception& error) {
          return absl::InternalError(error.what());
        }
        auto unique_output =
            configurator_internal::reserve_unique_archive_work_file(output_path, owned_run_id, managed);
        if (!unique_output.ok())
          return unique_output.status();
        output_path = *unique_output;
        auto work_lock = configurator_internal::acquire_archive_work_owner_lock(output_path);
        if (!work_lock.ok()) {
          ::unlink(output_path.c_str());
          ::unlink(configurator_internal::archive_work_owner_lock_path(output_path).c_str());
          return work_lock.status();
        }
        archive_work_lock_fds_.emplace(configured_output_path, *work_lock);
        archive_run_paths_.emplace(configured_output_path, output_path);
        if (managed) {
          try {
            // Even unused calibration reservations can be outside the private
            // workspace. Register their exact inodes before the sink writes.
            hm::publication::RegisterScratch(output_path);
            hm::publication::RegisterScratch(
                configurator_internal::archive_work_owner_lock_path(output_path), {}, *work_lock);
          } catch (const std::exception& error) {
            return absl::InternalError(error.what());
          }
        }
      }
    }

    set_container_from_output_extension(sink_node, output_path);
    sink_node["output-file"] = output_path.string();
    const std::string normalized_output_path = output_path.lexically_normal().string();
    struct stat previous_output{};
    const gboolean output_existed =
        ::stat(normalized_output_path.c_str(), &previous_output) == 0 && S_ISREG(previous_output.st_mode);
    const gint64 previous_size = output_existed ? static_cast<gint64>(previous_output.st_size) : -1;
    const gint64 previous_mtime_ms = output_existed
        ? static_cast<gint64>(previous_output.st_mtim.tv_sec) * 1000 + previous_output.st_mtim.tv_nsec / 1000000
        : -1;
    g_print(
        "HSTREAM_OUTPUT type=archive sink=%d kind=%s existed=%d size=%" G_GINT64_FORMAT " mtime-ms=%" G_GINT64_FORMAT
        " codec=%s path=%s\n",
        sink_id,
        route_kind,
        output_existed,
        previous_size,
        previous_mtime_ms,
        codec == sink_schema::kCodecH265 ? "hevc" : (codec == sink_schema::kCodecH264 ? "h264" : "unknown"),
        normalized_output_path.c_str());
    std::fflush(stdout);
  }

  return absl::OkStatus();
}

void Configurator::log_enabled_bins(const YAML::Node& pipeline) const {
  std::set<std::string> all_enabled;
  for (const auto& item : pipeline) {
    std::string key = item.first.as<std::string>();
    if (is_enabled(pipeline[key])) {
      all_enabled.emplace(key);
    }
  }
  if (!all_enabled.empty()) {
    std::stringstream ss;
    ss << "Enabled bins: \n";
    for (const std::string& s : all_enabled) {
      ss << "  " << s << '\n';
    }
    std::cout << ss.str() << std::flush;
  }
}

Configurator::Configurator(const std::string& game_id, const std::string& config_root_dir, int override_gpu_id)
    : game_id_(game_id), config_root_dir_(config_root_dir), override_gpu_id_(override_gpu_id) {
  // Constructor
}
Configurator::~Configurator() {
  for (const auto& [_, lock_fd] : playtracker_runtime_lock_fds_)
    ::close(lock_fd);
  for (const auto& [_, lock_fd] : archive_work_lock_fds_)
    ::close(lock_fd);
  for (const auto& [_, lock_fd] : archive_lock_fds_)
    ::close(lock_fd);
}

std::vector<size_t> Configurator::enable_source_types(
    const std::set<NvDsSourceType>& source_enums,
    bool disable_others) {
  std::vector<size_t> source_ids;
  YAML::Node pipeline = config_["pipeline"];
  if (!pipeline.IsDefined()) {
    return source_ids;
  }
  for (auto kv : pipeline) {
    std::string key = kv.first.as<std::string>();
    if (absl::StartsWith(key, "source")) {
      YAML::Node src_node = kv.second;
      const NvDsSourceType type = static_cast<NvDsSourceType>(get_node_value(src_node, "type", 0));
      if (!type) {
        std::cerr << "Source entry has no type" << std::endl;
        continue;
      }
      if (source_enums.count(type)) {
        src_node[kEnableFlagField] = "1";
        if (!has_node(src_node, "source-id", /*non_null=*/true)) {
          std::cerr << "No source-id in enabled source section: " << key << std::endl;
          source_ids.emplace_back(std::numeric_limits<size_t>::max());
        } else {
          source_ids.emplace_back(src_node["source-id"].as<int>());
        }
      } else if (disable_others) {
        src_node[kEnableFlagField] = "0";
      }
    }
  }
  return source_ids;
}

size_t Configurator::disable_source_types(const std::set<NvDsSourceType>& source_enums) {
  size_t count = 0;
  YAML::Node pipeline = config_["pipeline"];
  if (!pipeline.IsDefined()) {
    return count;
  }
  for (auto kv : pipeline) {
    std::string key = kv.first.as<std::string>();
    if (absl::StartsWith(key, "source")) {
      YAML::Node src_node = kv.second;
      const NvDsSourceType type = static_cast<NvDsSourceType>(get_node_value(src_node, "type", 0));
      if (!type) {
        std::cerr << "Source entry has no type" << std::endl;
        continue;
      }
      if (source_enums.count(type)) {
        src_node[kEnableFlagField] = "0";
      }
    }
  }
  return count;
}

std::string Configurator::file_maybe_in_game_dir(const std::string& basename) {
  if (basename.empty()) {
    return basename;
  }
  const fs::path p(basename);
  if (p.is_absolute()) {
    return p.string();
  }
  const absl::Status snapshot_status = ensure_user_config_snapshot();
  if (!snapshot_status.ok()) {
    std::cerr << snapshot_status << '\n';
    return p.string();
  }
  return (resolved_game_dir() / p).string();
}

absl::Status Configurator::ensure_user_config_snapshot() {
  if (user_config_snapshot_.has_value() && resolved_game_dir_.has_value())
    return absl::OkStatus();

  user_config::Snapshot user_snapshot;
  HM_ASSIGN_OR_RETURN(user_snapshot, user_config::load_snapshot_or_create());
  const YAML::Node& user_overlay = user_snapshot.values;
  auto root = user_config::game_root(user_overlay);
  if (!root.ok())
    return root.status();
  user_config_snapshot_ = YAML::Clone(user_overlay);
  user_config_snapshot_path_ = user_snapshot.path;
  resolved_game_dir_ = game_id_.empty() ? fs::path() : *root / game_id_;
  return absl::OkStatus();
}

std::filesystem::path Configurator::resolved_game_dir() {
  const absl::Status status = ensure_user_config_snapshot();
  if (!status.ok()) {
    std::cerr << status << '\n';
    return game_id_.empty() ? fs::path() : fs::path("/games") / game_id_;
  }
  return *resolved_game_dir_;
}

std::filesystem::path Configurator::get_game_dir(const std::string& game_id) {
  if (game_id.empty()) {
    return {};
  }
  YAML::Node user_overlay(YAML::NodeType::Map);
  auto loaded = user_config::load_or_create();
  if (loaded.ok()) {
    user_overlay = *loaded;
  } else {
    std::cerr << loaded.status() << '\n';
  }
  auto root = user_config::game_root(user_overlay);
  if (root.ok())
    return *root / game_id;
  std::cerr << root.status() << '\n';
  return fs::path("/games") / game_id;
}

std::filesystem::path Configurator::get_private_config_file_name(const std::string& game_id) {
  return hm::game_storage::StatePath(get_game_dir(game_id), "config.yaml");
}

absl::StatusOr<std::optional<YAML::Node>> Configurator::load_private_config() {
  HM_RETURN_IF_ERROR(ensure_user_config_snapshot());
  const fs::path game_dir = resolved_game_dir();
  const fs::path private_config_file = hm::game_storage::StatePath(game_dir, "config.yaml");
  if (private_config_file.parent_path().empty() || !fs::is_directory(private_config_file.parent_path())) {
    return std::nullopt;
  }
  auto private_config = stitching::load_game_config_file(private_config_file);
  if (!private_config.ok())
    return private_config.status();
  if (!private_config->has_value())
    return *private_config;

  bool requires_live_output_reconciliation = true;
  const YAML::Node& loaded = **private_config;
  if (loaded && loaded.IsMap()) {
    const YAML::Node rink = loaded["rink"];
    if (!rink || !rink.IsDefined()) {
      requires_live_output_reconciliation = false;
    } else if (rink.IsMap()) {
      const YAML::Node pending_generation = rink["stitched_output_pending_generation"];
      const YAML::Node pending_authorization = rink["stitched_output_pending_authorization_id"];
      requires_live_output_reconciliation = (pending_generation && pending_generation.IsDefined()) ||
          (pending_authorization && pending_authorization.IsDefined());
    }
  }
  if (!requires_live_output_reconciliation)
    return *private_config;

  auto live_output_reconciliation = stitching::reconcile_inactive_live_stitched_output_authorization(game_dir.string());
  if (!live_output_reconciliation.ok()) {
    std::cerr << live_output_reconciliation.status() << '\n';
    return live_output_reconciliation.status();
  }
  return stitching::load_game_config_file(private_config_file);
}

absl::Status Configurator::save_private_config(
    const YAML::Node& private_config,
    const std::string& expected_invalidation_id,
    bool remove_canvas_artifacts) {
  return save_private_config_with_backend_claim_impl(
      private_config, expected_invalidation_id, remove_canvas_artifacts, nullptr);
}

absl::Status Configurator::save_private_config_with_backend_claim(
    const YAML::Node& private_config,
    const std::string& expected_invalidation_id,
    const stitching::StitchingBackendChoices& backend_choices) {
  return save_private_config_with_backend_claim_impl(
      private_config, expected_invalidation_id, /*remove_rink_masks=*/false, &backend_choices);
}

absl::Status Configurator::save_private_config_with_backend_claim_impl(
    const YAML::Node& private_config,
    const std::string& expected_invalidation_id,
    bool remove_canvas_artifacts,
    const stitching::StitchingBackendChoices* backend_choices) {
  HM_RETURN_IF_ERROR(ensure_user_config_snapshot());
  const fs::path game_dir = resolved_game_dir();
  auto config_lock = stitching::GameConfigTransactionLock::Acquire(game_dir);
  if (!config_lock.ok())
    return config_lock.status();
  const fs::path private_config_file = hm::game_storage::StatePath(game_dir, "config.yaml");
  YAML::Node latest;
  try {
    if (fs::is_regular_file(private_config_file))
      latest = YAML::LoadFile(private_config_file.string());
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Failed to merge private config: " + std::string(error.what()));
  }
  HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(latest, expected_invalidation_id));
  YAML::Node merged = stitching::apply_game_config_diff(persisted_private_config_, private_config, latest);
  if (backend_choices != nullptr) {
    HM_RETURN_IF_ERROR(
        stitching::reserve_stitching_backend_generation_in_config(merged, expected_invalidation_id, *backend_choices));
  }
  std::string contents;
  if (!is_empty_yaml_document(merged))
    contents = YAML::Dump(merged) + "\n";
  absl::Status status;
  if (remove_canvas_artifacts) {
    auto removed =
        stitching::publish_game_config_without_rink_masks(game_dir, contents, /*remove_stitched_snapshot=*/true);
    status = removed.ok() ? absl::OkStatus() : removed.status();
  } else {
    status = stitching::publish_game_config(game_dir, contents);
  }
  if (status.ok())
    persisted_private_config_ = YAML::Clone(private_config);
  return status;
}

absl::Status Configurator::persist_stitch_frame_time_override(const std::string& normalized_stitch_frame_time) {
  const std::string requested = normalized_stitch_frame_time.empty() ? "00:00:00" : normalized_stitch_frame_time;
  int64_t requested_time_ns = 0;
  int64_t lower_layer_time_ns = 0;
  try {
    requested_time_ns = stitch_frame_time_to_nanoseconds(requested);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid stitch-frame override: " + std::string(error.what()));
  }
  HM_ASSIGN_OR_RETURN(lower_layer_time_ns, private_stitch_frame_time(lower_layer_config_));
  int64_t previous_time_ns = 0;
  HM_ASSIGN_OR_RETURN(previous_time_ns, private_stitch_frame_time(config_));
  std::string selected_fingerprint;
  HM_ASSIGN_OR_RETURN(selected_fingerprint, stitching::player_frame_selection_fingerprint(private_config_));
  if (!selected_fingerprint.empty()) {
    if (previous_time_ns != requested_time_ns)
      return absl::FailedPreconditionError(
          "The saved player-rich frames fix the reference time. Restore that time or explicitly change the frame "
          "count to replace the selection; the saved frames have been preserved.");
    // The plan binds the persisted anchor spelling as well as its effective
    // decode time. Do not remove a redundant override from a frozen selection.
    return absl::OkStatus();
  }
  config_["stitching"]["stitch_frame_time"] = requested;
  if (requested_time_ns == lower_layer_time_ns) {
    remove_yaml_key_path(private_config_, {"stitching", "stitch_frame_time"});
  } else {
    private_config_["stitching"]["stitch_frame_time"] = requested;
  }

  std::string expected_invalidation_id;
  try {
    const std::string status = get_node_value(config_, "hstream_ui.stitching_calibration.status", std::string());
    const std::string invalidation_id =
        get_node_value(config_, "hstream_ui.stitching_calibration.invalidation_id", std::string());
    if ((status == "pending" || status == "complete") && !invalidation_id.empty()) {
      expected_invalidation_id = invalidation_id;
    }
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to persist stitch-frame override: " + std::string(error.what()));
  }
  return save_private_config(private_config_, expected_invalidation_id);
}

absl::Status Configurator::resolve_effective_stitching_camera(bool force_video_discovery) {
  stitching::StitchCameraSelection camera;
  HM_ASSIGN_OR_RETURN(camera, stitching::read_stitch_camera_selection(config_));
  auto rank = [&](const char* key) {
    const auto value = get_node(config_, key);
    return value.has_value() && !value->IsNull() ? explicit_value_rank(key) : -1;
  };
  const int fov_rank = std::max(rank("stitching.camera_fov.horizontal_fov"), rank("stitching.camera_fov.vertical_fov"));
  const int lens_rank = std::max(
      {rank("stitching.input_lens.projection"),
       rank("stitching.input_lens.optimization"),
       rank("stitching.input_lens.distortion"),
       rank("stitching.input_lens.center_offset")});
  const int camera_rank = rank("stitching.camera_config");
  const int auto_fov_rank = rank("stitching.camera_automation.fov"),
            auto_lens_rank = rank("stitching.camera_automation.lens");
  if (auto_fov_rank >= 0 && camera_rank > auto_fov_rank)
    camera.auto_fov = camera.configuration == "auto";
  if (auto_lens_rank >= 0 && camera_rank > auto_lens_rank)
    camera.auto_lens = camera.configuration == "auto";
  if (auto_fov_rank < 0 && auto_lens_rank < 0 && camera.configuration == "auto" &&
      (std::max(fov_rank, lens_rank) > camera_rank || std::max(fov_rank, lens_rank) >= 3)) {
    camera.configuration = "manual"; // Preserve older explicit optics.
    camera.auto_fov = false;
    camera.auto_lens = false;
  } else {
    if (fov_rank > auto_fov_rank && (fov_rank > camera_rank || fov_rank >= 3))
      camera.auto_fov = false;
    if (lens_rank > auto_lens_rank && (lens_rank > camera_rank || lens_rank >= 3))
      camera.auto_lens = false;
  }
  const int input_cameras_rank = rank("stitching.input_cameras");
  if (camera_rank > input_cameras_rank)
    camera.input_cameras.clear();
  for (auto& [source, values] : camera.input_cameras) {
    if (rank("stitching.camera_fov.horizontal_fov") > input_cameras_rank)
      values.horizontal_fov = camera.horizontal_fov;
    if (rank("stitching.camera_fov.vertical_fov") > input_cameras_rank)
      values.vertical_fov = camera.vertical_fov;
    YAML::Node lens;
    for (const char* key : {"projection", "optimization", "distortion", "center_offset"}) {
      const auto path = std::string("stitching.input_lens.") + key;
      if (rank(path.c_str()) > input_cameras_rank)
        lens[key] = YAML::Clone(config_["stitching"]["input_lens"][key]);
    }
    HM_ASSIGN_OR_RETURN(values.input_lens, stitching::ReadStitchInputLens(lens, values.input_lens));
  }
  // Re-selecting an automatic source explicitly releases an older snapshot.
  const int auto_rank = std::max(
      {camera_rank, camera.automatic_fov() ? auto_fov_rank : -1, camera.automatic_lens() ? auto_lens_rank : -1});
  if ((camera.automatic_fov() || camera.automatic_lens()) && auto_rank > rank("stitching.auto_input_lens_frozen"))
    config_["stitching"]["auto_input_lens_frozen"] = false;
  bool live_sources = false;
  for (const auto& [_, source] : get_enabled_sources(config_["pipeline"])) {
    const int type = source["type"].as<int>();
    live_sources |= type == NV_DS_SOURCE_CAMERA_CSI || type == NV_DS_SOURCE_CAMERA_V4L2;
  }
  const auto auto_lens =
      stitching::ReadAutoInputLensForGame(resolved_game_dir(), config_, camera, force_video_discovery, live_sources);
  stitching::write_stitch_camera_selection(config_, auto_lens.camera);
  if (!auto_lens.message.empty())
    std::cerr << auto_lens.message << std::endl;
  return absl::OkStatus();
}

absl::Status Configurator::persist_effective_stitching_backend_choices(const std::string& expected_invalidation_id) {
  const auto canonical_matcher = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.control_point_matcher");
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.control_point_matcher must be a scalar value");
    }
    stitching::ControlPointMatcher matcher;
    HM_ASSIGN_OR_RETURN(
        matcher, stitching::ParseControlPointMatcher(node.has_value() ? node->as<std::string>() : std::string()));
    return std::string(stitching::ControlPointMatcherName(matcher));
  };
  const auto canonical_backend = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.mapping_backend");
    if (!node.has_value()) {
      return std::string(stitching::MappingBackendName(stitching::MappingBackend::kNona));
    }
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.mapping_backend must be a scalar value");
    }
    stitching::MappingBackend backend;
    HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(node->as<std::string>()));
    return std::string(stitching::MappingBackendName(backend));
  };
  const auto canonical_autooptimizer = [](const YAML::Node& root) -> absl::StatusOr<bool> {
    const auto node = get_node(root, "stitching.run_autooptimizer");
    if (!node.has_value())
      return true;
    if (!node->IsScalar())
      return absl::InvalidArgumentError("stitching.run_autooptimizer must be a boolean scalar");
    try {
      return node->as<bool>();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(
          "stitching.run_autooptimizer must be true or false: " + std::string(error.what()));
    }
  };
  const auto canonical_projection = [](const YAML::Node& root) -> absl::StatusOr<std::string> {
    const auto node = get_node(root, "stitching.projection");
    if (node.has_value() && !node->IsScalar()) {
      return absl::InvalidArgumentError("stitching.projection must be a scalar value");
    }
    stitching::StitchProjection projection = stitching::StitchProjection::kGeneralPanini;
    HM_ASSIGN_OR_RETURN(
        projection, stitching::ParseStitchProjection(node.has_value() ? node->as<std::string>() : std::string()));
    return std::string(stitching::StitchProjectionName(projection));
  };

  std::string matcher_name;
  HM_ASSIGN_OR_RETURN(matcher_name, canonical_matcher(config_));
  std::string backend_name;
  HM_ASSIGN_OR_RETURN(backend_name, canonical_backend(config_));
  bool run_autooptimizer = true;
  HM_ASSIGN_OR_RETURN(run_autooptimizer, canonical_autooptimizer(config_));
  std::string projection_name;
  HM_ASSIGN_OR_RETURN(projection_name, canonical_projection(config_));
  stitching::ControlPointMatcher matcher;
  HM_ASSIGN_OR_RETURN(matcher, stitching::ParseControlPointMatcher(matcher_name));
  stitching::MappingBackend backend;
  HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(backend_name));
  stitching::StitchProjection projection;
  HM_ASSIGN_OR_RETURN(projection, stitching::ParseStitchProjection(projection_name));
  const auto configured_projection = get_node(config_, "stitching.projection");
  if (backend != stitching::MappingBackend::kNona &&
      (!configured_projection.has_value() ||
       explicit_value_rank("stitching.projection") < explicit_value_rank("stitching.mapping_backend"))) {
    projection = stitching::StitchProjection::kRectilinear;
    projection_name = stitching::StitchProjectionName(projection);
  }
  HM_RETURN_IF_ERROR(stitching::ValidateMappingBackendProjection(backend, projection));
  if (backend == stitching::MappingBackend::kNona && !run_autooptimizer) {
    return absl::InvalidArgumentError("The nona mapping backend requires stitching.run_autooptimizer=true");
  }

  const auto generated_matcher =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.control_point_matcher");
  const auto generated_backend =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.mapping_backend");
  const auto generated_autooptimizer =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.run_autooptimizer");
  const auto generated_projection =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.projection");
  const auto generated_projection_parameters =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.projection_parameters");
  const auto generated_projection_framing =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.projection_framing");
  const auto generated_previous_matcher =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_control_point_matcher");
  const auto generated_previous_backend =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend");
  const auto generated_previous_autooptimizer =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_run_autooptimizer");
  const auto generated_previous_projection =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection");
  const auto generated_previous_projection_parameters =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection_parameters");
  const auto generated_previous_projection_framing =
      get_node(private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection_framing");
  const auto generated_previous_generated_projection_parameters = get_node(
      private_config_, "hstream_ui.generated_stitching_backend_choices.previous_generated_projection_parameters");
  const auto private_matcher = get_node(private_config_, "stitching.control_point_matcher");
  const auto private_backend = get_node(private_config_, "stitching.mapping_backend");
  const auto private_autooptimizer = get_node(private_config_, "stitching.run_autooptimizer");
  const auto private_projection = get_node(private_config_, "stitching.projection");
  const auto private_projection_framing_node = get_node(private_config_, "stitching.projection_framing");
  const auto persisted_matcher = get_node(persisted_private_config_, "stitching.control_point_matcher");
  const auto persisted_backend = get_node(persisted_private_config_, "stitching.mapping_backend");
  const auto persisted_autooptimizer = get_node(persisted_private_config_, "stitching.run_autooptimizer");
  const auto persisted_projection = get_node(persisted_private_config_, "stitching.projection");
  const auto persisted_generated_matcher =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.control_point_matcher");
  const auto persisted_generated_backend =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.mapping_backend");
  const auto persisted_generated_autooptimizer =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.run_autooptimizer");
  const auto persisted_generated_projection =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.projection");
  const auto persisted_generated_projection_parameters =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.projection_parameters");
  const auto persisted_generated_projection_framing =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.projection_framing");
  const auto persisted_previous_matcher = get_node(
      persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_control_point_matcher");
  const auto persisted_previous_backend =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_mapping_backend");
  const auto persisted_previous_autooptimizer =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_run_autooptimizer");
  const auto persisted_previous_projection =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection");
  const auto persisted_previous_projection_parameters = get_node(
      persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection_parameters");
  const auto persisted_previous_projection_framing =
      get_node(persisted_private_config_, "hstream_ui.generated_stitching_backend_choices.previous_projection_framing");
  const auto persisted_previous_generated_projection_parameters = get_node(
      persisted_private_config_,
      "hstream_ui.generated_stitching_backend_choices.previous_generated_projection_parameters");
  const auto persisted_projection_framing = get_node(persisted_private_config_, "stitching.projection_framing");
  const auto parsed_boolean = [](const std::optional<YAML::Node>& node) -> std::optional<bool> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      return node->as<bool>();
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_numeric_sequence = [](const std::optional<YAML::Node>& node) -> std::optional<std::vector<double>> {
    if (!node.has_value() || !node->IsSequence())
      return std::nullopt;
    try {
      std::vector<double> values;
      values.reserve(node->size());
      for (const YAML::Node& item : *node) {
        if (!item.IsScalar())
          return std::nullopt;
        const double value = item.as<double>();
        if (!std::isfinite(value))
          return std::nullopt;
        values.push_back(value);
      }
      return values;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto configured_parameters =
      [](const YAML::Node& root,
         const std::optional<YAML::Node>& projection_node) -> std::optional<std::vector<double>> {
    if (!projection_node.has_value() || !projection_node->IsScalar())
      return std::nullopt;
    try {
      const auto projection = stitching::ParseStitchProjection(projection_node->as<std::string>());
      if (!projection.ok())
        return std::nullopt;
      auto parameters = stitching::read_stitch_projection_parameters(root, *projection);
      return parameters.ok() ? std::optional<std::vector<double>>(*parameters) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_projection =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::StitchProjection> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto projection = stitching::ParseStitchProjection(node->as<std::string>());
      return projection.ok() ? std::optional<stitching::StitchProjection>(*projection) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_framing =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::StitchProjectionFraming> {
    if (!node.has_value() || !node->IsMap())
      return std::nullopt;
    YAML::Node wrapper(YAML::NodeType::Map);
    wrapper["stitching"]["projection_framing"] = YAML::Clone(*node);
    const auto framing = stitching::read_stitch_projection_framing(wrapper);
    return framing.ok() ? std::optional<stitching::StitchProjectionFraming>(*framing) : std::nullopt;
  };
  const auto parsed_matcher =
      [](const std::optional<YAML::Node>& node) -> std::optional<stitching::ControlPointMatcher> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto matcher = stitching::ParseControlPointMatcher(node->as<std::string>());
      return matcher.ok() ? std::optional<stitching::ControlPointMatcher>(*matcher) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const auto parsed_backend = [](const std::optional<YAML::Node>& node) -> std::optional<stitching::MappingBackend> {
    if (!node.has_value() || !node->IsScalar())
      return std::nullopt;
    try {
      const auto backend = stitching::ParseMappingBackend(node->as<std::string>());
      return backend.ok() ? std::optional<stitching::MappingBackend>(*backend) : std::nullopt;
    } catch (const YAML::Exception&) {
      return std::nullopt;
    }
  };
  const std::optional<bool> generated_autooptimizer_value = parsed_boolean(generated_autooptimizer);
  const std::optional<bool> private_autooptimizer_value = parsed_boolean(private_autooptimizer);
  const std::optional<bool> persisted_autooptimizer_value = parsed_boolean(persisted_autooptimizer);
  const std::optional<bool> persisted_generated_autooptimizer_value = parsed_boolean(persisted_generated_autooptimizer);
  const std::optional<bool> persisted_previous_autooptimizer_value = parsed_boolean(persisted_previous_autooptimizer);
  const std::optional<std::vector<double>> generated_projection_parameter_values =
      parsed_numeric_sequence(generated_projection_parameters);
  const std::optional<std::vector<double>> private_projection_parameter_values =
      configured_parameters(private_config_, private_projection);
  const std::optional<std::vector<double>> persisted_generated_projection_parameter_values =
      parsed_numeric_sequence(persisted_generated_projection_parameters);
  const std::optional<std::vector<double>> persisted_projection_parameter_values =
      configured_parameters(persisted_private_config_, persisted_projection);
  const auto generated_projection_framing_value = parsed_framing(generated_projection_framing);
  const auto private_projection_framing_value = parsed_framing(private_projection_framing_node);
  const auto persisted_generated_projection_framing_value = parsed_framing(persisted_generated_projection_framing);
  const auto persisted_projection_framing_value = parsed_framing(persisted_projection_framing);
  const auto generated_projection_value = parsed_projection(generated_projection);
  const auto private_projection_value = parsed_projection(private_projection);
  const auto persisted_generated_projection_value = parsed_projection(persisted_generated_projection);
  const auto persisted_projection_value = parsed_projection(persisted_projection);
  const auto generated_matcher_value = parsed_matcher(generated_matcher);
  const auto private_matcher_value = parsed_matcher(private_matcher);
  const auto persisted_matcher_value = parsed_matcher(persisted_matcher);
  const auto persisted_generated_matcher_value = parsed_matcher(persisted_generated_matcher);
  const auto generated_backend_value = parsed_backend(generated_backend);
  const auto private_backend_value = parsed_backend(private_backend);
  const auto persisted_backend_value = parsed_backend(persisted_backend);
  const auto persisted_generated_backend_value = parsed_backend(persisted_generated_backend);
  const auto generated_previous_projection_value = generated_previous_projection.has_value()
      ? parsed_projection(generated_previous_projection)
      : generated_projection_value;
  const auto persisted_previous_projection_value = persisted_previous_projection.has_value()
      ? parsed_projection(persisted_previous_projection)
      : persisted_generated_projection_value;
  const auto metadata_parameters_valid = [&parsed_numeric_sequence](
                                             const std::optional<YAML::Node>& parameters,
                                             const std::optional<stitching::StitchProjection>& parameter_projection) {
    if (!parameters.has_value())
      return true;
    const auto values = parsed_numeric_sequence(parameters);
    return parameter_projection.has_value() && values.has_value() &&
        stitching::ValidateStitchProjectionParameters(*parameter_projection, *values).ok();
  };
  const auto previous_backend_tuple_valid = [&parsed_backend, &parsed_boolean, &parsed_projection](
                                                const std::optional<YAML::Node>& previous_backend_node,
                                                const std::optional<YAML::Node>& previous_projection_node,
                                                const std::optional<YAML::Node>& previous_autooptimizer_node) {
    const auto previous_backend_value = parsed_backend(previous_backend_node);
    const auto previous_projection_value = parsed_projection(previous_projection_node);
    const auto previous_autooptimizer_value = parsed_boolean(previous_autooptimizer_node);
    if ((previous_backend_node.has_value() && !previous_backend_value.has_value()) ||
        (previous_projection_node.has_value() && !previous_projection_value.has_value()) ||
        (previous_autooptimizer_node.has_value() && !previous_autooptimizer_value.has_value())) {
      return false;
    }
    if (!previous_backend_value.has_value())
      return true;
    std::optional<stitching::StitchProjection> effective_previous_projection = previous_projection_value;
    if (!effective_previous_projection.has_value() && *previous_backend_value != stitching::MappingBackend::kNona) {
      effective_previous_projection = stitching::StitchProjection::kRectilinear;
    }
    return (!effective_previous_projection.has_value() ||
            stitching::ValidateMappingBackendProjection(*previous_backend_value, *effective_previous_projection)
                .ok()) &&
        (*previous_backend_value != stitching::MappingBackend::kNona || !previous_autooptimizer_value.has_value() ||
         *previous_autooptimizer_value);
  };
  const bool generated_parameter_metadata_valid =
      metadata_parameters_valid(generated_previous_projection_parameters, generated_previous_projection_value) &&
      metadata_parameters_valid(generated_previous_generated_projection_parameters, generated_projection_value) &&
      (!generated_previous_matcher.has_value() || parsed_matcher(generated_previous_matcher).has_value()) &&
      (!generated_previous_backend.has_value() || parsed_backend(generated_previous_backend).has_value()) &&
      (!generated_previous_projection.has_value() || generated_previous_projection_value.has_value()) &&
      (!generated_previous_projection_framing.has_value() ||
       parsed_framing(generated_previous_projection_framing).has_value()) &&
      previous_backend_tuple_valid(
          generated_previous_backend, generated_previous_projection, generated_previous_autooptimizer);
  const bool persisted_parameter_metadata_valid =
      metadata_parameters_valid(persisted_previous_projection_parameters, persisted_previous_projection_value) &&
      metadata_parameters_valid(
          persisted_previous_generated_projection_parameters, persisted_generated_projection_value) &&
      (!persisted_previous_matcher.has_value() || parsed_matcher(persisted_previous_matcher).has_value()) &&
      (!persisted_previous_backend.has_value() || parsed_backend(persisted_previous_backend).has_value()) &&
      (!persisted_previous_projection.has_value() || persisted_previous_projection_value.has_value()) &&
      (!persisted_previous_projection_framing.has_value() ||
       parsed_framing(persisted_previous_projection_framing).has_value()) &&
      previous_backend_tuple_valid(
          persisted_previous_backend, persisted_previous_projection, persisted_previous_autooptimizer);
  const bool generated_parameters_match_private = !generated_projection_parameters.has_value() ||
      (generated_projection_parameter_values.has_value() && private_projection_parameter_values.has_value() &&
       *generated_projection_parameter_values == *private_projection_parameter_values);
  const bool persisted_generated_parameters_match = !persisted_generated_projection_parameters.has_value() ||
      (persisted_generated_projection_parameter_values.has_value() &&
       persisted_projection_parameter_values.has_value() &&
       *persisted_generated_projection_parameter_values == *persisted_projection_parameter_values);
  const bool generated_framing_matches_private = !generated_projection_framing.has_value() ||
      (generated_projection_framing_value.has_value() && private_projection_framing_value.has_value() &&
       *generated_projection_framing_value == *private_projection_framing_value &&
       generated_projection_framing_value->rotation_inherited == private_projection_framing_value->rotation_inherited);
  const bool persisted_generated_framing_matches = !persisted_generated_projection_framing.has_value() ||
      (persisted_generated_projection_framing_value.has_value() && persisted_projection_framing_value.has_value() &&
       *persisted_generated_projection_framing_value == *persisted_projection_framing_value &&
       persisted_generated_projection_framing_value->rotation_inherited ==
           persisted_projection_framing_value->rotation_inherited);
  const bool private_values_present = private_matcher_value.has_value() && private_backend_value.has_value() &&
      private_projection_value.has_value() && private_autooptimizer_value.has_value();
  const bool persisted_matcher_present = persisted_matcher.has_value() && persisted_matcher->IsScalar();
  const bool persisted_backend_present = persisted_backend.has_value() && persisted_backend->IsScalar();
  const bool persisted_projection_present = persisted_projection.has_value() && persisted_projection->IsScalar();
  const bool persisted_autooptimizer_present = persisted_autooptimizer_value.has_value();
  const bool persisted_generated_projection_matches =
      (!persisted_generated_projection.has_value() && !persisted_projection.has_value()) ||
      (persisted_generated_projection_value.has_value() && persisted_projection_value.has_value() &&
       *persisted_projection_value == *persisted_generated_projection_value);
  const bool persisted_generated_autooptimizer_matches = !persisted_generated_autooptimizer_value.has_value() ||
      (persisted_generated_autooptimizer_value.has_value() && persisted_autooptimizer_value.has_value() &&
       *persisted_generated_autooptimizer_value == *persisted_autooptimizer_value);
  // Older releases generated only subsets of the optimizer/projection fields.
  // Treat the matching mandatory matcher/backend pair plus every generated
  // optional field as one generated tuple so migrations do not preserve a
  // generated backend as user intent.
  const bool persisted_values_are_generated = persisted_generated_matcher_value.has_value() &&
      persisted_generated_backend_value.has_value() && persisted_matcher_value.has_value() &&
      persisted_backend_value.has_value() && *persisted_matcher_value == *persisted_generated_matcher_value &&
      *persisted_backend_value == *persisted_generated_backend_value && persisted_generated_autooptimizer_matches &&
      persisted_generated_projection_matches && persisted_generated_parameters_match &&
      persisted_generated_framing_matches && persisted_parameter_metadata_valid;
  const bool generated_private_values = generated_matcher_value.has_value() && generated_backend_value.has_value() &&
      generated_autooptimizer_value.has_value() && generated_projection.has_value() &&
      generated_projection->IsScalar() && private_values_present &&
      *private_matcher_value == *generated_matcher_value && *private_backend_value == *generated_backend_value &&
      private_projection_value.has_value() && generated_projection_value.has_value() &&
      *private_projection_value == *generated_projection_value &&
      *private_autooptimizer_value == *generated_autooptimizer_value && generated_parameters_match_private &&
      generated_framing_matches_private && generated_parameter_metadata_valid;
  // A failed publication can leave generated values in memory. Repeating the
  // save must retain explicit CLI choices instead of reverting them to baseline.
  const bool inherit_backend_choices = explicit_value_rank("stitching.control_point_matcher") < 3 &&
      explicit_value_rank("stitching.mapping_backend") < 3 && explicit_value_rank("stitching.projection") < 3 &&
      explicit_value_rank("stitching.run_autooptimizer") < 3 &&
      explicit_value_rank("stitching.projection_parameters." + projection_name) < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_fov") < 3 &&
      explicit_value_rank("stitching.projection_framing.horizontal_fov") < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_canvas") < 3 &&
      explicit_value_rank("stitching.projection_framing.auto_crop") < 3 &&
      explicit_value_rank("stitching.projection_framing.rotation_degrees") < 3 &&
      explicit_value_rank("stitching.projection_framing.crop") < 3;
  const bool effective_values_are_generated_private = inherit_backend_choices && generated_private_values &&
      *private_matcher_value == matcher && *private_backend_value == backend && private_projection_value.has_value() &&
      projection == *private_projection_value && run_autooptimizer == *private_autooptimizer_value;
  YAML::Node effective_backend_config = config_;
  if (effective_values_are_generated_private) {
    // Repeating a worker save must recover the original private intent as well
    // as inherited defaults, just as a fresh Configurator load would. Dropping
    // the whole private tuple here changes a previously reserved generation.
    YAML::Node restored_private = YAML::Clone(private_config_);
    if (!stitching::restore_generated_stitching_backend_choices(restored_private))
      return absl::FailedPreconditionError("Cannot restore generated stitching backend choices before saving");
    effective_backend_config.reset(merge_nodes(YAML::Clone(lower_layer_config_), restored_private, false));
    HM_ASSIGN_OR_RETURN(matcher_name, canonical_matcher(effective_backend_config));
    HM_ASSIGN_OR_RETURN(backend_name, canonical_backend(effective_backend_config));
    HM_ASSIGN_OR_RETURN(run_autooptimizer, canonical_autooptimizer(effective_backend_config));
    HM_ASSIGN_OR_RETURN(projection_name, canonical_projection(effective_backend_config));
    HM_ASSIGN_OR_RETURN(matcher, stitching::ParseControlPointMatcher(matcher_name));
    HM_ASSIGN_OR_RETURN(backend, stitching::ParseMappingBackend(backend_name));
    HM_ASSIGN_OR_RETURN(projection, stitching::ParseStitchProjection(projection_name));
    if (backend != stitching::MappingBackend::kNona &&
        !get_node(effective_backend_config, "stitching.projection").has_value()) {
      projection = stitching::StitchProjection::kRectilinear;
      projection_name = stitching::StitchProjectionName(projection);
    }
    HM_RETURN_IF_ERROR(stitching::ValidateMappingBackendProjection(backend, projection));
    if (backend == stitching::MappingBackend::kNona && !run_autooptimizer) {
      return absl::InvalidArgumentError("The nona mapping backend requires stitching.run_autooptimizer=true");
    }
  }

  std::vector<double> projection_parameters;
  HM_ASSIGN_OR_RETURN(
      projection_parameters, stitching::read_stitch_projection_parameters(effective_backend_config, projection));
  stitching::StitchProjectionFraming projection_framing;
  HM_ASSIGN_OR_RETURN(projection_framing, stitching::read_stitch_projection_framing(effective_backend_config));
  if (backend == stitching::MappingBackend::kNona) {
    HM_RETURN_IF_ERROR(
        stitching::ValidateStitchProjectionFraming(projection, projection_parameters, projection_framing));
  }
  stitching::StitchCameraSelection camera;
  HM_ASSIGN_OR_RETURN(camera, stitching::read_stitch_camera_selection(config_));

  config_["stitching"]["control_point_matcher"] = matcher_name;
  config_["stitching"]["mapping_backend"] = backend_name;
  config_["stitching"]["projection"] = projection_name;
  config_["stitching"]["run_autooptimizer"] = run_autooptimizer;
  stitching::write_stitch_projection_parameters(config_, projection, projection_parameters);
  stitching::write_stitch_projection_framing(config_, projection_framing);
  stitching::write_stitch_camera_selection(config_, camera);

  stitching::ControlPointSelection selection;
  HM_ASSIGN_OR_RETURN(selection, stitching::read_control_point_selection(config_));
  stitching::ControlPointResolution resolution;
  HM_ASSIGN_OR_RETURN(resolution, stitching::read_control_point_resolution(config_));
  stitching::ControlPointFiltering filtering;
  HM_ASSIGN_OR_RETURN(filtering, stitching::read_control_point_filtering(config_));
  hm::onnx::ExecutionProvider provider;
  HM_ASSIGN_OR_RETURN(provider, stitching::read_control_point_execution_provider(config_));
  std::string calibration_frame_selection_fingerprint;
  HM_ASSIGN_OR_RETURN(calibration_frame_selection_fingerprint, stitching::player_frame_selection_fingerprint(config_));
  std::string manual_points;
  HM_ASSIGN_OR_RETURN(manual_points, stitching::manual_control_point_fingerprint(config_));
  const stitching::StitchingBackendChoices backend_choices{
      matcher_name,
      backend_name,
      projection_name,
      run_autooptimizer,
      projection_parameters,
      projection_framing,
      camera,
      resolution,
      provider,
      calibration_frame_selection_fingerprint,
      manual_points,
      filtering,
      selection};

  bool provider_changed = false;
  HM_ASSIGN_OR_RETURN(
      provider_changed, stitching::materialize_control_point_execution_provider(private_config_, config_));
  bool filtering_changed = false;
  HM_ASSIGN_OR_RETURN(filtering_changed, stitching::materialize_control_point_filtering(private_config_, config_));
  bool selection_changed = false;
  HM_ASSIGN_OR_RETURN(selection_changed, stitching::materialize_control_point_selection(private_config_, config_));
  bool resolution_changed = false;
  HM_ASSIGN_OR_RETURN(resolution_changed, stitching::materialize_control_point_resolution(private_config_, config_));
  bool rink_context_changed = false;
  HM_ASSIGN_OR_RETURN(rink_context_changed, stitching::materialize_stitch_rink_context(private_config_, config_));
  bool mask_time_changed = false;
  HM_ASSIGN_OR_RETURN(mask_time_changed, stitching::materialize_rink_mask_frame_time(private_config_, config_));
  std::vector<double> private_projection_parameters;
  HM_ASSIGN_OR_RETURN(
      private_projection_parameters, stitching::read_stitch_projection_parameters(private_config_, projection));
  // Omitted private framing leaves inherit the baseline/user layer. Comparing
  // them against the parser's structural defaults would spuriously rewrite a
  // restored partial map and discard its generated-choice provenance.
  const YAML::Node private_framing_config =
      merge_nodes(YAML::Clone(lower_layer_config_), YAML::Clone(private_config_), false);
  stitching::StitchProjectionFraming private_projection_framing;
  HM_ASSIGN_OR_RETURN(private_projection_framing, stitching::read_stitch_projection_framing(private_framing_config));
  stitching::StitchProjectionFraming private_worker_framing;
  HM_ASSIGN_OR_RETURN(private_worker_framing, stitching::read_stitch_projection_framing(private_config_));
  const bool materializes_inherited_framing =
      private_projection_framing == projection_framing && private_worker_framing != projection_framing;
  const bool needs_worker_framing = !expected_invalidation_id.empty() && backend == stitching::MappingBackend::kNona &&
      private_worker_framing != projection_framing;
  YAML::Node private_camera_config = YAML::Clone(lower_layer_config_);
  const YAML::Node private_stitching = private_config_["stitching"];
  if (private_stitching && private_stitching.IsMap()) {
    for (const char* key :
         {"camera_configs",
          "camera_config",
          "camera_fov",
          "input_lens",
          "camera_automation",
          "input_cameras",
          "input_start_times"}) {
      const YAML::Node value = private_stitching[key];
      if (value && value.IsDefined())
        private_camera_config["stitching"][key] = YAML::Clone(value);
    }
  }
  stitching::StitchCameraSelection private_camera;
  HM_ASSIGN_OR_RETURN(private_camera, stitching::read_stitch_camera_selection(private_camera_config));

  std::optional<YAML::Node> displaced_generated_projection_parameters;
  const auto displaced_parameters = get_node(private_config_, "stitching.projection_parameters." + projection_name);
  if (displaced_parameters.has_value() && displaced_parameters->IsSequence())
    displaced_generated_projection_parameters = YAML::Clone(*displaced_parameters);
  std::optional<std::string> private_parameter_projection;
  if (private_projection.has_value() && private_projection->IsScalar()) {
    try {
      const auto parsed_private_projection = stitching::ParseStitchProjection(private_projection->as<std::string>());
      if (parsed_private_projection.ok())
        private_parameter_projection = stitching::StitchProjectionName(*parsed_private_projection);
    } catch (const YAML::Exception&) {
    }
  }
  const bool generated_projection_displaces_inactive_parameters =
      displaced_generated_projection_parameters.has_value() &&
      displaced_generated_projection_parameters->IsSequence() &&
      (!private_parameter_projection.has_value() || *private_parameter_projection != projection_name);

  const auto frozen = get_node(config_, "stitching.auto_input_lens_frozen");
  const auto private_frozen = get_node(private_config_, "stitching.auto_input_lens_frozen");
  const bool freeze_changed =
      frozen.has_value() && (!private_frozen.has_value() || YAML::Dump(*frozen) != YAML::Dump(*private_frozen));
  const bool private_matches = private_matcher_value.has_value() && *private_matcher_value == matcher &&
      private_backend_value.has_value() && *private_backend_value == backend && private_projection_value.has_value() &&
      *private_projection_value == projection && private_autooptimizer_value.has_value() &&
      *private_autooptimizer_value == run_autooptimizer && private_projection_parameters == projection_parameters &&
      private_projection_framing == projection_framing && private_camera == camera &&
      private_camera.same_automation(camera);
  if (private_matches && !needs_worker_framing) {
    // Materializing independent runtime choices must not expand an unchanged
    // partial framing map or discard retained backend restoration metadata.
    if (freeze_changed)
      private_config_["stitching"]["auto_input_lens_frozen"] = YAML::Clone(*frozen);
    if (freeze_changed || provider_changed || filtering_changed || selection_changed || resolution_changed ||
        rink_context_changed || mask_time_changed || loaded_generated_stitching_backend_choices_ ||
        !expected_invalidation_id.empty()) {
      HM_RETURN_IF_ERROR(
          save_private_config_with_backend_claim(private_config_, expected_invalidation_id, backend_choices));
      loaded_generated_stitching_backend_choices_ = false;
    }
    return absl::OkStatus();
  }

  private_config_["stitching"]["control_point_matcher"] = matcher_name;
  private_config_["stitching"]["mapping_backend"] = backend_name;
  private_config_["stitching"]["projection"] = projection_name;
  private_config_["stitching"]["run_autooptimizer"] = run_autooptimizer;
  stitching::write_stitch_projection_parameters(private_config_, projection, projection_parameters);
  stitching::write_stitch_projection_framing(private_config_, projection_framing);
  stitching::write_stitch_camera_selection(private_config_, camera);
  if (frozen.has_value())
    private_config_["stitching"]["auto_input_lens_frozen"] = YAML::Clone(*frozen);
  if (private_values_present && !generated_private_values && inherit_backend_choices &&
      !materializes_inherited_framing) {
    remove_yaml_key_path(private_config_, {"hstream_ui", "generated_stitching_backend_choices"});
  } else {
    private_config_["hstream_ui"]["generated_stitching_backend_choices"]["control_point_matcher"] = matcher_name;
    private_config_["hstream_ui"]["generated_stitching_backend_choices"]["mapping_backend"] = backend_name;
    private_config_["hstream_ui"]["generated_stitching_backend_choices"]["projection"] = projection_name;
    private_config_["hstream_ui"]["generated_stitching_backend_choices"]["run_autooptimizer"] = run_autooptimizer;
    YAML::Node generated_parameters(YAML::NodeType::Sequence);
    for (double parameter : projection_parameters)
      generated_parameters.push_back(parameter);
    private_config_["hstream_ui"]["generated_stitching_backend_choices"]["projection_parameters"] =
        generated_parameters;
    YAML::Node generated_framing =
        private_config_["hstream_ui"]["generated_stitching_backend_choices"]["projection_framing"];
    generated_framing["auto_fov"] = projection_framing.auto_fov;
    generated_framing["horizontal_fov"] = projection_framing.horizontal_fov;
    generated_framing["auto_canvas"] = projection_framing.auto_canvas;
    generated_framing["auto_crop"] = projection_framing.auto_crop;
    generated_framing["rotation_degrees"] =
        std::vector<double>(projection_framing.rotation_degrees.begin(), projection_framing.rotation_degrees.end());
    generated_framing["crop"] = std::vector<double>(projection_framing.crop.begin(), projection_framing.crop.end());
    // Generated-value restoration compares the persisted tuple without venue
    // context; preserve omission here while immutable generation claims record
    // the resolved rotation separately.
    if (projection_framing.rotation_inherited)
      generated_framing.remove("rotation_degrees");
    if (persisted_values_are_generated && persisted_previous_matcher.has_value() &&
        persisted_previous_matcher->IsScalar()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_control_point_matcher"] =
          persisted_previous_matcher->as<std::string>();
    } else if (persisted_matcher_present && !persisted_values_are_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_control_point_matcher"] =
          persisted_matcher->as<std::string>();
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_control_point_matcher"});
    }
    if (persisted_values_are_generated && persisted_previous_backend.has_value() &&
        persisted_previous_backend->IsScalar()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"] =
          persisted_previous_backend->as<std::string>();
    } else if (persisted_backend_present && !persisted_values_are_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_mapping_backend"] =
          persisted_backend->as<std::string>();
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_mapping_backend"});
    }
    const bool persisted_autooptimizer_is_generated =
        persisted_values_are_generated && persisted_generated_autooptimizer_value.has_value();
    if (persisted_autooptimizer_is_generated && persisted_previous_autooptimizer_value.has_value()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_run_autooptimizer"] =
          *persisted_previous_autooptimizer_value;
    } else if (persisted_autooptimizer_present && !persisted_autooptimizer_is_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_run_autooptimizer"] =
          *persisted_autooptimizer_value;
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_run_autooptimizer"});
    }
    const bool persisted_projection_is_generated =
        persisted_values_are_generated && persisted_generated_projection.has_value();
    if (persisted_projection_is_generated && persisted_previous_projection.has_value() &&
        persisted_previous_projection->IsScalar()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection"] =
          persisted_previous_projection->as<std::string>();
    } else if (persisted_projection_present && !persisted_projection_is_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection"] =
          persisted_projection->as<std::string>();
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection"});
    }
    const bool persisted_parameters_are_generated =
        persisted_values_are_generated && persisted_generated_projection_parameters.has_value();
    std::string persisted_parameter_projection = projection_name;
    if (persisted_projection_present) {
      const auto parsed_persisted_projection =
          stitching::ParseStitchProjection(persisted_projection->as<std::string>());
      if (parsed_persisted_projection.ok())
        persisted_parameter_projection = stitching::StitchProjectionName(*parsed_persisted_projection);
    }
    const auto persisted_parameter_path =
        get_node(persisted_private_config_, "stitching.projection_parameters." + persisted_parameter_projection);
    std::optional<YAML::Node> edited_previous_projection_parameters;
    if (persisted_parameters_are_generated && persisted_previous_projection.has_value() &&
        persisted_previous_projection->IsScalar() && persisted_generated_projection.has_value() &&
        persisted_generated_projection->IsScalar()) {
      const auto previous = stitching::ParseStitchProjection(persisted_previous_projection->as<std::string>());
      const auto generated = stitching::ParseStitchProjection(persisted_generated_projection->as<std::string>());
      if (previous.ok() && generated.ok() && *previous != *generated) {
        const auto current = get_node(
            private_config_,
            "stitching.projection_parameters." + std::string(stitching::StitchProjectionName(*previous)));
        if (current.has_value() && current->IsSequence())
          edited_previous_projection_parameters = YAML::Clone(*current);
      }
    }
    if (edited_previous_projection_parameters.has_value()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*edited_previous_projection_parameters);
    } else if (
        persisted_parameters_are_generated && persisted_previous_projection_parameters.has_value() &&
        persisted_previous_projection_parameters->IsSequence()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*persisted_previous_projection_parameters);
    } else if (
        persisted_parameter_path.has_value() && persisted_parameter_path->IsSequence() &&
        !persisted_parameters_are_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_parameters"] =
          YAML::Clone(*persisted_parameter_path);
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection_parameters"});
    }
    if (generated_projection_displaces_inactive_parameters) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_generated_projection_parameters"] =
          YAML::Clone(*displaced_generated_projection_parameters);
    } else {
      remove_yaml_key_path(
          private_config_,
          {"hstream_ui", "generated_stitching_backend_choices", "previous_generated_projection_parameters"});
    }
    const bool persisted_framing_is_generated =
        persisted_values_are_generated && persisted_generated_projection_framing.has_value();
    if (persisted_framing_is_generated && persisted_previous_projection_framing.has_value() &&
        persisted_previous_projection_framing->IsMap()) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"] =
          YAML::Clone(*persisted_previous_projection_framing);
    } else if (
        persisted_projection_framing.has_value() && persisted_projection_framing->IsMap() &&
        !persisted_framing_is_generated) {
      private_config_["hstream_ui"]["generated_stitching_backend_choices"]["previous_projection_framing"] =
          YAML::Clone(*persisted_projection_framing);
    } else {
      remove_yaml_key_path(
          private_config_, {"hstream_ui", "generated_stitching_backend_choices", "previous_projection_framing"});
    }
  }
  HM_RETURN_IF_ERROR(
      save_private_config_with_backend_claim(private_config_, expected_invalidation_id, backend_choices));
  loaded_generated_stitching_backend_choices_ = false;
  return absl::OkStatus();
}

absl::StatusOr<bool> Configurator::reconcile_stitch_frame_time_override(
    const std::string& normalized_stitch_frame_time,
    const std::string& expected_invalidation_id) {
  const std::string requested = normalized_stitch_frame_time.empty() ? "00:00:00" : normalized_stitch_frame_time;
  int64_t requested_time_ns = 0;
  try {
    requested_time_ns = stitch_frame_time_to_nanoseconds(requested);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid stitch-frame override: " + std::string(error.what()));
  }
  // Changing the frame count explicitly replaces the selected plan. Other
  // settings, including reference time, must never silently discard it.
  std::string reconciled_invalidation_id = expected_invalidation_id;
  HM_RETURN_IF_ERROR(reconcile_selected_frame_count_override(expected_invalidation_id, &reconciled_invalidation_id));

  // A config-only invocation can use the CLI timestamp for positioning, but
  // has no game-private config.yaml to own. Avoid treating the game-root
  // directory itself as a game and writing state there.
  if (game_id_.empty())
    return false;

  const fs::path game_dir = resolved_game_dir();
  auto config_transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
  if (!config_transaction.ok())
    return config_transaction.status();

  const fs::path private_config_file = hm::game_storage::StatePath(game_dir, "config.yaml");
  YAML::Node latest(YAML::NodeType::Map);
  try {
    if (fs::is_regular_file(private_config_file))
      latest = YAML::LoadFile(private_config_file.string());
    if (!latest || latest.IsNull())
      latest = YAML::Node(YAML::NodeType::Map);
    if (!latest.IsMap())
      return absl::InvalidArgumentError("Game-private config.yaml must contain a YAML map");
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Failed to load private stitch-frame state: " + std::string(error.what()));
  }

  int64_t lower_layer_time_ns = 0;
  HM_ASSIGN_OR_RETURN(lower_layer_time_ns, private_stitch_frame_time(lower_layer_config_));
  const bool private_value_present = get_node(latest, "stitching.stitch_frame_time").has_value();
  int64_t current_time_ns = lower_layer_time_ns;
  if (private_value_present)
    HM_ASSIGN_OR_RETURN(current_time_ns, private_stitch_frame_time(latest));
  const bool changed = current_time_ns != requested_time_ns;
  std::string selected_fingerprint;
  HM_ASSIGN_OR_RETURN(selected_fingerprint, stitching::player_frame_selection_fingerprint(latest));
  if (!selected_fingerprint.empty()) {
    if (changed)
      return absl::FailedPreconditionError(
          "The saved player-rich frames fix the reference time. Restore that time or explicitly change the frame "
          "count to replace the selection; the saved frames have been preserved.");
    // Keep the stored form used by the plan's source context, even when the
    // inherited value currently makes the game-private override redundant.
    return false;
  }
  const bool should_persist = requested_time_ns != lower_layer_time_ns;
  const bool persistence_changed = private_value_present != should_persist;
  if (changed || persistence_changed) {
    std::string invalidation_id = reconciled_invalidation_id;
    if (!invalidation_id.empty()) {
      const YAML::Node current_calibration = latest["hstream_ui"]["stitching_calibration"];
      const std::string current_status = current_calibration["status"] && current_calibration["status"].IsScalar()
          ? current_calibration["status"].as<std::string>()
          : std::string();
      const std::string current_owner =
          current_calibration["invalidation_id"] && current_calibration["invalidation_id"].IsScalar()
          ? current_calibration["invalidation_id"].as<std::string>()
          : std::string();
      if ((current_status != "pending" && current_status != "complete") || current_owner != invalidation_id) {
        return absl::AbortedError("Stitch-frame override invalidation owner was superseded before reconciliation");
      }
    } else if (changed) {
      gchar* generated_invalidation_id = g_uuid_string_random();
      if (!generated_invalidation_id)
        return absl::InternalError("Unable to create a stitch-frame invalidation ID");
      invalidation_id = generated_invalidation_id;
      g_free(generated_invalidation_id);
    }

    if (should_persist)
      latest["stitching"]["stitch_frame_time"] = requested;
    else
      remove_yaml_key_path(latest, {"stitching", "stitch_frame_time"});

    if (changed) {
      int configured_default = 0;
      HM_ASSIGN_OR_RETURN(configured_default, hm::stitching::read_control_point_limit(config_));
      size_t control_points = static_cast<size_t>(configured_default);
      if (get_node(latest, "hstream_ui.stitching_calibration.control_points").has_value()) {
        HM_ASSIGN_OR_RETURN(control_points, persisted_stitching_control_points(latest));
      } else if (const char* configured = g_getenv("HM_MAX_CONTROL_POINTS"); configured && *configured) {
        if (!std::all_of(configured, configured + std::strlen(configured), [](unsigned char character) {
              return std::isdigit(character);
            })) {
          return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
        }
        size_t consumed = 0;
        unsigned long long parsed = 0;
        try {
          parsed = std::stoull(configured, &consumed);
        } catch (const std::exception&) {
          return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive integer");
        }
        if (consumed != std::strlen(configured) || parsed == 0 || parsed > std::numeric_limits<size_t>::max()) {
          return absl::InvalidArgumentError("HM_MAX_CONTROL_POINTS must be a positive platform-sized integer");
        }
        control_points = static_cast<size_t>(parsed);
      }
      auto frame_count_or = saved_or_environment_stitching_calibration_frame_count(latest);
      if (!frame_count_or.ok())
        return frame_count_or.status();
      const size_t frame_count = *frame_count_or;

      YAML::Node calibration = latest["hstream_ui"]["stitching_calibration"];
      calibration["control_points"] = control_points;
      calibration["frame_count"] = frame_count;
      calibration["status"] = "pending";
      calibration["rink_mask_status"] = "pending";
      calibration["stale_from"] = "input";
      calibration["artifacts_invalidated"] = false;
      calibration["invalidation_id"] = invalidation_id;
      stitching::ClearStitchingReframeIntent(latest);
    }

    const absl::Status publish = stitching::publish_game_config(game_dir, YAML::Dump(latest) + "\n");
    if (!publish.ok())
      return publish;
  }

  private_config_ = YAML::Clone(latest);
  persisted_private_config_ = YAML::Clone(latest);
  // Reloading a reference-time override must preserve the same private intent
  // as load_config(), including explicit backend choices beneath generated
  // worker values. Preparation repeats this reconciliation between passes.
  loaded_generated_stitching_backend_choices_ =
      restore_generated_worker_choices(private_config_) || loaded_generated_stitching_backend_choices_;
  config_["stitching"]["stitch_frame_time"] = requested;
  const auto calibration = get_node(latest, "hstream_ui.stitching_calibration");
  if (calibration.has_value()) {
    config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(*calibration);
  } else {
    remove_yaml_key_path(config_, {"hstream_ui", "stitching_calibration"});
  }
  return changed;
}

absl::Status Configurator::reconcile_selected_frame_count_override(
    const std::string& expected_invalidation_id,
    std::string* changed_invalidation_id) {
  // Ordinary runs keep their existing count policy. A promoted selection needs
  // an explicit way back to ordinary capture before its immutable claim is made.
  const auto selection = get_node(private_config_, "stitching.calibration_frame_selection");
  if (!selection || selection->IsNull() || game_id_.empty())
    return absl::OkStatus();
  std::optional<YAML::Node> requested_value;
  // Only CLI-explicit entries participate (rank 3). At that same layer,
  // the native property wins over the canonical mapping; prefer its dashed spelling.
  for (const char* path :
       {"stitching.calibration_frame_count",
        "hstream_ui.stitching_calibration.frame_count",
        "pipeline.hmstitcher.calibration_frame_count",
        "pipeline.hmstitcher.calibration-frame-count"}) {
    if (explicit_value_rank(path) < 3)
      continue;
    const auto value = get_node(config_, path);
    if (!value)
      return absl::InvalidArgumentError("Missing explicit calibration frame count");
    requested_value = YAML::Clone(*value);
  }
  if (!requested_value)
    return absl::OkStatus();
  YAML::Node count_config;
  count_config["stitching"]["calibration_frame_count"] = *requested_value;
  size_t requested_count;
  HM_ASSIGN_OR_RETURN(requested_count, persisted_stitching_calibration_frame_count(count_config));
  std::string previous_selection;
  HM_ASSIGN_OR_RETURN(previous_selection, stitching::player_frame_selection_fingerprint(private_config_));
  // The validated plan owns its count even when optional saved bookkeeping is
  // absent. This check deliberately does not require the original media.
  const size_t previous_count = (*selection)["selected"].size();
  config_["stitching"]["calibration_frame_count"] = requested_count;
  config_["hstream_ui"]["stitching_calibration"]["frame_count"] = requested_count;
  config_["pipeline"]["hmstitcher"]["calibration-frame-count"] = requested_count;
  remove_yaml_key_path(config_, {"pipeline", "hmstitcher", "calibration_frame_count"});
  if (requested_count == previous_count)
    return absl::OkStatus();
  const char* environment_count = g_getenv("HM_STITCH_CALIBRATION_FRAME_COUNT");
  if (environment_count && *environment_count) {
    size_t count;
    HM_ASSIGN_OR_RETURN(count, configured_stitching_calibration_frame_count_from_environment());
    if (count != requested_count)
      return absl::InvalidArgumentError(
          "Explicit calibration frame count conflicts with HM_STITCH_CALIBRATION_FRAME_COUNT");
  }
  const fs::path game_dir = resolved_game_dir();
  auto transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
  if (!transaction.ok())
    return transaction.status();
  YAML::Node latest;
  try {
    latest = YAML::LoadFile((hm::game_storage::StatePath(game_dir, "config.yaml")).string());
  } catch (const YAML::Exception& error) {
    return absl::AbortedError(
        "Cannot read selected-frame configuration before changing the frame count: " + std::string(error.what()));
  }
  std::string current_selection;
  HM_ASSIGN_OR_RETURN(current_selection, stitching::player_frame_selection_fingerprint(latest));
  if (current_selection != previous_selection)
    return absl::AbortedError("Selected-frame configuration changed before changing the frame count");
  if (!expected_invalidation_id.empty())
    HM_RETURN_IF_ERROR(stitching::validate_stitching_generation_owner(latest, expected_invalidation_id));
  std::string invalidation_id = expected_invalidation_id;
  if (invalidation_id.empty()) {
    gchar* generated = g_uuid_string_random();
    if (!generated)
      return absl::InternalError("Unable to create a frame-count invalidation ID");
    invalidation_id = generated;
    g_free(generated);
  }
  remove_yaml_key_path(latest, {"stitching", "calibration_frame_selection"});
  remove_yaml_key_path(latest, {"stitching", "calibration_frame_inputs_fingerprint"});
  remove_yaml_key_path(latest, {"stitching", "manual_control_points"});
  remove_yaml_key_path(latest, {"hstream_ui", "stitching_calibration", "match_snapshot"});
  latest["stitching"]["calibration_frame_count"] = requested_count;
  YAML::Node calibration = latest["hstream_ui"]["stitching_calibration"];
  calibration["frame_count"] = requested_count;
  calibration["status"] = "pending";
  calibration["rink_mask_status"] = "pending";
  calibration["stale_from"] = "input";
  calibration["artifacts_invalidated"] = false;
  calibration["invalidation_id"] = invalidation_id;
  calibration.remove("backend_generation");
  stitching::ClearStitchingReframeIntent(latest);
  HM_RETURN_IF_ERROR(stitching::publish_game_config(game_dir, YAML::Dump(latest) + "\n"));
  private_config_ = YAML::Clone(latest);
  persisted_private_config_ = YAML::Clone(latest);
  remove_yaml_key_path(config_, {"stitching", "calibration_frame_selection"});
  remove_yaml_key_path(config_, {"stitching", "calibration_frame_inputs_fingerprint"});
  remove_yaml_key_path(config_, {"stitching", "manual_control_points"});
  config_["stitching"]["calibration_frame_count"] = requested_count;
  config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(calibration);
  if (changed_invalidation_id)
    *changed_invalidation_id = invalidation_id;
  return absl::OkStatus();
}

absl::StatusOr<YAML::Node> Configurator::load_config() {
  const auto baseline = baseline_config::load_from_root(config_root_dir_);
  if (!baseline.ok())
    return baseline.status();
  YAML::Node config = YAML::Clone(baseline->values);
  HM_RETURN_IF_ERROR(ensure_user_config_snapshot());
  const YAML::Node user_overlay = YAML::Clone(*user_config_snapshot_);
  recording_config_layers_ = YAML::Node(YAML::NodeType::Map);
  recording_config_documents_ = YAML::Node(YAML::NodeType::Sequence);
  recording_config_layers_["baseline"] = YAML::Clone(baseline->values);
  recording_config_layers_["baseline-path"] = baseline->path.string();
  recording_config_layers_["user"] = YAML::Clone(user_overlay);
  explicit_value_ranks_.clear();
  record_explicit_overlay(user_overlay, {}, 1);
  config = merge_nodes(
      config,
      user_overlay,
      /*warn_if_key_not_in_dest=*/false);
  stitching::PreserveLegacyInputLensSelection(config, user_overlay);
  lower_layer_config_ = YAML::Clone(config);
  std::optional<YAML::Node> private_config;
  HM_ASSIGN_OR_RETURN(private_config, load_private_config());
  recording_config_layers_["game"] = private_config ? YAML::Clone(*private_config) : YAML::Node(YAML::NodeType::Map);
  loaded_generated_stitching_backend_choices_ = false;
  if (private_config.has_value()) {
    const YAML::Node original_private_config = YAML::Clone(*private_config);
    private_config_ = YAML::Clone(*private_config);
    loaded_generated_stitching_backend_choices_ = restore_generated_worker_choices(private_config_);
    persisted_private_config_ =
        YAML::Clone(loaded_generated_stitching_backend_choices_ ? original_private_config : private_config_);
    record_explicit_overlay(private_config_, {}, 2);
    // Runtime mappings can overwrite native properties (for example, suppress
    // crop rotation). Keep those nodes separate from the saved private intent.
    config = merge_nodes(
        config,
        YAML::Clone(private_config_),
        /*warn_if_key_not_in_dest=*/!config);
    stitching::PreserveLegacyInputLensSelection(config, private_config_);
    // A pending view is already bound to its saved solver. Resolve that mode
    // from the private request before inherited defaults erase its absence.
    // Explicit CLI/settings overlays still apply after loading this layer.
    if (stitching::HasStitchingReframeIntent(private_config_)) {
      stitching::ControlPointSelection selection;
      HM_ASSIGN_OR_RETURN(selection, stitching::read_saved_control_point_selection(private_config_));
      config["stitching"]["control_point_selection"] = stitching::ControlPointSelectionName(selection);
    }
    hm::config::RestoreGameCalibrationFrameCount(config, private_config_, explicit_value_ranks_, 2);
  } else {
    private_config_ = YAML::Node(YAML::NodeType::Map);
    persisted_private_config_ = YAML::Node(YAML::NodeType::Map);
  }
  return config;
}

bool Configurator::underlay_config(const std::string& node_name, const std::string& filename) {
  if (!std::filesystem::exists(filename)) {
    return false;
  }
  YAML::Node underlaid_config = YAML::LoadFile(filename);
  YAML::Node document;
  document["path"] = filename;
  document["role"] = "underlay:" + node_name;
  document["values"] = YAML::Clone(underlaid_config);
  recording_config_documents_.push_back(document);
  if (node_name.empty()) {
    config_ = merge_nodes(
        underlaid_config,
        config_,
        /*warn_if_key_not_in_dest=*/false);
  } else {
    // std::cout << config_ << std::endl;
    config_[node_name] = merge_nodes(
        underlaid_config,
        config_[node_name],
        /*warn_if_key_not_in_dest=*/false);
    // std::cout << config_ << std::endl;
  }
  return true;
}

bool Configurator::overlay_config(const std::string& node_name, const std::string& filename) {
  if (!std::filesystem::exists(filename)) {
    return false;
  }
  // std::cout << config_ << std::endl;
  YAML::Node overlaid_config = YAML::LoadFile(filename);
  YAML::Node document;
  document["path"] = filename;
  document["role"] = "overlay:" + node_name;
  document["values"] = YAML::Clone(overlaid_config);
  recording_config_documents_.push_back(document);
  record_explicit_overlay(overlaid_config, node_name, 2);
  if (node_name.empty()) {
    config_ = merge_nodes(
        config_,
        overlaid_config,
        /*warn_if_key_not_in_dest=*/false);
  } else {
    config_[node_name] = merge_nodes(
        config_[node_name],
        overlaid_config,
        /*warn_if_key_not_in_dest=*/false);
  }
  // std::cout << config_ << std::endl;
  return true;
}

absl::Status Configurator::apply_settings_overlay(const fs::path& path) {
  const auto document_values = hm::program::ReadRuntimeSettingsOverlay(path);
  if (!document_values.ok())
    return document_values.status();
  const auto& overlay = *document_values;
  try {
    // Parsing and structural validation complete before touching the live config.
    auto merged = merge_nodes(config_, overlay, /*warn_if_key_not_in_dest=*/false);
    record_explicit_overlay(overlay, {}, 3);
    config_ = merged;
    YAML::Node document;
    document["path"] = path.string();
    document["role"] = "runtime-settings-overlay";
    document["values"] = YAML::Clone(overlay);
    recording_config_documents_.push_back(document);
    return absl::OkStatus();
  } catch (const std::exception& exception) {
    return absl::InvalidArgumentError("Invalid runtime settings overlay: " + std::string(exception.what()));
  }
}

YAML::Node Configurator::recording_configuration() const {
  YAML::Node archive;
  archive["schema"] = "hstream-run-configuration-v1";
  archive["resolved"] = YAML::Clone(config_);
  archive["input-layers"] = YAML::Clone(recording_config_layers_);
  archive["input-documents"] = YAML::Clone(recording_config_documents_);
  archive["game-at-launch"] = YAML::Clone(private_config_);
  return archive;
}

YAML::Node Configurator::merge_nodes(const YAML::Node& base, const YAML::Node& overlay, bool warn_if_key_not_in_dest) {
  return hm::config::MergeNodes(base, overlay, warn_if_key_not_in_dest);
}

void Configurator::record_explicit_overlay(const YAML::Node& overlay, const std::string& prefix, int rank) {
  hm::config::RecordLeafRanks(overlay, prefix, rank, explicit_value_ranks_);
}

int Configurator::explicit_value_rank(const std::string& path) const {
  const auto found = explicit_value_ranks_.find(path);
  return found == explicit_value_ranks_.end() ? -1 : found->second;
}

absl::Status Configurator::configure() {
  YAML::Node config;
  HM_ASSIGN_OR_RETURN(config, Configurator::load_config());
  config_ = auto_config(std::move(config));
  return absl::OkStatus();
}

YAML::Node Configurator::auto_config(YAML::Node&& config) {
  return std::move(config);
}

absl::StatusOr<bool> Configurator::does_need_stitching(const std::string& game_dir) const {
  stitching::VideosDict videos;
  HM_ASSIGN_OR_RETURN(videos, stitching::get_available_videos(game_dir, false, &config_));
  if (videos.empty()) {
    return false;
  }
  if (!videos.count("stitched")) {
    return true;
  }
  return false;
}

absl::StatusOr<stitching::failure::Context> Configurator::calibration_failure_context(bool calibration_only) const {
  try {
    stitching::failure::Context result;
    for (const auto& values : {config_, lower_layer_config_}) {
      const auto canonical = get_node(values, "stitching.control_point_limit");
      const auto saved = get_node(values, "hstream_ui.stitching_calibration.control_points");
      const auto cameras = get_node(values, "stitching.camera_configs");
      if ((!canonical.has_value() && !saved.has_value()) || !cameras.has_value() || !cameras->IsMap())
        return absl::InvalidArgumentError("Failure context requires frozen native control-point and camera defaults");
    }
    stitching::ControlPointMatcher matcher;
    HM_ASSIGN_OR_RETURN(matcher, stitching::resolve_control_point_matcher(config_, lower_layer_config_));
    result.matcher = stitching::ControlPointMatcherName(matcher);
    stitching::MappingBackend backend;
    HM_ASSIGN_OR_RETURN(
        backend, stitching::ParseMappingBackend(config_["stitching"]["mapping_backend"].as<std::string>()));
    result.mapping_backend = stitching::MappingBackendName(backend);
    stitching::StitchProjection projection;
    HM_ASSIGN_OR_RETURN(
        projection, stitching::ParseStitchProjection(config_["stitching"]["projection"].as<std::string>()));
    result.projection = stitching::StitchProjectionName(projection);
    HM_ASSIGN_OR_RETURN(result.control_point_limit, stitching::read_control_point_limit(config_));
    HM_ASSIGN_OR_RETURN(result.default_control_point_limit, stitching::read_control_point_limit(lower_layer_config_));
    result.frame_count = config_["pipeline"]["hmstitcher"]["calibration-frame-count"].as<int>();
    HM_ASSIGN_OR_RETURN(result.max_output_width, effective_hmstitcher_max_output_width(config_["pipeline"]));
    stitching::StitchCameraSelection camera, defaults;
    HM_ASSIGN_OR_RETURN(camera, stitching::read_stitch_camera_selection(config_));
    HM_ASSIGN_OR_RETURN(defaults, stitching::read_stitch_camera_selection(lower_layer_config_));
    result.camera = {camera.configuration, camera.horizontal_fov, camera.vertical_fov};
    result.default_camera = {defaults.configuration, defaults.horizontal_fov, defaults.vertical_fov};
    result.camera_differs_from_defaults = camera != defaults;
    result.calibration_required = stitching_calibration_required_;
    result.calibration_only = calibration_only;
    result.calibration_start_stage = stitching_calibration_start_stage_;
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Calibration failure context is unavailable: ") + error.what());
  }
}

absl::Status Configurator::complete_configuration(
    bool force,
    bool clean_stitching_artifacts,
    bool clean_stitching_from_control_points,
    const std::string& clean_expected_invalidation_id,
    bool show_render_sink,
    double show_render_scale,
    const fs::path& pipeline_config_dir,
    bool stitching_calibration_only) {
  active_stitching_invalidation_id_.clear();
  stitching_calibration_start_stage_.clear();
  validated_stitching_artifacts_.reset();
  stitching_calibration_required_ = false;
  rink_mask_required_ = false;
  retained_rink_mask_input_format_.reset();
  retained_rink_mask_skip_pending_ = false;
  stitching_matcher_model_required_ = false;
  scoreboard_perspective_materialized_from_rink_ = false;
  const bool clean_requested = clean_stitching_artifacts || clean_stitching_from_control_points;
  const bool clean_from_control_points_only = clean_stitching_from_control_points && !clean_stitching_artifacts;
  const bool complete_configuration_enabled =
      get_node_value(config_, "pipeline.application.complete-configuration", false);
  YAML::Node pipeline = config_["pipeline"];
  if (!pipeline.IsDefined()) {
    return complete_configuration_enabled ? absl::InvalidArgumentError("Configuration has no pipeline section")
                                          : absl::OkStatus();
  }

  if (game_id_.empty() && clean_requested)
    return absl::InvalidArgumentError("No game id specified for cleaning");

  if (!clean_requested) {
    try {
      hm::publication::SetOutputLabel(config_["output"]["label"].as<std::string>());
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError(error.what());
    }
    apply_gpu_override(pipeline);
    HM_RETURN_IF_ERROR(apply_supported_baseline_mappings());
    if (encode_job_) {
      HM_RETURN_IF_ERROR(configure_encode_job(pipeline, stitching_calibration_only));
      show_render_sink = false;
    } else if (!hm::publication::EnvironmentManifest().empty()) {
      HM_RETURN_IF_ERROR(configure_job_telemetry(pipeline, stitching_calibration_only));
    }
    if (g_getenv("HSTREAM_BATCH_PREVIEW_DIR") || g_strcmp0(g_getenv("HSTREAM_PROGRAM_WATCH"), "1") == 0)
      HM_RETURN_IF_ERROR(configure_program_watch(pipeline));
    HM_RETURN_IF_ERROR(apply_gpu_memory_profile(pipeline));
    const auto tiling_node = pipeline["primary-gie"]["tiled-inference"];
    const auto tiling = hm::detection::ReadTileInferenceSettings(tiling_node);
    if (!tiling.ok())
      return tiling.status();
    if (*tiling) {
      // Select the batch-two engine/cache before model preparation, including
      // when the automatic low-memory profile normally selects batch one.
      if (explicit_value_rank("pipeline.primary-gie.batch-size") >= 1 &&
          pipeline["primary-gie"]["batch-size"].as<int>() != 2)
        return absl::InvalidArgumentError("Two-tile inference requires primary-gie.batch-size=2");
      pipeline["primary-gie"]["batch-size"] = 2;
    }
  }

  HM_RETURN_IF_ERROR(ensure_user_config_snapshot());
  const fs::path game_dir = resolved_game_dir();
  bool rink_framing_enabled = false;
  if (!clean_requested && !stitching_calibration_only)
    HM_ASSIGN_OR_RETURN(
        rink_framing_enabled,
        get_yaml_bool_value(pipeline, "ds-playtracker.private-properties.rink-camera-enable", false));
  if (rink_framing_enabled) {
    bool tracker_enabled, anticipate, frame_goals, adaptive_zoom;
    HM_ASSIGN_OR_RETURN(tracker_enabled, get_yaml_bool_value(pipeline, "ds-playtracker.enable", false));
    HM_ASSIGN_OR_RETURN(
        anticipate, get_yaml_bool_value(pipeline, "ds-playtracker.private-properties.rink-camera-anticipate", true));
    HM_ASSIGN_OR_RETURN(
        frame_goals, get_yaml_bool_value(pipeline, "ds-playtracker.private-properties.rink-camera-frame-goals", false));
    HM_ASSIGN_OR_RETURN(
        adaptive_zoom,
        get_yaml_bool_value(pipeline, "ds-playtracker.private-properties.rink-camera-adaptive-zoom", false));
    if (!tracker_enabled)
      return absl::FailedPreconditionError("Rink-aware framing requires an enabled Program play tracker");
    if (!anticipate && !frame_goals && !adaptive_zoom)
      return absl::FailedPreconditionError("Select a rink-framing adjustment or turn off rink-aware framing");
    const auto map = stitching::LoadPlaybackRinkMap(game_dir);
    if (!map.ok())
      return absl::FailedPreconditionError(
          "Rink-aware framing cannot start: " + std::string(map.status().message()) +
          ". Open Rink map and goals to review and save the map, or turn off rink-aware framing.");
  }
  if (!clean_requested)
    HM_RETURN_IF_ERROR(materialize_playtracker_config(pipeline, game_dir, pipeline_config_dir));

  if (!complete_configuration_enabled || game_id_.empty()) {
    HM_RETURN_IF_ERROR(configure_archive_codecs(pipeline));
    // Raw/no-game and structurally incomplete launches still require the
    // canonical tracker materialization above, but skip game discovery and
    // dependent stitching configuration.
    return absl::OkStatus();
  }

  // Stitching config mask config dir. Cleanup ownership is explicit, while
  // enabled state owns every runtime stitching operation.
  const bool has_hmstitcher_section = has_node(pipeline, "hmstitcher", false);
  const bool has_active_hmstitcher = has_hmstitcher_section && get_node_value(pipeline, "hmstitcher.enable", false);
  const bool has_stitching_cleanup_owner = configurator_internal::hmstitcher_owns_stitching_cleanup(config_);
  if (clean_requested && !has_hmstitcher_section) {
    return absl::FailedPreconditionError("No hmstitcher section is configured; nothing to clean");
  }
  if (clean_requested && !has_stitching_cleanup_owner) {
    return absl::FailedPreconditionError("No active hmstitcher configuration is eligible for cleaning");
  }
  if (!clean_requested && has_active_hmstitcher)
    HM_RETURN_IF_ERROR(reconcile_selected_frame_count_override(clean_expected_invalidation_id));
  if (has_stitching_cleanup_owner && (clean_requested || force) && stitching::HasStitchingReframeIntent(config_)) {
    // Explicit clean/force supersedes the view request. Clear it before any
    // deletion, as the desktop's and the browser's Clean do.
    std::optional<YAML::Node> latest;
    HM_ASSIGN_OR_RETURN(
        latest,
        stitching::CancelStitchingReframeIntent(game_dir, private_config_["hstream_ui"]["stitching_calibration"]));
    if (latest) {
      config_["hstream_ui"]["stitching_calibration"] = YAML::Clone((*latest)["hstream_ui"]["stitching_calibration"]);
      private_config_ = YAML::Clone(*latest);
      persisted_private_config_ = YAML::Clone(*latest);
    }
  }
  // Resolve desired optics before comparing with the saved solver snapshot.
  // Changed metadata needs a new solve, even when this launch also edits the view.
  if (!clean_requested && has_active_hmstitcher) {
    hm::ScopedStepTimer optics_timer("startup", "optics");
    HM_RETURN_IF_ERROR(resolve_effective_stitching_camera(force));
  }
  if (!clean_requested && !force && has_active_hmstitcher &&
      (get_node_value(private_config_, "hstream_ui.stitching_calibration.status", std::string()) == "complete" ||
       stitching::HasStitchingReframeIntent(config_))) {
    // Direct CLI geometry overrides need the same before-edit binding as the
    // desktop controls. Capture before persisting the effective backend tuple.
    auto artifacts = stitching::HuginProject::RecoverAndLock(game_dir);
    if (!artifacts.ok())
      return artifacts.status();
    auto transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
    if (!transaction.ok())
      return transaction.status();
    try {
      YAML::Node latest = YAML::LoadFile((hm::game_storage::StatePath(game_dir, "config.yaml")).string());
      const std::string previous = YAML::Dump(latest);
      const bool had_intent = stitching::HasStitchingReframeIntent(latest);
      YAML::Node before = merge_nodes(YAML::Clone(lower_layer_config_), YAML::Clone(latest), false);
      stitching::ControlPointSelection saved_selection;
      HM_ASSIGN_OR_RETURN(saved_selection, stitching::read_saved_control_point_selection(latest));
      before["stitching"]["control_point_selection"] = stitching::ControlPointSelectionName(saved_selection);
      // Resolve the saved native aliases with the same layer precedence as
      // launch, excluding this launch's CLI overrides. Comparing an unresolved
      // canonical default to a saved native width would invent a view change.
      Configurator saved_width_config(game_id_, config_root_dir_, override_gpu_id_);
      saved_width_config.config_ = YAML::Clone(before);
      // Structural app files are unranked defaults and may own native width
      // aliases. Replay their already-loaded underlays without CLI mutations.
      for (const auto& document : recording_config_documents_) {
        const std::string role = document["role"].as<std::string>("");
        if (!absl::StartsWith(role, "underlay:"))
          continue;
        const std::string node = role.substr(std::string("underlay:").size());
        YAML::Node underlay = YAML::Clone(document["values"]);
        if (node.empty())
          saved_width_config.config_ = merge_nodes(underlay, saved_width_config.config_, false);
        else
          saved_width_config.config_[node] = merge_nodes(underlay, saved_width_config.config_[node], false);
      }
      if (!saved_width_config.config_["pipeline"]["hmstitcher"].IsDefined() ||
          saved_width_config.config_["pipeline"]["hmstitcher"].IsNull())
        saved_width_config.config_["pipeline"]["hmstitcher"] = YAML::Node(YAML::NodeType::Map);
      if (user_config_snapshot_)
        saved_width_config.record_explicit_overlay(*user_config_snapshot_, {}, 1);
      saved_width_config.record_explicit_overlay(latest, {}, 2);
      HM_RETURN_IF_ERROR(saved_width_config.map_stitch_max_output_width());
      int previous_width = 0;
      HM_ASSIGN_OR_RETURN(
          previous_width, effective_hmstitcher_max_output_width(saved_width_config.config_["pipeline"]));
      before["stitching"]["max_output_width"] = previous_width;
      YAML::Node desired = YAML::Clone(config_);
      int width = 0;
      HM_ASSIGN_OR_RETURN(width, effective_hmstitcher_max_output_width(pipeline));
      desired["stitching"]["max_output_width"] = width;
      gchar* generated = g_uuid_string_random();
      if (!generated)
        return absl::InternalError("Unable to create a stitching view owner");
      const std::string owner = !clean_expected_invalidation_id.empty() ? clean_expected_invalidation_id
          : had_intent ? get_node_value(latest, "hstream_ui.stitching_calibration.invalidation_id", std::string())
                       : generated;
      g_free(generated);
      bool reframe = false;
      HM_ASSIGN_OR_RETURN(
          reframe, stitching::PrepareStitchingReframeIntentLocked(game_dir, before, desired, owner, latest));
      if (reframe || (had_intent && !stitching::HasStitchingReframeIntent(latest))) {
        if (previous != YAML::Dump(persisted_private_config_))
          return absl::AbortedError("Game settings changed before preparing the requested stitching view");
        for (const char* key :
             {"projection",
              "projection_parameters",
              "projection_framing",
              "max_output_width",
              "control_point_matcher",
              "control_point_resolution",
              "control_point_selection",
              "control_point_filtering",
              "control_point_execution_provider",
              "mapping_backend",
              "run_autooptimizer",
              "camera_config",
              "auto_input_lens_frozen",
              "camera_automation",
              "input_lens",
              "input_cameras",
              "input_start_times",
              "camera_fov"})
          latest["stitching"][key] = YAML::Clone(desired["stitching"][key]);
        // Record resolved framing even when the request inherited a rink angle.
        stitching::StitchProjectionFraming framing;
        HM_ASSIGN_OR_RETURN(framing, stitching::read_stitch_projection_framing(desired));
        stitching::write_stitch_projection_framing(latest, framing);
        latest["hstream_ui"].remove("generated_stitching_backend_choices");
        YAML::Node calibration = latest["hstream_ui"]["stitching_calibration"];
        calibration["status"] = "pending";
        calibration["rink_mask_status"] = "pending";
        calibration["stale_from"] = reframe ? "canvas" : "input";
        calibration["artifacts_invalidated"] = reframe;
        calibration["invalidation_id"] = owner;
        calibration.remove("backend_generation");
        HM_RETURN_IF_ERROR(stitching::publish_game_config(game_dir, YAML::Dump(latest) + "\n"));
        private_config_ = YAML::Clone(latest);
        persisted_private_config_ = YAML::Clone(latest);
        config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(calibration);
        config_["hstream_ui"].remove("generated_stitching_backend_choices");
        config_["stitching"]["max_output_width"] = width;
        loaded_generated_stitching_backend_choices_ = false;
      }
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Cannot prepare the saved stitching alignment: " + std::string(error.what()));
    }
  }
  const std::string loaded_invalidation_id =
      get_node_value(config_, "hstream_ui.stitching_calibration.invalidation_id", std::string());
  const std::string loaded_status = get_node_value(config_, "hstream_ui.stitching_calibration.status", std::string());
  const std::string loaded_stale_from =
      get_node_value(config_, "hstream_ui.stitching_calibration.stale_from", std::string());
  const bool resume_pending_invalidation = has_active_hmstitcher && clean_expected_invalidation_id.empty() &&
      loaded_status == "pending" && !loaded_invalidation_id.empty();
  const std::string effective_invalidation_id =
      resume_pending_invalidation ? loaded_invalidation_id : clean_expected_invalidation_id;
  std::optional<size_t> loaded_control_points;
  std::optional<size_t> loaded_frame_count;
  bool control_points_environment_enforced = false;
  bool frame_count_environment_enforced = false;
  bool stitching_artifacts_precleaned = false;
  const bool has_cleanup_owner = clean_requested ? has_stitching_cleanup_owner : has_active_hmstitcher;
  const bool reframe_requested = has_active_hmstitcher && stitching::HasStitchingReframeIntent(config_);
  if (reframe_requested) {
    auto artifacts = stitching::HuginProject::RecoverAndLock(game_dir);
    if (!artifacts.ok())
      return artifacts.status();
    auto transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
    if (!transaction.ok())
      return transaction.status();
    const auto intent = stitching::ValidateStitchingReframeIntentLocked(game_dir, config_);
    if (!intent.ok())
      return intent.status();
    if (intent->desired_owner != effective_invalidation_id)
      return absl::AbortedError("The pending view edit belongs to a different calibration owner");
  }
  if (!clean_requested && has_active_hmstitcher) {
    HM_RETURN_IF_ERROR(persist_effective_stitching_backend_choices(effective_invalidation_id));
  }
  if (has_cleanup_owner && !effective_invalidation_id.empty()) {
    bool loaded_invalidation_matches = loaded_invalidation_id == effective_invalidation_id;
    bool loaded_artifacts_invalidated = false;
    if (loaded_status == "pending") {
      HM_ASSIGN_OR_RETURN(
          loaded_artifacts_invalidated,
          get_yaml_bool_value(config_, "hstream_ui.stitching_calibration.artifacts_invalidated", false));
    } else {
      loaded_invalidation_matches = loaded_invalidation_matches && loaded_status == "complete" && !clean_requested;
    }
    if (!loaded_invalidation_matches) {
      return absl::AbortedError("Loaded stitching configuration was superseded before configuration");
    }
    if (loaded_status == "pending") {
      size_t control_points = 0;
      HM_ASSIGN_OR_RETURN(control_points, persisted_stitching_control_points(config_));
      loaded_control_points = control_points;
      HM_ASSIGN_OR_RETURN(loaded_frame_count, persisted_stitching_calibration_frame_count(config_));
    }

    // load_config() and this final launch boundary are separated by command-line
    // overlays and sub-config loading. Revalidate the on-disk generation while
    // holding its transaction lock so a newer UI invalidation cannot start a
    // pipeline that owns only the stale in-memory document.
    auto config_transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
    if (!config_transaction.ok())
      return config_transaction.status();
    const fs::path private_config_file = hm::game_storage::StatePath(game_dir, "config.yaml");
    HM_RETURN_IF_ERROR(
        stitching::validate_stitching_generation_owner_file_locked(private_config_file, effective_invalidation_id));
    try {
      const YAML::Node current = YAML::LoadFile(private_config_file.string());
      if (!clean_requested && has_active_hmstitcher) {
        bool expected_run_autooptimizer = true;
        HM_ASSIGN_OR_RETURN(
            expected_run_autooptimizer, get_yaml_bool_value(config_, "stitching.run_autooptimizer", true));
        stitching::StitchProjection expected_projection;
        HM_ASSIGN_OR_RETURN(
            expected_projection,
            stitching::ParseStitchProjection(get_node_value(config_, "stitching.projection", std::string())));
        std::vector<double> expected_projection_parameters;
        HM_ASSIGN_OR_RETURN(
            expected_projection_parameters, stitching::read_stitch_projection_parameters(config_, expected_projection));
        stitching::StitchProjectionFraming expected_projection_framing;
        HM_ASSIGN_OR_RETURN(expected_projection_framing, stitching::read_stitch_projection_framing(config_));
        stitching::StitchCameraSelection expected_camera;
        HM_ASSIGN_OR_RETURN(expected_camera, stitching::read_stitch_camera_selection(config_));
        if (get_node_value(config_, "stitching.mapping_backend", std::string()) == "nona") {
          HM_RETURN_IF_ERROR(
              stitching::ValidateStitchProjectionFraming(
                  expected_projection, expected_projection_parameters, expected_projection_framing));
        }
        stitching::ControlPointSelection expected_match_selection;
        HM_ASSIGN_OR_RETURN(expected_match_selection, stitching::read_control_point_selection(config_));
        stitching::ControlPointResolution expected_resolution;
        HM_ASSIGN_OR_RETURN(expected_resolution, stitching::read_control_point_resolution(config_));
        stitching::ControlPointFiltering expected_filtering;
        HM_ASSIGN_OR_RETURN(expected_filtering, stitching::read_control_point_filtering(config_));
        hm::onnx::ExecutionProvider expected_provider;
        HM_ASSIGN_OR_RETURN(expected_provider, stitching::read_control_point_execution_provider(config_));
        std::string expected_selection_fingerprint;
        HM_ASSIGN_OR_RETURN(expected_selection_fingerprint, stitching::player_frame_selection_fingerprint(config_));
        std::string expected_manual_points;
        HM_ASSIGN_OR_RETURN(expected_manual_points, stitching::manual_control_point_fingerprint(config_));
        const stitching::StitchingBackendChoices expected_backend_choices{
            get_node_value(config_, "stitching.control_point_matcher", std::string()),
            get_node_value(config_, "stitching.mapping_backend", std::string()),
            get_node_value(config_, "stitching.projection", std::string()),
            expected_run_autooptimizer,
            expected_projection_parameters,
            expected_projection_framing,
            expected_camera,
            expected_resolution,
            expected_provider,
            expected_selection_fingerprint,
            expected_manual_points,
            expected_filtering,
            expected_match_selection};
        HM_RETURN_IF_ERROR(
            stitching::validate_stitching_backend_generation(
                current, effective_invalidation_id, expected_backend_choices));
      }
      const std::string current_status =
          get_node_value(current, "hstream_ui.stitching_calibration.status", std::string());
      if (current_status != loaded_status) {
        const std::string current_stale_from =
            get_node_value(current, "hstream_ui.stitching_calibration.stale_from", std::string());
        const bool recognized_runtime_claim_stage = current_stale_from == "input" || current_stale_from == "rink-mask";
        size_t completed_control_points = 0;
        HM_ASSIGN_OR_RETURN(completed_control_points, persisted_stitching_control_points(config_));
        size_t current_control_points = 0;
        HM_ASSIGN_OR_RETURN(current_control_points, persisted_stitching_control_points(current));
        size_t completed_frame_count = 0;
        HM_ASSIGN_OR_RETURN(completed_frame_count, persisted_stitching_calibration_frame_count(config_));
        size_t current_frame_count = 0;
        HM_ASSIGN_OR_RETURN(current_frame_count, persisted_stitching_calibration_frame_count(current));
        bool current_artifacts_invalidated = false;
        HM_ASSIGN_OR_RETURN(
            current_artifacts_invalidated,
            get_yaml_bool_value(current, "hstream_ui.stitching_calibration.artifacts_invalidated", false));
        const bool matching_runtime_claim = loaded_status == "complete" && current_status == "pending" &&
            get_node_value(current, "hstream_ui.stitching_calibration.rink_mask_status", std::string()) == "pending" &&
            recognized_runtime_claim_stage && current_artifacts_invalidated &&
            completed_control_points == current_control_points && completed_frame_count == current_frame_count;
        if (!matching_runtime_claim)
          return absl::AbortedError("Stitching configuration state changed before pipeline launch");
        stitching_artifacts_precleaned = true;
      } else if (current_status == "pending") {
        size_t current_control_points = 0;
        HM_ASSIGN_OR_RETURN(current_control_points, persisted_stitching_control_points(current));
        if (!loaded_control_points.has_value() || current_control_points != *loaded_control_points) {
          return absl::AbortedError("Stitching control-point limit changed before pipeline launch");
        }
        size_t current_frame_count = 0;
        HM_ASSIGN_OR_RETURN(current_frame_count, persisted_stitching_calibration_frame_count(current));
        if (!loaded_frame_count.has_value() || current_frame_count != *loaded_frame_count) {
          return absl::AbortedError("Stitching calibration frame count changed before pipeline launch");
        }
        bool current_artifacts_invalidated = false;
        HM_ASSIGN_OR_RETURN(
            current_artifacts_invalidated,
            get_yaml_bool_value(current, "hstream_ui.stitching_calibration.artifacts_invalidated", false));
        if (current_artifacts_invalidated != loaded_artifacts_invalidated) {
          return absl::AbortedError("Stitching cleanup state changed before pipeline launch");
        }
        stitching_artifacts_precleaned = current_artifacts_invalidated;
      }
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(
          "Unable to revalidate stitching configuration before launch: " + std::string(error.what()));
    }
    if (loaded_control_points.has_value()) {
      HM_RETURN_IF_ERROR(enforce_stitching_control_points_environment(*loaded_control_points));
      control_points_environment_enforced = true;
    }
    if (loaded_frame_count.has_value()) {
      HM_RETURN_IF_ERROR(enforce_stitching_calibration_frame_count_environment(*loaded_frame_count));
      frame_count_environment_enforced = true;
    }
    active_stitching_invalidation_id_ = effective_invalidation_id;
  }
  // Any owned pending generation that has not published cleanup yet must be
  // cleaned before dependency inspection. This includes explicit guarded
  // launches: a direct CLI stitch-frame change can reuse the caller's owner
  // while still requiring a full input-stage invalidation.
  const bool auto_clean_pending_invalidation = has_active_hmstitcher && loaded_status == "pending" &&
      !effective_invalidation_id.empty() && !stitching_artifacts_precleaned && !reframe_requested;
  std::string retained_selection_fingerprint;
  if (has_cleanup_owner)
    HM_ASSIGN_OR_RETURN(retained_selection_fingerprint, stitching::player_frame_selection_fingerprint(config_));
  const bool effective_clean_from_control_points = !retained_selection_fingerprint.empty() ||
      clean_from_control_points_only || (auto_clean_pending_invalidation && loaded_stale_from == "features");
  const bool should_clean_stitching =
      clean_requested || auto_clean_pending_invalidation || (force && !stitching_artifacts_precleaned);
  if (has_cleanup_owner && should_clean_stitching) {
    YAML::Node preserved_pipeline = config_["pipeline"];
    hm::ScopedStepTimer invalidate_timer(
        "calibration", "invalidate", effective_clean_from_control_points ? "control-points" : "all");
    absl::Status clean_status = effective_clean_from_control_points
        ? stitching::clean_stitching_artifacts_from_control_points(game_dir.string(), effective_invalidation_id)
        : stitching::clean_stitching_artifacts(game_dir.string(), effective_invalidation_id);
    invalidate_timer.Stop();
    if (!clean_status.ok()) {
      if (clean_requested || auto_clean_pending_invalidation || (force && !effective_invalidation_id.empty())) {
        return clean_status;
      }
      std::cerr << "Warning: failed to clean stitching artifacts: " << clean_status << std::endl;
    } else {
      if (effective_clean_from_control_points) {
        remove_control_point_dependent_stitching_cache_keys(config_);
        remove_control_point_dependent_stitching_cache_keys(private_config_);
      } else {
        remove_cleanable_stitching_cache_keys(config_);
        remove_cleanable_stitching_cache_keys(private_config_);
      }
      if (preserved_pipeline.IsDefined()) {
        config_["pipeline"] = preserved_pipeline;
      }
      // The preserved structural pipeline may contain the old same-layer
      // native scoreboard polygon. Keep the canonical invalidation dominant
      // after restoring it.
      config_["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
      if (config_["pipeline"]["hmplaycropper"].IsMap())
        config_["pipeline"]["hmplaycropper"].remove("scoreboard-perspective-polygon");
      // clean_stitching_artifacts already published the merged private YAML.
      // Keep this process's snapshot aligned without overwriting concurrent
      // config owners with the stale pre-clean document.
      persisted_private_config_ = YAML::Clone(private_config_);
    }
  }

  if (has_hmstitcher_section) {
    pipeline["hmstitcher"]["force-scoreboard-config"] = force ? "1" : "0";
  }
  if (pipeline["hmplaycropper"].IsDefined()) {
    pipeline["hmplaycropper"]["config-file"] = std::string(game_dir);
  }

  if (clean_requested) {
    return absl::CancelledError("Stitching artifacts cleaned");
  }

  std::map<int, YAML::Node> camera_sources;
  HM_ASSIGN_OR_RETURN(camera_sources, get_camera_sources(pipeline));
  const bool is_camera_source = !camera_sources.empty();

  bool pipeline_has_hmstitcher = has_active_hmstitcher;
  hm::ScopedStepTimer artifacts_timer("startup", "artifacts");
  if (pipeline_has_hmstitcher && !reframe_requested) {
    HM_RETURN_IF_ERROR(invalidate_rotation_dependent_cache_if_needed(game_dir));
    HM_RETURN_IF_ERROR(invalidate_canvas_dependent_cache_if_needed(game_dir));
  }
  // Cache invalidation above can remove a previously valid rink mask. Compute
  // the one-pass startup position only after the effective runtime rotation
  // and canvas constraints have been applied.
  HM_RETURN_IF_ERROR(setup_stitcher_and_masks(pipeline, game_dir, force, pipeline_has_hmstitcher));
  artifacts_timer.Stop();
  const auto claim_runtime_calibration = [&]() -> absl::Status {
    if (!stitching_calibration_required_)
      return absl::OkStatus();
    if (!loaded_control_points.has_value() && loaded_status == "complete") {
      size_t control_points = 0;
      HM_ASSIGN_OR_RETURN(control_points, persisted_stitching_control_points(config_));
      size_t frame_count = 0;
      HM_ASSIGN_OR_RETURN(frame_count, persisted_stitching_calibration_frame_count(config_));

      auto config_transaction = stitching::GameConfigTransactionLock::Acquire(game_dir);
      if (!config_transaction.ok())
        return config_transaction.status();
      const fs::path private_config_file = hm::game_storage::StatePath(game_dir, "config.yaml");
      try {
        YAML::Node current = YAML::LoadFile(private_config_file.string());
        const std::string current_status =
            get_node_value(current, "hstream_ui.stitching_calibration.status", std::string());
        const std::string current_invalidation_id =
            get_node_value(current, "hstream_ui.stitching_calibration.invalidation_id", std::string());
        size_t current_control_points = 0;
        HM_ASSIGN_OR_RETURN(current_control_points, persisted_stitching_control_points(current));
        size_t current_frame_count = 0;
        HM_ASSIGN_OR_RETURN(current_frame_count, persisted_stitching_calibration_frame_count(current));
        const std::string calibration_start_stage =
            stitching_calibration_start_stage_.empty() ? "input" : stitching_calibration_start_stage_;
        bool current_artifacts_invalidated = false;
        HM_ASSIGN_OR_RETURN(
            current_artifacts_invalidated,
            get_yaml_bool_value(current, "hstream_ui.stitching_calibration.artifacts_invalidated", false));
        const bool matching_pending_claim = current_status == "pending" &&
            get_node_value(current, "hstream_ui.stitching_calibration.rink_mask_status", std::string()) == "pending" &&
            get_node_value(current, "hstream_ui.stitching_calibration.stale_from", std::string()) ==
                calibration_start_stage &&
            current_artifacts_invalidated;
        if ((current_status != loaded_status && !matching_pending_claim) ||
            current_invalidation_id != loaded_invalidation_id || current_control_points != control_points ||
            current_frame_count != frame_count) {
          return absl::AbortedError("Completed stitching calibration state changed before pipeline launch");
        }
        if (!current_invalidation_id.empty()) {
          YAML::Node calibration = current["hstream_ui"]["stitching_calibration"];
          if (!matching_pending_claim) {
            // A missing rink mask does not invalidate an already solved
            // alignment. Keeping complete makes cancel/reopen followed by a
            // view edit eligible to reuse that exact solve.
            calibration["status"] = calibration_start_stage == "rink-mask" ? "complete" : "pending";
            calibration["rink_mask_status"] = "pending";
            if (calibration_start_stage == "rink-mask")
              calibration.remove("stale_from");
            else
              calibration["stale_from"] = calibration_start_stage;
            calibration["artifacts_invalidated"] = true;
            HM_RETURN_IF_ERROR(stitching::publish_game_config(game_dir, YAML::Dump(current) + "\n"));
          }
          config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(calibration);
          private_config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(calibration);
          persisted_private_config_["hstream_ui"]["stitching_calibration"] = YAML::Clone(calibration);
          active_stitching_invalidation_id_ = current_invalidation_id;
        }
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(
            "Unable to revalidate completed stitching calibration before launch: " + std::string(error.what()));
      }
      loaded_control_points = control_points;
      loaded_frame_count = frame_count;
    }
    if (loaded_control_points.has_value() && !control_points_environment_enforced) {
      HM_RETURN_IF_ERROR(enforce_stitching_control_points_environment(*loaded_control_points));
    }
    if (loaded_frame_count.has_value() && !frame_count_environment_enforced) {
      HM_RETURN_IF_ERROR(enforce_stitching_calibration_frame_count_environment(*loaded_frame_count));
    }
    return absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(claim_runtime_calibration());

  YAML::Node offsets = ensure_game_frame_offsets_node(config_);

  size_t area = 0, ww = 0, hh = 0;

  size_t num_video_sources = 0;

  std::vector<std::string> left_files;
  std::vector<std::string> right_files;

  if (!is_camera_source && pipeline_has_hmstitcher) {
    HM_RETURN_IF_ERROR(gather_stitching_videos(game_dir, force, left_files, right_files, offsets));
    hm::ScopedStepTimer format_timer("startup", "source-format");
    HM_RETURN_IF_ERROR(apply_frame_offsets_and_sizes(left_files, right_files, offsets, ww, hh, area, pipeline));
  }
  HM_RETURN_IF_ERROR(set_output_dimensions(
      pipeline,
      is_camera_source,
      camera_sources,
      left_files,
      right_files,
      pipeline_has_hmstitcher,
      game_dir,
      ww,
      hh,
      area,
      num_video_sources));

  configure_audio(pipeline, left_files, right_files, num_video_sources);
  HM_RETURN_IF_ERROR(apply_hmstitcher_calibration_sample_span(pipeline, config_));
  if (pipeline_has_hmstitcher && get_node_value<int>(pipeline, "hmstitcher.enable", false)) {
    // URI playlist construction selects HStream's full-batch-only new mux for two-camera file stitching. The legacy
    // mux uses -1 for the same infinite wait. Decode and stitcher sequence guards turn a missing peer into a hard
    // pipeline error instead of allowing either mux to recover by emitting an incomplete camera pair.
    pipeline["streammux"]["sync-inputs"] = "0";
    pipeline["streammux"]["batched-push-timeout"] =
        g_strcmp0(g_getenv("USE_NEW_NVSTREAMMUX"), "yes") == 0 ? "1000000" : "-1";
    pipeline["streammux"]["frame-num-reset-on-stream-reset"] = "0";
    pipeline["streammux"]["frame-num-reset-on-eos"] = "0";
  }
  std::vector<std::string> source_video_paths;
  std::vector<std::optional<std::string>> source_bit_depth_paths;
  source_video_paths.reserve(left_files.size() + right_files.size());
  source_bit_depth_paths.reserve(left_files.size() + right_files.size());
  for (const std::string& path : left_files) {
    const std::string resolved_path = file_maybe_in_game_dir(path);
    source_video_paths.push_back(resolved_path);
    source_bit_depth_paths.push_back(resolved_path);
  }
  for (const std::string& path : right_files) {
    const std::string resolved_path = file_maybe_in_game_dir(path);
    source_video_paths.push_back(resolved_path);
    source_bit_depth_paths.push_back(resolved_path);
  }
  for (const std::optional<std::string>& path : configurator_internal::enabled_source_video_paths(pipeline)) {
    if (path.has_value() && !path->empty()) {
      const std::string resolved_path = file_maybe_in_game_dir(*path);
      source_video_paths.push_back(resolved_path);
      source_bit_depth_paths.push_back(resolved_path);
    } else {
      source_bit_depth_paths.push_back(std::nullopt);
    }
  }
  if (stitching_calibration_only)
    HM_RETURN_IF_ERROR(configure_stitching_calibration_archive_name(pipeline));
  hm::ScopedStepTimer depth_timer("startup", "bit-depth");
  HM_RETURN_IF_ERROR(
      configure_source_bit_depth(pipeline, source_bit_depth_paths, stitching_calibration_only, &depth_timer));
  depth_timer.Stop();
  const bool calibration_required_before_precision = stitching_calibration_required_;
  HM_RETURN_IF_ERROR(finalize_rink_mask_input_precision(pipeline));
  if (!calibration_required_before_precision && stitching_calibration_required_)
    HM_RETURN_IF_ERROR(claim_runtime_calibration());
  HM_RETURN_IF_ERROR(configure_archive_codecs(pipeline));
  HM_RETURN_IF_ERROR(configure_encode_file_outputs(pipeline, source_video_paths));

  if (show_render_sink) {
    HM_RETURN_IF_ERROR(ensure_render_sink_with_scale(pipeline, show_render_scale));
  }

  //
  // If RTSP server is active, we may need to downscale
  //
  log_enabled_bins(pipeline);
  return absl::OkStatus();
}

absl::Status Configurator::apply_config_item(const std::string& key, const std::string& value) {
  return apply_config_options({{key, value}});
}

absl::Status Configurator::apply_config_options(const std::map<std::string, std::string>& options) {
  try {
    YAML::Node overlay(YAML::NodeType::Map);
    for (const auto& [key, value] : options) {
      if (is_video_converter_config_option(key))
        return absl::InvalidArgumentError("Video converter selection must be set in YAML config files");
      overlay = set_node_value(overlay, key, value);
    }
    const auto merged = merge_nodes(config_, overlay, /*warn_if_key_not_in_dest=*/false);
    record_explicit_overlay(overlay, {}, 3);
    config_ = merged;
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid runtime options: ") + error.what());
  }
}

absl::Status Configurator::prepare_initial_pipeline_position(
    NvDsPipeline& pipeline,
    const NvDsConfig& config,
    uint64_t start_time_ns) {
  const auto camera = get_node(config_, "rink.scoreboard.camera");
  auto* cropper = pipeline.common_elements.hmplaycropper_bin.playcropper;
  // Calibration and source-only stages have no final scoreboard compositor.
  if (cropper && camera && camera->IsMap() && (*camera)["enabled"].as<bool>()) {
    const bool camera_live = !(*camera)["uri"].IsNull();
    if (camera_live != static_cast<bool>(pipeline.multi_src_bin.live_source))
      return absl::InvalidArgumentError(
          "Scoreboard source must be recorded for recorded games and live for live games");
    if (camera_live) {
      auto* clock = gst_system_clock_obtain();
      gst_pipeline_use_clock(GST_PIPELINE(pipeline.pipeline), clock);
      gst_object_unref(clock);
    } else {
      const auto& source = config.multi_source_config[0];
      int fps_n = source.camera_fps_n, fps_d = source.camera_fps_d;
      if (fps_n <= 0 || fps_d <= 0) {
        // A single prerecorded panorama has no stitching preparation pass.
        // Inspect its original track before NULL -> READY, when decoded caps
        // are not available yet. Never use the scoreboard's own frame rate.
        const std::string playlist = source.uri_list ? source.uri_list : source.uri ? source.uri : "";
        const auto uri = playlist.substr(0, playlist.find(';'));
        gchar* filename = g_filename_from_uri(uri.c_str(), nullptr, nullptr);
        if (!filename)
          return absl::FailedPreconditionError("Recorded scoreboard requires a local game-camera clock");
        const std::filesystem::path path(filename);
        g_free(filename);
        auto format = stitching::ReadCameraTrackFormat(path);
        if (!format.ok())
          return format.status();
        fps_n = format->fps_n;
        const auto divisor = int64_t(format->fps_d) * std::max(source.frame_decimation, 1);
        if (divisor > INT_MAX)
          return absl::OutOfRangeError("Recorded game-camera clock denominator overflows");
        fps_d = static_cast<int>(divisor);
      }
      const auto frame = gst_util_uint64_scale_ceil(start_time_ns, fps_n, uint64_t(fps_d) * GST_SECOND);
      const auto timeline = std::to_string(frame) + "," + std::to_string(fps_n) + "," + std::to_string(fps_d);
      GstState state = GST_STATE_NULL;
      gst_element_get_state(cropper, &state, nullptr, 0);
      if (state == GST_STATE_NULL) {
        gchar* properties = nullptr;
        g_object_get(cropper, "plugin-private-config", &properties, nullptr);
        const auto value = std::string(properties ? properties : "") + ";scoreboard-camera-timeline=" + timeline;
        g_free(properties);
        g_object_set(cropper, "plugin-private-config", value.c_str(), nullptr);
      } else {
        auto* event = gst_event_new_custom(
            GST_EVENT_CUSTOM_DOWNSTREAM_OOB,
            gst_structure_new("hstream-scoreboard-timeline", "value", G_TYPE_STRING, timeline.c_str(), nullptr));
        if (!gst_element_send_event(cropper, event))
          return absl::FailedPreconditionError("Cannot restore scoreboard camera after game seek");
      }
    }
  }
  const bool needs_position =
      start_time_ns || config.hmsticher_config.left_frame_offset_ns || config.hmsticher_config.right_frame_offset_ns;
  if (!needs_position) {
    return absl::OkStatus();
  }
  if (pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled) {
    guint audio_source_id = G_MAXUINT;
    // YAML section indices can be sparse (for example hmaudio3 with no hmaudio0), so the parsed count is not a safe
    // upper bound for finding the source-linked audio stream.
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      const NvDsHmAudioConfig& audio_config = config.hmaudio_config[i];
      if (!audio_config.enable || audio_config.src != SRC_SOURCE_BIN) {
        continue;
      }
      if (audio_source_id != G_MAXUINT && audio_source_id != audio_config.source_id) {
        return absl::FailedPreconditionError("Lossless startup requires one selected URI-playlist audio source");
      }
      audio_source_id = audio_config.source_id;
    }
    if (audio_source_id == G_MAXUINT) {
      audio_source_id =
          config.hmsticher_config.left_frame_offset_ns <= config.hmsticher_config.right_frame_offset_ns ? 0 : 1;
    }
    if (audio_source_id >= 2)
      return absl::FailedPreconditionError("Lossless startup audio must select one of the camera sources");
    std::string position_error;
    if (!configure_uri_playlist_initial_offsets(
            &pipeline.multi_src_bin,
            config.hmsticher_config.left_frame_offset_ns,
            config.hmsticher_config.right_frame_offset_ns,
            audio_source_id,
            start_time_ns,
            &position_error)) {
      return absl::FailedPreconditionError(position_error);
    }
    return absl::OkStatus();
  }
  const bool all_sources_are_playlists = pipeline.multi_src_bin.num_bins > 0 &&
      std::all_of(pipeline.multi_src_bin.sub_bins,
                  pipeline.multi_src_bin.sub_bins + pipeline.multi_src_bin.num_bins,
                  [](const NvDsSrcBin& source) { return source.uri_list && source.num_uri_list > 0; });
  if (start_time_ns && all_sources_are_playlists) {
    if (!configure_uri_playlist_initial_position(&pipeline.multi_src_bin, start_time_ns)) {
      return absl::FailedPreconditionError("Could not configure URI playlist position before preroll");
    }
    return absl::OkStatus();
  }
  // Non-playlist source topologies retain the established PAUSED/seek path in post_config_pipeline().
  return absl::OkStatus();
}

absl::Status Configurator::post_config_pipeline(
    NvDsPipeline& pipeline,
    const NvDsConfig& config,
    uint64_t start_time_ns) {
  const bool needs_seek =
      start_time_ns || config.hmsticher_config.left_frame_offset_ns || config.hmsticher_config.right_frame_offset_ns;
  if (!needs_seek) {
    return absl::OkStatus();
  }
  if (pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled) {
    // prepare_initial_pipeline_position() configured decoded-pad trimming before preroll. A later flushing seek would
    // revoke a committed pair and violate exact camera/audio continuity. Standalone file audio is not upstream of
    // that barrier, however, and must retain --start-time positioning.
    if (!start_time_ns) {
      return absl::OkStatus();
    }
    bool has_standalone_file_audio = false;
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      const NvDsHmAudioConfig& audio_config = config.hmaudio_config[i];
      has_standalone_file_audio = has_standalone_file_audio || (audio_config.enable && audio_config.src == SRC_FILE);
    }
    if (!has_standalone_file_audio) {
      return absl::OkStatus();
    }
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      if (pipeline.instance_bins[i].hmaudio_bin.bin &&
          !seek_element(pipeline.instance_bins[i].hmaudio_bin.bin, start_time_ns)) {
        return absl::InternalError("Failed to seek standalone audio to the requested start time");
      }
    }
    return absl::OkStatus();
  }
  if (pipeline.multi_src_bin.uri_playlist_initial_offsets_configured) {
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      if (pipeline.instance_bins[i].hmaudio_bin.bin && config.hmaudio_config[i].enable &&
          config.hmaudio_config[i].src == SRC_FILE &&
          !seek_element(pipeline.instance_bins[i].hmaudio_bin.bin, start_time_ns)) {
        return absl::InternalError("Failed to seek standalone audio to the requested start time");
      }
    }
    return absl::OkStatus();
  }

  GstState state = GST_STATE_VOID_PENDING;
  GstState pending = GST_STATE_VOID_PENDING;
  (void)gst_element_get_state(pipeline.pipeline, &state, &pending, 0);
  if (state == GST_STATE_NULL || state == GST_STATE_READY) {
    if (gst_element_set_state(pipeline.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
      return absl::InternalError("Failed to set pipeline to PAUSED before seeking");
    }
  }
  constexpr GstClockTime kPauseWaitTimeout = 5 * GST_SECOND;
  const GstStateChangeReturn wait_ret = gst_element_get_state(pipeline.pipeline, &state, &pending, kPauseWaitTimeout);
  if (wait_ret == GST_STATE_CHANGE_FAILURE) {
    return absl::InternalError("Failed while waiting for pipeline to PAUSED before seeking");
  }
  if (state != GST_STATE_PAUSED) {
    std::cerr << "Warning: pipeline did not reach PAUSED within " << (kPauseWaitTimeout / GST_SECOND) << "s"
              << " (state=" << gstStateToString(state) << ", pending=" << gstStateToString(pending)
              << "). Skipping initial seeks." << std::endl;
    return absl::OkStatus();
  }
  save_dot_file(pipeline.pipeline, GST_DEBUG_GRAPH_SHOW_ALL, "pipeline_paused");

  std::vector<GstElement*> src_bins;
  src_bins.reserve(MAX_SOURCE_BINS);
  for (size_t i = 0; i < pipeline.multi_src_bin.num_bins; ++i) {
    NvDsSrcBin& source = pipeline.multi_src_bin.sub_bins[i];
    if (source.bin && source.config &&
        (source.config->type == NV_DS_SOURCE_URI || source.config->type == NV_DS_SOURCE_URI_MULTIPLE)) {
      src_bins.push_back(source.bin);
    }
  }
  if (src_bins.size() == 2) {
    const guint64 offsets[2] = {
        config.hmsticher_config.left_frame_offset_ns, config.hmsticher_config.right_frame_offset_ns};
    for (size_t source_index = 0; source_index < 2; ++source_index) {
      if ((start_time_ns || offsets[source_index]) &&
          !seek_element(src_bins[source_index], start_time_ns + offsets[source_index])) {
        return absl::InternalError("Failed to seek a camera source to its requested initial position");
      }
    }
  } else if (start_time_ns) {
    for (GstElement* source : src_bins) {
      if (!seek_element(source, start_time_ns)) {
        return absl::InternalError("Failed to seek video source to the requested start time");
      }
    }
  }

  bool has_standalone_file_audio = false;
  for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
    const NvDsHmAudioConfig& audio_config = config.hmaudio_config[i];
    has_standalone_file_audio = has_standalone_file_audio || (audio_config.enable && audio_config.src == SRC_FILE);
  }
  if (start_time_ns && has_standalone_file_audio) {
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      if (pipeline.instance_bins[i].hmaudio_bin.bin &&
          !seek_element(pipeline.instance_bins[i].hmaudio_bin.bin, start_time_ns)) {
        return absl::InternalError("Failed to seek standalone audio to the requested start time");
      }
    }
  }
  return absl::OkStatus();
}

std::string get_section_prefix(const std::string& section_name) {
  auto found_digit = std::find_if(section_name.begin(), section_name.end(), ::isdigit);
  if (found_digit == section_name.end()) {
    return section_name;
  }
  return {section_name.begin(), found_digit};
}

absl::Status Configurator::load_sub_configs(
    const std::string& parent_node_name,
    const std::vector<std::string>& allowed_prefixes,
    const std::string& config_path) {
  if (allowed_prefixes.empty()) {
    return absl::OkStatus();
  }
  YAML::Node parent_node = config_[parent_node_name];
  if (!parent_node.IsDefined()) {
    return absl::OkStatus();
  }
  // prefix -> (actual section header, config yaml)
  std::map<std::string, std::vector<std::pair<std::string, YAML::Node>>> subconfigs;
  std::set<std::string> config_files;
  std::unordered_set<std::string> all_existing_fields;
  for (const auto& node : parent_node) {
    const std::string key = node.first.as<std::string>();
    if (!all_existing_fields.emplace(key).second) {
      return absl::InvalidArgumentError(TO_STRING("Found duplicate YAML section: " << key));
    }
    for (const std::string& prefix : allowed_prefixes) {
      if (!strncmp(key.c_str(), prefix.c_str(), prefix.size())) {
        // Have a prefix match
        std::optional<YAML::Node> subconfig_node = maybe_get_config_file(node.second, config_path);
        if (subconfig_node.has_value()) {
          YAML::Node document;
          document["role"] = "subconfig:" + parent_node_name + "." + key;
          document["directory"] = config_path;
          document["values"] = YAML::Clone(*subconfig_node);
          recording_config_documents_.push_back(document);
          subconfigs[prefix].emplace_back(key, *subconfig_node);
        }
      }
    }
  }

  // Subfunction to get next available section name
  auto get_next_available_name = [&all_existing_fields](const std::string& prefix) {
    size_t c = 0;
    std::string sn;
    do {
      sn = prefix + std::to_string(c++);
    } while (all_existing_fields.count(sn));
    return sn;
  };

  std::unordered_set<std::string> disable_nodes;
  // Now go through all the sub-configs
  for (const auto& sc_item : subconfigs) {
    for (const auto& subitem : sc_item.second) {
      const std::string& section_name = subitem.first;
      const YAML::Node& section_config = subitem.second;
      for (const auto& subsection_section : section_config) {
        std::string subsection_key = subsection_section.first.as<std::string>();
        std::string subsection_prefix = get_section_prefix(subsection_key);
        std::string new_subsection_name = get_next_available_name(subsection_prefix);
        all_existing_fields.emplace(new_subsection_name);
        YAML::Node subsection_config = subsection_section.second;
        merge_nodes(
            subsection_config,
            YAML::Clone(parent_node[section_name]),
            /*warn_if_key_not_in_dest=*/false);
        // Remove the config file entry
        subsection_config.remove("config-file");
        parent_node[new_subsection_name] = subsection_config;
        disable_nodes.emplace(section_name);
      }
      // Now disable the original section since it has been consumed/expanded
      parent_node[section_name][kEnableFlagField] = 0;
    }
  }
  // Disable the node that had the config filew since we exploded them already
  for (const std::string& s : disable_nodes) {
    parent_node[s][kEnableFlagField] = "0";
  }
  return absl::OkStatus();
}

} // namespace hm
