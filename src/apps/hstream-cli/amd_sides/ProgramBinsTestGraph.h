#pragma once

// What the two tests of the three bins share (ProgramBinsTest.cpp, which asks no device, and
// ProgramBinsGraphTest.cpp, which runs the detector on one): a small game with a saved rink mask, frames
// that name its stitched output, the two ends of a graph of bins, a pipeline of bins between them, and a
// stand-in for the detector's element. A header of the tests alone: no side includes it.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <tiffio.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

#include "absl/status/statusor.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/RinkSegmentation.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace bins_test {
namespace fs = std::filesystem;

// The panorama of the test's game.
inline constexpr int kWidth = 64, kHeight = 64;
// Its ice: the columns 8 to 55 of the rows 16 to 48.
inline const cv::Rect kIce(8, 16, 48, 33);

struct Game {
  fs::path directory;
  // The saved calibration's generation and the generation of its stitched output, not rotated: what a
  // stitched frame names, and what the saved-mask reader loads the mask by.
  std::string calibration;
  std::string output;
  // GAME/_hockeymon/rink_mask_0.png, as the configurator names it to the mask's bin.
  fs::path mask;
};

inline bool WriteMappingTiff(const fs::path& path, uint32_t width, uint32_t height, float x_position) {
  TIFF* tiff = TIFFOpen(path.c_str(), "w");
  if (!tiff)
    return false;
  TIFFSetField(tiff, TIFFTAG_IMAGEWIDTH, width);
  TIFFSetField(tiff, TIFFTAG_IMAGELENGTH, height);
  TIFFSetField(tiff, TIFFTAG_SAMPLESPERPIXEL, 1);
  TIFFSetField(tiff, TIFFTAG_BITSPERSAMPLE, 32);
  TIFFSetField(tiff, TIFFTAG_SAMPLEFORMAT, SAMPLEFORMAT_IEEEFP);
  TIFFSetField(tiff, TIFFTAG_COMPRESSION, COMPRESSION_NONE);
  TIFFSetField(tiff, TIFFTAG_PHOTOMETRIC, PHOTOMETRIC_MINISBLACK);
  TIFFSetField(tiff, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
  TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
  TIFFSetField(tiff, TIFFTAG_XPOSITION, x_position);
  TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
  std::vector<float> row(width, 0.0f);
  bool written = true;
  for (uint32_t y = 0; y < height; ++y)
    written = written && TIFFWriteScanline(tiff, row.data(), y, 0) >= 0;
  TIFFClose(tiff);
  return written;
}

// A game whose saved state the saved-mask reader takes: the files of a stitching calibration of two
// cameras, each half the panorama's width, and a rink mask published for it. The recipe is the reader's
// own test's (gst-fieldmask/DsFieldMaskLoadExistingMaskTest.cpp). The panorama is 64 by 64 with the ice
// above unless a test names its own.
inline absl::StatusOr<Game> MakeGame(
    const fs::path& directory,
    int width = kWidth,
    int height = kHeight,
    const cv::Rect& ice = kIce) {
  Game game;
  game.directory = directory;
  const fs::path state = directory / "_hockeymon";
  fs::create_directories(state);
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    std::ofstream(state / name) << "generation-test-artifact\n";
  if (!WriteMappingTiff(state / "mapping_0000.tif", width / 2, height, 0.0f) ||
      !WriteMappingTiff(state / "mapping_0001.tif", width / 2, height, width / 2.0f))
    return absl::InternalError("Cannot write the test game's mapping files");
  for (const char* name : {"mapping_0000_x.tif", "mapping_0000_y.tif", "mapping_0001_x.tif", "mapping_0001_y.tif"})
    cv::imwrite((state / name).string(), cv::Mat(height, width / 2, CV_32FC1, cv::Scalar(0.0f)));
  cv::Mat seam(height, width, CV_8UC1, cv::Scalar(0));
  seam.colRange(width / 2, seam.cols).setTo(255);
  cv::imwrite((state / "seam_file.png").string(), seam);
  // A mask with no sampled-frame record is the automatic selection's.
  std::ofstream(state / "config.yaml") << "stitching:\n  rink_mask_frame_time: auto\n";
  cv::Mat mask(height, width, CV_8UC1, cv::Scalar(0));
  mask(ice).setTo(255);
  hm::stitching::RinkProfile profile;
  profile.masks = {mask};
  profile.centroid = {width / 2.0, height / 2.0};
  profile.combined_bbox = {0.0, 0.0, double(width), double(height)};
  if (const absl::Status saved = hm::stitching::save_rink_profile(directory.string(), profile); !saved.ok())
    return saved;
  auto lock = hm::stitching::HuginProject::RecoverAndLock(directory);
  if (!lock.ok())
    return lock.status();
  auto calibration = hm::stitching::HuginProject::GenerationId(directory, **lock);
  if (!calibration.ok())
    return calibration.status();
  auto output = hm::stitching::stitched_output_generation_id(*calibration, 0.0);
  if (!output.ok())
    return output.status();
  lock->reset();
  game.calibration = *calibration;
  game.output = *output;
  game.mask = state / "rink_mask_0.png";
  if (auto loaded = hm::stitching::load_field_mask(directory.string(), game.output); !loaded.ok())
    return loaded.status();
  return game;
}

// The caps every bin of the three takes: the panorama, packed, in device memory.
inline GstCaps* PanoramaCaps() {
  GstCaps* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "RGBA",
      "width",
      G_TYPE_INT,
      kWidth,
      "height",
      G_TYPE_INT,
      kHeight,
      "framerate",
      GST_TYPE_FRACTION,
      30,
      1,
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  return caps;
}

// Gives `buffer` the metadata of one stitched frame of the game: a batch of one frame the size of the
// panorama that names the game's stitched output. Returns the frame.
inline NvDsFrameMeta* AddFrame(const Game& game, unsigned number, GstBuffer* buffer) {
  GST_BUFFER_PTS(buffer) = gst_util_uint64_scale(number, GST_SECOND, 30);
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  // What a copy of the batch is made for: a stage that makes a buffer of its own copies the batch.
  batch->max_frames_in_batch = 1;
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->base_meta.batch_meta = batch;
  frame->batch_id = frame->pad_index = 0;
  frame->source_id = 0;
  frame->frame_num = number;
  frame->buf_pts = GST_BUFFER_PTS(buffer);
  frame->num_surfaces_per_frame = 1;
  frame->pipeline_width = frame->source_frame_width = kWidth;
  frame->pipeline_height = frame->source_frame_height = kHeight;
  nvds_add_frame_meta_to_batch(batch, frame);
  g_assert_true(hm::stitching::add_stitched_output_generation_meta(frame, game.output, {}, {}, game.calibration));
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  g_assert_nonnull(meta);
  meta->meta_type = NVDS_BATCH_GST_META;
  return frame;
}

inline NvDsFrameMeta* FrameOf(GstBuffer* buffer) {
  NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(buffer);
  return batch && batch->frame_meta_list ? static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data) : nullptr;
}

