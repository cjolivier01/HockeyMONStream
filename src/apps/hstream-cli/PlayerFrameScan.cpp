#include "PlayerFrameScan.h"

#include <gstnvdsmeta.h>
#include <unistd.h>
#include <algorithm>
#include <array>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <tuple>

#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace hm::pipeline {
namespace {
namespace fs = std::filesystem;

absl::Status error(const std::string& message) {
  return PlayerFrameScanError(message);
}

absl::StatusOr<NvDsFrameMeta*> single_frame(GstBuffer* buffer) {
  auto* batch = buffer ? gst_buffer_get_nvds_batch_meta(buffer) : nullptr;
  if (!batch || batch->num_frames_in_batch != 1 || !batch->frame_meta_list || batch->frame_meta_list->next)
    return error("expected exactly one stitched frame per inference batch");
  auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  if (!frame || !GST_CLOCK_TIME_IS_VALID(frame->buf_pts))
    return error("missing stitched frame timestamp");
  return frame;
}

absl::StatusOr<YAML::Node> game_config(const fs::path& directory) {
  auto config = stitching::load_game_config_file(directory / "_hockeymon/config.yaml");
  if (!config.ok())
    return config.status();
  if (!config->has_value())
    return error("missing baseline config.yaml");
  return **config;
}

absl::StatusOr<std::string> generation(const fs::path& directory) {
  auto lock = stitching::HuginProject::RecoverAndLock(directory);
  if (!lock.ok())
    return lock.status();
  return stitching::HuginProject::GenerationId(directory, **lock);
}

// The report's record of the rink filter, in the spelling the scan has always
// written: both offsets as single-precision numbers, and the flag as a number.
std::string mask_settings(const PlayerFrameScanGraph::Elements& elements) {
  std::ostringstream result;
  result << std::setprecision(9) << "raise=" << elements.raise_bbox_center_by_height_ratio
         << ";lower=" << elements.lower_bbox_bottom_by_height_ratio
         << ";strict=" << static_cast<int>(elements.require_existing_mask);
  return result.str();
}

absl::StatusOr<stitching::PlayerFramePairIdentity> pair_identity(const hm::StitchingFramePair& pair) {
  stitching::PlayerFramePairIdentity result;
  result.timeline_pts_ns = pair.timeline_pts;
  const std::array<hm::DecodedFrameSequence, 2> cameras{pair.left, pair.right};
  for (size_t i = 0; i < 2; ++i) {
    const auto& camera = cameras[i];
    const char* uri = g_quark_to_string(camera.source_uri);
    if (!uri || !GST_CLOCK_TIME_IS_VALID(camera.source_pts))
      return error("missing exact source identity");
    gchar* hostname = nullptr;
    gchar* path = g_filename_from_uri(uri, &hostname, nullptr);
    const bool local = path && (!hostname || !*hostname || g_strcmp0(hostname, "localhost") == 0);
    if (local)
      result.cameras[i] = {path, camera.source_pts, camera.source_id, camera.sequence};
    g_free(path);
    g_free(hostname);
    if (!local)
      return error("selection requires local file-backed camera sources");
  }
  HM_RETURN_IF_ERROR(stitching::CanonicalizePlayerFramePair(&result));
  return result;
}
} // namespace

absl::Status PlayerFrameScanError(const std::string& message) {
  return absl::FailedPreconditionError("Player frame scan: " + message);
}

absl::StatusOr<std::shared_ptr<PlayerFrameScanSession>> PlanPlayerFrameScanSession(
    const fs::path& game_directory,
    const char* reference_time,
    const char* playback_start,
    uint64_t search_duration_ns) {
  const auto config = YAML::LoadFile((game_directory / "_hockeymon/config.yaml").string());
  stitching::CalibrationRecordingTimeline timeline;
  HM_ASSIGN_OR_RETURN(timeline, stitching::ReadCalibrationRecordingTimeline(game_directory, config));
  const int64_t reference = hm::stitch_frame_time_to_nanoseconds(reference_time);
  const int64_t playback = hm::stitch_frame_time_to_nanoseconds(playback_start);
  if (playback < 0)
    return absl::InvalidArgumentError("Player scan Playback start must be nonnegative");
  stitching::PlayerFrameScanWindow window;
  HM_ASSIGN_OR_RETURN(
      window,
      stitching::PlanPlayerFrameScanWindow(
          reference, timeline.duration_ns, timeline.frame_interval_ns, playback, search_duration_ns));
  auto session = std::make_shared<PlayerFrameScanSession>();
  session->window = window;
  return session;
}

