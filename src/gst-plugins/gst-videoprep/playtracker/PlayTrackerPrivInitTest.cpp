#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/playtracker_replay/ReplaySession.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/tracking/CameraSeekState.h"

#include "absl/status/status.h"
#ifdef HSTREAM_USE_HIP
#include "absl/cleanup/cleanup.h"
#endif
#include "hockeymon/csrc/play_tracker/PlayTrackerSnapshot.h"

#if defined(HSTREAM_USE_HIP)
#include "hstream/src/libs/gpu/Runtime.h"
#else
#include <cuda_runtime.h>
#endif
#include <gst/gst.h>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace {

class TestPlayTrackerPriv : public hm::playtracker::PlayTrackerPriv {
 public:
  using PlayTrackerPriv::PlayTrackerPriv;

  float fixedEdgeRotationAngleLeft() const {
    return fixed_edge_rotation_angle_left_;
  }

  const std::string& effectiveConfigContents() const {
    return play_tracker_effective_config_contents_;
  }

  bool plansCamera() const {
    return init_params_.look_ahead_camera;
  }

  size_t retainedRuntimeTuningCount() const {
    return runtime_tuning_history_.size();
  }

  size_t retainedRuntimeProvenanceCount() const {
    return runtime_tuning_provenance_history_.size();
  }

  bool enqueueFailingFinalSample() {
    hm::playtracker::TelemetrySample sample;
    sample.width = 3840;
    sample.height = 1080;
    auto geometry = std::make_shared<hm::playtracker::TelemetryGeometry>();
    geometry->width = sample.width;
    geometry->height = sample.height;
    geometry->encode_mask = []() -> std::string { throw std::runtime_error("injected final queued writer failure"); };
    return telemetry_csv_.TryEnqueue(std::move(sample), geometry);
  }
};

std::string read_file(const fs::path& path) {
  std::ifstream input(path, std::ios::binary);
  std::ostringstream contents;
  contents << input.rdbuf();
  return contents.str();
}

const cv::Mat& default_test_mask() {
  static const cv::Mat mask(1080, 3840, CV_8UC1, cv::Scalar(255));
  return mask;
}

bool generate_export_sample(
    TestPlayTrackerPriv& priv,
    uint64_t frame_number,
    const cv::Mat& mask = default_test_mask(),
    int canvas_width = 3840,
    bool with_player = true) {
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* frame_meta = batch ? nvds_acquire_frame_meta_from_pool(batch) : nullptr;
  NvDsObjectMeta* object_meta = batch ? nvds_acquire_obj_meta_from_pool(batch) : nullptr;
  if (!batch || !frame_meta || !object_meta) {
    if (batch) {
      nvds_destroy_batch_meta(batch);
    }
    return false;
  }
  frame_meta->source_id = 0;
  frame_meta->frame_num = frame_number;
  frame_meta->buf_pts = (frame_number - 1) * 100000000;
  frame_meta->source_frame_width = canvas_width;
  frame_meta->source_frame_height = 1080;
  frame_meta->pipeline_width = 3840;
  frame_meta->pipeline_height = 1080;
  object_meta->class_id = 0;
  object_meta->object_id = 1;
  object_meta->unique_component_id = 1;
  object_meta->confidence = 0.8f;
  object_meta->tracker_confidence = 0.9f;
  object_meta->detector_bbox_info.org_bbox_coords = NvBbox_Coords{118.0f, 98.0f, 404.0f, 264.0f};
  object_meta->tracker_bbox_info.org_bbox_coords = NvBbox_Coords{120.0f, 100.0f, 400.0f, 260.0f};
  if (with_player)
    nvds_add_obj_meta_to_frame(frame_meta, object_meta, nullptr);
  nvds_add_frame_meta_to_batch(batch, frame_meta);
#ifdef HAS_NVDS_CUSTOMUSERMETA
  if (!mask.empty()) {
    hm::fieldmask::FieldMaskPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
        frame_meta, cv::Point2f(canvas_width / 2, 540), cv::Rect2i(0, 0, canvas_width, 1080), mask, "test-mask");
  }
#endif
  if (!hm::detection_snapshot::add_meta(batch, 1)) {
    nvds_destroy_batch_meta(batch);
    return false;
  }

  NvBufSurfaceParams surface_params{};
  surface_params.width = 1920;
  surface_params.height = 540;
  NvBufSurface surface{};
  surface.memType = NVBUF_MEM_CUDA_DEVICE;
  surface.batchSize = 1;
  surface.numFilled = 1;
  surface.surfaceList = &surface_params;
  const absl::Status status = priv.GenerateOutput(batch, &surface, nullptr);
  nvds_destroy_batch_meta(batch);
  if (!status.ok())
    std::cerr << status << "\n";
  return status.ok();
}

#ifdef HSTREAM_USE_HIP
bool rejects_invalid_camera_batches(TestPlayTrackerPriv& priv) {
  auto* batch = nvds_create_batch_meta(2);
  auto release = absl::MakeCleanup([&] { nvds_destroy_batch_meta(batch); });
  NvBufSurfaceCreateParams params{};
  params.width = params.height = 64;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* storage = nullptr;
  if (NvBufSurfaceCreate(&storage, 2, &params) != 0)
    return false;
  auto destroy = absl::MakeCleanup([&] { NvBufSurfaceDestroy(storage); });
  NvBufSurface surface = *storage;
  surface.numFilled = 2;
  for (unsigned i = 0; i != 2; ++i) {
    auto* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->source_frame_width = frame->source_frame_height = 64;
    frame->batch_id = i;
    nvds_add_frame_meta_to_batch(batch, frame);
  }
  const auto bad = [&](NvDsBatchMeta* b, NvBufSurface* s) {
    return absl::IsInvalidArgument(priv.GenerateOutput(b, s, nullptr));
  };
  if (!bad(nullptr, &surface) || !bad(batch, nullptr))
    return false;
  ++surface.gpuId;
  if (!bad(batch, &surface))
    return false;
  --surface.gpuId;
  auto* second = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->next->data);
  second->batch_id = 0;
  if (!bad(batch, &surface))
    return false;
  second->batch_id = 2;
  if (!bad(batch, &surface))
    return false;
  second->batch_id = 1;
  surface.numFilled = 1;
  if (!bad(batch, &surface))
    return false;
  surface.numFilled = 2;
  --batch->num_frames_in_batch;
  const bool wrong_count = bad(batch, &surface);
  ++batch->num_frames_in_batch;
  if (!wrong_count || !priv.SetProperty(hm::Property("show", "1")))
    return false;
  // The second slot fails. The policy must leave the valid first frame untouched.
  auto& entry = surface.surfaceList[1];
  const auto saved = entry;
  auto restore = absl::MakeCleanup([&] { entry = saved; });
  entry.colorFormat = NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709;
  if (!bad(batch, &surface))
    return false;
  entry = saved;
  entry.planeParams.psize[0] = entry.pitch * (entry.height - 1);
  if (!bad(batch, &surface))
    return false;
  entry = saved;
  entry.dataPtr = static_cast<char*>(entry.dataPtr) + 1;
  if (!bad(batch, &surface))
    return false;
  entry = saved;
  std::vector<uint32_t> host(entry.dataSize / sizeof(uint32_t));
  entry.dataPtr = host.data();
  if (!bad(batch, &surface))
    return false;
  entry = saved;
  entry.dataSize = G_MAXUINT;
  const bool rejects_extent = bad(batch, &surface);
  const auto* first = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
  return rejects_extent && !first->frame_user_meta_list && !first->display_meta_list &&
      priv.SetProperty(hm::Property("show", "0"));
}
#endif

