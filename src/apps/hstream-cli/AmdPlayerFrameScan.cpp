#include "AmdPlayerFrameScan.h"

#include <iomanip>
#include <sstream>

#include "PlayerFrameDetectorIdentity.h"
#include "PlayerFrameScan.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/AmdPlayerScanGraph.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramDetectorSettings.h"

namespace hm::program {
namespace {
namespace fs = std::filesystem;

// The AMD application's side of the scan. Everything the scan asks for after
// the graph has stopped is kept here, away from the graph.
class Graph final : public pipeline::PlayerFrameScanGraph {
 public:
  Graph(const ProgramLaunchConfig& launch, AmdPlayerScanGraph& graph, fs::path labels, std::string settings)
      : graph_(&graph),
        inference_file_(launch.inference_file),
        inference_text_(launch.inference_text),
        model_(graph.model()),
        labels_(std::move(labels)),
        settings_(std::move(settings)),
        rotation_(graph.rotation_degrees()) {}

  double RotationDegrees() const override {
    return rotation_;
  }

  absl::StatusOr<std::string> DetectorModelIdentity() const override {
    return pipeline::PlayerFrameMigraphxModelIdentity(
        inference_file_, inference_text_, static_cast<uint32_t>(model_.component_id), model_.onnx, labels_, settings_);
  }

  absl::StatusOr<std::string> DetectorRuntimeIdentity() override {
    return pipeline::PlayerFrameMigraphxRuntimeIdentity(model_.program_key);
  }

  int DetectorComponentId() const override {
    return model_.component_id;
  }

  absl::StatusOr<Elements> Describe() override {
    return Elements{
        graph_->pipeline(),
        graph_->detector(),
        graph_->fieldmask(),
        graph_->max_output_width(),
        graph_->raise_bbox_center_by_height_ratio(),
        graph_->lower_bbox_bottom_by_height_ratio(),
        // The saved rink mask stage has no other mode.
        true};
  }

 private:
  AmdPlayerScanGraph* graph_; // Read by Describe alone, while the graph stands.
  const fs::path inference_file_;
  const std::string inference_text_;
  const PanoramaInferModel model_;
  const fs::path labels_;
  const std::string settings_;
  const double rotation_;
};

constexpr char kInvalidArguments[] =
    "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300";
} // namespace

absl::Status RunAmdPlayerFrameScan(const AmdPlayerFrameScanRequest& r) {
  try {
    const auto& args = r.args;
    const auto& launch = r.launch;
    const auto& cfg = launch.configuration.values;
    if (!args.player_scan_output || !args.limit)
      return absl::InvalidArgumentError(kInvalidArguments);
    const auto cancelled = [&] { return r.cancelled && r.cancelled(); };
    // A number the launch did not give is the configuration's: the interval
    // Stitching Experiments samples at, and the game's calibration frame count.
    const int interval_ms = args.player_scan_interval_ms
        ? *args.player_scan_interval_ms
        : cfg["hstream_ui"]["stitching_experiments"]["scan_interval_ms"].as<int>();
    unsigned frame_count = 0;
    if (args.player_scan_frame_count)
      frame_count = static_cast<unsigned>(std::max(0, *args.player_scan_frame_count));
    else
      HM_ASSIGN_OR_RETURN(frame_count, ResolveCalibrationFrameCount(launch.configuration));
    if (*args.limit % GST_SECOND != 0 ||
        !pipeline::PlayerFrameScanArgumentsInRange(
            static_cast<int64_t>(*args.limit / GST_SECOND), interval_ms, frame_count))
      return absl::InvalidArgumentError(kInvalidArguments);
    // The report records which compiled program read the frames, and the model cache is what names one.
    if (!launch.amd.model_cache)
      return absl::FailedPreconditionError(
          "A player scan identifies its detector by the compiled model's cache key: enable runtime.amd.model_cache");

    stitching::PlayerFrameSelectionSettings settings;
    settings.duration_ns = *args.limit;
    settings.interval_ns = static_cast<uint64_t>(interval_ms) * GST_MSECOND;
    settings.frame_count = frame_count;
    std::shared_ptr<pipeline::PlayerFrameScanSession> session;
    GstClockTime start = r.start;
    if (args.player_scan_reference) {
      if (!args.player_scan_playback_start)
        return absl::InvalidArgumentError("A wrapped player scan requires reference, Playback start and report path");
      HM_ASSIGN_OR_RETURN(
          session,
          pipeline::PlanPlayerFrameScanSession(
              launch.game, args.player_scan_reference->c_str(), args.player_scan_playback_start->c_str(), *args.limit));
      start = session->window.anchor_ns;
    }

    ProgramCalibrationRequest calibration{};
    int width = 0;
    HM_ASSIGN_OR_RETURN(width, ResolveCalibrationMaxWidth(launch.configuration));
    calibration.max_output_width = static_cast<size_t>(width);

    // What the launch adds to the detector's own configuration.
    std::ostringstream detector_settings;
    detector_settings << std::setprecision(17) << "tiling=";
    if (launch.tiling)
      detector_settings << "overlap:" << launch.tiling->overlap << ",merge-iou:" << launch.tiling->merge_iou;
    else
      detector_settings << "off";
    fs::path labels;
    if (const auto file = launch.inference["property"]["labelfile-path"]; file && !file.IsNull())
      labels = ResolveDetectorAssetPath(file.as<std::string>(), launch.inference_file.parent_path());

    for (;;) {
      std::unique_ptr<AmdPlayerScanGraph> graph;
      HM_ASSIGN_OR_RETURN(graph, AmdPlayerScanGraph::Create({launch, r.reader, calibration, start, r.cancelled}));
      std::unique_ptr<pipeline::PlayerFrameScan> scan;
      HM_ASSIGN_OR_RETURN(
          scan,
          pipeline::PlayerFrameScan::Create(
              std::make_shared<Graph>(launch, *graph, labels, detector_settings.str()),
              launch.game,
              settings,
              start,
              session));
      HM_RETURN_IF_ERROR(scan->Attach());
      // Only the inferred, rink-filtered boundary frame completes a timed scan.
      const auto ended = graph->Run([&] { return scan->progress().boundary_observed; });
      // The graph has stopped. A stop before the boundary or the recording's end writes nothing.
      const bool interrupted = cancelled();
      if (!ended.ok() && !absl::IsCancelled(ended.status()))
        return ended.status();
      if (!ended.ok() || !pipeline::PlayerFrameScanCompletedCleanly(scan->progress(), interrupted, *ended))
        return absl::CancelledError("Player frame scan cancelled before completion");
      const bool wrap =
          session && !session->second_pass && session->window.second_duration_ns && *ended && !interrupted;
      HM_RETURN_IF_ERROR(scan->Finish(*args.player_scan_output, wrap));
      // The probes go before the graph they are on.
      scan.reset();
      graph.reset();
      if (!wrap)
        return absl::OkStatus();
      if (cancelled())
        return absl::CancelledError("Player scan cancelled at the recording boundary");
      session->second_pass = true;
      start = session->window.playback_start_ns;
      g_print("HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=%" G_GUINT64_FORMAT "\n", start);
    }
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("AMD player frame scan: ") + error.what());
  }
}

} // namespace hm::program
