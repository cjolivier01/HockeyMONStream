// The detection benchmark's answers for AMD (DetectionBenchmark.h of this directory): the words of the
// record for each inference file the configuration's package exports, with two-tile inference on and off;
// what the reading refuses, in the words spelled out here; that a question leaves the section it reads as
// it was; the record's line; that a record is said only where a detector is kept that says what it runs,
// and that nothing counts before one is said; and the count: once an element, the detector's component
// alone, and the benchmark's last record after the run's. And what the start-up refuses of a benchmark's
// resolved launch in the AMD launcher's words (BenchmarkLaunch.h), on launches made here, with the launch's
// documents as they were after each question.
// No device is needed: the detector is an element of GStreamer's own, and the kept detector's model is a
// stand-in's word. What a prepared detector says of itself is asked on a device
// (amd_model_preparation_graph_test).
// docs/gpu-backend-one-application-plan.md, unit 31c.
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gstnvdsmeta.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/BenchmarkLaunch.h"
#include "src/apps/hstream-cli/amd_sides/DetectionBenchmark.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace {
namespace fs = std::filesystem;
namespace benchmark = hm::application::amd::benchmark;
namespace run = hm::application::amd::run;
using hm::application::amd::DetectorRequest;
using hm::application::amd::DetectorRequestOfSection;
using hm::application::amd::KeepDetector;
using hm::application::amd::KeptDetectorModel;
using hm::application::amd::ReleaseDetector;

int failures = 0;
int checks = 0;
// What GLib and GStreamer complained of while the test ran: a question asked of nothing is answered
// without one.
std::atomic<int> complaints{0};

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    // On the standard error: a case reads what is said on the standard output.
    std::cerr << "FAILED: " << what << std::endl;
  }
}

// What `call` writes to the standard output while it runs.
std::string Said(const std::function<void()>& call) {
  std::fflush(stdout);
  FILE* file = std::tmpfile();
  const int saved = dup(STDOUT_FILENO);
  dup2(fileno(file), STDOUT_FILENO);
  call();
  std::fflush(stdout);
  dup2(saved, STDOUT_FILENO);
  close(saved);
  std::string text;
  std::rewind(file);
  char buffer[4096];
  for (size_t count; (count = std::fread(buffer, 1, sizeof buffer, file)) > 0;)
    text.append(buffer, count);
  std::fclose(file);
  return text;
}

