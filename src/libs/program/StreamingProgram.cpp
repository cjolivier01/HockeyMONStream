#include "hstream/src/libs/program/StreamingProgram.h"

#include <gst-nvevent.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/ProgramRuntimeControl.h"
#include "hstream/src/libs/program/RotationControls.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "hstream/src/libs/scoreboard/CameraClock.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace hm::program {
namespace {
namespace fs = std::filesystem;
using Object = std::unique_ptr<GstElement, decltype(&gst_object_unref)>;
using Pad = std::unique_ptr<GstPad, decltype(&gst_object_unref)>;
struct RunError {
  absl::Status status;
};
void Check(absl::Status status) {
  if (!status.ok())
    throw RunError{std::move(status)};
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.status());
  return std::move(*result);
}
void Require(bool value, const std::string& message) {
  if (!value)
    throw RunError{absl::FailedPreconditionError(message)};
}

void LoadPlugin(const fs::path& file, std::initializer_list<const char*> factories) {
  GError* error{};
  auto* plugin = gst_plugin_load_file(file.c_str(), &error);
  auto cleanup = absl::MakeCleanup([&] {
    if (plugin)
      gst_object_unref(plugin);
    g_clear_error(&error);
  });
  Require(plugin, "Cannot load " + file.string() + ": " + (error ? error->message : "missing plugin"));
  const char* filename = gst_plugin_get_filename(plugin);
  Require(filename && fs::equivalent(file, filename), "Unexpected Program plugin file for " + file.string());
  for (auto name : factories) {
    auto* factory = gst_element_factory_find(name);
    auto* owner = factory ? gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory)) : nullptr;
    const bool matches = owner == plugin;
    if (owner)
      gst_object_unref(owner);
    if (factory)
      gst_object_unref(factory);
    Require(matches, file.string() + " does not own the active " + name + " factory");
  }
}
// The plugins this executable was built with. Bazel makes an executable a
// runfiles tree of its own only when it is itself asked for; a test that takes
// the executable as data finds the same files in the output tree beside it.
fs::path PluginDirectory() {
  const auto executable = fs::canonical("/proc/self/exe");
  const fs::path runfiles(executable.string() + ".runfiles/kstream/src/gst-plugins");
  std::error_code missing;
  if (fs::is_directory(runfiles, missing))
    return runfiles;
  // Only where the executable still sits in its output tree, at
  // <output tree>/src/apps/hstream-cli. A copy elsewhere has no plugins beside it.
  const auto package = executable.parent_path();
  const auto sources = package.parent_path().parent_path();
  Require(
      package.filename() == "hstream-cli" && package.parent_path().filename() == "apps" && sources.filename() == "src",
      "Cannot find the Program plugins built with " + executable.string());
  return sources / "gst-plugins";
}
GstElement* Add(GstElement* graph, GstElement* element, const char* name) {
  Require(element, std::string("Missing Program element ") + name);
  if (!gst_bin_add(GST_BIN(graph), element)) {
    gst_object_unref(element);
    throw RunError{absl::InternalError(std::string("Cannot attach ") + name)};
  }
  return element;
}
struct Observations {
  // The stitched output this run produces: the pinned calibration, unrotated,
  // at its canvas. Every frame must carry it.
  std::string generation;
  std::mutex mutex;
  std::condition_variable changed;
  uint64_t frames = 0, tracks = 0, progress_generation = 0;
  // Where the run has no Program output, the Program path still works on
  // every pair, and its picture is dropped at its end. These are whether the
  // run has that end, and the pairs whose picture has reached it.
  bool program_end = false;
  uint64_t ended = 0;
  static GstPadProbeReturn OnProgramEnd(GstPad*, GstPadProbeInfo*, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    {
      std::lock_guard lock(self.mutex);
      ++self.ended;
    }
    self.changed.notify_all();
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn OnTracks(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    auto* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
    auto* frame = batch && batch->num_frames_in_batch == 1 && batch->frame_meta_list
        ? static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data)
        : nullptr;
    const auto* epoch = frame ? stitching::find_stitched_output_generation_meta(frame) : nullptr;
    if (!epoch || epoch->generation() != self.generation) {
      auto* element = gst_pad_get_parent_element(pad);
      GST_ELEMENT_ERROR(
          element, STREAM, FAILED, ("The stitched output is not the saved calibration's unrotated output"), (nullptr));
      gst_object_unref(element);
      return GST_PAD_PROBE_DROP;
    }
    self.tracks += frame->num_obj_meta;
    return GST_PAD_PROBE_OK;
  }
};
// Adds entries, each led by a semicolon, to an element's private settings
// before the graph starts and the element reads them.
void AppendPrivateConfig(GstElement* element, const std::string& entries) {
  gchar* properties = nullptr;
  g_object_get(element, "plugin-private-config", &properties, nullptr);
  const auto extended = std::string(properties ? properties : "") + entries;
  g_free(properties);
  g_object_set(element, "plugin-private-config", extended.c_str(), nullptr);
}
// The SDK's metadata copy leaves a frame's pipeline size unset on the
// converter's output. The NVIDIA field mask element fills it in from the
// surface. Here the detector comes first and checks it, so the Program path's
// copy, which has the panorama's own size, gets it back as it leaves the
// converter.
GstPadProbeReturn RestorePipelineSize(GstPad*, GstPadProbeInfo* info, gpointer) {
  auto* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
  for (auto* node = batch ? batch->frame_meta_list : nullptr; node; node = node->next) {
    auto* frame = static_cast<NvDsFrameMeta*>(node->data);
    if (!frame->pipeline_width && !frame->pipeline_height) {
      frame->pipeline_width = frame->source_frame_width;
      frame->pipeline_height = frame->source_frame_height;
    }
  }
  return GST_PAD_PROBE_OK;
}
// The stitched archive is written as ten-bit HEVC. It must be fed the
// stitcher's ten-bit panorama: an eight-bit one would be encoded without the
// precision its stream claims.
GstPadProbeReturn RequireTenBitPanorama(GstPad* pad, GstPadProbeInfo* info, gpointer) {
  auto* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  GstCaps* caps = nullptr;
  gst_event_parse_caps(event, &caps);
  const char* format =
      caps && gst_caps_get_size(caps) ? gst_structure_get_string(gst_caps_get_structure(caps, 0), "format") : nullptr;
  if (!format || !g_str_equal(format, "BGR10A2_LE")) {
    auto* element = gst_pad_get_parent_element(pad);
    GST_ELEMENT_ERROR(
        element, STREAM, FORMAT, ("The stitched archive was not given the stitcher's ten-bit panorama"), (nullptr));
    gst_object_unref(element);
  }
  return GST_PAD_PROBE_OK;
}
std::string CameraAngles(float left, float right) {
  return ";fixed-edge-rotation-angle-left=" + SerializeFixedEdgeRotationAngle(left) +
      ";fixed-edge-rotation-angle-right=" + SerializeFixedEdgeRotationAngle(right);
}

