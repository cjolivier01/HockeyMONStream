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
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"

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
  const auto position = GstClockTime(std::llround(std::stod(start) * 1000)) * GST_MSECOND;
  const auto reference = stitching::FormatRinkMaskFrameTime(automatic_mask ? 0 : static_cast<int64_t>(position));
  launch.configuration.values["stitching"]["stitch_frame_time"] = reference;
  const GstClockTime playback_start = automatic_mask ? position : 0;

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
  launch.configuration.values["stitching"]["rink_mask_frame_time"] = mask_time;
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
  launch.configuration.values["hstream_ui"]["stitching_calibration"]["control_points"] = 500;
  state["frame_count"] = 1;
  for (size_t side = 0; side < launch.chapters.size(); ++side) {
    std::vector<std::string> names;
    for (auto& chapter : launch.chapters[side]) {
      const auto local = game / chapter.filename();
      fs::create_symlink(fs::canonical(chapter), local);
      chapter = local;
      names.push_back(local.filename().string());
    }
    config["game"]["videos"][side ? "right" : "left"] = names;
  }
  Check(
      stitching::reserve_stitching_backend_generation_in_config(
          config, owner, Take(stitching::read_stitching_backend_choices(config))));
  config["stitching"].remove("stitch_frame_time");
  state["backend_generation"]["stitch_frame_time"] = reference;
  Check(stitching::bind_stitching_capture_reference(config, owner, automatic_mask ? 0 : position, playback_start));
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
  program::AmdCalibrationGraphRequest pass{
      launch,
      *reader,
      alignment,
      owner,
      "alignment",
      mask_time,
      Take(stitching::CalibrationCameraFingerprint(config)),
      position,
      playback_start,
      {}};
  if (!automatic_mask) {
    const auto original = read_saved();
    auto changed = YAML::Clone(original);
    const auto chapter = inputs.chapters[0].front().filename().string();
    auto starts = changed["game"]["stitching"]["input_start_times"];
    starts[chapter] = starts[chapter].as<double>(0.) + 1.;
    Check(stitching::publish_game_config(game, YAML::Dump(changed) + "\n"));
    const auto stale = program::RunAmdCalibrationGraph(pass);
    Check(
        absl::IsAborted(stale) && !fs::exists(game_storage::StatePath(game, "stitching_generation_id")),
        "Alignment adopted a camera start edited after reservation");
    Check(stitching::publish_game_config(game, YAML::Dump(original) + "\n"));
    launch.frame_offsets[0] += 1;
    Check(
        absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)),
        "Alignment accepted a reader opened with different synchronization");
    launch.frame_offsets = inputs.frame_offsets;
    auto unbound = pass;
    unbound.camera_fingerprint.clear();
    Check(
        absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(unbound)),
        "Alignment accepted an unbound camera configuration");
  }
  launch.configuration.values["hstream_ui"]["stitching_calibration"]["control_points"] = 250;
  Check(absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)), "Unreserved point budget accepted");
  launch.configuration.values["hstream_ui"]["stitching_calibration"]["control_points"] = 500;
  pass.position = position + GST_SECOND;
  Check(absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)), "Unreserved alignment position accepted");
  pass.position = position;
  if (automatic_mask) {
    pass.playback_start = playback_start + GST_SECOND;
    pass.position = pass.playback_start;
    Check(
        absl::IsAborted(program::RunAmdCalibrationGraph(pass)),
        "Changing both Playback start and seek moved the solve");
    pass.playback_start = playback_start;
    pass.position = position;
  } else {
    launch.configuration.values["stitching"]["stitch_frame_time"] = "00:00:00";
    Check(absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)), "Unreserved reference accepted");
    launch.configuration.values["stitching"]["stitch_frame_time"] = reference;
  }
  Check(!read_saved()["rink"]["stitched_output_generation"], "Conflicting calibration positions published output");
  if (!automatic_mask) {
    auto premature = pass;
    premature.pass = program::AmdCalibrationPass::kTimedMask;
    premature.run_generation = "mask-before-alignment";
    premature.position = reader->duration() - GST_SECOND;
    const auto rejected = program::RunAmdCalibrationGraph(premature);
    Check(absl::IsFailedPrecondition(rejected) && rejected.message().find("completed alignment") != std::string::npos,
          "Timed mask preparation was allowed to solve at the mask frame");
    Check(read_saved()["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "pending" &&
              !fs::exists(game_storage::StatePath(game, "autooptimiser_out.pto")),
          "A premature timed mask pass published an alignment");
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
  Check(reader->Seek(position));
  const auto* expected = Take(reader->Peek());
  Check(expected != nullptr, "Missing source pair at the calibration reference");
  const std::array<GstClockTime, 2> reference_pts{expected->cameras[0].source_pts, expected->cameras[1].source_pts};
  const std::array<GQuark, 2> reference_uris{expected->cameras[0].source_uri, expected->cameras[1].source_uri};
  g_setenv("HSTREAM_STITCH_CALIBRATION_INSPECTION", "1", TRUE);
  std::string alignment_generation, published_mask;
  pass.validated_mask_fingerprint = &published_mask;
  pass.validated_hugin_generation = &alignment_generation;
  Check(program::RunAmdCalibrationGraph(pass));
  Check(!alignment_generation.empty(), "Alignment returned no Hugin generation");
  Check((!published_mask.empty()) == automatic_mask, "Only a mask-producing pass must return its mask fingerprint");
  g_unsetenv("HSTREAM_STITCH_CALIBRATION_INSPECTION");
  const auto manifest = game_storage::StateDirectory(game) / "calibration-frame-inspection" / owner / "frames.yaml";
  const auto pair = YAML::LoadFile(manifest.string())["pairs"][0];
  for (unsigned i = 0; i < 2; ++i) {
    const auto camera = pair[i ? "right" : "left"];
    std::unique_ptr<gchar, decltype(&g_free)> path(
        g_filename_from_uri(g_quark_to_string(reference_uris[i]), nullptr, nullptr), g_free);
    Check(
        path && fs::equivalent(path.get(), camera["path"].as<std::string>()) &&
            std::llround(camera["source_seconds"].as<double>() * GST_SECOND) == static_cast<int64_t>(reference_pts[i]),
        "Alignment used a different source pair from the reserved reference");
  }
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
    published_mask.clear();
    Check(program::RunAmdCalibrationGraph(pass));
    Check(!published_mask.empty(), "Timed calibration returned no mask fingerprint");
    const auto frame = read_saved()["rink"]["mask_frame"];
    Check(
        frame["selection"].as<std::string>() ==
                Take(stitching::read_rink_mask_frame_time(launch.configuration.values)) &&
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
  pass.mask_time = "-1";
  pass.position = reader->duration() - GST_SECOND;
  Check(absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)), "Timed mask accepted no alignment receipt");
  pass.expected_hugin_generation = alignment_generation;
  {
    // Replace the published logical generation while the owner, cameras and valid map files remain identical.
    // The next load adopts a content-based ID for a map set with no sidecar.
    const auto original = read_saved();
    const auto sidecar = game_storage::StatePath(game, "stitching_generation_id");
    const auto previous = game_storage::StatePath(game, "original_generation_id");
    fs::rename(sidecar, previous);
    {
      const auto maps = Take(stitching::lock_validated_stitching_artifacts(game.string(), 2048));
      Check(maps.artifact_lock && maps.generation_id != alignment_generation, "Expected a different valid generation");
    }
    const auto replaced = program::RunAmdCalibrationGraph(pass);
    Check(
        !replaced.ok() && alignment_generation == pass.expected_hugin_generation &&
            YAML::Dump(read_saved()) == YAML::Dump(original) &&
            !fs::exists(game_storage::StatePath(game, "rink_mask_0.png")),
        "Timed mask published or adopted replacement maps for the same calibration owner");
    fs::rename(previous, sidecar);
  }
  {
    const auto original = read_saved();
    auto changed = YAML::Clone(original);
    launch.frame_offsets[0] += 1;
    changed["game"]["stitching"]["frame_offsets"]["left"] = launch.frame_offsets[0];
    Check(stitching::publish_game_config(game, YAML::Dump(changed) + "\n"));
    const auto stale = program::RunAmdCalibrationGraph(pass);
    Check(
        absl::IsFailedPrecondition(stale) && !read_saved()["rink"]["mask_frame"].IsDefined(),
        "Rink mask accepted an open reader with different synchronization");
    launch.frame_offsets = inputs.frame_offsets;

    // The reader and offsets are unchanged. Its synchronization receipt belongs
    // to the reserved inputs even when the edit precedes graph startup.
    changed = YAML::Clone(original);
    const auto chapter = inputs.chapters[0].front().filename().string();
    auto starts = changed["game"]["stitching"]["input_start_times"];
    starts[chapter] = starts[chapter].as<double>(0.) + 5.;
    Check(stitching::publish_game_config(game, YAML::Dump(changed) + "\n"));
    const auto edited = program::RunAmdCalibrationGraph(pass);
    Check(
        absl::IsAborted(edited) && YAML::Dump(read_saved()) == YAML::Dump(changed),
        "Rink mask adopted a camera start receipt edited after its reservation");
    Check(stitching::publish_game_config(game, YAML::Dump(original) + "\n"));
  }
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
  auto& settings = launch.configuration.values;
  settings["stitching"]["rink_mask_frame_time"] = pass.mask_time;
  const auto previous_frame = YAML::Dump(read_saved()["rink"]["mask_frame"]);
  Check(
      absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)) &&
          YAML::Dump(read_saved()["rink"]["mask_frame"]) == previous_frame,
      "Timed pass accepted a retained mask for a different saved selection");
  Check(reader->Seek(pass.position));
  Check(!Take(reader->Read()), "Test recording must end inside the requested frame interval");
  auto saved = read_saved();
  saved["stitching"]["rink_mask_frame_time"] = pass.mask_time;
  Check(stitching::publish_game_config(game, YAML::Dump(saved) + "\n"));
  settings["stitching"]["rink_mask_frame_time"] = mask_time;
  Check(
      absl::IsFailedPrecondition(program::RunAmdCalibrationGraph(pass)) &&
          YAML::Dump(read_saved()["rink"]["mask_frame"]) == previous_frame,
      "Timed pass accepted a different launch selection");
  settings["stitching"]["rink_mask_frame_time"] = pass.mask_time;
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
  pass.pass = program::AmdCalibrationPass::kTimedMask;
  const auto eos = program::RunAmdCalibrationGraph(pass);
  Check(absl::IsDataLoss(eos), eos.ToString().c_str());
  pass.run_generation = "cancel";
  pass.pass = program::AmdCalibrationPass::kAlignment;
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
