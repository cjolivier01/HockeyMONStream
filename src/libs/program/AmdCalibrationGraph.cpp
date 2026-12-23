#include "hstream/src/libs/program/AmdCalibrationGraph.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <sstream>
#include <string_view>
#include <thread>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/media/StereoFramePlan.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/CalibrationSources.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/stitching/CalibrationCompletion.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"

namespace hm::program {
namespace {
using Element = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
using Message = std::unique_ptr<GstMessage, decltype(&gst_message_unref)>;

absl::Status CheckCompletion(
    const AmdCalibrationGraphRequest& r,
    const GstStructure* record,
    std::string& hugin,
    std::string& mask_fingerprint) {
  const char* output = gst_structure_get_string(record, "output-generation");
  const char* scope = gst_structure_get_string(record, "calibration-scope");
  if (!output || !*output || !scope ||
      stitching::calibration_completion_scope(output, r.invalidation_id, r.run_generation) != scope)
    return absl::AbortedError("Stitcher completion belongs to a different calibration generation");

  const auto status =
      stitching::validate_stitched_output_generation(r.launch.game.string(), output, r.invalidation_id, &hugin);
  if (!status.ok())
    return status;
  if (!r.expected_hugin_generation.empty() && hugin != r.expected_hugin_generation)
    return absl::AbortedError("Stitching maps changed after the alignment was selected");
  if (r.pass != AmdCalibrationPass::kAlignment) {
    const char* published = gst_structure_get_string(record, "mask-fingerprint");
    if (!published || !*published)
      return absl::DataLossError("Stitcher did not identify its published rink mask");
    const auto verified =
        stitching::validate_selected_field_mask(r.launch.game.string(), output, hugin, r.invalidation_id, published);
    if (!verified.ok())
      return verified;
    mask_fingerprint = published;
  }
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

absl::Status ConfigureStitcher(GstElement* stitch, const AmdCalibrationGraphRequest& r, const std::string& mask_time) {
  const auto& config = r.launch.configuration.values;
  const auto frame_count = ResolveCalibrationFrameCount(r.launch.configuration);
  if (!frame_count.ok())
    return frame_count.status();
  const auto width = ResolveCalibrationMaxWidth(r.launch.configuration);
  if (!width.ok())
    return width.status();

  const auto rotation = ResolveCalibrationRotation(r.launch.configuration);
  if (!rotation.ok())
    return rotation.status();
  const auto renderer = ResolveCalibrationCanvasRenderer(r.launch.configuration);
  if (!renderer.ok())
    return renderer.status();

  const bool timed = r.pass == AmdCalibrationPass::kTimedMask;
  std::ostringstream properties;
  properties.precision(17);
  properties << "one-pass-mode=1;configure-only=0;high-bit-depth=1;fused-rgb10-remap=1"
             << ";calibration-frame-count=" << *frame_count << ";calibration-run-generation=" << r.run_generation
             << ";calibration-playback-start-ns=" << r.playback_start
             << ";calibrate-field-mask=" << (r.pass != AmdCalibrationPass::kAlignment) << ";mask-preparation=1"
             << ";canvas-renderer=" << stitching::CanvasRendererName(*renderer)
             << ";post-stitch-rotate-degrees=" << *rotation << ";max-output-width=" << *width
             << ";blend-mode=" << r.launch.blend.mode << ";blend-feather-fraction=" << r.launch.blend.feather_fraction
             << ";compact-workspace=" << r.launch.amd.compact_stitch_workspace
             << ";use-cuda-pano-n=" << r.launch.use_cuda_pano_n;
  properties << ";calibration-camera-fingerprint=" << r.camera_fingerprint;
  if (r.materialized_selection)
    properties << ";materialize-selected-frames-only=1";
  if (r.pass != AmdCalibrationPass::kAlignment)
    properties << ";emit-calibration-mask-fingerprint=1";
  if (!r.expected_hugin_generation.empty())
    properties << ExpectedHuginGenerationProperty(r.expected_hugin_generation);
  if (timed) {
    const auto limits = stitching::ReadRinkMaskInputLimits(config);
    if (!limits.ok())
      return limits.status();
    properties << ";rink-mask-frame-time=" << mask_time << ";rink-mask-frame-position-ns=" << r.position
               << ";rink-mask-input-max-raw-bytes=" << limits->max_raw_bytes
               << ";rink-mask-input-max-file-bytes=" << limits->max_file_bytes;
  }
  const auto stage = config["pipeline"]["hmstitcher"];
  // A zero calibration reference captures the first pairs at playback start,
  // even when playback starts later in the recording.
  if (!timed && stitch_frame_time_to_nanoseconds(config["stitching"]["stitch_frame_time"].as<std::string>()) != 0) {
    const char* sample_span = nullptr;
    int best_rank = -1;
    for (const char* key :
         {"pipeline.hmstitcher.private-properties.calibration-sample-span-ns",
          "pipeline.hmstitcher.private-properties.calibration_sample_span_ns",
          "pipeline.hmstitcher.calibration-sample-span-ns",
          "pipeline.hmstitcher.calibration_sample_span_ns"}) {
      if (!get_node(config, key))
        continue;
      const auto it = r.launch.configuration.ranks.find(key);
      const int rank = it == r.launch.configuration.ranks.end() ? 0 : it->second;
      if (rank > best_rank) {
        sample_span = key;
        best_rank = rank;
      }
    }
    if (sample_span)
      properties << ";calibration-sample-span-ns=" << get_node(config, sample_span)->as<uint64_t>();
  }
  g_object_set(
      stitch,
      "plugin-type",
      "hmstitcher",
      "gpu-id",
      guint(r.launch.amd.gpu_id),
      "config-file",
      r.launch.game.c_str(),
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
      !GST_CLOCK_TIME_IS_VALID(r.playback_start) || !r.launch.amd.cancellation_poll_ns ||
      !r.launch.amd.operation_timeout_ns)
    return absl::InvalidArgumentError("Invalid AMD calibration pass scope, seek position or wait interval");
  const auto cancelled = [&] { return r.cancelled && r.cancelled(); };
  if (cancelled())
    return absl::CancelledError("Stitching calibration cancelled");
  const auto saved = stitching::load_game_config_file(game_storage::StatePath(r.launch.game, "config.yaml"));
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
  if (!r.reader.uses_sources(r.launch.chapters, r.launch.frame_offsets))
    return absl::FailedPreconditionError("Calibration reader differs from the requested camera sources");
  status = ValidateSavedCalibrationSources(r.launch, **saved);
  if (!status.ok())
    return status;
  if (r.camera_fingerprint.empty())
    return absl::FailedPreconditionError("Calibration requires the reserved camera fingerprint");
  if (r.materialized_selection && r.pass != AmdCalibrationPass::kAlignment)
    return absl::InvalidArgumentError("Selected-frame materialization solves no alignment and makes no mask");
  status = stitching::ValidateCalibrationCameraFingerprint(**saved, r.camera_fingerprint);
  if (!status.ok())
    return status;
  std::string mask_time;
  if (r.pass != AmdCalibrationPass::kAlignment) {
    const auto offset = stitching::ParseRinkMaskFrameTime(r.mask_time);
    if (!offset.ok())
      return offset.status();
    if (offset->has_value() != (r.pass == AmdCalibrationPass::kTimedMask))
      return absl::InvalidArgumentError("Rink mask frame time does not match the calibration pass");
    mask_time = stitching::FormatRinkMaskFrameTime(*offset);
    const auto effective_time = stitching::read_rink_mask_frame_time(r.launch.configuration.values);
    if (!effective_time.ok())
      return effective_time.status();
    const auto saved_time = stitching::read_rink_mask_frame_time(**saved);
    if (!saved_time.ok())
      return saved_time.status();
    if (mask_time != *effective_time || mask_time != *saved_time)
      return absl::FailedPreconditionError("Rink mask frame time differs from the launch or its saved selection");
    if (*offset) {
      const auto position = stitching::ResolveRinkMaskFrameTime(**offset, r.reader.duration());
      if (!position.ok())
        return position.status();
      if (*position != r.position)
        return absl::InvalidArgumentError("Timed rink mask position does not match the synchronized recording");
    }
  }
  if (r.pass == AmdCalibrationPass::kTimedMask &&
      get_node_value(**saved, "hstream_ui.stitching_calibration.status", std::string()) != "complete")
    return absl::FailedPreconditionError("Timed rink mask preparation requires a completed alignment");
  if (r.pass == AmdCalibrationPass::kTimedMask && r.expected_hugin_generation.empty())
    return absl::FailedPreconditionError("Timed rink mask preparation requires the selected Hugin generation");
  if (r.pass != AmdCalibrationPass::kTimedMask) {
    const auto reference = r.launch.configuration.values["stitching"]["stitch_frame_time"].as<std::string>();
    // A historical completed alignment can need an automatic mask without
    // having recorded a solve time. Reserving it for that pass keeps it unbound.
    const bool historical_mask = r.pass == AmdCalibrationPass::kAlignmentWithAutoMask &&
        get_node_value(**saved, "hstream_ui.stitching_calibration.status", std::string()) == "complete" &&
        !stitching::saved_stitch_frame_time(**saved);
    if (!historical_mask) {
      status = ValidateProgramCalibrationSelection(**saved, {reference, {}});
      if (!status.ok())
        return status;
    }
    const auto reference_ns = stitch_frame_time_to_nanoseconds(reference);
    status =
        stitching::validate_stitching_capture_reference(**saved, r.invalidation_id, reference_ns, r.playback_start);
    if (!status.ok())
      return status;
    const auto& left = r.reader.video_info(0);
    const auto& right = r.reader.video_info(1);
    const auto rates = media::ResolveStereoFrameRates(left.fps_n, left.fps_d, right.fps_n, right.fps_d);
    if (!rates.ok())
      return rates.status();
    const auto planned = PlanCalibrationPositions(
        reference_ns, r.playback_start, "auto", r.reader.duration(), rates->fps_n, rates->fps_d);
    if (!planned.ok())
      return planned.status();
    if (r.position != planned->alignment_ns)
      return absl::FailedPreconditionError("AMD alignment position differs from the reserved calibration reference");
  }
  const auto points = stitching::read_control_point_limit(**saved);
  const auto count = ResolveCalibrationFrameCount(r.launch.configuration);
  if (!points.ok())
    return points.status();
  if (!count.ok())
    return count.status();
  auto saved_count = get_node(**saved, "hstream_ui.stitching_calibration.frame_count");
  if (get_node_value(**saved, "hstream_ui.stitching_calibration.status", std::string()) != "complete") {
    if (!saved_count)
      saved_count = get_node(**saved, "stitching.calibration_frame_count");
    const auto effective_points = stitching::read_control_point_limit(r.launch.configuration.values);
    if (!effective_points.ok())
      return effective_points.status();
    if (!saved_count ||
        (!get_node(**saved, "hstream_ui.stitching_calibration.control_points") &&
         !get_node(**saved, "stitching.control_point_limit")) || *effective_points != *points)
      return absl::FailedPreconditionError("AMD alignment sampling controls must match the reserved generation");
  }
  if (saved_count && saved_count->as<unsigned>() != *count)
    return absl::FailedPreconditionError("AMD calibration frame count differs from the reserved generation");
  // The shared matcher reads HM_MAX_CONTROL_POINTS directly. A process
  // setting must agree with the same sampling controls the generation owns.
  for (const auto [name, expected] :
       {std::pair{"HM_MAX_CONTROL_POINTS", static_cast<unsigned>(*points)},
        std::pair{"HM_STITCH_CALIBRATION_FRAME_COUNT", *count}}) {
    if (const char* setting = g_getenv(name); setting && *setting) {
      const std::string_view value(setting);
      unsigned parsed = 0;
      const auto end = value.data() + value.size();
      const auto number = std::from_chars(value.data(), end, parsed);
      if (number.ec != std::errc{} || number.ptr != end || parsed != expected)
        return absl::FailedPreconditionError(std::string(name) + " conflicts with the reserved calibration generation");
    }
  }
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
  status = ConfigureStitcher(stitch.get(), r, mask_time);
  if (!status.ok())
    return status;
  g_object_set(sink.get(), "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  if (!gst_element_link(stitch.get(), sink.get()))
    return absl::FailedPreconditionError("Cannot attach the calibration sink to hmstitcher");

  VaStereoSourceConfig cameras{};
  cameras.gpu_id = r.launch.amd.gpu_id;
  cameras.queued_pairs = cameras.converter_buffers = r.launch.amd.reader_queue_frames;
  for (size_t i = 0; i < cameras.cameras.size(); ++i) {
    const auto& track = r.reader.video_info(i);
    cameras.cameras[i] = {r.launch.flips[i], track.displayWidth(), track.displayHeight()};
  }
  std::unique_ptr<GstPad, decltype(&gst_object_unref)> pad(
      gst_element_get_static_pad(stitch.get(), "sink"), gst_object_unref);
  // A recording time inside the final pair's interval selects that pair.
  // Keep the requested position in the mask provenance.
  const auto seek = std::min(r.position, r.reader.last_pair_time());
  auto source = VaStereoGraphSource::Create(graph.get(), pad.get(), cameras, r.reader, seek);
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
  std::string hugin;
  std::string mask_fingerprint;
  std::string materialized;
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
              r.launch.amd.cancellation_poll_ns,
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
        if (record && r.materialized_selection &&
            gst_structure_has_name(record, "hstream-stitching-frames-materialized")) {
          // The stitcher has published the retained inputs of this owner's selection and solves nothing.
          const char* selection = gst_structure_get_string(record, "selection-fingerprint");
          const char* invalidation = gst_structure_get_string(record, "invalidation-id");
          if (selection && *selection && invalidation && r.invalidation_id == invalidation) {
            materialized = selection;
            completed = true;
          } else {
            status = absl::AbortedError("Stitcher materialized frames for a different calibration generation");
          }
          break;
        }
        if (record && !r.materialized_selection &&
            gst_structure_has_name(record, "hstream-stitching-calibration-complete")) {
          status = CheckCompletion(r, record, hugin, mask_fingerprint);
          completed = status.ok();
          break;
        }
        if (record && gst_structure_has_name(record, "hstream-stitching-calibration-phase")) {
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
      if (eos_idle && !active &&
          Clock::now() - *eos_idle >= std::chrono::nanoseconds(r.launch.amd.operation_timeout_ns)) {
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
  if (!input.ok() && !(completed && absl::IsAborted(input)))
    return input;
  if (r.materialized_selection) {
    if (!completed)
      return absl::FailedPreconditionError("Selected-frame materialization stopped without a verified complete bundle");
    *r.materialized_selection = std::move(materialized);
    return absl::OkStatus();
  }
  if (!completed)
    return absl::DataLossError("Stitcher did not confirm calibration completion");
  if (r.validated_hugin_generation)
    *r.validated_hugin_generation = std::move(hugin);
  if (r.validated_mask_fingerprint && r.pass != AmdCalibrationPass::kAlignment)
    *r.validated_mask_fingerprint = std::move(mask_fingerprint);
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
