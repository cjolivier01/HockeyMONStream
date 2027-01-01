// The passes of a calibration behind the stereo source element (program/VaStereoSourceElement.h): the
// element, the application's own stitcher bin (create_hmstitcher_bin), the batch demux and a sink that
// discards, on the device, without the application. The recordings are a game's two cameras; the game is a
// private one that holds nothing but their links, its calibration reserved as the AMD launcher's own graph
// test reserves one (AmdCalibrationGraphTest.cpp), and the stitcher is given what the launcher's passes give
// it, as a section the application's parser reads.
//
// What it holds, twice in one process (a mask of a selected time from one pair, then a mask of the first
// frame from three, each on a game of its own):
// - a pass that solves: the shared stitcher behind the element makes the alignment and says so, the element
//   reports no failure, and the game then has the generation the stitcher named;
// - a pass that makes the mask of a selected time, at the recording's last pair: the source has taken its
//   one pair and stands at the recording's end while the stitcher's worker is at work on it, and the pass
//   completes without a failure of the element's;
// - a pass that solves from three pairs and makes the mask of the first frame in one graph: the stitcher
//   takes the pairs it samples and hands on the last of them alone, and the element's count of pairs out,
//   which is the one a graph that prepares a calibration has (CalibrationRecord.h, CalibrationPairs.h), is
//   the pictures at the sink and the batches the stitcher took and did not hand on;
// - at each pass's end: every batch the stitcher took is handed on, not handed on or still inside; every
//   picture at the sink is a batch the stitcher handed on; and the graph stops at once;
// - a stop in a pass, as the application and the sources' side make one (the stitcher is told to let its
//   work go, the source to finish, and the graph is taken down): in the pass that solves, once the stitcher
//   has taken its pair and its worker is at work; and in the pass of the mask, where the source stands at
//   the recording's end behind a pair that has not come out. The graph is down at once, no element says a
//   failure, nothing of the game's calibration is published, and the same pass then completes on the same
//   game.
//
// It needs HM_GAME_DIR and HSTREAM_AMD_TEST_GAME_ID for a game whose saved settings list the two cameras'
// recordings and their synchronization, HSTREAM_AMD_TEST_START_SECONDS, Hugin's tools and the rink model;
// and the private VA runtime in effect, which a launch selects for itself and a test's program does not:
// with the system's VA plugin the cameras' converters refuse a real recording's caps.
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include <gst/gst.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramCalibrationGeneration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/VaStereoSourceElement.h"
#include "hstream/src/libs/stitching/CalibrationCompletion.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"
#include "src/apps/hstream-cli/amd_sides/CalibrationRecord.h"

