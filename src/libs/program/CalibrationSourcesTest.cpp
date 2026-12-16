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

void CheckSources(const fs::path& game) {
  using hm::program::PrepareCalibrationSources;
  const fs::path state = game / "_hockeymon" / "config.yaml";
  fs::create_directory(state.parent_path());
  const YAML::Node initial =
      YAML::Load("hstream_ui: {stitching_calibration: {status: pending, invalidation_id: first}}\nunrelated: keep");
  std::ofstream(state) << initial << '\n';
  YAML::Node config = YAML::Clone(initial);
  config["stitching"]["sync_method"] = "audio";
  config["run_only"] = "keep in memory";
  config["stitching"]["input_cameras"]["left-2.mkv"] = YAML::Load(
      "{horizontal_fov: 110, vertical_fov: 70, flip_horizontal: true, input_lens: "
      "{projection: rectilinear, optimization: auto, distortion: [0,0,0], center_offset: [0,0]}}");
  MakeChapter(game);
  Check(absl::IsAborted(PrepareCalibrationSources(game, config, "old", false, {}).status()), "Stale generation");
  Check(
      absl::IsCancelled(PrepareCalibrationSources(game, config, "first", false, [] { return true; }).status()),
      "Cancellation before startup");
  Check(YAML::Dump(YAML::LoadFile(state.string())) == YAML::Dump(initial), "Cancelled or stale runs published sources");
  const auto prepared = PrepareCalibrationSources(game, config, "first", false, {});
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
  Check(
      saved["game"]["videos"]["left"].size() == 2 && saved["game"]["videos"]["right"].size() == 1 &&
          saved["game"]["stitching"]["frame_offsets"]["left"].as<double>() == 0 &&
          saved["game"]["stitching"]["input_start_times"].IsMap() && !saved["run_only"] && !saved["stitching"] &&
          saved["unrelated"].as<std::string>() == "keep",
      "Only generated state may enter the private config");
  // Saved assignments and offsets take precedence over named discovery. Do
  // not touch either the video reader or the audio synchronizer to reuse them.
  config["game"] = YAML::Clone(saved["game"]);
  config["game"]["stitching"]["frame_offsets"]["left"] = 2.5;
  const auto reused = PrepareCalibrationSources(game, config, "first", false, {});
  Check(reused.ok() && reused->frame_offsets[0] == 2.5, "Existing frame offsets must be reusable");
  config["game"]["stitching"]["frame_offsets"]["left"] = -2;
  Check(
      absl::IsInvalidArgument(PrepareCalibrationSources(game, config, "first", false, {}).status()),
      "Negative camera offset accepted");
  // A cancellation arriving after discovery but before publication holds the
  // saved private state, even when the run had selected different roles.
  config["hstream_ui"]["video_roles"]["left"] = std::vector<std::string>{"right.mkv"};
  config["hstream_ui"]["video_roles"]["right"] = std::vector<std::string>{"left-1.mkv", "left-2.mkv"};
  const auto before = YAML::Dump(YAML::LoadFile(state.string()));
  int checks = 0;
  const auto interrupted = PrepareCalibrationSources(game, config, "first", false, [&] { return ++checks >= 3; });
  Check(
      absl::IsCancelled(interrupted.status()) && YAML::Dump(YAML::LoadFile(state.string())) == before,
      "Cancellation must not replace playlists under the game lock");
  saved["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  std::ofstream(state) << saved << '\n';
  Check(
      absl::IsAborted(PrepareCalibrationSources(game, config, "first", false, {}).status()),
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
