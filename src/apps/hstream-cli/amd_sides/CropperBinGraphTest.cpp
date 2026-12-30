// The application's own bins of Program's camera on a device, built by the application's builders and
// linked as it links them: the play tracker's (create_dsplaytracker_bin) and the cropper's
// (create_hmplaycropper_bin), whose section is read by the application's parser, behind this unit's bin
// of the saved rink mask, from which the play tracker lays its camera out.
//
// The cropper's bin always has the converter the application names before its cropper
// (`playcropper_conv`, on AMD `dsxvideoconvert`), with the device and the memory type as its only
// settings. The play tracker and the cropper both hold packed RGBA of one size in the device's memory,
// and the caps the play tracker fixes with that converter behind it are the converter's own output caps:
// the converter has nothing to do to the picture. The play tracker's caps name no colorimetry and the
// builder sets no pool bound, which a HIP converter that converts needs both of.
//
// That holds for the play tracker's first caps, which it fixes with the converter's answer in hand. Once
// its size is known it fixes its caps by itself: when the stage before it says its caps again, as the
// stitcher does once it has sized its canvas, the play tracker hands the converter caps that name
// neither `interlace-mode` nor `block-linear`, which the converter's own output caps always name. They
// say the same picture, and the converter has as little to do to it.
//
// What it holds:
// - the bins link and play, the converter takes the play tracker's caps and passes through, and no
//   element logs an error;
// - the buffer that leaves the converter is the buffer it was handed, for every frame, and no allocation
//   query leaves it;
// - when the stage before says its caps again, the play tracker hands the converter caps without the two
//   fields, the converter takes them and goes on passing every buffer through, and no element logs an
//   error;
// - every frame comes out of the cropper's bin as a Program picture of the size the section names, with
//   its frame's number and time.
// docs/gpu-backend-one-application-plan.md, units 25 and 25c.
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/tracking/ProgramCameraMapping.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBinsTestGraph.h"

// The application's parser of the cropper's section (deepstream_app_config_parser_yaml.cpp).
gboolean parse_hmplaycropper_yaml(
    HmPlayCropperConfig* config,
    const YAML::Node& yaml_node,
    const std::string& config_dir,
    bool quiet);

namespace {
namespace fs = std::filesystem;
using namespace std::chrono_literals;

// The panorama of the test's game with its ice, and the Program picture the cropper's section names.
constexpr int kPanoramaWidth = 448, kPanoramaHeight = 192;
const cv::Rect kIce(32, 48, 384, 96);
constexpr int kProgramWidth = 224, kProgramHeight = 128;
constexpr unsigned kFrames = 4;
constexpr int kDevice = 0;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What GStreamer logs as an error while the graph runs: an element that refuses its caps says why there
// and nowhere else.
std::mutex logged_mutex;
std::vector<std::string> logged;

void OnLog(
    GstDebugCategory*,
    GstDebugLevel level,
    const gchar*,
    const gchar*,
    gint,
    GObject*,
    GstDebugMessage* message,
    gpointer) {
  if (level != GST_LEVEL_ERROR)
    return;
  std::lock_guard lock(logged_mutex);
  logged.emplace_back(gst_debug_message_get(message));
}

std::string Logged() {
  std::lock_guard lock(logged_mutex);
  std::string all;
  for (const auto& line : logged)
    all += "\n    " + line;
  return all;
}

std::string Text(GstCaps* caps) {
  if (!caps)
    return "none";
  gchar* text = gst_caps_to_string(caps);
  std::string result = text;
  g_free(text);
  gst_caps_unref(caps);
  return result;
}

// The panorama on the device, one colour.
struct Panorama {
  NvBufSurface* surface = nullptr;
  bool Create() {
    NvBufSurfaceCreateParams params{};
    params.gpuId = kDevice;
    params.width = kPanoramaWidth;
    params.height = kPanoramaHeight;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    params.layout = NVBUF_LAYOUT_PITCH;
    if (NvBufSurfaceCreate(&surface, 1, &params) != 0)
      return false;
    surface->numFilled = 1;
    const auto& plane = surface->surfaceList[0];
    std::vector<uint8_t> pixels(plane.dataSize, 0);
    for (int y = 0; y < kPanoramaHeight; ++y)
      for (int x = 0; x < kPanoramaWidth; ++x) {
        uint8_t* pixel = pixels.data() + size_t(y) * plane.pitch + size_t(x) * 4;
        pixel[0] = 40;
        pixel[1] = 120;
        pixel[2] = 200;
        pixel[3] = 255;
      }
    return hipMemcpy(plane.dataPtr, pixels.data(), pixels.size(), hipMemcpyHostToDevice) == hipSuccess &&
        hipDeviceSynchronize() == hipSuccess;
  }
  ~Panorama() {
    if (surface)
      NvBufSurfaceDestroy(surface);
  }
  // A buffer of one stitched frame of the game over this panorama.
  GstBuffer* Frame(const bins_test::Game& game, unsigned number) const {
    GstBuffer* buffer = gst_buffer_new_wrapped_full(
        GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), nullptr, nullptr);
    GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(number, GST_SECOND, 30);
    GST_BUFFER_DURATION(buffer) = gst_util_uint64_scale(1, GST_SECOND, 30);
    NvDsBatchMeta* batch = nvds_create_batch_meta(1);
    // What a copy of the batch is made for: the cropper makes a buffer of its own and copies the batch.
    batch->max_frames_in_batch = 1;
    NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->base_meta.batch_meta = batch;
    frame->batch_id = frame->pad_index = 0;
    frame->source_id = 0;
    frame->frame_num = number;
    frame->buf_pts = GST_BUFFER_PTS(buffer);
    frame->num_surfaces_per_frame = 1;
    frame->pipeline_width = frame->source_frame_width = kPanoramaWidth;
    frame->pipeline_height = frame->source_frame_height = kPanoramaHeight;
    nvds_add_frame_meta_to_batch(batch, frame);
    g_assert_true(hm::stitching::add_stitched_output_generation_meta(frame, game.output, {}, {}, game.calibration));
    NvDsMeta* meta =
        gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
    g_assert_nonnull(meta);
    meta->meta_type = NVDS_BATCH_GST_META;
    return buffer;
  }
};

