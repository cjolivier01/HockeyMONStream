#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ControlMaskImages.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/LoadSnapshotScratch.h"
#include "hstream/src/libs/stitching/PanoramaRender.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <tiffio.h>
#include <yaml-cpp/yaml.h>
#include "cupano/pano/controlMasks.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}

// Stable load snapshots go to local scratch. main() points the first candidate
// at a directory of this test, so nothing is written elsewhere on the host.
std::filesystem::path g_scratch_candidate;

std::filesystem::path scratch_snapshot_root() {
  return g_scratch_candidate / hm::stitching::LoadSnapshotScratch::UserDirectoryName();
}

std::vector<std::filesystem::path> snapshot_directories(
    const std::filesystem::path& parent,
    const std::string& prefix) {
  std::vector<std::filesystem::path> found;
  std::error_code error;
  for (std::filesystem::directory_iterator it(parent, error), end; !error && it != end; it.increment(error)) {
    if (it->path().filename().string().rfind(prefix, 0) == 0)
      found.push_back(it->path());
  }
  return found;
}

std::string read_file_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// Changes one byte in place and puts the modification time back: what a
// filesystem with unreliable metadata might not show.
// `offset` is the byte to change; the middle of the file when negative.
bool rewrite_in_place_keeping_mtime(const std::filesystem::path& path, std::streamoff offset = -1) {
  const auto preserved = std::filesystem::last_write_time(path);
  std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
  file.seekg(0, std::ios::end);
  const std::streamoff size = file.tellg();
  if (size <= 0 || offset >= size)
    return false;
  if (offset < 0)
    offset = size / 2;
  char byte = 0;
  file.seekg(offset);
  file.get(byte);
  byte ^= 0x5a;
  file.seekp(offset);
  file.put(byte);
  file.flush();
  const bool written = file.good();
  file.close();
  std::filesystem::last_write_time(path, preserved);
  return written;
}
} // namespace

namespace {

bool expect_additive_calibration_matches() {
  using hm::stitching::FeatureMatch;
  using hm::stitching::FeatureMatcher;
  using hm::stitching::make_stitching_calibration_match_candidates;
  using hm::stitching::StitchingCalibrationMatchCandidate;
  const auto frame = [](size_t index, size_t count, float score) {
    std::vector<FeatureMatch> accepted;
    for (size_t i = 0; i < count; ++i) {
      const cv::Point2f point((i % 16) * 100 + 20, ((i / 16) % 9) * 100 + 20 + (i / 144) * 0.25f);
      const int id = static_cast<int>(index * 1000 + i);
      accepted.push_back({point, point + cv::Point2f(5, 3), score, id, id});
    }
    auto selected = FeatureMatcher::SelectControlPoints(accepted, {1600, 900}, 100);
    return StitchingCalibrationMatchCandidate{index, count, selected.ok() ? *selected : std::vector<FeatureMatch>{}};
  };
  const auto first = frame(0, 300, 0.9f);
  // Deliberately use a nonconsecutive index, as when an intervening pair failed.
  const auto second = frame(2, 600, 0.5f);
  const auto candidates = make_stitching_calibration_match_candidates({first, second});
  if (candidates.size() != 3 || !candidates[0].pooled || candidates[0].index != 2 ||
      candidates[0].selected.size() != 200 || candidates[0].accepted_match_count != 900 ||
      std::count_if(
          candidates[0].selected.begin(),
          candidates[0].selected.end(),
          [](const auto& match) { return match.left_index < 1000; }) != 100 ||
      candidates[1].pooled || candidates[1].index != 2 || candidates[1].selected.size() != 100 ||
      candidates[2].pooled || candidates[2].index != 0 || candidates[2].selected.size() != 100) {
    std::cerr << "Two 100-CP pairs must contribute 100 each, with independently capped single-pair fallbacks\n";
    return false;
  }
  // Keep the exact per-pair inspection matches, including repeated coordinates
  // in different frames; a more confident frame must not displace another one.
  for (const auto& expected : {first, second}) {
    for (const auto& match : expected.selected) {
      if (std::count_if(candidates[0].selected.begin(), candidates[0].selected.end(), [&](const auto& actual) {
            return actual.left_index == match.left_index && actual.left == match.left && actual.right == match.right &&
                actual.score == match.score;
          }) != 1) {
        std::cerr << "Pooling must preserve every selected correspondence exactly once\n";
        return false;
      }
    }
  }
  const auto sparse = make_stitching_calibration_match_candidates({first, frame(2, 37, 0.5f)});
  const auto single = make_stitching_calibration_match_candidates({first});
  const auto tied = make_stitching_calibration_match_candidates({first, frame(2, 300, 0.5f)});
  if (sparse.size() != 3 || sparse[0].selected.size() != 137 || single.size() != 1 || single[0].pooled ||
      single[0].selected.size() != 100 || tied[0].index != 0 || tied[1].index != 0 || tied[2].index != 2 ||
      !make_stitching_calibration_match_candidates({}).empty()) {
    std::cerr
        << "Sparse/missing pairs cannot increase another pair's cap; single-pair and stable fallback order remain\n";
    return false;
  }
  return true;
}

bool expect_candidate_retry_policy_preserves_late_failure() {
  const absl::Status geometry_failure = absl::FailedPreconditionError("candidate geometry rejected");
  const absl::Status missing_candidate_input = absl::NotFoundError("candidate input unavailable");
  const absl::Status missing_hugin_executable = absl::NotFoundError("Required Hugin executable not found: pto_gen");
  const absl::Status invalid_hugin_override = absl::NotFoundError("HM_PTO_GEN is not executable: /bad/pto_gen");
  const absl::Status seam_failure = absl::FailedPreconditionError("enblend failed to generate seam_file.png");
  const absl::Status dimension_failure = absl::ResourceExhaustedError("mapping canvas exceeds dimension limit");
  // OpenCV emits canvas/started before MAGSAC or affine fitting. The first
  // rejected hypothesis must therefore remain retryable until the backend's
  // explicit alignment-complete callback, allowing a later candidate to win.
  bool accepted_later_candidate = false;
  for (const auto& attempt : {geometry_failure, absl::OkStatus()}) {
    if (attempt.ok()) {
      accepted_later_candidate = true;
      break;
    }
    if (!hm::stitching::should_retry_stitching_calibration_candidate(attempt, /*alignment_complete=*/false)) {
      break;
    }
  }
  return accepted_later_candidate &&
      hm::stitching::should_retry_stitching_calibration_candidate(geometry_failure, false) &&
      hm::stitching::should_retry_stitching_calibration_candidate(missing_candidate_input, false) &&
      !hm::stitching::should_retry_stitching_calibration_candidate(missing_hugin_executable, false) &&
      !hm::stitching::should_retry_stitching_calibration_candidate(invalid_hugin_override, false) &&
      !hm::stitching::should_retry_stitching_calibration_candidate(dimension_failure, false) &&
      !hm::stitching::should_retry_stitching_calibration_candidate(seam_failure, true) &&
      !hm::stitching::should_retry_stitching_calibration_candidate(absl::InternalError("publication failed"), true);
}

bool write_text_file(const fs::path& path, const std::string& contents) {
  std::ofstream out(path);
  if (!out.is_open()) {
    std::cerr << "Failed to open " << path << " for writing" << std::endl;
    return false;
  }
  out << contents;
  return true;
}

bool expect_ordinary_frame_inspection_is_bounded_and_owned(const fs::path& tmpdir) {
  using hm::stitching::CalibrationFrameSource;
  using hm::stitching::write_stitching_calibration_frame_inspection;
  const fs::path game = tmpdir / "ordinary-frame-inspection";
  fs::create_directory(game);
  YAML::Node config;
  config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "ordinary-row-1";
  if (!write_text_file(saved_state(game) / "config.yaml", YAML::Dump(config)))
    return false;
  const cv::Mat left(1000, 2000, CV_16UC3, cv::Scalar(32768, 32768, 32768));
  const cv::Mat right(480, 640, CV_8UC3, cv::Scalar(64, 64, 64));
  const std::array<CalibrationFrameSource, 2> sources{{{"left chapter.mp4", 12.125}, {"right.mp4", 12.25}}};
  const auto first =
      write_stitching_calibration_frame_inspection(game.string(), "ordinary-row-1", 0, 2, {left, right}, sources);
  if (!first.ok()) {
    std::cerr << "Cannot retain ordinary frame inspection: " << first << '\n';
    return false;
  }
  const fs::path directory = saved_state(game) / "calibration-frame-inspection" / "ordinary-row-1";
  const fs::path manifest_path = directory / "frames.yaml";
  YAML::Node manifest = YAML::LoadFile(manifest_path.string());
  const cv::Mat thumb = cv::imread((directory / "left_0.jpg").string());
  const double brightness = thumb.empty() ? 0 : cv::mean(thumb)[0];
  if (thumb.cols != 1024 || thumb.rows != 512 || brightness < 126 || brightness > 130 ||
      manifest["version"].as<int>() != 1 || manifest["invalidation_id"].as<std::string>() != "ordinary-row-1" ||
      manifest["expected_pair_count"].as<size_t>() != 2 || manifest["pairs"].size() != 1 ||
      manifest["pairs"][0]["left"]["path"].as<std::string>() != "left chapter.mp4" ||
      manifest["pairs"][0]["left"]["source_seconds"].as<double>() != 12.125 ||
      manifest["pairs"][0]["timeline_ns"].IsDefined()) {
    std::cerr << "Inspection must preserve actual source identity and bounded nonsaturated images\n";
    return false;
  }
  const auto second = write_stitching_calibration_frame_inspection(
      game.string(), "ordinary-row-1", 1, 2, {right, left}, std::array<CalibrationFrameSource, 2>{});
  if (!second.ok())
    return false;
  manifest = YAML::LoadFile(manifest_path.string());
  if (manifest["pairs"].size() != 2 || manifest["pairs"][1]["index"].as<size_t>() != 1 ||
      !manifest["pairs"][1]["left"]["path"].as<std::string>().empty() ||
      !fs::is_regular_file(directory / "right_1.jpg"))
    return false;
  const std::string complete = YAML::Dump(manifest);
  if (!absl::IsInvalidArgument(
          write_stitching_calibration_frame_inspection(game.string(), "../outside", 0, 2, {left, right}, sources)) ||
      !absl::IsInvalidArgument(write_stitching_calibration_frame_inspection(
          game.string(), "ordinary-row-1", 0, 17, {left, right}, sources)) ||
      !absl::IsAborted(
          write_stitching_calibration_frame_inspection(game.string(), "ordinary-row-1", 1, 2, {left, right}, sources)))
    return false;
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "new-owner";
  if (!write_text_file(saved_state(game) / "config.yaml", YAML::Dump(config)) ||
      !absl::IsAborted(write_stitching_calibration_frame_inspection(
          game.string(), "ordinary-row-1", 0, 2, {left, right}, sources)) ||
      YAML::Dump(YAML::LoadFile(manifest_path.string())) != complete)
    return false;

  // Parent directories cannot redirect thumbnail writes outside the private row.
  fs::create_directory_symlink(tmpdir, saved_state(game) / "calibration-frame-inspection" / "new-owner");
  if (!absl::IsFailedPrecondition(
          write_stitching_calibration_frame_inspection(game.string(), "new-owner", 0, 1, {left, right}, sources)))
    return false;

  // If restarting an existing owner fails after replacing the left image, its
  // previous complete manifest must not expose mixed old and new thumbnails.
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "ordinary-row-1";
  if (!write_text_file(saved_state(game) / "config.yaml", YAML::Dump(config)))
    return false;
  fs::remove(directory / "right_0.jpg");
  fs::create_directory(directory / "right_0.jpg");
  const auto retry =
      write_stitching_calibration_frame_inspection(game.string(), "ordinary-row-1", 0, 2, {right, left}, sources);
  return !retry.ok() && !fs::exists(manifest_path);
}

bool write_canvas_provenance(
    const fs::path& dir,
    size_t max_output_width,
    size_t width,
    size_t height,
    size_t source_width = 0,
    size_t source_height = 0,
    size_t max_canvas_dimension = 0,
    bool max_output_width_applied = false,
    bool max_canvas_dimension_applied = false,
    const std::string& mapping_backend = {},
    const std::string& projection = {},
    const std::string& projection_parameters = {},
    const hm::stitching::StitchProjectionFraming& projection_framing = {},
    const std::string& control_point_matcher = "superpoint-lightglue",
    const std::string& akaze_calibration_fingerprint = "not-applicable") {
  source_width = source_width == 0 ? width : source_width;
  source_height = source_height == 0 ? height : source_height;
  const bool algorithm_aware = !mapping_backend.empty() || !projection.empty();
  const bool parameter_aware = !projection_parameters.empty();
  if (algorithm_aware && (mapping_backend.empty() || projection.empty()))
    return false;
  if (parameter_aware && !algorithm_aware)
    return false;
  std::string view;
  if (algorithm_aware) {
    for (size_t i = 0; i < 3; ++i)
      view += "projection-rotation-" + std::to_string(i) + "=" +
          std::to_string(projection_framing.rotation_degrees[i]) + "\n";
    for (size_t i = 0; i < 4; ++i)
      view += "projection-crop-" + std::to_string(i) + "=" + std::to_string(projection_framing.crop[i]) + "\n";
    view += "control-point-resolution=native\ncalibration-frame-selection=none\ncalibration-frame-diagnostics=none\n";
    view += "input-lens=" + hm::stitching::SerializeStitchInputLens({}) + "\ncontrol-point-filtering=1,1\n";
  }
  return write_text_file(
      saved_state(dir) / "stitching_canvas_provenance",
      std::string(algorithm_aware ? "version=14\n" : "version=2\n") + "max-output-width=" +
          std::to_string(max_output_width) + "\nmax-canvas-dimension=" + std::to_string(max_canvas_dimension) +
          "\nsource-canvas-width=" + std::to_string(source_width) +
          "\nsource-canvas-height=" + std::to_string(source_height) + "\ncanvas-width=" + std::to_string(width) +
          "\ncanvas-height=" + std::to_string(height) +
          "\nmax-output-width-applied=" + std::to_string(max_output_width_applied ? 1 : 0) +
          "\nmax-canvas-dimension-applied=" + std::to_string(max_canvas_dimension_applied ? 1 : 0) + "\n" +
          (algorithm_aware ? "mapping-backend=" + mapping_backend + "\nprojection=" + projection +
                   "\nprojection-parameters=" + (parameter_aware ? projection_parameters : "none") +
                   "\nprojection-auto-fov=" + (projection_framing.auto_fov ? "1" : "0") +
                   "\nprojection-horizontal-fov=" + std::to_string(projection_framing.horizontal_fov) +
                   "\nprojection-auto-canvas=" + (projection_framing.auto_canvas ? "1" : "0") +
                   "\nprojection-auto-crop=" + (projection_framing.auto_crop ? "1" : "0") +
                   "\ncamera-configuration=gopro-mission-1\ncamera-horizontal-fov=127.2\ncamera-vertical-fov=95"
                   "\ncontrol-point-matcher=" +
                   control_point_matcher + "\nakaze-calibration-fingerprint=" + akaze_calibration_fingerprint + "\n" +
                   view
                           : ""));
}

bool write_player_frame_canvas_provenance(const fs::path& directory, const std::string& fingerprint) {
  if (!write_canvas_provenance(directory, 0, 160, 32, 0, 0, 0, false, false, "nona", "equirectangular", "none"))
    return false;
  std::ifstream input(saved_state(directory) / "stitching_canvas_provenance");
  std::string provenance((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  const auto selection = provenance.find("calibration-frame-selection=none");
  provenance.replace(
      selection,
      std::string("calibration-frame-selection=none").size(),
      "calibration-frame-selection=" + (fingerprint.empty() ? "none" : fingerprint));
  return write_text_file(saved_state(directory) / "stitching_canvas_provenance", provenance);
}

bool write_mapping_tiff(const fs::path& path, uint32_t width, uint32_t height, float x_px, float y_px) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) {
    std::cerr << "Failed to open TIFF " << path << " for writing" << std::endl;
    return false;
  }

  const float xres = 1.0f;
  const float yres = 1.0f;
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tif, TIFFTAG_XRESOLUTION, xres);
  TIFFSetField(tif, TIFFTAG_YRESOLUTION, yres);
  TIFFSetField(tif, TIFFTAG_XPOSITION, x_px / xres);
  TIFFSetField(tif, TIFFTAG_YPOSITION, y_px / yres);

  std::vector<uint8_t> row(width, 0);
  for (uint32_t y = 0; y < height; ++y) {
    if (TIFFWriteScanline(tif, row.data(), y, 0) < 0) {
      std::cerr << "Failed to write TIFF scanline " << y << " in " << path << std::endl;
      TIFFClose(tif);
      return false;
    }
  }

  TIFFClose(tif);
  return true;
}

bool write_remap_tiff(const fs::path& path, uint32_t width, uint32_t height) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) {
    std::cerr << "Failed to open TIFF " << path << " for writing" << std::endl;
    return false;
  }

  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 16);
  TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_UINT);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, height);

  std::vector<uint16_t> row(width, 0);
  for (uint32_t y = 0; y < height; ++y) {
    if (TIFFWriteScanline(tif, row.data(), y, 0) < 0) {
      std::cerr << "Failed to write TIFF scanline " << y << " in " << path << std::endl;
      TIFFClose(tif);
      return false;
    }
  }

  TIFFClose(tif);
  return true;
}

bool write_mapping_tiff_without_position(const fs::path& path, uint32_t width, uint32_t height) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif) {
    std::cerr << "Failed to open TIFF " << path << " for writing" << std::endl;
    return false;
  }

  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tif, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tif, TIFFTAG_YRESOLUTION, 1.0f);

  std::vector<uint8_t> row(width, 0);
  for (uint32_t y = 0; y < height; ++y) {
    if (TIFFWriteScanline(tif, row.data(), y, 0) < 0) {
      std::cerr << "Failed to write TIFF scanline " << y << " in " << path << std::endl;
      TIFFClose(tif);
      return false;
    }
  }

  TIFFClose(tif);
  return true;
}

uint32_t png_crc32(const unsigned char* data, size_t size) {
  uint32_t crc = 0xffffffffU;
  for (size_t index = 0; index < size; ++index) {
    crc ^= data[index];
    for (int bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U)));
  }
  return crc ^ 0xffffffffU;
}

void append_big_endian_u32(std::vector<unsigned char>* output, uint32_t value) {
  output->push_back(static_cast<unsigned char>(value >> 24));
  output->push_back(static_cast<unsigned char>(value >> 16));
  output->push_back(static_cast<unsigned char>(value >> 8));
  output->push_back(static_cast<unsigned char>(value));
}

void set_big_endian_u32(std::vector<unsigned char>* output, size_t offset, uint32_t value) {
  (*output)[offset] = static_cast<unsigned char>(value >> 24);
  (*output)[offset + 1] = static_cast<unsigned char>(value >> 16);
  (*output)[offset + 2] = static_cast<unsigned char>(value >> 8);
  (*output)[offset + 3] = static_cast<unsigned char>(value);
}

bool corrupt_png_idat_with_valid_crc(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::vector<unsigned char> png((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  auto read_big_endian_u32 = [&](size_t offset) {
    return (static_cast<uint32_t>(png[offset]) << 24) | (static_cast<uint32_t>(png[offset + 1]) << 16) |
        (static_cast<uint32_t>(png[offset + 2]) << 8) | static_cast<uint32_t>(png[offset + 3]);
  };
  for (size_t offset = 8; offset + 12 <= png.size();) {
    const uint32_t length = read_big_endian_u32(offset);
    if (length > png.size() - offset - 12)
      return false;
    const size_t type_offset = offset + 4;
    const size_t data_offset = offset + 8;
    if (std::string(png.begin() + type_offset, png.begin() + type_offset + 4) == "IDAT" && length > 0) {
      std::fill(png.begin() + data_offset, png.begin() + data_offset + length, 0);
      set_big_endian_u32(&png, data_offset + length, png_crc32(png.data() + type_offset, length + 4));
      std::ofstream output(path, std::ios::binary | std::ios::trunc);
      output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
      return output.good();
    }
    offset += static_cast<size_t>(length) + 12;
  }
  return false;
}

bool add_png_pixel_offset(const fs::path& path, int32_t x, int32_t y) {
  std::ifstream input(path, std::ios::binary);
  std::vector<unsigned char> png((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
  if (png.size() < 33 || std::string(png.begin() + 12, png.begin() + 16) != "IHDR")
    return false;
  std::vector<unsigned char> chunk;
  append_big_endian_u32(&chunk, 9);
  chunk.insert(chunk.end(), {'o', 'F', 'F', 's'});
  append_big_endian_u32(&chunk, static_cast<uint32_t>(x));
  append_big_endian_u32(&chunk, static_cast<uint32_t>(y));
  chunk.push_back(0);
  append_big_endian_u32(&chunk, png_crc32(chunk.data() + 4, 13));
  png.insert(png.begin() + 33, chunk.begin(), chunk.end());
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return output.good();
}

void set_write_time(const fs::path& path, int seconds_after_base) {
  const auto base = fs::file_time_type::clock::now() - std::chrono::seconds(60);
  fs::last_write_time(path, base + std::chrono::seconds(seconds_after_base));
}

bool wait_for_test_marker(const fs::path& marker) {
  for (int attempt = 0; attempt < 500; ++attempt) {
    if (fs::exists(marker))
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

bool write_valid_stitching_artifacts(const fs::path& dir) {
  fs::create_directories(dir);
  if (!write_text_file(saved_state(dir) / "left.png", "left") ||
      !write_text_file(saved_state(dir) / "right.png", "right") ||
      !write_text_file(saved_state(dir) / "hm_project.pto", "p f1 w160 h32\n") ||
      !write_text_file(saved_state(dir) / "autooptimiser_out.pto", "p f1 w160 h32\n")) {
    return false;
  }

  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 96.0f, 0.0f)) {
    return false;
  }

  if (!write_remap_tiff(saved_state(dir) / "mapping_0000_x.tif", 64, 32) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0000_y.tif", 64, 32) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_x.tif", 64, 32) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_y.tif", 64, 32)) {
    return false;
  }
  cv::Mat seam(32, 160, CV_8U, cv::Scalar(0));
  seam.colRange(80, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 0, 0)) {
    return false;
  }
  if (!write_canvas_provenance(dir, /*max_output_width=*/0, /*width=*/160, /*height=*/32)) {
    return false;
  }

  set_write_time(saved_state(dir) / "left.png", 0);
  set_write_time(saved_state(dir) / "right.png", 0);
  set_write_time(saved_state(dir) / "hm_project.pto", 1);
  set_write_time(saved_state(dir) / "autooptimiser_out.pto", 2);
  for (const char* filename :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"}) {
    set_write_time(saved_state(dir) / filename, 3);
  }

  return true;
}

bool expect_configured(const fs::path& dir, bool expected, const std::string& label) {
  auto configured = hm::stitching::is_stitching_configured(dir.string());
  if (!configured.ok()) {
    std::cerr << label << ": unexpected status: " << configured.status() << std::endl;
    return false;
  }
  if (configured.value() != expected) {
    std::cerr << label << ": expected is_stitching_configured=" << expected << ", got " << configured.value()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_cleared_player_plan_invalidates_geometry(const fs::path& tmpdir) {
  for (bool selected : {false, true}) {
    const fs::path directory = tmpdir / (selected ? "cleared-player-plan" : "ordinary-player-provenance");
    if (!write_valid_stitching_artifacts(directory) ||
        !write_player_frame_canvas_provenance(directory, selected ? std::string(64, 'a') : "") ||
        !write_text_file(saved_state(directory) / "config.yaml", "stitching: {}\n"))
      return false;
    if (!expect_configured(
            directory,
            !selected,
            "clearing a selected frame plan must invalidate its geometry even without explicit algorithm overrides"))
      return false;
  }
  return true;
}

bool expect_manual_match_provenance(const fs::path& tmpdir) {
  for (int scenario = 0; scenario < 4; ++scenario) {
    const fs::path directory = tmpdir / ("manual-provenance-" + std::to_string(scenario));
    if (!write_valid_stitching_artifacts(directory) || !write_player_frame_canvas_provenance(directory, ""))
      return false;
    if (scenario != 0) {
      std::ifstream input(saved_state(directory) / "stitching_canvas_provenance");
      std::string text((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      text.replace(0, std::string("version=14").size(), "version=15");
      text.insert(text.find("control-point-filtering="), "manual-control-points=" + std::string(64, 'a') + "\n");
      if (!write_text_file(saved_state(directory) / "stitching_canvas_provenance", text))
        return false;
    }
    YAML::Node config;
    if (scenario == 0) {
      // The manual identity alone must engage compatibility checking, even
      // when every algorithm setting comes from an inherited layer.
      config["stitching"]["manual_control_points"] = std::string(64, 'a');
    } else {
      config["stitching"]["control_point_selection"] = "legacy";
      config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
      config["stitching"]["control_point_resolution"] = "native";
      config["stitching"]["mapping_backend"] = "nona";
      config["stitching"]["projection"] = "equirectangular";
      if (scenario != 3)
        config["stitching"]["manual_control_points"] = std::string(64, scenario == 1 ? 'a' : 'b');
    }
    if (!write_text_file(saved_state(directory) / "config.yaml", YAML::Dump(config)))
      return false;
    if (!expect_configured(
            directory, scenario == 1, "only the exact manual match identity may reuse the saved stitched geometry"))
      return false;
  }
  return true;
}

bool expect_manual_solver_uses_exact_union(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path game = tmpdir / "manual-solver";
  fs::create_directory(game);
  YAML::Node config = YAML::Load(
      "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
      "stitching: {control_point_matcher: superpoint-lightglue, control_point_execution_provider: cpu, mapping_backend: nona, projection: general-panini, run_autooptimizer: true, calibration_frame_count: 2}\n");
  if (!write_text_file(game / "left.mp4", "left") || !write_text_file(game / "right.mp4", "right"))
    return false;
  CalibrationMatchSet automatic;
  const auto context = CalibrationMatchSourceContext(config, game);
  if (!context.ok())
    return false;
  automatic.source_context = *context;
  for (int pair = 0; pair < 2; ++pair) {
    CalibrationMatchFrame frame;
    for (size_t camera = 0; camera < 2; ++camera) {
      frame.images[camera] = game / (std::to_string(pair) + (camera ? "-right.png" : "-left.png"));
      frame.sizes[camera] = {80, 60};
      frame.source_paths[camera] = (game / (camera ? "right.mp4" : "left.mp4")).string();
      frame.source_seconds[camera] = pair;
      if (!cv::imwrite(frame.images[camera].string(), cv::Mat(60, 80, CV_8UC3, cv::Scalar(40, 80, 120))))
        return false;
    }
    for (int index = 0; index < 12; ++index)
      frame.matches.push_back({{float(10 + index), float(20 + pair)}, {float(12 + index), float(21 + pair)}, 0.9f});
    automatic.frames.push_back(frame);
  }
  const auto original = PublishCalibrationMatches(game, automatic);
  if (!original.ok())
    return false;
  auto manual = LoadCalibrationMatches(game, *original);
  if (!manual.ok())
    return false;
  manual->manual = true;
  manual->automatic_fingerprint = *original;
  manual->fingerprint.clear();
  const auto published = PublishCalibrationMatches(game, *manual);
  if (!published.ok())
    return false;
  manual = LoadCalibrationMatches(game, *published);
  if (!manual.ok())
    return false;
  config["stitching"]["manual_control_points"] = *published;
  if (!write_text_file(saved_state(game) / "config.yaml", YAML::Dump(config)))
    return false;
  const fs::path generator = game / "pto-gen";
  const fs::path optimizer = game / "optimizer";
  if (!write_text_file(
          generator,
          "#!/bin/sh\ncat > hm_project.pto <<'PTO'\np f19 w80 h60 v180\ni w80 h60 f0 v100 n\"left.png\"\ni w80 h60 f0 v100 n\"right.png\"\n# control points\nPTO\n") ||
      !write_text_file(
          optimizer,
          "#!/bin/sh\nawk '/^c / {count++} END {print count}' hm_project.pto >> \"$HM_TEST_MANUAL_COUNT\"\nexit 1\n"))
    return false;
  ::chmod(generator.c_str(), 0700);
  ::chmod(optimizer.c_str(), 0700);
  const fs::path counts = game / "solver-counts";
  const pid_t child = ::fork();
  if (child == 0) {
    ::setenv("HM_FEATURE_MATCHER_CPU_ONNX_MODEL", "/missing/manual-must-not-load-a-matcher.onnx", 1);
    ::setenv("HM_MAX_CONTROL_POINTS", "10", 1);
    ::setenv("HM_PTO_GEN", generator.c_str(), 1);
    ::setenv("HM_AUTOOPTIMISER", optimizer.c_str(), 1);
    ::setenv("HM_TEST_MANUAL_COUNT", counts.c_str(), 1);
    NvBufSurfaceParams left{};
    NvBufSurfaceParams right{};
    std::vector<StitchingCalibrationFramePair> pairs(2, {hm::surface::Surface(&left), hm::surface::Surface(&right)});
    for (size_t pair = 0; pair < pairs.size(); ++pair) {
      pairs[pair].left_image = manual->frames[pair].images[0];
      pairs[pair].right_image = manual->frames[pair].images[1];
      pairs[pair].left_source = {manual->frames[pair].source_paths[0], double(pair)};
      pairs[pair].right_source = {manual->frames[pair].source_paths[1], double(pair)};
    }
    const auto result = configure_stitching(game.string(), pairs);
    std::ifstream input(counts);
    const std::string actual((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (result.ok() || actual != "24\n") {
      std::cerr << "Manual solver must receive all 24 points exactly once despite CP10 and missing model: " << result
                << "; counts=" << actual << '\n';
      ::_exit(1);
    }
    ::_exit(0);
  }
  if (child < 0)
    return false;
  int status = 0;
  return ::waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

bool expect_capture_plan_changes_abort_before_extraction(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path directory = tmpdir / "capture-plan-identity";
  fs::create_directories(directory);
  YAML::Node config;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  PlayerFrameObservation anchor;
  anchor.pair.timeline_pts_ns = 10 * kPlayerFrameSecond;
  for (size_t index = 0; index < 2; ++index) {
    const fs::path source = directory / (index ? "right.mp4" : "left.mp4");
    if (!write_text_file(source, "physical source fixture"))
      return false;
    const auto binding = BindPlayerFrameSource(source);
    if (!binding.ok())
      return false;
    plan.sources.push_back(*binding);
    anchor.pair.cameras[index] = {binding->path, anchor.pair.timeline_pts_ns, static_cast<uint32_t>(index), 0};
    config["game"]["videos"][index ? "right" : "left"].push_back(source.string());
    config["game"]["stitching"]["frame_offsets"][index ? "right" : "left"] = 0.0;
  }
  plan.selected.push_back(anchor);
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = std::to_string(anchor.pair.timeline_pts_ns);
  const auto context = player_frame_source_context(config, anchor.pair.timeline_pts_ns);
  if (!context.ok())
    return false;
  plan.context["source_context"] = *context;
  const auto captured_fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!captured_fingerprint.ok())
    return false;
  plan.context["detector_identity"] = "replacement-plan";
  const auto replacement_fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!replacement_fingerprint.ok() || *replacement_fingerprint == *captured_fingerprint)
    return false;
  plan.fingerprint = *replacement_fingerprint;

  // These surfaces intentionally have no pixels: every mismatch must be rejected
  // before a reader can perform any GPU readback or calibration can write PNGs.
  NvBufSurfaceParams left{};
  NvBufSurfaceParams right{};
  const std::vector<StitchingCalibrationFramePair> frame_pairs{
      {hm::surface::Surface(&left), hm::surface::Surface(&right)}};
  for (int change = 0; change < 3; ++change) {
    if (change == 1)
      config["stitching"].remove("calibration_frame_selection");
    else
      config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
    if (!write_text_file(saved_state(directory) / "config.yaml", YAML::Dump(config) + "\n"))
      return false;
    const auto status = change == 1
        ? configure_stitching(
              directory.string(), frame_pairs[0].left, frame_pairs[0].right, {}, {}, 0, *captured_fingerprint)
        : change == 2 ? configure_stitching(directory.string(), frame_pairs)
                      : configure_stitching(directory.string(), frame_pairs, {}, {}, 0, *captured_fingerprint);
    if (!absl::IsAborted(status) ||
        status.message().find("selection changed after frame capture began") == std::string::npos) {
      std::cerr << "Capture identity must reject "
                << (change == 0       ? "plan replacement"
                        : change == 1 ? "plan clearing"
                                      : "a newly added plan")
                << " without an invalidation owner: " << status << '\n';
      return false;
    }
  }
  return true;
}

bool expect_mapping_algorithm_changes_require_regeneration(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "mapping-algorithm-provenance";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  YAML::Node config;
  config["stitching"]["mapping_backend"] = "nona";
  config["stitching"]["projection"] = "cylindrical";
  config["stitching"]["control_point_resolution"] = "native";
  // Pin the matcher these synthetic provenance fixtures record, so this case
  // keeps exercising mapping changes rather than the shipped baseline default.
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n"))
    return false;
  if (!expect_configured(dir, false, "legacy provenance must not mask a selected projection"))
    return false;
  if (!write_canvas_provenance(
          dir,
          /*max_output_width=*/0,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/0,
          /*source_height=*/0,
          /*max_canvas_dimension=*/0,
          /*max_output_width_applied=*/false,
          /*max_canvas_dimension_applied=*/false,
          "nona",
          "cylindrical")) {
    return false;
  }
  auto first = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  if (!first.ok() || !first->artifact_lock)
    return false;
  hm::stitching::ValidatedStitchingArtifacts previous{
      .canvas_size = first->canvas_size,
      .generation_id = first->generation_id,
      .artifact_revision = first->artifact_revision,
      .content_validated = first->content_validated,
  };
  first->artifact_lock.reset();

  config["stitching"]["control_point_resolution"] = "2k";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "selecting 2K must invalidate artifacts without recorded resolution"))
    return false;
  config["stitching"]["control_point_resolution"] = "native";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, true, "native selection must retain compatible legacy calibration"))
    return false;
  auto historical = YAML::Clone(config);
  historical["stitching"].remove("control_point_selection");
  auto calibration = historical["hstream_ui"]["stitching_calibration"];
  calibration["status"] = "complete";
  calibration["invalidation_id"] = "original";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(historical) + "\n") ||
      !expect_configured(dir, true, "saved maps without a selection mode predate quality-coverage"))
    return false;
  auto launch = YAML::Clone(historical);
  const auto requested = YAML::Load("stitching: {control_point_selection: quality-coverage}");
  const auto changed = hm::stitching::materialize_control_point_selection(launch, requested);
  if (!changed.ok() || !*changed || !write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(launch) + "\n") ||
      !expect_configured(dir, false, "a baseline-valued launch must supersede historical legacy maps") ||
      !hm::stitching::restore_generated_control_point_selection(launch) || launch["stitching"]["control_point_selection"] ||
      !write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(launch) + "\n") ||
      !expect_configured(dir, true, "restoring the launch override must restore the legacy mode"))
    return false;
  calibration["backend_generation"]["invalidation_id"] = "original";
  calibration["backend_generation"]["control_point_selection"] = "quality-coverage";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(historical) + "\n") ||
      !expect_configured(dir, false, "a saved quality-coverage claim must reject legacy maps"))
    return false;
  historical["stitching"]["control_point_selection"] = "legacy";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(historical) + "\n") ||
      !expect_configured(dir, true, "an explicit legacy selection takes precedence over a generation claim"))
    return false;
  config["stitching"]["control_point_selection"] = "quality-coverage";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "new match selection must invalidate legacy automatic matches"))
    return false;
  config["stitching"]["control_point_selection"] = "legacy";

  YAML::Node fov_only_config;
  // Pin both algorithm settings the recorded provenance carries. Either one
  // left to inherit short-circuits compatibility on its own check before the
  // camera FOV comparison this case exists to prove is ever reached.
  fov_only_config["stitching"]["control_point_selection"] = "legacy";
  fov_only_config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  fov_only_config["stitching"]["control_point_resolution"] = "native";
  fov_only_config["stitching"]["camera_fov"]["horizontal_fov"] = 109.0;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(fov_only_config) + "\n") ||
      !expect_configured(dir, false, "a game-private source FOV-only override must invalidate existing maps")) {
    return false;
  }

  config["stitching"]["camera_config"] = "gopro-hero-11";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "a direct camera preset change must invalidate existing maps")) {
    return false;
  }
  config["stitching"]["camera_config"] = "gopro-mission-1";
  config["stitching"]["camera_fov"]["horizontal_fov"] = 109.0;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "a direct source horizontal FOV override must invalidate existing maps")) {
    return false;
  }
  config["stitching"].remove("camera_fov");

  config["stitching"]["projection"] = "general-panini";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n"))
    return false;
  auto projection_changed = hm::stitching::lock_preflight_stitching_artifacts(dir.string(), 0, previous);
  if (!projection_changed.ok() || projection_changed->artifact_lock ||
      !expect_configured(dir, false, "a direct YAML projection change must invalidate existing maps")) {
    return false;
  }

  config["stitching"]["projection_parameters"]["general-panini"].push_back(100);
  config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !write_canvas_provenance(
          dir,
          /*max_output_width=*/0,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/0,
          /*source_height=*/0,
          /*max_canvas_dimension=*/0,
          /*max_output_width_applied=*/false,
          /*max_canvas_dimension_applied=*/false,
          "nona",
          "general-panini",
          "100,0,0")) {
    return false;
  }
  auto parameter_baseline = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  if (!parameter_baseline.ok() || !parameter_baseline->artifact_lock)
    return false;
  parameter_baseline->artifact_lock.reset();
  config["stitching"]["projection_framing"]["auto_crop"] = true;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "a direct projection framing change must invalidate existing maps")) {
    return false;
  }
  config["stitching"]["projection_framing"]["auto_crop"] = false;
  config["stitching"]["projection_framing"]["rotation_degrees"] = YAML::Load("[0, -35, 3]");
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "camera-space leveling must invalidate maps with legacy default orientation")) {
    return false;
  }
  config["stitching"]["projection_framing"].remove("rotation_degrees");
  config["stitching"]["projection_framing"]["crop"] = YAML::Load("[0.02, 0.98, 0.54, 1]");
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "an explicit rink crop must invalidate maps with legacy full framing")) {
    return false;
  }
  config["stitching"]["projection_framing"].remove("crop");
  config["stitching"]["projection_parameters"]["general-panini"][0] = 120;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n") ||
      !expect_configured(dir, false, "a direct General Panini parameter change must invalidate existing maps")) {
    return false;
  }

  config["stitching"]["mapping_backend"] = "opencv-magsac";
  config["stitching"]["projection"] = "rectilinear";
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n"))
    return false;
  return expect_configured(dir, false, "a direct YAML mapping backend change must invalidate existing maps");
}

