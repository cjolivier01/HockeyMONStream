// The player scan's graph of the one application, on a device and on a game's recordings, made of what the
// application has today: the stereo source element (program/VaStereoSourceElement.h), the application's own
// stitcher bin (create_hmstitcher_bin), the detector's bin and the mask's bin as AMD's sides build them
// (ProgramBins.h), the batch demux and a sink that discards, with the scan both applications share attached
// through the AMD side's adapter (ScanGraph.h). The source is told how many of its pairs have left the graph
// by the rule the sources' side asks for a scan's graph (CalibrationRecord.h, PairsOut): the pictures at the
// sink and the pairs the detector's bin took and did not hand on (GatedPairs.h). The sources' side itself
// is no part of this graph: how it finds that count at its source's first event is amd_playing_sides_test's,
// and a launch's. No application runs: the test does with a scan what PipelineApp.cpp does, pass by pass,
// and stops a pass as the application's graceful stop does.
//
// In the same process the AMD launcher's own scan (AmdPlayerFrameScan.cpp, over
// program/AmdPlayerScanGraph.h) scans the same seconds of the same game. The model cache is asked with the
// same libraries loaded whichever graph asks, so the two load one compiled detector, and their reports can
// be compared to the byte. The application's stitcher is given what the launcher's graph gives its own, in
// the keys the application's parser and its bin's builder read.
//
// What it holds:
// - a timed scan (from a place in the recording, two seconds, a sample every half second): the scan's
//   boundary frame is observed, the source is finished and the pipeline sent the stream's end, and that end
//   is at the sink within the five seconds the application gives it, with no failure of the element's. The
//   pairs the source had taken behind the boundary are pairs the scan's gate drops, and each counts as out
//   of the graph when its push returns;
// - a scan from a calibration reference two seconds before the recording's end, which wraps to Playback
//   start, as two passes of four seconds in all. The first runs to the recording's own end: the pairs behind
//   its last sample are a tail the gate drops, and the source still gets its end by itself. The second is a
//   timed pass. Between the two the detector is released behind its pipeline and prepared again, and the
//   model cache names the same compiled program each time;
// - at each pass's end: every pair the source took reached the detector's bin; every pair the bin took was
//   handed on or was not, and none is inside; every picture the bin handed on is a picture at the sink, and
//   was there before the stream's end; and the source's count is the pairs it took;
// - the control: the same timed pass with a source that counts the sink's pictures alone. Its count stays
//   short of the pairs it took, and five seconds behind the boundary frame the stream's end has not come:
//   what the count of the pairs the gate dropped is for;
// - each scan's report is the launcher's report of the same seconds, byte for byte, with the number of
//   observations its seconds have, and it names the compiled program the model cache named.
//
// It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game with a completed baseline calibration and its
// rink mask, as the launch's own settings read it (under the user configuration the baseline was calibrated
// with, where HSTREAM_USER_CONFIG_SNAPSHOT names one); HSTREAM_AMD_TEST_START_SECONDS, of a place with four
// seconds of recording behind it; the detector's files; a model cache, which is HSTREAM_AMD_TEST_MODEL_CACHE
// where that is set; a kernel cache MIOpen can write (MIOPEN_CUSTOM_CACHE_DIR); and the private VA runtime
// in effect, which a launch selects for itself and a test's program does not. With HSTREAM_AMD_TEST_KEEP, a
// directory, the four reports are written there and stay. It calibrates nothing and saves no setting of the
// game, and leaves the game as a playback does: its inventory and the times of its two journals are renewed,
// and a game that was copied has its generation's record written for the copy's files when it is first
// locked. Give it a private copy.
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include <gst/gst.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/AmdPlayerFrameScan.h"
#include "src/apps/hstream-cli/PlayerFrameDetectorIdentity.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"
#include "src/apps/hstream-cli/amd_sides/ScanLaunch.h"
#include "src/apps/hstream-cli/deepstream_app.h"
#include "yaml-cpp/yaml.h"

// The application's parser of the stitcher's section (deepstream_app_config_parser_yaml.cpp).
gboolean parse_hmstitcher_yaml(HmStitcherConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

namespace {
namespace fs = std::filesystem;
namespace amd = hm::application::amd;
namespace scan = hm::application::amd::scan;
using hm::pipeline::PlayerFrameScan;
using hm::pipeline::PlayerFrameScanSession;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using hm::stitching::PlayerFrameSelectionSettings;
using Clock = std::chrono::steady_clock;
using namespace hm;

// A scan's numbers: a sample every half second, two pairs selected; a timed scan of two seconds, and a
// wrapped one of four that starts two seconds before the recording's end.
constexpr int kIntervalMs = 500;
constexpr unsigned kFrames = 2;
constexpr uint64_t kPlainSeconds = 2, kWrappedSeconds = 4;
constexpr char kReference[] = "-00:00:02";
// What the application gives the end of a stream it stops (PipelineApp.cpp, stop_pipeline_gracefully).
constexpr double kEndSeconds = 5;
// How long a pass may take in all, and how long this waits for an end that did not come in time before
// it says so and takes the graph down.
constexpr double kPassSeconds = 600, kLateEndSeconds = 60;

long checks = 0;
int failures = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

void Check(const absl::Status& status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.status());
  return std::move(*result);
}
void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}

double Since(Clock::time_point then) {
  return std::chrono::duration<double>(Clock::now() - then).count();
}

