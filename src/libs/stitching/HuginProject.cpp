#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/VideoLensMetadata.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <sys/file.h>
#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>

#include "absl/status/status.h"
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HomographyMaps.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/RinkLeveling.h"
#include "hstream/src/libs/stitching/TransactionState.h"

extern "C" char** environ;

namespace hm::stitching {

bool hard_seam_fallback_enabled() {
  const char* value = std::getenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  return value != nullptr && std::strcmp(value, "1") == 0;
}

namespace {

namespace fs = std::filesystem;

constexpr double kMaximumOptimizationRmsPixels = 50.0;
constexpr size_t kHardMaximumCanvasDimension = 65536;
constexpr uint64_t kHardMaximumCanvasPixels = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumParserRemapTiffBytes = kHardMaximumCanvasPixels * 4 + 32ULL * 1024ULL * 1024ULL;
// Nona's LZW BigTIFF output can be larger than its decoded RGBA payload when
// the warped pixels are not compressible. Keep a hard encoded-file bound, but
// do not mistake normal compression overhead for an invalid TIFF.
constexpr uint64_t kMaximumParserPlacementTiffBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumParserPngBytes = 512ULL * 1024ULL * 1024ULL;
absl::StatusOr<std::string> read_file(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return absl::NotFoundError("Unable to read Hugin file: " + path.string());
  std::ostringstream contents;
  contents << input.rdbuf();
  if (!input.good() && !input.eof())
    return absl::InternalError("Failed reading Hugin file: " + path.string());
  return contents.str();
}

absl::StatusOr<std::string> read_bounded_hugin_file(const fs::path& path, size_t maximum_bytes) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::NotFoundError("Unable to read Hugin file: " + path.string());
  struct CloseDescriptor {
    int descriptor;
    ~CloseDescriptor() {
      ::close(descriptor);
    }
  } close{descriptor};
  struct stat metadata{};
  if (fresh_stitch_fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
      static_cast<uint64_t>(metadata.st_size) > maximum_bytes) {
    return absl::FailedPreconditionError("Invalid or oversized Hugin file: " + path.string());
  }
  std::string contents(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::read(descriptor, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::InternalError("Failed reading Hugin file: " + path.string());
    offset += static_cast<size_t>(count);
  }
  struct stat verified{};
  if (fresh_stitch_fstat(descriptor, &verified) != 0 || metadata.st_dev != verified.st_dev ||
      metadata.st_ino != verified.st_ino || metadata.st_mode != verified.st_mode ||
      metadata.st_size != verified.st_size || metadata.st_mtim.tv_sec != verified.st_mtim.tv_sec ||
      metadata.st_mtim.tv_nsec != verified.st_mtim.tv_nsec || metadata.st_ctim.tv_sec != verified.st_ctim.tv_sec ||
      metadata.st_ctim.tv_nsec != verified.st_ctim.tv_nsec) {
    return absl::AbortedError("Hugin file changed while being read: " + path.string());
  }
  return contents;
}

using PtoFields = std::map<std::string, std::string>;

absl::StatusOr<PtoFields> alignment_fields(const std::string& line) {
  PtoFields fields;
  size_t cursor = 1;
  while (cursor < line.size()) {
    while (cursor < line.size() && std::isspace(static_cast<unsigned char>(line[cursor])))
      ++cursor;
    if (cursor == line.size())
      break;
    const size_t start = cursor;
    while (cursor < line.size() && std::isalpha(static_cast<unsigned char>(line[cursor])))
      ++cursor;
    if (cursor == start)
      return absl::FailedPreconditionError("Invalid field in calibrated Hugin image/control point");
    const std::string key = line.substr(start, cursor - start);
    const size_t value_start = cursor;
    bool quoted = false;
    bool escaped = false;
    while (cursor < line.size()) {
      const char character = line[cursor];
      if (!quoted && std::isspace(static_cast<unsigned char>(character)))
        break;
      if (character == '"' && !escaped)
        quoted = !quoted;
      escaped = character == '\\' && !escaped;
      ++cursor;
    }
    if (quoted || cursor == value_start || !fields.emplace(key, line.substr(value_start, cursor - value_start)).second)
      return absl::FailedPreconditionError("Invalid or duplicate calibrated Hugin image/control-point field");
  }
  return fields;
}

struct AlignmentFields {
  std::vector<PtoFields> images;
  std::vector<PtoFields> control_points;
};

absl::StatusOr<AlignmentFields> read_alignment_fields(const std::string& pto) {
  if (pto.empty() || pto.size() > HuginProject::kMaximumProjectBytes)
    return absl::FailedPreconditionError("Invalid or oversized calibrated Hugin project");
  AlignmentFields result;
  std::istringstream input(pto);
  for (std::string line; std::getline(input, line);) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || first + 1 == line.size() ||
        !std::isspace(static_cast<unsigned char>(line[first + 1])) || (line[first] != 'i' && line[first] != 'c'))
      continue;
    PtoFields fields;
    HM_ASSIGN_OR_RETURN(fields, alignment_fields(line.substr(first)));
    (line[first] == 'i' ? result.images : result.control_points).push_back(std::move(fields));
  }
  if (result.images.size() != 2 || result.control_points.empty())
    return absl::FailedPreconditionError("Reframing requires two solved camera images and retained control points");
  return result;
}

std::optional<double> alignment_number(const std::string& value) {
  std::istringstream input(value);
  input.imbue(std::locale::classic());
  double number = 0;
  if (!(input >> number) || !input.eof() || !std::isfinite(number))
    return std::nullopt;
  return number;
}

bool equal_alignment_fields(const PtoFields& before, const PtoFields& after) {
  if (before.size() != after.size())
    return false;
  for (const auto& [key, value] : before) {
    const auto found = after.find(key);
    if (found == after.end())
      return false;
    if (value == found->second)
      continue;
    const auto left = alignment_number(value);
    const auto right = alignment_number(found->second);
    if (!left || !right || std::abs(*left - *right) > 1e-9 * std::max({1.0, std::abs(*left), std::abs(*right)}))
      return false;
  }
  return true;
}

cv::Matx33d alignment_rotation(const std::array<double, 3>& angles) {
  constexpr double radians = 3.14159265358979323846 / 180.0;
  const double yaw = -angles[0] * radians;
  const double pitch = -angles[1] * radians;
  const double roll = angles[2] * radians;
  const cv::Matx33d yaw_matrix(std::cos(yaw), -std::sin(yaw), 0, std::sin(yaw), std::cos(yaw), 0, 0, 0, 1);
  const cv::Matx33d pitch_matrix(std::cos(pitch), 0, std::sin(pitch), 0, 1, 0, -std::sin(pitch), 0, std::cos(pitch));
  const cv::Matx33d roll_matrix(1, 0, 0, 0, std::cos(roll), -std::sin(roll), 0, std::sin(roll), std::cos(roll));
  return yaw_matrix * pitch_matrix * roll_matrix;
}

absl::Status compare_staged_input(const fs::path& source, const fs::path& staged) {
  std::ifstream left(source, std::ios::binary);
  std::ifstream right(staged, std::ios::binary);
  if (!left || !right)
    return absl::FailedPreconditionError("Reframe source/staged input is missing: " + source.filename().string());
  std::array<char, 64 * 1024> left_bytes{};
  std::array<char, 64 * 1024> right_bytes{};
  do {
    left.read(left_bytes.data(), left_bytes.size());
    right.read(right_bytes.data(), right_bytes.size());
    if (left.bad() || right.bad())
      return absl::InternalError("Unable to verify retained reframe input: " + source.filename().string());
    if (left.gcount() != right.gcount() ||
        !std::equal(left_bytes.begin(), left_bytes.begin() + left.gcount(), right_bytes.begin()))
      return absl::AbortedError("Retained reframe input changed: " + source.filename().string());
  } while (!left.eof() && !right.eof());
  return left.eof() && right.eof() ? absl::OkStatus() : absl::AbortedError("Retained reframe input size changed");
}

absl::Status validate_no_reframe_request_locked(const fs::path& game_dir) {
  std::error_code error;
  if (!fs::exists(hm::game_storage::StateDirectory(game_dir) / "config.yaml", error))
    return error ? absl::InternalError("Unable to inspect calibration config: " + error.message()) : absl::OkStatus();
  std::string contents;
  HM_ASSIGN_OR_RETURN(
      contents,
      read_bounded_hugin_file(hm::game_storage::StateDirectory(game_dir) / "config.yaml", 16ULL * 1024ULL * 1024ULL));
  try {
    const YAML::Node config = YAML::Load(contents);
    const YAML::Node ui = config && config.IsMap() ? config["hstream_ui"] : YAML::Node();
    const YAML::Node calibration = ui && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node();
    const YAML::Node request = calibration && calibration.IsMap() ? calibration["reframe"] : YAML::Node();
    if (request && !request.IsNull())
      return absl::FailedPreconditionError("A pending reframe request cannot run feature matching or optimization");
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Invalid calibration config: " + std::string(error.what()));
  }
  return absl::OkStatus();
}

void clear_previous_calibration_geometry(YAML::Node& config) {
  if (config["stitching"].IsMap())
    config["stitching"].remove("control_points");
  if (config["game"].IsMap() && config["game"]["stitching"].IsMap())
    config["game"]["stitching"].remove("control_points");
  if (config["pipeline"]["hmplaycropper"].IsMap())
    config["pipeline"]["hmplaycropper"].remove("scoreboard-perspective-polygon");
  if (!config["rink"].IsMap())
    config["rink"] = YAML::Node(YAML::NodeType::Map);
  if (!config["rink"]["scoreboard"].IsMap())
    config["rink"]["scoreboard"] = YAML::Node(YAML::NodeType::Map);
  YAML::Node rink = config["rink"];
  rink["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  for (const char* key :
       {"ice_contours_mask_count",
        "ice_contours_mask_centroid",
        "ice_contours_combined_bbox",
        "stitched_output_generation",
        "stitched_output_persisted_rotation_degrees",
        "stitched_output_pending_generation",
        "stitched_output_pending_authorization_id",
        "stitched_output_pending_owner_process",
        "stitched_output_pending_previous_generation",
        "stitched_output_pending_previous_authorization_id",
        "stitched_output_pending_previous_owner_process",
        "stitched_output_pending_completed_scoreboard_polygon",
        "stitched_output_pending_scoreboard_polygon_invalidated"})
    rink.remove(key);
}

struct OpenedTiff {
  ~OpenedTiff() {
    if (tiff != nullptr)
      TIFFClose(tiff);
    if (descriptor >= 0)
      ::close(descriptor);
  }
  int descriptor{-1};
  TIFF* tiff{nullptr};
  struct stat metadata{};
};

absl::StatusOr<std::unique_ptr<OpenedTiff>> open_bounded_tiff(const fs::path& path, uint64_t maximum_bytes) {
  auto opened = std::make_unique<OpenedTiff>();
  opened->descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (opened->descriptor < 0)
    return absl::NotFoundError("Unable to open Hugin TIFF: " + path.string());
  if (fresh_stitch_fstat(opened->descriptor, &opened->metadata) != 0 || !S_ISREG(opened->metadata.st_mode) ||
      opened->metadata.st_size <= 0)
    return absl::FailedPreconditionError("Hugin TIFF is not a non-empty regular file: " + path.string());
  if (static_cast<uint64_t>(opened->metadata.st_size) > maximum_bytes)
    return absl::ResourceExhaustedError(
        "Hugin TIFF exceeds the " + std::to_string(maximum_bytes) + "-byte encoded-file safety limit (" +
        std::to_string(opened->metadata.st_size) + " bytes): " + path.string());
  const int tiff_descriptor = ::dup(opened->descriptor);
  if (tiff_descriptor < 0)
    return absl::InternalError("Unable to duplicate Hugin TIFF descriptor: " + path.string());
  const std::string name = path.filename().string();
  opened->tiff = TIFFFdOpen(tiff_descriptor, name.c_str(), "r");
  if (opened->tiff == nullptr) {
    ::close(tiff_descriptor);
    return absl::InvalidArgumentError("Unable to decode Hugin TIFF: " + path.string());
  }
  return opened;
}

absl::Status verify_opened_tiff(const OpenedTiff& opened, const fs::path& path) {
  struct stat verified{};
  if (fresh_stitch_fstat(opened.descriptor, &verified) != 0 || opened.metadata.st_dev != verified.st_dev ||
      opened.metadata.st_ino != verified.st_ino || opened.metadata.st_mode != verified.st_mode ||
      opened.metadata.st_size != verified.st_size || opened.metadata.st_mtim.tv_sec != verified.st_mtim.tv_sec ||
      opened.metadata.st_mtim.tv_nsec != verified.st_mtim.tv_nsec ||
      opened.metadata.st_ctim.tv_sec != verified.st_ctim.tv_sec ||
      opened.metadata.st_ctim.tv_nsec != verified.st_ctim.tv_nsec) {
    return absl::AbortedError("Hugin TIFF changed while being inspected: " + path.string());
  }
  return absl::OkStatus();
}

absl::Status write_file(const fs::path& path, const std::string& contents) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output)
    return absl::InternalError("Unable to write Hugin file: " + path.string());
  output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
  output.flush();
  if (!output)
    return absl::InternalError("Failed writing Hugin file: " + path.string());
  return absl::OkStatus();
}

absl::StatusOr<size_t> parse_canvas_provenance_value(const std::string& line, const std::string& key) {
  const std::string prefix = key + "=";
  if (line.rfind(prefix, 0) != 0 || line.size() == prefix.size())
    return absl::FailedPreconditionError("Invalid stitching canvas provenance field: " + key);
  size_t value = 0;
  const char* begin = line.data() + prefix.size();
  const char* end = line.data() + line.size();
  const auto parsed = std::from_chars(begin, end, value);
  if (parsed.ec != std::errc() || parsed.ptr != end)
    return absl::FailedPreconditionError("Invalid stitching canvas provenance value: " + key);
  return value;
}

absl::StatusOr<std::string> parse_canvas_provenance_string(const std::string& line, const std::string& key) {
  const std::string prefix = key + "=";
  if (line.rfind(prefix, 0) != 0 || line.size() == prefix.size())
    return absl::FailedPreconditionError("Invalid stitching canvas provenance field: " + key);
  return line.substr(prefix.size());
}

absl::StatusOr<double> parse_canvas_provenance_double(const std::string& line, const std::string& key) {
  std::string value;
  HM_ASSIGN_OR_RETURN(value, parse_canvas_provenance_string(line, key));
  std::istringstream input(value);
  input.imbue(std::locale::classic());
  double parsed = 0.0;
  if (!(input >> parsed) || !input.eof() || !std::isfinite(parsed))
    return absl::FailedPreconditionError("Invalid stitching canvas provenance value: " + key);
  return parsed;
}

absl::StatusOr<HuginProject::CanvasProvenance> parse_canvas_provenance(const std::string& contents) {
  std::istringstream input(contents);
  std::vector<std::string> lines;
  for (std::string line; std::getline(input, line);)
    lines.push_back(std::move(line));
  bool display_oriented = false;
  auto sizes = ReadStitchSourceSizeSuffix(lines, &display_oriented);
  if (!sizes.ok())
    return sizes.status();
  // Versions 18-21 append the match-selection mode to the corresponding
  // 14-17 layout. Older artifacts retain their exact legacy interpretation.
  for (int version = 18; version <= 21; ++version) {
    if (lines.empty() || lines.front() != "version=" + std::to_string(version))
      continue;
    if (lines.size() < 2)
      return absl::FailedPreconditionError("Incomplete match-selection provenance");
    std::string mode;
    HM_ASSIGN_OR_RETURN(mode, parse_canvas_provenance_string(lines.back(), "control-point-selection"));
    ControlPointSelection selection;
    HM_ASSIGN_OR_RETURN(selection, ParseControlPointSelection(mode));
    std::ostringstream previous;
    previous << "version=" << version - 4 << '\n';
    for (size_t index = 1; index + 1 < lines.size(); ++index)
      previous << lines[index] << '\n';
    auto parsed = parse_canvas_provenance(previous.str());
    if (!parsed.ok())
      return parsed.status();
    parsed->source_sizes = *sizes;
    parsed->display_oriented = display_oriented;
    parsed->control_point_selection = selection;
    return parsed;
  }
  const bool legacy = lines.size() == 9 && lines[0] == "version=2";
  const bool algorithm_aware = lines.size() == 11 && lines[0] == "version=3";
  const bool parameter_aware = lines.size() == 12 && lines[0] == "version=4";
  const bool framing_aware = lines.size() == 16 && lines[0] == "version=5";
  const bool calibration_aware = lines.size() == 18 && lines[0] == "version=6";
  const bool input_cameras_aware =
      (lines.size() == 34 && lines[0] == "version=16") || (lines.size() == 35 && lines[0] == "version=17");
  const bool filtering_aware = input_cameras_aware || (lines.size() == 33 && lines[0] == "version=14") ||
      (lines.size() == 34 && lines[0] == "version=15");
  const bool lens_aware = filtering_aware || (lines.size() == 32 && lines[0] == "version=12") ||
      (lines.size() == 33 && lines[0] == "version=13");
  const bool manual_aware = (lines.size() == 35 && lines[0] == "version=17") ||
      (lines.size() == 34 && lines[0] == "version=15") || (lines.size() == 32 && lines[0] == "version=11") ||
      (lines.size() == 33 && lines[0] == "version=13");
  const size_t manual_index = lens_aware ? 32 : 31;
  const bool selection_aware = (lines.size() == 31 && lines[0] == "version=10") || manual_aware || lens_aware;
  const bool resolution_aware = (lines.size() == 29 && lines[0] == "version=9") || selection_aware;
  const bool view_aware = (lines.size() == 28 && lines[0] == "version=8") || resolution_aware;
  const bool camera_aware = (lines.size() == 21 && lines[0] == "version=7") || view_aware;
  if (!legacy && !algorithm_aware && !parameter_aware && !framing_aware && !calibration_aware && !camera_aware)
    return absl::FailedPreconditionError("Invalid stitching canvas provenance format");
  HuginProject::CanvasProvenance provenance;
  if (filtering_aware) {
    std::string value;
    HM_ASSIGN_OR_RETURN(value, parse_canvas_provenance_string(lines.back(), "control-point-filtering"));
    if (value != "0,0" && value != "0,1" && value != "1,0" && value != "1,1")
      return absl::FailedPreconditionError("Invalid control-point filtering provenance");
    provenance.control_point_filtering = ControlPointFiltering{value[0] == '1', value[2] == '1'};
  }
  if (manual_aware) {
    HM_ASSIGN_OR_RETURN(
        provenance.manual_control_point_fingerprint,
        parse_canvas_provenance_string(lines[manual_index], "manual-control-points"));
    YAML::Node config;
    config["stitching"]["manual_control_points"] = provenance.manual_control_point_fingerprint;
    auto validated = manual_control_point_fingerprint(config);
    if (!validated.ok())
      return validated.status();
  }
  if (selection_aware) {
    HM_ASSIGN_OR_RETURN(
        provenance.calibration_frame_selection_fingerprint,
        parse_canvas_provenance_string(lines[29], "calibration-frame-selection"));
    if (provenance.calibration_frame_selection_fingerprint == "none")
      provenance.calibration_frame_selection_fingerprint.clear();
    else if (
        provenance.calibration_frame_selection_fingerprint.size() != 64 ||
        !std::all_of(
            provenance.calibration_frame_selection_fingerprint.begin(),
            provenance.calibration_frame_selection_fingerprint.end(),
            [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
      return absl::FailedPreconditionError("Invalid stitching calibration frame selection fingerprint");
    HM_ASSIGN_OR_RETURN(
        provenance.calibration_frame_diagnostics,
        parse_canvas_provenance_string(lines[30], "calibration-frame-diagnostics"));
  }
  if (resolution_aware) {
    std::string resolution;
    HM_ASSIGN_OR_RETURN(resolution, parse_canvas_provenance_string(lines[28], "control-point-resolution"));
    HM_ASSIGN_OR_RETURN(provenance.control_point_resolution, ParseControlPointResolution(resolution));
  }
  HM_ASSIGN_OR_RETURN(provenance.max_output_width, parse_canvas_provenance_value(lines[1], "max-output-width"));
  HM_ASSIGN_OR_RETURN(provenance.max_canvas_dimension, parse_canvas_provenance_value(lines[2], "max-canvas-dimension"));
  HM_ASSIGN_OR_RETURN(provenance.source_canvas_width, parse_canvas_provenance_value(lines[3], "source-canvas-width"));
  HM_ASSIGN_OR_RETURN(provenance.source_canvas_height, parse_canvas_provenance_value(lines[4], "source-canvas-height"));
  HM_ASSIGN_OR_RETURN(provenance.canvas_width, parse_canvas_provenance_value(lines[5], "canvas-width"));
  HM_ASSIGN_OR_RETURN(provenance.canvas_height, parse_canvas_provenance_value(lines[6], "canvas-height"));
  size_t max_output_width_applied = 0;
  size_t max_canvas_dimension_applied = 0;
  HM_ASSIGN_OR_RETURN(max_output_width_applied, parse_canvas_provenance_value(lines[7], "max-output-width-applied"));
  HM_ASSIGN_OR_RETURN(
      max_canvas_dimension_applied, parse_canvas_provenance_value(lines[8], "max-canvas-dimension-applied"));
  if (provenance.source_canvas_width == 0 || provenance.source_canvas_height == 0 || provenance.canvas_width == 0 ||
      provenance.canvas_height == 0 || provenance.source_canvas_width < provenance.canvas_width ||
      provenance.source_canvas_height < provenance.canvas_height) {
    return absl::FailedPreconditionError("Stitching canvas provenance dimensions must be positive");
  }
  if (max_output_width_applied > 1 || max_canvas_dimension_applied > 1 ||
      (max_output_width_applied != 0 && provenance.max_output_width == 0) ||
      (max_canvas_dimension_applied != 0 && provenance.max_canvas_dimension == 0)) {
    return absl::FailedPreconditionError("Invalid stitching canvas provenance constraint state");
  }
  provenance.max_output_width_applied = max_output_width_applied != 0;
  provenance.max_canvas_dimension_applied = max_canvas_dimension_applied != 0;
  if (algorithm_aware || parameter_aware || framing_aware || calibration_aware || camera_aware) {
    std::string mapping_backend;
    std::string projection;
    HM_ASSIGN_OR_RETURN(mapping_backend, parse_canvas_provenance_string(lines[9], "mapping-backend"));
    HM_ASSIGN_OR_RETURN(projection, parse_canvas_provenance_string(lines[10], "projection"));
    HM_ASSIGN_OR_RETURN(provenance.mapping_backend, ParseMappingBackend(mapping_backend));
    HM_ASSIGN_OR_RETURN(provenance.projection, ParseStitchProjection(projection));
    HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(*provenance.mapping_backend, *provenance.projection));
    if (parameter_aware || framing_aware || calibration_aware || camera_aware) {
      std::string parameters;
      HM_ASSIGN_OR_RETURN(parameters, parse_canvas_provenance_string(lines[11], "projection-parameters"));
      if (parameters == "none") {
        provenance.projection_parameters = std::vector<double>{};
      } else {
        HM_ASSIGN_OR_RETURN(
            provenance.projection_parameters, ParseStitchProjectionParameters(*provenance.projection, parameters));
      }
      HM_RETURN_IF_ERROR(ValidateStitchProjectionParameters(*provenance.projection, *provenance.projection_parameters));
    }
    if (framing_aware || calibration_aware || camera_aware) {
      size_t auto_fov = 0;
      size_t auto_canvas = 0;
      size_t auto_crop = 0;
      StitchProjectionFraming framing;
      HM_ASSIGN_OR_RETURN(auto_fov, parse_canvas_provenance_value(lines[12], "projection-auto-fov"));
      HM_ASSIGN_OR_RETURN(
          framing.horizontal_fov, parse_canvas_provenance_double(lines[13], "projection-horizontal-fov"));
      HM_ASSIGN_OR_RETURN(auto_canvas, parse_canvas_provenance_value(lines[14], "projection-auto-canvas"));
      HM_ASSIGN_OR_RETURN(auto_crop, parse_canvas_provenance_value(lines[15], "projection-auto-crop"));
      if (auto_fov > 1 || auto_canvas > 1 || auto_crop > 1 || framing.horizontal_fov <= 0.0 ||
          framing.horizontal_fov > 360.0) {
        return absl::FailedPreconditionError("Invalid stitching canvas provenance projection framing");
      }
      framing.auto_fov = auto_fov != 0;
      framing.auto_canvas = auto_canvas != 0;
      framing.auto_crop = auto_crop != 0;
      if (view_aware) {
        for (size_t index = 0; index < framing.rotation_degrees.size(); ++index) {
          HM_ASSIGN_OR_RETURN(
              framing.rotation_degrees[index],
              parse_canvas_provenance_double(lines[21 + index], "projection-rotation-" + std::to_string(index)));
        }
        for (size_t index = 0; index < framing.crop.size(); ++index) {
          HM_ASSIGN_OR_RETURN(
              framing.crop[index],
              parse_canvas_provenance_double(lines[24 + index], "projection-crop-" + std::to_string(index)));
        }
      }
      if (*provenance.mapping_backend == MappingBackend::kNona) {
        HM_RETURN_IF_ERROR(
            ValidateStitchProjectionFraming(*provenance.projection, *provenance.projection_parameters, framing));
      }
      provenance.projection_framing = framing;
    }
    if (camera_aware) {
      StitchCameraSelection camera;
      HM_ASSIGN_OR_RETURN(camera.configuration, parse_canvas_provenance_string(lines[16], "camera-configuration"));
      HM_ASSIGN_OR_RETURN(camera.horizontal_fov, parse_canvas_provenance_double(lines[17], "camera-horizontal-fov"));
      HM_ASSIGN_OR_RETURN(camera.vertical_fov, parse_canvas_provenance_double(lines[18], "camera-vertical-fov"));
      if (camera.configuration.empty() || camera.horizontal_fov <= 0.0 || camera.horizontal_fov >= 360.0 ||
          camera.vertical_fov <= 0.0 || camera.vertical_fov > 180.0) {
        return absl::FailedPreconditionError("Invalid stitching canvas provenance camera configuration");
      }
      if (lens_aware) {
        std::string lens;
        HM_ASSIGN_OR_RETURN(lens, parse_canvas_provenance_string(lines[31], "input-lens"));
        HM_ASSIGN_OR_RETURN(camera.input_lens, ParseStitchInputLens(lens));
      }
      if (input_cameras_aware) {
        std::string cameras;
        HM_ASSIGN_OR_RETURN(cameras, parse_canvas_provenance_string(lines[lines.size() - 2], "input-cameras"));
        HM_ASSIGN_OR_RETURN(camera.input_cameras, ParseStitchInputCameras(cameras));
        if (camera.input_cameras.size() != 2)
          return absl::FailedPreconditionError("Independent camera provenance requires two source prescriptions");
      }
      provenance.camera = camera;
    }
    if (calibration_aware || camera_aware) {
      std::string matcher;
      const size_t matcher_index = camera_aware ? 19 : 16;
      HM_ASSIGN_OR_RETURN(matcher, parse_canvas_provenance_string(lines[matcher_index], "control-point-matcher"));
      HM_ASSIGN_OR_RETURN(provenance.control_point_matcher, ParseControlPointMatcher(matcher));
      HM_ASSIGN_OR_RETURN(
          provenance.akaze_calibration_fingerprint,
          parse_canvas_provenance_string(lines[matcher_index + 1], "akaze-calibration-fingerprint"));
      const std::string& fingerprint = *provenance.akaze_calibration_fingerprint;
      const bool sha256 = fingerprint.size() == 71 && fingerprint.rfind("sha256:", 0) == 0 &&
          std::all_of(fingerprint.begin() + 7, fingerprint.end(), [](unsigned char value) {
                            return std::isxdigit(value) != 0 && (value < 'A' || value > 'F');
                          });
      if ((*provenance.control_point_matcher == ControlPointMatcher::kAkazeHamming && fingerprint != "absent" &&
           !sha256) ||
          (*provenance.control_point_matcher != ControlPointMatcher::kAkazeHamming &&
           fingerprint != "not-applicable")) {
        return absl::FailedPreconditionError("Invalid AKAZE calibration provenance state");
      }
    }
  }
  return provenance;
}

std::map<std::string, std::string> environment() {
  std::map<std::string, std::string> values;
  for (char** entry = environ; entry != nullptr && *entry != nullptr; ++entry) {
    const std::string item(*entry);
    const size_t separator = item.find('=');
    if (separator != std::string::npos)
      values[item.substr(0, separator)] = item.substr(separator + 1);
  }
  values["LC_ALL"] = "C";
  return values;
}

absl::StatusOr<std::string> executable(const char* override_name, const char* name) {
  if (const char* override_path = std::getenv(override_name); override_path != nullptr && *override_path != '\0') {
    if (::access(override_path, X_OK) == 0)
      return std::string(override_path);
    return absl::NotFoundError(std::string(override_name) + " is not executable: " + override_path);
  }
  const fs::path system_path = fs::path("/usr/bin") / name;
  if (::access(system_path.c_str(), X_OK) == 0)
    return system_path.string();
  auto found = hm::findExecutable(name, {"PATH"});
  if (found.has_value() && ::access(found->c_str(), X_OK) == 0)
    return *found;
  return absl::NotFoundError(std::string("Required Hugin executable not found: ") + name);
}

// enblend's OpenMP threads spin while they wait for work. That is most of its CPU time and, when
// other work wants the cores, most of its wall time: the cropped 8K blend takes a steady 4.5 s
// with a passive wait policy where it took 5 to 15 s without, and writes the same seam mask
// (docs/calibration-wall-time.md). A policy the process was started with is kept.
std::map<std::string, std::string> enblend_environment() {
  std::map<std::string, std::string> values = environment();
  values.emplace("OMP_WAIT_POLICY", "passive");
  return values;
}

// Runs one Hugin tool without a timing record of its own.
absl::Status run_tool(
    const std::vector<std::string>& command,
    const fs::path& working_dir,
    std::string* captured,
    const std::function<bool()>& is_cancelled,
    const std::map<std::string, std::string>& tool_environment) {
  const int exit_code = hm::run_command(
      command,
      working_dir.string(),
      tool_environment,
      [captured](const std::string& error, const std::string& output) {
        if (captured != nullptr) {
          captured->append(error);
          captured->push_back('\n');
          captured->append(output);
          captured->push_back('\n');
        }
        if (!error.empty())
          std::cerr << error << '\n';
        if (!output.empty())
          std::cout << output << '\n';
      },
      is_cancelled);
  if (is_cancelled && is_cancelled()) {
    return absl::CancelledError("Hugin calibration command cancelled");
  }
  if (exit_code != 0) {
    std::ostringstream message;
    message << "Command failed with exit code " << exit_code << ':';
    for (const std::string& argument : command)
      message << ' ' << argument;
    return absl::InternalError(message.str());
  }
  return absl::OkStatus();
}

absl::Status run_checked(
    const std::vector<std::string>& command,
    const fs::path& working_dir,
    std::string* captured = nullptr,
    const std::function<bool()>& is_cancelled = {},
    const std::map<std::string, std::string>& tool_environment = environment()) {
  // Every Hugin tool is timed here: the whole optimizer, projection and canvas
  // stages are these processes and little else.
  hm::ScopedStepTimer timer(
      "calibration", "tool", command.empty() ? std::string() : fs::path(command.front()).filename().string());
  return run_tool(command, working_dir, captured, is_cancelled, tool_environment);
}

absl::Status validate_nonempty_file(const fs::path& path) {
  std::error_code error;
  if (!fs::is_regular_file(path, error) || error) {
    return absl::NotFoundError("Expected Hugin artifact is missing: " + path.string());
  }
  if (fs::file_size(path, error) == 0 || error) {
    return absl::FailedPreconditionError("Expected Hugin artifact is empty: " + path.string());
  }
  return absl::OkStatus();
}

absl::StatusOr<int> lock_stitch_transactions(const fs::path& root, bool wait = true) {
  const fs::path path = root / ".hstream-stitch.lock";
  const int descriptor = ::open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
  if (descriptor < 0)
    return absl::InternalError("Unable to open stitch transaction lock: " + std::string(std::strerror(errno)));
  if (::flock(descriptor, LOCK_EX | (wait ? 0 : LOCK_NB)) != 0) {
    const int lock_errno = errno;
    const std::string message = std::strerror(lock_errno);
    ::close(descriptor);
    if (!wait && (lock_errno == EWOULDBLOCK || lock_errno == EAGAIN))
      return absl::UnavailableError("Stitching artifacts are being updated");
    return absl::InternalError("Unable to lock stitch transaction: " + message);
  }
  return descriptor;
}

struct TiffPlacement {
  float x{0.0f};
  float y{0.0f};
  int width{0};
  int height{0};
};

absl::Status validate_decoded_dimensions(
    uint64_t width,
    uint64_t height,
    const std::optional<size_t>& maximum_dimension,
    const std::string& description) {
  if (width == 0 || height == 0 || width > kHardMaximumCanvasDimension || height > kHardMaximumCanvasDimension ||
      width > kHardMaximumCanvasPixels / height) {
    return absl::ResourceExhaustedError(description + " exceeds the absolute decoded-image safety limit");
  }
  if (maximum_dimension.has_value() && (width > *maximum_dimension || height > *maximum_dimension)) {
    return absl::ResourceExhaustedError(description + " exceeds the configured maximum canvas dimension");
  }
  return absl::OkStatus();
}

absl::StatusOr<TiffPlacement> read_tiff_placement(
    const fs::path& path,
    const std::optional<size_t>& maximum_dimension) {
  auto opened = open_bounded_tiff(path, kMaximumParserPlacementTiffBytes);
  if (!opened.ok())
    return opened.status();
  TIFF* tif = (*opened)->tiff;
  uint32_t width = 0;
  uint32_t height = 0;
  float x_resolution = 0.0f;
  float y_resolution = 0.0f;
  float x_position = 0.0f;
  float y_position = 0.0f;
  const bool metadata_valid = TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) &&
      TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height) && TIFFGetField(tif, TIFFTAG_XRESOLUTION, &x_resolution) &&
      TIFFGetField(tif, TIFFTAG_YRESOLUTION, &y_resolution);
  const bool placement_valid =
      TIFFGetField(tif, TIFFTAG_XPOSITION, &x_position) && TIFFGetField(tif, TIFFTAG_YPOSITION, &y_position);
  auto dimensions_status = validate_decoded_dimensions(width, height, maximum_dimension, "Hugin TIFF " + path.string());
  const tmsize_t scanline_size = dimensions_status.ok() ? TIFFScanlineSize(tif) : 0;
  bool pixels_valid = dimensions_status.ok() && scanline_size > 0 && scanline_size <= 256 * 1024 * 1024;
  if (pixels_valid) {
    std::vector<unsigned char> scanline(static_cast<size_t>(scanline_size));
    pixels_valid = TIFFReadScanline(tif, scanline.data(), 0, 0) >= 0;
    if (pixels_valid && height > 1) {
      uint16_t compression = COMPRESSION_NONE;
      uint32_t rows_per_strip = 0;
      TIFFGetFieldDefaulted(tif, TIFFTAG_COMPRESSION, &compression);
      TIFFGetFieldDefaulted(tif, TIFFTAG_ROWSPERSTRIP, &rows_per_strip);
      // Compressed scanlines cannot jump within the current strip. Decode the
      // last strip in order (continuing after row zero for a single-strip TIFF).
      uint32_t first_row = height - 1;
      if (compression != COMPRESSION_NONE && rows_per_strip > 0)
        first_row = std::max<uint32_t>(1, ((height - 1) / rows_per_strip) * rows_per_strip);
      for (uint32_t row = first_row; pixels_valid && row < height; ++row)
        pixels_valid = TIFFReadScanline(tif, scanline.data(), row, 0) >= 0;
    }
  }
  HM_RETURN_IF_ERROR(verify_opened_tiff(**opened, path));
  if (!dimensions_status.ok())
    return dimensions_status;
  if (!metadata_valid || !placement_valid || !pixels_valid || width == 0 || height == 0 ||
      width > std::numeric_limits<int>::max() || height > std::numeric_limits<int>::max() ||
      !std::isfinite(x_resolution) || !std::isfinite(y_resolution) || x_resolution <= 0.0f || y_resolution <= 0.0f ||
      !std::isfinite(x_position) || !std::isfinite(y_position)) {
    return absl::FailedPreconditionError("Hugin TIFF metadata or pixel data is invalid: " + path.string());
  }
  const float x = x_position * x_resolution;
  const float y = y_position * y_resolution;
  if (!std::isfinite(x) || !std::isfinite(y))
    return absl::FailedPreconditionError("Hugin TIFF placement overflows pixel coordinates: " + path.string());
  return TiffPlacement{x, y, static_cast<int>(width), static_cast<int>(height)};
}

