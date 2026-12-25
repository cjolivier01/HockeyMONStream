#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#ifdef HSTREAM_RINK_MASK_CORE_TEST
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#else
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#endif
#include "hstream/src/libs/stitching/FieldMaskArtifact.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkMaskBrush.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/TransactionState.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <opencv2/imgcodecs.hpp>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <tiffio.h>
#include <unistd.h>
#include <yaml-cpp/yaml.h>

namespace {
std::filesystem::path saved_state(const std::filesystem::path& game) {
  const auto state = game / "_hockeymon";
  std::filesystem::create_directories(state);
  return state;
}
} // namespace

namespace {
bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

bool write_mapping_tiff(const std::filesystem::path& path, uint32_t width, uint32_t height) {
  TIFF* tif = TIFFOpen(path.c_str(), "w");
  if (!tif)
    return false;
  TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tif, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, 32);
  TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP);
  TIFFSetField(tif, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tif, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tif, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tif, TIFFTAG_XPOSITION, 0.0f);
  TIFFSetField(tif, TIFFTAG_YPOSITION, 0.0f);
  std::vector<float> row(width, 0.0f);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y) {
    if (TIFFWriteScanline(tif, row.data(), y, 0) < 0) {
      ok = false;
      break;
    }
  }
  TIFFClose(tif);
  return ok;
}
} // namespace