hm::stitching::StitchCameraOptics source_optics(double horizontal_fov, double vertical_fov) {
  hm::stitching::StitchCameraOptics optics;
  optics.horizontal_fov = horizontal_fov;
  optics.vertical_fov = vertical_fov;
  return optics;
}

// A valid game at `dir` whose canvas record names `recorded` as its two
// sources: the fixture's record, with them added as the canvas writer adds them.
bool write_canvas_with_source_records(const fs::path& dir, const hm::stitching::StitchInputCameras& recorded) {
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_canvas_provenance(dir, 0, 160, 32, 0, 0, 0, false, false, "nona", "cylindrical"))
    return false;
  std::ifstream input(saved_state(dir) / "stitching_canvas_provenance");
  std::vector<std::string> lines;
  for (std::string line; std::getline(input, line);)
    lines.push_back(line);
  if (lines.size() != 33 || lines[0] != "version=14")
    return false;
  lines[0] = "version=16";
  lines.insert(lines.end() - 1, "input-cameras=" + hm::stitching::SerializeStitchInputCameras(recorded));
  std::string text;
  for (const auto& line : lines)
    text += line + "\n";
  return write_text_file(saved_state(dir) / "stitching_canvas_provenance", text);
}

bool configure_source_records(const fs::path& dir, const hm::stitching::StitchInputCameras& cameras) {
  YAML::Node config;
  config["stitching"]["mapping_backend"] = "nona";
  config["stitching"]["projection"] = "cylindrical";
  config["stitching"]["control_point_resolution"] = "native";
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["input_cameras"] = hm::stitching::WriteStitchInputCameras(cameras);
  return write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config) + "\n");
}

// A link `name` of the game to a recording. With a producer, the game's
// inventory lists it as an input reference, and the directory it is in.
bool link_source(const fs::path& dir, const std::string& name, const fs::path& target, const char* producer) {
  fs::create_directories((dir / name).parent_path());
  fs::create_symlink(target, dir / name);
  return !producer ||
      (hm::game_storage::RegisterInput(dir, fs::path(name).parent_path(), producer).ok() &&
       hm::game_storage::RegisterInput(dir, name, producer).ok());
}

// A canvas made in one game and loaded in a game that is staged under names of
// its own: the canvas's record names each source by its recording's path in the
// first game, the staged configuration by a link the staged game lists as an
// input reference. The record is held to each source's own configured record.
bool expect_staged_source_links_keep_camera_provenance(const fs::path& tmpdir) {
  const fs::path recordings = tmpdir / "staged-source-recordings";
  fs::remove_all(recordings);
  fs::create_directories(recordings);
  if (!write_text_file(recordings / "GX01.MP4", "left recording") ||
      !write_text_file(recordings / "GX02.MP4", "right recording"))
    return false;
  const auto wide = source_optics(125.1, 70), narrow = source_optics(97.1, 60);
  const hm::stitching::StitchInputCameras recorded{{"GX01.MP4", wide}, {"GX02.MP4", narrow}};
  const std::array<std::string, 2> sources{
      "_hockeymon/hstream-ui/left/set/GX01.MP4", "_hockeymon/hstream-ui/right/set/GX02.MP4"};
  const auto stage = [&](const fs::path& dir, const char* producer) {
    return write_canvas_with_source_records(dir, recorded) &&
        link_source(dir, sources[0], recordings / "GX01.MP4", producer) &&
        link_source(dir, sources[1], recordings / "GX02.MP4", producer);
  };
  const fs::path dir = tmpdir / "staged-source-links";
  if (!stage(dir, "source-staging"))
    return false;
  // Under the recorded names themselves the comparison is the one it was.
  if (!configure_source_records(dir, recorded) ||
      !expect_configured(dir, true, "a canvas keeps its own sources' records") ||
      !configure_source_records(dir, {{"GX01.MP4", wide}, {"GX02.MP4", wide}}) ||
      !expect_configured(dir, false, "a changed record under the recorded names must regenerate the canvas"))
    return false;
  if (!configure_source_records(dir, {{sources[0], wide}, {sources[1], narrow}}) ||
      !expect_configured(dir, true, "listed links to the recorded sources must keep the canvas") ||
      !configure_source_records(dir, {{sources[0], narrow}, {sources[1], wide}}) ||
      !expect_configured(dir, false, "two records exchanged between the staged sources must regenerate the canvas") ||
      !configure_source_records(dir, {{sources[0], wide}, {sources[1], wide}}) ||
      !expect_configured(dir, false, "one staged source's changed record must regenerate the canvas"))
    return false;
  const fs::path unlisted = tmpdir / "staged-source-links-unlisted";
  return stage(unlisted, nullptr) && configure_source_records(unlisted, {{sources[0], wide}, {sources[1], narrow}}) &&
      expect_configured(unlisted, false, "links nobody registered as inputs must regenerate the canvas");
}

// A canvas record whose names the game itself has is that game's own, and is
// compared by name whatever answers to those names elsewhere. A main window's
// import keeps a link `camN/<file>` to each recording, and the place the
// recordings are in can hold the same two names the other way round: two
// cards with one file name, the second camera imported first. Read above the
// recordings, each recorded name would be the other source's file, and two
// exchanged records would pass for the canvas's own.
bool expect_own_source_names_compare_by_name(const fs::path& tmpdir) {
  const fs::path footage = tmpdir / "crossed-import-footage";
  fs::remove_all(footage);
  fs::create_directories(footage / "cam1");
  fs::create_directories(footage / "cam2");
  if (!write_text_file(footage / "cam1/X.MP4", "the first card") ||
      !write_text_file(footage / "cam2/X.MP4", "the second card"))
    return false;
  const auto wide = source_optics(125.1, 70), narrow = source_optics(97.1, 60);
  const hm::stitching::StitchInputCameras recorded{{"cam1/X.MP4", wide}, {"cam2/X.MP4", narrow}};
  const fs::path dir = tmpdir / "crossed-import";
  if (!write_canvas_with_source_records(dir, recorded) ||
      !link_source(dir, "cam1/X.MP4", footage / "cam2/X.MP4", "hstream-ui") ||
      !link_source(dir, "cam2/X.MP4", footage / "cam1/X.MP4", "hstream-ui"))
    return false;
  return configure_source_records(dir, recorded) &&
      expect_configured(dir, true, "a canvas keeps its own sources' records under an import's links") &&
      configure_source_records(dir, {{"cam1/X.MP4", wide}, {"cam2/X.MP4", wide}}) &&
      expect_configured(dir, false, "one changed record under the game's own names must regenerate the canvas") &&
      configure_source_records(dir, {{"cam1/X.MP4", narrow}, {"cam2/X.MP4", wide}}) &&
      expect_configured(dir, false, "two records exchanged under the game's own names must regenerate the canvas");
}

bool expect_akaze_profile_changes_require_regeneration(const fs::path& tmpdir) {
  constexpr const char* kProfileA = R"({
    "left_uniforms":{"width":7680,"height":4320,"fx":4975.75,"fy":4983.25,"cx":3824.5,"cy":2173.5,"d":[0.217,0.103,0.205,0.112]},
    "right_uniforms":{"width":7680,"height":4320,"fx":4975.75,"fy":4983.25,"cx":3824.5,"cy":2173.5,"d":[0.217,0.103,0.205,0.112]}
  })";
  constexpr const char* kProfileB = R"({
    "left_uniforms":{"width":7680,"height":4320,"fx":4976.75,"fy":4983.25,"cx":3824.5,"cy":2173.5,"d":[0.217,0.103,0.205,0.112]},
    "right_uniforms":{"width":7680,"height":4320,"fx":4975.75,"fy":4983.25,"cx":3824.5,"cy":2173.5,"d":[0.217,0.103,0.205,0.112]}
  })";
  YAML::Node config;
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "akaze-hamming";
  config["stitching"]["mapping_backend"] = "opencv-magsac";
  config["stitching"]["projection"] = "rectilinear";

  const auto write_akaze_provenance = [&](const fs::path& dir, const std::string& fingerprint) {
    return write_canvas_provenance(
        dir,
        /*max_output_width=*/0,
        /*width=*/160,
        /*height=*/32,
        /*source_width=*/0,
        /*source_height=*/0,
        /*max_canvas_dimension=*/0,
        /*max_output_width_applied=*/false,
        /*max_canvas_dimension_applied=*/false,
        "opencv-magsac",
        "rectilinear",
        "none",
        {},
        "akaze-hamming",
        fingerprint);
  };

  const fs::path added = tmpdir / "akaze-profile-added";
  if (!write_valid_stitching_artifacts(added) ||
      !write_text_file(saved_state(added) / "config.yaml", YAML::Dump(config) + "\n") ||
      !write_akaze_provenance(added, "absent") ||
      !expect_configured(added, true, "AKAZE artifacts without an optional profile must remain usable") ||
      !write_text_file(added / "left_calibration.json", kProfileA) ||
      !expect_configured(added, false, "adding an AKAZE lens profile must invalidate existing maps")) {
    return false;
  }

  const fs::path changed = tmpdir / "akaze-profile-changed";
  if (!write_valid_stitching_artifacts(changed) ||
      !write_text_file(saved_state(changed) / "config.yaml", YAML::Dump(config) + "\n") ||
      !write_text_file(changed / "left_calibration.json", kProfileA)) {
    return false;
  }
  const auto loaded = hm::stitching::load_akaze_matching_calibration(changed);
  const auto reflected = hm::stitching::load_akaze_matching_calibration(changed, {{{true, false}, {false, true}}});
  if (!loaded.ok() || !reflected.ok() || !loaded->left || !loaded->right || !reflected->left || !reflected->right ||
      reflected->left->cx != loaded->left->resolution.width - 1 - loaded->left->cx ||
      reflected->left->cy != loaded->left->cy || reflected->right->cx != loaded->right->cx ||
      reflected->right->cy != loaded->right->resolution.height - 1 - loaded->right->cy)
    return false;
  if (!loaded.ok() || !loaded->source_profile_fingerprint.has_value() ||
      !write_akaze_provenance(changed, "sha256:" + *loaded->source_profile_fingerprint) ||
      !expect_configured(changed, true, "matching AKAZE profile provenance must be reusable") ||
      !write_text_file(changed / "left_calibration.json", kProfileB) ||
      !expect_configured(changed, false, "editing an AKAZE lens profile must invalidate existing maps")) {
    return false;
  }

  const fs::path removed = tmpdir / "akaze-profile-removed";
  if (!write_valid_stitching_artifacts(removed) ||
      !write_text_file(saved_state(removed) / "config.yaml", YAML::Dump(config) + "\n") ||
      !write_text_file(removed / "left_calibration.json", kProfileA)) {
    return false;
  }
  const auto removed_loaded = hm::stitching::load_akaze_matching_calibration(removed);
  if (!removed_loaded.ok() || !removed_loaded->source_profile_fingerprint.has_value() ||
      !write_akaze_provenance(removed, "sha256:" + *removed_loaded->source_profile_fingerprint) ||
      !expect_configured(removed, true, "matching AKAZE profile provenance must be reusable before removal")) {
    return false;
  }
  fs::remove(removed / "left_calibration.json");
  return expect_configured(removed, false, "removing an AKAZE lens profile must invalidate existing maps");
}

bool expect_backend_choice_reader_preserves_document() {
  YAML::Node config(YAML::NodeType::Map);
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["mapping_backend"] = "nona";
  config["stitching"]["projection"] = "general-panini";
  config["stitching"]["run_autooptimizer"] = true;
  config["stitching"]["projection_parameters"]["general-panini"].push_back(100);
  config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  config["stitching"]["projection_parameters"]["general-panini"].push_back(0);
  config["unrelated"]["preserved"] = "value";
  const std::string before = YAML::Dump(config);
  auto choices = hm::stitching::read_stitching_backend_choices(config);
  const bool matches = choices.ok() && choices->control_point_matcher == "superpoint-lightglue" &&
      choices->mapping_backend == "nona" && choices->projection == "general-panini" && choices->run_autooptimizer &&
      choices->projection_parameters == std::vector<double>({100.0, 0.0, 0.0});
  if (!matches || YAML::Dump(config) != before) {
    std::cerr << "backend choice reader must resolve the complete tuple without mutating its YAML document: "
              << choices.status() << std::endl;
    return false;
  }
  return true;
}

bool run_configured_child(
    const fs::path& dir,
    const std::string& max_dimension,
    bool allow_oversized,
    bool expected,
    const std::string& label) {
  const pid_t pid = fork();
  if (pid < 0) {
    std::cerr << label << ": fork failed" << std::endl;
    return false;
  }
  if (pid == 0) {
    if (allow_oversized) {
      setenv("HM_ALLOW_OVERSIZED_LIVE_STITCH", "1", /*overwrite=*/1);
    } else {
      unsetenv("HM_ALLOW_OVERSIZED_LIVE_STITCH");
    }
    setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", max_dimension.c_str(), /*overwrite=*/1);
    _exit(expect_configured(dir, expected, label) ? 0 : 1);
  }

  int status = 0;
  if (waitpid(pid, &status, 0) != pid) {
    std::cerr << label << ": waitpid failed" << std::endl;
    return false;
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    std::cerr << label << ": child failed with status " << status << std::endl;
    return false;
  }
  return true;
}

bool run_scoreboard_selector_env_child(const fs::path& tmpdir) {
  const fs::path game_dir = tmpdir / "scoreboard-disabled-game";
  fs::create_directories(game_dir);
  setenv("HM_NO_SCOREBOARD", "1", /*overwrite=*/1);
  const auto native_status = hm::stitching::configure_scoreboard(game_dir.string());
  unsetenv("HM_NO_SCOREBOARD");
  if (!native_status.ok() || !hm::stitching::is_scoreboard_configured(game_dir.string())) {
    std::cerr << "native disabled scoreboard configuration failed: " << native_status << std::endl;
    return false;
  }
  const YAML::Node polygon =
      YAML::LoadFile((saved_state(game_dir) / "config.yaml").string())["rink"]["scoreboard"]["perspective_polygon"];
  for (size_t index = 0; index < 4; ++index) {
    if (!polygon[index].IsSequence() || polygon[index][0].as<int>() != 0 || polygon[index][1].as<int>() != 0) {
      std::cerr << "native disabled scoreboard sentinel is invalid" << std::endl;
      return false;
    }
  }
  return true;
}

bool expect_dependency_invalidation_report(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stale_dependency_report";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    std::cerr << "dependency invalidation report: failed to write test artifacts" << std::endl;
    return false;
  }
  set_write_time(saved_state(dir) / "hm_project.pto", -10);

  std::ostringstream captured;
  std::streambuf* old_cout = std::cout.rdbuf(captured.rdbuf());
  std::streambuf* old_cerr = std::cerr.rdbuf(captured.rdbuf());
  auto configured = hm::stitching::is_stitching_configured(dir.string());
  std::cout.rdbuf(old_cout);
  std::cerr.rdbuf(old_cerr);

  if (!configured.ok()) {
    std::cerr << "dependency invalidation report: unexpected status " << configured.status() << std::endl;
    return false;
  }
  if (configured.value()) {
    std::cerr << "dependency invalidation report: stale artifacts reported as configured" << std::endl;
    return false;
  }

  const std::string output = captured.str();
  const std::vector<std::string> expected = {
      "Dependency violations found at level(s): 1",
      "Dependency invalidation tree:",
      "hm_project.pto [invalid]",
      "oldest output",
      "is older than dependency",
      "autooptimiser_out.pto [invalidated downstream]",
      "mapping_0000.tif,mapping_0000_x.tif,mapping_0000_y.tif",
      "[invalidated downstream]",
      "depends on invalid upstream item",
  };
  for (const auto& needle : expected) {
    if (output.find(needle) == std::string::npos) {
      std::cerr << "dependency invalidation report: missing \"" << needle << "\" in output:\n" << output << std::endl;
      return false;
    }
  }
  return true;
}

bool expect_clean_preserves_selected_inputs(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path dir = tmpdir / "clean-selected-inputs";
  fs::create_directories(dir);
  YAML::Node config;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  PlayerFrameObservation anchor;
  for (size_t camera = 0; camera < 2; ++camera) {
    const fs::path source = dir / (camera ? "right.mp4" : "left.mp4");
    if (!write_text_file(source, "source") ||
        !write_text_file(saved_state(dir) / (camera ? "right.png" : "left.png"), "input"))
      return false;
    const auto bound = BindPlayerFrameSource(source);
    if (!bound.ok())
      return false;
    plan.sources.push_back(*bound);
    anchor.pair.cameras[camera] = {bound->path, 0, static_cast<uint32_t>(camera), 0};
    config["game"]["videos"][camera ? "right" : "left"].push_back(bound->path);
    config["game"]["stitching"]["frame_offsets"][camera ? "right" : "left"] = camera ? 0.0 : 3.0;
  }
  plan.selected.push_back(anchor);
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  const auto source_context = player_frame_source_context(config, 0);
  if (!source_context.ok())
    return false;
  plan.context["source_context"] = *source_context;
  plan.context["decode_anchor_ns"] = "0";
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return false;
  plan.fingerprint = *fingerprint;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  const fs::path saved_inputs = saved_state(dir) / "player-frame-inputs" / plan.fingerprint;
  fs::create_directories(saved_inputs);
  if (!write_text_file(saved_inputs / "retained-input", "bundle") ||
      !write_text_file(saved_state(dir) / "seam_file.png", "stale") ||
      !write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config)))
    return false;
  const auto cleaned = clean_stitching_artifacts(dir.string());
  const YAML::Node saved = YAML::LoadFile((saved_state(dir) / "config.yaml").string());
  if (!cleaned.ok() || fs::exists(saved_state(dir) / "seam_file.png") || !fs::exists(saved_state(dir) / "left.png") ||
      !fs::exists(saved_state(dir) / "right.png") || !fs::exists(saved_inputs / "retained-input") ||
      saved["game"]["stitching"]["frame_offsets"]["left"].as<double>(-1) != 3.0 ||
      saved["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>("") != plan.fingerprint ||
      !validate_player_frame_selection_sources(saved).ok()) {
    std::cerr << "Full cleanup must retain the selected input bundle and its synchronized source identity: " << cleaned
              << '\n';
    return false;
  }

  // A legacy YAML round-trip reformatted one field of a saved plan, which a retained bundle can
  // prove. Only a command-line cleaner reads such a plan against its bundle: it repairs the plan
  // in the document it publishes, and without the bundle it refuses, whatever its scope. The
  // cleanup that the desktop, the web adapter and Play call treats the plan as before: a full
  // cleanup refuses it, and one from the control points does not read it.
  plan.context["output_rotation_degrees"] = "0.000000";
  const auto legacy_fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!legacy_fingerprint.ok())
    return false;
  plan.fingerprint = *legacy_fingerprint;
  auto selection = PlayerFrameSelectionPlanYaml(plan);
  selection["context"]["output_rotation_degrees"] = "0.0";
  config["stitching"]["calibration_frame_selection"] = selection;
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  const std::string legacy = YAML::Dump(config);
  const fs::path config_path = saved_state(dir) / "config.yaml", seam = saved_state(dir) / "seam_file.png";
  struct Legacy {
    bool from_control_points;
    bool standalone;
    bool cleans;
    const char* degrees;
  };
  const auto legacy_cleanups = [&](const char* bundle, std::initializer_list<Legacy> expected) {
    for (const auto& [from_control_points, standalone, cleans, degrees] : expected) {
      if (!write_text_file(config_path, legacy) || !write_text_file(seam, "stale"))
        return false;
      // The other programs pass no fourth argument, so neither do their rows.
      const auto status = standalone
          ? (from_control_points ? clean_stitching_artifacts_from_control_points(dir.string(), "", nullptr, true)
                                 : clean_stitching_artifacts(dir.string(), "", nullptr, true))
          : (from_control_points ? clean_stitching_artifacts_from_control_points(dir.string())
                                 : clean_stitching_artifacts(dir.string()));
      const auto after = YAML::LoadFile(config_path.string());
      const auto saved_degrees =
          after["stitching"]["calibration_frame_selection"]["context"]["output_rotation_degrees"].as<std::string>("");
      if (status.ok() != cleans || fs::exists(seam) == cleans || saved_degrees != degrees ||
          (!cleans && read_file_bytes(config_path) != legacy)) {
        std::cerr << "A legacy frame selection " << bundle << ": " << (standalone ? "a command-line" : "a caller's")
                  << (from_control_points ? " cleanup from the control points" : " full cleanup") << " gave " << status
                  << " and saved " << saved_degrees << '\n';
        return false;
      }
    }
    return true;
  };
  if (!legacy_cleanups(
          "without its bundle",
          {{false, false, false, "0.0"},
           {true, false, true, "0.0"},
           {false, true, false, "0.0"},
           {true, true, false, "0.0"}}))
    return false;
  const fs::path image = dir / "selected.png";
  if (!cv::imwrite(image.string(), cv::Mat(4, 8, CV_8UC3, cv::Scalar::all(120))) ||
      !PublishPlayerFrameInputs(dir, plan, {{image, image}}).ok())
    return false;
  return legacy_cleanups(
      "with its bundle",
      {{false, false, false, "0.0"},
       {true, false, true, "0.0"},
       {false, true, true, "0.000000"},
       {true, true, true, "0.000000"}});
}

