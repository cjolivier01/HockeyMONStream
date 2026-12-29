// The stereo source element (program/VaStereoSourceElement.h) before the application's own stitcher bin
// (create_hmstitcher_bin), the batch demux and a sink that discards, on the device: the graph a stitched
// playback of the one application is made of, without the application. Synthetic cameras of one size
// and of two, a synthetic saved calibration for each, stitched at ten bits and at eight. The stitcher's
// section is the text the configurator writes for such a launch, read by the application's parser.
//
// What it holds:
// - every pair the source takes comes out as a stitched frame, the recording's last among them, where the
//   source is told how many have reached the sink: the stitcher hands a camera's end on while it still
//   works on that camera's last frames, the demux ends the camera's pad with it, and a source that queued
//   its end behind its last pair would lose them there (the test prints how many arrive without the
//   count);
// - every stitched frame is of the pair of its number and carries that pair's time, as its buffer's
//   timestamp and as its frame's, whichever camera's frame the stitcher names it by;
// - a source that was given a number of pairs gives that many stitched frames and none after them, and
//   a finish ends the stream behind them;
// - a source that is finished before it has handed a pair on, by a finish or by an end-of-stream event,
//   gives one stitched frame and the end, and the graph goes down in order (unit 29: a stop before the
//   first pair, at a launch or behind a seek);
// - a graph with pairs inside the stitcher stops at once and gives every surface back;
// - the converter the bin puts before the stitcher where the cameras are not said to be converted on
//   their own pads (`hmstitcher_conv0`, here AMD's `dsxvideoconvert`) passes the mux's batch through,
//   with a pool bound and without, and the stitched frames are those of a graph without it. The sources'
//   side says of every camera that it is converted on its own pad, which it is, and the bin then has no
//   such converter;
// - whether the device is an integrated one (BackendIdentity.h), asked where no launch is configured, is
//   what HIP says of the device, and what the host knows of its card where the runner says it.
// docs/gpu-backend-one-application-plan.md, units 24, 25c and 29.
#include <gst/base/gstbasetransform.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/stitching/HomographyMaps.h"
#include "src/apps/hstream-cli/BackendIdentity.h"

