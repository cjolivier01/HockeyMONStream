#include "SavedStitcherTestGame.h"

#include <fcntl.h>
extern "C" {
#include <libavformat/avformat.h>
}

#include <array>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>
#include <mutex>

#include "absl/cleanup/cleanup.h"
#include "gstnvdsmeta.h"
#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/playtracker_payload.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/detection/PanoramaDetectionMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "hstream/src/libs/tracking/ProgramCameraMapping.h"
#include "nvbufsurface.h"

namespace {
using hm::media::test::Check;
constexpr GstClockTime kPeriod = GST_SECOND / 25;
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

GQuark Uri(const std::filesystem::path& file) {
  gchar* value = gst_filename_to_uri(file.c_str(), nullptr);
  g_assert_nonnull(value);
  const auto result = g_quark_from_string(value);
  g_free(value);
  return result;
}

// Check the green channel of the limited-range cameras. Green does
// not clip for the chosen calibration colors. A single pixel per camera is
// sufficient because these synthetic recordings have uniform color.
int ExpectedGreen(int luma, bool rec709) {
  const double kr = rec709 ? .2126 : .2627, kb = rec709 ? .0722 : .0593, kg = 1 - kr - kb;
  return std::lround(
      (luma - 16) * 255.0 / 219 - 2 * kb * (1 - kb) / kg * (97 - 128) * 255 / 224 -
      2 * kr * (1 - kr) / kg * (192 - 128) * 255 / 224);
}

struct Output {
  std::array<GQuark, 2> uri;
  std::string generation;
  unsigned start;
  unsigned frames = 0;
  std::vector<GstClockTime> camera_pts;
  int width;
  bool render_camera;
  bool high_output = false;
  bool rec709 = false;
  void* address = nullptr;
  std::mutex mutex;
  std::condition_variable ready;

  hm::program::VaStereoGraphSource* source = nullptr;
  std::string error;

