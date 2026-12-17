#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>

#include "SavedStitcherTestGame.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/AmdStitchedPlayback.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace {
using namespace hm;
using media::test::Check;
namespace fs = std::filesystem;
std::mutex records_mutex;
std::string records;
std::optional<fs::path> project_to_replace;
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

void Run(const fs::path& app) {
  media::test::Directory tmp;
  const auto game = tmp.path / "game";
  stitcher::test::WriteSavedGame(game);
  // The published maps came from a width-constrained calibration. Reopening
  // them under Auto instead of the bound from the launch must be rejected.
  std::ofstream(game / "_hockeymon" / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=448\nmax-canvas-dimension=0\n"
         "source-canvas-width=896\nsource-canvas-height=384\ncanvas-width=448\ncanvas-height=192\n"
         "max-output-width-applied=1\nmax-canvas-dimension-applied=0\n";
  std::ofstream(game / "_hockeymon" / "config.yaml")
      << "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
         "stitching: {post_stitch_rotate_degrees: 0}\n"
         "hstream_ui: {stitching_calibration: {invalidation_id: solved, status: complete}}\n";
  gpu::test::WriteMain10Camera(game / "left.mp4", 384, 192, 25, 16, 72);
  gpu::test::WriteMain10Camera(game / "right.mp4", 256, 128, 50, 32, 135);
  setenv("HOME", tmp.path.c_str(), 1);
  setenv("HM_GAME_DIR", tmp.path.c_str(), 1);
  setenv("HM_CONFIG_ROOT", app.parent_path().c_str(), 1);
  setenv("HSTREAM_UI_PREVIEW_OVERLAYS", "", 1);
  auto launch = Take(
      program::LoadProgramLaunchConfig(
          "game",
          app,
          {"pipeline.hmaudio.enable=0,pipeline.hmaudio0.enable=0,pipeline.hmaudio1.enable=0,pipeline.primary-gie.config-file=/missing/detector.yaml",
           // The stitcher and the frame-generation check must both use this higher-ranked angle.
           "pipeline.hmstitcher.post-stitch-rotate-degrees=7.5"},
          {},
          program::LaunchStages::kStitching));
  char pci[32];
  Check(hipDeviceGetPCIBusId(pci, sizeof(pci), launch.amd.gpu_id) == hipSuccess, "Missing GPU");
  const fs::path node = std::string("/dev/dri/by-path/pci-") + pci + "-render";
  auto display = Take(program::VaOffscreenDisplay::Create(node));
  const auto import = gpu::SetVaImportMode(launch.amd.va_import);
  Check(import.ok(), import.ToString());
  gpu::VaVideoReaderConfig src{
      gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      node,
      launch.amd.reader_queue_frames,
      launch.amd.operation_timeout_ns,
      launch.amd.cancellation_poll_ns,
      launch.amd.graph_reader_pool_frames};
  auto reader = Take(gpu::VaStereoVideo::Create({{src, src}, launch.chapters, launch.frame_offsets}, {}));
  program::ProgramCalibrationRequest calibration{{}, {}, 448};
  auto run = [&](bool render,
                 const std::map<std::string, uintptr_t>& windows,
                 const std::string& active,
                 std::optional<double> scale,
                 const std::string& input = {},
                 const std::optional<std::string>& expected_error = {}) {
    int commands[2];
    Check(pipe(commands) == 0 && dup2(commands[0], STDIN_FILENO) >= 0, "Cannot set up playback commands");
    close(commands[0]);
    Check(
        input.empty() || write(commands[1], input.data(), input.size()) == ssize_t(input.size()),
        "Cannot queue playback commands");
    {
      std::lock_guard lock(records_mutex);
      records.clear();
    }
    uint64_t frames = 0;
    std::atomic<bool> stopped{false};
    bool clock_ok = true;
    program::AmdStitchedPlaybackRequest request{
        launch,
        *reader,
        calibration,
        0,
        8 * GST_SECOND / 25,
        {},
        render,
        false,
        false,
        0,
        windows,
        active,
        scale,
        render ? display->context() : nullptr,
        [] { return false; },
        [&] { return stopped.load(); },
        [&] { stopped = true; },
        [] {},
        [&](const program::StreamingProgress& sample) {
          ++frames;
          clock_ok = clock_ok && sample.fps_n == 25 * sample.fps_d;
        },
        [] {}};
    auto played = program::RunAmdStitchedPlayback(request);
    close(commands[1]);
    if (expected_error) {
      Check(
          !played.ok() && played.status().message().find(*expected_error) != std::string_view::npos && frames == 0,
          "Restart accepted different inputs or failed elsewhere: " + played.status().ToString());
      std::lock_guard lock(records_mutex);
      return records;
    }
    const auto result = Take(std::move(played));
    Check(
        clock_ok && result.frames == (stopped ? 0 : 8) && result.tracks == 0 && frames == result.frames,
        "Wrong stitched playback frame count or mixed-rate pair clock");
    std::lock_guard lock(records_mutex);
    return records;
  };
  const auto fingerprint = Take(stitching::CalibrationCameraFingerprint(launch.saved_game));
  calibration.invalidation_id = "solved";
  {
    auto artifacts = Take(stitching::HuginProject::RecoverAndLock(game));
    calibration.restart = program::ProgramCalibrationRequest::Restart{
        fingerprint, Take(stitching::HuginProject::GenerationId(game, *artifacts))};
  }
  auto offsets = launch.frame_offsets;
  offsets[0] += 1;
  {
    auto shifted = Take(gpu::VaStereoVideo::Create({{src, src}, launch.chapters, offsets}, {}));
    reader.swap(shifted);
    run(false, {}, {}, {}, {}, "Playback reader differs from the calibrated camera sources");
    reader.swap(shifted);
  }
  auto edited = YAML::Clone(launch.saved_game);
  edited["game"]["stitching"]["frame_offsets"]["left"] = offsets[0];
  const auto publish = [&](const YAML::Node& config) {
    auto lock = Take(stitching::GameConfigTransactionLock::Acquire(game));
    const auto status = stitching::publish_game_config(game, YAML::Dump(config));
    Check(status.ok(), status.ToString());
  };
  publish(edited);
  run(false, {}, {}, {}, {}, "Camera sources changed during calibration");
  publish(launch.saved_game);
  run(false, {}, {}, {});
  // The stitcher is configured after the runner releases its preflight lock. Replace
  // the project there, retaining valid maps, the owner, and the cameras.
  {
    std::lock_guard lock(records_mutex);
    project_to_replace = game / "_hockeymon/hm_project.pto";
  }
  const auto rejected = run(false, {}, {}, {}, {}, "");
  {
    auto lock = Take(stitching::HuginProject::RecoverAndLock(game));
    Check(
        Take(stitching::HuginProject::GenerationId(game, *lock)) != calibration.restart->hugin_generation,
        "The replacement must have its own Hugin generation");
  }
  Check(
      rejected.find("hmstitcher batch out:") == std::string::npos &&
          rejected.find("HSTREAM_AMD_FRAME ") == std::string::npos,
      "A panorama from replacement maps reached the stitcher output before the restart stopped");
  calibration.restart.reset();
  const auto discard = run(false, {}, {}, {});
  Check(
      discard.find("hmstitcher batch out:") != std::string::npos,
      "Ordinary playback must deliver the now-current maps");
  Check(discard.find("HSTREAM_AMD_STITCHED_PREVIEW") == std::string::npos, "FAKE opened a render window");
  const auto disabled = run(true, {}, {}, 0.0);
  Check(disabled.find("HSTREAM_AMD_STITCHED_PREVIEW") == std::string::npos, "--show-scaled=0 opened a render window");
  const auto scaled = run(true, {}, {}, 0.5);
  Check(
      scaled.find("HSTREAM_AMD_STITCHED_PREVIEW width=192 height=82") != std::string::npos,
      "The scaled external monitor did not fit the stitched aspect inside the scaled camera box");
  Check(
      scaled.find("channel=stitched pictures=0") == std::string::npos &&
          scaled.find("HSTREAM_AMD_PREVIEW_DRAWN channel=stitched") != std::string::npos,
      "No external GL picture");
  const auto hidden = run(true, {{"stitched", 1}, {"source0", 2}}, "none", {});
  Check(
      hidden.find("channel=stitched pictures=0") != std::string::npos &&
          hidden.find("channel=source0 pictures=0") != std::string::npos,
      "A hidden desktop window drew a picture");
  const auto visible = run(true, {{"stitched", 1}, {"source0", 2}}, "stitched", {});
  Check(
      visible.find("channel=stitched status=ready generation=1") != std::string::npos &&
          visible.find("channel=source0 pictures=0") != std::string::npos,
      "Desktop selection did not present the panorama");
  const auto camera = run(true, {{"stitched", 1}, {"source0", 2}}, "source0", {});
  Check(
      camera.find("channel=source0 status=ready generation=1") != std::string::npos &&
          camera.find("channel=stitched pictures=0") != std::string::npos,
      "Desktop selection did not present the camera");
  const auto seek = run(false, {}, {}, {}, "@seek 120000000 1\n@process-pause 2\n@process-resume 2\n");
  Check(
      seek.find("HSTREAM_SEEK status=ok generation=1 position_ns=120000000") != std::string::npos &&
          seek.find("HSTREAM_AMD_FRAME sequence=0 time-ns=120000000") != std::string::npos &&
          seek.find("HSTREAM_PROCESS_PAUSE status=prepared generation=2") != std::string::npos &&
          seek.find("HSTREAM_PROCESS_PAUSE status=resumed generation=2") != std::string::npos,
      "Calibration-only seek or pause/resume lost its recording clock");
  const auto switched = run(true, {{"stitched", 1}, {"source0", 2}}, "stitched", {}, "@set-preview-active source0 2\n");
  Check(
      switched.find("channel=source0 status=ready generation=2") != std::string::npos &&
          switched.find("channel=stitched pictures=0") != std::string::npos,
      "A runtime switch from Stitched failed to present the selected camera");
  const auto quit = run(false, {}, {}, {}, "q\n");
  Check(quit.find("HSTREAM_AMD_FRAME") == std::string::npos, "A queued stop rendered a stale frame");
}
} // namespace
int main(int argc, char** argv) {
  try {
    Check(argc == 2, "Expected application YAML");
    setenv("HMSTITCHER_LOG_BATCHES", "1", 1);
    setenv("GST_GL_WINDOW", "surfaceless", 1);
    setenv("GST_GL_API", "gles2", 1);
    setenv("GST_GL_PLATFORM", "egl", 1);
    gst_init(nullptr, nullptr);
    g_set_print_handler(+[](const char* message) {
      std::lock_guard lock(records_mutex);
      records += message;
      std::cerr << message;
      if (project_to_replace && g_str_has_prefix(message, "HSTREAM_HIGH_BIT_DEPTH ")) {
        const auto timestamp = fs::last_write_time(*project_to_replace);
        std::ofstream(*project_to_replace, std::ios::app) << "# replacement alignment\n";
        fs::last_write_time(*project_to_replace, timestamp);
        project_to_replace.reset();
      }
    });
    Run(fs::absolute(argv[1]));
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
