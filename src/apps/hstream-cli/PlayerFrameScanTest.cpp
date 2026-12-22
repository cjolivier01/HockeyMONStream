// The player frame scan both applications run, on a graph of two pass-through elements that stand
// for the detector and the rink filter. Frames carry what the stitcher, the detector and the filter
// leave on them; no GPU, no model and no video is involved, so the same cases hold the scan on
// either backend's batch metadata.
#include "PlayerFrameScan.h"

#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

#include <opencv2/imgcodecs.hpp>

#include "hstream/src/gst-plugins/gst-fieldmask/fieldmask_payload.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/program/SavedStitcherTestGame.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

namespace {
namespace fs = std::filesystem;
using hm::pipeline::PlayerFrameScan;
using hm::pipeline::PlayerFrameScanGraph;
using hm::pipeline::PlayerFrameScanSession;
namespace stitching = hm::stitching;

constexpr uint64_t kSecond = 1000000000;
constexpr int kDetector = 7;
// The saved test game: a 448x192 panorama of a 384x192 and a 256x128 camera.
constexpr int kWidth = 448, kHeight = 192;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
template <class T>
T Take(absl::StatusOr<T> result, const char* what) {
  Check(result.ok(), std::string(what) + ": " + result.status().ToString());
  return std::move(*result);
}

std::mutex printed_mutex;
std::string printed;

// A calibrated game with its rink mask, as a scan requires of its baseline.
struct Game {
  fs::path game;
  std::string hugin, output;
  cv::Mat mask;

  explicit Game(const fs::path& root) : game(root / "game") {
    hm::stitcher::test::WriteSavedGame(game);
    for (const char* camera : {"left.mp4", "right.mp4"})
      std::ofstream(game / camera) << camera;
    mask = cv::Mat(kHeight, kWidth, CV_8UC1, cv::Scalar(0));
    mask(cv::Rect(16, 16, kWidth - 32, kHeight - 32)).setTo(255);
    Check(cv::imwrite((game / "_hockeymon/rink_mask_0.png").string(), mask), "Cannot write the rink mask");
    {
      auto lock = Take(stitching::HuginProject::RecoverAndLock(game), "artifact lock");
      hugin = Take(stitching::HuginProject::GenerationId(game, *lock), "Hugin generation");
    }
    // The mask belongs to the output the saved maps give, which the game's configuration names.
    const std::string settings =
        "game: {videos: {left: [left.mp4], right: [right.mp4]}, stitching: {frame_offsets: {left: 0, right: 0}}}\n"
        "stitching: {rink_mask_frame_time: auto}\n"
        "hstream_ui: {stitching_calibration: {status: complete}}\n";
    std::ofstream(game / "_hockeymon/config.yaml") << settings;
    output = Take(stitching::current_stitched_output_generation_id(game.string()), "output generation");
    YAML::Node saved = YAML::Load(settings);
    saved["rink"]["stitched_output_generation"] = output;
    std::ofstream(game / "_hockeymon/config.yaml") << YAML::Dump(saved) << '\n';
  }
};

// What the test answers for the application: a detector identified by two strings a case can change.
struct TestGraph final : PlayerFrameScanGraph {
  Elements elements{};
  std::string model = "model", runtime = "runtime";
  int describes = 0;
  double RotationDegrees() const override {
    return 0;
  }
  absl::StatusOr<std::string> DetectorModelIdentity() const override {
    return model;
  }
  absl::StatusOr<std::string> DetectorRuntimeIdentity() override {
    return runtime;
  }
  int DetectorComponentId() const override {
    return kDetector;
  }
  absl::StatusOr<Elements> Describe() override {
    ++describes;
    return elements;
  }
};

struct Box {
  float left, top, width, height;
  int component = kDetector, class_id = 0;
};

// detector ! fieldmask ! sink, fed from the test's own thread. A probe after the detector's gate
// plays the detector, and one before the filter's observer plays the filter.
struct Graph {
  GstElement *pipeline, *detector, *fieldmask;
  GstPad *entry, *inferred, *filtered;
  const Game& game;
  // What the stand-ins do with the next frames.
  bool infer = true;
  std::vector<Box> boxes;
  std::string authority = "owner";
  cv::Mat mask;
  int detected = 0;