void Write(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

bool Is(const absl::Status& status, absl::StatusCode code, const std::string& message) {
  return status.code() == code && status.message() == message;
}

// A detector's section that names `file`, with two-tile inference on or off and `more` after it.
YAML::Node Section(const std::string& file, bool tiled = false, const std::string& more = "") {
  return YAML::Load(
      "enable: 1\n"
      "gpu-id: 0\n"
      "interval: 0\n"
      "gie-unique-id: 1\n"
      "config-file: " +
      file + "\ntiled-inference: {enable: " + (tiled ? "1" : "0") + ", overlap: 0.2, merge-iou: 0.5}\n" + more);
}

// The precision each exported inference file asks for: the prebuilt precision it declares, else its
// network mode. The first two words are the ones AMD prepares a detector at.
const std::map<std::string, std::string> kExported = {
    {"config_infer_yolov8_hockey.yaml", "fp32"},
    {"config_infer_yolov8_hockey_fp16.yaml", "fp16"},
    {"config_infer_yolov8_hockey_bf16.yaml", "bf16"},
    {"config_infer_yolov8_hockey_int8.yaml", "int8"},
    {"config_infer_yolov8s_hockey.yaml", "fp32"},
    {"config_infer_yolov8s_hockey_fp16.yaml", "fp16"},
    {"config_infer_yolov8s_hockey_bf16.yaml", "bf16"},
    {"config_infer_yolov8s_hockey_int8.yaml", "int8"},
    {"config_infer_yolov8s_hockey_roles.yaml", "fp32"},
    {"config_infer_yolov8s_hockey_roles_fp16.yaml", "fp16"},
    {"config_infer_yolov8s_hockey_roles_bf16.yaml", "bf16"},
    {"config_infer_yolov8s_hockey_roles_int8.yaml", "int8"},
    {"config_infer_yolov8m_hockey_roles.yaml", "fp32"},
    {"config_infer_yolov8m_hockey_roles_fp16.yaml", "fp16"},
    {"config_infer_yolov8m_hockey_roles_bf16.yaml", "bf16"},
    {"config_infer_yolov8m_hockey_roles_int8.yaml", "int8"},
};

// The words for each exported inference file, tiled and not, and that asking leaves the section as it was.
void TestExportedFiles(const fs::path& configs) {
  size_t found = 0;
  for (const auto& [name, precision] : kExported) {
    const fs::path file = configs / name;
    if (!fs::exists(file)) {
      Expect(false, "the test is given " + file.string());
      continue;
    }
    ++found;
    for (const bool tiled : {false, true}) {
      const YAML::Node section = Section(file.string(), tiled);
      const std::string before = YAML::Dump(section);
      const auto words = benchmark::SelectedDetector(section, configs);
      const std::string expected = "config=" + name + " precision=" + precision + " tiled=" + (tiled ? "1" : "0");
      Expect(
          words.ok() && *words == expected,
          name + (tiled ? " tiled" : "") + ": " + (words.ok() ? *words : words.status().ToString()));
      Expect(YAML::Dump(section) == before, name + ": the question leaves the section as it was");
    }
  }
  Expect(found == 16, "sixteen inference files are exported and asked: " + std::to_string(found));
  // The word of a file AMD prepares is the AMD launcher's: `fp16` where the file's network mode is 2,
  // `fp32` where it is 0 and the file declares no prebuilt precision.
  for (const auto& [name, precision] : kExported) {
    if (!fs::exists(configs / name))
      continue;
    const YAML::Node inference = YAML::LoadFile((configs / name).string());
    const bool prebuilt = inference["hstream-prebuilt-precision"].IsDefined();
    const int mode = inference["property"]["network-mode"].as<int>();
    if (precision == "fp16")
      Expect(!prebuilt && mode == 2, name + " is a file AMD compiles in half precision");
    else if (precision == "fp32")
      Expect(!prebuilt && mode == 0, name + " is a file AMD compiles in single precision");
    else
      Expect(prebuilt, name + " declares a prebuilt precision, which AMD's preparation refuses");
  }
}

// A file of the test's own, with `body` as its text.
fs::path Inference(const fs::path& directory, const std::string& name, const std::string& body) {
  Write(directory / name, body);
  return directory / name;
}

void TestTheReading(const fs::path& scratch) {
  const fs::path directory = scratch / "reading";
  const fs::path single = Inference(directory, "single.yaml", "property:\n  network-mode: 0\n");
  Inference(directory, "half.yaml", "property:\n  network-mode: 2\n");
  // A name that is not absolute starts at the configuration's directory.
  auto words = benchmark::SelectedDetector(Section("half.yaml"), directory);
  Expect(
      words.ok() && *words == "config=half.yaml precision=fp16 tiled=0",
      "a relative name: " + words.status().ToString());
  // A file with no network mode is read as nvinfer reads one: single precision.
  Inference(directory, "bare.yaml", "property:\n  gie-unique-id: 1\n");
  words = benchmark::SelectedDetector(Section("bare.yaml"), directory);
  Expect(
      words.ok() && *words == "config=bare.yaml precision=fp32 tiled=0",
      "no network mode: " + words.status().ToString());
  // A prebuilt precision the file declares is the word, whatever its network mode.
  Inference(directory, "prebuilt.yaml", "hstream-prebuilt-precision: bf16\nproperty:\n  network-mode: 2\n");
  words = benchmark::SelectedDetector(Section("prebuilt.yaml"), directory);
  Expect(
      words.ok() && *words == "config=prebuilt.yaml precision=bf16 tiled=0",
      "a prebuilt precision: " + words.status().ToString());
  // The file's name is the one the section names, also where the file system has another for the file.
  std::error_code ignored;
  fs::remove(directory / "named.yaml", ignored);
  fs::create_symlink(single, directory / "named.yaml");
  words = benchmark::SelectedDetector(Section("named.yaml", true), directory);
  Expect(
      words.ok() && *words == "config=named.yaml precision=fp32 tiled=1",
      "a link's name: " + words.status().ToString());
  const auto request = DetectorRequestOfSection(Section("named.yaml", true), directory);
  Expect(
      request.ok() && request->inference_file.filename() == "single.yaml", "while the request names the file itself");
  // A section with no word of two-tile inference is not tiled.
  words = benchmark::SelectedDetector(YAML::Load("config-file: half.yaml\n"), directory);
  Expect(
      words.ok() && *words == "config=half.yaml precision=fp16 tiled=0",
      "a bare section: " + words.status().ToString());

  // What the reading refuses.
  const auto refused = [&](const YAML::Node& section) {
    return benchmark::SelectedDetector(section, directory).status();
  };
  Expect(
      Is(refused(YAML::Node()), absl::StatusCode::kInvalidArgument, "pipeline.primary-gie is not a map"),
      "no section: " + refused(YAML::Node()).ToString());
  Expect(
      Is(refused(YAML::Load("enable: 1\n")),
         absl::StatusCode::kInvalidArgument,
         "pipeline.primary-gie.config-file names no inference file"),
      "no inference file");
  absl::Status status = refused(Section("absent.yaml"));
  Expect(
      Is(status,
         absl::StatusCode::kNotFound,
         "The detector's inference file " + (directory / "absent.yaml").string() + ": No such file or directory"),
      "a file that is not there: " + status.ToString());
  Inference(directory, "list.yaml", "- 1\n");
  status = refused(Section("list.yaml"));
  Expect(
      Is(status,
         absl::StatusCode::kInvalidArgument,
         "The detector's inference file " + (directory / "list.yaml").string() + " has no property map"),
      "a file with no property map: " + status.ToString());
  Inference(directory, "mode.yaml", "property:\n  network-mode: 5\n");
  status = refused(Section("mode.yaml"));
  Expect(
      Is(status,
         absl::StatusCode::kInvalidArgument,
         "Cannot tell the detector precision of " + (directory / "mode.yaml").string()),
      "a network mode nobody knows: " + status.ToString());
  Inference(directory, "declared.yaml", "hstream-prebuilt-precision: [a]\nproperty:\n  network-mode: 0\n");
  status = refused(Section("declared.yaml"));
  Expect(
      Is(status,
         absl::StatusCode::kInvalidArgument,
         "Cannot tell the detector precision of " + (directory / "declared.yaml").string()),
      "a prebuilt precision that is no word: " + status.ToString());
  // What model preparation's reading of the section refuses is refused here in its words.
  status = refused(Section("half.yaml", false, "plugin-type: 1\n"));
  Expect(
      Is(status,
         absl::StatusCode::kUnimplemented,
         "The AMD application does not yet support a detector on an inference server (plugin-type) "
         "(hm::application::PrepareModels)"),
      "an inference server: " + status.ToString());
  status = refused(YAML::Load("config-file: half.yaml\ninterval: -1\n"));
  Expect(
      Is(status, absl::StatusCode::kInvalidArgument, "pipeline.primary-gie.interval must not be negative"),
      "a number that is none: " + status.ToString());
  status = refused(YAML::Load("config-file: half.yaml\ntiled-inference: {enable: 1}\n"));
  Expect(!status.ok(), "two-tile inference without its numbers is refused");
}

void TestTheRecord() {
  Expect(
      benchmark::Record("config=half.yaml precision=fp16 tiled=1", "/models/detector.onnx") ==
          "HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=half.yaml precision=fp16 tiled=1 "
          "sink=discard model=/models/detector.onnx",
      "the record's words");
}

// A buffer whose one frame holds `own` objects of the component 7 and `others` of the component 9.
GstBuffer* Detected(unsigned own, unsigned others) {
  GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
  NvDsBatchMeta* batch = nvds_create_batch_meta(1);
  batch->max_frames_in_batch = 1;
  NvDsFrameMeta* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->base_meta.batch_meta = batch;
  nvds_add_frame_meta_to_batch(batch, frame);
  for (unsigned index = 0; index < own + others; ++index) {
    NvDsObjectMeta* object = nvds_acquire_obj_meta_from_pool(batch);
    object->unique_component_id = index < own ? 7 : 9;
    nvds_add_obj_meta_to_frame(frame, object, nullptr);
  }
  NvDsMeta* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  meta->meta_type = NVDS_BATCH_GST_META;
  return buffer;
}

// A detector's place between a source and a sink: `middle` is a stand-in for a detector's element, or a
// bin around one. Buffers pushed into the graph pass it and reach the sink.
struct Graph {
  GstElement* pipeline = gst_pipeline_new("graph");
  GstElement* source = gst_element_factory_make("appsrc", "source");
  GstElement* sink = gst_element_factory_make("fakesink", "sink");
  bool made = false;
  unsigned taken = 0;

  explicit Graph(GstElement* middle) {
    made = source && middle && sink;
    Expect(made, "a source, a detector's place and a sink");
    if (!made)
      return;
    GstCaps* caps = gst_caps_from_string("video/x-raw,format=RGBA,width=2,height=2,framerate=25/1");
    g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    // Every buffer that reaches the sink is a picture out, as at the sinks of a launch.
    g_object_set(sink, "signal-handoffs", TRUE, nullptr);
    g_signal_connect(
        sink,
        "handoff",
        G_CALLBACK(+[](GstElement*, GstBuffer* buffer, GstPad*, gpointer) { run::PictureOut(GST_BUFFER_PTS(buffer)); }),
        nullptr);
    gst_bin_add_many(GST_BIN(pipeline), source, middle, sink, nullptr);
    made = gst_element_link_many(source, middle, sink, nullptr) &&
        gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
    Expect(made, "the graph plays");
  }
  ~Graph() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(pipeline);
  }
  void Push(unsigned own, unsigned others) {
    Take(Detected(own, others));
  }
  // A picture that carries no batch metadata at all.
  void PushBare() {
    Take(gst_buffer_new_allocate(nullptr, 16, nullptr));
  }
  void Take(GstBuffer* buffer) {
    GST_BUFFER_PTS(buffer) = taken++ * 40 * GST_MSECOND;
    Expect(gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK, "a picture is taken");
  }
  // Ends the stream and waits for the end on the bus: every buffer has passed the detector's place by then.
  bool End() {
    gst_app_src_end_of_stream(GST_APP_SRC(source));
    GstBus* bus = gst_element_get_bus(pipeline);
    GstMessage* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
    const bool ended = message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    if (message)
      gst_message_unref(message);
    gst_object_unref(bus);
    return ended;
  }
};