// What `call` writes to stderr while it runs, which is then written there again.
std::string Said(const std::function<void()>& call) {
  std::fflush(stderr);
  FILE* file = std::tmpfile();
  const int saved = dup(STDERR_FILENO);
  dup2(fileno(file), STDERR_FILENO);
  call();
  std::fflush(stderr);
  dup2(saved, STDERR_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  std::fputs(text.c_str(), stderr);
  std::fflush(stderr);
  return text;
}

// A line every twenty seconds while a step that says nothing itself is under way, for `limit` seconds at
// most: a step that stands longer says nothing more, and whoever watches the test then sees that it stands.
class Alive {
 public:
  Alive(std::string what, int limit)
      : thread_([this, what = std::move(what), limit] {
          std::unique_lock lock(mutex_);
          for (int seconds = 20; seconds <= limit; seconds += 20) {
            if (wake_.wait_for(lock, std::chrono::seconds(20), [this] { return done_; }))
              return;
            std::cout << "AMD_SCAN_GRAPH " << what << ": " << seconds << " s" << std::endl;
          }
        }) {}
  ~Alive() {
    {
      std::lock_guard lock(mutex_);
      done_ = true;
    }
    wake_.notify_all();
    thread_.join();
  }

 private:
  std::mutex mutex_;
  std::condition_variable wake_;
  bool done_ = false;
  std::thread thread_;
};

// The keys the model cache named in what a step said, a key a line.
std::vector<std::string> CacheKeys(const std::string& said) {
  std::vector<std::string> keys;
  std::istringstream lines(said);
  for (std::string line; std::getline(lines, line);)
    for (const char* told : {"MIGraphX cache hit: ", "MIGraphX cache miss: "})
      if (line.rfind(told, 0) == 0)
        keys.push_back(line.substr(std::string(told).size()));
  return keys;
}

// What a scan's launch resolves, and what its two graphs are made from.
struct Launch {
  program::ProgramLaunchConfig config;
  std::string id;
  GstClockTime start = 0, duration = 0, last_pair = 0;
  // The cameras, as the sources' side makes the element's settings from a launch.
  VaStereoSourceSettings cameras{};
  // The stitcher's: what the launcher's scan graph gives its own.
  double rotation = 0;
  int width = 0;
  unsigned output_buffers = 0;
  std::string generation;
  program::ProgramOutputConfig output{};
  // The detector's, as model preparation reads the section the application's shaping leaves for a scan.
  amd::DetectorRequest request;
  amd::DetectorMaker maker;
  // The mask's: the game's saved mask, and the two ratios as the configurator writes them.
  fs::path mask;
  std::string raise, lower;
};

Launch Resolve(const char* application) {
  const char* id = std::getenv("HSTREAM_AMD_TEST_GAME_ID");
  const char* start = std::getenv("HSTREAM_AMD_TEST_START_SECONDS");
  Check(id && *id && start && *start, "Set HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS");
  Launch launch;
  launch.id = id;
  launch.start = GstClockTime(std::llround(std::stod(start) * 1000)) * GST_MSECOND;
  // As the launcher's scan resolves its launch: the detector reads the frames whatever the game says of a
  // replay. The model cache is the test's where it is given one.
  std::vector<std::string> options{"telemetry.reuse.mode=off"};
  if (const char* cache = std::getenv("HSTREAM_AMD_TEST_MODEL_CACHE"); cache && *cache)
    options.push_back(std::string("runtime.amd.model_cache.directory=") + cache);
  launch.config = Take(
      program::LoadProgramLaunchConfig(id, application, options, {}, program::LaunchStages::kProgramOrCalibration));
  const auto& config = launch.config;
  Check(config.stages == program::LaunchStages::kProgram, scan::kScanNeedsACalibration);
  Check(config.amd.model_cache.has_value(), scan::kScanNeedsTheModelCache);
  Check(!config.inference_file.empty(), "The launch resolves no detector");
  Check(gpu::SetVaImportMode(config.amd.va_import));

  for (size_t camera = 0; camera < 2; ++camera) {
    auto& made = launch.cameras.cameras[camera];
    made.chapters = config.chapters[camera];
    const auto track = Take(media::ReadMp4VideoTrack(made.chapters.front(), config.amd.operation_timeout_ns, {}));
    const auto format = Take(stitching::ReadCameraTrackFormat(made.chapters.front().string()));
    made.codec = track.codec == media::VideoCodec::kHevc ? gpu::VaVideoCodec::kHevc : gpu::VaVideoCodec::kH264;
    made.display_width = track.displayWidth();
    made.display_height = track.displayHeight();
    made.fps_n = format.fps_n;
    made.fps_d = format.fps_d;
    made.correction = config.flips[camera];
  }
  launch.cameras.gpu_id = static_cast<unsigned>(config.amd.gpu_id);
  launch.cameras.decoded_format = GST_VIDEO_FORMAT_P010_10LE;
  launch.cameras.queued_pairs = config.amd.reader_queue_frames;
  launch.cameras.reader_pool_frames = config.amd.graph_reader_pool_frames;
  launch.cameras.read_ahead = config.amd.compressed_queues.input;
  launch.cameras.operation_timeout = config.amd.operation_timeout_ns;
  launch.cameras.cancellation_poll = config.amd.cancellation_poll_ns;

  launch.rotation = Take(program::ResolveCalibrationRotation(config.configuration));
  launch.width = Take(program::ResolveCalibrationMaxWidth(config.configuration));
  launch.output = Take(program::ResolveProgramOutputConfig(config.configuration));
  const auto& values = config.configuration.values;
  launch.output_buffers = values["pipeline"]["hmstitcher"]["num-output-buffers"].as<unsigned>();
  {
    auto lock = Take(stitching::HuginProject::RecoverAndLock(config.game));
    launch.generation = Take(stitching::HuginProject::GenerationId(config.game, *lock));
  }

  // The detector: the pipeline's document as the application's own shaping leaves it for a scan, read as
  // model preparation reads the detector's section, on the launch's device.
  const YAML::Node shaped = scan::ShapedForAScan(values["pipeline"]);
  Expect(scan::IsAScansPipeline(shaped), "the launch's pipeline, shaped for a scan, is a scan's");
  launch.request = Take(amd::DetectorRequestOfSection(shaped["primary-gie"], config.inference_file.parent_path()));
  launch.request.device = config.amd.gpu_id;
  Expect(launch.request.interval && *launch.request.interval == 0, "a scan's detector reads every picture it is given");
  std::error_code unread;
  Expect(
      fs::equivalent(launch.request.inference_file, config.inference_file, unread),
      "the launcher and the application read one inference file: " + config.inference_file.string() + " and " +
          launch.request.inference_file.string());
  Expect(launch.request.tiling.has_value() == config.tiling.has_value(), "and read two-tile inference alike");
  launch.maker =
      amd::PanoramaDetectorMaker(config.amd.maximum_inference_io_bytes, config.amd.model_cache, [] { return false; });

  launch.mask = game_storage::StatePath(config.game, "rink_mask_0.png");
  launch.raise = values["ice_boundaries"]["raise_bbox_center_by_height_ratio"].as<std::string>();
  launch.lower = values["ice_boundaries"]["lower_bbox_bottom_by_height_ratio"].as<std::string>();
  return launch;
}

// The launcher's cameras, as it opens them for a scan (AmdPipelineApp.cpp, OpenProgramCameras).
std::unique_ptr<gpu::VaStereoVideo> OpenCameras(const Launch& launch) {
  const auto& amd_settings = launch.config.amd;
  gpu::VaStereoVideoConfig inputs;
  inputs.chapters = launch.config.chapters;
  inputs.frame_offsets = launch.config.frame_offsets;
  const auto node = Take(gpu::VaOutputPool::RenderNodeForDevice(amd_settings.gpu_id));
  for (size_t camera = 0; camera < 2; ++camera) {
    inputs.readers[camera] = {
        launch.cameras.cameras[camera].codec,
        GST_VIDEO_FORMAT_P010_10LE,
        node,
        amd_settings.reader_queue_frames,
        amd_settings.operation_timeout_ns,
        amd_settings.cancellation_poll_ns};
    inputs.readers[camera].read_ahead = amd_settings.compressed_queues.input;
    inputs.readers[camera].maximum_output_surfaces = amd_settings.graph_reader_pool_frames;
  }
  return Take(gpu::VaStereoVideo::Create(inputs, {}));
}

// The stitcher's section: what the launcher's scan graph gives its stitcher (AmdPlayerScanGraph.cpp), in
// the keys the application's parser and its bin's builder read.
std::string StitcherSection(const Launch& launch) {
  const auto& config = launch.config;
  const auto& render = launch.output.render;
  std::ostringstream text;
  text.precision(17);
  text << "enable: 1\nplugin-type: hmstitcher\nconfig-file: '" << config.game.string()
       << "'\ngpu-id: " << config.amd.gpu_id
       << "\nnvbuf-memory-type: 0\nnum-batch-buffers: 1\nnum-output-buffers: " << launch.output_buffers
       << "\none-pass-mode: 0\nshow: 0\nforce-scoreboard-config: 0\nblend-mode: " << config.blend.mode
       << "\nblend-feather-fraction: " << config.blend.feather_fraction
       << "\nuse-cuda-pano-n: " << (config.use_cuda_pano_n ? 1 : 0)
       << "\npost-stitch-rotate-degrees: " << launch.rotation
       << "\nproperties: {high-bit-depth: 1, output-pool-extra-buffers: 0, max-output-width: " << launch.width
       << ", shadow-lift: " << static_cast<double>(render.shadow_lift_percent)
       << ", shadow-lift-black-point: " << (render.lift_shadow_black_point ? 1 : 0)
       << ", exposure: " << static_cast<double>(render.exposure)
       << "}\nprivate-properties:\n  fused-rgb10-remap: 1\n  emit-frame-pair-meta: 1\n  compact-workspace: "
       << (config.amd.compact_stitch_workspace ? 1 : 0) << "\n";
  // ";NAME=VALUE", as the launcher's graph appends it to its stitcher's settings.
  const std::string property = program::ExpectedHuginGenerationProperty(launch.generation);
  const size_t equals = property.find('=');
  Check(property.size() > 2 && property[0] == ';' && equals != std::string::npos, "The expected generation's key");
  text << "  " << property.substr(1, equals - 1) << ": '" << property.substr(equals + 1) << "'\n";
  return text.str();
}

// One pass's graph: the element, the application's stitcher bin, the detector's bin and the mask's bin as
// the sides build them, the demux and a sink that discards, in a context as the application holds one.
struct Stage {
  const Launch& launch;
  std::unique_ptr<AppCtx> app = std::make_unique<AppCtx>();
  GstElement* pipeline = gst_pipeline_new("scan-graph-graph-test");
  GstBus* bus = gst_element_get_bus(pipeline);
  GstElement* source = nullptr;
  std::string inference_name, section;
  absl::Status built = absl::OkStatus();
  // The pictures at the sink, and the stream's end there.
  std::atomic<uint64_t> pictures{0};
  std::atomic<bool> end_at_sink{false};
  // The count at the detector's bin, from the moment the scan is attached: before the graph plays.
  std::optional<scan::GatedPairs> counted;
  // What the bin had taken when the last picture came to the sink, and what it had handed on and the sink
  // had when the stream's end came there.
  std::atomic<uint64_t> taken_at_last_picture{0}, handed_on_at_end{0}, pictures_at_end{0};

  // The source's count holds the pairs the detector's bin did not hand on. Without them it is the sink's
  // pictures alone: the control.
  const bool counts_the_gate;

  Stage(const Launch& of, GstClockTime start, bool counted) : launch(of), counts_the_gate(counted) {
    built = Build(start);
  }
  ~Stage() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(bus);
    gst_object_unref(pipeline);
  }
  Stage(const Stage&) = delete;
  Stage& operator=(const Stage&) = delete;

  // How many of the source's pairs have left the graph, by the sources' side's rule: for a scan's graph the
  // pictures at the sink and the pairs the detector's bin took and did not hand on, and for the control,
  // which is asked as a graph that plays, the sink's pictures alone. Asked on the source's thread.
  uint64_t PairsOut() const {
    using hm::application::amd::calibration::Record;
    return hm::application::amd::calibration::PairsOut(
        counts_the_gate ? Record::kScans : Record::kPlays, pictures.load(), nullptr, counted ? &*counted : nullptr);
  }

  absl::Status Build(GstClockTime start) {
    auto settings = launch.cameras;
    settings.pairs_out = [this] { return PairsOut(); };
    const auto made = VaStereoSourceElement::Create(settings);
    if (!made.ok())
      return made.status();
    source = *made;
    gst_bin_add(GST_BIN(pipeline), source);
    // A place inside the final pair's interval is that pair, as the launcher's graph takes it.
    if (const auto positioned = VaStereoSourceElement::Position(
            source,
            std::min(start, launch.last_pair),
            {launch.config.frame_offsets[0], launch.config.frame_offsets[1]});
        !positioned.ok())
      return positioned;

    NvDsConfig& config = app->config;
    NvDsPipeline& made_pipeline = app->pipeline;
    made_pipeline.pipeline = pipeline;
    section = StitcherSection(launch);
    if (!parse_hmstitcher_yaml(&config.hmsticher_config, YAML::Load(section), "/"))
      return absl::InvalidArgumentError("The stitcher's section does not parse:\n" + section);
    if (!create_hmstitcher_bin(
            &config.hmsticher_config,
            &made_pipeline.hmstitcher_bin,
            /*lossless_nvstreammux=*/TRUE,
            /*converted_on_their_pads=*/true) ||
        !made_pipeline.hmstitcher_bin.elem_hmstitcher)
      return absl::InternalError("The application's stitcher bin was not made");

    // The detector's section as the application parses it once model preparation has written it.
    const amd::DetectorRequest& request = launch.request;
    NvDsGieConfig& gie = config.primary_gie_config;
    inference_name = request.inference_file.string();
    gie.enable = TRUE;
    gie.config_file_path = const_cast<gchar*>(inference_name.c_str());
    gie.gpu_id = static_cast<guint>(request.device);
    gie.is_gpu_id_set = TRUE;
    if (request.interval) {
      gie.interval = *request.interval;
      gie.is_interval_set = TRUE;
    }
    if (request.component) {
      gie.unique_id = static_cast<guint>(*request.component);
      gie.is_unique_id_set = TRUE;
    }
    if (request.tiling) {
      gie.tiled_inference = TRUE;
      gie.tile_overlap = request.tiling->overlap;
      gie.tile_merge_iou = request.tiling->merge_iou;
    }
    const auto read = amd::DetectorRequestOfConfig(gie);
    if (!read.ok())
      return read.status();
    if (*read != request)
      return absl::InternalError("The builder would read another detector than model preparation prepared");
    if (const auto detector = amd::BuildDetectorBin(&gie, launch.maker, &made_pipeline.common_elements.primary_gie_bin);
        !detector.ok())
      return detector;

    NvDsDsFieldMaskConfig& mask = config.dsfieldmask_config;
    mask.enable = TRUE;
    g_strlcpy(mask.detection_mask_file, launch.mask.c_str(), sizeof mask.detection_mask_file);
    mask.plugin_properties = {
        {"raise-bbox-center-by-height-ratio", launch.raise},
        {"lower-bbox-bottom-by-height-ratio", launch.lower},
        {"require-existing-mask", "true"}};
    if (const auto filter = amd::BuildFieldMaskBin(&mask, &made_pipeline.dsfieldmask_bin); !filter.ok())
      return filter;

    GstElement* demux = gst_element_factory_make("hstreambatchdemux", "demuxer");
    GstElement* sink = gst_element_factory_make("fakesink", "scan-output");
    if (!demux || !sink)
      return absl::InternalError("The batch demux or the sink was not made");
    // The sink keeps no panorama: the stitcher's pool is small.
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    GstElement* const stitcher = made_pipeline.hmstitcher_bin.bin;
    GstElement* const detector = made_pipeline.common_elements.primary_gie_bin.bin;
    GstElement* const filter = made_pipeline.dsfieldmask_bin.bin;
    gst_bin_add_many(GST_BIN(pipeline), stitcher, detector, filter, demux, sink, nullptr);
    GstPad* picture = gst_element_request_pad_simple(demux, "src_0");
    GstPad* input = gst_element_get_static_pad(sink, "sink");
    const bool linked = gst_element_link_many(source, stitcher, detector, filter, demux, nullptr) && picture && input &&
        gst_pad_link(picture, input) == GST_PAD_LINK_OK;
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
    if (!linked)
      return absl::InternalError(
          "The source does not feed the stitcher, the detector, the mask, the demux and the sink");
    return absl::OkStatus();
  }

  static GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Stage*>(data);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
      ++self.pictures;
      if (self.counted)
        self.taken_at_last_picture = self.counted->Taken();
    } else if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS) {
      self.handed_on_at_end = self.counted ? self.counted->HandedOn() : 0;
      self.pictures_at_end = self.pictures.load();
      self.end_at_sink = true;
    }
    return GST_PAD_PROBE_OK;
  }
};