PlayerFrameScan::PlayerFrameScan(
    std::shared_ptr<PlayerFrameScanGraph> graph,
    fs::path game_directory,
    stitching::PlayerFrameSelectionSettings settings,
    std::shared_ptr<PlayerFrameScanSession> session)
    : graph_(std::move(graph)),
      game_directory_(std::move(game_directory)),
      settings_(settings),
      session_(std::move(session)),
      timing_(session_ ? session_->pass_duration() : settings.duration_ns, settings.interval_ns) {}

absl::StatusOr<std::unique_ptr<PlayerFrameScan>> PlayerFrameScan::Create(
    std::shared_ptr<PlayerFrameScanGraph> graph,
    const fs::path& game_directory,
    const stitching::PlayerFrameSelectionSettings& settings,
    uint64_t decode_anchor_ns,
    std::shared_ptr<PlayerFrameScanSession> session) {
  HM_RETURN_IF_ERROR(stitching::ValidatePlayerFrameSelectionSettings(settings));
  if (!graph)
    return error("missing pipeline");
  auto result = std::unique_ptr<PlayerFrameScan>(new PlayerFrameScan(graph, game_directory, settings, session));
  if (session)
    decode_anchor_ns = session->window.anchor_ns;
  result->decode_anchor_ns_ = decode_anchor_ns;
  result->rotation_degrees_ = graph->RotationDegrees();
  HM_ASSIGN_OR_RETURN(result->initial_generation_, generation(game_directory));
  HM_ASSIGN_OR_RETURN(
      result->expected_output_generation_, stitching::current_stitched_output_generation_id(game_directory));
  cv::Mat mask;
  HM_ASSIGN_OR_RETURN(mask, stitching::load_field_mask(game_directory, result->expected_output_generation_));
  HM_ASSIGN_OR_RETURN(result->expected_mask_fingerprint_, stitching::PlayerFrameMaskFingerprint(mask));
  HM_ASSIGN_OR_RETURN(result->detector_identity_, graph->DetectorModelIdentity());
  YAML::Node config;
  HM_ASSIGN_OR_RETURN(config, game_config(game_directory));
  HM_ASSIGN_OR_RETURN(
      result->context_["source_context"], stitching::player_frame_source_context(config, decode_anchor_ns));
  result->context_["decode_anchor_ns"] = std::to_string(decode_anchor_ns);
  if (session) {
    result->context_["scan_clock"] = "wrapped-elapsed-v1";
    result->context_["scan_reference_ns"] = std::to_string(session->window.reference_ns);
    result->context_["scan_recording_duration_ns"] = std::to_string(session->window.recording_duration_ns);
    result->context_["scan_playback_start_ns"] = std::to_string(session->window.playback_start_ns);
  }
  result->context_["baseline_generation"] = result->initial_generation_;
  result->context_["output_generation"] = result->expected_output_generation_;
  result->context_["detector_identity"] = result->detector_identity_;
  result->context_["rink_mask_sha256"] = result->expected_mask_fingerprint_;
  result->context_["output_rotation_degrees"] = std::to_string(result->rotation_degrees_);
  return result;
}

PlayerFrameScan::~PlayerFrameScan() {
  for (const auto& [pad, id] : probes_) {
    gst_pad_remove_probe(pad, id);
    gst_object_unref(pad);
  }
}

absl::Status PlayerFrameScan::Attach() {
  PlayerFrameScanGraph::Elements elements;
  HM_ASSIGN_OR_RETURN(elements, graph_->Describe());
  if (!elements.pipeline || !elements.detector || !elements.fieldmask)
    return error("analysis graph is missing inference, rink mask or stitching");
  pipeline_ = elements.pipeline;
  max_output_width_ = elements.max_output_width;
  if (!elements.require_existing_mask)
    return error("rink masking must require an existing mask");
  context_["fieldmask_settings"] = mask_settings(elements);
  for (const auto& [element, name, callback] :
       {std::tuple<GstElement*, const char*, GstPadProbeCallback>{elements.detector, "sink", Gate},
        std::tuple<GstElement*, const char*, GstPadProbeCallback>{elements.fieldmask, "src", Observe}}) {
    GstPad* pad = gst_element_get_static_pad(element, name);
    if (!pad)
      return error(std::string("missing analysis pad ") + name);
    const auto id = gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, callback, this, nullptr);
    if (!id) {
      gst_object_unref(pad);
      return error("cannot attach analysis probe");
    }
    probes_.emplace_back(pad, id);
  }
  return absl::OkStatus();
}