// What a run said, without the pictures' own records.
std::string WithoutPictures(const std::string& said) {
  std::string last;
  for (size_t at = 0; at < said.size();) {
    const size_t end = said.find('\n', at);
    const std::string line = said.substr(at, end == std::string::npos ? end : end - at + 1);
    if (line.rfind("HSTREAM_AMD_FRAME ", 0) != 0)
      last += line;
    if (end == std::string::npos)
      break;
    at = end + 1;
  }
  return last;
}

// One run of three pictures through `middle`, which the graph takes: seven objects of the component 7 and
// four of the component 9; with `bare`, a fourth picture between them that carries no metadata. What the run
// says at its end; the pictures' own records are left out.
std::string RunThrough(GstElement* middle, bool bare = false) {
  const std::string said = Said([&] {
    run::Begin(nullptr);
    Graph graph(middle);
    if (!graph.made)
      return;
    graph.Push(2, 1);
    if (bare)
      graph.PushBare();
    graph.Push(0, 3);
    graph.Push(5, 0);
    Expect(graph.End(), "the stream ends");
    run::EndOut();
    run::SayComplete(true);
  });
  return WithoutPictures(said);
}

// The detector's bin as the builder makes it (ProgramBins.h) around a stand-in the builder's maker hands
// it, for a section whose objects carry the component 7. Null where the builder fails.
GstElement* BuiltBin(const fs::path& file) {
  NvDsGieConfig config{};
  const std::string name = file.string();
  config.config_file_path = const_cast<gchar*>(name.c_str());
  config.unique_id = 7;
  config.is_unique_id_set = TRUE;
  const hm::application::amd::DetectorMaker make = [](const DetectorRequest&) -> absl::StatusOr<GstElement*> {
    return gst_element_factory_make("identity", nullptr);
  };
  NvDsPrimaryGieBin bin{};
  ReleaseDetector();
  const absl::Status built = hm::application::amd::BuildDetectorBin(&config, make, &bin);
  Expect(built.ok(), "the detector's bin is built around a stand-in: " + built.ToString());
  return built.ok() ? bin.bin : nullptr;
}