// The caps the play tracker's bin is handed: the panorama as the stage before it holds it.
GstCaps* PanoramaCaps() {
  GstCaps* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "RGBA",
      "width",
      G_TYPE_INT,
      kPanoramaWidth,
      "height",
      G_TYPE_INT,
      kPanoramaHeight,
      "framerate",
      GST_TYPE_FRACTION,
      30,
      1,
      "pixel-aspect-ratio",
      GST_TYPE_FRACTION,
      1,
      1,
      "batch-size",
      G_TYPE_UINT,
      1u,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  return caps;
}

// What comes out of the cropper's bin. Its last element is a queue, so the pictures arrive on that
// queue's thread.
struct Receiver {
  std::mutex mutex;
  std::condition_variable arrived;
  std::vector<GstBuffer*> pictures;
  std::string caps;

  ~Receiver() {
    for (GstBuffer* picture : pictures)
      gst_buffer_unref(picture);
  }
  static GstFlowReturn Keep(GstPad* pad, GstObject*, GstBuffer* buffer) {
    auto* self = static_cast<Receiver*>(gst_pad_get_element_private(pad));
    {
      std::lock_guard lock(self->mutex);
      self->pictures.push_back(buffer);
    }
    self->arrived.notify_all();
    return GST_FLOW_OK;
  }
  static gboolean Note(GstPad* pad, GstObject*, GstEvent* event) {
    auto* self = static_cast<Receiver*>(gst_pad_get_element_private(pad));
    if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
      GstCaps* caps = nullptr;
      gst_event_parse_caps(event, &caps);
      std::lock_guard lock(self->mutex);
      self->caps = Text(gst_caps_ref(caps));
    }
    gst_event_unref(event);
    return TRUE;
  }
  size_t Count() {
    std::lock_guard lock(mutex);
    return pictures.size();
  }
};

// The buffers that pass a pad, by their address.
struct Passed {
  std::mutex mutex;
  std::vector<const GstBuffer*> buffers;
  static GstPadProbeReturn Note(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto* self = static_cast<Passed*>(data);
    std::lock_guard lock(self->mutex);
    self->buffers.push_back(GST_PAD_PROBE_INFO_BUFFER(info));
    return GST_PAD_PROBE_OK;
  }
  std::vector<const GstBuffer*> All() {
    std::lock_guard lock(mutex);
    return buffers;
  }
};

