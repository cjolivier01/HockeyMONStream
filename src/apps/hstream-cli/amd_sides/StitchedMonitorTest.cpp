// The stitched monitor of the one application on AMD (StitchedMonitor.h): for which configurations the
// stream an instance hands its sinks is the panorama, which channel a render sink is there, what that
// channel is called and what its output is called where it fails, where the panorama's size is read, and
// what the opener turns down before it makes anything. The configurations are the shipped structural file's
// sections through the application's own functions for each kind of stage. Nothing is drawn: no device.
// docs/gpu-backend-one-application-plan.md, unit 29b.
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <gst/gst.h>

#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/SinkSchema.h"
#include "src/apps/hstream-cli/StitchingCalibrationMode.h"
#include "src/apps/hstream-cli/amd_sides/ArchiveLaunch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewChannel.h"
#include "src/apps/hstream-cli/amd_sides/StitchedMonitor.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
using hm::application::amd::ChannelOfPreviewElement;
using hm::application::amd::HasArchiveSink;
using hm::application::amd::InstanceStreamIsThePanorama;
using hm::application::amd::IsRenderSinksChannel;
using hm::application::amd::MakePreviewChannel;
using hm::application::amd::NewProgramPreviewChannel;
using hm::application::amd::OpenStitchedMonitor;
using hm::application::amd::PreviewChannelName;
using hm::application::amd::PreviewChannelParts;
using hm::application::amd::PreviewChannelText;
using hm::application::amd::PreviewOutput;
using hm::application::amd::PreviewPicture;
using hm::application::amd::PreviewPictureTaken;
using hm::application::amd::RenderSinksChannel;
using hm::application::amd::RenderSinksChannelText;
using hm::application::amd::RenderSinksOutputWords;
using hm::application::amd::RenderSinksPictureOf;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// The calls GLib and GStreamer refuse while the tests run: each is said as a critical message, and none is
// expected here: a parent, a pad or caps that are not there are asked for nothing. GStreamer's video
// library, which reads the caps, says its refusals under a name of its own. The first few are printed;
// under a sweep of single edits the first one ends the test.
std::atomic<int> refused{0};

void CountRefused(const gchar* domain, GLogLevelFlags, const gchar* message, gpointer) {
  if (++refused <= 5)
    std::cerr << "REFUSED: " << (domain ? domain : "") << ": " << (message ? message : "") << std::endl;
  if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
    std::cout << checks << " checks, a call was refused" << std::endl;
    std::_Exit(1);
  }
}

template <class T>
void ExpectStatus(
    const absl::StatusOr<T>& result,
    absl::StatusCode code,
    const std::string& message,
    const std::string& what) {
  Expect(
      !result.ok() && result.status().code() == code && result.status().message() == message,
      what + ": " + (result.ok() ? std::string("answered") : result.status().ToString()));
}

const PreviewChannelName kProgram{PreviewPicture::kProgram, 0};
const PreviewChannelName kStitched{PreviewPicture::kStitched, 0};
const PreviewChannelName kMonitor{PreviewPicture::kMonitor, 0};
const PreviewChannelName kCamera{PreviewPicture::kCamera, 1};

// The five stages that take the panorama for Program, by their sections' names.
const char* const kStages[] = {"primary-gie", "ds-fieldmask", "tracker", "ds-playtracker", "hmplaycropper"};

// The structural file a launch is made from, with the stitcher switched on as the configurator switches it
// on for a game of two cameras.
YAML::Node structural;
YAML::Node Program() {
  YAML::Node pipeline = YAML::Clone(structural);
  pipeline["hmstitcher"]["enable"] = 1;
  return pipeline;
}

bool On(const YAML::Node& pipeline, const std::string& section) {
  const YAML::Node stage = pipeline[section];
  return stage.IsMap() && stage["enable"].IsDefined() && stage["enable"].as<int>() != 0;
}

// A configuration's flags as the application's parser reads them from the sections: each stage's `enable`
// under its section's name (deepstream_app_config_parser_yaml.cpp).
std::unique_ptr<NvDsConfig> Read(const YAML::Node& pipeline) {
  auto config = std::make_unique<NvDsConfig>();
  config->hmsticher_config.enable = On(pipeline, "hmstitcher");
  config->primary_gie_config.enable = On(pipeline, "primary-gie");
  config->dsfieldmask_config.enable = On(pipeline, "ds-fieldmask");
  config->tracker_config.enable = On(pipeline, "tracker");
  config->dsplaytracker_config.enable = On(pipeline, "ds-playtracker");
  config->hmplaycropper_config.enable = On(pipeline, "hmplaycropper");
  return config;
}