  static GstBusSyncReply OnMessage(GstBus*, GstMessage* message, gpointer data) {
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      auto& self = **static_cast<const std::shared_ptr<Output>*>(data);
      GError* error{};
      gchar* debug{};
      gst_message_parse_error(message, &error, &debug);
      std::lock_guard lock(self.mutex);
      self.error = std::string(error->message) + " (" + (debug ? debug : "") + ")";
      g_clear_error(&error);
      g_free(debug);
      if (self.source)
        self.source->Interrupt();
      self.ready.notify_one();
    }
    return GST_BUS_PASS;
  }
  static GstPadProbeReturn Inspect(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Output*>(data);
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
    auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpuint(frame->source_id, ==, 0);
    g_assert_cmpuint(frame->batch_id, ==, 0);
    g_assert_cmpuint(frame->source_frame_width, ==, self.width);
    g_assert_cmpuint(frame->source_frame_height, ==, 192);
    g_assert_cmpuint(frame->buf_pts, ==, self.camera_pts.size() * kPeriod);
    // The mux carries custom GstMeta on the frame's metadata-only buffer.
    std::optional<GstVideoColorimetry> color;
    for (auto* item = frame->frame_user_meta_list; item && !color; item = item->next) {
      const auto* user = static_cast<NvDsUserMeta*>(item->data);
      if (user->base_meta.meta_type == static_cast<NvDsMetaType>(NVDS_BUFFER_GST_AS_FRAME_USER_META))
        color = hm::packed_frame_color(static_cast<GstBuffer*>(user->user_meta_data));
    }
    g_assert_true(color.has_value());
    g_assert_cmpint(color->range, ==, GST_VIDEO_COLOR_RANGE_0_255);
    g_assert_cmpint(color->matrix, ==, GST_VIDEO_COLOR_MATRIX_RGB);
    g_assert_cmpint(color->transfer, ==, self.rec709 ? GST_VIDEO_TRANSFER_BT709 : GST_VIDEO_TRANSFER_BT2020_10);
    g_assert_cmpint(
        color->primaries, ==, self.rec709 ? GST_VIDEO_COLOR_PRIMARIES_BT709 : GST_VIDEO_COLOR_PRIMARIES_BT2020);
    const auto pair = hm::stitching_frame_pair(frame);
    g_assert_true(pair.has_value());
    g_assert_cmpuint(pair->left_width, ==, 384);
    g_assert_cmpuint(pair->left_height, ==, 192);
    g_assert_cmpuint(pair->right_width, ==, 256);
    g_assert_cmpuint(pair->right_height, ==, 128);
    const unsigned physical = self.start + self.camera_pts.size();
    g_assert_cmpuint(pair->left.source_uri, ==, self.uri[0]);
    g_assert_cmpuint(pair->right.source_uri, ==, self.uri[1]);
    g_assert_cmpuint(pair->left.source_pts, ==, physical * kPeriod);
    g_assert_cmpuint(pair->right.source_pts, ==, physical * kPeriod);
    g_assert_cmpuint(pair->left.sequence, ==, self.camera_pts.size());
    g_assert_cmpuint(pair->right.sequence, ==, self.camera_pts.size());
    g_assert_cmpuint(pair->timeline_pts, ==, self.camera_pts.size() * kPeriod);
    const auto* id = hm::stitching::find_stitched_output_generation_meta(frame);
    g_assert_nonnull(id);
    g_assert_cmpstr(id->hugin_generation().c_str(), ==, self.generation.c_str());
    g_assert_false(id->generation().empty());

    using Camera = hm::playtracker::PlayTrackerPayload;
    const auto* camera = Camera::get_payload<Camera>(frame);
    if (!self.high_output) {
      g_assert_nonnull(camera);
      const auto& arena = camera->arena_box();
      g_assert_cmpfloat(arena.left, >, 0);
      g_assert_cmpfloat(arena.right, <, self.width);
      g_assert_cmpfloat(arena.bottom, ==, 192);
    }
    unsigned people = 0, boxes = 0;
    for (auto* item = frame->obj_meta_list; item; item = item->next) {
      const auto* object = static_cast<const NvDsObjectMeta*>(item->data);
      if (object->object_id != UNTRACKED_OBJECT_ID)
        ++people;
      else {
        g_assert_cmpfloat(object->rect_params.width, >, 0);
        g_assert_cmpfloat(object->rect_params.height, >, 0);
        ++boxes;
      }
    }
    // Two measured frames confirm the player, then the predicted frames must
    // continue to drive both camera boxes.
    g_assert_cmpuint(people, ==, self.camera_pts.size() >= 2 ? 1 : 0);
    g_assert_cmpuint(boxes, ==, self.high_output ? 0 : people * 2);

    GstCaps* caps = gst_pad_get_current_caps(pad);
    GstVideoInfo video{};
    g_assert_true(gst_video_info_from_caps(&video, caps));
    if (self.high_output) {
      g_assert_cmpint(GST_VIDEO_INFO_FORMAT(&video), ==, GST_VIDEO_FORMAT_BGR10A2_LE);
      if (gst_structure_has_field(gst_caps_get_structure(caps, 0), "colorimetry"))
        g_assert_true(gst_video_colorimetry_is_equal(&video.colorimetry, &*color));
    }
    gst_caps_unref(caps);
    g_assert_cmpint(video.width, ==, self.width);
    g_assert_cmpint(video.height, ==, 192);
    GstMapInfo descriptor = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &descriptor, GST_MAP_READ));
    g_assert_cmpuint(descriptor.size, ==, sizeof(NvBufSurface));
    const auto& surface = *reinterpret_cast<const NvBufSurface*>(descriptor.data);
    g_assert_cmpuint(surface.numFilled, ==, 1);
    g_assert_cmpuint(frame->batch_id, <, surface.numFilled);
    const auto& image = surface.surfaceList[frame->batch_id];
    g_assert_cmpint(
        image.colorFormat, ==, self.high_output ? NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709 : NVBUF_COLOR_FORMAT_RGBA);
    g_assert_cmpuint(image.width, ==, self.width);
    g_assert_cmpuint(image.height, ==, 192);
    g_assert_nonnull(image.dataPtr);
    if (!self.address)
      self.address = image.dataPtr;
    g_assert_true(image.dataPtr == self.address);
    const auto* row = static_cast<const uint8_t*>(image.dataPtr) + 110 * image.pitch;
    const int native[] = {72 + 6 * int(physical % 8), 135 + 6 * int((2 * physical) % 8)};
    for (unsigned camera = 0; camera < 2; ++camera) {
      std::array<uint8_t, 4> rgba{};
      const auto* sample = row + 4 * (camera ? 440 : 8);
      g_assert_cmpint(hipMemcpy(rgba.data(), sample, rgba.size(), hipMemcpyDeviceToHost), ==, hipSuccess);
      int green = rgba[1];
      if (self.high_output) {
        uint32_t packed;
        std::memcpy(&packed, rgba.data(), sizeof(packed));
        green = std::lround(((packed >> 10) & 1023) * (255.0 / 1023));
        g_assert_cmpuint((packed >> 20) & 1023, >, packed & 1023); // Red camera, blue in the low field.
      }
      g_assert_cmpint(std::abs(green - ExpectedGreen(native[camera], self.rec709)), <=, 4);
    }
    if (self.render_camera && people) {
      // The policy draws the saved ice arena in red. Read its left border on
      // the odd-width panorama to exercise the actual HIP stride and fence.
      std::array<uint8_t, 4> border{};
      const auto* edge =
          static_cast<const uint8_t*>(image.dataPtr) + 80 * image.pitch + 4 * int(camera->arena_box().left);
      g_assert_cmpint(hipMemcpy(border.data(), edge, border.size(), hipMemcpyDeviceToHost), ==, hipSuccess);
      g_assert_cmpuint(border[0], ==, 255);
      g_assert_cmpuint(border[1], ==, 64);
      g_assert_cmpuint(border[2], ==, 64);
    }
    gst_buffer_unmap(buffer, &descriptor);
    self.camera_pts.push_back(GST_BUFFER_PTS(buffer));
    if (self.high_output) {
      ++self.frames;
      self.ready.notify_one();
    }
    return GST_PAD_PROBE_OK;
  }

  static GstPadProbeReturn InspectCrop(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Output*>(data);
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    auto* caps = gst_pad_get_current_caps(pad);
    GstVideoInfo video{};
    g_assert_true(gst_video_info_from_caps(&video, caps));
    gst_caps_unref(caps);
    g_assert_cmpint(video.width, ==, 224);
    g_assert_cmpint(video.height, ==, 128);
    g_assert_cmpuint(self.frames, <, self.camera_pts.size());
    g_assert_cmpuint(GST_BUFFER_PTS(buffer), ==, self.camera_pts[self.frames]);
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    const auto* frame = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpuint(frame->buf_pts, ==, self.frames * kPeriod);
    const auto* crop = hm::preview_overlay::find_playcropper_transform_meta(frame);
    g_assert_nonnull(crop);
    g_assert_true(crop->object_meta_transformed);
    g_assert_cmpfloat(crop->input_width, ==, self.width);
    g_assert_cmpfloat(crop->output_width, ==, 224);
    g_assert_cmpfloat(crop->output_height, ==, 128);
    g_assert_nonnull(hm::stitching::find_stitched_output_generation_meta(frame));
    const auto* snapshot = hm::detection_snapshot::find_meta(batch, frame);
    g_assert_nonnull(snapshot);
    GstMapInfo descriptor = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &descriptor, GST_MAP_READ));
    g_assert_cmpuint(descriptor.size, ==, sizeof(NvBufSurface));
    const auto& surface = *reinterpret_cast<const NvBufSurface*>(descriptor.data);
    g_assert_cmpuint(surface.numFilled, ==, 1);
    const auto& image = surface.surfaceList[0];
    g_assert_cmpuint(image.width, ==, 224);
    g_assert_cmpuint(image.height, ==, 128);
    g_assert_true(image.dataPtr != self.address);
    // The scoreboard inset samples the far right camera into the upper-left
    // corner of the Program crop. Production never reads this surface back.
    std::array<uint8_t, 4> pixel{};
    const auto* sample = static_cast<const uint8_t*>(image.dataPtr) + image.pitch * 8 + 12 * 4;
    g_assert_cmpint(hipMemcpy(pixel.data(), sample, pixel.size(), hipMemcpyDeviceToHost), ==, hipSuccess);
    g_assert_cmpuint(pixel[1], >=, ExpectedGreen(135, self.rec709) - 4);
    g_assert_cmpuint(pixel[1], <=, ExpectedGreen(135 + 6 * 7, self.rec709) + 4);
    g_assert_cmpuint(pixel[3], ==, 255);
    gst_buffer_unmap(buffer, &descriptor);
    ++self.frames;
    self.ready.notify_one();
    return GST_PAD_PROBE_OK;
  }
};

