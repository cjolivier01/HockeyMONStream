#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerCtx.h"

#include "VaProgramReference.h"

#include <fcntl.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker_payload.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramReferenceAudio.h"
#include "hstream/src/libs/program/RotationControls.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace hm::program {
namespace {
void Check(bool ok, const std::string& diagnostic) {
  if (!ok)
    throw std::runtime_error(diagnostic);
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}
constexpr int kWidth = 3840, kHeight = 2160, kFpsN = 60000, kFpsD = 1001;
} // namespace

VaProgramReference::VaProgramReference(
    GstElement* graph,
    GstElement* stitcher,
    const std::filesystem::path& game,
    const std::filesystem::path& application,
    const std::filesystem::path& output,
    GstClockTime start)
    : output_(std::filesystem::absolute(output)) {
  Check(std::filesystem::create_directory(output_), "Program reference requires a new output directory");
  const auto model = std::filesystem::canonical(application).parent_path() / "config_infer_yolov8_hockey_fp16.yaml";
  auto launch = Take(LoadProgramLaunchConfig(
      std::filesystem::absolute(game).string(),
      application,
      {"pipeline.primary-gie.config-file=" + model.string(), "pipeline.hmaudio.enable=1"}));
  Check(
      launch.inference_file == model && launch.inference["property"]["network-mode"].as<int>() == 2 &&
          launch.inference["property"]["interval"].as<int>() == 0 && !launch.tiling,
      "Expected full-frame FP16 inference");
  const auto& settings = launch.amd;
  auto* infer = Take(CreatePanoramaInfer(
      model,
      launch.inference,
      settings.gpu_id,
      settings.maximum_inference_io_bytes,
      settings.model_cache,
      launch.tiling,
      {}));
  gst_bin_add(GST_BIN(graph), infer);
  const auto boundaries = launch.configuration.values["ice_boundaries"];
  auto* mask = Take(CreateSavedFieldMask(
      game,
      boundaries["raise_bbox_center_by_height_ratio"].as<float>(),
      boundaries["lower_bbox_bottom_by_height_ratio"].as<float>()));
  gst_bin_add(GST_BIN(graph), mask);
  auto* tracker = Take(CreatePanoramaTracker(settings.tracker, 1));
  gst_bin_add(GST_BIN(graph), tracker);
  camera_ = gst_element_factory_make("vpplaytracker", nullptr);
  auto* crop = gst_element_factory_make("playcropper", nullptr);
  Check(camera_ && crop && register_hstream_batch_demux(), "Missing camera, cropper or batch demux factory");
  auto* demux = gst_element_factory_make("hstreambatchdemux", nullptr);
  handoff_ = NewProgramHandoffSink(24);
  Check(demux && handoff_, "Missing Program output");
  gst_bin_add_many(GST_BIN(graph), camera_, crop, demux, handoff_, nullptr);
  camera_settings_ = launch.camera;
  YAML::Node camera_document;
  camera_document["play-tracker"] = camera_settings_;
  const auto config = output_ / "camera.yaml";
  std::ofstream camera_file(config);
  camera_file.exceptions(std::ios::badbit | std::ios::failbit);
  camera_file << camera_document;
  camera_file.close();
  const auto angles = [](float left, float right) {
    return ";fixed-edge-rotation-angle-left=" + SerializeFixedEdgeRotationAngle(left) +
        ";fixed-edge-rotation-angle-right=" + SerializeFixedEdgeRotationAngle(right);
  };
  const auto telemetry = "telemetry-db-dir=" + output_.string() + ";telemetry-game-id=reference" +
      angles(launch.tracker_edge_angles.first, launch.tracker_edge_angles.second);
  const auto rendering = Take(ResolveProgramOutputConfig(launch.configuration)).render;
  const auto crop_properties = "transform-object-meta=1" +
      angles(rendering.fixed_edge_rotation_angle_left, rendering.fixed_edge_rotation_angle_right);
  g_object_set(
      camera_,
      "plugin-type",
      "vpplaytracker",
      "config-file",
      config.c_str(),
      "plugin-private-config",
      telemetry.c_str(),
      nullptr);
  g_object_set(
      crop,
      "plugin-type",
      "playcropper",
      "config-file",
      game.c_str(),
      "output-width",
      guint(kWidth),
      "output-height",
      guint(kHeight),
      "num-output-buffers",
      1u,
      "output-pool-extra-buffers",
      0u,
      "plugin-private-config",
      crop_properties.c_str(),
      nullptr);
  Check(
      gst_element_link_many(stitcher, infer, mask, tracker, camera_, crop, demux, nullptr),
      "Cannot link Program stages");
  auto* picture = gst_element_request_pad_simple(demux, "src_0");
  auto* input = gst_element_get_static_pad(handoff_, "sink");
  Check(picture && input && gst_pad_link(picture, input) == GST_PAD_LINK_OK, "Cannot link demux to Program encoder");
  gst_object_unref(input);
  gst_object_unref(picture);
  auto* pad = gst_element_get_static_pad(camera_, "src");
  gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, Camera, this, nullptr);
  gst_object_unref(pad);
  GstVideoInfo video{};
  Check(gst_video_info_set_format(&video, GST_VIDEO_FORMAT_P010_10LE, kWidth, kHeight), "Invalid Program geometry");
  video.fps_n = kFpsN;
  video.fps_d = kFpsD;
  video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  Check(gst_video_colorimetry_from_string(&video.colorimetry, "bt709"), "Invalid reference color");
  video.colorimetry.range = GST_VIDEO_COLOR_RANGE_0_255;
  int fd = open((output_ / "program.partial.mp4").c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
  Check(fd >= 0, "Cannot exclusively create Program archive");
  auto close_fd = absl::MakeCleanup([&] { close(fd); });
  VaProgramSinkConfig sink{
      VaProgramSinkKind::kHevcMp4,
      settings.gpu_id,
      video,
      settings.output_pool_frames,
      settings.operation_timeout_ns,
      settings.cancellation_poll_ns,
      false,
      fd,
      29372,
      60,
      settings.maximum_encoded_packet_bytes,
      0,
      nullptr,
      std::nullopt};
  const std::array<double, 2> offsets{launch.frame_offsets[0] * kFpsD / kFpsN, launch.frame_offsets[1] * kFpsD / kFpsN};
  const auto audio = Take(ResolveProgramAudioConfig(launch.configuration, offsets));
  Check(audio.has_value(), "Reference requires the saved camera audio track");
  Check(!launch.chapters[audio->camera].empty(), "Reference audio has no recording");
  audio_reader_ = audio->reader;
  VaBridgeAudio track{
      audio->reader,
      {launch.chapters[audio->camera].front()},
      start + static_cast<GstClockTime>(std::llround(offsets[audio->camera] * GST_SECOND))};
  // Both pinned camera chapters have stereo AAC at 48 kHz. The bridge verifies the input.
  sink.audio = VaProgramAudioConfig{
      {48000, 2}, audio->queue_samples, audio->bitrate, audio->alsa_device, false, audio->paced_playback};
  bridge_ = Take(VaProgramBridge::Create(handoff_, sink, gpu::RgbResizeFilter::kNearest, std::move(track)));
}