bool expect_clean_preserves_unrelated_config(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "clean_config_preservation";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_text_file(
          saved_state(dir) / "config.yaml",
          R"(keep:
  nested: preserved
game:
  name: preservation-test
  stitching:
    frame_offsets: [1, 2]
stitching:
  control_points: [[1, 2], [3, 4]]
rink:
  stitched_output_generation: stale-generation
  scoreboard:
    perspective_polygon: [[0, 0], [1, 1]]
)")) {
    return false;
  }

  const auto status = hm::stitching::clean_stitching_artifacts(dir.string());
  if (!status.ok()) {
    std::cerr << "config preservation: cleaning failed: " << status << std::endl;
    return false;
  }

  const YAML::Node config = YAML::LoadFile((saved_state(dir) / "config.yaml").string());
  if (!config["keep"] || config["keep"]["nested"].as<std::string>("") != "preserved" || !config["game"] ||
      config["game"]["name"].as<std::string>("") != "preservation-test") {
    std::cerr << "config preservation: unrelated keys were changed:\n" << config << std::endl;
    return false;
  }
  const bool retained_scoreboard_clear = config["rink"].IsMap() && config["rink"].size() == 1 &&
      config["rink"]["scoreboard"].IsMap() && config["rink"]["scoreboard"].size() == 1 &&
      config["rink"]["scoreboard"]["perspective_polygon"].IsNull();
  if (config["stitching"] || config["game"]["stitching"] || (config["rink"] && !retained_scoreboard_clear)) {
    std::cerr << "config preservation: cleanable keys remain:\n" << config << std::endl;
    return false;
  }
  return true;
}

bool expect_control_point_clean_preserves_upstream_dependencies(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "control_point_clean_dependencies";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) || !write_text_file(saved_state(dir) / "s.png", "stitched") ||
      !write_text_file(saved_state(dir) / "rink_mask_0.png", "mask") ||
      !write_text_file(saved_state(dir) / "matches.png", "matches") ||
      !write_text_file(
          saved_state(dir) / "config.yaml",
          R"(game:
  videos:
    left: [cam1/GX010001.MP4]
    right: [cam2/GX010002.MP4]
  stitching:
    frame_offsets:
      left: 3
      right: 0
stitching:
  control_points: [[1, 2], [3, 4]]
rink:
  stitched_output_generation: stale-control-point-generation
  scoreboard:
    perspective_polygon: [[0, 0], [1, 1]]
hstream_ui:
  stitching_calibration:
    control_points: 750
    status: pending
    stale_from: features
    artifacts_invalidated: false
    invalidation_id: current-clean
)")) {
    return false;
  }

  const auto superseded =
      hm::stitching::clean_stitching_artifacts_from_control_points(dir.string(), "delayed-stale-clean");
  if (superseded.code() != absl::StatusCode::kAborted || !fs::exists(saved_state(dir) / "hm_project.pto") ||
      !fs::exists(saved_state(dir) / "mapping_0000.tif")) {
    std::cerr << "superseded cleanup deleted a newer artifact generation: " << superseded << std::endl;
    return false;
  }

  const auto cleanup_before = hm::stitching::is_stitching_invalidation_cleanup_applied(dir.string(), "current-clean");
  if (!cleanup_before.ok() || cleanup_before.value()) {
    std::cerr << "current cleanup state was not revalidated before cleaning: " << cleanup_before.status() << std::endl;
    return false;
  }

  const auto status = hm::stitching::clean_stitching_artifacts_from_control_points(dir.string(), "current-clean");
  if (!status.ok()) {
    std::cerr << "control-point dependency clean failed: " << status << std::endl;
    return false;
  }
  const YAML::Node config = YAML::LoadFile((saved_state(dir) / "config.yaml").string());
  const bool upstream_preserved = fs::exists(saved_state(dir) / "left.png") &&
      fs::exists(saved_state(dir) / "right.png") && config["game"]["videos"]["left"] &&
      config["game"]["videos"]["right"] && config["game"]["stitching"]["frame_offsets"];
  const bool retained_scoreboard_clear = config["rink"].IsMap() && config["rink"].size() == 1 &&
      config["rink"]["scoreboard"].IsMap() && config["rink"]["scoreboard"].size() == 1 &&
      config["rink"]["scoreboard"]["perspective_polygon"].IsNull();
  const bool downstream_removed = !fs::exists(saved_state(dir) / "hm_project.pto") &&
      !fs::exists(saved_state(dir) / "autooptimiser_out.pto") && !fs::exists(saved_state(dir) / "mapping_0000.tif") &&
      !fs::exists(saved_state(dir) / "mapping_0001.tif") && !fs::exists(saved_state(dir) / "matches.png") &&
      !fs::exists(saved_state(dir) / "s.png") && !fs::exists(saved_state(dir) / "rink_mask_0.png") &&
      !config["stitching"] && (!config["rink"] || retained_scoreboard_clear);
  const YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
  if (!upstream_preserved || !downstream_removed || !calibration || calibration["control_points"].as<int>(0) != 750 ||
      calibration["stale_from"].as<std::string>("") != "features") {
    std::cerr << "control-point clean did not preserve the dependency boundary:\n" << config << std::endl;
    return false;
  }
  YAML::Node precleaned = YAML::Clone(config);
  precleaned["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
  const auto published = hm::stitching::publish_game_config(dir, YAML::Dump(precleaned) + "\n");
  const auto cleanup_after = hm::stitching::is_stitching_invalidation_cleanup_applied(dir.string(), "current-clean");
  if (!published.ok() || !cleanup_after.ok() || !cleanup_after.value()) {
    std::cerr << "completed cleanup state was not revalidated: publish=" << published
              << " validation=" << cleanup_after.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_clean_preserves_live_output(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path game = tmpdir / "clean-live-output";
  if (!write_valid_stitching_artifacts(game))
    return false;
  const fs::path config_path = saved_state(game) / "config.yaml";
  const fs::path seam = saved_state(game) / "seam_file.png";
  const std::string original_seam = read_file_bytes(seam);
  {
    auto lock = HuginProject::RecoverAndLock(game);
    if (!lock.ok())
      return false;
    const auto hugin = HuginProject::GenerationId(game, **lock);
    if (!hugin.ok())
      return false;
    const auto output = stitched_output_generation_id(*hugin, 0, 160, 32);
    if (!output.ok())
      return false;
    YAML::Node config;
    config["rink"]["stitched_output_generation"] = *output;
    auto state = config["hstream_ui"]["stitching_calibration"];
    state["invalidation_id"] = "clean-owner";
    state["status"] = "pending";
    if (!write_text_file(config_path, YAML::Dump(config)))
      return false;
  }
  // A live rotation obtains its authorization after the caller's cleanup preflight.
  const auto live = authorize_live_stitched_output_rotation(game.string(), 9.0, "live-rotation");
  if (!live.ok() || live->pending_generation.empty())
    return false;
  const std::string authorized_config = read_file_bytes(config_path);
  // A live authorization is none to retire: the reconciliation a launch runs when it loads the
  // game reports no change, and writes nothing. The comment would not survive a write.
  const std::string commented = authorized_config + "# as saved\n";
  if (!write_text_file(config_path, commented))
    return false;
  const auto reconciled = reconcile_inactive_live_stitched_output_authorization(game.string());
  if (!reconciled.ok() || *reconciled || read_file_bytes(config_path) != commented) {
    std::cerr << "Reconciling a live output changed it or wrote the game's settings: " << reconciled.status() << '\n';
    return false;
  }
  if (!write_text_file(config_path, authorized_config))
    return false;
  // The desktop and the web adapter clean with the default; the two command-line cleaners ask for more.
  for (auto clean : {clean_stitching_artifacts, clean_stitching_artifacts_from_control_points}) {
    for (const bool standalone : {false, true}) {
      size_t removed = 1;
      const auto status = clean(game.string(), "clean-owner", &removed, standalone);
      if (!absl::IsAborted(status) || removed || read_file_bytes(config_path) != authorized_config ||
          read_file_bytes(seam) != original_seam) {
        std::cerr << "Cleanup changed a live output or its authorization: " << status << '\n';
        return false;
      }
    }
  }
  if (!rollback_live_stitched_output_rotation(game.string(), live->pending_generation, live->authorization_id).ok())
    return false;
  const auto before_cancel = read_file_bytes(config_path);
  // The caller reads a pending view. A rotation can still authorize the retained Hugin output.
  auto config = YAML::Load(before_cancel);
  auto pending_view = config["hstream_ui"]["stitching_calibration"];
  pending_view["reframe"]["desired_owner"] = "clean-owner";
  pending_view["artifacts_invalidated"] = true;
  if (!write_text_file(config_path, YAML::Dump(config)))
    return false;
  const auto rotation = authorize_live_stitched_output_rotation(game.string(), 9.0, "view-rotation");
  if (!rotation.ok() || rotation->pending_generation.empty())
    return false;
  const auto live_view = read_file_bytes(config_path);
  const auto cancel_live = CancelStitchingReframeIntent(game, pending_view);
  if (!absl::IsAborted(cancel_live.status()) || read_file_bytes(config_path) != live_view ||
      read_file_bytes(seam) != original_seam) {
    std::cerr << "Cancelling a saved view changed a live output: " << cancel_live.status() << '\n';
    return false;
  }
  if (!rollback_live_stitched_output_rotation(game.string(), rotation->pending_generation, rotation->authorization_id)
           .ok())
    return false;
  const auto cancelled = CancelStitchingReframeIntent(game, pending_view);
  if (!cancelled.ok() || !cancelled->has_value() || HasStitchingReframeIntent(**cancelled))
    return false;
  // Older saves only recorded a generation, without granting a live writer authority.
  auto legacy = YAML::LoadFile(config_path.string());
  legacy["rink"]["stitched_output_pending_generation"] = live->pending_generation;
  if (!write_text_file(config_path, YAML::Dump(legacy)) ||
      !clean_stitching_artifacts(game.string(), "clean-owner").ok() || fs::exists(seam))
    return false;
  // An authorization whose owner is not a live process holds no caller's cleanup back either:
  // an identity from before the boot was recorded, and a process of this boot that is gone.
  const auto self = current_live_stitched_output_owner_process();
  if (!self.ok())
    return false;
  const std::string this_boot = self->substr(self->find(':', self->find(':') + 1));
  for (const std::string owner : {std::string("999999999:1"), "999999999:1" + this_boot}) {
    auto abandoned = YAML::Clone(legacy);
    abandoned["rink"]["stitched_output_pending_authorization_id"] = "abandoned";
    abandoned["rink"]["stitched_output_pending_owner_process"] = owner;
    for (const bool standalone : {false, true}) {
      if (!write_text_file(seam, "seam") || !write_text_file(config_path, YAML::Dump(abandoned)))
        return false;
      const auto status = clean_stitching_artifacts(game.string(), "clean-owner", nullptr, standalone);
      if (!status.ok() || fs::exists(seam)) {
        std::cerr << "Cleanup was held back by an authorization whose owner " << owner
                  << " is no live process: " << status << '\n';
        return false;
      }
    }
  }
  // A record that names an authorization and no generation cannot be told live from abandoned:
  // no caller's cleanup goes on past it.
  auto unreadable = YAML::Clone(legacy);
  unreadable["rink"].remove("stitched_output_pending_generation");
  unreadable["rink"]["stitched_output_pending_authorization_id"] = "unreadable";
  for (const bool standalone : {false, true}) {
    if (!write_text_file(seam, "seam") || !write_text_file(config_path, YAML::Dump(unreadable)))
      return false;
    const auto before = read_file_bytes(config_path);
    const auto status = clean_stitching_artifacts(game.string(), "clean-owner", nullptr, standalone);
    if (status.ok() || !fs::exists(seam) || read_file_bytes(config_path) != before) {
      std::cerr << "Cleanup went on past a pending-output record without its generation: " << status << '\n';
      return false;
    }
  }
  return true;
}

// yaml-cpp turns a sequence into a map at the first key written to it, and a scalar cannot hold one.
// Neither may cost the artifacts, whichever caller cleans.
bool expect_clean_requires_a_map(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path game = tmpdir / "clean-not-a-map";
  if (!write_valid_stitching_artifacts(game))
    return false;
  const fs::path config_path = saved_state(game) / "config.yaml";
  const fs::path seam = saved_state(game) / "seam_file.png";
  const std::string original_seam = read_file_bytes(seam);
  for (const std::string document : {"[broken]\n", "- {a: 1}\n- b\n", "settings\n"}) {
    if (!write_text_file(config_path, document))
      return false;
    for (auto clean : {clean_stitching_artifacts, clean_stitching_artifacts_from_control_points}) {
      for (const bool standalone : {false, true}) {
        size_t removed = 1;
        const auto status = clean(game.string(), "", &removed, standalone);
        if (!absl::IsInvalidArgument(status) || removed || read_file_bytes(config_path) != document ||
            read_file_bytes(seam) != original_seam) {
          std::cerr << "Cleanup accepted a configuration that is not a map: " << status << '\n';
          return false;
        }
      }
    }
  }
  // A file with no document in it is a game without settings.
  return write_text_file(config_path, "# No game overrides\n") && clean_stitching_artifacts(game.string()).ok() &&
      !fs::exists(seam);
}

// A game without private settings has none after a cleanup either: only a document the cleanup
// read is published again.
bool expect_clean_creates_no_config(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path game = tmpdir / "clean-without-settings";
  const fs::path config_path = saved_state(game) / "config.yaml";
  const fs::path seam = saved_state(game) / "seam_file.png";
  for (auto clean : {clean_stitching_artifacts, clean_stitching_artifacts_from_control_points}) {
    for (const bool standalone : {false, true}) {
      if (!write_text_file(seam, "seam") || fs::exists(config_path))
        return false;
      size_t removed = 0;
      const auto status = clean(game.string(), "", &removed, standalone);
      if (!status.ok() || removed != 1 || fs::exists(seam) || fs::exists(config_path)) {
        std::cerr << "Cleanup of a game without settings failed or created them: " << status << '\n';
        return false;
      }
    }
  }
  return true;
}

// The two scopes by the files they remove: every stitch artifact, or everything but the
// synchronized inputs. A file of the game's state that is no stitch artifact stays.
bool expect_clean_removes_its_scope(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path game = tmpdir / "clean-scope";
  const std::vector<std::string> artifacts{
      "hm_project.pto",
      "autooptimiser_out.pto",
      "candidate.pto",
      "mapping_0000.tif",
      "mapping_0001.tiff",
      "stitching_canvas_provenance",
      kStitchGenerationArtifact,
      "panorama.tif",
      kPanoramaCropMaskArtifact,
      "seam_file.png",
      "matches.png",
      "keypoints.png",
      "s.png",
      "rink_mask_0.png"};
  const std::vector<std::string> inputs{"left.png", "right.png"};
  const std::vector<std::string> others{"rink-map.yaml", "left.jpg"};
  bool from_control_points = false;
  for (auto clean : {clean_stitching_artifacts, clean_stitching_artifacts_from_control_points}) {
    for (const auto* names : {&artifacts, &inputs, &others}) {
      for (const auto& name : *names) {
        if (!write_text_file(saved_state(game) / name, "file"))
          return false;
      }
    }
    size_t removed = 0;
    const auto status = clean(game.string(), "", &removed, false);
    std::string wrong;
    for (const auto& name : artifacts)
      wrong += fs::exists(saved_state(game) / name) ? " kept " + name : "";
    for (const auto& name : inputs)
      wrong += fs::exists(saved_state(game) / name) != from_control_points ? " wrong for " + name : "";
    for (const auto& name : others)
      wrong += fs::exists(saved_state(game) / name) ? "" : " removed " + name;
    if (!status.ok() || removed != artifacts.size() + (from_control_points ? 0 : inputs.size()) || !wrong.empty()) {
      std::cerr << "Cleanup " << (from_control_points ? "from the control points" : "of everything")
                << " did not remove its scope and count it:" << wrong << ", " << removed << " removed, " << status
                << '\n';
      return false;
    }
    from_control_points = true;
  }
  return true;
}

bool expect_clean_waits_for_transaction_locks(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "clean_locking";
  fs::remove_all(dir);
  fs::create_directories(dir);
  std::ofstream(saved_state(dir) / "config.yaml") << "unrelated: true\n";

  auto expect_wait = [&](auto held_lock, const char* message) {
    if (!held_lock.ok())
      return false;
    std::atomic<bool> finished{false};
    absl::Status clean_status;
    std::thread cleaner([&]() {
      clean_status = hm::stitching::clean_stitching_artifacts(dir.string());
      finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const bool waited = !finished.load();
    held_lock->reset();
    cleaner.join();
    if (!waited || !clean_status.ok()) {
      std::cerr << message << ": waited=" << waited << " status=" << clean_status << std::endl;
      return false;
    }
    return true;
  };

  if (!expect_wait(hm::stitching::HuginProject::RecoverAndLock(dir), "clean must wait for the Hugin lock"))
    return false;
  return expect_wait(
      hm::stitching::GameConfigTransactionLock::Acquire(dir), "clean must wait for the config/rink transaction lock");
}

bool expect_canvas_size_waits_for_hugin_lock(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "canvas_size_locking";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f)) {
    return false;
  }

  auto held_lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!held_lock.ok())
    return false;
  std::atomic<bool> finished{false};
  absl::Status canvas_status;
  size_t canvas_width = 0;
  size_t canvas_height = 0;
  std::thread reader([&]() {
    auto canvas = hm::stitching::stitching_canvas_size(dir.string());
    canvas_status = canvas.status();
    if (canvas.ok()) {
      canvas_width = canvas->width;
      canvas_height = canvas->height;
    }
    finished = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool waited = !finished.load();
  held_lock->reset();
  reader.join();
  if (!waited || !canvas_status.ok() || canvas_width != 96 || canvas_height != 32) {
    std::cerr << "canvas sizing must hold the Hugin artifact lock: waited=" << waited << " status=" << canvas_status
              << " size=" << canvas_width << 'x' << canvas_height << std::endl;
    return false;
  }
  return true;
}

bool expect_doubled_canvas_limits(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "doubled_canvas_limits";
  fs::create_directories(dir);
  // Placement-only checks exercise pixel limits without allocating a full panorama.
  const auto check = [&](int width, int height, bool allowed) {
    if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 1, 1, 0.0f, 0.0f) ||
        !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 1, 1, width - 1, height - 1))
      return false;
    const auto canvas = hm::stitching::stitching_canvas_size(dir.string());
    if (allowed)
      return canvas.ok() && canvas->width == static_cast<size_t>(width) &&
          canvas->height == static_cast<size_t>(height);
    return absl::IsResourceExhausted(canvas.status());
  };
  if (!check(19695, 12460, true) || !check(65536, 1, true) || !check(65537, 1, false) || !check(16384, 16384, true) ||
      !check(16384, 16385, false)) {
    std::cerr << "canvas limits must admit the 245MP rink and reject extents above the doubled bounds" << std::endl;
    return false;
  }
  return true;
}

bool expect_wide_control_masks_reload(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "wide_control_masks";
  fs::create_directories(dir);
  for (const std::string index : {"0000", "0001"}) {
    if (!write_mapping_tiff(
            saved_state(dir) / ("mapping_" + index + ".tif"), 40000, 2, index == "0000" ? 0 : 25536, 0) ||
        !write_remap_tiff(saved_state(dir) / ("mapping_" + index + "_x.tif"), 40000, 2) ||
        !write_remap_tiff(saved_state(dir) / ("mapping_" + index + "_y.tif"), 40000, 2))
      return false;
  }
  cv::Mat seam(2, 65536, CV_8UC1, cv::Scalar(0));
  seam.colRange(32768, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !hm::stitching::HuginProject::ValidateAndNormalizeSeam(saved_state(dir) / "seam_file.png", 65536, 2).ok())
    return false;
  hm::pano::ControlMasks masks(saved_state(dir).string());
  if (!masks.is_valid() || masks.canvas_width() != 65536 || masks.canvas_height() != 2) {
    std::cerr << "hm-cupano must load remaps and seams at the doubled dimension limit" << std::endl;
    return false;
  }
  return true;
}

bool expect_legacy_seam_generation_rejects_oversized_tiff(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "oversized_legacy_tiff";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 65537, 1, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 1, 1, 0.0f, 0.0f)) {
    return false;
  }
  setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", /*overwrite=*/1);
  const auto status = hm::stitching::maybe_create_default_seam_file(dir.string());
  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  if (!absl::IsResourceExhausted(status) || fs::exists(saved_state(dir) / "seam_file.png")) {
    std::cerr << "oversized legacy TIFF must fail before seam allocation: " << status << std::endl;
    return false;
  }

  const fs::path oversized_file_dir = tmpdir / "oversized_legacy_tiff_file";
  fs::remove_all(oversized_file_dir);
  fs::create_directories(oversized_file_dir);
  if (!write_mapping_tiff(saved_state(oversized_file_dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(oversized_file_dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f) ||
      ::truncate((saved_state(oversized_file_dir) / "mapping_0000.tif").c_str(), 2LL * 1024LL * 1024LL * 1024LL + 1) !=
          0) {
    return false;
  }
  setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", /*overwrite=*/1);
  const auto oversized_file_status = hm::stitching::maybe_create_default_seam_file(oversized_file_dir.string());
  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  if (!absl::IsResourceExhausted(oversized_file_status) ||
      fs::exists(saved_state(oversized_file_dir) / "seam_file.png")) {
    std::cerr << "oversized legacy TIFF file must fail bounded preflight before parser access: "
              << oversized_file_status << std::endl;
    return false;
  }
  return true;
}

bool expect_canvas_constraint_checks_reject_oversized_artifacts(const fs::path& tmpdir) {
  const auto rejects = [](const fs::path& dir) {
    auto lock = hm::stitching::lock_canvas_constraint_artifacts(dir);
    if (!lock.ok())
      return false;
    const auto metadata = hm::stitching::check_canvas_constraint_metadata_locked(dir, /*max_output_width=*/0);
    const auto full = hm::stitching::check_canvas_constraint_locked(dir, /*max_output_width=*/0);
    lock->reset();
    const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/0);
    const auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string(), /*max_output_width=*/0);
    return absl::IsResourceExhausted(metadata.status()) && absl::IsResourceExhausted(full.status()) &&
        absl::IsResourceExhausted(configured.status()) && absl::IsResourceExhausted(load.status());
  };

  const fs::path oversized_tiff = tmpdir / "oversized_canvas_check_tiff";
  fs::remove_all(oversized_tiff);
  if (!write_valid_stitching_artifacts(oversized_tiff) ||
      ::truncate((saved_state(oversized_tiff) / "mapping_0000.tif").c_str(), 2LL * 1024LL * 1024LL * 1024LL + 1) != 0 ||
      !rejects(oversized_tiff)) {
    std::cerr << "canvas compatibility checks must reject oversized TIFFs before parser access" << std::endl;
    return false;
  }

  const fs::path oversized_seam = tmpdir / "oversized_canvas_check_seam";
  fs::remove_all(oversized_seam);
  if (!write_valid_stitching_artifacts(oversized_seam) ||
      ::truncate((saved_state(oversized_seam) / "seam_file.png").c_str(), 512LL * 1024LL * 1024LL + 1) != 0 ||
      !rejects(oversized_seam)) {
    std::cerr << "canvas compatibility checks must reject oversized seams before parser access" << std::endl;
    return false;
  }
  return true;
}

bool expect_hard_seam_generation_requires_opt_in(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "hard_seam_opt_in";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f)) {
    return false;
  }

  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto disabled = hm::stitching::maybe_create_default_seam_file(dir.string());
  if (!absl::IsFailedPrecondition(disabled) ||
      std::string(disabled.message()).find("HM_ALLOW_HARD_SEAM_FALLBACK=1") == std::string::npos ||
      fs::exists(saved_state(dir) / "seam_file.png")) {
    std::cerr << "hard seam must fail closed without explicit opt-in: " << disabled << std::endl;
    return false;
  }

  setenv("HM_ALLOW_HARD_SEAM_FALLBACK", "1", /*overwrite=*/1);
  const auto enabled = hm::stitching::maybe_create_default_seam_file(dir.string());
  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  if (!enabled.ok() || !fs::is_regular_file(saved_state(dir) / "seam_file.png")) {
    std::cerr << "hard seam opt-in must permit fallback generation: " << enabled << std::endl;
    return false;
  }
  return true;
}

bool expect_cropped_enblend_seam_is_normalized(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "cropped_enblend_seam";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f)) {
    return false;
  }
  cv::Mat seam(30, 90, CV_8U, cv::Scalar(0));
  seam.colRange(45, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 0, 0)) {
    return false;
  }

  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto status = hm::stitching::maybe_create_default_seam_file(dir.string());
  const cv::Mat preserved = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  cv::Mat expected;
  cv::copyMakeBorder(seam, expected, 0, 2, 0, 6, cv::BORDER_REPLICATE);
  if (!status.ok() || preserved.size() != cv::Size(96, 32) || cv::norm(preserved, expected, cv::NORM_INF) != 0) {
    std::cerr << "cropped enblend seam within the mapping canvas must be normalized: " << status << std::endl;
    return false;
  }
  return true;
}

bool expect_origin_zero_cropped_enblend_seam_is_scaled_for_cap(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "origin_zero_cropped_enblend_seam_cap";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f)) {
    return false;
  }
  cv::Mat seam(30, 90, CV_8U, cv::Scalar(0));
  seam.colRange(45, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 0, 0)) {
    return false;
  }

  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto status = hm::stitching::maybe_create_default_seam_file(dir.string(), /*max_output_width=*/48);
  const cv::Mat preserved = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  cv::Mat scaled;
  cv::resize(seam, scaled, cv::Size(45, 15), 0.0, 0.0, cv::INTER_NEAREST);
  cv::Mat expected;
  cv::copyMakeBorder(scaled, expected, 0, 1, 0, 3, cv::BORDER_REPLICATE);
  if (!status.ok() || preserved.size() != cv::Size(48, 16) || cv::norm(preserved, expected, cv::NORM_INF) != 0) {
    std::cerr << "origin-zero cropped enblend seam must be scaled and padded for capped stitching: " << status
              << std::endl;
    return false;
  }
  return true;
}

bool expect_effective_size_offset_seam_is_not_scaled_again(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "effective_size_offset_seam_cap";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 40, 16, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 40, 16, 40.0f, 0.0f)) {
    return false;
  }
  if (!write_remap_tiff(saved_state(dir) / "mapping_0000_x.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0000_y.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_x.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_y.tif", 40, 16)) {
    return false;
  }
  if (!write_canvas_provenance(
          dir,
          /*max_output_width=*/80,
          /*width=*/80,
          /*height=*/16,
          /*source_width=*/160,
          /*source_height=*/32,
          /*max_canvas_dimension=*/0,
          /*max_output_width_applied=*/true)) {
    return false;
  }
  cv::Mat seam(16, 80, CV_8U, cv::Scalar(0));
  seam.colRange(40, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 0, 0)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/80);
  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto status = hm::stitching::maybe_create_default_seam_file(dir.string(), /*max_output_width=*/80);
  const cv::Mat preserved = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  if (!configured.ok() || !*configured || !status.ok() || preserved.size() != seam.size() ||
      cv::norm(preserved, seam, cv::NORM_INF) != 0) {
    std::cerr << "effective-size capped seam with oFFs origin must not be scaled a second time: configured="
              << configured.status() << " status=" << status << std::endl;
    return false;
  }
  return true;
}