void SaveTestMask(const std::filesystem::path& game, int width) {
  std::ofstream(game / "_hockeymon/config.yaml") << "stitching:\n  rink_mask_frame_time: auto\n";
  cv::Mat mask(192, width, CV_8UC1, cv::Scalar(0));
  const cv::Rect ice(32, 32, width - 64, 128);
  mask(ice).setTo(255);
  hm::stitching::RinkProfile profile;
  profile.masks = {mask};
  profile.centroid = {(width - 1) / 2.0, 95.5};
  profile.combined_bbox = ice;
  const auto saved = hm::stitching::save_rink_profile(game.string(), profile);
  Check(saved.ok(), saved.ToString());
}

// Put the primary detector's real snapshot and object metadata on the stitched
// batch. Holding a second reference through the element also detects a copy.
struct MaskProbes {
  GstBuffer* input = nullptr;
  unsigned frames = 0;

  static GstPadProbeReturn AddDetections(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<MaskProbes*>(data);
    g_assert_null(self.input);
    self.input = gst_buffer_ref(GST_PAD_PROBE_INFO_BUFFER(info));
    auto* batch = gst_buffer_get_nvds_batch_meta(self.input);
    const bool inferred = self.frames++ % 2 == 0;
    const std::vector<hm::detection::Proposal> detections = inferred
        ? std::vector<hm::detection::Proposal>{{64, 48, 80, 64, .9f, 0, 0}, {4, 4, 12, 12, .8f, 0, 1}}
        : std::vector<hm::detection::Proposal>{};
    const auto added = hm::detection::AddPanoramaDetections(batch, 1, {}, detections, inferred);
    Check(added.ok(), added.ToString());
    return GST_PAD_PROBE_OK;
  }