// The application's parser of the stitcher's section (deepstream_app_config_parser_yaml.cpp).
gboolean parse_hmstitcher_yaml(HmStitcherConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

namespace {
namespace fs = std::filesystem;
using hm::program::VaStereoPairLimit;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using namespace std::chrono_literals;

// Both cameras play 25 frames a second, twelve frames each; the left one is 384 by 192.
constexpr GstClockTime kFrame = 40 * GST_MSECOND;
constexpr unsigned kPairs = 12;
constexpr int kLeftLuma = 72, kRightLuma = 135;

long checks = 0;
int failures = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

// What GStreamer logs as an error while a graph runs: an element that refuses its caps says why there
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

bool Logged(const std::string& words) {
  std::lock_guard lock(logged_mutex);
  for (const auto& line : logged)
    if (line.find(words) != std::string::npos)
      return true;
  return false;
}

// Two cameras and the saved calibration of a game of theirs.
struct Cameras {
  const char* name;
  fs::path left, right, game;
  int right_width, right_height;
  // Where the right camera's corner lies in the left one's picture, and the canvas of the two.
  int across, down, canvas_width, canvas_height;
};

// A saved calibration with a known translation, as SavedStitcherTestGame.h writes one for its own sizes:
// each camera has a strip of the canvas to itself.
void WriteGame(const Cameras& cameras) {
  const auto state = cameras.game / "_hockeymon";
  fs::create_directories(state);
  const cv::Mat left(192, 384, CV_8UC3, cv::Scalar(30, 90, 170));
  const cv::Mat right(cameras.right_height, cameras.right_width, CV_8UC3, cv::Scalar(90, 50, 70));
  hm::media::test::Check(
      cv::imwrite((state / "left.png").string(), left) && cv::imwrite((state / "right.png").string(), right),
      "Could not write the calibration's stills");
  // A saved project comes before its maps.
  for (const auto* name : {"hm_project.pto", "autooptimiser_out.pto"}) {
    std::ofstream project(state / name);
    project << "p f0 w" << cameras.canvas_width << " h" << cameras.canvas_height << "\n";
  }
  std::vector<hm::stitching::FeatureMatch> matches;
  for (float y = 8; y + 8 < std::min(192 - cameras.down, cameras.right_height); y += 20)
    for (float x = 8; x + 8 < std::min(384 - cameras.across, cameras.right_width); x += 25)
      matches.push_back({{x + cameras.across, y + cameras.down}, {x, y}, 1.0f});
  const auto maps = hm::stitching::CreateOpenCvMappingFiles(
      state, left, right, matches, hm::stitching::MappingBackend::kOpenCvAffineRansac);
  hm::media::test::Check(maps.ok(), maps.status().ToString());
  hm::media::test::Check(
      int(maps->canvas_width) == cameras.canvas_width && int(maps->canvas_height) == cameras.canvas_height,
      "The calibration's canvas is not the one the test expects");
  // Version two takes each camera's calibration size from its saved still.
  std::ofstream(state / "stitching_canvas_provenance")
      << "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=" << cameras.canvas_width
      << "\nsource-canvas-height=" << cameras.canvas_height << "\ncanvas-width=" << cameras.canvas_width
      << "\ncanvas-height=" << cameras.canvas_height
      << "\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n";
}

// How one graph is made.
struct Case {
  bool ten_bit = true;
  // What the bin is told of the cameras: converted on their own pads, and so no converter of its own.
  bool converted_on_their_pads = true;
  // The section's `pre-converter-output-buffers`; none where zero.
  unsigned converter_buffers = 0;
  // The frames the left camera starts ahead by. The stitcher is given the same offset in nanoseconds, as
  // the configurator gives both, and names its frame by the camera with the smaller one.
  unsigned left_ahead = 0;
  // The source is told how many stitched frames have reached the sink.
  bool counted = true;
};

VaStereoSourceSettings Settings(const Cameras& cameras, bool ten_bit) {
  VaStereoSourceSettings settings{};
  settings.cameras[0] = {{cameras.left}, {}, hm::gpu::VaVideoCodec::kHevc, 384, 192, 25, 1};
  settings.cameras[1] = {
      {cameras.right}, {}, hm::gpu::VaVideoCodec::kHevc, cameras.right_width, cameras.right_height, 25, 1};
  settings.gpu_id = 0;
  settings.decoded_format = ten_bit ? GST_VIDEO_FORMAT_P010_10LE : GST_VIDEO_FORMAT_NV12;
  settings.queued_pairs = 2;
  settings.reader_pool_frames = 8;
  settings.operation_timeout = 10 * GST_SECOND;
  settings.cancellation_poll = GST_MSECOND;
  return settings;
}

// The stitcher's section as the configurator writes it for a stitched playback of a game whose
// calibration is saved (the keys of a captured document, with this game, its canvas and a seam that
// blends nothing, so that a camera's own strip has the camera's colour). The frame-pair metadata is the
// test's: it names the two camera frames of each stitched one.
std::string Section(const Cameras& cameras, const Case& made) {
  std::string text = "enable: 1\nplugin-type: hmstitcher\nconfig-file: '" + cameras.game.string() +
      "'\ngpu-id: 0\nnvbuf-memory-type: 0\nnum-batch-buffers: 1\nnum-output-buffers: 2\noutput-width: " +
      std::to_string(cameras.canvas_width) + "\noutput-height: " + std::to_string(cameras.canvas_height) +
      "\none-pass-mode: 1\nleft-frame-offset-ns: '" + std::to_string(made.left_ahead * kFrame) +
      "'\nright-frame-offset-ns: '0'\nshow: 0\nforce-scoreboard-config: 0\ncalibration-frame-count: 4\n"
      "stitch-auto-adjust-exposure: 0\nstitch-compute-precision: fp32\nblend-mode: gpu-hard-seam\n"
      "blend-feather-fraction: 0.05\ncanvas-renderer: native\nuse-cuda-pano-n: 0\n";
  if (made.converter_buffers)
    text += "pre-converter-output-buffers: " + std::to_string(made.converter_buffers) + "\n";
  text += std::string("properties: {exposure: 0, high-bit-depth: ") + (made.ten_bit ? "1" : "0") +
      ", output-pool-extra-buffers: 0, shadow-lift: 0, shadow-lift-black-point: 0}\n"
      "private-properties: {calibrate-field-mask: 0, calibration-run-generation: '', "
      "require-decoded-frame-sequence-meta: 1, emit-frame-pair-meta: 1}\n";
  return text;
}

// The green a camera's picture shows for a luma code: the cameras are limited-range BT.2020 with fixed
// chroma, and green does not clip for the codes the recordings use.
int Green(int luma) {
  const double kr = .2627, kb = .0593, kg = 1 - kr - kb;
  return std::lround(
      (luma - 16) * 255.0 / 219 - 2 * kb * (1 - kb) / kg * (97 - 128) * 255 / 224 -
      2 * kr * (1 - kr) / kg * (192 - 128) * 255 / 224);
}

struct Stitched {
  // The buffer's own timestamp, and the time its frame carries.
  GstClockTime time = GST_CLOCK_TIME_NONE, frame_time = GST_CLOCK_TIME_NONE;
  unsigned frames = 0, source = 99, batch = 99;
  // The two camera frames it was stitched from.
  bool paired = false;
  uint64_t left_sequence = 0, right_sequence = 0;
  GstClockTime left_source = GST_CLOCK_TIME_NONE, right_source = GST_CLOCK_TIME_NONE;
  unsigned width = 0, height = 0;
  int format = -1;
  // The green of a pixel in each camera's own strip.
  int left_green = -1, right_green = -1;
};

// One source before the stitcher's bin, the demux and a sink that discards and can be held.
struct Graph {
  const Cameras& cameras;
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* element = nullptr;
  GstElement* demux = gst_element_factory_make("hstreambatchdemux", "demuxer");
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  std::unique_ptr<HmStitcherConfig> config = std::make_unique<HmStitcherConfig>();
  HmStitcherBin bin;
  bool made = false;
  std::mutex mutex;
  std::condition_variable changed;
  std::vector<Stitched> stitched;
  bool hold = false, end_at_sink = false;

  Graph(const Cameras& of, const Case& how) : cameras(of) {
    auto settings = Settings(cameras, how.ten_bit);
    if (how.counted)
      settings.pairs_out = [this] { return uint64_t(Arrived()); };
    auto source = VaStereoSourceElement::Create(settings);
    Expect(source.ok(), "the source: " + source.status().ToString());
    element = source.ok() ? *source : gst_bin_new(nullptr);
    Expect(VaStereoSourceElement::Position(element, 0, {double(how.left_ahead), 0}).ok(), "the cameras' offsets");
    Expect(
        parse_hmstitcher_yaml(config.get(), YAML::Load(Section(cameras, how)), "/"), "the stitcher's section parses");
    const bool built =
        create_hmstitcher_bin(config.get(), &bin, /*lossless_nvstreammux=*/TRUE, how.converted_on_their_pads);
    Expect(built, "the application's stitcher bin");
    Expect(demux && sink, "the batch demux and the sink");
    if (!source.ok() || !built || !demux || !sink)
      return;
    Expect(
        (bin.pre_conv == nullptr) == how.converted_on_their_pads,
        "the bin has a converter of its own exactly where the cameras are not converted on their pads");
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(pipeline), element, bin.bin, demux, sink, nullptr);
    GstPad* picture = gst_element_request_pad_simple(demux, "src_0");
    GstPad* input = gst_element_get_static_pad(sink, "sink");
    made = gst_element_link(element, bin.bin) && gst_element_link(bin.bin, demux) && picture && input &&
        gst_pad_link(picture, input) == GST_PAD_LINK_OK;
    Expect(made, "the source feeds the stitcher's bin, the demux and the sink");
    if (input)
      gst_pad_add_probe(
          input,
          GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
          AtSink,
          this,
          nullptr);
    if (picture)
      gst_object_unref(picture);
    if (input)
      gst_object_unref(input);
  }
  ~Graph() {
    Release();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }

  static GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Graph*>(data);
    std::unique_lock lock(self.mutex);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
        self.end_at_sink = true;
      self.changed.notify_all();
      return GST_PAD_PROBE_OK;
    }
    GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    Stitched picture;
    picture.time = GST_BUFFER_PTS(buffer);
    auto* meta = gst_buffer_get_nvds_batch_meta(buffer);
    GstMapInfo map = GST_MAP_INFO_INIT;
    if (meta && meta->frame_meta_list && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
      picture.frames = meta->num_frames_in_batch;
      const auto* frame = static_cast<const NvDsFrameMeta*>(meta->frame_meta_list->data);
      picture.frame_time = frame->buf_pts;
      picture.source = frame->source_id;
      picture.batch = frame->batch_id;
      if (const auto pair = hm::stitching_frame_pair(frame)) {
        picture.paired = true;
        picture.left_sequence = pair->left.sequence;
        picture.right_sequence = pair->right.sequence;
        picture.left_source = pair->left.source_pts;
        picture.right_source = pair->right.source_pts;
      }
      const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
      if (map.size == sizeof(NvBufSurface) && surface->numFilled == 1 && frame->batch_id == 0) {
        const auto& image = surface->surfaceList[0];
        picture.width = image.width;
        picture.height = image.height;
        picture.format = image.colorFormat;
        if (image.dataPtr && image.colorFormat == NVBUF_COLOR_FORMAT_RGBA && image.width > 16 && image.height > 110) {
          const auto* row = static_cast<const uint8_t*>(image.dataPtr) + 110 * image.pitch;
          std::array<uint8_t, 4> pixel{};
          if (hipMemcpy(pixel.data(), row + 4 * 8, pixel.size(), hipMemcpyDeviceToHost) == hipSuccess)
            picture.left_green = pixel[1];
          if (hipMemcpy(pixel.data(), row + 4 * (image.width - 8), pixel.size(), hipMemcpyDeviceToHost) == hipSuccess)
            picture.right_green = pixel[1];
        }
      }
      gst_buffer_unmap(buffer, &map);
    }
    self.stitched.push_back(picture);
    self.changed.notify_all();
    // A held sink keeps the picture it was given, and with it the graph before it.
    self.changed.wait_for(lock, 30s, [&] { return !self.hold; });
    return GST_PAD_PROBE_OK;
  }

  void Hold() {
    std::lock_guard lock(mutex);
    hold = true;
  }
  void Release() {
    {
      std::lock_guard lock(mutex);
      hold = false;
    }
    changed.notify_all();
  }
  bool Play() {
    return made && gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
  }
  size_t Arrived() {
    std::lock_guard lock(mutex);
    return stitched.size();
  }
  bool EndAtSink() {
    std::lock_guard lock(mutex);
    return end_at_sink;
  }
  static std::string Text(GstMessage* message) {
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    std::string text = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (error ? error->message : "") +
        " | " + (debug ? debug : "");
    g_clear_error(&error);
    g_free(debug);
    return text;
  }
  // Whether the stream ended at the sink and on the bus within `wait`, with no error before it.
  bool Ends(std::chrono::milliseconds wait = 20s) {
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus, wait.count() * GST_MSECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message && !ended)
      std::cout << "the graph failed: " << Text(message) << std::endl;
    if (message)
      gst_message_unref(message);
    return ended && EndAtSink();
  }
  // Whether nothing ends or fails within `wait`.
  bool Quiet(std::chrono::milliseconds wait) {
    GstMessage* message = gst_bus_timed_pop_filtered(
        bus, wait.count() * GST_MSECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    if (!message)
      return !EndAtSink();
    std::cout << "not quiet: " << (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS ? "an end" : Text(message))
              << std::endl;
    gst_message_unref(message);
    return false;
  }
  // The first error of the graph, as its text; nothing where none comes within `wait`.
  std::string Error(std::chrono::milliseconds wait = 20s) {
    GstMessage* message = gst_bus_timed_pop_filtered(bus, wait.count() * GST_MSECOND, GST_MESSAGE_ERROR);
    if (!message)
      return {};
    std::string text = Text(message);
    gst_message_unref(message);
    return text;
  }
  bool Until(const std::function<bool()>& holds, std::chrono::milliseconds wait = 20s) {
    const auto deadline = std::chrono::steady_clock::now() + wait;
    while (!holds()) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(5ms);
    }
    return true;
  }
  // Waits until the source has taken no further pair for a fifth of a second: the graph is full.
  uint64_t Full() {
    uint64_t taken = VaStereoSourceElement::Pairs(element);
    for (int quiet = 0; quiet < 4;) {
      std::this_thread::sleep_for(50ms);
      const uint64_t now = VaStereoSourceElement::Pairs(element);
      quiet = now == taken ? quiet + 1 : 0;
      taken = now;
    }
    return taken;
  }
  // How long the stop takes, in milliseconds.
  long Stop() {
    const auto began = std::chrono::steady_clock::now();
    Release();
    gst_element_set_state(pipeline, GST_STATE_NULL);
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count();
  }
};

