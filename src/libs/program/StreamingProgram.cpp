#include "hstream/src/libs/program/StreamingProgram.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"

#include <gst-nvevent.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string_view>
#include <thread>

#include "absl/cleanup/cleanup.h"
#include "absl/strings/str_cat.h"
#include "hstream/src/apps/apps-common/EncoderDimensionFit.h"
#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/gst-plugins/gst-fieldmask/SavedFieldMask.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/gst-plugins/gst-hmtracker/PanoramaTracker.h"
#include "hstream/src/gst-plugins/gst-telemetry-replay/TelemetryReplayElement.h"
#include "hstream/src/libs/media/ClipFrames.h"
#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/LiveRotationEpoch.h"
#include "hstream/src/libs/program/OutputEpochs.h"
#include "hstream/src/libs/program/PipelineInspector.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/ProgramRuntimeControl.h"
#include "hstream/src/libs/program/RotationControls.h"
#include "hstream/src/libs/program/RuntimeProperties.h"
#include "hstream/src/libs/program/ScoreboardCropperProperties.h"
#include "hstream/src/libs/program/ScoreboardSelectionWatch.h"
#include "hstream/src/libs/program/ToneControls.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/program/VaSinkConversion.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"
#include "hstream/src/libs/scoreboard/CameraClock.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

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