  static GstPadProbeReturn CheckMask(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<MaskProbes*>(data);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    g_assert_true(buffer == self.input);
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    const auto* snapshot = hm::detection_snapshot::find_meta(batch, frame);
    g_assert_nonnull(snapshot);
    g_assert_cmpuint(snapshot->detections.size(), ==, frame->bInferDone ? 2 : 0);
    g_assert_cmpuint(frame->num_obj_meta, ==, frame->bInferDone ? 1 : 0);
    if (frame->bInferDone) {
      auto* object = static_cast<NvDsObjectMeta*>(frame->obj_meta_list->data);
      g_assert_cmpfloat(object->rect_params.left, ==, 64.0F);
    }
    using Payload = hm::fieldmask::FieldMaskPayload;
    const auto* rink = Payload::get_payload<Payload>(frame);
    g_assert_nonnull(rink);
    const auto* id = hm::stitching::find_stitched_output_generation_meta(frame);
    g_assert_nonnull(id);
    g_assert_true(rink->revision() == id->generation() + ":" + id->authorization_id());
    const int width = frame->source_frame_width;
    g_assert_true(rink->field_box() == cv::Rect(32, 32, width - 65, 127));
    g_assert_true(rink->centroid() == cv::Point2f((width - 1) / 2.0f, 95.5f));
    g_assert_cmpuint(rink->mask().at<uint8_t>(50, 70), ==, 255);
    g_assert_cmpuint(rink->mask().at<uint8_t>(8, 8), ==, 0);
    gst_clear_buffer(&self.input);
    return GST_PAD_PROBE_OK;
  }
};