std::string Name(const Cameras& cameras, const Case& how) {
  return std::string(cameras.name) + (how.ten_bit ? ", ten bits" : ", eight bits") +
      (how.converted_on_their_pads
           ? ""
           : ", the bin's converter with " + std::to_string(how.converter_buffers) + " buffers") +
      (how.left_ahead ? ", the left camera " + std::to_string(how.left_ahead) + " ahead" : "") + ": ";
}

// A playback to the recording's end: every stitched frame is the pair of its number. `also` is asked of
// the graph once its stream has ended, while the graph stands.
void TestPlays(
    const Cameras& cameras,
    const Case& how,
    const std::function<void(Graph&, const std::string&)>& also = {}) {
  const std::string name = Name(cameras, how);
  const auto live = hm_dsbase_live_surfaces();
  const auto copies = hm_dsbase_descriptor_copies();
  {
    Graph graph(cameras, how);
    Expect(graph.Play() && graph.Ends(), name + "the stream ends at the recording's end");
    if (also)
      also(graph, name);
    const auto first = VaStereoSourceElement::FirstPairTime(graph.element);
    Expect(first && *first == 0, name + "the first pair's time is the start");
    std::lock_guard lock(graph.mutex);
    const unsigned pairs = kPairs - how.left_ahead;
    Expect(graph.stitched.size() == pairs, name + std::to_string(graph.stitched.size()) + " stitched frames");
    bool timed = true, single = true, paired = true, sized = true, coloured = true;
    for (size_t at = 0; at < graph.stitched.size(); ++at) {
      const auto& picture = graph.stitched[at];
      timed &= picture.time == at * kFrame && picture.frame_time == at * kFrame;
      single &= picture.frames == 1 && picture.source == 0 && picture.batch == 0;
      paired &= picture.paired && picture.left_sequence == at && picture.right_sequence == at &&
          picture.left_source == (at + how.left_ahead) * kFrame && picture.right_source == at * kFrame;
      sized &= int(picture.width) == cameras.canvas_width && int(picture.height) == cameras.canvas_height &&
          picture.format == NVBUF_COLOR_FORMAT_RGBA;
      coloured &= std::abs(picture.left_green - Green(kLeftLuma + 6 * int((at + how.left_ahead) % 8))) <= 4 &&
          std::abs(picture.right_green - Green(kRightLuma + 6 * int(at % 8))) <= 4;
      if (at < 2 || at + 1 == graph.stitched.size())
        std::cout << name << "frame " << at << " at " << picture.time << " (its frame's " << picture.frame_time
                  << "), of the cameras' frames at " << picture.left_source << " and " << picture.right_source << ", "
                  << picture.width << "x" << picture.height << ", greens " << picture.left_green << " and "
                  << picture.right_green << std::endl;
    }
    Expect(timed, name + "each stitched frame carries its pair's time, on its buffer and on its frame");
    Expect(single, name + "each batch after the stitcher is one frame of source 0");
    Expect(paired, name + "each stitched frame is of the two cameras' frames of its pair");
    Expect(sized, name + "each stitched frame is the calibration's canvas, in eight-bit RGBA");
    Expect(coloured, name + "each camera's strip shows that camera's frame of the pair");
    std::cout << name << "descriptor copies " << hm_dsbase_descriptor_copies() - copies
              << ", surfaces alive at the end " << hm_dsbase_live_surfaces() - live << std::endl;
  }
  Expect(hm_dsbase_live_surfaces() == live, name + "every surface of the graph is back");
}