absl::Status validate_remap_tiff_header(
    TIFF* tiff,
    const fs::path& path,
    const TiffPlacement& placement,
    const std::optional<size_t>& maximum_dimension) {
  uint32_t width = 0;
  uint32_t height = 0;
  uint16_t samples = 0;
  uint16_t bits = 0;
  uint16_t sample_format = SAMPLEFORMAT_UINT;
  uint16_t planar = PLANARCONFIG_CONTIG;
  uint16_t orientation = ORIENTATION_TOPLEFT;
  const bool metadata_valid =
      TIFFGetField(tiff, TIFFTAG_IMAGEWIDTH, &width) && TIFFGetField(tiff, TIFFTAG_IMAGELENGTH, &height);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_PLANARCONFIG, &planar);
  TIFFGetFieldDefaulted(tiff, TIFFTAG_ORIENTATION, &orientation);
  if (!metadata_valid || samples != 1 || bits != 16 || sample_format != SAMPLEFORMAT_UINT ||
      planar != PLANARCONFIG_CONTIG || orientation != ORIENTATION_TOPLEFT ||
      width != static_cast<uint32_t>(placement.width) || height != static_cast<uint32_t>(placement.height)) {
    return absl::FailedPreconditionError("Hugin remap TIFF header violates the CV_16U contract: " + path.string());
  }
  return validate_decoded_dimensions(width, height, maximum_dimension, "Hugin remap TIFF " + path.string());
}

absl::StatusOr<cv::Mat> decode_bounded_image(const fs::path& path, int flags, size_t maximum_bytes) {
  auto encoded = read_bounded_hugin_file(path, maximum_bytes);
  if (!encoded.ok())
    return encoded.status();
  cv::Mat decoded;
  try {
    const cv::Mat bytes(1, static_cast<int>(encoded->size()), CV_8UC1, encoded->data());
    decoded = cv::imdecode(bytes, flags);
  } catch (const cv::Exception& exception) {
    return absl::ResourceExhaustedError("Unable to safely decode bounded image: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate bounded image decoder state");
  }
  return decoded;
}

struct PngLayout {
  int width{0};
  int height{0};
  int offset_x{0};
  int offset_y{0};
  bool has_offset{false};
};

bool is_tiny_origin_crop_without_offset(const PngLayout& layout, int canvas_width, int canvas_height) {
  if (layout.has_offset || layout.offset_x != 0 || layout.offset_y != 0 || layout.width > canvas_width ||
      layout.height > canvas_height) {
    return false;
  }
  return canvas_width - layout.width <= 1 && canvas_height - layout.height <= 1;
}

uint32_t png_crc32(const unsigned char* type, const unsigned char* data, size_t size) {
  uint32_t crc = 0xffffffffU;
  auto update = [&](const unsigned char* bytes, size_t count) {
    for (size_t index = 0; index < count; ++index) {
      crc ^= bytes[index];
      for (int bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
    }
  };
  update(type, 4);
  update(data, size);
  return crc ^ 0xffffffffU;
}

absl::StatusOr<PngLayout> parse_png_layout(std::istream& input, const fs::path& path) {
  const std::array<unsigned char, 8> signature = {137, 80, 78, 71, 13, 10, 26, 10};
  std::array<unsigned char, 8> file_signature{};
  input.read(reinterpret_cast<char*>(file_signature.data()), static_cast<std::streamsize>(file_signature.size()));
  if (!input || file_signature != signature) {
    return absl::FailedPreconditionError("Invalid PNG header: " + path.string());
  }
  auto big_endian_u32 = [](const unsigned char* bytes) {
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
        (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
  };

  PngLayout layout;
  bool have_header = false;
  bool have_offset = false;
  bool have_image_data = false;
  bool have_end = false;
  bool first_chunk = true;
  while (input) {
    std::array<unsigned char, 8> chunk_header{};
    input.read(reinterpret_cast<char*>(chunk_header.data()), static_cast<std::streamsize>(chunk_header.size()));
    if (!input)
      break;
    const uint32_t length = big_endian_u32(chunk_header.data());
    const std::string type(reinterpret_cast<const char*>(chunk_header.data() + 4), 4);
    if (first_chunk && type != "IHDR")
      return absl::FailedPreconditionError("PNG IHDR is not the first chunk: " + path.string());
    first_chunk = false;
    std::optional<uint32_t> expected_crc;
    if (type == "IHDR") {
      if (have_header || length != 13)
        return absl::FailedPreconditionError("Invalid PNG IHDR chunk: " + path.string());
      std::array<unsigned char, 13> data{};
      input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
      if (!input)
        return absl::FailedPreconditionError("Truncated PNG IHDR chunk: " + path.string());
      const uint32_t width = big_endian_u32(data.data());
      const uint32_t height = big_endian_u32(data.data() + 4);
      if (width == 0 || height == 0 || width > std::numeric_limits<int>::max() ||
          height > std::numeric_limits<int>::max()) {
        return absl::FailedPreconditionError("Invalid PNG dimensions: " + path.string());
      }
      layout.width = static_cast<int>(width);
      layout.height = static_cast<int>(height);
      have_header = true;
      expected_crc = png_crc32(chunk_header.data() + 4, data.data(), data.size());
    } else if (type == "oFFs") {
      if (!have_header || have_offset || have_image_data || length != 9)
        return absl::FailedPreconditionError("Invalid PNG oFFs chunk: " + path.string());
      std::array<unsigned char, 9> data{};
      input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
      if (!input || data[8] != 0)
        return absl::FailedPreconditionError("PNG seam offset is not expressed in pixels: " + path.string());
      auto signed_coordinate = [&](const unsigned char* bytes) {
        const uint32_t value = big_endian_u32(bytes);
        return value <= static_cast<uint32_t>(std::numeric_limits<int32_t>::max())
            ? static_cast<int64_t>(value)
            : static_cast<int64_t>(value) - (int64_t{1} << 32);
      };
      layout.offset_x = static_cast<int>(signed_coordinate(data.data()));
      layout.offset_y = static_cast<int>(signed_coordinate(data.data() + 4));
      layout.has_offset = true;
      have_offset = true;
      expected_crc = png_crc32(chunk_header.data() + 4, data.data(), data.size());
    } else {
      input.seekg(static_cast<std::streamoff>(length), std::ios::cur);
      if (!input)
        return absl::FailedPreconditionError("Truncated PNG chunk: " + path.string());
    }
    std::array<unsigned char, 4> crc{};
    input.read(reinterpret_cast<char*>(crc.data()), static_cast<std::streamsize>(crc.size()));
    if (!input)
      return absl::FailedPreconditionError("Truncated PNG chunk CRC: " + path.string());
    if (expected_crc.has_value() && big_endian_u32(crc.data()) != *expected_crc)
      return absl::FailedPreconditionError("PNG " + type + " chunk has an invalid CRC: " + path.string());
    if (type == "IDAT")
      have_image_data = true;
    if (type == "IEND") {
      have_end = true;
      break;
    }
  }
  if (!have_header)
    return absl::FailedPreconditionError("PNG is missing its IHDR chunk: " + path.string());
  if (!have_end)
    return absl::FailedPreconditionError("PNG is missing its IEND chunk: " + path.string());
  return layout;
}

absl::StatusOr<PngLayout> read_png_layout(const fs::path& path) {
  PngLayout layout;
  const auto status = with_regular_file_stream(path, [&](std::istream& input, uint64_t size) {
    if (path.filename() != "left.png" && path.filename() != "right.png" && size > kMaximumParserPngBytes)
      return absl::FailedPreconditionError("Invalid or oversized Hugin file: " + path.string());
    auto result = parse_png_layout(input, path);
    if (!result.ok())
      return result.status();
    layout = *result;
    return absl::OkStatus();
  });
  if (absl::IsNotFound(status))
    return absl::FailedPreconditionError("Invalid PNG header: " + path.string());
  if (!status.ok())
    return status;
  return layout;
}

absl::StatusOr<std::pair<int, int>> read_png_dimensions(const fs::path& path) {
  auto layout = read_png_layout(path);
  if (!layout.ok())
    return layout.status();
  return std::make_pair(layout->width, layout->height);
}

bool is_empty_crop_remap(const fs::path& path) {
  auto image = open_bounded_tiff(path, kMaximumParserPlacementTiffBytes);
  char* description = nullptr;
  return image.ok() && TIFFGetField((*image)->tiff, TIFFTAG_IMAGEDESCRIPTION, &description) && description &&
      std::strcmp(description, kEmptyCropRemap) == 0;
}

std::atomic<uint64_t> seam_decodes{0};

// A seam names both cameras, unless one of them has no pixel in a content crop and the seam
// names the other. `seam` holds the labels of the seam at `path`, decoded or as rendered.
absl::Status validate_seam_labels(const cv::Mat& seam, const fs::path& path) {
  double minimum = 0.0;
  double maximum = 0.0;
  cv::minMaxLoc(seam, &minimum, &maximum);
  if (maximum <= minimum) {
    const auto directory = path.parent_path();
    const bool left_empty = is_empty_crop_remap(directory / "mapping_0000.tif");
    const bool right_empty = is_empty_crop_remap(directory / "mapping_0001.tif");
    if ((left_empty == right_empty) || minimum != (left_empty ? 255.0 : 0.0))
      return absl::FailedPreconditionError("PNG seam is uniform: " + path.string());
  }
  return absl::OkStatus();
}

absl::StatusOr<cv::Mat> decode_seam_image(const fs::path& path, const PngLayout& layout, bool allow_uniform = false) {
  seam_decodes.fetch_add(1, std::memory_order_relaxed);
  cv::Mat seam;
  HM_ASSIGN_OR_RETURN(seam, decode_bounded_image(path, cv::IMREAD_GRAYSCALE, kMaximumParserPngBytes));
  if (seam.empty() || seam.type() != CV_8UC1 || seam.cols != layout.width || seam.rows != layout.height)
    return absl::FailedPreconditionError("PNG seam is not a decodable 8-bit grayscale image: " + path.string());
  if (!allow_uniform)
    HM_RETURN_IF_ERROR(validate_seam_labels(seam, path));
  return seam;
}

absl::Status publish_normalized_seam(
    const fs::path& path,
    const cv::Mat& seam,
    int canvas_width,
    int canvas_height,
    const fs::path& source_mode_path = {},
    bool allow_uniform = false) {
  std::vector<unsigned char> encoded;
  if (!cv::imencode(".png", seam, encoded) || encoded.empty())
    return absl::InternalError("Unable to encode normalized seam: " + path.string());

  const fs::path parent = path.parent_path().empty() ? fs::path(".") : path.parent_path();
  std::string pattern = (parent / ("." + path.filename().string() + ".normalize-XXXXXX.png")).string();
  std::vector<char> writable_pattern(pattern.begin(), pattern.end());
  writable_pattern.push_back('\0');
  const int descriptor = ::mkstemps(writable_pattern.data(), 4);
  if (descriptor < 0)
    return absl::InternalError("Unable to create normalized seam temporary file: " + std::string(std::strerror(errno)));
  const fs::path temporary(writable_pattern.data());
  struct TemporaryCleanup {
    int descriptor;
    fs::path path;
    ~TemporaryCleanup() {
      if (descriptor >= 0)
        ::close(descriptor);
      if (!path.empty()) {
        std::error_code ignored;
        fs::remove(path, ignored);
      }
    }
  } cleanup{descriptor, temporary};

  struct stat source_metadata{};
  if (fresh_stitch_stat((source_mode_path.empty() ? path : source_mode_path).c_str(), &source_metadata) != 0)
    return absl::InternalError("Unable to read normalized seam source mode: " + std::string(std::strerror(errno)));
  if (!S_ISREG(source_metadata.st_mode))
    return absl::FailedPreconditionError("Normalized seam source is not a regular file: " + path.string());
  if (::fchmod(descriptor, source_metadata.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)) != 0)
    return absl::InternalError("Unable to preserve normalized seam mode: " + std::string(std::strerror(errno)));

  size_t written = 0;
  while (written < encoded.size()) {
    const ssize_t count = ::write(descriptor, encoded.data() + written, encoded.size() - written);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::InternalError(
          "Unable to write normalized seam temporary file: " + std::string(std::strerror(errno)));
    written += static_cast<size_t>(count);
  }
  if (::fsync(descriptor) != 0)
    return absl::InternalError("Unable to fsync normalized seam temporary file: " + std::string(std::strerror(errno)));
  if (::close(descriptor) != 0) {
    cleanup.descriptor = -1;
    return absl::InternalError("Unable to close normalized seam temporary file: " + std::string(std::strerror(errno)));
  }
  cleanup.descriptor = -1;

  auto temporary_layout = read_png_layout(temporary);
  if (!temporary_layout.ok())
    return temporary_layout.status();
  if (temporary_layout->offset_x != 0 || temporary_layout->offset_y != 0 || temporary_layout->width != canvas_width ||
      temporary_layout->height != canvas_height) {
    return absl::FailedPreconditionError("Encoded normalized seam has an invalid layout: " + temporary.string());
  }
  auto decoded = decode_seam_image(temporary, *temporary_layout, allow_uniform);
  if (!decoded.ok())
    return decoded.status();

  if (const char* interrupt = std::getenv("HM_TEST_SEAM_NORMALIZATION_FAIL_BEFORE_RENAME");
      interrupt != nullptr && std::strcmp(interrupt, "1") == 0) {
    return absl::InternalError("Injected seam normalization failure before atomic rename");
  }
  std::error_code error;
  fs::rename(temporary, path, error);
  if (error)
    return absl::InternalError("Unable to atomically publish normalized seam: " + error.message());
  cleanup.path.clear();
  return fsync_stitch_path(parent, true);
}

absl::Status normalize_enblend_mask(
    const fs::path& mask_path,
    const fs::path& seam_path,
    int canvas_width,
    int canvas_height,
    bool allow_uniform = false) {
  HM_RETURN_IF_ERROR(validate_decoded_dimensions(canvas_width, canvas_height, std::nullopt, "Enblend seam canvas"));
  auto placement = read_tiff_placement(mask_path, std::nullopt);
  if (!placement.ok())
    return placement.status();
  auto opened = open_bounded_tiff(mask_path, kMaximumParserPngBytes);
  if (!opened.ok())
    return opened.status();
  uint16_t samples = 0, bits = 0, photo = 0, orientation = 0, sample_format = 0;
  TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_PHOTOMETRIC, &photo);
  TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_ORIENTATION, &orientation);
  TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
  if (samples != 1 || bits != 8 || photo != PHOTOMETRIC_MINISBLACK || orientation != ORIENTATION_TOPLEFT ||
      sample_format != SAMPLEFORMAT_UINT)
    return absl::FailedPreconditionError("Enblend mask must be an unsigned 8-bit grayscale TIFF");
  const double x = std::round(placement->x), y = std::round(placement->y);
  // The runtime truncates the floating-point union of the mapping rectangles.
  // Nona's TIFF rationals can put an integer position just below that integer
  // (9801/150 inches at 150 dpi becomes 9800.9990234375 pixels). Enblend rounds
  // the position, so its mask can extend one pixel beyond the runtime canvas.
  // Clip only that right/bottom edge; never resize or shift the retained seam.
  if (x < 0 || y < 0 || std::abs(x - placement->x) > 0.0625 || std::abs(y - placement->y) > 0.0625 ||
      x >= canvas_width || y >= canvas_height || x + placement->width > canvas_width + 1 ||
      y + placement->height > canvas_height + 1)
    return absl::FailedPreconditionError(
        "Enblend TIFF mask crop lies outside its mapping canvas: crop=" + std::to_string(placement->width) + "x" +
        std::to_string(placement->height) + "+" + std::to_string(placement->x) + "+" + std::to_string(placement->y) +
        " canvas=" + std::to_string(canvas_width) + "x" + std::to_string(canvas_height));
  cv::Mat mask;
  HM_ASSIGN_OR_RETURN(mask, decode_bounded_image(mask_path, cv::IMREAD_UNCHANGED, kMaximumParserPngBytes));
  HM_RETURN_IF_ERROR(verify_opened_tiff(**opened, mask_path));
  if (mask.empty() || mask.type() != CV_8UC1 || mask.cols != placement->width || mask.rows != placement->height)
    return absl::FailedPreconditionError("Enblend TIFF mask pixels do not match its bounded header");
  try {
    const int left = static_cast<int>(x), top = static_cast<int>(y);
    const cv::Mat retained =
        mask(cv::Rect(0, 0, std::min(mask.cols, canvas_width - left), std::min(mask.rows, canvas_height - top)));
    cv::Mat normalized;
    cv::copyMakeBorder(
        retained,
        normalized,
        top,
        canvas_height - top - retained.rows,
        left,
        canvas_width - left - retained.cols,
        cv::BORDER_REPLICATE);
    return publish_normalized_seam(seam_path, normalized, canvas_width, canvas_height, mask_path, allow_uniform);
  } catch (const cv::Exception& exception) {
    return absl::ResourceExhaustedError("Unable to normalize enblend TIFF mask: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate normalized enblend TIFF mask");
  }
}

