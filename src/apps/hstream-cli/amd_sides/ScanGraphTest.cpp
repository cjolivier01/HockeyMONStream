// The player scan's graph for AMD (ScanGraph.h), asked of a context whose pipeline is two bins around
// stand-ins for the detector and the rink filter, a stand-in for the stitcher and a sink: what the adapter
// answers the scan and what it refuses, each identity against the function the AMD launcher's scan calls
// (PlayerFrameDetectorIdentity.h) with the launcher's arguments, the words for two-tile inference, the mask's
// two ratios, and the scan both applications share run through the adapter, with the pairs its gate drops
// counted at the detector's bin. The detector says what it runs through a stand-in's word: what a prepared
// detector says of itself is asked on a device. No model, no picture and no device.
// docs/gpu-backend-one-application-plan.md, unit 31f.
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/program/SavedStitcherTestGame.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"
#include "src/apps/hstream-cli/PlayerFrameDetectorIdentity.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/GatedPairs.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
namespace fs = std::filesystem;
namespace scan = hm::application::amd::scan;
namespace stitching = hm::stitching;
using hm::pipeline::PlayerFrameMigraphxModelIdentity;
using hm::pipeline::PlayerFrameMigraphxRuntimeIdentity;
using hm::pipeline::PlayerFrameScan;
using hm::pipeline::PlayerFrameScanGraph;
using hm::program::PanoramaInferModel;

int failures = 0;
int checks = 0;
// What GLib and GStreamer complained of while the test ran.
std::atomic<int> complaints{0};

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails. With this variable set the
    // test ends at its first failure, and does not wait out what would fail after it.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

bool Is(const absl::Status& status, absl::StatusCode code, const std::string& message) {
  return status.code() == code && status.message() == message;
}