int main() {
  ::setenv("HM_TEST_FORCE_TRANSACTION_RECOVERY_SCAN", "1", 1);
  bool ok = true;
  {
    // At 4:1 the top-left pixel in a native block is outside a one-pixel preview brush.
    const cv::Size preview(20, 15);
    const cv::Point point(2, 2);
    cv::Mat mask = cv::Mat::zeros(60, 80, CV_8U);
    mask.at<uint8_t>(8, 8) = 255;
    auto sample = [&] { return hm::stitching::SampleIceBrushPreview(mask, preview).at<uint8_t>(point); };
    ok &= expect(sample() == 0, "the brush preview samples the native center, not the corner of its block");
    for (const cv::Size size : {cv::Size(80, 60), cv::Size(24, 18)}) {
      mask = cv::Mat::zeros(size, CV_8U);
      for (const uint8_t value : {255, 0}) {
        hm::stitching::DrawIceBrushSegment(mask, nullptr, preview, point, point, 1, value);
        ok &= expect(sample() == value, "painting and erasing one preview pixel must change its displayed sample");
        hm::stitching::DrawIceBrushSegment(mask, nullptr, preview, {2, 12}, {12, 2}, 1, value);
        const auto scaled = hm::stitching::SampleIceBrushPreview(mask, preview);
        for (int x = 2; x <= 12; ++x)
          ok &= expect(scaled.at<uint8_t>(14 - x, x) == value, "thin diagonal strokes must retain their centerline");
      }
    }
  }
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / ("field-mask-persistence-test-" + std::to_string(::getpid()));
  fs::create_directories(root);
  {
    // Most of this fixture publishes masks without sampled-frame provenance,
    // which is the automatic selection rather than the configured default.
    std::ofstream config(saved_state(root) / "config.yaml");
    config << "unrelated:\n  keep: true\nstitching:\n  rink_mask_frame_time: auto\n";
  }
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(saved_state(root) / name) << "p f2 w32 h24\n";
  ok &= expect(
      write_mapping_tiff(saved_state(root) / "mapping_0000.tif", 32, 24) &&
          write_mapping_tiff(saved_state(root) / "mapping_0001.tif", 32, 24),
      "mapping placement TIFFs must be written with spatial metadata");
  for (const char* name : {
           "mapping_0000_x.tif",
           "mapping_0000_y.tif",
           "mapping_0001_x.tif",
           "mapping_0001_y.tif",
       }) {
    cv::imwrite((saved_state(root) / name).string(), cv::Mat(24, 32, CV_32F, cv::Scalar(0.0f)));
  }
  cv::Mat initial_seam(24, 32, CV_8U, cv::Scalar(0));
  initial_seam.colRange(16, initial_seam.cols).setTo(255);
  cv::imwrite((saved_state(root) / "seam_file.png").string(), initial_seam);
  auto initial_hugin_lock = hm::stitching::HuginProject::RecoverAndLock(root);
  ok &= expect(initial_hugin_lock.ok(), "generation test must lock initial Hugin artifacts");
  std::string initial_hugin_generation_id;
  std::string initial_output_generation;
  if (initial_hugin_lock.ok()) {
    auto initial_hugin_generation = hm::stitching::HuginProject::GenerationId(root, **initial_hugin_lock);
    ok &= expect(initial_hugin_generation.ok(), "generation test must identify initial Hugin artifacts");
    if (initial_hugin_generation.ok()) {
      initial_hugin_generation_id = *initial_hugin_generation;
      auto generation = hm::stitching::stitched_output_generation_id(*initial_hugin_generation, 0.0);
      ok &= expect(generation.ok(), "generation test must identify initial stitched output");
      if (generation.ok())
        initial_output_generation = *generation;
    }
    initial_hugin_lock->reset();
  }
  ok &= expect(
      !initial_output_generation.empty() &&
          hm::stitching::validate_stitched_output_generation(root.string(), initial_output_generation).ok(),
      "stitching-only completion must accept the current Hugin generation without a rink mask");
  std::string live_rotation_generation;
  {
    auto hugin_lock = hm::stitching::HuginProject::RecoverAndLock(root);
    ok &= expect(hugin_lock.ok(), "runtime-rotation completion test must lock Hugin artifacts");
    if (hugin_lock.ok()) {
      auto hugin_generation = hm::stitching::HuginProject::GenerationId(root, **hugin_lock);
      ok &= expect(hugin_generation.ok(), "runtime-rotation completion test must identify Hugin artifacts");
      if (hugin_generation.ok()) {
        auto generation = hm::stitching::stitched_output_generation_id(*hugin_generation, 1.0);
        ok &= expect(generation.ok(), "runtime-rotation completion test must identify stitched output");
        if (generation.ok())
          live_rotation_generation = *generation;
      }
    }
  }
  ok &= expect(
      !live_rotation_generation.empty() &&
          hm::stitching::validate_stitched_output_generation(root.string(), live_rotation_generation).ok(),
      "stitching-only completion must accept the live runtime rotation even before Save Preset");
  auto stale_hugin_generation = hm::stitching::stitched_output_generation_id("stale-hugin", 0.0);
  ok &= expect(
      stale_hugin_generation.ok() &&
          absl::IsAborted(hm::stitching::validate_stitched_output_generation(root.string(), *stale_hugin_generation)),
      "stitching-only completion must reject a result from stale Hugin artifacts");
  {
    YAML::Node owned = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    owned["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    owned["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "current-owner";
    std::ofstream(saved_state(root) / "config.yaml") << owned << '\n';
  }
  ok &= expect(
      hm::stitching::validate_stitched_output_generation(root.string(), initial_output_generation, "current-owner")
              .ok() &&
          absl::IsAborted(
              hm::stitching::validate_stitched_output_generation(
                  root.string(), initial_output_generation, "superseded-owner")),
      "stitching-only completion must reject a superseded persisted calibration owner");
#ifdef HSTREAM_RINK_MASK_CORE_TEST
  const hm::stitching::CalibrationImageReader unused_surface = []() -> absl::StatusOr<cv::Mat> {
    return absl::InternalError("Rejected mask work attempted to read pixels");
  };
#else
  NvBufSurfaceParams surface_params{};
  hm::surface::Surface unused_surface(&surface_params);
#endif
  const auto cancelled_rink =
      hm::stitching::create_field_mask(root.string(), unused_surface, {}, {}, [] { return true; });
  ok &= expect(
      absl::IsCancelled(cancelled_rink),
      "an already-cancelled rink-mask generation must stop before GPU readback or inference");
  cv::Mat first(24, 32, CV_8U, cv::Scalar(0));
  cv::Mat second(24, 32, CV_8U, cv::Scalar(0));
  first(cv::Rect(2, 3, 10, 8)).setTo(255);
  second(cv::Rect(20, 10, 8, 10)).setTo(255);
  hm::stitching::RinkProfile profile;
  profile.masks = {first, second};
  profile.centroid = {15.25, 11.5};
  profile.combined_bbox = {2.0, 3.0, 26.0, 17.0};
  auto status = hm::stitching::save_rink_profile(root.string(), profile);
  if (!status.ok())
    std::cerr << "FAIL: initial rink profile publication: " << status << '\n';
  ok &= expect(status.ok(), "valid rink profile must persist");
  if (status.ok()) {
    ok &= expect(
        !cv::imread((saved_state(root) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE).empty(),
        "first mask must load");
    ok &= expect(
        !cv::imread((saved_state(root) / "rink_mask_1.png").string(), cv::IMREAD_GRAYSCALE).empty(),
        "second mask must load");
    const YAML::Node original_mask_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    for (const YAML::Node& invalid_frame : {YAML::Load("bad-metadata"), YAML::Load("{selection: '00:00:05'}")}) {
      YAML::Node changed = YAML::Clone(original_mask_config);
      changed["stitching"]["rink_mask_frame_time"] = "00:00:05";
      changed["rink"]["mask_frame"] = invalid_frame;
      std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(changed) << '\n';
      ok &= expect(
          !hm::stitching::is_field_mask_configured(root.string()),
          "Malformed or incomplete timed provenance must require a new mask without throwing");
    }
    YAML::Node legacy = YAML::Clone(original_mask_config);
    legacy["rink"].remove("mask_frame");
    std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(legacy) << '\n';
    ok &= expect(hm::stitching::is_field_mask_configured(root.string()), "Legacy automatic masks must remain reusable");
    {
      // A historical automatic mask can be selected without a frame record. Replace it after preflight
      // and require both loads to reject the new pixels: playback's, and the authorized one no product calls.
      hm::stitching::FieldMaskSelection selected{"auto", {}};
      ok &= expect(
          hm::stitching::is_field_mask_configured_for_validated_generation(
              root.string(), initial_output_generation, initial_hugin_generation_id, "current-owner", &selected) &&
              !selected.fingerprint.empty() &&
              hm::stitching::validate_selected_field_mask(
                  root.string(),
                  initial_output_generation,
                  initial_hugin_generation_id,
                  "current-owner",
                  selected.fingerprint)
                  .ok(),
          "Program must pin and validate a legacy automatic mask");
      const auto path = saved_state(root) / "rink_mask_0.png";
      const auto backup = saved_state(root) / "saved-mask.png";
      fs::rename(path, backup);
      cv::imwrite(path.string(), second);
      ok &= expect(
          absl::IsAborted(
              hm::stitching::load_authorized_field_mask_for_loaded_generation(
                  root.string(),
                  initial_output_generation,
                  initial_hugin_generation_id,
                  "current-owner",
                  {},
                  selected.fingerprint)
                  .status()) &&
              absl::IsAborted(
                  hm::stitching::load_field_mask_for_loaded_generation(
                      root.string(),
                      initial_output_generation,
                      initial_hugin_generation_id,
                      "current-owner",
                      selected.fingerprint)
                      .status()),
          "Both loads of a pinned mask must reject replacement pixels after startup");
      fs::rename(backup, path);
    }
    legacy["stitching"]["rink_mask_frame_time"] = "00:00:05";
    std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(legacy) << '\n';
    ok &=
        expect(!hm::stitching::is_field_mask_configured(root.string()), "A changed time must invalidate a saved mask");
    // A game that never chose a frame now inherits the configured default, so
    // its automatic mask needs regenerating with sampled-frame provenance.
    legacy["stitching"].remove("rink_mask_frame_time");
    std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(legacy) << '\n';
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "The configured default must invalidate a mask saved without a selection");
    std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(original_mask_config) << '\n';
    struct stat config_metadata{};
    ok &= expect(
        ::stat((saved_state(root) / "config.yaml").c_str(), &config_metadata) == 0 &&
            (config_metadata.st_mode & 0777) == 0600,
        "rink profile publication must keep the private config owner-only");
    const YAML::Node config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(config["unrelated"]["keep"].as<bool>(), "unrelated config must survive");
    ok &= expect(config["rink"]["ice_contours_mask_count"].as<int>() == 2, "mask count must match files");
    ok &= expect(
        config["rink"]["stitched_output_generation"].as<std::string>() == initial_output_generation,
        "rink profile must persist the exact stitched-output generation");
    const YAML::Node bbox = config["rink"]["ice_contours_combined_bbox"];
    ok &= expect(bbox[0].as<double>() == 2.0 && bbox[2].as<double>() == 28.0, "bbox must persist as x1,y1,x2,y2");

    auto native_dimensioned_generation =
        hm::stitching::stitched_output_generation_id(initial_hugin_generation_id, 0.0, 32, 24);
    const auto loaded_legacy_mask = native_dimensioned_generation.ok()
        ? hm::stitching::load_field_mask_for_loaded_generation(
              root.string(), *native_dimensioned_generation, initial_hugin_generation_id)
        : absl::StatusOr<cv::Mat>(native_dimensioned_generation.status());
    const YAML::Node config_after_loaded_legacy = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        loaded_legacy_mask.ok() &&
            config_after_loaded_legacy["rink"]["stitched_output_generation"].as<std::string>() ==
                initial_output_generation,
        "a frame-loaded Hugin generation must not migrate durable field-mask metadata");
    ok &= expect(
        native_dimensioned_generation.ok() &&
            hm::stitching::is_field_mask_configured_for_stitching_config(
                root.string(), /*max_output_width=*/0, /*post_stitch_rotate_degrees=*/0.0) &&
            hm::stitching::is_field_mask_configured(root.string(), *native_dimensioned_generation) &&
            hm::stitching::is_field_mask_configured_for_loaded_generation(
                root.string(), *native_dimensioned_generation, initial_hugin_generation_id) &&
            !hm::stitching::is_field_mask_configured_for_loaded_generation(
                root.string(), *native_dimensioned_generation, "stale-hugin-generation"),
        "startup and dimensioned runtime checks must both accept a size-validated legacy native field mask");
    if (native_dimensioned_generation.ok()) {
      // The completion handler's pair. The generation check hands the Hugin
      // generation it resolved to the mask check, so a filesystem with
      // untrusted metadata reads the artifacts once where it read them twice.
      ::setenv("HM_TEST_STITCH_UNRELIABLE_METADATA", "1", 1);
      const auto completion_pair = [&](uint64_t* passes) {
        const uint64_t before = hm::stitching::stitch_artifact_fingerprint_passes_for_testing();
        std::string resolved_generation;
        const absl::Status completion = hm::stitching::validate_stitched_output_generation(
            root.string(), *native_dimensioned_generation, {}, &resolved_generation);
        const bool mask_matches = hm::stitching::is_field_mask_configured_for_validated_generation(
            root.string(), *native_dimensioned_generation, resolved_generation);
        *passes = hm::stitching::stitch_artifact_fingerprint_passes_for_testing() - before;
        return completion.ok() && resolved_generation == initial_hugin_generation_id && mask_matches;
      };
      uint64_t passes = 0;
      ok &= expect(
          completion_pair(&passes) && passes == 1,
          "a completion must check its generation and its rink mask with one reading of the artifacts");
      // The mask is accepted for the generation that was validated, and for no other.
      ok &= expect(
          !hm::stitching::is_field_mask_configured_for_validated_generation(
              root.string(), *native_dimensioned_generation, "stale-hugin-generation") &&
              !hm::stitching::is_field_mask_configured_for_validated_generation(
                  root.string(), *native_dimensioned_generation, std::string()),
          "a rink mask must be refused for a Hugin generation other than the validated one, and for none");
      // A mask saved under the legacy label keeps the second reading, which is
      // what rewrites the label.
      YAML::Node legacy_label = YAML::LoadFile((saved_state(root) / "config.yaml").string());
      legacy_label["rink"]["stitched_output_generation"] = initial_output_generation;
      std::ofstream(saved_state(root) / "config.yaml") << YAML::Dump(legacy_label) << '\n';
      const bool legacy_accepted = completion_pair(&passes);
      ::unsetenv("HM_TEST_STITCH_UNRELIABLE_METADATA");
      ok &= expect(
          legacy_accepted && passes == 2 &&
              YAML::LoadFile((saved_state(root) / "config.yaml").string())["rink"]["stitched_output_generation"]
                      .as<std::string>() == *native_dimensioned_generation,
          "a completion must still migrate a legacy field-mask label, with the reading that takes");
    }
    const YAML::Node migrated_native_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        native_dimensioned_generation.ok() &&
            migrated_native_config["rink"]["stitched_output_generation"].as<std::string>() ==
                *native_dimensioned_generation,
        "accepting a native legacy field mask must migrate its generation to the dimensioned alias");

    if (native_dimensioned_generation.ok()) {
      const fs::path mask_path = saved_state(root) / "rink_mask_0.png";
      std::ifstream input(mask_path, std::ios::binary);
      const std::vector<unsigned char> valid_mask(
          (std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
      std::vector<unsigned char> oversized_mask = valid_mask;
      if (oversized_mask.size() >= 24) {
        oversized_mask[16] = 0x7f;
        oversized_mask[17] = 0xff;
        oversized_mask[18] = 0xff;
        oversized_mask[19] = 0xff;
        std::ofstream output(mask_path, std::ios::binary | std::ios::trunc);
        output.write(
            reinterpret_cast<const char*>(oversized_mask.data()), static_cast<std::streamsize>(oversized_mask.size()));
      }
      const int oversized_descriptor = ::open(mask_path.c_str(), O_WRONLY | O_CLOEXEC);
      const bool oversized_sparse_file =
          oversized_descriptor >= 0 && ::ftruncate(oversized_descriptor, 512LL * 1024LL * 1024LL) == 0;
      if (oversized_descriptor >= 0)
        ::close(oversized_descriptor);
      const auto oversized_load = hm::stitching::load_field_mask(root.string(), *native_dimensioned_generation);
      ok &= expect(
          valid_mask.size() >= 24 && oversized_sparse_file && absl::IsFailedPrecondition(oversized_load.status()) &&
              oversized_load.status().message().find("PNG dimensions") != std::string_view::npos,
          "field-mask loading must reject oversized PNG dimensions before allocating the encoded payload");
      std::ofstream output(mask_path, std::ios::binary | std::ios::trunc);
      output.write(reinterpret_cast<const char*>(valid_mask.data()), static_cast<std::streamsize>(valid_mask.size()));
      output.close();

      const fs::path symlink_target = root / "rink-mask-load-symlink-target.png";
      std::error_code symlink_error;
      fs::rename(mask_path, symlink_target, symlink_error);
      const bool mask_moved = !symlink_error;
      if (mask_moved)
        fs::create_symlink(symlink_target, mask_path, symlink_error);
      const bool symlink_created = !symlink_error;
      const auto symlinked_load = hm::stitching::load_field_mask(root.string(), *native_dimensioned_generation);
      ok &= expect(
          symlink_created && absl::IsFailedPrecondition(symlinked_load.status()),
          "field-mask loading must not follow a symbolic link");
      std::error_code restore_error;
      if (mask_moved) {
        if (symlink_created)
          fs::remove(mask_path, restore_error);
        if (!restore_error)
          fs::rename(symlink_target, mask_path, restore_error);
      }
      ok &= expect(mask_moved && !restore_error, "field-mask symlink fixture must restore the regular mask");
    }

    if (native_dimensioned_generation.ok()) {
      const auto replace_legacy_mask = [&](bool corrupt_existing_mask) {
        YAML::Node legacy_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
        legacy_config["rink"]["stitched_output_generation"] = initial_output_generation;
        legacy_config["rink"]["scoreboard"]["perspective_polygon"] =
            std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}};
        {
          std::ofstream output(saved_state(root) / "config.yaml");
          output << legacy_config << '\n';
        }
        if (corrupt_existing_mask) {
          std::ofstream(saved_state(root) / "rink_mask_0.png", std::ios::binary | std::ios::trunc) << "corrupt-mask";
        } else {
          fs::remove(saved_state(root) / "rink_mask_0.png");
        }
        const cv::Mat snapshot(24, 32, CV_8UC3, cv::Scalar(1, 2, 3));
        const absl::Status replacement = hm::stitching::save_rink_profile_with_stitched_image(
            root.string(), profile, snapshot, {}, *native_dimensioned_generation);
        const YAML::Node replaced_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
        return replacement.ok() &&
            replaced_config["rink"]["stitched_output_generation"].as<std::string>() == *native_dimensioned_generation &&
            replaced_config["rink"]["scoreboard"]["perspective_polygon"].IsSequence() &&
            !cv::imread((saved_state(root) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE).empty();
      };
      ok &= expect(
          replace_legacy_mask(/*corrupt_existing_mask=*/false),
          "a missing native legacy mask must be replaceable without invalidating same-geometry scoreboard data");
      ok &= expect(
          replace_legacy_mask(/*corrupt_existing_mask=*/true),
          "a corrupt native legacy mask must be replaceable without invalidating same-geometry scoreboard data");
    }

    auto scaled_canvas = hm::stitching::stitching_canvas_size(root.string(), /*max_output_width=*/16);
    ok &= expect(scaled_canvas.ok(), "scaled field-mask test must identify output dimensions");
    auto scaled_generation = scaled_canvas.ok()
        ? hm::stitching::stitched_output_generation_id(
              initial_hugin_generation_id, 0.0, scaled_canvas->width, scaled_canvas->height)
        : absl::InvalidArgumentError("scaled canvas unavailable");
    ok &= expect(scaled_generation.ok(), "scaled field-mask test must identify output dimensions");
    ok &= expect(
        !hm::stitching::is_field_mask_configured_for_stitching_config(
            root.string(), /*max_output_width=*/16, /*post_stitch_rotate_degrees=*/0.0),
        "capped field-mask preflight must not accept legacy native-sized masks");
    if (scaled_generation.ok()) {
      YAML::Node scaled_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
      scaled_config["rink"]["stitched_output_generation"] = *scaled_generation;
      {
        std::ofstream output(saved_state(root) / "config.yaml");
        output << scaled_config << '\n';
      }
      cv::imwrite(
          (saved_state(root) / "rink_mask_0.png").string(),
          cv::Mat(
              static_cast<int>(scaled_canvas->height), static_cast<int>(scaled_canvas->width), CV_8U, cv::Scalar(255)));
      ok &= expect(
          hm::stitching::is_field_mask_configured(root.string(), *scaled_generation) &&
              hm::stitching::is_field_mask_configured_for_stitching_config(
                  root.string(), /*max_output_width=*/16, /*post_stitch_rotate_degrees=*/0.0) &&
              !hm::stitching::is_field_mask_configured(root.string(), initial_output_generation),
          "dimensioned runtime generation must validate field masks against the scaled live canvas");
      cv::imwrite((saved_state(root) / "rink_mask_0.png").string(), first);
      YAML::Node restored_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
      restored_config["rink"]["stitched_output_generation"] = initial_output_generation;
      {
        std::ofstream output(saved_state(root) / "config.yaml");
        output << restored_config << '\n';
      }
    }

    YAML::Node guarded_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    YAML::Node guarded_calibration = guarded_config["hstream_ui"]["stitching_calibration"];
    guarded_calibration["status"] = "pending";
    guarded_calibration["artifacts_invalidated"] = true;
    guarded_calibration["invalidation_id"] = "rink-run-a";
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << guarded_config << '\n';
    }
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile, "rink-run-a").ok(),
        "current calibration token must permit transactional rink publication");
    YAML::Node completed_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    YAML::Node completed_calibration = completed_config["hstream_ui"]["stitching_calibration"];
    ok &= expect(
        completed_calibration["status"].as<std::string>("") == "complete" && !completed_calibration["stale_from"] &&
            !completed_calibration["artifacts_invalidated"] &&
            completed_calibration["rink_mask_status"].as<std::string>("") == "complete" &&
            completed_calibration["invalidation_id"].as<std::string>("") == "rink-run-a",
        "final rink publication must complete the active calibration and rink-mask generation atomically");
    completed_calibration["status"] = "complete";
    completed_calibration.remove("artifacts_invalidated");
    completed_config["stitching"]["post_stitch_rotate_degrees"] = 2.5;
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << completed_config << '\n';
    }
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile, "rink-run-a").ok() &&
            hm::stitching::is_field_mask_configured(root.string(), {}, "rink-run-a"),
        "the completed generation owner must be able to publish and validate a live-rotation rink generation");
    YAML::Node superseding_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    superseding_config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    superseding_config["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = false;
    superseding_config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "rink-run-b";
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << superseding_config << '\n';
    }
    const auto superseded_rink = hm::stitching::save_rink_profile(root.string(), profile, "rink-run-a");
    const YAML::Node after_superseded_rink = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        absl::IsAborted(superseded_rink) &&
            after_superseded_rink["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
                "rink-run-b" &&
            !hm::stitching::is_field_mask_configured(root.string(), {}, "rink-run-a"),
        "superseded rink publication and completion must preserve the newer invalidation generation");

    const cv::Mat committed_snapshot(24, 32, CV_8UC3, cv::Scalar(1, 2, 3));
    ok &= expect(
        cv::imwrite((saved_state(root) / "s.png").string(), committed_snapshot),
        "superseded stitched snapshot test must publish its committed fixture");
    YAML::Node current_snapshot_owner = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    current_snapshot_owner["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    current_snapshot_owner["hstream_ui"]["stitching_calibration"].remove("stale_from");
    current_snapshot_owner["hstream_ui"]["stitching_calibration"].remove("artifacts_invalidated");
    current_snapshot_owner["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "rink-run-a";
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << current_snapshot_owner << '\n';
    }
    const cv::Mat stale_snapshot(24, 32, CV_8UC3, cv::Scalar(200, 100, 50));
    std::atomic<bool> stale_inference_started{false};
    absl::Status stale_snapshot_status = absl::UnknownError("stale rink inference did not run");
    ::setenv("HM_TEST_RINK_PRE_PUBLICATION_DELAY_MS", "300", 1);
    std::thread stale_inference([&] {
      stale_inference_started = true;
      stale_snapshot_status =
          hm::stitching::save_rink_profile_with_stitched_image(root.string(), profile, stale_snapshot, "rink-run-a");
    });
    while (!stale_inference_started)
      std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(75));
    {
      auto config_transaction = hm::stitching::GameConfigTransactionLock::Acquire(root);
      ok &= expect(config_transaction.ok(), "newer rink owner must acquire the config transaction lock");
      if (config_transaction.ok()) {
        YAML::Node newer_snapshot_owner = YAML::LoadFile((saved_state(root) / "config.yaml").string());
        newer_snapshot_owner["hstream_ui"]["stitching_calibration"]["status"] = "pending";
        newer_snapshot_owner["hstream_ui"]["stitching_calibration"]["stale_from"] = "input";
        newer_snapshot_owner["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = false;
        newer_snapshot_owner["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "rink-run-b";
        ok &= expect(
            hm::stitching::publish_game_config(root, YAML::Dump(newer_snapshot_owner) + "\n").ok(),
            "newer rink owner must supersede the inference before publication");
      }
    }
    stale_inference.join();
    ::unsetenv("HM_TEST_RINK_PRE_PUBLICATION_DELAY_MS");
    const cv::Mat after_stale_snapshot = cv::imread((saved_state(root) / "s.png").string(), cv::IMREAD_COLOR);
    const YAML::Node after_stale_snapshot_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        absl::IsAborted(stale_snapshot_status) && !after_stale_snapshot.empty() &&
            cv::norm(after_stale_snapshot, committed_snapshot, cv::NORM_INF) == 0 &&
            after_stale_snapshot_config["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>() ==
                "rink-run-b",
        "superseded rink inference must not overwrite the committed stitched calibration snapshot");

    YAML::Node rotation_owner = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    YAML::Node rotation_calibration = rotation_owner["hstream_ui"]["stitching_calibration"];
    rotation_calibration["status"] = "complete";
    rotation_calibration["invalidation_id"] = "rink-run-a";
    rotation_calibration.remove("stale_from");
    rotation_calibration.remove("artifacts_invalidated");
    rotation_owner["stitching"]["post_stitch_rotate_degrees"] = 0.0;
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << rotation_owner << '\n';
    }
    const auto pre_rotation_generation =
        hm::stitching::configured_stitched_output_generation_id(root.string(), /*max_output_width=*/0);
    ok &= expect(pre_rotation_generation.ok(), "stale-rotation fixture must have a current output generation");
    if (pre_rotation_generation.ok()) {
      YAML::Node completed_rotation = YAML::LoadFile((saved_state(root) / "config.yaml").string());
      completed_rotation["rink"]["stitched_output_generation"] = *pre_rotation_generation;
      completed_rotation["rink"]["stitched_output_persisted_rotation_degrees"] = 0.0;
      completed_rotation["rink"]["scoreboard"]["perspective_polygon"] =
          std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}};
      std::ofstream(saved_state(root) / "config.yaml") << completed_rotation << '\n';
    }
    absl::Status stale_rotation_status = absl::UnknownError("stale rotation publication did not run");
    ::setenv("HM_TEST_RINK_PRE_PUBLICATION_DELAY_MS", "300", 1);
    std::thread stale_rotation_publisher([&] {
      stale_rotation_status = hm::stitching::save_rink_profile_with_stitched_image(
          root.string(),
          profile,
          stale_snapshot,
          "rink-run-a",
          pre_rotation_generation.ok() ? *pre_rotation_generation : std::string());
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(75));
    {
      auto config_transaction = hm::stitching::GameConfigTransactionLock::Acquire(root);
      ok &= expect(config_transaction.ok(), "rotation writer must acquire the config transaction lock");
      if (config_transaction.ok()) {
        YAML::Node rotated = YAML::LoadFile((saved_state(root) / "config.yaml").string());
        rotated["stitching"]["post_stitch_rotate_degrees"] = 7.5;
        ok &= expect(
            hm::stitching::publish_game_config(root, YAML::Dump(rotated) + "\n").ok(),
            "rotation writer must publish before stale rink inference");
      }
    }
    stale_rotation_publisher.join();
    ::unsetenv("HM_TEST_RINK_PRE_PUBLICATION_DELAY_MS");
    const cv::Mat after_stale_rotation = cv::imread((saved_state(root) / "s.png").string(), cv::IMREAD_COLOR);
    const YAML::Node after_stale_rotation_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        absl::IsAborted(stale_rotation_status) && !after_stale_rotation.empty() &&
            cv::norm(after_stale_rotation, committed_snapshot, cv::NORM_INF) == 0 &&
            after_stale_rotation_config["stitching"]["post_stitch_rotate_degrees"].as<double>() == 7.5,
        "stale rink inference must not overwrite a newer stitched-output rotation generation");

    std::string live_override_generation;
    std::string newer_live_override_generation;
    auto live_override_canvas_size = hm::stitching::stitching_canvas_size(root.string());
    {
      auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root);
      ok &= expect(generation_lock.ok(), "runtime-rotation override fixture must lock Hugin artifacts");
      if (generation_lock.ok()) {
        auto hugin_generation = hm::stitching::HuginProject::GenerationId(root, **generation_lock);
        if (hugin_generation.ok() && live_override_canvas_size.ok()) {
          auto generation = hm::stitching::stitched_output_generation_id(
              *hugin_generation, 9.0, live_override_canvas_size->width, live_override_canvas_size->height);
          if (generation.ok())
            live_override_generation = *generation;
          auto newer_generation = hm::stitching::stitched_output_generation_id(
              *hugin_generation, 10.0, live_override_canvas_size->width, live_override_canvas_size->height);
          if (newer_generation.ok())
            newer_live_override_generation = *newer_generation;
        }
      }
    }
    const auto live_override_authorization =
        hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.0, "field-mask-live-9-a");
    const std::string live_override_authorization_id =
        live_override_authorization.ok() ? live_override_authorization->authorization_id : std::string();
    const YAML::Node after_live_override_authorization = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        live_override_authorization.ok() &&
            after_live_override_authorization["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() ==
                "complete" &&
            after_live_override_authorization["rink"]["stitched_output_pending_generation"].as<std::string>() ==
                live_override_generation &&
            after_live_override_authorization["rink"]["scoreboard"]["perspective_polygon"].IsDefined(),
        "live rotation authorization must defer scoreboard invalidation until the request is committed");
    const auto newer_live_override_authorization =
        hm::stitching::authorize_live_stitched_output_rotation(root.string(), 10.0, "field-mask-live-10");
    const std::string newer_live_override_authorization_id =
        newer_live_override_authorization.ok() ? newer_live_override_authorization->authorization_id : std::string();
    const absl::Status superseded_publication_authority = hm::stitching::validate_field_mask_publication_authority(
        root.string(), live_override_generation, live_override_authorization_id);
    const absl::Status current_publication_authority = hm::stitching::validate_field_mask_publication_authority(
        root.string(), newer_live_override_generation, newer_live_override_authorization_id);
    auto held_config_lock = hm::stitching::GameConfigLock::Acquire(root);
    const auto busy_preflight_start = std::chrono::steady_clock::now();
    const absl::Status busy_preflight = held_config_lock.ok()
        ? hm::stitching::validate_field_mask_publication_authority(
              root.string(), newer_live_override_generation, newer_live_override_authorization_id)
        : held_config_lock.status();
    const auto busy_preflight_elapsed = std::chrono::steady_clock::now() - busy_preflight_start;
    if (held_config_lock.ok())
      held_config_lock->reset();
    const auto superseded_same_owner_publication = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(),
        profile,
        stale_snapshot,
        "rink-run-a",
        pre_rotation_generation.ok() ? *pre_rotation_generation : std::string());
    const absl::Status unauthenticated_publication =
        hm::stitching::save_rink_profile(root.string(), profile, "rink-run-a");
    const YAML::Node after_superseded_same_owner = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        newer_live_override_authorization.ok() &&
            newer_live_override_authorization->pending_generation == newer_live_override_generation &&
            absl::IsAborted(superseded_publication_authority) && current_publication_authority.ok() &&
            absl::IsUnavailable(busy_preflight) && busy_preflight_elapsed < std::chrono::milliseconds(500) &&
            absl::IsAborted(superseded_same_owner_publication) && absl::IsAborted(unauthenticated_publication) &&
            after_superseded_same_owner["rink"]["stitched_output_pending_generation"].as<std::string>() ==
                newer_live_override_generation &&
            after_superseded_same_owner["rink"]["scoreboard"]["perspective_polygon"].IsDefined(),
        "a newer pending live generation must reject the completed same-owner producer without deleting scoreboard data");
    const auto current_live_override_authorization =
        hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.0, "field-mask-live-9-b");
    const std::string current_live_override_authorization_id = current_live_override_authorization.ok()
        ? current_live_override_authorization->authorization_id
        : std::string();
    const absl::Status current_live_override_commit = current_live_override_authorization.ok()
        ? hm::stitching::commit_live_stitched_output_rotation(
              root.string(),
              current_live_override_authorization->pending_generation,
              current_live_override_authorization->authorization_id)
        : current_live_override_authorization.status();
    ok &= expect(
        current_live_override_authorization.ok() &&
            current_live_override_authorization->pending_generation == live_override_generation &&
            current_live_override_commit.ok() &&
            YAML::LoadFile((saved_state(root) / "config.yaml").string())["rink"]["scoreboard"]["perspective_polygon"]
                .IsNull(),
        "the current exact live generation must commit scoreboard invalidation after runtime acceptance");
    const absl::Status superseded_pre_inference = hm::stitching::create_field_mask(
        root.string(), unused_surface, live_override_generation, "rink-run-a", {}, live_override_authorization_id);
    ok &= expect(
        absl::IsAborted(superseded_pre_inference),
        "field-mask inference must fence a superseded same-generation authorization before GPU readback");
    hm::stitching::RinkProfile mismatched_profile = profile;
    mismatched_profile.masks = {
        cv::Mat(12, 16, CV_8U, cv::Scalar(255)),
        cv::Mat(12, 16, CV_8U, cv::Scalar(255)),
    };
    const auto mismatched_masks = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(),
        mismatched_profile,
        stale_snapshot,
        "rink-run-a",
        live_override_generation,
        current_live_override_authorization_id);
    const auto mismatched_snapshot = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(),
        profile,
        cv::Mat(12, 16, CV_8UC3, cv::Scalar(1, 2, 3)),
        "rink-run-a",
        live_override_generation,
        current_live_override_authorization_id);
    const YAML::Node after_dimension_rejections = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        absl::IsAborted(mismatched_masks) && absl::IsAborted(mismatched_snapshot) &&
            after_dimension_rejections["rink"]["stitched_output_pending_generation"].as<std::string>() ==
                live_override_generation,
        "rink publication must reject mask and snapshot dimensions that disagree with the producer generation");
    const auto live_override_status = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(),
        profile,
        stale_snapshot,
        "rink-run-a",
        live_override_generation,
        current_live_override_authorization_id);
    const YAML::Node after_live_override = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        !live_override_generation.empty() && live_override_status.ok() &&
            after_live_override["stitching"]["post_stitch_rotate_degrees"].as<double>() == 7.5 &&
            after_live_override["rink"]["stitched_output_generation"].as<std::string>() == live_override_generation &&
            after_live_override["rink"]["stitched_output_persisted_rotation_degrees"].as<double>() == 7.5 &&
            !after_live_override["rink"]["stitched_output_pending_generation"].IsDefined() &&
            hm::stitching::is_field_mask_configured(root.string(), live_override_generation, "rink-run-a"),
        "live runtime rotation override must publish without rewriting the persisted rotation");
    const auto delayed_same_generation_publication = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(),
        profile,
        committed_snapshot,
        "rink-run-a",
        live_override_generation,
        live_override_authorization_id);
    ok &= expect(
        absl::IsAborted(delayed_same_generation_publication),
        "a delayed B1 producer must not consume B2 authority for the same stitched-output generation");

    const auto crash_authorization =
        hm::stitching::authorize_live_stitched_output_rotation(root.string(), 10.0, "field-mask-crash-owner");
    if (crash_authorization.ok()) {
      auto config_transaction = hm::stitching::GameConfigTransactionLock::Acquire(root);
      ok &= expect(config_transaction.ok(), "crash-recovery fixture must lock the game config");
      if (config_transaction.ok()) {
        YAML::Node crashed = YAML::LoadFile((saved_state(root) / "config.yaml").string());
        crashed["rink"]["stitched_output_pending_owner_process"] = "999999999:1";
        ok &= expect(
            hm::stitching::publish_game_config(root, YAML::Dump(crashed) + "\n").ok(),
            "crash-recovery fixture must retire its owner process");
      }
    }
    const absl::Status restarted_publication_authority = hm::stitching::validate_field_mask_publication_authority(
        root.string(), live_override_generation, /*expected_output_authorization_id=*/{});
    const auto crash_authorization_cleanup = crash_authorization.ok()
        ? hm::stitching::rollback_live_stitched_output_rotation(
              root.string(), crash_authorization->pending_generation, crash_authorization->authorization_id)
        : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(crash_authorization.status());
    ok &= expect(
        crash_authorization.ok() && restarted_publication_authority.ok() && crash_authorization_cleanup.ok(),
        "a crashed live controller must not permanently block restarted field-mask publication");

    std::string older_live_override_generation;
    if (!live_override_generation.empty() && live_override_canvas_size.ok()) {
      auto generation_lock = hm::stitching::HuginProject::RecoverAndLock(root);
      if (generation_lock.ok()) {
        auto hugin_generation = hm::stitching::HuginProject::GenerationId(root, **generation_lock);
        if (hugin_generation.ok()) {
          auto generation = hm::stitching::stitched_output_generation_id(
              *hugin_generation, 8.0, live_override_canvas_size->width, live_override_canvas_size->height);
          if (generation.ok())
            older_live_override_generation = *generation;
        }
      }
    }
    const auto late_older_publication = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(), profile, committed_snapshot, "rink-run-a", older_live_override_generation);
    const YAML::Node after_late_older_publication = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(
        !older_live_override_generation.empty() && absl::IsAborted(late_older_publication) &&
            after_late_older_publication["rink"]["stitched_output_generation"].as<std::string>() ==
                live_override_generation,
        "a late older runtime rotation must not overwrite a completed newer generation");
    ok &= expect(
        hm::stitching::save_rink_profile_with_stitched_image(
            root.string(), profile, stale_snapshot, "rink-run-a", live_override_generation)
            .ok(),
        "completed publication must remain idempotent for the same producer generation");

    struct stat snapshot_before_rollback{};
    ok &= expect(
        ::stat((saved_state(root) / "s.png").c_str(), &snapshot_before_rollback) == 0,
        "rink rollback identity fixture must have a committed snapshot");
    ::setenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC", "1", 1);
    const auto interrupted_snapshot_publication =
        hm::stitching::save_rink_profile_with_stitched_image(root.string(), profile, stale_snapshot);
    ::unsetenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC");
    ok &= expect(
        !interrupted_snapshot_publication.ok(),
        "injected stitched-snapshot interruption must retain a recoverable rink journal");
    auto recovered_snapshot_lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    ok &= expect(recovered_snapshot_lock.ok(), "rink snapshot rollback must recover on the next config owner");
    if (recovered_snapshot_lock.ok())
      recovered_snapshot_lock->reset();
    struct stat snapshot_after_rollback{};
    ok &= expect(
        ::stat((saved_state(root) / "s.png").c_str(), &snapshot_after_rollback) == 0 &&
            snapshot_after_rollback.st_dev == snapshot_before_rollback.st_dev &&
            snapshot_after_rollback.st_ino != snapshot_before_rollback.st_ino &&
            snapshot_after_rollback.st_size == snapshot_before_rollback.st_size &&
            snapshot_after_rollback.st_mtim.tv_sec == snapshot_before_rollback.st_mtim.tv_sec &&
            snapshot_after_rollback.st_mtim.tv_nsec == snapshot_before_rollback.st_mtim.tv_nsec,
        "rink rollback must restore an independent stitched snapshot with the same content metadata");

    ::setenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC", "1", 1);
    const auto interrupted_before_publication = hm::stitching::save_rink_profile(root.string(), profile);
    ::unsetenv("HM_TEST_RINK_INTERRUPT_AFTER_PREPARE_SYNC");
    ok &= expect(
        !interrupted_before_publication.ok(), "injected interruption after durable preparation must stop publication");
    bool durable_prepared_journal = false;
    for (const auto& entry : fs::directory_iterator(saved_state(root))) {
      if (entry.is_directory() && entry.path().filename().string().rfind("hstream-rink-", 0) == 0)
        durable_prepared_journal = true;
    }
    ok &= expect(durable_prepared_journal, "durably prepared rink publication must retain its recovery journal");
    ok &= expect(
        YAML::LoadFile((saved_state(root) / "config.yaml").string())["unrelated"]["keep"].as<bool>(),
        "interruption after durable preparation must happen before replacing root config");
    ok &= expect(
        hm::stitching::is_field_mask_configured(root.string()),
        "durably prepared rink publication must recover on the next owner");

    const fs::path replacement_seam = root / "seam_file.replacement.png";
    cv::Mat changed_seam(24, 32, CV_8U, cv::Scalar(255));
    changed_seam.colRange(16, changed_seam.cols).setTo(0);
    cv::imwrite(replacement_seam.string(), changed_seam);
    fs::rename(replacement_seam, saved_state(root) / "seam_file.png");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "a seam-only replacement must invalidate a field mask generated from different stitched pixels");
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile).ok() &&
            hm::stitching::is_field_mask_configured(root.string()),
        "regenerating the profile must bind it to the replacement seam generation");
    const fs::path rink_symlink_target = root / "rink-mask-symlink-target.png";
    std::error_code rink_symlink_error;
    fs::rename(saved_state(root) / "rink_mask_0.png", rink_symlink_target, rink_symlink_error);
    fs::create_symlink(rink_symlink_target, saved_state(root) / "rink_mask_0.png", rink_symlink_error);
    const auto symlinked_rink_publication = hm::stitching::save_rink_profile(root.string(), profile);
    ok &= expect(
        !rink_symlink_error && absl::IsFailedPrecondition(symlinked_rink_publication) &&
            fs::is_symlink(fs::symlink_status(saved_state(root) / "rink_mask_0.png")) &&
            cv::imread(rink_symlink_target.string(), cv::IMREAD_GRAYSCALE).size() == cv::Size(32, 24),
        "rink profile publication must reject a symlinked prior mask without mutating its target");
    fs::remove(saved_state(root) / "rink_mask_0.png", rink_symlink_error);
    fs::rename(rink_symlink_target, saved_state(root) / "rink_mask_0.png", rink_symlink_error);
    ok &= expect(!rink_symlink_error, "symlinked prior-mask fixture must restore the regular mask");
    ::setenv("HM_TEST_RINK_DISABLE_LINK_CLONE", "1", 1);
    const auto portable_publication = hm::stitching::save_rink_profile(root.string(), profile);
    ::unsetenv("HM_TEST_RINK_DISABLE_LINK_CLONE");
    ok &= expect(
        portable_publication.ok() && hm::stitching::is_field_mask_configured(root.string()),
        "rink profile publication must fall back to copies when hard links and reflinks are unavailable");

    const fs::path replacement_mapping = saved_state(root) / "mapping_0000_x.replacement.tif";
    cv::imwrite(replacement_mapping.string(), cv::Mat(24, 32, CV_32F, cv::Scalar(1.0f)));
    fs::rename(replacement_mapping, saved_state(root) / "mapping_0000_x.tif");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "same-canvas Hugin recalibration must invalidate a mask from the previous output generation");
    const auto stale_publication =
        hm::stitching::create_field_mask(root.string(), unused_surface, initial_output_generation);
    ok &= expect(
        absl::IsAborted(stale_publication),
        "downstream inference must reject a frame produced by the previous Hugin generation");
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile).ok() &&
            hm::stitching::is_field_mask_configured(root.string()),
        "regenerating the profile must bind it to the recalibrated same-size output");
    YAML::Node rotated_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    rotated_config["stitching"]["post_stitch_rotate_degrees"] = 5.0;
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << rotated_config << '\n';
    }
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "a post-stitch rotation change must invalidate a mask even when canvas dimensions do not change");
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile).ok() &&
            hm::stitching::is_field_mask_configured(root.string()),
        "regenerating the profile must bind it to the rotated output generation");

    auto runtime_hugin_lock = hm::stitching::HuginProject::RecoverAndLock(root);
    ok &= expect(runtime_hugin_lock.ok(), "runtime-override test must lock Hugin artifacts");
    std::string runtime_override_generation;
    std::string runtime_zero_rotation_generation;
    if (runtime_hugin_lock.ok()) {
      auto runtime_hugin_generation = hm::stitching::HuginProject::GenerationId(root, **runtime_hugin_lock);
      ok &= expect(runtime_hugin_generation.ok(), "runtime-override test must identify Hugin artifacts");
      if (runtime_hugin_generation.ok()) {
        auto generation = hm::stitching::stitched_output_generation_id(*runtime_hugin_generation, 5.123456789012345);
        ok &= expect(generation.ok(), "runtime-override test must identify the exact rotated output");
        if (generation.ok())
          runtime_override_generation = *generation;
        auto zero_rotation_generation = hm::stitching::stitched_output_generation_id(*runtime_hugin_generation, 0.0);
        ok &= expect(zero_rotation_generation.ok(), "runtime-override test must identify the unrotated output");
        if (zero_rotation_generation.ok())
          runtime_zero_rotation_generation = *zero_rotation_generation;
      }
      runtime_hugin_lock->reset();
    }
    YAML::Node runtime_override_config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    runtime_override_config["stitching"]["post_stitch_rotate_degrees"] = 0.0;
    runtime_override_config["rink"]["stitched_output_generation"] = runtime_override_generation;
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << runtime_override_config << '\n';
    }
    ok &= expect(
        !runtime_override_generation.empty() &&
            hm::stitching::is_field_mask_configured(root.string(), runtime_override_generation),
        "runtime output generation must be authoritative when its Hugin component is current");
    const std::string runtime_dimensioned_generation =
        runtime_override_generation.empty() ? std::string() : runtime_override_generation + "output-size:32x24\n";
    ok &= expect(
        !runtime_dimensioned_generation.empty() &&
            hm::stitching::is_field_mask_configured(root.string(), runtime_dimensioned_generation),
        "a native-size runtime generation must accept only the dimensionless alias with the same rotation");
    ok &= expect(
        hm::stitching::is_field_mask_configured_for_stitching_config(
            root.string(), /*max_output_width=*/0, /*post_stitch_rotate_degrees=*/5.123456789012345) &&
            !hm::stitching::is_field_mask_configured_for_stitching_config(
                root.string(), /*max_output_width=*/0, /*post_stitch_rotate_degrees=*/0.0),
        "startup preflight must use the effective inherited or CLI rotation instead of private game YAML");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "persisted rotation must not accidentally validate a different runtime output generation");
    YAML::Node stale_runtime_rotation = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    stale_runtime_rotation["rink"]["stitched_output_generation"] = runtime_zero_rotation_generation;
    {
      std::ofstream output(saved_state(root) / "config.yaml");
      output << stale_runtime_rotation << '\n';
    }
    ok &= expect(
        !runtime_dimensioned_generation.empty() && !runtime_zero_rotation_generation.empty() &&
            !hm::stitching::is_field_mask_configured(root.string(), runtime_dimensioned_generation),
        "a native-size legacy alias must not replace the authoritative runtime rotation");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string(), initial_output_generation),
        "runtime generation validation must reject a stale Hugin component independently of rotation");
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile).ok() &&
            hm::stitching::is_field_mask_configured(root.string()),
        "runtime-override validation must leave a regenerable persisted configuration");

    // Simulate SIGKILL after a prepared transaction published only part of a
    // new generation. The next field-mask read must restore the complete old
    // generation before consuming any artifact.
    const fs::path interrupted = saved_state(root) / ".hstream-rink-interrupted";
    fs::create_directories(interrupted / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", interrupted / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", interrupted / "previous" / "rink_mask_0.png");
    fs::copy_file(saved_state(root) / "rink_mask_1.png", interrupted / "previous" / "rink_mask_1.png");
    {
      std::ofstream(interrupted / "new-files") << "rink_mask_0.png\nrink_mask_1.png\nconfig.yaml\n";
      std::ofstream(interrupted / "state") << "PREPARED\n";
      std::ofstream(saved_state(root) / "config.yaml") << "interrupted: true\n";
      cv::imwrite((saved_state(root) / "rink_mask_0.png").string(), cv::Mat(2, 2, CV_8U, cv::Scalar(255)));
    }
    ::setenv("HM_TEST_RINK_DISABLE_LINK_CLONE", "1", 1);
    const fs::path rollback_state_target = root / "field-mask-rollback-state-target";
    std::ofstream(rollback_state_target) << "preserved\n";
    fs::create_symlink(rollback_state_target, interrupted / "state.rolled_back");
    ::setenv("HM_TEST_RINK_ROLLBACK_FAIL_AFTER", "1", 1);
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "an interrupted rink rollback must remain recoverable");
    ::unsetenv("HM_TEST_RINK_ROLLBACK_FAIL_AFTER");
    ok &= expect(fs::exists(interrupted), "an interrupted rink rollback must retain its transaction");
    ok &= expect(
        fs::is_regular_file(interrupted / "previous" / "config.yaml") &&
            fs::is_regular_file(interrupted / "previous" / "rink_mask_0.png") &&
            fs::is_regular_file(interrupted / "previous" / "rink_mask_1.png"),
        "an interrupted rink rollback must retain every durable backup");
    ok &= expect(hm::stitching::is_field_mask_configured(root.string()), "prepared rink transaction must recover");
    const YAML::Node recovered = YAML::LoadFile((saved_state(root) / "config.yaml").string());
    ok &= expect(recovered["unrelated"]["keep"].as<bool>(), "rink recovery must restore the prior config");
    ok &= expect(
        cv::imread((saved_state(root) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE).size() == cv::Size(32, 24),
        "rink recovery must restore the prior mask generation");
    ok &= expect(
        [&]() {
          std::ifstream input(rollback_state_target, std::ios::binary);
          return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) == "preserved\n";
        }(),
        "field-mask rollback state publication must replace a journal symlink without following it");
    ::unsetenv("HM_TEST_RINK_DISABLE_LINK_CLONE");
    ok &= expect(!fs::exists(interrupted), "recovered rink transaction must be cleaned");
    fs::remove(rollback_state_target);

    const fs::path symlinked_transaction = saved_state(root) / ".hstream-rink-symlinked-transaction";
    const fs::path transaction_target = root / "rink-transaction-symlink-target";
    fs::create_directories(transaction_target / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", transaction_target / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", transaction_target / "previous" / "rink_mask_0.png");
    std::ofstream(transaction_target / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(transaction_target / "state") << "PREPARED\n";
    fs::create_directory_symlink(transaction_target, symlinked_transaction);
    const std::string config_before_symlinked_transaction = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) &&
            fs::is_symlink(fs::symlink_status(symlinked_transaction)) &&
            [&]() {
              std::ifstream input(transaction_target / "state", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  "PREPARED\n";
            }() &&
            [&]() {
              std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  config_before_symlinked_transaction;
            }(),
        "rink recovery must reject a symlinked transaction directory without mutating either generation");
    fs::remove(symlinked_transaction);
    fs::remove_all(transaction_target);

    const fs::path symlinked_previous = saved_state(root) / ".hstream-rink-symlinked-previous";
    const fs::path previous_target = root / "rink-previous-symlink-target";
    fs::create_directories(symlinked_previous);
    fs::create_directories(previous_target);
    fs::copy_file(saved_state(root) / "config.yaml", previous_target / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", previous_target / "rink_mask_0.png");
    fs::create_directory_symlink(previous_target, symlinked_previous / "previous");
    std::ofstream(symlinked_previous / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(symlinked_previous / "state") << "PREPARED\n";
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(symlinked_previous) &&
            fs::is_symlink(fs::symlink_status(symlinked_previous / "previous")) &&
            fs::is_regular_file(previous_target / "config.yaml"),
        "rink recovery must reject a symlinked rollback directory without consuming its target");
    fs::remove_all(symlinked_previous);
    fs::remove_all(previous_target);

    const auto root_config_contents = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const fs::path missing_previous = saved_state(root) / ".hstream-rink-missing-previous";
    fs::create_directories(missing_previous);
    std::ofstream(missing_previous / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(missing_previous / "state") << "PREPARED\n";
    const std::string config_before_missing_previous = root_config_contents();
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(missing_previous) &&
            root_config_contents() == config_before_missing_previous,
        "field-mask recovery must reject a prepared journal without backups before root mutation");
    fs::remove_all(missing_previous);

    const fs::path unmanifested_backup = saved_state(root) / ".hstream-rink-unmanifested-backup";
    fs::create_directories(unmanifested_backup / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", unmanifested_backup / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", unmanifested_backup / "previous" / "rink_mask_99.png");
    std::ofstream(unmanifested_backup / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(unmanifested_backup / "state") << "PREPARED\n";
    const std::string config_before_unmanifested_backup = root_config_contents();
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(unmanifested_backup) &&
            root_config_contents() == config_before_unmanifested_backup &&
            !fs::exists(saved_state(root) / "rink_mask_99.png"),
        "field-mask recovery must reject an unmanifested validly named backup before root mutation");
    fs::remove_all(unmanifested_backup);

    const fs::path oversized_backup = saved_state(root) / ".hstream-rink-oversized-backup";
    fs::create_directories(oversized_backup / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", oversized_backup / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", oversized_backup / "previous" / "rink_mask_0.png");
    const bool oversized_backup_created =
        ::truncate((oversized_backup / "previous" / "config.yaml").c_str(), 16LL * 1024LL * 1024LL + 1) == 0;
    std::ofstream(oversized_backup / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(oversized_backup / "state") << "PREPARED\n";
    const std::string config_before_oversized_backup = root_config_contents();
    ok &= expect(
        oversized_backup_created && !hm::stitching::is_field_mask_configured(root.string()) &&
            fs::exists(oversized_backup) && root_config_contents() == config_before_oversized_backup,
        "field-mask recovery must reject an oversized backup before deleting the committed generation");
    fs::remove_all(oversized_backup);

    const fs::path aggregate_backup = saved_state(root) / ".hstream-rink-aggregate-backup";
    fs::create_directories(aggregate_backup / "previous");
    std::ofstream(aggregate_backup / "previous" / "config.yaml") << "old: true\n";
    for (const char* name : {"s.png", "rink_mask_0.png", "rink_mask_1.png", "rink_mask_2.png", "rink_mask_3.png"})
      std::ofstream(aggregate_backup / "previous" / name, std::ios::binary);
    const bool aggregate_backup_created =
        ::truncate((aggregate_backup / "previous" / "s.png").c_str(), 512LL * 1024LL * 1024LL) == 0 &&
        ::truncate((aggregate_backup / "previous" / "rink_mask_0.png").c_str(), 128LL * 1024LL * 1024LL) == 0 &&
        ::truncate((aggregate_backup / "previous" / "rink_mask_1.png").c_str(), 128LL * 1024LL * 1024LL) == 0 &&
        ::truncate((aggregate_backup / "previous" / "rink_mask_2.png").c_str(), 128LL * 1024LL * 1024LL) == 0 &&
        ::truncate((aggregate_backup / "previous" / "rink_mask_3.png").c_str(), 128LL * 1024LL * 1024LL) == 0;
    std::ofstream(aggregate_backup / "new-files")
        << "config.yaml\ns.png\nrink_mask_0.png\nrink_mask_1.png\nrink_mask_2.png\nrink_mask_3.png\n";
    std::ofstream(aggregate_backup / "state") << "PREPARED\n";
    const std::string config_before_aggregate_backup = root_config_contents();
    const auto aggregate_backup_read = hm::stitching::load_field_mask(root.string());
    ok &= expect(
        aggregate_backup_created && absl::IsResourceExhausted(aggregate_backup_read.status()) &&
            fs::exists(aggregate_backup) && root_config_contents() == config_before_aggregate_backup,
        "field-mask recovery must reject aggregate oversized rollback sets before staging any restore");
    fs::remove_all(aggregate_backup);

    const fs::path pinned_backup = saved_state(root) / ".hstream-rink-pinned-backup";
    const fs::path pin_marker = root.parent_path() / ("hstream-rink-pin-marker-" + std::to_string(::getpid()));
    const fs::path detached_backup =
        root.parent_path() / ("hstream-rink-detached-backup-" + std::to_string(::getpid()) + ".yaml");
    fs::remove(pin_marker);
    fs::remove(detached_backup);
    fs::create_directories(pinned_backup / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", pinned_backup / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", pinned_backup / "previous" / "rink_mask_0.png");
    std::ofstream(pinned_backup / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(pinned_backup / "state") << "PREPARED\n";
    const std::string pinned_config_contents = root_config_contents();
    std::ofstream(saved_state(root) / "config.yaml", std::ios::out | std::ios::trunc) << "unrelated:\n  keep: false\n";
    std::atomic<bool> backup_replaced{false};
    ::setenv("HM_TEST_RINK_RECOVERY_POST_PIN_MARKER", pin_marker.c_str(), 1);
    ::setenv("HM_TEST_RINK_RECOVERY_POST_PIN_DELAY_MS", "1000", 1);
    std::atomic<bool> pin_marker_seen{false};
    std::string backup_replacement_error;
    std::thread backup_replacer([&]() {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
      while (!fs::exists(pin_marker) && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      pin_marker_seen = fs::exists(pin_marker);
      std::error_code replacement_error;
      fs::rename(pinned_backup / "previous" / "config.yaml", detached_backup, replacement_error);
      if (!replacement_error) {
        std::ofstream(pinned_backup / "previous" / "config.yaml") << "unrelated:\n  keep: replacement\n";
        backup_replaced = true;
      } else
        backup_replacement_error = replacement_error.message();
    });
    const auto pinned_backup_read = hm::stitching::load_field_mask(root.string());
    backup_replacer.join();
    ::unsetenv("HM_TEST_RINK_RECOVERY_POST_PIN_DELAY_MS");
    ::unsetenv("HM_TEST_RINK_RECOVERY_POST_PIN_MARKER");
    if (!backup_replaced || !pinned_backup_read.ok() || fs::exists(pinned_backup) ||
        root_config_contents() != pinned_config_contents) {
      std::cerr << "pinned rink recovery fixture: marker_seen=" << pin_marker_seen << ", replaced=" << backup_replaced
                << ", replace_error=" << backup_replacement_error << ", read=" << pinned_backup_read.status()
                << ", journal_exists=" << fs::exists(pinned_backup)
                << ", config_matches=" << (root_config_contents() == pinned_config_contents) << '\n';
    }
    ok &= expect(
        backup_replaced && pinned_backup_read.ok() && !fs::exists(pinned_backup) &&
            root_config_contents() == pinned_config_contents,
        "rink recovery must restore the bounded backup inodes pinned before a pathname replacement");
    fs::remove(pin_marker);
    fs::remove(detached_backup);

    const fs::path symlinked_manifest = saved_state(root) / ".hstream-rink-symlinked-manifest";
    const fs::path manifest_target = root / "rink-manifest-symlink-target";
    fs::create_directories(symlinked_manifest / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", symlinked_manifest / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", symlinked_manifest / "previous" / "rink_mask_0.png");
    std::ofstream(manifest_target) << "rink_mask_0.png\nconfig.yaml\n";
    fs::create_symlink(manifest_target, symlinked_manifest / "new-files");
    std::ofstream(symlinked_manifest / "state") << "PREPARED\n";
    const std::string config_before_symlinked_manifest = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(symlinked_manifest) &&
            fs::is_symlink(fs::symlink_status(symlinked_manifest / "new-files")) &&
            [&]() {
              std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  config_before_symlinked_manifest;
            }(),
        "rink recovery must reject a symlinked manifest before removing committed artifacts");
    fs::remove_all(symlinked_manifest);
    fs::remove(manifest_target);

    const fs::path symlinked_backup = saved_state(root) / ".hstream-rink-symlinked-backup";
    const fs::path symlinked_backup_target = root / "rink-backup-symlink-target.yaml";
    fs::create_directories(symlinked_backup / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", symlinked_backup_target);
    fs::create_symlink(symlinked_backup_target, symlinked_backup / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", symlinked_backup / "previous" / "rink_mask_0.png");
    std::ofstream(symlinked_backup / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(symlinked_backup / "state") << "PREPARED\n";
    const std::string config_before_symlinked_backup = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(symlinked_backup) &&
            fs::is_symlink(fs::symlink_status(symlinked_backup / "previous" / "config.yaml")) &&
            [&]() {
              std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  config_before_symlinked_backup;
            }(),
        "rink recovery must reject a symlinked backup before mutating the committed profile");
    fs::remove_all(symlinked_backup);
    fs::remove(symlinked_backup_target);

    const fs::path unreadable = saved_state(root) / ".hstream-rink-unreadable";
    fs::create_directories(unreadable / "previous");
    fs::copy_file(saved_state(root) / "config.yaml", unreadable / "previous" / "config.yaml");
    fs::copy_file(saved_state(root) / "rink_mask_0.png", unreadable / "previous" / "rink_mask_0.png");
    std::ofstream(unreadable / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
    std::ofstream(unreadable / "state") << "PREPARED\n";
    const std::string config_before_unreadable_recovery = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    fs::permissions(unreadable / "previous", fs::perms::owner_exec, fs::perm_options::replace);
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(unreadable) &&
            fs::is_regular_file(saved_state(root) / "config.yaml") &&
            [&]() {
              std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
              return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()) ==
                  config_before_unreadable_recovery;
            }(),
        "failed rink backup enumeration must preserve the journal and committed profile");
    fs::permissions(unreadable / "previous", fs::perms::owner_all, fs::perm_options::replace);
    fs::remove_all(unreadable);

    const fs::path malformed = saved_state(root) / ".hstream-rink-malformed";
    fs::create_directories(malformed);
    std::ofstream(malformed / "state") << "PREPARE\n";
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()), "unknown rink transaction state must fail closed");
    ok &= expect(fs::exists(malformed), "unknown rink transaction state must preserve its journal");
    ok &= expect(
        YAML::LoadFile((saved_state(root) / "config.yaml").string())["unrelated"]["keep"].as<bool>(),
        "unknown rink transaction state must not touch the committed profile");
    fs::remove_all(malformed);

    const fs::path multiline = saved_state(root) / ".hstream-rink-multiline";
    fs::create_directories(multiline);
    std::ofstream(multiline / "state") << "PREPARED\n\nCOMMITTED\n";
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()), "multiline rink transaction state must fail closed");
    ok &= expect(fs::exists(multiline), "multiline rink transaction state must preserve its journal");
    ok &= expect(
        fs::is_regular_file(saved_state(root) / "config.yaml"), "multiline rink state must not touch the profile");
    fs::remove_all(multiline);

    const fs::path nonregular = saved_state(root) / ".hstream-rink-nonregular";
    fs::create_directories(nonregular / "state");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()), "non-regular rink transaction state must fail closed");
    ok &= expect(fs::exists(nonregular), "non-regular rink transaction state must preserve its journal");
    fs::remove_all(nonregular);

    const fs::path fifo_state = saved_state(root) / ".hstream-rink-fifo-state";
    fs::create_directories(fifo_state);
    ok &= expect(::mkfifo((fifo_state / "state").c_str(), 0600) == 0, "FIFO transaction-state fixture must be created");
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()) && fs::exists(fifo_state),
        "rink recovery must reject a FIFO state without blocking");
    fs::remove_all(fifo_state);

    const fs::path missing_manifest = saved_state(root) / ".hstream-rink-missing-manifest";
    fs::create_directories(missing_manifest / "previous");
    std::ofstream(missing_manifest / "state") << "PREPARED\n";
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()),
        "prepared rink transaction without a manifest must fail closed");
    ok &= expect(fs::exists(missing_manifest), "missing rink manifest must preserve its journal");
    fs::remove_all(missing_manifest);

    const fs::path malicious = saved_state(root) / ".hstream-rink-malicious";
    fs::create_directories(malicious / "previous");
    std::ofstream(malicious / "state") << "PREPARED\n";
    std::ofstream(malicious / "new-files") << "rink_mask_0.png\nconfig.yaml\n.hstream-rink.lock\n";
    ok &= expect(
        !hm::stitching::is_field_mask_configured(root.string()), "unexpected rink manifest artifact must fail closed");
    ok &= expect(fs::exists(malicious), "invalid rink manifest must preserve its journal");
    ok &= expect(
        fs::is_regular_file(saved_state(root) / "config.yaml"), "invalid rink manifest must not remove profile files");
    fs::remove_all(malicious);

    const fs::path unprepared = saved_state(root) / ".hstream-rink-unprepared";
    fs::create_directories(unprepared);
    std::ofstream(unprepared / "temporary") << "not published\n";
    ok &= expect(
        hm::stitching::is_field_mask_configured(root.string()) && !fs::exists(unprepared),
        "unprepared rink staging without publication metadata must be cleaned");

    const fs::path committed = saved_state(root) / ".hstream-rink-committed";
    fs::create_directories(committed);
    std::ofstream(committed / "state") << "COMMITTED\n";
    ok &= expect(
        hm::stitching::is_field_mask_configured(root.string()) && !fs::exists(committed),
        "committed rink journal must be cleaned without rollback");

    const fs::path rolled_back = saved_state(root) / ".hstream-rink-rolled-back";
    fs::create_directories(rolled_back / "previous");
    std::ofstream(rolled_back / "state") << "ROLLED_BACK\n";
    const std::string config_before_rolled_back_cleanup = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    ok &= expect(
        hm::stitching::is_field_mask_configured(root.string()) && !fs::exists(rolled_back),
        "rolled-back rink journal must be cleanup-only");
    const std::string config_after_rolled_back_cleanup = [&]() {
      std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }();
    ok &= expect(
        config_after_rolled_back_cleanup == config_before_rolled_back_cleanup,
        "rolled-back rink cleanup must not remove the restored generation");

    hm::stitching::RinkProfile replacement_profile = profile;
    replacement_profile.masks[0] = cv::Mat(24, 32, CV_8U, cv::Scalar(255));
    std::atomic<bool> atomic_read_finished{false};
    std::atomic<bool> concurrent_publication_finished{false};
    absl::StatusOr<cv::Mat> atomic_read = absl::UnknownError("field-mask reader did not run");
    absl::Status concurrent_publication = absl::UnknownError("field-mask writer did not run");
    ::setenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS", "150", 1);
    std::thread atomic_reader([&] {
      atomic_read = hm::stitching::load_field_mask(root.string());
      atomic_read_finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    std::thread concurrent_publisher([&] {
      concurrent_publication = hm::stitching::save_rink_profile(root.string(), replacement_profile);
      concurrent_publication_finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    ok &= expect(!atomic_read_finished, "field-mask decode delay must hold the generation read open");
    ok &= expect(
        !concurrent_publication_finished,
        "field-mask publication must wait until validation and decoding release the generation locks");
    atomic_reader.join();
    concurrent_publisher.join();
    ::unsetenv("HM_TEST_FIELD_MASK_PRE_DECODE_DELAY_MS");
    ok &= expect(
        atomic_read.ok() && atomic_read->at<uchar>(0, 0) == 0,
        "an atomic field-mask read must decode the generation that it validated");
    ok &= expect(concurrent_publication.ok(), "waiting field-mask publication must resume after the atomic read");
    const auto replacement_read = hm::stitching::load_field_mask(root.string());
    ok &= expect(
        replacement_read.ok() && replacement_read->at<uchar>(0, 0) == 255,
        "the next field-mask read must observe the concurrently published generation");

    cv::Mat color_mask(24, 32, CV_8UC3, cv::Scalar(0, 64, 255));
    ok &= expect(
        cv::imwrite((saved_state(root) / "rink_mask_0.png").string(), color_mask),
        "color field-mask compatibility test must write its fixture");
    const auto grayscale_read = hm::stitching::load_field_mask(root.string());
    ok &= expect(
        grayscale_read.ok() && grayscale_read->type() == CV_8UC1 && grayscale_read->size() == color_mask.size(),
        "field-mask loading must preserve the previous 8-bit grayscale decode contract");
    ok &= expect(
        hm::stitching::save_rink_profile(root.string(), profile).ok(),
        "field-mask compatibility test must restore the committed profile");

    auto hugin_lock = hm::stitching::HuginProject::RecoverAndLock(root);
    ok &= expect(hugin_lock.ok(), "field-mask lock test must acquire the Hugin artifact lock");
    bool visited = false;
    const auto editor_read = hm::stitching::try_visit_current_field_mask(root.string(), [&](const std::string&) {
      visited = true;
      return absl::OkStatus();
    });
    ok &= expect(absl::IsUnavailable(editor_read) && !visited, "Mask assistance must not wait on a calibration writer");
    std::atomic<bool> field_mask_read_finished{false};
    std::atomic<bool> field_mask_read_result{false};
    std::atomic<bool> field_mask_write_finished{false};
    std::atomic<bool> field_mask_write_result{false};
    std::thread field_mask_reader([&] {
      field_mask_read_result = hm::stitching::is_field_mask_configured(root.string());
      field_mask_read_finished = true;
    });
    std::thread field_mask_writer([&] {
      field_mask_write_result = hm::stitching::save_rink_profile(root.string(), profile).ok();
      field_mask_write_finished = true;
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    ok &= expect(
        !field_mask_read_finished, "field-mask validation must wait for a concurrent Hugin publication to finish");
    ok &= expect(
        !field_mask_write_finished,
        "field-mask publication must wait for a concurrent Hugin generation writer to finish");
    if (hugin_lock.ok())
      hugin_lock->reset();
    field_mask_reader.join();
    field_mask_writer.join();
    ok &= expect(
        hm::stitching::try_visit_current_field_mask(
            root.string(),
            [&](const std::string&) {
              visited = true;
              return absl::OkStatus();
            }).ok() &&
            visited,
        "Mask assistance can pin the released current generation");
    ok &= expect(
        field_mask_read_finished && field_mask_read_result,
        "field-mask validation must resume after the Hugin artifact lock is released");
    ok &= expect(
        field_mask_write_finished && field_mask_write_result,
        "field-mask publication must resume after the Hugin artifact lock is released");
  }
  const YAML::Node monitor_baseline = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  const auto monitor_owner = hm::stitching::current_live_stitched_output_owner_process();
  const auto publish_monitor_epoch = [&](const std::string& generation, const std::string& authorization) {
    auto lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    if (!lock.ok())
      return lock.status();
    YAML::Node config = YAML::Clone(monitor_baseline);
    config["rink"]["stitched_output_pending_generation"] = generation;
    config["rink"]["stitched_output_pending_authorization_id"] = authorization;
    config["rink"]["stitched_output_pending_owner_process"] = *monitor_owner;
    return hm::stitching::publish_game_config(root, YAML::Dump(config) + "\n");
  };
  const absl::Status monitor_successor_published = monitor_owner.ok()
      ? publish_monitor_epoch("monitor-generation-b", "monitor-authorization-b")
      : monitor_owner.status();
  hm::stitching::FieldMaskPublicationAuthorityMonitor authority_monitor;
  const absl::Status monitor_started =
      authority_monitor.Watch(root.string(), "monitor-generation-a", "monitor-authorization-a");
  const absl::Status monitor_predecessor_restored = monitor_owner.ok()
      ? publish_monitor_epoch("monitor-generation-a", "monitor-authorization-a")
      : monitor_owner.status();
  const auto monitor_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!authority_monitor.status().ok() && std::chrono::steady_clock::now() < monitor_deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  const absl::Status monitor_status = authority_monitor.status();
  absl::Status monitor_config_restored = absl::FailedPreconditionError("Monitor config lock unavailable");
  {
    auto lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    if (lock.ok())
      monitor_config_restored = hm::stitching::publish_game_config(root, YAML::Dump(monitor_baseline) + "\n");
  }
  const bool monitor_recovered = monitor_owner.ok() && monitor_successor_published.ok() && monitor_started.ok() &&
      monitor_predecessor_restored.ok() && monitor_status.ok() && monitor_config_restored.ok();
  if (!monitor_recovered) {
    std::cerr << "authority monitor fixture: owner=" << monitor_owner.status()
              << ", successor=" << monitor_successor_published << ", start=" << monitor_started
              << ", restored=" << monitor_predecessor_restored << ", monitor=" << monitor_status
              << ", cleanup=" << monitor_config_restored << '\n';
  }
  ok &= expect(
      monitor_recovered,
      "superseded publication authority must resume through the control-plane monitor after predecessor rollback");

  const absl::Status recovery_epoch_published = monitor_owner.ok()
      ? publish_monitor_epoch("monitor-generation-a", "monitor-authorization-a")
      : monitor_owner.status();
  const fs::path monitor_transaction = saved_state(root) / ".hstream-rink-monitor-recovery";
  std::error_code monitor_fixture_error;
  if (recovery_epoch_published.ok()) {
    fs::create_directories(monitor_transaction / "previous", monitor_fixture_error);
    if (!monitor_fixture_error)
      fs::copy_file(
          saved_state(root) / "config.yaml", monitor_transaction / "previous" / "config.yaml", monitor_fixture_error);
    if (!monitor_fixture_error) {
      fs::copy_file(
          saved_state(root) / "rink_mask_0.png",
          monitor_transaction / "previous" / "rink_mask_0.png",
          monitor_fixture_error);
    }
    if (!monitor_fixture_error) {
      std::ofstream(monitor_transaction / "new-files") << "rink_mask_0.png\nconfig.yaml\n";
      std::ofstream(monitor_transaction / "state") << "PREPARED\n";
      fs::remove(saved_state(root) / "config.yaml", monitor_fixture_error);
    }
    if (!monitor_fixture_error)
      fs::remove(saved_state(root) / "rink_mask_0.png", monitor_fixture_error);
  }
  const bool monitor_fixture_ready = recovery_epoch_published.ok() && !monitor_fixture_error;
  const absl::Status recovery_monitor_started = monitor_fixture_ready
      ? authority_monitor.Watch(root.string(), "monitor-generation-a", "monitor-authorization-a")
      : absl::FailedPreconditionError("Unable to prepare authority-monitor recovery fixture");
  const auto recovery_monitor_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!authority_monitor.status().ok() && std::chrono::steady_clock::now() < recovery_monitor_deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(25));
  const absl::Status recovery_monitor_status = authority_monitor.status();
  const bool monitor_transaction_recovered = recovery_monitor_started.ok() && recovery_monitor_status.ok() &&
      !fs::exists(monitor_transaction) && fs::is_regular_file(saved_state(root) / "config.yaml") &&
      fs::is_regular_file(saved_state(root) / "rink_mask_0.png");
  ok &= expect(
      monitor_fixture_ready && monitor_transaction_recovered,
      "authority monitoring must recover a prepared rink transaction before validating config");
  {
    auto lock = hm::stitching::GameConfigTransactionLock::Acquire(root);
    ok &= expect(
        lock.ok() && hm::stitching::publish_game_config(root, YAML::Dump(monitor_baseline) + "\n").ok(),
        "authority-monitor recovery fixture must restore its baseline config");
  }

  hm::stitching::RinkProfile one_mask = profile;
  one_mask.masks.resize(1);
  status = hm::stitching::save_rink_profile(root.string(), one_mask);
  ok &= expect(status.ok(), "a smaller rink mask generation must persist");
  ok &=
      expect(!fs::exists(saved_state(root) / "rink_mask_1.png"), "obsolete rink masks must be removed transactionally");
  const auto config_bytes = [&]() {
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }();
  for (int invalid_case = 0; invalid_case < 3; ++invalid_case) {
    hm::stitching::RinkProfile invalid = one_mask;
    if (invalid_case == 0)
      invalid.centroid.x = std::numeric_limits<double>::quiet_NaN();
    else if (invalid_case == 1)
      invalid.combined_bbox.width = std::numeric_limits<double>::infinity();
    else
      invalid.scores = {std::numeric_limits<float>::quiet_NaN()};
    ok &= expect(
        !hm::stitching::save_rink_profile(root.string(), invalid).ok(),
        "non-finite rink geometry or scores must not be persisted");
    std::ifstream input(saved_state(root) / "config.yaml", std::ios::binary);
    const std::string after{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    ok &= expect(after == config_bytes, "invalid rink profiles must preserve the committed config generation");
  }
  auto empty_primary = one_mask;
  empty_primary.masks.insert(empty_primary.masks.begin(), cv::Mat::zeros(one_mask.masks.front().size(), CV_8UC1));
  ok &= expect(
      !hm::stitching::save_rink_profile(root.string(), empty_primary).ok(),
      "A secondary detection cannot authorize an empty primary playback mask");
  hm::stitching::RinkProfile maximum_profile = one_mask;
  maximum_profile.masks.assign(hm::stitching::kMaximumRinkTransactionArtifacts - 1, one_mask.masks.front());
  status = hm::stitching::save_rink_profile(root.string(), maximum_profile);
  ok &= expect(status.ok(), "rink profile writer must accept masks plus config at the transaction artifact limit");
  hm::stitching::RinkProfile oversized_profile = maximum_profile;
  oversized_profile.masks.push_back(one_mask.masks.front());
  status = hm::stitching::save_rink_profile(root.string(), oversized_profile);
  ok &= expect(
      absl::IsResourceExhausted(status),
      "rink profile writer must reject masks plus config above the transaction artifact limit");
  status = hm::stitching::save_rink_profile(root.string(), one_mask);
  ok &= expect(status.ok(), "rink profile boundary fixture must compact the prior mask generation");
  hm::stitching::RinkProfile maximum_snapshot_profile = one_mask;
  maximum_snapshot_profile.masks.assign(hm::stitching::kMaximumRinkTransactionArtifacts - 2, one_mask.masks.front());
  const cv::Mat stitched_boundary_image(one_mask.masks.front().size(), CV_8UC3, cv::Scalar(32, 64, 96));
  status = hm::stitching::save_rink_profile_with_stitched_image(
      root.string(), maximum_snapshot_profile, stitched_boundary_image);
  ok &= expect(
      status.ok(),
      "rink profile writer must accept masks, config, and stitched snapshot at the transaction artifact limit");
  maximum_snapshot_profile.masks.push_back(one_mask.masks.front());
  status = hm::stitching::save_rink_profile_with_stitched_image(
      root.string(), maximum_snapshot_profile, stitched_boundary_image);
  ok &= expect(
      absl::IsResourceExhausted(status),
      "rink profile writer must reject masks, config, and stitched snapshot above the artifact limit");
  // No staged PNG is decoded again, so a write that stops short has to fail
  // publication by itself. With files limited to 1 KiB the mask fits and the
  // noisy snapshot does not.
  {
    const auto bytes = [&](const char* name) {
      std::ifstream stream(saved_state(root) / name, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    };
    const std::string mask_before = bytes("rink_mask_0.png"), image_before = bytes("s.png"),
                      config_before = bytes("config.yaml");
    cv::Mat noisy(one_mask.masks.front().size(), CV_8UC3);
    cv::randu(noisy, cv::Scalar::all(0), cv::Scalar::all(256));
    struct rlimit unlimited{};
    ::getrlimit(RLIMIT_FSIZE, &unlimited);
    struct rlimit limited = unlimited;
    limited.rlim_cur = 1024;
    std::signal(SIGXFSZ, SIG_IGN);
    ::setrlimit(RLIMIT_FSIZE, &limited);
    status = hm::stitching::save_rink_profile_with_stitched_image(root.string(), one_mask, noisy);
    ::setrlimit(RLIMIT_FSIZE, &unlimited);
    std::signal(SIGXFSZ, SIG_DFL);
    // The failed publication names s.png, leaves no staging and changes nothing published.
    const auto kept_previous = [&] {
      bool staging_retired = true;
      for (const auto& entry : fs::directory_iterator(saved_state(root)))
        staging_retired &= entry.path().filename().string().find("hstream-rink-") != 0;
      return !status.ok() && status.message().find("s.png") != std::string_view::npos && staging_retired &&
          !mask_before.empty() && bytes("rink_mask_0.png") == mask_before && bytes("s.png") == image_before &&
          bytes("config.yaml") == config_before;
    };
    ok &= expect(
        kept_previous(),
        "a staged image that cannot be written in full must fail publication and keep the previous mask");
    // libpng takes at most a million columns. cv::imwrite returned false for
    // such an image; cv::imencode throws, which must not leave the transaction.
    status = hm::stitching::save_rink_profile_with_stitched_image(
        root.string(), one_mask, cv::Mat(1, 1000001, CV_8UC3, cv::Scalar::all(0)));
    ok &= expect(kept_previous(), "an image the PNG encoder refuses must fail publication and keep the previous mask");
    status = hm::stitching::save_rink_profile_with_stitched_image(root.string(), one_mask, noisy);
    ok &= expect(
        status.ok() &&
            cv::norm(cv::imread((saved_state(root) / "s.png").string(), cv::IMREAD_COLOR), noisy, cv::NORM_INF) == 0,
        "the same publication must succeed once the image can be written");
  }
  profile.masks[1] = cv::Mat(10, 10, CV_8U);
  ok &= expect(!hm::stitching::save_rink_profile(root.string(), profile).ok(), "mixed mask dimensions must fail");
  // Retained selected-frame input is adopted with the exact mask generation,
  // remains portable, and survives a rejected or cancelled successor.
  {
    using namespace hm::stitching;
    const fs::path timed = root / "timed";
    fs::create_directory(timed);
    for (const auto& entry : fs::directory_iterator(saved_state(root))) {
      const std::string name = entry.path().filename().string();
      if (entry.is_regular_file() &&
          (name.find("mapping_") == 0 || name == "hm_project.pto" || name == "autooptimiser_out.pto" ||
           name == "seam_file.png"))
        fs::copy_file(entry.path(), saved_state(timed) / name);
    }
    YAML::Node config;
    config["stitching"]["rink_mask_frame_time"] = "-00:00:01";
    config["stitching"]["post_stitch_rotate_degrees"] = 0.0;
    std::ofstream(saved_state(timed) / "config.yaml") << config;
    std::ofstream(timed / "left.mp4") << "left";
    std::ofstream(timed / "right.mp4") << "right";
    // The uncropped calibration review used a visibly different reference.
    // Only its explicit brush overrides should follow a timed sample.
    cv::Mat crop_review(24, 32, CV_8UC3, cv::Scalar(0, 0, 0));
    crop_review.at<cv::Vec3b>(1, 1)[0] = 255;
    crop_review.at<cv::Vec3b>(12, 16)[0] = 255;
    crop_review.at<cv::Vec3b>(19, 27)[1] = 1;
    ok &= expect(
        cv::imwrite((saved_state(timed) / "panorama_crop_mask.png").string(), crop_review),
        "write the retained crop review and recorded brush edit");
    auto lock = HuginProject::RecoverAndLock(timed);
    auto generation =
        lock.ok() ? HuginProject::GenerationId(timed, **lock) : absl::StatusOr<std::string>(lock.status());
    RinkMaskInputDescription description;
    description.width = 32;
    description.height = 24;
    description.format = "rgba8";
    description.hugin_generation = generation.ok() ? *generation : "invalid";
    auto identity = stitch_artifact_content_identity_locked(saved_state(timed));
    description.hugin_fingerprint = identity.ok() ? identity->fingerprint : std::string(64, 'a');
    description.frame.selection = "-00:00:01";
    description.frame.recording_time_ns = 99000000000ULL;
    description.frame.sources = {{{timed / "left.mp4", 99.0}, {timed / "right.mp4", 99.5}}};
    lock = absl::CancelledError("release lock");
    const RinkMaskInputLimits limits{2147483648ULL, 2214592512ULL};
    const auto row_number_pixels = [](uint32_t first, uint32_t rows, void* pixels, size_t row_bytes) {
      for (uint32_t row = 0; row < rows; ++row)
        std::memset(static_cast<char*>(pixels) + row * row_bytes, first + row, row_bytes);
      return absl::OkStatus();
    };
    auto input = PublishRinkMaskInput(timed, description, limits, row_number_pixels);
    ok &= expect(generation.ok() && input.ok(), "timed fixture must retain its original unrotated pixels");
    if (generation.ok() && input.ok()) {
      description.frame.input_id = input->id;
      auto output = stitched_output_generation_id(*generation, 0.0, 32, 24);
      const auto reader = []() -> absl::StatusOr<cv::Mat> { return cv::Mat(24, 32, CV_8UC3, cv::Scalar(32, 64, 96)); };
      ::setenv("HM_TEST_RINK_FORCE_PROFILE", "1", 1);
      std::string receipt;
      auto published =
          create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, nullptr, &receipt);
      if (!published.ok())
        std::cerr << published << '\n';
      ok &= expect(published.ok(), "timed mask publication adopts the retained input");
      {
        const auto complete = [&] {
          return validate_selected_field_mask(timed.string(), *output, *generation, {}, receipt);
        };
        const auto completion = complete();
        if (!completion.ok())
          std::cerr << completion << '\n';
        ok &= expect(completion.ok(), "Completion must recognize the mask and provenance returned by publication");
        const auto path = saved_state(timed) / "rink_mask_0.png";
        const auto original = saved_state(timed) / "published-mask.png";
        fs::rename(path, original);
        cv::imwrite(path.string(), second);
        ok &= expect(absl::IsAborted(complete()), "Completion must reject another PNG substituted after publication");
        fs::rename(original, path);
      }
      {
        const auto path = saved_state(timed) / "config.yaml";
        const auto original = YAML::LoadFile(path.string());
        auto edited = YAML::Clone(original);
        edited["game"]["stitching"]["frame_offsets"]["left"] = 5.25;
        auto frame = description.frame;
        const auto fingerprint = CalibrationCameraFingerprint(original);
        if (!fingerprint.ok())
          return 1;
        frame.expected_camera_fingerprint = *fingerprint;
        const auto changed = create_field_mask(
            timed.string(),
            [&]() {
              std::ofstream(path) << edited;
              return reader();
            },
            *output,
            {},
            {},
            {},
            frame);
        ok &= expect(
            absl::IsAborted(changed) && YAML::Dump(YAML::LoadFile(path.string())) == YAML::Dump(edited),
            "A camera offset edit during inference must preserve the prior mask and its source record");
        std::ofstream(path) << original;
      }
      // The frame is converted once, whatever a stitched surface downloads to:
      // s.png holds, as 8-bit BGR, what cv::imread(IMREAD_COLOR) made of that
      // frame's PNG.
      {
        cv::Mat bgra(24, 32, CV_8UC4), deep(24, 32, CV_16UC3);
        for (int y = 0; y < bgra.rows; ++y)
          for (int x = 0; x < bgra.cols; ++x) {
            bgra.at<cv::Vec4b>(y, x) = cv::Vec4b(x * 8, y * 10, x + y, x * y);
            deep.at<cv::Vec3w>(y, x) = cv::Vec3w(x * 2047 + y, 65535 - y * 2730, x * y * 85 + 127);
          }
        for (const cv::Mat& downloaded : {bgra, deep}) {
          std::vector<uchar> png;
          const cv::Mat round_trip =
              cv::imencode(".png", downloaded, png) ? cv::imdecode(png, cv::IMREAD_COLOR) : cv::Mat();
          const auto converted = create_field_mask(
              timed.string(),
              [&]() -> absl::StatusOr<cv::Mat> { return downloaded; },
              *output,
              {},
              {},
              {},
              description.frame);
          const cv::Mat saved = cv::imread((saved_state(timed) / "s.png").string(), cv::IMREAD_UNCHANGED);
          ok &= expect(
              converted.ok() && round_trip.type() == CV_8UC3 && saved.type() == CV_8UC3 &&
                  saved.size() == round_trip.size() && cv::norm(saved, round_trip, cv::NORM_INF) == 0,
              downloaded.depth() == CV_16U ? "a 16-bit BGR frame must reach s.png as its PNG round trip"
                                           : "a BGRA frame must reach s.png as its PNG round trip");
        }
      }
      {
        const auto mask_bytes = [&] {
          std::ifstream stream(saved_state(timed) / "rink_mask_0.png", std::ios::binary);
          return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        };
        const std::string first_mask = mask_bytes();
        // The model's session may be created ahead of the call, on another
        // thread. A creator of the test's stands in for the model: it counts
        // its sessions, and a creation can be held until the test lets it go.
        // It can find the GPU without room as the model's session does: while
        // it is created, where it can be held once more, or at inference.
        struct SessionProbe {
          std::mutex mutex;
          std::condition_variable changed;
          bool hold{false};
          bool cpu_fallback{false};
          bool hold_after_fallback{false};
          bool cpu_fallback_at_inference{false};
          int fallbacks{0};
          int started{0};
          int running{0};
          int most_running{0};
          int sessions{0};
          int inferences{0};
          std::thread::id creating_thread;
          std::thread::id releasing_thread;
          std::string creating_thread_name;
        } probe;
        struct Session {
          explicit Session(SessionProbe& counted) : probe(counted) {}
          ~Session() {
            std::lock_guard<std::mutex> lock(probe.mutex);
            --probe.sessions;
            probe.releasing_thread = std::this_thread::get_id();
            probe.changed.notify_all();
          }
          SessionProbe& probe;
        };
        const auto thread_name = [] {
          char name[16] = {};
          ::pthread_getname_np(::pthread_self(), name, sizeof(name));
          return std::string(name);
        };
        const RinkModelPrewarm::Creator create =
            [&probe, thread_name](const std::function<void()>& on_cpu_fallback) -> absl::StatusOr<RinkInference> {
          std::unique_lock<std::mutex> lock(probe.mutex);
          ++probe.started;
          probe.most_running = std::max(probe.most_running, ++probe.running);
          probe.creating_thread = std::this_thread::get_id();
          probe.creating_thread_name = thread_name();
          probe.changed.notify_all();
          // A test that fails to let a creation go fails on what it expects
          // next, half a minute later, instead of never ending.
          probe.changed.wait_for(lock, std::chrono::seconds(30), [&] { return !probe.hold; });
          if (probe.cpu_fallback) {
            on_cpu_fallback();
            ++probe.fallbacks;
            probe.changed.notify_all();
            probe.changed.wait_for(lock, std::chrono::seconds(30), [&] { return !probe.hold_after_fallback; });
          }
          const bool cpu_fallback_at_inference = probe.cpu_fallback_at_inference;
          ++probe.sessions;
          --probe.running;
          probe.changed.notify_all();
          // A rink no other profile of this test draws: columns 8 to 15, rows 6 to 17.
          return RinkInference(
              [session = std::make_shared<Session>(probe), on_cpu_fallback, cpu_fallback_at_inference](
                  const cv::Mat& image, const std::function<bool()>&) -> absl::StatusOr<RinkProfile> {
                {
                  std::lock_guard<std::mutex> counting(session->probe.mutex);
                  ++session->probe.inferences;
                }
                if (cpu_fallback_at_inference)
                  on_cpu_fallback();
                const cv::Rect rink(8, 6, 8, 12);
                RinkProfile found;
                found.masks.push_back(cv::Mat::zeros(image.rows, image.cols, CV_8U));
                found.masks[0](rink).setTo(255);
                found.combined_mask = found.masks[0].clone();
                found.centroid = cv::Point2d(rink.x + rink.width / 2.0, rink.y + rink.height / 2.0);
                found.combined_bbox = cv::Rect2d(rink.x, rink.y, rink.width, rink.height);
                found.scores.push_back(1.0f);
                return found;
              });
        };
        const auto probed = [&probe](int SessionProbe::* count) {
          std::lock_guard<std::mutex> lock(probe.mutex);
          return probe.*count;
        };
        const auto probed_thread = [&probe](std::thread::id SessionProbe::* thread) {
          std::lock_guard<std::mutex> lock(probe.mutex);
          return probe.*thread;
        };
        {
          // Created ahead, taken, used for one inference and released before
          // the mask is published.
          RinkModelPrewarm prewarmed(create);
          prewarmed.Start();
          const bool pending = prewarmed.pending();
          const auto made =
              create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed);
          const cv::Mat mask = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
          ok &= expect(
              made.ok() && pending && !prewarmed.pending() && probed(&SessionProbe::started) == 1 &&
                  probed(&SessionProbe::inferences) == 1 && probed(&SessionProbe::sessions) == 0 &&
                  probed_thread(&SessionProbe::creating_thread) != std::this_thread::get_id() && !mask.empty() &&
                  mask.at<uint8_t>(12, 10) == 255 && mask.at<uint8_t>(12, 20) == 0,
              "a session created ahead must be taken, used for the mask and released");
        }
        {
          // A Stop while the session is still being created. The mask attempt
          // ends at once, giving the session up does not wait for it, and the
          // thread that creates it is the one that drops it.
          {
            std::lock_guard<std::mutex> lock(probe.mutex);
            probe.hold = true;
          }
          // The Stop comes once the frame was read and the attempt has waited
          // for the session for a while: the wait is what sees it.
          std::optional<std::chrono::steady_clock::time_point> read;
          const auto held_reader = [&]() -> absl::StatusOr<cv::Mat> {
            read = std::chrono::steady_clock::now();
            return reader();
          };
          const auto stop_while_waiting = [&] {
            return read && std::chrono::steady_clock::now() - *read > std::chrono::milliseconds(50);
          };
          {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            {
              std::unique_lock<std::mutex> lock(probe.mutex);
              probe.changed.wait(lock, [&] { return probe.running == 1; });
            }
            const auto stopped = create_field_mask(
                timed.string(), held_reader, *output, {}, stop_while_waiting, {}, description.frame, &prewarmed);
            ok &= expect(
                absl::IsCancelled(stopped) && prewarmed.pending() && probed(&SessionProbe::running) == 1,
                "a Stop while the session is being created must end the mask attempt without waiting for it");
            prewarmed.Discard();
            ok &= expect(
                !prewarmed.pending() && probed(&SessionProbe::running) == 1,
                "giving a session up must not wait for its creation");
            // The creation that is still running serves the next attempt:
            // there are never two.
            prewarmed.Start();
            ok &= expect(
                prewarmed.pending() && probed(&SessionProbe::started) == 2 && probed(&SessionProbe::running) == 1,
                "a creation still running must be adopted, not waited for or joined by a second one");
            prewarmed.Discard();
            {
              std::lock_guard<std::mutex> lock(probe.mutex);
              probe.hold = false;
            }
            probe.changed.notify_all();
          }
          ok &= expect(
              probed(&SessionProbe::started) == 2 && probed(&SessionProbe::sessions) == 0 &&
                  probed(&SessionProbe::inferences) == 1 &&
                  probed_thread(&SessionProbe::releasing_thread) == probed_thread(&SessionProbe::creating_thread) &&
                  probed_thread(&SessionProbe::creating_thread) != std::this_thread::get_id(),
              "a session given up during its creation must be dropped by the thread that created it");
          // One given up after its creation goes too, with the call or as soon
          // as its thread has it, while the prewarm lives on. The next attempt
          // gets a session of its own.
          RinkModelPrewarm prewarmed(create);
          prewarmed.Start();
          const auto reached = [&probe](int started, int sessions) {
            std::unique_lock<std::mutex> lock(probe.mutex);
            return probe.changed.wait_for(lock, std::chrono::seconds(30), [&] {
              return probe.started == started && probe.running == 0 && probe.sessions == sessions;
            });
          };
          const bool created = reached(3, 1);
          prewarmed.Discard();
          ok &= expect(
              created && reached(3, 0) && !prewarmed.pending(),
              "a session given up after its creation must be dropped while the prewarm lives on");
          prewarmed.Start();
          auto taken = prewarmed.Take();
          ok &= expect(
              taken.ok() && reached(4, 1) && !prewarmed.pending() &&
                  absl::IsFailedPrecondition(prewarmed.Take().status()),
              "a Start after a session was given up must create one more, to be taken once");
          taken = absl::CancelledError("released");
          ok &= expect(
              reached(4, 0) && probed(&SessionProbe::most_running) == 1,
              "the creations of one prewarm must never run together");
        }
        ok &= expect(probed(&SessionProbe::sessions) == 0, "a session nobody took must not outlive its prewarm");
        // What `run`, and the threads it waits for, write to stdout: it goes to
        // a file meanwhile, and to the test's log afterwards.
        const fs::path stdout_capture = root / "prewarm-stdout.txt";
        const auto read_stdout_capture = [&stdout_capture] {
          std::ifstream stream(stdout_capture, std::ios::binary);
          return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
        };
        const auto written_to_stdout = [&](const std::function<void()>& run) -> std::string {
          std::cout.flush();
          std::fflush(stdout);
          const int console = ::dup(STDOUT_FILENO);
          const int file = ::open(stdout_capture.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
          if (console < 0 || file < 0 || ::dup2(file, STDOUT_FILENO) < 0)
            return "stdout could not be captured";
          ::close(file);
          run();
          std::cout.flush();
          std::fflush(stdout);
          ::dup2(console, STDOUT_FILENO);
          ::close(console);
          const std::string written = read_stdout_capture();
          std::cout << written << std::flush;
          return written;
        };
        {
          // The creation runs on a thread with a name of its own, which the
          // thread that starts it does not take. A prewarm that ends while the
          // creation is still running waits for it and says so first; one
          // with nothing running says nothing.
          const std::string waiting = "Waiting for the rink model's session";
          const std::string test_thread = thread_name();
          {
            std::lock_guard<std::mutex> lock(probe.mutex);
            probe.hold = true;
          }
          std::thread release;
          const std::string held = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            {
              std::unique_lock<std::mutex> lock(probe.mutex);
              probe.changed.wait(lock, [&] { return probe.running == 1; });
            }
            // The creation is let go when the line is out, or after five
            // seconds without one.
            release = std::thread([&] {
              const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
              while (read_stdout_capture().find(waiting) == std::string::npos &&
                     std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
              {
                std::lock_guard<std::mutex> lock(probe.mutex);
                probe.hold = false;
              }
              probe.changed.notify_all();
            });
          });
          if (release.joinable())
            release.join();
          const std::string idle = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            (void)prewarmed.Take();
          });
          std::string creating_thread;
          {
            std::lock_guard<std::mutex> lock(probe.mutex);
            creating_thread = probe.creating_thread_name;
          }
          ok &= expect(
              creating_thread == "rink-session" && thread_name() == test_thread && test_thread != "rink-session",
              "a session must be created on a thread named for it, and the thread that started it keeps its name");
          ok &= expect(
              held.find(waiting) != std::string::npos && idle.find(waiting) == std::string::npos &&
                  probed(&SessionProbe::sessions) == 0,
              "a prewarm that ends during a creation must say that it waits for it, and only then");
        }
        {
          // A session that finds the GPU without room says so in a progress
          // record, and the readers of those take the last one for the state
          // of the run. The record is therefore written by the attempt that
          // takes the session, before its inference, and never by a creation
          // whose attempt has ended: that attempt's outcome stays the last.
          const std::string notice = "stage=rink-mask status=started message=GPU memory exhausted";
          const std::string taking = "step=rink-session-wait ";
          const std::string inferred = "step=rink-infer ";
          const auto count = [](const std::string& text, const std::string& what) {
            size_t found = 0;
            for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1))
              ++found;
            return found;
          };
          const auto set_probe = [&probe](bool SessionProbe::* flag, bool value) {
            {
              std::lock_guard<std::mutex> lock(probe.mutex);
              probe.*flag = value;
            }
            probe.changed.notify_all();
          };
          const auto wait_for_probe = [&probe](const std::function<bool()>& reached) {
            std::unique_lock<std::mutex> lock(probe.mutex);
            return probe.changed.wait_for(lock, std::chrono::seconds(30), reached);
          };
          set_probe(&SessionProbe::cpu_fallback, true);
          // Given up while it is created; the GPU's limit comes after that.
          set_probe(&SessionProbe::hold, true);
          int fallbacks = probed(&SessionProbe::fallbacks);
          const std::string given_up = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            wait_for_probe([&] { return probe.running == 1; });
            prewarmed.Discard();
            set_probe(&SessionProbe::hold, false);
          });
          ok &= expect(
              probed(&SessionProbe::fallbacks) == fallbacks + 1 && count(given_up, notice) == 0,
              "a creation given up before it finds the GPU without room must not report it");
          // Created on the CPU, and given up without being used.
          int started = probed(&SessionProbe::started);
          const std::string unused = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            wait_for_probe([&] { return probe.started == started + 1 && probe.running == 0; });
            prewarmed.Discard();
          });
          ok &= expect(
              probed(&SessionProbe::fallbacks) == fallbacks + 2 && count(unused, notice) == 0,
              "a session that went to the CPU and was never used must not report it");
          // Taken: the attempt reports it as it takes the session.
          absl::Status made;
          const std::string taken = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            made = create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed);
          });
          ok &= expect(
              made.ok() && count(taken, notice) == 1 && count(taken, taking) == 1 &&
                  taken.find(notice) < taken.find(taking),
              "a session that went to the CPU must have it reported once by the attempt that takes it");
          // Given up by one attempt, on the CPU before the next one adopts it:
          // the record is the adopting attempt's.
          const std::string next_attempt = "test: the next attempt begins";
          set_probe(&SessionProbe::hold, true);
          set_probe(&SessionProbe::hold_after_fallback, true);
          fallbacks = probed(&SessionProbe::fallbacks);
          started = probed(&SessionProbe::started);
          const std::string adopted = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            wait_for_probe([&] { return probe.running == 1; });
            prewarmed.Discard();
            set_probe(&SessionProbe::hold, false);
            wait_for_probe([&] { return probe.fallbacks == fallbacks + 1; });
            std::cout << next_attempt << '\n' << std::flush;
            prewarmed.Start();
            set_probe(&SessionProbe::hold_after_fallback, false);
            made = create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed);
          });
          ok &= expect(
              made.ok() && probed(&SessionProbe::started) == started + 1 && count(adopted, notice) == 1 &&
                  count(adopted, taking) == 1 && adopted.find(next_attempt) < adopted.find(notice) &&
                  adopted.find(notice) < adopted.find(taking),
              "an adopted creation that went to the CPU must have it reported by the attempt that takes it");
          // The GPU runs out at inference instead: reported there, at once.
          set_probe(&SessionProbe::cpu_fallback, false);
          set_probe(&SessionProbe::cpu_fallback_at_inference, true);
          const std::string at_inference = written_to_stdout([&] {
            RinkModelPrewarm prewarmed(create);
            prewarmed.Start();
            made = create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed);
          });
          set_probe(&SessionProbe::cpu_fallback_at_inference, false);
          ok &= expect(
              made.ok() && count(at_inference, notice) == 1 && count(at_inference, taking) == 1 &&
                  count(at_inference, inferred) == 1 && at_inference.find(taking) < at_inference.find(notice) &&
                  at_inference.find(notice) < at_inference.find(inferred),
              "a session that goes to the CPU at inference must report it during that inference");
          ok &= expect(probed(&SessionProbe::sessions) == 0, "the sessions of these attempts must all be released");
        }
        // The forced profile's session is a stand-in created the same way, and
        // publishes the forced mask again.
        {
          RinkModelPrewarm prewarmed;
          prewarmed.Start();
          ok &= expect(
              create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed).ok() &&
                  !prewarmed.pending() && !first_mask.empty() && mask_bytes() == first_mask,
              "a mask made with a prewarmed model handle must publish the same mask");
        }
        // A session that cannot be created fails the mask the same way whether
        // or not it was started ahead, and the published mask stays.
        ::unsetenv("HM_TEST_RINK_FORCE_PROFILE");
        ::setenv("HM_RINK_ONNX_MODEL", (timed / "missing.onnx").c_str(), 1);
        const auto direct = create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame);
        absl::Status ahead;
        {
          RinkModelPrewarm prewarmed;
          prewarmed.Start();
          ahead = create_field_mask(timed.string(), reader, *output, {}, {}, {}, description.frame, &prewarmed);
        }
        {
          RinkModelPrewarm never_taken;
          never_taken.Start();
        }
        ::unsetenv("HM_RINK_ONNX_MODEL");
        ::setenv("HM_TEST_RINK_FORCE_PROFILE", "1", 1);
        ok &= expect(
            absl::IsNotFound(direct) && absl::IsNotFound(ahead) && direct.message() == ahead.message() &&
                mask_bytes() == first_mask,
            "a model that cannot be loaded must fail a prewarmed mask as it fails any other");
      }
      const auto sampled_mask = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
      const auto sampled_frame = YAML::LoadFile((saved_state(timed) / "config.yaml").string())["rink"]["mask_frame"];
      ok &= expect(
          !sampled_mask.empty() && sampled_mask.at<uint8_t>(1, 1) == 0 && sampled_mask.at<uint8_t>(12, 16) == 255 &&
              sampled_mask.at<uint8_t>(19, 27) == 0 &&
              sampled_frame["recording_time_ns"].as<uint64_t>() == *description.frame.recording_time_ns &&
              !sampled_frame["manually_reviewed"].as<bool>(false),
          "timed inference must use the selected frame, replay brush edits, and keep its provenance");
      ::setenv("HSTREAM_RINK_MASK_PAINT_FLOW", "1", 1);
      auto review = [&](std::string reply, bool saved, cv::Mat* preview = nullptr) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        auto cancelled = [&]() {
          for (const auto& entry : fs::directory_iterator(saved_state(timed))) {
            if (entry.path().filename().string().find("hstream-field-mask-input-") != 0 ||
                !fs::exists(entry.path() / "paint-preview.png"))
              continue;
            const auto response = entry.path() / ".rink-mask-paint-response";
            if (!fs::exists(response)) {
              if (preview)
                *preview = cv::imread((entry.path() / "paint-preview.png").string());
              std::ofstream(response) << reply;
            }
          }
          return std::chrono::steady_clock::now() > deadline;
        };
        const auto status = saved
            ? review_saved_field_mask(timed.string(), {}, cancelled)
            : create_field_mask(timed.string(), reader, *output, {}, cancelled, {}, description.frame);
        if (!status.ok())
          std::cerr << status << '\n';
        return status.ok();
      };
      auto corners = [&] {
        const cv::Mat pixels = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
        return std::make_pair(pixels.at<unsigned char>(0, 0), pixels.at<unsigned char>(23, 31));
      };
      ok &= expect(
          !is_field_mask_configured_for_stitching_config(timed.string(), 0, 0.0),
          "enabling review on an existing automatic mask should request a review");
      ok &= expect(
          review("1 0 0\n5 26 23 31 23\n", true) && corners() == std::make_pair<uint8_t, uint8_t>(255, 255),
          "saved Program review adds a dot and a wide stroke to the original mask");
      const auto brush_path = saved_state(timed) / kRinkMaskPaintArtifact;
      const auto saved_strokes = cv::imread(brush_path.string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          !saved_strokes.empty() && saved_strokes.at<uint8_t>(0, 0) == 2 && saved_strokes.at<uint8_t>(12, 12) == 0,
          "The saved playback review must retain its exact stroke overrides independently of detected ice");
      ok &= expect(
          is_field_mask_configured_for_stitching_config(timed.string(), 0, 0.0) &&
              review_saved_field_mask(timed.string(), {}, [] { return true; }).ok(),
          "replaying a reviewed generation must not prompt again");
      ok &= expect(
          review("3 0 0\n", false) && corners() == std::make_pair<uint8_t, uint8_t>(255, 0),
          "fresh inference must discard all strokes from the previous detection");
      // Move one pixel of detected ice to a corner. Equal area still changes the bounds and centroid.
      ok &= expect(review("-1 4 4\n1 0 0\n", false), "publish a mixed paint and erase draft");
      const auto edited = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
      const auto edited_rink = YAML::LoadFile((saved_state(timed) / "config.yaml").string())["rink"];
      const auto expected_center = rink_contour_centroid({edited});
      ok &= expect(
          edited.at<uint8_t>(4, 4) == 0 && edited.at<uint8_t>(0, 0) == 255 &&
              edited_rink["ice_contours_combined_bbox"].as<std::vector<int>>() == std::vector<int>({0, 0, 28, 20}) &&
              edited_rink["ice_contours_mask_centroid"].as<std::vector<double>>() ==
                  std::vector<double>({expected_center.x, expected_center.y}),
          "equal-area edits must publish their actual geometry");
      ok &= expect(
          review("-5 4 4 27 4\n1 4 4\n1 0 0\n-1 0 0\n-3 10 12 22 12\n", false), "publish overlapping strokes in order");
      const auto ordered = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          ordered.at<uint8_t>(4, 4) == 255 && ordered.at<uint8_t>(4, 12) == 0 && ordered.at<uint8_t>(0, 0) == 0,
          "erase removes detected and newly painted ice; a later paint restores ice");
      ok &= expect(
          ordered.at<uint8_t>(10, 16) == 255 && ordered.at<uint8_t>(11, 16) == 0 && ordered.at<uint8_t>(13, 16) == 0 &&
              ordered.at<uint8_t>(14, 16) == 255 && ordered.at<uint8_t>(12, 8) == 255 &&
              ordered.at<uint8_t>(12, 9) == 0 && ordered.at<uint8_t>(12, 23) == 0 && ordered.at<uint8_t>(12, 24) == 255,
          "a three-pixel eraser clears exactly three rows and retains its round caps");
      ok &= expect(
          review("keep\n", false) && corners() == std::make_pair<uint8_t, uint8_t>(0, 0),
          "keeping a new detection publishes only the detected ice");
      ok &=
          expect(!fs::exists(brush_path), "Publishing a fresh profile without strokes retires its old brush artifact");
      const auto config_path = saved_state(timed) / "config.yaml";
      const auto original = YAML::LoadFile(config_path.string());
      const auto centroid = original["rink"]["ice_contours_mask_centroid"].as<std::vector<double>>();
      auto legacy = YAML::Clone(original);
      legacy["stitching"]["rink_mask_frame_time"] = "auto";
      legacy["rink"]["mask_frame"] = YAML::Load("{selection: auto}");
      legacy["rink"].remove("stitched_output_persisted_rotation_degrees");
      legacy["rink"]["stitched_output_generation"] = *stitched_output_generation_id(*generation, 0.0);
      std::ofstream(config_path) << legacy;
      ok &= expect(review("1 12 12\n", true), "review a legacy automatic mask without optional source metadata");
      const auto reviewed = YAML::LoadFile(config_path.string());
      ok &= expect(
          reviewed["rink"]["stitched_output_generation"].as<std::string>() == *output &&
              reviewed["rink"]["ice_contours_mask_centroid"].as<std::vector<double>>() == centroid,
          "a stroke on existing ice must preserve the original centroid and migrate legacy geometry");
      std::ofstream(config_path) << original;
      const auto mask_before_cancel =
          cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          !review("-128 12 12\n", false) && YAML::Dump(YAML::LoadFile(config_path.string())) == YAML::Dump(original) &&
              cv::norm(
                  mask_before_cancel,
                  cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE),
                  cv::NORM_INF) == 0,
          "erasing the entire rink must preserve the last published mask and geometry");

      // The preview and playback use layer zero. Secondary-only pixels still contribute to the combined geometry.
      auto layered = YAML::Clone(original);
      layered["rink"]["mask_frame"]["manually_reviewed"] = false;
      layered["rink"]["ice_contours_mask_count"] = 2;
      std::ofstream(config_path) << layered;
      cv::Mat second_mask = mask_before_cancel.clone();
      second_mask.at<uint8_t>(0, 0) = 255;
      second_mask.at<uint8_t>(0, 1) = 255;
      const auto second_path = saved_state(timed) / "rink_mask_1.png";
      ok &= expect(cv::imwrite(second_path.string(), second_mask), "write the second detected ice layer");
      ok &= expect(
          !review("-32 16 12\n", true) &&
              cv::norm(second_mask, cv::imread(second_path.string(), cv::IMREAD_GRAYSCALE), cv::NORM_INF) == 0,
          "secondary-only ice cannot make an empty playback mask valid");
      cv::Mat preview;
      ok &= expect(review("-1 0 0\n-1 12 12\n1 12 12\n", true, &preview), "review overlapping saved detection layers");
      const auto second_edited = cv::imread(second_path.string(), cv::IMREAD_GRAYSCALE);
      const auto playback_mask = load_field_mask(timed.string(), *output);
      ok &= expect(
          second_edited.at<uint8_t>(0, 0) == 0 && second_edited.at<uint8_t>(12, 12) == 0 && playback_mask.ok() &&
              playback_mask->at<uint8_t>(12, 12) == 255 && second_edited.at<uint8_t>(12, 13) == 255,
          "erase removes ice from all layers and repaint restores only the new brush mark");
      ok &= expect(
          !preview.empty() && preview.at<cv::Vec3b>(0, 1) == cv::Vec3b(32, 64, 96) &&
              preview.at<cv::Vec3b>(12, 12) != preview.at<cv::Vec3b>(0, 1) && second_edited.at<uint8_t>(0, 1) == 255 &&
              playback_mask.ok() && playback_mask->at<uint8_t>(0, 1) == 0,
          "the editor shows exactly the mask used by playback even with secondary-only ice");
      fs::remove(second_path);
      std::ofstream(config_path) << original;
      const auto cancelled = create_field_mask(
          timed.string(),
          reader,
          *output,
          {},
          [&] {
            for (const auto& entry : fs::directory_iterator(saved_state(timed)))
              if (entry.is_directory() && fs::exists(entry.path() / "paint-preview.png"))
                return true;
            return false;
          },
          {},
          description.frame);
      ok &= expect(
          absl::IsCancelled(cancelled) && YAML::Dump(YAML::LoadFile(config_path.string())) == YAML::Dump(original) &&
              cv::countNonZero(
                  mask_before_cancel !=
                  cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE)) == 0,
          "cancelling an open editor preserves the last published mask and configuration");
      // Another detection may start while an operator is still painting. It must be
      // able to acquire the artifact lock and retire the first response even on identical input.
      fs::path old_directory;
      std::atomic<bool> waiting{false}, stop_waiting{false};
      auto old = std::async(std::launch::async, [&] {
        return create_field_mask(
            timed.string(),
            reader,
            *output,
            {},
            [&] {
              if (!waiting) {
                for (const auto& entry : fs::directory_iterator(saved_state(timed))) {
                  if (entry.path().filename().string().find("hstream-field-mask-input-") == 0 &&
                      fs::exists(entry.path() / "paint-preview.png")) {
                    old_directory = entry.path();
                    waiting = true;
                    break;
                  }
                }
              }
              return stop_waiting.load();
            },
            {},
            description.frame);
      });
      const auto wait_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
      while (!waiting && std::chrono::steady_clock::now() < wait_deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      if (waiting) {
        // This write belongs to the new directory only. An earlier prompt stays unanswered.
        auto replacement = create_field_mask(
            timed.string(),
            reader,
            *output,
            {},
            [&] {
              for (const auto& entry : fs::directory_iterator(saved_state(timed))) {
                if (entry.path() == old_directory)
                  continue;
                const auto token = entry.path() / "review-token";
                std::error_code error;
                if (fs::equivalent(token, saved_state(timed) / ".rink-mask-paint-current", error) &&
                    fs::exists(entry.path() / "paint-preview.png") &&
                    !fs::exists(entry.path() / ".rink-mask-paint-response"))
                  std::ofstream(entry.path() / ".rink-mask-paint-response") << "keep\n";
              }
              return std::chrono::steady_clock::now() > wait_deadline + std::chrono::seconds(10);
            },
            {},
            description.frame);
        ok &= expect(replacement.ok(), "new detection publishes while an old editor is open");
      }
      stop_waiting = true;
      ok &= expect(waiting && absl::IsAborted(old.get()), "superseded editor cannot publish over a new detection");
      ::unsetenv("HSTREAM_RINK_MASK_PAINT_FLOW");
      const auto inventory = YAML::LoadFile((saved_state(timed) / "manifest.json").string());
      bool inventory_current = true;
      for (const auto& entry : inventory["files"]) {
        const auto relative = entry["path"].as<std::string>();
        inventory_current &=
            fs::exists(timed / relative) && relative.find("hstream-field-mask-input-") == std::string::npos;
      }
      ok &= expect(inventory_current, "completed mask inventory must exclude its retired inference scratch files");
      auto adopted = YAML::LoadFile((saved_state(timed) / "config.yaml").string());
      ok &= expect(
          adopted["rink"]["mask_frame"]["input_id"].as<std::string>("") == input->id &&
              LoadRinkMaskInputForConfig(timed, adopted, *generation, description.hugin_fingerprint, 32, 24).ok(),
          "published input reference validates against exact frame and Hugin generation");
      const std::string before = YAML::Dump(adopted);
      auto wrong_description = description;
      wrong_description.hugin_fingerprint = std::string(64, 'b');
      auto wrong_input = PublishRinkMaskInput(timed, wrong_description, limits, row_number_pixels);
      ok &= expect(wrong_input.ok(), "wrong-fingerprint fixture must be a structurally valid immutable bundle");
      if (wrong_input.ok()) {
        auto wrong_frame = description.frame;
        wrong_frame.input_id = wrong_input->id;
        ok &= expect(
            !create_field_mask(timed.string(), reader, *output, {}, {}, {}, wrong_frame).ok(),
            "publication must reject the wrong Hugin content fingerprint");
        auto wrong_config = YAML::Clone(adopted);
        wrong_config["rink"]["mask_frame"]["input_id"] = wrong_input->id;
        ok &= expect(
            !LoadRinkMaskInputForConfig(timed, wrong_config, *generation, description.hugin_fingerprint, 32, 24).ok(),
            "reuse rejects the wrong Hugin content fingerprint");
      }
      auto invalid_frame = description.frame;
      invalid_frame.recording_time_ns = 1;
      ok &= expect(
          !create_field_mask(timed.string(), reader, *output, {}, {}, {}, invalid_frame).ok(),
          "a different sampled position cannot claim retained pixels");
      ok &= expect(
          YAML::Dump(YAML::LoadFile((saved_state(timed) / "config.yaml").string())) == before,
          "rejected input adoption preserves committed mask and provenance");
      ok &= expect(
          absl::IsCancelled(create_field_mask(
              timed.string(), reader, *output, {}, [] { return true; }, {}, description.frame)),
          "cancelled successor preserves retained evidence");
      // Cancel after inference, first while the retained input is verified and
      // then after rollback files are staged. Neither may adopt new artifacts.
      const auto read_bytes = [](const fs::path& path) {
        std::ifstream stream(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
      };
      const std::string prior_config = read_bytes(saved_state(timed) / "config.yaml");
      const std::string prior_mask = read_bytes(saved_state(timed) / "rink_mask_0.png");
      const std::string prior_image = read_bytes(saved_state(timed) / "s.png");
      for (const std::string& staged_artifact : {std::string("s.png"), std::string("new-files")}) {
        bool observed_staging = false;
        const auto stop_when_staged = [&] {
          for (const auto& entry : fs::directory_iterator(saved_state(timed))) {
            if (entry.path().filename().string().find("hstream-rink-") == 0 &&
                fs::exists(entry.path() / staged_artifact)) {
              observed_staging = true;
              return true;
            }
          }
          return false;
        };
        const auto stopped =
            create_field_mask(timed.string(), reader, *output, {}, stop_when_staged, {}, description.frame);
        ok &= expect(observed_staging && absl::IsCancelled(stopped), "Stop must reach mask publication staging");
        if (staged_artifact == "s.png")
          ok &= expect(
              stopped.message() == "Rink-mask input operation cancelled",
              "publication must forward Stop into the retained-input checksum");
        ok &= expect(
            read_bytes(saved_state(timed) / "config.yaml") == prior_config &&
                read_bytes(saved_state(timed) / "rink_mask_0.png") == prior_mask &&
                read_bytes(saved_state(timed) / "s.png") == prior_image,
            "Stop during publication must preserve exact committed config, mask and panorama bytes");
        for (const auto& entry : fs::directory_iterator(saved_state(timed)))
          ok &= expect(
              entry.path().filename().string().find("hstream-rink-") != 0,
              "cancelled publication must retire its private staging directory");
      }
      ok &= expect(
          InspectRinkMaskInput(timed, input->id, limits).ok(), "prior evidence survives rejection and cancellation");
      auto stale = LoadRinkMaskInputForConfig(
          timed, adopted, "different-Hugin-generation", description.hugin_fingerprint, 32, 24);
      ok &= expect(!stale.ok(), "changed mapping cannot reuse selected-frame evidence");
      adopted["stitching"]["rink_mask_frame_time"] = "00:00:04";
      ok &= expect(
          !LoadRinkMaskInputForConfig(timed, adopted, *generation, description.hugin_fingerprint, 32, 24).ok(),
          "changed frame selection cannot reuse selected-frame evidence");
      adopted["stitching"]["rink_mask_frame_time"] = "auto";
      std::ofstream(config_path) << adopted;
      auto automatic = create_field_mask(timed.string(), reader, *output);
      const auto automatic_mask = cv::imread((saved_state(timed) / "rink_mask_0.png").string(), cv::IMREAD_GRAYSCALE);
      ok &= expect(
          automatic.ok() && !automatic_mask.empty() && automatic_mask.at<uint8_t>(1, 1) == 0 &&
              automatic_mask.at<uint8_t>(12, 16) == 255 && automatic_mask.at<uint8_t>(12, 17) == 255 &&
              automatic_mask.at<uint8_t>(19, 27) == 0,
          "automatic playback inference preserves the primary mask instead of using crop-only ice");
      ::unsetenv("HM_TEST_RINK_FORCE_PROFILE");
    }
  }
  fs::remove_all(root);
  return ok ? 0 : 1;
}