// The caps a pad was offered, whether its element took them or not.
struct Offered {
  std::mutex mutex;
  std::string caps;
  static GstPadProbeReturn Note(GstPad*, GstPadProbeInfo* info, gpointer data) {
    GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
    if (GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
      GstCaps* caps = nullptr;
      gst_event_parse_caps(event, &caps);
      auto* self = static_cast<Offered*>(data);
      std::lock_guard lock(self->mutex);
      self->caps = Text(gst_caps_ref(caps));
    }
    return GST_PAD_PROBE_OK;
  }
  std::string Caps() {
    std::lock_guard lock(mutex);
    return caps;
  }
};

// Whether an allocation query reached a pad: a converter that makes its own pictures asks the element
// behind it for one before it makes a pool.
struct Asked {
  std::atomic<int> allocations{0};
  static GstPadProbeReturn Note(GstPad*, GstPadProbeInfo* info, gpointer data) {
    if (GST_QUERY_TYPE(GST_PAD_PROBE_INFO_QUERY(info)) == GST_QUERY_ALLOCATION)
      ++static_cast<Asked*>(data)->allocations;
    return GST_PAD_PROBE_OK;
  }
};

// The cropper's section as the configurator writes it for an AMD launch (the keys of a captured
// document), for the test's game and Program size, with no scoreboard to select.
std::string CropperSection(const fs::path& game) {
  return "enable: 1\n"
         "gpu-id: " +
      std::to_string(kDevice) +
      "\n"
      "nvbuf-memory-type: 0\n"
      "show: 0\n"
      "show-scoreboard: 0\n"
      "plugin-type: playcropper\n"
      "num-batch-buffers: 1\n"
      "num-output-buffers: 3\n"
      "no-crop: 0\n"
      "plot-play-tracking: 0\n"
      "plot-player-tracking: 0\n"
      "fixed-edge-rotation-angle: 0\n"
      "properties:\n"
      "  shadow-lift: 0\n"
      "  shadow-lift-black-point: 0\n"
      "  exposure: 0\n"
      "private-properties:\n"
      "  scoreboard-flip-horizontal: 0\n"
      "  scoreboard-flip-vertical: 0\n"
      "fixed-edge-rotation-angle-left: 0\n"
      "fixed-edge-rotation-angle-right: 0\n"
      "scoreboard-position: upper-left\n"
      "scoreboard-scale: 1.0\n"
      "config-file: " +
      game.string() +
      "\n"
      "output-width: " +
      std::to_string(kProgramWidth) +
      "\n"
      "output-height: " +
      std::to_string(kProgramHeight) + "\n";
}