// The sinks a configuration enables for its one source, as the sinks' seam is handed them, and whether the
// instance's sinks are the archives' bin, which alone makes a render sink's channel.
bool HasARenderSinksBin(const YAML::Node& pipeline) {
  std::vector<NvDsSinkSubBinConfig> sinks;
  for (const auto& entry : pipeline) {
    const std::string name = entry.first.as<std::string>();
    const YAML::Node section = entry.second;
    if (name.rfind("sink", 0) != 0 || !section.IsMap() || !section["type"].IsDefined())
      continue;
    NvDsSinkSubBinConfig sink{};
    sink.enable = On(pipeline, name);
    sink.type = static_cast<NvDsSinkType>(section["type"].as<int>());
    sinks.push_back(sink);
  }
  return HasArchiveSink(static_cast<guint>(sinks.size()), sinks.data(), 0);
}

void TestTheStage() {
  // The shipped file has each of the five stages on: Program's graph.
  const YAML::Node shipped = Program();
  for (const char* stage : kStages)
    Expect(On(shipped, stage), std::string("the shipped file has ") + stage + " on");
  const auto program = Read(shipped);
  Expect(!InstanceStreamIsThePanorama(*program), "Program's graph hands its sinks Program");
  Expect(
      RenderSinksChannel(*program).picture == PreviewPicture::kProgram && RenderSinksChannel(*program).camera == 0,
      "its render sink is Program's preview, which names no camera");

  // A launch that only stitches: the application's own function for it switches all five off.
  for (const bool mask : {false, true}) {
    YAML::Node pipeline = Program();
    hm::pipeline_internal::configure_stitching_calibration_pipeline(pipeline, mask);
    for (const char* stage : kStages)
      Expect(!On(pipeline, stage), std::string("a launch that only stitches has ") + stage + " off");
    const auto stitched = Read(pipeline);
    Expect(InstanceStreamIsThePanorama(*stitched), "a launch that only stitches hands its sinks the panorama");
    const PreviewChannelName channel = RenderSinksChannel(*stitched);
    Expect(
        channel.picture == PreviewPicture::kMonitor && channel.camera == 0 && PreviewChannelText(channel) == "stitched",
        "its render sink is the stitched monitor, named stitched, which names no camera");
  }

  // A Program configuration whose cropper a layer switched off is neither: the question answers no, and
  // its render sink would be Program's. The start-up opens no such launch (amd_program_launch_test).
  {
    YAML::Node pipeline = Program();
    pipeline["hmplaycropper"]["enable"] = 0;
    const auto cropless = Read(pipeline);
    Expect(!InstanceStreamIsThePanorama(*cropless), "Program's stages without the cropper are no stitching stage");
    Expect(RenderSinksChannel(*cropless).picture == PreviewPicture::kProgram, "and have no stitched monitor");
  }
  // Each of the five by itself, with the other four off: no.
  for (const char* on : kStages) {
    YAML::Node pipeline = Program();
    hm::pipeline_internal::configure_stitching_calibration_pipeline(pipeline);
    pipeline[on]["enable"] = 1;
    Expect(!InstanceStreamIsThePanorama(*Read(pipeline)), std::string("with ") + on + " alone on: no");
  }
  // Each of the five by itself off, with the other four on: no.
  for (const char* off : kStages) {
    YAML::Node pipeline = Program();
    pipeline[off]["enable"] = 0;
    Expect(!InstanceStreamIsThePanorama(*Read(pipeline)), std::string("with ") + off + " alone off: no");
  }
  // Without the stitcher the stream is the cameras' own, whatever else is off.
  {
    YAML::Node pipeline = Program();
    hm::pipeline_internal::configure_stitching_calibration_pipeline(pipeline);
    pipeline["hmstitcher"]["enable"] = 0;
    Expect(!InstanceStreamIsThePanorama(*Read(pipeline)), "no stitcher, no panorama");
    Expect(!InstanceStreamIsThePanorama(*std::make_unique<NvDsConfig>()), "a configuration of nothing: no");
  }

  // The application's other configurations of a stitching stage, each with a render sink enabled before
  // its function runs. The stitching benchmark's stream is the panorama too, and so are the sampling's, the
  // materialization's and the mask preparation's: each of those functions leaves one sink, the one that
  // discards, so the instance's sinks are not the archives' bin and no render sink's channel is made: no
  // monitor is asked for. The player scan runs the detector and the field mask: no.
  struct Stage {
    const char* name;
    void (*configure)(YAML::Node);
    bool panorama;
  };
  const Stage stages[] = {
      {"the stitching benchmark",
       +[](YAML::Node pipeline) { hm::pipeline_internal::configure_stitching_benchmark_pipeline(pipeline); },
       true},
      {"the player scan",
       +[](YAML::Node pipeline) { hm::pipeline_internal::configure_stitching_player_scan_pipeline(pipeline); },
       false},
      {"the detector's sampling",
       +[](YAML::Node pipeline) { hm::pipeline_internal::configure_int8_sampling_pipeline(pipeline); },
       true},
      {"the selected frames' materialization",
       +[](YAML::Node pipeline) { hm::pipeline_internal::configure_selected_frame_materialization_pipeline(pipeline); },
       true},
      {"the mask's preparation",
       +[](YAML::Node pipeline) { hm::pipeline_internal::configure_rink_mask_preparation_pipeline(pipeline, true); },
       true},
  };
  for (const Stage& stage : stages) {
    YAML::Node pipeline = Program();
    // The launch's render sink, as `--enable-sinks=RENDER` enables it: the structural file's `sink1`.
    pipeline["sink1"]["enable"] = 1;
    Expect(
        pipeline["sink1"]["type"].as<int>() == hm::sink_schema::kRender && HasARenderSinksBin(pipeline),
        std::string(stage.name) + ": the launch's render sink makes the archives' bin");
    stage.configure(pipeline);
    Expect(
        InstanceStreamIsThePanorama(*Read(pipeline)) == stage.panorama,
        std::string(stage.name) + (stage.panorama ? ": its stream is the panorama" : ": its stream is not asked"));
    Expect(
        On(pipeline, "sink0") && pipeline["sink0"]["type"].as<int>() == hm::sink_schema::kFake &&
            !On(pipeline, "sink1"),
        std::string(stage.name) + ": its one sink discards");
    Expect(!HasARenderSinksBin(pipeline), std::string(stage.name) + ": no render sink, so no monitor is asked for");
  }
  // A launch that only stitches keeps the sinks the launch enabled: the render sink stays, and with it the
  // archives' bin, whose render sink's branch is the monitor.
  {
    YAML::Node pipeline = Program();
    pipeline["sink1"]["enable"] = 1;
    hm::pipeline_internal::configure_stitching_calibration_pipeline(pipeline);
    Expect(HasARenderSinksBin(pipeline), "a launch that only stitches keeps its render sink");
  }
}