  explicit Graph(const Game& game) : game(game), mask(game.mask) {
    pipeline = gst_pipeline_new("scan-test");
    detector = gst_element_factory_make("identity", "detector");
    fieldmask = gst_element_factory_make("identity", "fieldmask");
    auto* sink = gst_element_factory_make("fakesink", nullptr);
    Check(pipeline && detector && fieldmask && sink, "Missing a core element");
    g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add_many(GST_BIN(pipeline), detector, fieldmask, sink, nullptr);
    Check(gst_element_link_many(detector, fieldmask, sink, nullptr), "Cannot link the test graph");
    entry = gst_element_get_static_pad(detector, "sink");
    inferred = gst_element_get_static_pad(detector, "src");
    filtered = gst_element_get_static_pad(fieldmask, "sink");
    gst_pad_add_probe(inferred, GST_PAD_PROBE_TYPE_BUFFER, Detect, this, nullptr);
    gst_pad_add_probe(filtered, GST_PAD_PROBE_TYPE_BUFFER, Filter, this, nullptr);
    Check(
        gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Cannot start the test graph");
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    Check(
        gst_pad_send_event(entry, gst_event_new_stream_start("scan-test")) &&
            gst_pad_send_event(entry, gst_event_new_segment(&segment)),
        "Cannot open the test stream");
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    for (auto* pad : {entry, inferred, filtered})
      gst_object_unref(pad);
    gst_object_unref(pipeline);
  }
  Graph(const Graph&) = delete;

  static NvDsFrameMeta* FrameOf(GstPadProbeInfo* info) {
    auto* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info));
    return static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
  }
  static GstPadProbeReturn Detect(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Graph*>(data);
    auto* frame = FrameOf(info);
    ++self.detected;
    frame->bInferDone = self.infer;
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
    auto& self = *static_cast<Graph*>(data);
    hm::UserApplicationPayload::create_and_add<hm::fieldmask::FieldMaskPayload>(
        FrameOf(info),
        cv::Point2f(kWidth / 2, kHeight / 2),
        cv::Rect2i(0, 0, kWidth, kHeight),
        self.mask,
        self.game.output + ":" + self.authority);
    return GST_PAD_PROBE_OK;
  }

  // One stitched frame of the pair at `position` in both cameras, at `pts` on the graph's clock.
  void Push(uint64_t pts, uint64_t position) {
    auto* buffer = gst_buffer_new();
    auto* batch = nvds_create_batch_meta(1);
    auto* frame = nvds_acquire_frame_meta_from_pool(batch);
    frame->buf_pts = pts;
    frame->source_frame_width = frame->pipeline_width = kWidth;
    frame->source_frame_height = frame->pipeline_height = kHeight;
    nvds_add_frame_meta_to_batch(batch, frame);
    gchar* left = g_filename_to_uri((game.game / "left.mp4").c_str(), nullptr, nullptr);
    gchar* right = g_filename_to_uri((game.game / "right.mp4").c_str(), nullptr, nullptr);
    const hm::StitchingFramePair pair{
        {0, position / 1000, g_quark_from_string(left), position},
        {1, position / 1000, g_quark_from_string(right), position + 1},
        pts,
        384,
        192,
        256,
        128};
    g_free(left);
    g_free(right);
    Check(hm::add_stitching_frame_pair_meta(frame, pair), "Cannot attach the pair");
    Check(
        stitching::add_stitched_output_generation_meta(frame, game.output, authority, {}, game.hugin),
        "Cannot attach the output generation");
    auto* meta =
        gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
    Check(meta != nullptr, "Cannot attach batch metadata");
    meta->meta_type = NVDS_BATCH_GST_META;
    Check(gst_pad_chain(entry, buffer) == GST_FLOW_OK, "The test graph refused a frame");
  }

  // The scan's failure, as the bus carries it, or empty.
  std::string Failure() {
    std::string text;
    auto* bus = gst_element_get_bus(pipeline);
    if (auto* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR)) {
      GError* error = nullptr;
      gchar* detail = nullptr;
      gst_message_parse_error(message, &error, &detail);
      text = std::string(error ? error->message : "") + " (" + (detail ? detail : "") + ")";
      g_clear_error(&error);
      g_free(detail);
      gst_message_unref(message);
    }
    gst_object_unref(bus);
    return text;
  }
};

std::shared_ptr<TestGraph> Describe(const Graph& graph) {
  auto described = std::make_shared<TestGraph>();
  described->elements = {graph.pipeline, graph.detector, graph.fieldmask, 0, 0.25f, 0.125f, true};
  return described;
}