void RunGenerations(
    const std::filesystem::path& game,
    const std::string& calibration,
    const std::array<std::filesystem::path, 2>& files,
    hm::gpu::VaStereoVideo& reader,
    bool ten_bit,
    const std::filesystem::path& camera_config,
    const hm::tracking::TrackerConfig& tracker_config,
    const std::filesystem::path& archive = {},
    bool rec709 = false) {
  GstElement* graph = gst_pipeline_new(nullptr);
  GstElement* stitcher = gst_element_factory_make("hmstitcher", nullptr);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  g_assert_nonnull(stitcher);
  const auto* owner = gst_plugin_feature_get_plugin_name(GST_PLUGIN_FEATURE(gst_element_get_factory(stitcher)));
  g_assert_cmpstr(owner, ==, "hstreamvideoprep");
  g_assert_nonnull(sink);
  const bool high_output = ten_bit && !archive.empty();
  const std::string settings = std::string("one-pass-mode=0;emit-frame-pair-meta=1;blend-mode=gpu-hard-seam;") +
      "compact-workspace=1;fused-rgb10-remap=1;high-bit-depth=" + (ten_bit ? "1" : "0");
  g_object_set(
      stitcher,
      "plugin-type",
      "hmstitcher",
      "config-file",
      game.c_str(),
      "num-output-buffers",
      1u,
      "output-pool-extra-buffers",
      0u,
      "plugin-private-config",
      settings.c_str(),
      "high-bit-depth",
      ten_bit,
      "high-bit-depth-output",
      high_output,
      nullptr);
  g_object_set(sink, "enable-last-sample", FALSE, "sync", FALSE, "async", FALSE, nullptr);
  auto* mask = Take(hm::program::CreateSavedFieldMask(game, -.1f, .1f));
  auto* tracker = Take(hm::program::CreatePanoramaTracker(tracker_config, 1));
  gst_bin_add_many(GST_BIN(graph), stitcher, mask, tracker, sink, nullptr);
  g_assert_true(gst_element_link_many(stitcher, mask, tracker, nullptr));
  // Keep the packed high-bit archive upstream of RGBA-only camera operations.
  GstElement* panorama = tracker;
  GstElement* program = sink;
  if (!high_output) {
    auto* camera = gst_element_factory_make("vpplaytracker", nullptr);
    auto* crop = gst_element_factory_make("playcropper", nullptr);
    g_assert_nonnull(camera);
    g_assert_nonnull(crop);
    g_object_set(camera, "plugin-type", "vpplaytracker", "config-file", camera_config.c_str(), nullptr);
    if (!archive.empty())
      g_object_set(camera, "plugin-private-config", "draw=1;show=1", nullptr);
    g_object_set(crop, "plugin-type", "playcropper", "config-file", game.c_str(), "output-width", 224u,
        "output-height", 128u, "num-output-buffers", 1u, "plugin-private-config",
        "transform-object-meta=1;show-scoreboard=1;scoreboard-projected-width=32;scoreboard-projected-height=24;"
        "scoreboard-scale=1;scoreboard-perspective-polygon=400,48,431,48,431,71,400,71", nullptr);
    gst_bin_add_many(GST_BIN(graph), camera, crop, nullptr);
    g_assert_true(gst_element_link(tracker, camera));
    g_assert_true(gst_element_link(crop, sink));
    panorama = camera;
    program = crop;
  }
  MaskProbes mask_probes;
  auto* mask_input = gst_element_get_static_pad(mask, "sink");
  auto* mask_output = gst_element_get_static_pad(mask, "src");
  gst_pad_add_probe(mask_input, GST_PAD_PROBE_TYPE_BUFFER, MaskProbes::AddDetections, &mask_probes, nullptr);
  gst_pad_add_probe(mask_output, GST_PAD_PROBE_TYPE_BUFFER, MaskProbes::CheckMask, &mask_probes, nullptr);
  gst_object_unref(mask_input);
  gst_object_unref(mask_output);
  std::unique_ptr<hm::program::VaStitchedArchiveBranch> branch;
  if (archive.empty()) {
    g_assert_true(gst_element_link(panorama, program));
  } else {
    auto* tee = gst_element_factory_make("tee", nullptr);
    auto* queue = gst_element_factory_make("queue", nullptr);
    gst_bin_add_many(GST_BIN(graph), tee, queue, nullptr);
    g_object_set(queue, "max-size-buffers", 1U, "max-size-bytes", 0U, "max-size-time", guint64(0), nullptr);
    g_assert_true(gst_element_link_many(panorama, tee, queue, program, nullptr));
    GstVideoInfo encoded{};
    g_assert_true(gst_video_info_set_format(
        &encoded, high_output ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12, 449, 192));
    encoded.fps_n = 25;
    encoded.fps_d = 1;
    encoded.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    g_assert_true(gst_video_colorimetry_from_string(&encoded.colorimetry, rec709 ? "bt709" : "bt2020-10"));
    const int fd = open(archive.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    g_assert_cmpint(fd, >=, 0);
    const hm::program::VaProgramSinkConfig params{
        hm::program::VaProgramSinkKind::kHevcMp4,
        0,
        encoded,
        2,
        5 * GST_SECOND,
        GST_MSECOND,
        false,
        fd,
        1000,
        25,
        4 * 1024 * 1024,
        0,
        nullptr,
        std::nullopt};
    auto created = hm::program::VaStitchedArchiveBranch::Create(
        params, std::nullopt, 1, 24, hm::program::ArchiveInterpolation::kLanczos);
    close(fd);
    branch = Take(std::move(created));
    g_assert_true(gst_bin_add(GST_BIN(graph), branch->element()));
    g_assert_true(gst_element_link(tee, branch->element()));
  }
  auto* pad = gst_element_get_static_pad(sink, "sink");
  auto observer = std::make_shared<Output>();
  auto& observed = *observer;
  observed.uri = {Uri(files[0]), Uri(files[1])};
  observed.generation = calibration;
  observed.high_output = high_output;
  observed.rec709 = rec709;
  observed.start = 0;
  observed.width = archive.empty() ? 448 : 449;
  observed.render_camera = !archive.empty() && !high_output;
  if (high_output) {
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, Output::Inspect, &observed, nullptr);
  } else {
    auto* camera_output = gst_element_get_static_pad(panorama, "src");
    gst_pad_add_probe(camera_output, GST_PAD_PROBE_TYPE_BUFFER, Output::Inspect, &observed, nullptr);
    gst_object_unref(camera_output);
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, Output::InspectCrop, &observed, nullptr);
  }
  const hm::program::VaStereoSourceConfig config{{{{{}, 384, 192}, {{}, 256, 128}}}, 0, 1, 1};
  auto* entry = gst_element_get_static_pad(stitcher, "sink");
  auto source = Take(hm::program::VaStereoGraphSource::Create(graph, entry, config, reader, 0));
  auto* bus = gst_element_get_bus(graph);
  observed.source = source.get();
  // A synchronous observer leaves the seek controller's barrier messages on its bus.
  gst_bus_set_sync_handler(bus, Output::OnMessage, new std::shared_ptr<Output>(observer), [](gpointer data) {
    delete static_cast<std::shared_ptr<Output>*>(data);
  });
  auto stop = absl::MakeCleanup([&] {
    {
      std::lock_guard lock(observed.mutex);
      observed.source = nullptr;
    }
    gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
    source.reset();
    gst_object_unref(entry);
    gst_object_unref(pad);
    gst_object_unref(bus);
    gst_object_unref(graph);
  });
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  const std::vector<unsigned> starts = branch ? std::vector<unsigned>{0u} : std::vector<unsigned>{0u, 3u, 1u};
  for (unsigned start : starts) {
    if (start) {
      const auto status = source->Seek(start * kPeriod, gst_util_seqnum_next(), [](GstMessage*) {});
      Check(status.ok(), status.ToString());
      std::lock_guard lock(observed.mutex);
      observed.start = start;
      observed.camera_pts.clear();
      observed.frames = 0;
    }
    const unsigned expected = branch ? 6 : start == 1 ? 5 : 2;
    for (unsigned i = 0; i < expected; ++i)
      g_assert_true(Take(source->PushNext()));
    std::unique_lock lock(observed.mutex);
    g_assert_true(observed.ready.wait_for(
        lock, std::chrono::seconds(10), [&] { return !observed.error.empty() || observed.frames == expected; }));
    Check(observed.error.empty(), observed.error);
  }
  g_assert_false(Take(source->PushNext()));
  auto* message = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
  g_assert_nonnull(message);
  g_assert_cmpint(GST_MESSAGE_TYPE(message), ==, GST_MESSAGE_EOS);
  gst_message_unref(message);
  if (branch) {
    const auto finished = branch->bridge().Wait();
    Check(finished.ok(), finished.ToString());
  }
}