// The application's parser of the stitcher's section (deepstream_app_config_parser_yaml.cpp).
gboolean parse_hmstitcher_yaml(HmStitcherConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

namespace {
namespace fs = std::filesystem;
namespace calibration = hm::application::amd::calibration;
using hm::program::VaStereoSourceElement;
using hm::program::VaStereoSourceSettings;
using namespace hm;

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
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}

enum class Kind { kAlignment, kAlignmentWithAutoMask, kTimedMask };

// One pass: what the AMD launcher's graph is asked for one (program/AmdCalibrationGraph.h).
struct Pass {
  Kind kind = Kind::kAlignment;
  std::string run_generation, mask_time;
  GstClockTime position = 0, playback_start = 0;
  // Where the cameras begin: the position, or the recording's last pair where the position lies inside it.
  GstClockTime seek = 0;
  std::string expected_hugin_generation;
};

// What a pass that completed said.
struct Completed {
  std::string hugin_generation, mask_fingerprint;
  // The stitcher's batches and the sink's pictures when the stitcher said it was done.
  uint64_t taken = 0, handed_on = 0, not_handed_on = 0, inside = 0, pictures = 0, pairs = 0;
  // The element's count of pairs out then, as it is asked for it.
  uint64_t pairs_out = 0;
  bool ended = false;
  double seconds = 0;
  // The pass was stopped, and how long its graph then took to be down.
  bool stopped = false;
  double stop_seconds = 0;
};

// What the passes of one game share.
struct Game {
  program::ProgramLaunchConfig launch;
  fs::path directory;
  std::string owner, camera_fingerprint;
  VaStereoSourceSettings cameras;
};

// The stitcher's section for a pass: what the launcher's graph gives its stitcher (AmdCalibrationGraph.cpp,
// ConfigureStitcher), in the keys the application's parser and its bin's builder read.
std::string Section(const Game& game, const Pass& pass) {
  const auto& configuration = game.launch.configuration;
  const bool timed = pass.kind == Kind::kTimedMask;
  std::ostringstream text;
  text.precision(17);
  text << "enable: 1\nplugin-type: hmstitcher\nconfig-file: '" << game.directory.string()
       << "'\ngpu-id: " << game.launch.amd.gpu_id
       << "\nnvbuf-memory-type: 0\nnum-batch-buffers: 1\nnum-output-buffers: "
       << configuration.values["pipeline"]["hmstitcher"]["num-output-buffers"].as<unsigned>()
       << "\none-pass-mode: 1\nconfigure-only: 0\nshow: 0\nforce-scoreboard-config: 0\ncalibration-frame-count: "
       << Take(program::ResolveCalibrationFrameCount(configuration)) << "\nblend-mode: " << game.launch.blend.mode
       << "\nblend-feather-fraction: " << game.launch.blend.feather_fraction << "\ncanvas-renderer: "
       << stitching::CanvasRendererName(Take(program::ResolveCalibrationCanvasRenderer(configuration)))
       << "\nuse-cuda-pano-n: " << (game.launch.use_cuda_pano_n ? 1 : 0)
       << "\nproperties: {high-bit-depth: 1, output-pool-extra-buffers: 0}\nprivate-properties:\n"
       << "  fused-rgb10-remap: 1\n  calibration-run-generation: '" << pass.run_generation
       << "'\n  calibration-playback-start-ns: '" << pass.playback_start
       << "'\n  calibrate-field-mask: " << (pass.kind != Kind::kAlignment)
       << "\n  mask-preparation: 1\n  max-output-width: " << Take(program::ResolveCalibrationMaxWidth(configuration))
       << "\n  compact-workspace: " << (game.launch.amd.compact_stitch_workspace ? 1 : 0)
       << "\n  calibration-camera-fingerprint: '" << game.camera_fingerprint
       << "'\n  require-decoded-frame-sequence-meta: 1\n";
  if (pass.kind != Kind::kAlignment)
    text << "  emit-calibration-mask-fingerprint: 1\n";
  if (!pass.expected_hugin_generation.empty()) {
    // ";NAME=VALUE", as the launcher's graph appends it to its stitcher's settings.
    const std::string property = program::ExpectedHuginGenerationProperty(pass.expected_hugin_generation);
    const size_t equals = property.find('=');
    Check(property.size() > 2 && property[0] == ';' && equals != std::string::npos, "The expected generation's key");
    text << "  " << property.substr(1, equals - 1) << ": '" << property.substr(equals + 1) << "'\n";
  }
  if (timed) {
    const auto limits = Take(stitching::ReadRinkMaskInputLimits(configuration.values));
    text << "  rink-mask-frame-time: '" << pass.mask_time << "'\n  rink-mask-frame-position-ns: '" << pass.position
         << "'\n  rink-mask-input-max-raw-bytes: '" << limits.max_raw_bytes << "'\n  rink-mask-input-max-file-bytes: '"
         << limits.max_file_bytes << "'\n";
  }
  return text.str();
}

// One pass's graph: the element, the application's stitcher bin, the demux and a sink that discards.
// `stop_after`, where it is not negative: the pass is stopped that many seconds after the stitcher took its
// first batch, as the application stops a graph that calibrates.
absl::StatusOr<Completed> RunPass(const Game& game, const Pass& pass, double stop_after = -1) {
  const auto began = std::chrono::steady_clock::now();
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* demux = gst_element_factory_make("hstreambatchdemux", "demuxer");
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  GstBus* bus = gst_element_get_bus(pipeline);
  auto config = std::make_unique<HmStitcherConfig>();
  HmStitcherBin bin;
  std::atomic<uint64_t> pictures{0};
  std::atomic<bool> end_at_sink{false};
  std::unique_ptr<calibration::StitcherPairs> pairs;
  // A pass prepares the calibration: it says no pair, and its source's count of pairs out is the pictures
  // at the sink and the batches the stitcher took and did not hand on.
  const calibration::Record record =
      calibration::RecordOf({false, true, pass.kind != Kind::kAlignmentWithAutoMask, pass.playback_start, 0});
  Expect(record == calibration::Record::kPrepares, "a pass is a graph that prepares the calibration");

  auto settings = game.cameras;
  settings.pairs_out = [&] { return calibration::PairsOut(record, pictures.load(), pairs.get()); };
  const auto cleanup = [&](const absl::Status& status) {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    pairs.reset();
    gst_object_unref(bus);
    gst_object_unref(pipeline);
    return status;
  };
  auto source = VaStereoSourceElement::Create(settings);
  if (!source.ok())
    return cleanup(source.status());
  GstElement* element = *source;
  gst_bin_add(GST_BIN(pipeline), element);
  if (const auto positioned = VaStereoSourceElement::Position(
          element, pass.seek, {game.launch.frame_offsets[0], game.launch.frame_offsets[1]});
      !positioned.ok())
    return cleanup(positioned);
  if (!parse_hmstitcher_yaml(config.get(), YAML::Load(Section(game, pass)), "/"))
    return cleanup(absl::InvalidArgumentError("The stitcher's section does not parse"));
  if (!create_hmstitcher_bin(config.get(), &bin, /*lossless_nvstreammux=*/TRUE, /*converted_on_their_pads=*/true) ||
      !demux || !sink || !bin.elem_hmstitcher)
    return cleanup(absl::InternalError("The application's stitcher bin, the demux or the sink was not made"));
  g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(pipeline), bin.bin, demux, sink, nullptr);
  GstPad* picture = gst_element_request_pad_simple(demux, "src_0");
  GstPad* input = gst_element_get_static_pad(sink, "sink");
  const bool linked = gst_element_link(element, bin.bin) && gst_element_link(bin.bin, demux) && picture && input &&
      gst_pad_link(picture, input) == GST_PAD_LINK_OK;
  struct AtSink {
    std::atomic<uint64_t>* pictures;
    std::atomic<bool>* end;
  } at_sink{&pictures, &end_at_sink};
  if (input)
    gst_pad_add_probe(
        input,
        GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
        [](GstPad*, GstPadProbeInfo* info, gpointer data) {
          auto* counted = static_cast<AtSink*>(data);
          if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)
            counted->pictures->fetch_add(1);
          else if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
            counted->end->store(true);
          return GST_PAD_PROBE_OK;
        },
        &at_sink,
        nullptr);
  if (picture)
    gst_object_unref(picture);
  if (input)
    gst_object_unref(input);
  if (!linked)
    return cleanup(absl::InternalError("The source does not feed the stitcher's bin, the demux and the sink"));
  pairs = calibration::StitcherPairs::Watch(bin.elem_hmstitcher);
  if (!pairs)
    return cleanup(absl::InternalError("The stitcher's two pads are not watched"));

  if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    return cleanup(absl::UnavailableError("The pass's graph does not start"));
  absl::Status status = absl::DeadlineExceededError("The stitcher did not say that its calibration is complete");
  Completed completed;
  const auto deadline = began + std::chrono::seconds(240);
  std::optional<std::chrono::steady_clock::time_point> taken_at;
  while (std::chrono::steady_clock::now() < deadline) {
    if (stop_after >= 0) {
      if (!taken_at && pairs->Taken() > 0)
        taken_at = std::chrono::steady_clock::now();
      if (taken_at &&
          std::chrono::duration<double>(std::chrono::steady_clock::now() - *taken_at).count() >= stop_after) {
        completed.stopped = true;
        status = absl::OkStatus();
        break;
      }
    }
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 50 * GST_MSECOND, GstMessageType(GST_MESSAGE_ELEMENT | GST_MESSAGE_ERROR));
    if (!message)
      continue;
    const std::unique_ptr<GstMessage, decltype(&gst_message_unref)> held(message, gst_message_unref);
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      GError* error = nullptr;
      gchar* detail = nullptr;
      gst_message_parse_error(message, &error, &detail);
      status = absl::UnavailableError(
          std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (error ? error->message : "an error") +
          (detail ? std::string(" (") + detail + ")" : ""));
      g_clear_error(&error);
      g_free(detail);
      break;
    }
    const GstStructure* said = gst_message_get_structure(message);
    if (GST_MESSAGE_SRC(message) != GST_OBJECT(bin.elem_hmstitcher) || !said ||
        !gst_structure_has_name(said, "hstream-stitching-calibration-complete"))
      continue;
    // What the launcher's graph checks of a completion (CheckCompletion).
    const char* output = gst_structure_get_string(said, "output-generation");
    const char* scope = gst_structure_get_string(said, "calibration-scope");
    if (!output || !*output || !scope ||
        stitching::calibration_completion_scope(output, game.owner, pass.run_generation) != scope) {
      status = absl::AbortedError("The stitcher's completion belongs to another calibration generation");
      break;
    }
    status = stitching::validate_stitched_output_generation(
        game.directory.string(), output, game.owner, &completed.hugin_generation);
    if (status.ok() && pass.kind != Kind::kAlignment) {
      const char* published = gst_structure_get_string(said, "mask-fingerprint");
      if (!published || !*published) {
        status = absl::DataLossError("The stitcher did not identify its published rink mask");
      } else {
        status = stitching::validate_selected_field_mask(
            game.directory.string(), output, completed.hugin_generation, game.owner, published);
        completed.mask_fingerprint = published;
      }
    }
    break;
  }
  completed.taken = pairs->Taken();
  completed.handed_on = pairs->HandedOn();
  completed.not_handed_on = pairs->NotHandedOn();
  completed.inside = pairs->Inside();
  completed.pictures = pictures.load();
  completed.pairs = VaStereoSourceElement::Pairs(element);
  completed.pairs_out = calibration::PairsOut(record, completed.pictures, pairs.get());
  completed.ended = end_at_sink.load();
  const auto stopping = std::chrono::steady_clock::now();
  if (completed.stopped) {
    // A stop, in the application's order: the stitcher is told to let its work go (PipelineApp.cpp, where a
    // stop finds a calibration unfinished), then the sources' side is asked to stop them, which finishes the
    // element; no end is sent to a graph that calibrates, and the pipeline is taken down.
    g_object_set(bin.elem_hmstitcher, "cancel-pending-work", TRUE, nullptr);
    VaStereoSourceElement::Finish(element, 0);
  } else {
    // The pass is over: the source delivers nothing more, the stitcher lets go of what it holds, and the
    // graph stops.
    VaStereoSourceElement::Interrupt(element);
    g_object_set(bin.elem_hmstitcher, "cancel-pending-work", TRUE, nullptr);
  }
  gst_element_set_state(pipeline, GST_STATE_NULL);
  const double stopped = std::chrono::duration<double>(std::chrono::steady_clock::now() - stopping).count();
  Expect(stopped < 10, "the pass's graph stops at once: " + std::to_string(stopped) + " s");
  completed.stop_seconds = stopped;
  if (completed.stopped) {
    // A stop is no failure: no element said one, before the stop or while the graph came down.
    while (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      Expect(
          false,
          std::string("a stopped pass says no failure: ") + GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) + ": " +
              (error ? error->message : "an error"));
      g_clear_error(&error);
      gst_message_unref(message);
    }
  }
  completed.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
  pairs.reset();
  gst_object_unref(bus);
  gst_object_unref(pipeline);
  if (!status.ok())
    return status;
  return completed;
}

