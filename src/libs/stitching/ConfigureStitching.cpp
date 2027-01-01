#include "hstream/src/libs/assets/AssetManager.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/CalibrationMatchImages.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/FeatureMatcher.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/LoadSnapshotScratch.h"
#include "hstream/src/libs/stitching/MappingCanvasPlacement.h"
#include "hstream/src/libs/stitching/Orientation.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/RecordedSourceNames.h"
#include "hstream/src/libs/stitching/RinkMaskBrush.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/ScoreboardSelector.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "hstream/src/libs/stitching/VideoLensMetadata.h"

#include <yaml-cpp/yaml.h>


#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <opencv2/opencv.hpp>
#include <openssl/evp.h>
#include <pthread.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>
#include "absl/strings/str_split.h"

namespace fs = std::filesystem;

namespace hm {
namespace stitching {

namespace {

void refresh_manifest_after_cleanup(const fs::path& game) {
  const auto status = hm::game_storage::RefreshManifest(game, "stitching-cleanup");
  if (!status.ok())
    std::cerr << "Game inventory refresh after stitching cleanup failed: " << status << '\n';
}

absl::StatusOr<std::vector<fs::directory_entry>> directory_entries(
    const fs::path& directory,
    const std::string& description,
    size_t maximum_entries = 4096) {
  std::error_code error;
  fs::directory_iterator iterator(directory, error);
  if (error)
    return absl::InternalError("Unable to inspect " + description + ": " + error.message());
  std::vector<fs::directory_entry> entries;
  const fs::directory_iterator end;
  while (iterator != end) {
    if (entries.size() >= maximum_entries)
      return absl::ResourceExhaustedError("Too many entries while inspecting " + description);
    entries.push_back(*iterator);
    iterator.increment(error);
    if (error)
      return absl::InternalError("Unable to inspect " + description + ": " + error.message());
  }
  return entries;
}

constexpr size_t kHardMaximumArtifactDimension = 65536;
constexpr uint64_t kHardMaximumArtifactPixels = 256ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumParserRemapTiffBytes = kHardMaximumArtifactPixels * 4 + 32ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMaximumParserPlacementTiffBytes = 2ULL * 1024ULL * 1024ULL * 1024ULL;
constexpr uint64_t kMinimumFieldMaskPngBudgetBytes = 1024ULL * 1024ULL;
constexpr uint64_t kMaximumFieldMaskPngBudgetBytes = 128ULL * 1024ULL * 1024ULL;
constexpr size_t kMaximumAkazeCalibrationBytes = 1024ULL * 1024ULL;
constexpr std::string_view kLegacyControlMaskSnapshotPrefix = ".hstream-control-mask-snapshot-";
constexpr std::string_view kOwnedDirectoryMarkerName = "journal_version";
constexpr std::string_view kOwnedDirectoryMarkerContents = "2\n";

struct AkazeCalibrationProfile {
  std::string contents;
  std::string fingerprint;
};

absl::StatusOr<std::optional<AkazeCalibrationProfile>> read_akaze_calibration_profile(const fs::path& game_dir) {
  const fs::path path = game_dir / "left_calibration.json";
  // Calibration-matrix isolation uses a symlink to the source game's small profile. Follow it once through open(),
  // then pin and validate the resulting descriptor so path replacement cannot redirect subsequent reads.
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT)
      return std::nullopt;
    return absl::InternalError(
        TO_STRING("Unable to open AKAZE lens calibration " << path.string() << ": " << std::strerror(errno)));
  }
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat before{};
  if (fresh_stitch_fstat(descriptor, &before) != 0 || !S_ISREG(before.st_mode) || before.st_size <= 0 ||
      static_cast<uint64_t>(before.st_size) > kMaximumAkazeCalibrationBytes) {
    return absl::FailedPreconditionError(
        "AKAZE lens calibration must be a non-empty bounded regular file: " + path.string());
  }
  AkazeCalibrationProfile profile;
  profile.contents.resize(static_cast<size_t>(before.st_size));
  size_t offset = 0;
  while (offset < profile.contents.size()) {
    const ssize_t count = ::read(descriptor, profile.contents.data() + offset, profile.contents.size() - offset);
    if (count < 0) {
      if (errno == EINTR)
        continue;
      return absl::InternalError("Unable to read AKAZE lens calibration: " + path.string());
    }
    if (count == 0)
      return absl::AbortedError("AKAZE lens calibration changed while being read: " + path.string());
    offset += static_cast<size_t>(count);
  }
  struct stat after{};
  if (fresh_stitch_fstat(descriptor, &after) != 0 || before.st_dev != after.st_dev || before.st_ino != after.st_ino ||
      before.st_size != after.st_size || before.st_mtim.tv_sec != after.st_mtim.tv_sec ||
      before.st_mtim.tv_nsec != after.st_mtim.tv_nsec || before.st_ctim.tv_sec != after.st_ctim.tv_sec ||
      before.st_ctim.tv_nsec != after.st_ctim.tv_nsec) {
    return absl::AbortedError("AKAZE lens calibration changed while being read: " + path.string());
  }
  EVP_MD_CTX* context = EVP_MD_CTX_new();
  if (context == nullptr)
    return absl::InternalError("Unable to initialize AKAZE calibration fingerprint");
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int digest_size = 0;
  const bool hashed = EVP_DigestInit_ex(context, EVP_sha256(), nullptr) == 1 &&
      EVP_DigestUpdate(context, profile.contents.data(), profile.contents.size()) == 1 &&
      EVP_DigestFinal_ex(context, digest.data(), &digest_size) == 1;
  EVP_MD_CTX_free(context);
  if (!hashed || digest_size != 32)
    return absl::InternalError("Unable to fingerprint AKAZE lens calibration");
  static constexpr char kHex[] = "0123456789abcdef";
  profile.fingerprint.reserve(digest_size * 2);
  for (unsigned int index = 0; index < digest_size; ++index) {
    profile.fingerprint.push_back(kHex[digest[index] >> 4]);
    profile.fingerprint.push_back(kHex[digest[index] & 0x0f]);
  }
  return profile;
}

absl::StatusOr<AkazeMatchingCalibration> load_akaze_matching_calibration_impl(
    const fs::path& game_dir,
    const std::array<media::FrameFlip, 2>& flips,
    const std::vector<CalibrationFrameInput>& frames = {}) {
  const fs::path calibration_path = game_dir / "left_calibration.json";
  std::optional<AkazeCalibrationProfile> profile;
  HM_ASSIGN_OR_RETURN(profile, read_akaze_calibration_profile(game_dir));
  if (!profile.has_value()) {
    std::cerr << "AKAZE lens calibration not found at " << calibration_path
              << "; matching original camera frames without undistortion" << std::endl;
    return AkazeMatchingCalibration{};
  }

  try {
    const YAML::Node document = YAML::Load(profile->contents);
    if (!document.IsMap())
      return absl::InvalidArgumentError("AKAZE lens calibration root must be an object");
    const auto parse_camera = [&](const char* key, size_t camera) -> absl::StatusOr<FisheyeLensCalibration> {
      const YAML::Node node = document[key];
      if (!node || !node.IsMap()) {
        return absl::InvalidArgumentError(TO_STRING("AKAZE lens calibration is missing object " << key));
      }
      const YAML::Node distortion = node["d"];
      if (!distortion || !distortion.IsSequence() || distortion.size() != 4) {
        return absl::InvalidArgumentError(TO_STRING("AKAZE lens calibration " << key << ".d must contain four values"));
      }
      FisheyeLensCalibration result;
      result.resolution = {node["width"].as<int>(), node["height"].as<int>()};
      result.fx = node["fx"].as<double>();
      result.fy = node["fy"].as<double>();
      result.cx = node["cx"].as<double>();
      result.cy = node["cy"].as<double>();
      for (size_t index = 0; index < result.distortion.size(); ++index)
        result.distortion[index] = distortion[index].as<double>();
      if (result.resolution.width <= 0 || result.resolution.height <= 0 || !std::isfinite(result.fx) ||
          !std::isfinite(result.fy) || !std::isfinite(result.cx) || !std::isfinite(result.cy) || result.fx <= 0.0 ||
          result.fy <= 0.0 || !std::all_of(result.distortion.begin(), result.distortion.end(), [](double value) {
            return std::isfinite(value);
          })) {
        return absl::InvalidArgumentError(TO_STRING("AKAZE lens calibration " << key << " contains invalid values"));
      }
      media::DisplayTransform display;
      if (!frames.empty()) {
        const auto& video = frames.front().source(camera).video;
        if (!video.empty())
          HM_ASSIGN_OR_RETURN(display, ReadRecordingDisplayTransform(video));
        for (const auto& frame : frames) {
          const auto& chapter = frame.source(camera).video;
          if (!chapter.empty() && chapter != video) {
            media::DisplayTransform other;
            HM_ASSIGN_OR_RETURN(other, ReadRecordingDisplayTransform(chapter));
            if (other.nvFlipMethod() != display.nvFlipMethod())
              return absl::FailedPreconditionError(
                  "A fixed AKAZE lens profile requires consistent camera display orientation");
          }
        }
      }
      display = display.corrected(flips[camera]);
      if (display.transpose) {
        std::swap(result.resolution.width, result.resolution.height);
        std::swap(result.fx, result.fy);
        std::swap(result.cx, result.cy);
      }
      if (display.flip.horizontal)
        result.cx = result.resolution.width - 1 - result.cx;
      if (display.flip.vertical)
        result.cy = result.resolution.height - 1 - result.cy;
      return result;
    };

    AkazeMatchingCalibration result;
    HM_ASSIGN_OR_RETURN(result.left, parse_camera("left_uniforms", 0));
    HM_ASSIGN_OR_RETURN(result.right, parse_camera("right_uniforms", 1));
    result.source_profile_fingerprint = std::move(profile->fingerprint);
    std::cerr << "Using fisheye lens calibration from " << calibration_path << " for AKAZE feature detection"
              << std::endl;
    return result;
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        TO_STRING("Failed to parse AKAZE lens calibration " << calibration_path.string() << ": " << exception.what()));
  }
}

constexpr std::array<const char*, 7> kControlMaskLoadArtifacts = {
    "mapping_0000.tif",
    "mapping_0000_x.tif",
    "mapping_0000_y.tif",
    "mapping_0001.tif",
    "mapping_0001_x.tif",
    "mapping_0001_y.tif",
    "seam_file.png",
};

struct StitchSnapshotArtifactSpec {
  const char* name;
  bool required;
};

// The two stills are not loaded and are not part of the generation's identity.
// A stable snapshot needs them for the dependency check alone, which reads
// their timestamps: it links them to their pins instead of copying 170 MB.
bool is_linked_snapshot_still(const std::string& name) {
  return name == "left.png" || name == "right.png";
}

constexpr std::array<StitchSnapshotArtifactSpec, 14> kStitchValidationSnapshotArtifacts = {{
    {"left.png", true},
    {"right.png", true},
    {"hm_project.pto", true},
    {"autooptimiser_out.pto", true},
    {"mapping_0000.tif", true},
    {"mapping_0000_x.tif", true},
    {"mapping_0000_y.tif", true},
    {"mapping_0001.tif", true},
    {"mapping_0001_x.tif", true},
    {"mapping_0001_y.tif", true},
    {"seam_file.png", true},
    {kStitchCanvasProvenanceArtifact, false},
    {kPanoramaCropMaskArtifact, false},
    {kStitchGenerationArtifact, false},
}};

absl::Status wait_at_test_stitch_phase(
    const char* delay_variable,
    const char* marker_variable,
    const char* release_variable) {
  const char* delay = std::getenv(delay_variable);
  if (delay == nullptr)
    return absl::OkStatus();
  if (const char* marker = std::getenv(marker_variable)) {
    std::ofstream output(marker, std::ios::out | std::ios::trunc);
    output << "ready\n";
    if (!output)
      return absl::InternalError("Unable to publish stitch test phase marker");
  }
  if (const char* release = std::getenv(release_variable)) {
    for (int attempt = 0; attempt < 1000; ++attempt) {
      std::error_code error;
      if (fs::exists(release, error) && !error)
        return absl::OkStatus();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return absl::DeadlineExceededError("Timed out waiting for stitch test phase release");
  }
  const uint64_t delay_ms = std::strtoull(delay, nullptr, 10);
  if (delay_ms > 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint64_t>(delay_ms, 10'000)));
  return absl::OkStatus();
}

} // namespace

void report_calibration_progress(const std::string& stage, const std::string& status, const std::string& message) {
  // One write of the whole record: the thread that creates the rink model's
  // session writes its timing record while the stitcher's thread reports
  // progress.
  std::string record = "HSTREAM_CALIBRATION stage=" + stage + " status=" + status;
  if (!message.empty())
    record += " message=" + message;
  hm::WriteRuntimeRecord(record.c_str());
}

namespace {

bool interactive_rink_leveling_requested() {
  const char* value = std::getenv("HSTREAM_RINK_LEVELING_FLOW");
  return value != nullptr && std::string(value) == "1";
}

std::string hex_encode(const std::string& value) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string encoded;
  encoded.reserve(value.size() * 2);
  for (unsigned char byte : value) {
    encoded.push_back(digits[byte >> 4]);
    encoded.push_back(digits[byte & 0x0f]);
  }
  return encoded;
}

absl::StatusOr<std::optional<std::array<double, 3>>> parse_rink_leveling_response(const std::string& contents) {
  std::istringstream input(contents);
  input.imbue(std::locale::classic());
  std::string action;
  if (!(input >> action))
    return absl::InvalidArgumentError("Rink leveling response is empty");
  if (action == "skip") {
    input >> std::ws;
    if (!input.eof())
      return absl::InvalidArgumentError("Rink leveling skip response has unexpected data");
    return std::optional<std::array<double, 3>>{};
  }
  std::array<double, 3> rotation{};
  if (action != "use" || !(input >> rotation[0] >> rotation[1] >> rotation[2]))
    return absl::InvalidArgumentError("Rink leveling response must be 'skip' or 'use <yaw> <pitch> <roll>'");
  input >> std::ws;
  if (!input.eof())
    return absl::InvalidArgumentError("Rink leveling response has unexpected trailing data");
  if (std::any_of(rotation.begin(), rotation.end(), [](double angle) {
        return !std::isfinite(angle) || std::abs(angle) > 180.0;
      })) {
    return absl::InvalidArgumentError("Rink leveling response angles must be finite and within [-180, 180]");
  }
  return std::optional<std::array<double, 3>>(rotation);
}

absl::StatusOr<std::optional<std::array<double, 3>>> read_rink_leveling_response_file_impl(const fs::path& path);

absl::StatusOr<std::optional<std::array<double, 3>>> wait_for_rink_leveling_selection(
    const fs::path& game_dir,
    const fs::path& staging,
    const StitchingBackendChoices& expected_choices,
    const std::string& invalidation_id,
    const std::function<bool()>& is_cancelled,
    bool persist_selection = true) {
  const fs::path response_path = staging / ".rink-leveling-response";
  std::error_code error;
  fs::remove(response_path, error);
  error.clear();
  std::cout << "HSTREAM_RINK_LEVELING status=ready directory-hex=" << hex_encode(staging.string()) << std::endl;
  // Operator review has no deadline; Stop and process shutdown cancel it.
  for (;;) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Rink leveling selection cancelled with stitching calibration");
    auto selected = read_rink_leveling_response_file_impl(response_path);
    if (absl::IsNotFound(selected.status())) {
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
      continue;
    }
    if (!selected.ok())
      return selected.status();
    if (!selected->has_value()) {
      std::cout << "HSTREAM_RINK_LEVELING status=skipped" << std::endl;
      return std::optional<std::array<double, 3>>{};
    }
    const std::array<double, 3>& rotation = **selected;
    if (persist_selection) {
      // What calibration does with the answer before it goes on.
      hm::ScopedStepTimer apply_timer("calibration", "prompt-apply", "leveling");
      auto updated = apply_stitching_leveling_rotation(game_dir, invalidation_id, expected_choices, rotation);
      if (!updated.ok())
        return updated.status();
    }
    std::cout.imbue(std::locale::classic());
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10)
              << "HSTREAM_RINK_LEVELING status=selected yaw=" << rotation[0] << " pitch=" << rotation[1]
              << " roll=" << rotation[2] << std::endl;
    return std::optional<std::array<double, 3>>(rotation);
  }
}

absl::StatusOr<PanoramaCropContent> analyze_calibration_panorama_crop(
    const fs::path& root,
    const fs::path& staging,
    const cv::Mat& still,
    const std::function<bool()>& cancelled);

bool rink_mask_review_requested() {
  const char* flow = std::getenv("HSTREAM_RINK_MASK_PAINT_FLOW");
  return flow && std::string_view(flow) == "1";
}

absl::StatusOr<std::string> read_selection_response_file(const fs::path& path, size_t maximum_bytes = 256) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT)
      return absl::NotFoundError("Rink leveling response is not present");
    return absl::FailedPreconditionError(
        "Unable to open the rink leveling response safely: " + std::string(std::strerror(errno)));
  }
  struct CloseDescriptor {
    int descriptor;
    ~CloseDescriptor() {
      if (descriptor >= 0)
        ::close(descriptor);
    }
  } close_descriptor{descriptor};
  struct stat metadata{};
  if (fresh_stitch_fstat(descriptor, &metadata) != 0)
    return absl::InternalError("Unable to inspect the rink leveling response: " + std::string(std::strerror(errno)));
  if (!S_ISREG(metadata.st_mode))
    return absl::FailedPreconditionError("Rink leveling response must be a regular file");
  if (metadata.st_size <= 0)
    return absl::InvalidArgumentError("Rink leveling response is empty");
  if (static_cast<uintmax_t>(metadata.st_size) > maximum_bytes)
    return absl::ResourceExhaustedError("Calibration response exceeds its size limit");

  std::string contents;
  contents.reserve(static_cast<size_t>(metadata.st_size));
  std::array<char, 1024> buffer{};
  for (;;) {
    const ssize_t count = ::read(descriptor, buffer.data(), buffer.size());
    if (count > 0) {
      contents.append(buffer.data(), static_cast<size_t>(count));
      if (contents.size() > maximum_bytes)
        return absl::ResourceExhaustedError("Calibration response exceeds its size limit");
      continue;
    }
    if (count == 0)
      break;
    if (errno == EINTR)
      continue;
    if (errno == EAGAIN || errno == EWOULDBLOCK)
      return absl::UnavailableError("Rink leveling response is not ready for a bounded read");
    return absl::InternalError("Unable to read the rink leveling response: " + std::string(std::strerror(errno)));
  }
  return contents;
}

absl::StatusOr<std::optional<std::array<double, 3>>> read_rink_leveling_response_file_impl(const fs::path& path) {
  auto contents = read_selection_response_file(path);
  if (!contents.ok())
    return contents.status();
  return parse_rink_leveling_response(*contents);
}

absl::StatusOr<StitchProjectionFraming> wait_for_crop_selection(
    const fs::path& game_dir,
    const fs::path& staging,
    StitchingBackendChoices expected,
    const StitchProjectionFraming& framing,
    const std::string& invalidation_id,
    const std::function<bool()>& is_cancelled,
    bool persist_selection = true) {
  expected.projection_framing = framing; // Leveling may have updated the owner tuple.
  std::ifstream project(staging / "autooptimiser_out.pto");
  const std::string pto((std::istreambuf_iterator<char>(project)), std::istreambuf_iterator<char>());
  const std::string geometry = projection_crop_geometry(pto, framing);
  if (geometry.empty())
    return absl::FailedPreconditionError("Crop selection requires valid projected camera geometry");
  {
    auto lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!lock.ok())
      return lock.status();
    try {
      const auto config = YAML::LoadFile((hm::game_storage::StateDirectory(game_dir) / "config.yaml").string());
      if (persist_selection)
        HM_RETURN_IF_ERROR(validate_stitching_backend_generation(config, invalidation_id, expected));
      else
        HM_RETURN_IF_ERROR(validate_pending_stitching_invalidation(config, invalidation_id));
      if (projection_crop_reviewed(config, geometry))
        return framing;
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(error.what());
    }
  }
  const fs::path response_path = staging / ".projection-crop-response";
  std::error_code error;
  fs::remove(response_path, error);
  if (error)
    return absl::InternalError("Unable to reset crop response: " + error.message());
  std::cout << "HSTREAM_PROJECTION_CROP status=ready directory-hex=" << hex_encode(staging.string()) << std::endl;
  // Keep the same cancellation contract as leveling without timing the operator.
  for (;;) {
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Crop selection cancelled with stitching calibration");
    auto contents = read_selection_response_file(response_path);
    if (absl::IsNotFound(contents.status())) {
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
      continue;
    }
    if (!contents.ok())
      return contents.status();
    std::istringstream input(*contents);
    input.imbue(std::locale::classic());
    std::string action;
    int automatic = 0;
    auto selected = framing;
    if (!(input >> action >> automatic >> selected.crop[0] >> selected.crop[1] >> selected.crop[2] >>
          selected.crop[3]) ||
        action != "use" || (automatic != 0 && automatic != 1))
      return absl::InvalidArgumentError("Invalid crop selection response");
    input >> std::ws;
    if (!input.eof())
      return absl::InvalidArgumentError("Crop selection response has trailing data");
    selected.auto_crop = automatic != 0;
    if (persist_selection) {
      hm::ScopedStepTimer apply_timer("calibration", "prompt-apply", "crop");
      auto updated = apply_stitching_crop_selection(game_dir, invalidation_id, expected, selected, geometry);
      if (!updated.ok())
        return updated.status();
    }
    std::cout.imbue(std::locale::classic());
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10)
              << "HSTREAM_PROJECTION_CROP status=selected auto=" << automatic;
    for (double edge : selected.crop)
      std::cout << " " << edge;
    std::cout << std::endl;
    return selected;
  }
}

absl::Status recover_rink_transactions_locked(const fs::path& root);
absl::Status fsync_path(const fs::path& path, bool directory = false);

absl::Status link_clone_or_copy_rink_rollback_file(
    const PinnedRinkRollbackArtifact& source,
    const fs::path& destination) {
  const bool force_portable_fallback = [] {
    const char* value = std::getenv("HM_TEST_RINK_DISABLE_LINK_CLONE");
    return value != nullptr && std::string(value) == "1";
  }();
  return snapshot_rink_artifact_for_rollback(source, destination, force_portable_fallback);
}

absl::StatusOr<size_t> remove_file_if_present(const fs::path& path) {
  std::error_code ec;
  const bool removed = fs::remove(path, ec);
  if (ec) {
    return absl::InternalError(TO_STRING("Failed to delete file \"" << path.string() << "\": " << ec.message()));
  }
  return removed ? 1 : 0;
}

std::string to_regex_pattern(const std::string& wildcard_pattern) {
  std::string out;
  out.reserve(wildcard_pattern.size() + 8);
  out.push_back('^');
  for (unsigned char c : wildcard_pattern) {
    switch (c) {
      case '*':
        out += ".*";
        break;
      case '.':
      case '^':
      case '$':
      case '+':
      case '?':
      case '(':
      case ')':
      case '[':
      case ']':
      case '{':
      case '}':
      case '|':
      case '\\':
        out.push_back('\\');
        out.push_back(c);
        break;
      default:
        out.push_back(c);
        break;
    }
  }
  out.push_back('$');
  return out;
}

// Adds each file to `removed` as it is deleted, so that a cleanup that fails
// part-way still says what it removed.
absl::Status clean_files_matching(const fs::path& game_dir, const std::string& pattern, size_t& removed) {
  if (pattern.find('*') == std::string::npos) {
    size_t direct_removed = 0;
    HM_ASSIGN_OR_RETURN(direct_removed, remove_file_if_present(game_dir / pattern));
    removed += direct_removed;
    return absl::OkStatus();
  }

  std::regex rgx(to_regex_pattern(pattern));
  std::error_code ec;
  if (!fs::exists(game_dir, ec) || !fs::is_directory(game_dir, ec) || ec) {
    if (ec) {
      return absl::InternalError(
          TO_STRING("Failed to inspect game directory \"" << game_dir.string() << "\": " << ec.message()));
    }
    return absl::OkStatus();
  }

  for (auto it = fs::directory_iterator(game_dir, ec); it != fs::directory_iterator(); it.increment(ec)) {
    if (ec) {
      return absl::InternalError(
          TO_STRING("Failed to iterate stitch game directory \"" << game_dir.string() << "\": " << ec.message()));
    }
    if (!it->is_regular_file(ec)) {
      if (ec) {
        return absl::InternalError(
            TO_STRING("Failed to query file type for \"" << it->path().string() << "\": " << ec.message()));
      }
      continue;
    }
    if (!std::regex_match(it->path().filename().string(), rgx)) {
      continue;
    }
    size_t entry_removed = 0;
    HM_ASSIGN_OR_RETURN(entry_removed, remove_file_if_present(it->path()));
    removed += entry_removed;
  }
  if (ec) {
    return absl::InternalError(
        TO_STRING("Failed to iterate stitch game directory \"" << game_dir.string() << "\": " << ec.message()));
  }
  return absl::OkStatus();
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

void remove_control_point_dependent_cache_keys(YAML::Node& config) {
  remove_yaml_key_path(config, {"stitching", "control_points"});
  remove_yaml_key_path(config, {"game", "stitching", "control_points"});
  config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  remove_yaml_key_path(config, {"pipeline", "hmplaycropper", "scoreboard-perspective-polygon"});
  remove_yaml_key_path(config, {"rink", "ice_contours_mask_count"});
  remove_yaml_key_path(config, {"rink", "ice_contours_mask_centroid"});
  remove_yaml_key_path(config, {"rink", "ice_contours_combined_bbox"});
  remove_yaml_key_path(config, {"rink", "stitched_output_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_persisted_rotation_degrees"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_authorization_id"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_owner_process"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_previous_generation"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_previous_authorization_id"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_previous_owner_process"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_completed_scoreboard_polygon"});
  remove_yaml_key_path(config, {"rink", "stitched_output_pending_scoreboard_polygon_invalidated"});
}

void remove_cleanable_stitching_cache_keys(YAML::Node& config) {
  remove_yaml_key_path(config, {"stitching", "frame_offsets"});
  remove_yaml_key_path(config, {"game", "stitching", "frame_offsets"});
  remove_control_point_dependent_cache_keys(config);
}

bool is_empty_yaml_document(const YAML::Node& node) {
  return !node.IsDefined() || node.IsNull() || ((node.IsMap() || node.IsSequence()) && node.size() == 0);
}

struct TiffPlacement {
  float x_px{0.0f};
  float y_px{0.0f};
  int width{0};
  int height{0};
};

struct CanvasSize {
  size_t width{0};
  size_t height{0};
};

struct ScaledCanvas {
  CanvasSize size;
  double scale{1.0};
};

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

// `settle` flushes the file first, which a published artifact on a shared
// filesystem needs. A private copy made by this call does not, and on local
// scratch a flush would write the whole copy to the disk and wait for it.
// Without one the copy is written only as far as background writeback gets
// before the snapshot is removed.
absl::StatusOr<std::unique_ptr<OpenedTiff>> open_bounded_tiff(
    const fs::path& path,
    uint64_t maximum_bytes,
    bool settle = true) {
  auto opened = std::make_unique<OpenedTiff>();
  opened->descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (opened->descriptor < 0)
    return absl::NotFoundError(TO_STRING("Could not open TIFF: " << path.string()));
  if (fresh_stitch_fstat(opened->descriptor, &opened->metadata) != 0 || !S_ISREG(opened->metadata.st_mode) ||
      opened->metadata.st_size <= 0)
    return absl::FailedPreconditionError(TO_STRING("TIFF is not a non-empty regular file: " << path.string()));
  if (static_cast<uint64_t>(opened->metadata.st_size) > maximum_bytes) {
    return absl::ResourceExhaustedError(TO_STRING(
        "TIFF exceeds the " << maximum_bytes << "-byte encoded-file safety limit (" << opened->metadata.st_size
                            << " bytes): " << path.string()));
  }
  // TIFF snapshots take this branch before the generic artifact pinning path.
  // Settle their exact descriptor before the parser captures any metadata.
  if (settle) {
    if (::fsync(opened->descriptor) != 0 || fresh_stitch_fstat(opened->descriptor, &opened->metadata) != 0)
      return absl::InternalError("Unable to settle TIFF before inspection: " + path.string());
    if (!S_ISREG(opened->metadata.st_mode) || opened->metadata.st_size <= 0 ||
        static_cast<uint64_t>(opened->metadata.st_size) > maximum_bytes)
      return absl::FailedPreconditionError("Invalid or oversized settled TIFF: " + path.string());
  }
  const int tiff_descriptor = ::dup(opened->descriptor);
  if (tiff_descriptor < 0)
    return absl::InternalError(TO_STRING("Could not duplicate TIFF descriptor: " << path.string()));
  const std::string name = path.filename().string();
  opened->tiff = TIFFFdOpen(tiff_descriptor, name.c_str(), "r");
  if (opened->tiff == nullptr) {
    ::close(tiff_descriptor);
    return absl::InvalidArgumentError(TO_STRING("Could not parse TIFF: " << path.string()));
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
    return absl::AbortedError(TO_STRING("TIFF changed while being inspected: " << path.string()));
  }
  return absl::OkStatus();
}

bool same_load_artifact_snapshot(const struct stat& first, const struct stat& second) {
  return first.st_dev == second.st_dev && first.st_ino == second.st_ino && first.st_mode == second.st_mode &&
      first.st_size == second.st_size && first.st_mtim.tv_sec == second.st_mtim.tv_sec &&
      first.st_mtim.tv_nsec == second.st_mtim.tv_nsec && first.st_ctim.tv_sec == second.st_ctim.tv_sec &&
      first.st_ctim.tv_nsec == second.st_ctim.tv_nsec;
}

struct PinnedLoadArtifact {
  PinnedLoadArtifact(std::string name, int descriptor, const struct stat& metadata)
      : name(std::move(name)), descriptor(descriptor), metadata(metadata) {}
  ~PinnedLoadArtifact() {
    if (descriptor >= 0)
      ::close(descriptor);
  }
  PinnedLoadArtifact(PinnedLoadArtifact&& other) noexcept
      : name(std::move(other.name)), descriptor(other.descriptor), metadata(other.metadata) {
    other.descriptor = -1;
  }
  PinnedLoadArtifact& operator=(PinnedLoadArtifact&& other) noexcept {
    if (this == &other)
      return *this;
    if (descriptor >= 0)
      ::close(descriptor);
    name = std::move(other.name);
    descriptor = other.descriptor;
    metadata = other.metadata;
    other.descriptor = -1;
    return *this;
  }
  PinnedLoadArtifact(const PinnedLoadArtifact&) = delete;
  PinnedLoadArtifact& operator=(const PinnedLoadArtifact&) = delete;

  std::string name;
  int descriptor{-1};
  struct stat metadata{};
};

absl::StatusOr<PinnedLoadArtifact> pin_stitch_snapshot_artifact(const fs::path& path) {
  const std::string name = path.filename().string();
  if (path.extension() == ".tif") {
    const auto ends_with = [&](std::string_view suffix) {
      return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
    };
    const bool remap = ends_with("_x.tif") || ends_with("_y.tif");
    auto opened = open_bounded_tiff(path, remap ? kMaximumParserRemapTiffBytes : kMaximumParserPlacementTiffBytes);
    if (!opened.ok())
      return opened.status();
    uint32_t width = 0;
    uint32_t height = 0;
    uint16_t samples = 0;
    uint16_t bits = 0;
    const bool dimensions_valid = TIFFGetField((*opened)->tiff, TIFFTAG_IMAGEWIDTH, &width) &&
        TIFFGetField((*opened)->tiff, TIFFTAG_IMAGELENGTH, &height);
    TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_SAMPLESPERPIXEL, &samples);
    TIFFGetFieldDefaulted((*opened)->tiff, TIFFTAG_BITSPERSAMPLE, &bits);
    if (!dimensions_valid || width == 0 || height == 0 || samples == 0 || bits == 0 ||
        width > kHardMaximumArtifactDimension || height > kHardMaximumArtifactDimension ||
        static_cast<uint64_t>(width) > kHardMaximumArtifactPixels / height) {
      return absl::ResourceExhaustedError("Control-mask TIFF dimensions exceed safety limits: " + path.string());
    }
    const uint64_t pixels = static_cast<uint64_t>(width) * height;
    if (pixels > std::numeric_limits<uint64_t>::max() / samples ||
        pixels * samples > (std::numeric_limits<uint64_t>::max() - 7) / bits) {
      return absl::ResourceExhaustedError("Control-mask TIFF payload size overflows: " + path.string());
    }
    HM_RETURN_IF_ERROR(verify_opened_tiff(**opened, path));
    const int descriptor = std::exchange((*opened)->descriptor, -1);
    return PinnedLoadArtifact(name, descriptor, (*opened)->metadata);
  }

  uint64_t maximum_bytes = 0;
  if (name == "left.png" || name == "right.png" || name == "seam_file.png" || name == kPanoramaCropMaskArtifact) {
    maximum_bytes = maximum_stitch_artifact_bytes(name);
  } else if (path.extension() == ".pto") {
    maximum_bytes = 64ULL * 1024ULL * 1024ULL;
  } else if (name == kStitchCanvasProvenanceArtifact) {
    maximum_bytes = 4096;
  } else if (name == kStitchGenerationArtifact) {
    maximum_bytes = 16ULL * 1024ULL;
  } else {
    return absl::InvalidArgumentError("Unrecognized stitch snapshot artifact: " + path.string());
  }
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0) {
    if (errno == ENOENT)
      return absl::NotFoundError("Stitch snapshot artifact is missing: " + path.string());
    return absl::FailedPreconditionError("Unable to pin stitch snapshot artifact: " + path.string());
  }
  struct stat metadata{};
  if (fresh_stitch_fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size <= 0 ||
      static_cast<uint64_t>(metadata.st_size) > maximum_bytes) {
    ::close(descriptor);
    return absl::FailedPreconditionError("Invalid or oversized stitch snapshot artifact: " + path.string());
  }
  // Finish pending shared-filesystem writeback before freezing the source
  // identity. All comparisons after this point still reject any mutation.
  if (::fsync(descriptor) != 0 || fresh_stitch_fstat(descriptor, &metadata) != 0) {
    ::close(descriptor);
    return absl::InternalError("Unable to settle stitch snapshot artifact: " + path.string());
  }
  if (!S_ISREG(metadata.st_mode) || metadata.st_size <= 0 || static_cast<uint64_t>(metadata.st_size) > maximum_bytes) {
    ::close(descriptor);
    return absl::FailedPreconditionError("Invalid or oversized settled stitch snapshot artifact: " + path.string());
  }
  return PinnedLoadArtifact(name, descriptor, metadata);
}

std::atomic<uint64_t> snapshot_destination_resets{0};

// Empties a snapshot copy so that it can be written again from the start.
// Every such reset goes through here, where a test can count them.
bool reset_snapshot_destination(int descriptor) {
  snapshot_destination_resets.fetch_add(1, std::memory_order_relaxed);
  return ::ftruncate(descriptor, 0) == 0 && ::lseek(descriptor, 0, SEEK_SET) == 0;
}

// Copies one pinned artifact into a private snapshot directory. `local_scratch`
// says the directory is LoadSnapshotScratch's rather than the game's own.
absl::Status expose_regular_snapshot_artifact(
    PinnedLoadArtifact* artifact,
    const fs::path& destination,
    bool local_scratch) {
  const int destination_descriptor =
      ::open(destination.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, artifact->metadata.st_mode & 0777);
  if (destination_descriptor < 0) {
    return absl::InternalError(
        "Unable to create private stitch validation snapshot: " + std::string(std::strerror(errno)));
  }
  struct DestinationCleanup {
    int descriptor;
    fs::path path;
    bool complete{false};
    ~DestinationCleanup() {
      if (descriptor >= 0)
        ::close(descriptor);
      if (!complete) {
        std::error_code ignored;
        fs::remove(path, ignored);
      }
    }
  } cleanup{destination_descriptor, destination};

  // The bytes are read and written below unless the filesystem can copy them
  // itself. Local scratch is another filesystem, and a small file is quicker
  // to copy than to hand over (kMaximumCopiedSnapshotBytes). A large file kept
  // in the game is offered to copy_file_range, which on NFS is a copy made by
  // the server. It is never reflinked: a reflink of a file written moments
  // earlier blocks for seconds there, and a load must not depend on how old
  // the artifacts are. Measured for 440 MB on an NFS 4.2 export of ZFS:
  // reflink 6.5 s at 0.5 s old and 29 ms at 20 s old; copy_file_range 254 ms
  // and 54 ms.
  const bool offload =
      !local_scratch && static_cast<uint64_t>(artifact->metadata.st_size) > kMaximumCopiedSnapshotBytes;
  bool copied = false;
  if (offload) {
    off_t source_offset = 0;
    off_t destination_offset = 0;
    uint64_t remaining = static_cast<uint64_t>(artifact->metadata.st_size);
    while (remaining > 0) {
      const size_t requested = static_cast<size_t>(std::min<uint64_t>(remaining, 16ULL * 1024ULL * 1024ULL));
      ssize_t count = 0;
      const char* test_result = std::getenv("HM_TEST_STITCH_COPY_FILE_RANGE_RESULT");
      if (test_result != nullptr && std::string(test_result) == "unsupported") {
        errno = EOPNOTSUPP;
        count = -1;
      } else if (test_result != nullptr && std::string(test_result) == "zero") {
        count = 0;
      } else {
        const size_t offload_request = test_result != nullptr && std::string(test_result) == "partial"
            ? std::max<size_t>(1, requested / 2)
            : requested;
        count = ::copy_file_range(
            artifact->descriptor, &source_offset, destination_descriptor, &destination_offset, offload_request, 0);
      }
      if (count < 0 && errno == EINTR)
        continue;
      if (count <= 0)
        break;
      remaining -= static_cast<uint64_t>(count);
    }
    copied = remaining == 0;
  }
  if (!copied) {
    // Only a copy that the filesystem was asked to make can have left bytes
    // in the destination. Without one the file was created above and is
    // empty, and it must not be truncated: ext4 takes a truncate to nothing
    // followed by writes for a file that is being replaced, and at close()
    // allocates its blocks and starts writing them out (auto_da_alloc). Every
    // copy on local scratch would go to the disk inside its close().
    if (offload && !reset_snapshot_destination(destination_descriptor))
      return absl::InternalError("Unable to prepare private stitch validation snapshot copy");
    std::vector<unsigned char> buffer(1024 * 1024);
    uint64_t offset = 0;
    while (offset < static_cast<uint64_t>(artifact->metadata.st_size)) {
      const size_t requested = static_cast<size_t>(
          std::min<uint64_t>(buffer.size(), static_cast<uint64_t>(artifact->metadata.st_size) - offset));
      const ssize_t count = ::pread(artifact->descriptor, buffer.data(), requested, static_cast<off_t>(offset));
      if (count < 0 && errno == EINTR)
        continue;
      if (count <= 0)
        return absl::InternalError("Unable to read pinned stitch validation artifact");
      size_t written = 0;
      while (written < static_cast<size_t>(count)) {
        const ssize_t write_count =
            ::write(destination_descriptor, buffer.data() + written, static_cast<size_t>(count) - written);
        if (write_count < 0 && errno == EINTR)
          continue;
        if (write_count <= 0)
          return absl::InternalError("Unable to copy pinned stitch validation artifact");
        written += static_cast<size_t>(write_count);
      }
      offset += static_cast<uint64_t>(count);
    }
  }
  struct stat verified{};
  if (fresh_stitch_fstat(artifact->descriptor, &verified) != 0 ||
      !same_load_artifact_snapshot(artifact->metadata, verified)) {
    return absl::AbortedError("Stitch validation artifact changed while it was snapshotted: " + artifact->name);
  }
  // Preserve timestamps only after the copy's data writes have reached the
  // filesystem; delayed NFS writes would otherwise overwrite the saved mtime.
  // Local scratch sets the time when it is written and keeps nothing after
  // the load, so it is not synced: a sync would write the whole copy to the
  // disk and wait for it. Left alone, the copy stays in memory and is dropped
  // with the snapshot, apart from what background writeback reaches first.
  if (!local_scratch && ::fsync(destination_descriptor) != 0)
    return absl::InternalError("Unable to flush stitch validation snapshot artifact");
  const timespec times[2] = {artifact->metadata.st_atim, artifact->metadata.st_mtim};
  if (::futimens(destination_descriptor, times) != 0)
    return absl::InternalError("Unable to preserve stitch validation snapshot timestamps");
  if (!local_scratch && ::fsync(destination_descriptor) != 0)
    return absl::InternalError("Unable to flush stitch validation snapshot timestamps");
  if (::close(destination_descriptor) != 0) {
    cleanup.descriptor = -1;
    return absl::InternalError("Unable to close stitch validation snapshot artifact");
  }
  cleanup.descriptor = -1;
  cleanup.complete = true;
  return absl::OkStatus();
}

bool is_control_mask_load_artifact_name(const std::string& name) {
  return std::find_if(kControlMaskLoadArtifacts.begin(), kControlMaskLoadArtifacts.end(), [&](const char* artifact) {
           return name == artifact || name == "." + std::string(artifact) + ".hstream-partial";
         }) != kControlMaskLoadArtifacts.end();
}

bool is_stitch_validation_snapshot_artifact_name(const std::string& name) {
  return std::any_of(
      kStitchValidationSnapshotArtifacts.begin(),
      kStitchValidationSnapshotArtifacts.end(),
      [&](const StitchSnapshotArtifactSpec& artifact) { return name == artifact.name; });
}

absl::Status verify_pinned_load_artifacts(
    const fs::path& source_directory,
    const std::vector<PinnedLoadArtifact>& artifacts) {
  auto opened_root = PinnedDirectory::Open(source_directory, "control-mask artifact root");
  if (!opened_root.ok())
    return opened_root.status();
  for (const PinnedLoadArtifact& artifact : artifacts) {
    struct stat descriptor_metadata{};
    struct stat path_metadata{};
    if (fresh_stitch_fstat(artifact.descriptor, &descriptor_metadata) != 0 ||
        !same_load_artifact_snapshot(artifact.metadata, descriptor_metadata)) {
      return absl::AbortedError("Control-mask artifact changed while being loaded: " + artifact.name);
    }
    if (::fstatat(opened_root->descriptor(), artifact.name.c_str(), &path_metadata, AT_SYMLINK_NOFOLLOW) != 0 ||
        !same_load_artifact_snapshot(artifact.metadata, path_metadata)) {
      return absl::AbortedError("Control-mask artifact path changed after it was pinned: " + artifact.name);
    }
  }
  return absl::OkStatus();
}

// `removed` is set when a snapshot directory was taken out of the game, which
// the game's inventory then has to forget.
absl::Status remove_stale_control_mask_snapshots(const fs::path& game_dir, bool* removed) {
  auto opened_root = PinnedDirectory::Open(hm::game_storage::StateDirectory(game_dir), "control-mask snapshot root");
  if (!opened_root.ok())
    return opened_root.status();
  PinnedDirectory root = std::move(*opened_root);
  auto entries = directory_entries(root.path(), "control-mask snapshot root");
  if (!entries.ok())
    return entries.status();
  for (const auto& entry : *entries) {
    const std::string name = entry.path().filename().string();
    static const std::regex current_snapshot_pattern(R"(^hstream-control-mask-snapshot-[A-Za-z0-9]{6}$)");
    const bool current_snapshot = std::regex_match(name, current_snapshot_pattern);
    const bool legacy_snapshot =
        name.compare(0, kLegacyControlMaskSnapshotPrefix.size(), kLegacyControlMaskSnapshotPrefix) == 0;
    if (!current_snapshot && !legacy_snapshot)
      continue;
    if (current_snapshot) {
      std::error_code type_error;
      const fs::file_type type = entry.symlink_status(type_error).type();
      if (type_error == std::errc::no_such_file_or_directory)
        continue;
      if (type_error)
        return absl::InternalError(
            "Unable to inspect visible control-mask snapshot collision: " + type_error.message());
      if (type != fs::file_type::directory)
        continue;
    }
    auto opened_snapshot = root.OpenChild(name, "stale control-mask snapshot");
    if (!opened_snapshot.ok())
      return opened_snapshot.status();
    if (!opened_snapshot->has_value())
      continue;
    PinnedDirectory snapshot = std::move(**opened_snapshot);
    if (current_snapshot) {
      auto owned =
          owned_directory_marker_matches(snapshot.path(), kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
      if (!owned.ok())
        return owned.status();
      if (!*owned)
        continue;
    }
    auto snapshot_entries = directory_entries(snapshot.path(), "stale control-mask snapshot", 16);
    if (!snapshot_entries.ok())
      return snapshot_entries.status();
    for (const auto& artifact : *snapshot_entries) {
      std::error_code error;
      const fs::file_type type = artifact.symlink_status(error).type();
      const std::string artifact_name = artifact.path().filename().string();
      if (error ||
          (artifact_name != kOwnedDirectoryMarkerName && !is_control_mask_load_artifact_name(artifact_name) &&
           !is_stitch_validation_snapshot_artifact_name(artifact_name)) ||
          (type != fs::file_type::regular && type != fs::file_type::symlink)) {
        return absl::FailedPreconditionError("Invalid stale control-mask snapshot entry: " + artifact_name);
      }
    }
    HM_RETURN_IF_ERROR(remove_pinned_directory(
        root, name, snapshot, current_snapshot ? kOwnedDirectoryMarkerName : std::string_view{}));
    *removed = true;
  }
  return absl::OkStatus();
}

bool canvas_exceeds_max_dimension(const CanvasSize& canvas, size_t max_dimension) {
  return canvas.width > max_dimension || canvas.height > max_dimension;
}

absl::StatusOr<size_t> parse_exact_size_t(const std::string& value, const char* field_name) {
  if (value.empty())
    return absl::InvalidArgumentError(TO_STRING("Invalid stitched-output " << field_name));
  size_t parsed = 0;
  size_t consumed = 0;
  try {
    parsed = std::stoull(value, &consumed);
  } catch (const std::exception&) {
    return absl::InvalidArgumentError(TO_STRING("Invalid stitched-output " << field_name));
  }
  if (consumed != value.size() || parsed == 0)
    return absl::InvalidArgumentError(TO_STRING("Invalid stitched-output " << field_name));
  return parsed;
}

absl::StatusOr<TiffPlacement> read_tiff_placement(const fs::path& path, bool settle = true) {
  auto opened = open_bounded_tiff(path, kMaximumParserPlacementTiffBytes, settle);
  if (!opened.ok())
    return opened.status();
  TIFF* tif = (*opened)->tiff;

  uint32_t width = 0;
  uint32_t height = 0;
  float xres = 0.0f;
  float yres = 0.0f;
  float xpos = 0.0f;
  float ypos = 0.0f;

  const bool have_dims =
      TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) && TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
  const bool have_res = TIFFGetField(tif, TIFFTAG_XRESOLUTION, &xres) && TIFFGetField(tif, TIFFTAG_YRESOLUTION, &yres);
  const bool have_position = TIFFGetField(tif, TIFFTAG_XPOSITION, &xpos) && TIFFGetField(tif, TIFFTAG_YPOSITION, &ypos);

  HM_RETURN_IF_ERROR(verify_opened_tiff(**opened, path));

  if (!have_dims || !width || !height) {
    return absl::InvalidArgumentError(TO_STRING("Missing TIFF dimensions: " << path.string()));
  }
  if (width > kHardMaximumArtifactDimension || height > kHardMaximumArtifactDimension ||
      static_cast<uint64_t>(width) * height > kHardMaximumArtifactPixels) {
    return absl::ResourceExhaustedError(TO_STRING("TIFF dimensions exceed safety limits: " << path.string()));
  }
  if (!have_res || !std::isfinite(xres) || !std::isfinite(yres) || xres <= 0.0f || yres <= 0.0f) {
    return absl::InvalidArgumentError(TO_STRING("Missing TIFF resolution: " << path.string()));
  }
  if (!have_position) {
    return absl::InvalidArgumentError(TO_STRING("Missing TIFF placement: " << path.string()));
  }

  const float x_px = xpos * xres;
  const float y_px = ypos * yres;
  if (!std::isfinite(xpos) || !std::isfinite(ypos) || !std::isfinite(x_px) || !std::isfinite(y_px)) {
    return absl::InvalidArgumentError(TO_STRING("Invalid TIFF placement: " << path.string()));
  }
  if (static_cast<long double>(x_px) < std::numeric_limits<int>::lowest() ||
      static_cast<long double>(x_px) > std::numeric_limits<int>::max() ||
      static_cast<long double>(y_px) < std::numeric_limits<int>::lowest() ||
      static_cast<long double>(y_px) > std::numeric_limits<int>::max()) {
    return absl::ResourceExhaustedError(
        TO_STRING("TIFF placement exceeds integer coordinate limits: " << path.string()));
  }

  return TiffPlacement{
      .x_px = static_cast<float>(x_px),
      .y_px = static_cast<float>(y_px),
      .width = static_cast<int>(width),
      .height = static_cast<int>(height),
  };
}

absl::StatusOr<CanvasSize> normalize_and_measure_canvas(TiffPlacement* p0, TiffPlacement* p1) {
  const float min_x = std::min(p0->x_px, p1->x_px);
  const float min_y = std::min(p0->y_px, p1->y_px);
  p0->x_px -= min_x;
  p1->x_px -= min_x;
  p0->y_px -= min_y;
  p1->y_px -= min_y;

  const float width = std::max(p0->x_px + p0->width, p1->x_px + p1->width);
  const float height = std::max(p0->y_px + p0->height, p1->y_px + p1->height);
  if (!std::isfinite(width) || !std::isfinite(height) || width < 1.0 || height < 1.0) {
    return absl::FailedPreconditionError("Mapping TIFFs produce an invalid canvas");
  }
  if (static_cast<long double>(width) > std::numeric_limits<int>::max() ||
      static_cast<long double>(height) > std::numeric_limits<int>::max()) {
    return absl::ResourceExhaustedError("Mapping TIFF canvas exceeds integer dimension limits");
  }
  const auto canvas_width = static_cast<size_t>(width);
  const auto canvas_height = static_cast<size_t>(height);
  if (canvas_width > kHardMaximumArtifactDimension || canvas_height > kHardMaximumArtifactDimension ||
      static_cast<uint64_t>(canvas_width) * canvas_height > kHardMaximumArtifactPixels) {
    return absl::ResourceExhaustedError("Mapping TIFF canvas exceeds safety limits");
  }
  return CanvasSize{.width = canvas_width, .height = canvas_height};
}

ScaledCanvas scale_canvas_to_max_output_width(
    const TiffPlacement& p0,
    const TiffPlacement& p1,
    const CanvasSize& native,
    size_t max_output_width) {
  if (max_output_width == 0 || native.width <= max_output_width)
    return ScaledCanvas{.size = native, .scale = 1.0};
  auto size_for_scale = [&](double scale) {
    auto scaled_extent = [scale](const TiffPlacement& placement) {
      const auto x = static_cast<int>(std::floor(placement.x_px * scale));
      const auto y = static_cast<int>(std::floor(placement.y_px * scale));
      const auto right = static_cast<int>(std::ceil((placement.x_px + placement.width) * scale));
      const auto bottom = static_cast<int>(std::ceil((placement.y_px + placement.height) * scale));
      return std::tuple<int, int>{std::max(1, right - x) + x, std::max(1, bottom - y) + y};
    };
    auto [right0, bottom0] = scaled_extent(p0);
    auto [right1, bottom1] = scaled_extent(p1);
    return CanvasSize{
        .width = static_cast<size_t>(std::max(right0, right1)),
        .height = static_cast<size_t>(std::max(bottom0, bottom1)),
    };
  };
  const double direct_scale = static_cast<double>(max_output_width) / static_cast<double>(native.width);
  CanvasSize direct_size = size_for_scale(direct_scale);
  if (direct_size.width <= max_output_width)
    return ScaledCanvas{.size = direct_size, .scale = direct_scale};
  double low = 0.0;
  double high = direct_scale;
  for (int iteration = 0; iteration < 32; ++iteration) {
    const double mid = (low + high) / 2.0;
    if (size_for_scale(mid).width <= max_output_width) {
      low = mid;
    } else {
      high = mid;
    }
  }
  const double selected_scale = low > 0.0 ? low : high;
  return ScaledCanvas{.size = size_for_scale(selected_scale), .scale = selected_scale};
}

absl::StatusOr<CanvasSize> get_mapping_canvas_size(
    const fs::path& game_dir,
    std::pair<float, float>* origin = nullptr) {
  const fs::path mapping0_path = hm::game_storage::StateDirectory(game_dir) / "mapping_0000.tif";
  const fs::path mapping1_path = hm::game_storage::StateDirectory(game_dir) / "mapping_0001.tif";
  if (!fs::exists(mapping0_path) || !fs::exists(mapping1_path)) {
    return absl::NotFoundError(
        TO_STRING("Cannot determine stitched canvas size; missing mapping TIFFs under " << game_dir.string()));
  }

  TiffPlacement p0;
  TiffPlacement p1;
  HM_ASSIGN_OR_RETURN(p0, read_tiff_placement(mapping0_path));
  HM_ASSIGN_OR_RETURN(p1, read_tiff_placement(mapping1_path));
  if (origin)
    *origin = {std::min(p0.x_px, p1.x_px), std::min(p0.y_px, p1.y_px)};
  return normalize_and_measure_canvas(&p0, &p1);
}

absl::StatusOr<CanvasSize> get_effective_mapping_canvas_size(const fs::path& game_dir, size_t max_output_width) {
  TiffPlacement p0;
  TiffPlacement p1;
  HM_ASSIGN_OR_RETURN(p0, read_tiff_placement(hm::game_storage::StateDirectory(game_dir) / "mapping_0000.tif"));
  HM_ASSIGN_OR_RETURN(p1, read_tiff_placement(hm::game_storage::StateDirectory(game_dir) / "mapping_0001.tif"));
  CanvasSize native;
  HM_ASSIGN_OR_RETURN(native, normalize_and_measure_canvas(&p0, &p1));
  return scale_canvas_to_max_output_width(p0, p1, native, max_output_width).size;
}

absl::StatusOr<CanvasSize> read_remap_tiff_header(const fs::path& path, bool settle) {
  auto opened = open_bounded_tiff(path, kMaximumParserRemapTiffBytes, settle);
  if (!opened.ok())
    return opened.status();
  TIFF* tif = (*opened)->tiff;
  uint32_t width = 0;
  uint32_t height = 0;
  uint16_t samples = 0;
  uint16_t bits = 0;
  uint16_t sample_format = SAMPLEFORMAT_UINT;
  const bool have_dims =
      TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) && TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samples);
  TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits);
  TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sample_format);
  HM_RETURN_IF_ERROR(verify_opened_tiff(**opened, path));
  if (!have_dims || !width || !height || width > kHardMaximumArtifactDimension ||
      height > kHardMaximumArtifactDimension || static_cast<uint64_t>(width) * height > kHardMaximumArtifactPixels ||
      samples != 1 || bits != 16 || sample_format != SAMPLEFORMAT_UINT) {
    return absl::InvalidArgumentError(TO_STRING("Invalid remap TIFF metadata: " << path.string()));
  }
  return CanvasSize{.width = static_cast<size_t>(width), .height = static_cast<size_t>(height)};
}

absl::Status validate_remap_artifact_headers(
    const fs::path& game_dir,
    const TiffPlacement& left_placement,
    const TiffPlacement& right_placement,
    bool settle) {
  CanvasSize left_x;
  CanvasSize left_y;
  CanvasSize right_x;
  CanvasSize right_y;
  HM_ASSIGN_OR_RETURN(left_x, read_remap_tiff_header(game_dir / "mapping_0000_x.tif", settle));
  HM_ASSIGN_OR_RETURN(left_y, read_remap_tiff_header(game_dir / "mapping_0000_y.tif", settle));
  HM_ASSIGN_OR_RETURN(right_x, read_remap_tiff_header(game_dir / "mapping_0001_x.tif", settle));
  HM_ASSIGN_OR_RETURN(right_y, read_remap_tiff_header(game_dir / "mapping_0001_y.tif", settle));
  if (left_x.width != left_y.width || left_x.height != left_y.height || right_x.width != right_y.width ||
      right_x.height != right_y.height) {
    return absl::FailedPreconditionError("Stitching remap X/Y dimensions do not match");
  }
  if (left_x.width != static_cast<size_t>(left_placement.width) ||
      left_x.height != static_cast<size_t>(left_placement.height) ||
      right_x.width != static_cast<size_t>(right_placement.width) ||
      right_x.height != static_cast<size_t>(right_placement.height)) {
    return absl::FailedPreconditionError("Stitching placement and remap dimensions do not match");
  }
  return absl::OkStatus();
}

bool artifacts_exceed_live_canvas_limit(
    const CanvasSize& native_canvas,
    const CanvasSize& effective_canvas,
    size_t max_dimension) {
  return canvas_exceeds_max_dimension(native_canvas, max_dimension) &&
      canvas_exceeds_max_dimension(effective_canvas, max_dimension);
}

struct CanvasProvenanceCompatibility {
  bool compatible{false};
  std::string reason;
};

long double constrained_canvas_scale(
    const HuginProject::CanvasProvenance& provenance,
    size_t max_output_width,
    size_t max_canvas_dimension) {
  long double scale = 1.0L;
  if (max_output_width > 0 && provenance.source_canvas_width > max_output_width) {
    scale = std::min(
        scale, static_cast<long double>(max_output_width) / static_cast<long double>(provenance.source_canvas_width));
  }
  const size_t source_longest = std::max(provenance.source_canvas_width, provenance.source_canvas_height);
  if (max_canvas_dimension > 0 && source_longest > max_canvas_dimension) {
    scale = std::min(scale, static_cast<long double>(max_canvas_dimension) / static_cast<long double>(source_longest));
  }
  return scale;
}

CanvasProvenanceCompatibility check_canvas_provenance_compatibility(
    const std::optional<HuginProject::CanvasProvenance>& provenance,
    const CanvasSize& published_canvas,
    size_t max_output_width,
    const std::optional<size_t>& max_canvas_dimension) {
  if (!provenance.has_value()) {
    return {false, "canvas provenance is missing; legacy capped artifacts cannot be identified safely"};
  }
  if (provenance->canvas_width != published_canvas.width || provenance->canvas_height != published_canvas.height) {
    return {false, "published canvas dimensions do not match canvas provenance"};
  }
  if (max_output_width > 0 && published_canvas.width > max_output_width) {
    return {false, "the published canvas exceeds the current maximum output width"};
  }

  const size_t current_max_canvas_dimension = max_canvas_dimension.value_or(0);
  if (current_max_canvas_dimension > 0 &&
      canvas_exceeds_max_dimension(published_canvas, current_max_canvas_dimension)) {
    return {false, "the published canvas exceeds the current live canvas limit"};
  }
  if (provenance->max_output_width_applied || provenance->max_canvas_dimension_applied) {
    const long double generated_scale =
        constrained_canvas_scale(*provenance, provenance->max_output_width, provenance->max_canvas_dimension);
    const long double current_scale =
        constrained_canvas_scale(*provenance, max_output_width, current_max_canvas_dimension);
    constexpr long double kScaleTolerance = 1e-15L;
    if (std::abs(generated_scale - current_scale) > kScaleTolerance) {
      return {false, "the combined effective canvas scale changed"};
    }
  }
  return {true, {}};
}

// -----------------------------------------------------------------------------
// FileNode: Represents one file and its dependency children.
// A file that depends on multiple parents can simply be listed as a child
// under each parent.
// -----------------------------------------------------------------------------
struct FileNode {
  std::string filename;
  std::vector<FileNode> children;
};

// -----------------------------------------------------------------------------
// ValidationResult: Returned by the checker function.
//   - valid: true if every child is newer than its parent for every dependency edge.
//   - levels: a list of tree depths (starting at 0 for the root) where at least one violation occurred.
// -----------------------------------------------------------------------------
struct TimestampedFile {
  std::string filename;
  fs::file_time_type time;
};

struct DependencyReportNode {
  std::string filename;
  int level = 0;
  bool direct_invalid = false;
  bool invalidated_by_upstream = false;
  std::vector<std::string> reasons;
  std::vector<DependencyReportNode> children;

  bool has_invalid_subtree() const {
    if (direct_invalid || invalidated_by_upstream) {
      return true;
    }
    return std::any_of(children.begin(), children.end(), [](const DependencyReportNode& child) {
      return child.has_invalid_subtree();
    });
  }
};

struct ValidationResult {
  bool valid = true;
  std::vector<int> levels;
  DependencyReportNode report;
};

std::vector<std::string> resolved_dependency_filenames(const fs::path& dir_name, const std::string& filename) {
  std::vector<std::string> filenames = absl::StrSplit(filename, ',');
  if (!dir_name.empty()) {
    for (auto& s : filenames) {
      s = (dir_name / s).string();
    }
  }
  return filenames;
}

std::string time_for_log(fs::file_time_type time) {
  return std::to_string(time.time_since_epoch().count());
}

std::string quote(const std::string& s) {
  return "\"" + s + "\"";
}

std::vector<std::string> missing_filenames(const std::vector<std::string>& filenames) {
  std::vector<std::string> missing;
  for (const auto& filename : filenames) {
    std::error_code ec;
    if (!fs::exists(filename, ec) || ec) {
      missing.push_back(filename);
    }
  }
  return missing;
}

std::optional<TimestampedFile> most_recent_write_time(const std::vector<std::string>& filenames) {
  std::optional<TimestampedFile> latest;
  for (const auto& filename : filenames) {
    std::error_code ec;
    const fs::file_time_type ftime = fs::last_write_time(filename, ec);
    if (ec) {
      std::cerr << "Error retrieving last write time for " << filename << ": " << ec.message() << std::endl;
      continue;
    }
    if (!latest.has_value() || ftime > latest->time) {
      TimestampedFile timestamped_file;
      timestamped_file.filename = filename;
      timestamped_file.time = ftime;
      latest = timestamped_file;
    }
  }
  return latest;
}

std::optional<TimestampedFile> oldest_write_time(const std::vector<std::string>& filenames) {
  std::optional<TimestampedFile> oldest;
  for (const auto& filename : filenames) {
    std::error_code ec;
    const fs::file_time_type ftime = fs::last_write_time(filename, ec);
    if (ec) {
      std::cerr << "Error retrieving last write time for " << filename << ": " << ec.message() << std::endl;
      continue;
    }
    if (!oldest.has_value() || ftime < oldest->time) {
      TimestampedFile timestamped_file;
      timestamped_file.filename = filename;
      timestamped_file.time = ftime;
      oldest = timestamped_file;
    }
  }
  return oldest;
}

void collect_direct_violation_levels(const DependencyReportNode& node, std::vector<int>* levels) {
  if (node.direct_invalid) {
    levels->push_back(node.level);
  }
  for (const auto& child : node.children) {
    collect_direct_violation_levels(child, levels);
  }
}

void print_dependency_report_node(
    const DependencyReportNode& node,
    const std::string& prefix,
    bool is_last,
    std::ostream& out) {
  const std::string connector = is_last ? "`- " : "+- ";
  out << prefix << connector << node.filename << " [";
  if (node.direct_invalid) {
    out << "invalid";
    if (node.invalidated_by_upstream) {
      out << ", invalidated downstream";
    }
  } else {
    out << "invalidated downstream";
  }
  out << "]\n";

  const std::string child_prefix = prefix + (is_last ? "   " : "|  ");
  for (const auto& reason : node.reasons) {
    out << child_prefix << "reason: " << reason << "\n";
  }

  std::vector<const DependencyReportNode*> invalid_children;
  for (const auto& child : node.children) {
    if (child.has_invalid_subtree()) {
      invalid_children.push_back(&child);
    }
  }
  for (size_t i = 0; i < invalid_children.size(); ++i) {
    print_dependency_report_node(*invalid_children[i], child_prefix, i + 1 == invalid_children.size(), out);
  }
}

void print_dependency_report(const DependencyReportNode& root, std::ostream& out) {
  std::vector<const DependencyReportNode*> report_roots;
  if (root.direct_invalid || root.invalidated_by_upstream) {
    report_roots.push_back(&root);
  } else {
    for (const auto& child : root.children) {
      if (child.has_invalid_subtree()) {
        report_roots.push_back(&child);
      }
    }
  }

  if (report_roots.empty()) {
    return;
  }

  out << "Dependency invalidation tree:\n";
  for (size_t i = 0; i < report_roots.size(); ++i) {
    print_dependency_report_node(*report_roots[i], "", i + 1 == report_roots.size(), out);
  }
}

// -----------------------------------------------------------------------------
// checkFileDependencies:
// Recursively checks that for every dependency edge, the child file's modification time
// is strictly newer than its parent's modification time. The function accumulates the
// tree level (depth) at which any violation is found.
//
// Note: If a file appears multiple times (i.e. as a child of two different parents), it will be checked
// for each dependency. If a violation occurs in any dependency edge, that level is recorded.
// -----------------------------------------------------------------------------
DependencyReportNode build_dependency_report(
    const fs::path& dir_name,
    const FileNode& node,
    int level,
    const std::optional<TimestampedFile>& parent_latest,
    bool invalidated_by_upstream,
    const std::string& invalid_upstream_item) {
  DependencyReportNode report;
  report.filename = node.filename;
  report.level = level;
  report.invalidated_by_upstream = invalidated_by_upstream;

  if (invalidated_by_upstream) {
    report.reasons.push_back("depends on invalid upstream item " + quote(invalid_upstream_item));
  }

  const std::vector<std::string> filenames = resolved_dependency_filenames(dir_name, node.filename);
  const std::vector<std::string> missing = missing_filenames(filenames);
  for (const auto& filename : missing) {
    report.direct_invalid = true;
    report.reasons.push_back("missing file " + quote(filename));
  }

  std::optional<TimestampedFile> node_oldest;
  std::optional<TimestampedFile> node_latest;
  if (missing.empty()) {
    node_oldest = oldest_write_time(filenames);
    node_latest = most_recent_write_time(filenames);
    if (!node_oldest.has_value() || !node_latest.has_value()) {
      report.direct_invalid = true;
      report.reasons.push_back("could not read modification time for " + quote(node.filename));
    }
  }

  if (parent_latest.has_value() && node_oldest.has_value() && node_oldest->time < parent_latest->time) {
    report.direct_invalid = true;
    report.reasons.push_back(
        "oldest output " + quote(node_oldest->filename) + " (mtime=" + time_for_log(node_oldest->time) +
        ") is older than dependency " + quote(parent_latest->filename) +
        " (mtime=" + time_for_log(parent_latest->time) + ")");
  }

  const bool child_invalidated_by_upstream = invalidated_by_upstream || report.direct_invalid;
  const std::string child_invalid_upstream_item = report.direct_invalid ? node.filename : invalid_upstream_item;
  for (const auto& child : node.children) {
    report.children.push_back(build_dependency_report(
        dir_name, child, level + 1, node_latest, child_invalidated_by_upstream, child_invalid_upstream_item));
  }

  return report;
}

ValidationResult checkFileDependencies(const fs::path& dir_name, const FileNode& node, int level = 0) {
  ValidationResult result;
  result.report = build_dependency_report(
      dir_name,
      node,
      level,
      /*parent_latest=*/std::nullopt,
      /*invalidated_by_upstream=*/false,
      /*invalid_upstream_item=*/"");
  collect_direct_violation_levels(result.report, &result.levels);
  result.valid = result.levels.empty();
  return result;
}

// -----------------------------------------------------------------------------
// Example usage:
//
// Build a dependency tree such that a file might depend on multiple parents.
// For example, if grandchild1.txt depends on both child1.txt and child2.txt,
// then grandchild1.txt appears in both children vectors.
//
//   root.txt
//      ├── child1.txt
//      │       └── grandchild1.txt
//      └── child2.txt
//              └── grandchild1.txt
// -----------------------------------------------------------------------------

const char* level0 = "left.png,right.png";
const char* level1 = "hm_project.pto";
const char* level2 = "autooptimiser_out.pto";
const char* level3 =
    // Keep the dependency graph focused on the mapping generation so legacy/incomplete artifact sets can reach the
    // explicit seam validator and report how to regenerate the seam (or opt into the diagnostic hard-seam fallback).
    "mapping_0000.tif,mapping_0000_x.tif,mapping_0000_y.tif,mapping_0001.tif,mapping_0001_x.tif,mapping_0001_y.tif";
const char* level4 = "s.png";
const char* level5 = "rink_mask_0.png";

bool test_dependency_tree(const std::string& dir_name, bool add_rink_mask) {
  FileNode stitching_tree;
  stitching_tree.filename = level0;
  stitching_tree.children.emplace_back(FileNode{.filename = level1});
  stitching_tree.children[0].children.emplace_back(FileNode{.filename = level2});
  stitching_tree.children[0].children[0].children.emplace_back(FileNode{.filename = level3});
  if (add_rink_mask) {
    stitching_tree.children[0].children[0].children[0].children.emplace_back(FileNode{.filename = level4});
    stitching_tree.children[0].children[0].children[0].children[0].children.emplace_back(FileNode{.filename = level5});
  }

  // Perform the dependency check.
  ValidationResult res = checkFileDependencies(dir_name, stitching_tree);

  if (!res.valid) {
    // Optionally remove duplicates and sort.
    std::sort(res.levels.begin(), res.levels.end());
    res.levels.erase(std::unique(res.levels.begin(), res.levels.end()), res.levels.end());
    std::cout << "Dependency violations found at level(s): ";
    for (int lvl : res.levels) {
      std::cout << lvl << " ";
    }
    std::cout << "\n";
    print_dependency_report(res.report, std::cout);
    return false;
  }
  return true;
}

// What the matcher reads from a still, decoded from its PNG or never encoded:
// the BGR channels at the still's own depth.
absl::StatusOr<cv::Mat> feature_image(cv::Mat image) {
  if (image.empty()) {
    return absl::FailedPreconditionError("Unable to reload synchronized frames for native feature matching");
  }
  if (image.channels() == 4) {
    cv::Mat bgr;
    cv::cvtColor(image, bgr, cv::COLOR_BGRA2BGR);
    image = std::move(bgr);
  }
  if (image.channels() != 3 || (image.depth() != CV_8U && image.depth() != CV_16U)) {
    return absl::FailedPreconditionError("Reloaded feature image must be 8-bit or 16-bit BGR");
  }
  return image;
}

absl::StatusOr<cv::Mat> load_feature_image(const fs::path& image_file) {
  return feature_image(cv::imread(image_file.string(), cv::IMREAD_UNCHANGED));
}

absl::Status validate_stitched_snapshot_generation_locked(
    const std::string& game_dir,
    const fs::path& root,
    const std::string& producer_output_generation,
    const HuginProject::ArtifactLock& hugin_lock) {
  auto hugin_generation = HuginProject::GenerationId(root, hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  YAML::Node config(YAML::NodeType::Map);
  try {
    if (fs::is_regular_file(hm::game_storage::StateDirectory(root) / "config.yaml"))
      config = YAML::LoadFile((hm::game_storage::StateDirectory(root) / "config.yaml").string());
    const YAML::Node configured_generation = config["rink"]["stitched_output_generation"];
    if (!configured_generation || !configured_generation.IsScalar()) {
      return absl::FailedPreconditionError(
          "Cannot publish a scoreboard snapshot without a current stitched-output generation");
    }
    std::string current_generation;
    HM_ASSIGN_OR_RETURN(
        current_generation, current_stitched_output_generation_id_locked(game_dir, config, *hugin_generation));
    if (configured_generation.as<std::string>() != current_generation) {
      return absl::AbortedError("Cannot publish a scoreboard snapshot for stale stitched-output geometry");
    }
    if (producer_output_generation != current_generation) {
      return absl::AbortedError(
          "Cannot publish a scoreboard snapshot from a frame produced by a superseded stitched-output generation");
    }
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to validate scoreboard snapshot generation: " + std::string(exception.what()));
  }
  return absl::OkStatus();
}

absl::Status preflight_stitched_snapshot_generation(
    const std::string& game_dir,
    const std::string& producer_output_generation) {
  const fs::path root(game_dir);
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_lock = GameConfigTransactionLock::Acquire(root);
  if (!config_lock.ok())
    return config_lock.status();
  return validate_stitched_snapshot_generation_locked(game_dir, root, producer_output_generation, **hugin_lock);
}

} // namespace

absl::StatusOr<std::optional<std::array<double, 3>>> read_rink_leveling_response_file(const fs::path& path) {
  return read_rink_leveling_response_file_impl(path);
}

absl::StatusOr<AkazeMatchingCalibration> load_akaze_matching_calibration(
    const fs::path& game_dir,
    const std::array<media::FrameFlip, 2>& flips) {
  return load_akaze_matching_calibration_impl(game_dir, flips);
}

absl::Status save_stitched_image(
    const std::string& game_dir,
    size_t width,
    size_t height,
    const CalibrationImageReader& read_image,
    const std::string& producer_output_generation) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("Cannot save stitched scoreboard image without a game directory");
  if (producer_output_generation.empty()) {
    return absl::FailedPreconditionError(
        "Cannot publish a scoreboard snapshot without the stitched-output generation that produced it");
  }
  HM_RETURN_IF_ERROR(validate_stitched_output_generation_dimensions(
      producer_output_generation, width, height));
  HM_RETURN_IF_ERROR(preflight_stitched_snapshot_generation(game_dir, producer_output_generation));
  cv::Mat image;
  if (!read_image)
    return absl::InvalidArgumentError("A calibration image reader is required");
  HM_ASSIGN_OR_RETURN(image, read_image());
  return save_stitched_image(game_dir, image, producer_output_generation);
}

absl::Status save_stitched_image(
    const std::string& game_dir,
    const cv::Mat& image,
    const std::string& producer_output_generation) {
  if (game_dir.empty()) {
    return absl::InvalidArgumentError("Cannot save stitched scoreboard image without a game directory");
  }
  if (image.empty())
    return absl::InvalidArgumentError("Cannot save an empty stitched scoreboard image");
  if (producer_output_generation.empty()) {
    return absl::FailedPreconditionError(
        "Cannot publish a scoreboard snapshot without the stitched-output generation that produced it");
  }
  HM_RETURN_IF_ERROR(validate_stitched_output_generation_dimensions(
      producer_output_generation, static_cast<size_t>(image.cols), static_cast<size_t>(image.rows)));
  std::error_code ec;
  fs::create_directories(game_dir, ec);
  if (ec) {
    return absl::InternalError(TO_STRING("Failed to create game directory \"" << game_dir << "\": " << ec.message()));
  }

  const fs::path root(game_dir);
  HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(root));
  std::string pattern = (hm::game_storage::StateDirectory(root) / ".s.png-XXXXXX.png").string();
  std::vector<char> writable_pattern(pattern.begin(), pattern.end());
  writable_pattern.push_back('\0');
  const int temporary_descriptor = ::mkstemps(writable_pattern.data(), 4);
  if (temporary_descriptor < 0) {
    return absl::InternalError(
        "Unable to create temporary stitched scoreboard image: " + std::string(std::strerror(errno)));
  }
  const fs::path temporary(writable_pattern.data());
  struct TemporaryCleanup {
    fs::path path;
    ~TemporaryCleanup() {
      if (path.empty())
        return;
      std::error_code ignored;
      fs::remove(path, ignored);
    }
  } cleanup{temporary};
  if (::close(temporary_descriptor) != 0) {
    return absl::InternalError(
        "Unable to close temporary stitched scoreboard image: " + std::string(std::strerror(errno)));
  }
  try {
    if (!cv::imwrite(temporary.string(), image))
      return absl::FailedPreconditionError("Unable to encode stitched scoreboard image");
  } catch (const cv::Exception& exception) {
    return absl::FailedPreconditionError(
        "Unable to encode stitched scoreboard image: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate stitched scoreboard image encoder state");
  }
  HM_RETURN_IF_ERROR(fsync_path(temporary));

  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_lock = GameConfigTransactionLock::Acquire(root);
  if (!config_lock.ok())
    return config_lock.status();
  HM_RETURN_IF_ERROR(
      validate_stitched_snapshot_generation_locked(game_dir, root, producer_output_generation, **hugin_lock));
  fs::rename(temporary, hm::game_storage::StateDirectory(root) / "s.png", ec);
  if (ec)
    return absl::InternalError("Unable to atomically publish stitched scoreboard image: " + ec.message());
  cleanup.path.clear();
  HM_RETURN_IF_ERROR(fsync_path(hm::game_storage::StateDirectory(root), true));
  return hm::game_storage::RefreshManifest(root, "stitched-snapshot");
}

namespace {

// Whether the game has a saved configuration. A failure to find out is a
// status like every other the cleanup reports: its callers include the
// desktop, which an exception would end.
absl::StatusOr<bool> private_config_exists(const fs::path& config_path) {
  std::error_code error;
  const bool exists = fs::exists(config_path, error);
  if (error)
    return absl::InternalError(
        TO_STRING("Failed to inspect private config \"" << config_path.string() << "\": " << error.message()));
  return exists;
}

absl::StatusOr<bool> read_stitching_invalidation_cleanup_state(
    const fs::path& config_path,
    const std::string& expected_invalidation_id) {
  bool has_config = false;
  HM_ASSIGN_OR_RETURN(has_config, private_config_exists(config_path));
  try {
    const YAML::Node cfg = has_config ? YAML::LoadFile(config_path.string()) : YAML::Node();
    HM_RETURN_IF_ERROR(validate_pending_stitching_invalidation(cfg, expected_invalidation_id));
    YAML::Node calibration;
    if (cfg && cfg.IsMap()) {
      const YAML::Node ui = cfg["hstream_ui"];
      if (ui && ui.IsMap())
        calibration = ui["stitching_calibration"];
    }
    return calibration && calibration["artifacts_invalidated"] && calibration["artifacts_invalidated"].IsScalar() &&
        calibration["artifacts_invalidated"].as<bool>();
  } catch (const YAML::Exception& ex) {
    return absl::InvalidArgumentError(
        TO_STRING("Failed to validate private config \"" << config_path.string() << "\": " << ex.what()));
  }
}

} // namespace

absl::StatusOr<bool> is_stitching_invalidation_cleanup_applied(
    const std::string& game_dir,
    const std::string& expected_invalidation_id) {
  if (game_dir.empty() || expected_invalidation_id.empty())
    return absl::InvalidArgumentError("Missing game directory or stitching invalidation ID");
  const fs::path game_dir_path(game_dir);
  auto config_transaction = GameConfigTransactionLock::Acquire(game_dir_path);
  if (!config_transaction.ok())
    return config_transaction.status();
  return read_stitching_invalidation_cleanup_state(
      hm::game_storage::StateDirectory(game_dir_path) / "config.yaml", expected_invalidation_id);
}

absl::Status clean_stitching_artifacts_locked(
    const fs::path& game_dir_path,
    YAML::Node& config,
    bool publish_config,
    bool preserve_synchronized_inputs,
    size_t* removed_count) {
  const std::string game_dir = game_dir_path.string();
  const fs::path cfg_file_path = hm::game_storage::StateDirectory(game_dir_path) / "config.yaml";
  // Counted in the caller's variable where there is one: it then holds what
  // was removed when a later deletion or the config publication fails.
  size_t counted_here = 0;
  size_t& removed_files = removed_count ? *removed_count : counted_here;
  auto clean_pattern = [&](const std::string& pattern) {
    return clean_files_matching(hm::game_storage::StateDirectory(game_dir_path), pattern, removed_files);
  };
  HM_RETURN_IF_ERROR(clean_pattern("hm_project.pto"));
  HM_RETURN_IF_ERROR(clean_pattern("autooptimiser_out.pto"));
  HM_RETURN_IF_ERROR(clean_pattern("*.pto"));
  HM_RETURN_IF_ERROR(clean_pattern("mapping_*.tif"));
  HM_RETURN_IF_ERROR(clean_pattern("mapping_*.tiff"));
  HM_RETURN_IF_ERROR(clean_pattern("stitching_canvas_provenance"));
  HM_RETURN_IF_ERROR(clean_pattern(kStitchGenerationArtifact));
  HM_RETURN_IF_ERROR(clean_pattern("panorama.tif"));
  HM_RETURN_IF_ERROR(clean_pattern(kPanoramaCropMaskArtifact));
  HM_RETURN_IF_ERROR(clean_pattern("seam_file.png"));
  HM_RETURN_IF_ERROR(clean_pattern("matches.png"));
  HM_RETURN_IF_ERROR(clean_pattern("keypoints.png"));
  HM_RETURN_IF_ERROR(clean_pattern("s.png"));
  HM_RETURN_IF_ERROR(clean_pattern("rink_mask_*.png"));
  if (!preserve_synchronized_inputs) {
    HM_RETURN_IF_ERROR(clean_pattern("left.png"));
    HM_RETURN_IF_ERROR(clean_pattern("right.png"));
  }

  if (publish_config) {
    try {
      if (preserve_synchronized_inputs) {
        remove_control_point_dependent_cache_keys(config);
      } else {
        remove_cleanable_stitching_cache_keys(config);
      }
      std::ostringstream out;
      if (!is_empty_yaml_document(config)) {
        out << config << "\n";
      }
      HM_RETURN_IF_ERROR(publish_game_config(game_dir_path, out.str()));
    } catch (const YAML::Exception& ex) {
      return absl::InternalError(
          TO_STRING("Failed to clean private config \"" << cfg_file_path.string() << "\": " << ex.what()));
    } catch (...) {
      return absl::InternalError(
          TO_STRING("Unknown error while cleaning private config \"" << cfg_file_path.string() << '"'));
    }
  }

  if (removed_files) {
    std::cout << "Removed " << removed_files
              << (preserve_synchronized_inputs ? " control-point-dependent stitch artifact file(s) from \""
                                               : " stitch artifact file(s) from \"")
              << game_dir << "\"\n";
  }
  return hm::game_storage::RefreshManifest(game_dir, "clean-stitching");
}

absl::Status clean_stitching_artifacts_impl(
    const std::string& game_dir,
    bool preserve_synchronized_inputs,
    const std::string& expected_invalidation_id,
    size_t* removed_count,
    bool standalone_clean) {
  if (removed_count)
    *removed_count = 0;
  if (game_dir.empty()) {
    return absl::InvalidArgumentError("Missing game directory");
  }

  const fs::path game_dir_path(game_dir);
  std::error_code ec;
  if (!fs::exists(game_dir_path, ec) || ec) {
    return absl::NotFoundError(TO_STRING("Game directory does not exist: " << game_dir));
  }

  // Every artifact owner follows Hugin -> config -> rink ordering. Holding all
  // three locks prevents clean from splitting a committed generation or
  // racing a config.yaml read-modify-write.
  auto hugin_lock = HuginProject::RecoverAndLock(game_dir_path);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_transaction = GameConfigTransactionLock::Acquire(game_dir_path);
  if (!config_transaction.ok())
    return config_transaction.status();

  const fs::path cfg_file_path = hm::game_storage::StateDirectory(game_dir_path) / "config.yaml";
  // Asked once: the config lock held here keeps the file from appearing or going.
  bool has_config = false;
  HM_ASSIGN_OR_RETURN(has_config, private_config_exists(cfg_file_path));
  YAML::Node config;
  if (has_config) {
    try {
      config = YAML::LoadFile(cfg_file_path.string());
      // An empty file cleans like a game without settings. Anything else has to be a map before a
      // key is read or removed: yaml-cpp would turn a sequence into one and publish that.
      if (config.IsDefined() && !config.IsNull() && !config.IsMap())
        return absl::InvalidArgumentError("Game config must be a map");
      if (standalone_clean) {
        HM_RETURN_IF_ERROR(recover_player_frame_selection(game_dir_path, config).status());
        HM_RETURN_IF_ERROR(reconcile_stitching_cleanup_output_locked(game_dir_path, config));
      }
      if (HasStitchingReframeIntent(config))
        return absl::FailedPreconditionError(
            "Cannot clean the saved alignment while a view edit is pending. Explicitly cancel that edit "
            "before requesting a new solve; the existing calibration has been preserved.");
      // A live rotation can acquire authorization after a caller's preflight.
      // Legacy saves with only a pending generation never held an authorization.
      const YAML::Node rink = std::as_const(config)["rink"];
      if (!standalone_clean && rink && rink.IsMap() && rink["stitched_output_pending_authorization_id"]) {
        bool active;
        HM_ASSIGN_OR_RETURN(active, live_stitched_output_authorization_is_active(config));
        if (active)
          return absl::AbortedError("Live stitched-output authorization prevents cleanup");
      }
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(
          "Cannot validate game configuration before cleanup: " + std::string(error.what()));
    }
  }
  // A retained plan binds the camera offsets and exact paired inputs. Even an
  // explicit clean only invalidates the solve until that plan is replaced.
  if (has_config && (standalone_clean || !preserve_synchronized_inputs)) {
    try {
      std::string selected_fingerprint;
      HM_ASSIGN_OR_RETURN(selected_fingerprint, player_frame_selection_fingerprint(config));
      if (!selected_fingerprint.empty())
        preserve_synchronized_inputs = true;
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError(
          "Cannot validate selected frames before cleanup: " + std::string(exception.what()));
    }
  }
  if (!expected_invalidation_id.empty()) {
    bool artifacts_invalidated = false;
    HM_ASSIGN_OR_RETURN(
        artifacts_invalidated, read_stitching_invalidation_cleanup_state(cfg_file_path, expected_invalidation_id));
    if (artifacts_invalidated)
      return absl::AbortedError("Stitching cleanup invalidation was already applied before artifact deletion");
  }

  return clean_stitching_artifacts_locked(
      game_dir_path, config, has_config, preserve_synchronized_inputs, removed_count);
}

absl::Status clean_stitching_artifacts(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    size_t* removed_files,
    bool standalone_clean) {
  return clean_stitching_artifacts_impl(
      game_dir, /*preserve_synchronized_inputs=*/false, expected_invalidation_id, removed_files, standalone_clean);
}

absl::Status clean_stitching_artifacts_from_control_points(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    size_t* removed_files,
    bool standalone_clean) {
  return clean_stitching_artifacts_impl(
      game_dir, /*preserve_synchronized_inputs=*/true, expected_invalidation_id, removed_files, standalone_clean);
}

enum class SeamValidationMode {
  kLayoutOnly,
  kContent,
  kNormalize,
  // For the published files of a load that then checks the seam's pixels on
  // its private copy: normalize a seam whose layout needs it, decode no other.
  kNormalizeLayout,
};

struct ConfiguredStitchAlgorithms {
  ControlPointSelection control_point_selection;
  ControlPointFiltering control_point_filtering;
  ControlPointResolution control_point_resolution;
  ControlPointMatcher control_point_matcher;
  MappingBackend mapping_backend;
  StitchProjection projection;
  std::vector<double> projection_parameters;
  StitchProjectionFraming projection_framing;
  StitchCameraSelection camera;
  std::string calibration_frame_selection_fingerprint;
  std::string manual_control_point_fingerprint;
};

absl::StatusOr<std::optional<ConfiguredStitchAlgorithms>> configured_stitch_algorithms(const YAML::Node& config) {
  try {
    const YAML::Node stitching = (config)["stitching"];
    if (!stitching || stitching.IsNull())
      return std::nullopt;
    if (!stitching.IsMap())
      return absl::InvalidArgumentError("stitching must be a map");
    const YAML::Node matcher_node = stitching["control_point_matcher"];
    const YAML::Node backend_node = stitching["mapping_backend"];
    const YAML::Node projection_node = stitching["projection"];
    const YAML::Node camera_node = stitching["camera_config"];
    const YAML::Node camera_fov_node = stitching["camera_fov"];
    const bool matcher_present = matcher_node && !matcher_node.IsNull();
    const bool backend_present = backend_node && !backend_node.IsNull();
    const bool projection_present = projection_node && !projection_node.IsNull();
    const bool camera_present = camera_node && !camera_node.IsNull();
    const bool camera_fov_present = (camera_fov_node && !camera_fov_node.IsNull()) ||
        (stitching["input_lens"] && !stitching["input_lens"].IsNull()) ||
        (stitching["input_cameras"] && !stitching["input_cameras"].IsNull());
    const bool resolution_present =
        stitching["control_point_resolution"] && !stitching["control_point_resolution"].IsNull();
    const bool selection_present =
        stitching["calibration_frame_selection"] && !stitching["calibration_frame_selection"].IsNull();
    if (!matcher_present && !backend_present && !projection_present && !camera_present && !camera_fov_present &&
        !resolution_present && !selection_present && !stitching["manual_control_points"] &&
        !stitching["control_point_filtering"] && !stitching["control_point_selection"])
      return std::nullopt;
    if ((matcher_present && !matcher_node.IsScalar()) || (backend_present && !backend_node.IsScalar()) ||
        (projection_present && !projection_node.IsScalar()) || (camera_present && !camera_node.IsScalar())) {
      return absl::InvalidArgumentError(
          "stitching matcher, mapping backend, projection, and camera configuration must be scalar values");
    }
    // This reads a bare game overlay, which may inherit the matcher. Load the
    // baseline once here and reuse it for the camera layering below.
    const auto baseline = hm::baseline_config::load();
    if (!baseline.ok())
      return baseline.status();
    ControlPointMatcher matcher;
    HM_ASSIGN_OR_RETURN(matcher, resolve_control_point_matcher(config, baseline->values));
    MappingBackend backend = MappingBackend::kNona;
    if (backend_present)
      HM_ASSIGN_OR_RETURN(backend, ParseMappingBackend(backend_node.as<std::string>()));
    StitchProjection projection =
        backend == MappingBackend::kNona ? StitchProjection::kGeneralPanini : StitchProjection::kRectilinear;
    if (projection_present)
      HM_ASSIGN_OR_RETURN(projection, ParseStitchProjection(projection_node.as<std::string>()));
    HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(backend, projection));
    std::vector<double> projection_parameters;
    HM_ASSIGN_OR_RETURN(projection_parameters, read_stitch_projection_parameters(config, projection));
    StitchProjectionFraming projection_framing;
    HM_ASSIGN_OR_RETURN(projection_framing, read_stitch_projection_framing(config));
    StitchCameraSelection camera;
    YAML::Node effective_camera_config = YAML::Clone(baseline->values);
    for (const char* key : {"camera_configs", "camera_config", "camera_fov", "input_lens", "input_cameras"}) {
      const YAML::Node value = stitching[key];
      if (value && value.IsDefined())
        effective_camera_config["stitching"][key] = YAML::Clone(value);
    }
    HM_ASSIGN_OR_RETURN(camera, read_stitch_camera_selection(effective_camera_config));
    if (backend == MappingBackend::kNona)
      HM_RETURN_IF_ERROR(ValidateStitchProjectionFraming(projection, projection_parameters, projection_framing));
    ControlPointResolution resolution;
    HM_ASSIGN_OR_RETURN(resolution, read_control_point_resolution(config));
    ControlPointFiltering filtering;
    HM_ASSIGN_OR_RETURN(filtering, read_control_point_filtering(config));
    std::string frame_selection;
    HM_ASSIGN_OR_RETURN(frame_selection, player_frame_selection_fingerprint(config));
    std::string manual_points;
    HM_ASSIGN_OR_RETURN(manual_points, manual_control_point_fingerprint(config));
    ControlPointSelection match_selection;
    HM_ASSIGN_OR_RETURN(match_selection, read_game_control_point_selection(config));
    return ConfiguredStitchAlgorithms{
        .control_point_selection = match_selection,
        .control_point_filtering = filtering,
        .control_point_resolution = resolution,
        .control_point_matcher = matcher,
        .mapping_backend = backend,
        .projection = projection,
        .projection_parameters = std::move(projection_parameters),
        .projection_framing = projection_framing,
        .camera = camera,
        .calibration_frame_selection_fingerprint = std::move(frame_selection),
        .manual_control_point_fingerprint = std::move(manual_points)};
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to read stitching mapping choices: " + std::string(exception.what()));
  }
}

absl::StatusOr<CanvasProvenanceCompatibility> check_stitch_algorithm_provenance_compatibility(
    const std::string& game_dir,
    const std::optional<HuginProject::CanvasProvenance>& provenance) {
  std::optional<ConfiguredStitchAlgorithms> configured;
  const auto local = load_game_config_file(hm::game_storage::StateDirectory(game_dir) / "config.yaml");
  if (!local.ok())
    return local.status();
  if (*local) {
    HM_ASSIGN_OR_RETURN(configured, configured_stitch_algorithms(**local));
    const auto geometry = HuginProject::CheckSavedRecordingGeometry(game_dir, **local);
    if (!geometry.ok())
      return CanvasProvenanceCompatibility{false, std::string(geometry.message())};
  }
  if (!configured.has_value()) {
    if (provenance && provenance->camera && !FrameFlips(provenance->camera->input_cameras).empty())
      return CanvasProvenanceCompatibility{false, "the source camera flips were cleared"};
    if (provenance && !provenance->manual_control_point_fingerprint.empty())
      return CanvasProvenanceCompatibility{false, "the manual control points were cleared"};
    if (provenance && !provenance->calibration_frame_selection_fingerprint.empty())
      return CanvasProvenanceCompatibility{false, "the selected calibration frame plan was cleared"};
    return CanvasProvenanceCompatibility{true, {}};
  }
  if (!provenance.has_value() || !provenance->mapping_backend.has_value() || !provenance->projection.has_value()) {
    return CanvasProvenanceCompatibility{
        false, "mapping algorithm provenance is missing; the selected backend and projection cannot be verified"};
  }
  if (!provenance->control_point_matcher.has_value() || !provenance->akaze_calibration_fingerprint.has_value()) {
    return CanvasProvenanceCompatibility{
        false, "control-point matcher provenance is missing; calibration inputs cannot be verified"};
  }
  if (provenance->manual_control_point_fingerprint != configured->manual_control_point_fingerprint)
    return CanvasProvenanceCompatibility{false, "the manual control points changed"};
  if (provenance->calibration_frame_selection_fingerprint != configured->calibration_frame_selection_fingerprint)
    return CanvasProvenanceCompatibility{false, "the selected calibration frame plan changed"};
  if (configured->manual_control_point_fingerprint.empty() &&
      provenance->control_point_selection.value_or(ControlPointSelection::kLegacy) !=
          configured->control_point_selection)
    return CanvasProvenanceCompatibility{false, "the control-point selection method changed"};
  if (configured->manual_control_point_fingerprint.empty() &&
      provenance->control_point_filtering.value_or(LegacyControlPointFiltering(*provenance->control_point_matcher)) !=
          configured->control_point_filtering)
    return CanvasProvenanceCompatibility{false, "the control-point geometric filtering changed"};
  if (*provenance->control_point_matcher != configured->control_point_matcher)
    return CanvasProvenanceCompatibility{false, "the selected control-point matcher changed"};
  if (configured->control_point_matcher == ControlPointMatcher::kSuperPointLightGlue &&
      provenance->control_point_resolution.value_or(ControlPointResolution::kNative) !=
          configured->control_point_resolution)
    return CanvasProvenanceCompatibility{false, "the selected control-point resolution changed"};
  if (!provenance->camera.has_value())
    return CanvasProvenanceCompatibility{false, "camera FOV provenance is missing"};
  if (*provenance->camera != configured->camera) {
    // The names are the recordings' paths in the game this canvas was made in.
    // A game staged under names of its own holds a registered link to each
    // recording: where those links say which configured source is which
    // recorded one, each record is compared with its own source's.
    const auto restated = stitch_cameras_under_recorded_names(game_dir, *provenance->camera, configured->camera);
    if (!restated.has_value() || *provenance->camera != *restated)
      return CanvasProvenanceCompatibility{false, "the selected camera configuration or source FOV changed"};
  }
  std::string expected_calibration = "not-applicable";
  if (configured->control_point_matcher == ControlPointMatcher::kAkazeHamming) {
    std::optional<AkazeCalibrationProfile> profile;
    HM_ASSIGN_OR_RETURN(profile, read_akaze_calibration_profile(game_dir));
    expected_calibration = profile.has_value() ? "sha256:" + profile->fingerprint : "absent";
  }
  if (*provenance->akaze_calibration_fingerprint != expected_calibration)
    return CanvasProvenanceCompatibility{false, "the AKAZE lens calibration profile changed"};
  if (*provenance->mapping_backend != configured->mapping_backend) {
    return CanvasProvenanceCompatibility{false, "the selected mapping backend changed"};
  }
  if (*provenance->projection != configured->projection) {
    return CanvasProvenanceCompatibility{false, "the selected output projection changed"};
  }
  const std::vector<double> generated_parameters =
      provenance->projection_parameters.value_or(DefaultStitchProjectionParameters(*provenance->projection));
  if (generated_parameters != configured->projection_parameters) {
    return CanvasProvenanceCompatibility{false, "the selected output projection parameters changed"};
  }
  if (configured->mapping_backend == MappingBackend::kNona &&
      (!provenance->projection_framing.has_value() ||
       *provenance->projection_framing != configured->projection_framing)) {
    return CanvasProvenanceCompatibility{false, "the selected output projection framing changed"};
  }
  return CanvasProvenanceCompatibility{true, {}};
}

// `private_copy` says artifact_dir is the load snapshot this call made, not
// the published artifacts: its files are already settled.
static absl::StatusOr<bool> validate_stitching_artifacts_locked(
    const std::string& artifact_dir,
    const std::string& game_dir,
    size_t max_output_width,
    SeamValidationMode seam_validation,
    const HuginProject::ArtifactLock& artifact_lock,
    CanvasSize* validated_canvas = nullptr,
    std::optional<StitchSourceSizes>* source_sizes = nullptr,
    bool private_copy = false) {
  bool up_to_date = test_dependency_tree(artifact_dir, /*add_rink_mask=*/false);
  if (!up_to_date) {
    return false;
  }
  const absl::Status artifact_bounds = validate_stitch_generation_artifact_bounds_at_directory(artifact_dir);
  if (!artifact_bounds.ok()) {
    std::cout << "Stitching artifacts are unsafe or exceed parser byte limits: " << artifact_bounds << std::endl;
    if (absl::IsNotFound(artifact_bounds) || absl::IsFailedPrecondition(artifact_bounds) ||
        absl::IsInvalidArgument(artifact_bounds)) {
      return false;
    }
    return artifact_bounds;
  }
  CanvasSize canvas_size;
  TiffPlacement p0;
  TiffPlacement p1;
  auto p0_status = read_tiff_placement(fs::path(artifact_dir) / "mapping_0000.tif", !private_copy);
  auto p1_status = read_tiff_placement(fs::path(artifact_dir) / "mapping_0001.tif", !private_copy);
  if (!p0_status.ok() || !p1_status.ok()) {
    const absl::Status placement_status = !p0_status.ok() ? p0_status.status() : p1_status.status();
    std::cout << "Stitching artifacts exist but mapping TIFF placement metadata is invalid: " << placement_status
              << std::endl;
    if (absl::IsNotFound(placement_status) || absl::IsFailedPrecondition(placement_status) ||
        absl::IsInvalidArgument(placement_status)) {
      return false;
    }
    return placement_status;
  }
  p0 = *p0_status;
  p1 = *p1_status;
  auto canvas_status = normalize_and_measure_canvas(&p0, &p1);
  if (!canvas_status.ok()) {
    std::cout << "Stitching artifacts exist but mapping canvas metadata is invalid: " << canvas_status.status()
              << std::endl;
    if (absl::IsNotFound(canvas_status.status()) || absl::IsFailedPrecondition(canvas_status.status()) ||
        absl::IsInvalidArgument(canvas_status.status())) {
      return false;
    }
    return canvas_status.status();
  }
  canvas_size = *canvas_status;
  auto provenance = HuginProject::ReadCanvasProvenanceAtDirectory(artifact_dir);
  if (!provenance.ok()) {
    if (absl::IsFailedPrecondition(provenance.status()) || absl::IsInvalidArgument(provenance.status()) ||
        absl::IsNotFound(provenance.status())) {
      std::cout << "Stitching canvas provenance is invalid: " << provenance.status() << std::endl;
      return false;
    }
    return provenance.status();
  }
  if (source_sizes) {
    *source_sizes = *provenance ? (*provenance)->source_sizes : std::nullopt;
    // A private copy links the two stills instead of holding them. For a
    // generation that records no sizes its caller reads them through the
    // pins those links lead to.
    if (!*source_sizes && !private_copy)
      *source_sizes = HuginProject::ReadSourceImageSizes(artifact_dir);
  }
  const auto compatibility = check_canvas_provenance_compatibility(
      *provenance, canvas_size, max_output_width, live_stitch_max_canvas_dimension());
  if (!compatibility.compatible) {
    std::cout << "Stitching artifacts require mapping regeneration because " << compatibility.reason << std::endl;
    return false;
  }
  CanvasProvenanceCompatibility algorithm_compatibility;
  // Stable load snapshots contain only artifacts. Check their provenance against
  // the source game's configuration, including any selected calibration plan.
  HM_ASSIGN_OR_RETURN(algorithm_compatibility, check_stitch_algorithm_provenance_compatibility(game_dir, *provenance));
  if (!algorithm_compatibility.compatible) {
    std::cout << "Stitching artifacts require mapping regeneration because " << algorithm_compatibility.reason
              << std::endl;
    return false;
  }
  const absl::Status remap_status = validate_remap_artifact_headers(fs::path(artifact_dir), p0, p1, !private_copy);
  if (absl::IsFailedPrecondition(remap_status) || absl::IsInvalidArgument(remap_status) ||
      absl::IsNotFound(remap_status)) {
    std::cout << "Stitching artifacts exist but remap TIFF metadata is invalid: " << remap_status << std::endl;
    return false;
  }
  HM_RETURN_IF_ERROR(remap_status);
  const fs::path seam_path = fs::path(artifact_dir) / "seam_file.png";
  absl::Status seam_status;
  switch (seam_validation) {
    case SeamValidationMode::kLayoutOnly:
      seam_status = HuginProject::ValidateSeamLayout(
          seam_path,
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height),
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height));
      break;
    case SeamValidationMode::kContent:
      seam_status = HuginProject::ValidateSeamForConfiguredArtifacts(
          seam_path,
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height),
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height));
      break;
    case SeamValidationMode::kNormalize:
      seam_status = HuginProject::ValidateAndNormalizeSeam(
          seam_path,
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height),
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height),
          1.0);
      break;
    case SeamValidationMode::kNormalizeLayout:
      seam_status = HuginProject::NormalizeSeamLayout(
          seam_path, static_cast<int>(canvas_size.width), static_cast<int>(canvas_size.height));
      break;
  }
  if (absl::IsFailedPrecondition(seam_status)) {
    std::cout << "Stitching artifacts exist but seam_file.png does not match the requested canvas: " << seam_status
              << std::endl;
    return false;
  }
  HM_RETURN_IF_ERROR(seam_status);
  if (validated_canvas != nullptr)
    *validated_canvas = canvas_size;
  return true;
}

absl::StatusOr<bool> is_stitching_configured(const std::string& game_dir, size_t max_output_width) {
  std::error_code directory_error;
  if (!fs::is_directory(game_dir, directory_error) || directory_error)
    return false;
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  return validate_stitching_artifacts_locked(
      hm::game_storage::StateDirectory(game_dir).string(),
      game_dir,
      max_output_width,
      SeamValidationMode::kContent,
      **artifact_lock);
}

struct StitchingArtifactLoadSnapshot::Impl {
  Impl(fs::path directory, fs::path source_directory)
      : directory(std::move(directory)), source_directory(std::move(source_directory)) {}
  ~Impl() {
    // A load that was handed the renderer's images made no snapshot at all.
    if (directory.empty())
      return;
    // A snapshot on local scratch leaves with its owner and was never part of
    // the game. The game's inventory then has something to forget only when
    // this load removed a snapshot that an earlier one had left in the game.
    if (!scratch)
      (void)remove_owned_directory(directory, kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
    if (!scratch || removed_stale_snapshots)
      refresh_manifest_after_cleanup(source_directory);
  }
  std::unique_ptr<LoadSnapshotScratch> scratch;
  // Why a stable copy is in the game and not on scratch, for the load's
  // timing record.
  std::string in_game_reason;
  bool removed_stale_snapshots{false};
  fs::path directory;
  fs::path source_directory;
  std::string expected_revision;
  std::string expected_generation_id;
  std::string expected_fingerprint;
  std::vector<PinnedLoadArtifact> artifacts;
};

StitchingArtifactLoadSnapshot::StitchingArtifactLoadSnapshot(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
StitchingArtifactLoadSnapshot::~StitchingArtifactLoadSnapshot() = default;
StitchingArtifactLoadSnapshot::StitchingArtifactLoadSnapshot(StitchingArtifactLoadSnapshot&& other) noexcept = default;
StitchingArtifactLoadSnapshot& StitchingArtifactLoadSnapshot::operator=(
    StitchingArtifactLoadSnapshot&& other) noexcept = default;

const fs::path& StitchingArtifactLoadSnapshot::directory() const {
  return impl_->directory;
}

absl::Status StitchingArtifactLoadSnapshot::verify() const {
  const bool metadata_is_reliable = stitch_artifact_metadata_is_reliable(impl_->source_directory);
  if (metadata_is_reliable) {
    HM_RETURN_IF_ERROR(
        verify_pinned_load_artifacts(hm::game_storage::StateDirectory(impl_->source_directory), impl_->artifacts));
    auto revision = stitch_artifact_revision_locked(impl_->source_directory);
    if (!revision.ok())
      return revision.status();
    if (*revision != impl_->expected_revision)
      return absl::AbortedError("Control-mask artifact paths changed while their pinned generation was loaded");
  } else {
    auto identity = stitch_artifact_content_identity_locked(hm::game_storage::StateDirectory(impl_->source_directory));
    // HM_TEST_STITCH_MISREAD_HANDOFF_VERIFY=1 stands in for one wrong block of a published file in
    // the one reading a load that was handed the renderer's images makes of it: this hash then
    // comes out as it would, as a fingerprint the sidecar does not record. Tests only.
    if (const char* misread = std::getenv("HM_TEST_STITCH_MISREAD_HANDOFF_VERIFY");
        misread != nullptr && std::string_view(misread) == "1" && identity.ok() && impl_->directory.empty()) {
      identity =
          absl::FailedPreconditionError("Hugin artifact contents do not have a matching version-3 generation identity");
    }
    if (!identity.ok())
      return identity.status();
    if (identity->generation_id != impl_->expected_generation_id ||
        identity->fingerprint != impl_->expected_fingerprint) {
      return absl::AbortedError("Control-mask artifact contents changed while their pinned generation was loaded");
    }
  }
  return absl::OkStatus();
}

namespace {

struct CreatedStitchingArtifactSnapshot {
  std::unique_ptr<StitchingArtifactLoadSnapshot> snapshot;
  StitchingArtifactLoadSnapshot::Impl* impl;
};

// Gives one copy in a snapshot a wrong byte and puts its times back, as a
// page that is wrong in this host's cache would have it. Tests only.
absl::Status corrupt_test_snapshot_copy(const fs::path& path) {
  const int descriptor = ::open(path.c_str(), O_RDWR | O_CLOEXEC | O_NOFOLLOW);
  struct stat metadata{};
  unsigned char byte = 0;
  bool corrupted = descriptor >= 0 && ::fstat(descriptor, &metadata) == 0 && metadata.st_size > 0 &&
      ::pread(descriptor, &byte, 1, metadata.st_size / 2) == 1;
  byte ^= 0x5a;
  const timespec times[2] = {metadata.st_atim, metadata.st_mtim};
  corrupted =
      corrupted && ::pwrite(descriptor, &byte, 1, metadata.st_size / 2) == 1 && ::futimens(descriptor, times) == 0;
  if (descriptor >= 0)
    ::close(descriptor);
  return corrupted ? absl::OkStatus()
                   : absl::InternalError("Unable to corrupt the test snapshot copy: " + path.string());
}

// Makes a stable snapshot's copies again from the published files, after
// dropping this host's cached pages of them. The first copy and both hashes of
// a load come from one reading of the published files through the page cache,
// so a page that is wrong there is wrong in all three. With the cached pages
// gone, the next read asks the filesystem again: on NFS, the server. Dropping
// them is advice the kernel may not follow, for a page that is mapped or
// still being written, so this is a second reading and not a proof.
absl::Status read_stable_snapshot_again(StitchingArtifactLoadSnapshot::Impl* snapshot) {
  for (const PinnedLoadArtifact& artifact : snapshot->artifacts)
    (void)::posix_fadvise(artifact.descriptor, 0, 0, POSIX_FADV_DONTNEED);
  HM_RETURN_IF_ERROR(wait_at_test_stitch_phase(
      "HM_TEST_STITCH_REREAD_DELAY_MS", "HM_TEST_STITCH_REREAD_MARKER", "HM_TEST_STITCH_REREAD_RELEASE"));
  const bool local_scratch = snapshot->scratch != nullptr;
  for (PinnedLoadArtifact& artifact : snapshot->artifacts) {
    const fs::path destination = snapshot->directory / artifact.name;
    std::error_code error;
    // A still that is a link to its pin holds no bytes of its own.
    if (!fs::is_regular_file(fs::symlink_status(destination, error)) || error)
      continue;
    fs::remove(destination, error);
    if (error)
      return absl::InternalError("Unable to replace a private stitch validation snapshot copy: " + error.message());
    HM_RETURN_IF_ERROR(expose_regular_snapshot_artifact(&artifact, destination, local_scratch));
  }
  return verify_pinned_load_artifacts(
      hm::game_storage::StateDirectory(snapshot->source_directory), snapshot->artifacts);
}

absl::StatusOr<CreatedStitchingArtifactSnapshot> create_stitching_artifact_snapshot(
    const fs::path& game_dir,
    bool stable_validation_snapshot) {
  using Impl = StitchingArtifactLoadSnapshot::Impl;
  bool removed_stale_snapshots = false;
  HM_RETURN_IF_ERROR(remove_stale_control_mask_snapshots(game_dir, &removed_stale_snapshots));
  // Pin first: what a stable snapshot holds decides where it can go.
  std::vector<PinnedLoadArtifact> artifacts;
  uint64_t snapshot_bytes = 0;
  const auto pin_artifact = [&](const char* name, bool required) -> absl::Status {
    auto artifact = pin_stitch_snapshot_artifact(hm::game_storage::StateDirectory(game_dir) / name);
    if (!artifact.ok()) {
      if (!required && absl::IsNotFound(artifact.status()))
        return absl::OkStatus();
      return artifact.status();
    }
    if (!is_linked_snapshot_still(name))
      snapshot_bytes += static_cast<uint64_t>(artifact->metadata.st_size);
    artifacts.push_back(std::move(*artifact));
    return absl::OkStatus();
  };
  if (stable_validation_snapshot) {
    for (const StitchSnapshotArtifactSpec& artifact : kStitchValidationSnapshotArtifacts)
      HM_RETURN_IF_ERROR(pin_artifact(artifact.name, artifact.required));
  } else {
    for (const char* name : kControlMaskLoadArtifacts)
      HM_RETURN_IF_ERROR(pin_artifact(name, /*required=*/true));
  }

  // The snapshot directory inside the game: the links of a trusted filesystem,
  // or a stable copy for which the host has no scratch.
  const auto create_in_game = [&]() -> absl::StatusOr<std::unique_ptr<Impl>> {
    std::string pattern =
        (hm::game_storage::StateDirectory(game_dir) / "hstream-control-mask-snapshot-XXXXXX").string();
    if (::mkdtemp(pattern.data()) == nullptr)
      return absl::InternalError("Unable to create a stable control-mask load snapshot");
    const fs::path directory(pattern);
    if (::chmod(pattern.c_str(), 0700) != 0) {
      std::error_code ignored;
      fs::remove(directory, ignored);
      return absl::InternalError("Unable to protect the stable control-mask load snapshot");
    }
    auto marker_status =
        write_owned_directory_marker(directory, kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
    if (!marker_status.ok()) {
      std::error_code ignored;
      fs::remove(directory, ignored);
      return marker_status;
    }
    auto in_game = std::make_unique<Impl>(directory, game_dir);
    in_game->removed_stale_snapshots = removed_stale_snapshots;
    return in_game;
  };
  // Fills a snapshot directory from the pins.
  const auto expose_artifacts = [&](const Impl& snapshot) -> absl::Status {
    const bool local_scratch = snapshot.scratch != nullptr;
    for (PinnedLoadArtifact& artifact : artifacts) {
      const fs::path destination = snapshot.directory / artifact.name;
      if (stable_validation_snapshot && !is_linked_snapshot_still(artifact.name)) {
        HM_RETURN_IF_ERROR(expose_regular_snapshot_artifact(&artifact, destination, local_scratch));
        continue;
      }
      std::error_code link_error;
      // HM_TEST_STITCH_SNAPSHOT_LINK_RESULT stands in for a filesystem that
      // has no symbolic links (unsupported), or that stores one and then does
      // not follow it to the pinned file (dangling, misdirected).
      const char* test_link = std::getenv("HM_TEST_STITCH_SNAPSHOT_LINK_RESULT");
      const std::string_view test_result = test_link != nullptr ? test_link : "";
      if (test_result == "unsupported") {
        link_error = std::make_error_code(std::errc::operation_not_supported);
      } else {
        fs::path target = fs::path("/proc/self/fd") / std::to_string(artifact.descriptor);
        if (test_result == "dangling")
          target = "hstream-test-no-such-file";
        else if (test_result == "misdirected")
          target = ".";
        fs::create_symlink(target, destination, link_error);
      }
      if (!link_error && stable_validation_snapshot) {
        // A link that was stored is not yet one that leads to the pin: a mount
        // with nosymfollow refuses to follow it, and a network filesystem
        // that resolves links itself takes it somewhere else. The dependency
        // check would then find the still missing and the load would report
        // a sound generation as not configured.
        struct stat through{};
        if (::stat(destination.c_str(), &through) != 0 || through.st_dev != artifact.metadata.st_dev ||
            through.st_ino != artifact.metadata.st_ino) {
          std::error_code ignored;
          fs::remove(destination, ignored);
          link_error = std::make_error_code(std::errc::no_link);
        }
      }
      if (!link_error)
        continue;
      if (!stable_validation_snapshot)
        return absl::InternalError("Unable to expose pinned control-mask artifact: " + link_error.message());
      // A stable snapshot on a filesystem without symbolic links, or with
      // links that do not lead to the pins, holds a copy of the still, as it
      // did before the stills were linked.
      HM_RETURN_IF_ERROR(expose_regular_snapshot_artifact(&artifact, destination, local_scratch));
    }
    return absl::OkStatus();
  };

  // A stable snapshot is a copy, and belongs on local disk when the host has
  // room for it. The symlink snapshot of a trusted filesystem stays in the game.
  std::unique_ptr<Impl> snapshot_impl;
  std::string in_game_reason;
  const char* in_game = std::getenv(kLoadSnapshotInGameVariable);
  if (stable_validation_snapshot && in_game != nullptr && std::string_view(in_game) == "1") {
    in_game_reason = "kept there by the diagnostic switch";
  } else if (stable_validation_snapshot) {
    if (auto scratch =
            LoadSnapshotScratch::Create(snapshot_bytes, LoadSnapshotScratch::Candidates(), &in_game_reason)) {
      snapshot_impl = std::make_unique<Impl>(scratch->directory(), game_dir);
      snapshot_impl->scratch = std::move(scratch);
      snapshot_impl->removed_stale_snapshots = removed_stale_snapshots;
    }
  }
  if (!snapshot_impl)
    HM_ASSIGN_OR_RETURN(snapshot_impl, create_in_game());
  HM_RETURN_IF_ERROR(wait_at_test_stitch_phase(
      "HM_TEST_STITCH_LOAD_SNAPSHOT_DELAY_MS",
      "HM_TEST_STITCH_LOAD_SNAPSHOT_MARKER",
      "HM_TEST_STITCH_LOAD_SNAPSHOT_RELEASE"));

  absl::Status exposed = expose_artifacts(*snapshot_impl);
  if (!exposed.ok() && !absl::IsAborted(exposed) && snapshot_impl->scratch) {
    // Scratch that qualified can still fail under the copy: a quota that free
    // space does not show, or another writer filling the disk. The copy is
    // then made in the game, as on a host without scratch. A source that
    // changed under the copy is not tried again. The notice names no status
    // code: the failure synthesis keeps every line that has one, and would
    // report this one as the cause of a later failure it has nothing to do
    // with (stitching/CalibrationFailure).
    std::cerr << "Stitcher load snapshot could not be made on local scratch (" << exposed.message()
              << "); making it in the game" << std::endl;
    snapshot_impl.reset();
    HM_ASSIGN_OR_RETURN(snapshot_impl, create_in_game());
    in_game_reason = "the copy on local scratch failed";
    exposed = expose_artifacts(*snapshot_impl);
  }
  HM_RETURN_IF_ERROR(exposed);
  // HM_TEST_STITCH_CORRUPT_FIRST_SNAPSHOT_COPY names an artifact whose first
  // copy gets one wrong byte. A copy made again later is left whole.
  if (const char* corrupt = std::getenv("HM_TEST_STITCH_CORRUPT_FIRST_SNAPSHOT_COPY");
      corrupt != nullptr && stable_validation_snapshot) {
    HM_RETURN_IF_ERROR(corrupt_test_snapshot_copy(snapshot_impl->directory / corrupt));
  }
  Impl* snapshot_impl_ptr = snapshot_impl.get();
  snapshot_impl_ptr->in_game_reason = std::move(in_game_reason);
  snapshot_impl_ptr->artifacts = std::move(artifacts);
  auto snapshot = std::make_unique<StitchingArtifactLoadSnapshot>(std::move(snapshot_impl));
  HM_RETURN_IF_ERROR(
      verify_pinned_load_artifacts(hm::game_storage::StateDirectory(game_dir), snapshot_impl_ptr->artifacts));
  return CreatedStitchingArtifactSnapshot{.snapshot = std::move(snapshot), .impl = snapshot_impl_ptr};
}

void retain_control_mask_load_artifacts(StitchingArtifactLoadSnapshot::Impl* snapshot) {
  // The links to the stills go with their pins: a descriptor number is reused.
  for (const PinnedLoadArtifact& artifact : snapshot->artifacts) {
    if (is_linked_snapshot_still(artifact.name)) {
      std::error_code ignored;
      fs::remove(snapshot->directory / artifact.name, ignored);
    }
  }
  snapshot->artifacts.erase(
      std::remove_if(
          snapshot->artifacts.begin(),
          snapshot->artifacts.end(),
          [](const PinnedLoadArtifact& artifact) { return !is_control_mask_load_artifact_name(artifact.name); }),
      snapshot->artifacts.end());
}

absl::StatusOr<LockedStitchingArtifacts> lock_stitching_artifacts_impl(
    const std::string& game_dir,
    size_t max_output_width,
    const std::optional<ValidatedStitchingArtifacts>& previously_validated,
    bool validate_generation_content,
    bool create_load_snapshot,
    bool accept_rendered_images = false) {
  // A load reports where its time goes in records that tile this call:
  // load-source-check (the artifact lock and the checks on the published
  // files), load-snapshot, and for a stable snapshot load-snapshot-check and
  // load-identity. Declared first, so the last one ends after the locals below.
  std::optional<hm::ScopedStepTimer> load_step;
  const auto begin_load_step = [&](const char* step) {
    load_step.reset();
    if (create_load_snapshot)
      load_step.emplace("stitcher", step);
  };
  begin_load_step("load-source-check");
  std::error_code directory_error;
  if (!fs::is_directory(game_dir, directory_error) || directory_error)
    return LockedStitchingArtifacts{};
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  // The stitcher's load takes an in-process render's images under this lock, or nobody does:
  // an offer that is still there when this load returns is released, so that images the size
  // of the control masks are not kept until the next render.
  struct ReleaseRenderedImages {
    bool armed;
    ~ReleaseRenderedImages() {
      if (armed)
        HuginProject::WithdrawRenderedImages();
    }
  } const release_rendered_images{accept_rendered_images};
  const bool metadata_is_reliable = stitch_artifact_metadata_is_reliable(game_dir);
  if (!validate_generation_content && metadata_is_reliable && previously_validated.has_value() &&
      !previously_validated->generation_id.empty() && !previously_validated->artifact_revision.empty() &&
      previously_validated->max_output_width == max_output_width &&
      previously_validated->max_canvas_dimension == live_stitch_max_canvas_dimension()) {
    auto artifact_revision = stitch_artifact_revision_locked(game_dir);
    if (artifact_revision.ok() && *artifact_revision == previously_validated->artifact_revision &&
        test_dependency_tree(hm::game_storage::StateDirectory(game_dir).string(), /*add_rink_mask=*/false)) {
      auto provenance = HuginProject::ReadCanvasProvenance(game_dir, **artifact_lock);
      if (provenance.ok()) {
        CanvasProvenanceCompatibility algorithm_compatibility;
        HM_ASSIGN_OR_RETURN(
            algorithm_compatibility, check_stitch_algorithm_provenance_compatibility(game_dir, *provenance));
        if (algorithm_compatibility.compatible) {
          auto sizes = *provenance ? (*provenance)->source_sizes : std::nullopt;
          if (!sizes)
            sizes = HuginProject::ReadSourceImageSizes(hm::game_storage::StateDirectory(game_dir));
          return LockedStitchingArtifacts{
              .source_sizes = sizes,
              .artifact_lock = std::move(*artifact_lock),
              .canvas_size = previously_validated->canvas_size,
              .generation_id = previously_validated->generation_id,
              .artifact_revision = std::move(*artifact_revision),
              .content_validated = previously_validated->content_validated,
          };
        }
      }
    }
    if (!artifact_revision.ok() && !absl::IsNotFound(artifact_revision.status()))
      return artifact_revision.status();
  }
  CanvasSize canvas_size;
  std::optional<StitchSourceSizes> source_sizes;
  std::string validated_bindings;
  const bool stable_load_snapshot = create_load_snapshot && !metadata_is_reliable;
  // The generation this process rendered and published, when the sidecar still names it with
  // its bindings unchanged: its maps and seam can come from the renderer's images.
  std::optional<StitchArtifactContentIdentity> rendered_identity;
  if (accept_rendered_images) {
    auto bound = stitch_artifact_bound_identity_locked(game_dir);
    if (bound.ok() && bound->has_value() &&
        HuginProject::HasRenderedImages((*bound)->generation_id, (*bound)->fingerprint))
      rendered_identity = std::move(*bound);
  }
  // A stable snapshot gets the seam's content check below, on the bytes that
  // are loaded. Decoding the published seam for the same check first would
  // only repeat it, so that pass does what the snapshot cannot: normalize.
  // The renderer's labels were checked before they were published.
  const SeamValidationMode source_seam_validation = !validate_generation_content ? SeamValidationMode::kLayoutOnly
      : stable_load_snapshot || rendered_identity.has_value()                    ? SeamValidationMode::kNormalizeLayout
                                                                                 : SeamValidationMode::kNormalize;
  for (int attempt = 0; attempt < 2; ++attempt) {
    auto bindings_before_validation = stitch_artifact_binding_revision_locked(game_dir);
    if (!bindings_before_validation.ok()) {
      if (absl::IsNotFound(bindings_before_validation.status()))
        return LockedStitchingArtifacts{};
      return bindings_before_validation.status();
    }
    bool configured = false;
    HM_ASSIGN_OR_RETURN(
        configured,
        validate_stitching_artifacts_locked(
            hm::game_storage::StateDirectory(game_dir).string(),
            game_dir,
            max_output_width,
            source_seam_validation,
            **artifact_lock,
            &canvas_size,
            &source_sizes));
    if (!configured)
      return LockedStitchingArtifacts{};
    std::string bindings_after_validation;
    HM_ASSIGN_OR_RETURN(bindings_after_validation, stitch_artifact_binding_revision_locked(game_dir));
    if (*bindings_before_validation == bindings_after_validation) {
      validated_bindings = std::move(bindings_after_validation);
      break;
    }
    if (attempt == 1)
      return absl::AbortedError("Stitch artifacts changed repeatedly while their content was validated");
  }
  HM_RETURN_IF_ERROR(wait_at_test_stitch_phase(
      "HM_TEST_STITCH_POST_VALIDATION_DELAY_MS",
      "HM_TEST_STITCH_POST_VALIDATION_MARKER",
      "HM_TEST_STITCH_POST_VALIDATION_RELEASE"));
  std::string generation_id;
  if (!stable_load_snapshot && validate_generation_content) {
    HM_ASSIGN_OR_RETURN(generation_id, HuginProject::GenerationId(game_dir, **artifact_lock));
  } else if (!stable_load_snapshot) {
    HM_ASSIGN_OR_RETURN(generation_id, stitch_artifact_preflight_generation_id_locked(game_dir));
  }
  std::string artifact_revision;
  HM_ASSIGN_OR_RETURN(artifact_revision, stitch_artifact_revision_locked(game_dir));
  std::string verified_bindings;
  HM_ASSIGN_OR_RETURN(verified_bindings, stitch_artifact_binding_revision_locked(game_dir));
  if (verified_bindings != validated_bindings)
    return absl::AbortedError("Stitch artifacts changed after their content was validated");
  if (rendered_identity.has_value()) {
    // The checks above ran on the published files. The sidecar and the bindings are read once
    // more, and only then are the images taken: one load gets them.
    std::shared_ptr<const PanoramaRendered> rendered;
    auto bound = stitch_artifact_bound_identity_locked(game_dir);
    if (bound.ok() && bound->has_value() && (*bound)->generation_id == rendered_identity->generation_id &&
        (*bound)->fingerprint == rendered_identity->fingerprint)
      rendered = HuginProject::TakeRenderedImages(rendered_identity->generation_id, rendered_identity->fingerprint);
    if (rendered != nullptr &&
        (static_cast<size_t>(rendered->maps.canvas.width) != canvas_size.width ||
         static_cast<size_t>(rendered->maps.canvas.height) != canvas_size.height))
      rendered.reset();
    if (rendered != nullptr) {
      begin_load_step("load-snapshot");
      load_step->set_detail("rendered images");
      auto handed_over = std::make_unique<StitchingArtifactLoadSnapshot::Impl>(fs::path(), game_dir);
      handed_over->expected_revision = artifact_revision;
      handed_over->expected_generation_id = rendered_identity->generation_id;
      handed_over->expected_fingerprint = rendered_identity->fingerprint;
      return LockedStitchingArtifacts{
          .source_sizes = source_sizes,
          .artifact_lock = std::move(*artifact_lock),
          .load_snapshot = std::make_unique<StitchingArtifactLoadSnapshot>(std::move(handed_over)),
          .canvas_size = {.width = canvas_size.width, .height = canvas_size.height},
          .generation_id = std::move(rendered_identity->generation_id),
          .artifact_revision = std::move(artifact_revision),
          .content_validated = validate_generation_content,
          .rendered = std::move(rendered),
      };
    }
    // The images went to another load or do not fit: this one reads the files, whose seam has
    // only had its layout checked so far. A stable snapshot decodes it below.
    if (!stable_load_snapshot && validate_generation_content) {
      const absl::Status seam_status = HuginProject::ValidateSeamForConfiguredArtifacts(
          hm::game_storage::StateDirectory(game_dir) / "seam_file.png",
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height),
          static_cast<int>(canvas_size.width),
          static_cast<int>(canvas_size.height));
      if (absl::IsFailedPrecondition(seam_status)) {
        std::cout << "Stitching artifacts exist but seam_file.png does not match the requested canvas: " << seam_status
                  << std::endl;
        return LockedStitchingArtifacts{};
      }
      HM_RETURN_IF_ERROR(seam_status);
    }
  }
  std::unique_ptr<StitchingArtifactLoadSnapshot> load_snapshot;
  if (create_load_snapshot) {
    begin_load_step("load-snapshot");
    CreatedStitchingArtifactSnapshot created_snapshot;
    HM_ASSIGN_OR_RETURN(created_snapshot, create_stitching_artifact_snapshot(game_dir, stable_load_snapshot));
    std::unique_ptr<StitchingArtifactLoadSnapshot> snapshot = std::move(created_snapshot.snapshot);
    StitchingArtifactLoadSnapshot::Impl* snapshot_impl = created_snapshot.impl;
    // The record says where the snapshot is, and for a copy kept in the game
    // why scratch was not used. Nothing else in a log does.
    load_step->set_detail(
        snapshot_impl->scratch     ? std::string("copy on local scratch")
            : stable_load_snapshot ? "copy in the game: " + snapshot_impl->in_game_reason
                                   : std::string("pinned files"));
    if (stable_load_snapshot) {
      HM_RETURN_IF_ERROR(wait_at_test_stitch_phase(
          "HM_TEST_STITCH_STABLE_VALIDATION_DELAY_MS",
          "HM_TEST_STITCH_STABLE_VALIDATION_MARKER",
          "HM_TEST_STITCH_STABLE_VALIDATION_RELEASE"));
      bool snapshot_configured = false;
      CanvasSize snapshot_canvas;
      absl::StatusOr<StitchArtifactContentIdentity> snapshot_identity = absl::UnknownError("not read");
      bool read_again = false;
      for (;;) {
        begin_load_step("load-snapshot-check");
        HM_ASSIGN_OR_RETURN(
            snapshot_configured,
            validate_stitching_artifacts_locked(
                snapshot->directory(),
                game_dir,
                max_output_width,
                validate_generation_content ? SeamValidationMode::kContent : SeamValidationMode::kLayoutOnly,
                **artifact_lock,
                &snapshot_canvas,
                &source_sizes,
                /*private_copy=*/true));
        if (!snapshot_configured)
          return LockedStitchingArtifacts{};
        begin_load_step("load-identity");
        snapshot_identity = stitch_artifact_content_identity_locked(snapshot->directory());
        if (read_again || snapshot_identity.ok() || !absl::IsFailedPrecondition(snapshot_identity.status()) ||
            !stitch_generation_identity_records_contents(snapshot->directory())) {
          break;
        }
        // The copy does not have the contents its version-3 identity records.
        // Either the published files changed without their identity, which
        // the code below settles by giving them a new generation, or this
        // host read them wrong: the copy, its hash and the later hash of the
        // published files all come from the same cached pages. Giving a
        // sound generation a new identity from a wrong page would unbind its
        // rink mask and scoreboard and write the wrong fingerprint beside the
        // artifacts. So the published files are read once more from the
        // filesystem, and checked and hashed again, before that conclusion.
        begin_load_step("load-snapshot");
        load_step->set_detail(snapshot_impl->scratch ? "second copy on local scratch" : "second copy in the game");
        HM_RETURN_IF_ERROR(read_stable_snapshot_again(snapshot_impl));
        read_again = true;
      }
      if (read_again && snapshot_identity.ok()) {
        // No status code in this line: see the notice about scratch above.
        std::cerr << "Stitcher load: the first copy of the stitching artifacts did not have the contents their "
                     "identity records, and a second read of the published files did. This host's first reading "
                     "of them was wrong."
                  << std::endl;
      }
      if (!source_sizes) {
        // The generation records no source sizes. They come from the headers
        // of the two stills this load pinned, which are the files its
        // dependency check read, not from whatever the paths named earlier.
        const auto pinned_still = [&](const char* name) {
          for (const PinnedLoadArtifact& artifact : snapshot_impl->artifacts) {
            if (artifact.name == name)
              return artifact.descriptor;
          }
          return -1;
        };
        source_sizes = HuginProject::ReadSourceImageSizes(pinned_still("left.png"), pinned_still("right.png"));
      }
      if (!snapshot_identity.ok() && absl::IsFailedPrecondition(snapshot_identity.status())) {
        std::string current_generation_id;
        HM_ASSIGN_OR_RETURN(current_generation_id, HuginProject::GenerationId(game_dir, **artifact_lock));
        std::error_code remove_error;
        fs::remove(snapshot->directory() / kStitchGenerationArtifact, remove_error);
        if (remove_error) {
          return absl::InternalError(
              "Unable to replace a legacy private snapshot generation identity: " + remove_error.message());
        }
        auto current_identity =
            pin_stitch_snapshot_artifact(hm::game_storage::StateDirectory(game_dir) / kStitchGenerationArtifact);
        if (!current_identity.ok())
          return current_identity.status();
        HM_RETURN_IF_ERROR(expose_regular_snapshot_artifact(
            &*current_identity, snapshot->directory() / kStitchGenerationArtifact, snapshot_impl->scratch != nullptr));
        HM_ASSIGN_OR_RETURN(snapshot_identity, stitch_artifact_content_identity_locked(snapshot->directory()));
        if (snapshot_identity->generation_id != current_generation_id) {
          return absl::AbortedError(
              "Stitch artifact contents changed while their stable validation snapshot was inspected");
        }
        HM_ASSIGN_OR_RETURN(artifact_revision, stitch_artifact_revision_locked(game_dir));
      }
      if (!snapshot_identity.ok())
        return snapshot_identity.status();
      generation_id = snapshot_identity->generation_id;
      canvas_size = snapshot_canvas;
      snapshot_impl->expected_generation_id = generation_id;
      snapshot_impl->expected_fingerprint = std::move(snapshot_identity->fingerprint);
      retain_control_mask_load_artifacts(snapshot_impl);
    }
    snapshot_impl->expected_revision = artifact_revision;
    if (create_load_snapshot) {
      load_snapshot = std::move(snapshot);
    }
  }
  return LockedStitchingArtifacts{
      .source_sizes = source_sizes,
      .artifact_lock = std::move(*artifact_lock),
      .load_snapshot = std::move(load_snapshot),
      .canvas_size = {.width = canvas_size.width, .height = canvas_size.height},
      .generation_id = std::move(generation_id),
      .artifact_revision = std::move(artifact_revision),
      .content_validated = validate_generation_content,
  };
}

} // namespace

absl::StatusOr<LockedStitchingArtifacts> lock_validated_stitching_artifacts(
    const std::string& game_dir,
    size_t max_output_width) {
  return lock_stitching_artifacts_impl(
      game_dir,
      max_output_width,
      std::nullopt,
      /*validate_generation_content=*/true,
      /*create_load_snapshot=*/false);
}

absl::StatusOr<LockedStitchingArtifacts> lock_stitching_artifacts_for_load(
    const std::string& game_dir,
    size_t max_output_width) {
  return lock_stitching_artifacts_impl(
      game_dir,
      max_output_width,
      std::nullopt,
      /*validate_generation_content=*/true,
      /*create_load_snapshot=*/true);
}

absl::StatusOr<LockedStitchingArtifacts> lock_stitching_artifacts_for_stitcher(
    const std::string& game_dir,
    size_t max_output_width) {
  return lock_stitching_artifacts_impl(
      game_dir,
      max_output_width,
      std::nullopt,
      /*validate_generation_content=*/true,
      /*create_load_snapshot=*/true,
      /*accept_rendered_images=*/true);
}

uint64_t stitch_snapshot_destination_resets_for_testing() {
  return snapshot_destination_resets.load(std::memory_order_relaxed);
}

absl::StatusOr<LockedStitchingArtifacts> lock_preflight_stitching_artifacts(
    const std::string& game_dir,
    size_t max_output_width,
    const std::optional<ValidatedStitchingArtifacts>& previously_validated) {
  return lock_stitching_artifacts_impl(
      game_dir,
      max_output_width,
      previously_validated,
      /*validate_generation_content=*/false,
      /*create_load_snapshot=*/false);
}

absl::Status validate_stitch_seam_repair_artifact_bounds(const std::string& game_dir) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  return validate_stitch_seam_repair_artifact_bounds_locked(game_dir);
}

absl::StatusOr<bool> stitching_artifacts_exceed_live_canvas_limit(
    const std::string& game_dir,
    size_t max_output_width) {
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  bool up_to_date = test_dependency_tree(hm::game_storage::StateDirectory(game_dir).string(), /*add_rink_mask=*/false);
  if (!up_to_date) {
    return false;
  }
  HM_RETURN_IF_ERROR(validate_stitch_seam_repair_artifact_bounds_locked(game_dir));
  const auto max_canvas_dimension = live_stitch_max_canvas_dimension();
  if (!max_canvas_dimension.has_value()) {
    return false;
  }
  CanvasSize canvas_size;
  HM_ASSIGN_OR_RETURN(canvas_size, get_mapping_canvas_size(fs::path(game_dir)));
  CanvasSize effective_canvas_size = canvas_size;
  if (max_output_width > 0) {
    HM_ASSIGN_OR_RETURN(effective_canvas_size, get_effective_mapping_canvas_size(fs::path(game_dir), max_output_width));
  }
  return artifacts_exceed_live_canvas_limit(canvas_size, effective_canvas_size, *max_canvas_dimension);
}

absl::StatusOr<LockedCanvasRegenerationCheck> lock_canvas_regeneration_check(
    const std::string& game_dir,
    size_t max_output_width) {
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  auto compatibility = check_canvas_constraint_locked(game_dir, max_output_width);
  if (!compatibility.ok())
    return compatibility.status();
  return LockedCanvasRegenerationCheck{
      .artifact_lock = std::move(*artifact_lock),
      .artifacts_compatible = compatibility->artifacts_compatible,
      .requires_regeneration = compatibility->requires_regeneration,
  };
}

absl::StatusOr<bool> stitching_artifacts_require_canvas_regeneration(
    const std::string& game_dir,
    size_t max_output_width) {
  LockedCanvasRegenerationCheck check;
  HM_ASSIGN_OR_RETURN(check, lock_canvas_regeneration_check(game_dir, max_output_width));
  return check.requires_regeneration;
}

absl::StatusOr<StitchingCanvasSize> stitching_canvas_size(const std::string& game_dir, size_t max_output_width) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  auto artifact_lock = HuginProject::RecoverAndLock(game_dir);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  HM_RETURN_IF_ERROR(validate_stitch_seam_repair_artifact_bounds_locked(game_dir));
  CanvasSize canvas_size;
  if (max_output_width > 0) {
    HM_ASSIGN_OR_RETURN(canvas_size, get_effective_mapping_canvas_size(fs::path(game_dir), max_output_width));
  } else {
    HM_ASSIGN_OR_RETURN(canvas_size, get_mapping_canvas_size(fs::path(game_dir)));
  }
  return StitchingCanvasSize{.width = canvas_size.width, .height = canvas_size.height};
}

absl::Status maybe_create_default_seam_file(const std::string& game_dir, size_t max_output_width) {
  if (game_dir.empty()) {
    return absl::InvalidArgumentError("Game dir is empty");
  }

  const fs::path root = fs::path(game_dir);
  auto artifact_lock = HuginProject::RecoverAndLock(root);
  if (!artifact_lock.ok())
    return artifact_lock.status();
  HM_RETURN_IF_ERROR(validate_stitch_seam_repair_artifact_bounds_locked(root));
  const fs::path seam_path = hm::game_storage::StateDirectory(root) / "seam_file.png";

  const fs::path mapping0_path = hm::game_storage::StateDirectory(root) / "mapping_0000.tif";
  const fs::path mapping1_path = hm::game_storage::StateDirectory(root) / "mapping_0001.tif";
  if (!fs::exists(mapping0_path) || !fs::exists(mapping1_path)) {
    return absl::NotFoundError(
        TO_STRING("Cannot create default seam_file.png; missing mapping TIFFs under " << root.string()));
  }

  TiffPlacement p0;
  TiffPlacement p1;
  HM_ASSIGN_OR_RETURN(p0, read_tiff_placement(mapping0_path));
  HM_ASSIGN_OR_RETURN(p1, read_tiff_placement(mapping1_path));

  CanvasSize measured_canvas;
  HM_ASSIGN_OR_RETURN(measured_canvas, normalize_and_measure_canvas(&p0, &p1));
  CanvasSize effective_canvas = measured_canvas;
  double selected_scale = 1.0;
  if (max_output_width > 0) {
    const ScaledCanvas scaled = scale_canvas_to_max_output_width(p0, p1, measured_canvas, max_output_width);
    effective_canvas = scaled.size;
    selected_scale = scaled.scale;
  }
  const int canvas_width = static_cast<int>(effective_canvas.width);
  const int canvas_height = static_cast<int>(effective_canvas.height);
  const absl::Status seam_status = HuginProject::ValidateAndNormalizeSeam(
      seam_path,
      static_cast<int>(measured_canvas.width),
      static_cast<int>(measured_canvas.height),
      canvas_width,
      canvas_height,
      selected_scale);
  if (seam_status.ok())
    return absl::OkStatus();
  if (!absl::IsFailedPrecondition(seam_status))
    return seam_status;

  if (!hard_seam_fallback_enabled()) {
    return absl::FailedPreconditionError(TO_STRING(
        "A usable seam_file.png is required under " << root.string()
                                                    << "; refusing to generate a hard-seam fallback: " << seam_status
                                                    << ". Regenerate it with enblend or set "
                                                       "HM_ALLOW_HARD_SEAM_FALLBACK=1 to explicitly "
                                                       "allow the fallback"));
  }
  std::cerr << "Existing seam mask is unusable; HM_ALLOW_HARD_SEAM_FALLBACK=1 permits regeneration: " << seam_status
            << std::endl;

  std::optional<HuginProject::CanvasProvenance> provenance;
  HM_ASSIGN_OR_RETURN(provenance, HuginProject::ReadCanvasProvenanceLocked(root));
  if (provenance && provenance->mapping_backend == MappingBackend::kNona && provenance->projection_framing &&
      provenance->projection_framing->auto_crop)
    return HuginProject::RepairCroppedSeam(seam_path, canvas_width, canvas_height, selected_scale);

  const int x0 = static_cast<int>(std::floor(p0.x_px * selected_scale));
  const int y0 = static_cast<int>(std::floor(p0.y_px * selected_scale));
  const int x1 = static_cast<int>(std::floor(p1.x_px * selected_scale));
  const int y1 = static_cast<int>(std::floor(p1.y_px * selected_scale));

  const int x0_end = static_cast<int>(std::ceil((p0.x_px + p0.width) * selected_scale));
  const int x1_end = static_cast<int>(std::ceil((p1.x_px + p1.width) * selected_scale));

  const int overlap_start = std::max(x0, x1);
  const int overlap_end = std::min(x0_end, x1_end);

  int seam_x = canvas_width / 2;
  if (overlap_end > overlap_start) {
    seam_x = overlap_start + (overlap_end - overlap_start) / 2;
  } else if (x1 > x0) {
    seam_x = x1;
  }
  seam_x = std::clamp(seam_x, 0, canvas_width);

  // NOTE: hm-cupano inverts the seam mask at load time and uses 1 for image 0 (left) and 0 for image 1 (right).
  // Creating {0,255} (then inverted) yields {1,0} respectively.
  cv::Mat mask;
  try {
    mask = cv::Mat(canvas_height, canvas_width, CV_8U, cv::Scalar(0));
  } catch (const cv::Exception& exception) {
    return absl::ResourceExhaustedError("Unable to allocate fallback seam: " + std::string(exception.what()));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate fallback seam");
  }
  if (seam_x < canvas_width) {
    mask.colRange(seam_x, canvas_width).setTo(255);
  }

  const int y0_end = static_cast<int>(std::ceil((p0.y_px + p0.height) * selected_scale));
  const int y1_end = static_cast<int>(std::ceil((p1.y_px + p1.height) * selected_scale));
  const int x0_clamped = std::clamp(x0, 0, canvas_width);
  const int x0_end_clamped = std::clamp(x0_end, 0, canvas_width);
  const int x1_clamped = std::clamp(x1, 0, canvas_width);
  const int x1_end_clamped = std::clamp(x1_end, 0, canvas_width);

  for (int y = 0; y < canvas_height; ++y) {
    const bool in0 = y >= y0 && y < y0_end;
    const bool in1 = y >= y1 && y < y1_end;
    if (!in0 && !in1) {
      continue;
    }

    uint8_t* row = mask.ptr<uint8_t>(y);
    if (in0 && !in1) {
      std::fill(row + x0_clamped, row + x0_end_clamped, static_cast<uint8_t>(0));
    } else if (in1 && !in0) {
      std::fill(row + x1_clamped, row + x1_end_clamped, static_cast<uint8_t>(255));
    }
  }

  try {
    if (!cv::imwrite(seam_path.string(), mask)) {
      return absl::InternalError(TO_STRING("Failed to write seam mask: " << seam_path.string()));
    }
  } catch (const cv::Exception& exception) {
    return absl::InternalError("Unable to encode fallback seam: " + std::string(exception.what()));
  }

  std::cout << "Created fallback seam mask: " << seam_path.string() << " (" << canvas_width << "x" << canvas_height
            << ")" << std::endl;
  return HuginProject::ValidateAndNormalizeSeam(seam_path, canvas_width, canvas_height);
}

bool can_configure_stitching(const YAML::Node& config) {
  return true;
}

std::string read_scalar_or_default(
    const YAML::Node& root,
    const std::initializer_list<std::string>& path,
    const std::string& fallback) {
  YAML::Node current = root;
  for (const std::string& key : path) {
    if (!current || !current.IsMap())
      return fallback;
    const std::optional<YAML::Node> next = map_child(current, key);
    if (!next.has_value() || !next->IsDefined())
      return fallback;
    current.reset(*next);
  }
  return current && current.IsScalar() ? current.as<std::string>() : fallback;
}

absl::StatusOr<bool> read_bool_or_default(
    const YAML::Node& root,
    const std::initializer_list<std::string>& path,
    bool fallback) {
  YAML::Node current = root;
  std::string display_path;
  for (const std::string& key : path) {
    if (!display_path.empty())
      display_path += ".";
    display_path += key;
    if (!current || !current.IsMap())
      return fallback;
    const std::optional<YAML::Node> next = map_child(current, key);
    if (!next.has_value() || !next->IsDefined())
      return fallback;
    current.reset(*next);
  }
  if (!current)
    return fallback;
  if (!current.IsScalar())
    return absl::InvalidArgumentError(display_path + " must be a boolean scalar");
  try {
    return current.as<bool>();
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(display_path + " must be true or false: " + exception.what());
  }
}

absl::StatusOr<StitchingBackendChoices> read_stitching_backend_choices(const YAML::Node& config) {
  ControlPointMatcher control_point_matcher;
  MappingBackend mapping_backend = MappingBackend::kNona;
  bool run_autooptimizer = true;
  StitchProjection projection = StitchProjection::kGeneralPanini;
  HM_ASSIGN_OR_RETURN(control_point_matcher, resolve_control_point_matcher(config));
  HM_ASSIGN_OR_RETURN(
      mapping_backend,
      ParseMappingBackend(
          read_scalar_or_default(config, {"stitching", "mapping_backend"}, MappingBackendName(mapping_backend))));
  HM_ASSIGN_OR_RETURN(
      run_autooptimizer, read_bool_or_default(config, {"stitching", "run_autooptimizer"}, run_autooptimizer));
  HM_ASSIGN_OR_RETURN(
      projection,
      ParseStitchProjection(read_scalar_or_default(
          config,
          {"stitching", "projection"},
          mapping_backend == MappingBackend::kNona ? StitchProjectionName(StitchProjection::kGeneralPanini)
                                                   : StitchProjectionName(StitchProjection::kRectilinear))));
  std::vector<double> projection_parameters;
  HM_ASSIGN_OR_RETURN(projection_parameters, read_stitch_projection_parameters(config, projection));
  StitchProjectionFraming projection_framing;
  HM_ASSIGN_OR_RETURN(projection_framing, read_stitch_projection_framing(config));
  StitchCameraSelection camera;
  HM_ASSIGN_OR_RETURN(camera, read_stitch_camera_selection(config));
  if (camera.requires_lens_mapping() && mapping_backend != MappingBackend::kNona)
    return absl::InvalidArgumentError("Input lens correction requires the NONA mapping backend");
  HM_RETURN_IF_ERROR(ValidateMappingBackendProjection(mapping_backend, projection));
  if (mapping_backend == MappingBackend::kNona)
    HM_RETURN_IF_ERROR(ValidateStitchProjectionFraming(projection, projection_parameters, projection_framing));
  ControlPointResolution resolution;
  HM_ASSIGN_OR_RETURN(resolution, read_control_point_resolution(config));
  ControlPointFiltering filtering;
  HM_ASSIGN_OR_RETURN(filtering, read_control_point_filtering(config));
  hm::onnx::ExecutionProvider provider;
  HM_ASSIGN_OR_RETURN(provider, read_control_point_execution_provider(config));
  std::string frame_selection;
  HM_ASSIGN_OR_RETURN(frame_selection, player_frame_selection_fingerprint(config));
  std::string manual_points;
  HM_ASSIGN_OR_RETURN(manual_points, manual_control_point_fingerprint(config));
  ControlPointSelection selection;
  HM_ASSIGN_OR_RETURN(selection, read_control_point_selection(config));
  return StitchingBackendChoices{
      std::string(ControlPointMatcherName(control_point_matcher)),
      std::string(MappingBackendName(mapping_backend)),
      std::string(StitchProjectionName(projection)),
      run_autooptimizer,
      std::move(projection_parameters),
      projection_framing,
      camera,
      resolution,
      provider,
      std::move(frame_selection),
      std::move(manual_points),
      filtering,
      selection};
}

bool is_missing_hugin_executable(const absl::Status& status) {
  if (!absl::IsNotFound(status))
    return false;
  std::string message(status.message());
  std::transform(message.begin(), message.end(), message.begin(), [](unsigned char ch) {
    return static_cast<char>(std::tolower(ch));
  });
  return message.find("required hugin executable not found") != std::string::npos ||
      message.find("hm_pto_gen is not executable") != std::string::npos ||
      message.find("hm_autooptimiser is not executable") != std::string::npos ||
      message.find("hm_pano_modify is not executable") != std::string::npos ||
      message.find("hm_nona is not executable") != std::string::npos ||
      message.find("hm_enblend is not executable") != std::string::npos;
}

std::vector<StitchingCalibrationMatchCandidate> make_stitching_calibration_match_candidates(
    std::vector<StitchingCalibrationMatchCandidate> frame_candidates) {
  std::stable_sort(frame_candidates.begin(), frame_candidates.end(), [](const auto& lhs, const auto& rhs) {
    return lhs.accepted_match_count > rhs.accepted_match_count;
  });
  if (frame_candidates.size() > 1) {
    StitchingCalibrationMatchCandidate pooled;
    pooled.index = frame_candidates.front().index;
    pooled.pooled = true;
    size_t selected_count = 0;
    for (const auto& candidate : frame_candidates) {
      selected_count += candidate.selected.size();
      pooled.accepted_match_count += candidate.accepted_match_count;
    }
    pooled.selected.reserve(selected_count);
    for (const auto& candidate : frame_candidates)
      pooled.selected.insert(pooled.selected.end(), candidate.selected.begin(), candidate.selected.end());
    frame_candidates.insert(frame_candidates.begin(), std::move(pooled));
  }
  return frame_candidates;
}

bool should_retry_stitching_calibration_candidate(const absl::Status& status, bool alignment_complete) {
  if (alignment_complete)
    return false;
  if (absl::IsNotFound(status))
    return !is_missing_hugin_executable(status);
  return absl::IsFailedPrecondition(status);
}

absl::StatusOr<Synchronization> calculate_stitching_synchronization(
    const std::string& video1,
    const std::string& video2,
    SynchronizationMethod method) {
  return calculate_stitching_synchronization(
      std::vector<std::string>{video1}, std::vector<std::string>{video2}, {0, 0}, method);
}

// A game's source record (SourceIdentity.h) keeps the offsets saved from here
// while its sources are unchanged. A change that gives the same recordings
// other offsets has to raise kVersion in SourceIdentity.cpp.
absl::StatusOr<Synchronization> calculate_stitching_synchronization(
    const std::vector<std::string>& left,
    const std::vector<std::string>& right,
    const std::array<double, 2>& source_starts,
    SynchronizationMethod method,
    SynchronizationAudioAhead* audio_ahead) {
  CameraRecordingWindow a, b;
  HM_ASSIGN_OR_RETURN(a, CameraRecordingWindowAt(left, source_starts[0], kSynchronizationWindowSeconds));
  HM_ASSIGN_OR_RETURN(b, CameraRecordingWindowAt(right, source_starts[1], kSynchronizationWindowSeconds));
  auto effective = [&](const std::pair<double, double>& residual) {
    return Synchronization{(source_starts[0] + residual.first) * a.fps, (source_starts[1] + residual.second) * b.fps};
  };
  if (method != SynchronizationMethod::kAudio) {
    const auto read = [](const CameraRecordingWindow& window) -> absl::StatusOr<std::vector<imu::Sample>> {
      std::vector<imu::Sample> samples;
      double base = 0;
      for (const auto& chapter : window.chapters) {
        auto recording = imu::Read(chapter.file, chapter.start_seconds, chapter.duration_seconds);
        if (!recording.ok())
          return recording.status();
        for (auto sample : recording->gyro) {
          sample.seconds += base;
          samples.push_back(sample);
        }
        base += chapter.duration_seconds;
      }
      return samples;
    };
    const auto first = read(a), second = read(b);
    const auto residual = !first.ok() ? absl::StatusOr<double>(first.status())
        : !second.ok()                ? absl::StatusOr<double>(second.status())
                                      : imu::EstimateOffset(*first, *second);
    if (residual.ok())
      return effective({std::max(0.0, *residual), std::max(0.0, -*residual)});
    if (method == SynchronizationMethod::kImu)
      return residual.status();
    std::cerr << "IMU synchronization unavailable: " << residual.status() << "; falling back to audio" << std::endl;
  }
  std::pair<double, double> residual;
  HM_ASSIGN_OR_RETURN(residual, synchronize_by_audio(a, b, audio_ahead));
  return effective(residual);
}

absl::Status write_stitching_calibration_frame_inspection(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    size_t index,
    size_t expected_pair_count,
    const std::array<cv::Mat, 2>& images,
    const std::array<CalibrationFrameSource, 2>& sources) {
  static const std::regex safe_owner("^[A-Za-z0-9][A-Za-z0-9_.-]{0,159}$");
  if (!std::regex_match(expected_invalidation_id, safe_owner) || expected_pair_count == 0 || expected_pair_count > 16 ||
      index >= expected_pair_count)
    return absl::InvalidArgumentError("Invalid ordinary calibration inspection owner or pair count");
  for (size_t camera = 0; camera < images.size(); ++camera) {
    const cv::Mat& image = images[camera];
    if (image.empty() || (image.depth() != CV_8U && image.depth() != CV_16U) ||
        (image.channels() != 1 && image.channels() != 3 && image.channels() != 4) ||
        !std::isfinite(sources[camera].seconds) || sources[camera].seconds < 0 ||
        sources[camera].video.string().size() > 4096)
      return absl::InvalidArgumentError("Invalid ordinary calibration inspection image or source metadata");
  }
  auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
  if (!config_lock.ok())
    return config_lock.status();
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner_file_locked(
      hm::game_storage::StateDirectory(game_dir) / "config.yaml", expected_invalidation_id));

  const fs::path root = hm::game_storage::StateDirectory(game_dir) / "calibration-frame-inspection";
  const fs::path inspection = root / expected_invalidation_id;
  std::error_code error;
  for (const fs::path& directory : {root, inspection}) {
    fs::create_directory(directory, error);
    if (error || fs::symlink_status(directory, error).type() != fs::file_type::directory || error)
      return absl::FailedPreconditionError("Calibration inspection requires private regular directories");
  }
  try {
    YAML::Node manifest(YAML::NodeType::Map);
    if (index != 0) {
      std::string contents;
      HM_ASSIGN_OR_RETURN(
          contents, read_bounded_regular_file_no_follow(inspection / "frames.yaml", 64 * 1024, "frame inspection"));
      manifest = YAML::Load(contents);
      if (!manifest.IsMap() || manifest["version"].as<int>() != 1 ||
          manifest["invalidation_id"].as<std::string>() != expected_invalidation_id ||
          manifest["expected_pair_count"].as<size_t>() != expected_pair_count || !manifest["pairs"].IsSequence() ||
          manifest["pairs"].size() != index)
        return absl::AbortedError("Calibration inspection pairs must remain in capture order");
    } else {
      // A retry with the same owner replaces these fixed thumbnail filenames.
      // Withdraw its previous manifest before replacing either image so a
      // failed retry cannot expose an old manifest with a mixed old/new pair.
      fs::remove(inspection / "frames.yaml", error);
      if (error)
        return absl::InternalError("Cannot reset calibration frame inspection: " + error.message());
      HM_RETURN_IF_ERROR(fsync_stitch_path(inspection, true));
      manifest["version"] = 1;
      manifest["invalidation_id"] = expected_invalidation_id;
      manifest["expected_pair_count"] = expected_pair_count;
      manifest["pairs"] = YAML::Node(YAML::NodeType::Sequence);
    }
    std::string pattern = (inspection / ".pair-XXXXXX").string();
    std::vector<char> writable(pattern.begin(), pattern.end());
    writable.push_back('\0');
    const char* created = ::mkdtemp(writable.data());
    if (!created)
      return absl::InternalError("Unable to stage calibration frame inspection");
    struct RemoveStaging {
      fs::path path;
      ~RemoveStaging() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
      }
    } staging{created};
    YAML::Node pair(YAML::NodeType::Map);
    pair["index"] = index;
    for (size_t camera = 0; camera < images.size(); ++camera) {
      const char* role = camera == 0 ? "left" : "right";
      cv::Mat thumbnail;
      const double scale = std::min(1.0, 1024.0 / std::max(images[camera].cols, images[camera].rows));
      cv::resize(images[camera], thumbnail, cv::Size(), scale, scale, cv::INTER_AREA);
      if (thumbnail.depth() == CV_16U)
        thumbnail.convertTo(thumbnail, CV_8U, 255.0 / 65535.0);
      const std::string filename = std::string(role) + "_" + std::to_string(index) + ".jpg";
      if (!cv::imwrite((staging.path / filename).string(), thumbnail, {cv::IMWRITE_JPEG_QUALITY, 88}))
        return absl::InternalError("Cannot save calibration frame inspection thumbnail");
      HM_RETURN_IF_ERROR(fsync_stitch_path(staging.path / filename));
      fs::rename(staging.path / filename, inspection / filename, error);
      if (error)
        return absl::InternalError("Cannot publish calibration frame inspection thumbnail: " + error.message());
      pair[role]["path"] = sources[camera].video.string();
      pair[role]["source_seconds"] = sources[camera].seconds;
    }
    manifest["pairs"].push_back(pair);
    YAML::Emitter emitter;
    emitter.SetDoublePrecision(std::numeric_limits<double>::max_digits10);
    emitter << manifest;
    if (!emitter.good() || emitter.size() > 64 * 1024)
      return absl::ResourceExhaustedError("Calibration frame inspection manifest exceeds its size limit");
    const fs::path staged_manifest = staging.path / "frames.yaml";
    std::ofstream output(staged_manifest);
    output << emitter.c_str() << '\n';
    output.close();
    if (!output)
      return absl::InternalError("Cannot write calibration frame inspection manifest");
    HM_RETURN_IF_ERROR(fsync_stitch_path(staged_manifest));
    fs::rename(staged_manifest, inspection / "frames.yaml", error);
    if (error)
      return absl::InternalError("Cannot publish calibration frame inspection manifest: " + error.message());
    HM_RETURN_IF_ERROR(fsync_stitch_path(inspection, true));
    HM_RETURN_IF_ERROR(fsync_stitch_path(root, true));
    HM_RETURN_IF_ERROR(fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true));
    return hm::game_storage::RefreshManifest(game_dir, "calibration-inspection");
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Invalid calibration frame inspection: " + std::string(exception.what()));
  } catch (const cv::Exception& exception) {
    return absl::InternalError("Cannot encode calibration frame inspection: " + std::string(exception.what()));
  }
}

namespace {

// Both ordinary and Players diagnostics belong to the solve generation, not
// the shared immutable Players input bundle. The caller holds the artifact lock.
absl::Status update_stitching_match_inspection(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    size_t index,
    const std::array<cv::Mat, 2>* visualizations) {
  if (!std::regex_match(expected_invalidation_id, std::regex("[A-Za-z0-9][A-Za-z0-9_.-]{0,159}")) || index >= 16)
    return absl::InvalidArgumentError("Invalid calibration match inspection owner or pair index");
  auto lock = GameConfigTransactionLock::Acquire(game_dir);
  if (!lock.ok())
    return lock.status();
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner_file_locked(
      hm::game_storage::StateDirectory(game_dir) / "config.yaml", expected_invalidation_id));
  const fs::path root = hm::game_storage::StateDirectory(game_dir) / "calibration-frame-inspection";
  const fs::path directory = root / expected_invalidation_id;
  std::error_code error;
  for (const auto& path : {root, directory}) {
    fs::create_directory(path, error);
    if (error || fs::symlink_status(path, error).type() != fs::file_type::directory || error)
      return absl::FailedPreconditionError("Calibration match inspection requires private regular directories");
  }
  if (!visualizations) {
    // Clear every pair before a retry: a failed extraction/matcher must never
    // leave the previous attempt's match pictures next to new camera stills.
    for (size_t pair = 0; pair < 16; ++pair) {
      for (const char* kind : {"points_", "matches_"}) {
        fs::remove(directory / (std::string(kind) + std::to_string(pair) + ".jpg"), error);
        if (error)
          return absl::InternalError("Cannot reset calibration match inspection: " + error.message());
      }
    }
  } else {
    std::string pattern = (directory / ".matches-XXXXXX").string();
    std::vector<char> writable(pattern.begin(), pattern.end());
    writable.push_back('\0');
    const char* created = ::mkdtemp(writable.data());
    if (!created)
      return absl::InternalError("Cannot stage calibration match inspection");
    struct Cleanup {
      fs::path path;
      ~Cleanup() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
      }
    } staging{created};
    try {
      for (size_t kind = 0; kind < visualizations->size(); ++kind) {
        const std::string filename = std::string(kind == 0 ? "points_" : "matches_") + std::to_string(index) + ".jpg";
        if (!cv::imwrite((staging.path / filename).string(), (*visualizations)[kind], {cv::IMWRITE_JPEG_QUALITY, 92}))
          return absl::InternalError("Cannot save calibration match inspection");
        HM_RETURN_IF_ERROR(fsync_stitch_path(staging.path / filename));
        fs::rename(staging.path / filename, directory / filename, error);
        if (error)
          return absl::InternalError("Cannot publish calibration match inspection: " + error.message());
      }
    } catch (const cv::Exception& exception) {
      return absl::InternalError("Cannot encode calibration match inspection: " + std::string(exception.what()));
    }
  }
  HM_RETURN_IF_ERROR(fsync_stitch_path(directory, true));
  HM_RETURN_IF_ERROR(fsync_stitch_path(root, true));
  HM_RETURN_IF_ERROR(fsync_stitch_path(hm::game_storage::StateDirectory(game_dir), true));
  return hm::game_storage::RefreshManifest(game_dir, "calibration-inspection");
}

// The most camera frames calibration holds in host memory at once, and so the
// most stills it encodes at once, one thread a still. Eight 8K 16-bit frames
// are 1.6 GB; what the matchers allocate while they run comes on top.
constexpr size_t kMaximumStillsInMemory = 8;

// The PNG an image writer makes of the same image: cv::imwrite with its default parameters.
absl::Status write_calibration_still(const cv::Mat& image, const fs::path& path) {
  hm::ScopedStepTimer timer("calibration", "frame-encode", path.filename().string());
  if (!cv::imwrite(path.string(), image))
    return absl::FailedPreconditionError("Unable to write image to file");
  return absl::OkStatus();
}

// A frame of a kind an image reader is to return (CalibrationImageReader): 8-bit BGR or BGRA, or
// 16-bit BGR. Of those the header of the still is known here, and the renderer takes them as
// they are. The still of any other frame is waited for, and decoded for the render.
bool is_reader_frame(const cv::Mat& frame) {
  return !frame.empty() && (frame.type() == CV_8UC3 || frame.type() == CV_8UC4 || frame.type() == CV_16UC3);
}

// A stand-in for the still cv::imwrite makes of `frame`: a PNG with that still's header and no
// pixels. Of an image, pto_gen and autooptimiser read the header and the EXIF and nothing else,
// so once it carries the still's EXIF this file gives them what the still gives, a long time
// before the still is encoded. False for a frame whose still would have another header than the
// ones known here, and when the file cannot be written: the solve then waits for the stills.
bool write_still_stand_in(const cv::Mat& frame, const fs::path& path) {
  // PNG colour types: 2 is RGB and 6 is RGB with alpha.
  const int color_type = frame.channels() == 3 ? 2 : 6;
  if (!is_reader_frame(frame))
    return false;
  std::string png("\x89PNG\r\n\x1a\n", 8);
  const auto big_endian = [](uint32_t value) {
    return std::string{
        static_cast<char>(value >> 24),
        static_cast<char>(value >> 16),
        static_cast<char>(value >> 8),
        static_cast<char>(value)};
  };
  const auto chunk = [&](const char* type, const std::string& data) {
    const std::string checked = std::string(type, 4) + data;
    uint32_t crc = 0xffffffffu;
    for (const unsigned char byte : checked) {
      crc ^= byte;
      for (int bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    png += big_endian(static_cast<uint32_t>(data.size())) + checked + big_endian(~crc);
  };
  // Width, height, bit depth, colour type, then deflate, adaptive filtering and no interlace.
  chunk(
      "IHDR",
      big_endian(static_cast<uint32_t>(frame.cols)) + big_endian(static_cast<uint32_t>(frame.rows)) +
          std::string{static_cast<char>(frame.depth() == CV_8U ? 8 : 16), static_cast<char>(color_type), 0, 0, 0});
  // A PNG's header ends at its first image data, which a reader of the header wants to find: an
  // empty zlib stream.
  chunk("IDAT", std::string("\x78\x9c\x03\x00\x00\x00\x00\x01", 8));
  chunk("IEND", {});
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(png.data(), static_cast<std::streamsize>(png.size()));
  output.close();
  return static_cast<bool>(output);
}

// One frame pair on its way to the matcher.
struct LoadedFramePair {
  absl::Status status;
  // As a reader returned them, for a still that may yet be written.
  std::array<cv::Mat, 2> stills;
  // What the matcher reads.
  cv::Mat left;
  cv::Mat right;
  // Set when the pair was matched ahead of its turn.
  std::optional<absl::StatusOr<FeatureMatchResult>> matches;
};

} // namespace

absl::Status create_control_points(
    const std::string& game_dir,
    const std::vector<CalibrationFrameInput>& frame_pairs,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    size_t max_output_width,
    const std::string& captured_frame_selection_fingerprint,
    bool materialize_selected_frames_only,
    const std::optional<CanvasRenderer>& canvas_renderer,
    const std::string& expected_camera_fingerprint) {
  if (frame_pairs.empty()) {
    return absl::InvalidArgumentError("Stitching calibration requires at least one synchronized frame pair");
  }
  // The metadata read and the match workers ask from their own threads, one at a time.
  std::mutex cancellation_mutex;
  const auto cancelled = [&is_cancelled, &cancellation_mutex] {
    std::lock_guard<std::mutex> lock(cancellation_mutex);
    return is_cancelled && is_cancelled();
  };
  const bool using_cached_inputs = !frame_pairs.front().left_image.empty() || !frame_pairs.front().right_image.empty();
  const auto frame_sources = [&frame_pairs] {
    std::vector<CalibrationFrameSource> sources;
    for (const auto& pair : frame_pairs) {
      sources.push_back(pair.source(0));
      sources.push_back(pair.source(1));
    }
    return sources;
  };
  // A seeked writer learns its frame's timestamp when it decodes the frame.
  const bool sources_are_final = std::none_of(
      frame_pairs.begin(), frame_pairs.end(), [](const auto& pair) { return static_cast<bool>(pair.decoded_sources); });
  // Removes the scratch directory of the stills once there is one. It is
  // declared ahead of the metadata reader, so that on every return the reader
  // goes first and takes its ExifTool processes with it: one that was started
  // while a still was open holds that file, and a directory on NFS cannot be
  // removed while a file in it is held.
  struct RemoveInputDirectory {
    fs::path path;
    fs::path game;
    ~RemoveInputDirectory() {
      if (path.empty())
        return;
      std::error_code ignored;
      fs::remove_all(path, ignored);
      // Nested publication may have inventoried this scratch directory before
      // returning to its owner. Remove that entry when the operation finishes.
      refresh_manifest_after_cleanup(game);
    }
  } input_cleanup{{}, game_dir};
  // Tagging a still needs its frame's metadata. A GoPro chapter gives it in
  // milliseconds. Any other chapter is read whole by ExifTool, which takes
  // seconds, two chapters at a time. Frames from one chapter of each camera are
  // read ahead from here, so that such a read runs beside everything that
  // precedes the first tagged still. Frames from more chapters are read ahead
  // only once every still is known to be tagged. Otherwise a still's frames
  // are read when it is tagged, and a chapter whose stills no solve attempt
  // reads is not read.
  CalibrationFrameExifWriter exif_writer(cancelled);
  bool metadata_read_ahead = using_cached_inputs;
  const auto read_metadata_ahead = [&](bool every_still_is_tagged) {
    if (metadata_read_ahead)
      return;
    const auto sources = frame_sources();
    std::set<fs::path> chapters;
    for (const auto& source : sources) {
      if (!source.video.empty())
        chapters.insert(source.video);
    }
    if (chapters.size() > 2 && !every_still_is_tagged)
      return;
    exif_writer.ReadAhead(sources);
    metadata_read_ahead = true;
  };
  if (sources_are_final)
    read_metadata_ahead(false);
  size_t max_control_points = 0;
  const auto max_canvas_dimension = live_stitch_max_canvas_dimension();
  StitchingBackendChoices backend_choices;
  // The caller's layered choice, or the game's own configuration and then the baseline. Resolved
  // with the other settings so that a value which names no renderer fails before any frame is
  // written. It is not a backend choice: it binds no claim and no provenance.
  std::optional<CanvasRenderer> renderer = canvas_renderer;
  bool display_oriented = false;
  std::optional<std::array<StitchCameraOptics, 2>> ordered_input_cameras;
  std::optional<PlayerFrameSelectionPlan> selected_plan;
  const fs::path game_config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
  try {
    if (fs::exists(game_config_path)) {
      const YAML::Node config = YAML::LoadFile(game_config_path.string());
      display_oriented = RecordingUsesDisplayTransform(game_dir, config);
      int limit = 0;
      HM_ASSIGN_OR_RETURN(limit, read_control_point_limit(config));
      max_control_points = utils::getenv("HM_MAX_CONTROL_POINTS", static_cast<size_t>(limit));
      const auto baseline = hm::baseline_config::load();
      if (!baseline.ok())
        return baseline.status();
      YAML::Node effective_config = YAML::Clone(config);
      const YAML::Node baseline_stitching = baseline->values["stitching"];
      if (baseline_stitching && baseline_stitching.IsMap()) {
        for (const char* key : {"camera_configs", "camera_config"}) {
          const YAML::Node private_value = config["stitching"][key];
          const YAML::Node default_value = baseline_stitching[key];
          if ((!private_value || !private_value.IsDefined()) && default_value && default_value.IsDefined())
            effective_config["stitching"][key] = YAML::Clone(default_value);
        }
      }
      const YAML::Node private_stitching = config["stitching"];
      if (private_stitching && !private_stitching.IsNull() && !private_stitching.IsMap())
        return absl::InvalidArgumentError("stitching must be a map");
      HM_ASSIGN_OR_RETURN(backend_choices, read_stitching_backend_choices(effective_config));
      if (!renderer.has_value())
        HM_ASSIGN_OR_RETURN(renderer, read_canvas_renderer(config));
      if (!backend_choices.camera.input_cameras.empty()) {
        std::array<StitchCameraOptics, 2> ordered;
        HM_ASSIGN_OR_RETURN(
            ordered, resolve_stitch_input_camera_order(game_dir, effective_config, backend_choices.camera));
        ordered_input_cameras = std::move(ordered);
      }
      if (!backend_choices.calibration_frame_selection_fingerprint.empty()) {
        PlayerFrameSelectionPlan plan;
        HM_ASSIGN_OR_RETURN(plan, ParsePlayerFrameSelectionPlan(config["stitching"]["calibration_frame_selection"]));
        const auto orientation = plan.context.find("camera_display_orientation");
        if (display_oriented && (orientation == plan.context.end() || orientation->second != "recorded"))
          return absl::FailedPreconditionError(
              "Selected frames predate camera display orientation. Restart calibration from input.");
        selected_plan = std::move(plan);
      }
    } else {
      const auto baseline = hm::baseline_config::load();
      if (!baseline.ok())
        return baseline.status();
      int limit = 0;
      HM_ASSIGN_OR_RETURN(limit, read_control_point_limit(baseline->values));
      max_control_points = utils::getenv("HM_MAX_CONTROL_POINTS", static_cast<size_t>(limit));
      HM_ASSIGN_OR_RETURN(backend_choices, read_stitching_backend_choices(baseline->values));
      if (!renderer.has_value())
        HM_ASSIGN_OR_RETURN(renderer, read_canvas_renderer(baseline->values));
    }
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(TO_STRING(
        "Failed to read stitching backend choices from " << game_config_path.string() << ": " << exception.what()));
  }
  if (backend_choices.calibration_frame_selection_fingerprint != captured_frame_selection_fingerprint)
    return absl::AbortedError("Calibration frame selection changed after frame capture began");
  if (materialize_selected_frames_only && (!selected_plan || expected_invalidation_id.empty()))
    return absl::FailedPreconditionError("Frame materialization requires a frozen selection and pending generation");
  if (!expected_invalidation_id.empty()) {
    YAML::Node config;
    try {
      config = YAML::LoadFile(game_config_path.string());
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError(TO_STRING(
          "Failed to validate stitching backend generation from " << game_config_path.string() << ": "
                                                                  << exception.what()));
    }
    HM_RETURN_IF_ERROR(validate_stitching_backend_generation(config, expected_invalidation_id, backend_choices));
  }

  std::optional<CalibrationMatchSet> manual_matches;
  std::optional<YAML::Node> match_config;
  HM_ASSIGN_OR_RETURN(match_config, load_game_config_file(game_config_path));
  if (!backend_choices.manual_control_point_fingerprint.empty()) {
    CalibrationMatchSet saved;
    HM_ASSIGN_OR_RETURN(saved, LoadCalibrationMatches(game_dir, backend_choices.manual_control_point_fingerprint));
    if (!match_config || !saved.manual || saved.selection_fingerprint != captured_frame_selection_fingerprint)
      return absl::FailedPreconditionError("Edited matches do not identify this calibration input set");
    HM_RETURN_IF_ERROR(ValidateCalibrationMatchInputs(saved, *match_config, game_dir, frame_pairs.size()));
    manual_matches = std::move(saved);
  }
  if (manual_matches) {
    if (!using_cached_inputs)
      return absl::FailedPreconditionError("Edited matches require their retained original camera frames");
    for (size_t index = 0; index < frame_pairs.size(); ++index) {
      if (frame_pairs[index].left_image != manual_matches->frames[index].images[0] ||
          frame_pairs[index].right_image != manual_matches->frames[index].images[1])
        return absl::FailedPreconditionError("Edited matches reference different captured images");
    }
  } else if (using_cached_inputs) {
    if (!selected_plan)
      return absl::FailedPreconditionError("Cached calibration requires a selected frame plan");
    auto retained = LoadPlayerFrameInputs(game_dir, *selected_plan);
    if (!retained.ok())
      return retained.status();
    if (!retained->has_value() || (**retained).images.size() != frame_pairs.size())
      return absl::FailedPreconditionError("Required retained calibration inputs are missing");
    for (size_t index = 0; index < frame_pairs.size(); ++index) {
      if (frame_pairs[index].left_image != (**retained).images[index][0] ||
          frame_pairs[index].right_image != (**retained).images[index][1])
        return absl::FailedPreconditionError("Cached calibration paths do not identify the selected input bundle");
    }
  }

  HM_RETURN_IF_ERROR(hm::game_storage::EnsureStateDirectory(game_dir));
  std::string pattern = (hm::game_storage::StateDirectory(game_dir) / "hstream-calibration-input-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  char* created = ::mkdtemp(writable.data());
  if (created == nullptr) {
    return absl::InternalError(
        TO_STRING("Unable to create private calibration input directory: " << std::strerror(errno)));
  }
  const fs::path input_dir(created);
  input_cleanup.path = input_dir;
  if (::chmod(input_dir.c_str(), 0700) != 0) {
    return absl::InternalError("Unable to protect private calibration input directory");
  }

  // A captured set with a reader for every image is matched from memory, and a
  // still is written when a solve attempt is given its pair or something keeps
  // it. Any other captured set goes through its writers and the files, and
  // needs a writer for every image.
  bool reader_inputs = !using_cached_inputs;
  bool writer_inputs = true;
  std::vector<std::pair<fs::path, fs::path>> input_files;
  input_files.reserve(frame_pairs.size());
  for (size_t index = 0; index < frame_pairs.size(); ++index) {
    const auto& pair = frame_pairs[index];
    if (using_cached_inputs) {
      // Feature matching and Hugin staging only read these immutable PNGs.
      // Reuse them directly instead of copying gigabytes into another scratch
      // directory or rewriting their existing EXIF metadata.
      input_files.emplace_back(pair.left_image, pair.right_image);
      continue;
    }
    if (!pair.left_image.empty() || !pair.right_image.empty())
      return absl::FailedPreconditionError("Calibration cannot mix retained inputs and captured surfaces");
    reader_inputs = reader_inputs && pair.left_reader && pair.right_reader;
    writer_inputs = writer_inputs && pair.left && pair.right;
    input_files.emplace_back(
        input_dir /
            (index == 0 ? "left.png" : TO_STRING("left_" << std::setw(4) << std::setfill('0') << index << ".png")),
        input_dir /
            (index == 0 ? "right.png" : TO_STRING("right_" << std::setw(4) << std::setfill('0') << index << ".png")));
  }
  if (!using_cached_inputs && !reader_inputs && !writer_inputs)
    return absl::InvalidArgumentError("Captured calibration inputs require both image writers");
  // A selected-frame plan retains every still and match inspection publishes
  // every still, both with their EXIF. Otherwise only the pair a Hugin attempt
  // reads is a file anyone opens.
  const char* inspection_enabled = std::getenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
  const bool inspect_matches = !expected_invalidation_id.empty() &&
      (!backend_choices.calibration_frame_selection_fingerprint.empty() ||
       (inspection_enabled && std::string(inspection_enabled) == "1"));
  const bool keep_every_still = !using_cached_inputs && (selected_plan.has_value() || inspect_matches);
  // Which captured pairs have their PNGs, and which of those carry their EXIF.
  std::vector<bool> still_written(frame_pairs.size(), using_cached_inputs);
  std::vector<bool> still_tagged(frame_pairs.size(), using_cached_inputs);
  // Frames downloaded for stills that every pair gets, kept for the matcher.
  std::vector<std::array<cv::Mat, 2>> held_frames(frame_pairs.size());
  if (sources_are_final)
    read_metadata_ahead(keep_every_still);

  // Downloads stay on this thread: the readers use the caller's GPU context.
  const auto read_still = [&](size_t index, size_t camera) -> absl::StatusOr<cv::Mat> {
    if (cancelled())
      return absl::CancelledError("Stitching calibration cancelled");
    const fs::path& file = camera == 0 ? input_files[index].first : input_files[index].second;
    hm::ScopedStepTimer timer("calibration", "frame-download", file.filename().string());
    auto image = (camera == 0 ? frame_pairs[index].left_reader : frame_pairs[index].right_reader)();
    if (image.ok() && image->empty())
      return absl::FailedPreconditionError("Calibration image reader returned no image");
    return image;
  };
  const auto read_stills = [&](size_t index) -> absl::StatusOr<std::array<cv::Mat, 2>> {
    std::array<cv::Mat, 2> stills;
    for (size_t camera = 0; camera < stills.size(); ++camera)
      HM_ASSIGN_OR_RETURN(stills[camera], read_still(index, camera));
    return stills;
  };
  // Tags PNGs with their frames' metadata. A PNG whose metadata is unavailable stays usable;
  // `warn` says whether that is worth a line. The metadata writer serves one thread at a time:
  // this one, except from the moment the stills an attempt reads are left to their own thread
  // until that thread has been waited for (prepare_stills, await_stills).
  const auto tag_files = [&exif_writer](
                             const std::vector<std::pair<fs::path, CalibrationFrameSource>>& stills,
                             bool warn) -> absl::Status {
    const auto statuses = exif_writer.WriteAll(stills);
    for (size_t i = 0; i < stills.size(); ++i) {
      if (absl::IsCancelled(statuses[i]))
        return statuses[i];
      // One insertion: the stills an attempt reads are tagged on a thread of their own, and the
      // line must not be split by one the attempt writes meanwhile.
      if (!statuses[i].ok() && warn)
        std::cerr << TO_STRING(
            "Calibration PNG metadata unavailable for " << stills[i].first << ": " << statuses[i] << "\n");
    }
    return absl::OkStatus();
  };
  const auto tag_stills = [&](const std::vector<size_t>& pairs) -> absl::Status {
    std::vector<std::pair<fs::path, CalibrationFrameSource>> stills;
    for (size_t index : pairs) {
      stills.emplace_back(input_files[index].first, frame_pairs[index].source(0));
      stills.emplace_back(input_files[index].second, frame_pairs[index].source(1));
    }
    // Tagging comes after the last writer, so every frame's source is final here.
    HM_RETURN_IF_ERROR(tag_files(stills, true));
    for (size_t index : pairs)
      still_tagged[index] = true;
    return absl::OkStatus();
  };

  if (!using_cached_inputs && !reader_inputs) {
    for (size_t index = 0; index < frame_pairs.size(); ++index) {
      const auto& pair = frame_pairs[index];
      {
        hm::ScopedStepTimer timer("calibration", "frame-write", input_files[index].first.filename().string());
        HM_RETURN_IF_ERROR(pair.left(input_files[index].first));
      }
      {
        hm::ScopedStepTimer timer("calibration", "frame-write", input_files[index].second.filename().string());
        HM_RETURN_IF_ERROR(pair.right(input_files[index].second));
      }
      still_written[index] = true;
    }
  } else if (keep_every_still) {
    // One download at a time here, one encoder thread per still. The failure
    // reported is the first in still order, as when they were written in turn.
    // A set that fits in memory stays there for the matcher; a larger one is
    // matched from its stills, so that no frame is downloaded twice.
    const bool hold_frames = !materialize_selected_frames_only && frame_pairs.size() <= kMaximumStillsInMemory / 2;
    // Each task owns its frame and its path: nothing it uses can go before it ends.
    std::deque<std::future<absl::Status>> encoding;
    absl::Status failure;
    const auto reap = [&] {
      absl::Status status = encoding.front().get();
      encoding.pop_front();
      if (failure.ok())
        failure = std::move(status);
    };
    for (size_t index = 0; index < frame_pairs.size() && failure.ok(); ++index) {
      for (size_t camera = 0; camera < 2 && failure.ok(); ++camera) {
        // Every encoder holds a still: wait for one before downloading another.
        while (encoding.size() >= kMaximumStillsInMemory)
          reap();
        if (!failure.ok())
          break;
        auto still = read_still(index, camera);
        if (!still.ok()) {
          while (!encoding.empty())
            reap();
          if (failure.ok())
            failure = still.status();
          break;
        }
        const fs::path& file = camera == 0 ? input_files[index].first : input_files[index].second;
        if (hold_frames)
          held_frames[index][camera] = *still;
        encoding.push_back(hm::RunAhead([still = std::move(*still), file]() mutable {
          absl::Status status = write_calibration_still(still, file);
          still.release();
          return status;
        }));
      }
    }
    while (!encoding.empty())
      reap();
    HM_RETURN_IF_ERROR(failure);
    still_written.assign(frame_pairs.size(), true);
  }
  read_metadata_ahead(keep_every_still);
  if (keep_every_still) {
    std::vector<size_t> every_pair(frame_pairs.size());
    std::iota(every_pair.begin(), every_pair.end(), size_t{0});
    HM_RETURN_IF_ERROR(tag_stills(every_pair));
  }

  if (selected_plan) {
    std::vector<std::array<fs::path, 2>> images;
    for (const auto& pair : input_files)
      images.push_back({pair.first, pair.second});
    // Retain every extracted pair before model creation or matching can fail.
    // Neither artifact invalidation nor a failed solve deletes this bundle.
    if (!using_cached_inputs)
      HM_RETURN_IF_ERROR(PublishPlayerFrameInputs(game_dir, *selected_plan, images));
    auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!config_lock.ok())
      return config_lock.status();
    try {
      YAML::Node current = YAML::LoadFile(game_config_path.string());
      std::string current_fingerprint;
      HM_ASSIGN_OR_RETURN(current_fingerprint, player_frame_selection_fingerprint(current));
      if (current_fingerprint != selected_plan->fingerprint)
        return absl::AbortedError("Selected frame plan changed while its inputs were saved");
      if (!expected_invalidation_id.empty())
        HM_RETURN_IF_ERROR(validate_stitching_backend_generation(current, expected_invalidation_id, backend_choices));
      current["stitching"]["calibration_frame_inputs_fingerprint"] = selected_plan->fingerprint;
      HM_RETURN_IF_ERROR(publish_game_config(game_dir, YAML::Dump(current) + "\n"));
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError("Cannot retain saved frame reference: " + std::string(exception.what()));
    }
  }

  if (materialize_selected_frames_only) {
    auto retained = LoadPlayerFrameInputs(game_dir, *selected_plan);
    if (!retained.ok())
      return retained.status();
    if (!retained->has_value() || (**retained).images.size() != frame_pairs.size())
      return absl::FailedPreconditionError("Selected frame materialization did not publish the complete input bundle");
    report_calibration_progress("materialize", "complete", "Selected calibration frames are ready");
    return absl::OkStatus();
  }

  report_calibration_progress(
      "features",
      "started",
      TO_STRING(
          "Looking for control points in " << input_files.size() << " synchronized camera frame pair"
                                           << (input_files.size() == 1 ? "" : "s")));
  std::unique_ptr<FeatureMatcher> matcher;
  ControlPointMatcher control_point_matcher;
  HM_ASSIGN_OR_RETURN(control_point_matcher, ParseControlPointMatcher(backend_choices.control_point_matcher));
  const auto requested_provider = backend_choices.control_point_execution_provider;
  const auto model_provider = hm::onnx::InitialExecutionProvider(requested_provider);
  fs::path model_path;
  if (!manual_matches)
    HM_ASSIGN_OR_RETURN(model_path, feature_matcher_model_path(control_point_matcher, model_provider));
  hm::onnx::CpuFallbackOptions cpu_fallback;
  if (!manual_matches && model_provider == hm::onnx::ExecutionProvider::kCuda &&
      control_point_matcher != ControlPointMatcher::kAkazeHamming) {
    fs::path cpu_model_path;
    HM_ASSIGN_OR_RETURN(
        cpu_model_path, feature_matcher_model_path(control_point_matcher, hm::onnx::ExecutionProvider::kCpu));
    cpu_fallback.model_path = cpu_model_path.string();
    cpu_fallback.on_fallback = [] {
      report_calibration_progress(
          "features",
          "started",
          "GPU memory exhausted; continuing control-point matching on CPU at the selected image size (may take longer)");
    };
  }
  AkazeMatchingCalibration akaze_calibration;
  if (control_point_matcher == ControlPointMatcher::kAkazeHamming) {
    std::array<media::FrameFlip, 2> flips{};
    if (ordered_input_cameras)
      flips = {(*ordered_input_cameras)[0].flip, (*ordered_input_cameras)[1].flip};
    HM_ASSIGN_OR_RETURN(akaze_calibration, load_akaze_matching_calibration_impl(game_dir, flips, frame_pairs));
  }
  MappingBackend mapping_backend;
  HM_ASSIGN_OR_RETURN(mapping_backend, ParseMappingBackend(backend_choices.mapping_backend));
  if (mapping_backend == MappingBackend::kNona && akaze_calibration.left.has_value()) {
    return absl::InvalidArgumentError(
        "Calibrated AKAZE control points are rectified and require an OpenCV mapping backend; NONA does not consume "
        "the GoPro KB4 lens profile");
  }
  if (manual_matches)
    HM_RETURN_IF_ERROR(ValidateCalibrationMatchCalibration(*manual_matches, akaze_calibration));
  if (!manual_matches) {
    HM_ASSIGN_OR_RETURN(
        matcher,
        FeatureMatcher::Create(
            model_path.string(),
            control_point_matcher,
            akaze_calibration,
            backend_choices.control_point_resolution,
            requested_provider,
            {},
            cpu_fallback,
            backend_choices.control_point_filtering,
            backend_choices.control_point_selection));
  }
  const size_t minimum_matches =
      control_point_matcher == ControlPointMatcher::kAkazeHamming && mapping_backend != MappingBackend::kNona
      ? 6
      : kMinimumCalibrationControlPoints;
  std::vector<StitchingCalibrationMatchCandidate> candidates;
  size_t accepted_match_count = 0;
  cv::Size left_source_size;
  cv::Size right_source_size;
  size_t matched_frame_pairs = 0;
  size_t skipped_frame_pairs = 0;
  std::vector<size_t> frame_match_counts(input_files.size(), 0);
  if (inspect_matches)
    HM_RETURN_IF_ERROR(update_stitching_match_inspection(game_dir, expected_invalidation_id, 0, nullptr));
  CalibrationMatchSet recorded;
  recorded.matcher = control_point_matcher;
  recorded.calibration = akaze_calibration;
  recorded.selection_fingerprint = captured_frame_selection_fingerprint;
  recorded.frames.resize(input_files.size());
  if (inspect_matches && !manual_matches) {
    if (!match_config)
      return absl::FailedPreconditionError("Cannot record match inputs without game configuration");
    HM_ASSIGN_OR_RETURN(recorded.source_context, CalibrationMatchSourceContext(*match_config, game_dir));
  }
  // AKAZE keeps nothing between two calls and, without geometric filtering,
  // prints nothing, so its pairs are matched ahead on their own threads. Each
  // result is still taken in pair order below. A model-backed matcher runs one
  // pair at a time on this thread, as before.
  const bool match_ahead =
      matcher && FeatureMatcher::InfersConcurrently(control_point_matcher, backend_choices.control_point_filtering);
  const auto match_pair = [&](const cv::Mat& left, const cv::Mat& right, size_t index) {
    hm::ScopedStepTimer match_timer("calibration", "feature-match", TO_STRING("pair " << index));
    return matcher->Infer(left, right, max_control_points, {}, cancelled);
  };
  const auto load_pair = [&](size_t index) {
    LoadedFramePair pair;
    {
      hm::ScopedStepTimer load_timer("calibration", "feature-load", TO_STRING("pair " << index));
      auto right = hm::RunAhead([&input_files, index] { return load_feature_image(input_files[index].second); });
      auto left = load_feature_image(input_files[index].first);
      auto loaded_right = right.get();
      if (!left.ok()) {
        pair.status = left.status();
      } else if (!loaded_right.ok()) {
        pair.status = loaded_right.status();
      } else {
        pair.left = std::move(*left);
        pair.right = std::move(*loaded_right);
      }
    }
    if (pair.status.ok() && match_ahead)
      pair.matches = match_pair(pair.left, pair.right, index);
    return pair;
  };
  // A reader's frames are downloaded on this thread, unless their stills were and kept them.
  const auto read_pair = [&](size_t index) {
    LoadedFramePair pair;
    if (!held_frames[index][0].empty()) {
      pair.stills = std::move(held_frames[index]);
    } else {
      auto stills = read_stills(index);
      if (!stills.ok()) {
        pair.status = stills.status();
        return pair;
      }
      pair.stills = std::move(*stills);
    }
    auto left = feature_image(pair.stills[0]);
    auto right = feature_image(pair.stills[1]);
    if (!left.ok()) {
      pair.status = left.status();
    } else if (!right.ok()) {
      pair.status = right.status();
    } else {
      pair.left = std::move(*left);
      pair.right = std::move(*right);
    }
    return pair;
  };
  const auto match_ahead_of_turn = [&](LoadedFramePair pair, size_t index) -> std::future<LoadedFramePair> {
    if (pair.status.ok() && match_ahead) {
      return hm::RunAhead([&match_pair, index, pair]() mutable {
        pair.matches = match_pair(pair.left, pair.right, index);
        return std::move(pair);
      });
    }
    std::promise<LoadedFramePair> ready;
    ready.set_value(std::move(pair));
    return ready.get_future();
  };
  // The frames of one pair, kept in memory: while pairs are matched, those of
  // the pair with the most matches so far, which the solve reads first; then
  // those of the pair a solve attempt reads, for its renderer. Any other pair
  // an attempt needs is downloaded again.
  std::optional<std::pair<size_t, std::array<cv::Mat, 2>>> kept_stills;
  size_t kept_match_count = 0;
  // Stills that exist are decoded and matched off this thread. Frames whose
  // stills do not are downloaded here, which is no use ahead of a matcher that
  // also runs here.
  const bool download_frames = reader_inputs && !keep_every_still;
  const size_t pairs_in_memory = download_frames && !match_ahead ? 1 : kMaximumStillsInMemory / 2;
  // The tasks behind these futures use what is declared above them: load_pair
  // and match_pair, and through those the matcher, input_files and the
  // cancellation mutex. A future from hm::RunAhead waits for its task when it
  // is destroyed, and this vector is declared after everything the tasks use,
  // so on every return below the tasks are over before any of it goes. Declare
  // nothing a task uses after this line, and keep hm::RunAhead on std::async.
  std::vector<std::future<LoadedFramePair>> loading(input_files.size());
  size_t begun = 0;
  // Nothing after a frame that could not be read is going to be matched.
  bool download_failed = false;
  for (size_t index = 0; index < input_files.size(); ++index) {
    // Read ahead while the pairs in memory, the kept one among them, fit the
    // bound. Frames are all downloaded before their matches start: the
    // matcher's threads would otherwise take the cores the downloads unpack on.
    std::vector<std::pair<size_t, LoadedFramePair>> downloaded;
    while (!download_failed && begun < input_files.size() &&
           (begun == index || begun - index + (kept_stills ? 1 : 0) < pairs_in_memory)) {
      if (download_frames || !held_frames[begun][0].empty()) {
        downloaded.emplace_back(begun, read_pair(begun));
        download_failed = !downloaded.back().second.status.ok();
      } else {
        loading[begun] = hm::RunAhead([&load_pair, begun] { return load_pair(begun); });
      }
      ++begun;
    }
    for (auto& [pair_index, frames] : downloaded)
      loading[pair_index] = match_ahead_of_turn(std::move(frames), pair_index);
    LoadedFramePair pair = loading[index].get();
    if (!pair.status.ok())
      return pair.status;
    const cv::Mat left = std::move(pair.left);
    const cv::Mat right = std::move(pair.right);
    if (!backend_choices.calibration_frame_selection_fingerprint.empty()) {
      // Inspection reuses the CPU stills that matching already requires. This
      // bounded private diagnostic never adds readback to scan or Program video.
      const fs::path inspection = hm::game_storage::StateDirectory(game_dir) / "player-frame-inspection" /
          backend_choices.calibration_frame_selection_fingerprint;
      std::error_code inspection_error;
      fs::create_directories(inspection, inspection_error);
      if (inspection_error)
        return absl::InternalError("Cannot create selected-frame inspection directory: " + inspection_error.message());
      for (const auto& item : {std::make_pair("left", left), std::make_pair("right", right)}) {
        cv::Mat thumbnail;
        const double scale = std::min(1.0, 1024.0 / std::max(item.second.cols, item.second.rows));
        cv::resize(item.second, thumbnail, cv::Size(), scale, scale, cv::INTER_AREA);
        // High-bit-depth GPU snapshots are expanded to the full uint16 range.
        // JPEG only stores 8-bit channels; implicit imwrite conversion saturates
        // almost every nonblack pixel instead of preserving its brightness.
        if (thumbnail.depth() == CV_16U)
          thumbnail.convertTo(thumbnail, CV_8U, 255.0 / 65535.0);
        const auto path = inspection / (std::string(item.first) + "_" + std::to_string(index) + ".jpg");
        if (!cv::imwrite(path.string(), thumbnail, {cv::IMWRITE_JPEG_QUALITY, 88}))
          return absl::InternalError("Cannot save selected-frame inspection thumbnail");
      }
    } else if (const char* enabled = std::getenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
               enabled && std::string(enabled) == "1") {
      HM_RETURN_IF_ERROR(write_stitching_calibration_frame_inspection(
          game_dir,
          expected_invalidation_id,
          index,
          frame_pairs.size(),
          {left, right},
          {frame_pairs[index].source(0), frame_pairs[index].source(1)}));
    }
    if (using_cached_inputs) {
      HM_RETURN_IF_ERROR(CheckCalibrationFrameSize(frame_pairs[index].source(0).video, {left.cols, left.rows}));
      HM_RETURN_IF_ERROR(CheckCalibrationFrameSize(frame_pairs[index].source(1).video, {right.cols, right.rows}));
    }
    if (index == 0) {
      left_source_size = left.size();
      right_source_size = right.size();
    } else if (left.size() != left_source_size || right.size() != right_source_size) {
      return absl::FailedPreconditionError("Stitching calibration frame pairs must have stable input dimensions");
    }
    auto& recorded_frame = recorded.frames[index];
    recorded_frame.images = {input_files[index].first, input_files[index].second};
    recorded_frame.sizes = {left.size(), right.size()};
    recorded_frame.source_paths = {
        frame_pairs[index].source(0).video.string(), frame_pairs[index].source(1).video.string()};
    recorded_frame.source_seconds = {frame_pairs[index].source(0).seconds, frame_pairs[index].source(1).seconds};
    FeatureMatchResult frame_matches;
    if (manual_matches) {
      HM_ASSIGN_OR_RETURN(
          frame_matches.selected,
          ConvertCalibrationMatchCoordinates(
              manual_matches->frames[index].matches, recorded_frame.sizes, akaze_calibration, false));
      frame_matches.accepted = frame_matches.selected;
    } else {
      auto inferred = pair.matches ? std::move(*pair.matches) : match_pair(left, right, index);
      if (!inferred.ok()) {
        if (absl::IsNotFound(inferred.status())) {
        ++skipped_frame_pairs;
        std::cerr << "Skipping stitching calibration frame pair " << (index + 1) << "/" << input_files.size() << ": "
                    << inferred.status() << std::endl;
        continue;
      }
        return inferred.status();
    }
      frame_matches = std::move(*inferred);
      if (inspect_matches)
        HM_ASSIGN_OR_RETURN(
            recorded_frame.matches,
            ConvertCalibrationMatchCoordinates(frame_matches.selected, recorded_frame.sizes, akaze_calibration, true));
    }
    if (inspect_matches) {
      std::array<cv::Mat, 2> visualizations;
      HM_ASSIGN_OR_RETURN(
          visualizations, MakeCalibrationMatchImages({left, right}, frame_matches.selected, akaze_calibration));
      HM_RETURN_IF_ERROR(update_stitching_match_inspection(game_dir, expected_invalidation_id, index, &visualizations));
    }
    frame_match_counts[index] = frame_matches.accepted.size();
    ++matched_frame_pairs;
    accepted_match_count += frame_matches.accepted.size();
    // A pair whose frames are in memory: its stills are not written yet, or
    // were written from frames that the matcher took afterwards.
    if (!pair.stills[0].empty() && frame_matches.accepted.size() > kept_match_count) {
      kept_match_count = frame_matches.accepted.size();
      kept_stills.emplace(index, std::move(pair.stills));
    }
    // The inspection and solver consume the same per-pair selection. Pooling
    // these capped sets makes the final budget additive across matched pairs.
    candidates.push_back(
        StitchingCalibrationMatchCandidate{
            .index = index,
            .accepted_match_count = frame_matches.accepted.size(),
            .selected = std::move(frame_matches.selected),
        });
  }
  if (inspect_matches) {
    std::string snapshot = backend_choices.manual_control_point_fingerprint;
    if (!manual_matches)
      HM_ASSIGN_OR_RETURN(snapshot, PublishCalibrationMatches(game_dir, recorded));
    auto lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!lock.ok())
      return lock.status();
    try {
      YAML::Node current = YAML::LoadFile(game_config_path.string());
      HM_RETURN_IF_ERROR(validate_stitching_backend_generation(current, expected_invalidation_id, backend_choices));
      current["hstream_ui"]["stitching_calibration"]["match_snapshot"] = snapshot;
      HM_RETURN_IF_ERROR(publish_game_config(game_dir, YAML::Dump(current) + "\n"));
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError(error.what());
    }
  }
  report_calibration_progress(
      "features",
      "complete",
      TO_STRING(
          "Control points found in " << matched_frame_pairs << "/" << input_files.size()
                                     << " synchronized camera frame pair" << (input_files.size() == 1 ? "" : "s")));
  report_calibration_progress("matching", "started", "Selecting and validating control-point matches");
  if (cancelled()) {
    return absl::CancelledError("Stitching calibration cancelled");
  }
  if (matched_frame_pairs == 0) {
    return absl::FailedPreconditionError("No stitching calibration frame pair produced usable matches");
  }
  if (accepted_match_count < minimum_matches) {
    return absl::FailedPreconditionError(TO_STRING(
        "Native feature matcher produced only " << accepted_match_count << " usable matches across "
                                                << matched_frame_pairs << "/" << input_files.size()
                                                << " frame pairs; at least " << minimum_matches << " are required"));
  }
  candidates = make_stitching_calibration_match_candidates(std::move(candidates));
  // Manual input is authoritative: a rejected union must not silently drop a pair.
  if (manual_matches && candidates.size() > 1)
    candidates.resize(1);
  report_calibration_progress(
      "matching",
      "complete",
      TO_STRING(
          "Matched candidates from " << accepted_match_count << " usable control points across " << matched_frame_pairs
                                     << "/" << input_files.size() << " frame pair"
                                     << (input_files.size() == 1 ? "" : "s")
                                     << (skipped_frame_pairs == 0 ? "" : TO_STRING(", skipped " << skipped_frame_pairs))
                                     << ")"));
  // Hugin copies a candidate's two stills, EXIF and all, into the generation it
  // publishes, and a dialog, nona and publication read them as files. A plan,
  // an inspection or an earlier candidate may have written and tagged them.
  // Otherwise they are encoded and tagged on other threads from here, while
  // the attempt's Hugin chain and render run: pto_gen and autooptimiser are
  // given stand-ins, the renderer the frames, and the attempt waits for the
  // stills where something opens one (HuginProject::Options::await_images).
  struct PendingStills {
    size_t index{0};
    std::array<fs::path, 2> stand_ins;
    // The first failure in still order. A still without readable metadata is not one.
    std::future<absl::Status> written;
    std::optional<absl::Status> status;
  };
  // The task behind `written` uses tag_files, and through it the metadata
  // writer and the cancellation mutex, and writes into the scratch directory.
  // A future from hm::RunAhead waits for its task when it is destroyed, and
  // this is declared after all of those, so on every return the stills are no
  // longer being written when any of them goes. Keep hm::RunAhead on
  // std::async.
  std::optional<PendingStills> pending_stills;
  // Waits for stills that are on their way and gives their status, every time
  // it is asked.
  const auto await_stills = [&]() -> absl::Status {
    if (!pending_stills)
      return absl::OkStatus();
    if (!pending_stills->status) {
      pending_stills->status = pending_stills->written.get();
      if (pending_stills->status->ok()) {
        still_written[pending_stills->index] = true;
        still_tagged[pending_stills->index] = true;
      }
    }
    return *pending_stills->status;
  };
  const auto prepare_stills = [&](size_t index) -> absl::Status {
    // Another pair's frames are of no further use.
    if (kept_stills && kept_stills->first != index)
      kept_stills.reset();
    // Nor are its stills, but their encoders hold its frames: one pair at a
    // time is on its way, and a still that could not be written ends the solve
    // as it did when stills were written before their attempt began.
    if (pending_stills && pending_stills->index != index) {
      const absl::Status written = await_stills();
      pending_stills.reset();
      HM_RETURN_IF_ERROR(written);
    }
    if (pending_stills || (still_written[index] && still_tagged[index]))
      return absl::OkStatus();
    // scripts/calibration_timeline.py ends the stills' phase at Hugin's own
    // optimizer start, which it knows by a message that begins "Preparing".
    // This message must begin otherwise.
    report_calibration_progress(
        "optimizer", "started", "Saving the camera frames and capture metadata the panorama optimizer reads");
    if (still_written[index])
      return tag_stills({index});
    if (!kept_stills) {
      std::array<cv::Mat, 2> frames;
      HM_ASSIGN_OR_RETURN(frames, read_stills(index));
      kept_stills.emplace(index, std::move(frames));
    }
    // The frames stay kept while their stills are written and after: the attempt's renderer takes
    // them. Each encoder has its own reference to its frame and its own copy of its path.
    const std::array<cv::Mat, 2>& frames = kept_stills->second;
    const std::array<fs::path, 2> files{input_files[index].first, input_files[index].second};
    const std::array<CalibrationFrameSource, 2> sources{frame_pairs[index].source(0), frame_pairs[index].source(1)};
    std::array<std::shared_future<absl::Status>, 2> encoded;
    for (size_t camera = 0; camera < files.size(); ++camera)
      encoded[camera] = hm::RunAhead([frame = frames[camera], file = files[camera]] {
                          return write_calibration_still(frame, file);
                        }).share();
    // The stand-ins meanwhile: the stills' headers, and their EXIF from the ExifTool run that tags
    // a still, on a file of a few hundred bytes. Unavailable metadata leaves a stand-in untagged,
    // as it leaves its still. They are tagged before the stills are, here, and whatever else goes
    // wrong with them the attempt waits for the stills instead.
    PendingStills& pending = pending_stills.emplace();
    pending.index = index;
    bool standing = true;
    for (size_t camera = 0; camera < files.size() && standing; ++camera) {
      pending.stand_ins[camera] = input_dir / (files[camera].stem().string() + ".stand-in.png");
      standing = write_still_stand_in(frames[camera], pending.stand_ins[camera]);
    }
    const absl::Status stood = standing
        ? tag_files({{pending.stand_ins[0], sources[0]}, {pending.stand_ins[1], sources[1]}}, false)
        : absl::OkStatus();
    pending.written = hm::RunAhead([&tag_files, encoded, files, sources]() -> absl::Status {
      // Both encoders are over before this answers, whatever either gave or threw: an attempt
      // that has waited for its stills removes its staging directory and returns. Without this
      // wait an encoder that outlives a throw of the other was joined in time all the same, but
      // only by how the futures are owned: await_stills lets go of this task when it takes the
      // answer, and the task holds the encoders' last futures once prepare_stills has returned.
      for (const auto& still : encoded)
        still.wait();
      // What an encoder or the tagger throws is the stills' failure too. await_stills is also
      // asked from an attempt's cleanup, in a destructor, where an exception would end the process.
      try {
        HM_RETURN_IF_ERROR(encoded[0].get());
        HM_RETURN_IF_ERROR(encoded[1].get());
        return tag_files({{files[0], sources[0]}, {files[1], sources[1]}}, true);
      } catch (const std::exception& error) {
        return absl::InternalError(std::string("Unable to write the camera stills: ") + error.what());
      }
    });
    HM_RETURN_IF_ERROR(stood);
    return standing ? absl::OkStatus() : await_stills();
  };
  HuginProject::Options options;
  options.camera_configuration = backend_choices.camera.configuration;
  options.horizontal_fov = backend_choices.camera.horizontal_fov;
  options.vertical_fov = backend_choices.camera.vertical_fov;
  options.input_lens = backend_choices.camera.input_lens;
  options.input_cameras = backend_choices.camera.input_cameras;
  options.ordered_input_cameras = ordered_input_cameras;
  options.display_oriented = display_oriented;
  options.max_canvas_dimension = max_canvas_dimension;
  if (max_output_width > 0)
    options.max_output_width = max_output_width;
  options.control_point_matcher = control_point_matcher;
  options.control_point_resolution = backend_choices.control_point_resolution;
  options.control_point_selection = backend_choices.control_point_selection;
  options.control_point_filtering = backend_choices.control_point_filtering;
  options.calibration_frame_selection_fingerprint = captured_frame_selection_fingerprint;
  options.manual_control_point_fingerprint = backend_choices.manual_control_point_fingerprint;
  StitchProjection projection;
  HM_ASSIGN_OR_RETURN(projection, ParseStitchProjection(backend_choices.projection));
  options.mapping_backend = mapping_backend;
  options.canvas_renderer = *renderer;
  options.run_autooptimizer = backend_choices.run_autooptimizer;
  options.projection = projection;
  options.projection_parameters = backend_choices.projection_parameters;
  options.projection_framing = backend_choices.projection_framing;
  options.expected_invalidation_id = expected_invalidation_id;
  options.expected_camera_fingerprint = expected_camera_fingerprint;
  options.expected_backend_choices = backend_choices;
  options.akaze_calibration = std::move(akaze_calibration);
  // Captured stills are files in the scratch directory, which goes when this returns.
  options.images_are_scratch = !using_cached_inputs;
  options.progress = report_calibration_progress;
  options.analyze_crop = [game_dir, is_cancelled](const fs::path& staging, const cv::Mat& still) {
    return analyze_calibration_panorama_crop(game_dir, staging, still, is_cancelled);
  };
  options.is_cancelled = is_cancelled;
  absl::Status last_candidate_status =
      absl::FailedPreconditionError("No stitching calibration frame pair had enough usable matches");
  size_t attempted_candidates = 0;
  for (const StitchingCalibrationMatchCandidate& candidate : candidates) {
    if (candidate.selected.size() < minimum_matches) {
      continue;
    }
    const std::vector<FeatureMatch>& selected = candidate.selected;
    for (const FeatureMatch& match : selected) {
      if (match.left.x < 0.0f || match.left.y < 0.0f || match.right.x < 0.0f || match.right.y < 0.0f ||
          match.left.x >= left_source_size.width || match.left.y >= left_source_size.height ||
          match.right.x >= right_source_size.width || match.right.y >= right_source_size.height) {
        return absl::FailedPreconditionError("Selected control point falls outside the representative Hugin images");
      }
    }
    ++attempted_candidates;
    std::cerr << "Trying "
              << (candidate.pooled
                      ? TO_STRING("pooled stitching calibration across " << matched_frame_pairs << " frame pairs")
                      : TO_STRING(
                            "stitching calibration frame pair " << (candidate.index + 1) << "/" << input_files.size()))
              << " with " << selected.size() << " selected control points" << std::endl;
    bool alignment_complete = false;
    HuginProject::Options candidate_options = options;
    std::ostringstream frame_diagnostics;
    frame_diagnostics << "representative=" << candidate.index << ";pooled=" << (candidate.pooled ? 1 : 0)
                      << ";accepted=";
    for (size_t i = 0; i < frame_match_counts.size(); ++i)
      frame_diagnostics << (i ? "," : "") << frame_match_counts[i];
    candidate_options.calibration_frame_diagnostics = frame_diagnostics.str();
    candidate_options.progress = [&](const std::string& stage, const std::string& status, const std::string& message) {
      if (options.progress)
        options.progress(stage, status, message);
    };
    candidate_options.alignment_complete = [&] { alignment_complete = true; };
    if (mapping_backend == MappingBackend::kNona && interactive_rink_leveling_requested()) {
      if (!candidate_options.expected_backend_choices.has_value() || expected_invalidation_id.empty()) {
        return absl::FailedPreconditionError(
            "Interactive rink leveling requires a reserved stitching calibration generation");
      }
      const StitchingBackendChoices expected_choices = *candidate_options.expected_backend_choices;
      candidate_options.select_leveling = [game_dir, expected_choices, expected_invalidation_id, is_cancelled](
                                              const fs::path& staging, const StitchProjectionFraming&) {
        return wait_for_rink_leveling_selection(
            game_dir, staging, expected_choices, expected_invalidation_id, is_cancelled);
      };
    }
    const char* crop_flow = std::getenv("HSTREAM_PROJECTION_CROP_FLOW");
    if (mapping_backend == MappingBackend::kNona && crop_flow && std::string(crop_flow) == "1") {
      if (!candidate_options.expected_backend_choices.has_value() || expected_invalidation_id.empty())
        return absl::FailedPreconditionError("Interactive cropping requires a reserved calibration generation");
      const auto expected = *candidate_options.expected_backend_choices;
      candidate_options.select_crop = [game_dir, expected, expected_invalidation_id, is_cancelled](
                                          const fs::path& staging, const StitchProjectionFraming& framing) {
        return wait_for_crop_selection(game_dir, staging, expected, framing, expected_invalidation_id, is_cancelled);
      };
    }
    HM_RETURN_IF_ERROR(prepare_stills(candidate.index));
    if (kept_stills && kept_stills->first == candidate.index && is_reader_frame(kept_stills->second[0]) &&
        is_reader_frame(kept_stills->second[1]))
      candidate_options.image_pixels = kept_stills->second;
    if (pending_stills && !pending_stills->status) {
      candidate_options.image_stand_ins = pending_stills->stand_ins;
      candidate_options.await_images = await_stills;
    }
    absl::Status configure_status = HuginProject::Configure(
        game_dir, input_files[candidate.index].first, input_files[candidate.index].second, selected, candidate_options);
    if (configure_status.ok()) {
      return absl::OkStatus();
    }
    // An attempt can end before it has waited for its stills. They are complete before the next
    // one begins, and their own failure is the solve's, whatever the attempt made of it.
    HM_RETURN_IF_ERROR(await_stills());
    // Once the selected backend has accepted the candidate geometry, failures
    // belong to canvas generation, seam validation, or transactional
    // publication. Trying another sampled frame repeats expensive work and
    // ultimately disguises the real operational error as non-overlap.
    if (!should_retry_stitching_calibration_candidate(configure_status, alignment_complete))
      return configure_status;
    last_candidate_status = configure_status;
    std::cerr << "Skipping "
              << (candidate.pooled
                      ? "pooled stitching calibration"
                      : TO_STRING(
                            "stitching calibration frame pair " << (candidate.index + 1) << "/" << input_files.size()))
              << ": " << configure_status << std::endl;
  }
  return absl::FailedPreconditionError(TO_STRING(
      "No stitching calibration frame pair produced a usable Hugin solution after "
      << attempted_candidates << " candidate attempt" << (attempted_candidates == 1 ? "" : "s") << ": "
      << last_candidate_status));
}

namespace {

constexpr const char* kLegacyRinkTransactionPrefix = ".hstream-rink-";

absl::Status fsync_path(const fs::path& path, bool directory) {
  const int flags = O_RDONLY | O_CLOEXEC | (directory ? O_DIRECTORY : 0);
  const int descriptor = ::open(path.c_str(), flags);
  if (descriptor < 0)
    return absl::InternalError("Unable to open artifact for fsync: " + path.string());
  const int result = ::fsync(descriptor);
  const std::string message = result == 0 ? std::string() : std::strerror(errno);
  ::close(descriptor);
  if (result != 0)
    return absl::InternalError("Unable to fsync artifact " + path.string() + ": " + message);
  return absl::OkStatus();
}

absl::Status write_transaction_file(const fs::path& path, const std::string& contents) {
  std::ofstream output(path, std::ios::out | std::ios::trunc);
  if (!output)
    return absl::InternalError("Unable to write rink transaction file: " + path.string());
  output << contents;
  output.flush();
  if (!output)
    return absl::InternalError("Unable to flush rink transaction file: " + path.string());
  output.close();
  return fsync_path(path);
}

absl::Status mark_rink_transaction_rolled_back(const fs::path& transaction) {
  return publish_transaction_state(transaction, "ROLLED_BACK\n");
}

bool is_rink_artifact_name(const std::string& name) {
  return name == "config.yaml" || name == "s.png" || is_rink_mask_artifact_name(name);
}

absl::StatusOr<std::string> read_rink_transaction_state(const fs::path& transaction) {
  const fs::path state_path = transaction / "state";
  std::error_code error;
  const fs::file_status state_status = fs::symlink_status(state_path, error);
  if (error == std::errc::no_such_file_or_directory)
    error.clear();
  else if (error)
    return absl::InternalError("Unable to inspect rink transaction state: " + error.message());
  if (state_status.type() == fs::file_type::not_found)
    return std::string("UNPREPARED");
  const int descriptor = ::open(state_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError("Unable to open durable rink transaction state");
  struct StateFileCleanup {
    int descriptor;
    ~StateFileCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat metadata{};
  if (fresh_stitch_fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 0 ||
      metadata.st_size > 16) {
    return absl::FailedPreconditionError("Invalid durable rink transaction state file");
  }
  std::string contents(static_cast<size_t>(metadata.st_size), '\0');
  size_t offset = 0;
  while (offset < contents.size()) {
    const ssize_t count = ::read(descriptor, contents.data() + offset, contents.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Unable to read durable rink transaction state");
    offset += static_cast<size_t>(count);
  }
  if (contents == "PREPARED\n")
    return std::string("PREPARED");
  if (contents == "COMMITTED\n")
    return std::string("COMMITTED");
  if (contents == "ROLLED_BACK\n")
    return std::string("ROLLED_BACK");
  return absl::FailedPreconditionError("Invalid durable rink transaction state contents");
}

absl::StatusOr<std::set<std::string>> read_rink_manifest(const fs::path& transaction) {
  const fs::path path = transaction / "new-files";
  auto contents = read_bounded_regular_file_no_follow(path, 64 * 1024, "prepared rink transaction manifest");
  if (!contents.ok())
    return contents.status();
  std::istringstream input(*contents);
  std::set<std::string> names;
  std::string name;
  while (input >> name) {
    if (fs::path(name).filename() != name || !is_rink_artifact_name(name) || !names.insert(name).second)
      return absl::InvalidArgumentError("Invalid rink transaction filename: " + name);
    if (names.size() > kMaximumRinkTransactionArtifacts)
      return absl::ResourceExhaustedError("Rink transaction manifest contains too many artifacts");
  }
  if (!input.eof() || !names.count("config.yaml") || names.size() < 2)
    return absl::FailedPreconditionError("Prepared rink transaction manifest is incomplete");
  return names;
}

absl::Status recover_rink_transactions_locked(const fs::path& root) {
  auto scan_required = transaction_recovery_scan_required(root, TransactionJournalKind::kRink);
  if (!scan_required.ok())
    return scan_required.status();
  if (!*scan_required)
    return absl::OkStatus();
  std::error_code error;
  auto opened_root = PinnedDirectory::Open(root, "rink transaction root");
  if (!opened_root.ok())
    return opened_root.status();
  PinnedDirectory root_directory = std::move(*opened_root);
  auto root_entries = directory_entries(root_directory.path(), "rink transactions");
  if (!root_entries.ok())
    return root_entries.status();
  for (const auto& entry : *root_entries) {
    const std::string directory_name = entry.path().filename().string();
    static const std::regex current_transaction_pattern(R"(^hstream-rink-[A-Za-z0-9]{6}$)");
    const bool current_transaction = std::regex_match(directory_name, current_transaction_pattern);
    const bool legacy_transaction = directory_name.rfind(kLegacyRinkTransactionPrefix, 0) == 0 &&
        directory_name != ".hstream-rink-journal-v1" && directory_name != ".hstream-rink-recovery-pending";
    if (!current_transaction && !legacy_transaction)
      continue;
    if (current_transaction) {
      std::error_code type_error;
      const fs::file_type type = entry.symlink_status(type_error).type();
      if (type_error == std::errc::no_such_file_or_directory)
        continue;
      if (type_error)
        return absl::InternalError("Unable to inspect visible rink transaction collision: " + type_error.message());
      if (type != fs::file_type::directory)
        continue;
    }
    auto opened_transaction = root_directory.OpenChild(directory_name, "rink transaction directory");
    if (!opened_transaction.ok())
      return opened_transaction.status();
    if (!opened_transaction->has_value())
      continue;
    PinnedDirectory transaction_directory = std::move(**opened_transaction);
    if (current_transaction) {
      auto owned = owned_directory_marker_matches(
          transaction_directory.path(), kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
      if (!owned.ok())
        return owned.status();
      if (!*owned)
        continue;
    }
    const fs::path transaction = transaction_directory.path();
    auto state = read_rink_transaction_state(transaction);
    if (!state.ok())
      return state.status();
    if (*state == "PREPARED") {
      auto manifest = read_rink_manifest(transaction);
      if (!manifest.ok())
        return manifest.status();
      std::vector<std::string> backup_artifact_names;
      std::set<std::string> backup_names;
      std::optional<PinnedDirectory> previous_directory;
      auto opened_previous = transaction_directory.OpenChild("previous", "rink transaction backup directory");
      if (!opened_previous.ok())
        return opened_previous.status();
      if (!opened_previous->has_value())
        return absl::FailedPreconditionError("Prepared rink transaction has no backup directory");
      previous_directory.emplace(std::move(**opened_previous));
      const fs::path previous = previous_directory->path();
      auto previous_entries = directory_entries(previous, "rink transaction backup", kMaximumRinkTransactionArtifacts);
      if (!previous_entries.ok())
        return previous_entries.status();
      for (const auto& old : *previous_entries) {
        const std::string old_name = old.path().filename().string();
        if (!is_rink_artifact_name(old_name) || manifest->count(old_name) == 0 ||
            !backup_names.insert(old_name).second) {
          return absl::InvalidArgumentError("Invalid or unmanifested rink transaction backup: " + old_name);
        }
        backup_artifact_names.push_back(old_name);
      }
      auto pinned_backups = pin_rink_rollback_artifacts(*previous_directory, backup_artifact_names);
      if (!pinned_backups.ok())
        return pinned_backups.status();
      if (const char* marker = std::getenv("HM_TEST_RINK_RECOVERY_POST_PIN_MARKER"))
        std::ofstream(marker, std::ios::out | std::ios::trunc) << "pinned\n";
      if (const char* delay = std::getenv("HM_TEST_RINK_RECOVERY_POST_PIN_DELAY_MS")) {
        const uint64_t delay_ms = std::strtoull(delay, nullptr, 10);
        if (delay_ms > 0)
          std::this_thread::sleep_for(std::chrono::milliseconds(std::min<uint64_t>(delay_ms, 10'000)));
      }

      std::vector<std::pair<fs::path, fs::path>> staged_restores;
      for (const PinnedRinkRollbackArtifact& old : *pinned_backups) {
        const fs::path staged = transaction / (".restore-" + old.name());
        fs::remove(staged, error);
        if (error)
          return absl::InternalError("Unable to remove stale rink restore staging file: " + error.message());
        auto restore = link_clone_or_copy_rink_rollback_file(old, staged);
        if (!restore.ok())
          return restore;
        auto status = fsync_path(staged);
        if (!status.ok())
          return status;
        staged_restores.emplace_back(staged, root_directory.path() / old.name());
      }
      auto status = fsync_path(transaction, true);
      if (!status.ok())
        return status;
      for (const std::string& name : *manifest) {
        if (backup_names.count(name) != 0)
          continue;
        fs::remove(root_directory.path() / name, error);
        if (error)
          return absl::InternalError("Unable to remove interrupted rink artifact: " + error.message());
      }
      size_t restored = 0;
      for (const auto& [staged, destination] : staged_restores) {
        fs::rename(staged, destination, error);
        if (error)
          return absl::InternalError("Unable to atomically restore interrupted rink artifact: " + error.message());
        ++restored;
        if (const char* fail_after = std::getenv("HM_TEST_RINK_ROLLBACK_FAIL_AFTER");
            fail_after != nullptr && restored == static_cast<size_t>(std::strtoull(fail_after, nullptr, 10))) {
          return absl::InternalError("Injected rink rollback interruption");
        }
      }
      error.clear();
      status = fsync_path(root_directory.path(), true);
      if (!status.ok())
        return status;
      status = mark_rink_transaction_rolled_back(transaction);
      if (!status.ok())
        return status;
    }
    // COMMITTED transactions already have a durable new generation. An
    // UNPREPARED directory has no publication metadata and never changed a
    // root artifact.
    auto cleanup = remove_pinned_directory(
        root_directory,
        directory_name,
        transaction_directory,
        current_transaction ? kOwnedDirectoryMarkerName : std::string_view{});
    if (!cleanup.ok())
      return cleanup;
  }
  auto status = fsync_path(root_directory.path(), true);
  if (!status.ok())
    return status;
  return complete_transaction_recovery(root, TransactionJournalKind::kRink);
}

} // namespace

absl::StatusOr<std::string> stitched_output_generation_id(
    const std::string& hugin_generation,
    double post_stitch_rotate_degrees,
    size_t output_width,
    size_t output_height) {
  if (hugin_generation.empty())
    return absl::InvalidArgumentError("A Hugin generation is required");
  if (!std::isfinite(post_stitch_rotate_degrees))
    return absl::InvalidArgumentError("Post-stitch rotation must be finite");
  if ((output_width == 0) != (output_height == 0))
    return absl::InvalidArgumentError("Stitched output dimensions must both be set or both be omitted");
  if (post_stitch_rotate_degrees == 0.0)
    post_stitch_rotate_degrees = 0.0;
  std::ostringstream generation;
  generation.imbue(std::locale::classic());
  generation << std::setprecision(std::numeric_limits<double>::max_digits10);
  generation << "hstream-stitched-output-v1\nhugin-bytes:" << hugin_generation.size() << '\n'
             << hugin_generation << "post-stitch-rotate-degrees:" << post_stitch_rotate_degrees << '\n';
  if (output_width > 0) {
    generation << "output-size:" << output_width << 'x' << output_height << '\n';
  }
  return generation.str();
}

namespace {

absl::StatusOr<double> configured_post_stitch_rotation(const YAML::Node& config) {
  try {
    if (!config || !config.IsMap())
      return 0.0;
    YAML::Node stitching;
    for (const auto& entry : config) {
      if (entry.first.IsScalar() && entry.first.as<std::string>() == "stitching") {
        stitching = entry.second;
        break;
      }
    }
    if (!stitching || !stitching.IsMap())
      return 0.0;
    YAML::Node rotation;
    for (const auto& entry : stitching) {
      if (entry.first.IsScalar() && entry.first.as<std::string>() == "post_stitch_rotate_degrees") {
        rotation = entry.second;
        break;
      }
    }
    if (!rotation || !rotation.IsDefined() || rotation.IsNull())
      return 0.0;
    if (!rotation.IsScalar())
      return absl::InvalidArgumentError("Configured post-stitch rotation must be a scalar");
    const double value = rotation.as<double>();
    if (!std::isfinite(value))
      return absl::InvalidArgumentError("Configured post-stitch rotation must be finite");
    return value;
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to read configured post-stitch rotation: " + std::string(exception.what()));
  }
}

absl::StatusOr<std::optional<double>> stitched_output_persisted_rotation_marker(const YAML::Node& config) {
  try {
    if (!config || !config.IsMap())
      return std::nullopt;
    const std::optional<YAML::Node> rink = map_child(config, "rink");
    if (!rink.has_value() || !rink->IsMap())
      return std::nullopt;
    const std::optional<YAML::Node> marker = map_child(*rink, "stitched_output_persisted_rotation_degrees");
    if (!marker.has_value() || !marker->IsDefined())
      return std::nullopt;
    if (!marker->IsScalar())
      return absl::InvalidArgumentError("Stitched-output persisted-rotation marker must be a scalar");
    const double rotation = marker->as<double>();
    if (!std::isfinite(rotation))
      return absl::InvalidArgumentError("Stitched-output persisted-rotation marker must be finite");
    return rotation;
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to read stitched-output persisted-rotation marker: " + std::string(exception.what()));
  }
}

bool stitching_calibration_is_pending(const YAML::Node& config) {
  try {
    if (!config || !config.IsMap())
      return false;
    const std::optional<YAML::Node> ui = map_child(config, "hstream_ui");
    if (!ui.has_value() || !ui->IsMap())
      return false;
    const std::optional<YAML::Node> calibration = map_child(*ui, "stitching_calibration");
    if (!calibration.has_value() || !calibration->IsMap())
      return false;
    const std::optional<YAML::Node> status = map_child(*calibration, "status");
    return status.has_value() && status->IsScalar() && status->as<std::string>() == "pending";
  } catch (const YAML::Exception&) {
    return false;
  }
}

absl::StatusOr<std::string> configured_output_generation(
    const YAML::Node& config,
    const std::string& hugin_generation) {
  double rotation = 0.0;
  HM_ASSIGN_OR_RETURN(rotation, configured_post_stitch_rotation(config));
  return stitched_output_generation_id(hugin_generation, rotation);
}

absl::StatusOr<std::string> configured_output_generation(
    const YAML::Node& config,
    const std::string& hugin_generation,
    const CanvasSize& output_size) {
  double rotation = 0.0;
  HM_ASSIGN_OR_RETURN(rotation, configured_post_stitch_rotation(config));
  return stitched_output_generation_id(hugin_generation, rotation, output_size.width, output_size.height);
}

absl::Status validate_output_generation_hugin(
    const std::string& output_generation,
    const std::string& expected_hugin_generation,
    double* parsed_rotation = nullptr) {
  constexpr std::string_view prefix = "hstream-stitched-output-v1\nhugin-bytes:";
  constexpr std::string_view rotation_prefix = "post-stitch-rotate-degrees:";
  if (output_generation.compare(0, prefix.size(), prefix) != 0)
    return absl::InvalidArgumentError("Invalid stitched-output generation header");
  const size_t length_end = output_generation.find('\n', prefix.size());
  if (length_end == std::string::npos || length_end == prefix.size())
    return absl::InvalidArgumentError("Invalid stitched-output Hugin length");
  size_t hugin_size = 0;
  for (size_t index = prefix.size(); index < length_end; ++index) {
    const unsigned char character = static_cast<unsigned char>(output_generation[index]);
    if (!std::isdigit(character))
      return absl::InvalidArgumentError("Invalid stitched-output Hugin length");
    const size_t digit = static_cast<size_t>(character - '0');
    if (hugin_size > (std::numeric_limits<size_t>::max() - digit) / 10)
      return absl::InvalidArgumentError("Stitched-output Hugin length is too large");
    hugin_size = hugin_size * 10 + digit;
  }
  const size_t hugin_start = length_end + 1;
  if (hugin_size > output_generation.size() - hugin_start)
    return absl::InvalidArgumentError("Truncated stitched-output Hugin generation");
  if (output_generation.compare(hugin_start, hugin_size, expected_hugin_generation) != 0 ||
      hugin_size != expected_hugin_generation.size()) {
    return absl::AbortedError("Stitched output uses a stale Hugin generation");
  }
  const size_t rotation_start = hugin_start + hugin_size;
  if (output_generation.compare(rotation_start, rotation_prefix.size(), rotation_prefix) != 0)
    return absl::InvalidArgumentError("Invalid stitched-output rotation field");
  const size_t value_start = rotation_start + rotation_prefix.size();
  const size_t value_end = output_generation.find('\n', value_start);
  if (value_end == std::string::npos || value_end == value_start)
    return absl::InvalidArgumentError("Invalid stitched-output rotation value");
  const std::string value = output_generation.substr(value_start, value_end - value_start);
  std::istringstream parser(value);
  parser.imbue(std::locale::classic());
  double rotation = 0.0;
  parser >> rotation;
  if (!parser || !std::isfinite(rotation))
    return absl::InvalidArgumentError("Invalid stitched-output rotation value");
  parser >> std::ws;
  if (!parser.eof())
    return absl::InvalidArgumentError("Invalid stitched-output rotation value");
  if (value_end + 1 < output_generation.size()) {
    constexpr std::string_view output_size_prefix = "output-size:";
    const size_t output_size_start = value_end + 1;
    if (output_generation.compare(output_size_start, output_size_prefix.size(), output_size_prefix) != 0 ||
        output_generation.back() != '\n') {
      return absl::InvalidArgumentError("Invalid stitched-output generation trailer");
    }
    const std::string dimensions = output_generation.substr(
        output_size_start + output_size_prefix.size(),
        output_generation.size() - output_size_start - output_size_prefix.size() - 1);
    const size_t separator = dimensions.find('x');
    if (separator == std::string::npos || separator == 0 || separator + 1 >= dimensions.size())
      return absl::InvalidArgumentError("Invalid stitched-output dimensions");
    HM_RETURN_IF_ERROR(parse_exact_size_t(dimensions.substr(0, separator), "width").status());
    HM_RETURN_IF_ERROR(parse_exact_size_t(dimensions.substr(separator + 1), "height").status());
  }
  if (parsed_rotation)
    *parsed_rotation = rotation;
  return absl::OkStatus();
}

absl::StatusOr<std::optional<CanvasSize>> stitched_output_size_from_generation(const std::string& output_generation) {
  constexpr std::string_view output_size_marker = "\noutput-size:";
  const size_t marker = output_generation.rfind(output_size_marker);
  if (marker == std::string::npos)
    return std::nullopt;
  if (output_generation.empty() || output_generation.back() != '\n')
    return absl::InvalidArgumentError("Invalid stitched-output dimensions");
  const size_t value_start = marker + output_size_marker.size();
  const std::string dimensions = output_generation.substr(value_start, output_generation.size() - value_start - 1);
  const size_t separator = dimensions.find('x');
  if (separator == std::string::npos || separator == 0 || separator + 1 >= dimensions.size())
    return absl::InvalidArgumentError("Invalid stitched-output dimensions");
  size_t width = 0;
  size_t height = 0;
  HM_ASSIGN_OR_RETURN(width, parse_exact_size_t(dimensions.substr(0, separator), "width"));
  HM_ASSIGN_OR_RETURN(height, parse_exact_size_t(dimensions.substr(separator + 1), "height"));
  return CanvasSize{.width = width, .height = height};
}

absl::StatusOr<std::string> stitched_output_generation_without_dimensions(const std::string& output_generation) {
  constexpr std::string_view output_size_marker = "\noutput-size:";
  const size_t marker = output_generation.rfind(output_size_marker);
  if (marker == std::string::npos)
    return output_generation;
  if (output_generation.empty() || output_generation.back() != '\n')
    return absl::InvalidArgumentError("Invalid stitched-output dimensions");
  return output_generation.substr(0, marker + 1);
}

absl::StatusOr<YAML::Node> load_config_or_empty(const fs::path& config_path) {
  try {
    if (fs::is_regular_file(config_path))
      return YAML::LoadFile(config_path.string());
    return YAML::Node(YAML::NodeType::Map);
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to read rink profile YAML: " + std::string(exception.what()));
  }
}

} // namespace

absl::Status validate_stitched_output_generation_hugin(
    const std::string& output_generation,
    const std::string& expected_hugin_generation) {
  return validate_output_generation_hugin(output_generation, expected_hugin_generation);
}

absl::StatusOr<double> stitched_output_generation_rotation(
    const std::string& output_generation,
    const std::string& expected_hugin_generation) {
  double rotation = 0.0;
  HM_RETURN_IF_ERROR(validate_output_generation_hugin(output_generation, expected_hugin_generation, &rotation));
  return rotation;
}

absl::StatusOr<std::pair<size_t, size_t>> stitched_output_generation_dimensions(const std::string& output_generation) {
  std::optional<CanvasSize> expected_size;
  HM_ASSIGN_OR_RETURN(expected_size, stitched_output_size_from_generation(output_generation));
  if (!expected_size.has_value())
    return absl::FailedPreconditionError("Stitched-output generation is missing output dimensions");
  return std::make_pair(expected_size->width, expected_size->height);
}

absl::Status validate_stitched_output_generation_dimensions(
    const std::string& output_generation,
    size_t width,
    size_t height) {
  if (output_generation.empty() || width == 0 || height == 0)
    return absl::InvalidArgumentError("A stitched-output generation and positive image dimensions are required");
  std::pair<size_t, size_t> expected;
  HM_ASSIGN_OR_RETURN(expected, stitched_output_generation_dimensions(output_generation));
  if (expected.first != width || expected.second != height) {
    return absl::AbortedError("Image dimensions do not match the stitched-output generation");
  }
  return absl::OkStatus();
}

absl::StatusOr<std::string> current_stitched_output_generation_id_locked(
    const std::string& game_dir,
    const YAML::Node& config,
    const std::string& hugin_generation,
    std::pair<float, float>* canvas_origin) {
  if (game_dir.empty() || hugin_generation.empty())
    return absl::InvalidArgumentError("A game directory and Hugin generation are required");
  CanvasSize output_size;
  HM_ASSIGN_OR_RETURN(output_size, get_mapping_canvas_size(fs::path(game_dir), canvas_origin));
  std::optional<double> persisted_rotation_marker;
  HM_ASSIGN_OR_RETURN(persisted_rotation_marker, stitched_output_persisted_rotation_marker(config));
  if (persisted_rotation_marker.has_value()) {
    double persisted_rotation = 0.0;
    HM_ASSIGN_OR_RETURN(persisted_rotation, configured_post_stitch_rotation(config));
    if (persisted_rotation != *persisted_rotation_marker) {
      return absl::AbortedError(
          "Persisted stitched-output rotation changed after the current output generation was published");
    }
    try {
      const YAML::Node generation = config["rink"]["stitched_output_generation"];
      if (!generation || !generation.IsScalar()) {
        return absl::FailedPreconditionError(
            "Stitched-output persisted-rotation marker requires an authoritative producer generation");
      }
      const std::string authoritative_generation = generation.as<std::string>();
      HM_RETURN_IF_ERROR(validate_output_generation_hugin(authoritative_generation, hugin_generation));
      std::optional<CanvasSize> authoritative_size;
      HM_ASSIGN_OR_RETURN(authoritative_size, stitched_output_size_from_generation(authoritative_generation));
      if (!authoritative_size.has_value()) {
        return absl::FailedPreconditionError("Authoritative stitched-output generation is missing output dimensions");
      }
      if (authoritative_size->width != output_size.width || authoritative_size->height != output_size.height) {
        return absl::AbortedError(
            "Authoritative stitched-output generation does not match the current canvas dimensions");
      }
      return authoritative_generation;
    } catch (const YAML::Exception& exception) {
      return absl::InvalidArgumentError(
          "Unable to read authoritative stitched-output generation: " + std::string(exception.what()));
    }
  }
  return configured_output_generation(config, hugin_generation, output_size);
}

absl::Status validate_stitched_output_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id,
    std::string* validated_hugin_generation) {
  if (game_dir.empty() || expected_output_generation.empty())
    return absl::InvalidArgumentError("A game directory and stitched-output generation are required");

  const fs::path root(game_dir);
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_transaction = GameConfigTransactionLock::Acquire(root);
  if (!config_transaction.ok())
    return config_transaction.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  HM_RETURN_IF_ERROR(validate_output_generation_hugin(expected_output_generation, *hugin_generation));
  auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
  if (!config.ok())
    return config.status();
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner(*config, expected_invalidation_id));
  if (validated_hugin_generation != nullptr)
    *validated_hugin_generation = std::move(*hugin_generation);
  return absl::OkStatus();
}

absl::StatusOr<std::string> configured_stitched_output_generation_id(
    const std::string& game_dir,
    size_t max_output_width) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  const fs::path root(game_dir);
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  auto config_lock = GameConfigTransactionLock::Acquire(root);
  if (!config_lock.ok())
    return config_lock.status();
  auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
  if (!config.ok())
    return config.status();
  CanvasSize output_size;
  if (max_output_width > 0) {
    HM_ASSIGN_OR_RETURN(output_size, get_effective_mapping_canvas_size(root, max_output_width));
  } else {
    HM_ASSIGN_OR_RETURN(output_size, get_mapping_canvas_size(root));
  }
  return configured_output_generation(*config, *hugin_generation, output_size);
}

absl::StatusOr<std::string> current_stitched_output_generation_id(const std::string& game_dir) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  const fs::path root(game_dir);
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_transaction = GameConfigTransactionLock::Acquire(root);
  if (!config_transaction.ok())
    return config_transaction.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
  if (!config.ok())
    return config.status();
  return current_stitched_output_generation_id_locked(game_dir, *config, *hugin_generation);
}

namespace {

using FieldMaskConsumer =
    std::function<absl::Status(const std::string&, const std::optional<CanvasSize>&, const YAML::Node&)>;

struct FieldMaskPng {
  CanvasSize canvas_size;
  std::string encoded;
};

absl::StatusOr<FieldMaskPng> read_field_mask_png(
    const std::string& path,
    const std::optional<CanvasSize>& expected_canvas_size,
    size_t max_bytes = std::numeric_limits<size_t>::max()) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (descriptor < 0)
    return absl::FailedPreconditionError("Unable to open field-mask PNG: " + path + ": " + std::strerror(errno));
  struct DescriptorCleanup {
    int descriptor;
    ~DescriptorCleanup() {
      ::close(descriptor);
    }
  } cleanup{descriptor};
  struct stat metadata{};
  if (fresh_stitch_fstat(descriptor, &metadata) != 0 || !S_ISREG(metadata.st_mode) || metadata.st_size < 29 ||
      static_cast<uint64_t>(metadata.st_size) > max_bytes)
    return absl::FailedPreconditionError("Invalid field-mask PNG: " + path);

  std::array<unsigned char, 29> header_bytes{};
  size_t header_offset = 0;
  while (header_offset < header_bytes.size()) {
    const ssize_t count = ::pread(
        descriptor,
        header_bytes.data() + header_offset,
        header_bytes.size() - header_offset,
        static_cast<off_t>(header_offset));
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Field mask has a truncated PNG header: " + path);
    header_offset += static_cast<size_t>(count);
  }
  const auto* header = header_bytes.data();
  const std::array<unsigned char, 8> signature = {137, 80, 78, 71, 13, 10, 26, 10};
  if (!std::equal(signature.begin(), signature.end(), header))
    return absl::FailedPreconditionError("Field mask is not a PNG image: " + path);
  const auto big_endian_u32 = [](const unsigned char* bytes) {
    return (static_cast<uint32_t>(bytes[0]) << 24) | (static_cast<uint32_t>(bytes[1]) << 16) |
        (static_cast<uint32_t>(bytes[2]) << 8) | static_cast<uint32_t>(bytes[3]);
  };
  if (big_endian_u32(header + 8) != 13 || std::memcmp(header + 12, "IHDR", 4) != 0 || header[26] != 0 ||
      header[27] != 0 || header[28] > 1) {
    return absl::FailedPreconditionError("Field mask has an invalid PNG header: " + path);
  }
  const size_t width = big_endian_u32(header + 16);
  const size_t height = big_endian_u32(header + 20);
  if (width == 0 || height == 0 || width > kHardMaximumArtifactDimension || height > kHardMaximumArtifactDimension ||
      static_cast<uint64_t>(width) * height > kHardMaximumArtifactPixels) {
    return absl::FailedPreconditionError("Field mask has invalid PNG dimensions: " + path);
  }
  const CanvasSize canvas_size{.width = width, .height = height};
  if (const auto max_canvas_dimension = live_stitch_max_canvas_dimension();
      max_canvas_dimension.has_value() && canvas_exceeds_max_dimension(canvas_size, *max_canvas_dimension)) {
    return absl::FailedPreconditionError("Field mask exceeds the live-stitch canvas limit");
  }
  if (expected_canvas_size.has_value() &&
      (width != expected_canvas_size->width || height != expected_canvas_size->height)) {
    return absl::FailedPreconditionError("Field mask size does not match the stitched canvas");
  }

  const uint64_t pixels = static_cast<uint64_t>(width) * height;
  const uint64_t canvas_budget = std::min(
      kMaximumFieldMaskPngBudgetBytes,
      std::max(kMinimumFieldMaskPngBudgetBytes, pixels * 4 + kMinimumFieldMaskPngBudgetBytes));
  if (metadata.st_size < 0 || static_cast<uint64_t>(metadata.st_size) > canvas_budget) {
    return absl::FailedPreconditionError("Field-mask PNG exceeds its stitched-canvas resource budget: " + path);
  }
  std::string encoded;
  try {
    encoded.resize(static_cast<size_t>(metadata.st_size));
  } catch (const std::bad_alloc&) {
    return absl::ResourceExhaustedError("Unable to allocate the compressed field-mask PNG");
  } catch (const std::length_error&) {
    return absl::ResourceExhaustedError("Compressed field-mask PNG size exceeds the host container limit");
  }
  size_t offset = 0;
  while (offset < encoded.size()) {
    const ssize_t count =
        ::pread(descriptor, encoded.data() + offset, encoded.size() - offset, static_cast<off_t>(offset));
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      return absl::FailedPreconditionError("Unable to read field-mask PNG: " + path);
    offset += static_cast<size_t>(count);
  }
  struct stat verified_metadata{};
  if (fresh_stitch_fstat(descriptor, &verified_metadata) != 0 || metadata.st_dev != verified_metadata.st_dev ||
      metadata.st_ino != verified_metadata.st_ino || metadata.st_mode != verified_metadata.st_mode ||
      metadata.st_size != verified_metadata.st_size || metadata.st_mtim.tv_sec != verified_metadata.st_mtim.tv_sec ||
      metadata.st_mtim.tv_nsec != verified_metadata.st_mtim.tv_nsec ||
      metadata.st_ctim.tv_sec != verified_metadata.st_ctim.tv_sec ||
      metadata.st_ctim.tv_nsec != verified_metadata.st_ctim.tv_nsec ||
      !std::equal(header_bytes.begin(), header_bytes.end(), reinterpret_cast<const unsigned char*>(encoded.data()))) {
    return absl::AbortedError("Field-mask PNG changed while it was being read: " + path);
  }
  return FieldMaskPng{
      .canvas_size = canvas_size,
      .encoded = std::move(encoded),
  };
}

absl::Status validate_live_output_publication_authority(
    const YAML::Node& config,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id);

absl::Status visit_current_field_mask_impl(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id,
    const std::optional<size_t>& max_output_width,
    const std::optional<double>& post_stitch_rotate_degrees,
    const std::optional<ValidatedStitchingArtifacts>& previously_validated,
    const std::optional<std::string>& loaded_hugin_generation,
    const FieldMaskConsumer& consumer,
    bool nonblocking = false,
    bool require_review = false,
    YAML::Node* validated_rink = nullptr,
    const std::optional<std::string>& output_authorization = std::nullopt,
    bool* legacy_label_kept = nullptr) {
  if (game_dir.empty()) {
    return absl::InvalidArgumentError("A game directory is required to load the field mask");
  }
  if (!consumer)
    return absl::InvalidArgumentError("A field-mask consumer is required");

  const fs::path root(game_dir);
  std::unique_ptr<CanvasConstraintArtifactLock> editor_lock;
  if (nonblocking) {
    HM_ASSIGN_OR_RETURN(editor_lock, try_lock_canvas_constraint_artifacts(root));
    if (!editor_lock)
      return absl::UnavailableError("Calibration is changing; try the rink mask again after it finishes");
  }
  auto hugin_lock = nonblocking
      ? absl::StatusOr<std::unique_ptr<HuginProject::ArtifactLock>>(std::unique_ptr<HuginProject::ArtifactLock>())
      : HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto config_transaction =
      nonblocking ? GameConfigTransactionLock::TryAcquire(root) : GameConfigTransactionLock::Acquire(root);
  if (!config_transaction.ok())
    return config_transaction.status();
  std::string hugin_generation;
  bool reused_generation = false;
  bool generation_content_validated = false;
  if (loaded_hugin_generation.has_value()) {
    if (expected_output_generation.empty() || loaded_hugin_generation->empty()) {
      return absl::InvalidArgumentError("A loaded Hugin generation requires a nonempty stitched-output generation");
    }
    hugin_generation = *loaded_hugin_generation;
    reused_generation = true;
    // The generation came from the frame-producing stitcher, not the current
    // disk artifacts. It can validate this frame but must not migrate durable
    // generation metadata after an external artifact replacement.
    generation_content_validated = false;
  } else if (
      max_output_width.has_value() && stitch_artifact_metadata_is_reliable(root) && previously_validated.has_value() &&
      !previously_validated->generation_id.empty() && !previously_validated->artifact_revision.empty() &&
      previously_validated->max_output_width == *max_output_width &&
      previously_validated->max_canvas_dimension == live_stitch_max_canvas_dimension()) {
    auto artifact_revision = stitch_artifact_revision_locked(root);
    if (!artifact_revision.ok())
      return artifact_revision.status();
    if (*artifact_revision == previously_validated->artifact_revision &&
        test_dependency_tree(hm::game_storage::StateDirectory(game_dir).string(), /*add_rink_mask=*/false)) {
      hugin_generation = previously_validated->generation_id;
      reused_generation = true;
      generation_content_validated = previously_validated->content_validated;
    }
  }
  if (!reused_generation) {
    if (nonblocking || (max_output_width.has_value() && !stitch_artifact_metadata_is_reliable(root))) {
      HM_ASSIGN_OR_RETURN(hugin_generation, stitch_artifact_preflight_generation_id_locked(root));
    } else {
      HM_ASSIGN_OR_RETURN(hugin_generation, HuginProject::GenerationId(root, **hugin_lock));
      generation_content_validated = true;
    }
  }
  auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
  if (!config.ok())
    return config.status();
  HM_RETURN_IF_ERROR(validate_stitching_generation_owner(*config, expected_invalidation_id));
  if (output_authorization.has_value()) {
    HM_RETURN_IF_ERROR(validate_live_output_publication_authority(*config, expected_output_generation, *output_authorization));
  }
  std::string current_output_generation;
  std::optional<std::string> compatible_legacy_generation;
  std::optional<CanvasSize> expected_canvas_size;
  if (!expected_output_generation.empty()) {
    HM_RETURN_IF_ERROR(validate_output_generation_hugin(expected_output_generation, hugin_generation));
    current_output_generation = expected_output_generation;
    HM_ASSIGN_OR_RETURN(expected_canvas_size, stitched_output_size_from_generation(expected_output_generation));
    CanvasSize native_size;
    HM_ASSIGN_OR_RETURN(native_size, get_mapping_canvas_size(root));
    if (!expected_canvas_size.has_value()) {
      expected_canvas_size = native_size;
    } else if (expected_canvas_size->width == native_size.width && expected_canvas_size->height == native_size.height) {
      HM_ASSIGN_OR_RETURN(
          compatible_legacy_generation, stitched_output_generation_without_dimensions(expected_output_generation));
    }
  } else if (max_output_width.has_value()) {
    CanvasSize native_size;
    HM_ASSIGN_OR_RETURN(native_size, get_mapping_canvas_size(root));
    CanvasSize effective_size = native_size;
    if (*max_output_width > 0)
      HM_ASSIGN_OR_RETURN(effective_size, get_effective_mapping_canvas_size(root, *max_output_width));
    if (!post_stitch_rotate_degrees.has_value())
      return absl::InvalidArgumentError("An effective post-stitch rotation is required for stitching preflight");
    HM_ASSIGN_OR_RETURN(
        current_output_generation,
        stitched_output_generation_id(
            hugin_generation, *post_stitch_rotate_degrees, effective_size.width, effective_size.height));
    expected_canvas_size = effective_size;
    if (effective_size.width == native_size.width && effective_size.height == native_size.height) {
      HM_ASSIGN_OR_RETURN(
          compatible_legacy_generation, stitched_output_generation_id(hugin_generation, *post_stitch_rotate_degrees));
    }
  } else {
    std::optional<double> persisted_rotation_marker;
    HM_ASSIGN_OR_RETURN(persisted_rotation_marker, stitched_output_persisted_rotation_marker(*config));
    if (persisted_rotation_marker.has_value()) {
      HM_ASSIGN_OR_RETURN(
          current_output_generation, current_stitched_output_generation_id_locked(game_dir, *config, hugin_generation));
    } else {
      HM_ASSIGN_OR_RETURN(current_output_generation, configured_output_generation(*config, hugin_generation));
    }
    CanvasSize native_size;
    HM_ASSIGN_OR_RETURN(native_size, get_mapping_canvas_size(root));
    expected_canvas_size = native_size;
  }
  std::string mask_time;
  HM_ASSIGN_OR_RETURN(mask_time, read_rink_mask_frame_time(*config));
  bool migrate_legacy_generation = false;
  try {
    const YAML::Node values = *config;
    const YAML::Node provenance = values["rink"]["mask_frame"];
    if (require_review && rink_mask_review_requested() &&
        (!provenance || !provenance.IsMap() || !provenance["manually_reviewed"].as<bool>(false)))
      return absl::FailedPreconditionError("Detect the ice mask for manual review");
    const YAML::Node saved_time =
        provenance && provenance.IsMap() ? provenance["selection"] : YAML::Node(YAML::NodeType::Undefined);
    if ((provenance && !provenance.IsMap()) || (!saved_time && mask_time != "auto") ||
        (saved_time && (!saved_time.IsScalar() || saved_time.as<std::string>() != mask_time)))
      return absl::FailedPreconditionError("Field mask was generated with a different rink mask frame time");
    if (mask_time != "auto") {
      if (!provenance["recording_time_ns"] || !provenance["recording_time_ns"].IsScalar() ||
          provenance["recording_time_ns"].as<uint64_t>() == std::numeric_limits<uint64_t>::max() ||
          !provenance["sources"].IsSequence() || provenance["sources"].size() != 2)
        return absl::FailedPreconditionError("Timed field mask is missing sampled frame provenance");
      for (const auto& source : provenance["sources"]) {
        if (!source.IsMap() || !source["video"] || !source["video"].IsScalar() ||
            source["video"].as<std::string>().empty() || !source["seconds"] || !source["seconds"].IsScalar() ||
            !std::isfinite(source["seconds"].as<double>()) || source["seconds"].as<double>() < 0)
          return absl::FailedPreconditionError("Timed field mask has invalid camera frame provenance");
      }
    }
    const YAML::Node saved_generation = (*config)["rink"]["stitched_output_generation"];
    const bool current_matches = saved_generation && saved_generation.IsScalar() &&
        saved_generation.as<std::string>() == current_output_generation;
    const bool legacy_matches = compatible_legacy_generation.has_value() && saved_generation &&
        saved_generation.IsScalar() && saved_generation.as<std::string>() == *compatible_legacy_generation;
    if (!current_matches && !legacy_matches) {
      return absl::FailedPreconditionError("Field mask does not match the current stitched-output generation");
    }
    migrate_legacy_generation = legacy_matches;
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Invalid field-mask generation metadata: " + std::string(exception.what()));
  }
  const fs::path mask_path = hm::game_storage::StateDirectory(root) / "rink_mask_0.png";
  std::error_code ec;
  if (!fs::exists(mask_path, ec) || ec) {
    return absl::NotFoundError("Field mask is missing: " + mask_path.string());
  }
  const auto bytes = fs::file_size(mask_path, ec);
  if (ec || bytes == 0) {
    return absl::FailedPreconditionError("Field mask is empty or unreadable: " + mask_path.string());
  }

  const absl::Status consumed =
      consumer(mask_path.string(), expected_canvas_size, static_cast<const YAML::Node&>(*config)["rink"]);
  if (!consumed.ok())
    return consumed;
  if (migrate_legacy_generation && generation_content_validated) {
    (*config)["rink"]["stitched_output_generation"] = current_output_generation;
    HM_RETURN_IF_ERROR(publish_game_config(root, YAML::Dump(*config) + "\n"));
  } else if (migrate_legacy_generation && legacy_label_kept != nullptr) {
    *legacy_label_kept = true;
  }
  if (validated_rink)
    *validated_rink = YAML::Clone((*config)["rink"]);
  return absl::OkStatus();
}

absl::StatusOr<std::string> field_mask_fingerprint(const std::string& png_hash, const YAML::Node& frame) {
  // A parsed frame can retain block style. The in-memory frame and the same
  // provenance read after publication must have the same encoding.
  auto normalized = frame ? YAML::Clone(frame) : YAML::Node(YAML::NodeType::Null);
  normalized.SetStyle(YAML::EmitterStyle::Flow);
  YAML::Emitter provenance;
  provenance << normalized;
  if (!provenance.good())
    return absl::InvalidArgumentError("Cannot encode the selected rink mask frame");
  return assets::AssetManager::Sha256Bytes(png_hash + "\n" + provenance.c_str());
}

struct FieldMaskLoadOptions {
  std::optional<size_t> max_output_width;
  std::optional<double> rotation;
  std::optional<ValidatedStitchingArtifacts> previously_validated;
  std::optional<std::string> loaded_hugin_generation, output_authorization;
  bool* legacy_label_kept = nullptr;
  FieldMaskSelection* selected = nullptr;
  std::string expected_fingerprint;
  bool verify_only = false;
};

absl::StatusOr<cv::Mat> load_field_mask_impl(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id,
    const FieldMaskLoadOptions& options = {}) {
  cv::Mat mask;
  std::string fingerprint;
  const absl::Status visit_status = visit_current_field_mask_impl(
      game_dir,
      expected_output_generation,
      expected_invalidation_id,
      options.max_output_width,
      options.rotation,
      options.previously_validated,
      options.loaded_hugin_generation,
      [&](const std::string& mask_path, const std::optional<CanvasSize>& expected_canvas_size, const YAML::Node& rink) {
        FieldMaskPng encoded_mask;
        HM_ASSIGN_OR_RETURN(encoded_mask, read_field_mask_png(mask_path, expected_canvas_size));
        if (options.selected || !options.expected_fingerprint.empty()) {
          const YAML::Node frame = rink["mask_frame"];
          // Legacy auto masks may have no frame record. The visitor has validated its structure and time.
          const auto time = frame && frame["selection"] ? frame["selection"].as<std::string>() : "auto";
          if (options.selected && time != options.selected->frame_time)
            return absl::AbortedError("Rink mask selection changed during calibration");
          std::string png_hash;
          HM_ASSIGN_OR_RETURN(png_hash, assets::AssetManager::Sha256Bytes(encoded_mask.encoded));
          HM_ASSIGN_OR_RETURN(fingerprint, field_mask_fingerprint(png_hash, frame));
          if (!options.expected_fingerprint.empty() && fingerprint != options.expected_fingerprint)
            return absl::AbortedError("Rink mask changed before playback could restart");
          // Calibration already encoded or decoded these exact bytes.
          if (options.verify_only)
            return absl::OkStatus();
        }
        if (const char* delay = std::getenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS")) {
          const long delay_ms = std::strtol(delay, nullptr, 10);
          if (delay_ms > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
        }
        const cv::Mat encoded(1, static_cast<int>(encoded_mask.encoded.size()), CV_8UC1, encoded_mask.encoded.data());
        mask = cv::imdecode(encoded, cv::IMREAD_GRAYSCALE);
        if (mask.empty())
          return absl::InvalidArgumentError("Field mask could not be decoded: " + mask_path);
        if (const auto max_canvas_dimension = live_stitch_max_canvas_dimension(); max_canvas_dimension.has_value()) {
          const CanvasSize mask_size{
              .width = static_cast<size_t>(mask.cols),
              .height = static_cast<size_t>(mask.rows),
          };
          if (canvas_exceeds_max_dimension(mask_size, *max_canvas_dimension)) {
            std::cout << "Field mask canvas " << mask_size.width << "x" << mask_size.height
                      << " exceeds live-stitch max dimension " << *max_canvas_dimension << "; regenerating"
                      << std::endl;
            return absl::FailedPreconditionError("Field mask exceeds the live-stitch canvas limit");
          }
        }
        if (expected_canvas_size.has_value() &&
            (mask.cols != static_cast<int>(expected_canvas_size->width) ||
             mask.rows != static_cast<int>(expected_canvas_size->height))) {
          std::cout << "Field mask size " << mask.cols << "x" << mask.rows << " does not match stitched canvas "
                    << expected_canvas_size->width << "x" << expected_canvas_size->height << "; regenerating"
                    << std::endl;
          return absl::FailedPreconditionError("Field mask size does not match the stitched canvas");
        }
        return absl::OkStatus();
      },
      false,
      true,
      nullptr,
      options.output_authorization,
      options.legacy_label_kept);
  if (!visit_status.ok())
    return visit_status;
  if (options.selected)
    options.selected->fingerprint = std::move(fingerprint);
  return mask;
}

} // namespace

absl::Status visit_current_field_mask(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id,
    const std::function<absl::Status(const std::string& mask_path)>& consumer) {
  if (!consumer)
    return absl::InvalidArgumentError("A field-mask consumer is required");
  return visit_current_field_mask_impl(
      game_dir,
      expected_output_generation,
      expected_invalidation_id,
      std::nullopt,
      std::nullopt,
      std::nullopt,
      std::nullopt,
      [&](const std::string& mask_path, const std::optional<CanvasSize>&, const YAML::Node&) {
        return consumer(mask_path);
      });
}

absl::Status try_visit_current_field_mask(
    const std::string& game_dir,
    const std::function<absl::Status(const std::string&)>& consumer) {
  if (!consumer)
    return absl::InvalidArgumentError("A field-mask consumer is required");
  return visit_current_field_mask_impl(
      game_dir,
      {},
      {},
      std::nullopt,
      std::nullopt,
      std::nullopt,
      std::nullopt,
      [&](const std::string& path, const std::optional<CanvasSize>&, const YAML::Node&) { return consumer(path); },
      true);
}

absl::StatusOr<cv::Mat> load_field_mask(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id) {
  return load_field_mask_impl(game_dir, expected_output_generation, expected_invalidation_id);
}

absl::StatusOr<cv::Mat> load_field_mask_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id,
    const std::string& expected_mask_fingerprint) {
  return load_field_mask_impl(
      game_dir,
      expected_output_generation,
      expected_invalidation_id,
      {.loaded_hugin_generation = loaded_hugin_generation, .expected_fingerprint = expected_mask_fingerprint});
}

absl::Status validate_selected_field_mask(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id,
    const std::string& expected_fingerprint) {
  if (expected_fingerprint.empty())
    return absl::InvalidArgumentError("Playback requires the selected rink mask fingerprint");
  return load_field_mask_impl(
             game_dir,
             expected_output_generation,
             expected_invalidation_id,
             {.loaded_hugin_generation = loaded_hugin_generation,
              .output_authorization = "",
              .expected_fingerprint = expected_fingerprint,
              .verify_only = true})
      .status();
}

absl::StatusOr<cv::Mat> load_authorized_field_mask_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id,
    const std::string& expected_output_authorization_id,
    const std::string& expected_mask_fingerprint) {
  return load_field_mask_impl(
      game_dir,
      expected_output_generation,
      expected_invalidation_id,
      {.loaded_hugin_generation = loaded_hugin_generation,
       .output_authorization = expected_output_authorization_id,
       .expected_fingerprint = expected_mask_fingerprint});
}

bool is_field_mask_configured(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id) {
  return load_field_mask(game_dir, expected_output_generation, expected_invalidation_id).ok();
}

bool is_field_mask_configured_for_loaded_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& loaded_hugin_generation,
    const std::string& expected_invalidation_id) {
  return load_field_mask_for_loaded_generation(
             game_dir, expected_output_generation, loaded_hugin_generation, expected_invalidation_id)
      .ok();
}

bool is_field_mask_configured_for_validated_generation(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& validated_hugin_generation,
    const std::string& expected_invalidation_id,
    FieldMaskSelection* selected) {
  bool legacy_label_kept = false;
  const auto mask = load_field_mask_impl(
      game_dir,
      expected_output_generation,
      expected_invalidation_id,
      {.loaded_hugin_generation = validated_hugin_generation,
       .legacy_label_kept = &legacy_label_kept,
       .selected = selected});
  // A legacy label is rewritten only by a check that validates the artifacts
  // under its own lock. That check runs for such a mask, as it always did here.
  if (mask.ok() && legacy_label_kept)
    return load_field_mask_impl(
               game_dir,
               expected_output_generation,
               expected_invalidation_id,
               {.expected_fingerprint = selected ? selected->fingerprint : ""})
        .ok();
  return mask.ok();
}

bool is_field_mask_configured_for_stitching_config(
    const std::string& game_dir,
    size_t max_output_width,
    double post_stitch_rotate_degrees,
    const std::string& expected_invalidation_id,
    const std::optional<ValidatedStitchingArtifacts>& previously_validated,
    FieldMaskSelection* selected) {
  const auto mask = load_field_mask_impl(
      game_dir,
      {},
      expected_invalidation_id,
      {.max_output_width = max_output_width,
       .rotation = post_stitch_rotate_degrees,
       .previously_validated = previously_validated,
       .selected = selected});
  if (!mask.ok())
    std::cout << "Rink mask cannot be reused: " << mask.status() << std::endl;
  return mask.ok();
}

namespace {

absl::Status validate_live_output_publication_authority(
    const YAML::Node& config,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id) {
  std::optional<std::string> pending_generation;
  std::optional<std::string> pending_authorization_id;
  if (config && config.IsDefined()) {
    if (!config.IsMap())
      return absl::InvalidArgumentError("Game config must be a map");
    const YAML::Node rink = config["rink"];
    if (rink && rink.IsDefined()) {
      if (!rink.IsMap())
        return absl::InvalidArgumentError("Rink config must be a map");
      const YAML::Node generation_node = rink["stitched_output_pending_generation"];
      if (generation_node && generation_node.IsDefined()) {
        if (!generation_node.IsScalar())
          return absl::InvalidArgumentError("Pending stitched-output generation must be a scalar");
        pending_generation = generation_node.as<std::string>();
      }
      const YAML::Node authorization_node = rink["stitched_output_pending_authorization_id"];
      if (authorization_node && authorization_node.IsDefined()) {
        if (!authorization_node.IsScalar())
          return absl::InvalidArgumentError("Pending stitched-output authorization ID must be a scalar");
        pending_authorization_id = authorization_node.as<std::string>();
      }
    }
  }
  if (pending_generation.has_value() != pending_authorization_id.has_value())
    return absl::InvalidArgumentError("Pending stitched-output authorization is incomplete");
  bool pending_authorization_is_active = false;
  HM_ASSIGN_OR_RETURN(pending_authorization_is_active, live_stitched_output_authorization_is_active(config));
  if (!pending_authorization_is_active) {
    pending_generation.reset();
    pending_authorization_id.reset();
  }
  if (expected_output_generation.empty()) {
    if (!expected_output_authorization_id.empty())
      return absl::InvalidArgumentError("A live output authorization requires a stitched-output generation");
    return pending_generation.has_value()
        ? absl::AbortedError("A live stitched-output authorization owns artifact publication")
        : absl::OkStatus();
  }
  if (expected_output_authorization_id.empty()) {
    return pending_generation.has_value()
        ? absl::AbortedError("A live stitched-output authorization owns artifact publication")
        : absl::OkStatus();
  }
  if (!pending_generation.has_value() || *pending_generation != expected_output_generation ||
      *pending_authorization_id != expected_output_authorization_id) {
    return absl::AbortedError("A newer live stitched-output authorization owns artifact publication");
  }
  return absl::OkStatus();
}

} // namespace

absl::Status validate_field_mask_publication_authority(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id,
    bool wait) {
  if (game_dir.empty() || expected_output_generation.empty())
    return absl::InvalidArgumentError("A game directory and stitched-output generation are required");
  const fs::path root(game_dir);
  auto config_lock = wait ? GameConfigTransactionLock::Acquire(root) : GameConfigTransactionLock::TryAcquire(root);
  if (!config_lock.ok())
    return config_lock.status();
  try {
    std::error_code error;
    if (!fs::is_regular_file(hm::game_storage::StateDirectory(root) / "config.yaml", error)) {
      if (error)
        return absl::InternalError("Unable to inspect game config: " + error.message());
      return absl::NotFoundError("Game config is missing");
    }
    const YAML::Node config = YAML::LoadFile((hm::game_storage::StateDirectory(root) / "config.yaml").string());
    return validate_live_output_publication_authority(
        config, expected_output_generation, expected_output_authorization_id);
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError(
        "Unable to validate field-mask publication authority: " + std::string(exception.what()));
  }
}

struct FieldMaskPublicationAuthorityMonitor::Impl {
  mutable std::mutex mutex;
  std::condition_variable wake;
  std::thread worker;
  bool stop{false};
  absl::Status status = absl::FailedPreconditionError("Publication authority monitor is idle");
};

FieldMaskPublicationAuthorityMonitor::FieldMaskPublicationAuthorityMonitor() : impl_(std::make_unique<Impl>()) {}

FieldMaskPublicationAuthorityMonitor::~FieldMaskPublicationAuthorityMonitor() {
  Stop();
}

absl::Status FieldMaskPublicationAuthorityMonitor::Watch(
    const std::string& game_dir,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id) {
  if (game_dir.empty() || expected_output_generation.empty())
    return absl::InvalidArgumentError("A game directory and stitched-output generation are required");
  Stop();
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = false;
    impl_->status = absl::UnavailableError("Waiting for field-mask publication authority");
  }
  try {
    impl_->worker = std::thread([this, game_dir, expected_output_generation, expected_output_authorization_id]() {
      try {
        while (true) {
          {
            std::unique_lock<std::mutex> lock(impl_->mutex);
            if (impl_->wake.wait_for(lock, std::chrono::seconds(1), [this] { return impl_->stop; }))
              return;
          }
          const absl::Status authority = validate_field_mask_publication_authority(
              game_dir, expected_output_generation, expected_output_authorization_id);
          std::lock_guard<std::mutex> lock(impl_->mutex);
          if (impl_->stop)
            return;
          if (authority.ok() || (!absl::IsAborted(authority) && !absl::IsUnavailable(authority))) {
            impl_->status = authority;
            return;
          }
        }
      } catch (const std::exception& exception) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->stop)
          impl_->status = absl::InternalError("Publication authority monitor failed: " + std::string(exception.what()));
      } catch (...) {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (!impl_->stop)
          impl_->status = absl::InternalError("Publication authority monitor failed with an unknown exception");
      }
    });
  } catch (const std::system_error& exception) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
    impl_->status =
        absl::InternalError("Unable to start publication authority monitor: " + std::string(exception.what()));
    return impl_->status;
  }
  return absl::OkStatus();
}

void FieldMaskPublicationAuthorityMonitor::Stop() {
  std::thread worker;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
    impl_->wake.notify_all();
    worker = std::move(impl_->worker);
  }
  if (worker.joinable())
    worker.join();
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->status = absl::FailedPreconditionError("Publication authority monitor is idle");
}

absl::Status FieldMaskPublicationAuthorityMonitor::status() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->status;
}

namespace {

bool scoreboard_polygon_is_disabled(const YAML::Node& polygon) {
  if (!polygon || !polygon.IsSequence() || polygon.size() != 4)
    return false;
  try {
    for (const YAML::Node& point : polygon) {
      if (!point.IsSequence() || point.size() != 2 || point[0].as<double>() != 0.0 || point[1].as<double>() != 0.0)
        return false;
    }
    return true;
  } catch (const YAML::Exception&) {
    return false;
  }
}

void remove_active_scoreboard_polygon(YAML::Node& config) {
  const YAML::Node polygon = config["rink"]["scoreboard"]["perspective_polygon"];
  if (config["pipeline"]["hmplaycropper"].IsMap())
    config["pipeline"]["hmplaycropper"].remove("scoreboard-perspective-polygon");
  if (!scoreboard_polygon_is_disabled(polygon)) {
    config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  }
}

bool forced_test_rink_profile_enabled() {
  const char* value = std::getenv("HM_TEST_RINK_FORCE_PROFILE");
  return value != nullptr && std::string(value) == "1";
}

RinkProfile make_forced_test_rink_profile(const cv::Mat& stitched_image) {
  // Lifecycle tests need deterministic rink publication from synthetic frames
  // without depending on the ONNX segmentation model's image content.
  const int x = stitched_image.cols > 4 ? stitched_image.cols / 8 : 0;
  const int y = stitched_image.rows > 4 ? stitched_image.rows / 5 : 0;
  const int width = std::max(1, stitched_image.cols - 2 * x);
  const int height = std::max(1, stitched_image.rows - 2 * y);
  const cv::Rect rink(x, y, width, height);
  cv::Mat mask = cv::Mat::zeros(stitched_image.rows, stitched_image.cols, CV_8U);
  cv::rectangle(mask, rink, cv::Scalar(255), cv::FILLED);

  RinkProfile profile;
  profile.masks.push_back(mask);
  profile.combined_mask = mask.clone();
  profile.centroid =
      cv::Point2d(rink.x + static_cast<double>(rink.width) / 2.0, rink.y + static_cast<double>(rink.height) / 2.0);
  profile.combined_bbox = cv::Rect2d(static_cast<double>(rink.x), static_cast<double>(rink.y), rink.width, rink.height);
  profile.scores.push_back(1.0f);
  return profile;
}

// Stages one PNG of a rink transaction. The image is encoded in memory and its
// bytes go through one descriptor, so a short write, a failed sync or a file of
// another size fails here, and nothing decodes the staged file to find out.
absl::Status stage_rink_png(const fs::path& path, const cv::Mat& image, std::string* png_hash = nullptr) {
  hm::ScopedStepTimer timer("calibration", "mask-encode", path.filename().string());
  std::vector<uchar> encoded;
  // cv::imwrite reported an encoder's failure as false; cv::imencode throws it.
  try {
    if (!cv::imencode(".png", image, encoded) || encoded.empty())
      return absl::InternalError("Unable to encode " + path.string());
  } catch (const std::exception& error) {
    return absl::InternalError("Unable to encode " + path.string() + ": " + error.what());
  }
  const int descriptor = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0666);
  if (descriptor < 0)
    return absl::InternalError("Unable to stage " + path.string() + ": " + std::strerror(errno));
  absl::Status status = absl::OkStatus();
  for (size_t offset = 0; status.ok() && offset < encoded.size();) {
    const ssize_t count = ::write(descriptor, encoded.data() + offset, encoded.size() - offset);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      status = absl::InternalError("Unable to write " + path.string() + ": " + std::strerror(errno));
    else
      offset += static_cast<size_t>(count);
  }
  struct stat written{};
  if (status.ok() && (::fsync(descriptor) != 0 || ::fstat(descriptor, &written) != 0))
    status = absl::InternalError("Unable to sync " + path.string() + ": " + std::strerror(errno));
  if (status.ok() && static_cast<uint64_t>(written.st_size) != encoded.size())
    status = absl::InternalError("Staged size differs from the encoded image: " + path.string());
  if (::close(descriptor) != 0 && status.ok())
    status = absl::InternalError("Unable to close " + path.string() + ": " + std::strerror(errno));
  if (status.ok() && png_hash) {
    HM_ASSIGN_OR_RETURN(
        *png_hash, assets::AssetManager::Sha256Bytes({reinterpret_cast<const char*>(encoded.data()), encoded.size()}));
  }
  return status;
}

} // namespace

absl::Status save_rink_profile_locked(
    const std::string& game_dir,
    const RinkProfile& profile,
    const std::string& hugin_generation,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id,
    const std::string& expected_invalidation_id,
    const std::optional<double>& expected_persisted_rotation,
    const cv::Mat* stitched_image = nullptr,
    const RinkMaskFrameProvenance& frame = {},
    const std::function<bool()>& is_cancelled = {},
    bool manually_reviewed = false,
    const cv::Mat& brush_edits = {},
    std::string* published_mask_fingerprint = nullptr) {
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Rink-mask calibration cancelled before publication");
  if (game_dir.empty() || profile.masks.empty()) {
    return absl::InvalidArgumentError("A game directory and at least one rink mask are required");
  }
  if (!std::isfinite(profile.centroid.x) || !std::isfinite(profile.centroid.y) ||
      !std::isfinite(profile.combined_bbox.x) || !std::isfinite(profile.combined_bbox.y) ||
      !std::isfinite(profile.combined_bbox.width) || !std::isfinite(profile.combined_bbox.height) ||
      profile.combined_bbox.width <= 0.0 || profile.combined_bbox.height <= 0.0 ||
      !std::all_of(profile.scores.begin(), profile.scores.end(), [](float score) {
        return std::isfinite(score) && score >= 0.0f && score <= 1.0f;
      })) {
    return absl::InvalidArgumentError("Rink profile geometry and scores must be finite and valid");
  }
  const cv::Size expected_size = profile.masks.front().size();
  const size_t non_mask_artifact_count = 1 + (stitched_image != nullptr) + !brush_edits.empty();
  if (profile.masks.size() > kMaximumRinkTransactionArtifacts - non_mask_artifact_count)
    return absl::ResourceExhaustedError("Rink profile contains too many transaction artifacts");
  for (const cv::Mat& mask : profile.masks) {
    if (mask.empty() || mask.type() != CV_8U || mask.size() != expected_size)
      return absl::InvalidArgumentError("Rink masks must be equally sized, non-empty CV_8U images");
  }
  if (cv::countNonZero(profile.masks.front()) == 0)
    return absl::InvalidArgumentError("The playback rink mask contains no ice");
  if (!brush_edits.empty() && (brush_edits.type() != CV_8UC1 || brush_edits.size() != expected_size))
    return absl::InvalidArgumentError("Rink mask paint must match the playback mask");
  if (stitched_image != nullptr && stitched_image->empty())
    return absl::InvalidArgumentError("A non-empty stitched calibration image is required");
  if (!expected_output_generation.empty()) {
    HM_RETURN_IF_ERROR(validate_stitched_output_generation_dimensions(
        expected_output_generation,
        static_cast<size_t>(expected_size.width),
        static_cast<size_t>(expected_size.height)));
    if (stitched_image != nullptr) {
      HM_RETURN_IF_ERROR(validate_stitched_output_generation_dimensions(
          expected_output_generation,
          static_cast<size_t>(stitched_image->cols),
          static_cast<size_t>(stitched_image->rows)));
    }
  }
  const fs::path root(game_dir);
  std::error_code error;
  auto config_transaction = GameConfigTransactionLock::Acquire(root);
  if (!config_transaction.ok())
    return config_transaction.status();

  std::vector<fs::path> old_files;
  auto old_entries = directory_entries(hm::game_storage::StateDirectory(root), "old rink masks");
  if (!old_entries.ok())
    return old_entries.status();
  for (const auto& entry : *old_entries) {
    const std::string name = entry.path().filename().string();
    if (is_rink_artifact_name(name) && (name != "s.png" || stitched_image != nullptr))
      old_files.push_back(entry.path());
  }
  auto opened_root = PinnedDirectory::Open(hm::game_storage::StateDirectory(root), "rink profile root");
  if (!opened_root.ok())
    return opened_root.status();
  std::vector<std::string> old_names;
  old_names.reserve(old_files.size());
  for (const fs::path& old : old_files)
    old_names.push_back(old.filename().string());
  auto pinned_old_files = pin_rink_rollback_artifacts(*opened_root, old_names);
  if (!pinned_old_files.ok())
    return pinned_old_files.status();
  std::set<std::string> bounded_published_names;
  for (const fs::path& old : old_files)
    bounded_published_names.insert(old.filename().string());
  for (size_t index = 0; index < profile.masks.size(); ++index)
    bounded_published_names.insert("rink_mask_" + std::to_string(index) + ".png");
  if (stitched_image != nullptr)
    bounded_published_names.insert("s.png");
  if (!brush_edits.empty())
    bounded_published_names.insert(kRinkMaskPaintArtifact);
  bounded_published_names.insert("config.yaml");
  if (bounded_published_names.size() > kMaximumRinkTransactionArtifacts)
    return absl::ResourceExhaustedError("Rink profile transaction contains too many artifacts");

  auto pending_status =
      mark_transaction_recovery_pending(hm::game_storage::StateDirectory(root), TransactionJournalKind::kRink);
  if (!pending_status.ok())
    return pending_status;
  std::string pattern = (hm::game_storage::StateDirectory(root) / "hstream-rink-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  char* created = ::mkdtemp(writable.data());
  if (created == nullptr)
    return absl::InternalError("Unable to create rink profile staging directory");
  const fs::path staging(created);
  struct Cleanup {
    fs::path path;
    bool owned{false};
    bool prepared{false};
    ~Cleanup() {
      if (prepared)
        return;
      if (owned) {
        (void)remove_owned_directory(path, kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
      } else {
        std::error_code ignored;
        fs::remove(path, ignored);
      }
    }
  } cleanup{staging};
  if (::chmod(staging.c_str(), 0700) != 0)
    return absl::InternalError("Unable to protect rink staging directory");
  HM_RETURN_IF_ERROR(write_owned_directory_marker(staging, kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents));
  cleanup.owned = true;

  std::string png_hash, fingerprint;
  for (size_t index = 0; index < profile.masks.size(); ++index)
    HM_RETURN_IF_ERROR(stage_rink_png(
        staging / ("rink_mask_" + std::to_string(index) + ".png"),
        profile.masks[index],
        published_mask_fingerprint && index == 0 ? &png_hash : nullptr));
  if (stitched_image != nullptr)
    HM_RETURN_IF_ERROR(stage_rink_png(staging / "s.png", *stitched_image));
  if (!brush_edits.empty())
    HM_RETURN_IF_ERROR(stage_rink_png(staging / kRinkMaskPaintArtifact, brush_edits));

  const fs::path config_path = hm::game_storage::StateDirectory(root) / "config.yaml";
  YAML::Node config(YAML::NodeType::Map);
  try {
    if (fs::is_regular_file(config_path))
      config = YAML::LoadFile(config_path.string());
    HM_RETURN_IF_ERROR(validate_stitching_generation_owner(config, expected_invalidation_id));
    HM_RETURN_IF_ERROR(validate_live_output_publication_authority(
        config, expected_output_generation, expected_output_authorization_id));
    std::string current_output_generation;
    if (!expected_output_generation.empty()) {
      HM_RETURN_IF_ERROR(validate_output_generation_hugin(expected_output_generation, hugin_generation));
      if (!expected_persisted_rotation.has_value()) {
        return absl::InvalidArgumentError(
            "Expected stitched-output generation requires a persisted-rotation publication guard");
      }
      double current_persisted_rotation = 0.0;
      HM_ASSIGN_OR_RETURN(current_persisted_rotation, configured_post_stitch_rotation(config));
      if (current_persisted_rotation != *expected_persisted_rotation) {
        return absl::AbortedError("Cannot publish a rink profile after the persisted stitched-output rotation changed");
      }
      auto expected_size = stitched_output_size_from_generation(expected_output_generation);
      if (!expected_size.ok())
        return expected_size.status();
      if (!expected_size->has_value()) {
        return absl::InvalidArgumentError("Authoritative stitched-output generation must include output dimensions");
      }
      CanvasSize current_size;
      HM_ASSIGN_OR_RETURN(current_size, get_mapping_canvas_size(root));
      if (current_size.width != (*expected_size)->width || current_size.height != (*expected_size)->height) {
        return absl::AbortedError("Cannot publish a rink profile after the stitched-output canvas size changed");
      }
      std::string compatible_legacy_generation;
      HM_ASSIGN_OR_RETURN(
          compatible_legacy_generation, stitched_output_generation_without_dimensions(expected_output_generation));
      const YAML::Node saved_generation = config["rink"]["stitched_output_generation"];
      const bool has_pending_generation = config["rink"]["stitched_output_pending_generation"] &&
          config["rink"]["stitched_output_pending_generation"].IsDefined();
      if (saved_generation && saved_generation.IsDefined()) {
        if (!saved_generation.IsScalar())
          return absl::InvalidArgumentError("Persisted stitched-output generation must be a scalar");
        const bool generation_matches = saved_generation.as<std::string>() == expected_output_generation;
        const bool compatible_legacy_matches = saved_generation.as<std::string>() == compatible_legacy_generation;
        if (!generation_matches && !compatible_legacy_matches && !has_pending_generation &&
            !stitching_calibration_is_pending(config)) {
          return absl::AbortedError(
              "Cannot replace a completed stitched-output generation outside a pending calibration epoch");
        }
        if (!generation_matches && !compatible_legacy_matches)
          remove_active_scoreboard_polygon(config);
      }
      if (!saved_generation || !saved_generation.IsDefined())
        remove_active_scoreboard_polygon(config);
      // Runtime rotation may be an in-memory CLI/property override and is
      // therefore authoritative even when it intentionally differs from the
      // persisted YAML rotation guarded above.
      current_output_generation = expected_output_generation;
    } else {
      auto configured_generation = configured_output_generation(config, hugin_generation);
      if (!configured_generation.ok())
        return configured_generation.status();
      current_output_generation = *configured_generation;
    }
    HM_RETURN_IF_ERROR(ValidateCalibrationCameraFingerprint(config, frame.expected_camera_fingerprint));
    std::string current_mask_time;
    HM_ASSIGN_OR_RETURN(current_mask_time, read_rink_mask_frame_time(config));
    if (current_mask_time != frame.selection)
      return absl::AbortedError("Rink mask frame time changed before publication");
    if (frame.selection != "auto" && !frame.recording_time_ns.has_value())
      return absl::FailedPreconditionError("A timed rink mask requires its sampled recording position");
    if (frame.selection != "auto") {
      for (const auto& source : frame.sources)
        if (source.video.empty() || !std::isfinite(source.seconds) || source.seconds < 0)
          return absl::FailedPreconditionError("A timed rink mask requires both sampled camera identities");
    }
    YAML::Node provenance(YAML::NodeType::Map);
    provenance["selection"] = frame.selection;
    if (manually_reviewed)
      provenance["manually_reviewed"] = true;
    if (!brush_edits.empty())
      provenance["painted_strokes"] = true;
    if (frame.recording_time_ns)
      provenance["recording_time_ns"] = *frame.recording_time_ns;
    for (const auto& source : frame.sources) {
      if (source.video.empty())
        continue;
      YAML::Node camera;
      camera["video"] = source.video.string();
      camera["seconds"] = source.seconds;
      provenance["sources"].push_back(camera);
    }
    if (!frame.input_id.empty()) {
      // The large immutable payload is outside this journal. Validate its
      // binding before atomically adopting the small reference with the mask.
      hm::ScopedStepTimer input_timer("calibration", "mask-input-check");
      RinkMaskInputLimits limits;
      HM_ASSIGN_OR_RETURN(limits, ReadRinkMaskInputLimits(config));
      RinkMaskInput input;
      HM_ASSIGN_OR_RETURN(input, InspectRinkMaskInput(root, frame.input_id, limits, is_cancelled));
      const auto& retained = input.description;
      StitchArtifactContentIdentity identity;
      HM_ASSIGN_OR_RETURN(identity, stitch_artifact_content_identity_locked(hm::game_storage::StateDirectory(root)));
      if (retained.hugin_generation != hugin_generation || identity.generation_id != hugin_generation ||
          retained.hugin_fingerprint != identity.fingerprint ||
          retained.width != static_cast<uint32_t>(expected_size.width) ||
          retained.height != static_cast<uint32_t>(expected_size.height) ||
          retained.frame.selection != frame.selection || retained.frame.recording_time_ns != frame.recording_time_ns)
        return absl::AbortedError("Retained rink-mask input belongs to another calibration or sampled frame");
      for (size_t i = 0; i < 2; ++i)
        if (retained.frame.sources[i].seconds != frame.sources[i].seconds)
          return absl::AbortedError("Retained rink-mask input camera positions do not match publication");
      provenance["input_id"] = frame.input_id;
    }
    if (published_mask_fingerprint)
      HM_ASSIGN_OR_RETURN(fingerprint, field_mask_fingerprint(png_hash, provenance));
    config["rink"]["mask_frame"] = provenance;
    config["rink"]["ice_contours_mask_count"] = profile.masks.size();
    config["rink"]["ice_contours_mask_centroid"] = std::vector<double>{profile.centroid.x, profile.centroid.y};
    config["rink"]["ice_contours_combined_bbox"] = std::vector<double>{
        profile.combined_bbox.x,
        profile.combined_bbox.y,
        profile.combined_bbox.x + profile.combined_bbox.width,
        profile.combined_bbox.y + profile.combined_bbox.height};
    config["rink"]["stitched_output_generation"] = current_output_generation;
    if (expected_output_generation.empty()) {
      config["rink"].remove("stitched_output_persisted_rotation_degrees");
      config["rink"].remove("stitched_output_pending_generation");
      config["rink"].remove("stitched_output_pending_authorization_id");
      config["rink"].remove("stitched_output_pending_owner_process");
      config["rink"].remove("stitched_output_pending_previous_generation");
      config["rink"].remove("stitched_output_pending_previous_authorization_id");
      config["rink"].remove("stitched_output_pending_previous_owner_process");
      config["rink"].remove("stitched_output_pending_completed_scoreboard_polygon");
    } else {
      config["rink"]["stitched_output_persisted_rotation_degrees"] = *expected_persisted_rotation;
      bool pending_authorization_is_active = false;
      HM_ASSIGN_OR_RETURN(pending_authorization_is_active, live_stitched_output_authorization_is_active(config));
      if (!expected_output_authorization_id.empty() || !pending_authorization_is_active) {
        config["rink"].remove("stitched_output_pending_generation");
        config["rink"].remove("stitched_output_pending_authorization_id");
        config["rink"].remove("stitched_output_pending_owner_process");
        config["rink"].remove("stitched_output_pending_previous_generation");
        config["rink"].remove("stitched_output_pending_previous_authorization_id");
        config["rink"].remove("stitched_output_pending_previous_owner_process");
        config["rink"].remove("stitched_output_pending_completed_scoreboard_polygon");
      }
    }
    if (!expected_invalidation_id.empty()) {
      YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
      calibration["status"] = "complete";
      calibration["rink_mask_status"] = "complete";
      calibration["invalidation_id"] = expected_invalidation_id;
      calibration.remove("stale_from");
      calibration.remove("artifacts_invalidated");
    }
  } catch (const YAML::Exception& exception) {
    return absl::InvalidArgumentError("Unable to update rink profile YAML: " + std::string(exception.what()));
  }
  {
    std::ofstream output(staging / "config.yaml", std::ios::out | std::ios::trunc);
    if (!output)
      return absl::InternalError("Unable to stage rink profile config");
    output << config << '\n';
    output.flush();
    if (!output)
      return absl::InternalError("Unable to flush rink profile config");
  }
  if (::chmod((staging / "config.yaml").c_str(), 0600) != 0)
    return absl::InternalError("Unable to protect staged rink profile config: " + std::string(std::strerror(errno)));
  auto sync_status = fsync_path(staging / "config.yaml");
  if (!sync_status.ok())
    return sync_status;

  const fs::path previous = staging / "previous";
  fs::create_directory(previous, error);
  if (error)
    return absl::InternalError("Unable to create rink rollback directory: " + error.message());
  std::vector<fs::path> new_files;
  for (size_t index = 0; index < profile.masks.size(); ++index)
    new_files.push_back(staging / ("rink_mask_" + std::to_string(index) + ".png"));
  if (stitched_image != nullptr)
    new_files.push_back(staging / "s.png");
  if (!brush_edits.empty())
    new_files.push_back(staging / kRinkMaskPaintArtifact);
  new_files.push_back(staging / "config.yaml");
  std::set<std::string> published_names;
  for (const fs::path& old : old_files)
    published_names.insert(old.filename().string());
  for (const fs::path& source : new_files)
    published_names.insert(source.filename().string());
  for (const PinnedRinkRollbackArtifact& old : *pinned_old_files) {
    auto preserve = link_clone_or_copy_rink_rollback_file(old, previous / old.name());
    if (!preserve.ok())
      return preserve;
    sync_status = fsync_path(previous / old.name());
    if (!sync_status.ok())
      return sync_status;
  }
  std::ostringstream manifest;
  for (const std::string& name : published_names)
    manifest << name << '\n';
  sync_status = write_transaction_file(staging / "new-files", manifest.str());
  if (!sync_status.ok())
    return sync_status;
  sync_status = fsync_path(previous, true);
  if (!sync_status.ok())
    return sync_status;
  sync_status = fsync_path(staging, true);
  if (!sync_status.ok())
    return sync_status;
  // Stop may arrive during the payload hash or staging. Once PREPARED is
  // durable, finish the existing commit/recovery protocol without interruption.
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Rink-mask calibration cancelled before durable publication");
  sync_status = publish_transaction_state(staging, "PREPARED\n");
  if (!sync_status.ok())
    return sync_status;
  // Persist the PREPARED transaction directory entry before deleting or
  // replacing any flat config/mask artifacts in the game directory.
  sync_status = fsync_path(hm::game_storage::StateDirectory(root), true);
  if (!sync_status.ok())
    return sync_status;
  cleanup.prepared = true;
  if (const char* interrupt = std::getenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC");
      interrupt != nullptr && std::string(interrupt) == "1") {
    return absl::InternalError("Injected rink interruption after durable preparation");
  }

  auto rollback_error = [&](const std::string& message) {
    const auto rollback_status = recover_rink_transactions_locked(hm::game_storage::StateDirectory(root));
    if (!rollback_status.ok())
      return absl::InternalError(message + "; rollback also failed: " + std::string(rollback_status.message()));
    return absl::InternalError(message);
  };
  for (const std::string& name : published_names) {
    fs::remove(hm::game_storage::StateDirectory(root) / name, error);
    if (error)
      return rollback_error("Unable to remove old rink artifact: " + error.message());
  }
  for (const fs::path& source : new_files) {
    const fs::path destination = hm::game_storage::StateDirectory(root) / source.filename();
    fs::rename(source, destination, error);
    if (error)
      return rollback_error("Unable to publish rink artifact: " + error.message());
    sync_status = fsync_path(destination);
    if (!sync_status.ok())
      return rollback_error(std::string(sync_status.message()));
  }
  sync_status = fsync_path(hm::game_storage::StateDirectory(root), true);
  if (!sync_status.ok())
    return rollback_error(std::string(sync_status.message()));
  sync_status = write_transaction_file(staging / "state.committed", "COMMITTED\n");
  if (!sync_status.ok())
    return rollback_error(std::string(sync_status.message()));
  fs::rename(staging / "state.committed", staging / "state", error);
  if (error)
    return rollback_error("Unable to commit rink transaction: " + error.message());
  sync_status = fsync_path(staging, true);
  if (!sync_status.ok())
    return sync_status;
  sync_status = remove_owned_directory(staging, kOwnedDirectoryMarkerName, kOwnedDirectoryMarkerContents);
  if (!sync_status.ok())
    return sync_status;
  sync_status = fsync_path(hm::game_storage::StateDirectory(root), true);
  if (!sync_status.ok())
    return sync_status;
  sync_status = complete_transaction_recovery(hm::game_storage::StateDirectory(root), TransactionJournalKind::kRink);
  if (!sync_status.ok())
    return sync_status;
  const absl::Status prune = PruneRinkMaskInputs(root, frame.input_id);
  if (!prune.ok())
    std::cerr << "Retained rink-mask input cleanup deferred: " << prune << '\n';
  HM_RETURN_IF_ERROR(hm::game_storage::RefreshManifest(root, "rink-profile"));
  if (published_mask_fingerprint)
    *published_mask_fingerprint = std::move(fingerprint);
  return absl::OkStatus();
}

absl::Status save_rink_profile(
    const std::string& game_dir,
    const RinkProfile& profile,
    const std::string& expected_invalidation_id) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  const fs::path root(game_dir);
  std::error_code error;
  fs::create_directories(root, error);
  if (error)
    return absl::InternalError("Unable to create rink profile directory: " + error.message());
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  return save_rink_profile_locked(game_dir, profile, *hugin_generation, {}, {}, expected_invalidation_id, std::nullopt);
}

absl::Status save_rink_profile_with_stitched_image(
    const std::string& game_dir,
    const RinkProfile& profile,
    const cv::Mat& stitched_image,
    const std::string& expected_invalidation_id,
    const std::string& expected_output_generation,
    const std::string& expected_output_authorization_id) {
  if (game_dir.empty())
    return absl::InvalidArgumentError("A game directory is required");
  const fs::path root(game_dir);
  std::error_code error;
  fs::create_directories(root, error);
  if (error)
    return absl::InternalError("Unable to create rink profile directory: " + error.message());
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  std::optional<double> expected_persisted_rotation;
  if (!expected_output_generation.empty()) {
    auto config_transaction = GameConfigTransactionLock::Acquire(root);
    if (!config_transaction.ok())
      return config_transaction.status();
    auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
    if (!config.ok())
      return config.status();
    HM_RETURN_IF_ERROR(validate_stitching_generation_owner(*config, expected_invalidation_id));
    HM_ASSIGN_OR_RETURN(expected_persisted_rotation, configured_post_stitch_rotation(*config));
  }
  if (const char* delay = std::getenv("HM_TEST_RINK_PRE_PUBLICATION_DELAY_MS")) {
    const long delay_ms = std::strtol(delay, nullptr, 10);
    if (delay_ms > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(delay_ms));
  }
  return save_rink_profile_locked(
      game_dir,
      profile,
      *hugin_generation,
      expected_output_generation,
      expected_output_authorization_id,
      expected_invalidation_id,
      expected_persisted_rotation,
      &stitched_image);
}

namespace {

struct RemoveInputDirectory {
  fs::path path; // Empty when no scratch was made.
  fs::path game;
  ~RemoveInputDirectory() {
    if (path.empty())
      return;
    std::error_code ignored;
    fs::remove_all(path, ignored);
    // Nested publication may have inventoried this scratch directory before
    // returning to its owner. Remove that entry when the operation finishes.
    refresh_manifest_after_cleanup(game);
  }
};

absl::StatusOr<fs::path> create_mask_scratch(const fs::path& root) {
  std::string pattern = (hm::game_storage::StateDirectory(root) / "hstream-field-mask-input-XXXXXX").string();
  std::vector<char> writable(pattern.begin(), pattern.end());
  writable.push_back('\0');
  char* created = ::mkdtemp(writable.data());
  if (created == nullptr)
    return absl::InternalError("Unable to create private rink input directory");
  const fs::path input_dir(created);
  return input_dir; // mkdtemp creates this directory with mode 0700.
}

void refresh_rink_mask_geometry(RinkProfile& profile) {
  profile.combined_mask = profile.masks.front().clone();
  for (size_t i = 1; i < profile.masks.size(); ++i)
    cv::bitwise_or(profile.combined_mask, profile.masks[i], profile.combined_mask);
  profile.combined_bbox = cv::boundingRect(profile.combined_mask);
  profile.centroid = rink_contour_centroid(profile.masks);
}

absl::Status paint_detected_rink_mask(
    const fs::path& staging,
    const cv::Mat& stitched,
    RinkProfile& profile,
    const std::function<bool()>& cancelled,
    cv::Mat& brush_edits,
    bool allow_empty = false) {
  // This is the one still already read for segmentation. All video frames remain on their existing GPU path.
  const double scale = std::min({1., 1600. / stitched.cols, 900. / stitched.rows});
  const cv::Size size(std::max(1, cvRound(stitched.cols * scale)), std::max(1, cvRound(stitched.rows * scale)));
  cv::Mat preview;
  cv::resize(stitched, preview, size, 0, 0, cv::INTER_AREA);
  if (!cv::imwrite((staging / "paint-source.png").string(), preview))
    return absl::InternalError("Cannot write the ice mask source preview");
  // Playback reads rink_mask_0.png. Secondary detections contribute only to the combined geometry.
  const cv::Mat ice = SampleIceBrushPreview(profile.masks.front(), size);
  cv::Mat tinted;
  cv::addWeighted(preview, .65, cv::Mat(size, preview.type(), cv::Scalar(80, 220, 60)), .35, 0., tinted);
  tinted.copyTo(preview, ice);
  if (!cv::imwrite((staging / "paint-preview.png").string(), preview))
    return absl::InternalError("Cannot write the ice mask painting preview");
  hm::WriteRuntimeConsole(
      ("HSTREAM_RINK_MASK_PAINT status=ready directory-hex=" + hex_encode(staging.string())).c_str());
  for (;;) {
    if (cancelled && cancelled())
      return absl::CancelledError("Ice mask painting cancelled");
    auto response = read_selection_response_file(staging / ".rink-mask-paint-response", 192 * 1024);
    if (absl::IsNotFound(response.status())) {
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      continue;
    }
    if (!response.ok())
      return response.status();
    if (*response == "keep\n")
      return absl::OkStatus();
    // Preview-pixel strokes are applied in order. A negative diameter erases ice.
    std::istringstream input(*response);
    std::string line;
    size_t points = 0;
    cv::Mat edited = profile.masks.front().clone();
    if (brush_edits.empty())
      brush_edits = cv::Mat::zeros(edited.size(), CV_8U);
    cv::Mat erased; // Other detection layers receive only erasures.
    while (std::getline(input, line)) {
      std::istringstream stroke(line);
      int diameter;
      if (!(stroke >> diameter) || diameter == 0 || diameter < -128 || diameter > 128)
        return absl::InvalidArgumentError("Invalid ice brush diameter");
      const bool erase = diameter < 0;
      if (erase && profile.masks.size() > 1 && erased.empty())
        erased = cv::Mat::zeros(edited.size(), CV_8U);
      cv::Point previous;
      bool first = true;
      for (stroke >> std::ws; !stroke.eof(); stroke >> std::ws) {
        int x, y;
        if (!(stroke >> x >> y) || x < 0 || x >= size.width || y < 0 || y >= size.height || ++points > 12000)
          return absl::InvalidArgumentError("Invalid ice brush position or too many points");
        const cv::Point point(x, y);
        DrawIceBrushSegment(
            edited,
            erase && !erased.empty() ? &erased : nullptr,
            size,
            first ? point : previous,
            point,
            std::abs(diameter),
            erase ? 0 : 255);
        DrawIceBrushSegment(
            brush_edits, nullptr, size, first ? point : previous, point, std::abs(diameter), erase ? 1 : 2);
        previous = point;
        first = false;
      }
      if (first)
        return absl::InvalidArgumentError("Empty ice brush stroke");
    }
    if (points == 0)
      return absl::InvalidArgumentError("No ice brush strokes supplied");
    // The pre-crop review records brush edits and can explicitly omit ice.
    // A playback mask still needs at least one ice pixel.
    if (!allow_empty && cv::countNonZero(edited) == 0)
      return absl::InvalidArgumentError("The edited rink mask contains no ice");
    bool changed = cv::norm(edited, profile.masks.front(), cv::NORM_INF) != 0;
    profile.masks.front() = std::move(edited);
    if (!erased.empty()) {
      for (size_t i = 1; i < profile.masks.size(); ++i) {
        auto& mask = profile.masks[i];
        changed = changed || cv::norm(mask, cv::NORM_INF, erased) != 0;
        mask.setTo(0, erased);
      }
    }
    if (!changed)
      return absl::OkStatus();
    refresh_rink_mask_geometry(profile);
    return absl::OkStatus();
  }
}

// Convert output pixel centers into the still's uncropped projection. Saved
// masks and polygons are in the decoded remap union, after any live rotation.
cv::Matx23d crop_preview_from_output(
    const MappingCanvasPlacement& output,
    cv::Size canvas,
    cv::Size preview,
    double rotation) {
  const double sx = double(preview.width) / canvas.width;
  const double sy = double(preview.height) / canvas.height;
  const cv::Matx33d to_preview(sx, 0, (output.left + .5) * sx - .5, 0, sy, (output.top + .5) * sy - .5, 0, 0, 1);
  const cv::Point2f center((output.width - 1) * .5, (output.height - 1) * .5);
  const auto back = cv::getRotationMatrix2D(center, -rotation, 1.0);
  const cv::Matx33d to_unrotated(
      back.at<double>(0, 0),
      back.at<double>(0, 1),
      back.at<double>(0, 2),
      back.at<double>(1, 0),
      back.at<double>(1, 1),
      back.at<double>(1, 2),
      0,
      0,
      1);
  const auto transform = to_preview * to_unrotated;
  return transform.get_minor<2, 3>(0, 0);
}

cv::Mat read_panorama_crop_mask(
    const fs::path& path,
    const std::optional<CanvasSize>& size,
    int mode = cv::IMREAD_GRAYSCALE) {
  const auto maximum = size ? maximum_stitch_artifact_bytes("rink_mask_0.png")
                            : maximum_stitch_artifact_bytes(kPanoramaCropMaskArtifact);
  auto source = read_field_mask_png(path.string(), size, maximum);
  if (!source.ok() || (!size && std::max(source->canvas_size.width, source->canvas_size.height) > 1600))
    return {};
  return cv::imdecode(cv::Mat(1, source->encoded.size(), CV_8UC1, source->encoded.data()), mode);
}

PanoramaCropContent read_panorama_crop_review(const fs::path& state) {
  PanoramaCropContent reviewed;
  const auto encoded = read_panorama_crop_mask(state / kPanoramaCropMaskArtifact, {}, cv::IMREAD_UNCHANGED);
  if (encoded.type() == CV_8UC1) {
    reviewed.ice = encoded;
  } else if (encoded.type() == CV_8UC3) {
    cv::extractChannel(encoded, reviewed.ice, 0);
    cv::extractChannel(encoded, reviewed.brush_edits, 1);
  }
  return reviewed;
}

cv::Mat panorama_crop_brush_output(const fs::path& root, cv::Size size, double rotation) {
  const auto state = hm::game_storage::StateDirectory(root);
  const auto review = read_panorama_crop_review(state);
  if (review.brush_edits.empty())
    return {};
  const auto pto = HuginProject::ReadProject(state / "autooptimiser_out.pto");
  if (!pto.ok())
    return {};
  const auto canvas = HuginProject::ParseCanvasSize(*pto);
  const auto placement = read_mapping_canvas_placement_locked(root);
  if (!canvas.ok() || canvas->first > 65536 || canvas->second > 65536 || !placement.ok() ||
      placement->width != size_t(size.width) || placement->height != size_t(size.height))
    return {};
  const auto to_preview = crop_preview_from_output(
      *placement, cv::Size(canvas->first, canvas->second), review.brush_edits.size(), rotation);
  cv::Mat output;
  cv::warpAffine(review.brush_edits, output, to_preview, size, cv::INTER_NEAREST | cv::WARP_INVERSE_MAP);
  return output;
}

void apply_panorama_crop_brush(const cv::Mat& brush_edits, RinkProfile& profile) {
  if (brush_edits.empty())
    return;
  const cv::Mat erased = brush_edits == 1;
  for (auto& mask : profile.masks)
    mask.setTo(0, erased);
  profile.masks.front().setTo(255, brush_edits == 2);
  refresh_rink_mask_geometry(profile);
}

// A reduced preview samples mask interiors. Project contour vertices as
// well so a thin brush mark or an isolated painted pixel still sets bounds.
void project_reviewed_mask(const cv::Mat& saved, const cv::Matx23d& transform, cv::Size preview, cv::Mat& projected) {
  cv::warpAffine(saved, projected, transform, preview, cv::INTER_NEAREST);
  std::vector<std::vector<cv::Point>> contours;
  cv::findContours(saved, contours, cv::RETR_EXTERNAL, cv::CHAIN_APPROX_SIMPLE);
  const cv::Rect bounds(cv::Point(), preview);
  for (const auto& contour : contours) {
    for (const auto& point : contour) {
      const auto mapped = transform * cv::Vec3d(point.x, point.y, 1);
      const cv::Point target(cvRound(mapped[0]), cvRound(mapped[1]));
      if (bounds.contains(target))
        projected.at<uint8_t>(target) = 255;
    }
  }
}

PanoramaCropEvidence read_panorama_crop_evidence_locked(
    const fs::path& root,
    const std::string& project,
    cv::Size preview) {
  PanoramaCropEvidence evidence;
  const auto state = hm::game_storage::StateDirectory(root);
  const auto source = HuginProject::ReadProject(state / "autooptimiser_out.pto");
  if (!source.ok())
    return evidence;
  // The PTO identity ignores crop and scale, but includes projection, FOV,
  // cameras, lens coefficients and pose. Never project edits into a new view.
  const auto geometry = projection_crop_geometry(project, {});
  const auto original_geometry = projection_crop_geometry(*source, {});
  if (geometry.empty() || original_geometry.empty())
    return evidence;
  if (geometry != original_geometry) {
    // Reapplying the same rotation can round camera poses differently in the
    // PTO. Compare the projection fields and use Hugin's pose tolerance.
    const auto panorama_line = [](const std::string& value) {
      const auto start = value.find("\np ");
      return value.substr(start + 1, value.find('\n', start + 1) - start - 1);
    };
    if (panorama_line(geometry) != panorama_line(original_geometry) ||
        !HuginProject::ValidateReframeAlignment(*source, project, {}, {}).ok())
      return evidence;
  }
  const auto canvas = HuginProject::ParseCanvasSize(*source);
  const auto config_bytes =
      read_bounded_regular_file_no_follow(state / "config.yaml", 16 * 1024 * 1024, "stored panorama crop settings");
  if (!canvas.ok() || canvas->first > 65536 || canvas->second > 65536 || !config_bytes.ok())
    return evidence;
  const auto config = YAML::Load(*config_bytes);
  if (!config.IsMap())
    return evidence;

  const YAML::Node rink = config["rink"];
  const auto output = read_mapping_canvas_placement_locked(root);
  const auto generation = stitch_artifact_snapshot_generation_id_locked(root);
  if (rink && rink.IsMap() && output.ok() && generation.ok()) {
    double rotation = 0;
    const auto saved_id = rink["stitched_output_generation"].as<std::string>("");
    if (validate_output_generation_hugin(saved_id, *generation, &rotation).ok() &&
        (saved_id == *stitched_output_generation_id(*generation, rotation, output->width, output->height) ||
         saved_id == *stitched_output_generation_id(*generation, rotation))) {
      const auto transform =
          crop_preview_from_output(*output, cv::Size(canvas->first, canvas->second), preview, rotation);
      const auto selected = ScoreboardSelector::ReadConfiguredSelection(config);
      if (selected && !ScoreboardSelector::IsDisabled(*selected) &&
          ScoreboardSelector::ValidateAndOrder(*selected, output->width, output->height).ok()) {
        std::vector<cv::Point2f> points;
        for (const auto& point : *selected) {
          const auto mapped = transform * cv::Vec3d(point.x, point.y, 1);
          points.emplace_back(mapped[0], mapped[1]);
        }
        evidence.scoreboard = cv::boundingRect(points);
      }
      const auto mask_frame = rink["mask_frame"];
      if (mask_frame && mask_frame.IsMap() && mask_frame["manually_reviewed"].as<bool>(false)) {
        const CanvasSize size{output->width, output->height};
        auto saved = read_panorama_crop_mask(state / "rink_mask_0.png", size);
        if (!saved.empty()) {
          const auto count =
              std::min(rink["ice_contours_mask_count"].as<size_t>(1), kMaximumRinkTransactionArtifacts - 2);
          for (size_t i = 1; i < count; ++i) {
            const auto secondary = read_panorama_crop_mask(state / ("rink_mask_" + std::to_string(i) + ".png"), size);
            if (!secondary.empty())
              cv::bitwise_or(saved, secondary, saved);
          }
          project_reviewed_mask(saved, transform, preview, evidence.ice);
          const cv::Mat coverage(saved.size(), CV_8U, cv::Scalar(255));
          cv::warpAffine(coverage, evidence.coverage, transform, preview, cv::INTER_NEAREST);
          if (mask_frame["painted_strokes"].as<bool>(false)) {
            const auto strokes = read_panorama_crop_mask(state / kRinkMaskPaintArtifact, size);
            if (!strokes.empty()) {
              evidence.playback_brush_edits = cv::Mat::zeros(preview, CV_8UC1);
              for (const int value : {1, 2}) {
                cv::Mat projected;
                project_reviewed_mask(strokes == value, transform, preview, projected);
                evidence.playback_brush_edits.setTo(value, projected);
              }
            }
          }
        }
      }
    }
  }
  if (generation.ok()) {
    const auto saved = read_panorama_crop_review(state);
    if (evidence.ice.empty() && !saved.ice.empty()) {
      cv::resize(saved.ice, evidence.ice, preview, 0, 0, cv::INTER_NEAREST);
      evidence.coverage = cv::Mat(preview, CV_8U, cv::Scalar(255));
    }
    if (!saved.brush_edits.empty())
      cv::resize(saved.brush_edits, evidence.brush_edits, preview, 0, 0, cv::INTER_NEAREST);
  }
  return evidence;
}

absl::StatusOr<PanoramaCropContent> analyze_calibration_panorama_crop(
    const fs::path& root,
    const fs::path& staging,
    const cv::Mat& still,
    const std::function<bool()>& cancelled) {
  std::string project;
  HM_ASSIGN_OR_RETURN(project, HuginProject::ReadProject(staging / "autooptimiser_out.pto"));
  PanoramaCropEvidence evidence;
  {
    const auto lock = GameConfigTransactionLock::Acquire(root);
    if (!lock.ok())
      return lock.status();
    try {
      evidence = read_panorama_crop_evidence_locked(root, project, still.size());
    } catch (const std::exception& error) {
      std::clog << "Saved panorama crop evidence unavailable: " << error.what() << '\n';
    }
  }
  PanoramaCropContent content;
  HM_ASSIGN_OR_RETURN(content, DetectPanoramaCropContent(still, evidence, cancelled));
  if (rink_mask_review_requested()) {
    fs::path scratch;
    HM_ASSIGN_OR_RETURN(scratch, create_mask_scratch(root));
    // The parent stitch transaction owns this input until the response. Its
    // artifact lock keeps another solve from replacing the reviewed projection.
    RemoveInputDirectory cleanup{scratch, root};
    RinkProfile profile;
    profile.masks.push_back(content.ice);
    HM_RETURN_IF_ERROR(paint_detected_rink_mask(scratch, still, profile, cancelled, content.brush_edits, true));
    content.ice = profile.masks.front();
    content.reviewed_ice = true;
    hm::WriteRuntimeConsole("HSTREAM_RINK_MASK_PAINT status=selected");
  }
  return content;
}

// Only mask producers change this link, under the Hugin artifact lock. A new
// detection retires the previous editor even if its canvas and pixels match.
absl::Status retire_mask_review(const fs::path& game) {
  const auto current = hm::game_storage::StateDirectory(game) / ".rink-mask-paint-current";
  if (::unlink(current.c_str()) < 0 && errno != ENOENT)
    return absl::InternalError("Cannot retire the previous ice mask review");
  return absl::OkStatus();
}

absl::Status review_detected_rink_mask(
    const fs::path& game,
    const fs::path& staging,
    const cv::Mat& stitched,
    RinkProfile& profile,
    cv::Mat& brush_edits,
    std::unique_ptr<HuginProject::ArtifactLock>& lock,
    const std::string& generation,
    const std::function<bool()>& cancelled) {
  const auto token = staging / "review-token";
  const auto current = hm::game_storage::StateDirectory(game) / ".rink-mask-paint-current";
  std::ofstream marker(token, std::ios::out | std::ios::trunc);
  marker.close();
  if (!marker || ::link(token.c_str(), current.c_str()) != 0)
    return absl::InternalError("Cannot bind this editor to the detected ice mask");
  auto owns_review = [&] {
    std::error_code error;
    return fs::equivalent(token, current, error) && !error;
  };
  // The desktop can inspect calibration while the user paints for any length of time.
  lock.reset();
  const auto result = paint_detected_rink_mask(
      staging, stitched, profile, [&] { return (cancelled && cancelled()) || !owns_review(); }, brush_edits);
  HM_ASSIGN_OR_RETURN(lock, HuginProject::RecoverAndLock(game));
  if (!owns_review())
    return absl::AbortedError("A newer ice mask detection superseded this painting session");
  HM_RETURN_IF_ERROR(retire_mask_review(game));
  if (!result.ok())
    return result;
  std::string current_generation;
  HM_ASSIGN_OR_RETURN(current_generation, HuginProject::GenerationId(game, *lock));
  if (current_generation != generation)
    return absl::AbortedError("Stitching changed while painting the ice mask");
  hm::WriteRuntimeConsole("HSTREAM_RINK_MASK_PAINT status=selected");
  return absl::OkStatus();
}

} // namespace

static PanoramaCropEvidence read_saved_panorama_crop_evidence(
    const fs::path& game,
    const std::string& project,
    cv::Size preview) {
  const auto snapshot = try_lock_canvas_constraint_snapshot(game);
  if (!snapshot.ok() || !*snapshot)
    return {};
  try {
    return read_panorama_crop_evidence_locked(game, project, preview);
  } catch (const std::exception& error) {
    std::clog << "Saved panorama crop evidence unavailable: " << error.what() << '\n';
    return {};
  }
}

absl::StatusOr<std::array<double, 4>> EstimatePanoramaCrop(
    const fs::path& game,
    const fs::path& project,
    const fs::path& preview,
    const std::function<bool()>& cancelled,
    cv::Mat* ice_mask) {
  std::string pto;
  HM_ASSIGN_OR_RETURN(pto, HuginProject::ReadProject(project));
  std::pair<size_t, size_t> size;
  HM_ASSIGN_OR_RETURN(size, HuginProject::ParseCanvasSize(pto));
  if (size.first > 65536 || size.second > 65536)
    return absl::InvalidArgumentError("Panorama crop canvas exceeds the supported dimensions");
  try {
    // The preview has already been rendered under the producer's still limits.
    const auto image = cv::imread(preview.string(), cv::IMREAD_COLOR);
    if (image.empty() || std::max(image.cols, image.rows) > 1600)
      return absl::InvalidArgumentError("Panorama crop preview is unavailable");
    PanoramaCropMargins margins;
    HM_ASSIGN_OR_RETURN(
        margins, LoadPanoramaCropMargins(game.empty() ? fs::path{} : hm::game_storage::StateDirectory(game)));
    const auto evidence =
        game.empty() ? PanoramaCropEvidence{} : read_saved_panorama_crop_evidence(game, pto, image.size());
    // Nothing above this line consults `cancelled`, and nothing below it reads the
    // game, the project or the preview: the declaration says who relies on that.
    PanoramaCropContent content;
    HM_ASSIGN_OR_RETURN(content, DetectPanoramaCropContent(image, evidence, cancelled, true));
    if (ice_mask)
      *ice_mask = content.ice;
    const cv::Size canvas(size.first, size.second);
    return NormalizedPanoramaCrop(PanoramaCropBounds(content, image.size(), canvas, margins), canvas);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Could not estimate panorama crop: ") + error.what());
  }
}

// Saved-only Program backends can review the detected mask and exact stitched still
// published by calibration. Ordinary playback never opens or decodes that still.
absl::Status review_saved_field_mask(
    const std::string& game_dir,
    const std::string& expected_owner,
    const std::function<bool()>& cancelled) {
  if (!rink_mask_review_requested())
    return absl::OkStatus();
  const fs::path root(game_dir), state = hm::game_storage::StateDirectory(root);
  const auto generation = current_stitched_output_generation_id(game_dir);
  if (!generation.ok())
    return generation.status();
  YAML::Node snapshot;
  HM_RETURN_IF_ERROR(visit_current_field_mask_impl(
      game_dir,
      *generation,
      expected_owner,
      {},
      {},
      {},
      {},
      [](const std::string&, const std::optional<CanvasSize>&, const YAML::Node&) { return absl::OkStatus(); },
      /*nonblocking=*/false,
      /*require_review=*/false,
      &snapshot));
  try {
    const YAML::Node provenance = static_cast<const YAML::Node&>(snapshot)["mask_frame"];
    if (provenance && provenance["manually_reviewed"].as<bool>(false))
      return absl::OkStatus();
    auto lock = HuginProject::RecoverAndLock(root);
    if (!lock.ok())
      return lock.status();
    std::string hugin;
    HM_ASSIGN_OR_RETURN(hugin, HuginProject::GenerationId(root, **lock));
    HM_RETURN_IF_ERROR(validate_output_generation_hugin(*generation, hugin));
    YAML::Node config;
    std::optional<double> rotation;
    {
      auto tx = GameConfigTransactionLock::Acquire(root);
      if (!tx.ok())
        return tx.status();
      HM_ASSIGN_OR_RETURN(config, load_config_or_empty(state / "config.yaml"));
      if (YAML::Dump(config["rink"]) != YAML::Dump(snapshot))
        return absl::AbortedError("Saved ice mask changed before review");
      HM_RETURN_IF_ERROR(validate_stitching_generation_owner(config, expected_owner));
      HM_RETURN_IF_ERROR(validate_live_output_publication_authority(config, *generation, {}));
      HM_ASSIGN_OR_RETURN(rotation, configured_post_stitch_rotation(config));
    }
    CanvasSize size;
    HM_ASSIGN_OR_RETURN(size, get_mapping_canvas_size(root));
    auto decode = [&](const fs::path& file, int mode) -> absl::StatusOr<cv::Mat> {
      FieldMaskPng png;
      HM_ASSIGN_OR_RETURN(png, read_field_mask_png(file.string(), size));
      cv::Mat image = cv::imdecode(cv::Mat(1, png.encoded.size(), CV_8UC1, png.encoded.data()), mode);
      if (image.empty())
        return absl::DataLossError("Cannot decode saved ice mask review image");
      return image;
    };
    RinkProfile profile;
    const unsigned count = snapshot["ice_contours_mask_count"].as<unsigned>();
    if (count == 0 || count > kMaximumRinkTransactionArtifacts - 2)
      return absl::InvalidArgumentError("Invalid number of saved ice masks");
    for (unsigned index = 0; index < count; ++index) {
      cv::Mat mask;
      HM_ASSIGN_OR_RETURN(mask, decode(state / ("rink_mask_" + std::to_string(index) + ".png"), cv::IMREAD_GRAYSCALE));
      profile.masks.push_back(std::move(mask));
    }
    const auto center = snapshot["ice_contours_mask_centroid"].as<std::vector<double>>();
    const auto bbox = snapshot["ice_contours_combined_bbox"].as<std::vector<double>>();
    if (center.size() != 2 || bbox.size() != 4)
      return absl::InvalidArgumentError("Invalid saved ice mask geometry");
    profile.centroid = {center[0], center[1]};
    profile.combined_bbox = {bbox[0], bbox[1], bbox[2] - bbox[0], bbox[3] - bbox[1]};
    RinkMaskFrameProvenance frame;
    HM_ASSIGN_OR_RETURN(frame.selection, read_rink_mask_frame_time(config));
    if (provenance) {
      if (provenance["recording_time_ns"])
        frame.recording_time_ns = provenance["recording_time_ns"].as<uint64_t>();
      frame.input_id = provenance["input_id"].as<std::string>("");
      const auto sources = provenance["sources"];
      if (sources) {
        if (!sources.IsSequence() || sources.size() > frame.sources.size())
          return absl::InvalidArgumentError("Invalid saved ice mask camera positions");
        for (size_t i = 0; i < sources.size(); ++i)
          frame.sources[i] = {sources[i]["video"].as<std::string>(), sources[i]["seconds"].as<double>()};
      }
    }
    cv::Mat stitched;
    HM_ASSIGN_OR_RETURN(stitched, decode(state / "s.png", cv::IMREAD_COLOR));
    cv::Mat brush_edits;
    if (provenance && provenance["painted_strokes"].as<bool>(false))
      HM_ASSIGN_OR_RETURN(brush_edits, decode(state / kRinkMaskPaintArtifact, cv::IMREAD_GRAYSCALE));
    fs::path scratch;
    HM_ASSIGN_OR_RETURN(scratch, create_mask_scratch(root));
    RemoveInputDirectory cleanup{scratch, root};
    HM_RETURN_IF_ERROR(retire_mask_review(root));
    HM_RETURN_IF_ERROR(
        review_detected_rink_mask(root, scratch, stitched, profile, brush_edits, *lock, hugin, cancelled));
    return save_rink_profile_locked(
        game_dir,
        profile,
        hugin,
        *generation,
        {},
        expected_owner,
        rotation,
        &stitched,
        frame,
        cancelled,
        true,
        brush_edits);
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid saved ice mask: ") + error.what());
  }
}

namespace {
// The progress record of a rink model that runs on the CPU for want of room on
// the GPU. An attempt at a mask writes it before its outcome: after its own
// "started", or with none before it where the mask is a live rotation's.
void report_rink_cpu_fallback() {
  report_calibration_progress(
      "rink-mask", "started", "GPU memory exhausted; finding the ice surface on CPU (may take longer)");
}

// `on_cpu_fallback` is the session's, called once at most: here when the GPU
// has no room for it, or at inference when the GPU runs out there.
absl::StatusOr<RinkInference> create_rink_mask_model(const std::function<void()>& on_cpu_fallback) {
  hm::ScopedStepTimer timer("calibration", "rink-session");
  if (forced_test_rink_profile_enabled()) {
    // Tests have no model. Their session draws the forced profile and takes as
    // long to create as a test asks; like the model's, that is not interrupted.
    if (const char* delay = std::getenv("HM_TEST_RINK_SESSION_DELAY_MS"))
      std::this_thread::sleep_for(std::chrono::milliseconds(std::clamp(std::strtol(delay, nullptr, 10), 0L, 10'000L)));
    return RinkInference([](const cv::Mat& image, const std::function<bool()>&) -> absl::StatusOr<RinkProfile> {
      return make_forced_test_rink_profile(image);
    });
  }
  fs::path model_path;
  HM_ASSIGN_OR_RETURN(model_path, rink_model_path());
  std::unique_ptr<RinkSegmentation> model;
  HM_ASSIGN_OR_RETURN(model, RinkSegmentation::Create(model_path.string(), on_cpu_fallback));
  return RinkInference([model = std::shared_ptr<RinkSegmentation>(std::move(model))](
                           const cv::Mat& image, const std::function<bool()>& is_cancelled) {
    return model->Infer(image, RinkSegmentation::kHockeyMomInferenceScale, is_cancelled);
  });
}

// What a session created ahead has to say about the GPU, kept for the attempt
// that takes the session. The thread that creates it has no attempt to speak
// for: the one that asked may have failed or been stopped by then, and the
// desktop and the browser read the last progress record as the state of the
// run, so a record written there would undo that attempt's outcome. A session
// nobody takes goes with its notice unwritten.
class RinkCpuFallbackNotice {
 public:
  // From the session, on the thread that finds the GPU's limit.
  void Raise() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (taken_)
      report_rink_cpu_fallback();
    else
      raised_ = true;
  }
  // From the attempt that takes the session: a notice raised before is
  // reported now, and one raised later, at inference, as it comes.
  void Take() {
    std::lock_guard<std::mutex> lock(mutex_);
    taken_ = true;
    if (std::exchange(raised_, false))
      report_rink_cpu_fallback();
  }

 private:
  std::mutex mutex_;
  bool taken_{false};
  bool raised_{false};
};
} // namespace

struct RinkModelPrewarm::Impl {
  explicit Impl(Creator creator) : create(std::move(creator)) {}

  // What `thread` hands over: the session, or why there is none.
  struct Created {
    absl::StatusOr<RinkInference> session;
    std::shared_ptr<RinkCpuFallbackNotice> cpu_fallback;
  };

  const Creator create;
  // The owner's alone. It ends once `creating` is false.
  std::thread thread;
  // Shared with `thread`, under `mutex`.
  std::mutex mutex;
  std::condition_variable changed;
  // `thread` has yet to hand over what it creates.
  bool creating{false};
  // From Start until the session is taken or discarded.
  bool wanted{false};
  std::optional<Created> created;
};

RinkModelPrewarm::RinkModelPrewarm() : RinkModelPrewarm(create_rink_mask_model) {}

RinkModelPrewarm::RinkModelPrewarm(Creator create) : impl_(std::make_unique<Impl>(std::move(create))) {}

RinkModelPrewarm::~RinkModelPrewarm() {
  Discard();
  bool creating = false;
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    creating = impl_->creating;
  }
  // The owner is going, at a Stop or an exit, and this can take as long as a
  // session does to create: say what the wait is for.
  if (creating)
    std::cout << "Waiting for the rink model's session, which is still being created and cannot be interrupted\n"
              << std::flush;
  if (impl_->thread.joinable())
    impl_->thread.join();
}

void RinkModelPrewarm::Start() {
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->wanted = true;
    if (impl_->creating || impl_->created)
      return;
    impl_->creating = true;
  }
  // The thread of an earlier creation has handed over and is at its end: it
  // is dropping a session nobody wanted, or has nothing left to do.
  if (impl_->thread.joinable())
    impl_->thread.join();
  try {
    impl_->thread = std::thread([impl = impl_.get()] {
      // A name of its own, not the stitcher worker's it started with: it can outlive that worker, and a wedged
      // shutdown's report lists threads by name. Threads started from here take the name along: a CPU session's
      // workers, which end with it. One stayed to the process's end: ONNX Runtime's event client's, no longer started.
      pthread_setname_np(pthread_self(), "rink-session");
      absl::StatusOr<RinkInference> session = absl::UnknownError("The rink model's session was not created");
      std::shared_ptr<RinkCpuFallbackNotice> cpu_fallback;
      try {
        cpu_fallback = std::make_shared<RinkCpuFallbackNotice>();
        session = impl->create([cpu_fallback] { cpu_fallback->Raise(); });
      } catch (const std::exception& error) {
        session = absl::InternalError(std::string("Unable to create the rink model's session: ") + error.what());
      }
      {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->creating = false;
        if (impl->wanted)
          impl->created = Impl::Created{std::move(session), std::move(cpu_fallback)};
      }
      impl->changed.notify_all();
      // A session nobody wants any more goes here, with `session`.
    });
  } catch (const std::system_error&) {
    // No thread to spare: nothing is pending, and create_field_mask creates
    // the session itself.
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->creating = false;
    impl_->wanted = false;
  }
}

bool RinkModelPrewarm::pending() const {
  std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->wanted;
}

absl::StatusOr<RinkInference> RinkModelPrewarm::Take(const std::function<bool()>& is_cancelled) {
  for (;;) {
    {
      std::unique_lock<std::mutex> lock(impl_->mutex);
      if (!impl_->wanted)
        return absl::FailedPreconditionError("No rink model session is pending");
      if (impl_->changed.wait_for(lock, std::chrono::milliseconds(10), [&] { return impl_->created.has_value(); })) {
        Impl::Created created = std::move(*impl_->created);
        impl_->created.reset();
        impl_->wanted = false;
        lock.unlock();
        // The caller's attempt has the session, or its failure, from here.
        if (created.cpu_fallback)
          created.cpu_fallback->Take();
        return std::move(created.session);
      }
    }
    if (is_cancelled && is_cancelled())
      return absl::CancelledError("Rink-mask calibration cancelled before inference");
  }
}

void RinkModelPrewarm::Discard() {
  std::optional<Impl::Created> dropped;
  std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->wanted = false;
  dropped.swap(impl_->created);
  // `dropped` was declared first: it goes after the lock is released.
}

absl::StatusOr<cv::Mat> field_mask_inference_image(const cv::Mat& frame) {
  if (frame.empty())
    return absl::FailedPreconditionError("The stitched frame for rink inference is empty");
  switch (frame.type()) {
    case CV_8UC3:
      return frame;
    case CV_8UC4: {
      cv::Mat image;
      cv::cvtColor(frame, image, cv::COLOR_BGRA2BGR);
      return image;
    }
    case CV_16UC3: {
      cv::Mat image(frame.rows, frame.cols, CV_8UC3);
      cv::parallel_for_(cv::Range(0, frame.rows), [&](const cv::Range& rows) {
        for (int y = rows.start; y < rows.end; ++y) {
          const uint16_t* source = frame.ptr<uint16_t>(y);
          uint8_t* target = image.ptr<uint8_t>(y);
          for (int sample = 0; sample < frame.cols * 3; ++sample)
            target[sample] = static_cast<uint8_t>(source[sample] >> 8);
        }
      });
      return image;
    }
    default:
      return absl::InvalidArgumentError("Unsupported stitched frame format for rink inference");
  }
}

absl::Status create_field_mask(
    const std::string& game_dir,
    const CalibrationImageReader& read_image,
    const std::string& expected_output_generation,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    const std::string& expected_output_authorization_id,
    const RinkMaskFrameProvenance& frame,
    RinkModelPrewarm* prewarmed_model,
    std::string* published_mask_fingerprint) {
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Rink-mask calibration cancelled before inference");
  const fs::path root(game_dir);
  hm::ScopedStepTimer generation_timer("calibration", "mask-generation");
  auto hugin_lock = HuginProject::RecoverAndLock(root);
  if (!hugin_lock.ok())
    return hugin_lock.status();
  auto hugin_generation = HuginProject::GenerationId(root, **hugin_lock);
  if (!hugin_generation.ok())
    return hugin_generation.status();
  if (!expected_output_generation.empty()) {
    HM_RETURN_IF_ERROR(validate_output_generation_hugin(expected_output_generation, *hugin_generation));
  }
  generation_timer.Stop();
  auto frame_config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
  if (!frame_config.ok())
    return frame_config.status();
  std::string requested_time;
  HM_ASSIGN_OR_RETURN(requested_time, read_rink_mask_frame_time(*frame_config));
  if (requested_time != frame.selection || (requested_time != "auto" && !frame.recording_time_ns))
    return absl::FailedPreconditionError(
        "The selected rink mask time requires a mask preparation pass; restart playback");
  // Avoid GPU readback and rink inference after this calibration generation
  // has already been superseded. Publication validates again under the config
  // transaction lock because a newer invalidation can still arrive while the
  // expensive inference is running.
  std::optional<double> expected_persisted_rotation;
  if (!expected_invalidation_id.empty() || !expected_output_generation.empty()) {
    auto config_transaction = GameConfigTransactionLock::Acquire(root);
    if (!config_transaction.ok())
      return config_transaction.status();
    auto config = load_config_or_empty(hm::game_storage::StateDirectory(root) / "config.yaml");
    if (!config.ok())
      return config.status();
    HM_RETURN_IF_ERROR(validate_stitching_generation_owner(*config, expected_invalidation_id));
    HM_RETURN_IF_ERROR(validate_live_output_publication_authority(
        *config, expected_output_generation, expected_output_authorization_id));
    if (!expected_output_generation.empty())
      HM_ASSIGN_OR_RETURN(expected_persisted_rotation, configured_post_stitch_rotation(*config));
  }
  HM_RETURN_IF_ERROR(retire_mask_review(root));
  if (const char* delay = std::getenv("HM_TEST_RINK_INFERENCE_DELAY_MS")) {
    const long delay_ms = std::strtol(delay, nullptr, 10);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0L, delay_ms));
    while (std::chrono::steady_clock::now() < deadline) {
      if (is_cancelled && is_cancelled())
        return absl::CancelledError("Rink-mask calibration cancelled before inference");
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
  if (!read_image)
    return absl::InvalidArgumentError("A calibration image reader is required");
  // Only the review keeps files: the editor's previews and its response.
  const bool review = rink_mask_review_requested();
  fs::path input_dir;
  if (review)
    HM_ASSIGN_OR_RETURN(input_dir, create_mask_scratch(root));
  RemoveInputDirectory input_cleanup{input_dir, root};
  cv::Mat stitched;
  {
    hm::ScopedStepTimer timer("calibration", "mask-readback");
    cv::Mat downloaded;
    HM_ASSIGN_OR_RETURN(downloaded, read_image());
    HM_ASSIGN_OR_RETURN(stitched, field_mask_inference_image(downloaded));
    timer.set_detail(TO_STRING(stitched.cols << "x" << stitched.rows));
  }
  if (is_cancelled && is_cancelled())
    return absl::CancelledError("Rink-mask calibration cancelled before inference");
  double rotation = 0;
  if (!expected_output_generation.empty())
    HM_RETURN_IF_ERROR(validate_output_generation_hugin(expected_output_generation, *hugin_generation, &rotation));
  else
    HM_ASSIGN_OR_RETURN(rotation, configured_post_stitch_rotation(*frame_config));
  // The pre-crop review combines every ice layer to find the bounds. Keep the
  // selected playback frame's individual masks and apply only the brush edits.
  RinkProfile profile;
  {
    RinkInference infer;
    if (prewarmed_model && prewarmed_model->pending()) {
      hm::ScopedStepTimer timer("calibration", "rink-session-wait");
      HM_ASSIGN_OR_RETURN(infer, prewarmed_model->Take(is_cancelled));
    } else {
      HM_ASSIGN_OR_RETURN(infer, create_rink_mask_model(report_rink_cpu_fallback));
    }
    {
      hm::ScopedStepTimer timer("calibration", "rink-infer");
      HM_ASSIGN_OR_RETURN(profile, infer(stitched, is_cancelled));
    }
    hm::ScopedStepTimer timer("calibration", "rink-session-release");
    infer = nullptr;
  }
  apply_panorama_crop_brush(panorama_crop_brush_output(root, stitched.size(), rotation), profile);
  cv::Mat brush_edits;
  if (review)
    HM_RETURN_IF_ERROR(review_detected_rink_mask(
        root, input_dir, stitched, profile, brush_edits, *hugin_lock, *hugin_generation, is_cancelled));
  hm::ScopedStepTimer publish_timer("calibration", "mask-publish");
  return save_rink_profile_locked(
      game_dir,
      profile,
      *hugin_generation,
      expected_output_generation,
      expected_output_authorization_id,
      expected_invalidation_id,
      expected_persisted_rotation,
      &stitched,
      frame,
      is_cancelled,
      review,
      brush_edits,
      published_mask_fingerprint);
}

absl::Status configure_orientation(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    const CameraSourceStarts& source_starts,
    const CameraFrameFlips& flips,
    const YAML::Node* effective_config,
    bool require_pending,
    YAML::Node* staged_config) {
  fs::path model_path;
  HM_ASSIGN_OR_RETURN(model_path, rink_model_path());
  return configure_game_orientation(
      game_dir,
      // Called while the cameras' frames are read beside it.
      [&]() -> absl::StatusOr<RinkOrientationInference> {
        std::unique_ptr<RinkSegmentation> model;
        hm::ScopedStepTimer model_timer("startup", "roles-model");
        HM_ASSIGN_OR_RETURN(
            model, RinkSegmentation::Create(model_path.string(), [] {
              report_calibration_progress(
                  "orientation",
                  "started",
                  "GPU memory exhausted; finding the rink for camera orientation on CPU (may take longer)");
            }));
        model_timer.Stop();
        return RinkOrientationInference(
            [model = std::shared_ptr<RinkSegmentation>(std::move(model)), is_cancelled](const cv::Mat& image) {
              return model->Infer(image, RinkSegmentation::kHockeyMomInferenceScale, is_cancelled);
            });
      },
      expected_invalidation_id,
      is_cancelled,
      source_starts,
      flips,
      effective_config,
      require_pending,
      staged_config);
}

bool is_scoreboard_configured(const std::string& game_dir) {
  const fs::path config_file = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
  auto loaded_config = load_game_config_file(config_file);
  if (!loaded_config.ok() || !loaded_config->has_value()) {
    return false;
  }
  try {
    YAML::Node cfg = **loaded_config;
    const auto& rink = cfg["rink"];
    if (!rink || !rink.IsMap())
      return false;
    const auto& scoreboard = rink["scoreboard"];
    if (!scoreboard || !scoreboard.IsMap())
      return false;
    const auto& polygon = scoreboard["perspective_polygon"];
    return polygon && polygon.IsSequence() && polygon.size() == 4;
  } catch (...) {
    return false;
  }
}

absl::Status configure_scoreboard(
    const std::string& game_dir,
    const std::function<bool()>& is_cancelled,
    bool explicit_request,
    const ScoreboardLayoutSource* layout) {
  HM_RETURN_IF_ERROR(ScoreboardSelector::Run(game_dir, is_cancelled, explicit_request, layout));
  if (!is_scoreboard_configured(game_dir)) {
    return absl::InternalError("Scoreboard selector completed without writing perspective_polygon");
  }
  return absl::OkStatus();
}

absl::Status reframe_stitching(
    const std::string& game_dir,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    size_t max_output_width,
    const std::optional<CanvasRenderer>& canvas_renderer,
    const std::string& expected_camera_fingerprint) {
  if (expected_invalidation_id.empty())
    return absl::FailedPreconditionError("Reusing the saved alignment requires a pending calibration owner");
  const fs::path config_path = hm::game_storage::StateDirectory(game_dir) / "config.yaml";
  StitchingReframeIntent intent;
  std::string request;
  bool review_pending = false;
  // Today's setting renders the edited view, whichever renderer made the saved one.
  std::optional<CanvasRenderer> renderer = canvas_renderer;
  {
    auto artifacts = HuginProject::RecoverAndLock(game_dir);
    if (!artifacts.ok())
      return artifacts.status();
    auto config_lock = GameConfigTransactionLock::Acquire(game_dir);
    if (!config_lock.ok())
      return config_lock.status();
    try {
      const YAML::Node config = YAML::LoadFile(config_path.string());
      HM_ASSIGN_OR_RETURN(intent, ValidateStitchingReframeIntentLocked(game_dir, config));
      request = YAML::Dump(config["hstream_ui"]["stitching_calibration"]["reframe"]);
      review_pending = config["hstream_ui"]["stitching_calibration"]["review_pending"].as<bool>(false);
      if (!renderer.has_value())
        HM_ASSIGN_OR_RETURN(renderer, read_canvas_renderer(config));
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Cannot read saved alignment request: " + std::string(error.what()));
    }
  }
  if (intent.desired_owner != expected_invalidation_id || intent.desired_max_output_width != max_output_width)
    return absl::AbortedError("The requested view or calibration owner changed before reusing the saved alignment");
  HuginProject::ReframeOptions options;
  options.review_saved_view = review_pending;
  options.expected_source_generation = intent.source_generation;
  HM_ASSIGN_OR_RETURN(options.projection, ParseStitchProjection(intent.desired_choices.projection));
  options.projection_parameters = intent.desired_choices.projection_parameters;
  options.projection_framing = intent.desired_choices.projection_framing;
  options.canvas_renderer = *renderer;
  if (intent.desired_max_output_width)
    options.max_output_width = intent.desired_max_output_width;
  if (intent.runtime_max_canvas_dimension)
    options.max_canvas_dimension = intent.runtime_max_canvas_dimension;
  options.progress = report_calibration_progress;
  options.analyze_crop = [game_dir, is_cancelled](const fs::path& staging, const cv::Mat& still) {
    return analyze_calibration_panorama_crop(game_dir, staging, still, is_cancelled);
  };
  options.is_cancelled = is_cancelled;
  // Review choices stay private until the reframe transaction commits. The
  // immutable request remains authoritative through cancellation and retries.
  if (review_pending && interactive_rink_leveling_requested()) {
    options.select_leveling = [&](const fs::path& staging, const StitchProjectionFraming&) {
      return wait_for_rink_leveling_selection(
          game_dir, staging, intent.desired_choices, expected_invalidation_id, is_cancelled, false);
    };
  }
  const char* crop_flow = std::getenv("HSTREAM_PROJECTION_CROP_FLOW");
  if (review_pending && crop_flow && std::string(crop_flow) == "1") {
    options.select_crop = [&](const fs::path& staging, const StitchProjectionFraming& framing) {
      return wait_for_crop_selection(
          game_dir, staging, intent.desired_choices, framing, expected_invalidation_id, is_cancelled, false);
    };
  }
  options.validate_source = [&]() -> absl::Status {
    try {
      const YAML::Node current = YAML::LoadFile(config_path.string());
      HM_RETURN_IF_ERROR(validate_pending_stitching_invalidation(current, expected_invalidation_id));
      HM_RETURN_IF_ERROR(ValidateCalibrationCameraFingerprint(current, expected_camera_fingerprint));
      if (YAML::Dump(current["hstream_ui"]["stitching_calibration"]["reframe"]) != request)
        return absl::AbortedError("Saved alignment request changed while generating the view");
      const auto validated = ValidateStitchingReframeIntentLocked(game_dir, current);
      return validated.ok() ? absl::OkStatus() : validated.status();
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Cannot validate saved alignment request: " + std::string(error.what()));
    }
  };
  options.build_config = [&](const fs::path& staging,
                             const StitchProjectionFraming& framing) -> absl::StatusOr<std::string> {
    HM_RETURN_IF_ERROR(options.validate_source());
    try {
      YAML::Node current = YAML::LoadFile(config_path.string());
      std::string pto;
      HM_ASSIGN_OR_RETURN(pto, HuginProject::ReadProject(staging / "autooptimiser_out.pto"));
      const std::string geometry = projection_crop_geometry(pto, framing);
      if (geometry.empty())
        return absl::FailedPreconditionError("Reframed project has no valid crop geometry");
      // Direct saved-view callers may not have reserved a worker claim yet.
      // Reserve the original tuple, or validate the existing claim, before edits.
      HM_RETURN_IF_ERROR(reserve_stitching_backend_generation_in_config(
          current, expected_invalidation_id, intent.desired_choices));
      write_stitch_projection_framing(current, framing);
      write_projection_crop_review(current, geometry);
      remove_control_point_dependent_cache_keys(current);
      invalidate_rotation_dependent_artifacts(current);
      YAML::Node calibration = current["hstream_ui"]["stitching_calibration"];
      calibration["status"] = "complete";
      calibration["rink_mask_status"] = "pending";
      calibration["artifacts_invalidated"] = true;
      calibration.remove("stale_from");
      calibration.remove("review_pending");
      ClearStitchingReframeIntent(current);
      // The review may change rotation and crop within this owned transaction.
      // Publish its framing and claim together after validating the old tuple.
      calibration["backend_generation"]["projection_framing"] =
          YAML::Clone(current["stitching"]["projection_framing"]);
      // Claims bind resolved angles even when the game inherits its rink preset.
      calibration["backend_generation"]["projection_framing"]["rotation_degrees"] =
          std::vector<double>(framing.rotation_degrees.begin(), framing.rotation_degrees.end());
      auto final_choices = intent.desired_choices;
      final_choices.projection_framing = framing;
      HM_RETURN_IF_ERROR(
          reserve_stitching_backend_generation_in_config(current, expected_invalidation_id, final_choices));
      // A view edit keeps the original solve's capture clock. Playback start
      // selects the first pair at zero and the wrap point for a negative reference.
      if (intent.source_bound_reference)
        calibration["backend_generation"]["stitch_frame_time"] = *intent.source_bound_reference;
      else
        calibration["backend_generation"].remove("stitch_frame_time");
      if (intent.source_playback_start_ns)
        calibration["backend_generation"]["playback_start_ns"] = *intent.source_playback_start_ns;
      else
        calibration["backend_generation"].remove("playback_start_ns");
      return YAML::Dump(current) + "\n";
    } catch (const YAML::Exception& error) {
      return absl::InvalidArgumentError("Cannot commit edited view settings: " + std::string(error.what()));
    }
  };
  report_calibration_progress("canvas", "started", "Reusing saved alignment to generate the edited view");
  return HuginProject::Reframe(game_dir, options);
}

absl::Status configure_stitching(
    const std::string& game_dir,
    const std::vector<CalibrationFrameInput>& frame_pairs,
    const std::string& expected_invalidation_id,
    const std::function<bool()>& is_cancelled,
    size_t max_output_width,
    const std::string& captured_frame_selection_fingerprint,
    bool materialize_selected_frames_only,
    const std::optional<CanvasRenderer>& canvas_renderer,
    const std::string& expected_camera_fingerprint) {
  std::optional<YAML::Node> config;
  HM_ASSIGN_OR_RETURN(config, load_game_config_file(hm::game_storage::StateDirectory(game_dir) / "config.yaml"));
  if (materialize_selected_frames_only && config && HasStitchingReframeIntent(*config))
    return absl::FailedPreconditionError("Frame materialization cannot execute a pending view edit");
  if (config && HasStitchingReframeIntent(*config))
    return reframe_stitching(
        game_dir,
        expected_invalidation_id,
        is_cancelled,
        max_output_width,
        canvas_renderer,
        expected_camera_fingerprint);
  HM_RETURN_IF_ERROR(create_control_points(
      game_dir,
      frame_pairs,
      expected_invalidation_id,
      is_cancelled,
      max_output_width,
      captured_frame_selection_fingerprint,
      materialize_selected_frames_only,
      canvas_renderer,
      expected_camera_fingerprint));
  return absl::OkStatus();
}

} // namespace stitching
} // namespace hm
