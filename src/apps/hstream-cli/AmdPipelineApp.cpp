// These come before Xlib.h, which defines Status, Bool, None and Success
// as macros. Keep the blank line: .clang-format ranks <*.h> first, so without
// a block break a whole-file format hoists Xlib above them, past the #undef.
#include "hstream/src/apps/hstream-cli/benchmark/DecodeBenchmark.h"
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/common/PreviewResolution.h"
#include "hstream/src/libs/scoreboard/CameraClock.h"

#include <X11/Xlib.h>
#undef Status
#include <fcntl.h>
#include <gst/gst.h>
#include <sys/prctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <functional>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>

#include "AmdCalibrationAssets.h"
#include "AmdPipelineOptions.h"
#include "AmdPlaybackRecord.h"
#include "AmdPlayerFrameScan.h"
#include "AmdProgressScreen.h"
#include "PipelineRuntimePaths.h"
#include "PlaybackProgress.h"
#include "RuntimePropertyAllowlist.h"
#include "StitcherOnePassConfig.h"
#include "TelemetryConfiguration.h"
#include "absl/cleanup/cleanup.h"
#include "hstream/src/gst-plugins/gst-amd-program/AmdProgramGraph.h"
#include "hstream/src/gst-plugins/gst-rink-map/RinkMapOverlay.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/GpuMemoryProfile.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/media/AudioCoverage.h"
#include "hstream/src/libs/media/AudioPlaylist.h"
#include "hstream/src/libs/media/ClipFrames.h"
#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/program/AmdCalibrationGraph.h"
#include "hstream/src/libs/program/AmdProgramAdmission.h"
#include "hstream/src/libs/program/AmdStitchedPlayback.h"
#include "hstream/src/libs/program/AmdVideoStages.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/CalibrationSources.h"
#include "hstream/src/libs/program/HipDetectorConfig.h"
#include "hstream/src/libs/program/PreviewOverlayConfig.h"
#include "hstream/src/libs/program/ProgramArchiveConfig.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramCalibrationGeneration.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"
#include "hstream/src/libs/program/ProgramFileOutput.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramOutputRotation.h"
#include "hstream/src/libs/program/ProgramRunConfiguration.h"
#include "hstream/src/libs/program/ProgramRunner.h"
#include "hstream/src/libs/program/ProgramRuntimeControl.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/program/ProgramTelemetryConfig.h"
#include "hstream/src/libs/program/RecordedSeekCamera.h"
#include "hstream/src/libs/program/RuntimeProperties.h"
#include "hstream/src/libs/program/StreamingProgram.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/program/VaProgramSink.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace {
// The explicitly selected graph also runs when capture needs its telemetry writer.
#ifdef HSTREAM_STREAMING_PROGRAM
constexpr bool kStreamingByDefault = true;
#else
constexpr bool kStreamingByDefault = false;
#endif
static_assert(std::atomic<int>::is_always_lock_free, "Signal cancellation requires lock-free atomics");
std::atomic<int> interrupted{0};
// A stop the calibration read from the game's owner. It stays read: the owner's record is asked
// through a lock that does not wait, and a later look can find it busy.
std::atomic<bool> owner_stop_read{false};
void Stop(int signal) {
  // SIGINT is the desktop's graceful Stop. SIGTERM (including parent death)
  // always cancels, and a later SIGINT must never downgrade that cancellation.
  if (signal == SIGTERM)
    interrupted.store(signal, std::memory_order_relaxed);
  else {
    int running = 0;
    interrupted.compare_exchange_strong(running, signal, std::memory_order_relaxed);
  }
}
// The screen a signal must put back. A run installs its own handlers once it
// is ready to stop gracefully; until then the terminal is in the alternate
// screen with no cursor, and a signal that kills the process would leave it
// there for the shell. These handlers restore it and then let the signal do
// what it would have done.
std::atomic<hm::TerminalProgressUi*> drawing_screen{nullptr};
static_assert(
    std::atomic<hm::TerminalProgressUi*>::is_always_lock_free,
    "A signal handler reads this pointer, so it must be lock-free");