std::string BusError(GstMessage* message) {
  GError* error = nullptr;
  gchar* detail = nullptr;
  gst_message_parse_error(message, &error, &detail);
  const std::string text = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " +
      (error ? error->message : "an error") + (detail ? std::string(" (") + detail + ")" : "");
  g_clear_error(&error);
  g_free(detail);
  return text;
}

// What one pass of the application's graph did.
struct Passed {
  absl::Status status = absl::OkStatus();
  // The scan's boundary frame was observed; the stream's end came to the bus; and it came by itself, at
  // the recording's end.
  bool boundary = false, ended = false, natural = false, end_at_sink = false;
  // The source's pairs, the pictures at the sink, and the detector's bin's count, when the pass was over.
  uint64_t pairs = 0, pictures = 0, taken = 0, handed_on = 0, not_handed_on = 0, inside = 0, pairs_out = 0;
  // The pairs the bin took behind the last picture it handed on, and what the sink had at the stream's end.
  uint64_t tail = 0, handed_on_at_end = 0, pictures_at_end = 0;
  // The pass, from the boundary to the stream's end at the bus, and the graph's way down.
  double seconds = 0, end_seconds = -1, down_seconds = 0;
  // What the model cache named when the detector was prepared, whether the builder was given that
  // detector, and whether it was gone once its pipeline was and it was released.
  std::vector<std::string> keys;
  bool housed = false, released = false;
  // The scan goes on in a second pass.
  bool wraps = false;
};