GstPadProbeReturn PlayerFrameScan::Fail(GstPad*, const absl::Status& status) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (failure_.ok()) {
    failure_ = status;
    GError* cause = g_error_new_literal(GST_STREAM_ERROR, GST_STREAM_ERROR_FAILED, status.ToString().c_str());
    gst_element_post_message(
        pipeline_, gst_message_new_error(GST_OBJECT(pipeline_), cause, "Player frame scan failed"));
    g_error_free(cause);
  }
  return GST_PAD_PROBE_DROP;
}

GstPadProbeReturn PlayerFrameScan::Gate(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  auto* self = static_cast<PlayerFrameScan*>(data);
  try {
    const auto selected = self->GateFrame(GST_PAD_PROBE_INFO_BUFFER(info));
    return selected.ok() ? (*selected ? GST_PAD_PROBE_OK : GST_PAD_PROBE_DROP) : self->Fail(pad, selected.status());
  } catch (const std::exception& exception) {
    return self->Fail(pad, error(exception.what()));
  } catch (...) {
    return self->Fail(pad, error("unknown sampling failure"));
  }
}

GstPadProbeReturn PlayerFrameScan::Observe(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  auto* self = static_cast<PlayerFrameScan*>(data);
  try {
    const auto status = self->ObserveFrame(GST_PAD_PROBE_INFO_BUFFER(info));
    return status.ok() ? GST_PAD_PROBE_OK : self->Fail(pad, status);
  } catch (const std::exception& exception) {
    return self->Fail(pad, error(exception.what()));
  } catch (...) {
    return self->Fail(pad, error("unknown scoring failure"));
  }
}

absl::StatusOr<bool> PlayerFrameScan::GateFrame(GstBuffer* buffer) {
  NvDsFrameMeta* frame;
  HM_ASSIGN_OR_RETURN(frame, single_frame(buffer));
  const auto pair = hm::stitching_frame_pair(frame);
  if (!pair || !GST_CLOCK_TIME_IS_VALID(pair->timeline_pts))
    return error("stitcher did not preserve the synchronized raw camera pair");
  if (!pair->left.source_uri || !pair->right.source_uri || !GST_CLOCK_TIME_IS_VALID(pair->left.source_pts) ||
      !GST_CLOCK_TIME_IS_VALID(pair->right.source_pts))
    return error("scan gate lost the physical source positions");
  const PlayerFrameScanPairPosition position{
      {{pair->left.source_uri, pair->left.source_pts}, {pair->right.source_uri, pair->right.source_pts}}};
  const bool boundary = session_ && session_->second_pass && session_->physical_anchor &&
      PlayerFrameScanReachedAnchor(position, *session_->physical_anchor);
  return timing_.Select(pair->timeline_pts, boundary);
}