GstPadProbeReturn VaProgramReference::Camera(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto& self = *static_cast<VaProgramReference*>(data);
  auto* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
  g_assert_nonnull(batch);
  g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
  auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  g_assert_cmpuint(frame->frame_num, ==, self.samples_.size());
  g_assert_true(frame->bInferDone);
  const auto* raw = detection_snapshot::find_meta(batch, frame);
  using Rink = fieldmask::FieldMaskPayload;
  using Policy = playtracker::PlayTrackerPayload;
  const auto* rink = Rink::get_payload<Rink>(frame);
  const auto* policy = Policy::get_payload<Policy>(frame);
  const auto* generation = stitching::find_stitched_output_generation_meta(frame);
  g_assert_nonnull(raw);
  g_assert_nonnull(rink);
  g_assert_nonnull(policy);
  g_assert_nonnull(generation);
  g_assert_true(rink->revision() == generation->generation() + ":" + generation->authorization_id());
  self.detections_ += raw->detections.size();
  std::vector<tracking::Observation> observations;
  std::set<uint64_t> ids;
  const NvOSD_RectParams* camera = nullptr;
  for (auto* node = frame->obj_meta_list; node; node = node->next) {
    auto* object = static_cast<const NvDsObjectMeta*>(node->data);
    if (object->object_id != UNTRACKED_OBJECT_ID) {
      g_assert_true(ids.insert(object->object_id).second);
      const auto& box = object->tracker_bbox_info.org_bbox_coords;
      g_assert_cmpfloat(box.width, >, 0);
      g_assert_cmpfloat(box.height, >, 0);
      observations.push_back(
          {object->object_id,
           {box.left,
            box.top,
            box.left + box.width,
            box.top + box.height,
            object->tracker_confidence,
            object->class_id,
            0}});
    } else if (object->class_id == DsPlayTrackerInitParams::kPlayBoxClassIdBase) {
      g_assert_null(camera);
      camera = &object->rect_params;
    }
  }
  self.tracks_ += ids.size();
  if (!ids.empty())
    ++self.active_;
  if (!self.reference_) {
    const auto field = rink->field_box();
    auto reference = tracking::ProgramCamera::Create(
        policy->arena_box(),
        self.camera_settings_,
        hm::BBox(field.x, field.y, field.x + field.width, field.y + field.height));
    g_assert_true(reference.ok());
    self.reference_ = std::move(*reference);
  }
  const auto comparison = self.reference_->Process(observations, double(kFpsN) / kFpsD);
  g_assert_true(comparison.ok());
  g_assert_true(bool(*comparison) == bool(camera));
  if (camera) {
    ++self.rectangles_;
    g_assert_cmpfloat(camera->width, >, 0);
    g_assert_cmpfloat(camera->height, >, 0);
    const auto& box = **comparison;
    const float delta = std::max(
        {std::abs(float(box.left) - camera->left),
         std::abs(float(box.top) - camera->top),
         std::abs(float(box.right) - (camera->left + camera->width)),
         std::abs(float(box.bottom) - (camera->top + camera->height))});
    if (delta > 0.5 && self.maximum_delta_ <= 0.5)
      std::cerr << "First Program camera difference at source frame " << frame->frame_num << " (" << delta << " px)\n";
    self.maximum_delta_ = std::max(self.maximum_delta_, delta);
  }
  self.samples_.push_back({frame->buf_pts, *comparison});
  return GST_PAD_PROBE_OK;
}