// The caps a pad of `element` has now, as caps and as text; nothing where it has none.
GstCaps* CapsAt(GstElement* element, const char* pad_name) {
  GstPad* pad = element ? gst_element_get_static_pad(element, pad_name) : nullptr;
  GstCaps* caps = pad ? gst_pad_get_current_caps(pad) : nullptr;
  if (pad)
    gst_object_unref(pad);
  return caps;
}

std::string Said(const GstCaps* caps) {
  if (!caps)
    return "none";
  gchar* text = gst_caps_to_string(caps);
  std::string said = text ? text : "";
  g_free(text);
  return said;
}

// Whether `output` is `input` once `input` names the two fields the converter writes into every output
// caps of its own, `interlace-mode` and `block-linear`, each with what a picture's caps mean without it
// (hip/PassThroughCaps.h).
bool OnePictureButForTheConvertersFields(const GstCaps* input, const GstCaps* output) {
  if (!input || !output || !gst_caps_is_fixed(input) || !gst_caps_is_fixed(output))
    return false;
  GstCaps* named = gst_caps_copy(input);
  GstStructure* fields = gst_caps_get_structure(named, 0);
  if (!gst_structure_has_field(fields, "interlace-mode"))
    gst_structure_set(fields, "interlace-mode", G_TYPE_STRING, "progressive", nullptr);
  if (!gst_structure_has_field(fields, "block-linear"))
    gst_structure_set(fields, "block-linear", G_TYPE_BOOLEAN, FALSE, nullptr);
  const bool same = gst_caps_is_equal(named, output);
  gst_caps_unref(named);
  return same;
}