fs::path write_minimal_config(const fs::path& dir) {
  fs::create_directories(dir);
  fs::path cfg = dir / "play_tracker_config.yaml";

  std::ofstream out(cfg);
  out << "play-tracker:\n";
  out << "  camera-name: GoPro\n";
  out << "  motion-reference-width: 3840\n";
  out << "  motion-reference-height: 1080\n";
  out << "  motion-reference-fps: 30\n";
  out << "  no-wide-start: true\n";
  out << "  ignore-largest-bbox: true\n";
  out << "  fps-speed-scale: 1.0\n";
  out << "  min-considered-group-velocity: 3.0\n";
  out << "  group-ratio-threshold: 0.5\n";
  out << "  breakaway-edge-bias: 0.7\n";
  out << "  group-velocity-speed-ratio: 0.3\n";
  out << "  scale-speed-constraints: 3.0\n";
  out << "  nonstop-delay-count: 2\n";
  out << "  overshoot-scale-speed-ratio: 0.7\n";
  out << "  overshoot-stop-delay-count: 6\n";
  out << "  max-speed-ratio-x: 1.0\n";
  out << "  max-speed-ratio-y: 1.0\n";
  out << "  max-accel-ratio-x: 1.0\n";
  out << "  max-accel-ratio-y: 1.0\n";
  out << "  follower-box-min-height-ratio: 0.2\n";
  out << "  zoom-in-aggressiveness: 25\n";
  out << "  live-boxes:\n";
  out << "    - name: current_roi\n";
  out << "      time-to-dest-speed-limit-frames: 20\n";
  out << "      time-to-dest-stop-speed-threshold: 0.25\n";
  out << "      resizing-stop-on-dir-change-delay: 4\n";
  out << "      resizing-cancel-stop-on-opposite-dir: true\n";
  out << "      resizing-stop-cancel-hysteresis-frames: 10\n";
  out << "      resizing-stop-delay-cooldown-frames: 2\n";
  out << "      resizing-time-to-dest-speed-limit-frames: 10\n";
  out << "      resizing-time-to-dest-stop-speed-threshold: 0.25\n";
  out << "    - name: current_roi_aspect\n";
  out << "      stop-translation-on-dir-change-delay: 10\n";
  out << "      cancel-stop-on-opposite-dir: true\n";
  out << "      cancel-stop-hysteresis-frames: 2\n";
  out << "      stop-delay-cooldown-frames: 2\n";
  out << "      post-nonstop-stop-delay-count: 6\n";
  out << "      time-to-dest-speed-limit-frames: 20\n";
  out << "      time-to-dest-stop-speed-threshold: 0.25\n";
  out << "      resizing-stop-on-dir-change-delay: 4\n";
  out << "      resizing-cancel-stop-on-opposite-dir: true\n";
  out << "      resizing-stop-cancel-hysteresis-frames: 10\n";
  out << "      resizing-stop-delay-cooldown-frames: 2\n";
  out << "      resizing-time-to-dest-speed-limit-frames: 10\n";
  out << "      resizing-time-to-dest-stop-speed-threshold: 0.25\n";
  out << "      sticky-size-ratio-to-frame-width: 10.0\n";
  out << "      sticky-translation-gaussian-mult: 5.0\n";
  out << "      unsticky-translation-size-ratio: 0.75\n";
  out << "      scale-dest-width: 1.45\n";
  out << "      scale-dest-height: 1.45\n";
  return cfg;
}

fs::path write_runtime_config(const fs::path& dir) {
  fs::path cfg = dir / "runtime_tuning.yaml";
  std::ofstream out(cfg);
  out << "play-tracker:\n";
  out << "  hstream-apply-to-fast-box: false\n";
  out << "  hstream-apply-to-follower-box: true\n";
  out << "  overshoot-stop-delay-count: 9\n";
  out << "  overshoot-scale-speed-ratio: 0.45\n";
  out << "  hstream-runtime-tuning:\n";
  out << "    stop-translation-on-dir-change-delay: 7\n";
  out << "    cancel-stop-on-opposite-dir: true\n";
  out << "    cancel-stop-hysteresis-frames: 3\n";
  out << "    stop-delay-cooldown-frames: 4\n";
  out << "    post-nonstop-stop-delay-count: 5\n";
  out << "    time-to-dest-speed-limit-frames: 22\n";
  out << "    overshoot-stop-delay-count: 9\n";
  out << "    overshoot-scale-speed-ratio: 0.45\n";
  out << "    max-speed-x: 31.0\n";
  out << "    max-speed-y: 17.0\n";
  out << "    max-accel-x: 2.0\n";
  out << "    max-accel-y: 1.5\n";
  out << "    zoom-in-aggressiveness: 75\n";
  out << "  live-boxes:\n";
  out << "    - name: current_roi\n";
  out << "    - name: current_roi_aspect\n";
  out << "      stop-translation-on-dir-change-delay: 7\n";
  out << "      cancel-stop-on-opposite-dir: true\n";
  out << "      cancel-stop-hysteresis-frames: 3\n";
  out << "      stop-delay-cooldown-frames: 4\n";
  out << "      post-nonstop-stop-delay-count: 5\n";
  out << "      time-to-dest-speed-limit-frames: 22\n";
  out << "      max-speed-x: 31.0\n";
  out << "      max-speed-y: 17.0\n";
  out << "      max-accel-x: 2.0\n";
  out << "      max-accel-y: 1.5\n";
  return cfg;
}

fs::path write_sparse_runtime_config(
    const fs::path& dir,
    const std::string& name,
    const std::string& key,
    float value) {
  fs::path cfg = dir / name;
  std::ofstream out(cfg);
  out << "play-tracker:\n";
  out << "  hstream-apply-to-fast-box: false\n";
  out << "  hstream-apply-to-follower-box: true\n";
  out << "  hstream-runtime-tuning:\n";
  out << "    " << key << ": " << value << "\n";
  out << "  live-boxes:\n";
  out << "    - name: current_roi\n";
  out << "    - name: current_roi_aspect\n";
  return cfg;
}

fs::path write_both_boxes_runtime_config(const fs::path& dir, const std::string& name, float max_speed_x) {
  fs::path cfg = dir / name;
  std::ofstream out(cfg);
  out << "play-tracker:\n";
  out << "  hstream-apply-to-fast-box: true\n";
  out << "  hstream-apply-to-follower-box: true\n";
  out << "  hstream-runtime-tuning:\n";
  out << "    max-speed-x: " << max_speed_x << "\n";
  out << "  live-boxes:\n";
  out << "    - name: current_roi\n";
  out << "    - name: current_roi_aspect\n";
  return cfg;
}

fs::path write_geometry_runtime_config(
    const fs::path& dir,
    const std::string& name,
    float angle,
    float dynamic_acceleration_scaling) {
  fs::path cfg = dir / name;
  std::ofstream out(cfg);
  out << "play-tracker:\n";
  out << "  hstream-apply-to-fast-box: false\n";
  out << "  hstream-apply-to-follower-box: true\n";
  out << "  hstream-runtime-tuning:\n";
  out << "    arena-angle-from-vertical: " << angle << "\n";
  out << "    dynamic-acceleration-scaling: " << dynamic_acceleration_scaling << "\n";
  out << "  live-boxes:\n";
  out << "    - name: current_roi\n";
  out << "    - name: current_roi_aspect\n";
  return cfg;
}