void RestoreAndRaise(int signal) {
  if (auto* screen = drawing_screen.exchange(nullptr, std::memory_order_relaxed))
    screen->restoreTerminalForInterrupt();
  std::signal(signal, SIG_DFL);
  std::raise(signal);
}
// HSTREAM_AMD_PREVIEW_OFFSCREEN=1 draws the Program preview into no window, on
// the GPU's own render node. It is for a host without an accelerated X11
// display, where the preview and its protocol are qualified: nothing is shown.
bool PreviewOffscreen() {
  const auto* value = std::getenv("HSTREAM_AMD_PREVIEW_OFFSCREEN");
  if (!value || std::string_view(value) == "0")
    return false;
  if (std::string_view(value) != "1")
    throw std::runtime_error("HSTREAM_AMD_PREVIEW_OFFSCREEN is 0 or 1");
  return true;
}
bool RenderVideo(const hm::program::AmdPipelineOptions& args) {
  return args.sinks.count("RENDER") && args.show_scale != 0.0;
}
bool DrainRequested() {
  return interrupted.load(std::memory_order_relaxed) == SIGINT;
}
bool AbortRequested() {
  return interrupted.load(std::memory_order_relaxed) == SIGTERM;
}
struct Failure : std::runtime_error {
  absl::Status status;
  explicit Failure(absl::Status value) : std::runtime_error(value.ToString()), status(std::move(value)) {}
};
void Status(const absl::Status& status) {
  if (!status.ok())
    throw Failure(status);
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
void Require(bool ok, const std::string& message) {
  if (!ok)
    throw Failure(absl::InvalidArgumentError(message));
}
// A Program launch that draws or reads its scoreboard at corners nobody has
// saved needs the selector. The shared cropper has it, and the default runner
// draws saved corners only, so that launch plays on the shared graph.
bool NeedsScoreboardSelector(
    const hm::program::AmdPipelineOptions& args,
    const hm::program::ProgramLaunchConfig& launch) {
  return !args.calibration_only && Take(hm::program::ProgramScoreboardUnselected(launch.configuration));
}
class Cancellation {
 public:
  Cancellation(
      hm::gpu::VaStereoVideo& source,
      hm::media::AudioPlaylist* audio,
      const std::vector<std::unique_ptr<hm::program::VaProgramSink>>& outputs,
      uint64_t poll)
      : worker_([&, audio, poll] {
          std::unique_lock<std::mutex> lock(mutex_);
          while (!done_) {
            if (AbortRequested()) {
              source.Cancel();
              if (audio)
                audio->Cancel();
              for (const auto& output : outputs)
                output->Cancel();
              return;
            }
            wake_.wait_for(lock, std::chrono::nanoseconds(poll), [&] { return done_; });
          }
        }) {}
  ~Cancellation() {
    {
      std::lock_guard<std::mutex> lock(mutex_);
      done_ = true;
    }
    wake_.notify_all();
    worker_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  bool done_{false};
  std::thread worker_;
};
hm::gpu::VaVideoReaderConfig Reader(
    const hm::program::ProgramLaunchConfig& launch,
    size_t camera,
    const std::filesystem::path& render_node,
    bool streaming) {
  const auto metadata =
      Take(hm::media::ReadMp4VideoTrack(launch.chapters[camera].at(0), launch.amd.operation_timeout_ns, {}));
  hm::gpu::VaVideoReaderConfig reader{
      metadata.codec == hm::media::VideoCodec::kHevc ? hm::gpu::VaVideoCodec::kHevc : hm::gpu::VaVideoCodec::kH264,
      GST_VIDEO_FORMAT_P010_10LE,
      render_node,
      launch.amd.reader_queue_frames,
      launch.amd.operation_timeout_ns,
      launch.amd.cancellation_poll_ns};
  if (streaming)
    reader.maximum_output_surfaces = launch.amd.graph_reader_pool_frames;
  return reader;
}
std::filesystem::path RenderNode(int gpu_id) {
  char pci[32]{};
  const auto device = hipDeviceGetPCIBusId(pci, sizeof(pci), gpu_id);
  Require(device == hipSuccess, std::string("Cannot select AMD GPU: ") + hipGetErrorString(device));
  return std::filesystem::path(std::string("/dev/dri/by-path/pci-") + pci + "-render");
}

bool LowMemory(const hm::program::ProgramLaunchConfig& launch) {
  const auto& layers = launch.configuration.layers;
  const auto profile = Take(hm::inference::ReadGpuMemoryProfile({layers.at(0), layers.at(1), layers.at(3)}));
  const auto memory = hm::inference::GpuTotalMemoryBytes(launch.amd.gpu_id);
  return profile == "low" || (profile == "auto" && memory.ok() && hm::inference::UseLowMemoryProfile(*memory));
}

std::unique_ptr<hm::gpu::VaStereoVideo> OpenProgramCameras(
    const hm::program::ProgramLaunchConfig& launch,
    const std::filesystem::path& node,
    bool streaming,
    const std::function<bool()>& cancelled) {
  return Take(
      hm::gpu::VaStereoVideo::Create(
          {{Reader(launch, 0, node, streaming), Reader(launch, 1, node, streaming)},
           launch.chapters,
           launch.frame_offsets},
          cancelled));
}

void EnforceCalibrationCount(const char* name, unsigned count) {
  if (const char* current = std::getenv(name); current && *current) {
    unsigned requested{};
    const auto* end = current + std::strlen(current);
    const auto parsed = std::from_chars(current, end, requested);
    Require(
        parsed.ec == std::errc{} && parsed.ptr == end && requested == count,
        std::string(name) + " conflicts with the calibration settings");
  } else {
    Require(::setenv(name, std::to_string(count).c_str(), 1) == 0, std::string("Cannot export ") + name);
  }
}

// A launch that calibrates replaces what a recording of the game was made with.
void RequireOriginalCalibrationUnused(
    const hm::program::AmdPipelineOptions& args,
    const hm::program::ProgramLaunchConfig& launch) {
  Require(
      !args.require_telemetry_replay &&
          Take(hm::recording::ReadReplaySelection(launch.configuration.values)).mode == hm::recording::ReplayMode::kOff,
      "Historical telemetry requires its original completed calibration");
}

// A launch whose stitched output is rotated otherwise than the output the
// game's rink mask was made for. The NVIDIA launcher drops that mask and the
// scoreboard polygon at such a launch and makes the mask again; this drops
// them for the calibration the launch has reserved, and that calibration's
// mask pass makes the mask. Returns whether an output was dropped.
bool RetireOutputOfAnotherRotation(
    hm::program::ProgramLaunchConfig& launch,
    double rotation,
    const std::string& reserved_owner) {
  const auto saved = hm::program::SavedOutputRotation(launch.saved_game);
  // The polygon goes under either of its keys, corners and the zeros that switch a scoreboard off alike.
  const auto held = [&](const char* key) {
    const auto polygon = hm::get_node(launch.saved_game, key);
    return polygon && !polygon->IsNull();
  };
  const bool had_polygon =
      held("rink.scoreboard.perspective_polygon") || held("pipeline.hmplaycropper.scoreboard-perspective-polygon");
  if (!Take(hm::program::DropOutputOfAnotherRotation(launch.game, launch.saved_game, rotation, reserved_owner)))
    return false;
  const auto degrees = [](double angle) {
    char text[32];
    return std::string(text, std::to_chars(text, text + sizeof(text), angle).ptr);
  };
  // Where it draws or reads the board and has no scoreboard camera, the
  // Program that follows the mask asks for the corners again: said here,
  // where the launch drops them. A scoreboard camera has no corners to
  // choose, and a launch that neither draws the board nor reads it has no use
  // for any (`ProgramScoreboardUnselected`).
  g_print(
      "The stitched output is rotated by %s degrees and the game's rink mask was made for %s: making the mask "
      "again.%s\n",
      degrees(rotation).c_str(),
      degrees(*saved).c_str(),
      had_polygon ? " The scoreboard polygon saved for that output is dropped: where it draws or reads the board "
                    "and has no scoreboard camera, the Program that follows asks for the corners again at its first "
                    "picture"
                  : "");
  return true;
}

hm::program::ProgramCalibrationRequest Calibrate(
    const hm::program::AmdPipelineOptions& args,
    hm::program::ProgramLaunchConfig& launch,
    GstClockTime start) {
  using hm::program::AmdCalibrationPass;
  using Cleanup = hm::stitching::StitchingCalibrationCleanup;
  const auto cancelled = [] {
    if (interrupted.load(std::memory_order_relaxed) || owner_stop_read.load(std::memory_order_relaxed))
      return true;
    if (!hm::game_operation::CancellationRequested())
      return false;
    owner_stop_read.store(true, std::memory_order_relaxed);
    return true;
  };
  const auto check = [&] {
    if (cancelled())
      throw Failure(absl::CancelledError("Stitching calibration cancelled"));
  };
  check();
  const bool make_mask = !args.calibration_only || args.calibration_with_mask;
  const double rotation = Take(hm::program::ResolveCalibrationRotation(launch.configuration));
  // A mask is about to be made unless the game's saved one is of this output
  // already. It is made only for a rotation NVIDIA names: refused here before
  // the calibration reserves anything.
  if (make_mask && (args.force_reconfigure || hm::program::SavedOutputRotation(launch.saved_game) != rotation))
    Status(hm::program::ValidateMaskRotation(rotation));
  auto owner = args.expected_invalidation;
  if (const char* value = std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID"); value && *value) {
    Require(!owner || *owner == value, "Conflicting calibration owners in the launch");
    owner = value;
  }
  EnforceCalibrationCount(
      "HM_MAX_CONTROL_POINTS", Take(hm::stitching::read_control_point_limit(launch.configuration.values)));
  EnforceCalibrationCount(
      "HM_STITCH_CALIBRATION_FRAME_COUNT", Take(hm::program::ResolveCalibrationFrameCount(launch.configuration)));
  auto reserved = Take(
      hm::program::ReserveProgramCalibration(launch, owner, args.force_reconfigure, start, args.saved_stitch_time));
  Require(
      ::setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", reserved.owner.c_str(), 1) == 0,
      "Cannot export the reserved calibration owner");
  // The desktop leaves an owned alignment in place when it invalidates just
  // the rink mask. Use the camera paths and offsets that made those maps.
  const bool pending_mask = reserved.cleanup == Cleanup::kNone && hm::program::HasPendingProgramMask(launch.saved_game);
  const bool reuse_maps = reserved.alignment_complete || pending_mask;
  const bool reuse_cameras = Take(hm::program::ReuseAmdCalibrationCameras(launch.saved_game, reuse_maps));
  hm::program::ProgramCalibrationRequest playback{args.saved_stitch_time, reserved.owner};
  auto& completed = playback.restart.emplace();
  if (reuse_cameras) {
    completed.camera_fingerprint = Take(hm::stitching::CalibrationCameraFingerprint(launch.saved_game));
    auto saved = Take(
        hm::program::LoadProgramLaunchConfig(
            args.game,
            launch.application_file,
            args.options,
            args.settings_overlay,
            hm::program::LaunchStages::kStitching));
    Status(hm::stitching::ValidateCalibrationCameraFingerprint(saved.saved_game, completed.camera_fingerprint));
    Status(hm::program::ValidateSavedCalibrationSources(saved, saved.saved_game));
    launch.chapters = std::move(saved.chapters);
    launch.frame_offsets = saved.frame_offsets;
    launch.flips = saved.flips;
  }
  const auto width = Take(hm::program::ResolveCalibrationMaxWidth(launch.configuration));
  if (reuse_maps) {
    auto maps = Take(hm::stitching::lock_validated_stitching_artifacts(launch.game.string(), width));
    Require(bool(maps.artifact_lock), "The retained alignment no longer matches the saved artifacts");
    completed.hugin_generation = std::move(maps.generation_id);
  }
  // Materialization captures the frozen frames of a generation that is still to be solved.
  Require(
      !args.materialize_selected_frames || !reserved.alignment_complete,
      "Selected-frame materialization requires a pending one-pass selection");
  if (reserved.alignment_complete) {
    if (!make_mask) {
      Status(
          hm::program::CompleteProgramAlignment(
              launch, reserved.owner, completed.hugin_generation, completed.camera_fingerprint, true));
      return playback;
    }
    const double angle = rotation;
    const auto mask_status =
        hm::get_node_value(launch.saved_game, "hstream_ui.stitching_calibration.rink_mask_status", std::string());
    hm::stitching::FieldMaskSelection selected{
        Take(hm::stitching::read_rink_mask_frame_time(launch.configuration.values)), {}};
    if (mask_status != "omitted" && mask_status != "pending" &&
        hm::stitching::is_field_mask_configured_for_stitching_config(
            launch.game.string(), width, angle, reserved.owner, std::nullopt, &selected)) {
      completed.mask_fingerprint = std::move(selected.fingerprint);
      return playback;
    }
  }
  check();
  Status(hm::program::PrepareAmdCalibrationAssets(
      launch.application_file, launch.configuration.values, launch.saved_game, reuse_cameras, make_mask, cancelled));
  check();
  if (reserved.cleanup != Cleanup::kNone) {
    const auto cleanup = reserved.cleanup;
    Status(
        cleanup == Cleanup::kControlPoints
            ? hm::stitching::clean_stitching_artifacts_from_control_points(launch.game.string(), reserved.owner)
            : hm::stitching::clean_stitching_artifacts(launch.game.string(), reserved.owner));
    hm::stitching::StitchingCalibrationPlan plan;
    plan.owner = reserved.owner;
    plan.start_stage = launch.saved_game["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>();
    plan.cleanup = cleanup;
    Status(hm::stitching::CompleteStitchingCalibrationCleanup(launch.game, plan, launch.saved_game));
    const auto reference = launch.configuration.values["stitching"]["stitch_frame_time"].as<std::string>();
    launch = Take(
        hm::program::LoadProgramLaunchConfig(
            args.game,
            launch.application_file,
            args.options,
            args.settings_overlay,
            hm::program::LaunchStages::kPrepareCalibration));
    // Reload the camera inputs removed by cleanup, keeping the normalized
    // reference that this generation reserved, including --stitch-frame-time.
    launch.configuration.values["stitching"]["stitch_frame_time"] = reference;
  }
  if (!reuse_cameras) {
    auto fresh = Take(
        hm::program::PrepareCalibrationSources(
            launch.game, launch.configuration, launch.saved_game, reserved.owner, args.force_reconfigure, cancelled));
    launch.chapters = std::move(fresh.chapters);
    launch.frame_offsets = fresh.frame_offsets;
    launch.flips = fresh.flips;
    completed.camera_fingerprint = std::move(fresh.camera_fingerprint);
  }
  const auto node = RenderNode(launch.amd.gpu_id);
  Status(hm::gpu::SetVaImportMode(launch.amd.va_import));
  auto reader = OpenProgramCameras(launch, node, true, cancelled);
  const auto& left = reader->video_info(0);
  const auto& right = reader->video_info(1);
  const auto rate = Take(hm::media::ResolveStereoFrameRates(left.fps_n, left.fps_d, right.fps_n, right.fps_d));
  const auto mask_time = Take(hm::stitching::read_rink_mask_frame_time(launch.configuration.values));
  const auto reference = launch.configuration.values["stitching"]["stitch_frame_time"].as<std::string>();
  const auto at = Take(
      hm::program::PlanCalibrationPositions(
          hm::stitch_frame_time_to_nanoseconds(reference),
          start,
          make_mask ? mask_time : "auto",
          reader->duration(),
          rate.fps_n,
          rate.fps_d));
  // A mask of a selected time keeps the frame it is made from, and its pass
  // reads that store's byte limits, a setting of the launch's own. Read here,
  // limits no pass would take turn the launch down with nothing dropped.
  if (make_mask && at.mask_ns)
    Status(hm::stitching::ReadRinkMaskInputLimits(launch.configuration.values).status());
  std::string materialized;
  const auto run = [&](AmdCalibrationPass pass, GstClockTime position) {
    const auto token = Take(hm::game_operation::NewToken());
    Status(
        hm::program::RunAmdCalibrationGraph(
            {launch,
             *reader,
             pass,
             reserved.owner,
             token,
             mask_time,
             completed.camera_fingerprint,
             position,
             start,
             cancelled,
             completed.hugin_generation,
             &completed.hugin_generation,
             &completed.mask_fingerprint,
             args.materialize_selected_frames ? &materialized : nullptr}));
    if (pass == AmdCalibrationPass::kAlignment && !args.materialize_selected_frames)
      Status(
          hm::program::CompleteProgramAlignment(
              launch, reserved.owner, completed.hugin_generation, completed.camera_fingerprint, !make_mask));
  };
  // A mask is about to be made, and the game may still name the output of
  // another rotation. The mask's publication does not replace a completed
  // calibration's, and where the calibration is pending, as when the desktop
  // invalidated the mask alone, it would leave the new mask beside the old
  // record. So that output goes first, whatever the state of the calibration
  // this launch has reserved. It goes here and no earlier: the reservation,
  // the models, the cameras, the positions and the mask input's limits have
  // taken the launch by now, and what can still fail is the machine's. A
  // cleanup has removed the output itself. A saved view edit is left to its
  // passes. The last look for a stop comes first: a stop that arrived earlier
  // leaves the saved output as it was.
  check();
  if (make_mask && reserved.cleanup == Cleanup::kNone)
    RetireOutputOfAnotherRotation(launch, rotation, reserved.owner);
  // The NVIDIA launcher takes a rotated mask for stale unless the game records
  // the rotation it was made for, and writes that record when it commits to
  // the mask. Written here, before the first pass, a launch stopped later
  // leaves no published mask without its record. The game names no output by
  // now, or one of this rotation, but for a saved view edit that is pending:
  // there this writes nothing, and the record is a later call's.
  const auto record = [&] {
    if (make_mask)
      Status(hm::program::RecordMaskRotation(launch.game, reserved.owner, rotation));
  };
  record();
  if (!reserved.alignment_complete || (make_mask && !at.mask_ns)) {
    run(make_mask && !at.mask_ns ? AmdCalibrationPass::kAlignmentWithAutoMask : AmdCalibrationPass::kAlignment,
        at.alignment_ns);
  }
  if (make_mask && at.mask_ns) {
    // A view edit's alignment pass has committed the edit and left no output
    // named: its mask's record goes ahead of the mask pass too. Everywhere
    // else this writes nothing.
    record();
    run(AmdCalibrationPass::kTimedMask, *at.mask_ns);
  }
  // Where the pass that commits a view edit also makes the mask, an automatic
  // one, the record is this call's, and a launch stopped between that mask's
  // publication and here leaves the mask beside the old record, or beside
  // none. Everywhere else this writes nothing too.
  record();
  check();
  // The NVIDIA application's record of a verified, retained bundle.
  if (args.materialize_selected_frames)
    g_print("HSTREAM_MATERIALIZATION status=complete selection=%s\n", materialized.c_str());
  return playback;
}

hm::pano::BlendSettings StitchBlend(const hm::program::ProgramLaunchConfig& launch) {
  auto blend = hm::pano::BlendSettings::HardSeam();
  switch (Take(hm::stitching::ParseBlendMode(launch.blend.mode))) {
    case hm::stitching::BlendMode::kLaplacian:
      blend =
          hm::pano::BlendSettings::Laplacian(launch.configuration.values["stitching"]["max_blend_levels"].as<int>());
      break;
    case hm::stitching::BlendMode::kAlpha:
      blend = hm::pano::BlendSettings::Alpha(launch.blend.feather_fraction);
      break;
    case hm::stitching::BlendMode::kHardSeam:
      break;
  }
  return blend;
}

// Measures synchronized camera pairs through the saved stitcher and, for the
// detection benchmark, through the selected detector as Program runs it: on
// every stitched frame, with nothing consuming the detections.
void RunBenchmark(const hm::program::AmdPipelineOptions& args) {
  const bool detection = args.benchmark_detection;
  Require(
      args.sinks == std::set<std::string>{"FAKE"} && (args.limit || args.clip_end) && !args.realtime,
      "A benchmark requires FAKE output and a finite video duration");
  const auto root = Take(hm::baseline_config::resolve_root());
  const auto launch = Take(
      hm::program::LoadProgramLaunchConfig(
          args.game,
          args.applications.empty() ? root / "ds_hockey_app_config.yaml"
                                    : std::filesystem::path(args.applications.front()),
          args.options,
          args.settings_overlay,
          detection ? hm::program::LaunchStages::kProgram : hm::program::LaunchStages::kStitching));
  const auto& cfg = launch.configuration.values;
  // A benchmark measures the default runner's stitch stage, which does not
  // rotate. A rotation in the settings would be measured as if it were not
  // there, as the option's would: both are refused.
  Require(
      Take(hm::program::ResolveCalibrationRotation(launch.configuration)) == 0,
      "A benchmark measures the unrotated stitch: its settings rotate the stitched output "
      "(stitching.post_stitch_rotate_degrees)");
  Require(!detection || cfg["stitching"]["enabled"].as<bool>(), "The detection benchmark measures stitched frames");
  // Historical telemetry reuse replaces the detector; there is then nothing to measure.
  Require(
      !detection || !launch.inference_file.empty(),
      "The detection benchmark needs a detector: turn off historical telemetry reuse");
  // The saved Playback start, which is read only where no option gives the start.
  const auto saved_start = [&cfg] { return cfg["playback"]["start_seconds"].as<std::string>(); };
  const auto start = args.start ? *args.start : hm::hhmmss_to_nanoseconds(saved_start());
  // The benchmark's length: its limit, or its clip end less its start, each time read to the nearest nanosecond.
  const auto start_nearest = args.start ? *args.start_nearest : hm::hhmmss_to_nearest_nanoseconds(saved_start());
  if (args.clip_end)
    Take(hm::ClipEndWatchdogSeconds(start_nearest, *args.clip_end_nearest, args.limit_nearest.value_or(0)));
  const uint64_t length = args.clip_end ? *args.clip_end_nearest - start_nearest : *args.limit_nearest;
  const int interval = cfg["pipeline"]["application"]["perf-measurement-interval-sec"].as<int>();
  Require(interval > 0, "Benchmark FPS interval must be positive");
  const auto node = RenderNode(launch.amd.gpu_id);
  Status(hm::gpu::SetVaImportMode(launch.amd.va_import));
  const auto source = Take(
      hm::gpu::VaStereoVideo::Create(
          {{Reader(launch, 0, node, kStreamingByDefault), Reader(launch, 1, node, kStreamingByDefault)},
           launch.chapters,
           launch.frame_offsets},
          {}));
  Require(start < source->duration(), "Benchmark starts past the end of the camera pair");
  Status(source->Seek(start));
  std::unique_ptr<hm::program::AmdStitcher> stitcher;
  if (cfg["stitching"]["enabled"].as<bool>()) {
    stitcher = Take(
        hm::program::AmdStitcher::Create(
            {launch.game,
             launch.amd.gpu_id,
             StitchBlend(launch),
             launch.amd.compact_stitch_workspace,
             launch.use_cuda_pano_n,
             launch.flips,
             {args.saved_stitch_time,
              args.expected_invalidation,
              static_cast<size_t>(Take(hm::program::ResolveCalibrationMaxWidth(launch.configuration)))}},
            1,
            false));
    g_print("Stitched canvas size: %d x %d\nhmstitcher: using HIP FP16\n", stitcher->width(), stitcher->height());
  }
  hipDeviceProp_t properties{};
  Require(hipGetDeviceProperties(&properties, launch.amd.gpu_id) == hipSuccess, "Cannot identify benchmark GPU");
  g_print("HSTREAM_BENCHMARK_DEVICE name=%s node=%s\n", properties.name, node.c_str());
  std::unique_ptr<hm::program::AmdDetector> detector;
  if (detection) {
    const auto model =
        Take(hm::program::PrepareProgramDetector(launch.inference_file, launch.inference, {}, launch.tiling));
    detector = Take(
        hm::program::AmdDetector::Create(
            hm::program::MakeHipDetectorConfig(
                model,
                launch.amd.gpu_id,
                launch.amd.maximum_inference_io_bytes,
                launch.amd.model_cache,
                launch.tiling)));
    // The runner compares this record with the case it asked for.
    g_print(
        "HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=%s precision=%s tiled=%d sink=discard "
        "model=%s\n",
        launch.inference_file.filename().c_str(),
        model.fp16 ? "fp16" : "fp32",
        launch.tiling.has_value(),
        model.onnx.c_str());
  } else {
    // Each released pair (and its completed GPU panorama, when enabled) is the discard sink.
    g_print(
        "HSTREAM_STITCH_BENCHMARK backend=amd source=va-stereo mode=%s sink=discard\n",
        stitcher ? launch.blend.mode.c_str() : "decode");
  }
  // The runner ends a run by the wall clock with an interrupt. From here one finishes the pair in
  // hand and reports what was measured, as the end of the interval does; SIGTERM cancels. Until
  // here either still ends the process at once, so stopping a model compilation needs no wait.
  std::signal(SIGTERM, Stop);
  std::signal(SIGINT, Stop);
  using Clock = std::chrono::steady_clock;
  const auto begin = Clock::now();
  auto last = begin;
  uint64_t frames = 0, previous = 0, detections = 0, frame_limit = 0;
  while (auto pair = Take(source->Read())) {
    if (!frames) {
      // As many pairs as Program delivers for the same limit or clip end.
      const auto& rate = pair->cameras[0].info;
      const auto count = hm::media::ClipFrameCount(length, rate.fps_n, rate.fps_d);
      Require(count.has_value() && *count, "The benchmark's duration has no frame count at the cameras' rate");
      frame_limit = *count;
    }
    if (stitcher) {
      const auto& a = pair->cameras[0];
      const auto& b = pair->cameras[1];
      const auto panorama = Take(stitcher->Process(a.sample.get(), b.sample.get(), {a.display, b.display}));
      // The detections are complete on the host when this returns; discarding them is the sink.
      if (detector)
        detections += Take(detector->Process(*panorama)).size();
    }
    ++frames;
    const auto now = Clock::now();
    if (now - last >= std::chrono::seconds(interval)) {
      g_print(
          "**PERF: %.3f (%.3f) | pairs=%" G_GUINT64_FORMAT " interval-ns=%" G_GINT64_FORMAT "\n",
          (frames - previous) / std::chrono::duration<double>(now - last).count(),
          frames / std::chrono::duration<double>(now - begin).count(),
          frames - previous,
          gint64(std::chrono::duration_cast<std::chrono::nanoseconds>(now - last).count()));
      previous = frames;
      last = now;
    }
    if (AbortRequested())
      throw Failure(absl::CancelledError("Benchmark cancelled"));
    if (DrainRequested() || frames >= frame_limit)
      break;
  }
  Require(frames != 0, "No frames in the benchmark interval");
  if (detection)
    g_print(
        "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=%" G_GUINT64_FORMAT " detections=%" G_GUINT64_FORMAT "\n",
        frames,
        detections);
  else
    g_print("HSTREAM_STITCH_BENCHMARK_COMPLETE frames=%" G_GUINT64_FORMAT "\n", frames);
}

// Prints one frame's playback record. Where the launch asked for the terminal
// screen, the record's numbers are shown there too.
void ReportProgress(
    hm::AmdPlaybackRecord& record,
    hm::TerminalProgressUi* screen,
    const hm::program::ProgressScreenRun& run,
    uint64_t place,
    uint64_t horizon,
    uint64_t duration,
    int fps_n,
    int fps_d,
    uint64_t generation) {
  const auto line = record.Line(place, horizon, duration, fps_n, fps_d, generation, std::chrono::steady_clock::now());
  g_print("%s\n", line.c_str());
  if (!screen)
    return;
  const auto& shown = record.shown();
  hm::program::ProgressScreenState state;
  state.position_ns = shown.position_ns;
  state.horizon_ns = shown.horizon_ns;
  if (shown.eta_ns != hm::kUnknownPlaybackTime)
    state.eta_ns = shown.eta_ns;
  state.speed = shown.speed;
  state.fps = shown.fps;
  state.average_fps = shown.average_fps;
  screen->update(hm::program::ProgressSnapshot(run, state));
}
void ClaimPipelineGame(const std::filesystem::path& game, std::filesystem::path& owned_game, std::string& owned_token) {
  auto admission = Take(hm::game_operation::Mutation(game));
  // Waiting for the game lock can take indefinitely and we own nothing yet.
  // Once it is held, keep cancellation cooperative through main's owner release.
  std::signal(SIGTERM, Stop);
  std::signal(SIGINT, Stop);
  const auto current = Take(admission->Read());
  if (current) {
    Status(admission->Authorize(hm::game_operation::Authorization(game)));
  } else {
    const auto token = Take(hm::game_operation::NewToken());
    auto owner = hm::game_operation::LocalOwner("pipeline", token, token);
    Status(admission->Claim(owner));
    owned_game = game;
    owned_token = token;
    hm::game_operation::RegisterAuthorization(owned_game, owned_token);
    ::setenv("HSTREAM_GAME_OPERATION_GAME", owned_game.c_str(), 1);
    ::setenv("HSTREAM_GAME_OPERATION_TOKEN", owned_token.c_str(), 1);
  }
}

void CleanStitching(
    const hm::program::AmdPipelineOptions& args,
    std::filesystem::path& owned_game,
    std::string& owned_token) {
  using namespace hm::stitching;
  const char* runtime_owner = std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  Require(
      !args.expected_invalidation || !runtime_owner || !*runtime_owner || *args.expected_invalidation == runtime_owner,
      "--clean-expected-invalidation-id conflicts with HSTREAM_CALIBRATION_INVALIDATION_ID");
  auto applications = args.applications;
  if (applications.empty()) {
    const auto runtime = hm::pipeline_internal::select_runtime_paths("/proc/self/exe", std::filesystem::current_path());
    applications.push_back((runtime.root / "configs/ds_hockey_app_config.yaml").string());
  }
  for (const std::filesystem::path application : applications) {
    if (application.extension() != ".yaml" && application.extension() != ".yml")
      continue;
    const auto launch = Take(
        hm::program::LoadProgramLaunchConfig(
            args.game, application, args.options, args.settings_overlay, hm::program::LaunchStages::kCleanStitching));
    const auto& config = launch.configuration.values;
    const auto flag = [&](const char* key) {
      return hm::parse_one_pass_bool(hm::get_node(config, key).value_or(YAML::Node()), false);
    };
    if (!flag("pipeline.application.complete-configuration") || !hm::StitcherOwnsCleanup(config))
      continue;
    ClaimPipelineGame(launch.game, owned_game, owned_token);
    // The desktop may own this recording on the cleaner's behalf. That claim
    // remains the authority through every edit and the final deletion.
    const auto operation_token = hm::game_operation::Authorization(launch.game);
    if (interrupted.load(std::memory_order_relaxed))
      throw Failure(absl::CancelledError("Stitching cleanup cancelled"));
    auto saved = YAML::Clone(launch.saved_game);
    std::string owner = args.expected_invalidation.value_or("");
    const bool active = flag("pipeline.hmstitcher.enable");
    // One hold of the artifact and configuration locks covers the checks, an explicit
    // reference edit, the cancellation of a pending view edit and the deletion. Admission
    // can wait behind another game owner, so the eligible stage's snapshot is compared
    // with the file first.
    const auto artifacts = Take(HuginProject::RecoverAndLock(launch.game));
    const auto lock = Take(GameConfigTransactionLock::Acquire(launch.game));
    const auto path = hm::game_storage::StatePath(launch.game, "config.yaml");
    const bool has_config = std::filesystem::exists(path);
    const auto latest = has_config ? YAML::LoadFile(path.string()) : YAML::Node(YAML::NodeType::Map);
    if (YAML::Dump(latest) != YAML::Dump(saved))
      throw Failure(absl::AbortedError("Game settings changed before stitching cleanup"));
    Status(recover_player_frame_selection(launch.game, saved).status());
    Status(ValidatePendingStitchingCleanup(
        saved,
        config,
        launch.configuration.ranks,
        args.saved_stitch_time.has_value(),
        /*owned=*/args.expected_invalidation.has_value()));
    // A reserved capture overrides inherited defaults. Only settings supplied
    // for this launch can disagree with it. The dedicated edit is reconciled below.
    const auto requested = args.saved_stitch_time
        ? std::nullopt
        : hm::get_node(launch.configuration.layers.back(), "stitching.stitch_frame_time");
    const auto& layers = launch.configuration.layers;
    const auto lower = requested || args.saved_stitch_time
        ? hm::config::MergeNodes(YAML::Clone(layers.at(0)), YAML::Clone(layers.at(1)), false)
        : YAML::Node();
    Status(ValidateStitchingCleanupReference(saved, lower, requested));
    // A completed capture edit checks the live output owner. An abandoned legacy
    // generation is retired in this document, which a refusal below never publishes.
    Status(reconcile_stitching_cleanup_output_locked(launch.game, saved));
    StitchFrameTimeEdit edit;
    if (args.saved_stitch_time) {
      edit = Take(ReconcileStitchingCleanupReference(
          saved,
          lower,
          config,
          hm::stitch_frame_time_to_nanoseconds(*args.saved_stitch_time),
          owner,
          launch.configuration.ranks));
      if (edit.changed)
        owner = saved["hstream_ui"]["stitching_calibration"]["invalidation_id"].as<std::string>();
    }
    if (args.start || hm::get_node(layers.back(), "playback.start_seconds")) {
      const auto start =
          args.start ? *args.start : Take(hm::program::ResolveProgramPlaybackStart(launch.configuration));
      Status(ValidateStitchingCleanupPlaybackStart(saved, start));
    }
    owner = Take(ResolveStitchingCleanupOwner(saved, owner, active));
    // A stage whose stitcher is active resumes the pending generation it finds, as a guard
    // would, and the worker then wants that generation's whole stamp. An edit that started a
    // generation has stamped it with the launch's sampling and checked the stamp; one that only
    // dropped a redundant reference has not.
    if (!edit.changed && !owner.empty() && !args.expected_invalidation)
      Status(ValidatePendingStitchingCleanup(
          saved, config, launch.configuration.ranks, /*edit_reference=*/false, /*owned=*/true));
    const bool from_points = args.clean == hm::program::AmdCleanMode::kControlPoints ||
        !Take(player_frame_selection_fingerprint(saved)).empty() ||
        (active && !owner.empty() &&
         hm::get_node_value(saved, "hstream_ui.stitching_calibration.stale_from", std::string()) == "features");
    // An explicit clean supersedes a pending view edit. The other cleaners cancel it in a
    // transaction of its own; this one, in the document it publishes below.
    const bool view_edit = HasStitchingReframeIntent(saved);
    if (view_edit)
      CancelStitchingReframeIntentLocked(saved);
    // The last look for a stop, before the first write. A stop that arrives earlier
    // leaves the game as it was, and a cleanup that has started writing finishes.
    const auto active_operation = lock->RequireActiveOperation(operation_token);
    if (absl::IsCancelled(active_operation))
      Stop(SIGTERM);
    Status(active_operation);
    if (interrupted.load(std::memory_order_relaxed))
      throw Failure(absl::CancelledError("Stitching cleanup cancelled"));
    // The edit is durable before an artifact goes, so a failed publication removes nothing.
    if (edit.publish || view_edit)
      Status(publish_game_config(launch.game, YAML::Dump(saved) + "\n"));
    hm::ScopedStepTimer timer("calibration", "invalidate", from_points ? "control-points" : "all");
    Status(clean_stitching_artifacts_locked(
        launch.game, saved, has_config || edit.publish || view_edit, /*preserve_synchronized_inputs=*/from_points));
    return;
  }
  throw Failure(absl::FailedPreconditionError("No active hmstitcher configuration is eligible for cleaning"));
}

// The player frame scan of Stitching Experiments: a completed baseline, sampled
// through the detector and its saved rink mask into a report. It calibrates
// nothing and has no output but the report.
void RunPlayerScan(
    const hm::program::AmdPipelineOptions& args,
    const std::filesystem::path& application,
    std::filesystem::path& owned_game,
    std::string& owned_token) {
  // A scan belongs to no calibration run. Its stitcher and its rink filter
  // read a calibration's owner from the environment, and an owner left over
  // from another launch would fail the baseline's own mask as superseded. The
  // NVIDIA application drops the same three for a scan.
  for (const char* name :
       {"HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_CALIBRATION_INVALIDATION_ID"})
    ::unsetenv(name);
  // The scan reads the detector itself whatever the game says of historical
  // telemetry, as the NVIDIA application's scan does.
  auto options = args.options;
  options.emplace_back("telemetry.reuse.mode=off");
  using hm::program::LaunchStages;
  const auto launch = Take(
      hm::program::LoadProgramLaunchConfig(
          args.game, application, options, args.settings_overlay, LaunchStages::kProgramOrCalibration));
  ClaimPipelineGame(launch.game, owned_game, owned_token);
  // What ordinary Play would calibrate first, a scan refuses.
  Require(launch.stages == LaunchStages::kProgram, "Player frame scanning requires a completed baseline calibration");
  const auto start = args.start ? *args.start : Take(hm::program::ResolveProgramPlaybackStart(launch.configuration));
  // An interrupt or a termination, and the game owner's stop, which is looked
  // for at the workflow's interval: the graph asks far more often than that.
  std::mutex owner_mutex;
  auto next_owner_check = std::chrono::steady_clock::time_point{};
  const auto owner_poll =
      std::chrono::milliseconds(launch.configuration.values["workflow"]["poll_interval_ms"].as<int64_t>());
  const auto cancelled = [&] {
    if (interrupted.load(std::memory_order_relaxed) == 0) {
      std::lock_guard<std::mutex> lock(owner_mutex);
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_owner_check) {
        next_owner_check = now + owner_poll;
        if (hm::game_operation::CancellationRequested())
          Stop(SIGTERM);
      }
    }
    return interrupted.load(std::memory_order_relaxed) != 0;
  };
  const auto node = RenderNode(launch.amd.gpu_id);
  Status(hm::gpu::SetVaImportMode(launch.amd.va_import));
  auto reader = OpenProgramCameras(launch, node, true, cancelled);
  Status(hm::program::RunAmdPlayerFrameScan({args, launch, *reader, start, cancelled}));
}

void Run(const hm::program::AmdPipelineOptions& args, std::filesystem::path& owned_game, std::string& owned_token) {
  hm::publication::ValidatePipelineStart(true);
  // The terminal screen `--progress-ui` asks for, the NVIDIA application's
  // own: a status table, a progress bar, the run's output and its graph. It
  // needs stderr to be a terminal. It starts before the run prepares, and is
  // taken down, with the terminal put back, when this function is left.
  std::unique_ptr<hm::TerminalProgressUi> screen;
  // Declared before the screen is started and destroyed before the screen is,
  // so no path out of this function — including a throw from the first draw
  // below — can free it while the handler installed with it still holds its
  // address.
  const absl::Cleanup forget_screen = [] { drawing_screen.store(nullptr, std::memory_order_relaxed); };
  if (args.progress_ui) {
    hm::TerminalProgressOptions screen_options;
    if (args.progress_lines)
      screen_options.log_lines = *args.progress_lines;
    if (args.progress_refresh_ms)
      screen_options.refresh_ms = *args.progress_refresh_ms;
    if (args.progress_start_threshold)
      screen_options.start_threshold = *args.progress_start_threshold;
    screen_options.show_graph = args.progress_graph;
    screen_options.capture_output = args.progress_capture;
    screen = std::make_unique<hm::TerminalProgressUi>(screen_options);
    // Before it is started, not after: starting it puts the terminal in the
    // alternate screen and hides the cursor before it returns, so a signal
    // between those writes and this would leave the shell there. The screen
    // writes nothing from this handler until it has a terminal to write to,
    // so installing it early is safe. The run's own handlers replace these
    // below.
    drawing_screen.store(screen.get(), std::memory_order_relaxed);
    std::signal(SIGINT, RestoreAndRaise);
    std::signal(SIGTERM, RestoreAndRaise);
    if (screen->start()) {
      screen->update(hm::program::StartingProgressSnapshot({args.game, static_cast<int>(args.sinks.size()), false}));
    } else {
      drawing_screen.store(nullptr, std::memory_order_relaxed);
      std::signal(SIGINT, SIG_DFL);
      std::signal(SIGTERM, SIG_DFL);
      screen.reset();
      g_printerr(
          "--progress-ui could not take the terminal, which it needs stderr to be: the run prints as it does "
          "without it\n");
    }
  }
  if (kStreamingByDefault)
    Require(args.applications.empty(), "Streaming Program supports the bundled saved archive configuration only");
  // HSTREAM_AMD_PROGRAM_RUNNER=streaming asks this launch for the shared graph, with the launch's own
  // application file: what a run that records telemetry or rotates its stitched output already gets. A value
  // that names no runner is refused, by the build that runs the shared graph anyway too.
  const bool streaming_requested =
      Take(hm::program::StreamingRunnerRequested(std::getenv(hm::program::kProgramRunnerVariable))) ||
      kStreamingByDefault;
  // The standard CLI says once that the variable asked for the shared graph, so that an export someone forgot
  // shows in the output. It says so here, as soon as the variable is read, and so for every launch that comes
  // this far under `streaming`: one that telemetry or a rotated output would have sent to the shared graph
  // anyway, a calibration-only one and a player frame scan, which run no Program runner, and one that is
  // refused below.
  if (streaming_requested && !kStreamingByDefault)
    g_print("HSTREAM_AMD_RUNNER runner=streaming selected-by=%s\n", hm::program::kProgramRunnerVariable);
  const bool encoding = args.sinks.count("ENCODE_FILE") || args.sinks.count("ENCODE_PROGRAM_4K_FILE") ||
      args.sinks.count("ENCODE_PROGRAM_MOBILE_FILE") || args.sinks.count("ENCODE_STITCHED_FILE");
  const auto root = Take(hm::baseline_config::resolve_root());
  const auto application = args.applications.empty()
      ? root / (kStreamingByDefault ? "amd_streaming_archive.yaml" : "ds_hockey_app_config.yaml")
      : std::filesystem::path(args.applications.front());
  if (args.player_scan_output) {
    RunPlayerScan(args, application, owned_game, owned_token);
    return;
  }
  const char* pending = std::getenv("HSTREAM_CALIBRATION_PENDING");
  using hm::program::LaunchStages;
  const auto stages = args.force_reconfigure || args.calibration_only || (pending && std::string_view(pending) == "1")
      ? LaunchStages::kPrepareCalibration
      : LaunchStages::kProgramOrCalibration;
  auto launch =
      Take(hm::program::LoadProgramLaunchConfig(args.game, application, args.options, args.settings_overlay, stages));
  auto output_config = Take(hm::program::ResolveProgramOutputConfig(launch.configuration));
  const auto start = args.start.value_or(output_config.start_ns);
  // A run's lengths come from times read to the nearest nanosecond: its limit, and its clip end less its start,
  // which is the option's or else the saved Playback start. The run seeks to `start`, which is cut at the
  // nanosecond, and both loops count a clip to `clip_end`, which is that start and the clip's length.
  const auto start_nearest = args.start
      ? *args.start_nearest
      : hm::seconds_to_nearest_nanoseconds(launch.configuration.values["playback"]["start_seconds"].as<double>());
  const auto limit = args.limit_nearest;
  if (args.clip_end)
    Take(hm::ClipEndWatchdogSeconds(start_nearest, *args.clip_end_nearest, limit.value_or(0)));
  const auto clip_end =
      args.clip_end ? std::optional<uint64_t>(start + (*args.clip_end_nearest - start_nearest)) : std::nullopt;
  ClaimPipelineGame(launch.game, owned_game, owned_token);
  // What a desktop that ended in the middle of a rotation left in the game.
  if (Take(hm::program::ReconcileAbandonedLiveRotation(launch.game, launch.saved_game)))
    launch =
        Take(hm::program::LoadProgramLaunchConfig(args.game, application, args.options, args.settings_overlay, stages));
  const bool managed = !hm::publication::EnvironmentManifest().empty();
  // Other supervisors also set the parent PID. Desktop Play supplies its
  // overlay selection even with Render off or no preview layers selected.
  const bool desktop_play = std::getenv("HSTREAM_UI_PARENT_PID") && std::getenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  using hm::program::TelemetryLaunch;
  const auto telemetry_launch =
      managed ? TelemetryLaunch::Managed : (desktop_play ? TelemetryLaunch::Desktop : TelemetryLaunch::Standalone);
  const auto managed_work = hm::publication::EnvironmentWorkingDirectory();
  const auto telemetry = args.calibration_only
      ? hm::program::ProgramTelemetryConfig{}
      : Take(
            hm::program::ResolveProgramTelemetryConfig(
                launch.configuration, launch.game, args.game, telemetry_launch, managed_work));
  // A stitched output that is rotated after stitching is the shared graph's:
  // its stitcher turns the panorama, and the default runner's does not.
  const double rotation = Take(hm::program::ResolveCalibrationRotation(launch.configuration));
  // The shared graph's own launches: the streaming binary's, one that
  // HSTREAM_AMD_PROGRAM_RUNNER asks for, a run that records telemetry and a
  // rotated output's. A launch that draws or reads a scoreboard without saved
  // corners plays there too, for the selector alone, and is admitted as the
  // default runner admits it: what a launch may ask for does not depend on
  // the state of the scoreboard's corners.
  const bool shared = streaming_requested || !telemetry.directory.empty() || rotation != 0;
  bool streaming = shared || NeedsScoreboardSelector(args, launch);
  hm::publication::AdmitPipelineOutputs(encoding, !telemetry.directory.empty());
  if (interrupted.load(std::memory_order_relaxed))
    throw Failure(absl::CancelledError("Program cancelled during startup"));
  if (!args.calibration_only) {
    Status(
        hm::program::ValidateAmdProgramAdmission(launch.configuration, shared, shared, shared, shared, shared));
    // What the launch's own settings and sinks rule out is refused before
    // the launch takes the calibration's way in, but for one case: a launch
    // that is the default runner's here and needs the selector once its
    // calibration has dropped the corners is asked for the eleven levels
    // behind that calibration, where the question is asked again.
    if (streaming)
      Require(
          launch.configuration.values["stitching"]["max_blend_levels"].as<int>() == 11 ||
              launch.blend.mode != "laplacian",
          "Streaming Program supports eleven Laplacian blend levels");
    if (!shared)
      Require(!args.sinks.count("ENCODE_STITCHED_FILE"), "AMD Program has no stitched archive sink");
    // A launch that makes no rink mask plays the output its saved one was made
    // for. At another rotation it takes the calibration's way in, which drops
    // that output once the launch can no longer be turned down for anything of
    // its own, and makes the mask again with the alignment kept. Nothing of the
    // game is written here, and a launch that must replay a recording is
    // refused below, where every launch on that way is. One refusal of the
    // launch's own can follow the drop: an unrotated launch that draws or
    // reads the scoreboard, with corners saved for the other output and a
    // Laplacian blend of other than eleven levels, is refused for the blend
    // after the mask is made.
    if (launch.stages == LaunchStages::kProgram &&
        hm::program::SavedOutputIsOfAnotherRotation(launch.saved_game, rotation)) {
      Status(hm::program::ValidateMaskOfAnotherRotation(launch.saved_game, rotation));
      launch = Take(
          hm::program::LoadProgramLaunchConfig(
              args.game, application, args.options, args.settings_overlay, LaunchStages::kPrepareCalibration));
    }
  }
  hm::program::ProgramCalibrationRequest calibration{args.saved_stitch_time, args.expected_invalidation};
  bool restarting = false;
  const auto report_restart_failure = absl::MakeCleanup([&] {
    if (restarting)
      g_print("HSTREAM_CALIBRATION stage=playback-restart status=failed message=Playback did not start\n");
  });
  if (launch.stages == LaunchStages::kPrepareCalibration) {
    RequireOriginalCalibrationUnused(args, launch);
    try {
      calibration = Calibrate(args, launch, start);
    } catch (const Failure& failure) {
      // A calibration this launch was told to stop has not failed. The stitcher reports no
      // failure for a cancellation and neither does the NVIDIA application, and the desktop
      // presents a failed record as a failed calibration to the operator who pressed Stop.
      const bool stopped = absl::IsCancelled(failure.status) &&
          (interrupted.load(std::memory_order_relaxed) || owner_stop_read.load(std::memory_order_relaxed));
      if (!stopped)
        g_print("HSTREAM_CALIBRATION stage=calibration status=failed message=%s\n", failure.what());
      throw;
    } catch (const std::exception& error) {
      g_print("HSTREAM_CALIBRATION stage=calibration status=failed message=%s\n", error.what());
      throw;
    }
    // The selected frames are retained and the calibration stays pending for its solve: nothing plays.
    if (args.materialize_selected_frames)
      return;
    g_print("HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching calibration complete\n");
    restarting = true;
    g_print("HSTREAM_CALIBRATION stage=playback-restart status=started message=Starting playback\n");
    launch = Take(
        hm::program::LoadProgramLaunchConfig(
            args.game,
            application,
            args.options,
            args.settings_overlay,
            args.calibration_only ? LaunchStages::kStitching : LaunchStages::kProgram));
    output_config = Take(hm::program::ResolveProgramOutputConfig(launch.configuration));
    // Calibration retires scoreboard corners saved for the output it replaced.
    // A launch that had them and draws or reads the board needs the selector
    // after all.
    if (!streaming && NeedsScoreboardSelector(args, launch)) {
      streaming = true;
      Require(
          launch.configuration.values["stitching"]["max_blend_levels"].as<int>() == 11 ||
              launch.blend.mode != "laplacian",
          "Streaming Program supports eleven Laplacian blend levels");
    }
  }
  const auto first_output = [&] {
    if (restarting) {
      restarting = false;
      g_print("HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted\n");
    }
  };
  calibration.max_output_width = Take(hm::program::ResolveCalibrationMaxWidth(launch.configuration));
  Status(hm::program::ValidateProgramCalibrationSelection(launch.saved_game, calibration));
  if (calibration.restart)
    Status(hm::program::ValidateSavedCalibrationSources(launch, launch.saved_game));
  if (args.calibration_only) {
    const auto node = RenderNode(launch.amd.gpu_id);
    Status(hm::gpu::SetVaImportMode(launch.amd.va_import));
    const bool render = RenderVideo(args);
    std::unique_ptr<hm::program::VaOffscreenDisplay> offscreen;
    if (render && PreviewOffscreen())
      offscreen = Take(hm::program::VaOffscreenDisplay::Create(node));
    auto reader = OpenProgramCameras(launch, node, true, [] { return AbortRequested() || DrainRequested(); });
    std::mutex progress_mutex;
    hm::AmdPlaybackRecord record(std::chrono::steady_clock::now());
    const hm::program::ProgressScreenRun screen_run{args.game, static_cast<int>(args.sinks.size()), false};
    const auto completed = Take(
        hm::program::RunAmdStitchedPlayback(
            {launch,
             *reader,
             calibration,
             start,
             limit,
             clip_end,
             render,
             args.realtime || output_config.realtime,
             LowMemory(launch),
             args.window,
             args.preview_windows,
             args.preview_active,
             args.show_scale,
             offscreen ? offscreen->context() : nullptr,
             AbortRequested,
             DrainRequested,
             [] { Stop(SIGINT); },
             [] {
               if (hm::game_operation::CancellationRequested())
                 Stop(SIGTERM);
             },
             [&](const hm::program::StreamingProgress& at) {
               std::lock_guard<std::mutex> lock(progress_mutex);
               first_output();
               ReportProgress(
                   record,
                   screen.get(),
                   screen_run,
                   at.position_ns,
                   at.horizon_ns,
                   at.duration,
                   at.fps_n,
                   at.fps_d,
                   at.generation);
             },
             [&] {
               std::lock_guard<std::mutex> lock(progress_mutex);
               record.Reset(std::chrono::steady_clock::now());
             },
             [](std::string_view element, std::string_view property) {
               return hm::pipeline::is_allowlisted_runtime_property(element, property) &&
                   property != "scoreboard-perspective-polygon" && property != "scoreboard-reselect";
             }}));
    if (args.clip_end)
      g_print("HSTREAM_CLIP_RESULT reason=%s\n", completed.reason);
    Require(!AbortRequested(), "Stitched playback cancelled");
    hm::publication::CompletePipeline(true, start / GST_MSECOND);
    g_print("HSTREAM_AMD_COMPLETE frames=%" G_GUINT64_FORMAT " track-observations=0\n", completed.frames);
    return;
  }
  auto initial_overlays = Take(hm::pipeline_internal::ReadPreviewOverlaySelection(launch.configuration.values));
  if (const auto* value = std::getenv("HSTREAM_UI_PREVIEW_OVERLAYS")) {
    initial_overlays = {};
    std::istringstream names(value);
    std::string name;
    while (std::getline(names, name, ',')) {
      if (name.empty())
        continue;
      // The shared graph's own launches may ask for the play tracker's own
      // drawing and the ice mask too. A launch that plays there for the
      // scoreboard's selector alone may not, as it may not once its corners
      // are saved.
      if (shared && name == "play") {
        initial_overlays.play = true;
        continue;
      }
      if (shared && name == "rink") {
        initial_overlays.rink = true;
        continue;
      }
      Require(name == "players", "AMD Program preview does not draw the " + name + " diagnostic overlay");
      initial_overlays.players = true;
    }
  }
  Require(
      shared || (!initial_overlays.play && !initial_overlays.rink),
      "AMD Program preview currently supports only the players diagnostic overlay");
  Require(!initial_overlays.any() || args.sinks.count("RENDER"), "Preview overlays require the RENDER sink");
  hm::pipeline_internal::PreviewOverlayRuntimeState overlay_state(initial_overlays);
  hm::program::ProgramPreviewBoxes preview_boxes;
  if (const auto roles = launch.inference["person-roles"])
    preview_boxes.SetRoles(roles["goalie"].as<int>(), roles["referee"].as<int>());
  auto rink_settings = Take(hm::rink_map::ResolveSettings(launch.configuration.values));
  std::shared_ptr<const hm::stitching::PlaybackRinkMap> output_rink_map;
  if (rink_settings.enabled && encoding) {
    auto prepared = hm::stitching::LoadPlaybackRinkMap(launch.game);
    if (prepared.ok())
      output_rink_map = *prepared;
    else
      g_printerr("HSTREAM_OUTPUT_RINK_MAP status=unavailable message=%s\n", prepared.status().ToString().c_str());
  }
  // The desktop's preview map: its Rink checkbox, with the size and place it
  // chose and the number of the run it starts. The answer is the one the
  // NVIDIA application gives, and the desktop's label reads it. Like the
  // layers above, the map is the shared graph's own launches'.
  std::optional<hm::program::VaBridgeRinkMap> preview_rink_map;
  if (const auto* wanted = std::getenv("HSTREAM_UI_PREVIEW_RINK_MAP");
      shared && wanted && std::string_view(wanted) == "1" && args.sinks.count("RENDER")) {
    const auto* run = std::getenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
    const std::string_view run_text = run ? run : "0";
    uint64_t run_number = 0;
    const auto parsed = std::from_chars(run_text.data(), run_text.data() + run_text.size(), run_number);
    Require(
        parsed.ec == std::errc{} && parsed.ptr == run_text.data() + run_text.size(),
        "HSTREAM_UI_PREVIEW_RINK_MAP_RUN is a run number");
    // The map's size and place are the configuration's, `hstream_ui.preview_rink_map`,
    // unless the launch names its own, as the desktop's does.
    const auto saved = launch.configuration.values["hstream_ui"]["preview_rink_map"];
    const auto* size_given = std::getenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE");
    const auto* position_given = std::getenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION");
    const std::string size = size_given ? size_given : saved["size"].as<std::string>();
    const std::string position = position_given ? position_given : saved["position"].as<std::string>();
    Require(
        (size == "icon" || size == "compact" || size == "standard" || size == "large") &&
            (position == "upper-right" || position == "upper-left" || position == "lower-left"),
        "The preview rink mini-map has no size " + size + " or no position " + position);
    // A stop during the preparation ends the tools it runs.
    auto prepared = output_rink_map
        ? absl::StatusOr<std::shared_ptr<const hm::stitching::PlaybackRinkMap>>(output_rink_map)
        : hm::stitching::LoadPlaybackRinkMap(launch.game, [] { return DrainRequested() || AbortRequested(); });
    if (prepared.ok()) {
      preview_rink_map =
          hm::program::VaBridgeRinkMap{*prepared, hm::draw_display::RinkMiniMapPreferences(size, position), run_number};
      g_print("HSTREAM_RINK_MAP status=ready teams=unknown run=%s\n", std::string(run_text).c_str());
    } else {
      // The desktop reads this record, so it goes where its lines are framed.
      g_print(
          "HSTREAM_RINK_MAP status=unavailable run=%s message=%s\n",
          std::string(run_text).c_str(),
          prepared.status().ToString().c_str());
      // A stop is why that load gave up, where one came. Startup ends here:
      // rink-aware framing would otherwise load the same map again below,
      // this time with no stop to end its tools, and hold the game for
      // another projection.
      if (DrainRequested() || AbortRequested())
        throw Failure(absl::CancelledError("Program stopped while it prepared the preview's rink map"));
    }
  }
  hm::program::ProgramDiagnosticDrawing drawing;
  std::optional<hm::program::ProgramRinkFraming> rink_framing;
  if (streaming) {
    drawing = Take(hm::program::ResolveProgramDiagnosticDrawing(launch.configuration));
    rink_framing = Take(hm::program::ResolveProgramRinkFraming(launch.configuration));
  }
  // Rink-aware framing needs the game's reviewed map, checked here as the
  // NVIDIA configurator checks it: after the game is claimed, and before an
  // archive or a recording is opened.
  if (rink_framing) {
    const auto map = hm::stitching::LoadPlaybackRinkMap(launch.game);
    if (!map.ok())
      throw Failure(
          absl::FailedPreconditionError(
              "Rink-aware framing cannot start: " + std::string(map.status().message()) +
              ". Open Rink map and goals to review and save the map, or turn off rink-aware framing."));
  }
  const auto output_label = launch.configuration.values["output"]["label"].as<std::string>();
  hm::publication::SetOutputLabel(output_label);
  // A recording stores the text of each configuration file the settings name,
  // and of the structural file. They are read here, during startup, and not
  // after the mask review below, which waits for the operator. The two files
  // the launch read are named where it found them, and all three are stored
  // as the launch parsed them.
  YAML::Node referenced_files;
  if (!telemetry.directory.empty()) {
    YAML::Node references;
    references["resolved"] = YAML::Clone(launch.configuration.values);
    references["resolved"]["pipeline"]["ds-playtracker"]["config-file"] = launch.camera_file.string();
    if (!launch.inference_file.empty())
      references["resolved"]["pipeline"]["primary-gie"]["config-file"] = launch.inference_file.string();
    references["app"]["config-file"] = launch.application_file.string();
    referenced_files = Take(SnapshotTelemetryConfigFiles(
        references, {launch.application_file.parent_path(), std::filesystem::current_path()}));
    hm::program::UseLaunchTexts(
        referenced_files,
        {{launch.application_file, launch.application_text}, {launch.camera_file, launch.camera_text}});
    if (!launch.inference_file.empty())
      hm::program::UseLaunchTexts(referenced_files, {{launch.inference_file, launch.inference_text}});
  }
  // Calibration already reviewed its own mask, or verified that the saved one met the review request.
  // Opening review again could adopt a different mask while the Program reader is being prepared.
  if (!calibration.restart)
    Status(hm::stitching::review_saved_field_mask(launch.game.string(), calibration.invalidation_id.value_or(""), [] {
      return interrupted.load(std::memory_order_relaxed) != 0;
    }));
  if (interrupted.load(std::memory_order_relaxed) != 0)
    throw Failure(absl::CancelledError("Ice mask review cancelled"));
  std::optional<hm::BitratePerPixel> source_bitrate;
  // The stitched archive inherits the cameras' highest bits per pixel, where
  // Program inherits the highest bitrate.
  std::optional<hm::BitratePerPixel> densest_bitrate;
  uint64_t densest_source = 0;
  // A stitched archive uses the slower camera clock.
  std::optional<std::pair<int, int>> source_frame_rate;
  std::filesystem::path archive_directory;
  if (encoding) {
    archive_directory = managed_work;
    if (archive_directory.empty())
      archive_directory = Take(hm::user_config::output_root(launch.configuration.values)) / args.game;
    uint64_t selected_bitrate = 0, selected_pixels = 0;
    std::set<std::filesystem::path> visited;
    for (const auto& camera : launch.chapters)
      for (const auto& chapter : camera) {
        if (!visited.insert(chapter).second)
          continue;
        const auto metadata = Take(hm::media::ReadMp4VideoTrack(chapter, launch.amd.operation_timeout_ns, {}));
        if (metadata.fps_n > 0 && metadata.fps_d > 0 &&
            (!source_frame_rate ||
             int64_t(metadata.fps_n) * source_frame_rate->second < int64_t(source_frame_rate->first) * metadata.fps_d))
          source_frame_rate = std::make_pair(metadata.fps_n, metadata.fps_d);
        if (!metadata.bitrate)
          continue;
        if (const auto density = hm::make_bitrate_per_pixel(*metadata.bitrate, metadata.width, metadata.height)) {
          // n/d against the densest so far, by cross multiplication; of equal densities the higher bitrate.
          const auto ours =
              static_cast<unsigned __int128>(density->numerator) * (densest_bitrate ? densest_bitrate->denominator : 1);
          const auto theirs =
              densest_bitrate ? static_cast<unsigned __int128>(densest_bitrate->numerator) * density->denominator : 0;
          if (!densest_bitrate || ours > theirs || (ours == theirs && *metadata.bitrate > densest_source)) {
            densest_bitrate = density;
            densest_source = *metadata.bitrate;
          }
        }
        const auto pixels = uint64_t(metadata.width) * metadata.height;
        if (*metadata.bitrate > selected_bitrate ||
            (*metadata.bitrate == selected_bitrate && pixels < selected_pixels)) {
          selected_bitrate = *metadata.bitrate;
          selected_pixels = pixels;
          source_bitrate = hm::make_bitrate_per_pixel(selected_bitrate, metadata.width, metadata.height);
        }
      }
    if (!source_bitrate)
      g_printerr("Program source video bitrate metadata is unavailable; retaining configured archive bitrate\n");
  }
  std::optional<hm::program::StitchedArchiveSource> stitched;
  if (args.sinks.count("ENCODE_STITCHED_FILE")) {
    // The saved panorama, as the selected HEVC encoder takes it: fitted inside
    // the encoder's bounds in the panorama's shape, and never enlarged.
    const auto canvas = Take(hm::stitching::stitching_canvas_size(launch.game.string()));
    const auto fit = Take(
        hm::program::VaStitchedArchiveBranch::OutputSize(
            launch.amd.gpu_id, GST_VIDEO_FORMAT_P010_10LE, int(canvas.width), int(canvas.height)));
    stitched = hm::program::StitchedArchiveSource{
        fit.first,
        fit.second,
        densest_bitrate,
        Take(hm::program::VaStitchedArchiveBranch::MaximumBitrateKbps(launch.amd.gpu_id))};
    g_print(
        "HSTREAM_AMD_PANORAMA width=%zu height=%zu encoded-width=%d encoded-height=%d\n",
        canvas.width,
        canvas.height,
        fit.first,
        fit.second);
  }
  auto archives = Take(
      hm::program::ResolveProgramArchives(
          launch.configuration,
          args.sinks,
          output_config,
          archive_directory,
          source_bitrate,
          source_frame_rate,
          stitched));
  if (managed_work.empty())
    for (auto& [name, archive] : archives)
      archive.path = hm::output_label::WorkingPath(archive.path, output_label);
  if (!managed_work.empty()) {
    std::set<std::filesystem::path> paths;
    for (auto& [name, archive] : archives) {
      archive.path = Take(hm::game_storage::ConfineWorkDirectory(launch.game, archive.path.parent_path())) /
          archive.path.filename();
      Require(
          paths.insert(std::filesystem::weakly_canonical(archive.path)).second,
          "Program archive outputs resolve to the same private working file");
    }
  }
  std::map<std::string, std::unique_ptr<hm::program::ProgramFileOutput>> files;
  for (const auto& [name, archive] : archives) {
    if (!streaming && archive.interpolation)
      g_printerr(
          "AMD %s renders its crop directly at archive size. Resize method %d is unused; "
          "its crop area averages reductions of 1.75x or more, up to 4 taps per axis\n",
          archive.kind.c_str(),
          static_cast<int>(*archive.interpolation));
    std::filesystem::create_directories(archive.path.parent_path());
    files.emplace(name, Take(hm::program::ProgramFileOutput::Create(archive.path)));
    g_print(
        "HSTREAM_OUTPUT type=archive sink=%d kind=%s existed=0 size=-1 mtime-ms=-1 codec=%s path=%s\n",
        archive.sink_id,
        archive.kind.c_str(),
        archive.hevc ? "hevc" : "h264",
        archive.path.c_str());
    g_print(
        "HSTREAM_AMD_ARCHIVE sink=%d width=%d height=%d bitrate-kbps=%u\n",
        archive.sink_id,
        archive.output.width,
        archive.output.height,
        archive.output.bitrate_kbps);
  }
  const auto commit = [&](uint64_t frames, uint64_t tracks) {
    if (AbortRequested())
      throw Failure(absl::CancelledError("Program cancelled before publication"));
    {
      // The final timer poll can precede a durable Stop or force release. Fence
      // standalone output links too, before the managed completion check below.
      auto authority = Take(hm::game_operation::Completion(launch.game));
      // Give every archive its commit before failing the run. One output's
      // failure says nothing about the others, and they are complete and
      // still at their hidden names: dropping out of the loop would run
      // their destructors and discard finished recordings over an unrelated
      // archive's error. RegisterOutput throws too, over a shared manifest
      // that has nothing to do with the outputs still waiting, so it is
      // inside the same guard. Its failure is reported separately: that
      // archive is published and durable and only the manifest is missing
      // it, which is the opposite recovery from a commit that failed.
      absl::Status failed;
      for (const auto& [name, file] : files) {
        const auto& archive = archives.at(name);
        const char* stage = "commit-failed";
        const auto registered = [&]() -> absl::Status {
          if (const auto published =
                  file->Commit(AbortRequested, managed_work.empty() ? launch.game : std::filesystem::path{});
              !published.ok())
            return published;
          // Published, but its hidden temporary or quarantine outlived the
          // commit. The recording is complete; say what was left behind.
          if (!file->uncleaned_temporary().empty())
            g_printerr(
                "HSTREAM_AMD_OUTPUT status=temporary-retained kind=%s message=%s\n",
                archive.kind.c_str(),
                file->uncleaned_temporary().c_str());
          try {
            hm::publication::RegisterOutput(archive.path, archive.kind, archive.hevc, file->fd());
          } catch (const std::exception& error) {
            stage = "register-failed";
            return absl::UnavailableError(error.what());
          }
          return absl::OkStatus();
        }();
        if (!registered.ok()) {
          if (failed.ok())
            failed = registered;
          g_printerr(
              "HSTREAM_AMD_OUTPUT status=%s kind=%s message=%s\n",
              stage,
              archive.kind.c_str(),
              std::string(registered.message()).c_str());
        }
      }
      Status(failed);
    }
    Require(!AbortRequested(), "Program cancelled before managed completion");
    hm::publication::CompletePipeline(true, start / GST_MSECOND);
    g_print(
        "HSTREAM_AMD_COMPLETE frames=%" G_GUINT64_FORMAT " track-observations=%" G_GUINT64_FORMAT "\n", frames, tracks);
  };
  // The game layer cannot select a machine memory profile. The launch layer
  // carries the desktop's session choice and explicit CLI overrides.
  const bool low_memory = LowMemory(launch);
  const auto render_node = RenderNode(launch.amd.gpu_id);
  Status(hm::gpu::SetVaImportMode(launch.amd.va_import));
  // Before any sink, and destroyed after them all.
  std::unique_ptr<hm::program::VaOffscreenDisplay> offscreen;
  if (args.sinks.count("RENDER") && PreviewOffscreen())
    offscreen = Take(hm::program::VaOffscreenDisplay::Create(render_node));
  auto scoreboard_camera_config = Take(
      hm::scoreboard::ResolveCameraConfig(
          launch.configuration.values["rink"]["scoreboard"]["camera"],
          launch.game,
          hm::scoreboard::CameraDecodeBackend::kVa,
          launch.amd.gpu_id,
          render_node));
  if (scoreboard_camera_config && scoreboard_camera_config->decoder.live)
    throw Failure(absl::InvalidArgumentError("Recorded game sources require a recorded scoreboard camera"));
  auto source = OpenProgramCameras(launch, render_node, streaming, {});
  std::array<double, 2> trim_seconds{};
  for (size_t camera = 0; camera < 2; ++camera) {
    const auto& info = source->video_info(camera);
    trim_seconds[camera] = launch.frame_offsets[camera] * info.fps_d / info.fps_n;
  }
  const auto replay_selection = Take(hm::recording::ReadReplaySelection(launch.configuration.values));
  Require(
      !args.require_telemetry_replay || replay_selection.mode != hm::recording::ReplayMode::kOff,
      "Historical telemetry was required but no reuse mode was selected");
  if (replay_selection.mode != hm::recording::ReplayMode::kOff) {
    auto current = YAML::Clone(launch.configuration.values);
    for (size_t camera = 0; camera < 2; ++camera) {
      const auto& info = source->video_info(camera);
      current["pipeline"]["hmstitcher"][camera ? "right-frame-offset-ns" : "left-frame-offset-ns"] =
          Take(hm::program::CameraStartNs(launch.frame_offsets[camera], info.fps_n, info.fps_d));
    }
    auto end = source->duration();
    if (limit)
      end = std::min(end, start + *limit);
    if (clip_end)
      end = std::min(end, *clip_end);
    launch.telemetry_replay =
        Take(hm::recording::TelemetryReplay::Open({replay_selection, launch.game, args.game, current, start, end}));
    launch.inference = launch.telemetry_replay->detector_configuration();
    launch.camera.remove("person-roles");
    preview_boxes.SetRoles(-1, -1);
    if (const auto roles = launch.inference["person-roles"]) {
      launch.camera["person-roles"] = YAML::Clone(roles);
      preview_boxes.SetRoles(roles["goalie"].as<int>(), roles["referee"].as<int>());
    }
    if (replay_selection.mode == hm::recording::ReplayMode::kDetections)
      Require(
          launch.telemetry_replay->detector_interval() <
              launch.configuration.values["runtime"]["amd"]["tracker"]["keep_lost_frames"].as<uint64_t>(),
          "Recorded detector interval exceeds this tracker's lost-frame budget");
    g_print(
        "HSTREAM_TELEMETRY_REPLAY mode=%s run=%s\n",
        replay_selection.mode == hm::recording::ReplayMode::kTracks ? "tracks" : "detections",
        launch.telemetry_replay->run_id().c_str());
  }
  const auto audio_config = Take(hm::program::ResolveProgramAudioConfig(launch.configuration, trim_seconds));
  if (audio_config && !archives.empty()) {
    Status(hm::gpu::RequireAmdGstPlugin("libav"));
    Status(hm::gpu::RequireAmdGstPlugin("audioparsers"));
  }
  if (audio_config && args.sinks.count("RENDER"))
    for (const char* name : {"audioconvert", "audioresample", "volume", "alsa"})
      Status(hm::gpu::RequireAmdGstPlugin(name));
  GstClockTime audio_source_offset = 0;
  if (audio_config) {
    const auto camera = audio_config->camera;
    const auto& info = source->video_info(camera);
    const long double offset =
        launch.frame_offsets[camera] * static_cast<long double>(info.fps_d) * GST_SECOND / info.fps_n;
    Require(offset >= 0 && offset < INT64_MAX / 2, "Audio camera start exceeds the supported clock");
    audio_source_offset = std::llround(offset);
  }
  // The NVIDIA application collects a run's readings and publishes them as its scoreboard timeline. This launcher
  // has no such half on either runner: it is the one application's, with its publication
  // (docs/gpu-backend-one-application-plan.md). The streaming runner's cropper posts each reading, and nothing
  // here takes them.
  if (const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values); readings.ok() &&
      readings->record_timeline &&
      (!readings->profile.empty() || (!archives.empty() && hm::scoreboard::PausedLayoutFrame::Requested())))
    g_printerr(
        "rink.scoreboard.readings.record is set, and the AMD launcher keeps no scoreboard timeline: the run "
        "publishes none.\n");
  if (streaming) {
    auto next_check = std::chrono::steady_clock::time_point{};
    const auto interval =
        std::chrono::milliseconds(launch.configuration.values["workflow"]["poll_interval_ms"].as<int64_t>());
    const auto poll_owner = [&] {
      const auto now = std::chrono::steady_clock::now();
      if (now >= next_check) {
        next_check = now + interval;
        if (hm::game_operation::CancellationRequested())
          Stop(SIGTERM);
      }
    };
    // Every Program sink takes the cropper's one picture. An archive fits it to
    // its own size; RENDER shows it in a window; FAKE converts it and writes
    // nothing. The stitched archive takes the stitcher's panorama.
    std::vector<hm::program::StreamingOutput> outputs;
    std::optional<hm::program::StreamingPreview> preview;
    for (const auto& name : args.sinks) {
      const auto archive = archives.find(name);
      if (archive == archives.end()) {
        if (name == "RENDER") {
          const auto* mute = std::getenv("HSTREAM_RENDER_AUDIO_MUTED");
          std::set<std::string> channels;
          for (const auto& [channel, window] : args.preview_windows)
            channels.insert(channel);
          // An offscreen preview has no window: the desktop's window ids then only name its channels.
          preview = hm::program::StreamingPreview{
              offscreen                          ? 0
                  : args.preview_windows.empty() ? args.window
                                                 : args.preview_windows.at("program"),
              offscreen ? offscreen->context() : nullptr,
              args.realtime || output_config.realtime,
              mute && std::string(mute) == "1",
              std::move(channels),
              args.preview_active,
              preview_rink_map};
          preview->resolution = Take(hm::preview::ReadDesktopResolution(launch.configuration.values, low_memory));
          const auto reference = Take(hm::preview::ReadPreviewReferenceGeometry(launch.configuration.values));
          preview->overlay_reference = std::make_pair(reference.program_width, reference.program_height);
          // A launch that is here for the selector alone was admitted with
          // the layers the default runner draws, and its run takes no others.
          preview->players_layer_only = !shared;
        }
        const auto dimensions = name == "RENDER"
            ? Take(
                  hm::preview::NativePreviewSize(
                      *preview->resolution, output_config.width, output_config.height, launch.amd.output_pool_frames))
            : std::make_pair(unsigned(output_config.width), unsigned(output_config.height));
        outputs.push_back(
            {name,
             name == "RENDER" ? hm::program::VaProgramSinkKind::kPreview : hm::program::VaProgramSinkKind::kDiscard,
             int(dimensions.first),
             int(dimensions.second),
             0,
             0,
             -1,
             std::nullopt});
        if (name == "RENDER" && args.preview_windows.count("stitched")) {
          // The desktop retains the panorama's original pixels within its own
          // GPU budget; Program/archive dimensions do not cap this branch.
          const auto canvas = Take(hm::stitching::stitching_canvas_size(launch.game.string()));
          const auto fit = Take(
              hm::preview::NativePreviewSize(
                  *preview->resolution, canvas.width, canvas.height, launch.amd.output_pool_frames));
          outputs.push_back(
              {"RENDER:stitched",
               hm::program::VaProgramSinkKind::kPreview,
               int(fit.first),
               int(fit.second),
               0,
               0,
               -1,
               std::nullopt,
               true});
          preview->stitched_window = offscreen ? 0 : args.preview_windows.at("stitched");
        }
        for (int camera = 0; name == "RENDER" && camera < 2; ++camera) {
          // Each source channel shows its camera's picture as the stitcher is
          // given it, fitted the same way.
          const auto channel = "source" + std::to_string(camera);
          if (!args.preview_windows.count(channel))
            continue;
          const auto& track = source->video_info(camera);
          const auto fit = Take(
              hm::preview::NativePreviewSize(
                  *preview->resolution, track.displayWidth(), track.displayHeight(), launch.amd.output_pool_frames));
          outputs.push_back(
              {"RENDER:" + channel,
               hm::program::VaProgramSinkKind::kPreview,
               int(fit.first),
               int(fit.second),
               0,
               0,
               -1,
               std::nullopt,
               false,
               camera});
          preview->camera_windows[camera] = offscreen ? 0 : args.preview_windows.at(channel);
        }
        continue;
      }
      const auto& encoded = archive->second;
      outputs.push_back(
          {name,
           encoded.hevc ? hm::program::VaProgramSinkKind::kHevcMp4 : hm::program::VaProgramSinkKind::kH264Mp4,
           encoded.output.width,
           encoded.output.height,
           encoded.output.bitrate_kbps,
           encoded.output.keyframe_interval,
           files.at(name)->fd(),
           encoded.interpolation,
           encoded.kind == "stitched"});
    }
    std::optional<hm::program::StreamingTelemetry> recording;
    if (!telemetry.directory.empty()) {
      hm::program::ProgramRunRecord record;
      record.start_ns = start;
      // Each camera's saved start on its own clock, as the NVIDIA application records it.
      for (size_t camera = 0; camera < 2; ++camera) {
        const auto& info = source->video_info(camera);
        record.camera_start_ns[camera] =
            Take(hm::program::CameraStartNs(launch.frame_offsets[camera], info.fps_n, info.fps_d));
      }
      record.telemetry_directory = telemetry.directory;
      record.telemetry_game_id = telemetry.game_id;
      record.application_file = launch.application_file;
      record.camera_file = launch.camera_file;
      record.inference_file = launch.inference_file;
      if (rink_framing)
        record.rink_camera_directory = launch.game;
      auto archive = hm::program::ProgramRunConfiguration(launch.configuration, launch.saved_game, record);
      for (size_t camera = 0; camera < 2; ++camera) {
        const auto& info = source->video_info(camera);
        auto settings = archive["resolved"]["pipeline"]["source" + std::to_string(camera)];
        settings["camera-fps-n"] = info.fps_n;
        settings["camera-fps-d"] = info.fps_d;
      }
      archive["source-files"] = Take(hm::recording::SnapshotReplaySources(archive["resolved"], launch.game));
      if (launch.telemetry_replay) {
        archive["launch"]["detector-origin-time-ns"] = launch.telemetry_replay->detector_origin_ns();
        archive["observation-detector"] = launch.telemetry_replay->detector_configuration();
        archive["observation-labels"] = launch.telemetry_replay->labels();
        archive["resolved"]["pipeline"]["primary-gie"]["interval"] = launch.telemetry_replay->detector_interval();
      }
      archive["referenced-files"] = referenced_files;
      recording =
          hm::program::StreamingTelemetry{telemetry.directory, telemetry.game_id, [archive](GstClockTime first_sample) {
                                            auto stored = YAML::Clone(archive);
                                            hm::program::SetFirstSampleTime(stored, first_sample);
                                            return YAML::Dump(stored) + "\n";
                                          }};
    }
    // A seek takes the camera from the newest of the game's published
    // recordings that fits this run, as the NVIDIA application does, and says
    // which it took and why it passed over the others.
    hm::program::SeekingRun seeking;
    seeking.game = launch.game;
    seeking.game_id = args.game;
    seeking.output_generation =
        launch.configuration.values["rink"]["stitched_output_generation"].as<std::string>(std::string());
    seeking.videos = YAML::Clone(launch.configuration.values["game"]["videos"]);
    for (size_t camera = 0; camera < 2; ++camera) {
      const auto& info = source->video_info(camera);
      seeking.camera_start_ns[camera] =
          Take(hm::program::CameraStartNs(launch.frame_offsets[camera], info.fps_n, info.fps_d));
    }
    // A recording fits the stitched output the run is on at the seek, which a
    // rotation during the run has changed from the launch's.
    const auto seed_camera = [&seeking](
                                 uint64_t position,
                                 const std::string& output_generation,
                                 const std::function<bool(const std::string&)>& apply) {
      seeking.output_generation = output_generation;
      const auto began = std::chrono::steady_clock::now();
      std::vector<hm::program::PassedRecording> passed;
      const auto found = hm::program::SeedFromRecording(seeking, position, apply, &passed);
      for (const auto& recording : passed)
        g_print("HSTREAM_SEEK_TRACKER skipped=%s reason=%s\n", recording.database.c_str(), recording.reason.c_str());
      if (!found) {
        g_print("HSTREAM_SEEK_TRACKER source=last-position\n");
        return;
      }
      const auto elapsed =
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
      g_print(
          "HSTREAM_SEEK_TRACKER source=recording database=%s origin=recorded elapsed_ms=%lld\n",
          found->database.c_str(),
          static_cast<long long>(elapsed));
    };
    const char* clip_reason = "interrupted";
    auto report_clip = absl::MakeCleanup([&] {
      if (args.clip_end)
        g_print("HSTREAM_CLIP_RESULT reason=%s\n", clip_reason);
    });
    // Each archive is read back from its pinned descriptor once its output
    // has ended: the frames the run completed, in the codec and at the size it
    // announced. The runner asks before it declares the run complete, so a
    // recording is not closed as complete over an archive that is not.
    const auto verify_archives = [&](uint64_t frames) -> absl::Status {
      for (const auto& [name, archive] : archives) {
        const auto track = hm::media::ReadMp4VideoTrack(
            "/proc/self/fd/" + std::to_string(files.at(name)->fd()), launch.amd.operation_timeout_ns, AbortRequested);
        if (!track.ok())
          return track.status();
        if (track->frames != frames ||
            track->codec != (archive.hevc ? hm::media::VideoCodec::kHevc : hm::media::VideoCodec::kH264) ||
            track->width != archive.output.width || track->height != archive.output.height)
          return absl::InvalidArgumentError(
              "Streaming Program " + archive.kind + " archive does not match the completed graph (" +
              std::to_string(track->frames) + "/" + std::to_string(frames) + ")");
      }
      return absl::OkStatus();
    };
    // The runner reports each completed pair from an output's thread and asks
    // for a reset from its own.
    std::mutex record_mutex;
    hm::AmdPlaybackRecord record(std::chrono::steady_clock::now());
    const hm::program::ProgressScreenRun screen_run{args.game, static_cast<int>(args.sinks.size()), bool(audio_config)};
    const auto report_progress = [&](const hm::program::StreamingProgress& at) {
      std::lock_guard<std::mutex> lock(record_mutex);
      first_output();
      ReportProgress(
          record,
          screen.get(),
          screen_run,
          at.position_ns,
          at.horizon_ns,
          at.duration,
          at.fps_n,
          at.fps_d,
          at.generation);
    };
    const auto reset_rates = [&] {
      std::lock_guard<std::mutex> lock(record_mutex);
      record.Reset(std::chrono::steady_clock::now());
    };
    // Every archive draws the reviewed rink map, where the game has one that
    // fits its calibration. Without one the run goes on, and has said why.
    std::optional<hm::program::VaBridgeRinkMap> rink_map;
    if (output_rink_map)
      rink_map = hm::program::VaBridgeRinkMap{output_rink_map, rink_settings.options};
    const auto completed = Take(
        hm::program::RunStreamingProgram(
            {launch,
             output_config,
             outputs,
             calibration,
             *source,
             audio_config ? &*audio_config : nullptr,
             audio_source_offset,
             start,
             limit,
             clip_end,
             AbortRequested,
             DrainRequested,
             [] { Stop(SIGINT); },
             poll_owner,
             recording ? &*recording : nullptr,
             rink_map ? &*rink_map : nullptr,
             rink_framing,
             verify_archives,
             report_progress,
             reset_rates,
             preview ? &*preview : nullptr,
             &overlay_state,
             drawing,
             // What a running graph may be told by name: the list the NVIDIA
             // application keeps, less one property this runner has no owner
             // for. The scoreboard's corners are the selector's to save: the
             // NVIDIA application sets them by name to put a selection back
             // into a graph it rebuilt, and this runner rebuilds none. The
             // stitched output's epoch, which is the desktop's rotation
             // control, the runner checks against the game before it sets it.
             [](std::string_view element, std::string_view property) {
               return hm::pipeline::is_allowlisted_runtime_property(element, property) &&
                   property != "scoreboard-perspective-polygon";
             },
             seed_camera,
             // The screen's graph panel shows the runner's graph, read when it
             // plays and again after a seek has replaced the cameras' elements.
             screen && args.progress_graph ? std::function<void(const hm::pipeline::GstPipelineGraphInfo&)>(
                                                 [&screen](const hm::pipeline::GstPipelineGraphInfo& graph) {
                                                   screen->setGraphSnapshot(hm::program::ProgressGraphSnapshot(graph));
                                                 })
                                           : nullptr,
             /*stitching_only=*/false,
             // A launch that follows a calibration is acknowledged at its
             // first completed pair. Where the first picture waits for the
             // operator's scoreboard corners, the graph plays all the same,
             // and the pair is the operator's to release: the launch is
             // acknowledged when the selector opens, so the desktop closes
             // its calibration dialog before it shows the scoreboard's, and a
             // selection that fails is not reported as a failed restart.
             [&] {
               std::lock_guard<std::mutex> lock(record_mutex);
               first_output();
             }}));
    // A stop before the first pair ends the run as cancelled. A run that a seek
    // put at the recording's end completes with no pair, as the default runner's does.
    if (!completed.frames && std::string_view(completed.reason) == "interrupted")
      throw Failure(absl::CancelledError("Program stopped before its first completed frame"));
    // No ReleaseOutputDescriptor here: the bridges owning the sinks are locals
    // of the streaming runner's own Render, so their duplicated descriptors are
    // closed by the time it returns. Commit's NFS cleanup needs that. Hoisting
    // a bridge out of Render would silently bring the silly-rename back.
    commit(completed.frames, completed.tracks);
    clip_reason = DrainRequested() ? "interrupted" : completed.reason;
    return;
  }
  std::unique_ptr<hm::scoreboard::CameraSession> scoreboard_camera;
  uint64_t scoreboard_epoch = 0;
  Status(source->Seek(start));
  auto pair = Take(source->Read());
  Require(pair.has_value(), "The requested start has no complete stereo frame");
  std::unique_ptr<hm::media::AudioPlaylist> audio;
  if (audio_config) {
    audio = Take(hm::media::AudioPlaylist::Create(audio_config->reader, launch.chapters[audio_config->camera]));
    Status(audio->Seek(pair->time + audio_source_offset));
  }
  const auto& left = pair->cameras[0].info;
  const auto& right = pair->cameras[1].info;
  Require(gst_video_colorimetry_is_equal(&left.colorimetry, &right.colorimetry), "Camera colorimetry differs");
  g_print("HSTREAM_AMD_PREPARATION state=begin\n");
  hm::detection::DetectorConfig detector_config{};
  detector_config.device = launch.amd.gpu_id;
  if (!launch.telemetry_replay) {
    const auto detector =
        Take(hm::program::PrepareProgramDetector(launch.inference_file, launch.inference, {}, launch.tiling));
    detector_config = hm::program::MakeHipDetectorConfig(
        detector, launch.amd.gpu_id, launch.amd.maximum_inference_io_bytes, launch.amd.model_cache, launch.tiling);
  }
  const auto blend = StitchBlend(launch);
  auto processor = Take(
      hm::program::AmdProgramGraph::Create(
          {launch.game,
           detector_config,
           launch.camera,
           launch.amd.tracker,
           blend,
           launch.amd.compact_stitch_workspace,
           launch.use_cuda_pano_n,
           launch.configuration.values["ice_boundaries"]["raise_bbox_center_by_height_ratio"].as<float>(),
           launch.configuration.values["ice_boundaries"]["lower_bbox_bottom_by_height_ratio"].as<float>(),
           calibration,
           output_rink_map
               ? std::optional<hm::rink_map::Configuration>({rink_settings, output_rink_map, launch.amd.gpu_id})
               : std::nullopt,
           launch.flips,
           launch.telemetry_replay},
          launch.amd.output_pool_frames,
          launch.amd.operation_timeout_ns,
          launch.amd.cancellation_poll_ns,
          [] { return AbortRequested(); }));
  GstVideoInfo output_info{};
  Require(
      gst_video_info_set_format(&output_info, GST_VIDEO_FORMAT_P010_10LE, output_config.width, output_config.height),
      "Invalid Program output geometry");
  output_info.fps_n = left.fps_n;
  output_info.fps_d = left.fps_d;
  output_info.colorimetry = left.colorimetry;
  output_info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  std::vector<std::unique_ptr<hm::program::VaProgramSink>> outputs;
  std::vector<std::pair<GstVideoInfo, hm::program::ProgramRenderSettings>> render_settings;
  std::vector<bool> encoded_outputs;
  hm::program::VaProgramSink* preview_output{};
  const bool paced_preview = args.realtime || output_config.realtime;
  std::optional<hm::program::VaProgramAudioConfig> sink_audio;
  if (audio_config) {
    const auto* mute = std::getenv("HSTREAM_RENDER_AUDIO_MUTED");
    sink_audio = hm::program::VaProgramAudioConfig{
        audio->format(),
        audio_config->queue_samples,
        audio_config->bitrate,
        audio_config->alsa_device,
        mute && std::string(mute) == "1",
        audio_config->paced_playback};
  }
  auto reading_settings = Take(hm::scoreboard::ResolveReadingSettings(launch.configuration.values));
  if (!reading_settings.profile.empty())
    Status(processor->ConfigureScoreboard(reading_settings));
  std::optional<hm::program::ProgramScoreboardConfig> reading_geometry, layout_geometry;
  auto layout_frame = hm::scoreboard::PausedLayoutFrame::Create();
  bool layout_camera_failed = false;
  const int layout_limit =
      layout_frame ? launch.configuration.values["rink"]["scoreboard"]["camera"]["preview_max_dimension"].as<int>() : 0;
  if (layout_frame) {
    const auto geometry = hm::program::ResolveProgramScoreboardConfig(
        launch.configuration,
        GST_VIDEO_INFO_WIDTH(&output_info),
        GST_VIDEO_INFO_HEIGHT(&output_info),
        hm::program::ScoreboardSizes::kAmdRenderer,
        &reading_settings,
        true);
    if (geometry.ok() && *geometry &&
        ((**geometry).camera_region || (**geometry).generation == processor->generation()))
      layout_geometry = **geometry;
    else
      layout_frame->Reset(
          "Select the scoreboard corners for this recording.",
          hm::scoreboard::PausedLayoutFrame::Unavailable::kCorners);
  }
  for (const auto& name : args.sinks) {
    const auto kind = files.count(name)
        ? (archives.at(name).hevc ? hm::program::VaProgramSinkKind::kHevcMp4 : hm::program::VaProgramSinkKind::kH264Mp4)
        : name == "RENDER" ? hm::program::VaProgramSinkKind::kPreview
                           : hm::program::VaProgramSinkKind::kDiscard;
    auto settings = archives.count(name) ? archives.at(name).output : output_config;
    if (kind == hm::program::VaProgramSinkKind::kPreview) {
      const auto limits = Take(hm::preview::ReadDesktopResolution(launch.configuration.values, low_memory));
      const auto size =
          Take(hm::preview::NativePreviewSize(limits, settings.width, settings.height, launch.amd.output_pool_frames));
      settings.width = size.first;
      settings.height = size.second;
    }
    auto info = output_info;
    Require(
        gst_video_info_set_format(
            &info,
            kind == hm::program::VaProgramSinkKind::kH264Mp4 ? GST_VIDEO_FORMAT_NV12 : GST_VIDEO_FORMAT_P010_10LE,
            settings.width,
            settings.height),
        "Invalid Program archive output geometry");
    info.fps_n = left.fps_n;
    info.fps_d = left.fps_d;
    info.colorimetry = left.colorimetry;
    info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    const auto scoreboard = Take(
        hm::program::ResolveProgramScoreboardConfig(
            launch.configuration,
            settings.width,
            settings.height,
            hm::program::ScoreboardSizes::kAmdRenderer,
            &reading_settings));
    if (scoreboard && !reading_settings.profile.empty()) {
      Require(
          scoreboard->camera_region || scoreboard->generation == processor->generation(),
          "Scoreboard layout corners belong to a different output generation");
      reading_geometry = scoreboard;
      if (scoreboard->graphic_teams) {
        settings.render.scoreboard_teams = &*reading_settings.teams;
        settings.render.scoreboard_position = scoreboard->position;
        settings.render.scoreboard_scale = scoreboard->scale;
      }
    }
    if (scoreboard && scoreboard->show_real)
      settings.render.scoreboard = Take(hm::program::PrepareProgramScoreboard(
          *scoreboard,
          processor->generation(),
          processor->width(),
          processor->height(),
          settings.width,
          settings.height));
    render_settings.emplace_back(info, settings.render);
    encoded_outputs.push_back(files.count(name));
    auto output = hm::program::VaProgramSink::Create(
        {kind,
         launch.amd.gpu_id,
         info,
         launch.amd.output_pool_frames,
         launch.amd.operation_timeout_ns,
         launch.amd.cancellation_poll_ns,
         name == "RENDER" && paced_preview,
         files.count(name) ? files.at(name)->fd() : -1,
         settings.bitrate_kbps,
         settings.keyframe_interval,
         launch.amd.maximum_encoded_packet_bytes,
         offscreen                          ? 0
             : args.preview_windows.empty() ? args.window
                                            : args.preview_windows.at("program"),
         offscreen && name == "RENDER" ? offscreen->context() : nullptr,
         sink_audio});
    outputs.push_back(Take(std::move(output)));
    if (name == "RENDER")
      preview_output = outputs.back().get();
  }
  // A paced preview with audio presents a picture once it has the audio up to the picture's end, so with each
  // pair it is given every sample that begins before the pair's picture ends (media/AudioCoverage.h). An
  // archive ends each pair at the nearest sample, as it always has, so that its last sample is the same with
  // that preview beside it and without: it takes the sample past the nearest one with the next pair, and
  // `early_audio` holds it until then. Nothing is held across a seek: a run that writes an archive does not
  // seek, and without an archive the held sample is given to nobody.
  const bool paced_audio = sink_audio && paced_preview && preview_output;
  std::vector<hm::media::AudioFrame> early_audio;
  Cancellation cancellation(*source, audio.get(), outputs, launch.amd.cancellation_poll_ns);
  auto first = pair->time;
  auto first_audio_sample =
      audio ? gst_util_uint64_scale_round(first + audio_source_offset, audio->format().rate, GST_SECOND) : 0;
  uint64_t frames = 0, tracks = 0, progress_generation = 0;
  // Which frames a bounded run holds: docs/gpu-backend-parity-design.md. A time limit counts the pairs the
  // run delivers, before and after its seeks. A clip end is a place: the run delivers no pair that lies as
  // many frames or more after its first pair.
  const auto bounded_frames = [&](uint64_t length) {
    const auto count = hm::media::ClipFrameCount(length, output_info.fps_n, output_info.fps_d);
    Require(count.has_value() && *count, "The run's length has no frame count at the cameras' rate");
    return *count;
  };
  // Zero where the run has no such bound.
  const uint64_t limit_frames = !args.clip_end && limit ? bounded_frames(*limit) : 0;
  const uint64_t clip_frames = clip_end ? bounded_frames(*clip_end - start) : 0;
  const auto clip_origin = first;
  const auto clip_place = [&](GstClockTime time) {
    const auto place = hm::media::ClipFramePlace(time - clip_origin, output_info.fps_n, output_info.fps_d);
    Require(place.has_value(), "A pair has no place on the run's frame clock");
    return *place;
  };
  const uint64_t remaining_source = source->duration() - start;
  const uint64_t horizon =
      std::min(remaining_source, clip_end ? *clip_end - start : limit.value_or(remaining_source));
  uint64_t playback_position = 0;
  bool repositioned = false;
  uint64_t preview_generation = 0;
  GstClockTime next_preview_time = 0;
  bool preview_waiting = false;
  std::string preview_channel = "none";
  // The request Program was last shown under, which a capture of it names.
  uint64_t preview_shown_request = 0;
  const auto select_preview = [&](const std::string& channel, uint64_t generation) {
    if (args.preview_windows.empty() || !preview_output) {
      g_print(
          "HSTREAM_PREVIEW channel=%s status=unavailable generation=%" G_GUINT64_FORMAT
          " message=Desktop preview windows were not configured\n",
          channel.c_str(),
          generation);
      return absl::OkStatus();
    }
    if (generation && generation <= preview_generation) {
      g_print(
          "HSTREAM_PREVIEW channel=%s status=stale generation=%" G_GUINT64_FORMAT
          " message=Newer preview selection is active\n",
          channel.c_str(),
          generation);
      return absl::OkStatus();
    }
    preview_generation = generation;
    if (channel != "none" && !args.preview_windows.count(channel)) {
      g_print(
          "HSTREAM_PREVIEW channel=%s status=failed generation=%" G_GUINT64_FORMAT
          " message=Preview channel has no configured window\n",
          channel.c_str(),
          generation);
      return absl::OkStatus();
    }
    // Other desktop channels will get their own GPU frame routing. Until then
    // report their absence explicitly, without showing a Program crop as a
    // source camera or stitched panorama.
    const bool available = channel == "program";
    const auto status = preview_output->SetPreviewVisible(available, next_preview_time);
    if (!status.ok())
      return status;
    if (!available && channel != "none" && preview_channel == "program") {
      // A failed selection alone leaves the UI's previous channel active.
      // Announce the branch we actually disabled so returning to Program
      // requests a fresh activation instead of trusting its previous frame.
      g_print(
          "HSTREAM_PREVIEW channel=program status=deactivated generation=%" G_GUINT64_FORMAT
          " message=Program preview disabled for this channel\n",
          generation);
    }
    preview_channel = available ? "program" : "none";
    preview_waiting = available;
    if (available)
      preview_shown_request = generation;
    g_print(
        "HSTREAM_PREVIEW channel=%s status=%s generation=%" G_GUINT64_FORMAT " message=%s\n",
        channel.c_str(),
        available               ? "activated"
            : channel == "none" ? "deactivated"
                                : "unavailable",
        generation,
        available               ? "Waiting for the first Program GPU frame"
            : channel == "none" ? "Preview disabled"
                                : "This AMD preview channel is not yet available");
    return absl::OkStatus();
  };
  const auto publish_preview_ready = [&] {
    if (preview_waiting && Take(preview_output->PreviewReady())) {
      preview_waiting = false;
      g_print(
          "HSTREAM_PREVIEW channel=program status=ready generation=%" G_GUINT64_FORMAT
          " message=First GPU frame presented resolution=%dx%d\n",
          preview_generation,
          output_info.width,
          output_info.height);
    }
  };
  // A capture's receipt names the camera frames and the crop of the picture the preview presented. A run
  // launched with HSTREAM_PREVIEW_CAPTURE_METADATA=1 remembers both for each picture it hands the preview, by
  // the picture's time, as scalars; a seek starts the preview's timeline again and forgets them.
  std::optional<hm::program::PresentedFrames> presented_frames;
  if (preview_output && hm::program::PreviewCaptureMetadataEnabled())
    presented_frames.emplace(launch.amd.output_pool_frames + 8);
  const auto presented_metadata = [&](const hm::gpu::VaStereoFrame& shown,
                                      const GstVideoInfo& info,
                                      const hm::program::ProgramRenderSettings& settings,
                                      const std::optional<hm::BBox>& crop) {
    const auto camera = [&](guint index) {
      return hm::DecodedFrameSequence{
          index, shown.sequence, shown.cameras[index].source_uri, shown.cameras[index].source_pts};
    };
    hm::preview::CaptureMetadata metadata;
    metadata.pair = hm::StitchingFramePair{
        camera(0),
        camera(1),
        shown.time - first,
        uint32_t(source->video_info(0).displayWidth()),
        uint32_t(source->video_info(0).displayHeight()),
        uint32_t(source->video_info(1).displayWidth()),
        uint32_t(source->video_info(1).displayHeight())};
    metadata.crop = Take(
        hm::program::ProgramCaptureCrop(
            processor->width(),
            processor->height(),
            info.width,
            info.height,
            crop,
            settings.no_crop,
            settings.fixed_edge_rotation_angle_left,
            settings.fixed_edge_rotation_angle_right));
    return metadata;
  };
  // `@capture-preview-frame`: one diagnostic picture of what the Program preview presents, answered as the
  // NVIDIA application answers it. `main` names the same window. This runner shows Program alone and refuses
  // another channel by its name. The identity is given under the request Program was shown under; a window
  // launched without the desktop's channels has request zero. A Program that is switched off presents
  // nothing, and its capture has no picture to identify.
  const auto capture_preview = [&](const std::string& channel, const std::string& path) {
    absl::StatusOr<hm::program::PreviewFrameCapture> captured =
        absl::NotFoundError("This run has no preview of that channel");
    if (preview_output && (channel == "program" || channel == "main"))
      Status(preview_output->CapturePresented(hm::program::kMaximumPreviewFrameCaptureBytes, &captured));
    for (const auto& record : hm::program::AnswerPreviewFrameCapture(
             channel,
             path,
             captured,
             args.preview_windows.empty() ? 0 : preview_shown_request,
             captured.ok() && presented_frames ? presented_frames->Find(captured->time) : std::nullopt))
      g_print("%s", record.c_str());
    return absl::OkStatus();
  };
  hm::AmdPlaybackRecord record(std::chrono::steady_clock::now());
  const hm::program::ProgressScreenRun screen_run{args.game, static_cast<int>(args.sinks.size()), bool(audio)};
  const auto reset_rates = [&] { record.Reset(std::chrono::steady_clock::now()); };
  auto control = Take(hm::program::ProgramRuntimeControl::Create(
      STDIN_FILENO,
      launch.amd.maximum_runtime_command_bytes,
      launch.amd.cancellation_poll_ns,
      {
          [&](bool paused) {
            for (const auto& output : outputs) {
              const auto status = output->SetPaused(paused);
              if (!status.ok())
                return status;
            }
            hm::scoreboard::CameraClock::SetPaused(paused);
            if (!paused)
              reset_rates();
            return absl::OkStatus();
          },
          [&](bool muted) -> absl::StatusOr<size_t> {
            size_t branches = 0;
            size_t index = 0;
            for (const auto& name : args.sinks) {
              if (name == "RENDER" && sink_audio) {
                const auto status = outputs[index]->SetAudioMuted(muted);
                if (!status.ok())
                  return status;
                ++branches;
              }
              ++index;
            }
            return branches;
          },
          [](const std::string& message) { g_print("%s", message.c_str()); },
          [] { return interrupted.load(std::memory_order_relaxed) != 0; },
          [&](uint64_t generation) {
            if (generation < progress_generation) {
              g_print(
                  "HSTREAM_PROGRESS status=stale-reset generation=%" G_GUINT64_FORMAT
                  " active_generation=%" G_GUINT64_FORMAT " stage=0 instance=aggregate instances=1\n",
                  generation,
                  progress_generation);
            } else {
              if (generation > progress_generation) {
                progress_generation = generation;
                reset_rates();
              }
              g_print(
                  "HSTREAM_PROGRESS status=reset generation=%" G_GUINT64_FORMAT
                  " stage=0 instance=aggregate instances=1\n",
                  generation);
            }
            return absl::OkStatus();
          },
          [&](int64_t amount, bool relative, uint64_t generation) -> absl::StatusOr<bool> {
            const __int128 requested = relative ? static_cast<__int128>(playback_position) + amount : amount;
            const auto position = relative ? static_cast<uint64_t>(std::clamp<__int128>(requested, 0, horizon))
                                           : static_cast<uint64_t>(amount);
            if (encoding || launch.telemetry_replay || position > horizon) {
              g_print(
                  "HSTREAM_SEEK status=failed generation=%" G_GUINT64_FORMAT " reason=%s\n",
                  generation,
                  encoding                      ? "local-render-required"
                      : launch.telemetry_replay ? "historical-telemetry"
                                                : "position-out-of-range");
              return false;
            }
            if (scoreboard_camera) {
              scoreboard_camera->Cancel();
              scoreboard_camera.reset();
            }
            pair.reset();
            Status(source->Seek(start + position));
            pair = Take(source->Read());
            layout_camera_failed = false;
            if (layout_frame && layout_geometry)
              layout_frame->Reset();
            Status(processor->Reset());
            if (pair) {
              first = pair->time;
              if (audio) {
                Status(audio->Seek(first + audio_source_offset));
                first_audio_sample =
                    gst_util_uint64_scale_round(first + audio_source_offset, audio->format().rate, GST_SECOND);
              }
              for (const auto& output : outputs)
                Status(output->ResetTimeline());
              if (presented_frames)
                presented_frames->Clear();
              next_preview_time = 0;
              preview_boxes.Reset();
              preview_waiting = !args.preview_windows.empty() && preview_channel == "program";
            }
            repositioned = true;
            playback_position = pair ? std::min(horizon, pair->time - start) : horizon;
            reset_rates();
            g_print(
                "HSTREAM_SEEK status=ok generation=%" G_GUINT64_FORMAT " position_ns=%" G_GUINT64_FORMAT "\n",
                generation,
                playback_position);
            if (layout_frame)
              hm::scoreboard::PausedLayoutFrame::Announce(layout_frame);
            return true;
          },
          select_preview,
          [&](const hm::pipeline_internal::PreviewOverlayCommand& command) {
            const auto& s = command.selection;
            const char* reason = !overlay_state.is_fresh(command) ? "stale-generation"
                : !preview_output                                 ? "preview-unavailable"
                : s.play || s.rink                                ? "unsupported-layer"
                                                                  : nullptr;
            if (!reason) {
              overlay_state.commit(command);
              if (!s.players)
                preview_boxes.Reset();
            }
            g_print(
                "HSTREAM_PREVIEW_OVERLAYS status=%s generation=%" G_GUINT64_FORMAT " players=%u play=%u rink=%u%s%s\n",
                reason ? "failed" : "applied",
                command.generation,
                unsigned(s.players),
                unsigned(s.play),
                unsigned(s.rink),
                reason ? " reason=" : "",
                reason ? reason : "");
            return absl::OkStatus();
          },
          [] { Stop(SIGINT); },
          // This runner draws the saved scoreboard itself and has no cropper
          // to tell. The desktop's footer waits for an answer that names its
          // command, so its two scoreboard commands are refused by name and
          // it reports the refusal at once. Any other property command is
          // answered as a command this runner does not have, as before.
          [](const std::string& text, bool several) {
            const auto assignments = hm::program::ParsePropertyAssignments(text, several);
            if (assignments.ok())
              for (const auto& assignment : *assignments)
                if ((assignment.element == "playcropper0" || assignment.element == "playcropper") &&
                    (assignment.property == "scoreboard-reselect" || assignment.property == "scoreboard-position")) {
                  g_print(
                      "runtime command failed: %s %s: this run draws the saved scoreboard on the default AMD "
                      "runner, which can neither select nor move it; a run on the shared graph can: one that "
                      "records telemetry, one whose stitched output is rotated, or one that "
                      "HSTREAM_AMD_PROGRAM_RUNNER=streaming asks for\n",
                      assignment.element.c_str(),
                      assignment.property.c_str());
                  return absl::OkStatus();
                }
            g_print("runtime command failed: unsupported or malformed AMD Program command\n");
            return absl::OkStatus();
          },
          // It takes no drawing or inspection command.
          {},
          {},
          capture_preview,
      }));
  if (layout_frame) {
    control->SetBeforeResume([&](uint64_t generation) { layout_frame->BeforeResume(generation); });
    control->SetPauseCapture([&](uint64_t generation) {
      std::optional<GstClockTime> presented;
      if (preview_output && (args.preview_windows.empty() || preview_channel == "program")) {
        const auto drawn = preview_output->PausedPreviewPts();
        presented =
            GST_CLOCK_TIME_IS_VALID(drawn) && drawn < GST_CLOCK_TIME_NONE - first ? first + drawn : GST_CLOCK_TIME_NONE;
      }
      hm::scoreboard::PausedLayoutFrame::Publish(layout_frame, generation, presented);
    });
  }
  g_print("HSTREAM_AMD_PREPARATION state=ready\n");
  if (layout_frame)
    hm::scoreboard::PausedLayoutFrame::Announce(layout_frame);
  if (!args.preview_windows.empty()) {
    // Announce protocol availability before activation/first-frame responses.
    g_print("HSTREAM_PREVIEW_RUNTIME status=ready channel=%s generation=1\n", args.preview_active.c_str());
    Status(select_preview(args.preview_active, 1));
  }
  auto next_owner_check = std::chrono::steady_clock::time_point{};
  const auto owner_poll = std::chrono::milliseconds(
      launch.configuration.values["workflow"]["poll_interval_ms"].as<int64_t>());
  const auto service_control = [&] {
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_owner_check) {
      next_owner_check = now + owner_poll;
      if (hm::game_operation::CancellationRequested())
        Stop(SIGTERM);
    }
    const auto status = control->Service();
    if (!(absl::IsCancelled(status) && DrainRequested()))
      Status(status);
    return !DrainRequested();
  };
  const char* clip_reason = "interrupted";
  auto report_clip_result = absl::MakeCleanup([&] {
    if (args.clip_end)
      g_print("HSTREAM_CLIP_RESULT reason=%s\n", clip_reason);
  });
  // A quit command queued during model preparation must not consume a first frame.
  if (!service_control())
    throw Failure(absl::CancelledError("Program stopped before its first completed frame"));
  // A queued startup seek may land exactly at EOS and leave no input pair.
  const auto replay_end = launch.telemetry_replay ? launch.telemetry_replay->end_time_ns() : std::nullopt;
  bool render_camera =
      reading_geometry || std::any_of(render_settings.begin(), render_settings.end(), [](const auto& output) {
        return output.second.scoreboard.has_value();
      });
  while (pair) {
    if (layout_frame && layout_geometry) {
      if (const auto pause = layout_frame->TakeEditorPause();
          pause && processor->ApplyScoreboardLayout(pause, reading_settings)) {
        reading_geometry = layout_geometry;
        render_camera = true;
      }
    }
    if (replay_end && pair->time >= *replay_end) {
      clip_reason = "end-boundary";
      break;
    }
    // A seek can put the run at or past its clip's last frame.
    if (clip_frames && clip_place(pair->time) >= clip_frames) {
      clip_reason = "end-boundary";
      break;
    }
    const auto completed = Take(processor->Process(
        pair->sequence,
        pair->cameras[0].sample.get(),
        pair->cameras[1].sample.get(),
        pair->time,
        pair->duration,
        {pair->cameras[0].display, pair->cameras[1].display}));
    if (overlay_state.selection().players || output_rink_map)
      preview_boxes.Update(pair->time, completed.observation.tracks);
    std::shared_ptr<const hm::gpu::Image> scoreboard_image;
    const bool scoreboard_delayed = scoreboard_camera_config && scoreboard_camera_config->offset_ns > 0 &&
        pair->time < uint64_t(scoreboard_camera_config->offset_ns);
    if (scoreboard_camera_config && !scoreboard_delayed &&
        (render_camera || (layout_geometry && !layout_camera_failed))) {
      try {
        if (!scoreboard_camera) {
          scoreboard_camera_config->epoch = ++scoreboard_epoch;
          scoreboard_camera_config->game_start_ns = pair->time;
          scoreboard_camera = Take(hm::scoreboard::CameraSession::Start(*scoreboard_camera_config));
        }
        scoreboard_image = Take(scoreboard_camera->Select(pair->time, [] { return DrainRequested(); }));
      } catch (const Failure& error) {
        if (render_camera)
          throw;
        layout_camera_failed = true;
        layout_frame->Reset(
            std::string(error.status.message()), hm::scoreboard::PausedLayoutFrame::Unavailable::kCameraUnavailable);
      }
    }
    if (layout_frame && layout_geometry && !layout_camera_failed) {
      if (layout_geometry->camera_region && !scoreboard_image)
        layout_frame->Reset(
            "Waiting for a synchronized scoreboard camera frame.",
            hm::scoreboard::PausedLayoutFrame::Unavailable::kCameraWait);
      else
        processor->RetainLayoutFrame(
            *layout_frame,
            scoreboard_image.get(),
            layout_geometry->polygon,
            layout_geometry->flip,
            layout_limit,
            pair->time);
    }
    const hm::scoreboard::Observation* reading = nullptr;
    if (reading_geometry)
      reading = Take(processor->ReadScoreboard(
          scoreboard_image.get(), reading_geometry->polygon, reading_geometry->flip, pair->time, scoreboard_delayed));
    for (size_t index = 0; index < outputs.size(); ++index) {
      const auto& output = outputs[index];
      std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> buffer(Take(output->Acquire()), gst_buffer_unref);
      auto settings = render_settings[index].second;
      if (scoreboard_delayed)
        settings.scoreboard.reset();
      if (settings.scoreboard)
        settings.scoreboard_source = scoreboard_image;
      if (settings.scoreboard_teams)
        settings.generated_scoreboard = reading;
      if (output_rink_map && encoded_outputs[index])
        settings.rink_map = std::make_shared<const hm::draw_display::RinkMapFrame>(preview_boxes.RinkFrame(
            processor->generation(), processor->width(), processor->height(), pair->time, pair->sequence));
      buffer.reset(Take(processor->Render(
          buffer.release(),
          render_settings[index].first,
          settings,
          output.get() == preview_output && overlay_state.selection().players ? &preview_boxes : nullptr)));
      Status(output->Push(buffer.release(), pair->time - first, pair->duration));
      if (presented_frames && output.get() == preview_output)
        presented_frames->Remember(
            pair->time - first,
            presented_metadata(*pair, render_settings[index].first, settings, completed.observation.crop));
    }
    if (audio) {
      for (const auto& pcm : early_audio)
        for (size_t index = 0; index < outputs.size(); ++index)
          if (encoded_outputs[index])
            Status(outputs[index]->PushAudio(pcm));
      early_audio.clear();
      for (;;) {
        auto pcm = Take(audio->ReadUntil(pair->time + pair->duration + audio_source_offset));
        if (!pcm)
          break;
        pcm->sample -= first_audio_sample;
        for (const auto& output : outputs)
          Status(output->PushAudio(*pcm));
      }
      // The sample past the nearest one that begins before the picture ends, where there is one.
      while (paced_audio) {
        auto pcm = Take(audio->ReadUntil(
            hm::media::CoveringAudioWatermark(
                first + audio_source_offset, pair->time - first + pair->duration, audio->format().rate)));
        if (!pcm)
          break;
        pcm->sample -= first_audio_sample;
        for (size_t index = 0; index < outputs.size(); ++index)
          if (!encoded_outputs[index])
            Status(outputs[index]->PushAudio(*pcm));
        early_audio.push_back(std::move(*pcm));
      }
    }
    next_preview_time = pair->time - first + 1;
    publish_preview_ready();
    ++frames;
    first_output();
    tracks += completed.observation.tracks.size();
    g_print(
        "HSTREAM_AMD_FRAME sequence=%" G_GUINT64_FORMAT " time-ns=%" G_GUINT64_FORMAT " detections=%zu tracks=%zu\n",
        pair->sequence,
        pair->time,
        completed.detection_count,
        completed.observation.tracks.size());
    const auto position = std::min(horizon, pair->time + pair->duration - start);
    playback_position = position;
    ReportProgress(
        record,
        screen.get(),
        screen_run,
        position,
        horizon,
        pair->duration,
        output_info.fps_n,
        output_info.fps_d,
        progress_generation);
    // This pair was the clip's last, or the last the time limit allows.
    if (clip_frames && clip_place(pair->time) + 1 >= clip_frames) {
      clip_reason = "end-boundary";
      break;
    }
    if (limit_frames && frames >= limit_frames)
      break;
    // No source, audio or output operation is waiting when a pause is
    // acknowledged. SIGSTOP can therefore never consume their stall budgets.
    repositioned = false;
    if (!service_control())
      break;
    if (!repositioned)
      pair = Take(source->Read());
    if (!pair)
      break;
  }
  if (!pair && !DrainRequested() && !AbortRequested())
    clip_reason = "source-eos";
  std::move(report_clip_result).Invoke();
  if (DrainRequested())
    g_print("HSTREAM_AMD_STOP status=draining frames=%" G_GUINT64_FORMAT "\n", frames);
  for (const auto& output : outputs) {
    // A desktop Stop can SIGCONT a process whose output clocks are still
    // PAUSED. Resume the clocks before waiting for the audio/video mux EOS.
    Status(output->SetPaused(false));
    Status(output->Finish());
    // The mux and AAC editor are done. Close the sink's duplicate before the
    // named output's NFS cleanup, while the original remains open for Commit.
    // DataLoss means close() failed to write the archive back, so that one is
    // fatal. A teardown failure is not: Commit publishes the same inode
    // through its own descriptor, so say so and go on rather than discard a
    // drained, complete archive. Going on leaves the dup open, so the NFS
    // cleanup below silly-renames inside the quarantine instead of
    // unlinking; the sinks are destroyed before the outputs, which retires
    // the tombstone in time for the destructor's second rmdir.
    if (const auto released = output->ReleaseOutputDescriptor(); !released.ok()) {
      if (absl::IsDataLoss(released))
        throw Failure(released);
      g_printerr(
          "HSTREAM_AMD_OUTPUT status=descriptor-retained message=%s\n", std::string(released.message()).c_str());
    }
  }
  publish_preview_ready();
  commit(frames, tracks);
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 2 && std::string(argv[1]) == "--benchmark-backend") {
    std::cout << "amd\n";
    return 0;
  }
  const auto child_proof = hm::game_operation::EnableIsolatedChildProof();
  if (!child_proof.ok()) {
    std::cerr << "hstream-cli cannot establish descendant cleanup proof: " << child_proof << '\n';
    return 78;
  }
  if (const auto* parent = std::getenv("HSTREAM_UI_PARENT_PID")) {
    char* end{};
    const auto expected = std::strtol(parent, &end, 10);
    if (!*parent || !end || *end || expected <= 0 || expected > INT32_MAX || prctl(PR_SET_PDEATHSIG, SIGTERM) ||
        getppid() != expected) {
      std::cerr << "hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID\n";
      return 78;
    }
  }
  const bool decode_benchmark = argc >= 2 && std::string(argv[1]) == "--benchmark-decode";
  // A cleanup needs no runtime. This first parse prints nothing. It tells whether the command line
  // is a valid cleanup, however its flags are spelled, and only that skips the runtime selection;
  // a valid launch keeps its result. A command line it turns down, --help included, is parsed
  // again under diagnostics, where master parsed it.
  auto options = decode_benchmark ? absl::StatusOr<hm::program::AmdPipelineOptions>(absl::UnknownError(""))
                                  : hm::program::ParseAmdPipelineOptions({argv, argv + argc}, /*help=*/false);
  const bool clean_only = options.ok() && options->clean != hm::program::AmdCleanMode::kNone;
  // Before diagnostics, so the re-executed process owns the only report.
  std::vector<std::string> runtime_notes;
  std::filesystem::path selected_va_plugin;
  if (!clean_only) {
    if (const auto runtime = hm::gpu::UseAmdRuntime(argv, &runtime_notes, &selected_va_plugin); !runtime.ok()) {
      std::cerr << "hstream-cli runtime setup failed: " << runtime << '\n';
      return 78;
    }
  }
  // A session set up for another vendor's GPU can name its VA driver for every process.
  const auto va_driver = clean_only ? std::nullopt : hm::gpu::UseAmdVaDriver();
  hm::diagnostics::Initialize("hstream-cli", argc ? argv[0] : nullptr);
  g_set_print_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stdout", message ? message : "");
    // `WriteRuntimeConsole` frames what begins with `HSTREAM_`. The desktop
    // also anchors these two at the start of a line, so they are framed the
    // same way: an unfinished SDK diagnostic must not leave a command's
    // answer looking like no answer at all.
    if (message &&
        (std::strncmp(message, "runtime property ", 17) == 0 ||
         std::strncmp(message, "runtime command failed:", 23) == 0))
      hm::WriteRuntimeRecord(message);
    else
      hm::WriteRuntimeConsole(message);
  });
  g_set_printerr_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stderr", message ? message : "");
    if (message) {
      std::fputs(message, stderr);
      std::fflush(stderr);
    }
  });
  g_log_set_default_handler(
      +[](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer data) {
        const char* category = (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL))
            ? "glib-error"
            : ((level & G_LOG_LEVEL_WARNING) ? "glib-warning" : (domain ? domain : "glib"));
        hm::diagnostics::Log(category, message ? message : "");
        if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_FLAG_FATAL))
          hm::diagnostics::Breadcrumb(category, message ? message : "");
        g_log_default_handler(domain, level, message, data);
      },
      nullptr);
  if (!hm::diagnostics::Directory().empty())
    g_printerr("HStream diagnostics: %s\n", hm::diagnostics::Directory().c_str());
  // The installed libraries can lack what this pipeline needs. Say when they
  // are in use, so a later "Cannot link VA video reader" or an LLVM option
  // collision has its cause beside it.
  for (const auto& note : runtime_notes)
    g_printerr("AMD runtime: %s. `make perf-rocm` prepares the private builds.\n", note.c_str());
  if (va_driver)
    g_printerr("AMD session: %s.\n", va_driver->c_str());
  if (decode_benchmark) {
    gst_init(nullptr, nullptr);
    const auto va = hm::gpu::RequireAmdGstPlugin("va", selected_va_plugin);
    if (!va.ok())
      std::cerr << va << '\n';
    const int code = va.ok() ? hm::benchmark::Decode(argc, argv) : 1;
    hm::diagnostics::Finish(code);
    return code;
  }
  int result = 0;
  std::filesystem::path owned_game;
  std::string owned_token;
  int64_t cleanup_grace = 0, cleanup_poll = 0;
  try {
    const auto baseline = Take(hm::baseline_config::load());
    cleanup_grace = baseline.values["workflow"]["shutdown_timeout_seconds"].as<int64_t>() * 1000;
    cleanup_poll = baseline.values["workflow"]["poll_interval_ms"].as<int64_t>();
    const auto args =
        Take(options.ok() ? std::move(options) : hm::program::ParseAmdPipelineOptions({argv, argv + argc}));
    if (clean_only) {
      CleanStitching(args, owned_game, owned_token);
    } else {
      const bool render = RenderVideo(args);
      if (render) {
        // P010 DMA-BUF import requires EGL. GStreamer's default X11 platform is
        // GLX, which cannot negotiate this GPU-resident preview path. Select the
        // required API before GStreamer creates any worker/context threads.
        const auto* platform = g_getenv("GST_GL_PLATFORM");
        Require(
            !platform || !*platform || std::string(platform) == "egl",
            "AMD Program preview requires GST_GL_PLATFORM=egl");
        g_setenv("GST_GL_PLATFORM", "egl", TRUE);
        if (PreviewOffscreen()) {
          // The window GStreamer's GL then makes is none, on the display Run gives the sink.
          g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
          g_setenv("GST_GL_API", "gles2", TRUE);
        } else if (args.window || !args.preview_windows.empty()) {
          // A window the launch names is an X11 window, named by its ID. In a
          // Wayland session GStreamer's GL would open the Wayland display instead
          // and take that ID for a Wayland surface. A preview with a window of its
          // own keeps GStreamer's choice.
          const auto* window = g_getenv("GST_GL_WINDOW");
          Require(
              !window || !*window || std::string(window) == "x11",
              "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11");
          g_setenv("GST_GL_WINDOW", "x11", TRUE);
        }
      }
      XInitThreads();
      gst_init(&argc, &argv);
      Status(hm::gpu::RequireAmdGstPlugin("va", selected_va_plugin));
      for (const char* name : {"coreelements", "app", "isomp4", "videoparsersbad"})
        Status(hm::gpu::RequireAmdGstPlugin(name));
      if (render)
        Status(hm::gpu::RequireAmdGstPlugin("opengl"));
      if (args.benchmark_stitching || args.benchmark_detection)
        RunBenchmark(args);
      else
        Run(args, owned_game, owned_token);
    }
  } catch (const std::exception& error) {
    hm::diagnostics::Log("amd-error", error.what());
    std::cerr << "hstream-cli: " << error.what() << '\n';
    result = interrupted ? 128 + interrupted : 1;
    try {
      hm::publication::CompletePipeline(false, 0);
    } catch (const std::exception& publication_error) {
      std::cerr << "hstream-cli could not record failed publication: " << publication_error.what() << '\n';
    }
  }
  hm::diagnostics::Finish(result);
  if (!owned_token.empty()) {
    const auto retired = hm::game_operation::RetireIsolatedChildren(cleanup_grace, cleanup_poll);
    const auto released = retired.ok() ? hm::game_operation::ReleaseLocal(owned_game, owned_token, true) : retired;
    if (!released.ok()) {
      std::cerr << released << '\n';
      result = result ? result : 1;
    }
    hm::game_operation::ForgetAuthorization(owned_game, owned_token);
  }
  return result;
}