bool expect_runtime_validation_normalizes_cropped_seam(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "runtime_validation_cropped_seam";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  cv::Mat seam(30, 150, CV_8U, cv::Scalar(0));
  seam.colRange(75, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 5, 1)) {
    return false;
  }

  auto preflight = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  const cv::Mat after_preflight = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  if (!preflight.ok() || !preflight->artifact_lock || after_preflight.size() != seam.size()) {
    std::cerr << "artifact preflight must validate cropped seam layout without normalizing its payload: "
              << preflight.status() << std::endl;
    return false;
  }
  preflight->artifact_lock.reset();

  auto artifacts = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  const cv::Mat normalized = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  if (!artifacts.ok() || !artifacts->artifact_lock || artifacts->canvas_size.width != 160 ||
      artifacts->canvas_size.height != 32 || artifacts->load_snapshot || normalized.size() != cv::Size(160, 32)) {
    std::cerr << "runtime artifact validation must normalize a valid cropped seam: " << artifacts.status() << std::endl;
    return false;
  }
  artifacts->artifact_lock.reset();

  const fs::path stale_snapshot = saved_state(dir) / ".hstream-control-mask-snapshot-stale";
  fs::create_directory(stale_snapshot);
  std::ofstream(stale_snapshot / "mapping_0000.tif", std::ios::binary) << "stale";
  std::ofstream(stale_snapshot / "left.png", std::ios::binary) << "stale validation input";
  const fs::path visible_user_directory = saved_state(dir) / "hstream-control-mask-snapshot-ABC123";
  fs::create_directory(visible_user_directory);
  std::ofstream(visible_user_directory / "notes.txt") << "operator-owned\n";
  const fs::path fake_marker_target = dir / "operator-marker-target";
  std::ofstream(fake_marker_target) << "2\n";
  fs::create_symlink(fake_marker_target, visible_user_directory / "journal_version");
  const fs::path visible_user_file = saved_state(dir) / "hstream-control-mask-snapshot-DEF456";
  std::ofstream(visible_user_file) << "operator-owned\n";
  const fs::path visible_user_symlink = saved_state(dir) / "hstream-control-mask-snapshot-GHI789";
  fs::create_symlink(visible_user_file, visible_user_symlink);
  auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  if (!load.ok() || !load->artifact_lock || !load->load_snapshot || fs::exists(stale_snapshot) ||
      !fs::exists(visible_user_directory / "notes.txt") ||
      !fs::is_symlink(visible_user_directory / "journal_version") || !fs::is_regular_file(visible_user_file) ||
      !fs::is_symlink(visible_user_symlink) ||
      !fs::is_regular_file(load->load_snapshot->directory() / "mapping_0000_x.tif") ||
      !load->load_snapshot->verify().ok()) {
    std::cerr << "loader validation must retain a private stable artifact snapshot: " << load.status() << std::endl;
    return false;
  }
  const fs::path interrupted_snapshot = load->load_snapshot->directory();
  ::setenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY", "1", 1);
  load->load_snapshot.reset();
  ::unsetenv("HM_TEST_TRANSACTION_CLEANUP_INTERRUPT_AFTER_ENTRY");
  load->artifact_lock.reset();
  if (!fs::is_regular_file(interrupted_snapshot / "journal_version")) {
    std::cerr << "interrupted snapshot destruction must retain its ownership marker" << std::endl;
    return false;
  }
  auto resumed_load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  if (!resumed_load.ok() || !resumed_load->artifact_lock || !resumed_load->load_snapshot ||
      fs::exists(interrupted_snapshot)) {
    std::cerr << "snapshot lifecycle cleanup must resume an interrupted marker-last removal: " << resumed_load.status()
              << std::endl;
    return false;
  }
  load = std::move(resumed_load);
  const fs::path pinned_mapping = saved_state(dir) / "mapping_0000_x.tif";
  const fs::path replacement_mapping = dir / "replacement-mapping-after-pin.tif";
  std::error_code replacement_error;
  fs::copy_file(pinned_mapping, replacement_mapping, fs::copy_options::overwrite_existing, replacement_error);
  if (!replacement_error)
    fs::remove(pinned_mapping, replacement_error);
  if (!replacement_error)
    fs::create_symlink(replacement_mapping, pinned_mapping, replacement_error);
  if (replacement_error || load->load_snapshot->verify().ok()) {
    std::cerr << "loader validation must reject a control-mask path replaced after descriptor pinning" << std::endl;
    return false;
  }
  const fs::path snapshot_directory = load->load_snapshot->directory();
  load->load_snapshot.reset();
  if (fs::exists(snapshot_directory)) {
    std::cerr << "stable artifact snapshot must be removed when its loader releases it" << std::endl;
    return false;
  }
  return true;
}

bool expect_preflight_snapshot_is_reused_only_for_same_generation(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "validated_snapshot_generation";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }

  auto first = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  if (!first.ok() || !first->artifact_lock) {
    std::cerr << "validated snapshot fixture must pass initial validation: " << first.status() << std::endl;
    return false;
  }
  const hm::stitching::ValidatedStitchingArtifacts snapshot{
      .canvas_size = first->canvas_size,
      .generation_id = first->generation_id,
      .artifact_revision = first->artifact_revision,
      .content_validated = first->content_validated,
      .max_output_width = 0,
      .max_canvas_dimension = hm::stitching::live_stitch_max_canvas_dimension(),
  };
  first->artifact_lock.reset();

  auto reused = hm::stitching::lock_preflight_stitching_artifacts(dir.string(), 0, snapshot);
  const bool same_generation_reused = reused.ok() && reused->artifact_lock &&
      reused->generation_id == snapshot.generation_id && reused->canvas_size.width == snapshot.canvas_size.width &&
      reused->canvas_size.height == snapshot.canvas_size.height;
  if (reused.ok())
    reused->artifact_lock.reset();

  hm::stitching::ValidatedStitchingArtifacts unreliable_snapshot = snapshot;
  ++unreliable_snapshot.canvas_size.width;
  setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto unreliable = hm::stitching::lock_preflight_stitching_artifacts(dir.string(), 0, unreliable_snapshot);
  unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  const bool unreliable_snapshot_rejected = unreliable.ok() && unreliable->artifact_lock &&
      unreliable->canvas_size.width == first->canvas_size.width &&
      unreliable->canvas_size.height == first->canvas_size.height;
  if (unreliable.ok())
    unreliable->artifact_lock.reset();

  set_write_time(saved_state(dir) / "left.png", 4);
  auto stale_inputs = hm::stitching::lock_preflight_stitching_artifacts(dir.string(), 0, snapshot);
  const bool stale_inputs_rejected = stale_inputs.ok() && !stale_inputs->artifact_lock;
  set_write_time(saved_state(dir) / "left.png", 0);

  cv::Mat seam(32, 160, CV_8U, cv::Scalar(255));
  const fs::path replacement = dir / "replacement_seam.png";
  if (!cv::imwrite(replacement.string(), seam)) {
    return false;
  }
  fs::rename(replacement, saved_state(dir) / "seam_file.png");
  auto replaced = hm::stitching::lock_preflight_stitching_artifacts(dir.string(), 0, snapshot);
  const bool replacement_revalidated = replaced.ok() && replaced->artifact_lock &&
      replaced->generation_id != snapshot.generation_id && replaced->artifact_revision != snapshot.artifact_revision &&
      !replaced->content_validated;
  if (replaced.ok())
    replaced->artifact_lock.reset();
  if (!same_generation_reused || !unreliable_snapshot_rejected || !stale_inputs_rejected || !replacement_revalidated) {
    std::cerr << "validated snapshots must be reused only while the exact artifact generation and dependencies are "
                 "unchanged: "
              << replaced.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_canvas_provenance_invalidates_cap_changes(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "canvas_provenance_cap_changes";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 40, 16, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 40, 16, 40.0f, 0.0f) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0000_x.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0000_y.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_x.tif", 40, 16) ||
      !write_remap_tiff(saved_state(dir) / "mapping_0001_y.tif", 40, 16) ||
      !write_canvas_provenance(
          dir,
          /*max_output_width=*/80,
          /*width=*/80,
          /*height=*/16,
          /*source_width=*/160,
          /*source_height=*/32,
          /*max_canvas_dimension=*/0,
          /*max_output_width_applied=*/true)) {
    return false;
  }
  cv::Mat seam(16, 80, CV_8U, cv::Scalar(0));
  seam.colRange(40, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam)) {
    return false;
  }

  const auto configured_at_generation_cap = hm::stitching::is_stitching_configured(dir.string(), 80);
  const auto configured_at_larger_cap = hm::stitching::is_stitching_configured(dir.string(), 160);
  const auto configured_at_auto = hm::stitching::is_stitching_configured(dir.string(), 0);
  if (!configured_at_generation_cap.ok() || !*configured_at_generation_cap || !configured_at_larger_cap.ok() ||
      *configured_at_larger_cap || !configured_at_auto.ok() || *configured_at_auto) {
    std::cerr << "canvas provenance must invalidate capped artifacts when the configured cap changes" << std::endl;
    return false;
  }
  return true;
}

bool expect_nonbinding_cap_changes_reuse_artifacts(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "nonbinding_canvas_provenance_cap_changes";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_canvas_provenance(
          dir,
          /*max_output_width=*/8192,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/160,
          /*source_height=*/32,
          /*max_canvas_dimension=*/0,
          /*max_output_width_applied=*/false)) {
    return false;
  }

  const auto configured_at_smaller_nonbinding_cap = hm::stitching::is_stitching_configured(dir.string(), 7000);
  const auto configured_at_auto = hm::stitching::is_stitching_configured(dir.string(), 0);
  if (!configured_at_smaller_nonbinding_cap.ok() || !*configured_at_smaller_nonbinding_cap ||
      !configured_at_auto.ok() || !*configured_at_auto) {
    std::cerr << "nonbinding output-width changes must reuse the published mapping generation" << std::endl;
    return false;
  }
  return true;
}

bool expect_missing_provenance_requires_migration(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "missing_canvas_provenance";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  fs::remove(saved_state(dir) / "stitching_canvas_provenance");
  const auto configured = hm::stitching::is_stitching_configured(dir.string(), 0);
  const auto regeneration = hm::stitching::stitching_artifacts_require_canvas_regeneration(dir.string(), 0);
  if (!configured.ok() || *configured || !regeneration.ok() || !*regeneration) {
    std::cerr << "provenance-less artifacts must receive a one-time migration regeneration" << std::endl;
    return false;
  }
  return true;
}

bool expect_changed_applied_live_limit_requires_regeneration(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "changed_applied_live_limit";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_canvas_provenance(
          dir,
          /*max_output_width=*/0,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/320,
          /*source_height=*/64,
          /*max_canvas_dimension=*/160,
          /*max_output_width_applied=*/false,
          /*max_canvas_dimension_applied=*/true)) {
    return false;
  }
  unsetenv("HM_ALLOW_OVERSIZED_LIVE_STITCH");
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "160", /*overwrite=*/1);
  const auto configured_at_generation_limit = hm::stitching::is_stitching_configured(dir.string(), 0);
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "320", /*overwrite=*/1);
  const auto configured_at_relaxed_limit = hm::stitching::is_stitching_configured(dir.string(), 0);
  unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
  if (!configured_at_generation_limit.ok() || !*configured_at_generation_limit || !configured_at_relaxed_limit.ok() ||
      *configured_at_relaxed_limit) {
    std::cerr << "changing an applied live canvas limit must regenerate maps at the newly available size" << std::endl;
    return false;
  }
  return true;
}

bool expect_live_canvas_limit_policy() {
  unsetenv("HM_ALLOW_OVERSIZED_LIVE_STITCH");
  unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
  const auto default_limit = hm::stitching::live_stitch_max_canvas_dimension();
#if defined(HSTREAM_ENABLE_JETSON_CANVAS_LIMIT) && defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  const bool default_ok = default_limit == 8192;
#else
  const bool default_ok = !default_limit.has_value();
#endif
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "4096", /*overwrite=*/1);
  const auto explicit_limit = hm::stitching::live_stitch_max_canvas_dimension();
  setenv("HM_ALLOW_OVERSIZED_LIVE_STITCH", "1", /*overwrite=*/1);
  const auto bypassed_limit = hm::stitching::live_stitch_max_canvas_dimension();
  unsetenv("HM_ALLOW_OVERSIZED_LIVE_STITCH");
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "4096junk", /*overwrite=*/1);
  const auto malformed_limit = hm::stitching::live_stitch_max_canvas_dimension();
  unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
  if (!default_ok || explicit_limit != 4096 || bypassed_limit.has_value() || malformed_limit != default_limit) {
    std::cerr << "live canvas limits must honor the build opt-in and explicit environment precedence" << std::endl;
    return false;
  }
  return true;
}

bool expect_superseded_constraints_reuse_artifacts(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "superseded_canvas_constraints";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_canvas_provenance(
          dir,
          /*max_output_width=*/300,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/320,
          /*source_height=*/64,
          /*max_canvas_dimension=*/160,
          /*max_output_width_applied=*/true,
          /*max_canvas_dimension_applied=*/true)) {
    return false;
  }
  unsetenv("HM_ALLOW_OVERSIZED_LIVE_STITCH");
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "160", /*overwrite=*/1);
  const auto configured_with_smaller_superseded_cap = hm::stitching::is_stitching_configured(dir.string(), 240);
  const auto configured_with_auto_cap = hm::stitching::is_stitching_configured(dir.string(), 0);
  auto reusable_check = hm::stitching::lock_canvas_regeneration_check(dir.string(), 240);
  const bool reusable_check_ok = reusable_check.ok() && reusable_check->artifacts_compatible &&
      !reusable_check->requires_regeneration && reusable_check->artifact_lock;
  if (reusable_check.ok())
    reusable_check->artifact_lock.reset();
  const fs::path committed_transaction = saved_state(dir) / ".hstream-stitch-committed";
  const fs::path unprepared_transaction = saved_state(dir) / ".hstream-stitch-unprepared";
  std::error_code transaction_error;
  fs::create_directory(committed_transaction, transaction_error);
  const bool wrote_committed_transaction =
      !transaction_error && write_text_file(committed_transaction / "state", "COMMITTED\n");
  transaction_error.clear();
  fs::create_directory(unprepared_transaction, transaction_error);
  auto lightweight_reusable_check = hm::stitching::try_lock_canvas_constraint_check(dir, 240);
  const bool lightweight_reusable_check_ok = lightweight_reusable_check.ok() &&
      lightweight_reusable_check->artifacts_compatible && !lightweight_reusable_check->requires_regeneration &&
      lightweight_reusable_check->artifact_lock && wrote_committed_transaction && !transaction_error &&
      !fs::exists(committed_transaction) && !fs::exists(unprepared_transaction);
  if (lightweight_reusable_check.ok())
    lightweight_reusable_check->artifact_lock.reset();
  if (!write_canvas_provenance(
          dir,
          /*max_output_width=*/160,
          /*width=*/160,
          /*height=*/32,
          /*source_width=*/320,
          /*source_height=*/64,
          /*max_canvas_dimension=*/160,
          /*max_output_width_applied=*/true,
          /*max_canvas_dimension_applied=*/true)) {
    unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
    return false;
  }
  setenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION", "320", /*overwrite=*/1);
  const auto configured_with_relaxed_tied_limit = hm::stitching::is_stitching_configured(dir.string(), 160);
  unsetenv("HM_MAX_LIVE_STITCH_EGL_DIMENSION");
  if (!reusable_check_ok || !lightweight_reusable_check_ok || !configured_with_smaller_superseded_cap.ok() ||
      !*configured_with_smaller_superseded_cap || !configured_with_auto_cap.ok() || !*configured_with_auto_cap ||
      !configured_with_relaxed_tied_limit.ok() || !*configured_with_relaxed_tied_limit) {
    std::cerr << "constraints superseded by an unchanged effective scale must reuse the published maps" << std::endl;
    return false;
  }
  return true;
}

bool expect_stale_mapping_dependencies_invalidate_canvas_cache(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stale_mapping_canvas_cache";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  set_write_time(saved_state(dir) / "left.png", 4);
  const auto regeneration = hm::stitching::stitching_artifacts_require_canvas_regeneration(dir.string(), 0);
  if (!regeneration.ok() || !*regeneration) {
    std::cerr << "stale existing mapping dependencies must invalidate canvas-relative rink caches" << std::endl;
    return false;
  }
  return true;
}

bool expect_canvas_regeneration_check_retains_generation_lock(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "canvas_regeneration_generation_lock";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  auto check = hm::stitching::lock_canvas_regeneration_check(dir.string(), /*max_output_width=*/80);
  if (!check.ok() || check->artifacts_compatible || !check->requires_regeneration || !check->artifact_lock) {
    return false;
  }
  std::atomic<bool> finished{false};
  absl::Status lock_status;
  std::thread publisher([&]() {
    auto publication_lock = hm::stitching::HuginProject::RecoverAndLock(dir);
    lock_status = publication_lock.status();
    finished = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const bool waited = !finished.load();
  check->artifact_lock.reset();
  publisher.join();
  if (!waited || !lock_status.ok()) {
    std::cerr << "canvas cache invalidation must retain its reviewed Hugin generation" << std::endl;
    return false;
  }
  return true;
}

bool expect_width_cap_marks_native_canvas_for_regeneration(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "width_cap_canvas_regeneration";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  const auto requires_regeneration =
      hm::stitching::stitching_artifacts_require_canvas_regeneration(dir.string(), /*max_output_width=*/80);
  if (!requires_regeneration.ok() || !*requires_regeneration) {
    std::cerr << "a width cap below the published canvas must invalidate canvas-relative rink data: "
              << requires_regeneration.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_native_over_cap_mappings_are_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "native_over_cap_mappings";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  cv::Mat seam(16, 80, CV_8U, cv::Scalar(0));
  seam.colRange(40, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 0, 0)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/80);
  if (!configured.ok() || *configured) {
    std::cerr << "native over-cap mapping artifacts must be regenerated for capped stitching: " << configured.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_mismatched_capped_seam_is_rejected(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "mismatched_capped_seam";
  fs::remove_all(dir);
  fs::create_directories(dir);
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0000.tif", 64, 32, 0.0f, 0.0f) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 64, 32, 32.0f, 0.0f)) {
    return false;
  }
  cv::Mat seam(20, 60, CV_8U, cv::Scalar(0));
  seam.colRange(30, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam)) {
    return false;
  }

  unsetenv("HM_ALLOW_HARD_SEAM_FALLBACK");
  const auto status = hm::stitching::maybe_create_default_seam_file(dir.string(), /*max_output_width=*/48);
  const cv::Mat preserved = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  if (!absl::IsFailedPrecondition(status) || preserved.size() != seam.size() ||
      cv::norm(preserved, seam, cv::NORM_INF) != 0) {
    std::cerr << "mismatched capped seam must be rejected without being scaled again: " << status << std::endl;
    return false;
  }
  return true;
}

bool expect_mismatched_capped_seam_is_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "mismatched_capped_seam_configured";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  cv::Mat seam(20, 60, CV_8U, cv::Scalar(0));
  seam.colRange(30, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/80);
  if (!configured.ok() || *configured) {
    std::cerr << "mismatched capped seam must make capped stitching artifacts unconfigured: " << configured.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_stale_capped_seam_is_not_configured_when_uncapped(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stale_capped_seam_uncapped";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  cv::Mat seam(20, 80, CV_8U, cv::Scalar(0));
  seam.colRange(40, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/0);
  if (!configured.ok() || *configured) {
    std::cerr << "stale capped seam must make uncapped stitching artifacts unconfigured: " << configured.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_uniform_seam_is_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "uniform_seam_configured";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  cv::Mat seam(32, 160, CV_8U, cv::Scalar(255));
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), seam)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/0);
  auto preflight = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  const bool preflight_accepts_layout = preflight.ok() && preflight->artifact_lock;
  if (preflight.ok())
    preflight->artifact_lock.reset();
  auto authoritative = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  const bool authoritative_rejects_content = !authoritative.ok() || !authoritative->artifact_lock;
  if (authoritative.ok())
    authoritative->artifact_lock.reset();
  auto lightweight = hm::stitching::try_lock_canvas_constraint_check(dir, /*max_output_width=*/0);
  const bool lightweight_rejects = lightweight.ok() && !lightweight->artifacts_compatible &&
      lightweight->requires_regeneration && lightweight->artifact_lock;
  if (lightweight.ok())
    lightweight->artifact_lock.reset();
  auto metadata_lock = hm::stitching::try_lock_canvas_constraint_artifacts(dir);
  const auto metadata = metadata_lock.ok() && *metadata_lock
      ? hm::stitching::check_canvas_constraint_metadata_locked(dir, /*max_output_width=*/0)
      : absl::StatusOr<hm::stitching::CanvasConstraintCompatibility>(
            metadata_lock.ok() ? absl::UnavailableError("artifact lock unavailable") : metadata_lock.status());
  const bool metadata_accepts_layout =
      metadata.ok() && metadata->artifacts_compatible && !metadata->requires_regeneration;
  if (metadata_lock.ok())
    metadata_lock->reset();
  if (!configured.ok() || *configured || !preflight_accepts_layout || !authoritative_rejects_content ||
      !lightweight_rejects || !metadata_accepts_layout) {
    std::cerr << "uniform same-size seam must be deferred by metadata preflight and rejected by authoritative checks: "
              << configured.status() << " / " << metadata.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_corrupt_idat_is_rejected_without_crashing(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "corrupt_idat_canvas_check";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) || !corrupt_png_idat_with_valid_crc(saved_state(dir) / "seam_file.png"))
    return false;

  auto preflight = hm::stitching::lock_preflight_stitching_artifacts(dir.string());
  const bool preflight_accepts_layout = preflight.ok() && preflight->artifact_lock;
  if (preflight.ok())
    preflight->artifact_lock.reset();
  auto authoritative = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  const bool authoritative_rejects_content = !authoritative.ok() || !authoritative->artifact_lock;
  if (authoritative.ok())
    authoritative->artifact_lock.reset();
  auto lightweight = hm::stitching::try_lock_canvas_constraint_check(dir, /*max_output_width=*/0);
  const bool rejected = lightweight.ok() && !lightweight->artifacts_compatible && lightweight->requires_regeneration &&
      lightweight->artifact_lock;
  if (lightweight.ok())
    lightweight->artifact_lock.reset();
  if (!preflight_accepts_layout || !authoritative_rejects_content || !rejected) {
    std::cerr
        << "corrupt PNG IDAT must be deferred by preflight and rejected by authoritative checks without crashing: "
        << lightweight.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_missing_placement_tiff_is_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "missing_placement_configured";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_mapping_tiff_without_position(saved_state(dir) / "mapping_0001.tif", 64, 32)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/0);
  if (!configured.ok() || *configured) {
    std::cerr << "missing TIFF placement tags must make stitching artifacts unconfigured: " << configured.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_mismatched_remap_headers_are_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "mismatched_remap_headers_configured";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir)) {
    return false;
  }
  if (!write_mapping_tiff(saved_state(dir) / "mapping_0001_y.tif", 640, 320, 0.0f, 0.0f)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/160);
  auto lightweight = hm::stitching::try_lock_canvas_constraint_check(dir, /*max_output_width=*/160);
  const bool lightweight_rejects = lightweight.ok() && !lightweight->artifacts_compatible &&
      lightweight->requires_regeneration && lightweight->artifact_lock;
  if (lightweight.ok())
    lightweight->artifact_lock.reset();
  if (!configured.ok() || *configured || !lightweight_rejects) {
    std::cerr << "mismatched remap X/Y headers must invalidate runtime and lightweight stitching checks: "
              << configured.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_placement_remap_size_mismatch_is_not_configured(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "placement_remap_size_mismatch_configured";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir) ||
      !write_mapping_tiff(saved_state(dir) / "mapping_0001.tif", 32, 16, 96.0f, 0.0f)) {
    return false;
  }

  const auto configured = hm::stitching::is_stitching_configured(dir.string(), /*max_output_width=*/160);
  if (!configured.ok() || *configured) {
    std::cerr << "placement/remap size mismatch must make stitching artifacts unconfigured: " << configured.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_stale_snapshot_publisher_is_rejected(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stale_snapshot_publisher";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;

  auto hugin_lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!hugin_lock.ok())
    return false;
  auto first_hugin_generation = hm::stitching::HuginProject::GenerationId(dir, **hugin_lock);
  if (!first_hugin_generation.ok())
    return false;
  auto first_output_generation = hm::stitching::stitched_output_generation_id(*first_hugin_generation, 0.0, 160, 32);
  if (!first_output_generation.ok())
    return false;
  YAML::Node first_config(YAML::NodeType::Map);
  first_config["rink"]["stitched_output_generation"] = *first_output_generation;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(first_config) + "\n"))
    return false;
  hugin_lock->reset();

  auto stale_surface_generation = hm::stitching::stitched_output_generation_id(*first_hugin_generation, 1.0, 160, 32);
  NvBufSurfaceParams stale_surface_params{};
  stale_surface_params.width = 160;
  stale_surface_params.height = 32;
  stale_surface_params.pitch = 160 * 4;
  stale_surface_params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  hm::surface::Surface stale_surface(&stale_surface_params);
  const auto stale_surface_status = stale_surface_generation.ok()
      ? hm::stitching::save_stitched_image(dir.string(), stale_surface, *stale_surface_generation)
      : stale_surface_generation.status();
  if (!absl::IsAborted(stale_surface_status)) {
    std::cerr << "a stale surface must be rejected before GPU readback: " << stale_surface_status << std::endl;
    return false;
  }
  hugin_lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!hugin_lock.ok())
    return false;

  cv::Mat stale_snapshot(32, 160, CV_8UC3, cv::Scalar(0, 0, 255));
  absl::Status publisher_status;
  std::thread stale_publisher([&] {
    publisher_status = hm::stitching::save_stitched_image(dir.string(), stale_snapshot, *first_output_generation);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  {
    std::ofstream changed(saved_state(dir) / "autooptimiser_out.pto", std::ios::app);
    changed << "# replacement generation\n";
  }
  auto second_hugin_generation = hm::stitching::HuginProject::GenerationId(dir, **hugin_lock);
  if (!second_hugin_generation.ok()) {
    hugin_lock->reset();
    stale_publisher.join();
    return false;
  }
  auto second_output_generation = hm::stitching::stitched_output_generation_id(*second_hugin_generation, 0.0, 160, 32);
  if (!second_output_generation.ok()) {
    hugin_lock->reset();
    stale_publisher.join();
    return false;
  }
  auto config_lock = hm::stitching::GameConfigTransactionLock::Acquire(dir);
  if (!config_lock.ok()) {
    hugin_lock->reset();
    stale_publisher.join();
    return false;
  }
  YAML::Node second_config(YAML::NodeType::Map);
  second_config["rink"]["stitched_output_generation"] = *second_output_generation;
  if (!hm::stitching::publish_game_config(dir, YAML::Dump(second_config) + "\n").ok()) {
    config_lock->reset();
    hugin_lock->reset();
    stale_publisher.join();
    return false;
  }
  cv::Mat current_snapshot(32, 160, CV_8UC3, cv::Scalar(0, 255, 0));
  const fs::path current_temporary = dir / "s-current.png";
  std::error_code rename_error;
  if (!cv::imwrite(current_temporary.string(), current_snapshot)) {
    config_lock->reset();
    hugin_lock->reset();
    stale_publisher.join();
    return false;
  }
  fs::rename(current_temporary, saved_state(dir) / "s.png", rename_error);
  config_lock->reset();
  hugin_lock->reset();
  stale_publisher.join();

  const cv::Mat published = cv::imread((saved_state(dir) / "s.png").string(), cv::IMREAD_COLOR);
  if (!absl::IsAborted(publisher_status) || rename_error || published.empty() ||
      published.at<cv::Vec3b>(0, 0) != cv::Vec3b(0, 255, 0)) {
    std::cerr << "a stale frame publisher must not overwrite the current stitched-output generation: "
              << publisher_status << std::endl;
    return false;
  }
  return true;
}

bool expect_snapshot_color_channels(const fs::path& tmpdir) {
  int devices = 0;
  if (cudaGetDeviceCount(&devices) != cudaSuccess || devices == 0) {
    std::cout << "Skipping GPU snapshot color checks: no CUDA device\n";
    return std::getenv("HSTREAM_TEST_SNAPSHOT_COLORS_ONLY") == nullptr;
  }
  const fs::path dir = tmpdir / "snapshot_colors";
  if (!write_valid_stitching_artifacts(dir))
    return false;
  auto lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!lock.ok())
    return false;
  const auto generation = hm::stitching::HuginProject::GenerationId(dir, **lock);
  if (!generation.ok())
    return false;
  const auto output = hm::stitching::stitched_output_generation_id(*generation, 0.0, 160, 32);
  if (!output.ok())
    return false;
  YAML::Node config;
  config["rink"]["stitched_output_generation"] = *output;
  if (!write_text_file(saved_state(dir) / "config.yaml", YAML::Dump(config)))
    return false;
  lock->reset();

  for (const auto format :
       {NVBUF_COLOR_FORMAT_RGBA, NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709, NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020}) {
    const bool rgba8 = format == NVBUF_COLOR_FORMAT_RGBA;
    for (const size_t pitch : {size_t(160 * 4), size_t(160 * 4 + 128)}) {
      std::vector<uint32_t> pixels(pitch / 4 * 32, 0);
      for (int y = 0; y < 32; ++y) {
        for (int x = 0; x < 160; ++x) {
          const int channel = (x + y) % 3;
          pixels[y * pitch / 4 + x] =
              rgba8 ? (255u << (8 * channel)) | (128u << 24) : (1023u << (10 * channel)) | (3u << 30);
        }
      }
      void* device = nullptr;
      if (hm::gpu::AllocateDeviceReady(&device, pixels.size() * sizeof(uint32_t)) != cudaSuccess)
        return false;
      const auto copied = cudaMemcpy(device, pixels.data(), pixels.size() * sizeof(uint32_t), cudaMemcpyHostToDevice);
      NvBufSurfaceParams params{};
      params.width = 160;
      params.height = 32;
      params.pitch = pitch;
      params.dataPtr = device;
      params.colorFormat = format;
      const auto saved = copied == cudaSuccess
          ? hm::stitching::save_stitched_image(dir.string(), hm::surface::Surface(&params), *output)
          : absl::InternalError("Cannot upload snapshot fixture");
      hm::gpu::FreeDeviceReady(device);
      const cv::Mat decoded = cv::imread((saved_state(dir) / "s.png").string(), cv::IMREAD_UNCHANGED);
      if (!saved.ok() || decoded.size() != cv::Size(160, 32) || decoded.type() != (rgba8 ? CV_8UC4 : CV_16UC3)) {
        std::cerr << "Cannot save/read GPU snapshot: " << saved << '\n';
        return false;
      }
      for (int y = 0; y < decoded.rows; ++y) {
        for (int x = 0; x < decoded.cols; ++x) {
          const int bgr_channel = 2 - (x + y) % 3;
          cv::Vec4b bgra(0, 0, 0, 128);
          cv::Vec3w bgr(0, 0, 0);
          bgra[bgr_channel] = 255;
          bgr[bgr_channel] = 65535;
          if (rgba8 ? decoded.at<cv::Vec4b>(y, x) != bgra : decoded.at<cv::Vec3w>(y, x) != bgr) {
            std::cerr << "Snapshot changed RGB/alpha channels or row pitch: format=" << format << " pitch=" << pitch
                      << " pixel=" << x << ',' << y << '\n';
            return false;
          }
        }
      }
    }
  }
  std::cout << "GPU snapshot colors passed for RGBA8 and RGB10, tight and padded rows\n";
  return true;
}