void Said(const std::string& what, const Completed& pass) {
  std::cout << "AMD_CALIBRATION_PASS " << what << " seconds=" << pass.seconds << " pairs=" << pass.pairs
            << " taken=" << pass.taken << " handed-on=" << pass.handed_on << " not-handed-on=" << pass.not_handed_on
            << " inside=" << pass.inside << " pictures=" << pass.pictures << " pairs-out=" << pass.pairs_out
            << " end-at-sink=" << pass.ended << " stopped=" << pass.stopped << " down-in=" << pass.stop_seconds
            << std::endl;
  Expect(
      pass.taken == pass.handed_on + pass.not_handed_on + pass.inside,
      what + ": every batch the stitcher took is handed on, not handed on or inside");
  Expect(pass.pictures <= pass.handed_on, what + ": every picture at the sink is a batch the stitcher handed on");
  Expect(pass.taken > 0 && pass.taken <= pass.pairs, what + ": the stitcher took pairs of the source's");
  Expect(
      pass.pairs_out == pass.pictures + pass.not_handed_on,
      what + ": the source's pairs out are the pictures and the batches not handed on");
}

void Run(const char* application, bool automatic_mask, unsigned frames) {
  const char* id = std::getenv("HSTREAM_AMD_TEST_GAME_ID");
  const char* start = std::getenv("HSTREAM_AMD_TEST_START_SECONDS");
  Check(id && start, "Set HSTREAM_AMD_TEST_GAME_ID and HSTREAM_AMD_TEST_START_SECONDS");
  const std::string name = automatic_mask ? "a first-frame mask" : "a mask of the last pair";
  Game game;
  game.launch = Take(
      program::LoadProgramLaunchConfig(
          id,
          application,
          {"stitching.max_output_width=2048,pipeline.hmstitcher.calibration-frame-count=" + std::to_string(frames)},
          {},
          program::LaunchStages::kStitching));
  auto& launch = game.launch;
  const auto position = GstClockTime(std::llround(std::stod(start) * 1000)) * GST_MSECOND;
  const auto reference = stitching::FormatRinkMaskFrameTime(automatic_mask ? 0 : static_cast<int64_t>(position));
  launch.configuration.values["stitching"]["stitch_frame_time"] = reference;
  const GstClockTime playback_start = automatic_mask ? position : 0;

  // The private game, as the launcher's graph test makes one: the cameras' links, the settings the solve is
  // made from, and a calibration reserved for this test's owner.
  gchar* made = g_dir_make_tmp("hstream-amd-calibration-passes-XXXXXX", nullptr);
  Check(made != nullptr, "Cannot make the private game");
  game.directory = made;
  g_free(made);
  const fs::path& directory = game.directory;
  struct Removed {
    fs::path path;
    ~Removed() {
      std::error_code ignored;
      fs::remove_all(path, ignored);
    }
  } removed{directory};
  Check(game_storage::EnsureStateDirectory(directory));
  YAML::Node config;
  config["stitching"] = YAML::Clone(launch.saved_game["stitching"]);
  for (const char* key :
       {"calibration_frame_selection", "calibration_frame_inputs_fingerprint", "manual_control_points"})
    config["stitching"].remove(key);
  config["stitching"]["calibration_frame_count"] = frames;
  config["stitching"]["max_output_width"] = 2048;
  // A mask of a selected time is of the recording's last pair: a time inside that pair's interval.
  const std::string mask_time = automatic_mask ? "auto" : "-00:00:00.001";
  launch.configuration.values["stitching"]["rink_mask_frame_time"] = mask_time;
  config["stitching"]["rink_mask_frame_time"] = mask_time;
  config["stitching"]["control_point_matcher"] = "akaze-hamming";
  config["stitching"]["control_point_filtering"]["epipolar_ransac"] = true;
  config["stitching"]["control_point_filtering"]["homography_consistency"] = true;
  config["game"] = YAML::Clone(launch.saved_game["game"]);
  game.owner = "amd-calibration-passes-test";
  const std::string& owner = game.owner;
  auto state = config["hstream_ui"]["stitching_calibration"];
  state["status"] = "pending";
  state["stale_from"] = "input";
  state["invalidation_id"] = owner;
  state["artifacts_invalidated"] = true;
  state["control_points"] = 500;
  launch.configuration.values["hstream_ui"]["stitching_calibration"]["control_points"] = 500;
  state["frame_count"] = frames;
  for (size_t side = 0; side < launch.chapters.size(); ++side) {
    std::vector<std::string> names;
    for (auto& chapter : launch.chapters[side]) {
      const auto local = directory / chapter.filename();
      fs::create_symlink(fs::canonical(chapter), local);
      chapter = local;
      names.push_back(local.filename().string());
    }
    config["game"]["videos"][side ? "right" : "left"] = names;
  }
  Check(
      stitching::reserve_stitching_backend_generation_in_config(
          config, owner, Take(stitching::read_stitching_backend_choices(config))));
  config["stitching"].remove("stitch_frame_time");
  state["backend_generation"]["stitch_frame_time"] = reference;
  Check(stitching::bind_stitching_capture_reference(config, owner, automatic_mask ? 0 : position, playback_start));
  const auto path = game_storage::StatePath(directory, "config.yaml");
  {
    std::ofstream stream(path);
    stream.exceptions(std::ios::failbit | std::ios::badbit);
    stream << config;
  }
  const auto read_saved = [&] { return YAML::LoadFile(path.string()); };
  g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", owner.c_str(), TRUE);
  game.camera_fingerprint = Take(stitching::CalibrationCameraFingerprint(config));
  launch.game = directory;

  // The cameras, as the sources' side makes the element's settings from a launch: each camera's chapters,
  // its codec and the size it is displayed at from its first chapter's header, its own rate, the saved
  // flips; ten bits, as the launcher's passes stitch.
  Check(gpu::SetVaImportMode(launch.amd.va_import));
  for (size_t camera = 0; camera < 2; ++camera) {
    auto& made_camera = game.cameras.cameras[camera];
    made_camera.chapters = launch.chapters[camera];
    const auto track =
        Take(media::ReadMp4VideoTrack(made_camera.chapters.front(), launch.amd.operation_timeout_ns, {}));
    const auto format = Take(stitching::ReadCameraTrackFormat(made_camera.chapters.front().string()));
    made_camera.codec = track.codec == media::VideoCodec::kHevc ? gpu::VaVideoCodec::kHevc : gpu::VaVideoCodec::kH264;
    made_camera.display_width = track.displayWidth();
    made_camera.display_height = track.displayHeight();
    made_camera.fps_n = format.fps_n;
    made_camera.fps_d = format.fps_d;
    made_camera.correction = launch.flips[camera];
  }
  game.cameras.gpu_id = static_cast<unsigned>(launch.amd.gpu_id);
  game.cameras.decoded_format = GST_VIDEO_FORMAT_P010_10LE;
  game.cameras.queued_pairs = launch.amd.reader_queue_frames;
  game.cameras.reader_pool_frames = launch.amd.graph_reader_pool_frames;
  // The cameras' compressed packets are read ahead as the sources' side has the element read them: the
  // launch's own settings (`playback.read_ahead`). A launch whose settings switch it off plays these passes
  // behind the reader without it, which is another test than the application's passes are.
  game.cameras.read_ahead = launch.amd.compressed_queues.input;
  Expect(
      game.cameras.read_ahead.time > 0,
      "the passes' source reads its compressed packets ahead, as the launch's settings say: " +
          std::to_string(game.cameras.read_ahead.time / GST_MSECOND) + " ms");
  game.cameras.operation_timeout = launch.amd.operation_timeout_ns;
  game.cameras.cancellation_poll = launch.amd.cancellation_poll_ns;

  // The synchronized recording's length and its last pair's time, which a mask of a selected time is placed
  // by: the launcher's own reader says them, and is gone before a pass begins.
  GstClockTime duration = 0, last_pair = 0;
  {
    gpu::VaStereoVideoConfig inputs;
    inputs.chapters = launch.chapters;
    inputs.frame_offsets = launch.frame_offsets;
    const auto node = Take(gpu::VaOutputPool::RenderNodeForDevice(launch.amd.gpu_id));
    for (size_t camera = 0; camera < 2; ++camera)
      inputs.readers[camera] = {
          game.cameras.cameras[camera].codec,
          GST_VIDEO_FORMAT_P010_10LE,
          node.string(),
          launch.amd.reader_queue_frames,
          launch.amd.operation_timeout_ns,
          launch.amd.cancellation_poll_ns,
          launch.amd.graph_reader_pool_frames};
    const auto reader = Take(gpu::VaStereoVideo::Create(inputs, {}));
    duration = reader->duration();
    last_pair = reader->last_pair_time();
  }
  Check(duration > position + 2 * GST_SECOND, "The recording is shorter than the test's start");

  // The pass that solves.
  Pass alignment;
  alignment.kind = automatic_mask ? Kind::kAlignmentWithAutoMask : Kind::kAlignment;
  alignment.run_generation = "alignment";
  alignment.mask_time = mask_time;
  alignment.position = alignment.seek = position;
  alignment.playback_start = playback_start;
  // A stop in the solve, half a second after the stitcher took its pair: the worker is at work on it.
  {
    Pass stopped = alignment;
    stopped.run_generation = "alignment-stopped";
    const auto run = RunPass(game, stopped, 0.5);
    Expect(run.ok() && run->stopped, name + ": the pass that solves is stopped: " + run.status().ToString());
    if (run.ok()) {
      Said(name + ", the pass that solves, stopped", *run);
      Expect(run->pictures == 0 && !run->ended, name + ": a stopped solve hands the sink no picture and no end");
    }
    Expect(
        !fs::exists(game_storage::StatePath(directory, "stitching_generation_id")),
        name + ": a stopped solve publishes no generation");
    Expect(
        read_saved()["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "pending",
        name + ": and leaves the calibration pending under its owner");
  }
  const auto solved = RunPass(game, alignment);
  Expect(solved.ok(), name + ": the pass that solves completes: " + solved.status().ToString());
  if (!solved.ok())
    return;
  Said(name + ", the pass that solves", *solved);
  Expect(!solved->hugin_generation.empty(), name + ": the solve names its generation");
  Expect(
      fs::exists(game_storage::StatePath(directory, "stitching_generation_id")) &&
          fs::exists(game_storage::StatePath(directory, "autooptimiser_out.pto")),
      name + ": the game has the alignment's files");
  // A solve from more than one pair: the stitcher takes each pair it samples and hands on the last alone.
  if (frames > 1)
    Expect(
        solved->not_handed_on == frames - 1 && solved->pairs_out == solved->pictures + frames - 1,
        name + ": the pairs the solve sampled before its last are batches not handed on, and count as out: " +
            std::to_string(solved->not_handed_on));
  if (automatic_mask) {
    const auto frame = read_saved()["rink"]["mask_frame"];
    Expect(
        frame["selection"].as<std::string>("") == "auto" && frame["sources"].size() == 2 &&
            !frame["input_id"].IsDefined() && !solved->mask_fingerprint.empty(),
        name + ": the mask of the first frame is bound to the pair it was made from");
    return;
  }
  Expect(!read_saved()["rink"]["mask_frame"].IsDefined(), name + ": the pass that solves makes no mask");
  Expect(solved->mask_fingerprint.empty(), name + ": and names none");
  // The launcher marks the alignment complete between its two passes, by the generation the graph named.
  Check(program::CompleteProgramAlignment(launch, owner, solved->hugin_generation, game.camera_fingerprint, false));

  // The pass that makes the mask of the recording's last pair: the source takes that pair and stands at the
  // recording's end while the stitcher's worker is at work on it.
  Pass mask;
  mask.kind = Kind::kTimedMask;
  mask.run_generation = "mask";
  mask.mask_time = mask_time;
  mask.position = duration - GST_MSECOND;
  mask.seek = std::min(mask.position, last_pair);
  mask.playback_start = playback_start;
  mask.expected_hugin_generation = solved->hugin_generation;
  // A stop in the mask's pass, a second after the stitcher took the recording's last pair: the source has
  // no further pair to read and stands at the recording's end behind the one it took, which is inside the
  // stitcher while its worker makes the mask.
  {
    Pass stopped = mask;
    stopped.run_generation = "mask-stopped";
    const auto run = RunPass(game, stopped, 1.0);
    Expect(run.ok() && run->stopped, name + ": the pass that makes the mask is stopped: " + run.status().ToString());
    if (run.ok()) {
      Said(name + ", the pass that makes the mask, stopped", *run);
      Expect(run->pairs == 1, name + ": the source had taken the recording's last pair and stood at its end");
      Expect(run->pictures == 0 && !run->ended, name + ": a stopped mask hands the sink no picture and no end");
    }
    Expect(!read_saved()["rink"]["mask_frame"].IsDefined(), name + ": a stopped mask publishes no mask");
  }
  const auto masked = RunPass(game, mask);
  Expect(masked.ok(), name + ": the pass that makes the mask completes: " + masked.status().ToString());
  if (!masked.ok())
    return;
  Said(name + ", the pass that makes the mask", *masked);
  Expect(masked->hugin_generation == solved->hugin_generation, name + ": the mask is of the solve's generation");
  Expect(masked->pairs == 1, name + ": the source took the recording's last pair and no other");
  const auto frame = read_saved()["rink"]["mask_frame"];
  Expect(
      frame["selection"].as<std::string>("") == mask_time &&
          frame["recording_time_ns"].as<uint64_t>(0) == mask.position &&
          !frame["input_id"].as<std::string>("").empty() && frame["sources"].size() == 2 &&
          !masked->mask_fingerprint.empty(),
      name + ": the mask is bound to the frame of its time");
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    Check(argc == 2, "The hardware test requires the application's configuration");
    Check(program::LoadAmdGraphPlugins());
    Check(register_hstream_batch_demux(), "The batch demux does not register");
    // The name the application gives its converter on AMD, whichever of the two names its document saved.
    Check(
        hm::deepstream::set_video_converter_element_name(hm::deepstream::kDsxVideoConvertElement),
        "The converter's name is not taken");
    Run(argv[1], false, 1);
    Run(argv[1], true, 3);
  } catch (const std::exception& error) {
    std::cout << "FAILED: " << error.what() << std::endl;
    ++failures;
  }
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