std::string Read(const fs::path& file) {
  std::ifstream input(file, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

constexpr uint64_t kSecond = 1000000000;
// The component the stand-in detector says its objects carry, and the one its section names: the scan is
// told the detector's own.
constexpr int kDetector = 7;
constexpr int kSection = 3;
const char kKey[] = "program-key-of-the-test";
const char kMissing[] = "Player frame scan: analysis graph is missing inference, rink mask or stitching";
// The saved test game: a 448x192 panorama of a 384x192 and a 256x128 camera.
constexpr int kWidth = 448, kHeight = 192;

// A stand-in for the stitcher's element: the one property the adapter asks it.
struct StandInStitcher {
  GstElement element;
  guint max_output_width;
};
struct StandInStitcherClass {
  GstElementClass element_class;
};
G_DEFINE_TYPE(StandInStitcher, stand_in_stitcher, GST_TYPE_ELEMENT)
void stand_in_stitcher_class_init(StandInStitcherClass* klass) {
  G_OBJECT_CLASS(klass)->set_property = [](GObject* object, guint, const GValue* value, GParamSpec*) {
    reinterpret_cast<StandInStitcher*>(object)->max_output_width = g_value_get_uint(value);
  };
  G_OBJECT_CLASS(klass)->get_property = [](GObject* object, guint, GValue* value, GParamSpec*) {
    g_value_set_uint(value, reinterpret_cast<StandInStitcher*>(object)->max_output_width);
  };
  g_object_class_install_property(
      G_OBJECT_CLASS(klass),
      1,
      g_param_spec_uint("max-output-width", "width", "width", 0, G_MAXUINT, 0, G_PARAM_READWRITE));
}
void stand_in_stitcher_init(StandInStitcher*) {}

// A bin named `name` that holds `inside` alone and shows its two pads as its own, as the sides' builders
// house a detector and a mask (ProgramBins.cpp).
GstElement* BinAround(GstElement* inside, const char* name) {
  GstElement* bin = gst_bin_new(name);
  gst_bin_add(GST_BIN(bin), inside);
  for (const char* pad_name : {"sink", "src"}) {
    GstPad* pad = gst_element_get_static_pad(inside, pad_name);
    gst_element_add_pad(bin, gst_ghost_pad_new(pad_name, pad));
    gst_object_unref(pad);
  }
  return bin;
}

// A calibrated game with its rink mask, as a scan requires of its baseline (PlayerFrameScanTest.cpp).
struct Game {
  fs::path game;
  std::string hugin, output;
  cv::Mat mask;
  bool written = false;

  explicit Game(const fs::path& root) : game(root / "game") {
    hm::stitcher::test::WriteSavedGame(game);
    for (const char* camera : {"left.mp4", "right.mp4"})
      std::ofstream(game / camera) << camera;
    mask = cv::Mat(kHeight, kWidth, CV_8UC1, cv::Scalar(0));
    mask(cv::Rect(16, 16, kWidth - 32, kHeight - 32)).setTo(255);
    if (!cv::imwrite((game / "_hockeymon/rink_mask_0.png").string(), mask))
      return;
    {
      auto lock = stitching::HuginProject::RecoverAndLock(game);
      if (!lock.ok())
        return;
      const auto generation = stitching::HuginProject::GenerationId(game, **lock);
      if (!generation.ok())
        return;
      hugin = *generation;
    }
    // The mask belongs to the output the saved maps give, which the game's configuration names.
    const std::string settings =
        "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
        "stitching: {rink_mask_frame_time: auto}\n"
        "hstream_ui: {stitching_calibration: {status: complete}}\n";
    std::ofstream(game / "_hockeymon/config.yaml") << settings;
    const auto generation = stitching::current_stitched_output_generation_id(game.string());
    if (!generation.ok())
      return;
    output = *generation;
    YAML::Node saved = YAML::Load(settings);
    saved["rink"]["stitched_output_generation"] = output;
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(saved) << '\n';
    written = true;
  }
};

// The files a detector is prepared from, in a directory of the test's: an inference file that names a model
// and labels, and both.
struct Files {
  fs::path directory;
  fs::path inference, onnx, labels;
  std::string inference_name;

  explicit Files(const fs::path& in) : directory(in) {
    fs::create_directories(directory);
    inference = directory / "detector.yaml";
    onnx = directory / "model.onnx";
    labels = directory / "labels.txt";
    // Valid protobuf metadata containing ModelProto.ir_version = 8; no tensor payloads.
    std::ofstream(onnx, std::ios::binary).write("\x08\x08", 2);
    std::ofstream(labels) << "person\n";
    WriteInference("property:\n  onnx-file: model.onnx\n  labelfile-path: labels.txt\n  gie-unique-id: 1\n");
    inference_name = inference.string();
  }
  void WriteInference(const std::string& text) const {
    std::ofstream(inference, std::ios::binary) << text;
  }
};

struct Box {
  float left, top, width, height;
  int component = kDetector, class_id = 0;
};

// A context whose pipeline is the scan's graph on stand-ins: the detector's bin, the mask's bin and a sink,
// with a stand-in for the stitcher beside them, fed from the test's own thread at the detector's bin. A
// probe behind the detector's stand-in plays the detector, and one in front of the filter's plays the filter.
struct Stage {
  std::unique_ptr<AppCtx> app = std::make_unique<AppCtx>();
  const Game& game;
  const Files& files;
  GstElement *pipeline, *detector, *mask_element, *stitcher;
  GstPad *entry, *inferred, *filtered;
  // What the stand-ins do with the next frames.
  std::vector<Box> boxes;
  int detected = 0;
  // What the detector's stand-in says it runs.
  PanoramaInferModel model;
  int described = 0;

  Stage(const Game& saved, const Files& prepared) : game(saved), files(prepared) {
    pipeline = gst_pipeline_new("scan-graph-test");
    detector = gst_element_factory_make("identity", "primary_gie");
    mask_element = gst_element_factory_make("identity", "dsfieldmask0");
    stitcher = GST_ELEMENT(g_object_new(stand_in_stitcher_get_type(), "max-output-width", 4096u, nullptr));
    GstElement* sink = gst_element_factory_make("fakesink", nullptr);
    g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
    GstElement* detectors_bin = BinAround(detector, "primary_gie_bin");
    GstElement* masks_bin = BinAround(mask_element, "dsfieldmask_bin");
    gst_bin_add_many(GST_BIN(pipeline), stitcher, detectors_bin, masks_bin, sink, nullptr);
    gst_element_link_many(detectors_bin, masks_bin, sink, nullptr);
    entry = gst_element_get_static_pad(detectors_bin, "sink");
    inferred = gst_element_get_static_pad(detector, "src");
    filtered = gst_element_get_static_pad(mask_element, "sink");
    gst_pad_add_probe(inferred, GST_PAD_PROBE_TYPE_BUFFER, Detect, this, nullptr);
    gst_pad_add_probe(filtered, GST_PAD_PROBE_TYPE_BUFFER, Filter, this, nullptr);

    // The context as the application fills it once the pipeline is built.
    app->pipeline.pipeline = pipeline;
    app->pipeline.common_elements.primary_gie_bin.bin = detectors_bin;
    app->pipeline.common_elements.primary_gie_bin.primary_gie = detector;
    app->pipeline.dsfieldmask_bin.bin = masks_bin;
    app->pipeline.dsfieldmask_bin.elem_dsfieldmask = mask_element;
    app->pipeline.hmstitcher_bin.elem_hmstitcher = stitcher;
    NvDsGieConfig& section = app->config.primary_gie_config;
    section.enable = TRUE;
    section.config_file_path = const_cast<gchar*>(files.inference_name.c_str());
    section.interval = 0;
    section.is_interval_set = TRUE;
    section.unique_id = kSection;
    section.is_unique_id_set = TRUE;
    app->config.hmsticher_config.post_stitch_rotate_degrees = 0;
    app->config.dsfieldmask_config.plugin_properties = {
        {"raise-bbox-center-by-height-ratio", "0.25"},
        {"lower-bbox-bottom-by-height-ratio", "0.125"},
        {"require-existing-mask", "1"}};
    model = PanoramaInferModel{files.onnx, kDetector, kKey};
  }
  ~Stage() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    for (GstPad* pad : {entry, inferred, filtered})
      gst_object_unref(pad);
    gst_object_unref(pipeline);
  }
  Stage(const Stage&) = delete;
  Stage& operator=(const Stage&) = delete;

  // The adapter of this context, with the stand-in's word for what the detector runs.
  std::shared_ptr<PlayerFrameScanGraph> Graph() {
    return scan::GraphOf(app.get(), [this](GstElement* element) -> absl::StatusOr<PanoramaInferModel> {
      ++described;
      if (element != detector)
        return absl::InternalError("the adapter asked another element than the detector its bin houses");
      return model;
    });
  }

  bool Play() {
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
      return false;
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    return gst_pad_send_event(entry, gst_event_new_stream_start("scan-graph-test")) &&
        gst_pad_send_event(entry, gst_event_new_segment(&segment));
  }

  static NvDsFrameMeta* FrameOf(GstPadProbeInfo* info) {
    auto* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
    return static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  }
  static GstPadProbeReturn Detect(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Stage*>(data);
    auto* frame = FrameOf(info);
    ++self.detected;
    frame->bInferDone = TRUE;
    for (const auto& box : self.boxes) {
      auto* object = nvds_acquire_obj_meta_from_pool(frame->base_meta.batch_meta);
      object->unique_component_id = box.component;
      object->class_id = box.class_id;
      object->confidence = 0.9f;
      object->rect_params.left = box.left;
      object->rect_params.top = box.top;
      object->rect_params.width = box.width;
      object->rect_params.height = box.height;
      object->detector_bbox_info.org_bbox_coords = {box.left, box.top, box.width, box.height};
      nvds_add_obj_meta_to_frame(frame, object, nullptr);
    }
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn Filter(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Stage*>(data);
    hm::UserApplicationPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
        FrameOf(info),
        cv::Point2f(kWidth / 2, kHeight / 2),
        cv::Rect2i(0, 0, kWidth, kHeight),
        self.game.mask,
        self.game.output + ":owner");
    return GST_PAD_PROBE_OK;
  }

  // One stitched frame of the pair at `position` in both cameras, at `pts` on the graph's clock, given to
  // the detector's bin. What the bin answers.
  GstFlowReturn Push(uint64_t pts, uint64_t position) {
    auto* buffer = gst_buffer_new();
    auto* batch = nvds_create_batch_meta(1);
    auto* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->buf_pts = pts;
    frame->source_frame_width = frame->pipeline_width = kWidth;
    frame->source_frame_height = frame->pipeline_height = kHeight;
    nvds_add_frame_meta_to_batch(batch, frame);
    gchar* left_uri = g_filename_to_uri((game.game / "left.mp4").c_str(), nullptr, nullptr);
    gchar* right_uri = g_filename_to_uri((game.game / "right.mp4").c_str(), nullptr, nullptr);
    const hm::StitchingFramePair cameras{
        {0, position / 1000, g_quark_from_string(left_uri), position},
        {1, position / 1000, g_quark_from_string(right_uri), position + 1},
        pts,
        384,
        192,
        256,
        128};
    g_free(left_uri);
    g_free(right_uri);
    hm::add_stitching_frame_pair_meta(frame, cameras);
    stitching::add_stitched_output_generation_meta(frame, game.output, "owner", {}, game.hugin);
    auto* meta =
        gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
    meta->meta_type = NVDS_BATCH_GST_META;
    return gst_pad_chain(entry, buffer);
  }

  // The scan's failure, as the bus carries it, or empty.
  std::string Failure() {
    std::string text;
    auto* bus = gst_element_get_bus(pipeline);
    if (auto* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
      GError* error = nullptr;
      gst_message_parse_error(message, &error, nullptr);
      text = error ? error->message : "an error without words";
      g_clear_error(&error);
      gst_message_unref(message);
    }
    gst_object_unref(bus);
    return text;
  }
};

stitching::PlayerFrameSelectionSettings Settings() {
  stitching::PlayerFrameSelectionSettings settings;
  settings.frame_count = 2;
  settings.duration_ns = 2 * kSecond;
  settings.interval_ns = kSecond / 2;
  return settings;
}

// People in the cameras' overlap, which the saved game has in the right part of its canvas.
const std::vector<Box> kPeople{{230, 60, 12, 30}, {300, 80, 12, 30}, {340, 100, 12, 30}};
// Fifty frames a second.
constexpr uint64_t kFrame = kSecond / 50;

void TestTheSettingsWords() {
  using hm::detection::TileInferenceSettings;
  Expect(scan::DetectorSettings(std::nullopt) == "tiling=off", "no two-tile inference: tiling=off");
  struct Row {
    TileInferenceSettings tiling;
    const char* words;
  };
  for (const Row& row : {
           Row{{0.25, 0.5f}, "tiling=overlap:0.25,merge-iou:0.5"},
           // Seventeen digits: a number that is no binary fraction says so, the single-precision one too.
           Row{{0.2, 0.45f}, "tiling=overlap:0.20000000000000001,merge-iou:0.44999998807907104"},
           Row{{0, 1.0f}, "tiling=overlap:0,merge-iou:1"},
       }) {
    const std::string words = scan::DetectorSettings(row.tiling);
    Expect(words == row.words, std::string("two-tile inference in the launcher's words: ") + words);
  }
}

// The mask's two ratios, by the one function the builder of the mask's bin reads them with and the scan's
// graph says them by (ProgramBins.h).
void TestTheMasksRatios() {
  const auto ratios = [](const hm::gst::PluginProperties& properties) {
    NvDsDsFieldMaskConfig config{};
    config.plugin_properties = properties;
    return hm::application::amd::MaskRatiosOf(config);
  };
  const char kRaise[] = "raise-bbox-center-by-height-ratio";
  const char kLower[] = "lower-bbox-bottom-by-height-ratio";
  const std::string property = "pipeline.ds-fieldmask.properties.";
  {
    const auto read = ratios({{kRaise, "0.25"}, {"require-existing-mask", "1"}, {kLower, "1e-1"}});
    Expect(
        read.ok() && read->raise_bbox_center_by_height_ratio == 0.25f &&
            read->lower_bbox_bottom_by_height_ratio == 0.1f,
        "the two ratios, whatever stands between them: " + read.status().ToString());
  }
  {
    // The last one named is the one, as for the builder of the mask's bin.
    const auto read = ratios({{kLower, "0.5"}, {kRaise, "0.75"}, {kLower, "-0.125"}, {kRaise, "2"}});
    Expect(
        read.ok() && read->raise_bbox_center_by_height_ratio == 2.0f &&
            read->lower_bbox_bottom_by_height_ratio == -0.125f,
        "a ratio named twice is the last one named: " + read.status().ToString());
  }
  {
    // A number too small for the single precision is the nearest one it holds.
    const auto read = ratios({{kRaise, "1e-60"}, {kLower, "0"}});
    Expect(
        read.ok() && read->raise_bbox_center_by_height_ratio == 0.0f && read->lower_bbox_bottom_by_height_ratio == 0.0f,
        "a number too small to hold: " + read.status().ToString());
  }
  struct Row {
    const char* what;
    hm::gst::PluginProperties properties;
    std::string refusal;
  };
  for (const Row& row : {
           Row{"no ratio", {{"require-existing-mask", "1"}}, property + kRaise + " is not set"},
           Row{"no ratio that raises", {{kLower, "0.5"}}, property + kRaise + " is not set"},
           Row{"no ratio that lowers", {{kRaise, "0.5"}}, property + kLower + " is not set"},
           Row{"a ratio that is no number",
               {{kRaise, "half"}, {kLower, "0.5"}},
               property + kRaise + " is not a finite number: half"},
           Row{"a ratio with something behind its number",
               {{kRaise, "0.5"}, {kLower, "0.5x"}},
               property + kLower + " is not a finite number: 0.5x"},
           Row{"a ratio of no text", {{kRaise, ""}, {kLower, "0.5"}}, property + kRaise + " is not a finite number: "},
           Row{"a ratio that is not finite",
               {{kRaise, "0.5"}, {kLower, "inf"}},
               property + kLower + " is not a finite number: inf"},
           Row{"a ratio too large to hold",
               {{kRaise, "1e60"}, {kLower, "0.5"}},
               property + kRaise + " is not a finite number: 1e60"},
           // The first that does not read is the one refused, though a later one of its name reads.
           Row{"a ratio that does not read before one that does",
               {{kRaise, "x"}, {kRaise, "0.5"}, {kLower, "0.5"}},
               property + kRaise + " is not a finite number: x"},
       }) {
    const auto read = ratios(row.properties);
    Expect(
        Is(read.status(), absl::StatusCode::kInvalidArgument, row.refusal),
        std::string(row.what) + ": " + read.status().ToString());
  }
  // Any other property is the builder's to refuse by its name, where it stands among the others: a bin
  // that was built has none, so the scan's graph of a built pipeline never says this.
  for (const hm::gst::PluginProperties& properties : std::vector<hm::gst::PluginProperties>{
           {{kRaise, "0.25"}, {kLower, "0.5"}, {"draw", "1"}},
           {{"draw", "1"}, {kRaise, "x"}, {kLower, "0.5"}},
           {{"draw", "1"}}}) {
    const auto read = ratios(properties);
    Expect(
        Is(read.status(),
           absl::StatusCode::kUnimplemented,
           "The AMD application does not yet support the field mask's property draw "
           "(create_dsfieldmask_bin)"),
        "another property of the mask's section is refused by its name: " + read.status().ToString());
  }
}

// The adapter's answers against the functions the launcher's scan calls, with the launcher's arguments.
void TestTheAnswers(const Game& game, const fs::path& root) {
  const Files files(root / "answers");
  Expect(scan::GraphOf(nullptr) == nullptr, "no context has no graph");
  {
    Stage stage(game, files);
    const auto graph = stage.Graph();
    Expect(graph != nullptr && stage.described == 1, "the detector is asked what it runs once, as the graph is made");
    if (!graph)
      return;
    Expect(graph->RotationDegrees() == 0, "the rotation is the stitcher's section's");
    Expect(graph->DetectorComponentId() == kDetector, "the component is the detector's own word, not its section's");
    const auto model = graph->DetectorModelIdentity();
    const auto theirs = PlayerFrameMigraphxModelIdentity(
        files.inference, Read(files.inference), kDetector, files.onnx, files.labels, "tiling=off");
    Expect(
        model.ok() && theirs.ok() && *model == *theirs,
        "the model identity is the launcher's of the same files: " + model.status().ToString());
    const auto runtime = graph->DetectorRuntimeIdentity();
    const auto theirs_runtime = PlayerFrameMigraphxRuntimeIdentity(kKey);
    Expect(
        runtime.ok() && theirs_runtime.ok() && *runtime == *theirs_runtime,
        "the runtime identity is the launcher's of the program's key: " + runtime.status().ToString());
    Expect(stage.described == 1, "and the detector is not asked again");

    // The identity is of the text the adapter read when it was made: a file that holds another is refused,
    // and a file that holds it again is identified again.
    const std::string text = Read(files.inference);
    files.WriteInference(text + "# edited\n");
    const auto edited = graph->DetectorModelIdentity();
    Expect(
        Is(edited.status(),
           absl::StatusCode::kFailedPrecondition,
           "Player detector identity: detector configuration changed after the launch read it"),
        "an inference file that was edited since: " + edited.status().ToString());
    files.WriteInference(text);
    const auto restored = graph->DetectorModelIdentity();
    Expect(restored.ok() && model.ok() && *restored == *model, "the file as it was is identified as it was");
    // The other answers are copies: nothing of the graph or of the files is read for them.
    fs::remove(files.onnx);
    Expect(
        graph->DetectorRuntimeIdentity().ok() && graph->DetectorComponentId() == kDetector &&
            graph->RotationDegrees() == 0,
        "what the scan asks from its streaming thread reads no file");
    Expect(!graph->DetectorModelIdentity().ok(), "a model that is gone has no identity");
    std::ofstream(files.onnx, std::ios::binary).write("\x08\x08", 2);
  }
  {
    // Two-tile inference, a rotation, and an inference file that names no labels.
    Stage stage(game, files);
    stage.app->config.primary_gie_config.tiled_inference = TRUE;
    stage.app->config.primary_gie_config.tile_overlap = 0.2;
    stage.app->config.primary_gie_config.tile_merge_iou = 0.45f;
    stage.app->config.hmsticher_config.post_stitch_rotate_degrees = 1.5f;
    files.WriteInference("property:\n  onnx-file: model.onnx\n");
    const auto graph = stage.Graph();
    const auto model = graph->DetectorModelIdentity();
    const auto theirs = PlayerFrameMigraphxModelIdentity(
        files.inference,
        Read(files.inference),
        kDetector,
        files.onnx,
        {},
        "tiling=overlap:0.20000000000000001,merge-iou:0.44999998807907104");
    Expect(
        model.ok() && theirs.ok() && *model == *theirs,
        "the model identity with two-tile inference and no labels: " + model.status().ToString());
    Expect(graph->RotationDegrees() == 1.5, "a rotation the stitcher's section names");
    files.WriteInference("property:\n  onnx-file: model.onnx\n  labelfile-path: labels.txt\n  gie-unique-id: 1\n");
  }
  {
    // A turned output (unit 31h): the scan says the angle the stitcher is given, the section's float written
    // at six significant digits and read back as the number it names, which is the number the launch's
    // settings resolve and the AMD launcher's scan reports; the float alone would print another text.
    struct Angle {
      float section;
      double said;
      const char* reported;
    };
    for (const Angle& angle :
         {Angle{17.3f, 17.3, "17.300000"},
          Angle{-17.3f, -17.3, "-17.300000"},
          Angle{0.1f, 0.1, "0.100000"},
          Angle{2.5f, 2.5, "2.500000"},
          Angle{-0.75f, -0.75, "-0.750000"},
          Angle{12.3457f, 12.3457, "12.345700"},
          Angle{179.999f, 179.999, "179.999000"},
          Angle{1e-5f, 1e-5, "0.000010"}}) {
      Stage stage(game, files);
      stage.app->config.hmsticher_config.post_stitch_rotate_degrees = angle.section;
      const auto graph = stage.Graph();
      Expect(
          graph && graph->RotationDegrees() == angle.said && std::to_string(graph->RotationDegrees()) == angle.reported,
          std::string("the stitcher's angle ") + angle.reported + " is said as the number its text names: " +
              (graph ? std::to_string(graph->RotationDegrees()) : std::string("no graph")));
      Expect(
          graph && graph->RotationDegrees() == hm::gst::HmStitcherRotationGiven(angle.said),
          std::string("which is the angle the stitcher is given for a rotation of ") + angle.reported);
    }
    Expect(
        std::to_string(static_cast<double>(17.3f)) == "17.299999",
        "the float alone prints another text for 17.3, which the scan no longer says");
  }
  {
    // A nought written -0.0: the stitcher's section keeps the sign its parser read, the launcher's resolver
    // reads the number 0.0 (program/CalibrationGraphSettings.cpp), and the scan's report prints what it is
    // told. The adapter says a nought as the launcher's scan says it.
    Stage stage(game, files);
    stage.app->config.hmsticher_config.post_stitch_rotate_degrees = -0.0f;
    Expect(std::signbit(stage.app->config.hmsticher_config.post_stitch_rotate_degrees), "the section keeps the sign");
    const auto graph = stage.Graph();
    Expect(
        graph && graph->RotationDegrees() == 0 && !std::signbit(graph->RotationDegrees()) &&
            std::to_string(graph->RotationDegrees()) == "0.000000",
        "a nought written -0.0 is said as 0.0, the text the launcher's scan reports");
  }

  // What cannot be read of the detector is answered where the scan asks for its identity.
  struct Row {
    const char* what;
    std::function<void(Stage&)> change;
    absl::StatusCode code;
    std::string words;
  };
  const std::string every_picture = "Player frame scan: requires the panorama's detector with interval zero";
  const std::vector<Row> rows = {
      {"a detector compiled without the model cache",
       [](Stage& stage) { stage.model.program_key.clear(); },
       absl::StatusCode::kFailedPrecondition,
       scan::kScanNeedsTheModelCache},
      {"a detector's section that is off",
       [](Stage& stage) { stage.app->config.primary_gie_config.enable = FALSE; },
       absl::StatusCode::kFailedPrecondition,
       every_picture},
      {"a detector that passes frames by",
       [](Stage& stage) { stage.app->config.primary_gie_config.interval = 2; },
       absl::StatusCode::kFailedPrecondition,
       every_picture},
      {"a detector whose interval is its inference file's",
       [](Stage& stage) { stage.app->config.primary_gie_config.is_interval_set = FALSE; },
       absl::StatusCode::kFailedPrecondition,
       every_picture},
      {"a section the builder's reading refuses",
       [](Stage& stage) { stage.app->config.primary_gie_config.input_tensor_meta = TRUE; },
       absl::StatusCode::kUnimplemented,
       "The AMD application does not yet support a detector that is handed its input as a tensor "
       "(input-tensor-meta) (create_primary_gie_bin)"},
      {"a bin that houses no detector",
       [](Stage& stage) { stage.app->pipeline.common_elements.primary_gie_bin.primary_gie = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a detector that does not say what it runs",
       [](Stage& stage) { stage.detector = nullptr; },
       absl::StatusCode::kInternal,
       "the adapter asked another element than the detector its bin houses"},
      {"an inference file whose labels cannot be named",
       [](Stage& stage) { stage.files.WriteInference("property:\n  onnx-file: model.onnx\n  labelfile-path: ''\n"); },
       absl::StatusCode::kInvalidArgument,
       "AMD player frame scan: Detector asset path is empty"},
  };
  for (const Row& row : rows) {
    Stage stage(game, files);
    GstElement* const housed = stage.detector;
    row.change(stage);
    const auto graph = stage.Graph();
    const auto model = graph->DetectorModelIdentity();
    Expect(Is(model.status(), row.code, row.words), std::string(row.what) + ": " + model.status().ToString());
    const auto runtime = graph->DetectorRuntimeIdentity();
    Expect(
        Is(runtime.status(), row.code, row.words),
        std::string(row.what) + ", asked for what was compiled: " + runtime.status().ToString());
    Expect(graph->DetectorComponentId() == 0, std::string(row.what) + ": no component");
    stage.detector = housed;
    files.WriteInference("property:\n  onnx-file: model.onnx\n  labelfile-path: labels.txt\n  gie-unique-id: 1\n");
  }
}

// What the adapter says of the graph, and that saying it begins the count at the detector's bin.
void TestTheElements(const Game& game, const fs::path& root) {
  const Files files(root / "elements");
  {
    Stage stage(game, files);
    GstElement* const detectors_bin = stage.app->pipeline.common_elements.primary_gie_bin.bin;
    const auto graph = stage.Graph();
    Expect(!scan::GatedPairs::Of(detectors_bin).has_value(), "making the adapter begins no count");
    const auto elements = graph->Describe();
    Expect(elements.ok(), "the graph is described: " + elements.status().ToString());
    if (!elements.ok())
      return;
    Expect(elements->pipeline == stage.pipeline, "the pipeline is the context's");
    Expect(
        elements->detector == stage.detector && elements->detector != detectors_bin,
        "the detector is the element its bin houses, not the bin");
    Expect(elements->fieldmask == stage.app->pipeline.dsfieldmask_bin.bin, "the mask is its bin");
    Expect(elements->max_output_width == 4096, "the canvas limit is the stitcher's");
    Expect(
        elements->raise_bbox_center_by_height_ratio == 0.25f && elements->lower_bbox_bottom_by_height_ratio == 0.125f &&
            elements->require_existing_mask,
        "the mask's two ratios are its section's, and the mask is required");
    const auto count = scan::GatedPairs::Of(detectors_bin);
    Expect(count.has_value() && count->Taken() == 0, "describing the graph begins the count at the detector's bin");
    Expect(graph->Describe().ok() && scan::GatedPairs::Of(detectors_bin).has_value(), "described twice");
  }
  struct Row {
    const char* what;
    std::function<void(Stage&)> change;
    absl::StatusCode code;
    std::string words;
  };
  const std::vector<Row> rows = {
      {"a context without a pipeline",
       [](Stage& stage) { stage.app->pipeline.pipeline = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a context without the detector's bin",
       [](Stage& stage) { stage.app->pipeline.common_elements.primary_gie_bin.bin = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a context whose bin houses no detector",
       [](Stage& stage) { stage.app->pipeline.common_elements.primary_gie_bin.primary_gie = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a context without the mask's bin",
       [](Stage& stage) { stage.app->pipeline.dsfieldmask_bin.bin = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a context without the stitcher",
       [](Stage& stage) { stage.app->pipeline.hmstitcher_bin.elem_hmstitcher = nullptr; },
       absl::StatusCode::kFailedPrecondition,
       kMissing},
      {"a mask's section without a ratio",
       [](Stage& stage) {
         stage.app->config.dsfieldmask_config.plugin_properties.erase(
             stage.app->config.dsfieldmask_config.plugin_properties.begin());
       },
       absl::StatusCode::kInvalidArgument,
       "pipeline.ds-fieldmask.properties.raise-bbox-center-by-height-ratio is not set"},
      // The detector as an element that is no bin: nothing to count at, in the count's own words.
      {"a detector's bin whose pads are not ghost pads",
       [](Stage& stage) { stage.app->pipeline.common_elements.primary_gie_bin.bin = stage.detector; },
       absl::StatusCode::kFailedPrecondition,
       "The pairs of primary_gie cannot be counted: its pad sink is no ghost pad"},
  };
  for (const Row& row : rows) {
    Stage stage(game, files);
    GstElement* const detectors_bin = stage.app->pipeline.common_elements.primary_gie_bin.bin;
    row.change(stage);
    const auto elements = stage.Graph()->Describe();
    Expect(Is(elements.status(), row.code, row.words), std::string(row.what) + ": " + elements.status().ToString());
    Expect(!scan::GatedPairs::Of(detectors_bin).has_value(), std::string(row.what) + ": no count is begun");
  }
}

// The scan both applications share, run through the adapter: its gate stands at the detector's own pad,
// behind the bin's, and every pair it drops is counted as it is dropped.
void TestTheScan(const Game& game, const fs::path& root) {
  const Files files(root / "scan");
  const auto report_path = root / "report.yaml";
  const uint64_t anchor = 7 * kSecond;
  {
    Stage stage(game, files);
    stage.boxes = kPeople;
    // A box of another component, the section's among them, is nobody's.
    stage.boxes.push_back({250, 60, 12, 30, kSection, 0});
    GstElement* const detectors_bin = stage.app->pipeline.common_elements.primary_gie_bin.bin;
    auto created = PlayerFrameScan::Create(stage.Graph(), game.game, Settings(), anchor);
    Expect(created.ok(), "a scan is made over the adapter: " + created.status().ToString());
    if (!created.ok())
      return;
    auto scan_of = std::move(*created);
    const absl::Status attached = scan_of->Attach();
    Expect(attached.ok(), "the scan attaches to the graph the adapter describes: " + attached.ToString());
    const auto count = scan::GatedPairs::Of(detectors_bin);
    Expect(count.has_value(), "and the pairs of the detector's bin are counted from there");
    if (!attached.ok() || !count || !stage.Play())
      return;
    // Two seconds at half a second, fifty frames a second: the anchor, three samples and the boundary
    // frame are inferred, and nothing else of 150 frames.
    bool taken = true;
    for (uint64_t index = 0; index < 95; ++index)
      taken = stage.Push(100 * kSecond + index * kFrame, anchor + index * kFrame) == GST_FLOW_OK && taken;
    Expect(taken && stage.detected == 4, "the gate lets its samples by: " + std::to_string(stage.detected));
    Expect(
        count->Taken() == 95 && count->HandedOn() == 4 && count->NotHandedOn() == 91 && count->Inside() == 0,
        "every pair the gate dropped is known not to come as it is dropped: " + std::to_string(count->NotHandedOn()) +
            " of " + std::to_string(count->Taken()));
    for (uint64_t index = 95; index < 150; ++index)
      taken = stage.Push(100 * kSecond + index * kFrame, anchor + index * kFrame) == GST_FLOW_OK && taken;
    Expect(
        taken && stage.detected == 5 && scan_of->progress().boundary_observed,
        "the boundary frame is inferred once: " + std::to_string(stage.detected));
    // The pairs behind the boundary frame are dropped too, to the last one: nothing comes behind them.
    Expect(
        count->Taken() == 150 && count->HandedOn() == 5 && count->NotHandedOn() == 145 && count->Inside() == 0,
        "the count closes with a tail of dropped pairs: " + std::to_string(count->HandedOn()) + " handed on, " +
            std::to_string(count->NotHandedOn()) + " not");
    Expect(stage.Failure().empty(), "a clean scan posts no failure");
    gst_element_set_state(stage.pipeline, GST_STATE_NULL);
    const absl::Status finished = scan_of->Finish(report_path);
    Expect(finished.ok(), "the scan publishes its report: " + finished.ToString());
    const auto report = stitching::LoadPlayerFrameSelectionReport(report_path);
    Expect(report.ok() && report->plan.has_value(), "the report reads: " + report.status().ToString());
    if (report.ok() && report->plan) {
      Expect(report->observation_count == 4 && report->plan->selected.size() == 2, "four observations, two selected");
      for (const auto& selected : report->plan->selected)
        Expect(selected.eligible_people == kPeople.size(), "people of the detector's component, and of no other");
      const auto& context = report->plan->context;
      const auto model = PlayerFrameMigraphxModelIdentity(
          files.inference, Read(files.inference), kDetector, files.onnx, files.labels, "tiling=off");
      const auto runtime = PlayerFrameMigraphxRuntimeIdentity(kKey);
      Expect(
          model.ok() && runtime.ok() && context.at("detector_model_identity") == *model &&
              context.at("detector_runtime_identity") == *runtime,
          "the report binds the detector by the launcher's two identities");
      Expect(
          context.at("fieldmask_settings") == "raise=0.25;lower=0.125;strict=1" &&
              context.at("output_rotation_degrees") == "0.000000",
          "the report's mask settings and rotation are the context's: " + context.at("fieldmask_settings"));
    }
    scan_of.reset();
  }
  fs::remove(report_path);
  {
    // The inference file is read a third time when the scan ends: one that changed while the scan ran
    // leaves no report.
    Stage stage(game, files);
    stage.boxes = kPeople;
    auto created = PlayerFrameScan::Create(stage.Graph(), game.game, Settings(), anchor);
    Expect(created.ok(), "a second scan is made: " + created.status().ToString());
    if (!created.ok())
      return;
    Expect((*created)->Attach().ok() && stage.Play(), "and attached");
    for (uint64_t index = 0; index < 150; ++index)
      stage.Push(100 * kSecond + index * kFrame, anchor + index * kFrame);
    gst_element_set_state(stage.pipeline, GST_STATE_NULL);
    const std::string text = Read(files.inference);
    files.WriteInference(text + "# edited while the scan ran\n");
    const absl::Status finished = (*created)->Finish(report_path);
    Expect(
        Is(finished,
           absl::StatusCode::kFailedPrecondition,
           "Player detector identity: detector configuration changed after the launch read it") &&
            !fs::exists(report_path),
        "an inference file that changed while the scan ran leaves no report: " + finished.ToString());
    files.WriteInference(text);
  }
  {
    // A detector without a key ends the scan before it attaches to anything, in the launcher's sentence.
    Stage stage(game, files);
    stage.model.program_key.clear();
    GstElement* const detectors_bin = stage.app->pipeline.common_elements.primary_gie_bin.bin;
    const auto created = PlayerFrameScan::Create(stage.Graph(), game.game, Settings(), anchor);
    Expect(
        Is(created.status(), absl::StatusCode::kFailedPrecondition, scan::kScanNeedsTheModelCache),
        "a detector compiled without the model cache makes no scan: " + created.status().ToString());
    Expect(!scan::GatedPairs::Of(detectors_bin).has_value(), "and no count is begun");
  }
  {
    // A graph that lacks a stage makes a scan that does not attach.
    Stage stage(game, files);
    stage.app->pipeline.dsfieldmask_bin.bin = nullptr;
    auto created = PlayerFrameScan::Create(stage.Graph(), game.game, Settings(), anchor);
    Expect(created.ok(), "a scan is made over a graph without its mask: " + created.status().ToString());
    if (created.ok()) {
      const absl::Status attached = (*created)->Attach();
      Expect(
          Is(attached, absl::StatusCode::kFailedPrecondition, kMissing), "and does not attach: " + attached.ToString());
    }
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cerr << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  const char* tmp = std::getenv("TEST_TMPDIR");
  const fs::path root = fs::path(tmp && *tmp ? tmp : "/tmp") / ("amd-scan-graph-" + std::to_string(getpid()));
  fs::remove_all(root);
  fs::create_directories(root);
  TestTheSettingsWords();
  TestTheMasksRatios();
  {
    const Game game(root);
    Expect(game.written, "the test's game is written");
    if (game.written) {
      TestTheAnswers(game, root);
      TestTheElements(game, root);
      TestTheScan(game, root);
    }
  }
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  fs::remove_all(root);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
