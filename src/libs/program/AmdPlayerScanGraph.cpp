#include "hstream/src/libs/program/AmdPlayerScanGraph.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iomanip>
#include <optional>
#include <sstream>
#include <thread>

#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/stitching/HuginProject.h"

namespace hm::program {
namespace {
using Element = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
using Message = std::unique_ptr<GstMessage, decltype(&gst_message_unref)>;

absl::Status BusError(GstMessage* message) {
  GError* error = nullptr;
  gchar* detail = nullptr;
  gst_message_parse_error(message, &error, &detail);
  const std::string description = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " +
      (error ? error->message : "GStreamer analysis error") + (detail ? std::string(" (") + detail + ")" : "");
  g_clear_error(&error);
  g_free(detail);
  return absl::UnavailableError(description);
}
} // namespace

struct AmdPlayerScanGraph::Impl {
  Element graph{nullptr, gst_object_unref};
  // Owned by the graph.
  GstElement *detector = nullptr, *fieldmask = nullptr;
  std::unique_ptr<VaStereoGraphSource> source;
  PanoramaInferModel model;
  double rotation = 0;
  size_t max_output_width = 0;
  float raise = 0, lower = 0;
  std::function<bool()> cancelled;
  GstClockTime poll = 0, timeout = 0;
  bool ran = false;
};

AmdPlayerScanGraph::AmdPlayerScanGraph(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
AmdPlayerScanGraph::~AmdPlayerScanGraph() {
  // The source stops the graph before it leaves it.
  impl_->source.reset();
  if (impl_->graph)
    gst_element_set_state(impl_->graph.get(), GST_STATE_NULL);
}

GstElement* AmdPlayerScanGraph::pipeline() const {
  return impl_->graph.get();
}
GstElement* AmdPlayerScanGraph::detector() const {
  return impl_->detector;
}
GstElement* AmdPlayerScanGraph::fieldmask() const {
  return impl_->fieldmask;
}
const PanoramaInferModel& AmdPlayerScanGraph::model() const {
  return impl_->model;
}
double AmdPlayerScanGraph::rotation_degrees() const {
  return impl_->rotation;
}
size_t AmdPlayerScanGraph::max_output_width() const {
  return impl_->max_output_width;
}
float AmdPlayerScanGraph::raise_bbox_center_by_height_ratio() const {
  return impl_->raise;
}
float AmdPlayerScanGraph::lower_bbox_bottom_by_height_ratio() const {
  return impl_->lower;
}

absl::StatusOr<std::unique_ptr<AmdPlayerScanGraph>> AmdPlayerScanGraph::Create(const AmdPlayerScanGraphConfig& c) {
  try {
    const auto& launch = c.launch;
    const auto& amd = launch.amd;
    const auto& cfg = launch.configuration.values;
    if (!GST_CLOCK_TIME_IS_VALID(c.start) || c.start >= c.reader.duration() || !amd.cancellation_poll_ns ||
        !amd.operation_timeout_ns)
      return absl::InvalidArgumentError("Invalid player scan position or wait interval");
    // Historical telemetry reuse replaces the detector, and a scan is the detector's reading.
    if (launch.inference_file.empty())
      return absl::FailedPreconditionError("A player scan needs the detector: turn off historical telemetry reuse");
    if (!c.reader.uses_sources(launch.chapters, launch.frame_offsets))
      return absl::FailedPreconditionError("The player scan's reader differs from the saved camera sources");
    HM_RETURN_IF_ERROR(ValidateProgramCalibrationSelection(launch.saved_game, c.calibration));
    HM_RETURN_IF_ERROR(ValidateSavedCalibrationSources(launch, launch.saved_game));
    auto impl = std::make_unique<Impl>();
    impl->cancelled = c.cancelled;
    impl->poll = amd.cancellation_poll_ns;
    impl->timeout = amd.operation_timeout_ns;
    impl->max_output_width = c.calibration.max_output_width;
    HM_ASSIGN_OR_RETURN(impl->rotation, ResolveCalibrationRotation(launch.configuration));
    ProgramOutputConfig output;
    HM_ASSIGN_OR_RETURN(output, ResolveProgramOutputConfig(launch.configuration));
    const auto bounds = cfg["ice_boundaries"];
    impl->raise = bounds["raise_bbox_center_by_height_ratio"].as<float>();
    impl->lower = bounds["lower_bbox_bottom_by_height_ratio"].as<float>();
    HM_RETURN_IF_ERROR(LoadAmdGraphPlugins());

    // The maps the stitcher loads must be the ones this launch looked at.
    std::string generation;
    {
      auto lock = stitching::HuginProject::RecoverAndLock(launch.game);
      if (!lock.ok())
        return lock.status();
      HM_ASSIGN_OR_RETURN(generation, stitching::HuginProject::GenerationId(launch.game, **lock));
    }

    impl->graph.reset(gst_pipeline_new("player-frame-scan"));
    if (!impl->graph)
      return absl::InternalError("Cannot create the player scan pipeline");
    auto* graph = impl->graph.get();
    const auto add = [&](GstElement* element, const char* name) -> absl::StatusOr<GstElement*> {
      if (!element)
        return absl::FailedPreconditionError(std::string("Missing player scan element ") + name);
      if (!gst_bin_add(GST_BIN(graph), element)) {
        gst_object_unref(element);
        return absl::InternalError(std::string("Cannot attach ") + name);
      }
      return element;
    };
    GstElement *stitch, *sink;
    HM_ASSIGN_OR_RETURN(stitch, add(gst_element_factory_make("hmstitcher", "hmstitcher0"), "hmstitcher"));
    // The scan schedules inference itself, with its gate: the detector reads every frame it is given.
    YAML::Node inference = YAML::Clone(launch.inference);
    inference["property"]["interval"] = 0;
    auto infer = CreatePanoramaInfer(
        launch.inference_file,
        inference,
        amd.gpu_id,
        amd.maximum_inference_io_bytes,
        amd.model_cache,
        launch.tiling,
        c.cancelled);
    if (!infer.ok())
      return infer.status();
    HM_ASSIGN_OR_RETURN(impl->detector, add(*infer, "hminfer"));
    HM_ASSIGN_OR_RETURN(impl->model, DescribePanoramaInfer(impl->detector));
    auto mask = CreateSavedFieldMask(launch.game, impl->raise, impl->lower);
    if (!mask.ok())
      return mask.status();
    HM_ASSIGN_OR_RETURN(impl->fieldmask, add(*mask, "hmfieldmask"));
    HM_ASSIGN_OR_RETURN(sink, add(gst_element_factory_make("fakesink", "player-scan-output"), "fakesink"));

    // The saved maps as Program's stitcher loads them, with the pair's identity
    // left on each frame, Program's tone and the saved rotation: the output the
    // baseline's rink mask was made for.
    std::ostringstream properties;
    properties << "one-pass-mode=0;high-bit-depth=1;fused-rgb10-remap=1;emit-frame-pair-meta=1;blend-mode="
               << launch.blend.mode << ";blend-feather-fraction=" << launch.blend.feather_fraction
               << ";max-output-width=" << impl->max_output_width << ";use-cuda-pano-n=" << launch.use_cuda_pano_n
               << ";compact-workspace=" << amd.compact_stitch_workspace
               << ";post-stitch-rotate-degrees=" << std::setprecision(17) << impl->rotation
               << ExpectedHuginGenerationProperty(generation);
    g_object_set(
        stitch,
        "plugin-type",
        "hmstitcher",
        "gpu-id",
        guint(amd.gpu_id),
        "config-file",
        launch.game.c_str(),
        "num-output-buffers",
        cfg["pipeline"]["hmstitcher"]["num-output-buffers"].as<guint>(),
        "output-pool-extra-buffers",
        0u,
        "plugin-private-config",
        properties.str().c_str(),
        "high-bit-depth",
        TRUE,
        nullptr);
    g_object_set(
        stitch,
        "shadow-lift",
        gdouble(output.render.shadow_lift_percent),
        "shadow-lift-black-point",
        gboolean(output.render.lift_shadow_black_point),
        "exposure",
        gdouble(output.render.exposure),
        nullptr);
    // The sink must not keep a panorama: the stitcher's pool is small.
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    if (!gst_element_link_many(stitch, impl->detector, impl->fieldmask, sink, nullptr))
      return absl::FailedPreconditionError("Cannot link the player scan graph");

    VaStereoSourceConfig cameras{};
    cameras.gpu_id = amd.gpu_id;
    cameras.queued_pairs = cameras.converter_buffers = amd.reader_queue_frames;
    for (size_t i = 0; i < cameras.cameras.size(); ++i) {
      const auto& track = c.reader.video_info(i);
      cameras.cameras[i] = {launch.flips[i], track.displayWidth(), track.displayHeight()};
    }
    std::unique_ptr<GstPad, decltype(&gst_object_unref)> pad(
        gst_element_get_static_pad(stitch, "sink"), gst_object_unref);
    // A place inside the final pair's interval is that pair.
    HM_ASSIGN_OR_RETURN(
        impl->source,
        VaStereoGraphSource::Create(graph, pad.get(), cameras, c.reader, std::min(c.start, c.reader.last_pair_time())));
    return std::unique_ptr<AmdPlayerScanGraph>(new AmdPlayerScanGraph(std::move(impl)));
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("AMD player scan graph: ") + error.what());
  }
}

absl::StatusOr<bool> AmdPlayerScanGraph::Run(const std::function<bool()>& complete) {
  auto& s = *impl_;
  if (s.ran || !s.source)
    return absl::FailedPreconditionError("A player scan graph runs once");
  s.ran = true;
  const auto cancelled = [&] { return s.cancelled && s.cancelled(); };
  if (cancelled())
    return absl::CancelledError("Player frame scan cancelled");
  std::unique_ptr<GstBus, decltype(&gst_object_unref)> bus(gst_element_get_bus(s.graph.get()), gst_object_unref);
  if (gst_element_set_state(s.graph.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    Message message(gst_bus_pop_filtered(bus.get(), GST_MESSAGE_ERROR), gst_message_unref);
    s.source.reset();
    return message ? BusError(message.get()) : absl::UnavailableError("Could not start the player scan graph");
  }

  // One thread owns the reader. Its bounded queues can be full while the
  // detector works, so the bus, the scan's completion and a stop stay live on
  // a thread of their own.
  std::atomic<bool> done{false}, source_failed{false}, source_ended{false};
  absl::Status status;
  bool recording_ended = false;
  std::thread monitor([&] {
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> draining;
    for (;;) {
      if (cancelled()) {
        status = absl::CancelledError("Player frame scan cancelled");
        break;
      }
      if (complete && complete())
        break;
      Message message(
          gst_bus_timed_pop_filtered(bus.get(), s.poll, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS)),
          gst_message_unref);
      if (message && GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_ERROR) {
        status = BusError(message.get());
        break;
      }
      if (message && GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_EOS) {
        recording_ended = true;
        break;
      }
      if (source_failed.load())
        break;
      // The recording's last pairs leave the graph within one of its waits.
      if (source_ended.load()) {
        if (!draining)
          draining = Clock::now();
        else if (Clock::now() - *draining >= std::chrono::nanoseconds(s.timeout)) {
          status = absl::DataLossError("The player scan graph did not finish the recording's last pairs");
          break;
        }
      }
    }
    done = true;
    s.source->Interrupt();
  });
  absl::Status input;
  while (!done.load()) {
    auto pushed = s.source->PushNext();
    if (!pushed.ok()) {
      // An interrupted read is how the monitor stops this loop.
      if (!done.load()) {
        input = pushed.status();
        source_failed = true;
      }
      break;
    }
    if (!*pushed) {
      source_ended = true;
      break;
    }
  }
  monitor.join();
  // Stops the graph: no frame is in flight once this returns.
  s.source.reset();
  gst_element_set_state(s.graph.get(), GST_STATE_NULL);
  if (cancelled())
    return absl::CancelledError("Player frame scan cancelled");
  if (!status.ok())
    return status;
  if (!input.ok())
    return input;
  return recording_ended;
}

} // namespace hm::program
