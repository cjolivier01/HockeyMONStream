#include "hstream/src/libs/program/AmdCalibrationGraph.h"

#include <atomic>
#include <chrono>
#include <sstream>
#include <thread>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/stitching/CalibrationCompletion.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

namespace hm::program {
namespace {
using Element = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
using Message = std::unique_ptr<GstMessage, decltype(&gst_message_unref)>;

absl::Status CheckCompletion(const AmdCalibrationGraphRequest& r, const GstStructure* record) {
  const char* output = gst_structure_get_string(record, "output-generation");
  const char* scope = gst_structure_get_string(record, "calibration-scope");
  if (!output || !*output || !scope ||
      stitching::calibration_completion_scope(output, r.invalidation_id, r.run_generation) != scope)
    return absl::AbortedError("Stitcher completion belongs to a different calibration generation");

  std::string hugin;
  const auto status =
      stitching::validate_stitched_output_generation(r.game.string(), output, r.invalidation_id, &hugin);
  if (!status.ok())
    return status;
  if (r.pass != AmdCalibrationPass::kAlignment &&
      !stitching::is_field_mask_configured_for_validated_generation(r.game.string(), output, hugin, r.invalidation_id))
    return absl::FailedPreconditionError("Rink mask does not match the completed stitching calibration");
  return absl::OkStatus();
}

absl::Status BusError(GstMessage* message) {
  GError* error = nullptr;
  gchar* detail = nullptr;
  gst_message_parse_error(message, &error, &detail);
  const std::string description = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " +
      (error ? error->message : "GStreamer calibration error") + (detail ? std::string(" (") + detail + ")" : "");
  g_clear_error(&error);
  g_free(detail);
  return absl::UnavailableError(description);
}

absl::Status ConfigureStitcher(GstElement* stitch, const AmdCalibrationGraphRequest& r) {
  const auto& config = r.config;
  const auto frame_count = config["stitching"]["calibration_frame_count"].as<unsigned>();
  if (frame_count < 1 || frame_count > 64)
    return absl::InvalidArgumentError("Stitching calibration must select between 1 and 64 frame pairs");
  const auto blend = stitching::ResolveBlendSettings(config);
  if (!blend.ok())
    return blend.status();
  const auto width = stitching::ResolveStitchingCalibrationMaxWidth(config, {});
  if (!width.ok())
    return width.status();

  const bool timed = r.pass == AmdCalibrationPass::kTimedMask;
  std::ostringstream properties;
  properties.precision(17);
  properties << "one-pass-mode=1;configure-only=0;high-bit-depth=1;fused-rgb10-remap=1"
             << ";calibration-frame-count=" << frame_count << ";calibration-run-generation=" << r.run_generation
             << ";calibration-playback-start-ns=" << r.playback_start
             << ";calibrate-field-mask=" << (r.pass != AmdCalibrationPass::kAlignment)
             << ";mask-preparation=" << (r.pass != AmdCalibrationPass::kAlignmentWithAutoMask)
             << ";max-output-width=" << *width << ";blend-mode=" << blend->mode
             << ";blend-feather-fraction=" << blend->feather_fraction
             << ";compact-workspace=" << r.amd.compact_stitch_workspace
             << ";use-cuda-pano-n=" << config["stitching"]["use_cuda_pano_n"].as<bool>();
  if (timed)
    properties << ";rink-mask-frame-time=" << r.mask_time << ";rink-mask-frame-position-ns=" << r.position;
  if (const auto angle = get_node(config, "stitching.post_stitch_rotate_degrees"); angle && angle->IsScalar())
    properties << ";post-stitch-rotate-degrees=" << angle->as<double>();
  const auto stage = config["pipeline"]["hmstitcher"];
  if (r.position != 0)
    if (const auto span = get_node(stage, "calibration-sample-span-ns"); span && span->IsScalar())
      properties << ";calibration-sample-span-ns=" << span->as<uint64_t>();
  g_object_set(
      stitch,
      "plugin-type",
      "hmstitcher",
      "gpu-id",
      guint(r.amd.gpu_id),
      "config-file",
      r.game.c_str(),
      "num-output-buffers",
      stage["num-output-buffers"].as<guint>(),
      "output-pool-extra-buffers",
      0u,
      "plugin-private-config",
      properties.str().c_str(),
      "high-bit-depth",
      TRUE,
      nullptr);
  return absl::OkStatus();
}

absl::Status Run(const AmdCalibrationGraphRequest& r) {
  const char* owner = g_getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  if (!owner || !*owner || r.invalidation_id != owner)
    return absl::FailedPreconditionError("The AMD calibration graph requires the reserved invalidation owner");
  if (r.run_generation.empty() || r.run_generation.find_first_of(";=") != std::string::npos ||
      !GST_CLOCK_TIME_IS_VALID(r.position) || r.position >= r.reader.duration() ||
      !GST_CLOCK_TIME_IS_VALID(r.playback_start) || !r.amd.cancellation_poll_ns || !r.amd.operation_timeout_ns)
    return absl::InvalidArgumentError("Invalid AMD calibration pass scope, seek position or wait interval");
  if (r.pass == AmdCalibrationPass::kTimedMask) {
    const auto offset = stitching::ParseRinkMaskFrameTime(r.mask_time);
    if (!offset.ok())
      return offset.status();
    if (!*offset)
      return absl::InvalidArgumentError("Timed rink mask preparation requires a recording time");
    const auto position = stitching::ResolveRinkMaskFrameTime(**offset, r.reader.duration());
    if (!position.ok())
      return position.status();
    if (static_cast<GstClockTime>(*position) != r.position)
      return absl::InvalidArgumentError("Timed rink mask position does not match the synchronized recording");
  }
  const auto cancelled = [&] { return r.cancelled && r.cancelled(); };
  if (cancelled())
    return absl::CancelledError("Stitching calibration cancelled");
  const auto saved = stitching::load_game_config_file(game_storage::StatePath(r.game, "config.yaml"));
  if (!saved.ok())
    return saved.status();
  if (!saved->has_value())
    return absl::FailedPreconditionError("Missing saved stitching calibration claim");
  const auto choices = stitching::read_stitching_backend_choices(**saved);
  if (!choices.ok())
    return choices.status();
  auto status = stitching::validate_stitching_backend_generation(**saved, r.invalidation_id, *choices);
  if (!status.ok())
    return status;
  status = LoadAmdGraphPlugins();
  if (!status.ok())
    return status;
  Element graph(gst_pipeline_new("amd-calibration"), gst_object_unref);
  if (!graph)
    return absl::InternalError("Cannot create the AMD calibration pipeline");
  Element stitch(gst_element_factory_make("hmstitcher", "hmstitcher0"), gst_object_unref);
  Element sink(gst_element_factory_make("fakesink", "calibration-output"), gst_object_unref);
  if (!stitch || !sink)
    return absl::FailedPreconditionError("Missing a calibration graph element");
  gst_object_ref_sink(stitch.get());
  gst_object_ref_sink(sink.get());
  gst_bin_add_many(GST_BIN(graph.get()), stitch.get(), sink.get(), nullptr);
  status = ConfigureStitcher(stitch.get(), r);
  if (!status.ok())
    return status;
  g_object_set(sink.get(), "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  if (!gst_element_link(stitch.get(), sink.get()))
    return absl::FailedPreconditionError("Cannot attach the calibration sink to hmstitcher");

  VaStereoSourceConfig cameras{};
  cameras.gpu_id = r.amd.gpu_id;
  cameras.queued_pairs = cameras.converter_buffers = r.amd.reader_queue_frames;
  for (size_t i = 0; i < cameras.cameras.size(); ++i) {
    const auto& track = r.reader.video_info(i);
    cameras.cameras[i] = {r.flips[i], track.displayWidth(), track.displayHeight()};
  }
  std::unique_ptr<GstPad, decltype(&gst_object_unref)> pad(
      gst_element_get_static_pad(stitch.get(), "sink"), gst_object_unref);
  auto source = VaStereoGraphSource::Create(graph.get(), pad.get(), cameras, r.reader, r.position);
  if (!source.ok())
    return source.status();
  std::unique_ptr<GstBus, decltype(&gst_object_unref)> bus(gst_element_get_bus(graph.get()), gst_object_unref);
  if (gst_element_set_state(graph.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    Message message(gst_bus_pop_filtered(bus.get(), GST_MESSAGE_ERROR), gst_message_unref);
    return message ? BusError(message.get()) : absl::UnavailableError("Could not start the AMD calibration graph");
  }

  // One thread owns the reader. Its bounded queues can be full while Hugin,
  // ONNX or an operator is busy, so the bus and cancellation must remain live
  // independently of the next source read.
  std::atomic<bool> done{false}, source_failed{false};
  bool completed = false;
  std::thread monitor([&] {
    bool active = false;
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> eos_idle;
    for (;;) {
      if (cancelled()) {
        status = absl::CancelledError("Stitching calibration cancelled");
        break;
      }
      Message message(
          gst_bus_timed_pop_filtered(
              bus.get(),
              r.amd.cancellation_poll_ns,
              GstMessageType(GST_MESSAGE_ELEMENT | GST_MESSAGE_ERROR | GST_MESSAGE_EOS)),
          gst_message_unref);
      if (message && GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_ERROR) {
        status = BusError(message.get());
        break;
      }
      if (message && GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_EOS && !eos_idle)
        eos_idle = Clock::now();
      if (message && GST_MESSAGE_TYPE(message.get()) == GST_MESSAGE_ELEMENT &&
          GST_MESSAGE_SRC(message.get()) == GST_OBJECT(stitch.get())) {
        const auto* record = gst_message_get_structure(message.get());
        if (gst_structure_has_name(record, "hstream-stitching-calibration-complete")) {
          status = CheckCompletion(r, record);
          completed = status.ok();
          break;
        }
        if (gst_structure_has_name(record, "hstream-stitching-calibration-phase")) {
          gboolean running;
          if (gst_structure_get_boolean(record, "active", &running)) {
            active = running;
            if (eos_idle)
              eos_idle = Clock::now();
          }
        }
      }
      if (source_failed.load())
        break;
      if (eos_idle && !active && Clock::now() - *eos_idle >= std::chrono::nanoseconds(r.amd.operation_timeout_ns)) {
        status = absl::DataLossError("End of recording before stitching calibration completion");
        break;
      }
    }
    done = true;
    (*source)->Interrupt();
    g_object_set(stitch.get(), "cancel-pending-work", TRUE, nullptr);
  });
  absl::Status input;
  while (!done.load()) {
    auto frame = (*source)->PushNext();
    if (!frame.ok()) {
      input = frame.status();
      source_failed = true;
      break;
    }
    if (!*frame)
      break;
  }
  monitor.join();
  if (cancelled())
    return absl::CancelledError("Stitching calibration cancelled");
  if (!status.ok())
    return status;
  if (!completed || (!input.ok() && !absl::IsAborted(input)))
    return input;
  return absl::OkStatus();
}
} // namespace

absl::Status RunAmdCalibrationGraph(const AmdCalibrationGraphRequest& request) {
  try {
    return Run(request);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("AMD calibration graph: ") + error.what());
  }
}
} // namespace hm::program