// A channel's element of each kind, never started.
struct Elements {
  GstElement* program = nullptr;
  GstElement* monitor = nullptr;
  GstElement* stitched = nullptr;
  GstElement* camera = nullptr;
  GstElement* other = nullptr;

  static PreviewChannelParts Parts(const PreviewChannelName& channel) {
    PreviewChannelParts parts;
    parts.channel = channel;
    parts.pending_events = 10;
    parts.say = [](const std::string&) {};
    return parts;
  }
  static GstElement* Whole(const PreviewChannelName& channel) {
    PreviewChannelParts parts = Parts(channel);
    parts.open = [](const GstCaps*, GstElement*, PreviewPictureTaken) {
      return absl::StatusOr<std::unique_ptr<PreviewOutput>>(absl::InternalError("the test opens none"));
    };
    parts.frames = [](GstPad** src) {
      GstElement* identity = gst_element_factory_make("identity", nullptr);
      *src = gst_element_get_static_pad(identity, "src");
      return identity;
    };
    return MakePreviewChannel(std::move(parts));
  }
  Elements() {
    program = NewProgramPreviewChannel("sink_sub_bin2", Parts(kProgram));
    monitor = NewProgramPreviewChannel("sink_sub_bin2", Parts(kMonitor));
    stitched = Whole(kStitched);
    camera = Whole(kCamera);
    other = gst_bin_new("other");
    for (GstElement* element : {program, monitor, stitched, camera, other})
      if (element)
        gst_object_ref_sink(element);
  }
  ~Elements() {
    for (GstElement* element : {program, monitor, stitched, camera, other})
      if (element)
        gst_object_unref(element);
  }
};

