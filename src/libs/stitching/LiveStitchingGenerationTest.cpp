#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"

#include <yaml-cpp/yaml.h>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>
#include <tiffio.h>
#include <unistd.h>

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

void write_config(const std::filesystem::path& path, const std::string& generation) {
  YAML::Node config(YAML::NodeType::Map);
  config["unrelated"] = "preserved";
  config["rink"]["stitched_output_generation"] = generation;
  config["rink"]["scoreboard"]["perspective_polygon"] = std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}};
  std::ofstream(path) << config << '\n';
}

bool write_mapping_tiff(const std::filesystem::path& path, uint32_t width, uint32_t height, float x_position) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 8);
  TIFFSetField(tiff, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_ROWSPERSTRIP, height);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  std::vector<uint8_t> row(width, 0);
  bool ok = true;
  for (uint32_t y = 0; y < height; ++y)
    ok = ok && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  TIFFClose(tiff);
  return ok;
}

absl::StatusOr<std::string> create_hugin_generation(const std::filesystem::path& root) {
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"}) {
    std::ofstream(saved_state(root) / name) << name << '\n';
  }
  if (!write_mapping_tiff(saved_state(root) / "mapping_0000.tif", 64, 32, 0.0f) ||
      !write_mapping_tiff(saved_state(root) / "mapping_0001.tif", 64, 32, 32.0f)) {
    return absl::InternalError("Unable to write mapping TIFF fixtures");
  }
  const cv::Mat remap(32, 64, CV_16U, cv::Scalar(0));
  for (const char* name : {
           "mapping_0000_x.tif",
           "mapping_0000_y.tif",
           "mapping_0001_x.tif",
           "mapping_0001_y.tif",
       }) {
    if (!cv::imwrite((saved_state(root) / name).string(), remap))
      return absl::InternalError("Unable to write remap TIFF fixtures");
  }
  cv::Mat seam(32, 96, CV_8U, cv::Scalar(0));
  seam.colRange(48, seam.cols).setTo(255);
  if (!cv::imwrite((saved_state(root) / "seam_file.png").string(), seam))
    return absl::InternalError("Unable to write seam fixture");
  auto lock = hm::stitching::lock_canvas_constraint_artifacts(root);
  if (!lock.ok())
    return lock.status();
  return hm::stitching::stitch_artifact_generation_id_locked(root);
}

} // namespace