void Play(const bins_test::Game& game, const fs::path& camera, const Panorama& panorama) {
  // The mask's bin stands before the play tracker's as in the application: the camera is laid out from
  // the rink it attaches.
  auto masking = std::make_unique<NvDsDsFieldMaskConfig>();
  g_strlcpy(masking->detection_mask_file, game.mask.c_str(), sizeof masking->detection_mask_file);
  masking->plugin_properties = {
      {"raise-bbox-center-by-height-ratio", "0"},
      {"lower-bbox-bottom-by-height-ratio", "0"},
  };
  NvDsDsFieldMaskBin mask;
  const absl::Status masked = hm::application::amd::BuildFieldMaskBin(masking.get(), &mask);
  Expect(masked.ok(), "the mask's bin is built: " + masked.ToString());
  if (!masked.ok())
    return;
  auto tracking = std::make_unique<NvDsDsPlayTrackerConfig>();
  tracking->enable = TRUE;
  tracking->gpu_id = kDevice;
  tracking->dynamic_acceleration_scaling = 1.0f;
  g_strlcpy(tracking->config_file, camera.c_str(), sizeof tracking->config_file);
  NvDsDsPlayTrackerBin tracker;
  Expect(create_dsplaytracker_bin(tracking.get(), &tracker), "the application builds the play tracker's bin");

  auto cropping = std::make_unique<HmPlayCropperConfig>();
  Expect(
      parse_hmplaycropper_yaml(cropping.get(), YAML::Load(CropperSection(game.directory)), "/", true),
      "the application's parser reads the cropper's section");
  NvDsHmVideoPrepBin cropper;
  Expect(create_hmplaycropper_bin(cropping.get(), &cropper), "the application builds the cropper's bin");
  if (!tracker.bin || !cropper.bin || !cropper.nvvidconv || !cropper.playcropper)
    return;
  {
    GstElementFactory* factory = gst_element_get_factory(cropper.nvvidconv);
    Expect(
        factory && std::string(GST_OBJECT_NAME(factory)) == hm::deepstream::kDsxVideoConvertElement,
        "the converter before the cropper is the one the application names on AMD");
    guint bound = 1;
    g_object_get(cropper.nvvidconv, "output-buffers", &bound, nullptr);
    Expect(bound == 0, "and the builder sets no pool bound on it: " + std::to_string(bound));
  }

  GstElement* pipeline = gst_pipeline_new(nullptr);
  Expect(
      gst_bin_add(GST_BIN(pipeline), mask.bin) && gst_bin_add(GST_BIN(pipeline), tracker.bin) &&
          gst_bin_add(GST_BIN(pipeline), cropper.bin) && gst_element_link(mask.bin, tracker.bin) &&
          gst_element_link(tracker.bin, cropper.bin),
      "the bins link in the application's order");
  Receiver receiver;
  GstPad* feeder = gst_pad_new("src", GST_PAD_SRC);
  GstPad* sink = gst_pad_new("sink", GST_PAD_SINK);
  gst_pad_set_element_private(sink, &receiver);
  gst_pad_set_chain_function(sink, Receiver::Keep);
  gst_pad_set_event_function(sink, Receiver::Note);
  GstPad* in = gst_element_get_static_pad(mask.bin, "sink");
  GstPad* out = gst_element_get_static_pad(cropper.bin, "src");
  Expect(
      gst_pad_set_active(sink, TRUE) && gst_pad_set_active(feeder, TRUE) &&
          gst_pad_link(feeder, in) == GST_PAD_LINK_OK && gst_pad_link(out, sink) == GST_PAD_LINK_OK,
      "the test stands at both ends");
  gst_object_unref(in);
  gst_object_unref(out);

  Passed handed, given;
  Asked asked;
  Offered offered;
  GstPad* converter_in = gst_element_get_static_pad(cropper.nvvidconv, "sink");
  GstPad* converter_out = gst_element_get_static_pad(cropper.nvvidconv, "src");
  gst_pad_add_probe(converter_in, GST_PAD_PROBE_TYPE_BUFFER, Passed::Note, &handed, nullptr);
  gst_pad_add_probe(converter_in, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Offered::Note, &offered, nullptr);
  gst_pad_add_probe(converter_out, GST_PAD_PROBE_TYPE_BUFFER, Passed::Note, &given, nullptr);
  gst_pad_add_probe(converter_out, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, Asked::Note, &asked, nullptr);

  const GstStateChangeReturn playing = gst_element_set_state(pipeline, GST_STATE_PLAYING);
  Expect(playing != GST_STATE_CHANGE_FAILURE, "the two bins play: " + bins_test::BusError(pipeline) + Logged());
  GstSegment segment;
  gst_segment_init(&segment, GST_FORMAT_TIME);
  GstCaps* caps = PanoramaCaps();
  Expect(
      gst_pad_push_event(feeder, gst_event_new_stream_start("cropper-bin-test")) &&
          gst_pad_push_event(feeder, gst_event_new_caps(caps)) &&
          gst_pad_push_event(feeder, gst_event_new_segment(&segment)),
      "the stream opens with the panorama's caps");
  gst_caps_unref(caps);

  GstFlowReturn flow = GST_FLOW_OK;
  for (unsigned number = 0; number < kFrames && flow == GST_FLOW_OK; ++number)
    flow = gst_pad_push(feeder, panorama.Frame(game, number));
  {
    std::unique_lock lock(receiver.mutex);
    receiver.arrived.wait_for(lock, 30s, [&] { return receiver.pictures.size() >= kFrames; });
  }
  const std::string error = bins_test::BusError(pipeline);
  const std::string taken = Text(gst_pad_get_current_caps(converter_in));
  const std::string given_caps = Text(gst_pad_get_current_caps(converter_out));
  std::cout << "the caps the converter is offered: " << offered.Caps() << std::endl;
  std::cout << "the converter's sink caps:         " << taken << std::endl;
  std::cout << "the converter's src caps:          " << given_caps << std::endl;
  std::cout << "the bin's output caps:     " << receiver.caps << std::endl;
  std::cout << "pictures out: " << receiver.Count() << " of " << kFrames
            << "; the last push: " << gst_flow_get_name(flow) << "; the bus: " << (error.empty() ? "no error" : error)
            << "; logged as errors:" << (Logged().empty() ? " nothing" : Logged()) << std::endl;
  std::cout << "the converter: passthrough " << gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(cropper.nvvidconv))
            << ", buffers in " << handed.All().size() << ", out " << given.All().size() << ", allocation queries "
            << asked.allocations << std::endl;

  Expect(error.empty() && Logged().empty(), "no element refuses its caps or posts an error: " + error + Logged());
  Expect(
      taken != "none" && taken == offered.Caps() && offered.Caps().find("colorimetry") == std::string::npos,
      "the converter takes the caps the play tracker offers, which name no colorimetry");
  {
    GstCaps* in_caps = gst_pad_get_current_caps(converter_in);
    GstCaps* out_caps = gst_pad_get_current_caps(converter_out);
    Expect(in_caps && out_caps && gst_caps_is_equal(in_caps, out_caps), "and gives the same caps on");
    gst_clear_caps(&in_caps);
    gst_clear_caps(&out_caps);
  }
  Expect(
      gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(cropper.nvvidconv)),
      "the converter passes the picture on as it is");
  Expect(
      handed.All().size() == kFrames && handed.All() == given.All(),
      "the buffer that leaves the converter is the buffer it was handed, for every frame");
  Expect(asked.allocations == 0, "and it asks the cropper for no allocation: it makes no pool");
  Expect(receiver.Count() == kFrames, "every frame comes out of the cropper's bin");
  // Each picture is looked at and let go: the cropper makes its pictures from a bounded pool, and one the
  // test kept would be one it could not make again. `first` is the number of the first frame looked at.
  const auto look = [&](size_t first) {
    std::lock_guard lock(receiver.mutex);
    for (size_t index = 0; index < receiver.pictures.size(); ++index) {
      const size_t number = first + index;
      GstBuffer* picture = receiver.pictures[index];
      NvDsFrameMeta* frame = bins_test::FrameOf(picture);
      GstMapInfo map = GST_MAP_INFO_INIT;
      const bool mapped = gst_buffer_map(picture, &map, GST_MAP_READ);
      const auto* surface =
          mapped && map.size == sizeof(NvBufSurface) ? reinterpret_cast<const NvBufSurface*>(map.data) : nullptr;
      Expect(
          surface && surface->numFilled == 1 && surface->surfaceList[0].width == guint(kProgramWidth) &&
              surface->surfaceList[0].height == guint(kProgramHeight),
          "picture " + std::to_string(number) + " is a Program picture of the section's size");
      Expect(
          frame && frame->frame_num == gint(number) &&
              GST_BUFFER_PTS(picture) == gst_util_uint64_scale(number, GST_SECOND, 30),
          "picture " + std::to_string(number) + " carries its frame's number and time");
      if (mapped)
        gst_buffer_unmap(picture, &map);
      gst_buffer_unref(picture);
    }
    receiver.pictures.clear();
  };
  look(0);

  // The stage before says its caps again, as the stitcher does once it has sized its canvas: the same
  // picture's, with one field more than before, so that they are other caps. The play tracker knows its
  // size by now and fixes its own caps by itself, without the converter's answer in hand.
  GstCaps* again = PanoramaCaps();
  gst_caps_set_simple(again, "interlace-mode", G_TYPE_STRING, "progressive", nullptr);
  Expect(gst_pad_push_event(feeder, gst_event_new_caps(again)), "the stage before says its caps again");
  gst_caps_unref(again);
  for (unsigned number = kFrames; number < 2 * kFrames && flow == GST_FLOW_OK; ++number)
    flow = gst_pad_push(feeder, panorama.Frame(game, number));
  {
    std::unique_lock lock(receiver.mutex);
    receiver.arrived.wait_for(lock, 30s, [&] { return receiver.pictures.size() >= kFrames; });
  }
  const std::string error_again = bins_test::BusError(pipeline);
  const std::string handed_again = offered.Caps();
  const std::string taken_again = Text(gst_pad_get_current_caps(converter_in));
  const std::string given_again = Text(gst_pad_get_current_caps(converter_out));
  std::cout << "the caps the converter is offered then: " << handed_again << std::endl;
  std::cout << "the converter's sink caps then:         " << taken_again << std::endl;
  std::cout << "the converter's src caps then:          " << given_again << std::endl;
  std::cout << "pictures out then: " << receiver.Count() << " of " << kFrames
            << "; the last push: " << gst_flow_get_name(flow)
            << "; the bus: " << (error_again.empty() ? "no error" : error_again)
            << "; logged as errors:" << (Logged().empty() ? " nothing" : Logged()) << std::endl;
  std::cout << "the converter: passthrough " << gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(cropper.nvvidconv))
            << ", buffers in " << handed.All().size() << ", out " << given.All().size() << ", allocation queries "
            << asked.allocations << std::endl;
  Expect(
      handed_again != taken && handed_again.find("interlace-mode") == std::string::npos &&
          handed_again.find("block-linear") == std::string::npos &&
          handed_again.find("nvbuf-memory-type") != std::string::npos &&
          handed_again.find("gpu-id") != std::string::npos,
      "the play tracker then hands the converter caps that name the memory type and the device and neither "
      "interlace-mode nor block-linear: " +
          handed_again);
  Expect(
      error_again.empty() && Logged().empty(),
      "no element refuses those caps or posts an error: " + error_again + Logged());
  Expect(taken_again == handed_again, "the converter takes them");
  Expect(
      given_again == given_caps && given_again.find("interlace-mode") != std::string::npos &&
          given_again.find("block-linear") != std::string::npos,
      "and its output caps stay as they were, with both fields named");
  Expect(
      gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(cropper.nvvidconv)),
      "the converter goes on passing the picture on as it is");
  Expect(
      handed.All().size() == 2 * kFrames && handed.All() == given.All(),
      "the buffer that leaves the converter is the buffer it was handed, for every frame after them too");
  Expect(asked.allocations == 0, "and it still asks the cropper for no allocation");
  Expect(receiver.Count() == kFrames, "every frame after them comes out of the cropper's bin");
  look(kFrames);

  gst_object_unref(converter_in);
  gst_object_unref(converter_out);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  for (GstPad* pad : {feeder, sink}) {
    gst_pad_set_active(pad, FALSE);
    gst_object_unref(pad);
  }
  gst_object_unref(pipeline);
}
} // namespace

