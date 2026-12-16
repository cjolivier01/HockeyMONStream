#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/AmdCalibrationGraph.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

namespace {
namespace fs = std::filesystem;
using namespace hm;

void Check(absl::Status status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.status());
  return std::move(*result);
}

void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}

void Run(const char* application, bool automatic_mask) {
  const char* id = std::getenv("HSTREAM_AMD_TEST_GAME_ID");
  const char* start = std::getenv("HSTREAM_AMD_TEST_START_SECONDS");
  const char* device = std::getenv("HSTREAM_AMD_TEST_RENDER_NODE");
  Check(
      id && start && device,
      "Set HSTREAM_AMD_TEST_GAME_ID, HSTREAM_AMD_TEST_START_SECONDS and HSTREAM_AMD_TEST_RENDER_NODE");
  auto launch = Take(
      program::LoadProgramLaunchConfig(
          id,
          application,
          {"stitching.max_output_width=2048,pipeline.hmstitcher.calibration-frame-count=1"},
          {},
          program::LaunchStages::kStitching));
  const auto position = GstClockTime(std::stod(start) * GST_SECOND);

  // Only configuration and camera files are taken from the supplied game.
  // Start with no calibration artifacts so that accepting a precomputed
  // generation cannot satisfy the alignment or mask check.
  gchar* directory = g_dir_make_tmp("hstream-amd-calibration-XXXXXX", nullptr);
  Check(directory != nullptr, "Cannot make private calibration game");
  const fs::path game(directory);
  g_free(directory);
  const auto cleanup = absl::MakeCleanup([&] {
    std::error_code ec;
    fs::remove_all(game, ec);
  });
  Check(game_storage::EnsureStateDirectory(game));
  YAML::Node config;
  config["stitching"] = YAML::Clone(launch.saved_game["stitching"]);
  for (const char* key :
       {"calibration_frame_selection", "calibration_frame_inputs_fingerprint", "manual_control_points"})
    config["stitching"].remove(key);
  config["stitching"]["calibration_frame_count"] = 1;
  config["stitching"]["max_output_width"] = 2048;
  const std::string mask_time = automatic_mask ? "auto" : "-00:00:01";
  config["stitching"]["rink_mask_frame_time"] = mask_time;
  config["stitching"]["control_point_matcher"] = "akaze-hamming";
  config["stitching"]["control_point_filtering"]["epipolar_ransac"] = true;
  config["stitching"]["control_point_filtering"]["homography_consistency"] = true;
  config["game"] = YAML::Clone(launch.saved_game["game"]);
  const std::string owner = "amd-calibration-graph-test";
  auto state = config["hstream_ui"]["stitching_calibration"];
  state["status"] = "pending";
  state["stale_from"] = "input";
  state["invalidation_id"] = owner;
  state["artifacts_invalidated"] = true;
  state["control_points"] = 500;
  state["frame_count"] = 1;
  for (const auto& chapters : launch.chapters) {
    for (const auto& chapter : chapters)
      fs::create_symlink(fs::canonical(chapter), game / chapter.filename());
  }
  Check(
      stitching::reserve_stitching_backend_generation_in_config(
          config, owner, Take(stitching::read_stitching_backend_choices(config))));
  const auto path = game_storage::StatePath(game, "config.yaml");
  {
    std::ofstream stream(path);
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream << config;
  }
  const auto read_saved = [&] { return YAML::LoadFile(path.string()); };
  g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", owner.c_str(), TRUE);

  gpu::VaStereoVideoConfig inputs;
  inputs.chapters = launch.chapters;
  inputs.frame_offsets = launch.frame_offsets;
  for (size_t i = 0; i < 2; ++i) {
    const auto metadata =
        Take(media::ReadMp4VideoTrack(inputs.chapters[i].front(), launch.amd.operation_timeout_ns, {}));
    inputs.readers[i] = {
        metadata.codec == media::VideoCodec::kHevc ? gpu::VaVideoCodec::kHevc : gpu::VaVideoCodec::kH264,
        GST_VIDEO_FORMAT_P010_10LE,
        device,
        launch.amd.reader_queue_frames,
        launch.amd.operation_timeout_ns,
        launch.amd.cancellation_poll_ns,
        launch.amd.graph_reader_pool_frames};
  }
  Check(gpu::SetVaImportMode(launch.amd.va_import));
  const auto reader = Take(gpu::VaStereoVideo::Create(inputs, {}));
  launch.game = game;
  const auto alignment =
      automatic_mask ? program::AmdCalibrationPass::kAlignmentWithAutoMask : program::AmdCalibrationPass::kAlignment;
  program::AmdCalibrationGraphRequest pass{launch, *reader, alignment, owner, "alignment", mask_time, position, 0, {}};
  if (!automatic_mask) {
    for (const auto* name : {"HM_MAX_CONTROL_POINTS", "HM_STITCH_CALIBRATION_FRAME_COUNT"}) {
      const char* previous = g_getenv(name);
      const std::optional<std::string> original = previous ? std::make_optional(std::string(previous)) : std::nullopt;
      const auto restore = absl::MakeCleanup([&] {
        if (original)
          g_setenv(name, original->c_str(), TRUE);
        else
          g_unsetenv(name);
      });
      g_setenv(name, "10", TRUE);
      const auto conflict = program::RunAmdCalibrationGraph(pass);
      Check(
          absl::IsFailedPrecondition(conflict) && conflict.message().find(name) != std::string::npos,
          "Calibration graph accepted an environment setting that differs from its generation");
      Check(!read_saved()["rink"]["stitched_output_generation"], "Conflicting sampling controls published output");
    }
  }
  Check(program::RunAmdCalibrationGraph(pass));
  if (automatic_mask) {
    const auto frame = read_saved()["rink"]["mask_frame"];
    Check(
        frame["selection"].as<std::string>() == "auto" && frame["sources"].size() == 2 &&
            !frame["input_id"].IsDefined(),
        "Automatic mask must bind the live camera pair");
    return;
  }
  Check(!read_saved()["rink"]["mask_frame"].IsDefined(), "Alignment created the timed rink mask");
  pass.pass = program::AmdCalibrationPass::kTimedMask;
  const auto check_timed_mask = [&](const std::array<GstClockTime, 2>& expected_pts) {
    Check(program::RunAmdCalibrationGraph(pass));
    const auto frame = read_saved()["rink"]["mask_frame"];
    Check(
        frame["selection"].as<std::string>() == pass.mask_time &&
            frame["recording_time_ns"].as<uint64_t>() == pass.position && frame["input_id"].as<std::string>().size() &&
            frame["sources"].size() == 2,
        "Wrong timed-mask provenance");
    for (unsigned i = 0; i < 2; ++i) {
      const auto source = frame["sources"][i];
      Check(
          fs::equivalent(source["video"].as<std::string>(), inputs.chapters[i].back()) &&
              std::llround(source["seconds"].as<double>() * GST_SECOND) == static_cast<int64_t>(expected_pts[i]),
          "Timed mask must bind the physical chapter and source PTS of each camera");
    }
    std::cout << "AMD_CALIBRATION_TEST mask time_ns=" << pass.position << " input=" << frame["input_id"] << '\n';
  };
  pass.run_generation = "mask";
  pass.position = reader->duration() - GST_SECOND;
  Check(reader->Seek(pass.position));
  const auto* first = Take(reader->Peek());
  Check(first != nullptr, "No camera pair at the requested mask position");
  const std::array<GstClockTime, 2> first_pts{first->cameras[0].source_pts, first->cameras[1].source_pts};
  auto last_pts = first_pts;
  // Decode the last second independently to identify the final physical pair.
  while (const auto next = Take(reader->Read()))
    last_pts = {next->cameras[0].source_pts, next->cameras[1].source_pts};
  check_timed_mask(first_pts);

  pass.run_generation = "tail-mask";
  pass.mask_time = "-00:00:00.001";
  pass.position = reader->duration() - GST_MSECOND;
  Check(reader->Seek(pass.position));
  Check(!Take(reader->Read()), "Test recording must end inside the requested frame interval");
  auto saved = read_saved();
  saved["stitching"]["rink_mask_frame_time"] = pass.mask_time;
  Check(stitching::publish_game_config(game, YAML::Dump(saved) + "\n"));
  check_timed_mask(last_pts);

  pass.pass = program::AmdCalibrationPass::kAlignment;
  pass.run_generation = "superseded";
  pass.invalidation_id = "other-owner";
  g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", pass.invalidation_id.c_str(), TRUE);
  Check(!program::RunAmdCalibrationGraph(pass).ok(), "Another invalidation owner was allowed to calibrate");
  pass.invalidation_id = owner;
  g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", owner.c_str(), TRUE);

  // Withhold the plugin's completion and leave only the tail to decode. EOS
  // alone must fail the run even though the files are now all present.
  g_setenv("HM_TEST_SUPPRESS_STITCHING_CALIBRATION_COMPLETION", "1", TRUE);
  launch.amd.operation_timeout_ns = GST_SECOND;
  pass.run_generation = "eos";
  pass.position = reader->duration() - GST_SECOND / 15;
  const auto eos = program::RunAmdCalibrationGraph(pass);
  Check(absl::IsDataLoss(eos), eos.ToString().c_str());
  pass.run_generation = "cancel";
  pass.position = position;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  pass.cancelled = [&] { return std::chrono::steady_clock::now() >= deadline; };
  const auto cancelled = program::RunAmdCalibrationGraph(pass);
  Check(absl::IsCancelled(cancelled), cancelled.ToString().c_str());
  g_unsetenv("HM_TEST_SUPPRESS_STITCHING_CALIBRATION_COMPLETION");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    Check(argc == 2, "The hardware test requires the shipped application configuration");
    Run(argv[1], false);
    Run(argv[1], true);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