void TestTheChannels() {
  Elements elements;
  Expect(
      elements.program && elements.monitor && elements.stitched && elements.camera,
      "a channel's element of each kind is made");
  if (!elements.program || !elements.monitor || !elements.stitched || !elements.camera)
    return;
  const auto monitor = ChannelOfPreviewElement(elements.monitor);
  Expect(monitor && monitor->picture == PreviewPicture::kMonitor, "the monitor's element is the monitor's channel");

  // Which elements are a render sink's channel: lent by the instance's sinks.
  Expect(IsRenderSinksChannel(elements.program), "Program's channel is a render sink's");
  Expect(IsRenderSinksChannel(elements.monitor), "the stitched monitor's channel is a render sink's");
  Expect(!IsRenderSinksChannel(elements.stitched), "Stitched's own channel is not: it is a party of its own");
  Expect(!IsRenderSinksChannel(elements.camera), "nor is a camera's");
  Expect(!IsRenderSinksChannel(elements.other), "nor an element that is no channel");
  Expect(!IsRenderSinksChannel(nullptr), "nor no element");

  // The desktop's name of the render sink's channel.
  Expect(RenderSinksChannelText(elements.program) == "program", "Program's channel is program");
  Expect(RenderSinksChannelText(elements.monitor) == "stitched", "the stitched monitor's channel is stitched");
  Expect(RenderSinksChannelText(elements.other) == "program", "an element that is no channel is named as before");
  Expect(RenderSinksChannelText(nullptr) == "program", "and so is none");

  // What the output is called where a sentence says that it failed.
  Expect(RenderSinksOutputWords(kProgram) == "Program's preview", "Program's preview, in the words it had");
  Expect(RenderSinksOutputWords(kMonitor) == "The preview of stitched", "the stitched monitor by its channel's name");
  Expect(RenderSinksOutputWords({}) == "Program's preview", "a channel that was never named is Program's");
}

// The sinks of a test: an element with the pad `sink` in front of a sink that takes anything, as the
// instance's sinks have theirs, and a pad of the test's own that feeds it.
struct Sinks {
  GstElement* bin = nullptr;
  GstPad* source = nullptr;
  bool started = false;