void TestReportAndCount(const fs::path& scratch) {
  const fs::path directory = scratch / "report";
  Inference(directory, "half.yaml", "property:\n  network-mode: 2\n");
  const YAML::Node section = Section("half.yaml");
  const auto request = DetectorRequestOfSection(section, directory);
  Expect(request.ok(), "the section's request: " + request.status().ToString());
  if (!request.ok())
    return;
  const std::string selected = "config=half.yaml precision=fp16 tiled=0";
  const std::string file = (directory / "half.yaml").string();

  // Before a record is said nothing is a benchmark's: a detector is not counted, and a run says its own
  // last record alone.
  Expect(!run::DetectionsReported(), "a launch is no detection benchmark's before its record is said");
  Expect(!benchmark::CountDetections(nullptr, 7), "no element, nothing counted");
  GstElement* detector = gst_element_factory_make("identity", nullptr);
  Expect(!benchmark::CountDetections(detector, 7), "a detector is not counted in a launch that is no benchmark's");
  std::string said = RunThrough(detector);
  Expect(
      said == "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n",
      "and the run says its last record alone: " + said);
  // Nor does the builder of a detector's bin count its detector there.
  said = RunThrough(BuiltBin(directory / "half.yaml"));
  Expect(
      said == "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n",
      "a bin of a launch that is no benchmark's: " + said);

  // No record without a kept detector that says what it runs: nothing is said and nothing begins.
  ReleaseDetector();
  absl::Status status;
  said = Said([&] { status = benchmark::Report(section, directory, selected); });
  Expect(
      Is(status,
         absl::StatusCode::kFailedPrecondition,
         "The detection benchmark's record: no detector is kept for " + file) &&
          said.empty() && !run::DetectionsReported(),
      "nothing kept: " + status.ToString() + " " + said);
  GstElement* stand_in = gst_element_factory_make("identity", nullptr);
  KeepDetector(*request, stand_in);
  said = Said([&] { status = benchmark::Report(section, directory, selected); });
  Expect(
      Is(status,
         absl::StatusCode::kInvalidArgument,
         "The detection benchmark's record: Not a prepared panorama detector element") &&
          said.empty() && !run::DetectionsReported(),
      "a kept element that is no panorama detector: " + status.ToString() + " " + said);
  // The kept detector is asked by the section's request: one kept for another section is none.
  const auto other = DetectorRequestOfSection(Section("half.yaml", true), directory);
  Expect(
      other.ok() &&
          Is(KeptDetectorModel(*other).status(),
             absl::StatusCode::kFailedPrecondition,
             "no detector is kept for " + file),
      "a detector kept for another request");
  // Asking does not take the kept detector.
  Expect(hm::application::amd::TakeDetector(*request) == stand_in, "the kept detector is still kept");
  gst_object_unref(stand_in);
  // A section the reading refuses is refused, and nothing is said.
  said = Said([&] { status = benchmark::Report(YAML::Node(), directory, selected); });
  Expect(
      Is(status, absl::StatusCode::kInvalidArgument, "pipeline.primary-gie is not a map") && said.empty() &&
          !run::DetectionsReported(),
      "no section to report: " + status.ToString());

  // The record, with the model the kept detector says it runs, here a stand-in's word; the section is
  // left as it was, and from here on the launch is a detection benchmark's.
  const std::string before = YAML::Dump(section);
  DetectorRequest asked_of;
  said = Said([&] {
    status = benchmark::Report(section, directory, selected, [&](const DetectorRequest& kept) {
      asked_of = kept;
      return absl::StatusOr<fs::path>(fs::path("/models/detector.onnx"));
    });
  });
  Expect(status.ok(), "a record is said: " + status.ToString());
  Expect(
      said ==
          "HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=half.yaml precision=fp16 tiled=0 "
          "sink=discard model=/models/detector.onnx\n",
      "the record: " + said);
  Expect(asked_of == *request, "the kept detector is asked for by the section's request");
  Expect(YAML::Dump(section) == before, "the record leaves the section as it was");
  Expect(run::DetectionsReported(), "the launch is a detection benchmark's from its record on");

  // A detector is counted once, however often it is asked: the objects of its component, on every buffer
  // that leaves it. The run's last record, then the benchmark's.
  detector = gst_element_factory_make("identity", nullptr);
  for (int ask = 0; ask < 3; ++ask)
    Expect(benchmark::CountDetections(detector, 7), "a detector is counted in a benchmark's launch");
  said = RunThrough(detector);
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=3 detections=7\n",
      "seven objects of the component on three pictures, counted once: " + said);
  // A picture without metadata passes a counted detector and adds nothing.
  detector = gst_element_factory_make("identity", nullptr);
  Expect(benchmark::CountDetections(detector, 7), "a detector is counted");
  said = RunThrough(detector, /*bare=*/true);
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=4 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=4 detections=7\n",
      "a picture that carries no metadata counts as a picture and adds no object: " + said);
  // The component is the one it was first counted for.
  detector = gst_element_factory_make("identity", nullptr);
  Expect(benchmark::CountDetections(detector, 9) && benchmark::CountDetections(detector, 7), "counted for another");
  said = RunThrough(detector);
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=3 detections=4\n",
      "four objects of the other component: " + said);
  // The builder of a detector's bin counts its detector, for the component the section names.
  said = RunThrough(BuiltBin(directory / "half.yaml"));
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=3 detections=7\n",
      "a bin the builder made counts what leaves its detector: " + said);
  // A detector nobody asked to count counts nothing; the benchmark's record is said all the same, and a
  // new run begins at nought.
  said = RunThrough(gst_element_factory_make("identity", nullptr));
  Expect(
      said ==
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=3 detections=0\n",
      "a run whose detector is not counted: " + said);
  // A run that did not end well, and one whose end never reached the sinks, say neither record.
  said = Said([&] {
    run::Begin(nullptr);
    run::Detections(4);
    run::EndOut();
    run::SayComplete(false);
    run::Detections(4);
    run::SayComplete(true);
  });
  Expect(said.empty(), "no record of a run that failed or did not end: " + said);
  // Nor does a run whose records are not said, as the run of a graph that prepares a calibration is begun
  // (unit 30a): the benchmark's last record is said only where the run's is.
  said = Said([&] {
    run::Begin(nullptr, false);
    run::PictureOut(0);
    run::Detections(4);
    run::EndOut();
    run::SayComplete(true);
  });
  Expect(said.empty(), "no record of a run whose records are not said: " + said);
  // A run that was sought: both records count the pictures of every run of pairs, and the benchmark's the
  // objects of them all.
  said = Said([&] {
    run::Begin(nullptr);
    run::PictureOut(0);
    run::PictureOut(40 * GST_MSECOND);
    run::Detections(3);
    run::Sought(nullptr);
    run::PictureOut(0);
    run::Detections(2);
    run::EndOut();
    run::SayComplete(true);
  });
  Expect(
      WithoutPictures(said) ==
          "HSTREAM_AMD_COMPLETE frames=3 track-observations=0\n"
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=3 detections=5\n",
      "a run that was sought says the pictures before the seek and behind it in both records: " + said);
  Expect(!benchmark::CountDetections(nullptr, 7), "no element, nothing counted, in a benchmark's launch either");
  // An element with no `src` pad is not counted.
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  Expect(!benchmark::CountDetections(sink, 7), "an element nothing leaves is not counted");
  gst_object_unref(sink);
}