bool expect_validated_load_snapshot_rejects_path_replacement(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "validated_load_snapshot_replacement";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  const fs::path mapping = saved_state(dir) / "mapping_0000_x.tif";
  const fs::path replacement = dir / "replacement-mapping.tif";
  std::error_code error;
  fs::copy_file(mapping, replacement, fs::copy_options::overwrite_existing, error);
  if (error)
    return false;

  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> result = absl::UnknownError("not started");
  const fs::path marker = dir / ".load-snapshot-ready";
  const fs::path release = dir / ".load-snapshot-release";
  ::setenv("HM_TEST_STITCH_LOAD_SNAPSHOT_DELAY_MS", "3000", 1);
  ::setenv("HM_TEST_STITCH_LOAD_SNAPSHOT_MARKER", marker.c_str(), 1);
  ::setenv("HM_TEST_STITCH_LOAD_SNAPSHOT_RELEASE", release.c_str(), 1);
  std::thread loader([&] { result = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
  const bool snapshot_started = wait_for_test_marker(marker);
  if (snapshot_started) {
    fs::remove(mapping, error);
    if (!error)
      fs::create_symlink(replacement, mapping, error);
  }
  std::ofstream(release) << "continue\n";
  loader.join();
  ::unsetenv("HM_TEST_STITCH_LOAD_SNAPSHOT_RELEASE");
  ::unsetenv("HM_TEST_STITCH_LOAD_SNAPSHOT_MARKER");
  ::unsetenv("HM_TEST_STITCH_LOAD_SNAPSHOT_DELAY_MS");

  bool snapshot_left_behind = false;
  for (const auto& entry : fs::directory_iterator(saved_state(dir))) {
    if (entry.is_directory() && entry.path().filename().string().rfind("hstream-control-mask-snapshot-", 0) == 0)
      snapshot_left_behind = true;
  }
  if (!snapshot_started || error || result.ok() || !fs::is_symlink(fs::symlink_status(mapping)) ||
      snapshot_left_behind) {
    std::cerr << "validated control-mask loading must reject path replacement without leaking its private snapshot: "
              << result.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_validation_rejects_pre_generation_replacement(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "validated_generation_replacement";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  const fs::path mapping = saved_state(dir) / "mapping_0000_x.tif";
  const fs::path replacement = dir / "replacement-mapping.tif";
  if (!write_remap_tiff(replacement, 8, 8))
    return false;

  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> result = absl::UnknownError("not started");
  const fs::path marker = dir / ".post-validation-ready";
  const fs::path release = dir / ".post-validation-release";
  ::setenv("HM_TEST_STITCH_POST_VALIDATION_DELAY_MS", "3000", 1);
  ::setenv("HM_TEST_STITCH_POST_VALIDATION_MARKER", marker.c_str(), 1);
  ::setenv("HM_TEST_STITCH_POST_VALIDATION_RELEASE", release.c_str(), 1);
  std::thread loader([&] { result = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
  const bool reached_delay = wait_for_test_marker(marker);
  std::error_code error;
  if (reached_delay)
    fs::rename(replacement, mapping, error);
  std::ofstream(release) << "continue\n";
  loader.join();
  ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_RELEASE");
  ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_MARKER");
  ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_DELAY_MS");

  if (!reached_delay || error || !absl::IsAborted(result.status())) {
    std::cerr << "validated control-mask loading must reject path replacement before generation capture: "
              << result.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_unreliable_load_preserves_player_plan_validation(const fs::path& tmpdir) {
  using namespace hm::stitching;
  const fs::path directory = tmpdir / "unreliable-player-plan";
  if (!write_valid_stitching_artifacts(directory))
    return false;
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 1;
  PlayerFrameObservation anchor;
  for (size_t index = 0; index < 2; ++index) {
    // Loading published maps must not require the original media to be present.
    const auto source = directory / (index ? "unavailable-right.mp4" : "unavailable-left.mp4");
    plan.sources.push_back({source.string(), 1024, 1});
    anchor.pair.cameras[index] = {source.string(), 0, static_cast<uint32_t>(index), 0};
  }
  plan.selected.push_back(anchor);
  for (const char* key :
       {"source_context",
        "baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!fingerprint.ok())
    return false;
  plan.fingerprint = *fingerprint;
  YAML::Node config;
  config["stitching"]["mapping_backend"] = "nona";
  config["stitching"]["projection"] = "equirectangular";
  config["stitching"]["control_point_resolution"] = "native";
  // Match the matcher these synthetic provenance fixtures record, so the case
  // keeps exercising player-plan validation rather than the baseline default.
  config["stitching"]["control_point_selection"] = "legacy";
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  const std::string selected_config = YAML::Dump(config) + "\n";
  if (!write_player_frame_canvas_provenance(directory, plan.fingerprint) ||
      !write_text_file(saved_state(directory) / "config.yaml", selected_config))
    return false;

  // A host without local scratch keeps the snapshot in the game: hold that path here.
  ::setenv(kLoadSnapshotInGameVariable, "1", 1);
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto load = lock_stitching_artifacts_for_load(directory.string());
  const bool verified = load.ok() && load->artifact_lock && load->load_snapshot && load->load_snapshot->verify().ok() &&
      load->load_snapshot->directory().parent_path() == saved_state(directory);
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  ::unsetenv(kLoadSnapshotInGameVariable);
  if (!verified) {
    std::cerr << "Stable snapshot loading must retain the selected player plan without source media: " << load.status()
              << '\n';
    return false;
  }
  // Saving while a load owns its in-game snapshot inventories that directory.
  // Releasing the snapshot must retire its inventory entries as well.
  if (!publish_game_config(directory, selected_config).ok())
    return false;
  const auto snapshot_name = load->load_snapshot->directory().filename().string();
  const auto held_inventory = YAML::LoadFile((saved_state(directory) / "manifest.json").string());
  if (YAML::Dump(held_inventory).find(snapshot_name) == std::string::npos)
    return false;
  load->artifact_lock.reset();
  load->load_snapshot.reset();
  const auto retired_inventory = YAML::LoadFile((saved_state(directory) / "manifest.json").string());
  if (YAML::Dump(retired_inventory).find(snapshot_name) != std::string::npos) {
    std::cerr << "Load snapshot cleanup must remove its retired inventory entries\n";
    return false;
  }

  plan.context["detector_identity"] = "replacement-plan";
  const auto replacement_fingerprint = PlayerFrameSelectionFingerprint(plan);
  if (!replacement_fingerprint.ok() || *replacement_fingerprint == plan.fingerprint)
    return false;
  plan.fingerprint = *replacement_fingerprint;
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  const std::string replacement_config = YAML::Dump(config) + "\n";
  config["stitching"].remove("calibration_frame_selection");
  const std::string cleared_config = YAML::Dump(config) + "\n";

  for (const auto& changed_config : {replacement_config, cleared_config}) {
    if (!write_text_file(saved_state(directory) / "config.yaml", selected_config))
      return false;
    const fs::path marker = directory / ".stable-validation-ready";
    const fs::path release = directory / ".stable-validation-release";
    fs::remove(marker);
    fs::remove(release);
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_DELAY_MS", "3000", 1);
    ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_MARKER", marker.c_str(), 1);
    ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_RELEASE", release.c_str(), 1);
    std::thread loader([&] { load = lock_stitching_artifacts_for_load(directory.string()); });
    const bool reached_snapshot = wait_for_test_marker(marker);
    const bool changed = reached_snapshot && write_text_file(saved_state(directory) / "config.yaml", changed_config);
    std::ofstream(release) << "continue\n";
    loader.join();
    ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_RELEASE");
    ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_MARKER");
    ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_DELAY_MS");
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    if (!changed || !load.ok() || load->artifact_lock || load->load_snapshot) {
      std::cerr << "Stable snapshot validation must reject a replaced or cleared player plan: " << load.status()
                << '\n';
      return false;
    }
  }
  return true;
}

bool expect_unreliable_validation_uses_pinned_generation(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "unreliable_validation_pinned_generation";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  auto adopted = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  if (!adopted.ok() || !adopted->artifact_lock)
    return false;
  adopted->artifact_lock.reset();
  std::ifstream expected_identity_input(saved_state(dir) / hm::stitching::kStitchGenerationArtifact, std::ios::binary);
  const std::string expected_identity{
      std::istreambuf_iterator<char>(expected_identity_input), std::istreambuf_iterator<char>()};
  if (expected_identity.empty())
    return false;
  const fs::path mapping = saved_state(dir) / "mapping_0001.tif";
  const fs::path original = saved_state(dir) / "mapping_0001-original.tif";
  const fs::path replacement = saved_state(dir) / "mapping_0001-replacement.tif";
  if (!write_mapping_tiff(replacement, 64, 32, 200.0f, 0.0f))
    return false;

  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> result = absl::UnknownError("not started");
  const fs::path marker = dir / ".stable-validation-ready";
  const fs::path release = dir / ".stable-validation-release";
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_DELAY_MS", "3000", 1);
  ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_MARKER", marker.c_str(), 1);
  ::setenv("HM_TEST_STITCH_STABLE_VALIDATION_RELEASE", release.c_str(), 1);
  std::thread loader([&] { result = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
  const bool reached_delay = wait_for_test_marker(marker);
  std::error_code error;
  if (reached_delay)
    fs::rename(mapping, original, error);
  if (reached_delay && !error)
    fs::rename(replacement, mapping, error);
  if (reached_delay && !error)
    fs::rename(mapping, replacement, error);
  if (reached_delay && !error)
    fs::rename(original, mapping, error);
  std::ofstream(release) << "continue\n";
  loader.join();
  ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_RELEASE");
  ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_MARKER");
  ::unsetenv("HM_TEST_STITCH_STABLE_VALIDATION_DELAY_MS");

  std::ifstream snapshot_identity_input(
      result.ok() && result->load_snapshot
          ? result->load_snapshot->directory() / hm::stitching::kStitchGenerationArtifact
          : fs::path(),
      std::ios::binary);
  const std::string snapshot_identity{
      std::istreambuf_iterator<char>(snapshot_identity_input), std::istreambuf_iterator<char>()};
  const bool transient_verified = result.ok() && result->load_snapshot && result->load_snapshot->verify().ok();
  const fs::path persistently_changed = saved_state(dir) / "mapping_0001_x.tif";
  const auto preserved_write_time = fs::last_write_time(persistently_changed);
  std::fstream changed(persistently_changed, std::ios::binary | std::ios::in | std::ios::out);
  changed.seekg(0, std::ios::end);
  const std::streamoff changed_size = changed.tellg();
  char changed_byte = 0;
  if (changed_size > 0) {
    changed.seekg(changed_size / 2);
    changed.get(changed_byte);
    changed_byte ^= 0x5a;
    changed.seekp(changed_size / 2);
    changed.put(changed_byte);
    changed.flush();
  }
  changed.close();
  fs::last_write_time(persistently_changed, preserved_write_time);
  const bool persistent_change_rejected = result.ok() && result->load_snapshot && !result->load_snapshot->verify().ok();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");

  if (!reached_delay || error || !transient_verified || changed_size <= 0 || !persistent_change_rejected ||
      !result.ok() || !result->artifact_lock || !result->load_snapshot || result->canvas_size.width != 160 ||
      result->canvas_size.height != 32 || fs::is_symlink(result->load_snapshot->directory() / "mapping_0001.tif") ||
      snapshot_identity != expected_identity) {
    std::cerr << "unreliable-filesystem validation must use one pinned artifact generation: " << result.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_validation_copy_offload_outcomes(const fs::path& tmpdir) {
  for (const char* outcome : {"unsupported", "partial", "zero"}) {
    const fs::path dir = tmpdir / ("validation_copy_offload_" + std::string(outcome));
    fs::remove_all(dir);
    if (!write_valid_stitching_artifacts(dir))
      return false;
    {
      // Only a file above kMaximumCopiedSnapshotBytes, in a snapshot kept in
      // the game, is offered to copy_file_range.
      std::ofstream output(saved_state(dir) / "mapping_0000.tif", std::ios::binary | std::ios::app);
      const std::string padding(1024 * 1024, 'x');
      for (uint64_t written = 0; written < hm::stitching::kMaximumCopiedSnapshotBytes; written += padding.size())
        output.write(padding.data(), padding.size());
      if (!output.good())
        return false;
    }
    ::setenv(hm::stitching::kLoadSnapshotInGameVariable, "1", 1);
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    ::setenv("HM_TEST_STITCH_COPY_FILE_RANGE_RESULT", outcome, 1);
    const uint64_t resets_before = hm::stitching::stitch_snapshot_destination_resets_for_testing();
    auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
    const uint64_t resets = hm::stitching::stitch_snapshot_destination_resets_for_testing() - resets_before;
    const bool verified = load.ok() && load->artifact_lock && load->load_snapshot &&
        load->load_snapshot->directory().parent_path() == saved_state(dir) &&
        hm::stitching::fsync_stitch_path(load->load_snapshot->directory() / "mapping_0000.tif").ok() &&
        fs::last_write_time(load->load_snapshot->directory() / "mapping_0000.tif") ==
            fs::last_write_time(saved_state(dir) / "mapping_0000.tif") &&
        load->load_snapshot->verify().ok();
    ::unsetenv("HM_TEST_STITCH_COPY_FILE_RANGE_RESULT");
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    ::unsetenv(hm::stitching::kLoadSnapshotInGameVariable);
    if (!verified) {
      std::cerr << "validation snapshot copy outcome must remain loadable (" << outcome << "): " << load.status()
                << std::endl;
      return false;
    }
    // The one artifact that was offered to the filesystem is emptied and
    // copied again when the filesystem refused or stopped, and at most then.
    // No other file of the snapshot is truncated: each was just created.
    if (std::string(outcome) == "partial" ? resets > 1 : resets != 1) {
      std::cerr << "a snapshot copy must be emptied and started again once, for the artifact whose offload did not "
                   "finish ("
                << outcome << "): resets=" << resets << std::endl;
      return false;
    }
  }
  return true;
}

// Runs `body` with one of this process's standard streams going to `file` and
// returns what it wrote there.
std::string capture_stream(int stream, const fs::path& file, const std::function<void()>& body) {
  std::cout.flush();
  std::fflush(stdout);
  const int saved = ::dup(stream);
  const int capture = ::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (saved < 0 || capture < 0 || ::dup2(capture, stream) < 0)
    return {};
  ::close(capture);
  body();
  std::cout.flush();
  std::fflush(stdout);
  ::dup2(saved, stream);
  ::close(saved);
  std::ifstream input(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

std::string capture_stdout(const fs::path& file, const std::function<void()>& body) {
  return capture_stream(STDOUT_FILENO, file, body);
}

// The bytes of the regular files a snapshot directory holds.
uint64_t snapshot_file_bytes(const fs::path& directory) {
  uint64_t bytes = 0;
  std::error_code error;
  for (fs::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
    if (fs::is_regular_file(it->symlink_status()))
      bytes += fs::file_size(it->path());
  }
  return bytes;
}

size_t count_timing_records(const std::string& output, const std::string& step) {
  const std::string record = "HSTREAM_TIMING scope=stitcher step=" + step + " ms=";
  size_t count = 0;
  for (size_t at = output.find(record); at != std::string::npos; at = output.find(record, at + record.size()))
    ++count;
  return count;
}

// A load never asks for a reflink, on local scratch or in the game, whatever
// the size of an artifact: a reflink of a file written moments earlier can
// block for seconds on NFS. It asks scratch for room for exactly what it
// copies, and reports its parts as timing records. A copy on scratch never
// truncates the file it has just created: on ext4 that makes close() send the
// file to the disk.
bool expect_load_never_reflinks_and_reports_its_parts(const fs::path& tmpdir) {
  using hm::stitching::snapshot_reflink_requests_for_testing;
  const fs::path dir = tmpdir / "load_snapshot_never_reflinks";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  {
    // One artifact above kMaximumCopiedSnapshotBytes, which is the size a
    // snapshot kept in the game hands to copy_file_range.
    std::ofstream output(saved_state(dir) / "mapping_0000.tif", std::ios::binary | std::ios::app);
    const std::string padding(1024 * 1024, 'x');
    for (uint64_t written = 0; written < hm::stitching::kMaximumCopiedSnapshotBytes; written += padding.size())
      output.write(padding.data(), padding.size());
    if (!output.good())
      return false;
  }

  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> load = absl::UnknownError("not started");
  const uint64_t before = snapshot_reflink_requests_for_testing();
  const std::string reliable_records = capture_stdout(
      dir / "reliable-records.txt", [&] { load = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
  const bool reliable_loaded =
      load.ok() && load->artifact_lock && load->load_snapshot && load->load_snapshot->verify().ok();
  absl::Status failure = load.status();
  load = absl::UnknownError("released");

  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  std::string stable_records;
  std::string in_game_records;
  bool stable_loaded = true;
  bool stable_placed = true;
  uint64_t scratch_bytes_requested = 0;
  uint64_t scratch_bytes_held = 0;
  uint64_t scratch_resets = 0;
  for (const bool in_game : {false, true}) {
    if (in_game)
      ::setenv(hm::stitching::kLoadSnapshotInGameVariable, "1", 1);
    const uint64_t resets_before = hm::stitching::stitch_snapshot_destination_resets_for_testing();
    const std::string records = capture_stdout(
        dir / "stable-records.txt", [&] { load = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
    if (!in_game)
      scratch_resets = hm::stitching::stitch_snapshot_destination_resets_for_testing() - resets_before;
    const bool loaded = load.ok() && load->artifact_lock && load->load_snapshot;
    stable_placed =
        stable_placed && loaded && (load->load_snapshot->directory().parent_path() == saved_state(dir)) == in_game;
    stable_loaded = stable_loaded && loaded &&
        fs::file_size(load->load_snapshot->directory() / "mapping_0000.tif") ==
            fs::file_size(saved_state(dir) / "mapping_0000.tif") &&
        load->load_snapshot->verify().ok();
    if (loaded && !in_game) {
      // The snapshot holds every artifact but the two stills, which were links.
      scratch_bytes_requested = hm::stitching::LoadSnapshotScratch::LastRequestedBytesForTesting();
      scratch_bytes_held = snapshot_file_bytes(load->load_snapshot->directory());
    }
    if (!load.ok())
      failure = load.status();
    load = absl::UnknownError("released");
    (in_game ? in_game_records : stable_records) = records;
  }
  ::unsetenv(hm::stitching::kLoadSnapshotInGameVariable);
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  const uint64_t requests = snapshot_reflink_requests_for_testing() - before;

  if (!reliable_loaded || !stable_loaded || !stable_placed || requests != 0) {
    std::cerr << "a load must make its snapshot where it belongs, without asking for a reflink: reflink requests="
              << requests << "; load from pinned files ok=" << reliable_loaded << "; stable loads ok=" << stable_loaded
              << "; stable snapshots on scratch, then in the game when that is forced=" << stable_placed
              << "; status=" << failure << std::endl;
    return false;
  }
  if (scratch_bytes_held <= hm::stitching::kMaximumCopiedSnapshotBytes ||
      scratch_bytes_requested != scratch_bytes_held) {
    std::cerr << "a load must ask scratch for room for the bytes it copies there: asked for " << scratch_bytes_requested
              << ", copied " << scratch_bytes_held << std::endl;
    return false;
  }
  if (scratch_resets != 0) {
    std::cerr << "a copy on local scratch must not truncate the file it has just created: " << scratch_resets
              << " of its files were" << std::endl;
    return false;
  }
  const bool reliable_parts = count_timing_records(reliable_records, "load-source-check") == 1 &&
      count_timing_records(reliable_records, "load-snapshot") == 1 &&
      count_timing_records(reliable_records, "load-snapshot-check") == 0 &&
      count_timing_records(reliable_records, "load-identity") == 0 &&
      reliable_records.find(" detail=pinned files\n") != std::string::npos;
  const bool stable_parts = count_timing_records(stable_records, "load-source-check") == 1 &&
      count_timing_records(stable_records, "load-snapshot") == 1 &&
      count_timing_records(stable_records, "load-snapshot-check") == 1 &&
      count_timing_records(stable_records, "load-identity") == 1 &&
      stable_records.find(" detail=copy on local scratch\n") != std::string::npos;
  const bool in_game_parts = count_timing_records(in_game_records, "load-snapshot") == 1 &&
      in_game_records.find(" detail=copy in the game: kept there by the diagnostic switch\n") != std::string::npos;
  if (!reliable_parts || !stable_parts || !in_game_parts) {
    std::cerr << "a load must report each of its parts once and where its snapshot is:\n"
              << reliable_records << "---\n"
              << stable_records << "---\n"
              << in_game_records << std::endl;
    return false;
  }
  return true;
}

// Runs one load of `dir` on a filesystem declared unreliable and pauses it at
// the named test phase, where `at_pause` runs.
absl::StatusOr<hm::stitching::LockedStitchingArtifacts> load_paused_at(
    const fs::path& dir,
    const std::string& phase,
    const std::function<void()>& at_pause,
    bool* paused) {
  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> result = absl::UnknownError("not started");
  const fs::path marker = dir / (".pause-" + phase + "-ready");
  const fs::path release = dir / (".pause-" + phase + "-release");
  fs::remove(marker);
  fs::remove(release);
  const std::string prefix = "HM_TEST_STITCH_" + phase;
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  ::setenv((prefix + "_DELAY_MS").c_str(), "3000", 1);
  ::setenv((prefix + "_MARKER").c_str(), marker.c_str(), 1);
  ::setenv((prefix + "_RELEASE").c_str(), release.c_str(), 1);
  std::thread loader([&] { result = hm::stitching::lock_stitching_artifacts_for_load(dir.string()); });
  *paused = wait_for_test_marker(marker);
  if (*paused)
    at_pause();
  std::ofstream(release) << "continue\n";
  loader.join();
  ::unsetenv((prefix + "_RELEASE").c_str());
  ::unsetenv((prefix + "_MARKER").c_str());
  ::unsetenv((prefix + "_DELAY_MS").c_str());
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  return result;
}

// A stable load snapshot is a private copy on local scratch: nothing of it is
// in the game, the game's inventory is not touched, and the checks hold as
// they do for a copy kept in the game.
bool expect_stable_snapshot_uses_local_scratch(const fs::path& tmpdir) {
  if (!hm::stitching::LoadSnapshotScratch::Create(1, {g_scratch_candidate})) {
    std::cerr << "this test's scratch directory " << g_scratch_candidate
              << " must be on local disk that keeps nanosecond timestamps" << std::endl;
    return false;
  }
  const fs::path dir = tmpdir / "stable_snapshot_local_scratch";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  // Adopt an identity, then load once with the snapshot kept in the game: that
  // load writes the game's inventory when it releases its snapshot.
  auto adopted = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  if (!adopted.ok() || !adopted->artifact_lock)
    return false;
  adopted->artifact_lock.reset();
  ::setenv(hm::stitching::kLoadSnapshotInGameVariable, "1", 1);
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto in_game = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  const bool kept_in_game =
      in_game.ok() && in_game->load_snapshot && in_game->load_snapshot->directory().parent_path() == saved_state(dir);
  in_game = absl::UnknownError("released");
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  ::unsetenv(hm::stitching::kLoadSnapshotInGameVariable);
  const fs::path manifest = saved_state(dir) / "manifest.json";
  if (!kept_in_game || !fs::is_regular_file(manifest)) {
    std::cerr << "the diagnostic switch must keep a stable snapshot in the game and inventory it" << std::endl;
    return false;
  }
  const std::string manifest_before = read_file_bytes(manifest);
  const auto manifest_time_before = fs::last_write_time(manifest);
  const fs::path mapping = saved_state(dir) / "mapping_0000_x.tif";
  const std::string original_bytes = read_file_bytes(mapping);

  // 1. The published file is rewritten in place after the copy was taken.
  bool paused = false;
  bool nothing_in_game = false;
  size_t scratch_snapshots = 0;
  bool rewritten = false;
  auto result = load_paused_at(
      dir,
      "STABLE_VALIDATION",
      [&] {
        nothing_in_game = snapshot_directories(saved_state(dir), "hstream-control-mask-snapshot-").empty();
        scratch_snapshots = snapshot_directories(scratch_snapshot_root(), "snapshot-").size();
        rewritten = rewrite_in_place_keeping_mtime(mapping);
      },
      &paused);
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  const bool loaded = result.ok() && result->artifact_lock && result->load_snapshot;
  const fs::path snapshot = loaded ? result->load_snapshot->directory() : fs::path();
  const bool on_scratch = loaded && snapshot.parent_path() == scratch_snapshot_root();
  const bool original_kept = loaded && read_file_bytes(snapshot / "mapping_0000_x.tif") == original_bytes &&
      read_file_bytes(mapping) != original_bytes;
  const absl::Status verification = loaded ? result->load_snapshot->verify() : result.status();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  result = absl::UnknownError("released");
  // The rewritten contents match no recorded identity (failed precondition),
  // or resolve to another one (aborted): nothing else counts as the refusal.
  const bool refused = absl::IsFailedPrecondition(verification) || absl::IsAborted(verification);
  if (!paused || !nothing_in_game || scratch_snapshots != 1 || !rewritten || !on_scratch || !original_kept ||
      !refused) {
    std::cerr << "a stable snapshot must be a private copy on local scratch that outlives an in-place rewrite, and "
                 "verification must then refuse the load: paused="
              << paused << " nothing_in_game=" << nothing_in_game << " scratch_snapshots=" << scratch_snapshots
              << " on_scratch=" << on_scratch << " original_kept=" << original_kept << " verify=" << verification
              << std::endl;
    return false;
  }
  if (!snapshot_directories(scratch_snapshot_root(), "snapshot-").empty() || fs::exists(snapshot) ||
      !snapshot_directories(saved_state(dir), "hstream-control-mask-snapshot-").empty()) {
    std::cerr << "releasing a load must leave nothing on scratch or in the game" << std::endl;
    return false;
  }
  if (read_file_bytes(manifest) != manifest_before || fs::last_write_time(manifest) != manifest_time_before) {
    std::cerr << "a load whose snapshot is on scratch must not rewrite the game's inventory" << std::endl;
    return false;
  }

  // 2. The same rewrite before the copy is taken: the load stops, with no snapshot.
  if (!write_valid_stitching_artifacts(dir))
    return false;
  result =
      load_paused_at(dir, "POST_VALIDATION", [&] { rewritten = rewrite_in_place_keeping_mtime(mapping); }, &paused);
  if (!paused || !rewritten || !absl::IsAborted(result.status()) ||
      !snapshot_directories(scratch_snapshot_root(), "snapshot-").empty()) {
    std::cerr << "a rewrite before the snapshot must abort the load and leave no snapshot: " << result.status()
              << std::endl;
    return false;
  }

  // 3. Another generation's file is swapped in after the artifacts were pinned
  // and before they are copied: the snapshot cannot mix the two.
  if (!write_valid_stitching_artifacts(dir))
    return false;
  const fs::path other_generation = dir / "other-generation-mapping.tif";
  if (!write_remap_tiff(other_generation, 64, 32))
    return false;
  std::error_code swap_error;
  result = load_paused_at(dir, "LOAD_SNAPSHOT", [&] { fs::rename(other_generation, mapping, swap_error); }, &paused);
  if (!paused || swap_error || !absl::IsAborted(result.status()) ||
      !snapshot_directories(scratch_snapshot_root(), "snapshot-").empty()) {
    std::cerr << "a file replaced while the snapshot is copied must abort the load and leave no snapshot: "
              << result.status() << std::endl;
    return false;
  }

  // 4. A writer that ignores the lock publishes another whole generation after
  // the copy was taken: every artifact, with the identity that matches them.
  // Each published file then agrees with its sidecar, so only the comparison
  // of the re-hashed files with the snapshot's own identity can refuse it.
  const fs::path other = tmpdir / "stable_snapshot_other_generation";
  fs::remove_all(other);
  if (!write_valid_stitching_artifacts(dir) || !write_valid_stitching_artifacts(other))
    return false;
  {
    // Other contents, so another fingerprint and another generation; the same
    // modification time, so the dependency check still passes.
    const fs::path project = saved_state(other) / "hm_project.pto";
    const auto written = fs::last_write_time(project);
    std::ofstream(project, std::ios::binary | std::ios::app) << "# another generation\n";
    fs::last_write_time(project, written);
  }
  for (const fs::path& game : {dir, other}) {
    auto identified = hm::stitching::lock_validated_stitching_artifacts(game.string());
    if (!identified.ok() || !identified->artifact_lock) {
      std::cerr << "the replacement fixture could not adopt an identity: " << identified.status() << std::endl;
      return false;
    }
  }
  const std::string first_identity = read_file_bytes(saved_state(dir) / hm::stitching::kStitchGenerationArtifact);
  const std::string other_identity = read_file_bytes(saved_state(other) / hm::stitching::kStitchGenerationArtifact);
  std::error_code replace_error;
  size_t replaced = 0;
  result = load_paused_at(
      dir,
      "STABLE_VALIDATION",
      [&] {
        for (const std::string& name : hm::stitching::stitch_artifact_names()) {
          if (!fs::exists(saved_state(other) / name))
            continue;
          fs::copy_file(saved_state(other) / name, dir / ("staged-" + name), replace_error);
          if (!replace_error)
            fs::rename(dir / ("staged-" + name), saved_state(dir) / name, replace_error);
          if (replace_error)
            return;
          ++replaced;
        }
      },
      &paused);
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  const bool replaced_loaded = result.ok() && result->artifact_lock && result->load_snapshot;
  const bool first_kept = replaced_loaded &&
      read_file_bytes(result->load_snapshot->directory() / hm::stitching::kStitchGenerationArtifact) == first_identity;
  const absl::Status replaced_verification = replaced_loaded ? result->load_snapshot->verify() : result.status();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  result = absl::UnknownError("released");
  if (!paused || replace_error || replaced < 11 || first_identity.empty() || first_identity == other_identity ||
      !first_kept || !absl::IsAborted(replaced_verification)) {
    std::cerr << "a generation replaced whole after the snapshot was taken must fail the verification as aborted: "
                 "paused="
              << paused << " replaced=" << replaced << " error=" << replace_error.message()
              << " identities_differ=" << (first_identity != other_identity) << " snapshot_kept_first=" << first_kept
              << " verify=" << replaced_verification << std::endl;
    return false;
  }
  return true;
}

// A snapshot that a killed load left in the game is removed by the next load.
// When that load keeps its own snapshot on scratch it still refreshes the
// game's inventory, which listed the directory that is gone.
bool expect_scratch_load_forgets_an_abandoned_game_snapshot(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "scratch_load_abandoned_snapshot";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  const fs::path abandoned = saved_state(dir) / "hstream-control-mask-snapshot-Ab12Cd";
  fs::create_directory(abandoned);
  std::ofstream(abandoned / "journal_version", std::ios::binary) << "2\n";
  std::ofstream(abandoned / "mapping_0000_x.tif", std::ios::binary) << "abandoned";
  const fs::path manifest = saved_state(dir) / "manifest.json";
  const std::string name = abandoned.filename().string();
  if (!hm::game_storage::RefreshManifest(dir, "test").ok() ||
      read_file_bytes(manifest).find(name) == std::string::npos) {
    std::cerr << "the fixture's inventory must list the abandoned snapshot" << std::endl;
    return false;
  }
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  const bool on_scratch = load.ok() && load->artifact_lock && load->load_snapshot &&
      load->load_snapshot->directory().parent_path() == scratch_snapshot_root();
  const absl::Status status = load.status();
  load = absl::UnknownError("released");
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  if (!on_scratch || fs::exists(abandoned) || read_file_bytes(manifest).find(name) != std::string::npos) {
    std::cerr << "a load on scratch that removes an abandoned snapshot from the game must refresh the inventory: "
                 "on_scratch="
              << on_scratch << " removed=" << !fs::exists(abandoned) << " status=" << status << std::endl;
    return false;
  }
  return true;
}

// A managed run is offered its supervisor's runtime directory and nothing
// else. Where that directory cannot hold the snapshot the copy stays in the
// game, even when the host has other scratch that would do.
bool expect_managed_run_keeps_its_snapshot_in_owned_storage(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "managed_run_snapshot";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  const std::string runtime = g_scratch_candidate.string();
  const fs::path node_scratch = g_scratch_candidate / "node-scratch";
  const fs::path node_snapshots = node_scratch / scratch_snapshot_root().filename();
  fs::create_directories(node_scratch);
  const char* previous_tmpdir = std::getenv("TMPDIR");
  const std::string saved_tmpdir = previous_tmpdir != nullptr ? previous_tmpdir : "";
  ::setenv("TMPDIR", node_scratch.c_str(), 1);
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  // Where one verified stable load keeps its snapshot.
  const auto snapshot_parent = [&](bool managed, bool runtime_usable) {
    if (managed)
      ::setenv("HSTREAM_JOB_MANAGED_RUNTIME", "1", 1);
    else
      ::unsetenv("HSTREAM_JOB_MANAGED_RUNTIME");
    ::setenv("HSTREAM_RUNTIME_CACHE_DIR", runtime_usable ? runtime.c_str() : (dir / "no-such-runtime").c_str(), 1);
    auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
    return load.ok() && load->artifact_lock && load->load_snapshot && load->load_snapshot->verify().ok()
        ? load->load_snapshot->directory().parent_path()
        : fs::path();
  };
  const fs::path managed_with_runtime = snapshot_parent(true, true);
  fs::path managed_without_runtime;
  const std::string refused_records =
      capture_stdout(dir / "refused-records.txt", [&] { managed_without_runtime = snapshot_parent(true, false); });
  const bool node_scratch_untouched = !fs::exists(node_snapshots);
  // The same host scratch is taken by a run that is not managed: it was usable.
  const fs::path unmanaged_without_runtime = snapshot_parent(false, false);
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  ::unsetenv("HSTREAM_JOB_MANAGED_RUNTIME");
  ::setenv("HSTREAM_RUNTIME_CACHE_DIR", runtime.c_str(), 1);
  if (previous_tmpdir != nullptr)
    ::setenv("TMPDIR", saved_tmpdir.c_str(), 1);
  else
    ::unsetenv("TMPDIR");
  if (managed_with_runtime != scratch_snapshot_root() || managed_without_runtime != saved_state(dir) ||
      !node_scratch_untouched || unmanaged_without_runtime != node_snapshots) {
    std::cerr << "a managed run must keep its load snapshot in its runtime directory or in the game: with a usable "
                 "runtime directory "
              << managed_with_runtime << ", without one " << managed_without_runtime
              << ", host scratch untouched=" << node_scratch_untouched << ", unmanaged without one "
              << unmanaged_without_runtime << std::endl;
    return false;
  }
  // The load's record says why the copy is in the game: the one directory the
  // run was offered, and what is wrong with it.
  const std::string reason =
      " detail=copy in the game: " + (dir / "no-such-runtime").string() + " is not an absolute path to a directory\n";
  if (count_timing_records(refused_records, "load-snapshot") != 1 ||
      refused_records.find(reason) == std::string::npos) {
    std::cerr << "a load that keeps its copy in the game must say why scratch was not used:\n"
              << refused_records << std::endl;
    return false;
  }
  return true;
}

// Scratch that qualified can still fail while the copy is written: a quota
// that free space does not show, or a disk that fills meanwhile. The load then
// makes its copy in the game and leaves nothing on scratch.
bool expect_failed_scratch_copy_falls_back_to_the_game(const fs::path& tmpdir) {
  // Root writes into any directory, so the failure below cannot be produced.
  if (::geteuid() == 0) {
    std::cout << "note: running as root; the fallback from a failed scratch copy was not exercised\n";
    return true;
  }
  const fs::path dir = tmpdir / "scratch_copy_failure";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  bool paused = false;
  bool blocked = false;
  absl::StatusOr<hm::stitching::LockedStitchingArtifacts> load = absl::UnknownError("not started");
  std::string records;
  const std::string notices = capture_stream(STDERR_FILENO, dir / "notices.txt", [&] {
    records = capture_stdout(dir / "records.txt", [&] {
      load = load_paused_at(
          dir,
          "LOAD_SNAPSHOT",
          [&] {
            // The snapshot directory exists and is still empty: make it refuse new files.
            const auto snapshots = snapshot_directories(scratch_snapshot_root(), "snapshot-");
            blocked = snapshots.size() == 1 && ::chmod(snapshots[0].c_str(), 0500) == 0;
          },
          &paused);
    });
  });
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  const bool in_game = load.ok() && load->artifact_lock && load->load_snapshot &&
      load->load_snapshot->directory().parent_path() == saved_state(dir) &&
      fs::is_regular_file(fs::symlink_status(load->load_snapshot->directory() / "mapping_0000_x.tif")) &&
      load->load_snapshot->verify().ok();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  const absl::Status status = load.status();
  load = absl::UnknownError("released");
  if (!paused || !blocked || !in_game || !snapshot_directories(scratch_snapshot_root(), "snapshot-").empty() ||
      !snapshot_directories(saved_state(dir), "hstream-control-mask-snapshot-").empty()) {
    std::cerr << "a load whose scratch copy fails must make the copy in the game and leave nothing behind: paused="
              << paused << " blocked=" << blocked << " in_game=" << in_game << " status=" << status << std::endl;
    return false;
  }
  // The load says what it did, without a status code: a line that names one is
  // kept as evidence of whatever fails later in the run.
  if (notices.find("could not be made on local scratch (") == std::string::npos ||
      notices.find("making it in the game") == std::string::npos || notices.find("INTERNAL") != std::string::npos ||
      notices.find("PERMISSION_DENIED") != std::string::npos) {
    std::cerr << "a load that leaves its scratch for the game must say so without a status code: " << notices
              << std::endl;
    return false;
  }
  if (records.find(" detail=copy in the game: the copy on local scratch failed\n") == std::string::npos) {
    std::cerr << "the load's record must say that the copy on scratch failed:\n" << records << std::endl;
    return false;
  }
  return true;
}

// A stable snapshot kept on a filesystem without symbolic links holds copies
// of the two stills, as it did before it linked them to their pins. So does
// one on a filesystem that stores the link and then does not lead it to the
// pinned file: one that cannot be followed, or that ends somewhere else.
bool expect_stable_snapshot_copies_stills_without_symlinks(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stable_snapshot_without_symlinks";
  for (const char* link_result : {"unsupported", "dangling", "misdirected"}) {
    fs::remove_all(dir);
    if (!write_valid_stitching_artifacts(dir))
      return false;
    ::setenv(hm::stitching::kLoadSnapshotInGameVariable, "1", 1);
    ::setenv("HM_TEST_STITCH_SNAPSHOT_LINK_RESULT", link_result, 1);
    bool paused = false;
    bool copied = false;
    auto load = load_paused_at(
        dir,
        "STABLE_VALIDATION",
        [&] {
          const auto snapshots = snapshot_directories(saved_state(dir), "hstream-control-mask-snapshot-");
          copied = snapshots.size() == 1 && fs::is_regular_file(fs::symlink_status(snapshots[0] / "left.png")) &&
              fs::is_regular_file(fs::symlink_status(snapshots[0] / "right.png")) &&
              read_file_bytes(snapshots[0] / "left.png") == "left" &&
              read_file_bytes(snapshots[0] / "right.png") == "right";
        },
        &paused);
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    const bool loaded = load.ok() && load->artifact_lock && load->load_snapshot && load->load_snapshot->verify().ok() &&
        !fs::exists(fs::symlink_status(load->load_snapshot->directory() / "left.png"));
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    const absl::Status status = load.status();
    load = absl::UnknownError("released");
    // The links of a trusted filesystem have no such substitute.
    bool pinned_refused = true;
    if (std::string(link_result) == "unsupported") {
      auto pinned = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
      pinned_refused = absl::IsInternal(pinned.status());
    }
    ::unsetenv("HM_TEST_STITCH_SNAPSHOT_LINK_RESULT");
    ::unsetenv(hm::stitching::kLoadSnapshotInGameVariable);
    if (!paused || !copied || !loaded || !pinned_refused) {
      std::cerr << "a stable snapshot must copy the stills where they cannot be linked to their pins (" << link_result
                << "): paused=" << paused << " copied=" << copied << " loaded=" << loaded
                << " pinned_refused=" << pinned_refused << " status=" << status << std::endl;
      return false;
    }
  }
  return true;
}

bool expect_unreliable_load_refreshes_legacy_identity_revision(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "unreliable_legacy_identity_revision";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  auto artifact_lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!artifact_lock.ok())
    return false;
  auto bindings = hm::stitching::stitch_artifact_binding_revision_locked(dir);
  if (!bindings.ok())
    return false;
  const std::string logical_id = "legacy-v2-logical-generation";
  std::ofstream identity(
      saved_state(dir) / hm::stitching::kStitchGenerationArtifact, std::ios::binary | std::ios::trunc);
  identity << "version=2\nlogical-size=" << logical_id.size() << "\nbindings-size=" << bindings->size() << '\n'
           << logical_id << *bindings;
  identity.close();
  artifact_lock->reset();
  if (!identity)
    return false;

  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  const bool verified = load.ok() && load->artifact_lock && load->load_snapshot && load->generation_id == logical_id &&
      load->load_snapshot->verify().ok();
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  if (!verified) {
    std::cerr << "unreliable legacy identity migration must refresh the load revision: " << load.status() << std::endl;
    return false;
  }
  return true;
}

bool expect_akaze_calibration_loading_contract(const fs::path& tmpdir) {
  const fs::path missing = tmpdir / "missing-akaze-calibration";
  fs::create_directories(missing);
  const auto absent = hm::stitching::load_akaze_matching_calibration(missing);
  if (!absent.ok() || absent->left.has_value() || absent->right.has_value()) {
    std::cerr << "missing AKAZE calibration must remain optional: " << absent.status() << std::endl;
    return false;
  }

  const fs::path malformed = tmpdir / "malformed-akaze-calibration";
  fs::create_directories(malformed);
  if (!write_text_file(malformed / "left_calibration.json", "{not-valid-json"))
    return false;
  const auto invalid = hm::stitching::load_akaze_matching_calibration(malformed);
  if (!absl::IsInvalidArgument(invalid.status())) {
    std::cerr << "malformed AKAZE calibration must fail closed: " << invalid.status() << std::endl;
    return false;
  }

  const fs::path valid = tmpdir / "valid-akaze-calibration";
  fs::create_directories(valid);
  constexpr const char* kCamera = R"({
    "width": 7680, "height": 4320,
    "fx": 4975.75, "fy": 4983.25, "cx": 3824.5, "cy": 2173.5,
    "d": [0.217, 0.103, 0.205, 0.112]
  })";
  if (!write_text_file(
          valid / "left_calibration.json",
          std::string("{\"left_uniforms\":") + kCamera + ",\"right_uniforms\":" + kCamera + "}")) {
    return false;
  }
  const auto loaded = hm::stitching::load_akaze_matching_calibration(valid);
  if (!loaded.ok() || !loaded->left.has_value() || !loaded->right.has_value() ||
      !loaded->source_profile_fingerprint.has_value() || loaded->source_profile_fingerprint->size() != 64 ||
      loaded->left->resolution != cv::Size(7680, 4320) || std::abs(loaded->right->fy - 4983.25) > 1e-9) {
    std::cerr << "valid paired AKAZE calibration was not loaded: " << loaded.status() << std::endl;
    return false;
  }
  const fs::path isolated = tmpdir / "symlinked-akaze-calibration";
  fs::create_directories(isolated);
  std::error_code symlink_error;
  fs::create_symlink(valid / "left_calibration.json", isolated / "left_calibration.json", symlink_error);
  const auto symlinked = symlink_error ? decltype(loaded)(absl::InternalError(symlink_error.message()))
                                       : hm::stitching::load_akaze_matching_calibration(isolated);
  if (!symlinked.ok() || !symlinked->left.has_value() ||
      symlinked->source_profile_fingerprint != loaded->source_profile_fingerprint) {
    std::cerr << "isolated games must load and fingerprint their symlinked AKAZE profile: " << symlinked.status()
              << std::endl;
    return false;
  }
  const fs::path fifo_game = tmpdir / "fifo-akaze-calibration";
  fs::create_directories(fifo_game);
  const fs::path fifo = tmpdir / "calibration-profile-fifo";
  if (::mkfifo(fifo.c_str(), 0600) != 0) {
    std::cerr << "failed to create AKAZE FIFO fixture" << std::endl;
    return false;
  }
  symlink_error.clear();
  fs::create_symlink(fifo, fifo_game / "left_calibration.json", symlink_error);
  const auto fifo_profile = symlink_error ? decltype(loaded)(absl::InternalError(symlink_error.message()))
                                          : hm::stitching::load_akaze_matching_calibration(fifo_game);
  if (!absl::IsFailedPrecondition(fifo_profile.status())) {
    std::cerr << "AKAZE profile reader must reject a symlinked FIFO without blocking: " << fifo_profile.status()
              << std::endl;
    return false;
  }
  return true;
}

bool expect_rink_leveling_response_reader_is_bounded(const fs::path& tmpdir) {
  const fs::path directory = tmpdir / "rink-leveling-response-reader";
  fs::create_directories(directory);
  const fs::path response = directory / "response";
  if (!absl::IsNotFound(hm::stitching::read_rink_leveling_response_file(response).status())) {
    std::cerr << "Missing rink leveling response must remain pollable" << std::endl;
    return false;
  }
  if (!write_text_file(response, "skip\n"))
    return false;
  auto skip = hm::stitching::read_rink_leveling_response_file(response);
  if (!skip.ok() || skip->has_value()) {
    std::cerr << "Valid rink leveling skip response was not parsed: " << skip.status() << std::endl;
    return false;
  }
  if (!write_text_file(response, "use 11 -22.5 3.25\n"))
    return false;
  auto use = hm::stitching::read_rink_leveling_response_file(response);
  if (!use.ok() || !use->has_value() || **use != std::array<double, 3>{11.0, -22.5, 3.25}) {
    std::cerr << "Valid rink leveling angle response was not parsed: " << use.status() << std::endl;
    return false;
  }
  if (!write_text_file(response, std::string(257, 'x')) ||
      !absl::IsResourceExhausted(hm::stitching::read_rink_leveling_response_file(response).status())) {
    std::cerr << "Oversized rink leveling response was not rejected" << std::endl;
    return false;
  }
  fs::remove(response);
  const fs::path target = directory / "target";
  if (!write_text_file(target, "skip\n"))
    return false;
  fs::create_symlink(target, response);
  if (!absl::IsFailedPrecondition(hm::stitching::read_rink_leveling_response_file(response).status())) {
    std::cerr << "Symlinked rink leveling response was not rejected" << std::endl;
    return false;
  }
  fs::remove(response);
  if (::mkfifo(response.c_str(), 0600) != 0) {
    std::cerr << "Could not create rink leveling response FIFO fixture" << std::endl;
    return false;
  }
  const auto before = std::chrono::steady_clock::now();
  const auto fifo = hm::stitching::read_rink_leveling_response_file(response);
  const auto elapsed = std::chrono::steady_clock::now() - before;
  if (!absl::IsFailedPrecondition(fifo.status()) || elapsed > std::chrono::seconds(1)) {
    std::cerr << "FIFO rink leveling response was not rejected promptly: " << fifo.status() << std::endl;
    return false;
  }
  return true;
}

// A stable load checks the seam's pixels once, on the copy it loads, and
// normalizes a seam that needs it in the game first. It links the two stills
// to their pins instead of copying them, and the dependency check still reads
// their timestamps.
bool expect_stable_load_decodes_seam_once_and_links_stills(const fs::path& tmpdir) {
  using hm::stitching::HuginProject;
  const fs::path dir = tmpdir / "stable_load_seam_and_stills";
  const auto stable_load = [&] {
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    return load;
  };
  const auto verified = [](absl::StatusOr<hm::stitching::LockedStitchingArtifacts>& load) {
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    const bool ok = load.ok() && load->artifact_lock && load->load_snapshot && load->load_snapshot->verify().ok();
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    return ok;
  };

  // A seam that fills the canvas: one decode, on the snapshot.
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  uint64_t before = HuginProject::SeamDecodesForTesting();
  auto load = stable_load();
  const uint64_t fitted_decodes = HuginProject::SeamDecodesForTesting() - before;
  const bool fitted_loaded = verified(load);
  const bool stills_not_kept = fitted_loaded &&
      !fs::exists(fs::symlink_status(load->load_snapshot->directory() / "left.png")) &&
      !fs::exists(fs::symlink_status(load->load_snapshot->directory() / "right.png")) &&
      fs::is_regular_file(fs::symlink_status(load->load_snapshot->directory() / "seam_file.png"));
  load = absl::UnknownError("released");
  if (!fitted_loaded || fitted_decodes != 1 || !stills_not_kept) {
    std::cerr << "a stable load must decode a fitted seam once and keep no copy of the stills: decodes="
              << fitted_decodes << " loaded=" << fitted_loaded << " stills_not_kept=" << stills_not_kept << std::endl;
    return false;
  }

  // The stills are linked to their pins while the snapshot is checked.
  bool paused = false;
  bool linked = false;
  load = load_paused_at(
      dir,
      "STABLE_VALIDATION",
      [&] {
        const auto snapshots = snapshot_directories(scratch_snapshot_root(), "snapshot-");
        linked = snapshots.size() == 1 && fs::is_symlink(snapshots[0] / "left.png") &&
            fs::is_symlink(snapshots[0] / "right.png") && read_file_bytes(snapshots[0] / "left.png") == "left";
      },
      &paused);
  const bool linked_load = load.ok() && load->artifact_lock && load->load_snapshot;
  load = absl::UnknownError("released");
  if (!paused || !linked || !linked_load) {
    std::cerr << "a stable snapshot must link the stills to their pinned files: " << load.status() << std::endl;
    return false;
  }

  // A seam with an offset is normalized in the game, then checked once on the snapshot.
  cv::Mat cropped(30, 150, CV_8U, cv::Scalar(0));
  cropped.colRange(75, cropped.cols).setTo(255);
  if (!cv::imwrite((saved_state(dir) / "seam_file.png").string(), cropped) ||
      !add_png_pixel_offset(saved_state(dir) / "seam_file.png", 5, 1)) {
    return false;
  }
  before = HuginProject::SeamDecodesForTesting();
  load = stable_load();
  const uint64_t normalized_decodes = HuginProject::SeamDecodesForTesting() - before;
  const cv::Mat published = cv::imread((saved_state(dir) / "seam_file.png").string(), cv::IMREAD_GRAYSCALE);
  const cv::Mat loaded = load.ok() && load->load_snapshot
      ? cv::imread((load->load_snapshot->directory() / "seam_file.png").string(), cv::IMREAD_GRAYSCALE)
      : cv::Mat();
  const bool normalized_loaded = verified(load);
  load = absl::UnknownError("released");
  // The normalization decodes the cropped seam and the one it wrote; the snapshot check is the third.
  if (!normalized_loaded || published.size() != cv::Size(160, 32) || loaded.size() != cv::Size(160, 32) ||
      normalized_decodes != 3) {
    std::cerr << "a stable load must normalize a cropped seam in the game and load the normalized one: decodes="
              << normalized_decodes << " published=" << published.size() << " loaded=" << loaded.size() << std::endl;
    return false;
  }

  // A seam that fills the canvas but cannot be used is found on the snapshot: not configured.
  for (const char* defect : {"uniform", "corrupt"}) {
    if (!write_valid_stitching_artifacts(dir))
      return false;
    const fs::path seam = saved_state(dir) / "seam_file.png";
    const bool damaged = std::string(defect) == "uniform"
        ? cv::imwrite(seam.string(), cv::Mat(32, 160, CV_8U, cv::Scalar(255)))
        : corrupt_png_idat_with_valid_crc(seam);
    load = stable_load();
    if (!damaged || !load.ok() || load->artifact_lock || load->load_snapshot ||
        !snapshot_directories(scratch_snapshot_root(), "snapshot-").empty()) {
      std::cerr << "a stable load must report a " << defect
                << " seam as not configured and keep no snapshot: " << load.status() << std::endl;
      return false;
    }
  }

  // A still that became newer than the project after the published files were
  // checked is seen through its pin: the generation is stale, not configured.
  if (!write_valid_stitching_artifacts(dir))
    return false;
  load = load_paused_at(
      dir,
      "POST_VALIDATION",
      [&] { fs::last_write_time(saved_state(dir) / "left.png", fs::file_time_type::clock::now()); },
      &paused);
  if (!paused || !load.ok() || load->artifact_lock || load->load_snapshot) {
    std::cerr << "a still newer than its project must make a stable load report not configured: " << load.status()
              << std::endl;
    return false;
  }

  // A still replaced while the snapshot is made fails the load.
  if (!write_valid_stitching_artifacts(dir))
    return false;
  std::error_code error;
  load = load_paused_at(
      dir,
      "LOAD_SNAPSHOT",
      [&] {
        fs::copy_file(saved_state(dir) / "right.png", dir / "replacement-left.png", error);
        if (!error)
          fs::rename(dir / "replacement-left.png", saved_state(dir) / "left.png", error);
      },
      &paused);
  if (!paused || error || !absl::IsAborted(load.status()) ||
      !snapshot_directories(scratch_snapshot_root(), "snapshot-").empty()) {
    std::cerr << "a still replaced while the snapshot is made must abort the load: " << load.status() << std::endl;
    return false;
  }
  return true;
}

// A generation whose provenance records no source sizes gets them from the
// PNG headers of its two stills. A stable load reads those headers through
// the files it pinned: a still that is replaced after the published files
// were checked and before they were pinned is the one whose size it reports.
bool expect_stable_load_reads_source_sizes_from_pinned_stills(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "stable_load_source_sizes";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  // Replaces a still by a PNG of the given size that is as old as the still it
  // replaces, so the projects stay newer than it.
  const auto write_still = [&](const char* name, int width, int height) {
    const fs::path path = saved_state(dir) / name;
    const fs::path staged = dir / (std::string("staged-") + name);
    std::error_code error;
    if (!cv::imwrite(staged.string(), cv::Mat(height, width, CV_8UC3, cv::Scalar(0, 0, 0))))
      return false;
    fs::last_write_time(staged, fs::last_write_time(path), error);
    if (!error)
      fs::rename(staged, path, error);
    return !error;
  };
  if (!write_still("left.png", 40, 30) || !write_still("right.png", 50, 30))
    return false;
  using Sizes = hm::stitching::StitchSourceSizes;
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  const bool read = load.ok() && load->artifact_lock && load->load_snapshot && load->source_sizes &&
      *load->source_sizes == Sizes{{{40, 30}, {50, 30}}};
  absl::Status status = load.status();
  load = absl::UnknownError("released");
  if (!read) {
    std::cerr << "a stable load must read the source sizes of a generation that records none from its stills: "
              << status << std::endl;
    return false;
  }
  bool paused = false;
  bool replaced = false;
  load = load_paused_at(dir, "POST_VALIDATION", [&] { replaced = write_still("left.png", 44, 30); }, &paused);
  const bool pinned = load.ok() && load->artifact_lock && load->load_snapshot && load->source_sizes &&
      *load->source_sizes == Sizes{{{44, 30}, {50, 30}}};
  status = load.status();
  load = absl::UnknownError("released");
  if (!paused || !replaced || !pinned) {
    std::cerr << "a stable load must report the sizes of the stills it pinned, not of the ones it checked first: "
                 "paused="
              << paused << " replaced=" << replaced << " status=" << status << std::endl;
    return false;
  }
  return true;
}

// How many pages of `path` this host holds in its page cache, or -1.
long resident_pages(const fs::path& path) {
  const int descriptor = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  struct stat metadata{};
  if (descriptor < 0 || ::fstat(descriptor, &metadata) != 0 || metadata.st_size <= 0) {
    if (descriptor >= 0)
      ::close(descriptor);
    return -1;
  }
  const size_t size = static_cast<size_t>(metadata.st_size);
  void* mapping = ::mmap(nullptr, size, PROT_READ, MAP_SHARED, descriptor, 0);
  ::close(descriptor);
  if (mapping == MAP_FAILED)
    return -1;
  const size_t page = static_cast<size_t>(::sysconf(_SC_PAGESIZE));
  std::vector<unsigned char> pages((size + page - 1) / page);
  long resident = ::mincore(mapping, size, pages.data()) == 0 ? 0 : -1;
  for (size_t index = 0; resident >= 0 && index < pages.size(); ++index)
    resident += pages[index] & 1;
  ::munmap(mapping, size);
  return resident;
}

// The copy and both hashes of a stable load come from one reading of the
// published files through this host's page cache. A copy that does not have
// the contents its version-3 identity records is therefore read once more,
// with the cached pages dropped first, before the load concludes that the
// published files changed and gives them a new generation.
bool expect_stable_load_reads_again_before_relabelling(const fs::path& tmpdir) {
  using hm::stitching::stitch_artifact_fingerprint_passes_for_testing;
  const fs::path dir = tmpdir / "stable_load_second_reading";
  fs::remove_all(dir);
  if (!write_valid_stitching_artifacts(dir))
    return false;
  auto adopted = hm::stitching::lock_validated_stitching_artifacts(dir.string());
  if (!adopted.ok() || !adopted->artifact_lock || adopted->generation_id.empty()) {
    std::cerr << "the fixture could not adopt a generation identity: " << adopted.status() << std::endl;
    return false;
  }
  const std::string generation = adopted->generation_id;
  adopted = absl::UnknownError("released");
  const fs::path sidecar = saved_state(dir) / hm::stitching::kStitchGenerationArtifact;
  const fs::path mapping = saved_state(dir) / "mapping_0000_x.tif";
  const std::string sidecar_bytes = read_file_bytes(sidecar);
  const auto sidecar_time = fs::last_write_time(sidecar);
  const std::string mapping_bytes = read_file_bytes(mapping);

  // One stable load, with what it printed and how many times it hashed a
  // whole set of artifacts before its verification.
  struct Reading {
    absl::StatusOr<hm::stitching::LockedStitchingArtifacts> load = absl::UnknownError("not started");
    std::string records;
    std::string notices;
    uint64_t passes{0};
    bool verified{false};
    std::string snapshot_mapping;
  };
  const auto stable_load = [&](Reading* reading, const std::function<void()>& run) {
    const uint64_t before = stitch_artifact_fingerprint_passes_for_testing();
    reading->notices = capture_stream(
        STDERR_FILENO, dir / "notices.txt", [&] { reading->records = capture_stdout(dir / "records.txt", run); });
    reading->passes = stitch_artifact_fingerprint_passes_for_testing() - before;
    ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    const bool loaded = reading->load.ok() && reading->load->artifact_lock && reading->load->load_snapshot;
    if (loaded)
      reading->snapshot_mapping = read_file_bytes(reading->load->load_snapshot->directory() / "mapping_0000_x.tif");
    reading->verified = loaded && reading->load->load_snapshot->verify().ok();
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  };
  const auto plain_load = [&](Reading* reading) {
    stable_load(reading, [&] {
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
      reading->load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    });
  };
  const auto parts = [](const Reading& reading, size_t count) {
    return count_timing_records(reading.records, "load-source-check") == 1 &&
        count_timing_records(reading.records, "load-snapshot") == count &&
        count_timing_records(reading.records, "load-snapshot-check") == count &&
        count_timing_records(reading.records, "load-identity") == count;
  };

  // 1. The first copy has one wrong byte, as a wrong page in this host's cache
  // would give it. The load drops its cached pages of the published files and
  // reads them again; the second copy is whole.
  struct statfs filesystem{};
  const bool drops_pages = ::statfs(saved_state(dir).c_str(), &filesystem) == 0 &&
      (filesystem.f_type == 0xEF53 || filesystem.f_type == 0x58465342 || filesystem.f_type == 0x9123683E);
  const long resident_before = resident_pages(mapping);
  long resident_at_second_reading = -1;
  bool paused = false;
  Reading healed;
  ::setenv("HM_TEST_STITCH_CORRUPT_FIRST_SNAPSHOT_COPY", "mapping_0000_x.tif", 1);
  stable_load(&healed, [&] {
    healed.load = load_paused_at(dir, "REREAD", [&] { resident_at_second_reading = resident_pages(mapping); }, &paused);
  });
  ::unsetenv("HM_TEST_STITCH_CORRUPT_FIRST_SNAPSHOT_COPY");
  const bool kept_generation = healed.load.ok() && healed.load->generation_id == generation;
  const bool sidecar_untouched =
      read_file_bytes(sidecar) == sidecar_bytes && fs::last_write_time(sidecar) == sidecar_time;
  healed.load = absl::UnknownError("released");
  if (!paused || !healed.verified || !kept_generation || healed.snapshot_mapping != mapping_bytes ||
      !sidecar_untouched || healed.passes != 2 || !parts(healed, 2)) {
    std::cerr << "a copy that does not match its recorded identity must be read once more, and a second copy that "
                 "matches must load under the same generation with the identity file untouched: paused="
              << paused << " verified=" << healed.verified << " kept_generation=" << kept_generation
              << " second_copy_whole=" << (healed.snapshot_mapping == mapping_bytes)
              << " sidecar_untouched=" << sidecar_untouched << " hash_passes=" << healed.passes << "\n"
              << healed.records << std::endl;
    return false;
  }
  if (healed.records.find(" detail=second copy on local scratch\n") == std::string::npos ||
      healed.notices.find("a second read of the published files did") == std::string::npos ||
      healed.notices.find("FAILED_PRECONDITION") != std::string::npos) {
    std::cerr << "a load that read twice must say so, without a status code:\n"
              << healed.records << healed.notices << std::endl;
    return false;
  }
  // The second reading is of the filesystem, not of the pages the first one
  // left: they were dropped before it. Shown where the kernel drops clean
  // pages on request, which a memory-backed test directory does not.
  if (!drops_pages) {
    std::cout << "note: the test directory is not on ext4, XFS or Btrfs; that cached pages are dropped before the "
                 "second reading was not exercised\n";
  } else if (resident_before <= 0 || resident_at_second_reading != 0) {
    std::cerr << "the cached pages of a published file must be dropped before it is read again: resident before the "
                 "load "
              << resident_before << ", at the second reading " << resident_at_second_reading << std::endl;
    return false;
  }

  // 2. The published bytes really changed without their identity. Both
  // readings agree with each other and not with the identity, and the load
  // gives the contents a new generation, as it did before it read twice.
  if (!rewrite_in_place_keeping_mtime(mapping))
    return false;
  const std::string changed_bytes = read_file_bytes(mapping);
  Reading changed;
  plain_load(&changed);
  const std::string new_generation = changed.load.ok() ? changed.load->generation_id : std::string();
  changed.load = absl::UnknownError("released");
  if (!changed.verified || new_generation.empty() || new_generation == generation ||
      changed.snapshot_mapping != changed_bytes || changed_bytes == mapping_bytes ||
      read_file_bytes(sidecar) == sidecar_bytes || !parts(changed, 2) ||
      changed.notices.find("a second read of the published files did") != std::string::npos) {
    std::cerr << "published files that changed without their identity must get a new generation after the second "
                 "reading: verified="
              << changed.verified << " generation_changed=" << (!new_generation.empty() && new_generation != generation)
              << " sidecar_rewritten=" << (read_file_bytes(sidecar) != sidecar_bytes) << "\n"
              << changed.records << changed.notices << std::endl;
    return false;
  }

  // 3. The next load finds contents and identity in agreement and reads once.
  Reading settled;
  plain_load(&settled);
  const bool same_generation = settled.load.ok() && settled.load->generation_id == new_generation;
  settled.load = absl::UnknownError("released");
  if (!settled.verified || !same_generation || settled.passes != 1 || !parts(settled, 1)) {
    std::cerr << "a load whose copy matches its identity must read once: verified=" << settled.verified
              << " same_generation=" << same_generation << " hash_passes=" << settled.passes << "\n"
              << settled.records << std::endl;
    return false;
  }
  return true;
}

// Two 120x80 cameras side by side on a 200x80 canvas, 40 columns of overlap.
constexpr int kCompactCanvasWidth = 200;
constexpr int kCompactCanvasHeight = 80;

// The quarter pixel keeps every coordinate off (-1, -1), which is how Hugin says it cannot
// transform a pixel.
hm::stitching::PanoramaTransform compact_fixture_transform() {
  return [](int camera, const std::vector<cv::Point>& panorama, std::vector<cv::Point2d>* source) {
    source->clear();
    for (const cv::Point& pixel : panorama)
      source->emplace_back(pixel.x - 80.0 * camera + 0.25, pixel.y + 0.25);
    return absl::OkStatus();
  };
}

std::array<cv::Mat, 2> compact_fixture_stills() {
  std::array<cv::Mat, 2> stills;
  for (int camera = 0; camera < 2; ++camera) {
    stills[camera] = cv::Mat(80, 120, CV_8UC3);
    for (int y = 0; y < 80; ++y)
      for (int x = 0; x < 120; ++x)
        stills[camera].at<cv::Vec3b>(y, x) = cv::Vec3b(
            static_cast<uint8_t>(40 + x + 80 * camera),
            static_cast<uint8_t>(60 + y),
            static_cast<uint8_t>(90 + 40 * camera));
  }
  return stills;
}

// A generation as the in-process renderer publishes it by default: its files are the renderer's
// own, in the compact form. `rendered` receives what those files were encoded from.
bool write_compact_stitching_artifacts(const fs::path& dir, hm::stitching::PanoramaRendered* rendered = nullptr) {
  using namespace hm::stitching;
  fs::create_directories(dir);
  const fs::path state = saved_state(dir);
  const std::string project = "p f2 w200 h80 v200\ni w120 h80 f0 v70 n\"left.png\"\ni w120 h80 f0 v70 n\"right.png\"\n";
  const std::array<cv::Mat, 2> stills = compact_fixture_stills();
  if (!cv::imwrite((state / "left.png").string(), stills[0]) ||
      !cv::imwrite((state / "right.png").string(), stills[1]) || !write_text_file(state / "hm_project.pto", project) ||
      !write_text_file(state / "autooptimiser_out.pto", project))
    return false;
  set_write_time(state / "left.png", 0);
  set_write_time(state / "right.png", 0);
  set_write_time(state / "hm_project.pto", 1);
  set_write_time(state / "autooptimiser_out.pto", 2);
  PanoramaArtifactOptions options;
  options.transform = compact_fixture_transform();
  options.format = PanoramaArtifactFormat::kCompact;
  options.rendered = rendered;
  const absl::Status status = RenderPanoramaArtifacts(state, options);
  if (!status.ok()) {
    std::cerr << "the compact fixture must render: " << status << std::endl;
    return false;
  }
  return write_canvas_provenance(dir, /*max_output_width=*/0, kCompactCanvasWidth, kCompactCanvasHeight);
}

bool same_image(const cv::Mat& first, const cv::Mat& second) {
  return first.type() == second.type() && first.size() == second.size() && cv::norm(first, second, cv::NORM_INF) == 0;
}

// The stitcher's control masks against the renderer's own maps and seam.
bool control_masks_match(const hm::pano::ControlMasks& masks, const hm::stitching::PanoramaRendered& rendered) {
  const auto& maps = rendered.maps;
  return same_image(masks.img1_col, maps.cameras[0].x) && same_image(masks.img1_row, maps.cameras[0].y) &&
      same_image(masks.img2_col, maps.cameras[1].x) && same_image(masks.img2_row, maps.cameras[1].y) &&
      masks.positions.size() == 2 && masks.positions[0].xpos == maps.cameras[0].rectangle.x - maps.canvas.x &&
      masks.positions[1].xpos == maps.cameras[1].rectangle.x - maps.canvas.x &&
      masks.positions[0].ypos == maps.cameras[0].rectangle.y - maps.canvas.y &&
      masks.positions[1].ypos == maps.cameras[1].rectangle.y - maps.canvas.y &&
      masks.whole_seam_mask_image.size() == rendered.labels.size() &&
      cv::countNonZero((masks.whole_seam_mask_image == 1) != (rendered.labels == 0)) == 0;
}

// hm-cupano's loader on a directory of files, against the renderer's own maps and seam.
bool control_masks_match(const fs::path& directory, const hm::stitching::PanoramaRendered& rendered) {
  hm::pano::ControlMasks masks;
  return masks.load(directory.string(), 0) && control_masks_match(masks, rendered);
}

// Every check a load makes of a generation, on one in the compact form: the content checks of a
// trusted filesystem, the stable copy of an untrusted one with its hash, and the lightweight
// canvas check with its own PNG decoder. The loader then reads the renderer's maps and seam.
bool expect_compact_generation_loads(const fs::path& tmpdir) {
  const fs::path dir = tmpdir / "compact_generation";
  fs::remove_all(dir);
  hm::stitching::PanoramaRendered rendered;
  if (!write_compact_stitching_artifacts(dir, &rendered))
    return false;
  // What makes the generation compact, so that the cases below mean what they say.
  TIFF* placement = TIFFOpen((saved_state(dir) / "mapping_0000.tif").c_str(), "r");
  TIFF* map = TIFFOpen((saved_state(dir) / "mapping_0000_x.tif").c_str(), "r");
  uint16_t samples = 0, bits = 0, placement_compression = 0, map_compression = 0;
  const bool compact = placement != nullptr && map != nullptr &&
      TIFFGetField(placement, TIFFTAG_SAMPLESPERPIXEL, &samples) &&
      TIFFGetField(placement, TIFFTAG_BITSPERSAMPLE, &bits) &&
      TIFFGetField(placement, TIFFTAG_COMPRESSION, &placement_compression) &&
      TIFFGetField(map, TIFFTAG_COMPRESSION, &map_compression) && samples == 1 && bits == 8 &&
      placement_compression == COMPRESSION_ADOBE_DEFLATE && map_compression == COMPRESSION_ADOBE_DEFLATE &&
      read_file_bytes(saved_state(dir) / "seam_file.png").size() > 24 &&
      read_file_bytes(saved_state(dir) / "seam_file.png")[24] == 1;
  if (placement != nullptr)
    TIFFClose(placement);
  if (map != nullptr)
    TIFFClose(map);
  if (!compact) {
    std::cerr << "the compact fixture must hold Deflate maps, coverage placement files and a 1-bit seam" << std::endl;
    return false;
  }
  if (!expect_configured(dir, true, "a compact generation must be configured"))
    return false;
  auto lightweight = hm::stitching::try_lock_canvas_constraint_check(dir, /*max_output_width=*/0);
  if (!lightweight.ok() || !lightweight->artifact_lock || !lightweight->artifacts_compatible ||
      lightweight->requires_regeneration) {
    std::cerr << "the lightweight canvas check must accept a compact generation: " << lightweight.status() << std::endl;
    return false;
  }
  lightweight = absl::UnknownError("released");
  for (const bool unreliable : {false, true}) {
    if (unreliable)
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    auto load = hm::stitching::lock_stitching_artifacts_for_load(dir.string());
    const bool loaded = load.ok() && load->artifact_lock && load->load_snapshot &&
        load->canvas_size.width == static_cast<size_t>(kCompactCanvasWidth) &&
        load->canvas_size.height == static_cast<size_t>(kCompactCanvasHeight) && !load->generation_id.empty();
    const bool masks = loaded && control_masks_match(load->load_snapshot->directory(), rendered);
    const bool verified = loaded && load->load_snapshot->verify().ok();
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    if (!loaded || !masks || !verified) {
      std::cerr << "a compact generation must load " << (unreliable ? "from a stable copy" : "from its pinned files")
                << ": loaded=" << loaded << " masks=" << masks << " verified=" << verified
                << " status=" << load.status() << std::endl;
      return false;
    }
  }
  return true;
}

// The identity a publication leaves in the sidecar, for a fixture whose files were written
// directly: the first generation query writes the sidecar a publication would have written.
std::optional<hm::stitching::StitchArtifactContentIdentity> published_identity(const fs::path& dir) {
  auto lock = hm::stitching::HuginProject::RecoverAndLock(dir);
  if (!lock.ok() || !hm::stitching::HuginProject::GenerationId(dir, **lock).ok())
    return std::nullopt;
  auto bound = hm::stitching::stitch_artifact_bound_identity_locked(dir);
  return bound.ok() ? *bound : std::nullopt;
}

// The stitcher's first load after an in-process render takes the renderer's images, and only
// then: the published sidecar has to name that render with its bindings unchanged, one load
// gets the images, and what was published is still checked afterwards.
bool expect_stitcher_load_takes_rendered_images(const fs::path& tmpdir) {
  using hm::stitching::HuginProject;
  using hm::stitching::LoadControlMasks;
  using hm::stitching::lock_stitching_artifacts_for_stitcher;
  using hm::stitching::PanoramaRendered;
  const fs::path dir = tmpdir / "stitcher_handoff";
  ::unsetenv("HM_STITCH_HANDOFF");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  PanoramaRendered rendered;
  std::optional<hm::stitching::StitchArtifactContentIdentity> identity;
  const auto publish = [&] {
    fs::remove_all(dir);
    identity.reset();
    if (write_compact_stitching_artifacts(dir, &rendered))
      identity = published_identity(dir);
    return identity.has_value();
  };
  const auto offer = [&] {
    HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, rendered);
  };
  const auto offered = [&] { return HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint); };
  const auto snapshots = [&] {
    return snapshot_directories(scratch_snapshot_root(), "snapshot-").size() +
        snapshot_directories(saved_state(dir), "hstream-control-mask-snapshot-").size();
  };
  // What a load reports: whether it was handed the images, and whether its masks are the render's.
  struct Loaded {
    bool ok{false};
    bool handed_over{false};
    bool masks{false};
    absl::Status verified;
    std::string generation;
  };
  const auto load = [&](bool for_stitcher = true) {
    Loaded result;
    auto locked = for_stitcher ? lock_stitching_artifacts_for_stitcher(dir.string())
                               : hm::stitching::lock_stitching_artifacts_for_load(dir.string());
    if (!locked.ok() || !locked->artifact_lock || !locked->load_snapshot) {
      result.verified = locked.ok() ? absl::NotFoundError("not configured") : locked.status();
      return result;
    }
    result.ok = true;
    result.handed_over = locked->rendered != nullptr;
    // Handed-over images come without a snapshot of the files, and the other way round.
    if (result.handed_over != locked->load_snapshot->directory().empty())
      result.ok = false;
    result.generation = locked->generation_id;
    hm::pano::ControlMasks masks;
    result.masks = LoadControlMasks(&*locked, dir.string(), 0, &masks).ok() && control_masks_match(masks, rendered) &&
        locked->rendered == nullptr;
    result.verified = locked->load_snapshot->verify();
    return result;
  };
  const auto fail = [](const std::string& message, const Loaded& loaded) {
    std::cerr << message << ": ok=" << loaded.ok << " handed_over=" << loaded.handed_over << " masks=" << loaded.masks
              << " verified=" << loaded.verified << std::endl;
    return false;
  };

  for (const bool unreliable : {false, true}) {
    if (!publish())
      return false;
    if (unreliable)
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    // The load API of every other reader never hands images over, and leaves the offer alone.
    offer();
    Loaded loaded = load(/*for_stitcher=*/false);
    if (!loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() ||
        !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint)) {
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      return fail("a load that is not the stitcher's must read the files and leave the images", loaded);
    }
    // The stitcher's first load: no snapshot, no decode of the seam, no pass over the files
    // before the masks exist. The verification afterwards hashes them where metadata is untrusted.
    const uint64_t decodes = HuginProject::SeamDecodesForTesting();
    const uint64_t passes = hm::stitching::stitch_artifact_fingerprint_passes_for_testing();
    auto locked = lock_stitching_artifacts_for_stitcher(dir.string());
    const bool handed_over = locked.ok() && locked->artifact_lock && locked->load_snapshot &&
        locked->rendered != nullptr && locked->load_snapshot->directory().empty() &&
        locked->generation_id == identity->generation_id && locked->content_validated &&
        locked->canvas_size.width == static_cast<size_t>(kCompactCanvasWidth) &&
        locked->canvas_size.height == static_cast<size_t>(kCompactCanvasHeight) && snapshots() == 0 &&
        HuginProject::SeamDecodesForTesting() == decodes &&
        hm::stitching::stitch_artifact_fingerprint_passes_for_testing() == passes &&
        !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint);
    hm::pano::ControlMasks masks;
    const bool filled = handed_over && LoadControlMasks(&*locked, dir.string(), 0, &masks).ok() &&
        control_masks_match(masks, rendered) && control_masks_match(saved_state(dir), rendered) &&
        locked->rendered == nullptr;
    const absl::Status verified = handed_over ? locked->load_snapshot->verify() : absl::UnknownError("no hand-over");
    const uint64_t verify_passes = hm::stitching::stitch_artifact_fingerprint_passes_for_testing() - passes;
    // One call gets the images. A second one under the same lock has no snapshot of the files to
    // read instead, and must not go looking for them in the working directory: it is refused,
    // and the masks the first call filled stay as they are.
    const absl::Status second =
        filled ? LoadControlMasks(&*locked, dir.string(), 0, &masks) : absl::UnknownError("no hand-over");
    const bool refused = absl::IsFailedPrecondition(second) && control_masks_match(masks, rendered);
    locked = absl::UnknownError("released");
    if (!handed_over || !filled || !verified.ok() || verify_passes != (unreliable ? 1u : 0u) || !refused) {
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      std::cerr << "the stitcher's first load after a render must take the renderer's images: unreliable=" << unreliable
                << " handed_over=" << handed_over << " filled=" << filled << " verified=" << verified
                << " passes during verify=" << verify_passes << " second call=" << second << std::endl;
      return false;
    }
    // One load gets them: the next one, as after a pipeline rebuild, reads the files.
    loaded = load();
    if (!loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() ||
        loaded.generation != identity->generation_id) {
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      return fail("a second load must read the files of the same generation", loaded);
    }

    // A published map rewritten after the images were handed over: the verification that follows
    // every load still looks at what was published. Where metadata is trusted the rewrite shows
    // in the file's times and the bindings have moved. Where it is not, the times are put back,
    // and the content hash no longer matches the sidecar. The stages verify through
    // VerifyLoadedControlMasks, which reads the files of such a load a second time before it
    // believes that hash: the change is still there, and the status is the one verify() gave.
    offer();
    locked = lock_stitching_artifacts_for_stitcher(dir.string());
    hm::pano::ControlMasks changed_masks;
    const bool again = locked.ok() && locked->rendered != nullptr &&
        LoadControlMasks(&*locked, dir.string(), 0, &changed_masks).ok() && changed_masks.is_valid();
    // Byte 16 lies in the map's first compressed strip: the file still has its header and tags.
    const fs::path map = saved_state(dir) / "mapping_0001_y.tif";
    const bool rewritten = unreliable
        ? rewrite_in_place_keeping_mtime(map, 16)
        : (fs::last_write_time(map, fs::last_write_time(map) + std::chrono::seconds(1)), true);
    absl::Status changed = absl::UnknownError("no hand-over");
    bool changed_loaded_again = true;
    const std::string sidecar_before = read_file_bytes(saved_state(dir) / "stitching_generation_id");
    std::string changed_records;
    const std::string changed_notices = capture_stream(STDERR_FILENO, dir / "changed-notices.txt", [&] {
      changed_records = capture_stdout(dir / "changed-records.txt", [&] {
        if (again)
          changed =
              hm::stitching::VerifyLoadedControlMasks(&*locked, dir.string(), 0, &changed_masks, &changed_loaded_again);
      });
    });
    // Trusted metadata: no contents were read, so nothing is read again, the caller still holds
    // what it locked and the sidecar is as it was. Untrusted: the second load found another
    // revision, kept nothing locked and gave no masks. It is a load from the files in every
    // respect, so it gave the changed files a new generation identity, as the next load would.
    const size_t second_loads = count_timing_records(changed_records, "load-source-check");
    const bool kept = again && locked.ok() && locked->artifact_lock != nullptr;
    const bool relabelled = read_file_bytes(saved_state(dir) / "stitching_generation_id") != sidecar_before;
    const bool outcome = unreliable
        ? absl::IsFailedPrecondition(changed) && second_loads == 1 && !kept && !changed_masks.is_valid() && relabelled
        : absl::IsAborted(changed) && second_loads == 0 && kept && changed_masks.is_valid() && !relabelled;
    locked = absl::UnknownError("released");
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    if (!again || !rewritten || !outcome || changed_loaded_again ||
        changed_notices.find("first reading") != std::string::npos) {
      std::cerr << "a published map changed after the hand-over must fail the load's verification: unreliable="
                << unreliable << " handed_over=" << again << " status=" << changed << " second loads=" << second_loads
                << " still locked=" << kept << " masks=" << changed_masks.is_valid()
                << " loaded_again=" << changed_loaded_again << " sidecar rewritten=" << relabelled << "\n"
                << changed_notices << std::endl;
      return false;
    }
  }

  // A file whose binding moved before the load: the sidecar no longer describes what is there.
  // The stitcher's load is the only taker, so the images it does not take are released: they
  // are as large as the control masks, and the next render may be hours away.
  if (!publish())
    return false;
  offer();
  bool was_offered = offered();
  const fs::path seam = saved_state(dir) / "seam_file.png";
  fs::last_write_time(seam, fs::last_write_time(seam) + std::chrono::seconds(1));
  Loaded loaded = load();
  if (!was_offered || !loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() || offered())
    return fail("a load must read the files once a published file's binding has moved, and release the images", loaded);

  // A sidecar that names another generation of the same bytes, as a rollback or another
  // publisher leaves it.
  if (!publish())
    return false;
  offer();
  std::string sidecar = read_file_bytes(saved_state(dir) / "stitching_generation_id");
  const size_t digit = sidecar.find("sha256=");
  if (digit == std::string::npos)
    return false;
  sidecar[digit + 7] = sidecar[digit + 7] == '0' ? '1' : '0';
  if (!write_text_file(saved_state(dir) / "stitching_generation_id", sidecar))
    return false;
  was_offered = offered();
  loaded = load();
  if (!was_offered || !loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() ||
      loaded.generation == identity->generation_id || offered())
    return fail("a load must read the files when the sidecar names another generation, and release the images", loaded);

  // A second publication before the load: the files are another generation's, and so is the load.
  if (!publish())
    return false;
  offer();
  const fs::path other = tmpdir / "stitcher_handoff_other";
  fs::remove_all(other);
  const absl::Status promoted = write_compact_stitching_artifacts(other) ? HuginProject::PromoteArtifacts(other, dir)
                                                                         : absl::UnknownError("no second fixture");
  if (!promoted.ok()) {
    std::cerr << "a second generation must be published over the rendered one: " << promoted << std::endl;
    return false;
  }
  was_offered = offered();
  loaded = load();
  if (!was_offered || !loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() ||
      loaded.generation == identity->generation_id || offered())
    return fail(
        "a load after a second publication must read the new generation's files, and release the images", loaded);

  // Images of another canvas under the published identity are not taken, and the files' seam is
  // then decoded as it is for any load from files.
  if (!publish())
    return false;
  PanoramaRendered wrong = rendered;
  wrong.maps.canvas.width += 1;
  HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, wrong);
  const uint64_t decodes = HuginProject::SeamDecodesForTesting();
  loaded = load();
  if (!loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok() ||
      HuginProject::SeamDecodesForTesting() == decodes)
    return fail("images that are not the published canvas's must be dropped and the files validated", loaded);

  // HM_STITCH_HANDOFF=0 keeps nothing: every load reads the files.
  if (!publish())
    return false;
  ::setenv("HM_STITCH_HANDOFF", "0", 1);
  offer();
  const bool kept = HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint);
  loaded = load();
  ::unsetenv("HM_STITCH_HANDOFF");
  if (kept || !loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok())
    return fail("HM_STITCH_HANDOFF=0 must make the stitcher's load read the files", loaded);
  // 1 is the default spelled out. Configure and Reframe refuse any other value where they
  // begin; an offer made under one keeps nothing, so that the load reads the files.
  ::setenv("HM_STITCH_HANDOFF", "1", 1);
  offer();
  const bool kept_at_one = offered();
  ::setenv("HM_STITCH_HANDOFF", "off", 1);
  offer();
  const bool kept_at_other = offered();
  ::unsetenv("HM_STITCH_HANDOFF");
  HuginProject::WithdrawRenderedImages();
  if (!kept_at_one || kept_at_other) {
    std::cerr << "HM_STITCH_HANDOFF must keep an offer at 1 and none at a value it does not know: kept at 1="
              << kept_at_one << " kept at another value=" << kept_at_other << std::endl;
    return false;
  }

  // HM_STITCH_VERIFY_HANDOFF=1 holds the images to the published files as the masks are filled.
  if (!publish())
    return false;
  ::setenv("HM_STITCH_VERIFY_HANDOFF", "1", 1);
  offer();
  loaded = load();
  bool cross_checked = loaded.ok && loaded.handed_over && loaded.masks && loaded.verified.ok();
  PanoramaRendered altered = rendered;
  altered.labels = rendered.labels.clone();
  altered.labels(cv::Rect(100, 40, 4, 4)).setTo(rendered.labels.at<uint8_t>(40, 100) == 0 ? 255 : 0);
  HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, altered);
  auto locked = lock_stitching_artifacts_for_stitcher(dir.string());
  hm::pano::ControlMasks masks;
  cross_checked = cross_checked && locked.ok() && locked->rendered != nullptr &&
      absl::IsDataLoss(LoadControlMasks(&*locked, dir.string(), 0, &masks));
  locked = absl::UnknownError("released");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  if (!cross_checked)
    return fail("HM_STITCH_VERIFY_HANDOFF=1 must pass faithful images and fail ones the files do not hold", loaded);
  // A load from the files never reads that switch: a value it refuses for handed-over images
  // does not concern it.
  ::setenv("HM_STITCH_VERIFY_HANDOFF", "true", 1);
  loaded = load();
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  if (!loaded.ok || loaded.handed_over || !loaded.masks || !loaded.verified.ok())
    return fail("a load from the files must not read the cross-check switch", loaded);
  // Files hm-cupano's loader does not take, here under an output cap narrower than their canvas,
  // are reported as not found, which a stage answers as a failed load.
  locked = lock_stitching_artifacts_for_stitcher(dir.string());
  const absl::Status capped = locked.ok() && locked->load_snapshot && locked->rendered == nullptr
      ? LoadControlMasks(&*locked, dir.string(), kCompactCanvasWidth - 1, &masks)
      : absl::UnknownError("no load from the files");
  locked = absl::UnknownError("released");
  if (!absl::IsNotFound(capped)) {
    std::cerr << "files that cannot be loaded must be reported as not found: " << capped << std::endl;
    return false;
  }
  return true;
}

// A load that was handed the renderer's images reads the published files once, in the hash of
// its verification, where a load from the files reads them a second time before it believes a
// hash that does not match. One wrong block in that one reading must not end a calibration the
// level below finished: the stage loads once more, from the files, and says so.
bool expect_handed_over_load_reads_the_files_after_a_wrong_hash(const fs::path& tmpdir) {
  using hm::stitching::HuginProject;
  using hm::stitching::LoadControlMasks;
  using hm::stitching::lock_stitching_artifacts_for_stitcher;
  using hm::stitching::VerifyLoadedControlMasks;
  const fs::path dir = tmpdir / "stitcher_handoff_misread";
  fs::remove_all(dir);
  ::unsetenv("HM_STITCH_HANDOFF");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  hm::stitching::PanoramaRendered rendered;
  if (!write_compact_stitching_artifacts(dir, &rendered))
    return false;
  const auto identity = published_identity(dir);
  if (!identity)
    return false;
  const fs::path sidecar = saved_state(dir) / "stitching_generation_id";
  const std::string sidecar_bytes = read_file_bytes(sidecar);
  const auto count = [](const std::string& text, const std::string& part) {
    size_t found = 0;
    for (size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
      ++found;
    return found;
  };
  // One verification through the stages' function, with what it printed.
  struct Verified {
    absl::Status status = absl::UnknownError("not run");
    bool loaded_again{false};
    std::string records;
    std::string notices;
    uint64_t passes{0};
  };
  const auto verify = [&](hm::stitching::LockedStitchingArtifacts* locked, hm::pano::ControlMasks* masks) {
    Verified result;
    const uint64_t before = hm::stitching::stitch_artifact_fingerprint_passes_for_testing();
    result.notices = capture_stream(STDERR_FILENO, dir / "notices.txt", [&] {
      result.records = capture_stdout(dir / "records.txt", [&] {
        result.status = VerifyLoadedControlMasks(locked, dir.string(), 0, masks, &result.loaded_again);
      });
    });
    result.passes = hm::stitching::stitch_artifact_fingerprint_passes_for_testing() - before;
    return result;
  };

  // 1. The hand-over's hash comes out wrong once. The second load makes a copy of the files,
  // finds the contents the sidecar records, and is the load the stage goes on with.
  ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
  HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, rendered);
  auto locked = lock_stitching_artifacts_for_stitcher(dir.string());
  hm::pano::ControlMasks masks;
  const bool handed_over = locked.ok() && locked->rendered != nullptr && locked->load_snapshot &&
      locked->load_snapshot->directory().empty() && LoadControlMasks(&*locked, dir.string(), 0, &masks).ok() &&
      control_masks_match(masks, rendered);
  const std::string revision = handed_over ? locked->artifact_revision : std::string();
  Verified healed;
  if (handed_over) {
    ::setenv("HM_TEST_STITCH_MISREAD_HANDOFF_VERIFY", "1", 1);
    healed = verify(&*locked, &masks);
    ::unsetenv("HM_TEST_STITCH_MISREAD_HANDOFF_VERIFY");
  }
  const bool from_files = handed_over && locked->artifact_lock && locked->load_snapshot &&
      !locked->load_snapshot->directory().empty() && locked->rendered == nullptr &&
      locked->generation_id == identity->generation_id && locked->artifact_revision == revision &&
      control_masks_match(locked->load_snapshot->directory(), rendered) && control_masks_match(masks, rendered);
  const bool sidecar_untouched = read_file_bytes(sidecar) == sidecar_bytes;
  // The hash that came out wrong, the one of the second load's copy, and the second load's own
  // verification: nothing is read a third time.
  const bool read_twice = healed.passes == 3 && count_timing_records(healed.records, "load-source-check") == 1 &&
      count_timing_records(healed.records, "load-snapshot") == 1 &&
      count_timing_records(healed.records, "load-snapshot-check") == 1 &&
      count_timing_records(healed.records, "load-identity") == 1 &&
      healed.records.find(" detail=copy on local scratch\n") != std::string::npos;
  // One notice, which names no status code: the failure synthesis would take one for a cause.
  const bool noticed = count(healed.notices, "This host's first reading of them was wrong.") == 1 &&
      healed.notices.find("a second load, from the files") != std::string::npos &&
      healed.notices.find("FAILED_PRECONDITION") == std::string::npos;
  locked = absl::UnknownError("released");
  if (!handed_over || !healed.status.ok() || !healed.loaded_again || !from_files || !sidecar_untouched || !read_twice ||
      !noticed) {
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    std::cerr << "a hand-over whose published files hash wrong once must be loaded once more, from the files: "
                 "handed_over="
              << handed_over << " status=" << healed.status << " loaded_again=" << healed.loaded_again
              << " from_files=" << from_files << " sidecar_untouched=" << sidecar_untouched
              << " hash_passes=" << healed.passes << " read_twice=" << read_twice << " noticed=" << noticed << "\n"
              << healed.records << healed.notices << std::endl;
    return false;
  }

  // 2. A load from the files has had its second reading: a hash that does not match after it
  // is returned as it is, and nothing is locked or read again.
  locked = lock_stitching_artifacts_for_stitcher(dir.string());
  const bool file_load = locked.ok() && locked->artifact_lock && locked->rendered == nullptr && locked->load_snapshot &&
      !locked->load_snapshot->directory().empty() && LoadControlMasks(&*locked, dir.string(), 0, &masks).ok();
  // Byte 16 lies in the map's first compressed strip: the file still has its header and tags.
  const bool rewritten = file_load && rewrite_in_place_keeping_mtime(saved_state(dir) / "mapping_0001_y.tif", 16);
  Verified changed;
  if (rewritten)
    changed = verify(&*locked, &masks);
  const bool returned_at_once = rewritten && absl::IsFailedPrecondition(changed.status) && !changed.loaded_again &&
      changed.passes == 1 && count_timing_records(changed.records, "load-source-check") == 0 &&
      locked->artifact_lock != nullptr && masks.is_valid() && changed.notices.empty();
  locked = absl::UnknownError("released");
  ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
  if (!returned_at_once) {
    std::cerr << "a load from the files whose verification fails must not be loaded again: loaded=" << file_load
              << " rewritten=" << rewritten << " status=" << changed.status << " loaded_again=" << changed.loaded_again
              << " hash_passes=" << changed.passes << "\n"
              << changed.records << changed.notices << std::endl;
    return false;
  }
  return true;
}

// The lock reads the sidecar twice for a hand-over: before the checks on the published files,
// to see whether the generation is the offered render's, and again after them, and only then
// does it take the images. A sidecar that came to name another generation while the files were
// being checked means a load from the files, with the offer released. The sidecar is not one of
// the bound artifacts, so the comparison of the bindings around those checks does not see it.
bool expect_stitcher_load_reads_the_sidecar_again_before_it_takes_images(const fs::path& tmpdir) {
  using hm::stitching::HuginProject;
  using hm::stitching::LoadControlMasks;
  using hm::stitching::lock_stitching_artifacts_for_stitcher;
  const fs::path dir = tmpdir / "stitcher_handoff_sidecar_reread";
  ::unsetenv("HM_STITCH_HANDOFF");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  for (const bool unreliable : {false, true}) {
    fs::remove_all(dir);
    hm::stitching::PanoramaRendered rendered;
    if (!write_compact_stitching_artifacts(dir, &rendered))
      return false;
    const auto identity = published_identity(dir);
    if (!identity)
      return false;
    const fs::path sidecar = saved_state(dir) / "stitching_generation_id";
    // The same bytes under another logical id, as a rollback or another publisher leaves them.
    std::string renamed = read_file_bytes(sidecar);
    const size_t digit = renamed.find("sha256=");
    if (digit == std::string::npos)
      return false;
    renamed[digit + 7] = renamed[digit + 7] == '0' ? '1' : '0';

    HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, rendered);
    const bool offered = HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint);
    absl::StatusOr<hm::stitching::LockedStitchingArtifacts> locked = absl::UnknownError("not started");
    const fs::path marker = dir / ".post-validation-ready";
    const fs::path release = dir / ".post-validation-release";
    if (unreliable)
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    ::setenv("HM_TEST_STITCH_POST_VALIDATION_DELAY_MS", "3000", 1);
    ::setenv("HM_TEST_STITCH_POST_VALIDATION_MARKER", marker.c_str(), 1);
    ::setenv("HM_TEST_STITCH_POST_VALIDATION_RELEASE", release.c_str(), 1);
    std::thread loader([&] { locked = lock_stitching_artifacts_for_stitcher(dir.string()); });
    // The first reading and the checks on the published files are done: the offer still stands.
    const bool paused = wait_for_test_marker(marker);
    const bool still_offered = HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint);
    const bool rewritten = paused && write_text_file(sidecar, renamed);
    std::ofstream(release) << "continue\n";
    loader.join();
    ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_RELEASE");
    ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_MARKER");
    ::unsetenv("HM_TEST_STITCH_POST_VALIDATION_DELAY_MS");

    const bool from_files = locked.ok() && locked->artifact_lock && locked->load_snapshot &&
        !locked->load_snapshot->directory().empty() && locked->rendered == nullptr &&
        locked->generation_id != identity->generation_id;
    const bool released = !HuginProject::HasRenderedImages(identity->generation_id, identity->fingerprint);
    hm::pano::ControlMasks masks;
    const bool loaded = from_files && LoadControlMasks(&*locked, dir.string(), 0, &masks).ok() &&
        control_masks_match(masks, rendered) && locked->load_snapshot->verify().ok();
    const bool handed_over = locked.ok() && locked->rendered != nullptr;
    locked = absl::UnknownError("released");
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    HuginProject::WithdrawRenderedImages();
    if (!offered || !paused || !still_offered || !rewritten || !from_files || !released || !loaded) {
      std::cerr << "a sidecar that names another generation by the second reading must mean a load from the "
                   "files: unreliable="
                << unreliable << " offered=" << offered << " paused=" << paused << " still_offered=" << still_offered
                << " rewritten=" << rewritten << " handed_over=" << handed_over << " from_files=" << from_files
                << " released=" << released << " loaded=" << loaded << " status=" << locked.status() << std::endl;
      return false;
    }
  }
  return true;
}

// Images the masks cannot be filled from do not end the load either: a copy that could not be
// allocated, or images that are not what a render leaves. The generation is loaded once more,
// from its files, as the same generation would have been without a hand-over.
bool expect_handed_over_load_reads_the_files_when_the_images_cannot_fill(const fs::path& tmpdir) {
  using hm::stitching::HuginProject;
  using hm::stitching::LoadControlMasks;
  using hm::stitching::lock_stitching_artifacts_for_stitcher;
  const fs::path dir = tmpdir / "stitcher_handoff_unusable";
  ::unsetenv("HM_STITCH_HANDOFF");
  ::unsetenv("HM_STITCH_VERIFY_HANDOFF");
  for (const bool unreliable : {false, true}) {
    fs::remove_all(dir);
    hm::stitching::PanoramaRendered rendered;
    if (!write_compact_stitching_artifacts(dir, &rendered))
      return false;
    const auto identity = published_identity(dir);
    if (!identity)
      return false;
    // Labels with a third value: FillControlMasks refuses them, and the lock, which compares
    // the identity and the canvas, hands them over.
    hm::stitching::PanoramaRendered unusable = rendered;
    unusable.labels = rendered.labels.clone();
    unusable.labels.at<uint8_t>(40, 100) = 128;
    if (unreliable)
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
    HuginProject::OfferRenderedImages(identity->generation_id, identity->fingerprint, unusable);
    auto locked = lock_stitching_artifacts_for_stitcher(dir.string());
    const bool handed_over = locked.ok() && locked->rendered != nullptr && locked->load_snapshot &&
        locked->load_snapshot->directory().empty();
    const std::string revision = handed_over ? locked->artifact_revision : std::string();
    hm::pano::ControlMasks masks;
    absl::Status status = absl::UnknownError("no hand-over");
    bool cross_checked = true, loaded_again = false;
    std::string records;
    const std::string notices = capture_stream(STDERR_FILENO, dir / "notices.txt", [&] {
      records = capture_stdout(dir / "records.txt", [&] {
        if (handed_over)
          status = LoadControlMasks(&*locked, dir.string(), 0, &masks, &cross_checked, &loaded_again);
      });
    });
    const bool from_files = status.ok() && loaded_again && !cross_checked && locked->artifact_lock &&
        locked->load_snapshot && !locked->load_snapshot->directory().empty() && locked->rendered == nullptr &&
        locked->generation_id == identity->generation_id && locked->artifact_revision == revision &&
        control_masks_match(masks, rendered) && count_timing_records(records, "load-source-check") == 1;
    const size_t said = notices.find("could not fill the control masks");
    const bool noticed = said != std::string::npos &&
        notices.find("could not fill the control masks", said + 1) == std::string::npos &&
        notices.find("NOT_FOUND") == std::string::npos;
    // The second load is verified as any load from the files is, and is not loaded again.
    bool verified_again = true;
    const absl::Status verified = from_files
        ? hm::stitching::VerifyLoadedControlMasks(&*locked, dir.string(), 0, &masks, &verified_again)
        : absl::UnknownError("not loaded");
    locked = absl::UnknownError("released");
    ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
    if (!handed_over || !from_files || !noticed || !verified.ok() || verified_again) {
      std::cerr << "a hand-over whose images cannot fill the masks must be loaded once more, from the files: "
                   "unreliable="
                << unreliable << " handed_over=" << handed_over << " status=" << status
                << " loaded_again=" << loaded_again << " from_files=" << from_files << " noticed=" << noticed
                << " verified=" << verified << "\n"
                << records << notices << std::endl;
      return false;
    }
  }
  return true;
}

// Writes `source` to `destination` the way a producer does: all bytes, a
// flush, and the source's modification time, which the dependency check reads.
bool write_probe_artifact(const fs::path& source, const fs::path& destination) {
  const int input = ::open(source.c_str(), O_RDONLY | O_CLOEXEC);
  const int output = ::open(destination.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
  struct stat metadata{};
  bool ok = input >= 0 && output >= 0 && ::fstat(input, &metadata) == 0;
  std::vector<char> buffer(1024 * 1024);
  while (ok) {
    const ssize_t count = ::read(input, buffer.data(), buffer.size());
    if (count == 0)
      break;
    ok = count > 0 && ::write(output, buffer.data(), static_cast<size_t>(count)) == count;
  }
  const timespec times[2] = {metadata.st_atim, metadata.st_mtim};
  ok = ok && ::fsync(output) == 0 && ::futimens(output, times) == 0 && ::fsync(output) == 0;
  if (input >= 0)
    ::close(input);
  if (output >= 0)
    ok = ::close(output) == 0 && ok;
  return ok;
}

// Off by default. With HSTREAM_TEST_LOAD_PROBE_DIR, a directory to work in,
// and HSTREAM_TEST_LOAD_PROBE_GENERATION, the `_hockeymon` directory of a
// calibrated game, this test becomes a probe: it publishes a copy of that
// generation into a private game under the directory and loads it at once, as
// the stitcher does, then publishes it again over the first and loads again.
// It passes when both loads succeed without a reflink request, which is what
// can block for seconds on files this young. Each load prints its parts as
// HSTREAM_TIMING records and one HSTREAM_LOAD_PROBE line with the totals.
bool run_load_probe(const fs::path& probe_directory, const fs::path& generation) {
  using Clock = std::chrono::steady_clock;
  const auto milliseconds = [](Clock::duration duration) {
    return std::chrono::duration_cast<std::chrono::microseconds>(duration).count() / 1000.0;
  };
  std::vector<std::string> names;
  uint64_t bytes = 0;
  for (const char* name :
       {"left.png",
        "right.png",
        "hm_project.pto",
        "autooptimiser_out.pto",
        "mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif",
        "seam_file.png",
        hm::stitching::kStitchCanvasProvenanceArtifact,
        hm::stitching::kStitchGenerationArtifact,
        hm::stitching::kPanoramaCropMaskArtifact,
        "config.yaml"}) {
    std::error_code error;
    if (fs::is_regular_file(generation / name, error)) {
      names.emplace_back(name);
      bytes += fs::file_size(generation / name);
    }
  }
  std::error_code error;
  fs::create_directories(probe_directory, error);
  // The probe directory is where the game's filesystem can be asked for
  // scratch: one whose metadata is not trusted must never be taken.
  if (hm::stitching::stitch_filesystem_class_has_unreliable_metadata(probe_directory)) {
    const bool refused = hm::stitching::LoadSnapshotScratch::Create(1, {probe_directory}) == nullptr;
    std::cout << "HSTREAM_LOAD_PROBE scratch_candidate=" << probe_directory << " refused=" << refused << std::endl;
    if (!refused) {
      std::cerr << "load probe: a filesystem with untrusted metadata was accepted as snapshot scratch" << std::endl;
      return false;
    }
  }
  std::string pattern = (probe_directory / "load-probe-XXXXXX").string();
  if (names.size() < 11 || ::mkdtemp(pattern.data()) == nullptr) {
    std::cerr << "load probe needs a published generation in " << generation << " and a writable " << probe_directory
              << std::endl;
    return false;
  }
  const fs::path game(pattern);
  const fs::path state = saved_state(game);
  bool ok = true;
  for (const char* phase : {"published", "republished"}) {
    // Stage every file, then rename them into place, as publication does.
    const auto write_started = Clock::now();
    for (const std::string& name : names)
      ok = ok && write_probe_artifact(generation / name, state / (".staged-" + name));
    for (const std::string& name : names) {
      fs::rename(state / (".staged-" + name), state / name, error);
      ok = ok && !error;
    }
    const auto written = Clock::now();
    if (!ok) {
      std::cerr << "load probe could not write its artifacts under " << state << std::endl;
      break;
    }
    const uint64_t reflinks_before = hm::stitching::snapshot_reflink_requests_for_testing();
    auto load = hm::stitching::lock_stitching_artifacts_for_load(game.string());
    const auto locked = Clock::now();
    const bool usable = load.ok() && load->artifact_lock && load->load_snapshot;
    hm::pano::ControlMasks masks;
    const bool masks_loaded = usable && masks.load(load->load_snapshot->directory().string(), 0);
    const auto loaded = Clock::now();
    const absl::Status verified = usable ? load->load_snapshot->verify() : load.status();
    const auto finished = Clock::now();
    const uint64_t reflinks = hm::stitching::snapshot_reflink_requests_for_testing() - reflinks_before;
    const fs::path snapshot = usable ? load->load_snapshot->directory() : fs::path();
    const char* place = !usable                      ? "none"
        : fs::is_symlink(snapshot / "seam_file.png") ? "pinned"
        : snapshot.parent_path() == state            ? "game"
                                                     : "scratch";
    std::cout << "HSTREAM_LOAD_PROBE phase=" << phase << " bytes=" << bytes << std::fixed << std::setprecision(1)
              << " write_ms=" << milliseconds(written - write_started) << " lock_ms=" << milliseconds(locked - written)
              << " masks_ms=" << milliseconds(loaded - locked) << " verify_ms=" << milliseconds(finished - loaded)
              << " load_ms=" << milliseconds(finished - written) << " reflinks=" << reflinks << " snapshot=" << place
              << std::endl;
    if (!usable || !masks_loaded || !verified.ok() || reflinks != 0) {
      std::cerr << "load probe failed in phase " << phase << ": usable=" << usable << " masks=" << masks_loaded
                << " verify=" << verified << " reflinks=" << reflinks << " status=" << load.status() << std::endl;
      ok = false;
      break;
    }
  }
  fs::remove_all(game, error);
  return ok;
}

void finish(const fs::path& tmpdir, int code) {
  fs::remove_all(tmpdir);
  fs::remove_all(g_scratch_candidate);
  _exit(code);
}

} // namespace

int main() {
  // The probe measures the host as it is, before any test override is set.
  if (const char* probe_directory = std::getenv("HSTREAM_TEST_LOAD_PROBE_DIR")) {
    const char* generation = std::getenv("HSTREAM_TEST_LOAD_PROBE_GENERATION");
    return generation != nullptr && run_load_probe(probe_directory, generation) ? 0 : 60;
  }
  if (!expect_additive_calibration_matches()) {
    return 54;
  }
  if (!expect_candidate_retry_policy_preserves_late_failure()) {
    return 47;
  }
  ::setenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN", "1", 1);
  const fs::path tmpdir =
      fs::temp_directory_path() / ("configure_stitching_canvas_cap_test_" + std::to_string(::getpid()));
  fs::remove_all(tmpdir);
  fs::create_directories(tmpdir);
  // Stable load snapshots need local disk. Bazel's test directory is that on
  // an ordinary host; TMPDIR and /var/tmp, the library's own later candidates,
  // come next. With none of them the scratch cases below fail and say so.
  for (const char* base :
       std::initializer_list<const char*>{std::getenv("TEST_TMPDIR"), std::getenv("TMPDIR"), "/var/tmp"}) {
    if (base == nullptr || *base == '\0')
      continue;
    g_scratch_candidate = fs::path(base) / ("configure_stitching_scratch_" + std::to_string(::getpid()));
    std::error_code error;
    fs::remove_all(g_scratch_candidate, error);
    fs::create_directories(g_scratch_candidate, error);
    if (!error && hm::stitching::LoadSnapshotScratch::Create(1, {g_scratch_candidate}))
      break;
    fs::remove_all(g_scratch_candidate, error);
  }
  ::setenv("HSTREAM_RUNTIME_CACHE_DIR", g_scratch_candidate.c_str(), 1);
  ::unsetenv("HSTREAM_JOB_MANAGED_RUNTIME");
  if (std::getenv("HSTREAM_TEST_SNAPSHOT_COLORS_ONLY"))
    finish(tmpdir, expect_snapshot_color_channels(tmpdir) ? 0 : 57);
  // These synthetic provenance fixtures deliberately describe this camera
  // geometry. Keep their defaults explicit when the shipped presets change.
  const auto baseline = hm::baseline_config::load();
  if (!baseline.ok())
    finish(tmpdir, 53);
  YAML::Node fixture_baseline = YAML::Clone(baseline->values);
  fixture_baseline["stitching"]["camera_config"] = "gopro-mission-1";
  fixture_baseline["stitching"]["camera_configs"]["gopro-mission-1"]["horizontal_fov"] = 127.2;
  fixture_baseline["stitching"]["camera_configs"]["gopro-mission-1"]["vertical_fov"] = 95.0;
  fixture_baseline["stitching"]["camera_configs"]["gopro-mission-1"]["input_lens"] =
      hm::stitching::WriteStitchInputLens({});
  const fs::path fixture_config_root = tmpdir / "baseline";
  fs::create_directory(fixture_config_root);
  if (!write_text_file(fixture_config_root / "baseline.yaml", YAML::Dump(fixture_baseline)))
    finish(tmpdir, 53);
  ::setenv("HM_CONFIG_ROOT", fixture_config_root.c_str(), 1);
  if (!expect_manual_match_provenance(tmpdir)) {
    finish(tmpdir, 55);
  }
  if (!expect_manual_solver_uses_exact_union(tmpdir)) {
    finish(tmpdir, 56);
  }
  if (!expect_ordinary_frame_inspection_is_bounded_and_owned(tmpdir)) {
    finish(tmpdir, 52);
  }
  if (!expect_capture_plan_changes_abort_before_extraction(tmpdir)) {
    finish(tmpdir, 51);
  }
  if (!expect_rink_leveling_response_reader_is_bounded(tmpdir)) {
    finish(tmpdir, 48);
  }
  if (!expect_akaze_calibration_loading_contract(tmpdir)) {
    finish(tmpdir, 47);
  }
  if (!write_valid_stitching_artifacts(tmpdir)) {
    finish(tmpdir, 1);
  }

  if (!run_configured_child(tmpdir, "128", /*allow_oversized=*/false, false, "oversized canvas should be rejected")) {
    finish(tmpdir, 2);
  }

  if (!run_configured_child(tmpdir, "160", /*allow_oversized=*/false, true, "canvas at cap should be accepted")) {
    finish(tmpdir, 3);
  }

  if (!run_configured_child(
          tmpdir, "128", /*allow_oversized=*/true, true, "explicit oversized override should be accepted")) {
    finish(tmpdir, 4);
  }

  if (!run_scoreboard_selector_env_child(tmpdir)) {
    finish(tmpdir, 5);
  }

  if (!expect_dependency_invalidation_report(tmpdir)) {
    finish(tmpdir, 7);
  }

  if (!expect_mapping_algorithm_changes_require_regeneration(tmpdir)) {
    finish(tmpdir, 48);
  }

  if (!expect_staged_source_links_keep_camera_provenance(tmpdir)) {
    finish(tmpdir, 71);
  }

  if (!expect_own_source_names_compare_by_name(tmpdir)) {
    finish(tmpdir, 72);
  }

  if (!expect_akaze_profile_changes_require_regeneration(tmpdir)) {
    finish(tmpdir, 50);
  }

  if (!expect_backend_choice_reader_preserves_document()) {
    finish(tmpdir, 49);
  }

  if (!expect_clean_preserves_unrelated_config(tmpdir) || !expect_clean_preserves_selected_inputs(tmpdir)) {
    finish(tmpdir, 8);
  }

  if (!expect_control_point_clean_preserves_upstream_dependencies(tmpdir)) {
    finish(tmpdir, 11);
  }

  if (!expect_clean_waits_for_transaction_locks(tmpdir) || !expect_clean_preserves_live_output(tmpdir) ||
      !expect_clean_requires_a_map(tmpdir) || !expect_clean_creates_no_config(tmpdir) ||
      !expect_clean_removes_its_scope(tmpdir)) {
    finish(tmpdir, 9);
  }

  if (!expect_canvas_size_waits_for_hugin_lock(tmpdir)) {
    finish(tmpdir, 24);
  }

  if (!expect_doubled_canvas_limits(tmpdir) || !expect_wide_control_masks_reload(tmpdir) ||
      !expect_legacy_seam_generation_rejects_oversized_tiff(tmpdir)) {
    finish(tmpdir, 10);
  }

  if (!expect_canvas_constraint_checks_reject_oversized_artifacts(tmpdir)) {
    finish(tmpdir, 41);
  }

  if (!expect_hard_seam_generation_requires_opt_in(tmpdir)) {
    finish(tmpdir, 12);
  }

  if (!expect_cropped_enblend_seam_is_normalized(tmpdir)) {
    finish(tmpdir, 13);
  }

  if (!expect_origin_zero_cropped_enblend_seam_is_scaled_for_cap(tmpdir)) {
    finish(tmpdir, 18);
  }

  if (!expect_effective_size_offset_seam_is_not_scaled_again(tmpdir)) {
    finish(tmpdir, 19);
  }

  if (!expect_runtime_validation_normalizes_cropped_seam(tmpdir)) {
    finish(tmpdir, 25);
  }

  if (!expect_preflight_snapshot_is_reused_only_for_same_generation(tmpdir)) {
    finish(tmpdir, 36);
  }

  if (!expect_canvas_provenance_invalidates_cap_changes(tmpdir)) {
    finish(tmpdir, 26);
  }

  if (!expect_nonbinding_cap_changes_reuse_artifacts(tmpdir)) {
    finish(tmpdir, 28);
  }

  if (!expect_missing_provenance_requires_migration(tmpdir)) {
    finish(tmpdir, 29);
  }

  if (!expect_changed_applied_live_limit_requires_regeneration(tmpdir)) {
    finish(tmpdir, 30);
  }

  if (!expect_live_canvas_limit_policy()) {
    finish(tmpdir, 34);
  }

  if (!expect_superseded_constraints_reuse_artifacts(tmpdir)) {
    finish(tmpdir, 33);
  }

  if (!expect_stale_mapping_dependencies_invalidate_canvas_cache(tmpdir)) {
    finish(tmpdir, 31);
  }

  if (!expect_canvas_regeneration_check_retains_generation_lock(tmpdir)) {
    finish(tmpdir, 32);
  }

  if (!expect_width_cap_marks_native_canvas_for_regeneration(tmpdir)) {
    finish(tmpdir, 27);
  }

  if (!expect_native_over_cap_mappings_are_not_configured(tmpdir)) {
    finish(tmpdir, 20);
  }

  if (!expect_mismatched_capped_seam_is_rejected(tmpdir)) {
    finish(tmpdir, 14);
  }

  if (!expect_mismatched_capped_seam_is_not_configured(tmpdir)) {
    finish(tmpdir, 15);
  }

  if (!expect_stale_capped_seam_is_not_configured_when_uncapped(tmpdir)) {
    finish(tmpdir, 16);
  }

  if (!expect_uniform_seam_is_not_configured(tmpdir)) {
    finish(tmpdir, 17);
  }

  if (!expect_corrupt_idat_is_rejected_without_crashing(tmpdir)) {
    finish(tmpdir, 35);
  }

  if (!expect_missing_placement_tiff_is_not_configured(tmpdir)) {
    finish(tmpdir, 21);
  }

  if (!expect_mismatched_remap_headers_are_not_configured(tmpdir)) {
    finish(tmpdir, 22);
  }

  if (!expect_placement_remap_size_mismatch_is_not_configured(tmpdir)) {
    finish(tmpdir, 23);
  }

  if (!expect_stale_snapshot_publisher_is_rejected(tmpdir)) {
    finish(tmpdir, 34);
  }
  if (!expect_snapshot_color_channels(tmpdir))
    finish(tmpdir, 57);

  if (!expect_validated_load_snapshot_rejects_path_replacement(tmpdir)) {
    finish(tmpdir, 42);
  }

  if (!expect_validation_rejects_pre_generation_replacement(tmpdir)) {
    finish(tmpdir, 43);
  }

  if (!expect_unreliable_validation_uses_pinned_generation(tmpdir)) {
    finish(tmpdir, 44);
  }

  if (!expect_unreliable_load_preserves_player_plan_validation(tmpdir)) {
    finish(tmpdir, 52);
  }

  if (!expect_unreliable_load_refreshes_legacy_identity_revision(tmpdir)) {
    finish(tmpdir, 45);
  }

  if (!expect_validation_copy_offload_outcomes(tmpdir)) {
    finish(tmpdir, 46);
  }

  if (!expect_load_never_reflinks_and_reports_its_parts(tmpdir)) {
    finish(tmpdir, 58);
  }

  if (!expect_stable_snapshot_uses_local_scratch(tmpdir)) {
    finish(tmpdir, 59);
  }

  if (!expect_compact_generation_loads(tmpdir)) {
    finish(tmpdir, 66);
  }

  if (!expect_stitcher_load_takes_rendered_images(tmpdir)) {
    finish(tmpdir, 67);
  }

  if (!expect_handed_over_load_reads_the_files_after_a_wrong_hash(tmpdir)) {
    finish(tmpdir, 68);
  }

  if (!expect_handed_over_load_reads_the_files_when_the_images_cannot_fill(tmpdir)) {
    finish(tmpdir, 69);
  }

  if (!expect_stitcher_load_reads_the_sidecar_again_before_it_takes_images(tmpdir)) {
    finish(tmpdir, 70);
  }

  if (!expect_stable_load_decodes_seam_once_and_links_stills(tmpdir)) {
    finish(tmpdir, 61);
  }

  if (!expect_scratch_load_forgets_an_abandoned_game_snapshot(tmpdir)) {
    finish(tmpdir, 62);
  }

  if (!expect_managed_run_keeps_its_snapshot_in_owned_storage(tmpdir)) {
    finish(tmpdir, 63);
  }

  if (!expect_failed_scratch_copy_falls_back_to_the_game(tmpdir)) {
    finish(tmpdir, 64);
  }

  if (!expect_stable_snapshot_copies_stills_without_symlinks(tmpdir)) {
    finish(tmpdir, 65);
  }

  if (!expect_stable_load_reads_source_sizes_from_pinned_stills(tmpdir)) {
    finish(tmpdir, 66);
  }

  if (!expect_stable_load_reads_again_before_relabelling(tmpdir)) {
    finish(tmpdir, 67);
  }

  if (!expect_cleared_player_plan_invalidates_geometry(tmpdir))
    finish(tmpdir, 47);
  finish(tmpdir, 0);
}