// The converter the bin puts before the stitcher where the cameras are not said to be converted on their
// pads: AMD's. The cameras are converted on their pads all the same, inside the source, so the mux's
// batch is already the picture the stitcher takes. The caps the mux says for it are not the caps the
// converter gives the stitcher: they leave out `interlace-mode`, which the converter writes into every
// output caps of its own. The two say one picture all the same
// (gst-dsxvideoconvert/hip/PassThroughCaps.h), and the converter has nothing to do to it. It passes every
// batch through as it is, asks for no colorimetry, of which the mux's batch names none, and makes no pool,
// with the pool bound a section's `pre-converter-output-buffers` gives it and without one. The graph
// plays to the recording's end, and its stitched frames are what a graph without that converter gives.
void TestTheBinsConverter(const Cameras& cameras, bool ten_bit, unsigned buffers) {
  Case how;
  how.ten_bit = ten_bit;
  how.converted_on_their_pads = false;
  how.converter_buffers = buffers;
  {
    std::lock_guard lock(logged_mutex);
    logged.clear();
  }
  TestPlays(cameras, how, [](Graph& graph, const std::string& name) {
    GstElement* converter = graph.bin.pre_conv;
    const auto* factory = converter ? gst_element_get_factory(converter) : nullptr;
    Expect(
        factory && std::string(GST_OBJECT_NAME(factory)) == hm::deepstream::kDsxVideoConvertElement,
        name + "the bin's converter is AMD's");
    GstCaps* taken = CapsAt(converter, "sink");
    GstCaps* given = CapsAt(converter, "src");
    std::cout << name << "the converter's sink caps: " << Said(taken) << std::endl;
    std::cout << name << "the converter's src caps:  " << Said(given) << std::endl;
    Expect(
        taken && given && !gst_caps_is_equal(taken, given) && OnePictureButForTheConvertersFields(taken, given),
        name + "the mux's caps and the caps the converter gives the stitcher are other caps and one picture's: " +
            Said(taken) + " | " + Said(given));
    Expect(
        converter && GST_IS_BASE_TRANSFORM(converter) &&
            gst_base_transform_is_passthrough(GST_BASE_TRANSFORM(converter)),
        name + "the converter passes the mux's batch through");
    Expect(!Logged("converter configuration failed"), name + "the converter refuses nothing");
    if (taken)
      gst_caps_unref(taken);
    if (given)
      gst_caps_unref(given);
  });
}