bool verify_camera_seek_handoff(hm::DSCustom_CreateParams params) {
  const auto release = [](GstElement* element) { gst_object_unref(element); };
  std::unique_ptr<GstElement, decltype(release)> old_element(gst_element_factory_make("identity", nullptr), release);
  std::unique_ptr<GstElement, decltype(release)> new_element(gst_element_factory_make("identity", nullptr), release);
  if (!old_element || !new_element)
    return false;
  params.m_element = GST_BASE_TRANSFORM(old_element.get());
  std::string checkpoint;
  {
    TestPlayTrackerPriv original(0, 1);
    if (!original.PreCapsInit(&params).ok() || !original.PostCapsInit(&params).ok() ||
        !generate_export_sample(original, 1))
      return false;
    auto& tracker = original.contextForTesting()->play_trackers.at(0);
    auto moved = tracker.play_tracker->snapshot();
    moved.living_boxes.back().bbox = hm::BBox(900, 200, 1700, 650);
    moved.living_boxes.back().translation.current_speed_x = 3;
    moved.living_boxes.back().config.max_speed_x = 31;
    tracker.play_tracker = hm::play_tracker::PlayTracker::from_snapshot(moved);
    g_object_set_data(G_OBJECT(old_element.get()), hm::tracking::kCaptureCameraSeekState, GINT_TO_POINTER(1));
    original.Shutdown();
    const auto* handoff = static_cast<const hm::tracking::CameraSeekState*>(
        g_object_get_data(G_OBJECT(old_element.get()), hm::tracking::kCameraSeekState));
    if (!handoff || !handoff->status.ok() || handoff->checkpoint.empty() || !handoff->has_received_tracks)
      return false;
    checkpoint = handoff->checkpoint;
    // State remains valid after Shutdown and after destroying the old private
    // implementation. Copy the same owned value to a separate new element.
    g_object_set_data_full(
        G_OBJECT(new_element.get()),
        hm::tracking::kCameraSeekState,
        new hm::tracking::CameraSeekState(*handoff),
        [](gpointer value) { delete static_cast<hm::tracking::CameraSeekState*>(value); });
  }
  auto reference = hm::play_tracker::PlayTracker::from_snapshot(hm::play_tracker::deserialize_snapshot(checkpoint));
  params.m_element = GST_BASE_TRANSFORM(new_element.get());
  {
    // Caps-specific private implementations can be replaced before receiving
    // a camera frame. The element must still own the unconsumed handoff.
    TestPlayTrackerPriv initial_caps(0, 1);
    if (!initial_caps.PreCapsInit(&params).ok() || !initial_caps.PostCapsInit(&params).ok())
      return false;
  }
  {
    TestPlayTrackerPriv replacement(0, 1);
    if (!replacement.PreCapsInit(&params).ok() || !replacement.PostCapsInit(&params).ok() ||
        !replacement.PostCapsInit(&params).ok())
      return false;
    auto* context = replacement.contextForTesting();
    if (!context->play_trackers.empty() || context->pending_seek_checkpoint != checkpoint ||
        !g_object_get_data(G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState))
      return false;
    // A config reload also replaces the context before the first camera frame.
    if (!replacement.SetProperty(hm::Property("config-file", params.config_file)))
      return false;
    context = replacement.contextForTesting();
    if (context->pending_seek_checkpoint != checkpoint)
      return false;
    const auto matches_reference = [&](uint64_t frame) {
      std::vector<size_t> ids;
      std::vector<hm::BBox> boxes;
      reference->forward(ids, boxes);
      return generate_export_sample(replacement, frame, default_test_mask(), 3840, false) &&
          context->pending_seek_checkpoint.empty() &&
          hm::play_tracker::serialize_snapshot(context->play_trackers.at(0).play_tracker->snapshot()) ==
          hm::play_tracker::serialize_snapshot(reference->snapshot());
    };
    if (!matches_reference(1) || !matches_reference(2))
      return false;

    // A non-playlist source first prerolls, then performs its flushing initial
    // seek. That preroll must not consume the handoff for the target segment.
    GstEvent* flush = gst_event_new_flush_stop(TRUE);
    const bool handled = replacement.HandleEvent(flush);
    gst_event_unref(flush);
    if (!handled || !context->play_trackers.empty() || context->pending_seek_checkpoint != checkpoint)
      return false;
    reference = hm::play_tracker::PlayTracker::from_snapshot(hm::play_tracker::deserialize_snapshot(checkpoint));
    if (!matches_reference(10) || !matches_reference(11))
      return false;

    // The native first-output acknowledgement releases initialization state.
    // Later ordinary flushes must retain their existing cold/reset semantics.
    g_object_set_data(G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState, nullptr);
    flush = gst_event_new_flush_stop(TRUE);
    const bool released = replacement.HandleEvent(flush);
    gst_event_unref(flush);
    if (!released || !context->pending_seek_checkpoint.empty() ||
        !generate_export_sample(replacement, 20, default_test_mask(), 3840, false) ||
        context->play_trackers.at(0).has_received_tracks)
      return false;
  }
  // A valid serialized checkpoint with a different role must fail its first
  // frame. It cannot silently reset and publish a successful seek.
  auto incompatible = hm::play_tracker::deserialize_snapshot(checkpoint);
  incompatible.living_boxes.back().config.name = "different-role";
  incompatible.config.living_boxes.back().name = "different-role";
  auto handoff = std::make_unique<hm::tracking::CameraSeekState>();
  handoff->checkpoint = hm::play_tracker::serialize_snapshot(incompatible);
  handoff->has_received_tracks = true;
  g_object_set_data_full(
      G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState, handoff.release(), [](gpointer value) {
        delete static_cast<hm::tracking::CameraSeekState*>(value);
      });
  {
    TestPlayTrackerPriv rejected(0, 1);
    if (!rejected.PreCapsInit(&params).ok() || !rejected.PostCapsInit(&params).ok() ||
        generate_export_sample(rejected, 1, default_test_mask(), 3840, false) ||
        rejected.contextForTesting()->pending_seek_checkpoint.empty())
      return false;
  }
  g_object_set_data(G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState, nullptr);
  // With no initialized camera, shutdown still completes the handoff and the
  // next graph retains its ordinary wait-for-players behavior.
  {
    TestPlayTrackerPriv empty(0, 1);
    if (!empty.PreCapsInit(&params).ok() || !empty.PostCapsInit(&params).ok())
      return false;
#ifdef HSTREAM_USE_HIP
    if (!rejects_invalid_camera_batches(empty)) {
      std::cerr << "Camera policy accepted a malformed batch\n";
      return false;
    }
#endif
    g_object_set_data(G_OBJECT(new_element.get()), hm::tracking::kCaptureCameraSeekState, GINT_TO_POINTER(1));
    empty.Shutdown();
    const auto* captured = static_cast<const hm::tracking::CameraSeekState*>(
        g_object_get_data(G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState));
    if (!captured || !captured->status.ok() || !captured->checkpoint.empty() || captured->has_received_tracks)
      return false;
  }
  {
    TestPlayTrackerPriv empty_replacement(0, 1);
    if (!empty_replacement.PreCapsInit(&params).ok() || !empty_replacement.PostCapsInit(&params).ok() ||
        !generate_export_sample(empty_replacement, 1, default_test_mask(), 3840, false) ||
        empty_replacement.contextForTesting()->play_trackers.at(0).has_received_tracks)
      return false;
  }
  {
    TestPlayTrackerPriv before_caps(0, 1);
    if (!before_caps.PreCapsInit(&params).ok())
      return false;
    g_object_set_data(G_OBJECT(new_element.get()), hm::tracking::kCaptureCameraSeekState, GINT_TO_POINTER(1));
    before_caps.Shutdown();
    const auto* captured = static_cast<const hm::tracking::CameraSeekState*>(
        g_object_get_data(G_OBJECT(new_element.get()), hm::tracking::kCameraSeekState));
    if (!captured || !captured->status.ok() || !captured->checkpoint.empty())
      return false;
  }
  return true;
}

} // namespace