int Run(const std::filesystem::path& structural_camera) {
  hm::media::test::Directory dir;
  const auto baseline = Take(hm::baseline_config::load_from_root(structural_camera.parent_path()));
  g_assert_cmpint(setenv("XDG_CACHE_HOME", dir.path.c_str(), 1), ==, 0);
  const auto tracker_config = Take(hm::program::ResolveAmdProgramSettings(baseline.values)).tracker;
  const auto camera_config = dir.path / "effective-camera.yaml";
  std::ofstream(camera_config) << Take(
      hm::tracking::ResolveProgramCameraConfig(baseline.values, {}, 0, YAML::LoadFile(structural_camera.string())));
  hm::stitcher::test::WriteSavedGame(dir.path);
  SaveTestMask(dir.path, 448);
  std::string generation;
  {
    const auto load = Take(hm::stitching::lock_stitching_artifacts_for_load(dir.path.string(), 0));
    Check(load.artifact_lock && load.source_sizes && !load.generation_id.empty(), "Calibration was not accepted");
    generation = load.generation_id;
  }
  const std::array<std::filesystem::path, 2> files{dir.path / "left.mp4", dir.path / "right.mp4"};
  hm::gpu::test::WriteMain10Camera(files[0], 384, 192, 25, 6, 72);
  hm::gpu::test::WriteMain10Camera(files[1], 256, 128, 50, 12, 135);
  char pci[32]{};
  g_assert_cmpint(hipDeviceGetPCIBusId(pci, sizeof(pci), 0), ==, hipSuccess);
  for (auto format : {GST_VIDEO_FORMAT_P010_10LE, GST_VIDEO_FORMAT_NV12}) {
    const hm::gpu::VaVideoReaderConfig cfg{
        hm::gpu::VaVideoCodec::kHevc,
        format,
        std::string("/dev/dri/by-path/pci-") + pci + "-render",
        2,
        5 * GST_SECOND,
        GST_MSECOND,
        8};
    auto reader = Take(hm::gpu::VaStereoVideo::Create({{cfg, cfg}, {{{files[0]}, {files[1]}}}, {0, 0}}, {}));
    const auto before = hm_dsbase_live_surfaces();
    RunGenerations(
        dir.path, generation, files, *reader, format == GST_VIDEO_FORMAT_P010_10LE, camera_config, tracker_config);
    const bool main10 = format == GST_VIDEO_FORMAT_P010_10LE;
    for (const bool rec709 : {false, true}) {
      if (rec709 && !main10)
        continue;
      auto archive_files = files;
      if (rec709) {
        archive_files = {dir.path / "left709.mp4", dir.path / "right709.mp4"};
        hm::gpu::test::WriteMain10Camera(archive_files[0], 384, 192, 25, 6, 72, GST_VIDEO_COLOR_PRIMARIES_BT709);
        hm::gpu::test::WriteMain10Camera(archive_files[1], 256, 128, 50, 12, 135, GST_VIDEO_COLOR_PRIMARIES_BT709);
        reader =
            Take(hm::gpu::VaStereoVideo::Create({{cfg, cfg}, {{{archive_files[0]}, {archive_files[1]}}}, {0, 0}}, {}));
      }
      const std::string profile = rec709 ? "main10-709" : main10 ? "main10-2020" : "main-2020";
      const auto archive = dir.path / (profile + ".mp4");
      // The uncropped Program-side panorama stays 449 pixels wide. The archive
      // uses a 448x192 VA surface, retaining both cameras and every frame.
      const auto odd_game = dir.path / ("odd-" + profile);
      hm::stitcher::test::WriteSavedGame(odd_game, 193);
      SaveTestMask(odd_game, 449);
      std::string odd_generation;
      {
        const auto load = Take(hm::stitching::lock_stitching_artifacts_for_load(odd_game.string(), 0));
        Check(load.artifact_lock && !load.generation_id.empty(), "Odd calibration was not accepted");
        odd_generation = load.generation_id;
      }
      RunGenerations(
          odd_game, odd_generation, archive_files, *reader, main10, camera_config, tracker_config, archive, rec709);
      const auto track = Take(hm::media::ReadMp4VideoTrack(archive, 5 * GST_SECOND, {}));
      Check(
          track.width == 448 && track.height == 192 && track.frames == 6 && track.duration_ns == 6 * kPeriod,
          "Wrong dimensions or frame clocks in the HEVC panorama");
      // A decoder can deliver P010 for an 8-bit stream. Inspect the encoded track as well.
      AVFormatContext* input = nullptr;
      g_assert_cmpint(avformat_open_input(&input, archive.c_str(), nullptr, nullptr), ==, 0);
      auto close_input = absl::MakeCleanup([&] { avformat_close_input(&input); });
      g_assert_cmpint(avformat_find_stream_info(input, nullptr), >=, 0);
      const int video = av_find_best_stream(input, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
      g_assert_cmpint(video, >=, 0);
      const auto& codec = *input->streams[video]->codecpar;
      g_assert_cmpint(codec.codec_id, ==, AV_CODEC_ID_HEVC);
      g_assert_cmpstr(avcodec_profile_name(codec.codec_id, codec.profile), ==, main10 ? "Main 10" : "Main");
      g_assert_cmpint(codec.format, ==, main10 ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P);
      auto decoded = Take(hm::gpu::VaVideoReader::Create(cfg));
      const auto opened = decoded->OpenFile(archive, 0);
      Check(opened.ok(), opened.ToString());
      hipStream_t stream{};
      g_assert_cmpint(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking), ==, hipSuccess);
      auto release_stream = absl::MakeCleanup([&] { (void)hipStreamDestroy(stream); });
      unsigned frames = 0;
      while (auto frame = Take(decoded->Read())) {
        g_assert_cmpuint(frame->time, ==, frames * kPeriod);
        g_assert_cmpint(
            frame->info.colorimetry.primaries,
            ==,
            rec709 ? GST_VIDEO_COLOR_PRIMARIES_BT709 : GST_VIDEO_COLOR_PRIMARIES_BT2020);
        g_assert_cmpint(
            frame->info.colorimetry.transfer, ==, rec709 ? GST_VIDEO_TRANSFER_BT709 : GST_VIDEO_TRANSFER_BT2020_10);
        auto image = Take(
            hm::gpu::VaHipFrame::Import(
                gst_sample_get_buffer(frame->sample.get()), stream, hm::gpu::VaHipFrame::Access::kRead));
        const auto& y = image->plane(0);
        const auto* row = static_cast<const uint8_t*>(y.data) + 110 * y.pitch;
        if (main10) {
          g_assert_cmpint(static_cast<int>(image->format()), ==, static_cast<int>(hm::gpu::VaHipFrame::Format::kP010));
          uint16_t left{}, right{}, uv[2]{};
          g_assert_cmpint(hipMemcpy(&left, row + 8 * 2, 2, hipMemcpyDeviceToHost), ==, hipSuccess);
          g_assert_cmpint(hipMemcpy(&right, row + 440 * 2, 2, hipMemcpyDeviceToHost), ==, hipSuccess);
          g_assert_cmpuint(right >> 6, >, (left >> 6) + 100);
          const auto& chroma = image->plane(1);
          const auto* sample = static_cast<const uint8_t*>(chroma.data) + 55 * chroma.pitch + 8 * 2;
          g_assert_cmpint(hipMemcpy(uv, sample, sizeof(uv), hipMemcpyDeviceToHost), ==, hipSuccess);
          g_assert_cmpuint(uv[0] >> 6, <, 490);
          g_assert_cmpuint(uv[1] >> 6, >, 600);
        } else {
          uint8_t left{}, right{};
          g_assert_cmpint(hipMemcpy(&left, row + 8, 1, hipMemcpyDeviceToHost), ==, hipSuccess);
          g_assert_cmpint(hipMemcpy(&right, row + 440, 1, hipMemcpyDeviceToHost), ==, hipSuccess);
          g_assert_cmpint(right, >, left + 25);
        }
        const auto done = image->Complete();
        Check(done.ok(), done.ToString());
        ++frames;
      }
      g_assert_cmpuint(frames, ==, 6);
    }
    g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, before);
  }
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 4);
  for (int i = 1; i <= 2; ++i) {
    GError* error{};
    auto* plugin = gst_plugin_load_file(argv[i], &error);
    g_assert_no_error(error);
    g_assert_nonnull(plugin);
    if (i == 2) {
      g_assert_cmpstr(gst_plugin_get_name(plugin), ==, "hstreamvideoprep");
      g_assert_cmpstr(gst_plugin_get_package(plugin), ==, "HockeyMONStream");
      g_assert_cmpstr(gst_plugin_get_license(plugin), ==, "GPL");
      g_assert_cmpstr(gst_plugin_get_origin(plugin), ==, "https://github.com/cjolivier01/HockeyMONStream");
    }
    gst_object_unref(plugin);
  }
  try {
    return hm::gpu::va_import_testing::UnderEachMode([&] { return Run(argv[3]); });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