absl::Status PlayerFrameScan::ObserveFrame(GstBuffer* buffer) {
  NvDsFrameMeta* frame;
  HM_ASSIGN_OR_RETURN(frame, single_frame(buffer));
  HM_RETURN_IF_ERROR(ValidatePlayerFrameScanMask(frame));
  const auto pair = hm::stitching_frame_pair(frame);
  if (!pair || !GST_CLOCK_TIME_IS_VALID(pair->timeline_pts))
    return error("sample lost its camera pair metadata");
  uint64_t elapsed_ns;
  HM_ASSIGN_OR_RETURN(elapsed_ns, timing_.Elapsed(pair->timeline_pts));
  const auto* output = stitching::find_stitched_output_generation_meta(frame);
  const auto* mask = hm::UserApplicationPayload::get_payload<hm::fieldmask::FieldMaskPayload>(frame);
  if (output->generation() != expected_output_generation_ || output->hugin_generation() != initial_generation_)
    return error("baseline geometry changed during the scan");
  if (runtime_detector_identity_.empty()) {
    // The detector can build or load what it runs while the graph starts. Bind
    // what it actually loaded only after inference, then require the same at
    // shutdown.
    HM_ASSIGN_OR_RETURN(runtime_detector_identity_, graph_->DetectorRuntimeIdentity());
    context_["detector_model_identity"] = detector_identity_;
    context_["detector_runtime_identity"] = runtime_detector_identity_;
    const std::string material = detector_identity_ + ":" + runtime_detector_identity_;
    gchar* combined = g_compute_checksum_for_string(G_CHECKSUM_SHA256, material.c_str(), material.size());
    context_["detector_identity"] = combined;
    g_free(combined);
  }
  if (context_["rink_mask_revision"].empty()) {
    std::string fingerprint;
    HM_ASSIGN_OR_RETURN(fingerprint, stitching::PlayerFrameMaskFingerprint(mask->mask()));
    if (fingerprint != expected_mask_fingerprint_)
      return error("loaded mask differs from the baseline");
    context_["rink_mask_revision"] = mask->revision();
  } else if (context_["rink_mask_revision"] != mask->revision()) {
    return error("rink-mask authority changed during the scan");
  }
  // Even an immediate physical boundary must validate the loaded detector and
  // mask before the second pass can finish with no new samples.
  if (timing_.AtBoundary(pair->timeline_pts))
    return timing_.Observe(pair->timeline_pts);
  if (observations_.size() + (session_ ? session_->observations.size() : 0) >= settings_.maximum_observations)
    return error("observation limit exceeded");
  if (!overlap_) {
    HM_ASSIGN_OR_RETURN(
        overlap_,
        stitching::LoadPlayerFrameOverlap(
            game_directory_,
            {cv::Size(pair->left_width, pair->left_height), cv::Size(pair->right_width, pair->right_height)},
            max_output_width_,
            rotation_degrees_));
    if (overlap_->generation_id != initial_generation_)
      return error("overlap maps belong to a different baseline generation");
  }
  if (overlap_->canvas_size != cv::Size(frame->source_frame_width, frame->source_frame_height) ||
      !frame->pipeline_width || !frame->pipeline_height)
    return error("analysis geometry differs from overlap maps");
  stitching::PlayerFramePairIdentity identity;
  HM_ASSIGN_OR_RETURN(identity, pair_identity(*pair));
  if (session_) {
    identity.timeline_pts_ns = session_->elapsed_before_pass() + elapsed_ns;
    if (!session_->second_pass && !session_->physical_anchor)
      session_->physical_anchor = PlayerFrameScanPairPosition{
          {{pair->left.source_uri, pair->left.source_pts}, {pair->right.source_uri, pair->right.source_pts}}};
  }
  for (const auto& camera : identity.cameras) {
    if (std::none_of(
            sources_.begin(), sources_.end(), [&](const auto& source) { return source.path == camera.path; })) {
      stitching::PlayerFrameSourceBinding binding;
      HM_ASSIGN_OR_RETURN(binding, stitching::BindPlayerFrameSource(camera.path));
      sources_.push_back(std::move(binding));
    }
  }
  std::vector<stitching::PlayerFrameBox> boxes;
  const double sx = static_cast<double>(frame->source_frame_width) / frame->pipeline_width;
  const double sy = static_cast<double>(frame->source_frame_height) / frame->pipeline_height;
  const int detector = graph_->DetectorComponentId();
  for (auto* item = frame->obj_meta_list; item; item = item->next) {
    const auto* object = static_cast<NvDsObjectMeta*>(item->data);
    if (!object || object->unique_component_id != detector || object->class_id != 0)
      continue;
    auto box = object->detector_bbox_info.org_bbox_coords;
    if (box.width <= 0 || box.height <= 0)
      box = {object->rect_params.left, object->rect_params.top, object->rect_params.width, object->rect_params.height};
    boxes.push_back({box.left * sx, box.top * sy, box.width * sx, box.height * sy, object->confidence, 0});
    if (boxes.size() > 256)
      return error("too many rink-filtered people in a sampled frame");
  }
  stitching::PlayerFrameObservation observation;
  HM_ASSIGN_OR_RETURN(observation, stitching::ScorePlayerFrame(identity, boxes, overlap_->mask, overlap_->canvas_size));
  observations_.push_back(std::move(observation));
  return timing_.Observe(pair->timeline_pts);
}