int main() {
  gst_init(nullptr, nullptr);

  const fs::path tmpdir = fs::temp_directory_path() / "vpplaytracker_priv_init_test";
  fs::remove_all(tmpdir);
  const fs::path cfg = write_minimal_config(tmpdir);
  const fs::path runtime_cfg = write_runtime_config(tmpdir);
  const std::string cfg_str = cfg.string();
  const std::string original_cfg_contents = read_file(cfg);
  const std::string original_runtime_contents = read_file(runtime_cfg);

  cudaStream_t stream = nullptr;
  const cudaError_t cuda_err = cudaStreamCreate(&stream);
  if (cuda_err != cudaSuccess || stream == nullptr) {
    std::cerr << "cudaStreamCreate failed: " << cudaGetErrorString(cuda_err) << std::endl;
    return 10;
  }

  TestPlayTrackerPriv priv(/*gpu_id=*/0, /*batch_size=*/1);
  const fs::path telemetry_dir = tmpdir / "telemetry";
  const fs::path run_config_path = tmpdir / "run-config.yaml";
  const std::string run_config =
      "schema: hstream-run-configuration-v1\nresolved:\n  pipeline:\n    detector: example\n"
      "  stitching:\n    projection: panini\ninput-layers:\n  baseline: {version: 1}\n";
  std::ofstream(run_config_path) << run_config;
  if (!priv.SetProperty(hm::Property("telemetry-run-config-file", run_config_path.string())))
    return 45;
  std::ofstream(run_config_path) << "replaced: true\n";
  if (!priv.SetProperty(hm::Property("telemetry-csv-dir", telemetry_dir.string()))) {
    std::cerr << "vpplaytracker rejected telemetry directory before caps initialization\n";
    return 19;
  }

  hm::DSCustom_CreateParams params{};
  params.config_file = const_cast<char*>(cfg_str.c_str());
  params.m_gpuId = 0;
  params.m_cudaStream = stream;
  params.m_inCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720,framerate=30/1");
  params.m_outCaps = gst_caps_from_string("video/x-raw,format=RGBA,width=1280,height=720,framerate=30/1");

  {
    TestPlayTrackerPriv required_map(/*gpu_id=*/0, /*batch_size=*/1);
    if (!required_map.SetProperty(hm::Property("rink-camera-enable", "1")) ||
        !required_map.SetProperty(hm::Property("rink-camera-game-directory", (tmpdir / "no-map").string())) ||
        !required_map.PreCapsInit(&params).ok())
      return 90;
    const auto missing_map = required_map.PostCapsInit(&params);
    if (missing_map.ok() || missing_map.message().find("Rink-aware framing cannot start") == std::string::npos) {
      std::cerr << "Missing rink map must fail caps initialization, never fall back to native framing\n";
      return 91;
    }
  }

  {
    // The map's check asks for the game's admission without waiting, and a holder that is gone a moment later
    // must not end the launch: the play tracker asks again for two seconds. The admission is held here on a
    // file description of the test's own, which meets the check as the pipeline's look at the operation record
    // does from another copy of the library. The game has its private state and no map, so a check that gets
    // past the admission ends with the map's own sentence.
    const fs::path busy_game = tmpdir / "busy-game";
    fs::create_directories(busy_game / "_hockeymon");
    const std::string lock = (busy_game / "_hockeymon" / ".game-operation.lock").string();
    const auto hold = [&lock] {
      const int file = ::open(lock.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
      if (file >= 0 && ::flock(file, LOCK_SH | LOCK_NB) == 0)
        return file;
      if (file >= 0)
        ::close(file);
      return -1;
    };
    const auto framed = [&](TestPlayTrackerPriv& tracker) {
      return tracker.SetProperty(hm::Property("rink-camera-enable", "1")) &&
          tracker.SetProperty(hm::Property("rink-camera-game-directory", busy_game.string())) &&
          tracker.PreCapsInit(&params).ok();
    };
    const std::string advice = ". Review and save the rink map, or turn off rink-aware framing.";
    const std::string busy = "Rink-aware framing cannot start: Game admission is busy" + advice;
    const std::string no_map =
        "Rink-aware framing cannot start: Save a reviewed rink map before using rink-aware framing or the mini-map" +
        advice;
    {
      // Held throughout: the launch ends with the admission's sentence, and not before the two seconds are over.
      const int held = hold();
      TestPlayTrackerPriv refused(/*gpu_id=*/0, /*batch_size=*/1);
      if (held < 0 || !framed(refused))
        return 103;
      const auto started = std::chrono::steady_clock::now();
      const auto status = refused.PostCapsInit(&params);
      const auto waited = std::chrono::steady_clock::now() - started;
      ::close(held);
      if (status.ok() || status.message() != busy || waited < std::chrono::seconds(2)) {
        std::cerr << "A game admission that stays held must end the launch with its sentence after two seconds: "
                  << status << " after " << std::chrono::duration_cast<std::chrono::milliseconds>(waited).count()
                  << " ms\n";
        return 104;
      }
    }
    {
      // Let go a third of a second into the check: the check goes on to the map.
      const int held = hold();
      TestPlayTrackerPriv admitted(/*gpu_id=*/0, /*batch_size=*/1);
      if (held < 0 || !framed(admitted))
        return 105;
      std::thread release([held] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        ::close(held);
      });
      const auto status = admitted.PostCapsInit(&params);
      release.join();
      if (status.ok() || status.message() != no_map) {
        std::cerr << "A game admission that is let go within two seconds must not end the launch: " << status << '\n';
        return 106;
      }
    }
  }

  {
    // The planned camera is a choice for the next run: a boolean before the tracker exists.
    TestPlayTrackerPriv planned(/*gpu_id=*/0, /*batch_size=*/1);
    if (planned.plansCamera() || planned.SetProperty(hm::Property("look-ahead-camera", "2")) ||
        planned.SetProperty(hm::Property("look-ahead-camera", "")) || planned.plansCamera() ||
        !planned.SetProperty(hm::Property("look-ahead-camera", "true")) || !planned.plansCamera() ||
        !planned.SetProperty(hm::Property("look-ahead-camera", "0")) || planned.plansCamera() ||
        !planned.SetProperty(hm::Property("look-ahead-camera", "1")) || !planned.plansCamera() ||
        !planned.SetProperty(hm::Property("look-ahead-camera", "false")) || planned.plansCamera()) {
      std::cerr << "look-ahead-camera must take 0, 1, true and false, and nothing else\n";
      return 94;
    }
  }

  absl::Status status = priv.PreCapsInit(&params);
  if (!status.ok()) {
    std::cerr << "PreCapsInit failed: " << status << std::endl;
    return 1;
  }
  if (!priv.SetProperty(hm::Property("config-file", cfg.string()))) {
    std::cerr << "vpplaytracker rejected base config snapshot before caps initialization\n";
    return 24;
  }
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", runtime_cfg.string()))) {
    std::cerr << "vpplaytracker rejected runtime tuning before caps initialization\n";
    return 18;
  }

  std::string rewritten_cfg_contents = original_cfg_contents;
  const size_t zoom_position = rewritten_cfg_contents.find("zoom-in-aggressiveness: 25");
  if (zoom_position == std::string::npos) {
    std::cerr << "could not prepare base config replacement regression\n";
    return 25;
  }
  rewritten_cfg_contents.replace(
      zoom_position, std::string("zoom-in-aggressiveness: 25").size(), "zoom-in-aggressiveness: 5");
  std::ofstream(cfg, std::ios::trunc) << rewritten_cfg_contents;
  std::string rewritten_runtime_contents = original_runtime_contents;
  const size_t runtime_speed_position = rewritten_runtime_contents.find("max-speed-x: 31.0");
  if (runtime_speed_position == std::string::npos) {
    std::cerr << "could not prepare runtime config replacement regression\n";
    return 26;
  }
  rewritten_runtime_contents.replace(
      runtime_speed_position, std::string("max-speed-x: 31.0").size(), "max-speed-x: 99.0");
  std::ofstream(runtime_cfg, std::ios::trunc) << rewritten_runtime_contents;

  status = priv.PostCapsInit(&params);
  if (!status.ok()) {
    std::cerr << "PostCapsInit failed: " << status << std::endl;
    return 2;
  }
  const YAML::Node effective_snapshot = YAML::Load(priv.effectiveConfigContents());
  if (effective_snapshot["play-tracker"]["zoom-in-aggressiveness"].as<int>() != 25) {
    std::cerr << "base config pathname replacement changed the applied immutable snapshot\n";
    return 27;
  }
  std::ofstream(cfg, std::ios::trunc) << original_cfg_contents;
  std::ofstream(runtime_cfg, std::ios::trunc) << original_runtime_contents;

  DsPlayTrackerCtx* context = priv.contextForTesting();
  if (!context) {
    std::cerr << "vpplaytracker context missing after initialization\n";
    return 3;
  }
  if (priv.SetProperty(hm::Property("look-ahead-camera", "1")) || priv.plansCamera() ||
      context->initParams.look_ahead_camera) {
    std::cerr << "A running play tracker took the planned camera, which is made before its first frame\n";
    return 95;
  }

  NvDsBatchMeta* initial_batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* initial_frame_meta = initial_batch ? nvds_acquire_frame_meta_from_pool(initial_batch) : nullptr;
  if (!initial_batch || !initial_frame_meta) {
    std::cerr << "could not allocate initial-frame metadata\n";
    if (initial_batch) {
      nvds_destroy_batch_meta(initial_batch);
    }
    return 14;
  }
  initial_frame_meta->source_id = 0;
  initial_frame_meta->source_frame_width = 3840;
  initial_frame_meta->source_frame_height = 1080;
  initial_frame_meta->pipeline_width = 3840;
  initial_frame_meta->pipeline_height = 1080;
  nvds_add_frame_meta_to_batch(initial_batch, initial_frame_meta);
  hm::fieldmask::FieldMaskPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
      initial_frame_meta,
      cv::Point2f(1920, 540),
      cv::Rect2i(0, 0, 3840, 1080),
      cv::Mat(1080, 3840, CV_8UC1, cv::Scalar(255)),
      "test-mask");
  NvBufSurfaceParams initial_surface{};
  initial_surface.width = 3840;
  initial_surface.height = 1080;
  GstDsPlayTrackerFrame initial_frame;
  initial_frame.frame_meta = initial_frame_meta;
  initial_frame.input_surf_params = &initial_surface;
  const bool initial_processed = DsPlayTrackerProcessFrame(context, initial_frame, stream);
  const auto initial_tracker = context->play_trackers.find(0);
  const bool initial_frame_preserved = initial_processed && initial_batch->num_frames_in_batch == 1 &&
      initial_batch->frame_meta_list && initial_batch->frame_meta_list->data == initial_frame_meta;
  const bool waiting_without_synthetic_crop = initial_frame.play_tracker_results.tracking_boxes.empty() &&
      initial_frame_meta->obj_meta_list == nullptr && initial_tracker != context->play_trackers.end() &&
      !initial_tracker->second.has_received_tracks;
  nvds_destroy_batch_meta(initial_batch);
  if (!initial_frame_preserved || !waiting_without_synthetic_crop) {
    std::cerr << "pre-detection frame was dropped or given a synthetic full-frame Program crop\n";
    return 15;
  }

  YAML::Node base_yaml = YAML::LoadFile(cfg.string());
  context->play_trackers[0].play_tracker_config =
      gst_hm_playtracker::create_play_tracker_config(hm::BBox(0, 0, 1280, 720), base_yaml["play-tracker"]);
  context->play_trackers[0].base_play_tracker_config = context->play_trackers[0].play_tracker_config;
  context->play_trackers[0].play_tracker = std::make_unique<hm::play_tracker::PlayTracker>(
      hm::BBox(0, 0, 1280, 720), context->play_trackers[0].play_tracker_config);
  context->play_trackers[0].has_received_tracks = true;
  auto* tracker_before = context->play_trackers[0].play_tracker.get();
  const float fast_dynamic_scaling_before =
      context->play_trackers[0].play_tracker_config.living_boxes[0].dynamic_acceleration_scaling;
  if (!priv.SetProperty(hm::Property("fixed-edge-rotation-angle", "31.0")) ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].dynamic_acceleration_scaling !=
          fast_dynamic_scaling_before ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].arena_angle_from_vertical != 31.0f ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].arena_angle_from_vertical != 31.0f) {
    std::cerr << "fixed-edge rotation changed fast-box dynamic acceleration scaling\n";
    return 11;
  }
  if (!priv.SetProperty(hm::Property("dynamic-acceleration-scaling", "2.5")) ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].dynamic_acceleration_scaling !=
          fast_dynamic_scaling_before ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].dynamic_acceleration_scaling != 2.5f) {
    std::cerr << "dynamic acceleration scaling did not remain follower-specific\n";
    return 12;
  }
  tracker_before->set_bboxes({hm::BBox(120, 100, 520, 360), hm::BBox(80, 60, 720, 420)});
  const hm::BBox follower_before = tracker_before->get_live_box(1)->bounding_box();
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", runtime_cfg.string()))) {
    std::cerr << "vpplaytracker rejected valid runtime tuning config\n";
    return 4;
  }
  const hm::BBox follower_after = tracker_before->get_live_box(1)->bounding_box();
  if (priv.contextForTesting() != context || context->play_trackers[0].play_tracker.get() != tracker_before ||
      !context->play_trackers[0].has_received_tracks || follower_after.left != follower_before.left ||
      follower_after.top != follower_before.top || follower_after.right != follower_before.right ||
      follower_after.bottom != follower_before.bottom) {
    std::cerr << "runtime tuning replaced or reset active tracker state\n";
    return 5;
  }
  if (priv.SetProperty(hm::Property("runtime-tuning-config-file", (tmpdir / "missing.yaml").string()))) {
    std::cerr << "vpplaytracker accepted invalid runtime tuning config\n";
    return 6;
  }
  const auto& base_follower = context->play_trackers[0].base_play_tracker_config.living_boxes[1];
  const fs::path sparse_x = write_sparse_runtime_config(tmpdir, "runtime_x.yaml", "max-speed-x", 41.0f);
  const fs::path sparse_y = write_sparse_runtime_config(tmpdir, "runtime_y.yaml", "max-speed-y", 23.0f);
  const fs::path reset_x = write_sparse_runtime_config(tmpdir, "runtime_reset_x.yaml", "max-speed-x", 0.0f);
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", sparse_x.string())) ||
      !priv.SetProperty(hm::Property("runtime-tuning-config-file", sparse_y.string()))) {
    std::cerr << "vpplaytracker rejected sequential sparse runtime tuning\n";
    return 7;
  }
  const auto& sequential = context->play_trackers[0].play_tracker_config.living_boxes[1];
  if (sequential.max_speed_x != 41.0f || sequential.max_speed_y != 23.0f) {
    std::cerr << "sequential sparse runtime tuning discarded an earlier override\n";
    return 8;
  }
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", reset_x.string())) ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].max_speed_x != base_follower.max_speed_x ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].max_speed_y != 23.0f) {
    std::cerr << "runtime zero reset did not restore only the requested configured value\n";
    return 9;
  }
  const fs::path both_boxes_tuning = write_both_boxes_runtime_config(tmpdir, "runtime_both.yaml", 55.0f);
  const fs::path both_boxes_reset = write_both_boxes_runtime_config(tmpdir, "runtime_both_reset.yaml", 0.0f);
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", both_boxes_tuning.string())) ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].max_speed_x != 55.0f ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].max_speed_x != 55.0f ||
      !priv.SetProperty(hm::Property("runtime-tuning-config-file", both_boxes_reset.string())) ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].max_speed_x !=
          context->play_trackers[0].base_play_tracker_config.living_boxes[0].max_speed_x ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].max_speed_x !=
          context->play_trackers[0].base_play_tracker_config.living_boxes[1].max_speed_x) {
    std::cerr << "both-box runtime reset did not restore fast and follower configured values\n";
    return 13;
  }

  if (!generate_export_sample(priv, 1) || !priv.SetProperty(hm::Property("fixed-edge-rotation-angle-left", "32.0")) ||
      priv.fixedEdgeRotationAngleLeft() != 32.0f ||
      context->play_trackers[0].play_tracker_config.living_boxes[0].arena_angle_from_vertical != 31.5f ||
      context->play_trackers[0].play_tracker_config.living_boxes[1].arena_angle_from_vertical != 31.5f ||
      !generate_export_sample(priv, 2)) {
    std::cerr << "geometry state/event update did not precede the next exported sample\n";
    return 20;
  }

  // Playback seeks retain camera state but retire native object IDs. A
  // compatible recorded state may then seed the camera without undoing tuning.
  const auto before_seek = context->play_trackers.at(0).play_tracker->snapshot();
  GstEvent* preserve = gst_event_new_flush_stop(TRUE);
  gst_structure_set(
      gst_event_writable_structure(preserve), "hstream-preserve-playtracker", G_TYPE_BOOLEAN, TRUE, nullptr);
  const bool preserved = priv.HandleEvent(preserve);
  gst_event_unref(preserve);
  auto retained = context->play_trackers.at(0).play_tracker->snapshot();
  if (!preserved || retained.living_boxes.back().bbox.left != before_seek.living_boxes.back().bbox.left ||
      retained.living_boxes.back().bbox.right != before_seek.living_boxes.back().bbox.right ||
      !retained.detector.tracks.empty()) {
    std::cerr << "playback seek lost camera position or retained stale object IDs\n";
    return 25;
  }
  auto recorded = retained;
  recorded.living_boxes.back().bbox.left += 5;
  recorded.living_boxes.back().bbox.right += 5;
  recorded.living_boxes.back().config.max_speed_x += 10;
  const auto send_seed = [&](const hm::play_tracker::PlayTrackerSnapshot& state) {
    const std::string checkpoint = hm::play_tracker::serialize_snapshot(state);
    GstEvent* seed = gst_event_new_custom(
        GST_EVENT_CUSTOM_DOWNSTREAM,
        gst_structure_new("hstream-playtracker-seed", "checkpoint", G_TYPE_STRING, checkpoint.c_str(), nullptr));
    const bool result = priv.HandleEvent(seed);
    gst_event_unref(seed);
    return result;
  };
  if (!send_seed(recorded)) {
    std::cerr << "compatible recorded camera seed was rejected\n";
    return 26;
  }
  const auto seeded = context->play_trackers.at(0).play_tracker->snapshot();
  if (seeded.living_boxes.back().bbox.left != recorded.living_boxes.back().bbox.left ||
      seeded.living_boxes.back().config.max_speed_x != retained.living_boxes.back().config.max_speed_x) {
    std::cerr << "recorded camera seed lost position or overwrote current tuning\n";
    return 27;
  }
  recorded.living_boxes.back().config.name = "incompatible-camera";
  recorded.config.living_boxes.back().name = "incompatible-camera";
  if (send_seed(recorded) ||
      context->play_trackers.at(0).play_tracker->snapshot().living_boxes.back().bbox.left !=
          seeded.living_boxes.back().bbox.left) {
    std::cerr << "incompatible camera seed was accepted or partially applied\n";
    return 28;
  }

  GstEvent* flush_stop = gst_event_new_flush_stop(FALSE);
  const bool flush_handled = priv.HandleEvent(flush_stop);
  gst_event_unref(flush_stop);
  if (!flush_handled || priv.contextForTesting() != context || !context->play_trackers.empty()) {
    std::cerr << "flushing seek did not clear tracker history in place\n";
    return 16;
  }
  NvDsBatchMeta* post_seek_batch = nvds_create_batch_meta(1);
  NvDsFrameMeta* post_seek_frame_meta = nvds_acquire_frame_meta_from_pool(post_seek_batch);
  post_seek_frame_meta->source_id = 0;
  post_seek_frame_meta->source_frame_width = 3840;
  post_seek_frame_meta->source_frame_height = 1080;
  nvds_add_frame_meta_to_batch(post_seek_batch, post_seek_frame_meta);
  hm::fieldmask::FieldMaskPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
      post_seek_frame_meta,
      cv::Point2f(1920, 540),
      cv::Rect2i(0, 0, 3840, 1080),
      cv::Mat(1080, 3840, CV_8UC1, cv::Scalar(255)),
      "test-mask");
  NvBufSurfaceParams post_seek_surface{};
  post_seek_surface.width = 3840;
  post_seek_surface.height = 1080;
  GstDsPlayTrackerFrame post_seek_frame;
  post_seek_frame.frame_meta = post_seek_frame_meta;
  post_seek_frame.input_surf_params = &post_seek_surface;
  const bool post_seek_processed = DsPlayTrackerProcessFrame(context, post_seek_frame, stream);
  const auto post_seek_tracker = context->play_trackers.find(0);
  const bool zoom_tuning_restored = post_seek_tracker != context->play_trackers.end() &&
      std::abs(post_seek_tracker->second.play_tracker_config.living_boxes.back().size_ratio_thresh_shrink_dw - 0.032f) <
          0.0001f;
  nvds_destroy_batch_meta(post_seek_batch);
  if (!post_seek_processed || !zoom_tuning_restored) {
    std::cerr << "post-seek tracker did not restore accumulated live zoom tuning\n";
    return 17;
  }

  const float fast_dynamic_before_chronology =
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[0].dynamic_acceleration_scaling;
  const fs::path runtime_geometry = write_geometry_runtime_config(tmpdir, "runtime_geometry.yaml", 44.0f, 4.0f);
  if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", runtime_geometry.string())) ||
      !priv.SetProperty(hm::Property("fixed-edge-rotation-angle", "35.0")) ||
      !priv.SetProperty(hm::Property("dynamic-acceleration-scaling", "2.75")) ||
      !priv.SetProperty(hm::Property("config-file", cfg.string())) || !generate_export_sample(priv, 3)) {
    std::cerr << "could not verify runtime-geometry then property replay ordering\n";
    return 32;
  }
  context = priv.contextForTesting();
  if (!context || context->play_trackers.find(0) == context->play_trackers.end() ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[0].arena_angle_from_vertical != 35.0f ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[1].arena_angle_from_vertical != 35.0f ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[0].dynamic_acceleration_scaling !=
          fast_dynamic_before_chronology ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[1].dynamic_acceleration_scaling !=
          2.75f) {
    std::cerr << "later geometry property was lost during base-config reload\n";
    return 33;
  }

  write_geometry_runtime_config(tmpdir, runtime_geometry.filename().string(), 47.0f, 5.0f);
  if (!priv.SetProperty(hm::Property("fixed-edge-rotation-angle", "36.0")) ||
      !priv.SetProperty(hm::Property("dynamic-acceleration-scaling", "3.0")) ||
      !priv.SetProperty(hm::Property("runtime-tuning-config-file", runtime_geometry.string())) ||
      !priv.SetProperty(hm::Property("config-file", cfg.string())) || !generate_export_sample(priv, 4)) {
    std::cerr << "could not verify property then runtime-geometry replay ordering\n";
    return 34;
  }
  context = priv.contextForTesting();
  if (!context || context->play_trackers.find(0) == context->play_trackers.end() ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[0].arena_angle_from_vertical != 36.0f ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[1].arena_angle_from_vertical != 47.0f ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[0].dynamic_acceleration_scaling !=
          fast_dynamic_before_chronology ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[1].dynamic_acceleration_scaling != 5.0f) {
    std::cerr << "later runtime geometry was lost during base-config reload\n";
    return 35;
  }

  const fs::path repeated_tuning = tmpdir / "runtime_repeated_x.yaml";
  const size_t retained_tuning_count = priv.retainedRuntimeTuningCount();
  float latest_repeated_speed = 0.0f;
  for (size_t update = 0; update < 128; ++update) {
    latest_repeated_speed = 60.0f + static_cast<float>(update);
    write_sparse_runtime_config(tmpdir, repeated_tuning.filename().string(), "max-speed-x", latest_repeated_speed);
    if (!priv.SetProperty(hm::Property("runtime-tuning-config-file", repeated_tuning.string()))) {
      std::cerr << "vpplaytracker rejected repeated same-group runtime tuning\n";
      return 28;
    }
  }
  if (priv.retainedRuntimeTuningCount() != retained_tuning_count ||
      priv.retainedRuntimeProvenanceCount() != retained_tuning_count) {
    std::cerr << "same-group runtime tuning grew retained replay/provenance state\n";
    return 29;
  }
  if (!priv.SetProperty(hm::Property("config-file", cfg.string())) || !generate_export_sample(priv, 5)) {
    std::cerr << "could not reload the tracker to verify compacted runtime tuning replay\n";
    return 30;
  }
  context = priv.contextForTesting();
  if (!context || context->play_trackers.find(0) == context->play_trackers.end() ||
      context->play_trackers.find(0)->second.play_tracker_config.living_boxes[1].max_speed_x != latest_repeated_speed) {
    std::cerr << "base-config reload did not replay the latest compacted runtime tuning\n";
    return 31;
  }

  // Sparse breakaway detection updates that set different fields are separate
  // replay groups: a later one must not retire an earlier one from the history
  // a reload replays. Each of the five arrives with the overshoot delay, and an
  // update of the overshoot delay alone follows them all. A setting missing
  // from the group key would leave its update in that last one's group, and
  // the reload would lose it. A refused value changes nothing.
  const auto write_tuning = [&tmpdir](const std::string& name, const std::string& fields) {
    const fs::path path = tmpdir / name;
    std::ofstream out(path);
    out << "play-tracker:\n";
    out << "  hstream-apply-to-fast-box: false\n";
    out << "  hstream-apply-to-follower-box: true\n";
    out << "  hstream-runtime-tuning:\n" << fields;
    out << "  live-boxes:\n";
    out << "    - name: current_roi\n";
    out << "    - name: current_roi_aspect\n";
    return path;
  };
  const std::vector<fs::path> breakaway_updates = {
      write_tuning("runtime_share.yaml", "    group-ratio-threshold: 0.75\n    overshoot-stop-delay-count: 1\n"),
      write_tuning("runtime_nonstop.yaml", "    nonstop-delay-count: 9\n    overshoot-stop-delay-count: 2\n"),
      write_tuning(
          "runtime_skater_speed.yaml", "    min-considered-group-velocity: 4.5\n    overshoot-stop-delay-count: 3\n"),
      write_tuning("runtime_gain.yaml", "    group-velocity-speed-ratio: 0.5\n    overshoot-stop-delay-count: 4\n"),
      write_tuning("runtime_limit_scale.yaml", "    scale-speed-constraints: 2.5\n    overshoot-stop-delay-count: 5\n"),
      write_tuning("runtime_overshoot_delay.yaml", "    overshoot-stop-delay-count: 7\n"),
  };
  const fs::path refused_share =
      write_sparse_runtime_config(tmpdir, "runtime_refused_share.yaml", "group-ratio-threshold", 0.25f);
  const auto breakaway_detection_tuned = [&priv] {
    DsPlayTrackerCtx* tuned = priv.contextForTesting();
    if (!tuned || tuned->play_trackers.find(0) == tuned->play_trackers.end())
      return false;
    const auto& tracker = tuned->play_trackers.find(0)->second;
    const auto& detection = tracker.play_tracker->breakaway_detection();
    const auto& recorded = tracker.play_tracker_config.play_detector;
    const auto tuned_to = [](const hm::play_tracker::PlayDetectorConfig& value) {
      return value.min_considered_group_velocity == 4.5f && value.group_ratio_threshold == 0.75f &&
          value.group_velocity_speed_ratio == 0.5f && value.scale_speed_constraints == 2.5f &&
          value.nonstop_delay_count == 9;
    };
    return tuned_to(detection) && tuned_to(recorded) && recorded.overshoot_stop_delay_count == 7;
  };
  bool breakaway_updates_applied = true;
  for (const fs::path& update : breakaway_updates)
    breakaway_updates_applied &= priv.SetProperty(hm::Property("runtime-tuning-config-file", update.string()));
  if (!breakaway_updates_applied ||
      priv.SetProperty(hm::Property("runtime-tuning-config-file", refused_share.string())) ||
      !breakaway_detection_tuned()) {
    std::cerr << "live breakaway detection tuning was not applied to the running tracker\n";
    return 54;
  }
  if (!priv.SetProperty(hm::Property("config-file", cfg.string())) || !generate_export_sample(priv, 6) ||
      !breakaway_detection_tuned()) {
    std::cerr << "base-config reload lost a live breakaway detection setting\n";
    return 55;
  }

  GstEvent* eos = gst_event_new_eos();
  const bool eos_handled = priv.HandleEvent(eos);
  gst_event_unref(eos);
  if (!eos_handled) {
    std::cerr << "EOS did not mark telemetry outcome\n";
    return 22;
  }
  GstEvent* pipeline_eos = gst_event_new_custom(
      GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("hstream-playtracker-telemetry-eos"));
  const bool pipeline_eos_handled = priv.HandleEvent(pipeline_eos);
  gst_event_unref(pipeline_eos);
  if (!pipeline_eos_handled) {
    std::cerr << "Pipeline EOS did not mark telemetry outcome\n";
    return 23;
  }
  if (priv.SetProperty(hm::Property("finalize-telemetry", "1"))) {
    std::cerr << "telemetry finalized before the playtracker worker stopped\n";
    return 41;
  }
  // Exercise the same lifecycle hook GstVideoPrep calls while transitioning
  // the element out of PAUSED. The pipeline-wide state result is not known at
  // this point, so shutdown must leave the generation pending until the app
  // explicitly finalizes it after a successful transition to NULL.
  priv.Shutdown();
  priv.Shutdown();
  if (fs::exists(telemetry_dir / "tracking.csv") || fs::exists(telemetry_dir / "detections.csv") || [&] {
        hm::recording::Database db((telemetry_dir / (telemetry_dir.filename().string() + "_telemetry-1.db")).string());
        hm::recording::Statement q(db.get(), "SELECT completed FROM runs");
        return !q.Next() || q.Int(0) != 0;
      }()) {
    std::cerr << "element shutdown committed telemetry before pipeline-wide shutdown succeeded\n";
    return 37;
  }
  if (!priv.SetProperty(hm::Property("finalize-telemetry", "1"))) {
    std::cerr << "post-shutdown telemetry finalization was rejected\n";
    return 38;
  }
  {
    hm::recording::Database db((telemetry_dir / (telemetry_dir.filename().string() + "_telemetry-1.db")).string());
    hm::recording::Statement detection(
        db.get(),
        "SELECT sample_id,left,top,width,height,score,class_id FROM detections ORDER BY sample_id,ordinal LIMIT 1");
    if (!detection.Next() || detection.Int(0) == 0 || std::abs(detection.Real(1) - 236) > 0.001 ||
        std::abs(detection.Real(2) - 196) > 0.001 || std::abs(detection.Real(1) + detection.Real(3) - 1044) > 0.001 ||
        std::abs(detection.Real(2) + detection.Real(4) - 724) > 0.001 || std::abs(detection.Real(5) - 0.8) > 0.001 ||
        detection.Int(6) != 0) {
      std::cerr << "Database detection coordinates were not scaled to the source canvas\n";
      return 36;
    }
    hm::recording::Statement run(db.get(), "SELECT completed,outcome,source_config FROM runs");
    if (!run.Next() || run.Int(0) != 1 || run.Text(1) != "end-of-stream" || run.Text(2) != original_cfg_contents)
      return 21;
    hm::recording::Statement startup(
        db.get(), "SELECT artifact_contents FROM config_events WHERE sample_boundary=1 AND kind='runtime-tuning'");
    if (!startup.Next() || startup.Text(0) != original_runtime_contents)
      return 21;
    hm::recording::Statement full_config(
        db.get(), "SELECT sample_boundary,artifact_contents FROM config_events WHERE kind='run-configuration'");
    if (!full_config.Next() || full_config.Int(0) != 1 || full_config.Text(1) != run_config) {
      std::cerr << "full run configuration did not preserve the pre-launch snapshot\n";
      return 46;
    }
    hm::recording::Statement geometry(
        db.get(),
        "SELECT count(*) FROM config_events WHERE sample_boundary=11 AND kind='property' AND key='fixed-edge-rotation-angle-left' AND value='32.0'");
    if (!geometry.Next() || geometry.Int(0) != 1)
      return 21;
    hm::recording::Statement seek(
        db.get(), "SELECT sample_boundary FROM config_events WHERE kind='seek' AND key='flush-stop' ORDER BY event_id");
    if (!seek.Next() || seek.Int(0) != 13 || !seek.Next() || seek.Int(0) != 14 || seek.Next())
      return 21;
    hm::recording::Statement repeated(db.get(), "SELECT count(*) FROM config_events WHERE value=?");
    repeated.Bind(1, repeated_tuning.string());
    if (!repeated.Next() || repeated.Int(0) != 128)
      return 21;
  }

  // Model a sibling element failing its NULL transition after playtracker has
  // already stopped. The app reports that pipeline-wide failure before issuing
  // the explicit finalization action, so the late failure must keep this
  // generation unpublished.
  const fs::path late_failure_dir = tmpdir / "telemetry-late-stop-failure";
  TestPlayTrackerPriv late_failure_priv(/*gpu_id=*/0, /*batch_size=*/1);
  if (!late_failure_priv.SetProperty(hm::Property("telemetry-csv-dir", late_failure_dir.string())) ||
      !late_failure_priv.PreCapsInit(&params).ok() || !late_failure_priv.PostCapsInit(&params).ok() ||
      !generate_export_sample(late_failure_priv, 1)) {
    std::cerr << "could not initialize late stop-transition telemetry regression\n";
    return 39;
  }
  GstEvent* late_eos = gst_event_new_custom(
      GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("hstream-playtracker-telemetry-eos"));
  const bool late_eos_handled = late_failure_priv.HandleEvent(late_eos);
  gst_event_unref(late_eos);
  late_failure_priv.Shutdown();
  GstEvent* late_failure = gst_event_new_custom(
      GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("hstream-playtracker-telemetry-failed"));
  const bool late_failure_handled = late_failure_priv.HandleEvent(late_failure);
  gst_event_unref(late_failure);
  const bool late_failure_finalized = late_failure_priv.SetProperty(hm::Property("finalize-telemetry", "1"));
  hm::recording::Database late_db(
      (late_failure_dir / (late_failure_dir.filename().string() + "_telemetry-1.db")).string());
  hm::recording::Statement late_run(late_db.get(), "SELECT completed,outcome FROM runs");
  if (!late_eos_handled || !late_failure_handled || !late_failure_finalized || !late_run.Next() ||
      late_run.Int(0) != 0 || late_run.Text(1) != "failed" || fs::exists(late_failure_dir / "tracking.csv") ||
      fs::exists(late_failure_dir / "detections.csv")) {
    std::cerr << "late pipeline stop failure published a successful telemetry generation\n";
    return 40;
  }

  TestPlayTrackerPriv final_failure_priv(/*gpu_id=*/0, /*batch_size=*/1);
  if (!final_failure_priv.SetProperty(
          hm::Property("telemetry-db-dir", (tmpdir / "telemetry-final-failure").string())) ||
      !final_failure_priv.PreCapsInit(&params).ok() || !final_failure_priv.PostCapsInit(&params).ok() ||
      !generate_export_sample(final_failure_priv, 1) || !final_failure_priv.enqueueFailingFinalSample())
    return 47;
  // No subsequent frame can observe failed(); finalization must propagate it.
  final_failure_priv.Shutdown();
  if (final_failure_priv.SetProperty(hm::Property("finalize-telemetry", "1"))) {
    std::cerr << "Final writer failure was reported as successful pipeline shutdown\n";
    return 48;
  }

  // Each new geometry must be usable immediately, before the next periodic
  // checkpoint. Also cover mask removal and canvas changes without a mask.
  const fs::path geometry_dir = tmpdir / "telemetry-geometry-boundaries";
  TestPlayTrackerPriv geometry_priv(/*gpu_id=*/0, /*batch_size=*/1);
  const cv::Mat mask_a(1080, 3840, CV_8UC1, cv::Scalar(255));
  const cv::Mat mask_b = mask_a.clone();
  if (!geometry_priv.SetProperty(hm::Property("telemetry-db-dir", geometry_dir.string())) ||
      !geometry_priv.PreCapsInit(&params).ok() || !geometry_priv.PostCapsInit(&params).ok() ||
      !generate_export_sample(geometry_priv, 1, mask_a) || !generate_export_sample(geometry_priv, 2, mask_a) ||
      !generate_export_sample(geometry_priv, 3, mask_b) || !generate_export_sample(geometry_priv, 4, mask_b) ||
      !generate_export_sample(geometry_priv, 5, {}) || !generate_export_sample(geometry_priv, 6, {}, 4000)) {
    std::cerr << "could not record geometry boundary regression\n";
    return 42;
  }
  GstEvent* geometry_eos = gst_event_new_custom(
      GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("hstream-playtracker-telemetry-eos"));
  geometry_priv.HandleEvent(geometry_eos);
  gst_event_unref(geometry_eos);
  geometry_priv.Shutdown();
  if (!geometry_priv.SetProperty(hm::Property("finalize-telemetry", "1")))
    return 43;
  {
    hm::recording::Database db((geometry_dir / (geometry_dir.filename().string() + "_telemetry-1.db")).string());
    hm::recording::Statement checkpoints(db.get(), "SELECT sample_id FROM checkpoints ORDER BY sample_id");
    std::vector<int64_t> samples;
    while (checkpoints.Next())
      samples.push_back(checkpoints.Int(0));
    if (samples != std::vector<int64_t>({1, 3, 5, 6})) {
      std::cerr << "geometry changes did not capture exactly the required pre-step checkpoints\n";
      return 43;
    }
  }
  hm::playtracker_replay::PrepareOptions geometry_options;
  geometry_options.manifest_path = (geometry_dir / (geometry_dir.filename().string() + "_telemetry-1.db")).string();
  geometry_options.start_seconds = 0.2;
  geometry_options.duration_seconds = 0.05;
  const auto geometry_session = hm::playtracker_replay::ReplaySession::Prepare(geometry_options);
  if (!geometry_session.ok()) {
    std::cerr << "could not replay immediately after a mask revision: " << geometry_session.status() << '\n';
    return 44;
  }

  // The GObject survives replacement of the caps-specific implementation.
  // Empty initial preroll telemetry is retired, but recorded frames cannot be
  // discarded merely because caps changed.
  const auto managed_game = tmpdir / "managed-game";
  fs::create_directories(managed_game);
  const auto manifest = hm::publication::CreateRun(managed_game, tmpdir / "managed-work", "caps-replacement-test");
  hm::publication::BeginRun(manifest, true);
  setenv("HSTREAM_JOB_MANIFEST", manifest.c_str(), 1);
  GstElement* managed_element = gst_element_factory_make("identity", "managed-caps-owner");
  if (!managed_element)
    return 49;
  params.m_element = GST_BASE_TRANSFORM(managed_element);
  for (int generation = 0; generation < 3; ++generation) {
    TestPlayTrackerPriv caps_priv(/*gpu_id=*/0, /*batch_size=*/1);
    if (!caps_priv.SetProperty(hm::Property("telemetry-db-dir", manifest.parent_path().string())) ||
        !caps_priv.PreCapsInit(&params).ok())
      return 50;
    const auto initialized = caps_priv.PostCapsInit(&params);
    if (initialized.ok() != (generation < 2)) {
      std::cerr << "Caps replacement must retire only an empty prior telemetry generation: " << initialized << '\n';
      return 51;
    }
    if (generation == 1 && !generate_export_sample(caps_priv, 1))
      return 52;
  }
  const auto managed_run = YAML::LoadFile(manifest.string());
  if (managed_run["outputs"].size() != 2 || !managed_run["outputs"][0]["retired"].as<bool>(false) ||
      managed_run["outputs"][1]["retired"].as<bool>(false)) {
    std::cerr << "Caps replacement lost the previous recording's ownership\n";
    return 53;
  }
  // A play tracker that is told the run plans its camera says so in the managed run's manifest when it is
  // initialized, which is what gives the run's published names their `lookahead`. One that is not told says
  // nothing: the three above were not.
  if (managed_run["planned_camera"]) {
    std::cerr << "A play tracker that plans no camera marked the managed run as planned\n";
    return 96;
  }
  {
    TestPlayTrackerPriv planned_priv(/*gpu_id=*/0, /*batch_size=*/1);
    if (!planned_priv.SetProperty(hm::Property("look-ahead-camera", "1")) || !planned_priv.PreCapsInit(&params).ok())
      return 97;
    const auto initialized = planned_priv.PostCapsInit(&params);
    if (!initialized.ok() || !YAML::LoadFile(manifest.string())["planned_camera"].as<bool>(false)) {
      std::cerr << "A play tracker that plans its camera must mark the managed run as planned: " << initialized << '\n';
      return 98;
    }
  }
  {
    // The mark is the run's, made while it runs: a play tracker that plans does not start under a managed run that
    // has not begun, which publication would name as if its camera had followed.
    const auto idle_game = tmpdir / "idle-game";
    fs::create_directories(idle_game);
    const auto idle = hm::publication::CreateRun(idle_game, tmpdir / "idle-work", "planned-before-the-run");
    setenv("HSTREAM_JOB_MANIFEST", idle.c_str(), 1);
    TestPlayTrackerPriv early(/*gpu_id=*/0, /*batch_size=*/1);
    if (!early.SetProperty(hm::Property("look-ahead-camera", "1")) || !early.PreCapsInit(&params).ok())
      return 99;
    const auto refused = early.PostCapsInit(&params);
    if (refused.ok() || refused.message().find("running manifest") == std::string::npos ||
        YAML::LoadFile(idle.string())["planned_camera"]) {
      std::cerr << "A play tracker that plans must not start under a managed run that is not running: " << refused
                << '\n';
      return 100;
    }
  }
  unsetenv("HSTREAM_JOB_MANIFEST");
  {
    // A run with no manifest publishes nothing: its play tracker plans without one.
    TestPlayTrackerPriv direct(/*gpu_id=*/0, /*batch_size=*/1);
    if (!direct.SetProperty(hm::Property("look-ahead-camera", "1")) || !direct.PreCapsInit(&params).ok())
      return 101;
    const auto initialized = direct.PostCapsInit(&params);
    if (!initialized.ok()) {
      std::cerr << "A play tracker that plans must start in a run with no manifest: " << initialized << '\n';
      return 102;
    }
  }
  params.m_element = nullptr;
  gst_object_unref(managed_element);

  if (!verify_camera_seek_handoff(params)) {
    std::cerr << "Reconstructed seeks must preserve camera state before the first frame or fail explicitly\n";
    return 92;
  }

  if (params.m_inCaps) {
    gst_caps_unref(params.m_inCaps);
    params.m_inCaps = nullptr;
  }
  if (params.m_outCaps) {
    gst_caps_unref(params.m_outCaps);
    params.m_outCaps = nullptr;
  }

  cudaStreamDestroy(stream);
  return 0;
}