void VaProgramReference::CheckArchive(unsigned expected) {
  const auto done = bridge_->Wait();
  Check(done.ok(), done.ToString());
  const auto partial = output_ / "program.partial.mp4";
  const auto video = Take(media::ReadMp4VideoTrack(partial, audio_reader_.operation_timeout_ns, {}));
  const auto audio = CheckProgramReferenceAudio(partial, audio_reader_, video.duration_ns);
  Check(audio.ok(), audio.ToString());
  std::cout << "HSTREAM_PROGRAM_REFERENCE frames=" << samples_.size() << " detections=" << detections_
            << " tracks=" << tracks_ << " tracked_frames=" << active_ << " camera_boxes=" << rectangles_
            << " max_camera_delta_px=" << maximum_delta_ << std::endl;
  Check(
      video.codec == media::VideoCodec::kHevc && video.width == kWidth && video.height == kHeight &&
          video.frames == expected && samples_.size() == expected && detections_ && active_ && rectangles_ &&
          maximum_delta_ <= 0.5f,
      "Program archive or observations disagree with submitted frames");
}
void VaProgramReference::MarkTelemetry(bool success) {
  gst_element_send_event(
      camera_,
      gst_event_new_custom(
          GST_EVENT_CUSTOM_DOWNSTREAM_OOB,
          gst_structure_new_empty(
              success ? "hstream-playtracker-telemetry-eos" : "hstream-playtracker-telemetry-failed")));
}
void VaProgramReference::FinalizeTelemetry() {
  g_object_set(camera_, "finalize-telemetry", TRUE, nullptr);
  gboolean ok = FALSE;
  g_object_get(camera_, "last-property-set-ok", &ok, nullptr);
  const auto* manifest =
      static_cast<const char*>(g_object_get_data(G_OBJECT(camera_), "hstream-telemetry-output-path"));
  Check(ok && manifest && std::filesystem::is_regular_file(manifest), "Program telemetry did not finalize");
  hm::recording::Database database(manifest);
  database.Validate();
  hm::recording::Statement run(
      database.get(),
      "SELECT completed, outcome, sample_count, (SELECT count(*) FROM detections), "
      "(SELECT count(*) FROM tracks), (SELECT count(*) FROM replay_frames) FROM runs");
  const auto n = static_cast<int64_t>(samples_.size());
  Check(
      run.Next() && run.Int(0) == 1 && run.Text(1) == "end-of-stream" && run.Int(2) == n &&
          run.Int(3) == static_cast<int64_t>(detections_) && run.Int(4) == static_cast<int64_t>(tracks_) &&
          run.Int(5) == n && !run.Next(),
      "Program telemetry disagrees with observed frames, detections or tracks");
  hm::recording::Statement frames(
      database.get(),
      "SELECT f.sample_id,f.source_id,f.source_frame,f.pts_ns,c.left,c.top,c.width,c.height "
      "FROM frames f LEFT JOIN cameras c ON c.run_id=f.run_id AND c.sample_id=f.sample_id AND c.role='program' "
      "ORDER BY f.sample_id");
  for (size_t i = 0; i < samples_.size(); ++i) {
    const auto& sample = samples_[i];
    Check(
        frames.Next() && frames.Int(0) == static_cast<int64_t>(i + 1) && frames.Int(1) == 0 &&
            frames.Int(2) == static_cast<int64_t>(i) && frames.Int(3) == static_cast<int64_t>(sample.pts) &&
            frames.IsNull(4) == !sample.camera,
        "Program telemetry frame identity or rectangle presence changed");
    if (sample.camera) {
      const auto& box = *sample.camera;
      Check(
          std::abs(frames.Real(4) - box.left) <= 0.5 && std::abs(frames.Real(5) - box.top) <= 0.5 &&
              std::abs(frames.Real(4) + frames.Real(6) - box.right) <= 0.5 &&
              std::abs(frames.Real(5) + frames.Real(7) - box.bottom) <= 0.5,
          "Recorded Program rectangle differs from the independent camera policy");
    }
  }
  Check(!frames.Next(), "Unexpected additional Program telemetry frames");
  std::filesystem::rename(output_ / "program.partial.mp4", output_ / "program.mp4");
}
} // namespace hm::program

int main(int argc, char** argv) {
  return hm::program::RunVaStereoReference(
      argc,
      argv,
      [](GstElement* graph,
         GstElement* stitcher,
         const std::filesystem::path& game,
         const std::filesystem::path& application,
         const std::filesystem::path& output,
         GstClockTime start) -> std::unique_ptr<hm::program::StereoReferenceOutput> {
        return std::make_unique<hm::program::VaProgramReference>(graph, stitcher, game, application, output, start);
      });
}