absl::Status PlayerFrameScan::Finish(const fs::path& report_path, bool continue_after_eos) {
  std::lock_guard<std::mutex> lock(mutex_);
  HM_RETURN_IF_ERROR(failure_);
  std::string current;
  HM_ASSIGN_OR_RETURN(current, generation(game_directory_));
  if (current != initial_generation_)
    return error("baseline generation changed before scan completion");
  HM_ASSIGN_OR_RETURN(current, stitching::current_stitched_output_generation_id(game_directory_));
  if (current != expected_output_generation_)
    return error("output geometry changed before scan completion");
  cv::Mat mask;
  HM_ASSIGN_OR_RETURN(mask, stitching::load_field_mask(game_directory_, expected_output_generation_));
  HM_ASSIGN_OR_RETURN(current, stitching::PlayerFrameMaskFingerprint(mask));
  if (current != expected_mask_fingerprint_)
    return error("rink mask changed before scan completion");
  HM_ASSIGN_OR_RETURN(current, graph_->DetectorModelIdentity());
  if (current != detector_identity_)
    return error("detector inputs changed before scan completion");
  if (!runtime_detector_identity_.empty()) {
    HM_ASSIGN_OR_RETURN(current, graph_->DetectorRuntimeIdentity());
    if (current != runtime_detector_identity_)
      return error("loaded detector engine/parser changed before scan completion");
  }
  YAML::Node config;
  HM_ASSIGN_OR_RETURN(config, game_config(game_directory_));
  HM_ASSIGN_OR_RETURN(current, stitching::player_frame_source_context(config, decode_anchor_ns_));
  if (current != context_["source_context"])
    return error("source settings changed before scan completion");
  for (const auto& source : sources_) {
    stitching::PlayerFrameSourceBinding current_binding;
    HM_ASSIGN_OR_RETURN(current_binding, stitching::BindPlayerFrameSource(source.path));
    if (current_binding.path != source.path || current_binding.size != source.size ||
        current_binding.modification_time_ns != source.modification_time_ns)
      return error("source file changed before scan completion");
  }
  if (session_) {
    if (!session_->second_pass && observations_.empty())
      return error("the calibration reference did not yield a synchronized inferred anchor");
    if (!session_->context.empty() && session_->context != context_)
      return error("source, baseline, mask or detector identity changed across the scan wrap");
    session_->context = context_;
    for (const auto& source : sources_) {
      const auto found = std::find_if(session_->sources.begin(), session_->sources.end(), [&](const auto& value) {
        return value.path == source.path;
      });
      if (found == session_->sources.end())
        session_->sources.push_back(source);
      else if (found->size != source.size || found->modification_time_ns != source.modification_time_ns)
        return error("camera recording changed across the scan wrap");
    }
    session_->observations.insert(
        session_->observations.end(),
        std::make_move_iterator(observations_.begin()),
        std::make_move_iterator(observations_.end()));
    if (continue_after_eos)
      return absl::OkStatus();
    observations_ = std::move(session_->observations);
    sources_ = session_->sources;
    for (const auto& source : sources_) {
      stitching::PlayerFrameSourceBinding checked;
      HM_ASSIGN_OR_RETURN(checked, stitching::BindPlayerFrameSource(source.path));
      if (checked.size != source.size || checked.modification_time_ns != source.modification_time_ns)
        return error("camera recording changed before wrapped selection publication");
    }
  }
  stitching::PlayerFrameSelectionReport report;
  if (observations_.empty()) {
    report.unavailable_reason = "No synchronized inferred frames were observed before EOS";
  } else {
    HM_ASSIGN_OR_RETURN(report, stitching::SelectPlayerFrames(settings_, observations_, sources_, context_));
  }
  const fs::path temporary = report_path.string() + ".tmp-" + std::to_string(getpid());
  std::error_code ec;
  {
    std::ofstream output(temporary, std::ios::trunc);
    output << stitching::PlayerFrameSelectionReportYaml(report) << '\n';
    output.close();
    if (!output) {
      fs::remove(temporary, ec);
      return error("cannot write selection report");
    }
  }
  fs::rename(temporary, report_path, ec);
  if (ec) {
    fs::remove(temporary);
    return error("cannot publish selection report: " + ec.message());
  }
  g_print(
      "HSTREAM_PLAYER_FRAME_SCAN observations=%zu selected=%zu report=%s\n",
      report.observation_count,
      report.plan ? report.plan->selected.size() : 0,
      report_path.c_str());
  return absl::OkStatus();
}
} // namespace hm::pipeline