int main() {
  namespace fs = std::filesystem;
  bool ok = true;
  const fs::path root = fs::temp_directory_path() / ("live-stitching-generation-test-" + std::to_string(::getpid()));
  fs::create_directories(root);

  const auto current_hugin_generation = create_hugin_generation(root);
  ok &= expect(current_hugin_generation.ok(), "live generation fixture must publish identifiable Hugin artifacts");
  if (!current_hugin_generation.ok()) {
    fs::remove_all(root);
    return 1;
  }
  const std::string hugin_generation = *current_hugin_generation;
  const std::string generation = "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(hugin_generation.size()) +
      "\n" + hugin_generation + "post-stitch-rotate-degrees:0\noutput-size:320x180\n";
  const std::string rotated_generation =
      "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(hugin_generation.size()) + "\n" + hugin_generation +
      "post-stitch-rotate-degrees:9.25\noutput-size:320x180\n";
  write_config(saved_state(root) / "config.yaml", generation);

  ok &= expect(
      hm::stitching::validate_live_output_epoch(root.string(), {0.0, "", "1,2,3,4,5,6,7,8"}, hugin_generation).ok(),
      "an unchanged epoch may preserve the exact current scoreboard without authorization");
  ok &= expect(
      absl::IsAborted(
          hm::stitching::validate_live_output_epoch(root.string(), {2.0, "", "0,0,0,0,0,0,0,0"}, hugin_generation)),
      "a changed output epoch requires a pending authorization");
  const auto authorize = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-a");
  YAML::Node config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      authorize.ok() && authorize->pending_generation == rotated_generation &&
          config["unrelated"].as<std::string>() == "preserved" &&
          config["rink"]["stitched_output_generation"].as<std::string>() == generation &&
          config["rink"]["stitched_output_pending_generation"].as<std::string>() == rotated_generation &&
          config["rink"]["scoreboard"]["perspective_polygon"].IsDefined(),
      "authorization must preserve generation bytes and defer active scoreboard invalidation");

  ok &= expect(
      hm::stitching::validate_live_output_epoch(root.string(), {9.25, "auth-a", "0,0,0,0,0,0,0,0"}, hugin_generation)
          .ok(),
      "a foreign runtime may accept the exact authorized loaded output epoch");
  ok &= expect(
      absl::IsAborted(
          hm::stitching::validate_live_output_epoch(
              root.string(), {9.25, "auth-a", "0,0,0,0,0,0,0,0"}, "different-loaded-generation")),
      "a live epoch cannot target a replaced runtime calibration");
  ok &= expect(
      absl::IsAborted(
          hm::stitching::validate_live_output_epoch(
              root.string(), {9.25, "auth-stale", "0,0,0,0,0,0,0,0"}, hugin_generation)),
      "a foreign runtime must reject a stale authorization ID");
  ok &= expect(
      absl::IsAborted(
          hm::stitching::validate_live_output_epoch(
              root.string(), {9.25, "auth-a", "1,2,3,4,5,6,7,8"}, hugin_generation)),
      "rotation and scoreboard invalidation must apply together");
  const auto restore = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 0.0, "auth-restore");
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      restore.ok() && restore->pending_generation == generation &&
          restore->scoreboard_property_value == "1,2,3,4,5,6,7,8" &&
          config["rink"]["stitched_output_pending_generation"].as<std::string>() == generation &&
          config["rink"]["scoreboard"]["perspective_polygon"].IsDefined() &&
          absl::IsAborted(
              hm::stitching::commit_live_stitched_output_rotation(
                  root.string(), rotated_generation, authorize->authorization_id)),
      "a superseded rotation commit must fail without deleting completed-generation scoreboard geometry");

  const auto restore_rollback = restore.ok()
      ? hm::stitching::rollback_live_stitched_output_rotation(
            root.string(), restore->pending_generation, restore->authorization_id)
      : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(restore.status());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      restore_rollback.ok() && restore_rollback->has_value() &&
          (*restore_rollback)->authorization_id == authorize->authorization_id &&
          config["rink"]["stitched_output_pending_generation"].as<std::string>() == rotated_generation,
      "rejecting a return to the completed generation must restore its pending predecessor");

  const auto restore_again =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 0.0, "auth-restore-again");
  const auto restore_commit = restore_again.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), restore_again->pending_generation, restore_again->authorization_id)
      : restore_again.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      restore_commit.ok() && !config["rink"]["stitched_output_pending_generation"].IsDefined(),
      "committing a return to the completed generation must retire pending producer authority");

  const auto reauthorize = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-b");
  const auto commit = reauthorize.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), reauthorize->pending_generation, reauthorize->authorization_id)
      : reauthorize.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      reauthorize.ok() && reauthorize->pending_generation == rotated_generation && commit.ok() &&
          config["rink"]["stitched_output_pending_generation"].as<std::string>() == rotated_generation &&
          config["rink"]["scoreboard"]["perspective_polygon"].IsNull(),
      "the current exact pending generation must invalidate scoreboard geometry while retaining producer authority");

  const auto return_after_commit =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 0.0, "auth-return-after-commit");
  const auto return_after_commit_status = return_after_commit.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), return_after_commit->pending_generation, return_after_commit->authorization_id)
      : return_after_commit.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      return_after_commit.ok() && return_after_commit->scoreboard_property_value == "1,2,3,4,5,6,7,8" &&
          return_after_commit_status.ok() &&
          config["rink"]["scoreboard"]["perspective_polygon"].as<std::vector<std::vector<int>>>() ==
              std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}},
      "returning to the completed generation must restore its persisted scoreboard polygon");

  const auto producer_authorization =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-producer");
  const auto producer_commit = producer_authorization.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), producer_authorization->pending_generation, producer_authorization->authorization_id)
      : producer_authorization.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(producer_authorization.ok() && producer_commit.ok(), "producer publication fixture must be authorized");
  config["rink"]["stitched_output_generation"] = rotated_generation;
  config["rink"].remove("stitched_output_pending_generation");
  config["rink"].remove("stitched_output_pending_authorization_id");
  config["rink"].remove("stitched_output_pending_owner_process");
  config["rink"].remove("stitched_output_pending_previous_generation");
  config["rink"].remove("stitched_output_pending_previous_authorization_id");
  config["rink"].remove("stitched_output_pending_previous_owner_process");
  config["rink"].remove("stitched_output_pending_completed_scoreboard_polygon");
  config["rink"]["scoreboard"]["perspective_polygon"] =
      std::vector<std::vector<int>>{{9, 10}, {11, 12}, {13, 14}, {15, 16}};
  std::ofstream(saved_state(root) / "config.yaml") << config << '\n';
  const absl::Status committed_again =
      hm::stitching::commit_live_stitched_output_rotation(root.string(), rotated_generation, "auth-producer");
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      committed_again.ok() && config["rink"]["scoreboard"]["perspective_polygon"].IsDefined(),
      "an acknowledgement after exact producer publication must not delete newer scoreboard geometry");

  write_config(saved_state(root) / "config.yaml", generation);
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  config["rink"]["scoreboard"]["perspective_polygon"] = std::vector<std::vector<int>>{{0, 0}, {0, 0}, {0, 0}, {0, 0}};
  config["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"] = "1,2,3,4,5,6,7,8";
  std::ofstream(saved_state(root) / "config.yaml") << config << '\n';
  const auto disabled_scoreboard =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-disabled");
  const auto disabled_scoreboard_commit = disabled_scoreboard.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), disabled_scoreboard->pending_generation, disabled_scoreboard->authorization_id)
      : disabled_scoreboard.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      disabled_scoreboard.ok() && !disabled_scoreboard->pending_generation.empty() && disabled_scoreboard_commit.ok() &&
          config["rink"]["scoreboard"]["perspective_polygon"].IsSequence() &&
          config["rink"]["scoreboard"]["perspective_polygon"].size() == 4 &&
          !config["pipeline"]["hmplaycropper"]["scoreboard-perspective-polygon"].IsDefined(),
      "live rotation must preserve the scoreboard-disabled sentinel");

  write_config(saved_state(root) / "config.yaml", generation);
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
  std::ofstream(saved_state(root) / "config.yaml") << config << '\n';
  const auto null_scoreboard =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-null-scoreboard");
  const auto null_scoreboard_commit = null_scoreboard.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), null_scoreboard->pending_generation, null_scoreboard->authorization_id)
      : null_scoreboard.status();
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      null_scoreboard.ok() && null_scoreboard->scoreboard_property_value == "0,0,0,0,0,0,0,0" &&
          null_scoreboard_commit.ok() && config["rink"]["scoreboard"]["perspective_polygon"].IsNull(),
      "live rotation must preserve an explicit null scoreboard configuration");

  write_config(saved_state(root) / "config.yaml", generation);
  const auto accepted_before_shutdown =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-shutdown");
  const auto accepted_before_shutdown_commit = accepted_before_shutdown.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), accepted_before_shutdown->pending_generation, accepted_before_shutdown->authorization_id)
      : accepted_before_shutdown.status();
  const auto shutdown_rollback = accepted_before_shutdown.ok()
      ? hm::stitching::rollback_live_stitched_output_rotation(
            root.string(), accepted_before_shutdown->pending_generation, accepted_before_shutdown->authorization_id)
      : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(
            accepted_before_shutdown.status());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      accepted_before_shutdown.ok() && accepted_before_shutdown_commit.ok() && shutdown_rollback.ok() &&
          !shutdown_rollback->has_value() && !config["rink"]["stitched_output_pending_generation"].IsDefined() &&
          config["rink"]["scoreboard"]["perspective_polygon"].as<std::vector<std::vector<int>>>() ==
              std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}},
      "shutdown after runtime acceptance must restore the completed scoreboard polygon");

  write_config(saved_state(root) / "config.yaml", generation);
  const auto crash_authorization =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-crash-recovery");
  const auto crash_commit = crash_authorization.ok()
      ? hm::stitching::commit_live_stitched_output_rotation(
            root.string(), crash_authorization->pending_generation, crash_authorization->authorization_id)
      : crash_authorization.status();
  const auto live_reconciliation = hm::stitching::reconcile_inactive_live_stitched_output_authorization(root.string());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  config["rink"]["stitched_output_pending_owner_process"] = "999999999:1:dead-linux-boot";
  std::ofstream(saved_state(root) / "config.yaml") << config << '\n';
  const auto crash_reconciliation = hm::stitching::reconcile_inactive_live_stitched_output_authorization(root.string());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      crash_authorization.ok() && crash_commit.ok() && live_reconciliation.ok() && !*live_reconciliation &&
          crash_reconciliation.ok() && *crash_reconciliation &&
          !config["rink"]["stitched_output_pending_generation"].IsDefined() &&
          !config["rink"]["stitched_output_pending_authorization_id"].IsDefined() &&
          !config["rink"]["stitched_output_pending_completed_scoreboard_polygon"].IsDefined() &&
          config["rink"]["scoreboard"]["perspective_polygon"].as<std::vector<std::vector<int>>>() ==
              std::vector<std::vector<int>>{{1, 2}, {3, 4}, {5, 6}, {7, 8}},
      "startup reconciliation must restore completed scoreboard geometry after its live owner crashes");

  write_config(saved_state(root) / "config.yaml", generation);
  const auto older = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-older");
  const auto newer = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-newer");
  const auto cancel_older = older.ok()
      ? hm::stitching::rollback_live_stitched_output_rotation(
            root.string(), older->pending_generation, older->authorization_id)
      : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(older.status());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  const std::string newer_generation = newer.ok() ? newer->pending_generation : std::string{};
  const bool older_cancel_preserved_newer = absl::IsAborted(cancel_older.status()) && !newer_generation.empty() &&
      config["rink"]["stitched_output_pending_generation"].as<std::string>() == newer_generation &&
      config["rink"]["scoreboard"]["perspective_polygon"].IsDefined();
  const auto cancel_newer = newer.ok()
      ? hm::stitching::rollback_live_stitched_output_rotation(root.string(), newer_generation, newer->authorization_id)
      : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(newer.status());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      older.ok() && newer.ok() && older_cancel_preserved_newer && cancel_newer.ok() && cancel_newer->has_value() &&
          (*cancel_newer)->pending_generation == older->pending_generation &&
          config["rink"]["stitched_output_pending_generation"].as<std::string>() == older->pending_generation &&
          config["rink"]["scoreboard"]["perspective_polygon"].IsDefined(),
      "exact rollback must preserve a newer authorization and restore its predecessor");

  const auto back_to_older =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-older-2");
  const auto delayed_older_rollback = hm::stitching::rollback_live_stitched_output_rotation(
      root.string(), older->pending_generation, older->authorization_id);
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      back_to_older.ok() && absl::IsAborted(delayed_older_rollback.status()) &&
          config["rink"]["stitched_output_pending_authorization_id"].as<std::string>() == "auth-older-2",
      "a delayed B1 rollback must not remove a B2 authorization for the same generation");

  const std::string legacy_generation =
      "hstream-stitched-output-v1\nhugin-bytes:1\nh"
      "post-stitch-rotate-degrees:0\n";
  write_config(saved_state(root) / "config.yaml", legacy_generation);
  const auto legacy = hm::stitching::authorize_live_stitched_output_rotation(root.string(), 1.0, "auth-legacy");
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      absl::IsFailedPrecondition(legacy.status()) &&
          config["rink"]["stitched_output_generation"].as<std::string>() == legacy_generation &&
          !config["rink"]["stitched_output_pending_generation"].IsDefined(),
      "dimensionless generations must not create an inexact live authorization");

  const auto non_finite =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), std::nan(""), "auth-invalid");
  ok &= expect(absl::IsInvalidArgument(non_finite.status()), "non-finite live rotations must be rejected");

  write_config(saved_state(root) / "config.yaml", generation);
  const auto scoreboard_race =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 4.0, "auth-scoreboard-race");
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  const std::vector<std::vector<int>> newer_scoreboard_polygon = {{20, 21}, {22, 23}, {24, 25}, {26, 27}};
  config["rink"]["scoreboard"]["perspective_polygon"] = newer_scoreboard_polygon;
  std::ofstream(saved_state(root) / "config.yaml") << config << '\n';
  const auto scoreboard_race_rollback = scoreboard_race.ok()
      ? hm::stitching::rollback_live_stitched_output_rotation(
            root.string(), scoreboard_race->pending_generation, scoreboard_race->authorization_id)
      : absl::StatusOr<std::optional<hm::stitching::LiveStitchedOutputAuthorization>>(scoreboard_race.status());
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      scoreboard_race_rollback.ok() &&
          config["rink"]["scoreboard"]["perspective_polygon"].as<std::vector<std::vector<int>>>() ==
              newer_scoreboard_polygon,
      "authorization rollback must preserve newer scoreboard geometry");

  write_config(saved_state(root) / "config.yaml", generation);
  std::ofstream(saved_state(root) / "hm_project.pto", std::ios::app) << "new generation\n";
  const auto stale_hugin =
      hm::stitching::authorize_live_stitched_output_rotation(root.string(), 9.25, "auth-stale-hugin");
  config = YAML::LoadFile((saved_state(root) / "config.yaml").string());
  ok &= expect(
      absl::IsAborted(stale_hugin.status()) && !config["rink"]["stitched_output_pending_generation"].IsDefined(),
      "live authorization must reject a persisted generation from replaced Hugin artifacts");

  const fs::path recovery_root = root.string() + "-recovery";
  fs::remove_all(recovery_root);
  fs::create_directories(recovery_root);
  const auto recovery_hugin_generation = create_hugin_generation(recovery_root);
  const std::string recovery_generation = recovery_hugin_generation.ok()
      ? "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(recovery_hugin_generation->size()) + "\n" +
          *recovery_hugin_generation + "post-stitch-rotate-degrees:0\noutput-size:320x180\n"
      : std::string();
  if (recovery_hugin_generation.ok()) {
    write_config(saved_state(recovery_root) / "config.yaml", recovery_generation);
    YAML::Node legacy_recovery = YAML::LoadFile((saved_state(recovery_root) / "config.yaml").string());
    legacy_recovery["rink"]["stitched_output_pending_generation"] = "legacy-pending-generation";
    legacy_recovery["rink"]["stitched_output_pending_completed_scoreboard_polygon"] =
        YAML::Clone(legacy_recovery["rink"]["scoreboard"]["perspective_polygon"]);
    legacy_recovery["rink"]["scoreboard"].remove("perspective_polygon");
    std::ofstream(saved_state(recovery_root) / "config.yaml") << legacy_recovery << '\n';
    const auto legacy_reconciliation =
        hm::stitching::reconcile_inactive_live_stitched_output_authorization(recovery_root.string());
    legacy_recovery = YAML::LoadFile((saved_state(recovery_root) / "config.yaml").string());
    ok &= expect(
        legacy_reconciliation.ok() && *legacy_reconciliation &&
            !legacy_recovery["rink"]["stitched_output_pending_generation"].IsDefined() &&
            legacy_recovery["rink"]["scoreboard"]["perspective_polygon"].IsSequence(),
        "startup reconciliation must retire generation-only legacy state and restore proven completed geometry");

    write_config(saved_state(recovery_root) / "config.yaml", recovery_generation);
    const auto replaced_artifact_authorization =
        hm::stitching::authorize_live_stitched_output_rotation(recovery_root.string(), 4.0, "auth-replaced-artifact");
    const auto replaced_artifact_commit = replaced_artifact_authorization.ok()
        ? hm::stitching::commit_live_stitched_output_rotation(
              recovery_root.string(),
              replaced_artifact_authorization->pending_generation,
              replaced_artifact_authorization->authorization_id)
        : replaced_artifact_authorization.status();
    YAML::Node replaced_artifact_config = YAML::LoadFile((saved_state(recovery_root) / "config.yaml").string());
    replaced_artifact_config["rink"]["stitched_output_pending_owner_process"] = "999999999:1:dead-linux-boot";
    std::ofstream(saved_state(recovery_root) / "config.yaml") << replaced_artifact_config << '\n';
    std::ofstream(saved_state(recovery_root) / "hm_project.pto", std::ios::app) << "replacement generation\n";
    const auto replaced_artifact_reconciliation =
        hm::stitching::reconcile_inactive_live_stitched_output_authorization(recovery_root.string());
    replaced_artifact_config = YAML::LoadFile((saved_state(recovery_root) / "config.yaml").string());
    ok &= expect(
        replaced_artifact_authorization.ok() && replaced_artifact_commit.ok() &&
            replaced_artifact_reconciliation.ok() && *replaced_artifact_reconciliation &&
            !replaced_artifact_config["rink"]["stitched_output_pending_generation"].IsDefined() &&
            replaced_artifact_config["rink"]["scoreboard"]["perspective_polygon"].IsNull(),
        "startup reconciliation must discard saved geometry when current Hugin artifacts were replaced");
  }
  ok &= expect(recovery_hugin_generation.ok(), "recovery fixtures must publish identifiable Hugin artifacts");

  const fs::path stage_root = root / "saved-rotation";
  fs::create_directories(stage_root);
  const auto stage_hugin = create_hugin_generation(stage_root);
  ok &= expect(stage_hugin.ok(), "saved rotation fixtures must have exact Hugin artifacts");
  if (stage_hugin.ok()) {
    const std::string source = "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(stage_hugin->size()) + "\n" +
        *stage_hugin + "post-stitch-rotate-degrees:0\noutput-size:320x180\n";
    write_config(saved_state(stage_root) / "config.yaml", source);
    YAML::Node staged_config = YAML::LoadFile((saved_state(stage_root) / "config.yaml").string());
    staged_config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
    staged_config["stitching"]["post_stitch_rotate_degrees"] = YAML::Node(YAML::NodeType::Null);
    staged_config["pipeline"]["hmstitcher"]["post-stitch-rotate-degrees"] = 0.0;
    for (const char* bag : {"", "properties", "private-properties"}) {
      auto stitcher = *bag ? staged_config["pipeline"]["hmstitcher"][bag] : staged_config["pipeline"]["hmstitcher"];
      auto cropper =
          *bag ? staged_config["pipeline"]["hmplaycropper"][bag] : staged_config["pipeline"]["hmplaycropper"];
      for (const char* key : {"post-stitch-rotate-degrees", "post_stitch_rotate_degrees"})
        stitcher[key] = 0.0;
      for (const char* key : {"scoreboard-perspective-polygon", "scoreboard_perspective_polygon"})
        cropper[key] = "1,2,3,4,5,6,7,8";
      stitcher["unrelated-value"] = 23;
    }
    staged_config["rink"]["stitched_output_persisted_rotation_degrees"] = 0.0;
    staged_config["rink"]["mask_frame"] = 7;
    std::ofstream(saved_state(stage_root) / "config.yaml") << staged_config << '\n';
    const auto read_bytes = [](const fs::path& path) {
      std::ifstream input(path);
      return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    };
    const std::string original_config = read_bytes(saved_state(stage_root) / "config.yaml");
    const auto unchanged = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), source, 0.0);
    ok &= expect(
        unchanged.ok() && !unchanged->changed && read_bytes(saved_state(stage_root) / "config.yaml") == original_config,
        "an unchanged saved rotation must preserve literal null and all original bytes");
    const auto stale = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), source + "stale", 5.0);
    ok &= expect(
        !stale.ok() && read_bytes(saved_state(stage_root) / "config.yaml") == original_config,
        "a stale source cannot alter private calibration config");
    const auto authorization = hm::stitching::authorize_live_stitched_output_rotation(stage_root.string(), 4.0, "live");
    const std::string authorized_config = read_bytes(saved_state(stage_root) / "config.yaml");
    const auto pending = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), source, 9.25);
    ok &= expect(
        authorization.ok() && absl::IsFailedPrecondition(pending.status()) &&
            read_bytes(saved_state(stage_root) / "config.yaml") == authorized_config,
        "private staging must never adopt process-bound live authorization");
    std::ofstream(saved_state(stage_root) / "config.yaml") << original_config;
    std::ofstream(saved_state(stage_root) / "rink_mask_0.png") << "old downstream mask";
    std::ofstream(saved_state(stage_root) / "s.png") << "old downstream panorama";
    const auto staged = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), source, 9.25);
    staged_config = YAML::LoadFile((saved_state(stage_root) / "config.yaml").string());
    const auto hugin_after = [&]() {
      auto lock = hm::stitching::lock_canvas_constraint_artifacts(stage_root);
      return hm::stitching::stitch_artifact_generation_id_locked(stage_root);
    }();
    ok &= expect(
        staged.ok() && staged->changed && staged->source_generation == source &&
            staged->hugin_generation == *stage_hugin && hugin_after.ok() && *hugin_after == *stage_hugin &&
            staged_config["stitching"]["post_stitch_rotate_degrees"].as<double>() == 9.25 &&
            !staged_config["rink"]["stitched_output_generation"].IsDefined() &&
            !staged_config["rink"]["stitched_output_persisted_rotation_degrees"].IsDefined() &&
            !staged_config["pipeline"]["hmstitcher"]["post-stitch-rotate-degrees"].IsDefined() &&
            staged_config["rink"]["scoreboard"]["perspective_polygon"].IsNull() &&
            staged_config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "complete" &&
            staged_config["hstream_ui"]["stitching_calibration"]["rink_mask_status"].as<std::string>() == "pending" &&
            !fs::exists(saved_state(stage_root) / "rink_mask_0.png") && !fs::exists(saved_state(stage_root) / "s.png"),
        "saved rotation must retain exact Hugin inputs while retiring output, mask and scoreboard state");
    for (const char* bag : {"", "properties", "private-properties"}) {
      const auto stitcher =
          *bag ? staged_config["pipeline"]["hmstitcher"][bag] : staged_config["pipeline"]["hmstitcher"];
      const auto cropper =
          *bag ? staged_config["pipeline"]["hmplaycropper"][bag] : staged_config["pipeline"]["hmplaycropper"];
      ok &= expect(
          !stitcher["post-stitch-rotate-degrees"].IsDefined() && !stitcher["post_stitch_rotate_degrees"].IsDefined() &&
              !cropper["scoreboard-perspective-polygon"].IsDefined() &&
              !cropper["scoreboard_perspective_polygon"].IsDefined() && stitcher["unrelated-value"].as<int>() == 23,
          "saved rotation must retire every typed/generic/private alias without removing unrelated settings");
    }
    // The publication of a turned output's rink mask removes the seven keys of the authorization and leaves the
    // record that the rotation retired saved scoreboard corners. The controls staging admits that record; this
    // staging goes on refusing it with every other key of the family. A game that holds it is a turned one: its
    // saved output is of the turned rotation and its config still has the angle from before the turn. This
    // staging decides `changed` by the saved output's rotation, so a request for the turned angle would be
    // unchanged, nothing would be written, and the launch would play the old angle.
    const std::string retired = "stitched_output_pending_scoreboard_polygon_invalidated";
    const std::string adopted = "Saved rotation cannot adopt a pending live authorization";
    const std::string turned = "hstream-stitched-output-v1\nhugin-bytes:" + std::to_string(stage_hugin->size()) + "\n" +
        *stage_hugin + "post-stitch-rotate-degrees:-3\noutput-size:320x180\n";
    // A game of `output` that holds these keys of the family and no scoreboard corners, as it stands on disk.
    const auto holding = [&](const std::string& output, const std::vector<std::string>& keys) {
      YAML::Node config = YAML::Load(original_config);
      config["rink"]["stitched_output_generation"] = output;
      config["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
      for (const std::string& key : keys)
        config["rink"][key] = key == retired ? YAML::Node(true) : YAML::Node(std::string("another-process"));
      std::ofstream(saved_state(stage_root) / "config.yaml") << config << '\n';
      return read_bytes(saved_state(stage_root) / "config.yaml");
    };
    const auto refused = [&](const std::string& output, const std::vector<std::string>& keys, double degrees) {
      const std::string held = holding(output, keys);
      const auto result = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), output, degrees);
      return absl::IsFailedPrecondition(result.status()) && result.status().message() == adopted &&
          read_bytes(saved_state(stage_root) / "config.yaml") == held;
    };
    // The turned game itself, asked for the turned angle: without the refusal this is "unchanged".
    const std::string turned_config = holding(turned, {});
    const auto turned_unrecorded =
        hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), turned, -3.0);
    ok &= expect(
        turned_unrecorded.ok() && !turned_unrecorded->changed &&
            read_bytes(saved_state(stage_root) / "config.yaml") == turned_config,
        "the fixture of a turned game must be one that this staging takes as unchanged at the turned angle");
    ok &= expect(
        refused(turned, {retired}, -3.0),
        "saved rotation staging must refuse a turned game that holds the record of retired scoreboard corners");
    ok &= expect(
        refused(source, {retired}, 0.0) && refused(source, {retired}, 9.25),
        "saved rotation staging must refuse the record of retired scoreboard corners at any angle");
    for (const std::string key :
         {"stitched_output_pending_generation",
          "stitched_output_pending_authorization_id",
          "stitched_output_pending_owner_process",
          "stitched_output_pending_previous_generation",
          "stitched_output_pending_previous_authorization_id",
          "stitched_output_pending_previous_owner_process",
          "stitched_output_pending_completed_scoreboard_polygon",
          "stitched_output_pending_unknown"}) {
      ok &= expect(
          refused(source, {key}, 9.25) && refused(source, {retired, key}, 9.25),
          ("saved rotation staging must refuse every pending stitched-output key: " + key).c_str());
    }
    std::ofstream(saved_state(stage_root) / "config.yaml") << original_config;
    std::ofstream(saved_state(stage_root) / "hm_project.pto", std::ios::app) << "replacement";
    const auto changed_hugin = hm::stitching::stage_saved_stitched_output_rotation(stage_root.string(), source, 9.25);
    ok &= expect(
        absl::IsAborted(changed_hugin.status()) &&
            read_bytes(saved_state(stage_root) / "config.yaml") == original_config,
        "saved rotation must reject changed Hugin files before publishing config");
  }

  std::error_code ignored;
  fs::remove_all(root, ignored);
  fs::remove_all(recovery_root, ignored);
  return ok ? 0 : 1;
}