// What the count is for: a source that queues its end behind its last pair. The stream ends, and how
// many of the twelve stitched frames arrive before the camera's end depends on how far the stitcher
// was: the number is printed, and nothing is held of it but that it is no more than twelve.
void TestWithoutTheCount(const Cameras& cameras) {
  Case how;
  how.counted = false;
  const std::string name = std::string(cameras.name) + ", a source that is not told what reached the sink: ";
  Graph graph(cameras, how);
  Expect(graph.Play() && graph.Ends(), name + "the stream ends");
  Expect(graph.Arrived() <= kPairs, name + "no more than the pairs taken arrive");
  std::cout << name << graph.Arrived() << " of " << VaStereoSourceElement::Pairs(graph.element)
            << " pairs taken came out as stitched frames" << std::endl;
}

// A number of pairs: that many stitched frames and none after them, and a finish ends the stream.
void TestBound(const Cameras& cameras) {
  const std::string name = std::string(cameras.name) + ", five pairs: ";
  Graph graph(cameras, {});
  Expect(VaStereoSourceElement::BoundPairs(graph.element, 5).ok(), name + "the bound is taken");
  Expect(graph.Play() && graph.Until([&] { return graph.Arrived() == 5; }), name + "five stitched frames arrive");
  Expect(graph.Quiet(400ms) && graph.Arrived() == 5, name + "none follows them, and the stream does not end");
  Expect(
      VaStereoSourceElement::Limit(graph.element) == VaStereoPairLimit::kDelivered && graph.Full() == 5,
      name + "the source reads delivered and takes no further pair");
  VaStereoSourceElement::Finish(graph.element, 10 * GST_SECOND);
  Expect(graph.Ends() && graph.Arrived() == 5, name + "a finish ends the stream behind the five");
}