// The two ends of a graph of bins: a pad that feeds the first bin's `sink`, and one behind the last
// bin's `src` that keeps every buffer and notes every event that reaches it.
struct Ends {
  GstPad* feeder = nullptr;
  GstPad* receiver = nullptr;
  std::vector<GstBuffer*> received;
  std::vector<GstEventType> events;

  Ends() = default;
  Ends(const Ends&) = delete;
  Ends& operator=(const Ends&) = delete;
  ~Ends() {
    Forget();
    for (GstPad* pad : {feeder, receiver}) {
      if (!pad)
        continue;
      gst_pad_set_active(pad, FALSE);
      gst_object_unref(pad);
    }
  }
  // Lets go of the buffers kept so far.
  void Forget() {
    for (GstBuffer* buffer : received)
      gst_buffer_unref(buffer);
    received.clear();
  }
  // Stands at both ends of a graph whose first element is `first` and whose last is `last`, and opens
  // the stream: its start, the panorama's caps and a segment. False where a pad does not link or an
  // event is refused.
  bool Open(GstElement* first, GstElement* last) {
    feeder = gst_pad_new("src", GST_PAD_SRC);
    receiver = gst_pad_new("sink", GST_PAD_SINK);
    gst_pad_set_element_private(receiver, this);
    gst_pad_set_chain_function(receiver, Keep);
    gst_pad_set_event_function(receiver, Note);
    GstPad* in = gst_element_get_static_pad(first, "sink");
    GstPad* out = gst_element_get_static_pad(last, "src");
    bool open = in && out && gst_pad_set_active(receiver, TRUE) && gst_pad_set_active(feeder, TRUE) &&
        gst_pad_link(feeder, in) == GST_PAD_LINK_OK && gst_pad_link(out, receiver) == GST_PAD_LINK_OK;
    if (in)
      gst_object_unref(in);
    if (out)
      gst_object_unref(out);
    if (!open)
      return false;
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    GstCaps* caps = PanoramaCaps();
    open = gst_pad_push_event(feeder, gst_event_new_stream_start("bins-test")) &&
        gst_pad_push_event(feeder, gst_event_new_caps(caps)) &&
        gst_pad_push_event(feeder, gst_event_new_segment(&segment));
    gst_caps_unref(caps);
    return open;
  }
  // Pushes one buffer through the graph, on this thread.
  GstFlowReturn Push(GstBuffer* buffer) {
    return gst_pad_push(feeder, buffer);
  }