absl::Status validate_and_normalize_seam(const fs::path& path, int canvas_width, int canvas_height) {
  if (canvas_width <= 0 || canvas_height <= 0)
    return absl::InvalidArgumentError("Seam canvas dimensions must be positive");
  auto layout = read_png_layout(path);
  if (!layout.ok())
    return layout.status();
  const int64_t right = static_cast<int64_t>(layout->offset_x) + layout->width;
  const int64_t bottom = static_cast<int64_t>(layout->offset_y) + layout->height;
  if (layout->offset_x < 0 || layout->offset_y < 0 || right > canvas_width || bottom > canvas_height) {
    return absl::FailedPreconditionError(
        "PNG seam crop lies outside its mapping canvas: " + path.string() + " crop=" + std::to_string(layout->width) +
        "x" + std::to_string(layout->height) + "+" + std::to_string(layout->offset_x) + "+" +
        std::to_string(layout->offset_y) + " canvas=" + std::to_string(canvas_width) + "x" +
        std::to_string(canvas_height));
  }
  if (!layout->has_offset && layout->offset_x == 0 && layout->offset_y == 0 &&
      (layout->width != canvas_width || layout->height != canvas_height)) {
    if (!is_tiny_origin_crop_without_offset(*layout, canvas_width, canvas_height)) {
      return absl::FailedPreconditionError(
          "PNG seam has full-canvas origin but does not match its mapping canvas: " + path.string() +
          " size=" + std::to_string(layout->width) + "x" + std::to_string(layout->height) +
          " canvas=" + std::to_string(canvas_width) + "x" + std::to_string(canvas_height));
    }
  }

  auto seam = decode_seam_image(path, *layout);
  if (!seam.ok())
    return seam.status();

  if (layout->offset_x != 0 || layout->offset_y != 0 || seam->cols != canvas_width || seam->rows != canvas_height) {
    cv::Mat normalized;
    try {
      cv::copyMakeBorder(
          *seam,
          normalized,
          layout->offset_y,
          canvas_height - static_cast<int>(bottom),
          layout->offset_x,
          canvas_width - static_cast<int>(right),
          cv::BORDER_REPLICATE);
      return publish_normalized_seam(path, normalized, canvas_width, canvas_height);
    } catch (const cv::Exception& exception) {
      return absl::ResourceExhaustedError("Unable to normalize seam: " + std::string(exception.what()));
    } catch (const std::bad_alloc&) {
      return absl::ResourceExhaustedError("Unable to allocate normalized seam");
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<PngLayout> validated_seam_layout(
    const fs::path& path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height) {
  if (native_canvas_width <= 0 || native_canvas_height <= 0 || effective_canvas_width <= 0 ||
      effective_canvas_height <= 0) {
    return absl::InvalidArgumentError("Seam canvas dimensions must be positive");
  }
  auto layout = read_png_layout(path);
  if (!layout.ok())
    return layout.status();
  const int64_t right = static_cast<int64_t>(layout->offset_x) + layout->width;
  const int64_t bottom = static_cast<int64_t>(layout->offset_y) + layout->height;
  const bool matches_native_canvas = layout->offset_x == 0 && layout->offset_y == 0 &&
      layout->width == native_canvas_width && layout->height == native_canvas_height;
  const bool matches_effective_canvas = layout->offset_x == 0 && layout->offset_y == 0 &&
      layout->width == effective_canvas_width && layout->height == effective_canvas_height;
  if (matches_native_canvas || matches_effective_canvas)
    return *layout;
  if (!layout->has_offset && layout->offset_x == 0 && layout->offset_y == 0) {
    return absl::FailedPreconditionError(
        "PNG seam has full-canvas origin but matches neither the native nor capped mapping canvas: " + path.string() +
        " size=" + std::to_string(layout->width) + "x" + std::to_string(layout->height) +
        " native-canvas=" + std::to_string(native_canvas_width) + "x" + std::to_string(native_canvas_height) +
        " capped-canvas=" + std::to_string(effective_canvas_width) + "x" + std::to_string(effective_canvas_height));
  }
  if (layout->offset_x < 0 || layout->offset_y < 0 || right > native_canvas_width || bottom > native_canvas_height) {
    return absl::FailedPreconditionError(
        "PNG seam crop lies outside its mapping canvas: " + path.string() + " crop=" + std::to_string(layout->width) +
        "x" + std::to_string(layout->height) + "+" + std::to_string(layout->offset_x) + "+" +
        std::to_string(layout->offset_y) + " canvas=" + std::to_string(native_canvas_width) + "x" +
        std::to_string(native_canvas_height));
  }
  return *layout;
}

absl::Status validate_seam_for_configured_artifacts(
    const fs::path& path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height) {
  auto layout = validated_seam_layout(
      path, native_canvas_width, native_canvas_height, effective_canvas_width, effective_canvas_height);
  if (!layout.ok())
    return layout.status();
  auto seam = decode_seam_image(path, *layout);
  return seam.ok() ? absl::OkStatus() : seam.status();
}

absl::Status validate_and_normalize_seam(
    const fs::path& path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height,
    double scale) {
  if (native_canvas_width <= 0 || native_canvas_height <= 0 || effective_canvas_width <= 0 ||
      effective_canvas_height <= 0) {
    return absl::InvalidArgumentError("Seam canvas dimensions must be positive");
  }
  if (!std::isfinite(scale) || scale <= 0.0) {
    return absl::InvalidArgumentError("Seam scale must be positive and finite");
  }
  if (native_canvas_width == effective_canvas_width && native_canvas_height == effective_canvas_height) {
    return validate_and_normalize_seam(path, native_canvas_width, native_canvas_height);
  }

  auto layout = read_png_layout(path);
  if (!layout.ok())
    return layout.status();
  const int64_t right = static_cast<int64_t>(layout->offset_x) + layout->width;
  const int64_t bottom = static_cast<int64_t>(layout->offset_y) + layout->height;
  const bool matches_native_canvas = layout->offset_x == 0 && layout->offset_y == 0 &&
      layout->width == native_canvas_width && layout->height == native_canvas_height;
  const bool matches_effective_canvas = layout->offset_x == 0 && layout->offset_y == 0 &&
      layout->width == effective_canvas_width && layout->height == effective_canvas_height;
  if (matches_effective_canvas) {
    auto seam = decode_seam_image(path, *layout);
    return seam.ok() ? absl::OkStatus() : seam.status();
  }
  if (!layout->has_offset && !matches_native_canvas &&
      !is_tiny_origin_crop_without_offset(*layout, native_canvas_width, native_canvas_height)) {
    return absl::FailedPreconditionError(
        "PNG seam has full-canvas origin but matches neither the native nor capped mapping canvas: " + path.string() +
        " size=" + std::to_string(layout->width) + "x" + std::to_string(layout->height) +
        " native-canvas=" + std::to_string(native_canvas_width) + "x" + std::to_string(native_canvas_height) +
        " capped-canvas=" + std::to_string(effective_canvas_width) + "x" + std::to_string(effective_canvas_height));
  }

  if (layout->offset_x < 0 || layout->offset_y < 0 || right > native_canvas_width || bottom > native_canvas_height) {
    return absl::FailedPreconditionError(
        "PNG seam crop lies outside its mapping canvas: " + path.string() + " crop=" + std::to_string(layout->width) +
        "x" + std::to_string(layout->height) + "+" + std::to_string(layout->offset_x) + "+" +
        std::to_string(layout->offset_y) + " canvas=" + std::to_string(native_canvas_width) + "x" +
        std::to_string(native_canvas_height));
  }

  auto seam = decode_seam_image(path, *layout);
  if (!seam.ok())
    return seam.status();

  const int scaled_left =
      std::clamp(static_cast<int>(std::floor(layout->offset_x * scale)), 0, effective_canvas_width - 1);
  const int scaled_top =
      std::clamp(static_cast<int>(std::floor(layout->offset_y * scale)), 0, effective_canvas_height - 1);
  const int scaled_right = std::clamp(
      static_cast<int>(std::ceil(static_cast<double>(right) * scale)), scaled_left + 1, effective_canvas_width);
  const int scaled_bottom = std::clamp(
      static_cast<int>(std::ceil(static_cast<double>(bottom) * scale)), scaled_top + 1, effective_canvas_height);

  cv::Mat scaled_crop;
  cv::Mat normalized;
  try {
    cv::resize(
        *seam,
        scaled_crop,
        cv::Size(scaled_right - scaled_left, scaled_bottom - scaled_top),
        0.0,
        0.0,
        cv::INTER_NEAREST);
    cv::copyMakeBorder(
        scaled_crop,
        normalized,
        scaled_top,
        effective_canvas_height - scaled_bottom,
        scaled_left,
        effective_canvas_width - scaled_right,
        cv::BORDER_REPLICATE);
    return publish_normalized_seam(path, normalized, effective_canvas_width, effective_canvas_height);
  } catch (const cv::Exception& exception) {
    return absl::ResourceExhaustedError("Unable to normalize seam: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate normalized seam");
  }
}

// What a pass over one camera's coordinate pairs counts.
struct RemapCoverage {
  size_t valid_count{0};
  uint16_t minimum_x{std::numeric_limits<uint16_t>::max()};
  uint16_t minimum_y{std::numeric_limits<uint16_t>::max()};
  uint16_t maximum_x{0};
  uint16_t maximum_y{0};

  void Add(const RemapCoverage& other) {
    valid_count += other.valid_count;
    minimum_x = std::min(minimum_x, other.minimum_x);
    minimum_y = std::min(minimum_y, other.minimum_y);
    maximum_x = std::max(maximum_x, other.maximum_x);
    maximum_y = std::max(maximum_y, other.maximum_y);
  }
};

// One row of a camera's coordinate pairs, decoded from the staged files or as rendered: a pair
// is mapped or unmapped as a whole, and a mapped pair addresses a pixel of the source image.
absl::Status scan_remap_row(
    const uint16_t* x_values,
    const uint16_t* y_values,
    int width,
    const std::pair<int, int>& source_size,
    RemapCoverage* coverage) {
  constexpr uint16_t unmapped = std::numeric_limits<uint16_t>::max();
  for (int column = 0; column < width; ++column) {
    const bool x_unmapped = x_values[column] == unmapped;
    const bool y_unmapped = y_values[column] == unmapped;
    if (x_unmapped != y_unmapped) {
      return absl::FailedPreconditionError("Hugin remap has inconsistent unmapped coordinates");
    }
    if (x_unmapped)
      continue;
    if (x_values[column] >= source_size.first || y_values[column] >= source_size.second) {
      return absl::FailedPreconditionError("Hugin remap coordinate lies outside its source image");
    }
    ++coverage->valid_count;
    coverage->minimum_x = std::min(coverage->minimum_x, x_values[column]);
    coverage->maximum_x = std::max(coverage->maximum_x, x_values[column]);
    coverage->minimum_y = std::min(coverage->minimum_y, y_values[column]);
    coverage->maximum_y = std::max(coverage->maximum_y, y_values[column]);
  }
  return absl::OkStatus();
}

constexpr int kMaximumRowBands = 16;

// Runs body(band, first, end) over the rows [0, rows) cut into bands in row order, each band on
// a thread of its own, and returns how many bands there were: kMaximumRowBands at most.
int for_row_bands(int rows, const std::function<void(int band, int first, int end)>& body) {
  const int count = std::clamp(
      std::min(static_cast<int>(std::thread::hardware_concurrency()), (rows + 63) / 64), 1, kMaximumRowBands);
  std::vector<std::thread> threads;
  const auto run = [&](int band) {
    body(
        band,
        static_cast<int>(static_cast<int64_t>(rows) * band / count),
        static_cast<int>(static_cast<int64_t>(rows) * (band + 1) / count));
  };
  int started = 1;
  try {
    for (; started < count; ++started)
      threads.emplace_back(run, started);
  } catch (const std::system_error&) {
    // The bands without a thread run here.
  }
  run(0);
  for (std::thread& thread : threads)
    thread.join();
  for (int band = started; band < count; ++band)
    run(band);
  return count;
}

// scan_remap_row over a rendered camera's maps. The first row that breaks a rule decides the
// status, as it does when the rows are decoded one after the other.
absl::Status scan_rendered_remaps(
    const PanoramaCameraMap& map,
    const std::pair<int, int>& source_size,
    const std::function<bool()>& cancelled,
    RemapCoverage* coverage) {
  struct Band {
    RemapCoverage coverage;
    absl::Status status;
    bool cancelled{false};
  };
  std::array<Band, kMaximumRowBands> bands;
  const int count = for_row_bands(map.x.rows, [&](int band, int first, int end) {
    Band& result = bands[static_cast<size_t>(band)];
    for (int row = first; row < end && result.status.ok(); ++row) {
      if ((row - first) % 256 == 0 && cancelled && cancelled()) {
        result.cancelled = true;
        return;
      }
      result.status =
          scan_remap_row(map.x.ptr<uint16_t>(row), map.y.ptr<uint16_t>(row), map.x.cols, source_size, &result.coverage);
    }
  });
  for (int band = 0; band < count; ++band) {
    if (bands[static_cast<size_t>(band)].cancelled)
      return absl::CancelledError("Hugin calibration cancelled before publication");
    HM_RETURN_IF_ERROR(bands[static_cast<size_t>(band)].status);
    coverage->Add(bands[static_cast<size_t>(band)].coverage);
  }
  return absl::OkStatus();
}

// Checks one camera's coordinate maps. The headers of the two staged files are always read. The
// pairs are read from `rendered` when the maps are a render's own images, and decoded from the
// files otherwise; with both, every decoded row also has to equal the rendered one.
absl::Status validate_remaps(
    const fs::path& directory,
    int index,
    const TiffPlacement& placement,
    const std::pair<int, int>& source_size,
    const std::optional<size_t>& maximum_dimension,
    bool content_crop,
    const PanoramaCameraMap* rendered = nullptr,
    bool decode_files = true,
    const std::function<bool()>& cancelled = {}) {
  const std::string prefix = "mapping_" + std::string(index == 0 ? "0000" : "0001");
  const fs::path x_path = directory / (prefix + "_x.tif");
  const fs::path y_path = directory / (prefix + "_y.tif");
  auto x = open_bounded_tiff(x_path, kMaximumParserRemapTiffBytes);
  if (!x.ok())
    return x.status();
  auto y = open_bounded_tiff(y_path, kMaximumParserRemapTiffBytes);
  if (!y.ok())
    return y.status();
  auto status = validate_remap_tiff_header((*x)->tiff, x_path, placement, maximum_dimension);
  if (!status.ok())
    return status;
  status = validate_remap_tiff_header((*y)->tiff, y_path, placement, maximum_dimension);
  if (!status.ok())
    return status;
  const tmsize_t expected_scanline_size = static_cast<tmsize_t>(placement.width) * sizeof(uint16_t);
  if (TIFFScanlineSize((*x)->tiff) != expected_scanline_size ||
      TIFFScanlineSize((*y)->tiff) != expected_scanline_size) {
    return absl::FailedPreconditionError(
        "Hugin remap TIFF scanline layout violates the CV_16U contract for camera " + std::to_string(index));
  }
  RemapCoverage coverage;
  if (rendered != nullptr)
    HM_RETURN_IF_ERROR(scan_rendered_remaps(*rendered, source_size, cancelled, &coverage));
  if (decode_files) {
    std::vector<uint16_t> x_values;
    std::vector<uint16_t> y_values;
    try {
      x_values.resize(static_cast<size_t>(placement.width));
      y_values.resize(static_cast<size_t>(placement.width));
    } catch (const std::bad_alloc&) {
      return absl::ResourceExhaustedError("Unable to allocate bounded Hugin remap scanlines");
    }
    RemapCoverage decoded;
    for (int row = 0; row < placement.height; ++row) {
      if (TIFFReadScanline((*x)->tiff, x_values.data(), static_cast<uint32_t>(row), 0) < 0 ||
          TIFFReadScanline((*y)->tiff, y_values.data(), static_cast<uint32_t>(row), 0) < 0) {
        return absl::FailedPreconditionError("Unable to decode bounded Hugin remap scanline");
      }
      HM_RETURN_IF_ERROR(scan_remap_row(x_values.data(), y_values.data(), placement.width, source_size, &decoded));
      if (rendered != nullptr &&
          (std::memcmp(x_values.data(), rendered->x.ptr(row), static_cast<size_t>(expected_scanline_size)) != 0 ||
           std::memcmp(y_values.data(), rendered->y.ptr(row), static_cast<size_t>(expected_scanline_size)) != 0)) {
        return absl::DataLossError(
            "The staged coordinate maps of camera " + std::to_string(index) + " do not decode to the rendered maps");
      }
    }
    if (rendered == nullptr)
      coverage = decoded;
  }
  HM_RETURN_IF_ERROR(verify_opened_tiff(**x, x_path));
  HM_RETURN_IF_ERROR(verify_opened_tiff(**y, y_path));
  if (coverage.valid_count == 0 && is_empty_crop_remap(directory / (prefix + ".tif")))
    return absl::OkStatus();
  // A crop can retain only the camera's edge. All pairs still have to be
  // mapped consistently and within the source, even for a narrow strip.
  if (content_crop && coverage.valid_count > 0 &&
      (coverage.maximum_x > coverage.minimum_x || coverage.maximum_y > coverage.minimum_y || coverage.valid_count == 1))
    return absl::OkStatus();
  const size_t pixel_count = static_cast<size_t>(placement.width) * static_cast<size_t>(placement.height);
  const size_t minimum_valid = std::max<size_t>(16, pixel_count / 1000);
  const uint16_t minimum_x_span = static_cast<uint16_t>(std::min(16, std::max(0, source_size.first - 1)));
  const uint16_t minimum_y_span = static_cast<uint16_t>(std::min(16, std::max(0, source_size.second - 1)));
  if (coverage.valid_count < minimum_valid || coverage.maximum_x - coverage.minimum_x < minimum_x_span ||
      coverage.maximum_y - coverage.minimum_y < minimum_y_span) {
    return absl::FailedPreconditionError(
        "Hugin remap coordinate coverage is empty or geometrically degenerate for camera " + std::to_string(index));
  }
  return absl::OkStatus();
}

absl::StatusOr<std::pair<int, int>> normalize_and_measure(TiffPlacement* first, TiffPlacement* second) {
  const float minimum_x = std::min(first->x, second->x);
  const float minimum_y = std::min(first->y, second->y);
  first->x -= minimum_x;
  second->x -= minimum_x;
  first->y -= minimum_y;
  second->y -= minimum_y;
  const float width = std::max(first->x + first->width, second->x + second->width);
  const float height = std::max(first->y + first->height, second->y + second->height);
  if (!std::isfinite(width) || !std::isfinite(height) || width < 1.0 || height < 1.0) {
    return absl::FailedPreconditionError("Hugin mapping TIFFs produce an invalid canvas");
  }
  if (static_cast<long double>(width) > std::numeric_limits<int>::max() ||
      static_cast<long double>(height) > std::numeric_limits<int>::max()) {
    return absl::ResourceExhaustedError("Hugin mapping TIFF canvas exceeds integer dimension limits");
  }
  return std::make_pair(static_cast<int>(width), static_cast<int>(height));
}

cv::Mat hard_seam_image(const TiffPlacement& first, const TiffPlacement& second, int canvas_width, int canvas_height) {
  const int x0 = static_cast<int>(first.x);
  const int y0 = static_cast<int>(first.y);
  const int x1 = static_cast<int>(second.x);
  const int y1 = static_cast<int>(second.y);
  const int x0_end = x0 + first.width;
  const int x1_end = x1 + second.width;
  const int overlap_start = std::max(x0, x1);
  const int overlap_end = std::min(x0_end, x1_end);
  int seam_x = canvas_width / 2;
  if (overlap_end > overlap_start)
    seam_x = overlap_start + (overlap_end - overlap_start) / 2;
  else if (x1 > x0)
    seam_x = x1;
  seam_x = std::clamp(seam_x, 0, canvas_width);
  cv::Mat seam(canvas_height, canvas_width, CV_8U, cv::Scalar(0));
  if (seam_x < canvas_width)
    seam.colRange(seam_x, canvas_width).setTo(255);
  const int y0_end = y0 + first.height;
  const int y1_end = y1 + second.height;
  for (int y = 0; y < canvas_height; ++y) {
    const bool in0 = y >= y0 && y < y0_end;
    const bool in1 = y >= y1 && y < y1_end;
    if (in0 && !in1) {
      std::fill(
          seam.ptr<uint8_t>(y) + std::clamp(x0, 0, canvas_width),
          seam.ptr<uint8_t>(y) + std::clamp(x0_end, 0, canvas_width),
          static_cast<uint8_t>(0));
    } else if (in1 && !in0) {
      std::fill(
          seam.ptr<uint8_t>(y) + std::clamp(x1, 0, canvas_width),
          seam.ptr<uint8_t>(y) + std::clamp(x1_end, 0, canvas_width),
          static_cast<uint8_t>(255));
    }
  }
  return seam;
}

absl::Status create_hard_seam(
    const fs::path& path,
    const TiffPlacement& first,
    const TiffPlacement& second,
    int canvas_width,
    int canvas_height) {
  if (!cv::imwrite(path.string(), hard_seam_image(first, second, canvas_width, canvas_height)))
    return absl::InternalError("Unable to write validated fallback Hugin seam: " + path.string());
  return absl::OkStatus();
}

absl::StatusOr<std::pair<int, int>> measure_staged_remap_canvas(
    const fs::path& directory,
    const std::optional<size_t>& maximum_dimension) {
  auto first_result = read_tiff_placement(directory / "mapping_0000.tif", maximum_dimension);
  auto second_result = read_tiff_placement(directory / "mapping_0001.tif", maximum_dimension);
  if (!first_result.ok())
    return first_result.status();
  if (!second_result.ok())
    return second_result.status();
  TiffPlacement first = *first_result;
  TiffPlacement second = *second_result;
  return normalize_and_measure(&first, &second);
}

absl::Status write_crop_seam(const fs::path& path, bool keep_enblend_weights, const std::function<bool()>& cancelled);

// HM_STITCH_VALIDATE_STAGED_FILES=1 in the environment: a staged in-process render is checked by
// decoding its files as well, as every staged generation was before the renderer handed over its
// images, and the decoded files have to equal those images. A diagnostic switch: 0 or 1, and any
// other value is an error (HuginProject::DiagnosticSwitch).
absl::StatusOr<bool> staged_file_validation_requested() {
  return HuginProject::DiagnosticSwitch("HM_STITCH_VALIDATE_STAGED_FILES", false);
}

// Whether `rendered` is what the staged mapping files describe: the two rectangles on the canvas
// those files' placement tags give, and maps of that size.
bool rendered_matches_staged(
    const PanoramaRendered& rendered,
    const TiffPlacement& first,
    const TiffPlacement& second,
    const std::pair<int, int>& canvas) {
  const std::array<const TiffPlacement*, 2> placements{&first, &second};
  for (size_t camera = 0; camera < 2; ++camera) {
    const PanoramaCameraMap& map = rendered.maps.cameras[camera];
    const TiffPlacement& placement = *placements[camera];
    if (map.x.type() != CV_16UC1 || map.y.type() != CV_16UC1 || map.x.size() != map.rectangle.size() ||
        map.y.size() != map.rectangle.size() || map.rectangle.width != placement.width ||
        map.rectangle.height != placement.height ||
        static_cast<float>(map.rectangle.x - rendered.maps.canvas.x) != placement.x ||
        static_cast<float>(map.rectangle.y - rendered.maps.canvas.y) != placement.y)
      return false;
  }
  return rendered.maps.canvas.width == canvas.first && rendered.maps.canvas.height == canvas.second;
}

// Validates a staged generation before it is published. `rendered`, when it holds the images an
// in-process render encoded the staged maps and seam from, is what the coordinate pairs and the
// seam labels are read from. The files are then checked by their headers and tags, and each
// placement file by its first row and last strip as well: no strip of a coordinate map is
// decoded, unless HM_STITCH_VALIDATE_STAGED_FILES asks for the files' decode too. Every rule
// and status is the one the decoded files get. `rendered` is reset when the staged files turn
// out not to be those images' files. Images that do not describe the staged placement are
// dropped before the maps are checked, and such a generation is validated from its files. A
// staged seam that does not fill the canvas is validated from its file and the images are
// dropped then, after the coordinate pairs were checked on them; a render's own seam always
// fills its canvas.
absl::Status validate_staged_artifacts(
    const fs::path& directory,
    const std::optional<size_t>& maximum_dimension,
    const std::optional<size_t>& max_output_width,
    bool content_crop,
    const std::function<bool()>& cancelled = {},
    std::optional<PanoramaRendered>* rendered = nullptr) {
  for (const std::string& artifact : required_stitch_artifact_names()) {
    auto status = validate_nonempty_file(directory / artifact);
    if (!status.ok())
      return status;
  }
  auto project = read_file(directory / "autooptimiser_out.pto");
  if (!project.ok())
    return project.status();
  auto project_canvas = HuginProject::ParseCanvasSize(*project);
  auto projection = HuginProject::ParseProjection(*project);
  if (!project_canvas.ok() || !projection.ok())
    return absl::FailedPreconditionError("Hugin optimized project has an invalid canvas or projection");

  auto first_result = read_tiff_placement(directory / "mapping_0000.tif", maximum_dimension);
  auto second_result = read_tiff_placement(directory / "mapping_0001.tif", maximum_dimension);
  if (!first_result.ok())
    return first_result.status();
  if (!second_result.ok())
    return second_result.status();
  TiffPlacement first = *first_result;
  TiffPlacement second = *second_result;
  auto canvas = normalize_and_measure(&first, &second);
  if (!canvas.ok())
    return canvas.status();
  auto status = validate_decoded_dimensions(
      static_cast<uint64_t>(canvas->first),
      static_cast<uint64_t>(canvas->second),
      maximum_dimension,
      "Decoded Hugin remap canvas");
  if (!status.ok())
    return status;
  if (max_output_width.has_value() && *max_output_width > 0 && static_cast<size_t>(canvas->first) > *max_output_width) {
    return absl::ResourceExhaustedError("Decoded Hugin remap canvas exceeds the configured maximum output width");
  }
  auto first_source_size = read_png_dimensions(directory / "left.png");
  auto second_source_size = read_png_dimensions(directory / "right.png");
  if (!first_source_size.ok())
    return first_source_size.status();
  if (!second_source_size.ok())
    return second_source_size.status();
  if (rendered != nullptr && rendered->has_value() && !rendered_matches_staged(**rendered, first, second, *canvas))
    rendered->reset();
  const PanoramaRendered* const images = rendered != nullptr && rendered->has_value() ? &**rendered : nullptr;
  // Without the images the files are all there is to read. With them, the switch asks for both.
  bool decode_files = images == nullptr;
  if (!decode_files)
    HM_ASSIGN_OR_RETURN(decode_files, staged_file_validation_requested());
  status = validate_remaps(
      directory,
      0,
      first,
      *first_source_size,
      maximum_dimension,
      content_crop,
      images != nullptr ? &images->maps.cameras[0] : nullptr,
      decode_files,
      cancelled);
  if (!status.ok())
    return status;
  status = validate_remaps(
      directory,
      1,
      second,
      *second_source_size,
      maximum_dimension,
      content_crop,
      images != nullptr ? &images->maps.cameras[1] : nullptr,
      decode_files,
      cancelled);
  if (!status.ok())
    return status;
  // Nona emits cropped remaps, so their decoded ControlMasks canvas is not
  // expected to equal the uncropped PTO panorama canvas. Both contracts must
  // independently be finite and bounded.
  const fs::path seam_path = directory / "seam_file.png";
  // A rendered seam fills the canvas, so there is nothing to normalize and its labels are the
  // images'. Any other staged seam is not the rendered one.
  bool rendered_seam = false;
  if (images != nullptr) {
    const auto layout = read_png_layout(seam_path);
    rendered_seam = layout.ok() && !layout->has_offset && layout->offset_x == 0 && layout->offset_y == 0 &&
        layout->width == canvas->first && layout->height == canvas->second && images->labels.type() == CV_8UC1 &&
        images->labels.cols == canvas->first && images->labels.rows == canvas->second;
    if (!rendered_seam)
      rendered->reset();
  }
  if (rendered_seam) {
    status = validate_seam_labels(images->labels, seam_path);
    if (status.ok() && decode_files) {
      status = validate_and_normalize_seam(seam_path, canvas->first, canvas->second);
      if (status.ok()) {
        cv::Mat decoded;
        HM_ASSIGN_OR_RETURN(decoded, decode_bounded_image(seam_path, cv::IMREAD_GRAYSCALE, kMaximumParserPngBytes));
        if (decoded.type() != CV_8UC1 || decoded.size() != images->labels.size() ||
            cv::norm(decoded, images->labels, cv::NORM_INF) != 0)
          return absl::DataLossError("The staged seam does not decode to the rendered labels");
      }
    }
  } else {
    status = validate_and_normalize_seam(seam_path, canvas->first, canvas->second);
  }
  if (!status.ok()) {
    // Whatever replaces the seam below is not the rendered one.
    if (rendered != nullptr)
      rendered->reset();
    if (!absl::IsFailedPrecondition(status))
      return status;
    if (!hard_seam_fallback_enabled()) {
      return absl::FailedPreconditionError(
          "enblend did not produce a usable seam_file.png; refusing to generate a hard-seam fallback: " +
          status.ToString() +
          ". Fix enblend seam generation or set HM_ALLOW_HARD_SEAM_FALLBACK=1 to explicitly allow the fallback");
    }
    try {
      status = content_crop ? write_crop_seam(seam_path, false, cancelled)
                            : create_hard_seam(seam_path, first, second, canvas->first, canvas->second);
    } catch (const cv::Exception& exception) {
      return absl::ResourceExhaustedError("Unable to safely generate Hugin seam: " + std::string(exception.what()));
    } catch (const std::bad_alloc&) {
      return absl::ResourceExhaustedError("Unable to allocate generated Hugin seam");
    }
    if (!status.ok())
      return status;
    status = validate_and_normalize_seam(seam_path, canvas->first, canvas->second);
    if (!status.ok())
      return status;
  }
  return fsync_stitch_path(seam_path);
}

absl::StatusOr<fs::path> make_staging_directory(const fs::path& game_dir) {
  auto pending =
      mark_transaction_recovery_pending(hm::game_storage::StateDirectory(game_dir), TransactionJournalKind::kStitch);
  if (!pending.ok())
    return pending;
  std::string pattern = (hm::game_storage::StateDirectory(game_dir) / "hstream-stitch-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  char* created = ::mkdtemp(writable.data());
  if (created == nullptr) {
    return absl::InternalError(
        "Unable to create stitch staging directory under " + game_dir.string() + ": " + std::strerror(errno));
  }
  if (::chmod(created, 0700) != 0) {
    std::error_code ignored;
    fs::remove(created, ignored);
    return absl::InternalError("Unable to make stitch staging directory private");
  }
  auto marker_status = write_owned_directory_marker(created, "journal_version", "2\n");
  if (!marker_status.ok()) {
    std::error_code ignored;
    fs::remove(created, ignored);
    return marker_status;
  }
  return fs::path(created);
}

void remove_mapping_outputs(const fs::path& directory) {
  std::error_code error;
  for (const auto& entry : fs::directory_iterator(directory, error)) {
    const std::string name = entry.path().filename().string();
    if (name.rfind("mapping_", 0) == 0 && (entry.path().extension() == ".tif" || entry.path().extension() == ".tiff")) {
      fs::remove(entry.path(), error);
      error.clear();
    }
  }
}

absl::Status run_autooptimiser(
    const std::string& autooptimiser,
    const fs::path& directory,
    const HuginProject::Options& options,
    bool* collapsed) {
  *collapsed = false;
  const auto& cameras = options.ordered_input_cameras;
  const auto& input_lens = options.input_lens;
  // Explicit optics still need an initial relative camera pose. Starting the
  // full lens fit with both cameras facing forward lets it shrink the FOV
  // instead of aligning the views. Hugin -p first aligns poses pairwise, then
  // fits the PTO's explicit variables; unlike -a it preserves each camera's
  // Fixed/Refine/Auto policy and independent lens parameters.
  std::vector<std::string> command = {
      autooptimiser, !cameras && input_lens.optimization == "auto" ? "-a" : "-p", "-l", "-s", "-q"};
  command.insert(command.end(), {"-o", "autooptimiser_out.pto", "hm_project.pto"});
  std::string output;
  auto status = run_checked(command, directory, &output, options.is_cancelled);
  if (!status.ok())
    return status;
  static const std::regex rms_pattern(R"(([0-9]+(?:[.][0-9]+)?(?:[eE][+-]?[0-9]+)?)[[:space:]]+units)");
  double rms = std::numeric_limits<double>::quiet_NaN();
  for (std::sregex_iterator match(output.begin(), output.end(), rms_pattern), end; match != end; ++match)
    rms = std::stod((*match)[1].str());
  if (!std::isfinite(rms))
    return absl::FailedPreconditionError("Unable to parse Hugin control-point optimization RMS");
  if (rms > kMaximumOptimizationRmsPixels) {
    std::string message = "Hugin control-point optimization RMS is too large: " + std::to_string(rms) + " pixels";
    const auto& filtering = options.control_point_filtering;
    if (options.manual_control_point_fingerprint.empty() &&
        (!filtering.epipolar_ransac || !filtering.homography_consistency)) {
      message += ". Try enabling ";
      if (!filtering.epipolar_ransac)
        message += "Epipolar RANSAC";
      if (!filtering.epipolar_ransac && !filtering.homography_consistency)
        message += " and ";
      if (!filtering.homography_consistency)
        message += "Homography consistency check";
      message += " under Advanced geometric filtering, then retry calibration with those settings";
    }
    return absl::FailedPreconditionError(message);
  }
  // A collapsed lens can still have an acceptable control-point RMS. Reject
  // it before accepting alignment so the ordinary per-pair fallback can run,
  // rather than asking Nona to render a degenerate panorama. Allow a generous
  // fourfold FOV adjustment relative to the selected camera profile.
  std::string optimized;
  HM_ASSIGN_OR_RETURN(optimized, read_file(directory / "autooptimiser_out.pto"));
  std::istringstream lines(optimized);
  std::string line;
  std::vector<double> camera_fovs;
  while (std::getline(lines, line)) {
    if (line.rfind("i ", 0) != 0)
      continue;
    double fov = std::numeric_limits<double>::quiet_NaN();
    std::istringstream tokens(line);
    std::string token;
    while (tokens >> token) {
      if (token.size() < 2 || token[0] != 'v')
        continue;
      try {
        size_t parsed = 0;
        if (token[1] == '=') {
          const size_t linked = std::stoull(token.substr(2), &parsed);
          if (parsed == token.size() - 2 && linked < camera_fovs.size())
            fov = camera_fovs[linked];
        } else {
          fov = std::stod(token.substr(1), &parsed);
          if (parsed != token.size() - 1)
            fov = std::numeric_limits<double>::quiet_NaN();
        }
      } catch (const std::exception&) {
        fov = std::numeric_limits<double>::quiet_NaN();
      }
      break;
    }
    if (camera_fovs.size() >= 2)
      return absl::FailedPreconditionError("Optimized Hugin project must contain two camera images");
    const double expected_fov = cameras ? (*cameras)[camera_fovs.size()].horizontal_fov : options.horizontal_fov;
    const auto& expected_lens = cameras ? (*cameras)[camera_fovs.size()].input_lens : input_lens;
    if (!std::isfinite(fov) || fov < expected_fov / 4.0 ||
        fov >= (expected_lens.projection == "rectilinear" ? 180.0 : 360.0) || fov > expected_fov * 4.0) {
      *collapsed = std::isfinite(fov);
      return absl::FailedPreconditionError(
          "Degenerate Hugin camera " + std::to_string(camera_fovs.size()) + " horizontal FOV: " + std::to_string(fov) +
          " degrees (configured " + std::to_string(expected_fov) + " degrees)");
    }
    camera_fovs.push_back(fov);
  }
  if (camera_fovs.size() != 2)
    return absl::FailedPreconditionError("Optimized Hugin project must contain two camera images");
  return HuginProject::ValidateLensCenters(optimized, collapsed);
}

// A narrow overlap need not constrain twelve independent lens variables. If
// the full fit ran away, a centered rectilinear camera still lets the overlap
// determine each focal length. Never reinterpret a prescribed lens or a
// hand-edited set of correspondences as an automatic pinhole calibration.
std::vector<FeatureMatch> pinhole_matches(
    const fs::path& staging,
    const HuginProject::Options& options,
    const std::vector<FeatureMatch>& matches) {
  if (!options.ordered_input_cameras || !options.manual_control_point_fingerprint.empty())
    return {};
  for (const auto& camera : *options.ordered_input_cameras) {
    if (!camera.auto_fov.value_or(false) || !camera.auto_lens.value_or(false) || camera.input_lens != StitchInputLens{})
      return {};
  }
  const auto sizes = HuginProject::ReadSourceImageSizes(staging);
  if (!sizes)
    return {};
  return PinholeFitInliers(matches, {(*sizes)[0][0], (*sizes)[0][1]}, {(*sizes)[1][0], (*sizes)[1][1]});
}

absl::Status scale_optimized_canvas(
    const std::string& pano_modify,
    const fs::path& directory,
    double scale,
    const std::function<bool()>& is_cancelled = {}) {
  if (!std::isfinite(scale) || scale <= 0.0 || scale >= 1.0)
    return absl::InvalidArgumentError("Hugin canvas scale must be finite and between zero and one");

  const fs::path project_path = directory / "autooptimiser_out.pto";
  auto project = read_file(project_path);
  if (!project.ok())
    return project.status();
  auto dimensions = HuginProject::ParseCanvasSize(*project);
  if (!dimensions.ok())
    return dimensions.status();
  auto projection = HuginProject::ParseProjection(*project);
  if (!projection.ok())
    return projection.status();

  const auto scaled_dimension = [scale](size_t value) -> absl::StatusOr<size_t> {
    const long double scaled = static_cast<long double>(value) * static_cast<long double>(scale);
    if (!std::isfinite(static_cast<double>(scaled)) || scaled > std::numeric_limits<size_t>::max())
      return absl::InvalidArgumentError("Scaled Hugin canvas dimension is invalid");
    return std::max<size_t>(1, static_cast<size_t>(std::floor(scaled + 0.5L)));
  };
  auto target_width = scaled_dimension(dimensions->first);
  if (!target_width.ok())
    return target_width.status();
  auto target_height = scaled_dimension(dimensions->second);
  if (!target_height.ok())
    return target_height.status();
  *target_width = std::min(*target_width, dimensions->first);
  *target_height = std::min(*target_height, dimensions->second);
  if (*target_width == dimensions->first && *target_height == dimensions->second)
    return absl::FailedPreconditionError("Hugin canvas constraint did not reduce the optimized canvas");

  const fs::path temporary_path = directory / ".autooptimiser_out.resize.pto";
  const std::string canvas = std::to_string(*target_width) + "x" + std::to_string(*target_height);
  auto status = run_checked(
      {pano_modify, "--canvas=" + canvas, "-o", temporary_path.filename().string(), project_path.filename().string()},
      directory,
      nullptr,
      is_cancelled);
  if (!status.ok())
    return status;

  auto resized_project = read_file(temporary_path);
  if (!resized_project.ok())
    return resized_project.status();
  auto resized_dimensions = HuginProject::ParseCanvasSize(*resized_project);
  if (!resized_dimensions.ok())
    return resized_dimensions.status();
  const auto matches_hugin_dimension = [](size_t actual, size_t requested) {
    // pano_modify normalizes some odd requested canvas dimensions to the next
    // even pixel. The caller reserves one pixel of cap headroom and the
    // decoded TIFF placement is validated against the real limit afterward.
    return actual == requested || (requested < std::numeric_limits<size_t>::max() && actual == requested + 1);
  };
  if (!matches_hugin_dimension(resized_dimensions->first, *target_width) ||
      !matches_hugin_dimension(resized_dimensions->second, *target_height)) {
    return absl::FailedPreconditionError(
        "pano_modify produced an unexpected Hugin canvas size: " + std::to_string(resized_dimensions->first) + "x" +
        std::to_string(resized_dimensions->second));
  }
  auto resized_projection = HuginProject::ParseProjection(*resized_project);
  if (!resized_projection.ok())
    return resized_projection.status();
  if (*resized_projection != *projection)
    return absl::FailedPreconditionError("pano_modify changed the optimized Hugin projection");
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Hugin canvas scaling cancelled before publication");
  std::error_code error;
  fs::rename(temporary_path, project_path, error);
  if (error)
    return absl::InternalError("Unable to atomically publish resized Hugin project: " + error.message());
  return absl::OkStatus();
}

absl::Status normalize_nona_coordinate_maps(
    const fs::path& directory,
    const std::array<bool, 2>& have_map,
    const std::function<bool()>& is_cancelled) {
  for (int camera = 0; camera < 2; ++camera) {
    if (!have_map[camera])
      continue;
    const std::string prefix = "mapping_000" + std::to_string(camera);
    TiffPlacement rgba;
    HM_ASSIGN_OR_RETURN(rgba, read_tiff_placement(directory / (prefix + ".tif"), std::nullopt));
    for (const char* axis : {"_x.tif", "_y.tif"}) {
      const fs::path path = directory / (prefix + axis);
      auto input = open_bounded_tiff(path, kMaximumParserRemapTiffBytes);
      if (!input.ok())
        return input.status();
      uint32_t width = 0, height = 0;
      if (!TIFFGetField((*input)->tiff, TIFFTAG_IMAGEWIDTH, &width) ||
          !TIFFGetField((*input)->tiff, TIFFTAG_IMAGELENGTH, &height))
        return absl::FailedPreconditionError("Nona coordinate map dimensions are missing");
      if (width == static_cast<uint32_t>(rgba.width) && height == static_cast<uint32_t>(rgba.height)) {
        HM_RETURN_IF_ERROR(validate_remap_tiff_header((*input)->tiff, path, rgba, std::nullopt));
        continue;
      }
      // With an explicit PTO crop, nona crops RGBA but can leave -c coordinate
      // images at the full PTO canvas. Crop those integer coordinates to RGBA's
      // explicit TIFF rectangle; never resize or reinterpret their values.
      TiffPlacement coordinates;
      HM_ASSIGN_OR_RETURN(coordinates, read_tiff_placement(path, std::nullopt));
      HM_RETURN_IF_ERROR(validate_remap_tiff_header((*input)->tiff, path, coordinates, std::nullopt));
      const double dx = static_cast<double>(rgba.x) - coordinates.x;
      const double dy = static_cast<double>(rgba.y) - coordinates.y;
      const double x = std::round(dx), y = std::round(dy);
      if (x < 0 || y < 0 || std::abs(x - dx) > 0.0625 || std::abs(y - dy) > 0.0625 ||
          x + rgba.width > coordinates.width || y + rgba.height > coordinates.height)
        return absl::FailedPreconditionError("Nona coordinate map does not contain its RGBA placement rectangle");
      if (TIFFScanlineSize((*input)->tiff) != static_cast<tmsize_t>(width) * static_cast<tmsize_t>(sizeof(uint16_t)))
        return absl::FailedPreconditionError("Nona coordinate map has an invalid CV_16U scanline layout");
      std::string pattern = (directory / ("." + prefix + axis + ".crop-XXXXXX.tif")).string();
      std::vector<char> writable(pattern.begin(), pattern.end());
      writable.push_back('\0');
      const int descriptor = ::mkstemps(writable.data(), 4);
      if (descriptor < 0)
        return absl::InternalError("Unable to create cropped nona map: " + std::string(std::strerror(errno)));
      const fs::path temporary(writable.data());
      struct RemoveCrop {
        fs::path path;
        ~RemoveCrop() {
          std::error_code ignored;
          fs::remove(path, ignored);
        }
      } cleanup{temporary};
      TIFF* output = TIFFFdOpen(descriptor, temporary.c_str(), "w");
      if (!output) {
        ::close(descriptor);
        return absl::InternalError("Unable to open cropped nona TIFF");
      }
      struct CloseTiff {
        TIFF* value;
        ~CloseTiff() {
          if (value)
            TIFFClose(value);
        }
      } close{output};
      TIFFSetField(output, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(rgba.width));
      TIFFSetField(output, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(rgba.height));
      TIFFSetField(output, TIFFTAG_SAMPLESPERPIXEL, 1);
      TIFFSetField(output, TIFFTAG_BITSPERSAMPLE, 16);
      TIFFSetField(output, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
      TIFFSetField(output, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
      TIFFSetField(output, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
      TIFFSetField(output, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
      TIFFSetField(output, TIFFTAG_ROWSPERSTRIP, std::min<uint32_t>(rgba.height, 64));
      TIFFSetField(output, TIFFTAG_XRESOLUTION, 1.0f);
      TIFFSetField(output, TIFFTAG_YRESOLUTION, 1.0f);
      TIFFSetField(output, TIFFTAG_XPOSITION, rgba.x);
      TIFFSetField(output, TIFFTAG_YPOSITION, rgba.y);
      std::vector<uint16_t> scanline(width);
      for (uint32_t row = 0; row < static_cast<uint32_t>(y) + rgba.height; ++row) {
        if (is_cancelled && is_cancelled())
          return absl::CancelledError("Nona coordinate map normalization cancelled");
        if (TIFFReadScanline((*input)->tiff, scanline.data(), row, 0) < 0)
          return absl::FailedPreconditionError("Unable to read cropped nona coordinate scanline");
        if (row >= static_cast<uint32_t>(y) &&
            TIFFWriteScanline(output, scanline.data() + static_cast<size_t>(x), row - static_cast<uint32_t>(y), 0) < 0)
          return absl::InternalError("Unable to write cropped nona coordinate scanline");
      }
      HM_RETURN_IF_ERROR(verify_opened_tiff(**input, path));
      if (!TIFFFlush(output))
        return absl::InternalError("Unable to flush cropped nona coordinates");
      TIFFClose(output);
      close.value = nullptr;
      HM_RETURN_IF_ERROR(fsync_stitch_path(temporary));
      std::error_code error;
      fs::rename(temporary, path, error);
      if (error)
        return absl::InternalError("Unable to publish cropped nona coordinates: " + error.message());
    }
  }
  return fsync_stitch_path(directory, true);
}

absl::StatusOr<cv::Rect> read_content_crop(const fs::path& directory) {
  std::string project;
  HM_ASSIGN_OR_RETURN(project, HuginProject::ReadProject(directory / "autooptimiser_out.pto"));
  static const std::regex pattern(R"((?:^|[[:space:]])S([0-9]+),([0-9]+),([0-9]+),([0-9]+)(?:[[:space:]]|$))");
  std::istringstream lines(project);
  std::string line;
  while (std::getline(lines, line) && line.rfind("p ", 0) != 0) {
  }
  std::pair<size_t, size_t> canvas;
  HM_ASSIGN_OR_RETURN(canvas, HuginProject::ParseCanvasSize(project));
  HM_RETURN_IF_ERROR(validate_decoded_dimensions(canvas.first, canvas.second, {}, "Content-crop panorama"));
  std::smatch match;
  // pano_modify omits S for a full-canvas choice. Keep the whole PTO canvas
  // even where neither remapped camera has pixels at its edges.
  if (!std::regex_search(line, match, pattern))
    return cv::Rect(0, 0, canvas.first, canvas.second);
  try {
    const int left = std::stoi(match[1]), right = std::stoi(match[2]);
    const int top = std::stoi(match[3]), bottom = std::stoi(match[4]);
    if (left < right && top < bottom && size_t(right) <= canvas.first && size_t(bottom) <= canvas.second)
      return cv::Rect(left, top, right - left, bottom - top);
  } catch (const std::exception&) {
    // The same error covers numeric overflow and an invalid rectangle.
  }
  return absl::FailedPreconditionError("Invalid panorama content crop rectangle");
}

// NONA writes only the contributing camera rectangle. Fill uncovered crop
// margins with transparent pixels and the ordinary uint16 unmapped sentinel.
// Read and write scanlines to keep memory independent of panorama area.
absl::Status write_crop_remap(
    const fs::path& path,
    const cv::Rect& crop,
    const cv::Rect& input_rect,
    bool coordinates,
    const std::function<bool()>& cancelled) {
  const fs::path temporary = path.string() + ".crop.tif";
  const auto close = [](TIFF* tiff) {
    if (tiff)
      TIFFClose(tiff);
  };
  std::unique_ptr<TIFF, decltype(close)> output(TIFFOpen(temporary.c_str(), "w8"), close);
  if (!output)
    return absl::InternalError("Unable to create cropped remap " + path.string());
  std::unique_ptr<OpenedTiff> input;
  uint16_t bits = coordinates ? 16 : 8;
  const uint16_t samples = coordinates ? 1 : 4;
  uint16_t sample_format = SAMPLEFORMAT_UINT;
  uint16_t alpha = EXTRASAMPLE_UNASSALPHA;
  if (!input_rect.empty()) {
    HM_ASSIGN_OR_RETURN(input, open_bounded_tiff(path, kMaximumParserRemapTiffBytes));
    uint16_t actual_samples = 0, planar = 0;
    TIFFGetFieldDefaulted(input->tiff, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(input->tiff, TIFFTAG_SAMPLEFORMAT, &sample_format);
    TIFFGetFieldDefaulted(input->tiff, TIFFTAG_SAMPLESPERPIXEL, &actual_samples);
    TIFFGetFieldDefaulted(input->tiff, TIFFTAG_PLANARCONFIG, &planar);
    uint16_t count = 0;
    uint16_t* extras = nullptr;
    if (!coordinates && TIFFGetField(input->tiff, TIFFTAG_EXTRASAMPLES, &count, &extras) && count == 1)
      alpha = extras[0];
    if (actual_samples != samples || planar != PLANARCONFIG_CONTIG ||
        (coordinates ? bits != 16 : bits != 8 && bits != 16))
      return absl::FailedPreconditionError("Unsupported NONA remap scanline layout");
  }
  TIFF* tiff = output.get();
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(crop.width));
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(crop.height));
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, bits);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, samples);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, sample_format);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, coordinates ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, std::min(crop.height, 64));
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, double(crop.x));
  TIFFSetField(tiff, TIFFTAG_YPOSITION, double(crop.y));
  if (!coordinates) {
    TIFFSetField(tiff, TIFFTAG_EXTRASAMPLES, 1, &alpha);
    if (!input)
      TIFFSetField(tiff, TIFFTAG_IMAGEDESCRIPTION, kEmptyCropRemap);
  }
  const size_t pixel_bytes = samples * bits / 8;
  const unsigned char blank = coordinates ? 255 : 0;
  std::vector<unsigned char> row(crop.width * pixel_bytes, blank);
  std::vector<unsigned char> source(input_rect.width * pixel_bytes);
  if (input && TIFFScanlineSize(input->tiff) != static_cast<tmsize_t>(source.size()))
    return absl::FailedPreconditionError("Invalid NONA remap scanline size");
  const auto retained = input_rect & crop;
  for (int y = crop.y; y < crop.br().y; ++y) {
    if (cancelled && cancelled())
      return absl::CancelledError("Panorama remap crop cancelled");
    if (y >= retained.y && y < retained.br().y) {
      if (TIFFReadScanline(input->tiff, source.data(), y - input_rect.y) < 0)
        return absl::DataLossError("Cannot read NONA remap when adding crop margins");
      std::copy_n(
          source.begin() + (retained.x - input_rect.x) * pixel_bytes,
          retained.width * pixel_bytes,
          row.begin() + (retained.x - crop.x) * pixel_bytes);
    } else {
      std::fill(row.begin(), row.end(), blank);
    }
    if (TIFFWriteScanline(tiff, row.data(), y - crop.y) < 0)
      return absl::InternalError("Cannot write cropped NONA remap");
  }
  if (TIFFFlush(tiff) != 1)
    return absl::InternalError("Cannot flush cropped NONA remap");
  output.reset();
  input.reset();
  HM_RETURN_IF_ERROR(fsync_stitch_path(temporary));
  std::error_code error;
  fs::rename(temporary, path, error);
  if (error)
    return absl::InternalError("Cannot install cropped NONA remap: " + error.message());
  return absl::OkStatus();
}

absl::Status write_crop_remap_set(
    const fs::path& directory,
    const std::string& prefix,
    const cv::Rect& crop,
    const cv::Rect& input_rect,
    const std::function<bool()>& cancelled) {
  for (const char* suffix : {".tif", "_x.tif", "_y.tif"}) {
    HM_RETURN_IF_ERROR(write_crop_remap(directory / (prefix + suffix), crop, input_rect, suffix[0] == '_', cancelled));
  }
  return absl::OkStatus();
}

absl::StatusOr<bool> crop_has_mapped_pixels(
    const fs::path& directory,
    const std::string& prefix,
    const cv::Rect& placement,
    const cv::Rect& retained,
    const std::function<bool()>& cancelled) {
  if (retained.empty())
    return false;
  const auto region = retained - placement.tl();
  std::vector<uint16_t> scanline(placement.width);
  for (const char* suffix : {"_x.tif", "_y.tif"}) {
    const auto path = directory / (prefix + suffix);
    std::unique_ptr<OpenedTiff> input;
    HM_ASSIGN_OR_RETURN(input, open_bounded_tiff(path, kMaximumParserRemapTiffBytes));
    if (TIFFScanlineSize(input->tiff) != static_cast<tmsize_t>(scanline.size() * sizeof(uint16_t)))
      return absl::FailedPreconditionError("Invalid NONA cropped coordinate scanline size");
    for (int row = region.y; row < region.br().y; ++row) {
      if (cancelled && cancelled())
        return absl::CancelledError("Panorama remap crop cancelled");
      if (TIFFReadScanline(input->tiff, scanline.data(), row) < 0)
        return absl::DataLossError("Cannot read cropped NONA coordinates");
      if (std::any_of(scanline.begin() + region.x, scanline.begin() + region.br().x, [](uint16_t value) {
            return value != std::numeric_limits<uint16_t>::max();
          })) {
        HM_RETURN_IF_ERROR(verify_opened_tiff(*input, path));
        return true;
      }
    }
    HM_RETURN_IF_ERROR(verify_opened_tiff(*input, path));
  }
  return false;
}

absl::Status write_crop_seam(const fs::path& path, bool keep_enblend_weights, const std::function<bool()>& cancelled) {
  const auto directory = path.parent_path();
  const bool left_empty = is_empty_crop_remap(directory / "mapping_0000.tif");
  const bool right_empty = is_empty_crop_remap(directory / "mapping_0001.tif");
  if (left_empty != right_empty) {
    std::pair<int, int> canvas;
    HM_ASSIGN_OR_RETURN(canvas, measure_staged_remap_canvas(directory, std::nullopt));
    const cv::Mat weights(canvas.second, canvas.first, CV_8UC1, cv::Scalar(left_empty ? 255 : 0));
    if (!cv::imwrite(path.string(), weights))
      return absl::InternalError("Cannot save the single-camera panorama seam");
    return absl::OkStatus();
  }
  const std::array<std::string, 2> prefixes{"mapping_0000", "mapping_0001"};
  std::array<TiffPlacement, 2> placement;
  std::array<fs::path, 2> paths;
  std::array<std::unique_ptr<OpenedTiff>, 2> coordinates;
  std::array<std::vector<uint16_t>, 2> rows;
  for (size_t i = 0; i < prefixes.size(); ++i) {
    HM_ASSIGN_OR_RETURN(placement[i], read_tiff_placement(directory / (prefixes[i] + ".tif"), std::nullopt));
    paths[i] = directory / (prefixes[i] + "_x.tif");
    HM_ASSIGN_OR_RETURN(coordinates[i], open_bounded_tiff(paths[i], kMaximumParserRemapTiffBytes));
    rows[i].resize(placement[i].width);
    if (TIFFScanlineSize(coordinates[i]->tiff) != static_cast<tmsize_t>(rows[i].size() * sizeof(uint16_t)))
      return absl::FailedPreconditionError("Invalid NONA seam coordinate scanline size");
  }
  std::pair<int, int> canvas;
  HM_ASSIGN_OR_RETURN(canvas, normalize_and_measure(&placement[0], &placement[1]));
  cv::Mat seam;
  if (keep_enblend_weights) {
    HM_ASSIGN_OR_RETURN(seam, decode_bounded_image(path, cv::IMREAD_GRAYSCALE, kMaximumParserPngBytes));
    if (seam.size() != cv::Size(canvas.first, canvas.second))
      return absl::FailedPreconditionError("Normalized Enblend seam does not cover the cropped canvas");
  } else {
    seam = hard_seam_image(placement[0], placement[1], canvas.first, canvas.second);
  }
  cv::Point overlap(-1, -1), uncovered(-1, -1);
  constexpr uint16_t unmapped = std::numeric_limits<uint16_t>::max();
  for (int y = 0; y < seam.rows; ++y) {
    if (cancelled && cancelled())
      return absl::CancelledError("Panorama seam generation cancelled");
    std::array<bool, 2> active{};
    for (size_t i = 0; i < placement.size(); ++i) {
      const int row = y - static_cast<int>(placement[i].y);
      active[i] = row >= 0 && row < placement[i].height;
      if (active[i] && TIFFReadScanline(coordinates[i]->tiff, rows[i].data(), row) < 0)
        return absl::DataLossError("Cannot read NONA coordinates for the panorama seam");
    }
    const auto valid = [&](size_t i, int x) {
      const int column = x - static_cast<int>(placement[i].x);
      return active[i] && column >= 0 && column < placement[i].width && rows[i][column] != unmapped;
    };
    auto* weights = seam.ptr<uint8_t>(y);
    for (int x = 0; x < seam.cols; ++x) {
      const bool first = valid(0, x), second = valid(1, x);
      if (first != second)
        weights[x] = first ? 0 : 255;
      else if (first && overlap.x < 0)
        overlap = {x, y};
      else if (!first && uncovered.x < 0)
        uncovered = {x, y};
    }
  }
  for (size_t i = 0; i < paths.size(); ++i)
    HM_RETURN_IF_ERROR(verify_opened_tiff(*coordinates[i], paths[i]));
  double minimum, maximum;
  cv::minMaxLoc(seam, &minimum, &maximum);
  if (minimum == maximum) {
    // Both maps contain camera pixels. Keep both labels for the runtime at
    // a pixel where either label renders correctly.
    const auto other_weight = uncovered.x >= 0 ? uncovered : overlap;
    if (other_weight.x < 0 || seam.total() == 1)
      return absl::FailedPreconditionError("Cannot label both NONA inputs in the cropped seam");
    seam.at<uint8_t>(other_weight) = 255 - static_cast<uint8_t>(minimum);
  }
  if (!cv::imwrite(path.string(), seam))
    return absl::InternalError("Cannot save the cropped panorama seam");
  return absl::OkStatus();
}

// nona remaps the cameras one after the other, and most of each camera's time is one thread
// writing its coordinate maps. A process a camera writes the same six files in about half the
// time. Either failure stops the other process and fails the step.
absl::Status run_nona_per_camera(
    const std::string& nona,
    const fs::path& directory,
    const std::function<bool()>& is_cancelled) {
  // One record for the pair: the processes overlap, and a record each would count nona twice.
  hm::ScopedStepTimer timer("calibration", "tool", fs::path(nona).filename().string());
  const std::map<std::string, std::string> tool_environment = environment();
  std::atomic<bool> failed{false};
  const auto stopped = [&] { return failed.load() || (is_cancelled && is_cancelled()); };
  const auto remap = [&](const char* camera) {
    const std::vector<std::string> command = {
        nona, "-i", camera, "-m", "TIFF_m", "-z", "NONE", "--bigtiff", "-c", "-o", "mapping_", "autooptimiser_out.pto"};
    absl::Status status = run_tool(command, directory, nullptr, stopped, tool_environment);
    if (!status.ok())
      failed = true;
    return status;
  };
  // Starting a tool allocates. What that throws becomes the camera's status on either thread: an
  // exception that left the second thread, or unwound this function past it, would end the
  // process.
  const auto checked = [&](const char* camera) {
    try {
      return remap(camera);
    } catch (const std::exception& thrown) {
      failed = true;
      try {
        return absl::InternalError(std::string("Unable to run nona for camera ") + camera + ": " + thrown.what());
      } catch (const std::exception&) {
        // Out of memory for the message too: the code alone needs none.
        return absl::Status(absl::StatusCode::kResourceExhausted, "");
      }
    }
  };
  absl::Status second;
  struct Joined {
    std::thread thread;
    ~Joined() {
      if (thread.joinable())
        thread.join();
    }
  } other;
  try {
    other.thread = std::thread([&] { second = checked("1"); });
  } catch (const std::system_error&) {
    // Without a second thread the cameras are remapped one after the other.
  }
  const absl::Status first = checked("0");
  if (other.thread.joinable())
    other.thread.join();
  else if (first.ok())
    second = checked("1");
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Hugin calibration command cancelled");
  // The camera that failed by itself explains the step; the other was only stopped.
  if (!first.ok() && !absl::IsCancelled(first))
    return first;
  if (!second.ok() && !absl::IsCancelled(second))
    return second;
  return first.ok() ? second : first;
}

absl::Status run_nona(
    const std::string& nona,
    const fs::path& directory,
    const std::optional<cv::Rect>& crop,
    std::optional<int>& sole_camera,
    const std::function<bool()>& is_cancelled) {
  remove_mapping_outputs(directory);
  if (crop) {
    // A content crop can leave a camera out. One process skips that camera; a process asked
    // for it alone fails.
    HM_RETURN_IF_ERROR(run_checked(
        {nona, "-m", "TIFF_m", "-z", "NONE", "--bigtiff", "-c", "-o", "mapping_", "autooptimiser_out.pto"},
        directory,
        nullptr,
        is_cancelled));
  } else {
    HM_RETURN_IF_ERROR(run_nona_per_camera(nona, directory, is_cancelled));
  }
  const std::array<std::string, 2> prefixes{"mapping_0000", "mapping_0001"};
  std::array<bool, 2> have_map{};
  for (size_t i = 0; i < prefixes.size(); ++i) {
    struct stat info{};
    const auto path = directory / (prefixes[i] + ".tif");
    if (fresh_stitch_lstat(path.c_str(), &info) == 0) {
      if (!S_ISREG(info.st_mode))
        return absl::FailedPreconditionError("NONA remap is not a regular TIFF");
      have_map[i] = true;
    } else if (errno != ENOENT) {
      return absl::InternalError("Unable to inspect NONA remap " + path.string());
    }
  }
  sole_camera.reset();
  // Nona's close does not finish NFS writeback. Inspection must see settled
  // timestamps as well as complete pixels, before normalization or hashing.
  for (size_t i = 0; i < prefixes.size(); ++i) {
    if (crop && !have_map[i])
      continue;
    for (const char* suffix : {".tif", "_x.tif", "_y.tif"})
      HM_RETURN_IF_ERROR(fsync_stitch_path(directory / (prefixes[i] + suffix)));
  }
  HM_RETURN_IF_ERROR(normalize_nona_coordinate_maps(directory, have_map, is_cancelled));
  if (crop) {
    std::array<cv::Rect, 2> placements, retained;
    std::array<bool, 2> fractional_position{};
    for (size_t i = 0; i < prefixes.size(); ++i) {
      if (!have_map[i])
        continue;
      TiffPlacement p;
      HM_ASSIGN_OR_RETURN(p, read_tiff_placement(directory / (prefixes[i] + ".tif"), std::nullopt));
      placements[i] = cv::Rect(cvRound(p.x), cvRound(p.y), p.width, p.height);
      fractional_position[i] = p.x != placements[i].x || p.y != placements[i].y;
      retained[i] = placements[i] & *crop;
      HM_ASSIGN_OR_RETURN(
          have_map[i], crop_has_mapped_pixels(directory, prefixes[i], placements[i], retained[i], is_cancelled));
      if (!have_map[i])
        retained[i] = {};
    }
    if (!have_map[0] && !have_map[1])
      return absl::FailedPreconditionError("No NONA camera covers the requested panorama crop");
    if (have_map[0] != have_map[1]) {
      sole_camera = have_map[0] ? 0 : 1;
      const cv::Rect unmapped(crop->x, crop->y, 1, 1);
      HM_RETURN_IF_ERROR(write_crop_remap_set(directory, prefixes[1 - *sole_camera], unmapped, {}, is_cancelled));
    }
    // Set the explicit origin and canvas through a contributing image so
    // the stitched still and live map union include the same black margins.
    if ((retained[0] | retained[1]) != *crop)
      retained[sole_camera.value_or(0)] = *crop;
    for (size_t i = 0; i < prefixes.size(); ++i) {
      if (have_map[i] && (retained[i] != placements[i] || fractional_position[i]))
        HM_RETURN_IF_ERROR(write_crop_remap_set(directory, prefixes[i], retained[i], placements[i], is_cancelled));
    }
  }
  return absl::OkStatus();
}

// The one offer of rendered images a process keeps (HuginProject::OfferRenderedImages). Leaked
// on purpose: a stitcher thread may still be loading when static destructors run.
struct RenderedOffer {
  std::mutex mutex;
  std::string generation_id;
  std::string fingerprint;
  std::shared_ptr<const PanoramaRendered> images;
};

RenderedOffer& rendered_offer() {
  static RenderedOffer* const offer = new RenderedOffer;
  return *offer;
}

// How many HuginProject::RenderedImagesRequest objects the calling thread holds. Configure and
// Reframe publish on the thread that called them, and offer their render's images only when
// this is not zero.
thread_local int rendered_images_requests = 0;

// Forgets the offer: a publication is about to replace the generation it belongs to.
void withdraw_rendered_images() {
  RenderedOffer& offer = rendered_offer();
  std::shared_ptr<const PanoramaRendered> released;
  std::lock_guard<std::mutex> lock(offer.mutex);
  released = std::move(offer.images);
  offer.generation_id.clear();
  offer.fingerprint.clear();
}

// Puts an image into the staging directory as `staged`, in place of what is there. A scratch file
// of the caller's goes in as a second name of the same file where the file system links, so its
// bytes are written once; any other image, and one that cannot be linked, is copied. True in
// `linked` for a second name. A symbolic link will not do in a hard link's place: pto_gen writes
// the path of a linked image's target into its project where it writes a file's own name, so the
// project would be another than the one the image gives.
absl::Status stage_image(const fs::path& image, const fs::path& staged, bool scratch, const char* role, bool* linked) {
  std::error_code error;
  *linked = false;
  if (scratch && fs::is_regular_file(fs::symlink_status(image, error)) && !error) {
    fs::remove(staged, error);
    if (!error)
      fs::create_hard_link(image, staged, error);
    if (!error) {
      *linked = true;
      return absl::OkStatus();
    }
  }
  error.clear();
  fs::copy_file(image, staged, fs::copy_options::overwrite_existing, error);
  if (error)
    return absl::InternalError(std::string("Unable to stage ") + role + " image: " + error.message());
  return absl::OkStatus();
}

// `rendered` receives, when the staged maps and seam are an in-process render's and validated as
// such, what they were encoded from.
// `stage_images` is called before anything opens left.png or right.png in the staging directory,
// and before the render returns: a solve whose images were still being written puts them there.
absl::Status render_staged_project(
    const fs::path& staging,
    const std::vector<FeatureMatch>& matches,
    const HuginProject::Options& options,
    const StitchProjectionFraming& effective_projection_framing,
    std::optional<PanoramaRendered>* rendered_images,
    const std::function<absl::Status()>& stage_images = {});

// Refuses an unknown value of the four diagnostic switches of an in-process render, where a
// solve or a reframe with this mapping backend and this renderer begins.
absl::Status refuse_unknown_render_switches(MappingBackend mapping_backend, CanvasRenderer canvas_renderer);

absl::Status publish_artifacts(
    const fs::path& staging,
    const fs::path& game_dir,
    PreparedStitchGenerationPublication& prepared_publication,
    bool* prepared,
    const std::optional<std::string>& selected_config = std::nullopt) {
  const std::vector<std::string>& names = stitch_artifact_names();
  const fs::path backups = staging / "previous";
  std::error_code error;
  fs::create_directory(backups, error);
  if (error)
    return absl::InternalError("Unable to prepare stitch artifact rollback directory: " + error.message());
  std::ostringstream manifest;
  std::ostringstream prior_manifest;
  for (const std::string& name : names)
    manifest << name << '\n';
  auto status = write_stitch_transaction_file(staging / "artifacts", manifest.str());
  if (!status.ok())
    return status;
  for (const std::string& name : names) {
    struct stat metadata{};
    if (fresh_stitch_lstat((hm::game_storage::StateDirectory(game_dir) / name).c_str(), &metadata) == 0) {
      if (!S_ISREG(metadata.st_mode)) {
        return absl::FailedPreconditionError("Previous stitch artifact is not a regular file: " + name);
      }
      prior_manifest << name << '\n';
    } else if (errno != ENOENT) {
      return absl::InternalError(
          "Unable to inspect previous stitch artifact " + name + ": " + std::string(std::strerror(errno)));
    }
  }
  status = write_stitch_transaction_file(staging / "previous_artifacts", prior_manifest.str());
  if (!status.ok())
    return status;
  status = publish_stitch_file_atomically(staging / "journal_version", "2\n");
  if (!status.ok())
    return status;
  status = fsync_stitch_path(backups, true);
  if (!status.ok())
    return status;
  status = fsync_stitch_path(staging, true);
  if (!status.ok())
    return status;
  status = publish_transaction_state(staging, "PREPARED\n");
  if (!status.ok())
    return status;
  // The PREPARED state is only recoverable after the staging directory entry
  // itself is durable in its parent. Do this before changing any flat
  // artifacts in the game directory.
  status = fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true);
  if (!status.ok())
    return status;
  *prepared = true;
  if (const char* interrupt = std::getenv("HM_TEST_STITCH_INTERRUPT_AFTER_PREPARE_SYNC");
      interrupt != nullptr && std::string(interrupt) == "1") {
    return absl::InternalError("Injected stitch interruption after durable preparation");
  }

  auto rollback_error = [&](const std::string& message) {
    // Unpublished artifacts are still pinned in staging. NFS cannot retire
    // their silly-renamed entries until those handles close.
    prepared_publication.Reset();
    const auto rollback_status = recover_stitch_transactions_locked(game_dir);
    if (!rollback_status.ok())
      return absl::InternalError(message + "; rollback also failed: " + std::string(rollback_status.message()));
    return absl::InternalError(message);
  };
  status = publish_transaction_state(staging, "BACKING_UP\n");
  if (!status.ok())
    return status;
  size_t backup_count = 0;
  for (const std::string& name : names) {
    struct stat metadata{};
    if (fresh_stitch_lstat((hm::game_storage::StateDirectory(game_dir) / name).c_str(), &metadata) != 0) {
      if (errno != ENOENT) {
        return rollback_error(
            "Unable to inspect old stitch artifact " + name + ": " + std::string(std::strerror(errno)));
      }
      continue;
    }
    if (!S_ISREG(metadata.st_mode))
      return rollback_error("Old stitch artifact is not a regular file: " + name);
    status = clone_or_copy_stitch_rollback_file(hm::game_storage::StateDirectory(game_dir) / name, backups / name);
    if (!status.ok())
      return rollback_error(
          "Unable to preserve previous stitch artifact " + name + ": " + std::string(status.message()));
    ++backup_count;
    if (backup_count == 1) {
      if (const char* interrupt = std::getenv("HM_TEST_STITCH_INTERRUPT_DURING_BACKUP");
          interrupt != nullptr && std::string(interrupt) == "1") {
        return absl::InternalError("Injected stitch interruption during artifact backup");
      }
    }
  }
  status = fsync_stitch_path(backups, true);
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  status = fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true);
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  status = publish_transaction_state(staging, "BACKED_UP\n");
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  if (const char* interrupt = std::getenv("HM_TEST_STITCH_INTERRUPT_AFTER_BACKUP_SYNC");
      interrupt != nullptr && std::string(interrupt) == "1") {
    return absl::InternalError("Injected stitch interruption after durable backup");
  }
  for (const std::string& name : names) {
    if (!fs::exists(staging / name, error)) {
      if (error)
        return rollback_error("Unable to inspect staged artifact " + name + ": " + error.message());
      if (name == kPanoramaCropMaskArtifact || name == "panorama.tif") {
        fs::remove(hm::game_storage::StateDirectory(game_dir) / name, error);
        if (error)
          return rollback_error("Unable to retire previous stitch artifact " + name + ": " + error.message());
      }
      continue;
    }
    status = validate_prepared_stitch_generation_artifact(prepared_publication, staging, name);
    if (!status.ok())
      return rollback_error(std::string(status.message()));
    fs::rename(staging / name, hm::game_storage::StateDirectory(game_dir) / name, error);
    if (error)
      return rollback_error("Unable to publish stitch artifact " + name + ": " + error.message());
    status = record_published_stitch_generation_artifact(prepared_publication, game_dir, name);
    if (!status.ok())
      return rollback_error(std::string(status.message()));
    status = fsync_stitch_path(hm::game_storage::StateDirectory(game_dir) / name);
    if (!status.ok())
      return rollback_error(std::string(status.message()));
    if (const char* failure = std::getenv("HM_TEST_STITCH_FAIL_AFTER_PUBLISH"); failure != nullptr && name == failure)
      return rollback_error("Injected stitch failure after publishing " + name);
  }
  status = fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true);
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  status = rebind_published_stitch_generation_artifact(prepared_publication, game_dir);
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  if (selected_config.has_value()) {
    status = publish_transaction_state(staging, "AWAITING_CONFIG\n");
    if (!status.ok())
      return rollback_error(std::string(status.message()));
    if (const char* interrupt = std::getenv("HM_TEST_STITCH_PROMOTION_FAIL_BEFORE_CONFIG");
        interrupt != nullptr && std::string(interrupt) == "1") {
      return rollback_error("Injected stitching promotion failure before config publication");
    }
    auto config_publication =
        publish_game_config_without_rink_masks(game_dir, *selected_config, /*remove_stitched_snapshot=*/true);
    if (!config_publication.ok())
      // The nested rink journal may itself be awaiting recovery. Leave the
      // outer stitch journal at AWAITING_CONFIG; RecoverAndLock resolves the
      // rink journal first and then makes the matching artifact decision.
      return config_publication.status();
    if (const char* interrupt = std::getenv("HM_TEST_STITCH_PROMOTION_INTERRUPT_AFTER_CONFIG");
        interrupt != nullptr && std::string(interrupt) == "1") {
      return absl::InternalError("Injected stitching promotion interruption after config publication");
    }
  }
  status = write_stitch_transaction_file(staging / "state.committed", "COMMITTED\n");
  if (!status.ok())
    return rollback_error(std::string(status.message()));
  fs::rename(staging / "state.committed", staging / "state", error);
  if (error)
    return rollback_error("Unable to commit stitch transaction: " + error.message());
  status = fsync_stitch_path(staging, true);
  if (!status.ok())
    return status;
  status = remove_owned_directory(staging, "journal_version", "2\n");
  if (!status.ok())
    return status;
  status = fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true);
  if (!status.ok())
    return status;
  status = complete_transaction_recovery(hm::game_storage::StateDirectory(game_dir), TransactionJournalKind::kStitch);
  if (!status.ok())
    return status;
  return hm::game_storage::RefreshManifest(game_dir, "stitching-publication");
}

} // namespace

