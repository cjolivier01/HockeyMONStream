#include "hstream/src/libs/program/ProgramCalibration.h"

#include <cstdlib>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/stitching/GameConfig.h"
#include "src/libs/common/testdata/Yaml11FrameTimes.h"

namespace {
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
struct Directory {
  std::filesystem::path path;
  Directory() {
    char name[] = "/tmp/hstream-program-calibration-XXXXXX";
    Check(mkdtemp(name) != nullptr, "Cannot create calibration fixture");
    path = name;
  }
  ~Directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};
} // namespace

int main() {
  using hm::program::ProgramCalibrationRequest;
  using hm::program::ValidateLockedProgramCalibration;
  using hm::program::ValidateProgramCalibrationSelection;
  try {
    const auto saved = YAML::Load(
        "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
        "stitching: {stitch_frame_time: '00:03:39.000'}\n"
        "hstream_ui: {stitching_calibration: {invalidation_id: original, status: complete}}\n");
    const ProgramCalibrationRequest requested{"00:03:39", "original"};
    const auto original = YAML::Dump(saved);
    Check(ValidateProgramCalibrationSelection(saved, requested).ok(), "Equivalent reference spellings differ");
    Check(ValidateProgramCalibrationSelection(saved, {"219", "original"}).ok(), "Seconds reference differs");
    auto inherited = YAML::Clone(saved);
    inherited["stitching"].remove("stitch_frame_time");
    auto claim = inherited["hstream_ui"]["stitching_calibration"]["backend_generation"];
    claim["invalidation_id"] = "original";
    claim["stitch_frame_time"] = "00:03:39";
    Check(ValidateProgramCalibrationSelection(inherited, requested).ok(), "Inherited solve reference was unavailable");
    claim["invalidation_id"] = "old";
    Check(!ValidateProgramCalibrationSelection(inherited, requested).ok(), "Stale solve supplied its reference");
    claim["invalidation_id"] = "original";
    inherited["stitching"]["stitch_frame_time"] = "00:01:00";
    Check(!ValidateProgramCalibrationSelection(inherited, requested).ok(), "Conflicting game reference accepted");
    // The web service's YAML writer leaves a claim's plain HH:MM:SS.mmm as a number: seconds with float
    // noise, or an integer from ten hours on. A launch that asks for the time native bound still matches.
    for (const auto& row : hm::testdata::kYaml11FrameTimes) {
      auto rewritten = YAML::Clone(inherited);
      rewritten["stitching"].remove("stitch_frame_time");
      rewritten["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] =
          YAML::Load(row.left);
      Check(
          ValidateProgramCalibrationSelection(rewritten, {row.written, "original"}).ok(),
          std::string("A claim's reference the web service's writer left as ") + row.left + " differs from " +
              row.written + " (" + row.kind + ")");
    }
    auto finer = YAML::Clone(inherited);
    finer["stitching"].remove("stitch_frame_time");
    for (const auto* left : {"61.0289999995", "61.02900000001", "61.02900000000006", "1:01.028999999999996"}) {
      finer["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = YAML::Load(left);
      Check(
          !ValidateProgramCalibrationSelection(finer, {"00:01:01.029", "original"}).ok(),
          "A claim finer than a millisecond accepted");
    }
    // Float noise is read of a number of seconds alone. After a colon it is no reference, whichever time a
    // launch asks for, and neither is a negative zero.
    struct Refused {
      const char* claim;
      const char* asked;
    };
    for (const Refused& row :
         {Refused{"1:01.028999999999996", "00:00:01.029"},
          Refused{"1:01.028999999999996", "00:01:01.029"},
          Refused{"-0.00000000000000001", "00:00:00"}}) {
      finer["hstream_ui"]["stitching_calibration"]["backend_generation"]["stitch_frame_time"] = YAML::Load(row.claim);
      Check(
          !ValidateProgramCalibrationSelection(finer, {row.asked, "original"}).ok(),
          std::string("The claim ") + row.claim + " is no reference, but a launch asking for " + row.asked +
              " was matched to it");
    }
    auto fractional = YAML::Clone(saved);
    fractional["stitching"]["stitch_frame_time"] = "00:03:39.125";
    Check(
        ValidateProgramCalibrationSelection(fractional, {"219.125", "original"}).ok(), "Fractional reference differs");
    Check(!ValidateProgramCalibrationSelection(fractional, requested).ok(), "Different reference accepted");
    fractional["stitching"]["stitch_frame_time"] = "00:01:02.099";
    for (const auto* time : {"62.099", "01:02.099", "00:01:02.0990000000"})
      Check(ValidateProgramCalibrationSelection(fractional, {time, "original"}).ok(), "Decimal reference differs");
    for (const auto* time : {"62.098999999", "62.099000001", "62.0990000001"})
      Check(!ValidateProgramCalibrationSelection(fractional, {time, "original"}).ok(), "Distinct reference accepted");
    fractional["stitching"]["stitch_frame_time"] = "-00:01:02.099";
    for (const auto* time : {"-62.099", "-01:02.099", "-00:01:02.0990000000"})
      Check(ValidateProgramCalibrationSelection(fractional, {time, "original"}).ok(), "End-relative reference differs");
    for (const auto* time : {"62.099", "-62.098999999", "-62.099000001", "--62.099", "-0"})
      Check(
          !ValidateProgramCalibrationSelection(fractional, {time, "original"}).ok(),
          "Distinct end-relative reference accepted");
    for (const auto* time : {"", "bad", "nan", "1e50", "0:0:0:219", "219.", "0::219", "9223372036.854775808"})
      Check(!ValidateProgramCalibrationSelection(saved, {time, "original"}).ok(), "Invalid reference accepted");
    auto boundary = YAML::Clone(saved);
    boundary["stitching"]["stitch_frame_time"] = "9223372036.854775807";
    Check(
        ValidateProgramCalibrationSelection(boundary, {"2562047:47:16.854775807", "original"}).ok(),
        "Largest representable reference differs");
    for (const auto* owner : {"", "replacement"})
      Check(!ValidateProgramCalibrationSelection(saved, {"219", owner}).ok(), "Wrong owner accepted");
    auto pending = YAML::Clone(saved);
    pending["hstream_ui"]["stitching_calibration"]["status"] = "pending";
    Check(!ValidateProgramCalibrationSelection(pending, requested).ok(), "Pending calibration accepted");
    // A cleanup records what it did to a pending calibration's artifacts. Pending is refused with the
    // record or without it.
    for (const bool cleaned : {false, true}) {
      pending["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = cleaned;
      Check(!ValidateProgramCalibrationSelection(pending, requested).ok(), "Pending calibration with a cleanup record");
    }
    // The solver commits a solve as complete and leaves that record set, and a later rink mask pass may
    // leave it too. The status decides: such a calibration is the completed revision that was asked for.
    for (const auto* mask : {"pending", "complete"}) {
      auto solved = YAML::Clone(saved);
      solved["hstream_ui"]["stitching_calibration"]["artifacts_invalidated"] = true;
      solved["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = mask;
      Check(
          ValidateProgramCalibrationSelection(solved, requested).ok(),
          "A completed calibration that kept its cleanup record was refused");
      Check(
          !ValidateProgramCalibrationSelection(solved, {"219", "replacement"}).ok(),
          "A completed calibration that kept its cleanup record was accepted for another owner");
    }
    Check(!ValidateProgramCalibrationSelection(YAML::Node(), requested).ok(), "Missing calibration accepted");
    Check(YAML::Dump(saved) == original, "Validation mutated the launch snapshot");

    Directory game;
    const auto publish = [&](const YAML::Node& config) {
      auto lock = hm::stitching::GameConfigTransactionLock::Acquire(game.path);
      Check(lock.ok(), lock.status().ToString());
      const auto status = hm::stitching::publish_game_config(game.path, YAML::Dump(config));
      Check(status.ok(), status.ToString());
    };
    publish(saved);
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game.path);
      Check(artifacts.ok(), artifacts.status().ToString());
      Check(
          ValidateLockedProgramCalibration(game.path, requested, **artifacts, "original-maps").ok(),
          "Current owner was rejected");
    }
    // A same-owner camera edit can arrive before the restart reloads config or
    // while the restarted reader and models are opening, before the maps load.
    auto restart = requested;
    const auto fingerprint = hm::stitching::CalibrationCameraFingerprint(saved);
    Check(fingerprint.ok(), fingerprint.status().ToString());
    restart.restart = ProgramCalibrationRequest::Restart{*fingerprint, "original-maps"};
    Check(ValidateProgramCalibrationSelection(saved, restart).ok(), "The calibrated cameras failed restart");
    auto edited = YAML::Clone(saved);
    edited["game"]["stitching"]["frame_offsets"]["left"] = 1;
    publish(edited);
    Check(absl::IsAborted(ValidateProgramCalibrationSelection(edited, restart)), "Restart used an edited camera");
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game.path);
      Check(artifacts.ok(), artifacts.status().ToString());
      Check(
          absl::IsAborted(ValidateLockedProgramCalibration(game.path, restart, **artifacts, "original-maps")),
          "Camera edit passed the restart's locked artifact check");
      Check(
          ValidateLockedProgramCalibration(game.path, requested, **artifacts, "original-maps").ok(),
          "A separate playback acquired the previous run's camera pin");
    }
    publish(saved);
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game.path);
      Check(artifacts.ok(), artifacts.status().ToString());
      Check(
          ValidateLockedProgramCalibration(game.path, restart, **artifacts, "original-maps").ok(),
          "The completed maps failed restart");
      Check(
          absl::IsAborted(ValidateLockedProgramCalibration(game.path, restart, **artifacts, "replacement-maps")),
          "Restart admitted replacement maps for the same owner and cameras");
    }
    // The source/model setup interval can contain another completed solve.
    // The old launch snapshot still passes, but the artifact-loading boundary
    // must reject that stale request using the current locked configuration.
    auto replaced = YAML::Clone(saved);
    replaced["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "replacement";
    publish(replaced);
    Check(ValidateProgramCalibrationSelection(saved, requested).ok(), "Launch snapshot changed during replacement");
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game.path);
      Check(artifacts.ok(), artifacts.status().ToString());
      Check(
          !ValidateLockedProgramCalibration(game.path, requested, **artifacts, "original-maps").ok(),
          "Replacement calibration passed the artifact-loading check");
    }
    publish(fractional);
    {
      auto artifacts = hm::stitching::HuginProject::RecoverAndLock(game.path);
      Check(artifacts.ok(), artifacts.status().ToString());
      Check(
          !ValidateLockedProgramCalibration(game.path, requested, **artifacts, "original-maps").ok(),
          "Changed reference passed the artifact-loading check");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