int main(int argc, char** argv) {
  const char* const scratch = g_getenv("TEST_TMPDIR");
  const fs::path directory =
      fs::path(scratch && *scratch ? scratch : g_get_tmp_dir()) / ("cropper-bin-graph-" + std::to_string(getpid()));
  fs::remove_all(directory);
  fs::create_directories(directory / "game");
  // A registry of this program's own: the system's elements (the queues and the caps filters of the two
  // bins) are scanned into it, and the two plugins of the build are loaded by their files.
  const std::string registry = (directory / "registry.bin").string();
  for (const char* name : {"GST_REGISTRY_1_0", "GST_REGISTRY"})
    g_setenv(name, registry.c_str(), TRUE);
  g_unsetenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cout << "usage: " << argv[0] << " play_tracker_config.yaml" << std::endl;
    return 2;
  }
  gst_debug_set_default_threshold(GST_LEVEL_ERROR);
  gst_debug_add_log_function(OnLog, nullptr, nullptr);
  if (const auto plugins = hm::program::LoadAmdGraphPlugins(); !plugins.ok()) {
    std::cout << "FAILED: " << plugins.ToString() << std::endl;
    return 1;
  }
  // The name the application gives its converter on AMD, whichever of the two names its document saved.
  if (!hm::deepstream::set_video_converter_element_name(hm::deepstream::kDsxVideoConvertElement)) {
    std::cout << "FAILED: the converter's name is not taken" << std::endl;
    return 1;
  }

  // The play tracker's own file: the camera's settings of the baseline over the structural file.
  const fs::path structural = fs::canonical(argv[1]);
  const auto baseline = hm::baseline_config::load_from_root(structural.parent_path());
  Expect(baseline.ok(), "the baseline is read: " + baseline.status().ToString());
  const fs::path camera = directory / "camera.yaml";
  if (baseline.ok()) {
    const auto resolved =
        hm::tracking::ResolveProgramCameraConfig(baseline->values, {}, 0, YAML::LoadFile(structural.string()));
    Expect(resolved.ok(), "the camera's settings resolve: " + resolved.status().ToString());
    if (resolved.ok())
      std::ofstream(camera) << *resolved << "\n";
  }
  const auto game = bins_test::MakeGame(fs::canonical(directory / "game"), kPanoramaWidth, kPanoramaHeight, kIce);
  Expect(game.ok(), "the test's game is made: " + game.status().ToString());
  Panorama panorama;
  const bool pictured = panorama.Create();
  Expect(pictured, "the panorama is made on the device");
  if (game.ok() && pictured && fs::exists(camera))
    Play(*game, camera, panorama);
  fs::remove_all(directory);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