absl::Status HuginProject::ValidateLensCenters(const std::string& pto, bool* runaway) {
  if (runaway)
    *runaway = false;
  if (pto.empty() || pto.size() > kMaximumProjectBytes)
    return absl::FailedPreconditionError("Invalid or oversized calibrated Hugin project");
  std::vector<PtoFields> images;
  std::istringstream lines(pto);
  for (std::string line; std::getline(lines, line);) {
    const auto first = line.find_first_not_of(" \t\r");
    if (first == std::string::npos || line[first] != 'i' || first + 1 == line.size() ||
        !std::isspace(static_cast<unsigned char>(line[first + 1])))
      continue;
    PtoFields fields;
    HM_ASSIGN_OR_RETURN(fields, alignment_fields(line.substr(first)));
    images.push_back(std::move(fields));
    if (images.size() > 2)
      break;
  }
  if (images.size() != 2)
    return absl::FailedPreconditionError("Calibrated Hugin project must contain two camera images");
  for (size_t camera = 0; camera < images.size(); ++camera) {
    for (const auto& axis : {std::pair{"d", "w"}, std::pair{"e", "h"}}) {
      const auto size_field = images[camera].find(axis.second);
      const auto size = size_field == images[camera].end() ? std::nullopt : alignment_number(size_field->second);
      if (!size || *size <= 0 || std::floor(*size) != *size)
        return absl::FailedPreconditionError("Calibrated Hugin camera has invalid source-image dimensions");
      std::optional<double> offset;
      size_t linked_camera = camera;
      // Resolve forward/backward links, bounding traversal to reject cycles.
      for (size_t visited = 0; visited < images.size(); ++visited) {
        const auto field = images[linked_camera].find(axis.first);
        if (field == images[linked_camera].end()) {
          offset = 0;
          break;
        }
        const auto& value = field->second;
        if (value.front() != '=') {
          offset = alignment_number(value);
          break;
        }
        size_t target = 0;
        const auto parsed = std::from_chars(value.data() + 1, value.data() + value.size(), target);
        if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || target >= images.size())
          break;
        linked_camera = target;
      }
      // Match the configured lens contract: its center must lie within the
      // source image. Runaway d/e can collapse every ray despite a plausible
      // FOV and a tiny control-point RMS (observed e=19,950,752 on 4320px input).
      if (!offset || std::abs(*offset) > *size / 2) {
        if (runaway && offset)
          *runaway = true;
        return absl::FailedPreconditionError(
            "Degenerate Hugin camera " + std::to_string(camera) + " lens center " + axis.first + ": " +
            (offset ? std::to_string(*offset) + " pixels" : "invalid value or link") + " (image " + axis.second + "=" +
            std::to_string(*size) + "). Camera calibration must be recomputed.");
      }
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> HuginProject::ReadProject(const fs::path& path) {
  return read_bounded_hugin_file(path, kMaximumProjectBytes);
}

std::optional<StitchSourceSizes> HuginProject::ReadSourceImageSizes(const fs::path& directory) {
  const int left = ::open((directory / "left.png").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  const int right = ::open((directory / "right.png").c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  auto sizes = ReadSourceImageSizes(left, right);
  if (left >= 0)
    ::close(left);
  if (right >= 0)
    ::close(right);
  return sizes;
}

std::optional<StitchSourceSizes> HuginProject::ReadSourceImageSizes(int left_descriptor, int right_descriptor) {
  StitchSourceSizes sizes{};
  for (size_t i = 0; i < sizes.size(); ++i) {
    const int fd = i ? right_descriptor : left_descriptor;
    std::array<unsigned char, 33> header{};
    struct stat info {};
    const bool read = fd >= 0 && ::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
        ::pread(fd, header.data(), header.size(), 0) == static_cast<ssize_t>(header.size());
    constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    const auto integer = [&](size_t pos) -> uint32_t {
      return (uint32_t(header[pos]) << 24) | (uint32_t(header[pos + 1]) << 16) | (uint32_t(header[pos + 2]) << 8) |
          header[pos + 3];
    };
    if (!read || !std::equal(std::begin(signature), std::end(signature), header.begin()) ||
        integer(29) != png_crc32(header.data() + 12, header.data() + 16, 13))
      return std::nullopt;
    for (size_t axis = 0; axis < 2; ++axis) {
      const auto size = integer(16 + 4 * axis);
      if (!size || size > 32768)
        return std::nullopt;
      sizes[i][axis] = static_cast<int>(size);
    }
  }
  return sizes;
}

absl::Status HuginProject::CheckSavedRecordingGeometry(const fs::path& game, const YAML::Node& config) {
  return CheckSavedRecordingGeometry(game, config, ReadSourceImageSizes(hm::game_storage::StateDirectory(game)));
}

absl::Status HuginProject::CheckSavedRecordingGeometry(
    const fs::path& game,
    const YAML::Node& config,
    const std::optional<StitchSourceSizes>& calibrated) {
  const auto provenance_path = hm::game_storage::StateDirectory(game) / kStitchCanvasProvenanceArtifact;
  std::error_code error;
  const bool has_canvas = fs::exists(provenance_path, error);
  const auto settings = config && config.IsMap() ? config["stitching"] : YAML::Node();
  const auto selection = settings && settings.IsMap() ? settings["calibration_frame_selection"] : YAML::Node();
  const auto context = selection && selection.IsMap() ? selection["context"] : YAML::Node();
  const auto orientation = context && context.IsMap() ? context["camera_display_orientation"] : YAML::Node();
  const bool old_selection =
      selection && selection.IsMap() && !(orientation && orientation.IsScalar() && orientation.Scalar() == "recorded");
  if (!calibrated && !has_canvas && !old_selection && !error)
    return absl::OkStatus();
  if (RecordingUsesDisplayTransform(game, config)) {
    if (old_selection)
      return absl::FailedPreconditionError(
          "Selected frames predate camera display orientation. Restart calibration from input.");
    const auto provenance = ReadCanvasProvenanceLocked(game);
    if (!provenance.ok())
      return provenance.status();
    if (!*provenance || !(**provenance).display_oriented)
      return absl::FailedPreconditionError(
          "Camera display orientation changed. Restart stitching calibration from input.");
  }
  return calibrated ? CheckCalibrationRecordingSizes(game, config, *calibrated) : absl::OkStatus();
}

HuginProject::ArtifactLock::~ArtifactLock() {
  if (descriptor_ >= 0) {
    ::flock(descriptor_, LOCK_UN);
    ::close(descriptor_);
  }
}

absl::StatusOr<std::unique_ptr<HuginProject::ArtifactLock>> HuginProject::RecoverAndLock(
    const fs::path& game_dir,
    bool wait) {
  std::error_code error;
  if (!fs::is_directory(game_dir, error) || error)
    return absl::NotFoundError("Unable to recover Hugin artifacts outside an existing game directory");
  HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(game_dir));
  auto descriptor = lock_stitch_transactions(hm::game_storage::StateDirectory(game_dir), wait);
  if (!descriptor.ok())
    return descriptor.status();
  auto lock = std::unique_ptr<ArtifactLock>(new ArtifactLock(*descriptor));
  // Selection promotion nests the rink/config transaction inside the stitch
  // journal. Recover that inner transaction first so an AWAITING_CONFIG
  // stitch journal never decides from a config rename that the rink journal
  // would subsequently roll back.
  auto config_transaction =
      wait ? GameConfigTransactionLock::Acquire(game_dir) : GameConfigTransactionLock::TryAcquire(game_dir);
  if (!config_transaction.ok())
    return config_transaction.status();
  auto recovery = recover_stitch_transactions_locked(game_dir);
  if (!recovery.ok())
    return recovery;
  return std::move(lock);
}

absl::Status HuginProject::Recover(const fs::path& game_dir) {
  auto lock = RecoverAndLock(game_dir);
  return lock.ok() ? absl::OkStatus() : lock.status();
}

absl::Status HuginProject::NormalizeNonaCoordinateMaps(const fs::path& directory) {
  return normalize_nona_coordinate_maps(directory, {true, true}, {});
}

absl::Status HuginProject::NormalizeEnblendMask(
    const fs::path& mask_path,
    const fs::path& seam_path,
    int canvas_width,
    int canvas_height) {
  return normalize_enblend_mask(mask_path, seam_path, canvas_width, canvas_height);
}

absl::Status HuginProject::ValidateAndNormalizeSeam(const fs::path& seam_path, int canvas_width, int canvas_height) {
  return validate_and_normalize_seam(seam_path, canvas_width, canvas_height);
}

absl::Status HuginProject::ValidateAndNormalizeSeam(
    const fs::path& seam_path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height) {
  const double scale = static_cast<double>(effective_canvas_width) / static_cast<double>(native_canvas_width);
  return validate_and_normalize_seam(
      seam_path, native_canvas_width, native_canvas_height, effective_canvas_width, effective_canvas_height, scale);
}

absl::Status HuginProject::ValidateAndNormalizeSeam(
    const fs::path& seam_path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height,
    double scale) {
  return validate_and_normalize_seam(
      seam_path, native_canvas_width, native_canvas_height, effective_canvas_width, effective_canvas_height, scale);
}

absl::Status HuginProject::NormalizeSeamLayout(const fs::path& seam_path, int canvas_width, int canvas_height) {
  if (canvas_width <= 0 || canvas_height <= 0)
    return absl::InvalidArgumentError("Seam canvas dimensions must be positive");
  auto layout = read_png_layout(seam_path);
  if (!layout.ok())
    return layout.status();
  if (layout->offset_x == 0 && layout->offset_y == 0 && layout->width == canvas_width &&
      layout->height == canvas_height) {
    return absl::OkStatus();
  }
  return validate_and_normalize_seam(seam_path, canvas_width, canvas_height);
}

uint64_t HuginProject::SeamDecodesForTesting() {
  return seam_decodes.load(std::memory_order_relaxed);
}

absl::Status HuginProject::ValidateSeamLayout(
    const fs::path& seam_path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height) {
  auto layout = validated_seam_layout(
      seam_path, native_canvas_width, native_canvas_height, effective_canvas_width, effective_canvas_height);
  return layout.ok() ? absl::OkStatus() : layout.status();
}

absl::Status HuginProject::ValidateSeamForConfiguredArtifacts(
    const fs::path& seam_path,
    int native_canvas_width,
    int native_canvas_height,
    int effective_canvas_width,
    int effective_canvas_height) {
  return validate_seam_for_configured_artifacts(
      seam_path, native_canvas_width, native_canvas_height, effective_canvas_width, effective_canvas_height);
}

absl::Status HuginProject::RepairCroppedSeam(
    const fs::path& seam_path,
    int effective_canvas_width,
    int effective_canvas_height,
    double scale) {
  const auto directory = seam_path.parent_path();
  struct stat metadata{};
  if (fresh_stitch_lstat(seam_path.c_str(), &metadata) != 0) {
    if (errno != ENOENT || fresh_stitch_lstat((directory / "mapping_0000.tif").c_str(), &metadata) != 0)
      return absl::InternalError("Unable to read permissions for the cropped seam repair");
  }
  if (!S_ISREG(metadata.st_mode))
    return absl::FailedPreconditionError("The cropped seam repair requires regular mapping and seam files");
  std::string pattern = (directory / ".seam_file.repair-XXXXXX.png").string();
  const int descriptor = ::mkstemps(pattern.data(), 4);
  if (descriptor < 0)
    return absl::InternalError("Unable to create cropped seam repair file");
  const fs::path temporary(pattern);
  struct RemoveTemporary {
    const fs::path& path;
    ~RemoveTemporary() {
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } cleanup{temporary};
  if (::close(descriptor) != 0)
    return absl::InternalError("Unable to close the cropped seam repair file");
  try {
    std::pair<int, int> canvas;
    HM_ASSIGN_OR_RETURN(canvas, measure_staged_remap_canvas(directory, std::nullopt));
    HM_RETURN_IF_ERROR(write_crop_seam(temporary, false, {}));
    HM_RETURN_IF_ERROR(validate_and_normalize_seam(
        temporary, canvas.first, canvas.second, effective_canvas_width, effective_canvas_height, scale));
  } catch (const cv::Exception& error) {
    return absl::ResourceExhaustedError("Unable to repair cropped seam: " + std::string(error.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the cropped seam repair");
  }
  if (::chmod(temporary.c_str(), metadata.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)) != 0)
    return absl::InternalError("Unable to set permissions on the cropped seam repair file");
  HM_RETURN_IF_ERROR(fsync_stitch_path(temporary));
  std::error_code error;
  fs::rename(temporary, seam_path, error);
  if (error)
    return absl::InternalError("Cannot publish repaired cropped seam: " + error.message());
  return fsync_stitch_path(directory, true);
}

absl::StatusOr<std::string> HuginProject::GenerationId(const fs::path& game_dir, const ArtifactLock&) {
  return stitch_artifact_generation_id_locked(game_dir);
}

absl::StatusOr<std::optional<HuginProject::CanvasProvenance>> HuginProject::ReadCanvasProvenance(
    const fs::path& game_dir,
    const ArtifactLock&) {
  return ReadCanvasProvenanceLocked(game_dir);
}

absl::StatusOr<std::optional<HuginProject::CanvasProvenance>> HuginProject::ReadCanvasProvenanceLocked(
    const fs::path& game_dir) {
  return ReadCanvasProvenanceAtDirectory(hm::game_storage::StateDirectory(game_dir));
}

absl::StatusOr<std::optional<HuginProject::CanvasProvenance>> HuginProject::ReadCanvasProvenanceAtDirectory(
    const fs::path& directory) {
  const fs::path path = directory / kStitchCanvasProvenanceArtifact;
  struct stat metadata{};
  if (fresh_stitch_lstat(path.c_str(), &metadata) != 0) {
    if (errno == ENOENT)
      return std::nullopt;
    return absl::InternalError("Unable to inspect stitching canvas provenance: " + std::string(std::strerror(errno)));
  }
  if (!S_ISREG(metadata.st_mode))
    return absl::FailedPreconditionError("Stitching canvas provenance must be a regular file: " + path.string());
  auto contents = read_bounded_hugin_file(path, 64 * 1024);
  if (!contents.ok())
    return contents.status();
  CanvasProvenance provenance;
  HM_ASSIGN_OR_RETURN(provenance, parse_canvas_provenance(*contents));
  return provenance;
}

absl::StatusOr<std::string> HuginProject::InsertControlPoints(
    const std::string& pto,
    const std::vector<FeatureMatch>& matches,
    size_t minimum_control_points) {
  if (matches.size() < minimum_control_points) {
    return absl::FailedPreconditionError(
        "Feature matcher produced " + std::to_string(matches.size()) + ", fewer than the required " +
        std::to_string(minimum_control_points) + " control points");
  }
  std::ostringstream points;
  points.imbue(std::locale::classic());
  points << std::setprecision(std::numeric_limits<float>::max_digits10);
  for (const FeatureMatch& match : matches) {
    if (!std::isfinite(match.left.x) || !std::isfinite(match.left.y) || !std::isfinite(match.right.x) ||
        !std::isfinite(match.right.y) || match.left.x < 0.0f || match.left.y < 0.0f || match.right.x < 0.0f ||
        match.right.y < 0.0f) {
      return absl::InvalidArgumentError("Control points must contain finite non-negative coordinates");
    }
    points << "c n0 N1 x" << match.left.x << " y" << match.left.y << " X" << match.right.x << " Y" << match.right.y
           << " t0\n";
  }

  std::istringstream input(pto);
  std::ostringstream output;
  std::string line;
  bool marker_seen = false;
  while (std::getline(input, line)) {
    if (line.rfind("c ", 0) == 0)
      continue;
    output << line << '\n';
    if (!marker_seen && line == "# control points") {
      output << points.str();
      marker_seen = true;
    }
  }
  if (!marker_seen)
    return absl::InvalidArgumentError("Hugin PTO has no control-point marker");
  return output.str();
}

absl::StatusOr<std::pair<size_t, size_t>> HuginProject::ParseCanvasSize(const std::string& pto) {
  static const std::regex width_pattern(R"((?:^|[[:space:]])w([0-9]+)(?:[[:space:]]|$))");
  static const std::regex height_pattern(R"((?:^|[[:space:]])h([0-9]+)(?:[[:space:]]|$))");
  std::istringstream input(pto);
  std::string line;
  while (std::getline(input, line)) {
    if (line.rfind("p ", 0) != 0)
      continue;
    std::smatch width_match;
    std::smatch height_match;
    if (!std::regex_search(line, width_match, width_pattern) ||
        !std::regex_search(line, height_match, height_pattern)) {
      return absl::InvalidArgumentError("Hugin panorama line has no valid canvas dimensions");
    }
    try {
      const size_t width = std::stoull(width_match[1].str());
      const size_t height = std::stoull(height_match[1].str());
      if (width == 0 || height == 0)
        throw std::out_of_range("zero canvas");
      return std::make_pair(width, height);
    } catch (const std::exception&) {
      return absl::InvalidArgumentError("Hugin panorama canvas dimensions are invalid");
    }
  }
  return absl::InvalidArgumentError("Hugin PTO has no panorama line");
}

absl::StatusOr<int> HuginProject::ParseProjection(const std::string& pto) {
  std::istringstream input(pto);
  std::string line;
  while (std::getline(input, line)) {
    if (line.rfind("p ", 0) != 0)
      continue;
    std::istringstream tokens(line);
    std::string token;
    while (tokens >> token) {
      if (token.size() < 2 || token[0] != 'f')
        continue;
      try {
        size_t parsed = 0;
        const int projection = std::stoi(token.substr(1), &parsed);
        if (parsed == token.size() - 1 && projection >= 0)
          return projection;
      } catch (const std::exception&) {
        continue;
      }
    }
    return absl::InvalidArgumentError("Hugin panorama line has no valid projection");
  }
  return absl::InvalidArgumentError("Hugin PTO has no panorama line");
}

absl::StatusOr<double> HuginProject::ParseHorizontalFov(const std::string& pto) {
  std::istringstream input(pto);
  std::string line;
  while (std::getline(input, line)) {
    if (line.rfind("p ", 0) != 0)
      continue;
    std::istringstream tokens(line);
    std::string token;
    while (tokens >> token) {
      if (token.size() < 2 || token[0] != 'v')
        continue;
      try {
        size_t parsed = 0;
        const double horizontal_fov = std::stod(token.substr(1), &parsed);
        if (parsed == token.size() - 1 && std::isfinite(horizontal_fov) && horizontal_fov > 0.0 &&
            horizontal_fov <= 360.0) {
          return horizontal_fov;
        }
      } catch (const std::exception&) {
        continue;
      }
    }
    return absl::InvalidArgumentError("Hugin panorama line has no valid horizontal field of view");
  }
  return absl::InvalidArgumentError("Hugin PTO has no panorama line");
}

absl::Status HuginProject::ApplyProjection(
    const fs::path& staging_directory,
    StitchProjection selected_projection,
    const std::function<bool()>& is_cancelled) {
  return ApplyProjection(
      staging_directory, selected_projection, DefaultStitchProjectionParameters(selected_projection), is_cancelled);
}

absl::Status HuginProject::ApplyProjection(
    const fs::path& staging_directory,
    StitchProjection selected_projection,
    const std::vector<double>& projection_parameters,
    const std::function<bool()>& is_cancelled) {
  StitchProjectionFraming framing;
  framing.auto_fov = true;
  framing.auto_canvas = true;
  framing.auto_crop = true;
  return ApplyProjection(staging_directory, selected_projection, projection_parameters, framing, is_cancelled);
}

absl::StatusOr<std::string> HuginProject::ResolveExecutable(
    const std::string& override_name,
    const std::string& executable_name) {
  return executable(override_name.c_str(), executable_name.c_str());
}

absl::StatusOr<std::vector<std::string>> HuginProject::ProjectionPanoModifyArguments(
    StitchProjection selected_projection,
    const std::vector<double>& projection_parameters,
    const StitchProjectionFraming& projection_framing,
    const std::string& output_path,
    const std::string& input_path) {
  const auto& projection_info = StitchProjectionDetails(selected_projection);
  const std::vector<double> effective_projection_parameters =
      projection_parameters.empty() ? DefaultStitchProjectionParameters(selected_projection) : projection_parameters;
  HM_RETURN_IF_ERROR(ValidateStitchProjectionParameters(selected_projection, effective_projection_parameters));
  HM_RETURN_IF_ERROR(
      ValidateStitchProjectionFraming(selected_projection, effective_projection_parameters, projection_framing));
  if (output_path.empty() || input_path.empty())
    return absl::InvalidArgumentError("pano_modify projection input and output paths must not be empty");

  std::vector<std::string> arguments = {"--projection=" + std::to_string(projection_info.hugin_projection)};
  if (!effective_projection_parameters.empty()) {
    arguments.emplace_back(
        "--projection-parameter=" + FormatStitchProjectionParameters(effective_projection_parameters, ' '));
  }
  if (projection_framing.rotation_degrees != StitchProjectionFraming{}.rotation_degrees) {
    std::ostringstream rotation;
    rotation.imbue(std::locale::classic());
    rotation << std::setprecision(std::numeric_limits<double>::max_digits10);
    rotation << projection_framing.rotation_degrees[0] << ',' << projection_framing.rotation_degrees[1] << ','
             << projection_framing.rotation_degrees[2];
    arguments.emplace_back("--rotate=" + rotation.str());
  }
  if (projection_framing.auto_fov) {
    arguments.emplace_back("--fov=AUTO");
  } else {
    std::ostringstream configured_fov;
    configured_fov.imbue(std::locale::classic());
    configured_fov << std::setprecision(std::numeric_limits<double>::max_digits10) << projection_framing.horizontal_fov;
    arguments.emplace_back("--fov=" + configured_fov.str());
  }
  if (projection_framing.auto_canvas)
    arguments.emplace_back("--canvas=AUTO");
  std::ostringstream crop;
  crop.imbue(std::locale::classic());
  crop << std::setprecision(std::numeric_limits<double>::max_digits10);
  for (size_t index = 0; index < projection_framing.crop.size(); ++index)
    crop << (index == 0 ? "" : ",") << 100.0 * projection_framing.crop[index];
  arguments.emplace_back("--crop=" + crop.str() + "%");
  arguments.emplace_back("--output=" + output_path);
  arguments.emplace_back(input_path);
  return arguments;
}

absl::Status HuginProject::ApplyProjection(
    const fs::path& staging_directory,
    StitchProjection selected_projection,
    const std::vector<double>& projection_parameters,
    const StitchProjectionFraming& projection_framing,
    const std::function<bool()>& is_cancelled) {
  const auto& projection_info = StitchProjectionDetails(selected_projection);
  const std::vector<double> effective_projection_parameters =
      projection_parameters.empty() ? DefaultStitchProjectionParameters(selected_projection) : projection_parameters;
  const std::string projection_name = projection_info.display_name;
  HM_RETURN_IF_ERROR(ValidateStitchProjectionParameters(selected_projection, effective_projection_parameters));
  HM_RETURN_IF_ERROR(
      ValidateStitchProjectionFraming(selected_projection, effective_projection_parameters, projection_framing));
  if (is_cancelled && is_cancelled())
    return absl::CancelledError(projection_name + " remap generation cancelled before PTO conversion");

  const fs::path project_path = staging_directory / "autooptimiser_out.pto";
  auto original_project = read_file(project_path);
  if (!original_project.ok())
    return original_project.status();
  if (!ParseHorizontalFov(*original_project).ok())
    return absl::InvalidArgumentError("Optimized Hugin project has no valid horizontal field of view");
  auto pano_modify = executable("HM_PANO_MODIFY", "pano_modify");
  if (!pano_modify.ok())
    return pano_modify.status();
  const fs::path temporary_path = staging_directory / ".autooptimiser_out.projection.pto";
  std::error_code error;
  fs::remove(temporary_path, error);
  error.clear();
  struct RemoveTemporary {
    fs::path path;
    ~RemoveTemporary() {
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } cleanup{temporary_path};

  std::ostringstream configured_fov;
  configured_fov.imbue(std::locale::classic());
  configured_fov << std::setprecision(std::numeric_limits<double>::max_digits10) << projection_framing.horizontal_fov;
  auto validate_converted_project = [&]() -> absl::StatusOr<std::pair<size_t, size_t>> {
    HM_RETURN_IF_ERROR(validate_nonempty_file(temporary_path));
    auto converted_project = read_file(temporary_path);
    if (!converted_project.ok())
      return converted_project.status();
    auto projection = ParseProjection(*converted_project);
    if (!projection.ok() || *projection != projection_info.hugin_projection) {
      return absl::FailedPreconditionError(
          projection.ok() ? "pano_modify did not select requested " + projection_name + " projection"
                          : projection.status().ToString());
    }
    auto horizontal_fov = ParseHorizontalFov(*converted_project);
    if (!horizontal_fov.ok())
      return horizontal_fov.status();
    // pano_modify serializes panorama FOV values to three decimal places.
    // Accept only that representational rounding; larger differences still
    // indicate that Hugin clamped or otherwise changed the requested view.
    constexpr double kPtoFovRoundingTolerance = 0.000500001;
    if (!projection_framing.auto_fov &&
        std::abs(*horizontal_fov - projection_framing.horizontal_fov) > kPtoFovRoundingTolerance) {
      return absl::InvalidArgumentError(
          projection_name + " does not support the requested " + configured_fov.str() +
          "-degree horizontal FOV; Hugin selected " + std::to_string(*horizontal_fov) + " degrees instead");
    }
    auto canvas = ParseCanvasSize(*converted_project);
    if (!canvas.ok())
      return canvas.status();

    std::pair<size_t, size_t> effective_size = *canvas;
    static const std::regex crop_pattern(R"((?:^|[[:space:]])S([0-9]+),([0-9]+),([0-9]+),([0-9]+))");
    std::istringstream lines(*converted_project);
    std::string line;
    std::string panorama_line;
    bool crop_found = false;
    while (std::getline(lines, line)) {
      if (line.rfind("p ", 0) != 0)
        continue;
      panorama_line = line;
      std::smatch crop_match;
      if (std::regex_search(line, crop_match, crop_pattern)) {
        crop_found = true;
        try {
          const size_t left = std::stoull(crop_match[1].str());
          const size_t right = std::stoull(crop_match[2].str());
          const size_t top = std::stoull(crop_match[3].str());
          const size_t bottom = std::stoull(crop_match[4].str());
          if (left >= right || top >= bottom || right > canvas->first || bottom > canvas->second)
            return absl::FailedPreconditionError(projection_name + " PTO contains an invalid automatic crop rectangle");
          if (!projection_framing.auto_crop && projection_framing.crop != StitchProjectionFraming{}.crop) {
            const std::array<size_t, 4> edges{left, right, top, bottom};
            for (size_t index = 0; index < edges.size(); ++index) {
              const double dimension = index < 2 ? canvas->first : canvas->second;
              if (std::abs(static_cast<double>(edges[index]) - projection_framing.crop[index] * dimension) > 1.01)
                return absl::FailedPreconditionError("pano_modify did not preserve the requested crop");
            }
          }
          effective_size = {right - left, bottom - top};
        } catch (const std::exception&) {
          return absl::FailedPreconditionError(projection_name + " PTO contains an invalid automatic crop rectangle");
        }
      }
      break;
    }
    if (!projection_framing.auto_crop && projection_framing.crop != StitchProjectionFraming{}.crop && !crop_found)
      return absl::FailedPreconditionError("pano_modify omitted the requested crop");

    // Projection parameters are a standalone token on the panorama line.
    // Searching the full PTO for an unanchored `P"` also matches the end of
    // Hugin's common `r:CROP"` output-format token and consumes subsequent
    // lines as a bogus numeric parameter payload.
    static const std::regex parameter_pattern(R"((?:^|[[:space:]])P\"([^\"]*)\"(?:[[:space:]]|$))");
    std::smatch parameter_match;
    const bool has_parameters = std::regex_search(panorama_line, parameter_match, parameter_pattern);
    if (!effective_projection_parameters.empty() && !has_parameters)
      return absl::FailedPreconditionError(projection_name + " PTO has no projection parameters");
    if (has_parameters) {
      std::istringstream parsed_parameters(parameter_match[1].str());
      parsed_parameters.imbue(std::locale::classic());
      std::vector<double> values;
      double value = 0.0;
      while (parsed_parameters >> value)
        values.push_back(value);
      if (!parsed_parameters.eof() || values.empty() ||
          std::any_of(values.begin(), values.end(), [](double item) { return !std::isfinite(item); })) {
        return absl::FailedPreconditionError(projection_name + " PTO contains invalid projection parameters");
      }
      if (!effective_projection_parameters.empty() &&
          (values.size() != effective_projection_parameters.size() ||
           !std::equal(
               values.begin(), values.end(), effective_projection_parameters.begin(), [](double lhs, double rhs) {
                 return std::abs(lhs - rhs) <= 1e-9;
               }))) {
        return absl::FailedPreconditionError(
            "pano_modify did not preserve requested " + projection_name + " parameters");
      }
    }
    return effective_size;
  };

  auto projection_arguments = ProjectionPanoModifyArguments(
      selected_projection,
      effective_projection_parameters,
      projection_framing,
      temporary_path.filename().string(),
      project_path.filename().string());
  if (!projection_arguments.ok())
    return projection_arguments.status();
  std::vector<std::string> command{*pano_modify};
  command.insert(command.end(), projection_arguments->begin(), projection_arguments->end());
  HM_RETURN_IF_ERROR(run_checked(command, staging_directory, nullptr, is_cancelled));
  auto validated_project = validate_converted_project();
  if (!validated_project.ok())
    return validated_project.status();
  if (is_cancelled && is_cancelled())
    return absl::CancelledError(projection_name + " remap generation cancelled before PTO publication");
  fs::rename(temporary_path, project_path, error);
  if (error)
    return absl::InternalError("Unable to install " + projection_name + " PTO in staging: " + error.message());
  return absl::OkStatus();
}

absl::StatusOr<HuginProject::CameraPose> HuginProject::ParseCameraPose(const std::string& pto, size_t image_index) {
  std::istringstream input(pto);
  std::string line;
  size_t current_image = 0;
  while (std::getline(input, line)) {
    if (line.rfind("i ", 0) != 0)
      continue;
    if (current_image++ != image_index)
      continue;

    CameraPose pose{};
    bool found_roll = false;
    bool found_pitch = false;
    bool found_yaw = false;
    std::istringstream tokens(line);
    std::string token;
    while (tokens >> token) {
      if (token.size() < 2 || (token[0] != 'r' && token[0] != 'p' && token[0] != 'y') || token[1] == '=')
        continue;
      try {
        size_t parsed = 0;
        const double value = std::stod(token.substr(1), &parsed);
        if (parsed != token.size() - 1 || !std::isfinite(value))
          continue;
        if (token[0] == 'r') {
          pose.roll = value;
          found_roll = true;
        } else if (token[0] == 'p') {
          pose.pitch = value;
          found_pitch = true;
        } else {
          pose.yaw = value;
          found_yaw = true;
        }
      } catch (const std::exception&) {
        continue;
      }
    }
    if (!found_roll || !found_pitch || !found_yaw)
      return absl::InvalidArgumentError("Hugin image line has no finite roll/pitch/yaw pose");
    return pose;
  }
  return absl::InvalidArgumentError("Hugin PTO has no requested image line");
}

absl::Status HuginProject::ValidateReframeAlignment(
    const std::string& source_pto,
    const std::string& reframed_pto,
    const std::array<double, 3>& published_rotation,
    const std::array<double, 3>& desired_rotation) {
  // Validate angle bounds using the shared Hugin rotation convention.
  HM_RETURN_IF_ERROR(RinkLevelingRotationDelta(published_rotation, desired_rotation).status());
  AlignmentFields source;
  AlignmentFields reframed;
  HM_ASSIGN_OR_RETURN(source, read_alignment_fields(source_pto));
  HM_ASSIGN_OR_RETURN(reframed, read_alignment_fields(reframed_pto));
  if (source.control_points.size() != reframed.control_points.size())
    return absl::FailedPreconditionError("Reframing changed the solved control-point count");
  for (size_t index = 0; index < source.control_points.size(); ++index) {
    if (!equal_alignment_fields(source.control_points[index], reframed.control_points[index]))
      return absl::FailedPreconditionError("Reframing changed the solved control points");
  }
  const cv::Matx33d delta = alignment_rotation(desired_rotation) * alignment_rotation(published_rotation).t();
  std::array<cv::Matx33d, 2> source_poses;
  std::array<cv::Matx33d, 2> reframed_poses;
  for (size_t index = 0; index < source.images.size(); ++index) {
    CameraPose original;
    CameraPose transformed;
    HM_ASSIGN_OR_RETURN(original, ParseCameraPose(source_pto, index));
    HM_ASSIGN_OR_RETURN(transformed, ParseCameraPose(reframed_pto, index));
    source_poses[index] = alignment_rotation({original.yaw, original.pitch, original.roll});
    reframed_poses[index] = alignment_rotation({transformed.yaw, transformed.pitch, transformed.roll});
    // Hugin rewrites decimal Euler angles. This allows less than 0.00001
    // degrees of roundoff, without accepting a changed geometric solve.
    if (cv::norm(cv::Mat(reframed_poses[index] - delta * source_poses[index]), cv::NORM_INF) > 1e-7)
      return absl::FailedPreconditionError("Reframing did not apply the requested shared camera rotation");
    for (const char* key : {"r", "p", "y"}) {
      source.images[index].erase(key);
      reframed.images[index].erase(key);
    }
    if (!equal_alignment_fields(source.images[index], reframed.images[index]))
      return absl::FailedPreconditionError("Reframing changed camera images, lens parameters, or intrinsic geometry");
  }
  if (cv::norm(
          cv::Mat(source_poses[0].t() * source_poses[1] - reframed_poses[0].t() * reframed_poses[1]), cv::NORM_INF) >
      2e-7)
    return absl::FailedPreconditionError("Reframing changed the relative camera alignment");
  return absl::OkStatus();
}

absl::Status HuginProject::Configure(
    const fs::path& game_dir,
    const std::vector<FeatureMatch>& matches,
    const Options& options) {
  if (options.is_cancelled && options.is_cancelled()) {
    return absl::CancelledError("Hugin calibration cancelled before optimizer setup");
  }
  return Configure(
      game_dir,
      hm::game_storage::StateDirectory(game_dir) / "left.png",
      hm::game_storage::StateDirectory(game_dir) / "right.png",
      matches,
      options);
}

absl::Status HuginProject::ConfigureOnce(
    const fs::path& game_dir,
    const fs::path& left_image,
    const fs::path& right_image,
    const std::vector<FeatureMatch>& matches,
    const Options& options,
    bool* stand_ins_refused) {
  if (options.is_cancelled && options.is_cancelled()) {
    return absl::CancelledError("Hugin calibration cancelled before optimizer setup");
  }
  if (!std::isfinite(options.horizontal_fov) || options.horizontal_fov <= 0.0 || options.horizontal_fov >= 360.0) {
    return absl::InvalidArgumentError("Hugin horizontal field of view must be between 0 and 360 degrees");
  }
  if (!std::isfinite(options.vertical_fov) || options.vertical_fov <= 0.0 || options.vertical_fov > 180.0) {
    return absl::InvalidArgumentError("Camera vertical field of view must be between 0 and 180 degrees");
  }
  HM_RETURN_IF_ERROR(ValidateStitchInputLens(options.input_lens));
  if (options.input_cameras.empty() == options.ordered_input_cameras.has_value())
    return absl::InvalidArgumentError("Independent input optics require a source-bound camera order");
  if (options.ordered_input_cameras)
    for (const auto& camera : *options.ordered_input_cameras)
      HM_RETURN_IF_ERROR(ValidateStitchCameraOptics(camera));
  const StitchCameraSelection camera_selection{
      options.camera_configuration,
      options.horizontal_fov,
      options.vertical_fov,
      options.input_lens,
      {},
      {},
      options.input_cameras};
  if (camera_selection.requires_lens_mapping() && options.mapping_backend != MappingBackend::kNona)
    return absl::InvalidArgumentError("Input lens correction requires the NONA mapping backend");
  if (camera_selection.requires_lens_mapping() && options.akaze_calibration.left.has_value())
    return absl::InvalidArgumentError("Input lens correction cannot also use rectified AKAZE lens profiles");
  if (options.camera_configuration.empty())
    return absl::InvalidArgumentError("Camera configuration identifier must not be empty");
  if (options.projection.has_value())
    HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(options.mapping_backend, *options.projection));
  if (options.mapping_backend == MappingBackend::kNona && options.akaze_calibration.left.has_value()) {
    return absl::InvalidArgumentError(
        "Calibrated AKAZE control points are rectified and require an OpenCV mapping backend; NONA does not consume "
        "the GoPro KB4 lens profile");
  }
  const size_t minimum_usable_matches = options.control_point_matcher == ControlPointMatcher::kAkazeHamming &&
          options.mapping_backend != MappingBackend::kNona
      ? 6
      : kMinimumCalibrationControlPoints;
  if (matches.size() < minimum_usable_matches) {
    return absl::FailedPreconditionError("Insufficient control points for Hugin optimization");
  }
  if (options.mapping_backend == MappingBackend::kNona && !options.run_autooptimizer) {
    return absl::InvalidArgumentError(
        "The NONA mapping backend requires stitching.run_autooptimizer=true; choose opencv-magsac or "
        "opencv-affine-ransac to calibrate without Hugin autooptimization");
  }
  // Before the project is made and the operator is asked anything. Configure still waits for
  // images that are being written before it returns this status, as for any pass that ends here.
  HM_RETURN_IF_ERROR(refuse_unknown_render_switches(options.mapping_backend, options.canvas_renderer));
  StitchProjectionFraming effective_projection_framing = options.projection_framing;
  std::optional<StitchingBackendChoices> effective_expected_backend_choices = options.expected_backend_choices;
  // Images that are still being written have two small files standing in for them until
  // something opens an image: see Options::image_stand_ins. Without stand-ins the images are
  // waited for here.
  const bool stand_ins =
      options.await_images && !options.image_stand_ins[0].empty() && !options.image_stand_ins[1].empty();
  if (options.await_images && !stand_ins)
    HM_RETURN_IF_ERROR(options.await_images());
  const std::array<fs::path, 2> images{left_image, right_image};
  for (const fs::path& image : stand_ins ? options.image_stand_ins : images) {
    auto status = validate_nonempty_file(image);
    if (!status.ok())
      return status;
  }
  if (options.progress) {
    // scripts/calibration_timeline.py ends the phase of the solve's stills at this record, which it knows by a
    // message that begins "Preparing": both messages have to keep beginning so.
    options.progress(
        "optimizer",
        "started",
        options.mapping_backend == MappingBackend::kNona && options.run_autooptimizer
            ? "Preparing and running panorama optimizer (autooptimiser)"
            : "Preparing Hugin project without panorama optimization");
  }
  auto transaction_lock = RecoverAndLock(game_dir);
  if (!transaction_lock.ok())
    return transaction_lock.status();
  {
    auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!config_lock.ok())
      return config_lock.status();
    HM_RETURN_IF_ERROR(validate_no_reframe_request_locked(game_dir));
  }

  fs::path staging;
  auto staging_result = make_staging_directory(game_dir);
  if (!staging_result.ok())
    return staging_result.status();
  staging = *staging_result;
  struct Cleanup {
    fs::path path;
    // Waits for a solve's image writers. ExifTool, which tags an image, starts with every file
    // this process has open without close-on-exec at that moment, a project being written here
    // among them, and keeps it until it exits; a directory on NFS cannot be removed around a file
    // that a process holds.
    std::function<absl::Status()> settle;
    bool prepared{false};
    ~Cleanup() {
      if (prepared)
        return;
      if (settle)
        (void)settle();
      (void)remove_owned_directory(path, "journal_version", "2\n");
    }
  } cleanup{staging, options.await_images};

  std::error_code error;
  const std::array<fs::path, 2> staged{staging / "left.png", staging / "right.png"};
  const std::array<const char*, 2> roles{"left", "right"};
  // Both images, or their stand-ins, which are copied: the images take their place later. The
  // record says which, and whether the images went in as second names, both of them, or as copies.
  // `second_name` keeps which of the two staged files is a second name of the caller's image.
  std::array<bool, 2> second_name{};
  const auto stage = [&](const std::array<fs::path, 2>& files, bool scratch, const char* copied) -> absl::Status {
    hm::ScopedStepTimer timer("calibration", "frame-stage");
    for (size_t camera = 0; camera < files.size(); ++camera)
      HM_RETURN_IF_ERROR(stage_image(files[camera], staged[camera], scratch, roles[camera], &second_name[camera]));
    timer.set_detail(second_name[0] && second_name[1] ? "linked" : copied);
    return absl::OkStatus();
  };
  HM_RETURN_IF_ERROR(
      stand_ins ? stage(options.image_stand_ins, false, "stand-ins")
                : stage(images, options.images_are_scratch, "copied"));

  auto pto_gen = executable("HM_PTO_GEN", "pto_gen");
  if (!pto_gen.ok())
    return pto_gen.status();

  std::ostringstream fov;
  fov.imbue(std::locale::classic());
  fov << std::setprecision(17) << options.horizontal_fov;
  // Source optics and output projection are independent. Keep rectilinear as
  // the legacy default, and let wide-angle recordings select a fisheye lens.
  const auto run_pto_gen = [&](const char* output) {
    return run_checked(
        {*pto_gen,
         "-p",
         std::to_string(StitchInputLensProjection(options.input_lens)),
         "-o",
         output,
         "-f",
         fov.str(),
         "left.png",
         "right.png"},
        staging,
        nullptr,
        options.is_cancelled);
  };
  auto status = run_pto_gen("hm_project.pto");
  if (!status.ok()) {
    // The tool may read more of an image than a stand-in holds: the images themselves decide.
    *stand_ins_refused = stand_ins && !absl::IsCancelled(status);
    return status;
  }
  auto project = read_file(staging / "hm_project.pto");
  if (!project.ok())
    return project.status();
  // Puts the images themselves where their stand-ins are, once: before anything opens an image
  // file, and before publication.
  bool images_staged = !stand_ins;
  const auto stage_images = [&]() -> absl::Status {
    if (images_staged)
      return absl::OkStatus();
    {
      // How long the attempt had to wait for its images: nothing, where they were written first.
      hm::ScopedStepTimer timer("calibration", "frame-await");
      HM_RETURN_IF_ERROR(options.await_images());
    }
    // The dependency check reads an image newer than hm_project.pto as one that was replaced
    // after the project was made from it. This project was made from the stand-in, which is
    // what pto_gen reads of the image, so the image is staged with the stand-in's time.
    std::array<struct timespec, 2> stand_in_times{};
    for (size_t camera = 0; camera < images.size(); ++camera) {
      HM_RETURN_IF_ERROR(validate_nonempty_file(images[camera]));
      struct stat stand_in{};
      if (::stat(staged[camera].c_str(), &stand_in) != 0)
        return absl::InternalError("Unable to inspect staged image stand-in: " + std::string(std::strerror(errno)));
      stand_in_times[camera] = stand_in.st_mtim;
    }
    HM_RETURN_IF_ERROR(stage(images, options.images_are_scratch, "copied"));
    for (size_t camera = 0; camera < images.size(); ++camera) {
      const struct timespec times[2] = {{0, UTIME_OMIT}, stand_in_times[camera]};
      if (::utimensat(AT_FDCWD, staged[camera].c_str(), times, 0) != 0) {
        // Only a file's owner may set its time, and on some mounts the owner the kernel sees is
        // not this process. A pass from the images makes its project after them and dates nothing.
        *stand_ins_refused = true;
        return absl::InternalError("Unable to date staged image: " + std::string(std::strerror(errno)));
      }
    }
    // The project pto_gen makes of the images themselves has to be the one it made of their
    // stand-ins, byte for byte: everything since was derived from that one.
    const char* const check = ".hm_project.images.pto";
    HM_RETURN_IF_ERROR(run_pto_gen(check));
    const auto from_images = read_file(staging / check);
    std::error_code ignored;
    fs::remove(staging / check, ignored);
    if (!from_images.ok() || *from_images != *project) {
      *stand_ins_refused = true;
      return absl::AbortedError("pto_gen made another project from the camera images than from their stand-ins");
    }
    images_staged = true;
    return absl::OkStatus();
  };
  auto with_points = InsertControlPoints(*project, matches, minimum_usable_matches);
  if (!with_points.ok())
    return with_points.status();
  auto with_lens = options.ordered_input_cameras ? ApplyStitchInputCameras(*with_points, *options.ordered_input_cameras)
                                                 : ApplyStitchInputLens(*with_points, options.input_lens);
  if (!with_lens.ok())
    return with_lens.status();
  status = write_file(staging / "hm_project.pto", *with_lens);
  if (!status.ok())
    return status;

  if (options.mapping_backend == MappingBackend::kNona && options.run_autooptimizer) {
    auto autooptimiser = executable("HM_AUTOOPTIMISER", "autooptimiser");
    if (!autooptimiser.ok())
      return autooptimiser.status();
    bool collapsed = false;
    status = run_autooptimiser(*autooptimiser, staging, options, &collapsed);
    if (collapsed) {
      const auto inliers = pinhole_matches(staging, options, matches);
      if (inliers.size() >= minimum_usable_matches) {
        std::cerr << "Automatic lens fit collapsed. Retrying with fixed centers and independent horizontal FOVs using "
                  << inliers.size() << " of " << matches.size() << " control points.\n";
        // Always start from pto_gen, never the rejected offsets. Publish the
        // exact project and control points that the successful solve used.
        std::string retry;
        HM_ASSIGN_OR_RETURN(retry, InsertControlPoints(*project, inliers, minimum_usable_matches));
        HM_ASSIGN_OR_RETURN(retry, ApplyStitchInputCameras(retry, *options.ordered_input_cameras, LensFit::kPinhole));
        HM_RETURN_IF_ERROR(write_file(staging / "hm_project.pto", retry));
        if (!fs::remove(staging / "autooptimiser_out.pto", error))
          return absl::InternalError("Unable to discard the rejected Hugin solution: " + error.message());
        status = run_autooptimiser(*autooptimiser, staging, options, &collapsed);
      }
    }
    if (!status.ok())
      return status;
    if (options.alignment_complete)
      options.alignment_complete();
    if (options.progress)
      options.progress("optimizer", "complete", "Panorama alignment optimized");
  } else {
    fs::copy_file(
        staging / "hm_project.pto", staging / "autooptimiser_out.pto", fs::copy_options::overwrite_existing, error);
    if (error)
      return absl::InternalError("Unable to copy native OpenCV project file: " + error.message());
    if (options.progress) {
      options.progress(
          "optimizer",
          "complete",
          options.mapping_backend == MappingBackend::kNona
              ? "Panorama optimizer disabled; using the generated Hugin project"
              : "Panorama optimizer disabled; native OpenCV mapping does not require Hugin optimization");
    }
  }
  const fs::path aligned_project_path = staging / ".autooptimiser_out.aligned.pto";
  if (options.mapping_backend == MappingBackend::kNona && options.projection.has_value() &&
      (options.select_leveling || options.select_crop)) {
    fs::copy_file(staging / "autooptimiser_out.pto", aligned_project_path, fs::copy_options::overwrite_existing, error);
    if (error)
      return absl::InternalError("Unable to preserve the aligned Hugin project for rink leveling: " + error.message());
  }
  if (options.mapping_backend == MappingBackend::kNona && options.projection.has_value()) {
    if (options.progress) {
      options.progress(
          "projection",
          "started",
          "Applying " + std::string(StitchProjectionDetails(*options.projection).display_name) + " projection");
    }
    HM_RETURN_IF_ERROR(ApplyProjection(
        staging,
        *options.projection,
        options.projection_parameters,
        effective_projection_framing,
        options.is_cancelled));
    if (options.progress)
      options.progress("projection", "complete", "Projection-aware canvas and crop are ready");
  }
  if (options.mapping_backend == MappingBackend::kNona && options.projection.has_value() && options.select_leveling) {
    // The leveling dialog reads both images.
    HM_RETURN_IF_ERROR(stage_images());
    if (options.progress)
      options.progress("leveling", "started", "Waiting for optional rink leveling");
    auto selected = options.select_leveling(staging, effective_projection_framing);
    if (!selected.ok())
      return selected.status();
    if (selected->has_value()) {
      const bool rotation_changed = **selected != effective_projection_framing.rotation_degrees;
      effective_projection_framing.rotation_degrees = **selected;
      effective_projection_framing.rotation_inherited = false;
      if (effective_expected_backend_choices.has_value())
        effective_expected_backend_choices->projection_framing = effective_projection_framing;
      if (rotation_changed) {
        fs::copy_file(
            aligned_project_path, staging / "autooptimiser_out.pto", fs::copy_options::overwrite_existing, error);
        if (error) {
          return absl::InternalError(
              "Unable to restore the aligned Hugin project after rink leveling: " + error.message());
        }
        HM_RETURN_IF_ERROR(ApplyProjection(
            staging,
            *options.projection,
            options.projection_parameters,
            effective_projection_framing,
            options.is_cancelled));
      }
    }
    if (options.progress) {
      options.progress(
          "leveling", "complete", selected->has_value() ? "Rink leveling angles selected" : "Rink leveling skipped");
    }
  }
  if (options.mapping_backend == MappingBackend::kNona && options.projection.has_value() && options.select_crop) {
    // So does the crop dialog.
    HM_RETURN_IF_ERROR(stage_images());
    auto selected = options.select_crop(staging, effective_projection_framing);
    if (!selected.ok())
      return selected.status();
    const bool changed = selected->auto_crop != effective_projection_framing.auto_crop ||
        selected->crop != effective_projection_framing.crop;
    effective_projection_framing.auto_crop = selected->auto_crop;
    effective_projection_framing.crop = selected->crop;
    if (effective_expected_backend_choices.has_value())
      effective_expected_backend_choices->projection_framing = effective_projection_framing;
    if (changed) {
      fs::copy_file(
          aligned_project_path, staging / "autooptimiser_out.pto", fs::copy_options::overwrite_existing, error);
      if (error)
        return absl::InternalError("Unable to restore alignment after crop selection: " + error.message());
      HM_RETURN_IF_ERROR(ApplyProjection(
          staging,
          *options.projection,
          options.projection_parameters,
          effective_projection_framing,
          options.is_cancelled));
    }
  }
  std::optional<PanoramaRendered> rendered;
  HM_RETURN_IF_ERROR(
      render_staged_project(staging, matches, options, effective_projection_framing, &rendered, stage_images));
  // Whatever the render read: nothing below sees a stand-in.
  HM_RETURN_IF_ERROR(stage_images());
  auto config_transaction = GameConfigTransactionLock::Acquire(game_dir);
  if (!config_transaction.ok())
    return config_transaction.status();
  HM_RETURN_IF_ERROR(validate_no_reframe_request_locked(game_dir));
  status = validate_no_pending_live_stitched_output_authorization_file_locked(
      hm::game_storage::StateDirectory(game_dir) / "config.yaml");
  if (!status.ok())
    return status;
  if (!options.expected_invalidation_id.empty()) {
    status = validate_pending_stitching_invalidation_file_locked(
        hm::game_storage::StateDirectory(game_dir) / "config.yaml", options.expected_invalidation_id);
    if (!status.ok())
      return status;
    if (effective_expected_backend_choices.has_value()) {
      status = validate_stitching_backend_generation_file_locked(
          hm::game_storage::StateDirectory(game_dir) / "config.yaml",
          options.expected_invalidation_id,
          *effective_expected_backend_choices);
      if (!status.ok())
        return status;
    }
  }
  std::optional<std::string> selected_config;
  try {
    const fs::path config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
    std::error_code error;
    const bool has_config = fs::exists(config_path, error);
    if (error)
      return absl::InternalError("Unable to inspect calibration frame selection: " + error.message());
    YAML::Node current_config = has_config ? YAML::LoadFile(config_path.string()) : YAML::Node();
    HM_RETURN_IF_ERROR(ValidateCalibrationCameraFingerprint(current_config, options.expected_camera_fingerprint));
    std::string current_selection;
    HM_ASSIGN_OR_RETURN(current_selection, player_frame_selection_fingerprint(current_config));
    // Compare even an ordinary worker's empty fingerprint: a newly added plan
    // also invalidates the generation that this worker just extracted.
    std::string current_manual;
    HM_ASSIGN_OR_RETURN(current_manual, manual_control_point_fingerprint(current_config));
    if (current_manual != options.manual_control_point_fingerprint)
      return absl::AbortedError("Manual control points changed before publication");
    if (current_selection != options.calibration_frame_selection_fingerprint)
      return absl::AbortedError("Calibration frame selection changed before publication");
    if (!current_selection.empty())
      HM_RETURN_IF_ERROR(validate_player_frame_selection_sources(current_config));
    if (!options.expected_invalidation_id.empty()) {
      // A solved generation is durable before downstream segmentation begins.
      // Cancelling rink-mask work must leave this exact alignment reusable.
      std::string project;
      HM_ASSIGN_OR_RETURN(project, ReadProject(staging / "autooptimiser_out.pto"));
      const std::string geometry = projection_crop_geometry(project, effective_projection_framing);
      if (geometry.empty())
        return absl::FailedPreconditionError("Solved project has no valid accepted crop geometry");
      write_projection_crop_review(current_config, geometry);
      clear_previous_calibration_geometry(current_config);
      YAML::Node calibration = current_config["hstream_ui"]["stitching_calibration"];
      calibration["status"] = "complete";
      calibration["rink_mask_status"] = "pending";
      calibration["artifacts_invalidated"] = true;
      calibration.remove("stale_from");
      calibration.remove("reframe");
      calibration.remove("review_pending");
      if (effective_expected_backend_choices.has_value()) {
        HM_RETURN_IF_ERROR(reserve_stitching_backend_generation_in_config(
            current_config, options.expected_invalidation_id, *effective_expected_backend_choices));
      }
      selected_config = YAML::Dump(current_config) + "\n";
      if (selected_config->size() > 16ULL * 1024ULL * 1024ULL)
        return absl::ResourceExhaustedError("Solved configuration exceeds the recovery journal limit");
    }
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Unable to validate calibration frame selection: " + std::string(error.what()));
  }
  if (selected_config.has_value()) {
    HM_RETURN_IF_ERROR(write_stitch_transaction_file(staging / "selection_config.yaml", *selected_config));
    HM_RETURN_IF_ERROR(fsync_stitch_path(staging, true));
  }
  if (options.is_cancelled && options.is_cancelled())
    return absl::CancelledError("Hugin calibration cancelled before publication");
  // Publication takes files that have one name each. A scratch image that was staged as a second
  // name gives its scratch name up here, ahead of everything a generation records of its files
  // and of the first rename: nothing changes a published file, in its link count or its change
  // time, once the transaction that published it has let the stitch lock go, and none shares a
  // file with a scratch directory that a stopped process left behind. No pass is given up from
  // here on, and an attempt that fails this late ends its solve, so nothing reads those names
  // again.
  for (size_t camera = 0; camera < images.size(); ++camera) {
    if (!second_name[camera])
      continue;
    fs::remove(images[camera], error);
    if (error) {
      return absl::InternalError(
          std::string("Unable to remove the scratch name of the staged ") + roles[camera] +
          " image: " + error.message());
    }
  }
  hm::ScopedStepTimer prepare_timer("calibration", "publish-prepare");
  auto prepared_publication = prepare_stitch_generation_publication(staging, game_dir);
  prepare_timer.Stop();
  if (!prepared_publication.ok())
    return prepared_publication.status();
  const std::string generation_id = prepared_publication->generation_id();
  const std::string fingerprint = prepared_publication->fingerprint();
  {
    hm::ScopedStepTimer timer("calibration", "publish-commit");
    status = publish_artifacts(staging, game_dir, *prepared_publication, &cleanup.prepared, selected_config);
  }
  // The artifact lock is still held: no loader can look at the sidecar before the offer is made.
  // Only a caller whose own load will take the images gets one.
  if (status.ok() && rendered.has_value() && rendered_images_requests > 0)
    OfferRenderedImages(generation_id, fingerprint, std::move(*rendered));
  if (status.ok() && options.progress)
    options.progress("canvas", "complete", "Stitch maps and panorama preview are ready");
  return status;
}

namespace {

absl::Status apply_panorama_content_crop(const fs::path& staging, const HuginProject::Options& options) {
  const auto& cancelled = options.is_cancelled;
  PanoramaCropMargins margins;
  HM_ASSIGN_OR_RETURN(margins, LoadPanoramaCropMargins(staging.parent_path()));
  const auto project = HuginProject::ReadProject(staging / "autooptimiser_out.pto");
  if (!project.ok())
    return project.status();
  const auto size = HuginProject::ParseCanvasSize(*project);
  if (!size.ok())
    return size.status();
  HM_RETURN_IF_ERROR(validate_decoded_dimensions(size->first, size->second, {}, "Uncropped panorama"));

  std::string modifier, nona;
  HM_ASSIGN_OR_RETURN(modifier, executable("HM_PANO_MODIFY", "pano_modify"));
  HM_ASSIGN_OR_RETURN(nona, executable("HM_NONA", "nona"));
  const cv::Size canvas(size->first, size->second);
  const double scale = std::min(1.0, 1600.0 / std::max(canvas.width, canvas.height));
  const std::string preview_size = std::to_string(std::max(1, cvRound(canvas.width * scale))) + "x" +
      std::to_string(std::max(1, cvRound(canvas.height * scale)));
  auto render = run_checked(
      {modifier, "--canvas=" + preview_size, "--crop=0,100,0,100%", "-o", ".crop-preview.pto", "autooptimiser_out.pto"},
      staging,
      nullptr,
      cancelled);
  if (render.ok()) {
    render = run_checked(
        {nona,
         "-m",
         "PNG",
         "-p",
         "UINT8",
         "--ignore-exposure",
         "--seam=hard",
         "-o",
         ".crop-preview.png",
         ".crop-preview.pto"},
        staging,
        nullptr,
        cancelled);
  }
  if (absl::IsCancelled(render))
    return render;
  cv::Mat preview;
  if (render.ok())
    preview = cv::imread((staging / ".crop-preview.png").string(), cv::IMREAD_COLOR);
  if (preview.empty()) {
    std::clog << "Panorama crop preview unavailable; keeping the full canvas. " << render << '\n';
    return absl::OkStatus();
  }
  PanoramaCropContent content;
  if (options.analyze_crop) {
    HM_ASSIGN_OR_RETURN(content, options.analyze_crop(staging, preview));
  } else {
    HM_ASSIGN_OR_RETURN(content, DetectPanoramaCropContent(preview, {}, cancelled));
  }
  if (content.reviewed_ice && !content.ice.empty()) {
    const auto path = staging / kPanoramaCropMaskArtifact;
    cv::Mat encoded = content.ice;
    if (!content.brush_edits.empty()) {
      const cv::Mat unused = cv::Mat::zeros(content.ice.size(), CV_8U);
      cv::merge(std::vector<cv::Mat>{content.ice, content.brush_edits, unused}, encoded);
    }
    if (!cv::imwrite(path.string(), encoded))
      return absl::InternalError("Cannot retain the reviewed panorama ice mask");
    HM_RETURN_IF_ERROR(fsync_stitch_path(path));
  }
  const auto bounds = PanoramaCropBounds(content, preview.size(), canvas, margins);
  if (bounds == std::array<int, 4>{0, canvas.width, 0, canvas.height})
    return absl::OkStatus();
  const std::string crop = std::to_string(bounds[0]) + "," + std::to_string(bounds[1]) + "," +
      std::to_string(bounds[2]) + "," + std::to_string(bounds[3]);
  HM_RETURN_IF_ERROR(run_checked(
      {modifier, "--crop=" + crop, "-o", ".content-cropped.pto", "autooptimiser_out.pto"},
      staging,
      nullptr,
      cancelled));
  const auto cropped = HuginProject::ReadProject(staging / ".content-cropped.pto");
  if (!cropped.ok())
    return cropped.status();
  if (bounds != std::array<int, 4>{0, canvas.width, 0, canvas.height}) {
    const std::regex expected("^p .*\\sS" + crop + "(\\s|$)");
    std::istringstream lines(*cropped);
    std::string line;
    while (std::getline(lines, line) && line.rfind("p ", 0) != 0) {
    }
    if (!std::regex_search(line, expected))
      return absl::FailedPreconditionError("Hugin did not retain the content crop");
  }
  return write_file(staging / "autooptimiser_out.pto", *cropped);
}

// HM_STITCH_ARTIFACT_FORMAT, HM_STITCH_VALIDATE_STAGED_FILES, HM_STITCH_HANDOFF and
// HM_STITCH_VERIFY_HANDOFF act on an in-process render and on what follows it: the form of its
// files, the validation of what it staged, and the hand-over to the stitcher's first load. An
// unknown value of one is an error, not a default: read as unset, or taken for a failed render
// that nona finishes, it would let a run that was meant to compare pass without comparing.
//
// ConfigureOnce and Reframe call this where they begin, before anything is solved and before the
// operator's dialogs. Every NONA solve and reframe whose renderer is the in-process one is
// refused on such a value, an Auto Crop solve included, although nona and enblend render it:
// what a project renders with is not settled where it begins, and a refusal there costs neither
// a solve nor an answered dialog. A solve or a reframe whose renderer is nona and enblend, and a
// solve with an OpenCV mapping backend, never read the four.
//
// The renderer is the one render_staged_project takes: the options' in a solve, the request's in
// a reframe.
absl::Status refuse_unknown_render_switches(MappingBackend mapping_backend, CanvasRenderer canvas_renderer) {
  if (mapping_backend != MappingBackend::kNona || canvas_renderer != CanvasRenderer::kNative)
    return absl::OkStatus();
  HM_RETURN_IF_ERROR(PanoramaArtifactFormatFromEnvironment().status());
  for (const char* name : {"HM_STITCH_VALIDATE_STAGED_FILES", "HM_STITCH_HANDOFF", "HM_STITCH_VERIFY_HANDOFF"})
    HM_RETURN_IF_ERROR(HuginProject::DiagnosticSwitch(name, false).status());
  return absl::OkStatus();
}

// A status message as one log line: an OpenCV error brings its own line breaks.
std::string one_line(std::string text) {
  for (char& character : text)
    if (character == '\n' || character == '\r')
      character = ' ';
  while (!text.empty() && text.back() == ' ')
    text.pop_back();
  return text;
}

// The status of a render the calibration recovered from, for its log line: the code's name in
// lower case and the message. The readers of the log take a line with a status code in upper case
// for what ended a calibration, and this status ended nothing. They are the failure synthesis
// (stitching/CalibrationFailure), the Stitching Experiments dialog's scan of a failed candidate's
// output (candidate_process_error) and the browser's calibration progress dialog. All three match
// case.
std::string recovered_status(const absl::Status& status) {
  std::string code = absl::StatusCodeToString(status.code());
  for (char& character : code)
    character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
  return code + ": " + one_line(std::string(status.message()));
}

// Maps, each camera's placement file, the seam and the panorama in one pass. A declined project
// is left without any of them for nona and enblend. The stills come from the caller's memory
// where it holds them, and from their files otherwise. `rendered` receives what the maps and the
// seam were encoded from.
absl::Status render_natively(
    const fs::path& staging,
    const HuginProject::Options& options,
    PanoramaRendered* rendered) {
  const auto& is_cancelled = options.is_cancelled;
  auto pano_trafo = executable("HM_PANO_TRAFO", "pano_trafo");
  if (!pano_trafo.ok())
    return PanoramaRenderDeclined(std::string(pano_trafo.status().message()));
  remove_mapping_outputs(staging);
  PanoramaArtifactOptions render;
  render.transform = PanoTrafoTransform(*pano_trafo, staging / "autooptimiser_out.pto", is_cancelled);
  render.stills = options.image_pixels;
  render.is_cancelled = is_cancelled;
  render.rendered = rendered;
  HM_RETURN_IF_ERROR(RenderPanoramaArtifacts(staging, render));
  return fsync_stitch_path(staging, true);
}

absl::Status render_staged_project(
    const fs::path& staging,
    const std::vector<FeatureMatch>& matches,
    const HuginProject::Options& options,
    const StitchProjectionFraming& effective_projection_framing,
    std::optional<PanoramaRendered>* rendered_images,
    const std::function<absl::Status()>& stage_images) {
  const auto stage = [&stage_images] { return stage_images ? stage_images() : absl::OkStatus(); };
  absl::Status status;
  std::error_code error;
  rendered_images->reset();
  // The generation the last offer belongs to is about to be replaced, and its images are as
  // large as the ones this render makes.
  withdraw_rendered_images();
  if (options.progress)
    options.progress("canvas", "started", "Building stitch maps and panorama preview");
  std::optional<double> output_scale;
  std::pair<size_t, size_t> source_canvas{0, 0};
  bool max_output_width_applied = false;
  bool max_canvas_dimension_applied = false;
  std::optional<std::string> pano_modify_path;
  auto fit_canvas = [&](size_t width, size_t height, double factor, double rounding_guard) -> absl::Status {
    (void)width;
    (void)height;
    const double incremental_scale = factor * rounding_guard;
    if (!pano_modify_path.has_value()) {
      auto pano_modify = executable("HM_PANO_MODIFY", "pano_modify");
      if (!pano_modify.ok())
        return pano_modify.status();
      pano_modify_path = *pano_modify;
    }
    auto scale_status = scale_optimized_canvas(*pano_modify_path, staging, incremental_scale, options.is_cancelled);
    if (!scale_status.ok())
      return scale_status;
    output_scale = output_scale.value_or(1.0) * incremental_scale;
    return absl::OkStatus();
  };
  auto fit_canvas_longest = [&](size_t width, size_t height, double rounding_guard) -> absl::Status {
    const size_t longest = std::max(width, height);
    const double factor = static_cast<double>(*options.max_canvas_dimension) / static_cast<double>(longest);
    max_canvas_dimension_applied = true;
    return fit_canvas(width, height, factor, rounding_guard);
  };
  auto fit_canvas_width = [&](size_t width, size_t height, double rounding_guard) -> absl::Status {
    if (!options.max_output_width.has_value() || *options.max_output_width == 0 || width <= *options.max_output_width)
      return absl::OkStatus();
    const double factor = static_cast<double>(*options.max_output_width) / static_cast<double>(width);
    max_output_width_applied = true;
    return fit_canvas(width, height, factor, rounding_guard);
  };
  // Nona can round cropped TIFF placement one pixel beyond the PTO canvas.
  const auto initial_rounding_guard = [](size_t limit) {
    return limit > 1 ? static_cast<double>(limit - 1) / static_cast<double>(limit) : 1.0;
  };
  if (options.mapping_backend != MappingBackend::kNona && output_scale.has_value()) {
    return absl::InvalidArgumentError("Native OpenCV mapping backends do not accept Hugin output scaling");
  }
  if (options.max_canvas_dimension.has_value() || options.max_output_width.has_value()) {
    auto optimized = read_file(staging / "autooptimiser_out.pto");
    if (!optimized.ok())
      return optimized.status();
    auto dimensions = HuginProject::ParseCanvasSize(*optimized);
    if (!dimensions.ok())
      return dimensions.status();
    source_canvas = *dimensions;
    if (options.mapping_backend == MappingBackend::kNona) {
      if (options.max_output_width.has_value() && dimensions->first > *options.max_output_width) {
        status =
            fit_canvas_width(dimensions->first, dimensions->second, initial_rounding_guard(*options.max_output_width));
        if (!status.ok())
          return status;
        optimized = read_file(staging / "autooptimiser_out.pto");
        if (!optimized.ok())
          return optimized.status();
        dimensions = HuginProject::ParseCanvasSize(*optimized);
        if (!dimensions.ok())
          return dimensions.status();
      }
      if (options.max_canvas_dimension.has_value()) {
        const size_t longest = std::max(dimensions->first, dimensions->second);
        if (longest > *options.max_canvas_dimension) {
          status = fit_canvas_longest(
              dimensions->first, dimensions->second, initial_rounding_guard(*options.max_canvas_dimension));
          if (!status.ok())
            return status;
        }
      }
    }
  }

  std::optional<int> sole_camera;
  std::optional<cv::Rect> crop;
  const bool content_crop = options.mapping_backend == MappingBackend::kNona && effective_projection_framing.auto_crop;
  bool rendered_natively = false;
  // What an in-process render encoded the staged maps and seam from.
  std::optional<PanoramaRendered> rendered;
  if (options.mapping_backend == MappingBackend::kNona) {
    // stitching.canvas_renderer, resolved by the caller: the in-process renderer, or nona and
    // enblend, the reference it is checked against, which are then the only ones tried.
    bool native = options.canvas_renderer == CanvasRenderer::kNative;
    // The renderer asks the environment for the form of its files, and what follows a native
    // render reads three switches. ConfigureOnce and Reframe refused an unknown value of any of
    // the four where they began (refuse_unknown_render_switches): an unknown form would
    // otherwise look like a failed render here and hand the project to nona.
    // A content crop pads its canvas with margins no camera covers and can leave a camera out.
    // nona and enblend keep that case.
    native = native && !content_crop;
    if (content_crop) {
      // Its preview is nona's, from the images.
      HM_RETURN_IF_ERROR(stage());
      HM_RETURN_IF_ERROR(apply_panorama_content_crop(staging, options));
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
      if (content_crop)
        HM_ASSIGN_OR_RETURN(crop, read_content_crop(staging));
      rendered_natively = false;
      rendered.reset();
      if (native) {
        // A renderer that was not handed both images decodes their files.
        if (options.image_pixels[0].empty() || options.image_pixels[1].empty())
          HM_RETURN_IF_ERROR(stage());
        status = render_natively(staging, options, &rendered.emplace());
        if (status.ok()) {
          rendered_natively = true;
        } else if (absl::IsCancelled(status)) {
          return status;
        } else if (IsPanoramaRenderDeclined(status)) {
          std::clog << "Native stitch render declined (" << one_line(std::string(status.message()))
                    << "); rendering with nona and enblend\n";
          native = false;
        } else {
          // The renderer is new, and nona and enblend are the reference: an error inside it must
          // not stop a calibration they can finish. Stills that cannot be read and a staging
          // directory that cannot be written fail that path as well, with its own message.
          std::clog << "Native stitch render failed (" << recovered_status(status)
                    << "); rendering with nona and enblend\n";
          // A render that fails removes its files; a failure after it would leave these two.
          for (const char* name : {"seam_file.png", "panorama.tif"})
            fs::remove(staging / name, error);
          error.clear();
          native = false;
        }
      }
      if (!rendered_natively) {
        rendered.reset();
        HM_RETURN_IF_ERROR(stage());
        auto nona = executable("HM_NONA", "nona");
        if (!nona.ok())
          return nona.status();
        status = run_nona(*nona, staging, crop, sole_camera, options.is_cancelled);
        if (!status.ok())
          return status;
      }
      bool mappings_valid = true;
      const auto& required_artifacts = required_stitch_artifact_names();
      for (size_t index = 2; index + 1 < required_artifacts.size(); ++index) {
        status = validate_nonempty_file(staging / required_artifacts[index]);
        if (!status.ok()) {
          mappings_valid = false;
          break;
        }
      }
      if (!mappings_valid)
        return status;
      if (!options.max_canvas_dimension.has_value() && !options.max_output_width.has_value())
        break;

      // Validate the actual TIFF placement canvas because nona's cropped remaps
      // are the contract hm-cupano loads at runtime.
      auto optimized = read_file(staging / "autooptimiser_out.pto");
      if (!optimized.ok())
        return optimized.status();
      auto dimensions = HuginProject::ParseCanvasSize(*optimized);
      if (!dimensions.ok())
        return dimensions.status();
      auto remap_canvas = measure_staged_remap_canvas(staging, std::nullopt);
      if (!remap_canvas.ok())
        return remap_canvas.status();
      // Nona's cropped TIFF placement canvas can round above the PTO canvas.
      // Record the equivalent unconstrained extent before applying a retry so
      // later compatibility checks distinguish caps that produce different
      // measured remap scales.
      const long double applied_scale = output_scale.value_or(1.0);
      if (!std::isfinite(static_cast<double>(applied_scale)) || applied_scale <= 0.0L)
        return absl::FailedPreconditionError("Invalid cumulative Hugin output scale");
      const auto unconstrained_extent = [&](int measured) {
        const long double unscaled = static_cast<long double>(measured) / applied_scale;
        return static_cast<size_t>(std::ceil(unscaled - 1e-12L));
      };
      if (attempt == 0) {
        source_canvas.first = std::max(source_canvas.first, unconstrained_extent(remap_canvas->first));
        source_canvas.second = std::max(source_canvas.second, unconstrained_extent(remap_canvas->second));
      }
      const bool width_ok = !options.max_output_width.has_value() ||
          static_cast<size_t>(remap_canvas->first) <= *options.max_output_width;
      const bool dimension_ok = !options.max_canvas_dimension.has_value() ||
          static_cast<size_t>(std::max(remap_canvas->first, remap_canvas->second)) <= *options.max_canvas_dimension;
      if (width_ok && dimension_ok)
        break;
      if (attempt == 2) {
        return absl::ResourceExhaustedError("Hugin mapping canvas still exceeds requested size after three attempts");
      }
      if (!width_ok) {
        status = fit_canvas_width(
            static_cast<size_t>(remap_canvas->first), static_cast<size_t>(remap_canvas->second), 0.999);
      } else {
        status = fit_canvas_longest(
            static_cast<size_t>(remap_canvas->first), static_cast<size_t>(remap_canvas->second), 0.999);
      }
      if (!status.ok())
        return status;
    }
  } else {
    HM_RETURN_IF_ERROR(stage());
    const cv::Mat left = cv::imread((staging / "left.png").string(), cv::IMREAD_COLOR);
    const cv::Mat right = cv::imread((staging / "right.png").string(), cv::IMREAD_COLOR);
    auto maps = CreateOpenCvMappingFiles(
        staging,
        left,
        right,
        matches,
        options.mapping_backend,
        options.max_canvas_dimension,
        options.max_output_width,
        options.akaze_calibration);
    if (!maps.ok())
      return maps.status();
    if (options.alignment_complete)
      options.alignment_complete();
    source_canvas = {maps->source_canvas_width, maps->source_canvas_height};
    max_output_width_applied = maps->max_output_width_applied;
    max_canvas_dimension_applied = maps->max_canvas_dimension_applied;
    std::cout << "OpenCV mapping backend " << MappingBackendName(options.mapping_backend) << " generated "
              << maps->canvas_width << "x" << maps->canvas_height << " canvas with " << maps->inlier_count
              << " fitted control points" << std::endl;
  }

  // The in-process renderer took the images from memory. What follows reads their files: the
  // provenance and the validators take the images' sizes from them, and publication their bytes.
  HM_RETURN_IF_ERROR(stage());

  // Enblend's preview/seam is required by default for both Hugin and native
  // OpenCV maps. The complete decoded artifact validator may create a hard-seam
  // fallback only when explicitly enabled for diagnostics.
  auto enblend = executable("HM_ENBLEND", "enblend");
  std::vector<std::string> blend_command;
  if (enblend.ok()) {
    blend_command = {*enblend, "-o", "panorama.tif"};
    if (crop) {
      blend_command.insert(
          blend_command.end(),
          {"-f",
           std::to_string(crop->width) + "x" + std::to_string(crop->height) + "+" + std::to_string(crop->x) + "+" +
               std::to_string(crop->y)});
    }
  }
  if (rendered_natively) {
    // The native renderer wrote the seam and the panorama with the maps.
  } else if (enblend.ok() && sole_camera) {
    blend_command.push_back(*sole_camera == 0 ? "mapping_0000.tif" : "mapping_0001.tif");
    status = run_checked(blend_command, staging, nullptr, options.is_cancelled, enblend_environment());
    if (!status.ok()) {
      if (absl::IsCancelled(status) || !hard_seam_fallback_enabled())
        return status;
      fs::remove(staging / "panorama.tif", error);
      if (error)
        return absl::InternalError("Cannot retire incomplete panorama preview: " + error.message());
    }
    HM_RETURN_IF_ERROR(write_crop_seam(staging / "seam_file.png", false, options.is_cancelled));
  } else if (enblend.ok()) {
    blend_command.insert(blend_command.end(), {"--save-masks=seam_file.tif", "mapping_0000.tif", "mapping_0001.tif"});
    status = run_checked(blend_command, staging, nullptr, options.is_cancelled, enblend_environment());
    if (status.ok()) {
      // Enblend can crop its mask more tightly than the output panorama. PNG
      // drops the explicit zero origin, making that crop indistinguishable from
      // a stale canvas. TIFF retains the placement; normalize those exact pixels.
      const auto canvas = measure_staged_remap_canvas(staging, std::nullopt);
      if (!canvas.ok())
        return canvas.status();
      const auto mask = staging / "seam_file.tif";
      const bool missing_mask = crop && !fs::exists(mask, error) && !error;
      if (!missing_mask) {
        status = fsync_stitch_path(mask);
        if (status.ok())
          status = normalize_enblend_mask(mask, staging / "seam_file.png", canvas->first, canvas->second, content_crop);
      }
      if (crop && status.ok()) {
        // Enblend skips mask generation when an image is redundant or the
        // cropped inputs do not overlap. Published weights must also respect
        // the curved coverage of each remap inside its TIFF rectangle.
        TiffPlacement panorama;
        HM_ASSIGN_OR_RETURN(panorama, read_tiff_placement(staging / "panorama.tif", std::nullopt));
        if (panorama.width != crop->width || panorama.height != crop->height)
          return absl::FailedPreconditionError("Enblend panorama does not cover the requested content crop");
        status = write_crop_seam(staging / "seam_file.png", !missing_mask, options.is_cancelled);
      }
    }
    if (!status.ok()) {
      if (absl::IsCancelled(status))
        return status;
      if (!hard_seam_fallback_enabled()) {
        return absl::FailedPreconditionError(
            "enblend failed to generate seam_file.png and hard-seam fallback is disabled: " + status.ToString() +
            ". Fix enblend or set HM_ALLOW_HARD_SEAM_FALLBACK=1 to explicitly allow the fallback");
      }
      std::cerr << "Warning: native enblend preview failed; HM_ALLOW_HARD_SEAM_FALLBACK=1 permits a hard seam: "
                << status << '\n';
      fs::remove(staging / "seam_file.png", error);
      error.clear();
      fs::remove(staging / "panorama.tif", error);
      error.clear();
    }
  } else if (!hard_seam_fallback_enabled()) {
    return absl::FailedPreconditionError(
        "Cannot generate seam_file.png because enblend is unavailable and hard-seam fallback is disabled: " +
        enblend.status().ToString() +
        ". Install/fix enblend or set HM_ALLOW_HARD_SEAM_FALLBACK=1 to explicitly allow the fallback");
  } else {
    std::cerr << "Warning: enblend is unavailable; HM_ALLOW_HARD_SEAM_FALLBACK=1 permits a hard seam: "
              << enblend.status() << '\n';
  }

  auto published_canvas = measure_staged_remap_canvas(staging, std::nullopt);
  if (!published_canvas.ok())
    return published_canvas.status();
  if (source_canvas.first == 0 || source_canvas.second == 0) {
    source_canvas = {static_cast<size_t>(published_canvas->first), static_cast<size_t>(published_canvas->second)};
  }
  if (source_canvas.first < static_cast<size_t>(published_canvas->first) ||
      source_canvas.second < static_cast<size_t>(published_canvas->second)) {
    return absl::FailedPreconditionError("Generated Hugin canvas exceeds its unconstrained source provenance");
  }
  std::ostringstream provenance;
  std::optional<StitchProjection> generated_projection = options.projection;
  if (!generated_projection.has_value() && options.mapping_backend != MappingBackend::kNona) {
    generated_projection = StitchProjection::kRectilinear;
  } else if (!generated_projection.has_value()) {
    auto optimized = read_file(staging / "autooptimiser_out.pto");
    if (!optimized.ok())
      return optimized.status();
    int hugin_projection = 0;
    HM_ASSIGN_OR_RETURN(hugin_projection, HuginProject::ParseProjection(*optimized));
    const auto& projections = SupportedStitchProjections();
    const auto projection = std::find_if(projections.begin(), projections.end(), [hugin_projection](const auto& info) {
      return info.hugin_projection == hugin_projection;
    });
    if (projection == projections.end())
      return absl::FailedPreconditionError("Optimized PTO uses an unsupported output projection");
    generated_projection = projection->projection;
  }
  HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(options.mapping_backend, *generated_projection));
  const std::vector<double> generated_projection_parameters = options.projection_parameters.empty()
      ? DefaultStitchProjectionParameters(*generated_projection)
      : options.projection_parameters;
  HM_RETURN_IF_ERROR(ValidateStitchProjectionParameters(*generated_projection, generated_projection_parameters));
  provenance.imbue(std::locale::classic());
  provenance << std::setprecision(std::numeric_limits<double>::max_digits10) << "version="
             << (options.display_oriented ? 26 : 22) + (options.input_cameras.empty() ? 0 : 2) +
          (options.manual_control_point_fingerprint.empty() ? 0 : 1)
             << '\n'
             << "max-output-width=" << options.max_output_width.value_or(0) << '\n'
             << "max-canvas-dimension=" << options.max_canvas_dimension.value_or(0) << '\n'
             << "source-canvas-width=" << source_canvas.first << '\n'
             << "source-canvas-height=" << source_canvas.second << '\n'
             << "canvas-width=" << published_canvas->first << '\n'
             << "canvas-height=" << published_canvas->second << '\n'
             << "max-output-width-applied=" << (max_output_width_applied ? 1 : 0) << '\n'
             << "max-canvas-dimension-applied=" << (max_canvas_dimension_applied ? 1 : 0) << '\n'
             << "mapping-backend=" << MappingBackendName(options.mapping_backend) << '\n'
             << "projection=" << StitchProjectionName(*generated_projection) << '\n'
             << "projection-parameters="
             << (generated_projection_parameters.empty()
                     ? std::string("none")
                     : FormatStitchProjectionParameters(generated_projection_parameters))
             << '\n'
             << "projection-auto-fov=" << (effective_projection_framing.auto_fov ? 1 : 0) << '\n'
             << "projection-horizontal-fov=" << effective_projection_framing.horizontal_fov << '\n'
             << "projection-auto-canvas=" << (effective_projection_framing.auto_canvas ? 1 : 0) << '\n'
             << "projection-auto-crop=" << (effective_projection_framing.auto_crop ? 1 : 0) << '\n'
             << "camera-configuration=" << options.camera_configuration << '\n'
             << "camera-horizontal-fov=" << options.horizontal_fov << '\n'
             << "camera-vertical-fov=" << options.vertical_fov << '\n'
             << "control-point-matcher=" << ControlPointMatcherName(options.control_point_matcher) << '\n'
             << "akaze-calibration-fingerprint=";
  if (options.control_point_matcher != ControlPointMatcher::kAkazeHamming) {
    provenance << "not-applicable\n";
  } else if (!options.akaze_calibration.left.has_value()) {
    provenance << "absent\n";
  } else if (options.akaze_calibration.source_profile_fingerprint.has_value()) {
    provenance << "sha256:" << *options.akaze_calibration.source_profile_fingerprint << '\n';
  } else {
    return absl::InvalidArgumentError("Calibrated AKAZE requires source profile fingerprint provenance");
  }
  for (size_t index = 0; index < effective_projection_framing.rotation_degrees.size(); ++index)
    provenance << "projection-rotation-" << index << '=' << effective_projection_framing.rotation_degrees[index]
               << '\n';
  for (size_t index = 0; index < effective_projection_framing.crop.size(); ++index)
    provenance << "projection-crop-" << index << '=' << effective_projection_framing.crop[index] << '\n';
  provenance << "control-point-resolution=" << ControlPointResolutionName(options.control_point_resolution) << '\n';
  provenance << "calibration-frame-selection="
             << (options.calibration_frame_selection_fingerprint.empty()
                     ? "none"
                     : options.calibration_frame_selection_fingerprint)
             << '\n';
  provenance << "calibration-frame-diagnostics="
             << (options.calibration_frame_diagnostics.empty() ? "none" : options.calibration_frame_diagnostics)
             << '\n';
  provenance << "input-lens=" << SerializeStitchInputLens(options.input_lens) << '\n';
  if (!options.manual_control_point_fingerprint.empty())
    provenance << "manual-control-points=" << options.manual_control_point_fingerprint << '\n';
  if (!options.input_cameras.empty())
    provenance << "input-cameras=" << SerializeStitchInputCameras(options.input_cameras) << '\n';
  provenance << "control-point-filtering=" << (options.control_point_filtering.epipolar_ransac ? 1 : 0) << ','
             << (options.control_point_filtering.homography_consistency ? 1 : 0) << '\n';
  provenance << "control-point-selection=" << ControlPointSelectionName(options.control_point_selection) << '\n';
  for (int camera = 0; camera < 2; ++camera) {
    const auto size = read_png_dimensions(staging / (camera ? "right.png" : "left.png"));
    if (!size.ok())
      return size.status();
    provenance << "source-" << camera << "-width=" << size->first << '\n'
               << "source-" << camera << "-height=" << size->second << '\n';
  }
  status = write_file(staging / kStitchCanvasProvenanceArtifact, provenance.str());
  if (!status.ok())
    return status;

  {
    hm::ScopedStepTimer timer("calibration", "canvas-validate");
    status = validate_staged_artifacts(
        staging, options.max_canvas_dimension, options.max_output_width, content_crop, options.is_cancelled, &rendered);
    // What the coordinate pairs and the seam labels were read from.
    timer.set_detail(
        !rendered                                                ? "files"
            : staged_file_validation_requested().value_or(false) ? "rendered images and files"
                                                                 : "rendered images");
  }
  if (!status.ok())
    return status;
  if (options.is_cancelled && options.is_cancelled())
    return absl::CancelledError("Hugin calibration cancelled before publication");
  *rendered_images = std::move(rendered);
  return absl::OkStatus();
}

} // namespace

absl::StatusOr<bool> HuginProject::DiagnosticSwitch(const char* name, bool unset) {
  const char* const value = std::getenv(name);
  if (value == nullptr || *value == '\0')
    return unset;
  if (std::strcmp(value, "0") == 0)
    return false;
  if (std::strcmp(value, "1") == 0)
    return true;
  return absl::InvalidArgumentError(std::string(name) + " must be 0 or 1");
}

HuginProject::RenderedImagesRequest::RenderedImagesRequest() {
  ++rendered_images_requests;
}

HuginProject::RenderedImagesRequest::~RenderedImagesRequest() {
  --rendered_images_requests;
}

void HuginProject::OfferRenderedImages(
    const std::string& generation_id,
    const std::string& fingerprint,
    PanoramaRendered images) {
  withdraw_rendered_images();
  // Configure and Reframe have refused an unknown value where they began. Here it keeps
  // nothing, so that the load reads the files.
  if (generation_id.empty() || fingerprint.empty() || !DiagnosticSwitch("HM_STITCH_HANDOFF", true).value_or(false))
    return;
  auto kept = std::make_shared<const PanoramaRendered>(std::move(images));
  RenderedOffer& offer = rendered_offer();
  std::lock_guard<std::mutex> lock(offer.mutex);
  offer.generation_id = generation_id;
  offer.fingerprint = fingerprint;
  offer.images = std::move(kept);
}

bool HuginProject::HasRenderedImages(const std::string& generation_id, const std::string& fingerprint) {
  RenderedOffer& offer = rendered_offer();
  std::lock_guard<std::mutex> lock(offer.mutex);
  return offer.images != nullptr && offer.generation_id == generation_id && offer.fingerprint == fingerprint;
}

std::shared_ptr<const PanoramaRendered> HuginProject::TakeRenderedImages(
    const std::string& generation_id,
    const std::string& fingerprint) {
  RenderedOffer& offer = rendered_offer();
  std::lock_guard<std::mutex> lock(offer.mutex);
  if (offer.images == nullptr || offer.generation_id != generation_id || offer.fingerprint != fingerprint)
    return nullptr;
  offer.generation_id.clear();
  offer.fingerprint.clear();
  return std::move(offer.images);
}

void HuginProject::WithdrawRenderedImages() {
  withdraw_rendered_images();
}

absl::Status HuginProject::ValidateStagedRender(
    const fs::path& staging,
    std::optional<PanoramaRendered>* rendered,
    const std::function<bool()>& is_cancelled) {
  return validate_staged_artifacts(staging, std::nullopt, std::nullopt, /*content_crop=*/false, is_cancelled, rendered);
}

absl::Status HuginProject::Configure(
    const fs::path& game_dir,
    const fs::path& left_image,
    const fs::path& right_image,
    const std::vector<FeatureMatch>& matches,
    const Options& options) {
  bool stand_ins_refused = false;
  if (!options.await_images)
    return ConfigureOnce(game_dir, left_image, right_image, matches, options, &stand_ins_refused);
  // A pass that is given up leaves nothing behind, the caller's note that its alignment succeeded
  // included: the pass that replaces it reports its own.
  bool aligned = false;
  Options on_their_way = options;
  on_their_way.alignment_complete = [&aligned] { aligned = true; };
  const absl::Status status =
      ConfigureOnce(game_dir, left_image, right_image, matches, on_their_way, &stand_ins_refused);
  if (!stand_ins_refused) {
    if (aligned && options.alignment_complete)
      options.alignment_complete();
    // A pass can end before it has waited for the images: cancelled as it began, turned down by a
    // check of its options, or without its staging directory. Nothing is writing the images when
    // this returns either way. The pass's own status stands.
    if (!status.ok())
      (void)options.await_images();
    return status;
  }
  // Not a failure of the calibration: the pass that follows is the one a solve made before it had
  // stand-ins. The line names no status code, which the failure report would take for a cause.
  std::clog << "Stand-ins for the camera images did not serve (" << one_line(std::string(status.message()))
            << "); starting again from the images themselves\n";
  HM_RETURN_IF_ERROR(options.await_images());
  Options from_images = options;
  from_images.await_images = nullptr;
  from_images.image_stand_ins = {};
  return ConfigureOnce(game_dir, left_image, right_image, matches, from_images, &stand_ins_refused);
}

absl::Status HuginProject::Reframe(const fs::path& game_dir, const ReframeOptions& request) {
  if (request.expected_source_generation.empty() || !request.validate_source || !request.build_config)
    return absl::InvalidArgumentError("Reframing requires a source generation and locked validation/config callbacks");
  const bool fixed_review = request.review_saved_view && !request.projection_framing.auto_canvas;
  if (!request.projection_framing.auto_canvas && !fixed_review)
    return absl::FailedPreconditionError("Reframing an existing optimized project requires automatic canvas sizing");
  HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(MappingBackend::kNona, request.projection));
  const auto parameters = request.projection_parameters.empty() ? DefaultStitchProjectionParameters(request.projection)
                                                                : request.projection_parameters;
  HM_RETURN_IF_ERROR(ValidateStitchProjectionFraming(request.projection, parameters, request.projection_framing));
  if (request.is_cancelled && request.is_cancelled())
    return absl::CancelledError("Reframing cancelled before source validation");
  // A reframe is a NONA render. Before the source is locked or read and the operator is asked
  // anything, as for a solve.
  HM_RETURN_IF_ERROR(refuse_unknown_render_switches(MappingBackend::kNona, request.canvas_renderer));
  auto artifact_lock = RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  const auto validate_source_generation = [&]() -> absl::Status {
    HM_RETURN_IF_ERROR(validate_stitch_generation_artifact_bounds_locked(game_dir));
    std::string generation;
    HM_ASSIGN_OR_RETURN(generation, stitch_artifact_generation_id_locked(game_dir));
    if (generation != request.expected_source_generation)
      return absl::AbortedError("The solved stitching generation changed before reframing");
    HM_RETURN_IF_ERROR(validate_no_pending_live_stitched_output_authorization_file_locked(
        hm::game_storage::StateDirectory(game_dir) / "config.yaml"));
    return request.validate_source();
  };
  std::optional<CanvasProvenance> provenance;
  std::string original_project;
  auto source_config_lock = GameConfigTransactionLock::Acquire(game_dir);
  if (!source_config_lock.ok())
    return source_config_lock.status();
  {
    HM_RETURN_IF_ERROR(validate_source_generation());
    HM_ASSIGN_OR_RETURN(provenance, ReadCanvasProvenanceLocked(game_dir));
    if (!provenance || provenance->mapping_backend != MappingBackend::kNona || !provenance->projection ||
        !provenance->projection_framing || !provenance->camera || !provenance->control_point_matcher ||
        !provenance->control_point_resolution || !provenance->akaze_calibration_fingerprint)
      return absl::FailedPreconditionError("Reframing requires complete solved NONA camera and view provenance");
    const std::string expected_calibration =
        *provenance->control_point_matcher == ControlPointMatcher::kAkazeHamming ? "absent" : "not-applicable";
    if (*provenance->akaze_calibration_fingerprint != expected_calibration)
      return absl::FailedPreconditionError("Reframing cannot reinterpret calibrated OpenCV camera geometry as NONA");
    HM_ASSIGN_OR_RETURN(
        original_project, ReadProject(hm::game_storage::StateDirectory(game_dir) / "autooptimiser_out.pto"));
    HM_ASSIGN_OR_RETURN(
        original_project,
        LocalizeCalibrationPreviewImages(original_project, hm::game_storage::StateDirectory(game_dir)));
    HM_RETURN_IF_ERROR(ValidateReframeAlignment(
        original_project,
        original_project,
        provenance->projection_framing->rotation_degrees,
        provenance->projection_framing->rotation_degrees));
  }

  fs::path staging;
  HM_ASSIGN_OR_RETURN(staging, make_staging_directory(game_dir));
  struct Cleanup {
    fs::path path;
    bool prepared{false};
    ~Cleanup() {
      if (!prepared)
        (void)remove_owned_directory(path, "journal_version", "2\n");
    }
  } cleanup{staging};
  for (const char* name : {"left.png", "right.png", "hm_project.pto"}) {
    HM_RETURN_IF_ERROR(
        clone_or_copy_stitch_rollback_file(hm::game_storage::StateDirectory(game_dir) / name, staging / name));
    HM_RETURN_IF_ERROR(compare_staged_input(hm::game_storage::StateDirectory(game_dir) / name, staging / name));
  }
  HM_RETURN_IF_ERROR(write_file(staging / "autooptimiser_out.pto", original_project));
  source_config_lock->reset();

  Options options;
  options.display_oriented = provenance->display_oriented;
  options.camera_configuration = provenance->camera->configuration;
  options.horizontal_fov = provenance->camera->horizontal_fov;
  options.vertical_fov = provenance->camera->vertical_fov;
  options.input_lens = provenance->camera->input_lens;
  options.input_cameras = provenance->camera->input_cameras;
  options.control_point_matcher = *provenance->control_point_matcher;
  options.control_point_selection = provenance->control_point_selection.value_or(ControlPointSelection::kLegacy);
  options.control_point_resolution = *provenance->control_point_resolution;
  options.control_point_filtering =
      provenance->control_point_filtering.value_or(LegacyControlPointFiltering(*provenance->control_point_matcher));
  options.calibration_frame_selection_fingerprint = provenance->calibration_frame_selection_fingerprint;
  options.calibration_frame_diagnostics = provenance->calibration_frame_diagnostics;
  options.manual_control_point_fingerprint = provenance->manual_control_point_fingerprint;
  options.mapping_backend = MappingBackend::kNona;
  options.canvas_renderer = request.canvas_renderer;
  options.projection = request.projection;
  options.projection_parameters = parameters;
  options.projection_framing = request.projection_framing;
  options.max_canvas_dimension = request.max_canvas_dimension;
  options.max_output_width = request.max_output_width;
  options.progress = request.progress;
  options.analyze_crop = request.analyze_crop;
  options.is_cancelled = request.is_cancelled;
  if (request.progress)
    request.progress("projection", "started", "Reusing saved camera alignment to generate the edited view");

  const auto unchanged_view = [&](const StitchProjectionFraming& framing) {
    return request.projection == *provenance->projection &&
        parameters == provenance->projection_parameters.value_or(std::vector<double>{}) &&
        framing == *provenance->projection_framing &&
        request.max_output_width.value_or(0) == provenance->max_output_width &&
        request.max_canvas_dimension.value_or(0) == provenance->max_canvas_dimension;
  };
  // Undo only the recorded view rotation. The optimizer's own global leveling
  // stays part of the accepted solve. Both operations are private and neither
  // can replace a published artifact until the complete result is validated.
  std::array<double, 3> undo{};
  if (!fixed_review || request.select_leveling || request.select_crop) {
    HM_ASSIGN_OR_RETURN(undo, RinkLevelingRotationDelta(provenance->projection_framing->rotation_degrees, {0, 0, 0}));
  }
  if (undo != std::array<double, 3>{0, 0, 0}) {
    auto pano_modify = executable("HM_PANO_MODIFY", "pano_modify");
    if (!pano_modify.ok())
      return pano_modify.status();
    std::ostringstream rotation;
    rotation.imbue(std::locale::classic());
    rotation << std::setprecision(std::numeric_limits<double>::max_digits10) << undo[0] << ',' << undo[1] << ','
             << undo[2];
    HM_RETURN_IF_ERROR(run_checked(
        {*pano_modify, "--rotate=" + rotation.str(), "--output=.reframe-neutral.pto", "autooptimiser_out.pto"},
        staging,
        nullptr,
        request.is_cancelled));
    std::string neutral;
    HM_ASSIGN_OR_RETURN(neutral, ReadProject(staging / ".reframe-neutral.pto"));
    HM_RETURN_IF_ERROR(ValidateReframeAlignment(
        original_project, neutral, provenance->projection_framing->rotation_degrees, {0, 0, 0}));
    HM_RETURN_IF_ERROR(write_file(staging / "autooptimiser_out.pto", neutral));
  }
  std::string neutral_project;
  HM_ASSIGN_OR_RETURN(neutral_project, ReadProject(staging / "autooptimiser_out.pto"));
  if (request.select_leveling || request.select_crop)
    HM_RETURN_IF_ERROR(write_file(staging / ".autooptimiser_out.aligned.pto", neutral_project));
  auto framing = request.projection_framing;
  const auto project_view = [&]() -> absl::Status {
    if (fixed_review) {
      if (!unchanged_view(framing))
        return absl::FailedPreconditionError("Enable automatic canvas sizing before editing this saved view");
      return write_file(staging / "autooptimiser_out.pto", original_project);
    }
    HM_RETURN_IF_ERROR(write_file(staging / "autooptimiser_out.pto", neutral_project));
    return ApplyProjection(staging, request.projection, parameters, framing, request.is_cancelled);
  };
  HM_RETURN_IF_ERROR(project_view());
  if (request.select_leveling) {
    if (request.progress)
      request.progress("leveling", "started", "Reviewing the selected experiment's rink leveling");
    const auto selected = request.select_leveling(staging, framing);
    if (!selected.ok())
      return selected.status();
    if (selected->has_value()) {
      const bool changed = framing.rotation_degrees != **selected;
      framing.rotation_degrees = **selected;
      framing.rotation_inherited = false;
      if (changed)
        HM_RETURN_IF_ERROR(project_view());
    }
    if (request.progress)
      request.progress(
          "leveling", "complete", selected->has_value() ? "Rink leveling selected" : "Rink leveling skipped");
  }
  if (request.select_crop) {
    const auto selected = request.select_crop(staging, framing);
    if (!selected.ok())
      return selected.status();
    const bool changed = selected->auto_crop != framing.auto_crop || selected->crop != framing.crop;
    framing.auto_crop = selected->auto_crop;
    framing.crop = selected->crop;
    HM_RETURN_IF_ERROR(ValidateStitchProjectionFraming(request.projection, parameters, framing));
    if (changed)
      HM_RETURN_IF_ERROR(project_view());
  }
  options.projection_framing = framing;
  const auto validate_config = [&](const std::string& selected_config) -> absl::Status {
    if (selected_config.size() > 16ULL * 1024ULL * 1024ULL)
      return absl::ResourceExhaustedError("Reframed configuration exceeds the recovery journal limit");
    try {
      const YAML::Node config = YAML::Load(selected_config);
      const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
      if (calibration["status"].as<std::string>("") != "complete" ||
          calibration["invalidation_id"].as<std::string>("").empty() || calibration["reframe"])
        return absl::FailedPreconditionError(
            "Reframe publication requires a completed calibration without pending intent");
      std::string selection;
      HM_ASSIGN_OR_RETURN(selection, player_frame_selection_fingerprint(config));
      std::string manual_points;
      HM_ASSIGN_OR_RETURN(manual_points, manual_control_point_fingerprint(config));
      if (manual_points != options.manual_control_point_fingerprint)
        return absl::AbortedError("Manual control points changed during reframe");
      if (selection != options.calibration_frame_selection_fingerprint)
        return absl::AbortedError("Reframe publication changed the retained frame selection");
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Invalid reframed configuration: " + std::string(error.what()));
    }
    return absl::OkStatus();
  };
  const bool unchanged_review =
      (request.review_saved_view || request.select_leveling || request.select_crop) && unchanged_view(framing);
  if (unchanged_review) {
    // Accepting the existing view must preserve the chosen TIFFs and seam.
    // Only the review/owner config changes, under the same source locks.
    auto lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!lock.ok())
      return lock.status();
    HM_RETURN_IF_ERROR(validate_source_generation());
    if (request.is_cancelled && request.is_cancelled())
      return absl::CancelledError("Calibration review cancelled before publication");
    std::string selected_config;
    HM_ASSIGN_OR_RETURN(selected_config, request.build_config(hm::game_storage::StateDirectory(game_dir), framing));
    HM_RETURN_IF_ERROR(validate_config(selected_config));
    for (const char* name : {"left.png", "right.png", "hm_project.pto"})
      HM_RETURN_IF_ERROR(compare_staged_input(hm::game_storage::StateDirectory(game_dir) / name, staging / name));
    HM_RETURN_IF_ERROR(publish_game_config(game_dir, selected_config));
    if (request.progress)
      request.progress("canvas", "complete", "Accepted the selected experiment's existing maps and seam");
    return absl::OkStatus();
  }
  if (request.progress)
    request.progress("projection", "complete", "Reviewed projection is ready; saved alignment was retained");
  std::optional<PanoramaRendered> rendered;
  HM_RETURN_IF_ERROR(render_staged_project(staging, {}, options, framing, &rendered));
  std::string reframed_project;
  HM_ASSIGN_OR_RETURN(reframed_project, ReadProject(staging / "autooptimiser_out.pto"));
  HM_RETURN_IF_ERROR(ValidateReframeAlignment(
      original_project, reframed_project, provenance->projection_framing->rotation_degrees, framing.rotation_degrees));
  if (request.is_cancelled && request.is_cancelled())
    return absl::CancelledError("Reframing cancelled before publication");

  auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
  if (!config_lock.ok())
    return config_lock.status();
  HM_RETURN_IF_ERROR(validate_source_generation());
  for (const char* name : {"left.png", "right.png", "hm_project.pto"})
    HM_RETURN_IF_ERROR(compare_staged_input(hm::game_storage::StateDirectory(game_dir) / name, staging / name));
  std::string selected_config;
  HM_ASSIGN_OR_RETURN(selected_config, request.build_config(staging, framing));
  HM_RETURN_IF_ERROR(validate_config(selected_config));
  HM_RETURN_IF_ERROR(write_stitch_transaction_file(staging / "selection_config.yaml", selected_config));
  HM_RETURN_IF_ERROR(fsync_stitch_path(staging, true));
  if (request.is_cancelled && request.is_cancelled())
    return absl::CancelledError("Reframing cancelled before transaction preparation");
  hm::ScopedStepTimer prepare_timer("calibration", "publish-prepare");
  auto prepared = prepare_stitch_generation_publication(staging, game_dir);
  prepare_timer.Stop();
  if (!prepared.ok())
    return prepared.status();
  const std::string generation_id = prepared->generation_id();
  const std::string fingerprint = prepared->fingerprint();
  hm::ScopedStepTimer commit_timer("calibration", "publish-commit");
  const auto published = publish_artifacts(staging, game_dir, *prepared, &cleanup.prepared, selected_config);
  commit_timer.Stop();
  if (published.ok() && rendered.has_value() && rendered_images_requests > 0)
    OfferRenderedImages(generation_id, fingerprint, std::move(*rendered));
  if (published.ok() && request.progress)
    request.progress("canvas", "complete", "Edited stitch maps published with the saved camera alignment");
  return published;
}

absl::Status HuginProject::PromoteArtifacts(const fs::path& experiment_game_dir, const fs::path& game_dir) {
  return PromoteArtifactsAndConfig(experiment_game_dir, game_dir, {});
}

absl::Status HuginProject::PromoteArtifactsAndConfig(
    const fs::path& experiment_game_dir,
    const fs::path& game_dir,
    const std::function<absl::StatusOr<std::string>()>& build_config,
    hm::game_operation::Asking* destination_retry) {
  std::error_code error;
  if (fs::equivalent(experiment_game_dir, game_dir, error) && !error)
    return absl::InvalidArgumentError("Stitching experiment source and destination must be different directories");
  error.clear();

  // Promotion reads a published source generation; it does not own the source
  // pipeline or authorize recovery/normalization there. Retain all snapshot
  // locks through publication and normalize only the destination's staging copy.
  std::unique_ptr<CanvasConstraintArtifactLock> source_lock;
  std::unique_ptr<ArtifactLock> destination_lock;
  std::optional<CanvasProvenance> provenance;
  auto asked = std::chrono::steady_clock::now();
  for (;;) {
    HM_ASSIGN_OR_RETURN(source_lock, try_lock_canvas_constraint_snapshot(experiment_game_dir));
    if (!source_lock)
      return absl::UnavailableError("Selected calibration is being updated or requires transaction recovery");
    HM_ASSIGN_OR_RETURN(provenance, ReadCanvasProvenanceLocked(experiment_game_dir));
    auto destination = RecoverAndLock(game_dir, /*wait=*/false);
    if (destination.ok()) {
      destination_lock = std::move(*destination);
      break;
    }
    // A background reader can take the game's lock after the operator's click.
    // Another selection can have the directories in reverse order, so release
    // the snapshot before waiting and read its provenance anew on each try.
    source_lock.reset();
    if (!absl::IsUnavailable(destination.status()) || !hm::game_operation::AskAgain(destination_retry, &asked))
      return destination.status();
  }
  const std::optional<size_t> maximum_dimension = provenance && provenance->max_canvas_dimension > 0
      ? std::optional<size_t>(provenance->max_canvas_dimension)
      : std::nullopt;
  const std::optional<size_t> maximum_width = provenance && provenance->max_output_width > 0
      ? std::optional<size_t>(provenance->max_output_width)
      : std::nullopt;
  const bool content_crop = provenance && provenance->mapping_backend == MappingBackend::kNona &&
      provenance->projection_framing && provenance->projection_framing->auto_crop;
  auto staging_result = make_staging_directory(game_dir);
  if (!staging_result.ok())
    return staging_result.status();
  const fs::path staging = *staging_result;
  struct Cleanup {
    fs::path path;
    bool prepared{false};
    ~Cleanup() {
      if (!prepared)
        (void)remove_owned_directory(path, "journal_version", "2\n");
    }
  } cleanup{staging};

  for (const std::string& name : stitch_artifact_names()) {
    if (name == kStitchGenerationArtifact)
      continue;
    const fs::path source = hm::game_storage::StateDirectory(experiment_game_dir) / name;
    if (!fs::exists(source, error)) {
      if (error)
        return absl::InternalError("Unable to inspect experiment artifact " + name + ": " + error.message());
      continue;
    }
    HM_RETURN_IF_ERROR(clone_or_copy_stitch_rollback_file(source, staging / name));
    HM_RETURN_IF_ERROR(fsync_stitch_path(staging / name));
  }
  HM_RETURN_IF_ERROR(fsync_stitch_path(staging, true));
  HM_RETURN_IF_ERROR(validate_staged_artifacts(staging, maximum_dimension, maximum_width, content_crop));

  auto config_transaction = GameConfigTransactionLock::Acquire(game_dir);
  if (!config_transaction.ok())
    return config_transaction.status();
  HM_RETURN_IF_ERROR(validate_no_pending_live_stitched_output_authorization_file_locked(
      hm::game_storage::StateDirectory(game_dir) / "config.yaml"));
  std::optional<std::string> selected_config;
  if (build_config) {
    auto contents = build_config();
    if (!contents.ok())
      return contents.status();
    if (contents->size() > 16ULL * 1024ULL * 1024ULL)
      return absl::ResourceExhaustedError("Selected stitching config exceeds the recovery journal limit");
    selected_config = std::move(*contents);
    try {
      YAML::Node selected = YAML::Load(*selected_config);
      std::string fingerprint;
      HM_ASSIGN_OR_RETURN(fingerprint, player_frame_selection_fingerprint(selected));
      if (!fingerprint.empty()) {
        PlayerFrameSelectionPlan plan;
        HM_ASSIGN_OR_RETURN(plan, ParsePlayerFrameSelectionPlan(selected["stitching"]["calibration_frame_selection"]));
        const std::string required = selected["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>("");
        if (!required.empty() && required != fingerprint)
          return absl::FailedPreconditionError("Saved frame reference differs from the promoted selection");
        // Publish immutable inputs first, under the same source/destination
        // locks. A crash may leave unreferenced inputs, never a partial set
        // referenced by the committed maps/config generation.
        const absl::Status copied = CopyPlayerFrameInputs(experiment_game_dir, game_dir, plan);
        if (!copied.ok() && (!absl::IsNotFound(copied) || !required.empty()))
          return copied;
        if (copied.ok()) {
          selected["stitching"]["calibration_frame_inputs_fingerprint"] = fingerprint;
          selected_config = YAML::Dump(selected) + "\n";
        }
      }
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError("Invalid promoted frame input reference: " + std::string(exception.what()));
    }
    HM_RETURN_IF_ERROR(write_stitch_transaction_file(staging / "selection_config.yaml", *selected_config));
    HM_RETURN_IF_ERROR(fsync_stitch_path(staging, true));
  }
  auto prepared_publication = prepare_stitch_generation_publication(staging, game_dir);
  if (!prepared_publication.ok())
    return prepared_publication.status();
  return publish_artifacts(staging, game_dir, *prepared_publication, &cleanup.prepared, selected_config);
}

} // namespace hm::stitching