// A stop before the first pair: the source is finished, or sent an end-of-stream event, before it has
// handed a pair on. It hands its first pair on and ends the stream behind it, so the stitcher's stage has
// had a picture before its end: one stitched frame, the stream's end at the sink and on the bus, and the
// graph goes down in order. The stage starts the thread that an end waits for at its first CAPS: an end
// with no pair before it stood at the stage, and the graph's stop behind it.
void TestFinishedBeforeItsFirstPair(const Cameras& cameras) {
  const auto live = hm_dsbase_live_surfaces();
  for (const bool by_event : {false, true}) {
    const std::string name = std::string(cameras.name) +
        (by_event ? ", an end-of-stream event before the first pair: " : ", finished before its first pair: ");
    Graph graph(cameras, {});
    Expect(VaStereoSourceElement::Hold(graph.element, true, 0), name + "a hold before the start");
    Expect(graph.Play(), name + "the graph plays");
    Expect(
        graph.Quiet(300ms) && graph.Arrived() == 0 && VaStereoSourceElement::Pairs(graph.element) == 0,
        name + "a held source hands no pair on, and nothing is stitched");
    if (by_event)
      Expect(gst_element_send_event(graph.pipeline, gst_event_new_eos()), name + "the event is taken");
    else
      VaStereoSourceElement::Finish(graph.element, 10 * GST_SECOND);
    Expect(graph.Ends(), name + "the stream ends at the sink and on the bus");
    {
      std::lock_guard lock(graph.mutex);
      Expect(
          graph.stitched.size() == 1 && VaStereoSourceElement::Pairs(graph.element) == 1,
          name + "one pair, and one stitched frame: " + std::to_string(graph.stitched.size()));
      Expect(
          graph.stitched.size() == 1 && graph.stitched[0].time == 0 && graph.stitched[0].frame_time == 0 &&
              graph.stitched[0].paired && graph.stitched[0].left_sequence == 0 && graph.stitched[0].left_source == 0,
          name + "the stitched frame is the first pair's");
    }
    Expect(graph.Stop() < 5000, name + "the graph goes down in order, at once");
  }
  Expect(
      hm_dsbase_live_surfaces() == live,
      std::string(cameras.name) + ", finished before its first pair: every surface of the graphs is back");
}