GstElement* Add(GstElement* graph, GstElement* element, const char* name) {
  Require(element, std::string("Missing Program element ") + name);
  if (!gst_bin_add(GST_BIN(graph), element)) {
    gst_object_unref(element);
    throw RunError{absl::InternalError(std::string("Cannot attach ") + name)};
  }
  return element;
}
struct Observations {
  // Every frame carries the pinned calibration, the rotation applied to it and
  // the canvas. This is the output the run is launched on.
  std::string generation;
  // That output, and each one a live rotation gives the stitcher after it,
  // with what became of the pairs the cameras were given. Read and written
  // with the mutex held. `produced` is each output the stitcher has put out a
  // frame of, in order.
  std::optional<OutputEpochs> epochs;
  std::vector<OutputEpoch> produced;
  // Set where the run ends with a live rotation still pending: the pairs that
  // waited behind the mask are not played, and their frames stop at the
  // stitcher's source pad. The first of them that is of another output than
  // the one the run was on says that the mask it waited behind is made.
  bool abandon = false, mask_made = false;
  std::mutex mutex;
  std::condition_variable changed;
  uint64_t frames = 0, tracks = 0, progress_generation = 0;
  // Where the run has no Program output, the Program path still works on
  // every pair, and its picture is dropped at its end. These are whether the
  // run has that end, and the pairs whose picture has reached it.
  bool program_end = false;
  uint64_t ended = 0;
  std::function<void(uint64_t, GstClockTime)> discard;
  uint64_t discarded = 0;
  static GstPadProbeReturn OnDiscard(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    self.discard(self.discarded++, GST_BUFFER_PTS(buffer));
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn OnProgramEnd(GstPad*, GstPadProbeInfo*, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    {
      std::lock_guard lock(self.mutex);
      ++self.ended;
    }
    self.changed.notify_all();
    return GST_PAD_PROBE_OK;
  }
  // The output a buffer's one frame names, if it names one.
  static std::optional<OutputEpoch> Named(GstBuffer* buffer, NvDsFrameMeta** frame = nullptr) {
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    auto* only = batch && batch->num_frames_in_batch == 1 && batch->frame_meta_list
        ? static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data)
        : nullptr;
    if (frame)
      *frame = only;
    const auto* epoch = only ? stitching::find_stitched_output_generation_meta(only) : nullptr;
    if (!epoch)
      return std::nullopt;
    return OutputEpoch{epoch->generation(), epoch->authorization_id()};
  }
  static GstPadProbeReturn Fail(GstPad* pad, const absl::Status& status) {
    auto* element = gst_pad_get_parent_element(pad);
    GST_ELEMENT_ERROR(element, STREAM, FAILED, ("%s", std::string(status.message()).c_str()), (nullptr));
    gst_object_unref(element);
    return GST_PAD_PROBE_DROP;
  }
  // A frame leaves the stitcher. It is of the output the run is on, or of one
  // a live rotation has given the stitcher since: `epochs` says which pairs it
  // can be of, and counts the pairs before it that put out no frame.
  static GstPadProbeReturn OnStitched(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    NvDsFrameMeta* frame = nullptr;
    const auto named = Named(GST_PAD_PROBE_INFO_BUFFER(info), &frame);
    absl::Status status = named
        ? absl::OkStatus()
        : absl::FailedPreconditionError("The stitched frame belongs to a different output generation");
    uint64_t passed = 0;
    if (status.ok()) {
      std::lock_guard lock(self.mutex);
      if (self.abandon) {
        // A frame names an output once that output's mask is published. One
        // of the output the run was on left the stitcher's worker before the
        // worker came to the change, and says nothing.
        if (!(*named == self.epochs->current()))
          self.mask_made = true;
        self.changed.notify_all();
        return GST_PAD_PROBE_DROP;
      }
      // The pair's time is the frame's own. The buffer's is the mux's count.
      const auto stitched = self.epochs->Stitched(frame->buf_pts, *named);
      status = stitched.status();
      if (stitched.ok()) {
        passed = *stitched;
        if (self.produced.empty() || !(self.produced.back() == *named))
          self.produced.push_back(*named);
      }
    }
    if (!status.ok())
      return Fail(pad, status);
    // The stitcher dropped the pairs before this one, which it does under a
    // superseded publication. The tracker takes sequential frames only, so its
    // stream is ended and started again ahead of this frame, in the stream's
    // own order, as it is at a seek. Object ids go on counting.
    if (passed &&
        (!gst_pad_push_event(pad, gst_nvevent_new_pad_deleted(0)) ||
         !gst_pad_push_event(pad, gst_nvevent_new_pad_added(0))))
      return Fail(pad, absl::InternalError("The tracker's stream could not be started again after dropped pairs"));
    self.changed.notify_all();
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn OnTracks(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Observations*>(data);
    NvDsFrameMeta* frame = nullptr;
    const auto named = Named(GST_PAD_PROBE_INFO_BUFFER(info), &frame);
    bool produced = false;
    if (named) {
      // The frame is the one that left the stitcher, or the Program path's
      // copy of it: of an output the stitcher has put out.
      std::lock_guard lock(self.mutex);
      produced = std::find(self.produced.begin(), self.produced.end(), *named) != self.produced.end();
      // Program's tracker stands behind the rink mask's reader, which has
      // this frame's mask now. An epoch can be waiting for that.
      if (produced)
        self.epochs->Read(*named);
    }
    if (!produced)
      return Fail(pad, absl::FailedPreconditionError("The stitched frame belongs to a different output generation"));
    self.tracks += frame->num_obj_meta;
    self.changed.notify_all();
    return GST_PAD_PROBE_OK;
  }
  // Attached to a stitcher before the graph starts.
  void Watch(GstElement* stitch) {
    Pad out(gst_element_get_static_pad(stitch, "src"), gst_object_unref);
    gst_pad_add_probe(out.get(), GST_PAD_PROBE_TYPE_BUFFER, OnStitched, this, nullptr);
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
// A record is one line.
std::string OneLine(std::string_view text) {
  std::string line(text);
  std::replace_if(line.begin(), line.end(), [](char c) { return c == '\n' || c == '\r'; }, ' ');
  return line;
}

std::string CameraAngles(float left, float right) {
  return ";fixed-edge-rotation-angle-left=" + SerializeFixedEdgeRotationAngle(left) +
      ";fixed-edge-rotation-angle-right=" + SerializeFixedEdgeRotationAngle(right);
}

struct ProgramElements {
  // panorama is the tee after the stitcher, where a stitched archive is asked
  // for, and colour the caps filter that tells the Program path's converter
  // the panorama's colorimetry once the cameras' is known. tracked is the tee
  // after the play tracker, where the Stitched preview is asked for. cameras
  // is the tee before the stitcher, where a source channel's preview is.
  GstElement *stitch, *tracker, *camera, *crop, *panorama, *colour, *tracked, *cameras;
  // The cropper needs the scoreboard's timeline. The scoreboard is a camera's
  // picture, or its corners are nobody's choice yet and the cropper asks for
  // them at its first picture. A reader reads the board in the panorama, so
  // the stitcher leaves it untoned.
  bool scoreboard_timeline, scoreboard_camera, scoreboard_unselected, scoreboard_read_in_panorama;
  std::vector<GstElement*> handoffs; // One for each Program output, in the request's order.
};

GstElement* AttachCameraPreviews(GstElement* graph, GstElement* stitch, const StreamingProgramRequest& r) {
  // A source channel shows a camera's picture as the stitcher is given it:
  // the pair of them, behind a tee. The stitcher and the previews' branches
  // read the pair and its metadata, and none writes to them: the stitcher's
  // output carries metadata of its own.
  GstElement* cameras = nullptr;
  if (std::any_of(
          r.outputs.begin(), r.outputs.end(), [](const StreamingOutput& output) { return output.camera >= 0; })) {
    cameras = Add(graph, gst_element_factory_make("tee", nullptr), "tee");
    Require(gst_element_link(cameras, stitch), "Cannot link the cameras and the stitcher");
  }
  return cameras;
}

// The bounds of the frame a game keeps for a rink mask of a selected recording
// time, from the configuration. None where the mask's time is `auto`: that
// mask is made from the frame being stitched.
std::optional<stitching::RinkMaskInputLimits> KeptMaskFrame(const ProgramLaunchConfig& launch) {
  if (Take(stitching::read_rink_mask_frame_time(launch.configuration.values)) == "auto")
    return std::nullopt;
  return Take(stitching::ReadRinkMaskInputLimits(launch.configuration.values));
}

void ConfigurePlaybackStitcher(GstElement* stitch, const StreamingProgramRequest& r, double rotation) {
  const auto& launch = r.launch;
  const auto& amd = launch.amd;
  const auto& out = r.program;
  // This runner stitches in high bit depth, and there the tone controls
  // belong to the stitcher, as the NVIDIA configurator places them: the
  // panorama carries them into the Program picture and the stitched archive
  // alike, and the cropper is given none. The desktop sends its tone controls
  // to the element this record names: the stitcher when the precision is on.
  // The record says the precision is this runner's choice, and names no
  // sources, since it did not read their depth to make it.
  g_print("HSTREAM_HIGH_BIT_DEPTH mode=forced-on enabled=1 sources=0 unknown=0 minimum-source-bit-depth=0\n");
  std::ostringstream stitch_properties;
  // Program's stitcher runs as the NVIDIA application's does: in one pass,
  // making the rink mask of an output that has none. With the saved maps and
  // the saved mask that solves nothing and makes nothing. It is what lets a
  // live rotation, which gives the stitcher another output while it plays,
  // have that output's mask made before a frame of it leaves the stitcher.
  // Stitched playback binds no mask to its picture, and its stitcher makes none.
  stitch_properties << "one-pass-mode=" << !r.stitching_only
                    << ";high-bit-depth=1;fused-rgb10-remap=1;blend-mode=" << launch.blend.mode
                    << ";blend-feather-fraction=" << launch.blend.feather_fraction
                    << ";max-output-width=" << r.calibration.max_output_width
                    << ";use-cuda-pano-n=" << launch.use_cuda_pano_n
                    << ";compact-workspace=" << amd.compact_stitch_workspace;
  if (r.calibration.restart)
    stitch_properties << ExpectedHuginGenerationProperty(r.calibration.restart->hugin_generation);
  if (!r.stitching_only) {
    stitch_properties << ";calibrate-field-mask=1";
    // A mask of a selected recording time is made again from the frame the
    // game kept at that time, within these bounds, as the NVIDIA configurator
    // gives them.
    if (const auto kept = KeptMaskFrame(launch))
      stitch_properties << ";rink-mask-input-max-raw-bytes=" << kept->max_raw_bytes
                        << ";rink-mask-input-max-file-bytes=" << kept->max_file_bytes;
  }
  // The stitcher turns the panorama by this angle after stitching, and names
  // the angle in each frame's output generation. Everything after it reads
  // that name: the saved rink mask, the scoreboard's corners and the rink map
  // are each the turned output's own.
  stitch_properties << ";post-stitch-rotate-degrees=" << std::setprecision(17) << rotation;
  // The angle is the stitcher's own property too, set before the private
  // settings: the element applies the settings' exact number, and the property
  // then reads it for the Pipeline tab. Set after them, the property would
  // replace that number with one rounded to six decimals.
  if (std::abs(rotation) <= 360)
    g_object_set(stitch, "post-stitch-rotate-degrees", gdouble(rotation), nullptr);
  // A capture's receipt names the two camera frames of the picture it shows. The stitcher leaves them on each
  // panorama when a run that has a preview was launched for such receipts, as the NVIDIA application's
  // configuration asks its stitcher to.
  if (r.preview && PreviewCaptureMetadataEnabled())
    stitch_properties << ";emit-frame-pair-meta=1";
  const auto stage = launch.configuration.values["pipeline"];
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
      // The private string above is what the stitcher reads, and the typed
      // property is what a reader of the graph sees. Setting only the first
      // left the Pipeline tab saying high-bit-depth stitching was off while
      // the record beside it said it was on.
      "high-bit-depth",
      TRUE,
      nullptr);
  // The tone is given as the stitcher's own properties, as the NVIDIA
  // application gives it. A property then reads what the element applies:
  // the Pipeline tab shows it, and a batch of property commands that fails
  // puts it back.
  g_object_set(
      stitch,
      "shadow-lift",
      gdouble(out.render.shadow_lift_percent),
      "shadow-lift-black-point",
      gboolean(out.render.lift_shadow_black_point),
      "exposure",
      gdouble(out.render.exposure),
      nullptr);
}

ProgramElements AddStitchedPlaybackElements(
    GstElement* graph,
    const StreamingProgramRequest& r,
    Observations& observed,
    double rotation) {
  ProgramElements result{};
  result.stitch = Add(graph, gst_element_factory_make("hmstitcher", "hmstitcher0"), "hmstitcher");
  ConfigurePlaybackStitcher(result.stitch, r, rotation);
  // This stitcher tones the panorama as well. Where the game reads its board
  // through a layout and the corners were saved for the output stitched here,
  // they are left as the cameras gave them, as a Program run leaves them: the
  // Stitched preview and the layout editor's frame then show the board the
  // reader samples. The entry follows the rotation in the stitcher's settings,
  // which is the rotation of that output. A rotation during the playback
  // gives the stitcher an epoch, and the corners hold for this launch's
  // rotation alone: the turned picture is toned whole.
  const auto ungraded = StitchedPlaybackUngradedCorners(
      r.launch.configuration, r.launch.game, r.program.width, r.program.height, observed.generation);
  if (!ungraded.empty())
    AppendPrivateConfig(result.stitch, ungraded);
  observed.Watch(result.stitch);
  g_object_set(result.stitch, "high-bit-depth-output", TRUE, nullptr);
  result.cameras = AttachCameraPreviews(graph, result.stitch, r);
  const bool discard = r.outputs.front().kind == VaProgramSinkKind::kDiscard;
  auto* sink = discard ? Add(graph, gst_element_factory_make("fakesink", nullptr), "calibration discard")
                       : Add(graph, NewProgramHandoffSink(8 + r.launch.amd.reader_queue_frames), "stitched handoff");
  if (discard) {
    g_object_set(sink, "sync", FALSE, "async", FALSE, "enable-last-sample", FALSE, nullptr);
  } else {
    result.handoffs.push_back(sink);
  }
  auto* demux = Add(graph, gst_element_factory_make("hstreambatchdemux", nullptr), "stitched demux");
  Pad source(gst_element_request_pad_simple(demux, "src_0"), gst_object_unref);
  Pad input(gst_element_get_static_pad(sink, "sink"), gst_object_unref);
  Require(
      gst_element_link(result.stitch, demux) && source && input &&
          gst_pad_link(source.get(), input.get()) == GST_PAD_LINK_OK,
      "Cannot attach the stitched playback output");
  gst_pad_add_probe(input.get(), GST_PAD_PROBE_TYPE_BUFFER, Observations::OnTracks, &observed, nullptr);
  if (discard)
    gst_pad_add_probe(input.get(), GST_PAD_PROBE_TYPE_BUFFER, Observations::OnDiscard, &observed, nullptr);
  return result;
}

ProgramElements AddProgramElements(
    GstElement* graph,
    const StreamingProgramRequest& r,
    const fs::path& camera_config,
    const std::pair<int, int>& canvas,
    Observations& observed,
    double rotation) {
  const auto& launch = r.launch;
  const auto& amd = launch.amd;
  const auto& out = r.program;
  const auto& cfg = launch.configuration.values;
  // The stitcher, the play tracker and the cropper have the names the desktop
  // addresses in its runtime property commands.
  auto* stitch = Add(graph, gst_element_factory_make("hmstitcher", "hmstitcher0"), "hmstitcher");
  // The launch's `pipeline.primary-gie.interval`, where a configuration has
  // one, replaces the inference file's own, as the NVIDIA application's does.
  // The detector then passes that many frames by after each one it reads, and
  // the tracker carries its tracks over them.
  YAML::Node inference = YAML::Clone(launch.inference);
  if (const auto interval = cfg["pipeline"]["primary-gie"]["interval"]; interval.IsDefined())
    inference["property"]["interval"] = interval.as<int>();
  auto* infer = launch.telemetry_replay ? Add(graph,
                                              Take(
                                                  hm::gst::CreateTelemetryReplayElement(
                                                      launch.telemetry_replay,
                                                      hm::gst::TelemetryReplayStage::kDetection,
                                                      launch.telemetry_replay->component_id(),
                                                      "historical-detections")),
                                              "hmtelemetryreplay")
                                        : Add(graph,
                                              Take(CreatePanoramaInfer(
                                                  launch.inference_file,
                                                  inference,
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
              bounds["lower_bbox_bottom_by_height_ratio"].as<float>(),
              r.calibration.restart ? r.calibration.restart->mask_fingerprint : "")),
          "hmfieldmask");
  auto* tracker = launch.telemetry_replay && launch.telemetry_replay->mode() == recording::ReplayMode::kTracks
      ? Add(graph,
            Take(
                hm::gst::CreateTelemetryReplayElement(
                    launch.telemetry_replay,
                    hm::gst::TelemetryReplayStage::kTracking,
                    launch.telemetry_replay->component_id(),
                    "historical-tracks")),
            "hmtelemetryreplay")
      : Add(graph,
            Take(CreatePanoramaTracker(
                amd.tracker, launch.telemetry_replay ? launch.telemetry_replay->component_id() : 1)),
            "hmtracker");
  auto* camera = Add(graph, gst_element_factory_make("vpplaytracker", "dsplaytracker0"), "vpplaytracker");
  auto* crop = Add(graph, gst_element_factory_make("playcropper", "playcropper0"), "playcropper");
  auto* demux = Add(graph, gst_element_factory_make("hstreambatchdemux", nullptr), "hstreambatchdemux");
  std::vector<GstElement*> handoffs;
  // Budget serialized setup and per-camera stream events alongside queued frames.
  for (const auto& output : r.outputs)
    if (!output.panorama && output.camera < 0)
      handoffs.push_back(Add(graph, NewProgramHandoffSink(8 + amd.reader_queue_frames), "Program handoff"));
  ConfigurePlaybackStitcher(stitch, r, rotation);
  observed.Watch(stitch);
  const auto stage = cfg["pipeline"];
  // With rink framing the play tracker also reads the game's reviewed rink
  // map from the game's directory, which it is given here.
  const auto camera_properties =
      CameraAngles(launch.tracker_edge_angles.first, launch.tracker_edge_angles.second).substr(1) +
      (r.rink_framing ? Take(RinkFramingProperties(*r.rink_framing, launch.game.string())) : std::string()) +
      DrawingProperties(r.drawing).play_tracker;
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
  // The angles are also the element's own properties, set after the private
  // settings as the NVIDIA application sets them, so that they read what the
  // element applies.
  g_object_set(
      camera,
      "fixed-edge-rotation-angle-left",
      gdouble(launch.tracker_edge_angles.first),
      "fixed-edge-rotation-angle-right",
      gdouble(launch.tracker_edge_angles.second),
      nullptr);
  if (r.rink_map || (r.preview && r.preview->rink_map)) {
    // The map shows the tracked players. The play tracker freezes them on
    // each frame, in the panorama's coordinates, when the players bit is set,
    // as the NVIDIA application sets it for its encoded rink map.
    guint flags = 0;
    g_object_get(camera, "preview-overlay-flags", &flags, nullptr);
    g_object_set(camera, "preview-overlay-flags", flags | 1u, nullptr);
  }
  const auto scoreboard = Take(ResolveScoreboardCropperProperties(
      launch.configuration,
      launch.game,
      out.width,
      out.height,
      scoreboard::PausedLayoutFrame::Requested() ? observed.generation : ""));
  // Saved corners are coordinates in one stitched output, turned as it was
  // when they were chosen: the one this run produces, which every frame is
  // checked against.
  Require(
      scoreboard.saved_generation.empty() || scoreboard.saved_generation == observed.generation,
      "The saved scoreboard polygon belongs to another stitched output; select it again");
  // The reader samples those corners in the panorama, which the stitcher has
  // toned. Where a reader does, the stitcher is given the corners and leaves
  // them as the cameras gave them. They belong to the output this runner
  // stitches, turned by the rotation in the stitcher's settings. The entry
  // follows that rotation, which is then in force when the stitcher reads it.
  if (!scoreboard.stitcher.empty())
    AppendPrivateConfig(stitch, scoreboard.stitcher);
  std::ostringstream crop_properties;
  crop_properties << "transform-object-meta=1;no-crop=" << out.render.no_crop
                  << ";shadow-lift=0;shadow-lift-black-point=0;exposure=0"
                  << CameraAngles(out.render.fixed_edge_rotation_angle_left, out.render.fixed_edge_rotation_angle_right)
                  << scoreboard.text << DrawingProperties(r.drawing).cropper;
  if (scoreboard::PausedLayoutFrame::Requested())
    crop_properties << ";scoreboard-layout-preview-size="
                    << cfg["rink"]["scoreboard"]["camera"]["preview_max_dimension"].as<int>();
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
  g_object_set(
      crop,
      "fixed-edge-rotation-angle-left",
      gdouble(out.render.fixed_edge_rotation_angle_left),
      "fixed-edge-rotation-angle-right",
      gdouble(out.render.fixed_edge_rotation_angle_right),
      nullptr);
  GstElement *panorama = nullptr, *colour = nullptr;
  const auto stitched = [&](bool preview) {
    return std::any_of(r.outputs.begin(), r.outputs.end(), [preview](const StreamingOutput& output) {
      return output.panorama && (output.kind == VaProgramSinkKind::kPreview) == preview;
    });
  };
  if (stitched(false)) {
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
  GstElement* tracked = nullptr;
  if (stitched(true)) {
    // The Stitched preview shows the panorama with its tracked players, so it
    // takes the picture the play tracker passes on, as the NVIDIA
    // application's Stitched preview does. The cropper and the preview's
    // branch read that picture and its metadata, and neither writes to them:
    // the cropper's output carries a copy of the metadata of its own.
    tracked = Add(graph, gst_element_factory_make("tee", nullptr), "tee");
    Require(
        gst_element_link_many(infer, mask, tracker, camera, tracked, crop, demux, nullptr),
        "Cannot link streaming Program elements");
  } else {
    Require(
        gst_element_link_many(infer, mask, tracker, camera, crop, demux, nullptr),
        "Cannot link streaming Program elements");
  }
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

  auto* cameras = AttachCameraPreviews(graph, stitch, r);
  return {
      stitch,
      tracker,
      camera,
      crop,
      panorama,
      colour,
      tracked,
      cameras,
      scoreboard.camera || scoreboard.panoramic_readings || scoreboard::PausedLayoutFrame::Requested(),
      scoreboard.camera,
      scoreboard.unselected,
      scoreboard.panoramic_readings,
      std::move(handoffs)};
}

StreamingProgramResult Render(const StreamingProgramRequest& r) {
  const auto& launch = r.launch;
  const char* main_channel = r.stitching_only ? "stitched" : "program";
  const auto& amd = launch.amd;
  Require(!r.outputs.empty(), "Streaming Program needs an output");
  if (r.stitching_only) {
    Require(
        !r.telemetry && !r.seed_camera && !launch.telemetry_replay && !r.rink_framing && !r.outputs.front().panorama &&
            r.outputs.front().camera < 0 &&
            (r.outputs.front().kind == VaProgramSinkKind::kPreview ||
             (r.outputs.size() == 1 && r.outputs.front().kind == VaProgramSinkKind::kDiscard)) &&
            std::all_of(
                r.outputs.begin() + 1,
                r.outputs.end(),
                [](const auto& out) {
                  return out.camera >= 0 && out.kind == VaProgramSinkKind::kPreview && !out.panorama;
                }),
        "Stitched playback requires its panorama monitor or discard sink and optional camera previews");
  }
  Require(bool(r.progress) && bool(r.reset_rates), "Streaming Program needs its playback record");
  // The previews of one picture: Program's with camera -1 and no panorama,
  // the panorama's, or a camera's.
  const auto previews = [&](bool panorama, int camera) {
    return std::count_if(r.outputs.begin(), r.outputs.end(), [&](const StreamingOutput& output) {
      return output.kind == VaProgramSinkKind::kPreview && output.panorama == panorama && output.camera == camera;
    });
  };
  Require(
      previews(false, -1) <= 1 && (previews(false, -1) == 1) == (r.preview != nullptr),
      "A Program preview is one output with its window and its settings");
  // The Stitched preview is one of the desktop's channels, beside Program's:
  // the Program preview keeps the run's pace and plays its audio.
  Require(
      previews(true, -1) <= previews(false, -1) && (!previews(true, -1) || r.preview->channels.count("stitched")),
      "A Stitched preview is one output beside the Program preview, where the desktop has its channel");
  // So is each camera's, on its source channel.
  for (const auto& output : r.outputs)
    Require(
        output.camera < 0 ||
            (output.camera < 2 && !output.panorama && output.kind == VaProgramSinkKind::kPreview &&
             previews(false, output.camera) == 1 && r.preview &&
             r.preview->channels.count("source" + std::to_string(output.camera))),
        "A camera's preview is one output beside the Program preview, where the desktop has its source channel");
  Require(r.overlays != nullptr, "Streaming Program needs its preview layers");
  Require(r.preview || !r.overlays->selection().any(), "Only a preview draws the diagnostic layers");
  // A recording is not closed as complete over archives nobody read back.
  Require(
      r.verify || !r.telemetry ||
          std::none_of(
              r.outputs.begin(),
              r.outputs.end(),
              [](const StreamingOutput& output) { return output.kind != VaProgramSinkKind::kDiscard; }),
      "A recording Program run with an archive needs its archives verified");
  if (r.calibration.restart) {
    Require(
        r.stitching_only || !r.calibration.restart->mask_fingerprint.empty(),
        "Program restart requires the rink mask selected by calibration");
    Check(ValidateProgramCalibrationSelection(launch.saved_game, r.calibration));
    Check(ValidateSavedCalibrationSources(launch, launch.saved_game));
    Require(
        r.reader.uses_sources(launch.chapters, launch.frame_offsets),
        "Playback reader differs from the calibrated camera sources");
  }
  Check(LoadAmdGraphPlugins());
  Require(register_hstream_batch_demux(), "Cannot register Program demux");
  Observations observed;
  std::pair<int, int> canvas; // The stitcher's panorama.
  // The rotation of the stitched output, for Program as for Stitched playback.
  const double rotation = Take(ResolveCalibrationRotation(launch.configuration));
  // A one-pass stitcher would carry out a saved view edit that is still
  // pending. Such a game takes the calibration's way in, before Program.
  Require(
      r.stitching_only || !stitching::HasStitchingReframeIntent(launch.saved_game),
      "The saved view edit requires calibration before loading stitch maps");
  // What a live rotation is checked against: the maps this run loaded.
  LiveRotationRun rotated;
  {
    auto artifacts = Take(stitching::lock_stitching_artifacts_for_load(launch.game.string(), r.calibration.max_output_width));
    Require(
        artifacts.artifact_lock && !artifacts.generation_id.empty(),
        "Streaming Program requires saved Hugin calibration");
    Check(ValidateLockedProgramCalibration(
        launch.game, r.calibration, *artifacts.artifact_lock, artifacts.generation_id));
    observed.generation = Take(stitching::stitched_output_generation_id(
        artifacts.generation_id, rotation, artifacts.canvas_size.width, artifacts.canvas_size.height));
    canvas = {int(artifacts.canvas_size.width), int(artifacts.canvas_size.height)};
    rotated.game = launch.game;
    rotated.hugin_generation = artifacts.generation_id;
    rotated.width = static_cast<uint32_t>(artifacts.canvas_size.width);
    rotated.height = static_cast<uint32_t>(artifacts.canvas_size.height);
    rotated.makes_mask = !r.stitching_only;
    // The stitcher reads a kept frame in the encoding of the precision it
    // stitches in, which here is always the high one.
    if (rotated.makes_mask && KeptMaskFrame(launch))
      rotated.kept_frame_format = "half4-bits";
    // A recording that is replayed is of the output the run is launched on.
    if (launch.telemetry_replay)
      rotated.fixed_output = observed.generation;
  }
  observed.epochs.emplace(OutputEpoch{observed.generation, {}});
  if (r.calibration.restart && !r.stitching_only) {
    // Telemetry can announce its database during caps negotiation. Refuse a replaced mask before the graph
    // starts, and check the same fingerprint on the pixels the field-mask element adopts at its first frame.
    Check(
        stitching::validate_selected_field_mask(
            launch.game.string(),
            observed.generation,
            r.calibration.restart->hugin_generation,
            *r.calibration.invalidation_id,
            r.calibration.restart->mask_fingerprint));
  }
  Object graph(gst_pipeline_new(r.stitching_only ? "stitched-playback" : "streaming-program"), gst_object_unref);
  Require(bool(graph), "Could not create the playback graph");
  fs::path config_dir;
  auto remove_dir = absl::MakeCleanup([&] {
    if (!config_dir.empty()) {
      std::error_code ec;
      fs::remove_all(config_dir, ec);
    }
  });
  ProgramElements elements{};
  if (r.stitching_only) {
    elements = AddStitchedPlaybackElements(graph.get(), r, observed, rotation);
  } else {
    gchar* directory = g_dir_make_tmp("hstream-stream-camera-XXXXXX", nullptr);
    Require(directory, "Could not create private Program camera directory");
    config_dir = directory;
    g_free(directory);

    const auto camera_config = config_dir / "camera.yaml";
    YAML::Node doc;
    doc["play-tracker"] = launch.camera;
    {
      std::ofstream file(camera_config);
      file.exceptions(std::ios::failbit | std::ios::badbit);
      file << doc;
      file.close();
    }

    elements = AddProgramElements(graph.get(), r, camera_config, canvas, observed, rotation);
  }
  const auto& [stitch, tracker, camera, crop, panorama, colour, tracked, cameras, scoreboard_timeline, scoreboard_camera, unset, read_in_panorama, handoffs] =
      elements;
  // The cropper asks the operator for the scoreboard's corners on its own
  // worker: at its first picture where the game has none saved, and when the
  // desktop asks for a selection. No picture leaves the cropper until the
  // operator has answered, so every wait of this run for the graph has to know
  // of it. A scoreboard camera has no corners to choose.
  ScoreboardSelectionWatch selection(graph.get(), scoreboard_camera ? nullptr : crop, observed.generation, r.selecting);
  // Corners nobody has chosen are asked for at the first picture. The run
  // knows that from here on, before the cropper has a picture to ask at.
  bool first_picture_owed = unset;
  if (first_picture_owed)
    selection.ExpectFirstPicture();

  VaStereoSourceConfig source_config{};
  source_config.gpu_id = amd.gpu_id;
  source_config.queued_pairs = amd.reader_queue_frames;
  source_config.converter_buffers = amd.reader_queue_frames;
  for (unsigned i = 0; i < 2; ++i) {
    const auto& track = r.reader.video_info(i);
    source_config.cameras[i] = {launch.flips[i], track.displayWidth(), track.displayHeight()};
  }
  Pad entry(gst_element_get_static_pad(cameras ? cameras : stitch, "sink"), gst_object_unref);
  auto source = Take(VaStereoGraphSource::Create(graph.get(), entry.get(), source_config, r.reader, r.start));
  auto* first = Take(r.reader.Peek());
  Require(first, "The requested start has no complete stereo frame");
  // The time of the first pair since the last seek. An output counts its
  // pictures' time from that pair.
  auto origin = first->time;
  if (crop)
    scoreboard::PausedLayoutFrame::SetRecordingOrigin(crop, origin);
  else
    scoreboard::PausedLayoutFrame::ConfigureStitched(stitch, launch.configuration.values, {origin});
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
  if (scoreboard_timeline)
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
  // The Program preview's and the Stitched preview's, where the run has them.
  VaProgramBridge *shown = nullptr, *stitched = nullptr;
  // Every preview by the desktop's channel, with the size of its picture, and
  // the previews that take no audio.
  struct Channel {
    VaProgramBridge* bridge;
    int width, height;
  };
  std::map<std::string, Channel> channels;
  std::set<VaProgramBridge*> silent;
  size_t program_output = 0;
  for (size_t index = 0; index < r.outputs.size(); ++index) {
    const auto& output = r.outputs[index];
    if (r.stitching_only && output.kind == VaProgramSinkKind::kDiscard) {
      // This sink drops the completed GPU panorama directly. Its callback
      // reports the same pair clock as a rendering branch.
      observed.discard = [&, index](uint64_t sequence, GstClockTime pts) {
        const GstClockTime step = GST_SECOND * guint64(pair_rate_d);
        const auto duration =
            gst_util_uint64_scale(sequence + 1, step, pair_rate_n) - gst_util_uint64_scale(sequence, step, pair_rate_n);
        delivered(index, sequence, pts, duration);
      };
      continue;
    }
    const bool archive = output.kind == VaProgramSinkKind::kHevcMp4 || output.kind == VaProgramSinkKind::kH264Mp4;
    const bool preview = output.kind == VaProgramSinkKind::kPreview;
    Require(
        archive || preview || output.kind == VaProgramSinkKind::kDiscard,
        "Unsupported streaming Program output " + output.name);
    Require(
        !output.panorama || preview || (output.kind == VaProgramSinkKind::kHevcMp4 && output.interpolation && panorama),
        "The stitched archive is an HEVC archive with a filter");
    // The stitched archive describes the stitcher's whole panorama; its branch
    // fits that to the encoder, and the fit must be the size the caller named.
    // The Stitched preview's sink has the fitted size itself.
    const bool whole = output.panorama && !preview;
    GstVideoInfo video{};
    Require(
        gst_video_info_set_format(
            &video,
            output.kind == VaProgramSinkKind::kH264Mp4 ? GST_VIDEO_FORMAT_NV12 : GST_VIDEO_FORMAT_P010_10LE,
            whole ? canvas.first : output.width,
            whole ? canvas.second : output.height),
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
        // The Program preview keeps the run's pace. The Stitched preview and
        // a camera's show each picture as it comes.
        preview && !output.panorama && output.camera < 0 && r.preview->realtime,
        archive ? output.output_fd : -1,
        output.bitrate_kbps,
        output.keyframe_interval,
        amd.maximum_encoded_packet_bytes,
        !preview                 ? 0
            : output.panorama    ? r.preview->stitched_window
            : output.camera >= 0 ? r.preview->camera_windows[output.camera]
                                 : r.preview->window,
        preview ? r.preview->gl_context : nullptr,
        std::nullopt};
    sink.archive_queue = amd.compressed_queues.output;
    if (preview)
      sink.overlay_reference = r.preview->overlay_reference;
    // An output that writes nothing still reads and takes the recorded track,
    // so a run without archives finds the audio faults a run with them would.
    // The Stitched preview and a camera's have none: the Program preview
    // plays it.
    const bool beside = preview && (output.panorama || output.camera >= 0);
    // A Stitched or source preview must not hold the run. It waits for no
    // surface, and its sink's own waits, of which the stream's end is one,
    // get a quarter of the time the run gives each of its waits. Its poll
    // interval comes down with them: the run's own can be longer than this
    // quarter, and a wait that polls once at its deadline is no shorter.
    if (beside) {
      sink.operation_timeout = amd.operation_timeout_ns / 4;
      sink.cancellation_poll = std::min(sink.cancellation_poll, sink.operation_timeout);
    }
    std::optional<VaBridgeAudio> audio;
    if (r.audio && !beside) {
      audio = VaBridgeAudio{r.audio->reader, launch.chapters[r.audio->camera], origin + r.audio_offset};
      sink.audio = VaProgramAudioConfig{
          *audio_format,
          r.audio->queue_samples,
          r.audio->bitrate,
          r.audio->alsa_device,
          preview && r.preview->muted,
          r.audio->paced_playback};
    }
    const auto completed = [&delivered, index](uint64_t sequence, GstClockTime pts, GstClockTime duration) {
      delivered(index, sequence, pts, duration);
    };
    // Each archive draws the rink map on its own picture, at the size it is
    // encoded at. An output that writes nothing is not drawn on. Each preview
    // draws the previews' map and reports it under its own channel.
    auto rink_map = preview     ? r.preview->rink_map
        : r.rink_map && archive ? std::optional<VaBridgeRinkMap>(*r.rink_map)
                                : std::nullopt;
    if (beside) {
      // The picture's own size: the panorama's, or the camera's as the
      // stitcher is given it.
      const bool whole_panorama = output.panorama;
      const auto size = whole_panorama ? canvas
                                       : std::make_pair(
                                             source_config.cameras[output.camera].display_width,
                                             source_config.cameras[output.camera].display_height);
      const auto expected = r.preview->resolution
          ? Take(
                hm::preview::NativePreviewSize(*r.preview->resolution, size.first, size.second, amd.output_pool_frames))
          : std::pair<unsigned, unsigned>(
                Take(FittedPreviewSize(size.first, size.second, r.program.width, r.program.height)));
      Require(
          expected == std::make_pair(unsigned(output.width), unsigned(output.height)),
          "A preview's size does not match its native picture and desktop budget");
      if (rink_map)
        rink_map->preview_channel = "stitched";
      // The branch holds one picture behind a queue of one, as each Program
      // output's does, and takes its frame from the batch: the panorama's one
      // frame, or this camera's of the pair.
      auto* queue = Add(graph.get(), gst_element_factory_make("queue", nullptr), "queue");
      auto* frames = Add(graph.get(), gst_element_factory_make("hstreambatchdemux", nullptr), "hstreambatchdemux");
      auto* handoff = Add(graph.get(), NewProgramHandoffSink(8 + amd.reader_queue_frames), "preview handoff");
      g_object_set(queue, "max-size-buffers", 1u, "max-size-bytes", 0u, "max-size-time", guint64(0), nullptr);
      const auto pad = "src_" + std::to_string(whole_panorama ? 0 : output.camera);
      Pad picture(gst_element_request_pad_simple(frames, pad.c_str()), gst_object_unref);
      Pad taken(gst_element_get_static_pad(handoff, "sink"), gst_object_unref);
      Require(
          gst_element_link_many(whole_panorama ? tracked : cameras, queue, frames, nullptr) && picture && taken &&
              gst_pad_link(picture.get(), taken.get()) == GST_PAD_LINK_OK,
          "Cannot link the preview of " + output.name);
      const auto filter = output.interpolation ? Take(playcropper::VaArchiveFilter(*output.interpolation))
          : r.preview->resolution
          ? Take(playcropper::VaArchiveFilter(static_cast<ArchiveInterpolation>(r.preview->resolution->interpolation)))
          : gpu::RgbResizeFilter::kArea;
      owned.push_back(Take(
          whole_panorama ? VaProgramBridge::CreateStitchedPreview(handoff, sink, filter, canvas, completed, rink_map)
                         : VaProgramBridge::CreateCameraPreview(handoff, sink, filter, completed)));
      bridges.push_back(owned.back().get());
      silent.insert(owned.back().get());
      if (whole_panorama)
        stitched = owned.back().get();
      channels[whole_panorama ? "stitched" : "source" + std::to_string(output.camera)] = {
          owned.back().get(), output.width, output.height};
      continue;
    }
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
        : preview && r.preview->resolution
        ? Take(playcropper::VaArchiveFilter(static_cast<ArchiveInterpolation>(r.preview->resolution->interpolation)))
        : preview ? gpu::RgbResizeFilter::kArea
                  : gpu::RgbResizeFilter::kNearest;
    auto* handoff = handoffs[program_output++];
    owned.push_back(Take(
        r.stitching_only
            ? VaProgramBridge::CreateStitchedMonitor(handoff, sink, filter, canvas, std::move(audio), completed)
            : VaProgramBridge::Create(handoff, sink, filter, std::move(audio), completed, rink_map)));
    bridges.push_back(owned.back().get());
    if (preview) {
      shown = owned.back().get();
      channels[main_channel] = {shown, output.width, output.height};
    }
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
  // The output the stitcher last put out a frame of, and whether another one
  // it has been given since has yet to reach a frame.
  const auto output_now = [&](bool* pending = nullptr) {
    std::lock_guard lock(mutex);
    if (pending)
      *pending = observed.epochs->pending();
    return observed.epochs->current();
  };
  auto* bus = gst_element_get_bus(graph.get());
  // The bus has one reader at a time. A seek reads it itself while it
  // replaces the sources: it reserves the bus, and the monitor, which goes on
  // looking for an abort, leaves the bus alone until the seek gives it back.
  bool bus_reserved = false, bus_read = false;
  std::thread monitor([&] {
    while (!done.load()) {
      r.poll_owner();
      // A Stop drains the run, and the pairs behind the cropper cannot be
      // drained while it waits for the operator: the selection is ended first,
      // as the NVIDIA application ends it before it retires its sources. This
      // thread sees the Stop wherever the run's own thread is.
      if (r.drain())
        selection.Cancel();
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
        // An abort or a failure of the graph. The run's own thread takes the
        // graph down for it, and the cropper's stop ends its selector, but
        // only a thread that is free gets that far: one that waits inside the
        // cropper for the operator does not. The selector is ended from here.
        selection.Cancel();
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
  // A pair the stitcher dropped reaches no output. It drops pairs only while
  // the publication of a changed output's mask is superseded.
  const auto taken = [&](uint64_t pairs) {
    return observed.frames == pairs && (!observed.program_end || observed.ended == pairs);
  };
  const auto settled = [&] { return taken(submitted - observed.epochs->dropped()); };
  // A live rotation is pending from the moment the stitcher is given another
  // output until it puts out a frame of it. In between its worker can be
  // making that output's rink mask, for seconds where the model runs on the
  // CPU, and the pairs behind it wait for that, which no deadline of the run
  // bounds. The run is then as quiet as it gets once every frame the stitcher
  // has put out has been taken. Read with the mutex held.
  const auto quiet = [&] { return observed.epochs->pending() ? taken(observed.epochs->stitched()) : settled(); };
  // The output is being turned from the moment the stitcher is given another
  // until the outputs have taken every frame it put out before that output's
  // first. Until then the cropper's next picture can be one of an output the
  // run has left. Read with the mutex held.
  const auto turning = [&] {
    const auto before = observed.epochs->before_current();
    return observed.epochs->pending() || observed.frames < before || (observed.program_end && observed.ended < before);
  };
  // This thread's one wait for the outputs. It waits for the run to be quiet,
  // for as long as the run gives each of its waits, and ends early, with the
  // run not quiet, once `held` says that what the pairs wait for is the
  // operator and not the graph: the selector's time is not counted against
  // the run.
  enum class Settle { kSettled, kHeld, kTimedOut };
  const auto settle = [&](const std::function<bool()>& held) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::nanoseconds(amd.operation_timeout_ns);
    std::unique_lock lock(mutex);
    for (;;) {
      if (eos || quiet())
        return Settle::kSettled;
      if (held())
        return Settle::kHeld;
      if (std::chrono::steady_clock::now() >= deadline)
        return Settle::kTimedOut;
      changed.wait_for(lock, std::chrono::nanoseconds(amd.cancellation_poll_ns));
    }
  };
  // A pause is acknowledged when the run has settled, each output's own
  // pipeline is paused, and the scoreboard camera's deadlines stand still. No
  // operation of the run is waiting then, so the process can be stopped for
  // any length of time without a deadline running out under it. While a live
  // rotation is pending the pairs behind the mask cannot settle, and the run
  // is paused once it is quiet. The stitcher's worker goes on making the mask.
  // A frame it puts out before the resume waits for the outputs: a paused
  // output takes none, and waits for none. Stitched playback makes no mask.
  // Where it drops its panorama, a pair that was on its way to the stitcher
  // when the pause was asked for is counted as its frame comes.
  //
  // An open selector counts as settled for this. The pairs behind the cropper
  // then wait for the operator, which no deadline bounds, and each output
  // finishes the picture it has before its pipeline is paused.
  bool paused = false;
  const auto set_paused = [&](bool value) -> absl::Status {
    if (value) {
      if (settle([&] { return selection.active(); }) == Settle::kTimedOut)
        return absl::DeadlineExceededError("Timed out waiting for the Program outputs before a pause");
      std::lock_guard lock(mutex);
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
  // The desktop's preview channels, where the run was launched with them. The
  // route owner is the one the NVIDIA application selects through, and has
  // its rules: a request no newer than the last is stale, the selected
  // channel asked for again is armed again, and a channel that has no route
  // switches the selected one off and is unavailable. A route here is a
  // channel whose window has a picture in this run: Program, Stitched, and
  // each of the two cameras. A selection shows pictures from the next pair
  // the source is given, and is reported ready when the window has drawn one
  // of them, under the request that armed it. A window of the run's own,
  // launched without the desktop's channels, has no route and is always
  // shown.
  const bool desktop = r.preview && !r.preview->channels.empty();
  GstClockTime next_preview_time = 0;
  bool preview_waiting = false;
  uint64_t preview_armed = 0;
  // A failure of Program's bridge inside a route's callback, which the
  // owner's answer has no place for: it is the run's. A Stitched or source
  // preview's failure is its own. Its bridge keeps it, its route is not
  // active after it, and the desktop is told once for each channel.
  absl::Status route_failure;
  std::set<std::string> failed_channels;
  // The owner's callbacks borrow everything above, so it is declared after
  // them and goes first.
  preview::RouteOwner routes;
  for (const auto& [name, channel] : channels) {
    if (!desktop)
      break;
    auto* bridge = channel.bridge;
    const bool beside = silent.count(bridge) != 0;
    const std::string shown_as = name;
    const auto show = [&, bridge, beside](bool visible) {
      const auto status = bridge->SetPreviewVisible(visible, next_preview_time);
      if (!status.ok() && !beside && route_failure.ok())
        route_failure = status;
      return status.ok();
    };
    const auto arm = [&](std::uint64_t request) {
      preview_armed = request;
      preview_waiting = true;
    };
    preview::RouteOwner::Route route;
    // A preview has one gate: whether its window shows its pictures. A route
    // whose window could not be shown is not active.
    const auto opened = std::make_shared<bool>(true);
    route.ingress = [](bool, std::uint64_t) {};
    route.drain = [show, opened](bool open, std::uint64_t) {
      const bool done = show(open);
      if (open)
        *opened = done;
    };
    route.active = [&, bridge, opened] { return route_failure.ok() && *opened && bridge->PreviewFailure().ok(); };
    route.prepare = arm;
    // The selected channel asked for again answers ready again, for a
    // picture from here on.
    route.rearm = [show, arm](std::uint64_t request) {
      if (!show(true))
        return false;
      arm(request);
      return true;
    };
    // The desktop holds a channel to be the active one until it is told
    // otherwise. This is the record the NVIDIA renderer gives for a channel
    // it has switched off, under the request that switched it off.
    route.quiesce = [shown_as](std::uint64_t request) {
      g_print(
          "HSTREAM_PREVIEW channel=%s status=deactivated generation=%" G_GUINT64_FORMAT
          " message=GPU preview hidden and idle\n",
          shown_as.c_str(),
          request);
      return true;
    };
    Require(routes.register_route(name, std::move(route)), "Cannot register the preview route of " + name);
  }
  // A seek ends one run of pairs and starts another. These are the pairs of
  // the runs before the current one, and the pairs the stitcher dropped in
  // them.
  uint64_t earlier_frames = 0, earlier_dropped = 0;
  // Which frames a bounded run holds: docs/gpu-backend-parity-design.md. A
  // time limit counts the pairs the run delivers, before and after its seeks.
  // A clip end is a place: the run delivers no pair that lies as many frames
  // or more after its first pair.
  const auto bounded_frames = [&](GstClockTime length) {
    const auto count = media::ClipFrameCount(length, pair_rate_n, pair_rate_d);
    Require(count.has_value() && *count, "The run's length has no frame count at the cameras' rate");
    return *count;
  };
  // Zero where the run has no such bound.
  const uint64_t limit_frames = !r.clip_end && r.limit ? bounded_frames(*r.limit) : 0;
  const uint64_t clip_frames = r.clip_end ? bounded_frames(*r.clip_end - r.start) : 0;
  const auto clip_place = [&](GstClockTime time) {
    const auto place = media::ClipFramePlace(time - first_time, pair_rate_n, pair_rate_d);
    Require(place.has_value(), "A pair has no place on the run's frame clock");
    return *place;
  };
  // Where the run stands, from its start, on the recording's clock: the end
  // of the last pair the source was given, or the place a seek answered. A
  // jump counts from here. The outputs report a pair's end on their own
  // clocks, which can differ from this one by a nanosecond.
  GstClockTime stands = 0;
  const bool encoding = std::any_of(r.outputs.begin(), r.outputs.end(), [](const StreamingOutput& output) {
    return output.kind == VaProgramSinkKind::kHevcMp4 || output.kind == VaProgramSinkKind::kH264Mp4;
  });
  // The desktop's Pipeline tab reads this graph. Its session opens once the
  // graph plays, and a seek, which replaces the camera chain, opens the next.
  // The tab offers and sets only what this run's own list admits, so it
  // cannot reach a queue's leaky mode on a one-buffer branch, or a key an
  // element of the shared videoprep class ignores.
  // The tab edits only what the property commands admit. A run that takes no
  // property command gives no list, and then the tab sets nothing either: a
  // fence that is absent must close, not open.
  //
  // While the selector is open, or about to be, the cropper takes only its
  // placement and the selection itself, which it reads without its process
  // lock. Any other setting of it would wait inside the element until the
  // operator has answered, and this thread with it, deaf to its commands.
  const auto is_cropper = [](std::string_view element) {
    return element == "playcropper0" || element == "playcropper";
  };
  const auto takes_cropper_lock = [&](std::string_view element, std::string_view property) {
    return is_cropper(element) && property != "scoreboard-position" && property != "scoreboard-reselect";
  };
  const auto held_by_selector = [&](std::string_view element, std::string_view property) {
    return selection.pending() && takes_cropper_lock(element, property);
  };
  PipelineInspector inspector(graph.get(), 0, [&](std::string_view element, std::string_view property) {
    return r.runtime_property && r.runtime_property(element, property) && !held_by_selector(element, property);
  });
  const auto publish_session = [&, capture = crop ? crop : stitch] {
    g_print("%s", inspector.Session().c_str());
    if (scoreboard::PausedLayoutFrame::Requested())
      scoreboard::PausedLayoutFrame::Announce(scoreboard::PausedLayoutFrame::From(capture));
  };
  // What a seek resets. A lambda of C++17 cannot capture a structured binding.
  GstElement* const seek_tracker = tracker;
  GstElement* const seek_camera = camera;
  GstElement* const seek_cropper = scoreboard_timeline ? crop : nullptr;
  // Returns whether the run was moved: a refusal is answered, moves nothing,
  // and leaves the command parser its turn.
  const auto seek = [&](int64_t amount, bool relative, uint64_t generation) -> absl::StatusOr<bool> {
    // An archive holds the run from its start to its end, and so does a
    // recording. A place named outright must lie inside the run.
    const char* refused = encoding                             ? "local-render-required"
        : r.telemetry                                          ? "recording-telemetry"
        : launch.telemetry_replay                              ? "historical-telemetry"
        : !relative && static_cast<uint64_t>(amount) > horizon ? "position-out-of-range"
                                                               : nullptr;
    // A seek flushes the graph, and the stitcher's worker may be making the
    // mask of a changed output: asked again once that output plays, it moves.
    if (!refused) {
      std::lock_guard lock(mutex);
      if (observed.epochs->pending())
        refused = "rotation-pending";
    }
    if (refused) {
      g_print("HSTREAM_SEEK status=failed generation=%" G_GUINT64_FORMAT " reason=%s\n", generation, refused);
      return false;
    }
    // The outputs first take every pair the source was given, as before a
    // pause, so the flush finds no picture in work. A picture it cancelled
    // in the cropper's wait for the scoreboard camera would fail that element
    // for the rest of the run. A jump counts from where the run then stands.
    // A target outside the run is moved to the nearer end of it.
    //
    // The run cannot settle while the operator chooses the scoreboard's
    // corners, or is about to: the seek is refused, and the selection stands.
    switch (settle([&] { return selection.pending(); })) {
      case Settle::kTimedOut:
        return absl::DeadlineExceededError("Timed out waiting for the Program outputs before a seek");
      case Settle::kHeld:
        g_print(
            "HSTREAM_SEEK status=failed generation=%" G_GUINT64_FORMAT " reason=scoreboard-selection\n", generation);
        return false;
      case Settle::kSettled:
        break;
    }
    {
      std::lock_guard lock(mutex);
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
      observed.frames = observed.ended = observed.discarded = submitted = 0;
      earlier_dropped += observed.epochs->dropped();
      observed.epochs->Sought();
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
    if (seek_tracker &&
        (!gst_element_send_event(seek_tracker, gst_nvevent_new_pad_deleted(0)) ||
         !gst_element_send_event(seek_tracker, gst_nvevent_new_pad_added(0))))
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
    if (crop)
      scoreboard::PausedLayoutFrame::SetRecordingOrigin(crop, *next ? origin : GST_CLOCK_TIME_NONE);
    else
      scoreboard::PausedLayoutFrame::ConfigureStitched(
          stitch, launch.configuration.values, {*next ? origin : GST_CLOCK_TIME_NONE});
    stands = reached;
    // The recorded track is read from the new first pair's time, by every
    // output that takes it: the Stitched preview and a camera's take none.
    if (r.audio && *next)
      for (auto* bridge : bridges) {
        if (silent.count(bridge))
          continue;
        status = bridge->SetAudioOrigin(origin + r.audio_offset);
        if (!status.ok())
          return status;
      }
    // The play tracker kept its camera through the flush. A recording of the
    // game that fits gives it the camera recorded for the new first pair's
    // time, as the NVIDIA application seeds it: the event reaches the play
    // tracker before any pair of the new place does.
    if (r.seed_camera && *next)
      r.seed_camera((*next)->time, output_now().generation, [&](const std::string& checkpoint) {
        return bool(gst_element_send_event(
            seek_camera,
            gst_event_new_custom(
                GST_EVENT_CUSTOM_DOWNSTREAM,
                gst_structure_new(
                    "hstream-playtracker-seed", "checkpoint", G_TYPE_STRING, checkpoint.c_str(), nullptr))));
      });
    // The previews' timelines start again, and so does the wait for the
    // selected one's picture.
    next_preview_time = 0;
    // A channel that has already failed is not waited on again: its bridge
    // answers not ready for good, and each pair would ask it over a command
    // of its own.
    preview_waiting = !routes.selected_channel().empty() && !failed_channels.count(routes.selected_channel());
    // Rates measured before the jump do not hold after it.
    r.reset_rates();
    g_print(
        "HSTREAM_SEEK status=ok generation=%" G_GUINT64_FORMAT " position_ns=%" G_GUINT64_FORMAT "\n",
        generation,
        reached);
    publish_session();
    if (r.topology)
      r.topology(pipeline::inspectPipelineGraph(graph.get()));
    return true;
  };
  // The players the preview boxes and the encoded rink map show are frozen
  // on each frame by the play tracker, while its players bit is set.
  GstElement* const play_tracker = camera;
  GstElement* const cropper = crop;
  const bool map_players = (r.rink_map && !handoffs.empty()) || (r.preview && r.preview->rink_map);
  // Whether the cropper was last asked for the players' boxes. The play
  // tracker colours the tracked players while its players bit is set, and the
  // boxes are drawn in those colours.
  bool drawn_boxes = false;
  // The layers last set on the cropper by a command, if one has been. The
  // property reads zero until then, whatever the launch asked the cropper to
  // draw, so there is no value to compare a read against before that.
  std::optional<guint> live_layers;
  // Layers the desktop asked for while the selector was open, or about to
  // be. The cropper takes them under the lock the selector holds, so they are
  // given to it once the selector has closed, at this thread's next turn. The
  // desktop is answered at once: it holds its other controls back for the
  // answer, and no picture is drawn while the selector is open.
  std::optional<guint> held_layers;
  // The play tracker freezes its own drawing with the players while its play
  // bit is set, as the NVIDIA application sets it for its Play layer.
  //
  // The Rink layer tints the ice with the saved field mask of the stitched
  // output the run is on. The mask is read once for each output, when the
  // layer is asked for while that output plays, under the calibration's locks
  // and against that output's generation, as the NVIDIA preview reads it. A
  // mask that cannot be read is said once, in the NVIDIA preview's record,
  // and the layer then draws nothing. A preview tints only the frames of the
  // output its mask was read for.
  std::shared_ptr<const gpu_preview::RinkMaskImage> rink_mask;
  std::string rink_mask_file;
  std::optional<OutputEpoch> rink_mask_of;
  bool rink_wanted = false;
  const auto load_rink_mask = [&](const OutputEpoch& output) {
    if (rink_mask_of && *rink_mask_of == output)
      return;
    rink_mask_of = output;
    rink_mask.reset();
    std::string file = (launch.game / "_hockeymon" / "rink_mask_0.png").string();
    gpu_preview::RinkMaskLoadResult loaded;
    const auto status = stitching::visit_current_field_mask(
        launch.game.string(),
        output.generation,
        r.calibration.invalidation_id.value_or(""),
        [&](const std::string& path) {
          file = path;
          gpu_preview::RinkMaskLoadOptions options;
          options.downsample_to_texture_budget = true;
          options.maximum_source_dimension = std::max<std::uint32_t>(
              gpu_preview::kMaximumRinkMaskDimension,
              static_cast<std::uint32_t>(std::max(canvas.first, canvas.second)));
          options.maximum_source_pixels = gpu_preview::kMaximumPreviewRinkMaskSourcePixels;
          options.maximum_resource_bytes = gpu_preview::kMaximumPreviewRinkMaskResourceBytes;
          loaded = gpu_preview::load_rink_mask_png(path, {}, {}, options);
          if (!loaded)
            return absl::FailedPreconditionError(loaded.message);
          if (!gpu_preview::rink_mask_dimensions_match(
                  loaded.image, static_cast<std::uint32_t>(canvas.first), static_cast<std::uint32_t>(canvas.second)))
            return absl::FailedPreconditionError("field mask dimensions do not exactly match the live stitched canvas");
          return absl::OkStatus();
        });
    if (status.ok()) {
      rink_mask = std::make_shared<const gpu_preview::RinkMaskImage>(std::move(loaded.image));
      rink_mask_file = file;
      return;
    }
    // The desktop reads this record, so it goes where its lines are framed.
    for (const auto& [channel, preview] : channels)
      if (channel == "program" || channel == "stitched")
        g_print(
            "HSTREAM_PREVIEW_OVERLAY channel=%s rink-mask=%s status=validation-failed message=%s\n",
            channel.c_str(),
            file.c_str(),
            OneLine(status.ToString()).c_str());
  };
  // The one owner of the Program picture's player drawing. The cropper draws
  // the layers it is given; the play tracker colours the tracked players, and
  // marks the ones its camera excludes, while its players bit is set. Three
  // commands can reach that property — `@set-player-drawing`, a property
  // command by name, and the Pipeline tab — so each goes through here and the
  // bit is computed from what the element actually holds.
  const auto apply_player_drawing = [&](guint layers) {
    live_layers = layers;
    drawn_boxes = (layers & 1u) != 0;
    guint flags = 0;
    g_object_get(play_tracker, "preview-overlay-flags", &flags, nullptr);
    const bool layer = shown && r.overlays->selection().players;
    flags = layer || map_players || drawn_boxes ? flags | 1u : flags & ~1u;
    g_object_set(play_tracker, "preview-overlay-flags", flags, nullptr);
    g_object_set(cropper, "player-drawing-layers", layers, nullptr);
  };
  // After a command that could have written the cropper's layers by another
  // route. The property reads back what was last set on it, so a value this
  // runner did not write is adopted here, and the play tracker's bit follows
  // the picture the cropper now draws. A command that wrote something else
  // reads back what this runner already holds and changes nothing; before any
  // live mask the property reads zero, which is not a mask and must not be
  // written back as one, since that would turn off the launch's own boxes.
  const auto adopt_player_drawing = [&] {
    guint layers = 0;
    if (!cropper)
      return;
    g_object_get(cropper, "player-drawing-layers", &layers, nullptr);
    if (live_layers ? *live_layers == layers : layers == 0)
      return;
    // The layers came by another route, a property command or the Pipeline
    // tab, and are the newer choice: layers still held for the selector are
    // not given over them.
    held_layers.reset();
    apply_player_drawing(layers);
  };
  const auto give_held_layers = [&] {
    const auto layers = *held_layers;
    held_layers.reset();
    apply_player_drawing(layers);
    g_print("Player drawing layers=%u applied; they were held for the scoreboard selector\n", layers);
  };
  // The stitcher tones the panorama and leaves the scoreboard as the cameras
  // gave it where a reader reads it there. It was given the saved corners at
  // launch. Corners the operator chooses during the run are given to it at
  // this thread's next turn, as the NVIDIA application gives them to its
  // stitcher: the frames stitched until then keep their tone. A lambda of
  // C++17 cannot capture a structured binding.
  GstElement* reading_stitcher = read_in_panorama ? stitch : nullptr;
  // The stitcher takes corners as belonging to the rotation of the output it
  // was last given, so the run takes the corners saved for that output and no
  // others (`TakeSelected`). This thread gives the stitcher its outputs too,
  // and hands over what a selection saved before it gives it another
  // (`admit_rotation`), so corners are the stitcher's under the rotation they
  // were chosen at.
  //
  // The stitcher uses given corners for a frame whose epoch carries none of
  // its own. A rotation's epoch carries its own, none for a turned output, and
  // those come first, at the stitcher and at the cropper. Corners chosen on
  // such an output are made that epoch's: the stitcher is given its epoch once
  // more, with them (`EpochWithChosenCorners`). It leaves them untoned from
  // its next pair, its frames name them, and the cropper, which reads them
  // since the selection, takes them once more at the first such frame. The
  // output and the authorization are the ones the stitcher has, so no mask is
  // made and the run counts the same output. The NVIDIA application gives its
  // running stitcher the same epoch. The pairs stitched before this turn keep
  // their tone, as after any selection.
  const auto set_reading_corners = [&](const std::string& corners) {
    g_object_set(reading_stitcher, "scoreboard-ungraded-polygon", corners.c_str(), nullptr);
    gboolean accepted = FALSE;
    g_object_get(reading_stitcher, "last-property-set-ok", &accepted, nullptr);
    if (!accepted) {
      g_printerr("The stitcher refused the selected scoreboard corners: %s\n", corners.c_str());
      return;
    }
    g_print("hmstitcher: scoreboard corners to leave untoned: %s\n", corners.c_str());
    gchar* epoch = nullptr;
    g_object_get(reading_stitcher, "stitched-output-epoch", &epoch, nullptr);
    const auto chosen = EpochWithChosenCorners(epoch ? epoch : "", corners);
    g_free(epoch);
    if (chosen.empty())
      return;
    g_object_set(reading_stitcher, "stitched-output-epoch", chosen.c_str(), nullptr);
    g_object_get(reading_stitcher, "last-property-set-ok", &accepted, nullptr);
    if (accepted)
      g_print("hmstitcher: scoreboard corners given as its output epoch's own: %s\n", corners.c_str());
    else
      g_printerr("The stitcher refused its output epoch with the selected scoreboard corners: %s\n", chosen.c_str());
  };
  const auto give_selected_corners = [&] {
    std::string stitching;
    {
      std::lock_guard lock(mutex);
      stitching = observed.epochs->newest().generation;
    }
    if (const auto corners = selection.TakeSelected(stitching); corners && reading_stitcher) {
      set_reading_corners(*corners);
    }
  };
  // What this thread does about the selection at each of its turns: in the
  // run's loop, while the run is paused, and while it waits for its last pairs.
  const auto follow_selection = [&] {
    give_selected_corners();
    // The first picture has left the cropper, whatever the cropper did about
    // the corners, so nothing is owed for it any more.
    if (first_picture_owed) {
      std::lock_guard lock(mutex);
      if (observed.frames || observed.ended) {
        first_picture_owed = false;
        selection.FirstPictureLeft();
      }
    }
    if (held_layers && !selection.pending())
      give_held_layers();
  };
  const auto set_layers = [&](bool players, bool play, bool rink) -> absl::Status {
    if (play_tracker) {
      guint flags = 0;
      g_object_get(play_tracker, "preview-overlay-flags", &flags, nullptr);
      flags = players || map_players || drawn_boxes ? flags | 1u : flags & ~1u;
      flags = play ? flags | 2u : flags & ~2u;
      g_object_set(play_tracker, "preview-overlay-flags", flags, nullptr);
    }
    rink_wanted = rink;
    if (rink) {
      // While a live rotation is pending the saved mask is about to be
      // replaced, and the stitcher's worker can hold the calibration's locks
      // for as long as it takes to make the next one. The layer takes the
      // mask of the changed output once that output plays.
      bool pending = false;
      const auto output = output_now(&pending);
      if (!pending)
        load_rink_mask(output);
    }
    const auto mask = rink ? rink_mask : nullptr;
    const auto of = rink_mask_of.value_or(OutputEpoch{});
    // Each preview says that it has the mask when it has put it on its
    // device, which is at the first picture it tints, or that its device
    // could not take it. This is how both records begin.
    const auto record = [&](const char* channel) {
      return mask ? "HSTREAM_PREVIEW_OVERLAY channel=" + std::string(channel) + " rink-mask=" + rink_mask_file
                  : std::string();
    };
    const auto status =
        shown->SetPreviewLayers(players, play, mask, record(main_channel), of.generation, of.authorization);
    return status.ok() && stitched
        ? stitched->SetPreviewLayers(players, play, mask, record("stitched"), of.generation, of.authorization)
        : status;
  };
  // After a live rotation the Rink layer takes the changed output's mask.
  const auto follow_rink_mask = [&]() -> absl::Status {
    if (!rink_wanted || !shown)
      return absl::OkStatus();
    bool pending = false;
    const auto output = output_now(&pending);
    if (pending || (rink_mask_of && *rink_mask_of == output))
      return absl::OkStatus();
    const auto& layers = r.overlays->selection();
    return set_layers(layers.players, layers.play, layers.rink);
  };
  const auto select_preview = [&](const std::string& channel, uint64_t generation) -> absl::Status {
    if (!desktop) {
      g_print(
          "HSTREAM_PREVIEW channel=%s status=unavailable generation=%" G_GUINT64_FORMAT
          " message=Desktop preview windows were not configured\n",
          channel.c_str(),
          generation);
      return absl::OkStatus();
    }
    const auto result = routes.select_current(channel, generation, {});
    if (!route_failure.ok())
      return route_failure;
    // With no channel selected, nothing is waited for.
    if (routes.selected_channel().empty())
      preview_waiting = false;
    using Status = preview::RouteOwner::Status;
    // This answer tells the desktop of a channel that has failed.
    if (result.status == Status::kFailed)
      failed_channels.insert(channel);
    const char* status = result.status == Status::kActivated ? "activated"
        : result.status == Status::kDeactivated              ? "deactivated"
        : result.status == Status::kUnavailable              ? "unavailable"
        : result.status == Status::kStale                    ? "stale"
                                                             : "failed";
    g_print(
        "HSTREAM_PREVIEW channel=%s status=%s generation=%" G_GUINT64_FORMAT " message=%s\n",
        channel.c_str(),
        status,
        generation,
        result.reason.c_str());
    return absl::OkStatus();
  };
  const auto publish_preview_ready = [&]() -> absl::Status {
    const auto& name = routes.selected_channel();
    if (name.empty())
      return absl::OkStatus();
    const auto& selected = channels.at(name);
    // A Stitched or source preview that fails while it is the one shown: the
    // desktop is told, once, under the newest request, and the run goes on.
    if (silent.count(selected.bridge) && !failed_channels.count(name)) {
      const auto failure = selected.bridge->PreviewFailure();
      if (!failure.ok()) {
        failed_channels.insert(name);
        preview_waiting = false;
        g_print(
            "HSTREAM_PREVIEW channel=%s status=failed generation=%" G_GUINT64_FORMAT " message=%s\n",
            name.c_str(),
            static_cast<guint64>(routes.operation_generation()),
            OneLine(failure.message()).c_str());
        return absl::OkStatus();
      }
    }
    if (!preview_waiting)
      return absl::OkStatus();
    const auto ready = selected.bridge->PreviewReady();
    if (!ready.ok())
      return ready.status();
    if (*ready) {
      preview_waiting = false;
      g_print(
          "HSTREAM_PREVIEW channel=%s status=ready generation=%" G_GUINT64_FORMAT
          " message=First GPU frame presented resolution=%dx%d\n",
          name.c_str(),
          preview_armed,
          selected.width,
          selected.height);
    }
    return absl::OkStatus();
  };
  // `@capture-preview-frame`: one diagnostic picture of what a channel's window presents, answered as the
  // NVIDIA application answers it. `main` is the run's main channel. The outputs first take every pair the
  // source was given, as before a pause: a capture taken straight after a seek then finds the new place's
  // first picture on its way to the window, and the preview waits for its draw. The identity is given under
  // the request that armed the shown channel; a window launched without the desktop's channels has request
  // zero. A channel that is not the shown one presents nothing, and its capture has no picture to identify.
  // A run with no preview of the channel says so, by the channel's name.
  const auto capture_frame = [&](const std::string& channel, const std::string& path) -> absl::Status {
    const auto found = channels.find(channel == "main" ? main_channel : channel);
    if (found == channels.end()) {
      g_print("%s", PreviewFrameUnavailable(channel, path, "This run has no preview of that channel").c_str());
      return absl::OkStatus();
    }
    // An open scoreboard selector counts as settled for this, as it does for
    // a pause: the pairs behind the cropper wait for the operator, and the
    // window shows the last picture drawn before them. The wait ends as soon
    // as the selection is active, so in the first moments of a page a picture
    // that has left the cropper can still be on its way to the window: the
    // capture then reports the one the sink holds, and the window goes on to
    // the next. A paused run counts as settled too: its outputs take no frame,
    // so the first frame of an output whose mask the stitcher's worker
    // finished during the pause waits for the resume, and the window shows
    // the picture it had when the run was paused.
    if (settle([&] { return paused || selection.active(); }) == Settle::kTimedOut)
      return absl::DeadlineExceededError("Timed out waiting for the Program outputs before a capture");
    {
      std::lock_guard lock(mutex);
      if (!pipeline_status.ok())
        return pipeline_status;
    }
    std::optional<preview::CaptureMetadata> metadata;
    const auto captured = found->second.bridge->CapturePresented(kMaximumPreviewFrameCaptureBytes, &metadata);
    for (const auto& record : AnswerPreviewFrameCapture(channel, path, captured, desktop ? preview_armed : 0, metadata))
      g_print("%s", record.c_str());
    return absl::OkStatus();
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
  // The desktop's rotation control during a run: the stitcher's epoch, which
  // names the authorization the desktop wrote into the game. It is the last
  // assignment of its command, so that nothing after it can fail and have it
  // put back when a frame may already carry it. It is checked against the
  // game before anything is set (`AdmitLiveRotation`), and a refusal changes
  // nothing: the desktop then takes its authorization back.
  const auto admit_rotation = [&](const std::vector<PropertyAssignment>& assignments,
                                  bool selecting,
                                  bool* admitted,
                                  std::string* record) -> absl::Status {
    for (size_t index = 0; index < assignments.size(); ++index) {
      const auto& assignment = assignments[index];
      if (assignment.element != "hmstitcher0" || assignment.property != "stitched-output-epoch" ||
          !r.runtime_property(assignment.element, assignment.property))
        continue;
      const auto refuse = [&](absl::StatusCode code, std::string_view reason) {
        return absl::Status(code, absl::StrCat(assignment.element, " ", assignment.property, ": ", reason));
      };
      if (index + 1 != assignments.size())
        return refuse(absl::StatusCode::kFailedPrecondition, "the stitched output's epoch is the last of its command");
      if (paused)
        return refuse(
            absl::StatusCode::kFailedPrecondition, "the stitched output is not turned while the run is paused");
      // The selector's page shows one stitched output, and the corners chosen
      // on it are that output's: the selector refuses to save them for
      // another, so that nothing could be saved at that page any more. While
      // the page is open, or is to open at the cropper's next picture, the
      // output is not turned under it. Behind an open page the frames this
      // epoch would wait for do not pass either.
      if (selecting || selection.pending())
        return refuse(
            absl::StatusCode::kUnavailable,
            "the stitched output is not turned while the scoreboard's corners are being chosen");
      // No selection is pending, so whatever the last one saved has been
      // reported. The stitcher is given those corners here, ahead of the
      // epoch: it takes them as belonging to the rotation it has now, which is
      // the one they were chosen at, and the frames it still stitches of this
      // output leave them untoned. Given after the epoch they would be taken
      // for the turned output's.
      give_selected_corners();
      const auto began = std::chrono::steady_clock::now();
      const auto rotation = AdmitLiveRotation(rotated, assignment.value);
      if (!rotation.ok())
        return refuse(rotation.status().code(), rotation.status().message());
      const auto checked = std::chrono::steady_clock::now();
      std::unique_lock lock(mutex);
      // The stitcher's worker publishes the new output's mask when it begins
      // its next pair, and holds the game's artifacts for as long as the mask
      // takes. A frame that reads its own output's mask from the game after
      // that waits out the mask, finds another output's, and ends the run. The
      // mask's reader reads the game for the first frame of an output and for
      // the run's first, and holds that mask for the frames behind it. So the
      // stitcher is given an epoch once no frame is on its way that still has
      // that read ahead of it (`OutputEpochs::Unread`): at the start of a run
      // its first frame, a pair on its way to the stitcher or inside it
      // included, and after a change the changed output's first frame, from
      // the publication of its mask. The answer waits for that frame, which is
      // a frame's way through the detector, and for no other. A change whose
      // mask is still being made is not waited for: this epoch's authorization
      // has superseded it. Stitched playback reads no mask.
      if (rotated.makes_mask && !changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] {
            return eos || !observed.epochs->Unread(rotation->completed);
          }))
        return refuse(
            absl::StatusCode::kDeadlineExceeded, "the frames before it did not reach the rink mask's reader in time");
      // A graph that has failed or ended is given nothing. The loop reads its
      // status when the command has been answered.
      if (eos)
        return refuse(
            pipeline_status.ok() ? absl::StatusCode::kFailedPrecondition : pipeline_status.code(),
            "the Program graph has stopped");
      const auto waited = std::chrono::steady_clock::now() - checked;
      *admitted = observed.epochs->Admit(rotation->epoch);
      char degrees[32];
      *std::to_chars(degrees, degrees + sizeof(degrees) - 1, rotation->degrees).ptr = 0;
      // What the command took is said for qualification: the desktop gives it
      // three seconds. The check reads the game under its locks, and the wait
      // is the one above.
      *record = absl::StrCat(
          "HSTREAM_AMD_ROTATION status=admitted degrees=",
          degrees,
          " authorization=",
          rotation->epoch.authorization.empty() ? "none" : rotation->epoch.authorization,
          " checked-ms=",
          std::chrono::duration_cast<std::chrono::milliseconds>(checked - began).count(),
          " waited-ms=",
          std::chrono::duration_cast<std::chrono::milliseconds>(waited).count(),
          "\n");
    }
    return absl::OkStatus();
  };
  auto control = Take(
      ProgramRuntimeControl::Create(
          STDIN_FILENO,
          amd.maximum_runtime_command_bytes,
          amd.cancellation_poll_ns,
          {set_paused,
           // The preview plays the recorded audio. Archives carry it whatever
           // the preview does.
           [&](bool muted) -> absl::StatusOr<size_t> {
             if (!shown || !r.audio)
               return size_t{0};
             const auto status = shown->SetAudioMuted(muted);
             if (!status.ok())
               return status;
             return size_t{1};
           },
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
           select_preview,
           [&](const pipeline_internal::PreviewOverlayCommand& command) -> absl::Status {
             const auto& s = command.selection;
             const char* reason = !r.overlays->is_fresh(command)       ? "stale-generation"
                 : !shown                                              ? "preview-unavailable"
                 : r.preview->players_layer_only && (s.play || s.rink) ? "unsupported-layer"
                                                                       : nullptr;
             if (!reason) {
               const auto status = set_layers(s.players, s.play, s.rink);
               if (!status.ok())
                 return status;
               r.overlays->commit(command);
             }
             g_print(
                 "HSTREAM_PREVIEW_OVERLAYS status=%s generation=%" G_GUINT64_FORMAT " players=%u play=%u rink=%u%s%s\n",
                 reason ? "failed" : "applied",
                 command.generation,
                 unsigned(s.players),
                 unsigned(s.play),
                 unsigned(s.rink),
                 reason ? " reason=" : "",
                 reason ? reason : "");
             return absl::OkStatus();
           },
           r.stop,
           // The assignments of one command are applied together or not at
           // all. Each one applied is acknowledged in the desktop's form, with
           // the value as it was sent.
           [&](const std::string& text, bool several) -> absl::Status {
             const auto assignments = ParsePropertyAssignments(text, several);
             // This run holds the tone on the stitcher, and the record above
             // says so. A desktop that sends a tone edit before it reads that
             // record addresses the cropper, where the same videoprep
             // property exists and would adjust the Program picture a second
             // time, after the panorama the stitched archive keeps. Such an
             // edit is applied where this run holds it. The answer names the
             // element the command named, which is what the desktop matches
             // its own pending edit against.
             auto routed = assignments.ok() ? *assignments : std::vector<PropertyAssignment>{};
             for (auto& assignment : routed)
               if (assignment.element == "playcropper0")
                 for (const auto& tone : kToneControls)
                   if (assignment.property == tone.property)
                     assignment.element = "hmstitcher0";
             auto status = !assignments.ok() ? assignments.status()
                 : !r.runtime_property       ? absl::UnimplementedError("this run takes no runtime properties")
                                             : absl::OkStatus();
             // A command that asks for a selection opens the selector at the
             // cropper's next picture, which can be before the command's
             // other assignments are applied. Those are held as by an open
             // selector, and the command applies nothing.
             const bool asks = std::any_of(routed.begin(), routed.end(), [&](const PropertyAssignment& assignment) {
               return is_cropper(assignment.element) && assignment.property == "scoreboard-reselect";
             });
             for (const auto& assignment : routed)
               if (status.ok() && r.runtime_property(assignment.element, assignment.property) &&
                   (held_by_selector(assignment.element, assignment.property) ||
                    (asks && takes_cropper_lock(assignment.element, assignment.property))))
                 status = absl::UnavailableError(
                     assignment.element + " " + assignment.property + ": the scoreboard selector is open");
             // The selector opens at the cropper's next picture, and the
             // corners chosen there are reported for the output the run is on.
             // While that output is being turned the next picture can still
             // be one of the output before it: the request is refused, and
             // asked again once the turned output plays it is taken.
             std::string selected_output;
             if (status.ok() && asks) {
               std::lock_guard lock(mutex);
               if (turning())
                 for (const auto& assignment : routed)
                   if (is_cropper(assignment.element) && assignment.property == "scoreboard-reselect")
                     status = absl::UnavailableError(
                         assignment.element + " " + assignment.property + ": the stitched output is being turned");
               selected_output = observed.epochs->current().generation;
             }
             // A live rotation gives the stitcher another output. The runner
             // knows that output before a frame of it can leave the stitcher,
             // and forgets it again where the stitcher was not given it.
             bool admitted = false;
             std::string rotation_record;
             if (status.ok())
               status = admit_rotation(routed, asks, &admitted, &rotation_record);
             if (status.ok())
               status = ApplyRuntimeProperties(graph.get(), routed, r.runtime_property);
             if (!status.ok() && admitted) {
               std::lock_guard lock(mutex);
               observed.epochs->Retract();
             }
             if (status.ok() && !rotation_record.empty())
               g_print("%s", rotation_record.c_str());
             // The desktop anchors both of these at the start of a line, so
             // they are framed as the `HSTREAM_` records are. Their text is
             // what it reads, and is not changed.
             if (!status.ok()) {
               // A reason names the element the assignment was applied to.
               // Say the one the command named, so the desktop can tell which
               // of its own edits failed.
               const auto said = assignments.ok() ? FailureAsAddressed(status.message(), routed, *assignments)
                                                  : std::string(status.message());
               g_print("runtime command failed: %s\n", said.c_str());
               return absl::OkStatus();
             }
             adopt_player_drawing();
             for (const auto& assignment : *assignments) {
               // The cropper took the request and starts the selector at its
               // next picture. From here until that selection has ended the
               // run treats the cropper as held.
               if (assignment.property == "scoreboard-reselect" && is_cropper(assignment.element))
                 selection.Expect(selected_output);
               g_print(
                   "runtime property %s %s=%s\n",
                   assignment.element.c_str(),
                   assignment.property.c_str(),
                   assignment.value.c_str());
             }
             return absl::OkStatus();
           },
           [&](uint32_t layers) -> absl::StatusOr<bool> {
             if (!cropper)
               return false;
             if (selection.pending()) {
               held_layers = guint(layers);
               return true;
             }
             held_layers.reset();
             apply_player_drawing(guint(layers));
             return true;
           },
           [&](const std::string& line) -> absl::Status {
             g_print("%s", inspector.Answer(line).c_str());
             adopt_player_drawing();
             return absl::OkStatus();
           },
           capture_frame}));
  // While the run is paused no picture comes, and nothing else looks at an
  // output's own pipeline: an encoder can reject a packet it was handed
  // before the pause. Its failure ends the wait for a command, and the run.
  if (scoreboard::PausedLayoutFrame::Requested())
    control->SetPauseCapture([&, capture = crop ? crop : stitch](uint64_t generation) {
      std::optional<GstClockTime> presented;
      const auto& channel = routes.selected_channel();
      if (desktop && (channel == "program" || channel == "stitched")) {
        const auto found = channels.find(channel);
        presented = found == channels.end() ? GST_CLOCK_TIME_NONE : found->second.bridge->PausedFramePts();
      } else if (!desktop && shown) {
        presented = shown->PausedFramePts();
      }
      scoreboard::PausedLayoutFrame::Publish(scoreboard::PausedLayoutFrame::From(capture), generation, presented);
    });
  if (crop && scoreboard::PausedLayoutFrame::Requested())
    control->SetBeforeResume([&, cropper = crop, stitcher = scoreboard_camera ? nullptr : stitch](uint64_t generation) {
      const auto owner = scoreboard::PausedLayoutFrame::From(cropper);
      if (!owner)
        return;
      const auto corners = owner->BeforeResume(generation);
      if (stitcher && !reading_stitcher && !corners.empty()) {
        reading_stitcher = stitcher;
        set_reading_corners(corners);
      }
    });
  control->SetIdle([&]() -> absl::Status {
    for (auto* bridge : bridges) {
      const auto status = bridge->Poll();
      if (!status.ok())
        return status;
    }
    // The selector can open, or close, while the run is paused.
    follow_selection();
    // A picture handed over before the pause can be drawn during it, and the
    // selection waiting for it is answered then.
    return publish_preview_ready();
  });
  g_print("HSTREAM_AMD_PREPARATION state=ready\n");
  publish_session();
  if (r.topology)
    r.topology(pipeline::inspectPipelineGraph(graph.get()));
  if (shown && r.overlays->selection().any())
    Check(set_layers(r.overlays->selection().players, r.overlays->selection().play, r.overlays->selection().rink));
  if (shown && desktop) {
    // Every channel starts hidden, Program's too, and the first selection
    // shows the one the run starts on: no other window draws, and `none`
    // leaves them all dark. The protocol is announced before that selection
    // is answered.
    Check(shown->SetPreviewVisible(false, 0));
    g_print("HSTREAM_PREVIEW_RUNTIME status=ready channel=%s generation=1\n", r.preview->active.c_str());
    Check(select_preview(r.preview->active, 1));
  }
  // The rates count from here, as the default runner's do: the preparation is not part of them.
  r.reset_rates();
  const char* reason = "source-eos";
  const auto replay_end = launch.telemetry_replay ? launch.telemetry_replay->end_time_ns() : std::nullopt;
  // The monitor records why the graph stopped and then interrupts what this
  // thread may be waiting in: the source's wait for room, its push, and the
  // reader. Each of those answers that it was interrupted. The run's status
  // is the graph's, so that is read before any such answer is taken.
  const auto unless_stopped = [&](auto answer) {
    {
      std::lock_guard lock(mutex);
      Check(pipeline_status);
    }
    return Take(std::move(answer));
  };
  for (;;) {
    // A run with nothing left to play ends, and takes no further command: a
    // pause now would hold a run that has finished. Only a run whose last
    // pair reached the recording's end asks. The question reads the next
    // pair, and a Stop that is already queued must neither wait for a picture
    // it will not play nor fail with it.
    if (r.start + stands >= r.reader.duration() && !unless_stopped(r.reader.Peek()))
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
    Check(follow_rink_mask());
    follow_selection();
    // The graph takes a pair when it has room for one. While it has none the
    // run goes on taking commands: a graph the cropper holds for the
    // operator's scoreboard corners has none for as long as the operator
    // takes, one whose stitcher is making a changed output's rink mask has
    // none for seconds, and the desktop's Stop and its pause have to be read
    // all the same.
    if (!unless_stopped(source->AwaitRoom(std::chrono::nanoseconds(amd.cancellation_poll_ns))))
      continue;
    gpu::StereoPairTiming timing{};
    // A seek may have moved the run, to the recording's end among other
    // places. Leave both camera pads active until the mux has delivered its
    // last pair.
    const auto next_pair = unless_stopped(r.reader.Peek());
    if (!next_pair)
      break;
    // Replay's end is exclusive. Never submit the first pair outside it: the
    // replacement element drops that pair, so it cannot count toward settled().
    if (replay_end && next_pair->time >= *replay_end) {
      reason = "end-boundary";
      break;
    }
    // A seek can put the run at or past its clip's last frame.
    if (clip_frames && clip_place(next_pair->time) >= clip_frames) {
      reason = "end-boundary";
      break;
    }
    // The stitcher can put out this pair's frame before the push returns.
    {
      std::lock_guard lock(mutex);
      observed.epochs->Submitted(next_pair->time - origin);
    }
    auto next = source->PushNext(&timing);
    if (!next.ok() || !*next) {
      std::lock_guard lock(mutex);
      observed.epochs->Withdraw();
    }
    if (!unless_stopped(std::move(next)))
      break;
    stands = timing.time + timing.duration - r.start;
    ++submitted;
    next_preview_time = timing.time - origin + 1;
    Check(publish_preview_ready());
    // This pair was the clip's last, or the last the time limit allows.
    if (clip_frames && clip_place(timing.time) + 1 >= clip_frames) {
      reason = "end-boundary";
      break;
    }
    if (limit_frames && earlier_frames + submitted >= limit_frames) {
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
  // The last pairs are finished within the time the run gives each of its
  // waits. A run that reaches its end while the operator still chooses the
  // scoreboard's corners waits for the operator instead, for as long as that
  // takes, and goes on taking commands meanwhile, a Stop among them.
  for (;;) {
    follow_selection();
    const auto state = settle([&] { return selection.active(); });
    if (state == Settle::kSettled)
      break;
    if (state == Settle::kTimedOut) {
      std::lock_guard lock(mutex);
      Require(
          false,
          "Timed out waiting for final stereo pair (" + std::to_string(observed.frames) + "/" +
              std::to_string(submitted) + ")");
    }
    const auto command = control->Service();
    {
      std::lock_guard lock(mutex);
      Check(pipeline_status);
    }
    if (!(absl::IsCancelled(command) && r.drain()))
      Check(command);
    // A Stop read here closes the selector through the monitor. The outputs
    // of a run that was paused meanwhile are resumed, as after the loop above.
    if (r.drain() && paused)
      Check(set_paused(false));
    std::unique_lock lock(mutex);
    changed.wait_for(lock, std::chrono::nanoseconds(amd.cancellation_poll_ns));
  }
  // A live rotation that is still pending ends with the run. The stitcher's
  // worker finishes the mask it is making and publishes it, and the stream's
  // end follows. The pairs that waited behind the mask are not played: the
  // cameras' end reaches the outputs ahead of them, so their frames stop at
  // the stitcher's source pad, before the tracker and the recording see them,
  // and are counted as dropped. No command is read from here on, so no epoch
  // is admitted after this.
  {
    std::lock_guard lock(mutex);
    Check(pipeline_status);
    observed.abandon = observed.epochs->pending();
  }
  // The last pictures may be the ones a waiting selection was to show.
  Check(publish_preview_ready());
  Check(source->End());
  {
    std::unique_lock lock(mutex);
    // The stream's end waits behind the mask a pending rotation is making,
    // which has no deadline. The changed output's first frame, which stops at
    // the stitcher's source pad, says the mask is made, and the drain's own
    // deadline counts from there: for the pairs behind that frame, which are
    // stitched and not played, and for each output's end.
    changed.wait(lock, [&] { return eos || !observed.epochs->pending() || observed.mask_made; });
    if (observed.mask_made)
      g_print("HSTREAM_AMD_ROTATION status=ending\n");
    Require(
        changed.wait_for(lock, std::chrono::nanoseconds(amd.operation_timeout_ns), [&] { return eos; }),
        "Timed out draining streaming Program graph");
    Check(pipeline_status);
  }
  for (auto* bridge : bridges)
    Check(bridge->Wait());
  // Every preview has drawn all it was given. A selection that was waiting
  // for one of the last pictures is answered now.
  Check(publish_preview_ready());
  // A run that draws into no window says what each preview's draws did: how
  // many let a picture be drawn and how many cleared the window instead. A
  // channel that was never selected has drawn no picture, and a window
  // without channels has never been cleared.
  if (r.preview && r.preview->gl_context)
    for (const auto& [name, channel] : channels) {
      const auto draws = Take(channel.bridge->PreviewDrawn());
      g_print(
          "HSTREAM_AMD_PREVIEW_DRAWN channel=%s pictures=%" G_GUINT64_FORMAT " cleared=%" G_GUINT64_FORMAT "\n",
          name.c_str(),
          static_cast<guint64>(draws.pictures),
          static_cast<guint64>(draws.cleared));
    }
  // The stream has ended: a pair that put out no frame was dropped by the
  // stitcher, which drops pairs only under a superseded live rotation.
  {
    std::lock_guard lock(mutex);
    observed.epochs->Ended();
    Require(
        observed.frames + observed.epochs->dropped() == submitted,
        "Streaming Program frame count changed before publication");
    if (const auto dropped = earlier_dropped + observed.epochs->dropped())
      g_print("HSTREAM_AMD_ROTATION status=dropped pairs=%" G_GUINT64_FORMAT "\n", static_cast<guint64>(dropped));
  }
  // Every output has ended. The caller checks what they wrote before the run
  // is declared complete.
  const auto frames = earlier_frames + observed.frames;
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

absl::StatusOr<std::pair<int, int>> FittedPreviewSize(int width, int height, int program_width, int program_height) {
  if (width < 2 || height < 2 || program_width < 2 || program_height < 2)
    return absl::InvalidArgumentError("A preview needs a picture and a Program picture");
  EncoderDimensionLimits bounds;
  bounds.max_width = static_cast<guint>(program_width);
  bounds.max_height = static_cast<guint>(program_height);
  const auto fit = fit_encoder_dimensions(static_cast<guint>(width), static_cast<guint>(height), bounds);
  if (!fit)
    return absl::InvalidArgumentError("The picture does not fit the Program picture's size as a preview");
  return std::make_pair(static_cast<int>(fit->first), static_cast<int>(fit->second));
}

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