struct ProgramElements {
  // panorama is the tee after the stitcher, where a stitched archive is asked
  // for, and colour the caps filter that tells the Program path's converter
  // the panorama's colorimetry once the cameras' is known.
  GstElement *stitch, *tracker, *camera, *crop, *panorama, *colour;
  bool scoreboard_camera;
  std::vector<GstElement*> handoffs; // One for each Program output, in the request's order.
};

ProgramElements AddProgramElements(
    GstElement* graph,
    const StreamingProgramRequest& r,
    const fs::path& camera_config,
    const std::pair<int, int>& canvas,
    Observations& observed) {
  const auto& launch = r.launch;
  const auto& amd = launch.amd;
  const auto& out = r.program;
  const auto& cfg = launch.configuration.values;
  auto* stitch = Add(graph, gst_element_factory_make("hmstitcher", nullptr), "hmstitcher");
  auto* infer =
      Add(graph,
          Take(CreatePanoramaInfer(
              launch.inference_file,
              launch.inference,
              amd.gpu_id,
              amd.maximum_inference_io_bytes,
              amd.model_cache,
              launch.tiling,
              r.abort)),
          "hminfer");
  auto bounds = cfg["ice_boundaries"];
  auto* mask =
      Add(graph,
          Take(CreateSavedFieldMask(
              launch.game,
              bounds["raise_bbox_center_by_height_ratio"].as<float>(),
              bounds["lower_bbox_bottom_by_height_ratio"].as<float>())),
          "hmfieldmask");
  auto* tracker = Add(graph, Take(CreatePanoramaTracker(amd.tracker, 1)), "hmtracker");
  auto* camera = Add(graph, gst_element_factory_make("vpplaytracker", nullptr), "vpplaytracker");
  auto* crop = Add(graph, gst_element_factory_make("playcropper", nullptr), "playcropper");
  auto* demux = Add(graph, gst_element_factory_make("hstreambatchdemux", nullptr), "hstreambatchdemux");
  std::vector<GstElement*> handoffs;
  // Budget serialized setup and per-camera stream events alongside queued frames.
  for (const auto& output : r.outputs)
    if (!output.panorama)
      handoffs.push_back(Add(graph, NewProgramHandoffSink(8 + amd.reader_queue_frames), "Program handoff"));
  // This runner stitches in high bit depth, and there the tone controls
  // belong to the stitcher, as the NVIDIA configurator places them: the
  // panorama carries them into the Program picture and the stitched archive
  // alike, and the cropper is given none.
  std::ostringstream stitch_properties;
  stitch_properties << "one-pass-mode=0;high-bit-depth=1;fused-rgb10-remap=1;blend-mode=" << launch.blend.mode
                    << ";blend-feather-fraction=" << launch.blend.feather_fraction
                    << ";minimize-blend=" << launch.minimize_blend
                    << ";compact-workspace=" << amd.compact_stitch_workspace
                    << ";shadow-lift=" << out.render.shadow_lift_percent
                    << ";shadow-lift-black-point=" << out.render.lift_shadow_black_point
                    << ";exposure=" << out.render.exposure;
  const auto stage = cfg["pipeline"];
  g_object_set(
      stitch,
      "plugin-type",
      "hmstitcher",
      "gpu-id",
      guint(amd.gpu_id),
      "config-file",
      launch.game.c_str(),
      "num-output-buffers",
      stage["hmstitcher"]["num-output-buffers"].as<guint>(),
      "output-pool-extra-buffers",
      0u,
      "plugin-private-config",
      stitch_properties.str().c_str(),
      nullptr);
  // With rink framing the play tracker also reads the game's reviewed rink
  // map from the game's directory, which it is given here.
  const auto camera_properties =
      CameraAngles(launch.tracker_edge_angles.first, launch.tracker_edge_angles.second).substr(1) +
      (r.rink_framing ? Take(RinkFramingProperties(*r.rink_framing, launch.game.string())) : std::string());
  g_object_set(
      camera,
      "plugin-type",
      "vpplaytracker",
      "config-file",
      camera_config.c_str(),
      "gpu-id",
      guint(amd.gpu_id),
      "plugin-private-config",
      camera_properties.c_str(),
      nullptr);
  if (r.rink_map) {
    // The map shows the tracked players. The play tracker freezes them on
    // each frame, in the panorama's coordinates, when the players bit is set,
    // as the NVIDIA application sets it for its encoded rink map.
    guint flags = 0;
    g_object_get(camera, "preview-overlay-flags", &flags, nullptr);
    g_object_set(camera, "preview-overlay-flags", flags | 1u, nullptr);
  }
  const auto scoreboard =
      Take(ResolveScoreboardCropperProperties(launch.configuration, launch.game, out.width, out.height));
  // Saved corners are coordinates in one stitched output: the one this run
  // produces, which every frame is checked against.
  Require(
      scoreboard.saved_generation.empty() || scoreboard.saved_generation == observed.generation,
      "The saved scoreboard polygon belongs to another stitched output; select it again");
  std::ostringstream crop_properties;
  crop_properties << "transform-object-meta=1;no-crop=" << out.render.no_crop
                  << ";shadow-lift=0;shadow-lift-black-point=0;exposure=0"
                  << CameraAngles(out.render.fixed_edge_rotation_angle_left, out.render.fixed_edge_rotation_angle_right)
                  << scoreboard.text;
  g_object_set(
      crop,
      "plugin-type",
      "playcropper",
      "config-file",
      launch.game.c_str(),
      "gpu-id",
      guint(amd.gpu_id),
      "output-width",
      guint(out.width),
      "output-height",
      guint(out.height),
      "num-output-buffers",
      stage["hmplaycropper"]["num-output-buffers"].as<guint>(),
      "output-pool-extra-buffers",
      0u,
      "plugin-private-config",
      crop_properties.str().c_str(),
      nullptr);
  GstElement *panorama = nullptr, *colour = nullptr;
  if (handoffs.size() != r.outputs.size()) {
    // The stitched archive takes the stitcher's ten-bit panorama, so the
    // stitcher gives that to a tee. The Program path works in eight-bit RGBA
    // and converts a copy of its own behind a queue of one, as the NVIDIA
    // application's converter does at this place. The copy has its own
    // metadata, which the Program path changes while the archive branch reads
    // the panorama's.
    g_object_set(stitch, "high-bit-depth-output", TRUE, nullptr);
    panorama = Add(graph, gst_element_factory_make("tee", nullptr), "tee");
    Pad fed(gst_element_get_static_pad(panorama, "sink"), gst_object_unref);
    gst_pad_add_probe(fed.get(), GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, RequireTenBitPanorama, nullptr, nullptr);
    auto* queue = Add(graph, gst_element_factory_make("queue", nullptr), "queue");
    g_object_set(queue, "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64(0), nullptr);
    colour = Add(graph, gst_element_factory_make("capsfilter", nullptr), "capsfilter");
    auto* convert = Add(graph, gst_element_factory_make("dsxvideoconvert", nullptr), "dsxvideoconvert");
    g_object_set(convert, "gpu-id", guint(amd.gpu_id), "output-buffers", 1u, nullptr);
    // The copy is the whole panorama at its own size: the converter would
    // otherwise be free to choose another.
    auto* rgba = Add(graph, gst_element_factory_make("capsfilter", nullptr), "capsfilter");
    std::unique_ptr<GstCaps, decltype(&gst_caps_unref)> eight(
        gst_caps_new_simple(
            "video/x-raw",
            "format",
            G_TYPE_STRING,
            "RGBA",
            "width",
            G_TYPE_INT,
            canvas.first,
            "height",
            G_TYPE_INT,
            canvas.second,
            nullptr),
        gst_caps_unref);
    gst_caps_set_features(eight.get(), 0, gst_caps_features_new("memory:NVMM", nullptr));
    g_object_set(rgba, "caps", eight.get(), nullptr);
    Pad converted(gst_element_get_static_pad(rgba, "src"), gst_object_unref);
    gst_pad_add_probe(converted.get(), GST_PAD_PROBE_TYPE_BUFFER, RestorePipelineSize, nullptr, nullptr);
    Require(
        gst_element_link_many(stitch, panorama, queue, colour, convert, rgba, infer, nullptr),
        "Cannot link the panorama branch");
  } else {
    Require(gst_element_link(stitch, infer), "Cannot link the stitcher and the detector");
  }
  Require(
      gst_element_link_many(infer, mask, tracker, camera, crop, demux, nullptr),
      "Cannot link streaming Program elements");
  Pad src(gst_element_request_pad_simple(demux, "src_0"), gst_object_unref);
  // With no Program output the Program path still runs, for the camera and its
  // telemetry, and its picture is dropped where it leaves the cropper.
  GstElement* picture = nullptr;
  if (handoffs.empty()) {
    picture = Add(graph, gst_element_factory_make("fakesink", nullptr), "fakesink");
    // It must not keep the last picture: the cropper has one buffer to give.
    g_object_set(picture, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
    // No output reports a pair this path has finished, so the path's end does.
    observed.program_end = true;
    Pad end(gst_element_get_static_pad(picture, "sink"), gst_object_unref);
    gst_pad_add_probe(end.get(), GST_PAD_PROBE_TYPE_BUFFER, Observations::OnProgramEnd, &observed, nullptr);
  } else if (handoffs.size() == 1) {
    picture = handoffs.front();
  } else {
    // Every output borrows the cropper's one picture. A handoff holds its
    // producer until the graph is PLAYING, so each branch prerolls behind a
    // queue of one, which holds a reference to that picture and no copy of it.
    picture = Add(graph, gst_element_factory_make("tee", nullptr), "tee");
    for (auto* handoff : handoffs) {
      auto* queue = Add(graph, gst_element_factory_make("queue", nullptr), "queue");
      g_object_set(queue, "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64(0), nullptr);
      Require(gst_element_link_many(picture, queue, handoff, nullptr), "Cannot link a Program output branch");
    }
  }
  Pad input(gst_element_get_static_pad(picture, "sink"), gst_object_unref);
  Require(src && input && gst_pad_link(src.get(), input.get()) == GST_PAD_LINK_OK, "Cannot link demux and outputs");
  Pad meta(gst_element_get_static_pad(tracker, "src"), gst_object_unref);
  gst_pad_add_probe(meta.get(), GST_PAD_PROBE_TYPE_BUFFER, Observations::OnTracks, &observed, nullptr);

  return {stitch, tracker, camera, crop, panorama, colour, scoreboard.camera, std::move(handoffs)};
}

StreamingProgramResult Render(const StreamingProgramRequest& r) {
  const auto& launch = r.launch;
  const auto& amd = launch.amd;
  Require(!r.outputs.empty(), "Streaming Program needs an output");
  Require(bool(r.progress) && bool(r.reset_rates), "Streaming Program needs its playback record");
  // A recording is not closed as complete over archives nobody read back.
  Require(
      r.verify || !r.telemetry ||
          std::none_of(
              r.outputs.begin(),
              r.outputs.end(),
              [](const StreamingOutput& output) { return output.kind != VaProgramSinkKind::kDiscard; }),
      "A recording Program run with an archive needs its archives verified");
  const auto plugins = PluginDirectory();
  LoadPlugin(plugins / "gst-dsxvideoconvert/hip/libgstdsxvideoconvert.so", {"dsxvideoconvert"});
  LoadPlugin(plugins / "gst-videoprep/libgsthstreamvideoprep.so", {"hmstitcher", "vpplaytracker", "playcropper"});
  Require(register_hstream_batch_demux(), "Cannot register Program demux");
  Observations observed;
  std::pair<int, int> canvas; // The stitcher's panorama.
  {
    auto artifacts = Take(stitching::lock_stitching_artifacts_for_load(launch.game.string(), 0));
    Require(
        artifacts.artifact_lock && !artifacts.generation_id.empty(),
        "Streaming Program requires saved Hugin calibration");
    Check(ValidateLockedProgramCalibration(launch.game, r.calibration, *artifacts.artifact_lock));
    // An AMD launch is admitted with no post-stitch rotation, and the stitcher is given none.
    observed.generation = Take(
        stitching::stitched_output_generation_id(
            artifacts.generation_id, 0, artifacts.canvas_size.width, artifacts.canvas_size.height));
    canvas = {int(artifacts.canvas_size.width), int(artifacts.canvas_size.height)};
  }
  gchar* directory = g_dir_make_tmp("hstream-stream-camera-XXXXXX", nullptr);
  Require(directory, "Could not create private Program camera directory");
  const fs::path config_dir(directory);
  g_free(directory);
  auto remove_dir = absl::MakeCleanup([&] {
    std::error_code ec;
    fs::remove_all(config_dir, ec);
  });
  const auto camera_config = config_dir / "camera.yaml";
  YAML::Node doc;
  doc["play-tracker"] = launch.camera;
  {
    std::ofstream file(camera_config);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << doc;
    file.close();
  }

  Object graph(gst_pipeline_new("streaming-program"), gst_object_unref);
  Require(bool(graph), "Could not create Program graph");
  const auto [stitch, tracker, camera, crop, panorama, colour, scoreboard_camera, handoffs] =
      AddProgramElements(graph.get(), r, camera_config, canvas, observed);

  VaStereoSourceConfig source_config{};
  source_config.gpu_id = amd.gpu_id;
  source_config.queued_pairs = amd.reader_queue_frames;
  source_config.converter_buffers = amd.reader_queue_frames;
  for (unsigned i = 0; i < 2; ++i) {
    const auto& track = r.reader.video_info(i);
    source_config.cameras[i] = {launch.flips[i], track.displayWidth(), track.displayHeight()};
  }
  Pad entry(gst_element_get_static_pad(stitch, "sink"), gst_object_unref);
  auto source = Take(VaStereoGraphSource::Create(graph.get(), entry.get(), source_config, r.reader, r.start));
  auto* first = Take(r.reader.Peek());
  Require(first, "The requested start has no complete stereo frame");
  // The time of the first pair since the last seek. An output counts its
  // pictures' time from that pair.
  auto origin = first->time;
  // The run's first pair, from which the cropper counts the scoreboard
  // camera's frames.
  const auto first_time = first->time;
  const auto& left = first->cameras[0].info;
  const auto& right = first->cameras[1].info;
  Require(gst_video_colorimetry_is_equal(&left.colorimetry, &right.colorimetry), "Camera colorimetry differs");
  const auto& slower = int64_t(left.fps_n) * right.fps_d <= int64_t(right.fps_n) * left.fps_d ? left : right;
  // The pair clock's rate, kept for later: the first pair is the reader's, and only until it is read.
  const int pair_rate_n = slower.fps_n, pair_rate_d = slower.fps_d;
  if (colour) {
    // The converter needs the panorama's colorimetry in its caps, and the
    // stitcher's caps do not say it: the cameras' primaries and transfer, as
    // full-range RGB.
    GstVideoColorimetry packed = left.colorimetry;
    packed.matrix = GST_VIDEO_COLOR_MATRIX_RGB;
    packed.range = GST_VIDEO_COLOR_RANGE_0_255;
    gchar* name = gst_video_colorimetry_to_string(&packed);
    Require(name, "The cameras' colorimetry has no name for the Program path's converter");
    std::unique_ptr<GstCaps, decltype(&gst_caps_unref)> ten(
        gst_caps_new_simple(
            "video/x-raw", "format", G_TYPE_STRING, "BGR10A2_LE", "colorimetry", G_TYPE_STRING, name, nullptr),
        gst_caps_unref);
    g_free(name);
    gst_caps_set_features(ten.get(), 0, gst_caps_features_new("memory:NVMM", nullptr));
    g_object_set(colour, "caps", ten.get(), nullptr);
  }
  // The cropper finds the game's time from a picture's place on the pair
  // clock, which starts at zero with the first pair. Give it that pair's
  // frame number on the game's clock.
  if (scoreboard_camera)
    AppendPrivateConfig(crop, ScoreboardCameraTimeline(r.start, slower.fps_n, slower.fps_d));
  if (r.telemetry) {
    // The play tracker starts its database with the first picture. It is
    // told the directory, the game's name and the run's configuration, which
    // it reads from a file of this run's. The recording's samples count
    // their time from the first pair, so the configuration is given that
    // pair's time.
    Require(
        !r.telemetry->directory.empty() && bool(r.telemetry->run_configuration),
        "Program telemetry needs a directory and a run configuration");
    const auto& game_id = r.telemetry->game_id;
    const auto run_configuration = config_dir / "run-config.yaml";
    // The play tracker reads its settings as `key=value` between semicolons,
    // from a C string. The file's own path is under the temporary directory.
    for (const auto& value : {r.telemetry->directory.string(), game_id, run_configuration.string()})
      Require(
          value.find_first_of(std::string_view(";=\0", 3)) == std::string::npos,
          std::string("The play tracker cannot be told a value with ';', '=' or a NUL: ") + value.c_str());
    std::ofstream file(run_configuration, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    file << r.telemetry->run_configuration(origin);
    file.close();
    AppendPrivateConfig(
        camera,
        ";telemetry-db-dir=" + r.telemetry->directory.string() +
            (game_id.empty() ? std::string() : ";telemetry-game-id=" + game_id) +
            ";telemetry-run-config-file=" + run_configuration.string());
  }
  const auto remaining = r.reader.duration() - r.start;
  const auto horizon = std::min(remaining, r.clip_end ? *r.clip_end - r.start : r.limit.value_or(remaining));
  // An output reports a pair once it has taken the picture and that pair's
  // audio. The run has completed the pair when its slowest output has.
  std::vector<uint64_t> accepted(r.outputs.size(), 0);
  const auto delivered = [&](size_t output, uint64_t sequence, GstClockTime pts, GstClockTime duration) {
    {
      std::lock_guard lock(observed.mutex);
      accepted[output] = sequence + 1;
      // Each report moves one output on by one pair. When that raises the
      // least count, this output was the last to accept this pair.
      if (*std::min_element(accepted.begin(), accepted.end()) <= observed.frames)
        return;
      observed.frames = sequence + 1;
      // The run's place after this pair. A forward seek can take a run with
      // a time limit past its horizon: the record shows no place past it, and
      // takes its rates from the place itself.
      const auto place = origin + pts + duration - r.start;
      g_print(
          "HSTREAM_AMD_FRAME sequence=%" G_GUINT64_FORMAT " time-ns=%" G_GUINT64_FORMAT "\n", sequence, origin + pts);
      r.progress({place, horizon, duration, pair_rate_n, pair_rate_d, observed.progress_generation});
    }
    observed.changed.notify_all();
  };
  std::optional<media::AudioFormat> audio_format;
  if (r.audio) {
    auto header = Take(media::Mp4AudioReader::Create(r.audio->reader));
    Check(header->Open(launch.chapters[r.audio->camera].front()));
    audio_format = header->format();
  }
  // One bridge for each output, in the request's order. A Program output's
  // is its own; the stitched archive's belongs to its branch.
  std::vector<std::unique_ptr<VaProgramBridge>> owned;
  std::vector<std::unique_ptr<VaStitchedArchiveBranch>> branches;
  std::vector<VaProgramBridge*> bridges;
  size_t program_output = 0;
  for (size_t index = 0; index < r.outputs.size(); ++index) {
    const auto& output = r.outputs[index];
    const bool archive = output.kind == VaProgramSinkKind::kHevcMp4 || output.kind == VaProgramSinkKind::kH264Mp4;
    Require(
        archive || output.kind == VaProgramSinkKind::kDiscard, "Unsupported streaming Program output " + output.name);
    Require(
        !output.panorama || (output.kind == VaProgramSinkKind::kHevcMp4 && output.interpolation && panorama),
        "The stitched archive is an HEVC archive with a filter");
    // The stitched archive describes the stitcher's whole panorama; its branch
    // fits that to the encoder, and the fit must be the size the caller named.
    GstVideoInfo video{};
    Require(
        gst_video_info_set_format(
            &video,
            output.kind == VaProgramSinkKind::kH264Mp4 ? GST_VIDEO_FORMAT_NV12 : GST_VIDEO_FORMAT_P010_10LE,
            output.panorama ? canvas.first : output.width,
            output.panorama ? canvas.second : output.height),
        "Invalid size for Program output " + output.name);
    video.fps_n = slower.fps_n;
    video.fps_d = slower.fps_d;
    video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    video.colorimetry = left.colorimetry;
    VaProgramSinkConfig sink{
        output.kind,
        amd.gpu_id,
        video,
        amd.output_pool_frames,
        amd.operation_timeout_ns,
        amd.cancellation_poll_ns,
        false,
        archive ? output.output_fd : -1,
        output.bitrate_kbps,
        output.keyframe_interval,
        amd.maximum_encoded_packet_bytes,
        0,
        nullptr,
        std::nullopt};
    // An output that writes nothing still reads and takes the recorded track,
    // so a run without archives finds the audio faults a run with them would.
    std::optional<VaBridgeAudio> audio;
    if (r.audio) {
      audio = VaBridgeAudio{r.audio->reader, launch.chapters[r.audio->camera], origin + r.audio_offset};
      sink.audio = VaProgramAudioConfig{
          *audio_format,
          r.audio->queue_samples,
          r.audio->bitrate,
          r.audio->alsa_device,
          false,
          r.audio->paced_playback};
    }
    const auto completed = [&delivered, index](uint64_t sequence, GstClockTime pts, GstClockTime duration) {
      delivered(index, sequence, pts, duration);
    };
    // Each archive draws the rink map on its own picture, at the size it is
    // encoded at. An output that writes nothing is not drawn on.
    const auto rink_map = r.rink_map && archive ? std::optional<VaBridgeRinkMap>(*r.rink_map) : std::nullopt;
    if (output.panorama) {
      Require(
          Take(
              VaStitchedArchiveBranch::OutputSize(
                  amd.gpu_id, GST_VIDEO_FORMAT_P010_10LE, canvas.first, canvas.second)) ==
              std::make_pair(output.width, output.height),
          "The stitched archive's size is not the panorama as the encoder takes it");
      branches.push_back(Take(
          VaStitchedArchiveBranch::Create(
              sink, std::move(audio), 1, 8 + amd.reader_queue_frames, *output.interpolation, completed, rink_map)));
      auto* branch = branches.back()->element();
      Require(
          gst_bin_add(GST_BIN(graph.get()), branch) && gst_element_link(panorama, branch),
          "Cannot link the stitched archive");
      bridges.push_back(&branches.back()->bridge());
      continue;
    }
    const auto filter = output.interpolation ? Take(playcropper::VaArchiveFilter(*output.interpolation))
                                             : gpu::RgbResizeFilter::kNearest;
    owned.push_back(
        Take(VaProgramBridge::Create(handoffs[program_output++], sink, filter, std::move(audio), completed, rink_map)));
    bridges.push_back(owned.back().get());
  }
  const auto cancel_outputs = [&] {
    for (auto* bridge : bridges)
      bridge->Cancel();
  };
  // A blocked producer must wake on downstream failure even when its bounded appsrc queues are full.
  std::atomic<bool> done{false};
  bool eos = false;
  absl::Status pipeline_status;
  auto& mutex = observed.mutex;
  auto& changed = observed.changed;
  auto* bus = gst_element_get_bus(graph.get());
  // The bus has one reader at a time. A seek reads it itself while it
  // replaces the sources: it reserves the bus, and the monitor, which goes on
  // looking for an abort, leaves the bus alone until the seek gives it back.
  bool bus_reserved = false, bus_read = false;
  std::thread monitor([&] {
    while (!done.load()) {
      r.poll_owner();
      GstMessage* message = nullptr;
      bool reading;
      {
        std::unique_lock lock(mutex);
        if (bus_reserved)
          changed.wait_for(
              lock, std::chrono::nanoseconds(amd.cancellation_poll_ns), [&] { return !bus_reserved || done.load(); });
        reading = bus_read = !bus_reserved;
      }
      if (reading) {
        message = gst_bus_timed_pop_filtered(
            bus, amd.cancellation_poll_ns, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        {
          std::lock_guard lock(mutex);
          bus_read = false;
        }
        changed.notify_all();
      }
      if (!message && !r.abort())
        continue;
      absl::Status status;
      if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
        GError* error{};
        gchar* debug{};
        gst_message_parse_error(message, &error, &debug);
        status = absl::InternalError(
            std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (error ? error->message : "stream error"));
        g_clear_error(&error);
        g_free(debug);
      } else if (r.abort())
        status = absl::CancelledError("Program aborted");
      if (message)
        gst_message_unref(message);
      {
        std::lock_guard lock(mutex);
        pipeline_status = status;
        eos = true;
      }
      changed.notify_all();
      if (!status.ok()) {
        source->Interrupt();
        r.reader.Cancel();
        cancel_outputs();
      }
      if (!status.ok())
        break;
      // Keep checking for abort while the encoder finishes its own EOS.
    }
  });
  const auto stop_monitor = [&] {
    done.store(true);
    changed.notify_all();
    if (monitor.joinable())
      monitor.join();
  };
  uint64_t submitted = 0;
  // The run has settled when every pair the source was given has been taken
  // by every output, and has left the Program path where that path has no
  // output to take it. An output has taken a pair when its bridge has handed
  // the picture and the pair's audio to the output's own pipeline; an
  // archive's muxer may still hold the last picture. Read with the mutex held.
  const auto settled = [&] {
    return observed.frames == submitted && (!observed.program_end || observed.ended == submitted);
  };
  // A pause is acknowledged when the run has settled, each output's own
  // pipeline is paused, and the scoreboard camera's deadlines stand still. No
  // operation of the run is waiting then, so the process can be stopped for
  // any length of time without a deadline running out under it.
  bool paused = false;
  const auto set_paused = [&](bool value) -> absl::Status {
    if (value) {
      std::unique_lock lock(mutex);
      if (!changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] { return eos || settled(); }))
        return absl::DeadlineExceededError("Timed out waiting for the Program outputs before a pause");
      if (!pipeline_status.ok())
        return pipeline_status;
    }
    for (auto* bridge : bridges) {
      const auto status = bridge->SetPaused(value);
      if (!status.ok())
        return status;
    }
    scoreboard::CameraClock::SetPaused(value);
    paused = value;
    // The time the run stood still is not part of its rates.
    if (!value)
      r.reset_rates();
    return absl::OkStatus();
  };
  // A seek ends one run of pairs and starts another. These are the pairs and
  // the video time of the runs before the current one, and the video time of
  // the current one: from its first pair to the end of the last pair the
  // source was given, on the recording's clock.
  uint64_t earlier_frames = 0;
  GstClockTime earlier_video = 0, covered = 0;
  // Where the run stands, from its start, on the recording's clock: the end
  // of the last pair the source was given, or the place a seek answered. A
  // jump counts from here. The outputs report a pair's end on their own
  // clocks, which can differ from this one by a nanosecond.
  GstClockTime stands = 0;
  const bool encoding = std::any_of(r.outputs.begin(), r.outputs.end(), [](const StreamingOutput& output) {
    return output.kind != VaProgramSinkKind::kDiscard;
  });
  // What a seek resets. A lambda of C++17 cannot capture a structured binding.
  GstElement* const seek_tracker = tracker;
  GstElement* const seek_cropper = scoreboard_camera ? crop : nullptr;
  // Returns whether the run was moved: a refusal is answered, moves nothing,
  // and leaves the command parser its turn.
  const auto seek = [&](int64_t amount, bool relative, uint64_t generation) -> absl::StatusOr<bool> {
    // An archive holds the run from its start to its end, and so does a
    // recording. A place named outright must lie inside the run.
    const char* refused = encoding                             ? "local-render-required"
        : r.telemetry                                          ? "recording-telemetry"
        : !relative && static_cast<uint64_t>(amount) > horizon ? "position-out-of-range"
                                                               : nullptr;
    if (refused) {
      g_print("HSTREAM_SEEK status=failed generation=%" G_GUINT64_FORMAT " reason=%s\n", generation, refused);
      return false;
    }
    // The outputs first take every pair the source was given, as before a
    // pause, so the flush finds no picture in work. A picture it cancelled
    // in the cropper's wait for the scoreboard camera would fail that element
    // for the rest of the run. A jump counts from where the run then stands.
    // A target outside the run is moved to the nearer end of it.
    {
      std::unique_lock lock(mutex);
      if (!changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] { return eos || settled(); }))
        return absl::DeadlineExceededError("Timed out waiting for the Program outputs before a seek");
      if (!pipeline_status.ok())
        return pipeline_status;
    }
    const auto position = relative ? static_cast<uint64_t>(std::clamp<__int128>(
                                         static_cast<__int128>(stands) + amount, 0, static_cast<__int128>(horizon)))
                                   : static_cast<uint64_t>(amount);
    // Each output retires its work on the old position, and counts no pair
    // of it after that. Then the graph is flushed under the same sequence
    // number, which is how an output tells the new position's pictures.
    const guint32 sequence = gst_util_seqnum_next();
    for (auto* bridge : bridges) {
      const auto status = bridge->BeginSeek(sequence);
      if (!status.ok())
        return status;
    }
    {
      std::unique_lock lock(mutex);
      earlier_frames += observed.frames;
      earlier_video += covered;
      observed.frames = observed.ended = submitted = 0;
      covered = 0;
      std::fill(accepted.begin(), accepted.end(), 0);
      bus_reserved = true;
      changed.wait(lock, [&] { return !bus_read; });
    }
    auto status = source->Seek(r.start + position, sequence, [](GstMessage*) {});
    {
      std::lock_guard lock(mutex);
      bus_reserved = false;
    }
    changed.notify_all();
    if (!status.ok())
      return status;
    // The flush leaves the tracker its tracks. Its stream is ended and
    // started again, as the NVIDIA application does at a seek, so the tracks
    // of the old position do not carry over. Object ids go on counting.
    if (!gst_element_send_event(seek_tracker, gst_nvevent_new_pad_deleted(0)) ||
        !gst_element_send_event(seek_tracker, gst_nvevent_new_pad_added(0)))
      return absl::InternalError("The tracker refused its reset at a seek");
    const auto next = r.reader.Peek();
    if (!next.ok())
      return next.status();
    // The flush ended the cropper's reading of the scoreboard camera. It
    // starts again at the pair the seek found, whose frame on the game's
    // clock is the first pair's and the pairs between the two. The frame
    // comes from the pair and not from the place asked for, so two seeks that
    // find the same pair give the cropper the same frame.
    if (seek_cropper && *next &&
        !gst_element_send_event(
            seek_cropper,
            gst_event_new_custom(
                GST_EVENT_CUSTOM_DOWNSTREAM_OOB,
                gst_structure_new(
                    "hstream-scoreboard-timeline",
                    "value",
                    G_TYPE_STRING,
                    ScoreboardCameraTimelineValue(
                        r.start,
                        pair_rate_n,
                        pair_rate_d,
                        gst_util_uint64_scale_round(
                            (*next)->time - first_time, pair_rate_n, guint64(pair_rate_d) * GST_SECOND))
                        .c_str(),
                    nullptr))))
      return absl::InternalError("The cropper refused the scoreboard camera's place at a seek");
    uint64_t reached;
    {
      std::lock_guard lock(mutex);
      if (*next)
        origin = (*next)->time;
      // The place of the first pair found. Where the new place has none,
      // which is the recording's end, the run stands at its horizon.
      reached = *next ? (*next)->time - r.start : horizon;
    }
    stands = reached;
    // The recorded track is read from the new first pair's time.
    if (r.audio && *next)
      for (auto* bridge : bridges) {
        status = bridge->SetAudioOrigin(origin + r.audio_offset);
        if (!status.ok())
          return status;
      }
    // Rates measured before the jump do not hold after it.
    r.reset_rates();
    g_print(
        "HSTREAM_SEEK status=ok generation=%" G_GUINT64_FORMAT " position_ns=%" G_GUINT64_FORMAT "\n",
        generation,
        reached);
    return true;
  };
  auto shutdown = absl::MakeCleanup([&] {
    stop_monitor();
    gst_object_unref(bus);
    cancel_outputs();
    source.reset();
    // The camera clock is the process's. A run that ends paused leaves it running.
    if (paused)
      scoreboard::CameraClock::SetPaused(false);
  });
  Check(
      gst_element_set_state(graph.get(), GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE
          ? absl::InternalError("Program graph failed to enter PLAYING")
          : absl::OkStatus());
  auto control = Take(
      ProgramRuntimeControl::Create(
          STDIN_FILENO,
          amd.maximum_runtime_command_bytes,
          amd.cancellation_poll_ns,
          {set_paused,
           // The recorded audio of this runner's outputs goes into archives or
           // nowhere. No output plays it, so none is muted.
           [](bool) -> absl::StatusOr<size_t> { return size_t{0}; },
           [](const auto& line) { g_print("%s", line.c_str()); },
           // While the run is paused it waits here for a command. A failure
           // of the graph ends that wait, as a stop does.
           [&] {
             if (r.abort() || r.drain())
               return true;
             std::lock_guard lock(mutex);
             return !pipeline_status.ok();
           },
           [&](uint64_t generation) {
             std::lock_guard lock(observed.mutex);
             if (generation < observed.progress_generation) {
               g_print(
                   "HSTREAM_PROGRESS status=stale-reset generation=%" G_GUINT64_FORMAT
                   " active_generation=%" G_GUINT64_FORMAT " stage=0 instance=aggregate instances=1\n",
                   generation,
                   observed.progress_generation);
             } else {
               if (generation > observed.progress_generation)
                 r.reset_rates();
               observed.progress_generation = generation;
               g_print(
                   "HSTREAM_PROGRESS status=reset generation=%" G_GUINT64_FORMAT
                   " stage=0 instance=aggregate instances=1\n",
                   generation);
             }
             return absl::OkStatus();
           },
           seek,
           [](const std::string& channel, uint64_t generation) {
             g_print(
                 "HSTREAM_PREVIEW channel=%s status=unavailable generation=%" G_GUINT64_FORMAT
                 " message=Archive has no preview\n",
                 channel.c_str(),
                 generation);
             return absl::OkStatus();
           },
           [](const pipeline_internal::PreviewOverlayCommand& command) {
             const auto& s = command.selection;
             g_print(
                 "HSTREAM_PREVIEW_OVERLAYS status=failed generation=%" G_GUINT64_FORMAT
                 " players=%u play=%u rink=%u reason=preview-unavailable\n",
                 command.generation,
                 unsigned(s.players),
                 unsigned(s.play),
                 unsigned(s.rink));
             return absl::OkStatus();
           },
           r.stop}));
  // While the run is paused no picture comes, and nothing else looks at an
  // output's own pipeline: an encoder can reject a packet it was handed
  // before the pause. Its failure ends the wait for a command, and the run.
  control->SetIdle([&]() -> absl::Status {
    for (auto* bridge : bridges) {
      const auto status = bridge->Poll();
      if (!status.ok())
        return status;
    }
    return absl::OkStatus();
  });
  g_print("HSTREAM_AMD_PREPARATION state=ready\n");
  // The rates count from here, as the default runner's do: the preparation is not part of them.
  r.reset_rates();
  const char* reason = "source-eos";
  for (;;) {
    // A run with nothing left to play ends, and takes no further command: a
    // pause now would hold a run that has finished. Only a run whose last
    // pair reached the recording's end asks. The question reads the next
    // pair, and a Stop that is already queued must neither wait for a picture
    // it will not play nor fail with it.
    if (r.start + stands >= r.reader.duration() && !Take(r.reader.Peek()))
      break;
    const auto command = control->Service();
    {
      // A failure of the graph is the run's, whatever the command answered.
      std::lock_guard lock(mutex);
      Check(pipeline_status);
    }
    // A stop cancels the wait for a command, and that is no failure. Any
    // other error a command's handling returned ends the run, stop or no stop.
    if (!(absl::IsCancelled(command) && r.drain()))
      Check(command);
    if (r.drain()) {
      reason = "interrupted";
      break;
    }
    gpu::StereoPairTiming timing{};
    // A seek may have moved the run, to the recording's end among other
    // places. Leave both camera pads active until the mux has delivered its
    // last pair.
    if (!Take(r.reader.Peek()))
      break;
    auto next = source->PushNext(&timing);
    {
      std::lock_guard lock(mutex);
      Check(pipeline_status);
    }
    if (!Take(std::move(next)))
      break;
    covered = timing.time - origin + timing.duration;
    stands = timing.time + timing.duration - r.start;
    const auto completed = earlier_video + covered;
    ++submitted;
    if (r.clip_end && timing.time >= *r.clip_end) {
      reason = "end-boundary";
      break;
    }
    if (!r.clip_end && r.limit && completed >= *r.limit) {
      reason = "time-limit";
      break;
    }
  }
  // A stop before the run's first pair leaves nothing to finish. A run whose
  // seek put it at the recording's end has no pair either, and ends as any
  // other does.
  if (!submitted && !earlier_frames && r.drain())
    return {0, 0, "interrupted", {}};
  // A stop can arrive while the run is paused. The outputs are resumed before
  // the graph is driven to its end, so no accepted pair is lost.
  if (paused)
    Check(set_paused(false));
  {
    std::unique_lock lock(mutex);
    Require(
        changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] { return eos || settled(); }),
        "Timed out waiting for final stereo pair (" + std::to_string(observed.frames) + "/" +
            std::to_string(submitted) + ")");
    Check(pipeline_status);
  }
  Check(source->End());
  {
    std::unique_lock lock(mutex);
    Require(
        changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] { return eos; }),
        "Timed out draining streaming Program graph");
    Check(pipeline_status);
  }
  for (auto* bridge : bridges)
    Check(bridge->Wait());
  Require(observed.frames == submitted, "Streaming Program frame count changed before publication");
  // Every output has ended. The caller checks what they wrote before the run
  // is declared complete.
  const auto frames = earlier_frames + submitted;
  if (r.verify)
    Check(r.verify(frames));
  if (!r.telemetry)
    return {frames, observed.tracks, r.drain() ? "interrupted" : reason, {}};
  // The recording is complete only when the run is. The monitor is stopped,
  // and whatever it left on the bus is read here, so an error posted up to
  // this point fails the run. The last look at the abort is the cutoff: an
  // abort seen by it leaves the database to be marked failed, as does anything
  // that goes wrong below.
  stop_monitor();
  Check(pipeline_status);
  if (GstMessage* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
    GError* error = nullptr;
    gst_message_parse_error(message, &error, nullptr);
    const auto status = absl::InternalError(
        std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(message))) + ": " + (error ? error->message : "stream error"));
    g_clear_error(&error);
    gst_message_unref(message);
    Check(status);
  }
  Check(r.abort() ? absl::CancelledError("Program aborted") : absl::OkStatus());
  // Say that every picture reached every output. Then stop the whole graph
  // while the source is still part of it, so that an element that does not
  // stop is seen, and only then let the play tracker close the database.
  Require(
      gst_element_send_event(
          camera,
          gst_event_new_custom(
              GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty("hstream-playtracker-telemetry-eos"))),
      "The play tracker refused the Program telemetry outcome");
  GstState state = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
  Require(
      gst_element_set_state(graph.get(), GST_STATE_NULL) == GST_STATE_CHANGE_SUCCESS &&
          gst_element_get_state(graph.get(), &state, &pending, 0) == GST_STATE_CHANGE_SUCCESS &&
          state == GST_STATE_NULL && pending == GST_STATE_VOID_PENDING,
      "Program graph did not finish shutting down");
  std::move(shutdown).Invoke();
  g_object_set(camera, "finalize-telemetry", TRUE, nullptr);
  gboolean finalized = FALSE;
  gchar* path = nullptr;
  g_object_get(camera, "last-property-set-ok", &finalized, "telemetry-output-path", &path, nullptr);
  const fs::path database(path ? path : "");
  g_free(path);
  Require(finalized && !database.empty(), "Program telemetry did not finalize");
  return {frames, observed.tracks, r.drain() ? "interrupted" : reason, database};
}
} // namespace

absl::StatusOr<StreamingProgramResult> RunStreamingProgram(const StreamingProgramRequest& request) {
  try {
    return Render(request);
  } catch (const RunError& e) {
    return e.status;
  } catch (const std::exception& e) {
    return absl::InvalidArgumentError(e.what());
  }
}
} // namespace hm::program