// A stop with pairs inside the stitcher and its sink held.
void TestStops(const Cameras& cameras) {
  const std::string name = std::string(cameras.name) + ", a stop: ";
  const auto live = hm_dsbase_live_surfaces();
  {
    Graph graph(cameras, {});
    graph.Hold();
    Expect(
        graph.Play() && graph.Until([&] { return graph.Arrived() == 1; }),
        name + "the first stitched frame reaches the held sink");
    const auto taken = graph.Full();
    Expect(taken > 1 && taken < kPairs, name + "pairs wait inside the graph: " + std::to_string(taken) + " taken");
    Expect(graph.Stop() < 5000, name + "a playing graph with pairs inside the stitcher stops at once");
  }
  Expect(hm_dsbase_live_surfaces() == live, name + "every surface of the stopped graph is back");
}

int Run(const std::array<Cameras, 2>& all) {
  for (const auto& cameras : all) {
    for (const bool ten_bit : {true, false}) {
      Case how;
      how.ten_bit = ten_bit;
      TestPlays(cameras, how);
    }
    Case ahead;
    ahead.left_ahead = 2;
    TestPlays(cameras, ahead);
    TestBound(cameras);
    TestFinishedBeforeItsFirstPair(cameras);
    TestStops(cameras);
    TestWithoutTheCount(cameras);
  }
  // The bin's own converter takes one size for both cameras, so only cameras of one size reach it.
  for (const bool ten_bit : {true, false})
    for (const unsigned buffers : {0u, 1u})
      TestTheBinsConverter(all[0], ten_bit, buffers);
  return failures ? 1 : 0;
}

// Whether the device is an integrated one, asked where no launch is configured: what HIP says of the device
// this thread's work runs on. HSTREAM_AMD_TEST_INTEGRATED, where the host's runner gives it, is what the
// host knows of its card: 1 for a processor's own graphics, 0 for a card.
void TestTheDevicesKind() {
  int device = -1;
  hipDeviceProp_t properties{};
  const bool described =
      hipGetDevice(&device) == hipSuccess && hipGetDeviceProperties(&properties, device) == hipSuccess;
  Expect(described, "HIP names this thread's device and describes it");
  const bool answered = hm::application::DeviceIsIntegrated();
  Expect(described && answered == (properties.integrated != 0), "the device is integrated or not as HIP says");
  if (const char* host = std::getenv("HSTREAM_AMD_TEST_INTEGRATED"); host && *host)
    Expect(answered == (std::string(host) == "1"), std::string("the device is what its host knows it as: ") + host);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  gst_debug_set_default_threshold(GST_LEVEL_ERROR);
  gst_debug_add_log_function(OnLog, nullptr, nullptr);
  if (const auto plugins = hm::program::LoadAmdGraphPlugins(); !plugins.ok()) {
    std::cout << "FAILED: " << plugins.ToString() << std::endl;
    return 1;
  }
  if (!register_hstream_batch_demux()) {
    std::cout << "FAILED: the batch demux does not register" << std::endl;
    return 1;
  }
  // The name the application gives its converter on AMD, whichever of the two names its document saved.
  if (!hm::deepstream::set_video_converter_element_name(hm::deepstream::kDsxVideoConvertElement)) {
    std::cout << "FAILED: the converter's name is not taken" << std::endl;
    return 1;
  }
  int result = 1;
  try {
    hm::media::test::Directory directory;
    std::array<Cameras, 2> all{{
        {"cameras of one size",
         directory.path / "left.mp4",
         directory.path / "right equal.mp4",
         directory.path / "equal",
         384,
         192,
         256,
         0,
         640,
         192},
        {"cameras of two sizes",
         directory.path / "left.mp4",
         directory.path / "right small.mp4",
         directory.path / "mixed",
         256,
         128,
         192,
         32,
         448,
         192},
    }};
    hm::gpu::test::WriteMain10Camera(all[0].left, 384, 192, 25, kPairs, kLeftLuma);
    for (const auto& cameras : all) {
      hm::gpu::test::WriteMain10Camera(
          cameras.right, cameras.right_width, cameras.right_height, 25, kPairs, kRightLuma);
      WriteGame(cameras);
    }
    TestTheDevicesKind();
    result = hm::gpu::va_import_testing::UnderEachMode([&] { return Run(all); });
  } catch (const std::exception& problem) {
    std::cout << "FAILED: " << problem.what() << std::endl;
  }
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return result;
}