// What the AMD launcher's own benchmark would end a launch for (BenchmarkLaunch.h), asked of launches whose
// resolved settings are written here: nothing for a stitched launch that neither turns its output nor replays
// a recording; else the launcher's sentence, or the reader's own words where a setting does not read. The
// questions are asked in the launcher's order: the rotation, the stitching, the replay. Asking writes
// nothing into the launch's three documents.
void TestTheLaunchersRefusals() {
  using hm::application::amd::DetectionBenchmarkNotRun;
  using hm::application::amd::ProgramLaunch;
  const std::string refuses = "a benchmark the AMD launcher refuses: ";
  const std::string unrotated = refuses +
      "A benchmark measures the unrotated stitch: its settings rotate the stitched output "
      "(stitching.post_stitch_rotate_degrees)";
  const std::string stitched = refuses + "The detection benchmark measures stitched frames";
  const std::string detector =
      refuses + "The detection benchmark needs a detector: turn off historical telemetry reuse";
  const std::string off = "telemetry:\n  reuse:\n    mode: \"off\"\n    database: \"\"\n    run_id: \"\"\n";
  const auto replays = [](const std::string& mode) {
    return "telemetry:\n  reuse:\n    mode: " + mode + "\n    database: game.db\n    run_id: \"\"\n";
  };
  struct Row {
    std::string what, settings;
    // Empty: the launch is run. Else the refusal, whole, or its beginning where `begins` is set.
    std::string refused;
    bool begins = false;
  };
  const std::vector<Row> rows{
      {"a stitched launch that turns nothing and replays nothing", "stitching:\n  enabled: true\n" + off, ""},
      {"a rotation of nought is none", "stitching:\n  enabled: true\n  post_stitch_rotate_degrees: 0\n" + off, ""},
      {"a rotation that is cleared is none",
       "stitching:\n  enabled: true\n  post_stitch_rotate_degrees: ~\n" + off,
       ""},
      {"a rotation", "stitching:\n  enabled: true\n  post_stitch_rotate_degrees: 1.5\n" + off, unrotated},
      {"a rotation the other way",
       "stitching:\n  enabled: true\n  post_stitch_rotate_degrees: -0.25\n" + off,
       unrotated},
      {"a rotation by the stitcher's own key",
       "stitching:\n  enabled: true\npipeline:\n  hmstitcher:\n    post-stitch-rotate-degrees: 2\n" + off,
       unrotated},
      {"a rotation that is no number",
       "stitching:\n  enabled: true\n  post_stitch_rotate_degrees: sideways\n" + off,
       refuses + "Invalid stitching.post_stitch_rotate_degrees: ",
       true},
      {"stitching that is off", "stitching:\n  enabled: false\n" + off, stitched},
      {"stitching that is not said", "stitching:\n  blend_mode: alpha\n" + off, stitched},
      {"no stitching settings at all", off, stitched},
      {"stitching that is no switch",
       "stitching:\n  enabled: sometimes\n" + off,
       refuses + "Program startup configuration: ",
       true},
      {"a replay of detections", "stitching:\n  enabled: true\n" + replays("detections"), detector},
      {"a replay of tracks", "stitching:\n  enabled: true\n" + replays("tracks"), detector},
      {"a replay's selection that names no such mode",
       "stitching:\n  enabled: true\n" + replays("sometimes"),
       refuses + "Telemetry replay: unknown reuse mode: sometimes"},
      {"no replay's selection at all", "stitching:\n  enabled: true\n", refuses, true},
      // The launcher's order: the rotation before the stitching, the stitching before the replay.
      {"a rotation of a launch that is not stitched",
       "stitching:\n  enabled: false\n  post_stitch_rotate_degrees: 1.5\n" + replays("tracks"),
       unrotated},
      {"a launch that is not stitched and replays", "stitching:\n  enabled: false\n" + replays("tracks"), stitched},
  };
  for (const Row& row : rows) {
    ProgramLaunch launch;
    launch.game = "/games/saved";
    launch.configuration.values = YAML::Load(row.settings);
    launch.saved = YAML::Load(row.settings);
    launch.lower = YAML::Load(row.settings);
    const std::string before = YAML::Dump(launch.configuration.values) + "\n--\n" + YAML::Dump(launch.saved) +
        "\n--\n" + YAML::Dump(launch.lower);
    const auto refused = DetectionBenchmarkNotRun(launch);
    const std::string said = refused ? *refused : std::string();
    if (row.refused.empty())
      Expect(!refused, row.what + " is run: " + said);
    else if (row.begins)
      Expect(
          refused && said.size() > row.refused.size() && said.compare(0, row.refused.size(), row.refused) == 0,
          row.what + " is refused in the reader's words: " + said);
    else
      Expect(refused && said == row.refused, row.what + " is refused: " + said);
    Expect(
        YAML::Dump(launch.configuration.values) + "\n--\n" + YAML::Dump(launch.saved) + "\n--\n" +
                YAML::Dump(launch.lower) ==
            before,
        row.what + ": the question leaves the launch's documents as they were");
  }
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc < 2) {
    std::cerr << "usage: " << argv[0] << " CONFIGS/baseline.yaml" << std::endl;
    return 2;
  }
  g_log_set_default_handler(
      [](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer) {
        if (level & (G_LOG_LEVEL_CRITICAL | G_LOG_LEVEL_WARNING | G_LOG_LEVEL_ERROR)) {
          ++complaints;
          std::cerr << "COMPLAINT: " << (domain ? domain : "") << ": " << message << std::endl;
        }
      },
      nullptr);
  const char* tmp = std::getenv("TEST_TMPDIR");
  const fs::path scratch =
      fs::path(tmp && *tmp ? tmp : "/tmp") / ("amd-detection-benchmark-" + std::to_string(getpid()));
  fs::remove_all(scratch);
  TestExportedFiles(fs::absolute(argv[1]).parent_path());
  TestTheReading(scratch);
  TestTheRecord();
  TestReportAndCount(scratch);
  TestTheLaunchersRefusals();
  Expect(complaints == 0, "GLib and GStreamer complained of nothing: " + std::to_string(complaints));
  fs::remove_all(scratch);
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