  explicit Sinks(bool with_pad = true) {
    bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("sink_bin")));
    GstElement* inner = gst_element_factory_make("fakesink", "sink_bin_queue");
    g_object_set(inner, "async", FALSE, "sync", FALSE, nullptr);
    gst_bin_add(GST_BIN(bin), inner);
    if (with_pad) {
      GstPad* target = gst_element_get_static_pad(inner, "sink");
      GstPad* entry = gst_ghost_pad_new("sink", target);
      gst_object_unref(target);
      gst_element_add_pad(bin, entry);
      source = gst_pad_new("src", GST_PAD_SRC);
      Expect(gst_pad_link(source, entry) == GST_PAD_LINK_OK, "the test's pad feeds the sinks");
      gst_pad_set_active(source, TRUE);
    }
  }
  ~Sinks() {
    gst_element_set_state(bin, GST_STATE_NULL);
    if (source) {
      gst_pad_set_active(source, FALSE);
      gst_object_unref(source);
    }
    gst_object_unref(bin);
  }
  void Play() {
    Expect(gst_element_set_state(bin, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the test's sinks play");
  }
  // The caps of a stream come to the sinks' pad, as they do ahead of its first picture.
  void Caps(const char* text) {
    if (!started)
      gst_pad_push_event(source, gst_event_new_stream_start("stitched-monitor-test"));
    started = true;
    GstCaps* caps = gst_caps_from_string(text);
    Expect(gst_pad_push_event(source, gst_event_new_caps(caps)), std::string("the sinks take the caps ") + text);
    gst_caps_unref(caps);
  }
};

void TestThePicture() {
  Elements elements;
  if (!elements.program || !elements.monitor)
    return;
  // Program's picture is the cropper's, and its element is not asked for it.
  for (GstElement* element : {elements.program, elements.monitor, elements.other, static_cast<GstElement*>(nullptr)}) {
    const auto program = RenderSinksPictureOf(kProgram, element, 3840, 2160);
    Expect(
        program.ok() && program->channel.picture == PreviewPicture::kProgram && program->width == 3840 &&
            program->height == 2160,
        "Program's picture is the size the cropper's settings name: " + program.status().ToString());
  }
  // The stitched monitor's is the panorama, found from the monitor's own channel.
  const std::string none = "The preview of stitched has no channel";
  ExpectStatus(
      RenderSinksPictureOf(kMonitor, nullptr, 3840, 2160),
      absl::StatusCode::kInternal,
      none,
      "the monitor without an element");
  ExpectStatus(
      RenderSinksPictureOf(kMonitor, elements.program, 3840, 2160),
      absl::StatusCode::kInternal,
      none,
      "the monitor with Program's element");
  ExpectStatus(
      RenderSinksPictureOf(kMonitor, elements.stitched, 3840, 2160),
      absl::StatusCode::kInternal,
      none,
      "the monitor with Stitched's own element");
  ExpectStatus(
      RenderSinksPictureOf(kMonitor, elements.other, 3840, 2160),
      absl::StatusCode::kInternal,
      none,
      "the monitor with an element that is no channel");
  // The element stands in nothing, or in an element without the pad.
  const std::string nowhere = "The stitched monitor stands in no sinks that hand it the panorama";
  ExpectStatus(
      RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160),
      absl::StatusCode::kFailedPrecondition,
      nowhere,
      "a monitor's element that stands in nothing");
  {
    Sinks padless(false);
    Expect(gst_bin_add(GST_BIN(padless.bin), elements.monitor), "the monitor's element in sinks without a pad");
    const int before = GST_OBJECT_REFCOUNT_VALUE(padless.bin);
    ExpectStatus(
        RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160),
        absl::StatusCode::kFailedPrecondition,
        nowhere,
        "sinks without the pad");
    Expect(
        GST_OBJECT_REFCOUNT_VALUE(padless.bin) == before, "a look that finds no pad keeps no reference of the sinks");
    gst_bin_remove(GST_BIN(padless.bin), elements.monitor);
  }
  {
    // A parent that is no element has no pad to be asked for: the monitor stands in no sinks.
    GstPad* stranger = GST_PAD(gst_object_ref_sink(gst_pad_new("stranger", GST_PAD_SRC)));
    Expect(
        gst_object_set_parent(GST_OBJECT(elements.monitor), GST_OBJECT(stranger)),
        "the monitor's element under a parent that is no element");
    ExpectStatus(
        RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160),
        absl::StatusCode::kFailedPrecondition,
        nowhere,
        "a parent that is no element");
    gst_object_unparent(GST_OBJECT(elements.monitor));
    gst_object_unref(stranger);
  }
  {
    // In the sinks, as the render sink's branch stands: nothing before the caps, then the panorama's size,
    // which is not Program's, and the size of the caps that came last.
    Sinks sinks;
    Expect(gst_bin_add(GST_BIN(sinks.bin), elements.monitor), "the monitor's element in the sinks");
    sinks.Play();
    GstPad* entry = gst_element_get_static_pad(sinks.bin, "sink");
    // What a look holds of the sinks and of their pad, beside the test's own references.
    const auto held = [&] {
      return std::make_pair(GST_OBJECT_REFCOUNT_VALUE(sinks.bin), GST_OBJECT_REFCOUNT_VALUE(entry));
    };
    const auto before = held();
    ExpectStatus(
        RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160),
        absl::StatusCode::kFailedPrecondition,
        "The panorama came to the sinks without its caps",
        "before the caps");
    Expect(held() == before, "a look before the caps keeps no reference of the sinks or of their pad");
    sinks.Caps("video/x-raw, format=RGBA, width=12348, height=3258, framerate=30000/1001");
    GstCaps* current = gst_pad_get_current_caps(entry);
    const int caps_before = GST_CAPS_REFCOUNT_VALUE(current);
    const auto panorama = RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160);
    Expect(
        panorama.ok() && panorama->channel.picture == PreviewPicture::kMonitor && panorama->channel.camera == 0 &&
            panorama->width == 12348 && panorama->height == 3258,
        "the panorama's size at the sinks' pad: " + panorama.status().ToString());
    Expect(
        held() == before && GST_CAPS_REFCOUNT_VALUE(current) == caps_before,
        "a look at the panorama's size keeps no reference of the sinks, of their pad or of the caps: " +
            std::to_string(GST_CAPS_REFCOUNT_VALUE(current)) + " of the caps where there were " +
            std::to_string(caps_before));
    gst_caps_unref(current);
    sinks.Caps("video/x-raw(memory:NVMM), format=RGBA, width=8192, height=2160, framerate=25/1");
    const auto other = RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160);
    Expect(
        other.ok() && other->width == 8192 && other->height == 2160,
        "the caps that came last, in GPU memory: " + other.status().ToString());
    // Program's channel in the same sinks still shows Program's picture.
    const auto program = RenderSinksPictureOf(kProgram, elements.monitor, 3840, 2160);
    Expect(program.ok() && program->width == 3840 && program->height == 2160, "Program's is not read from the pad");
    sinks.Caps("audio/x-raw, format=S16LE, rate=48000, channels=2, layout=interleaved");
    ExpectStatus(
        RenderSinksPictureOf(kMonitor, elements.monitor, 3840, 2160),
        absl::StatusCode::kInvalidArgument,
        "The panorama came to the sinks with caps that are no picture's",
        "caps that are no picture's");
    Expect(held() == before, "a look at caps that are no picture's keeps no reference of the sinks or of their pad");
    gst_object_unref(entry);
    gst_element_set_state(sinks.bin, GST_STATE_NULL);
    gst_bin_remove(GST_BIN(sinks.bin), elements.monitor);
  }
}

