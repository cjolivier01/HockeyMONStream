#include "hstream/src/libs/program/CalibrationSources.h"

#include <unistd.h>

#include <cmath>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/Process.h"
#include "hstream/src/libs/media/StereoFramePlan.h"

namespace fs = std::filesystem;

#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

namespace {
void Check(bool condition, const std::string& detail) {
  if (!condition)
    throw std::runtime_error(detail);
}

// The Jetson FFmpeg has no lavfi input. Feed the same tiny camera chapter
// from raw video and a WAV on every platform. Identical audio must yield lag 0.
void MakeChapter(const fs::path& game) {
  std::ofstream(game / "video.raw", std::ios::binary) << std::string(16 * 16 * 3 / 2 * 20, '\x80');
  const int samples = 16000;
  std::ofstream wave(game / "noise.wav", std::ios::binary);
  auto le = [&](uint32_t number, int bytes) {
    for (int i = 0; i < bytes; ++i)
      wave.put(static_cast<char>(number >> (8 * i)));
  };
  wave << "RIFF";
  le(36 + 2 * samples, 4);
  wave << "WAVEfmt ";
  le(16, 4);
  le(1, 2);
  le(1, 2);
  le(8000, 4);
  le(16000, 4);
  le(2, 2);
  le(16, 2);
  wave << "data";
  le(2 * samples, 4);
  std::mt19937 noise(42);
  for (int i = 0; i < samples; ++i)
    le(noise(), 2);
  wave.close();
  const auto ffmpeg = hm::findExecutable("ffmpeg", {"PATH"});
  Check(ffmpeg.has_value(), "Cannot find ffmpeg");
  const auto status = hm::run_command(
      {*ffmpeg,   "-nostdin",    "-v",    "error",      "-f",   "rawvideo", "-pixel_format",
       "yuv420p", "-video_size", "16x16", "-framerate", "10",   "-i",       "video.raw",
       "-i",      "noise.wav",   "-c:v",  "ffv1",       "-c:a", "flac",     "left-1.mkv"},
      game.string(),
      {},
      [](const std::string& error, const std::string&) { std::cerr << error; });
  Check(status == 0, "Failed to create the camera chapter");
  fs::create_hard_link(game / "left-1.mkv", game / "left-2.mkv");
  fs::create_hard_link(game / "left-1.mkv", game / "right.mkv");
}

void CheckPositions() {
  using hm::program::PlanCalibrationPositions;
  constexpr uint64_t second = 1000000000;
  const auto first = PlanCalibrationPositions(0, second, "auto", 10 * second, 1, 1);
  Check(first.ok() && first->alignment_ns == second && !first->mask_ns, "Automatic reference must use Playback start");
  const auto timed = PlanCalibrationPositions(2 * second, second, "-3", 10 * second, 1, 1);
  Check(
      timed.ok() && timed->alignment_ns == 2 * second && timed->mask_ns == 7 * second,
      "Independent alignment and end-relative mask reference");
  const auto tail = PlanCalibrationPositions(-1, 0, "0", 10 * second, 1, 1);
  Check(tail.ok() && tail->alignment_ns == 9 * second && tail->mask_ns == 0, "Last complete pair bounds the tail");
  // The VA reader seeks to the first frame at or after the planned time.
  // For three 30 fps frames, a rounded interval of 33333333 ns used to
  // choose 66666667 ns, which advances the reader to the end of the clip.
  for (const auto [fps_n, fps_d] : {std::pair{30, 1}, std::pair{60000, 1001}}) {
    for (const int count : {1, 3, 60}) {
      for (const double offset : {0., 0.25, 0.5}) {
        const uint64_t end = std::ceil(offset) + count;
        const uint64_t duration = (end - offset) * fps_d * second / fps_n;
        const auto end_relative = PlanCalibrationPositions(-1, 0, "auto", duration, fps_n, fps_d);
        Check(end_relative.ok(), end_relative.status().ToString());
        const auto pair =
            hm::media::PlanStereoFrames(double(end_relative->alignment_ns) / second, offset, offset, fps_n, fps_d);
        Check(
            pair.ok() && pair->left_frame == end - 1 && pair->right_frame == end - 1,
            "End-relative seek must decode the last complete pair on the fractional clock");
      }
    }
  }
  const auto start = PlanCalibrationPositions(-int64_t(10 * second), second, "auto", 10 * second, 1, 1);
  Check(start.ok() && start->alignment_ns == 0, "Exact beginning relative to the end");
  Check(
      !PlanCalibrationPositions(std::numeric_limits<int64_t>::min(), 0, "auto", second, 1, 1).ok() &&
          !PlanCalibrationPositions(second, 0, "auto", second, 1, 1).ok() &&
          !PlanCalibrationPositions(0, second, "auto", second, 1, 1).ok() &&
          !PlanCalibrationPositions(0, 0, "1", second, 1, 1).ok() &&
          !PlanCalibrationPositions(0, 0, "bad", second, 1, 1).ok() &&
          !PlanCalibrationPositions(0, 0, "auto", second, 0, 1).ok(),
      "Invalid alignment, mask, duration or camera interval");
}

void FreezePair(YAML::Node& saved, const fs::path& game) {
  using namespace hm::stitching;
  PlayerFrameSelectionPlan plan;
  PlayerFrameObservation pair;
  plan.settings.frame_count = 1;
  for (size_t side = 0; side < 2; ++side) {
    const auto names = saved["game"]["videos"][side ? "right" : "left"].as<std::vector<std::string>>();
    for (auto& name : names) {
      const auto binding = BindPlayerFrameSource(game / name);
      Check(binding.ok(), binding.status().ToString());
      if (name == names.front())
        pair.pair.cameras[side] = {binding->path, 0};
      plan.sources.push_back(*binding);
    }
  }
  plan.selected.push_back(pair);
  for (const char* key :
       {"baseline_generation",
        "output_generation",
        "detector_identity",
        "rink_mask_sha256",
        "rink_mask_revision",
        "fieldmask_settings",
        "output_rotation_degrees"})
    plan.context[key] = "fixture";
  plan.context["decode_anchor_ns"] = "0";
  const auto context = player_frame_source_context(saved, 0);
  Check(context.ok(), context.status().ToString());
  plan.context["source_context"] = *context;
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  Check(fingerprint.ok(), fingerprint.status().ToString());
  plan.fingerprint = *fingerprint;
  saved["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
}

void CheckSources(const fs::path& game) {
  const fs::path state = game / "_hockeymon" / "config.yaml";
  fs::create_directory(state.parent_path());
  const auto prepare = [&](const hm::config::ProgramConfiguration& launch,
                           const std::string& generation,
                           const std::function<bool()>& cancelled) {
    const auto reserved = YAML::LoadFile(state.string());
    return hm::program::PrepareCalibrationSources(game, launch, reserved, generation, false, cancelled);
  };
  const YAML::Node initial =
      YAML::Load("hstream_ui: {stitching_calibration: {status: pending, invalidation_id: first}}\nunrelated: keep");
  std::ofstream(state) << initial << '\n';
  hm::config::ProgramConfiguration launch;
  launch.values = YAML::Clone(initial);
  auto& config = launch.values;
  config["stitching"]["sync_method"] = "audio";
  config["run_only"] = "keep in memory";
  config["stitching"]["input_cameras"]["left-2.mkv"] = YAML::Load(
      "{horizontal_fov: 110, vertical_fov: 70, flip_horizontal: true, input_lens: "
      "{projection: rectilinear, optimization: auto, distortion: [0,0,0], center_offset: [0,0]}}");
  MakeChapter(game);
  Check(absl::IsAborted(prepare(launch, "old", {}).status()), "Stale generation");
  Check(
      absl::IsCancelled(prepare(launch, "first", [] { return true; }).status()),
      "Cancellation before startup");
  Check(YAML::Dump(YAML::LoadFile(state.string())) == YAML::Dump(initial), "Cancelled or stale runs published sources");
  const auto prepared = prepare(launch, "first", {});
  Check(prepared.ok(), prepared.status().ToString());
  Check(
      prepared->chapters[0] == std::vector<fs::path>{game / "left-1.mkv", game / "left-2.mkv"} &&
          prepared->chapters[1] == std::vector<fs::path>{game / "right.mkv"},
      "Each named camera must retain all ordered chapters");
  Check(
      prepared->frame_offsets == std::array<double, 2>{0., 0.} &&
          prepared->flips[0] == hm::media::FrameFlip{true, false} && !prepared->flips[1].enabled(),
      "Synchronized lag and per-camera flips");
  auto saved = YAML::LoadFile(state.string());
  const auto fingerprint = hm::stitching::RinkMaskCameraFingerprint(saved);
  Check(
      fingerprint.ok() && prepared->camera_fingerprint == *fingerprint,
      "Fresh sources must carry the fingerprint of the synchronized camera state they published");
  Check(
      saved["game"]["videos"]["left"].size() == 2 && saved["game"]["videos"]["right"].size() == 1 &&
          saved["game"]["stitching"]["frame_offsets"]["left"].as<double>() == 0 &&
          saved["game"]["stitching"]["input_start_times"].IsMap() && !saved["run_only"] && !saved["stitching"] &&
          saved["unrelated"].as<std::string>() == "keep",
      "Only generated state may enter the private config");
  // The effective inputs can already be stale when preparation enters. A
  // same-owner offset edit after reservation must survive the final publication.
  auto edited = YAML::Clone(saved);
  edited["game"]["stitching"]["frame_offsets"]["left"] = 5;
  std::ofstream(state) << edited << '\n';
  auto resolved = hm::config::ProgramConfiguration{};
  resolved.values = YAML::Clone(saved);
  resolved.values["stitching"]["sync_method"] = "audio";
  const auto stale = hm::program::PrepareCalibrationSources(game, resolved, saved, "first", false, {});
  Check(absl::IsAborted(stale.status()) && YAML::Dump(YAML::LoadFile(state.string())) == YAML::Dump(edited),
        "Camera preparation overwrote a same-generation edit made after reservation");
  // An existing modern map may still inherit one camera's legacy offset.
  // The cameras have identical audio, so a new synchronization would give zero.
  auto legacy = hm::config::ProgramConfiguration{};
  legacy.values = YAML::Clone(saved);
  legacy.values["stitching"]["sync_method"] = "audio";
  legacy.values["stitching"]["frame_offsets"] = YAML::Load("{left: 4.25, right: 9}");
  legacy.values["game"]["stitching"]["frame_offsets"] = YAML::Load("{left: null, right: 1}");
  std::ofstream(state) << legacy.values << '\n';
  const auto inherited = prepare(legacy, "first", {});
  Check(inherited.ok(), inherited.status().ToString());
  Check(inherited->frame_offsets == std::array{4.25, 1.}, "A missing modern offset lost its legacy fallback");
  // A launch-only pair and its fractional offsets must also be usable by
  // consumers that open the game file, including the end-relative still extractor.
  config["game"] = YAML::Clone(saved["game"]);
  config["game"]["videos"]["left"] = std::vector<std::string>{"right.mkv"};
  config["game"]["videos"]["right"] = std::vector<std::string>{"left-1.mkv", "left-2.mkv"};
  config["game"]["stitching"]["frame_offsets"]["left"] = 2.5;
  launch.ranks = {{"game.stitching.frame_offsets.left", 3}, {"game.stitching.frame_offsets.right", 3}};
  std::ofstream(state) << saved << '\n';
  for (const char* bad_chapter : {"missing.mkv", "_hockeymon"}) {
    auto invalid = launch;
    invalid.values.reset(YAML::Clone(config));
    invalid.values["game"]["videos"]["right"] = std::vector<std::string>{"left-1.mkv", bad_chapter};
    const auto rejected = prepare(invalid, "first", {});
    Check(
        absl::IsFailedPrecondition(rejected.status()) && YAML::Dump(YAML::LoadFile(state.string())) == YAML::Dump(saved),
        "A missing or non-file chapter replaced the saved playlist");
  }
  for (bool existing : {false, true}) {
    auto before = existing ? YAML::Clone(saved) : YAML::Clone(initial);
    if (existing)
      before["game"]["stitching"]["source_identity"] = "obsolete";
    std::ofstream(state) << before << '\n';
    const auto supplied = prepare(launch, "first", {});
    Check(supplied.ok(), supplied.status().ToString());
    const auto published = YAML::LoadFile(state.string());
    for (unsigned side = 0; side < 2; ++side) {
      const char* role = side ? "right" : "left";
      std::vector<fs::path> files;
      for (const auto& name : published["game"]["videos"][role])
        files.push_back(game / name.as<std::string>());
      Check(
          supplied->chapters[side] == files &&
              supplied->frame_offsets[side] == published["game"]["stitching"]["frame_offsets"][role].as<double>(),
          "Saved sources differ from the VA reader's ordered playlists or fractional offsets");
    }
    Check(
        supplied->frame_offsets[0] == 2.5 && supplied->chapters[0] == std::vector<fs::path>{game / "right.mkv"} &&
            !published["game"]["stitching"]["source_identity"] && !published["run_only"],
        "Launch-supplied sources lost their values or retained an obsolete inference identity");
  }
  // The same saved lag can be deliberately supplied for the new camera. A
  // playlist-only launch must recompute both sides, even when it supplies one offset.
  auto previous = YAML::Clone(saved);
  previous["game"]["stitching"]["frame_offsets"] = YAML::Load("{left: 2.5, right: 0}");
  config["stitching"]["input_start_times"] = YAML::Load("{right.mkv: 0.1, left-1.mkv: 0.1}");
  config["game"]["stitching"]["input_start_times"] = YAML::Clone(config["stitching"]["input_start_times"]);
  previous["game"]["stitching"]["input_start_times"] = YAML::Clone(config["stitching"]["input_start_times"]);
  for (const bool complete_launch_offsets : {false, true}) {
    std::ofstream(state) << previous << '\n';
    launch.ranks = {{"game.stitching.frame_offsets.left", 3}};
    if (complete_launch_offsets)
      launch.ranks["game.stitching.frame_offsets.right"] = 3;
    const auto replaced = prepare(launch, "first", {});
    Check(replaced.ok(), replaced.status().ToString());
    const std::array<double, 2> expected = complete_launch_offsets ? std::array{2.5, 0.} : std::array{1., 1.};
    Check(replaced->frame_offsets == expected, "New camera playlists retained previous synchronization");
    const auto published = YAML::LoadFile(state.string())["game"]["stitching"];
    Check(
        published["frame_offsets"]["left"].as<double>() == expected[0] &&
            published["frame_offsets"]["right"].as<double>() == expected[1] &&
            published["input_start_times"]["right.mkv"].as<double>() == .1,
        "Published camera offsets or source starts differ from the prepared inputs");
  }
  config["stitching"].remove("input_start_times");
  config["game"]["stitching"].remove("input_start_times");
  const auto before_invalid = YAML::Dump(YAML::LoadFile(state.string()));
  config["game"]["stitching"]["frame_offsets"]["left"] = -2;
  Check(
      absl::IsInvalidArgument(prepare(launch, "first", {}).status()) &&
          YAML::Dump(YAML::LoadFile(state.string())) == before_invalid,
      "Invalid offset changed the saved calibration inputs");
  // A cancellation arriving after discovery but before publication holds the
  // saved private state, even when the run had selected different roles.
  config["game"]["stitching"]["frame_offsets"]["left"] = 0;
  config["hstream_ui"]["video_roles"]["left"] = std::vector<std::string>{"left-1.mkv", "left-2.mkv"};
  config["hstream_ui"]["video_roles"]["right"] = std::vector<std::string>{"right.mkv"};
  const auto before = YAML::Dump(YAML::LoadFile(state.string()));
  int checks = 0;
  const auto interrupted = prepare(launch, "first", [&] { return ++checks >= 3; });
  Check(
      absl::IsCancelled(interrupted.status()) && YAML::Dump(YAML::LoadFile(state.string())) == before,
      "Cancellation must not replace playlists under the game lock");
  // Simulate a same-generation camera edit after discovery, while the
  // preparation owns no transaction lock.
  checks = 0;
  auto competing = YAML::LoadFile(state.string());
  competing["game"]["videos"]["left"] = std::vector<std::string>{"competing.mkv"};
  const auto raced = prepare(launch, "first", [&] {
    if (++checks == 3)
      std::ofstream(state) << competing << '\n';
    return false;
  });
  Check(
      absl::IsAborted(raced.status()) && YAML::Dump(YAML::LoadFile(state.string())) == YAML::Dump(competing),
      "Preparing camera inputs overwrote a concurrent edit to the same generation");
  auto frozen = YAML::Clone(saved);
  FreezePair(frozen, game);
  std::ofstream(state) << frozen << '\n';
  hm::config::ProgramConfiguration compatible;
  compatible.values = YAML::Clone(saved);
  compatible.values["stitching"]["sync_method"] = "audio";
  const auto keep = prepare(compatible, "first", {});
  Check(keep.ok(), keep.status().ToString());
  const auto original = YAML::Dump(YAML::LoadFile(state.string()));
  for (const bool change_offsets : {true, false}) {
    hm::config::ProgramConfiguration changed;
    changed.values = YAML::Clone(compatible.values);
    if (change_offsets)
      changed.values["game"]["stitching"]["frame_offsets"]["left"] = 2.5;
    else
      changed.values["game"]["videos"]["left"] = std::vector<std::string>{"left-2.mkv"};
    const auto result = prepare(changed, "first", {});
    Check(
        absl::IsFailedPrecondition(result.status()) && YAML::Dump(YAML::LoadFile(state.string())) == original,
        "A launch changed the source geometry of a frozen selection");
  }
  saved["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  std::ofstream(state) << saved << '\n';
  Check(
      absl::IsAborted(prepare(launch, "first", {}).status()),
      "Completed generation must reject preparation");
}
} // namespace

int main() {
  try {
    CheckPositions();
    char path[] = "/tmp/hstream-calibration-sources-XXXXXX";
    Check(::mkdtemp(path) != nullptr, "Cannot create private game");
    absl::Cleanup cleanup = [&] { fs::remove_all(path); };
    CheckSources(path);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