// One pass of a scan by the application's graph, as PipelineApp.cpp makes one: the launch's detector is
// prepared and kept, the graph is built, the scan is made and attached, the graph plays until the scan's
// boundary frame is observed or the recording ends, the graph is stopped, and the scan is finished: into
// its report, or, at the recording's end of a scan that wraps, into its session. With `counts_the_gate`
// false the source counts the sink's pictures alone, and the pass is given the application's five seconds
// behind the boundary and a second more, and is then taken down unfinished: the control.
Passed ApplicationPass(
    const Launch& launch,
    const std::string& say,
    GstClockTime start,
    const PlayerFrameSelectionSettings& settings,
    const std::shared_ptr<PlayerFrameScanSession>& session,
    const fs::path& report,
    bool counts_the_gate = true) {
  Passed passed;
  const auto began = Clock::now();
  // Model preparation's way: the detector is made before the graph and kept for the builder of its bin.
  absl::StatusOr<GstElement*> made = absl::UnknownError("no detector was asked for");
  passed.keys = CacheKeys(Said([&] { made = launch.maker(launch.request); }));
  if (!made.ok()) {
    passed.status = made.status();
    return passed;
  }
  GstElement* const kept = *made;
  static std::atomic<int> gone{0};
  gone = 0;
  g_object_weak_ref(G_OBJECT(kept), [](gpointer, GObject*) { ++gone; }, nullptr);
  amd::KeepDetector(launch.request, kept);
  {
    Stage stage(launch, start, counts_the_gate);
    std::unique_ptr<PlayerFrameScan> player_scan;
    passed.status = stage.built;
    passed.housed = stage.app->pipeline.common_elements.primary_gie_bin.primary_gie == kept;
    if (passed.status.ok()) {
      auto created =
          PlayerFrameScan::Create(scan::GraphOf(stage.app.get()), launch.config.game, settings, start, session);
      passed.status = created.status();
      if (created.ok()) {
        player_scan = std::move(*created);
        passed.status = player_scan->Attach();
      }
    }
    if (passed.status.ok()) {
      stage.counted = scan::GatedPairs::Of(stage.app->pipeline.common_elements.primary_gie_bin.bin);
      if (!stage.counted)
        passed.status = absl::InternalError("Attaching the scan did not begin the count at the detector's bin");
    }
    if (passed.status.ok() && gst_element_set_state(stage.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      passed.status = absl::UnavailableError("The pass's graph does not start");
    std::optional<Clock::time_point> finishing;
    auto told = Clock::now();
    while (passed.status.ok()) {
      GstMessage* message =
          gst_bus_timed_pop_filtered(stage.bus, 20 * GST_MSECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
      if (message) {
        const bool end = GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
        if (!end)
          passed.status = absl::UnavailableError(BusError(message));
        gst_message_unref(message);
        if (end) {
          passed.ended = true;
          passed.natural = !finishing;
          if (finishing)
            passed.end_seconds = Since(*finishing);
          break;
        }
        continue;
      }
      if (!finishing && player_scan->progress().boundary_observed) {
        // The application's graceful stop: its sources' side finishes the element, and the pipeline is
        // sent the stream's end.
        passed.boundary = true;
        finishing = Clock::now();
        VaStereoSourceElement::Finish(stage.source, 0);
        gst_element_send_event(stage.pipeline, gst_event_new_eos());
      }
      if (finishing && Since(*finishing) > (counts_the_gate ? kLateEndSeconds : kEndSeconds + 1)) {
        // The control ends here, with nothing said: the end did not come.
        if (counts_the_gate)
          passed.status =
              absl::DeadlineExceededError("The stream's end did not come to the sink behind the scan's boundary frame");
        break;
      }
      if (Since(began) > kPassSeconds)
        passed.status = absl::DeadlineExceededError("The pass saw neither the scan's boundary nor the recording's end");
      if (Since(told) >= 5) {
        told = Clock::now();
        std::cout << "AMD_SCAN_GRAPH " << say << ": at " << Since(began)
                  << " s: pairs=" << VaStereoSourceElement::Pairs(stage.source) << " taken=" << stage.counted->Taken()
                  << " not-handed-on=" << stage.counted->NotHandedOn() << " pictures=" << stage.pictures.load()
                  << std::endl;
      }
    }
    passed.pairs = stage.source ? VaStereoSourceElement::Pairs(stage.source) : 0;
    passed.pictures = stage.pictures.load();
    if (stage.counted) {
      passed.taken = stage.counted->Taken();
      passed.handed_on = stage.counted->HandedOn();
      passed.not_handed_on = stage.counted->NotHandedOn();
      passed.inside = stage.counted->Inside();
      passed.tail = passed.taken - stage.taken_at_last_picture.load();
    }
    passed.pairs_out = stage.PairsOut();
    passed.end_at_sink = stage.end_at_sink.load();
    passed.handed_on_at_end = stage.handed_on_at_end.load();
    passed.pictures_at_end = stage.pictures_at_end.load();
    // The graph goes down. A pass that did not come to its end is let go of first.
    const auto stopping = Clock::now();
    if (!passed.ended && stage.source) {
      VaStereoSourceElement::Interrupt(stage.source);
      if (GstElement* stitcher = stage.app->pipeline.hmstitcher_bin.elem_hmstitcher)
        g_object_set(stitcher, "cancel-pending-work", TRUE, nullptr);
    }
    gst_element_set_state(stage.pipeline, GST_STATE_NULL);
    passed.down_seconds = Since(stopping);
    // The scan is finished behind a graph that has stopped, and its probes go before the graph they are on.
    // A pass that was taken down before its stream ended finishes nothing.
    if (passed.status.ok() && player_scan && passed.ended) {
      if (!hm::pipeline::PlayerFrameScanCompletedCleanly(player_scan->progress(), false, passed.natural)) {
        passed.status = absl::CancelledError("Player frame scan cancelled before completion");
      } else {
        passed.wraps = session && !session->second_pass && session->window.second_duration_ns && passed.natural;
        passed.status = player_scan->Finish(report, passed.wraps);
      }
    }
    player_scan.reset();
  }
  // The pipeline is gone: the kept detector is free, and a release lets go of it and of its model.
  amd::ReleaseDetector();
  passed.released = gone.load() == 1;
  passed.seconds = Since(began);
  return passed;
}

// What every pass is held to, and what a timed pass and a pass to the recording's end are held to besides.
void Hold(const std::string& say, const Passed& pass, bool timed) {
  std::cout << "AMD_SCAN_GRAPH " << say << ": " << (pass.status.ok() ? "passed" : pass.status.ToString())
            << " seconds=" << pass.seconds << " boundary=" << pass.boundary << " ended=" << pass.ended
            << " natural=" << pass.natural << " end-in=" << pass.end_seconds << " pairs=" << pass.pairs
            << " taken=" << pass.taken << " handed-on=" << pass.handed_on << " not-handed-on=" << pass.not_handed_on
            << " inside=" << pass.inside << " pictures=" << pass.pictures << " pairs-out=" << pass.pairs_out
            << " tail=" << pass.tail << " down-in=" << pass.down_seconds << " keys=" << pass.keys.size()
            << " wraps=" << pass.wraps << std::endl;
  Expect(pass.status.ok(), say + ": the pass ends without a failure: " + pass.status.ToString());
  Expect(pass.keys.size() == 1, say + ": the model cache is asked once as the detector is prepared");
  Expect(pass.housed, say + ": the builder of the detector's bin is given the detector that was kept");
  Expect(pass.released, say + ": the detector is gone once its pipeline is gone and it is released");
  Expect(pass.ended && pass.end_at_sink, say + ": the stream's end comes to the sink and to the bus");
  if (timed) {
    Expect(pass.boundary, say + ": the scan's boundary frame is observed");
    Expect(
        pass.end_seconds >= 0 && pass.end_seconds < kEndSeconds,
        say + ": the stream's end is at the sink within the application's five seconds of the boundary: " +
            std::to_string(pass.end_seconds) + " s");
  } else {
    Expect(pass.natural && !pass.boundary, say + ": the source ends the stream itself, at the recording's end");
    Expect(
        pass.tail > 0,
        say + ": the pairs behind the last sample are a tail the gate drops: " + std::to_string(pass.tail));
  }
  Expect(pass.taken > 0 && pass.taken == pass.pairs, say + ": every pair the source took reached the detector's bin");
  Expect(
      pass.taken == pass.handed_on + pass.not_handed_on && pass.inside == 0,
      say + ": every pair the bin took was handed on or was not, and none is inside");
  Expect(pass.not_handed_on > 0, say + ": the gate dropped pairs: " + std::to_string(pass.not_handed_on));
  Expect(pass.pictures == pass.handed_on, say + ": every picture the bin handed on is a picture at the sink");
  Expect(
      pass.handed_on_at_end == pass.handed_on && pass.pictures_at_end == pass.pictures,
      say + ": and was there before the stream's end");
  Expect(
      pass.pairs_out == pass.pairs && pass.pairs_out == pass.pictures + pass.not_handed_on,
      say + ": the source's count is the pairs it took: the pictures and the pairs not handed on");
  Expect(pass.down_seconds < 10, say + ": the graph stops at once: " + std::to_string(pass.down_seconds) + " s");
}

// The control: a timed pass whose source counts the sink's pictures alone.
void HoldControl(const std::string& say, const Passed& pass) {
  std::cout << "AMD_SCAN_GRAPH " << say << ": " << (pass.status.ok() ? "no failure" : pass.status.ToString())
            << " seconds=" << pass.seconds << " boundary=" << pass.boundary << " ended=" << pass.ended
            << " pairs=" << pass.pairs << " taken=" << pass.taken << " handed-on=" << pass.handed_on
            << " not-handed-on=" << pass.not_handed_on << " pictures=" << pass.pictures
            << " pairs-out=" << pass.pairs_out << " down-in=" << pass.down_seconds << std::endl;
  Expect(pass.status.ok(), say + ": no element fails before the pass is taken down: " + pass.status.ToString());
  Expect(pass.housed && pass.released, say + ": the detector is the kept one, and is gone behind its pipeline");
  Expect(pass.boundary, say + ": the scan's boundary frame is observed");
  Expect(
      !pass.ended && !pass.end_at_sink,
      say + ": the stream's end has not come to the sink five seconds behind the boundary frame");
  Expect(
      pass.not_handed_on > 0 && pass.pairs_out == pass.pictures && pass.pairs_out < pass.pairs,
      say + ": the source's count stands at the sink's pictures, short of the pairs it took: " +
          std::to_string(pass.pairs_out) + " of " + std::to_string(pass.pairs));
  Expect(pass.down_seconds < 10, say + ": the graph stops at once: " + std::to_string(pass.down_seconds) + " s");
}

// A scan by the application's graph: one pass, or two where it starts at a reference and wraps. The keys
// the model cache named go to `keys`. True where the scan wrote its report.
bool ApplicationScan(
    const Launch& launch,
    const std::string& say,
    uint64_t seconds,
    const char* reference,
    const std::string& playback_start,
    const fs::path& report,
    std::vector<std::string>* keys) {
  PlayerFrameSelectionSettings settings;
  settings.duration_ns = seconds * GST_SECOND;
  settings.interval_ns = static_cast<uint64_t>(kIntervalMs) * GST_MSECOND;
  settings.frame_count = kFrames;
  std::shared_ptr<PlayerFrameScanSession> session;
  GstClockTime start = launch.start;
  if (reference) {
    session = Take(
        hm::pipeline::PlanPlayerFrameScanSession(
            launch.config.game, reference, playback_start.c_str(), settings.duration_ns));
    start = session->window.anchor_ns;
    Expect(
        session->window.second_duration_ns > 0, say + ": the scan's search goes on past the recording's end: it wraps");
  }
  for (int pass = 1;; ++pass) {
    const bool to_the_end = session && !session->second_pass;
    const std::string name = say + (session ? (to_the_end ? ", to the recording's end" : ", from Playback start") : "");
    const Passed passed = ApplicationPass(launch, name, start, settings, session, report);
    Hold(name, passed, !to_the_end);
    keys->insert(keys->end(), passed.keys.begin(), passed.keys.end());
    if (!passed.status.ok())
      return false;
    Expect(passed.wraps == to_the_end, name + ": the scan wraps where its first pass ended with the recording");
    if (!passed.wraps)
      return pass == (session ? 2 : 1);
    session->second_pass = true;
    start = session->window.playback_start_ns;
  }
}

// The same scan by the AMD launcher's own graph, as its application runs one.
absl::Status LauncherScan(
    const Launch& launch,
    const std::string& say,
    uint64_t seconds,
    const char* reference,
    const std::string& playback_start,
    const fs::path& report) {
  program::AmdPipelineOptions line{};
  line.game = launch.id;
  line.sinks = {"FAKE"};
  line.limit = line.limit_nearest = seconds * GST_SECOND;
  line.player_scan_output = report.string();
  line.player_scan_interval_ms = kIntervalMs;
  line.player_scan_frame_count = static_cast<int>(kFrames);
  if (reference) {
    line.player_scan_reference = reference;
    line.player_scan_playback_start = playback_start;
  }
  const auto began = Clock::now();
  absl::Status status;
  {
    const Alive alive(say, static_cast<int>(kPassSeconds));
    const auto reader = OpenCameras(launch);
    status = program::RunAmdPlayerFrameScan({line, launch.config, *reader, launch.start, [] { return false; }});
  }
  std::cout << "AMD_SCAN_GRAPH " << say << ": " << (status.ok() ? "passed" : status.ToString())
            << " seconds=" << Since(began) << std::endl;
  return status;
}

std::string Text(const fs::path& file) {
  std::ifstream input(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// The first line two texts differ in.
std::string FirstDifference(const std::string& theirs, const std::string& ours) {
  std::istringstream left(theirs), right(ours);
  std::string a, b;
  for (int line = 1;; ++line) {
    const bool has_a = static_cast<bool>(std::getline(left, a)), has_b = static_cast<bool>(std::getline(right, b));
    if (!has_a && !has_b)
      return "none";
    if (!has_a || !has_b || a != b)
      return "line " + std::to_string(line) + ": the launcher's [" + (has_a ? a : "") + "], the application's [" +
          (has_b ? b : "") + "]";
  }
}

// One scan by both: the launcher's report and the application's are the same, with the observations the
// scan's seconds have, the pairs asked for, and the compiled program the model cache named.
void Compare(
    const std::string& say,
    const fs::path& theirs,
    const fs::path& ours,
    uint64_t seconds,
    const std::string& key) {
  const std::string launcher = Text(theirs), application = Text(ours);
  Expect(!launcher.empty() && !application.empty(), say + ": both graphs wrote a report");
  if (launcher.empty() || application.empty())
    return;
  try {
    const YAML::Node left = YAML::Load(launcher), right = YAML::Load(application);
    const auto expected = seconds * 1000 / kIntervalMs;
    Expect(
        left["observation_count"].as<uint64_t>() == expected && right["observation_count"].as<uint64_t>() == expected,
        say + ": each scan has the observations its seconds have: " + std::to_string(expected) + ", the launcher's " +
            left["observation_count"].as<std::string>() + ", the application's " +
            right["observation_count"].as<std::string>());
    Expect(
        left["plan"]["selected"].size() == kFrames && right["plan"]["selected"].size() == kFrames,
        say + ": each selects the pairs asked for");
    Expect(
        YAML::Dump(left["plan"]["selected"]) == YAML::Dump(right["plan"]["selected"]),
        say + ": the two graphs select the same pairs");
    const std::string ran = Take(hm::pipeline::PlayerFrameMigraphxRuntimeIdentity(key));
    const auto names_the_program = [&](const char* whose, const YAML::Node& report) {
      Expect(
          report["plan"]["context"]["detector_runtime_identity"].as<std::string>("none") == ran,
          say + ": " + whose + " report names the compiled program the model cache named");
    };
    names_the_program("the launcher's", left);
    names_the_program("the application's", right);
    for (const char* name :
         {"detector_identity",
          "detector_model_identity",
          "rink_mask_sha256",
          "rink_mask_revision",
          "fieldmask_settings",
          "baseline_generation",
          "output_generation",
          "output_rotation_degrees",
          "source_context",
          "decode_anchor_ns"})
      Expect(
          left["plan"]["context"][name].as<std::string>("launcher") ==
              right["plan"]["context"][name].as<std::string>("application"),
          say + ": the two reports say one " + name + ": the launcher's " +
              left["plan"]["context"][name].as<std::string>("none") + ", the application's " +
              right["plan"]["context"][name].as<std::string>("none"));
  } catch (const std::exception& error) {
    Expect(false, say + ": the reports are read: " + error.what());
  }
  Expect(
      launcher == application,
      say + ": the two reports are the same bytes; the first difference: " + FirstDifference(launcher, application));
}

// A time of day as a scan's line writes Playback start.
std::string TimeOf(GstClockTime time) {
  const uint64_t milliseconds = time / GST_MSECOND;
  char text[32];
  std::snprintf(
      text,
      sizeof text,
      "%02u:%02u:%02u.%03u",
      static_cast<unsigned>(milliseconds / 3600000),
      static_cast<unsigned>(milliseconds / 60000 % 60),
      static_cast<unsigned>(milliseconds / 1000 % 60),
      static_cast<unsigned>(milliseconds % 1000));
  return text;
}

void Run(const char* application) {
  Launch launch = Resolve(application);
  {
    const auto reader = OpenCameras(launch);
    launch.duration = reader->duration();
    launch.last_pair = reader->last_pair_time();
  }
  Check(
      launch.duration > launch.start + (kWrappedSeconds + 2) * GST_SECOND,
      "The recording is too short behind the test's start");
  std::cout << "AMD_SCAN_GRAPH the game " << launch.id << ": " << launch.duration / GST_MSECOND
            << " ms of synchronized recording, the scans start at " << launch.start / GST_MSECOND
            << " ms; the canvas limit " << launch.width << ", the rotation " << launch.rotation << ", the detector "
            << launch.request.inference_file.filename().string() << std::endl;

  // The reports: in a directory of the test's own, or where the run keeps them.
  const char* kept = std::getenv("HSTREAM_AMD_TEST_KEEP");
  fs::path reports;
  if (kept && *kept) {
    reports = kept;
    fs::create_directories(reports);
  } else {
    gchar* made = g_dir_make_tmp("hstream-amd-scan-graph-XXXXXX", nullptr);
    Check(made != nullptr, "Cannot make the reports' directory");
    reports = made;
    g_free(made);
  }
  struct Removed {
    fs::path path;
    bool keep;
    ~Removed() {
      std::error_code ignored;
      if (!keep)
        fs::remove_all(path, ignored);
    }
  } removed{reports, kept && *kept};
  const fs::path plain_theirs = reports / "plain-launcher.yaml", plain_ours = reports / "plain-application.yaml";
  const fs::path wrapped_theirs = reports / "wrapped-launcher.yaml",
                 wrapped_ours = reports / "wrapped-application.yaml";
  for (const auto& report : {plain_theirs, plain_ours, wrapped_theirs, wrapped_ours})
    fs::remove(report);

  // The launch's detector, prepared once and let go: the model cache then holds the compiled program,
  // which is a compile where it held none, and every graph of this process loads that entry.
  std::vector<std::string> keys;
  {
    const Alive alive("the launch's detector is prepared", 1800);
    absl::StatusOr<GstElement*> made = absl::UnknownError("no detector was asked for");
    const auto began = Clock::now();
    const auto named = CacheKeys(Said([&] { made = launch.maker(launch.request); }));
    Check(made.status());
    gst_object_unref(GST_OBJECT(gst_object_ref_sink(*made)));
    std::cout << "AMD_SCAN_GRAPH the launch's detector was prepared in " << Since(began) << " s" << std::endl;
    Expect(named.size() == 1, "the model cache names the detector's compiled program once as it is prepared");
    keys = named;
  }
  Check(!keys.empty(), "The model cache named no program");
  const std::string key = keys.front();

  const std::string playback_start = TimeOf(launch.start);
  // A timed scan, by the launcher's graph and by the application's.
  const absl::Status plain =
      LauncherScan(launch, "a timed scan by the launcher", kPlainSeconds, nullptr, "", plain_theirs);
  Expect(plain.ok(), "the launcher scans from a place in the recording: " + plain.ToString());
  Expect(
      ApplicationScan(launch, "a timed scan by the application's graph", kPlainSeconds, nullptr, "", plain_ours, &keys),
      "the application's graph scans from a place in the recording, in one pass");
  Compare("a timed scan", plain_theirs, plain_ours, kPlainSeconds, key);

  // The control: the same timed pass, the source counting the sink's pictures alone.
  {
    PlayerFrameSelectionSettings settings;
    settings.duration_ns = kPlainSeconds * GST_SECOND;
    settings.interval_ns = static_cast<uint64_t>(kIntervalMs) * GST_MSECOND;
    settings.frame_count = kFrames;
    const std::string say = "a timed pass whose source does not count the pairs the gate dropped";
    const Passed control =
        ApplicationPass(launch, say, launch.start, settings, nullptr, reports / "control.yaml", false);
    HoldControl(say, control);
    keys.insert(keys.end(), control.keys.begin(), control.keys.end());
    Expect(!fs::exists(reports / "control.yaml"), say + ": and writes no report");
  }

  // A scan that wraps, by the application's graph and by the launcher's.
  Expect(
      ApplicationScan(
          launch,
          "a wrapped scan by the application's graph",
          kWrappedSeconds,
          kReference,
          playback_start,
          wrapped_ours,
          &keys),
      "the application's graph scans from a reference and wraps, in two passes");
  const absl::Status wrapped = LauncherScan(
      launch, "a wrapped scan by the launcher", kWrappedSeconds, kReference, playback_start, wrapped_theirs);
  Expect(wrapped.ok(), "the launcher scans from a reference and wraps: " + wrapped.ToString());
  Compare("a wrapped scan", wrapped_theirs, wrapped_ours, kWrappedSeconds, key);

  // The detector was prepared five times by this test, once by itself and once for each of the
  // application's four passes, and the model cache named one program every time.
  Expect(keys.size() == 5, "the detector was prepared five times: " + std::to_string(keys.size()));
  Expect(
      std::all_of(keys.begin(), keys.end(), [&](const std::string& named) { return named == key; }),
      "and the model cache named one compiled program every time: " + key);
}
} // namespace

int main(int argc, char** argv) {
  // A scan belongs to no calibration run: both applications take a calibration's three variables out of a
  // scan's environment before anything reads them.
  for (const char* name : scan::kCalibrationVariables)
    g_unsetenv(name);
  gst_init(&argc, &argv);
  try {
    Check(argc == 2, "The hardware test requires the application's configuration");
    Check(program::LoadAmdGraphPlugins());
    Check(register_hstream_batch_demux(), "The batch demux does not register");
    // The name the application gives its converter on AMD, whichever of the two names its document saved.
    Check(
        hm::deepstream::set_video_converter_element_name(hm::deepstream::kDsxVideoConvertElement),
        "The converter's name is not taken");
    // The VA plugin, loaded before the model cache is first asked, as the launcher has it loaded by then
    // and as the application's maker requires it: the cache's key holds what the process has loaded.
    Check(gpu::RequireAmdGstPlugin("va"));
    Run(argv[1]);
  } catch (const std::exception& error) {
    std::cout << "FAILED: " << error.what() << std::endl;
    ++failures;
  }
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