void TestTheOpener() {
  GstElement* handoff = GST_ELEMENT(gst_object_ref_sink(hm::program::NewProgramHandoffSink(16)));
  hm::program::VaProgramSinkConfig sink{};
  sink.kind = hm::program::VaProgramSinkKind::kPreview;
  // A rink map is refused before anything else is looked at: the launcher's monitor is given none.
  ExpectStatus(
      OpenStitchedMonitor(handoff, sink, hm::gpu::RgbResizeFilter::kArea, {768, 384}, std::nullopt, {}, true),
      absl::StatusCode::kInvalidArgument,
      "The stitched monitor draws no rink map",
      "a rink map for the monitor");
  ExpectStatus(
      OpenStitchedMonitor(nullptr, sink, hm::gpu::RgbResizeFilter::kArea, {768, 384}, std::nullopt, {}, true),
      absl::StatusCode::kInvalidArgument,
      "The stitched monitor draws no rink map",
      "a rink map and no element to read");
  // What the launcher's monitor refuses, in its words: an output that is no window's, and no element.
  hm::program::VaProgramSinkConfig file = sink;
  file.kind = hm::program::VaProgramSinkKind::kHevcMp4;
  ExpectStatus(
      OpenStitchedMonitor(handoff, file, hm::gpu::RgbResizeFilter::kArea, {768, 384}, std::nullopt, {}, false),
      absl::StatusCode::kInvalidArgument,
      "A stitched monitor requires a preview window",
      "a monitor that is no window");
  ExpectStatus(
      OpenStitchedMonitor(nullptr, sink, hm::gpu::RgbResizeFilter::kArea, {768, 384}, std::nullopt, {}, false),
      absl::StatusCode::kInvalidArgument,
      "Program bridge needs its handoff sink and matching audio configuration",
      "no element to read");
  // Sound that the sink was not told of.
  hm::program::VaBridgeAudio audio{};
  ExpectStatus(
      OpenStitchedMonitor(handoff, sink, hm::gpu::RgbResizeFilter::kArea, {768, 384}, audio, {}, false),
      absl::StatusCode::kInvalidArgument,
      "Program bridge needs its handoff sink and matching audio configuration",
      "sound without the sink's own part of it");
  gst_object_unref(handoff);
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 2) {
    std::cerr << "usage: " << argv[0] << " ds_hockey_app_config.yaml" << std::endl;
    return 2;
  }
  for (const char* domain : {"GStreamer", "GStreamer-Video", "GLib-GObject", "GLib"})
    g_log_set_handler(domain, G_LOG_LEVEL_CRITICAL, CountRefused, nullptr);
  structural = YAML::LoadFile(argv[1]);
  TestTheStage();
  TestTheChannels();
  TestThePicture();
  TestTheOpener();
  Expect(refused == 0, "no call of GLib's or GStreamer's was refused: " + std::to_string(refused.load()));
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