stitching::PlayerFrameSelectionSettings Settings() {
  stitching::PlayerFrameSelectionSettings settings;
  settings.frame_count = 2;
  settings.duration_ns = 2 * kSecond;
  settings.interval_ns = kSecond / 2;
  return settings;
}

// People in the cameras' overlap, which the saved game has in the right part of its canvas.
const std::vector<Box> kPeople{{230, 60, 12, 30}, {300, 80, 12, 30}, {340, 100, 12, 30}};

// Fifty frames a second: frames `from` up to `to` of a run whose first frame is at `start` on the
// graph's clock and at `source` in the cameras. Every twenty-fifth frame is half a second on.
constexpr uint64_t kFrame = kSecond / 50;
void Play(Graph& graph, uint64_t start, uint64_t source, uint64_t from, uint64_t to) {
  for (uint64_t index = from; index < to; ++index)
    graph.Push(start + index * kFrame, source + index * kFrame);
}

stitching::PlayerFrameSelectionReport Report(const fs::path& path) {
  return Take(stitching::LoadPlayerFrameSelectionReport(path), "report");
}

void Run(const fs::path& root) {
  const Game game(root);
  const auto report_path = root / "report.yaml";
  const uint64_t anchor = 7 * kSecond;

  {
    // A scan of two seconds at half a second: the detector is given the anchor, three more samples
    // and the boundary frame, and nothing else of the 180 frames.
    Graph graph(game);
    graph.boxes = kPeople;
    // A box of another component, a box of another class and a box outside the overlap are nobody.
    graph.boxes.push_back({250, 60, 12, 30, kDetector + 1, 0});
    graph.boxes.push_back({270, 60, 12, 30, kDetector, 1});
    graph.boxes.push_back({20, 60, 12, 30});
    auto described = Describe(graph);
    auto scan = Take(PlayerFrameScan::Create(described, game.game, Settings(), anchor), "scan");
    Check(scan->Attach().ok() && described->describes == 1, "The scan did not attach to the graph it was given");
    Check(!scan->progress().elapsed_ns && !scan->progress().boundary_observed, "Progress before any frame");
    Play(graph, 100 * kSecond, anchor, 0, 95);
    Check(graph.detected == 4 && !scan->progress().boundary_observed, "The gate let other frames by than its samples");
    Check(*scan->progress().elapsed_ns == 75 * kFrame, "Progress is the last sample's elapsed time");
    Play(graph, 100 * kSecond, anchor, 95, 150);
    Check(graph.detected == 5 && scan->progress().boundary_observed, "The boundary frame was not inferred once");
    Check(*scan->progress().elapsed_ns == 100 * kFrame, "Progress at the boundary");
    Check(graph.Failure().empty(), "A clean scan posted a failure");
    Check(scan->Finish(report_path).ok(), "A clean scan did not publish its report");
    const auto report = Report(report_path);
    Check(report.observation_count == 4 && report.plan.has_value(), "The boundary frame was scored, or a sample lost");
    const auto& plan = *report.plan;
    Check(plan.selected.size() == 2 && plan.selected.front().pair.timeline_pts_ns == 100 * kSecond, "Wrong anchor");
    Check(
        plan.selected.front().pair.cameras[0].source_pts_ns == anchor &&
            plan.selected.front().pair.cameras[1].source_pts_ns == anchor + 1 &&
            plan.selected.front().pair.cameras[0].path == fs::canonical(game.game / "left.mp4").string(),
        "The anchor pair lost its cameras' own files and times");
    for (const auto& selected : plan.selected)
      Check(selected.eligible_people == kPeople.size(), "People of another component, class or place were counted");
    const auto& context = plan.context;
    gchar* combined = g_compute_checksum_for_string(G_CHECKSUM_SHA256, "model:runtime", -1);
    Check(
        context.at("detector_model_identity") == "model" && context.at("detector_runtime_identity") == "runtime" &&
            context.at("detector_identity") == combined,
        "The report does not bind the detector that ran");
    g_free(combined);
    Check(
        context.at("fieldmask_settings") == "raise=0.25;lower=0.125;strict=1" &&
            context.at("rink_mask_revision") == game.output + ":owner" &&
            context.at("rink_mask_sha256") == Take(stitching::PlayerFrameMaskFingerprint(game.mask), "mask") &&
            context.at("baseline_generation") == game.hugin && context.at("output_generation") == game.output &&
            context.at("decode_anchor_ns") == std::to_string(anchor) && !context.count("scan_clock"),
        "The report's context is not the scan's");
    std::lock_guard<std::mutex> lock(printed_mutex);
    Check(
        printed.find("HSTREAM_PLAYER_FRAME_SCAN observations=4 selected=2 report=" + report_path.string() + "\n") !=
            std::string::npos,
        "The scan's record is missing: " + printed);
  }
  fs::remove(report_path);

  {
    // The recording can end before the search does: what was observed is the report.
    Graph graph(game);
    graph.boxes = kPeople;
    auto scan = Take(PlayerFrameScan::Create(Describe(graph), game.game, Settings(), anchor), "short scan");
    Check(scan->Attach().ok(), "attach");
    Play(graph, 0, anchor, 0, 60);
    Check(
        !scan->progress().boundary_observed &&
            !hm::pipeline::PlayerFrameScanCompletedCleanly(scan->progress(), false, false) &&
            hm::pipeline::PlayerFrameScanCompletedCleanly(scan->progress(), false, true) &&
            !hm::pipeline::PlayerFrameScanCompletedCleanly(scan->progress(), true, true),
        "Only the boundary or the recording's end completes a scan, and never a stopped one");
    Check(scan->Finish(report_path).ok() && Report(report_path).observation_count == 3, "A scan that met EOS");
  }
  fs::remove(report_path);

  // What must fail a scan, and leave no report.
  const auto fails = [&](const char* name,
                         const std::function<void(Graph&, TestGraph&)>& before,
                         const std::function<void(Graph&, TestGraph&)>& during,
                         const std::string& bus,
                         const std::string& finish) {
    Graph graph(game);
    graph.boxes = kPeople;
    auto described = Describe(graph);
    if (before)
      before(graph, *described);
    auto scan = Take(PlayerFrameScan::Create(described, game.game, Settings(), anchor), name);
    Check(scan->Attach().ok(), std::string(name) + ": attach");
    Play(graph, 0, anchor, 0, 30);
    if (during)
      during(graph, *described);
    Play(graph, 0, anchor, 30, 60);
    const auto failure = graph.Failure();
    Check(
        bus.empty()
            ? failure.empty()
            : failure.find(bus) != std::string::npos && failure.find("(Player frame scan failed)") != std::string::npos,
        std::string(name) + ": the bus said \"" + failure + "\"");
    const auto finished = scan->Finish(report_path);
    Check(
        !finished.ok() && finished.ToString().find(finish) != std::string::npos && !fs::exists(report_path),
        std::string(name) + ": Finish said \"" + finished.ToString() + "\"");
  };
  fails(
      "skipped inference",
      [](Graph& graph, TestGraph&) { graph.infer = false; },
      {},
      "a sampled frame did not run primary inference",
      "a sampled frame did not run primary inference");
  fails(
      "another mask",
      [](Graph& graph, TestGraph&) {
        graph.mask = graph.mask.clone();
        graph.mask.at<uint8_t>(40, 40) = 0;
      },
      {},
      "loaded mask differs from the baseline",
      "loaded mask differs from the baseline");
  fails(
      "another mask authority",
      {},
      [](Graph& graph, TestGraph&) { graph.authority = "successor"; },
      "rink-mask authority changed during the scan",
      "rink-mask authority changed during the scan");
  // The application says which canvas limit its stitcher has, and the maps are loaded for it. The
  // saved canvas is wider than this one.
  fails(
      "a narrower canvas limit",
      [](Graph&, TestGraph& described) { described.elements.max_output_width = 64; },
      {},
      "Player overlap: analysis requires preexisting validated calibration artifacts",
      "Player overlap: analysis requires preexisting validated calibration artifacts");
  fails(
      "another detector model",
      {},
      [](Graph&, TestGraph& described) { described.model = "another model"; },
      "",
      "detector inputs changed before scan completion");
  fails(
      "another loaded detector",
      {},
      [](Graph&, TestGraph& described) { described.runtime = "another runtime"; },
      "",
      "loaded detector engine/parser changed before scan completion");
  {
    // A rink filter that would work without the baseline's mask is refused before any frame.
    Graph graph(game);
    auto described = Describe(graph);
    described->elements.require_existing_mask = false;
    auto scan = Take(PlayerFrameScan::Create(described, game.game, Settings(), anchor), "lenient filter");
    const auto attached = scan->Attach();
    Check(
        !attached.ok() && attached.ToString().find("rink masking must require an existing mask") != std::string::npos,
        "A scan attached to a rink filter that does not require its mask");
    described->elements = {};
    Check(!scan->Attach().ok(), "A scan attached to no graph");
    Check(
        !PlayerFrameScan::Create(nullptr, game.game, Settings(), anchor).ok(),
        "A scan was made without a graph to read");
  }

  {
    // A scan that wraps: from its reference to the recording's end, then from Playback start until
    // the cameras reach the reference again. The report counts scan time across both passes.
    auto session = std::make_shared<PlayerFrameScanSession>();
    const uint64_t recording = 8 * kSecond + kSecond / 4;
    session->window = {-1250000000LL, recording, anchor, kSecond, recording - anchor, 3 * kSecond};
    auto settings = Settings();
    settings.duration_ns = 5 * kSecond;
    {
      Graph graph(game);
      graph.boxes = kPeople;
      auto scan = Take(PlayerFrameScan::Create(Describe(graph), game.game, settings, 0, session), "first pass");
      Check(scan->Attach().ok(), "attach");
      Play(graph, 0, anchor, 0, 60);
      Check(!scan->progress().boundary_observed, "The first pass ended before the recording did");
      Check(scan->Finish(report_path, /*continue_after_eos=*/true).ok(), "The first pass did not hand over");
      Check(!fs::exists(report_path) && session->observations.size() == 3, "The first pass published a report");
    }
    session->second_pass = true;
    {
      Graph graph(game);
      // More people than the first pass saw, so a pair of this pass is worth selecting.
      graph.boxes = kPeople;
      graph.boxes.push_back({210, 120, 12, 30});
      graph.boxes.push_back({360, 50, 12, 30});
      auto scan = Take(PlayerFrameScan::Create(Describe(graph), game.game, settings, 0, session), "second pass");
      Check(scan->Attach().ok(), "attach");
      // Two seconds before the reference: the pass ends when the cameras are back at it, well
      // before its three seconds are up.
      Play(graph, 0, anchor - 2 * kSecond, 0, 125);
      Check(graph.detected == 5, "The second pass inferred other frames than its samples and the reference");
      Check(scan->progress().boundary_observed, "The second pass did not stop at the reference");
      Check(*scan->progress().elapsed_ns == session->window.first_duration_ns + 2 * kSecond, "Progress across passes");
      Check(scan->Finish(report_path).ok(), "The wrapped scan did not publish its report");
    }
    const auto report = Report(report_path);
    Check(report.observation_count == 7 && report.plan.has_value(), "A wrapped scan lost a pass");
    const auto& context = report.plan->context;
    Check(
        context.at("scan_clock") == "wrapped-elapsed-v1" && context.at("decode_anchor_ns") == std::to_string(anchor) &&
            context.at("scan_reference_ns") == "-1250000000" &&
            context.at("scan_recording_duration_ns") == std::to_string(recording) &&
            context.at("scan_playback_start_ns") == std::to_string(kSecond),
        "A wrapped scan's context");
    Check(
        report.plan->selected.front().pair.timeline_pts_ns == 0 &&
            report.plan->selected.back().pair.timeline_pts_ns >= session->window.first_duration_ns,
        "A wrapped scan's pairs are not in scan time");
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_set_print_handler(+[](const gchar* text) {
    std::lock_guard<std::mutex> lock(printed_mutex);
    printed += text ? text : "";
  });
  Check(
      hm::pipeline::PlayerFrameScanArgumentsInRange(1, 100, 2) &&
          hm::pipeline::PlayerFrameScanArgumentsInRange(300, 10000, 16) &&
          hm::pipeline::PlayerFrameScanArgumentsInRange(60, std::nullopt, std::nullopt) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(0, 500, 4) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(301, 500, 4) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(60, 99, 4) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(60, 10001, 4) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(60, 500, 1) &&
          !hm::pipeline::PlayerFrameScanArgumentsInRange(60, 500, 17),
      "The bounds of a scan's command line");
  gchar* directory = g_dir_make_tmp("player-frame-scan-XXXXXX", nullptr);
  const fs::path root = directory;
  g_free(directory);
  int result = 0;
  try {
    Run(root);
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    result = 1;
  }
  std::error_code ec;
  fs::remove_all(root, ec);
  return result;
}