 private:
  static GstFlowReturn Keep(GstPad* pad, GstObject*, GstBuffer* buffer) {
    static_cast<Ends*>(gst_pad_get_element_private(pad))->received.push_back(buffer);
    return GST_FLOW_OK;
  }
  static gboolean Note(GstPad* pad, GstObject*, GstEvent* event) {
    static_cast<Ends*>(gst_pad_get_element_private(pad))->events.push_back(GST_EVENT_TYPE(event));
    gst_event_unref(event);
    return TRUE;
  }
};

// A pipeline of bins, added and linked in their order as the application adds and links them, between the
// test's two ends, and playing.
struct Graph {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  Ends ends;
  bool open = false;

  explicit Graph(const std::vector<GstElement*>& bins) {
    bool linked = true;
    for (GstElement* bin : bins)
      linked = gst_bin_add(GST_BIN(pipeline), bin) && linked;
    for (size_t index = 1; index < bins.size(); ++index)
      linked = gst_element_link(bins[index - 1], bins[index]) && linked;
    open = linked && gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS &&
        ends.Open(bins.front(), bins.back());
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    ends.Forget();
    gst_object_unref(pipeline);
  }
};

// A stand-in for the detector's element. Every buffer passes through it unchanged but for what `work`
// does to it first: a test sets that to what a detector does to a frame.
struct StandInDetector {
  GstElement element;
  GstPad* sink;
  GstPad* src;
  std::function<void(GstBuffer*)>* work;
};
struct StandInDetectorClass {
  GstElementClass parent_class;
};
G_DEFINE_TYPE(StandInDetector, stand_in_detector, GST_TYPE_ELEMENT)

inline void stand_in_detector_finalize(GObject* object) {
  delete reinterpret_cast<StandInDetector*>(object)->work;
  G_OBJECT_CLASS(stand_in_detector_parent_class)->finalize(object);
}

void stand_in_detector_class_init(StandInDetectorClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = stand_in_detector_finalize;
}

inline GstFlowReturn stand_in_detector_chain(GstPad*, GstObject* parent, GstBuffer* buffer) {
  auto* detector = reinterpret_cast<StandInDetector*>(parent);
  if (*detector->work)
    (*detector->work)(buffer);
  return gst_pad_push(detector->src, buffer);
}

void stand_in_detector_init(StandInDetector* self) {
  static GstStaticPadTemplate sink_template =
      GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  static GstStaticPadTemplate src_template =
      GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  self->work = new std::function<void(GstBuffer*)>();
  self->sink = gst_pad_new_from_static_template(&sink_template, "sink");
  self->src = gst_pad_new_from_static_template(&src_template, "src");
  gst_pad_set_chain_function(self->sink, stand_in_detector_chain);
  GST_PAD_SET_PROXY_CAPS(self->sink);
  GST_PAD_SET_PROXY_CAPS(self->src);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
}

inline GstElement* NewStandInDetector(std::function<void(GstBuffer*)> work = {}) {
  auto* detector = reinterpret_cast<StandInDetector*>(g_object_new(stand_in_detector_get_type(), nullptr));
  *detector->work = std::move(work);
  return GST_ELEMENT(detector);
}

// The first error on a pipeline's bus, as text; empty where there is none.
inline std::string BusError(GstElement* pipeline) {
  GstBus* bus = gst_element_get_bus(pipeline);
  GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
  std::string text;
  if (message) {
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    text = error ? error->message : "an error without words";
    g_clear_error(&error);
    gst_message_unref(message);
  }
  gst_object_unref(bus);
  return text;
}

} // namespace bins_test
