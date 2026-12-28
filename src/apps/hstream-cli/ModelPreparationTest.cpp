// NVIDIA's side of ModelPreparation.h (DeepStreamModelPreparation.cpp, with the model cache and the
// sampler it hands on to), linked without the application: what the one call makes of a launch's
// pipeline document, what it keeps and lets go, what it is given and where each part goes, what
// the sampler's factory and the verification answer where there is no recording to sample, the
// detection benchmark's record, and the check of a detector's device before a first preroll.
//
// No engine is built, no model is fetched and no pipeline starts. A detector's model is a few bytes
// that only say they are an ONNX model: the preparation stages it in the cache and names the engine
// DeepStream would build. The player models' native builder is this program under the builder's
// name, which answers the one question the preparation asks before it fetches a model; the fetch is
// then cancelled.
//
// Every case runs in a child of this program, as a launch prepares: once, in a process that then
// ends. The child is started from a tree of the test's own, so that the builder beside it is the
// test's, and with a home, a model cache and a CUDA cache under the test's directory. What the
// preparation prints goes to the child's standard output and error; what the case observed goes to
// a transcript the parent reads. A child that has not ended in thirty seconds is killed, and the
// case fails with what the child had printed.
//
// The device's name is CUDA's. Where the host has a CUDA device the staged model's directory carries
// that name, which the test asks for itself; without one, and with CUDA told to use none, the
// preparation ends with the refusal of the name.
#include "ModelPreparation.h"

#include "Int8FrameSampler.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/libs/common/TensorRtGpuIdentity.h"
#include "hstream/src/libs/player_analytics/ModelCatalog.h"

#include <fcntl.h>
#include <glib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef Status
#undef Status
#endif

// The application's library names the application's debug category, which the application defines.
GST_DEBUG_CATEGORY(NVDS_APP);

// The sampler is held through the seam's class, and NVIDIA's is the one that is made.
static_assert(std::is_abstract<hm::application::FrameSampler>::value, "the seam's sampler is an interface");
static_assert(std::has_virtual_destructor<hm::application::FrameSampler>::value, "destroyed through the interface");
static_assert(
    std::is_base_of<hm::application::FrameSampler, hm::pipeline::Int8FrameSampler>::value,
    "NVIDIA's sampler is the seam's");
static_assert(!std::is_abstract<hm::pipeline::Int8FrameSampler>::value, "NVIDIA's sampler answers both questions");
static_assert(std::is_final<hm::pipeline::Int8FrameSampler>::value, "NVIDIA's sampler is final");

namespace fs = std::filesystem;

namespace {

// ---------------------------------------------------------------------------------------------
// The child: one case, and what it observed.

std::ofstream transcript;

// One line of the transcript: a name, a colon and a space, and a value with its line ends written out.
void note(const std::string& name, const std::string& value) {
  std::string text;
  for (const char c : value)
    text += c == '\n' ? std::string("\\n") : std::string(1, c);
  transcript << name << ": " << text << '\n';
  transcript.flush();
}

void note(const std::string& name, const absl::Status& status) {
  note(name, absl::StatusCodeToString(status.code()) + " " + std::string(status.message()));
}

std::string varint(uint64_t value) {
  std::string result;
  do {
    const unsigned char byte = value & 0x7f;
    value >>= 7;
    result += static_cast<char>(byte | (value ? 0x80 : 0));
  } while (value);
  return result;
}

std::string protobuf_bytes(unsigned field, const std::string& bytes) {
  return varint((field << 3) | 2) + varint(bytes.size()) + bytes;
}

// A file that says it is an ONNX model and holds no graph.
void write_model(const fs::path& path) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << varint(1 << 3) << varint(8)
                                        << protobuf_bytes(6, "a model for model_preparation_test")
                                        << protobuf_bytes(7, "");
}

void write_text(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

// Whether another open of the cache's lock can take it: "free", "held", or "absent" where there is no file.
std::string lock_state(const fs::path& lock) {
  const int descriptor = ::open(lock.c_str(), O_RDWR | O_CLOEXEC);
  if (descriptor < 0)
    return errno == ENOENT ? "absent" : std::string("cannot open: ") + std::strerror(errno);
  std::string state;
  if (::flock(descriptor, LOCK_EX | LOCK_NB) == 0) {
    ::flock(descriptor, LOCK_UN);
    state = "free";
  } else {
    state = errno == EWOULDBLOCK ? "held" : std::string("cannot lock: ") + std::strerror(errno);
  }
  ::close(descriptor);
  return state;
}

// What the preparation is given, and what the case sees of its use.
struct Given {
  int asked = 0;
  bool stop = false;
  // The preparation is told to stop once it has said anything of the player models: anything after
  // its first line, which names the start-up stage and comes before any model.
  bool stop_at_first_word = false;
  std::vector<std::string> announced;
  hm::application::ModelPreparation preparation;
  Given() {
    preparation.cancelled = [this] {
      ++asked;
      return stop;
    };
    preparation.announce = [this](const char* message) {
      announced.emplace_back(message ? message : "(null)");
      note("announce", announced.back());
      if (stop_at_first_word && announced.size() > 1)
        stop = true;
    };
  }
};

Given* printing_for = nullptr;

// Everything the side prints through GLib, as it was handed to GLib.
void print_handler(const gchar* text) {
  note("printed", text ? text : "(null)");
  if (printing_for && printing_for->stop_at_first_word && text && std::strncmp(text, "Player models: ", 15) == 0)
    printing_for->stop = true;
  std::fputs(text ? text : "", stdout);
  std::fflush(stdout);
}

absl::Status prepare(YAML::Node pipeline, const fs::path& directory, Given& given) {
  printing_for = &given;
  const absl::Status status = hm::application::PrepareModels(pipeline, directory, given.preparation);
  printing_for = nullptr;
  note("status", status);
  note("asked", std::to_string(given.asked));
  note("announced", std::to_string(given.announced.size()));
  return status;
}

const char* const kDetector =
    "property:\n"
    "  onnx-file: ../models/detector.onnx\n"
    "  model-engine-file: ../models/detector.engine\n"
    "  batch-size: 1\n"
    "  gpu-id: 0\n"
    "  network-mode: 0\n";

const char* const kBf16Detector =
    "hstream-prebuilt-precision: bf16\n"
    "property:\n"
    "  onnx-file: ../models/absent.onnx\n"
    "  model-engine-file: detector_bf16.engine\n"
    "  batch-size: 1\n"
    "  gpu-id: 0\n";

YAML::Node detector_pipeline() {
  return YAML::Load("primary-gie: {enable: 1, config-file: detector.yaml}\n");
}

// A detector that has the two properties the device check reads, and is no element.
struct StandInDetector {
  GObject object;
  guint gpu_id;
  gboolean tensor_input;
};
struct StandInDetectorClass {
  GObjectClass parent_class;
};
G_DEFINE_TYPE(StandInDetector, stand_in_detector, G_TYPE_OBJECT)
void stand_in_detector_get(GObject* object, guint id, GValue* value, GParamSpec*) {
  const auto* self = reinterpret_cast<StandInDetector*>(object);
  if (id == 1)
    g_value_set_uint(value, self->gpu_id);
  else
    g_value_set_boolean(value, self->tensor_input);
}
void stand_in_detector_set(GObject* object, guint id, const GValue* value, GParamSpec*) {
  auto* self = reinterpret_cast<StandInDetector*>(object);
  if (id == 1)
    self->gpu_id = g_value_get_uint(value);
  else
    self->tensor_input = g_value_get_boolean(value);
}
void stand_in_detector_class_init(StandInDetectorClass* klass) {
  auto* object_class = G_OBJECT_CLASS(klass);
  object_class->get_property = stand_in_detector_get;
  object_class->set_property = stand_in_detector_set;
  const auto flags = static_cast<GParamFlags>(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS);
  g_object_class_install_property(object_class, 1, g_param_spec_uint("gpu-id", "device", "device", 0, 64, 0, flags));
  g_object_class_install_property(
      object_class, 2, g_param_spec_boolean("input-tensor-meta", "tensors", "tensors", FALSE, flags));
}
void stand_in_detector_init(StandInDetector*) {}

// The devices this program's check was asked for, in order, and the one it refuses.
std::vector<unsigned> devices_checked;
constexpr unsigned kRefusedDevice = 5;

// A context that says it has two recorded cameras and a stitcher, and holds no pipeline.
struct StandIn {
  std::unique_ptr<_AppCtx> app = std::make_unique<_AppCtx>();
  int element = 0;
  StandIn() {
    app->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled = TRUE;
    app->pipeline.hmstitcher_bin.elem_hmstitcher = reinterpret_cast<GstElement*>(&element);
  }
};

void note_sampler(const absl::StatusOr<std::unique_ptr<hm::application::FrameSampler>>& sampler) {
  note("status", sampler.status());
  note("sampler", sampler.ok() && *sampler ? "made" : "none");
}

// Two seconds of a recording and sixteen samples: a plan the sampler takes, and refuses the other way round.
constexpr uint64_t kDuration = 2000000000ULL;
constexpr size_t kCount = 16;

int run_case(const std::string& name, const fs::path& work) {
  transcript.open(work / "transcript");
  g_set_print_handler(print_handler);
  const fs::path configs = work / "configs";
  const fs::path cache = work / "tensorrt";
  const fs::path lock = cache / "engine-build.lock";
  fs::create_directories(configs);

  if (name == "nothing") {
    Given given;
    prepare(YAML::Load("{}"), configs, given);
    note("cache", fs::exists(cache) ? "made" : "none");
    hm::application::ReleasePreparedModels();
    note("released", "with nothing kept");
  } else if (name == "staged") {
    write_model(work / "models/detector.onnx");
    write_text(configs / "detector.yaml", kDetector);
    Given given;
    YAML::Node pipeline = detector_pipeline();
    const absl::Status status = prepare(pipeline, configs, given);
    const std::string file = pipeline["primary-gie"]["config-file"].as<std::string>();
    note("config-file", file);
    if (status.ok()) {
      const YAML::Node runtime = YAML::LoadFile(file);
      note("onnx-file", runtime["property"]["onnx-file"].as<std::string>());
      note("model-engine-file", runtime["property"]["model-engine-file"].as<std::string>());
    }
    note("lock after the preparation", lock_state(lock));
    hm::application::ReleasePreparedModels();
    note("lock after the release", lock_state(lock));
    hm::application::ReleasePreparedModels();
    note("lock after a second release", lock_state(lock));
  } else if (name == "staged-then-refused") {
    // The detector is prepared and the player models are then refused: the call fails with what its
    // first half kept.
    write_model(work / "models/detector.onnx");
    write_text(configs / "detector.yaml", kDetector);
    Given given;
    YAML::Node pipeline = detector_pipeline();
    pipeline["player-analytics"]["pose"]["enable"] = 1;
    pipeline["tracker"]["enable"] = 0;
    prepare(pipeline, configs, given);
    note("lock after the preparation", lock_state(lock));
    hm::application::ReleasePreparedModels();
    note("lock after the release", lock_state(lock));
  } else if (name == "missing-model") {
    // The player models would be refused too, with other words: the detector's refusal comes first and alone.
    write_text(configs / "detector.yaml", kDetector);
    Given given;
    YAML::Node pipeline = detector_pipeline();
    pipeline["player-analytics"]["pose"]["enable"] = 1;
    pipeline["tracker"]["enable"] = 0;
    prepare(pipeline, configs, given);
    note("config-file", pipeline["primary-gie"]["config-file"].as<std::string>());
    note("lock after the preparation", lock_state(lock));
  } else if (name == "player-refused") {
    Given given;
    prepare(YAML::Load("player-analytics: {pose: {enable: 1}}\ntracker: {enable: 0}\n"), configs, given);
  } else if (name == "tracks-live" || name == "tracks-recorded") {
    Given given;
    given.preparation.recorded_tracks = name == "tracks-recorded";
    prepare(YAML::Load("tracker: {enable: 1, reid-enable: 1}\n"), configs, given);
  } else if (name == "detector-cancelled") {
    write_text(configs / "detector.yaml", kBf16Detector);
    Given given;
    given.stop = true;
    prepare(detector_pipeline(), configs, given);
  } else if (name == "detector-progress") {
    write_text(configs / "detector.yaml", kBf16Detector);
    Given given;
    prepare(detector_pipeline(), configs, given);
    note("lock after the preparation", lock_state(lock));
  } else if (name == "player-cancelled") {
    Given given;
    given.stop = true;
    prepare(YAML::Load("tracker: {enable: 1}\nplayer-analytics: {pose: {enable: 1}}\n"), configs, given);
  } else if (name == "player-progress") {
    Given given;
    given.stop_at_first_word = true;
    prepare(YAML::Load("tracker: {enable: 1}\nplayer-analytics: {pose: {enable: 1}}\n"), configs, given);
  } else if (name == "sampler-no-pipeline") {
    note_sampler(hm::application::CreateFrameSampler(nullptr, "", work / "samples", kDuration, kCount, 1984, 736));
    note("output", fs::exists(work / "samples") ? "made" : "none");
  } else if (name == "sampler-plan") {
    // The same two numbers the other way round: sixteen nanoseconds and two thousand million samples.
    StandIn stand_in;
    note_sampler(
        hm::application::CreateFrameSampler(stand_in.app.get(), "", work / "samples", kCount, kDuration, 1984, 736));
    note("output", fs::exists(work / "samples") ? "made" : "none");
  } else if (name == "sampler-size") {
    StandIn stand_in;
    for (const auto& [width, height] :
         std::vector<std::pair<int, int>>{{15, 736}, {1984, 15}, {4097, 16}, {4096, 1025}}) {
      note("size", std::to_string(width) + "x" + std::to_string(height));
      note_sampler(
          hm::application::CreateFrameSampler(
              stand_in.app.get(), "", work / "samples", kDuration, kCount, width, height));
    }
    note("output", fs::exists(work / "samples") ? "made" : "none");
  } else if (name == "sampler-output-exists") {
    StandIn stand_in;
    fs::create_directories(work / "samples");
    note_sampler(
        hm::application::CreateFrameSampler(stand_in.app.get(), "", work / "samples", kDuration, kCount, 1984, 736));
  } else if (name == "sampler-no-game") {
    // The plan, the context, the size and the output are taken; the game, which is asked for last, is none.
    StandIn stand_in;
    note_sampler(
        hm::application::CreateFrameSampler(stand_in.app.get(), "", work / "samples", kDuration, kCount, 4096, 1024));
    note("output", fs::is_directory(work / "samples") ? "made" : "none");
  } else if (name == "benchmark") {
    // What a detection benchmark is asked to measure, and the record of what it runs.
    write_text(configs / "detector.yaml", kDetector);
    write_text(configs / "bf16.yaml", kBf16Detector);
    write_text(configs / "unknown.yaml", "property:\n  network-mode: 7\n");
    write_text(configs / "broken.yaml", "property: [\n");
    write_text(configs / "no-engine.yaml", "property:\n  network-mode: 0\n");
    const auto section = [](const std::string& file, bool tiled) {
      YAML::Node node;
      if (!file.empty())
        node["config-file"] = file;
      node["tiled-inference"]["enable"] = tiled ? 1 : 0;
      node["tiled-inference"]["overlap"] = 0.2;
      node["tiled-inference"]["merge-iou"] = 0.5;
      return node;
    };
    const auto selected = [&](const std::string& key, const YAML::Node& detector) {
      const auto answer = hm::application::SelectedBenchmarkDetector(detector, configs);
      if (answer.ok())
        note(key, "OK " + *answer);
      else
        note(key, answer.status());
    };
    selected("selected fp32", section("detector.yaml", false));
    selected("selected bf16 tiled", section("bf16.yaml", true));
    selected("selected no file", section("", false));
    selected("selected not a map", YAML::Load("[detector.yaml]"));
    // A word where the section should be: the reader throws when such a node is asked for a key, so this
    // is refused only because the section is asked first whether it is a map.
    selected("selected a word", YAML::Load("detector.yaml"));
    // A section read from a document that has none: the reader's answer for a key that is not there, which
    // refuses every question but whether it is there.
    const YAML::Node without_section = YAML::Load("tracker: {enable: 1}");
    selected("selected of a document without the section", without_section["primary-gie"]);
    YAML::Node listed = section("", false);
    listed["config-file"].push_back("detector.yaml");
    selected("selected a list of files", listed);
    selected("selected unknown precision", section("unknown.yaml", false));
    selected("selected unreadable", section("broken.yaml", false));
    selected("selected absent", section("absent.yaml", false));
    YAML::Node untiled;
    untiled["config-file"] = "detector.yaml";
    selected("selected without tiling", untiled);
    untiled["tiled-inference"] = 5;
    selected("selected with tiling that is no map", untiled);
    const std::string asked = "config=detector.yaml precision=fp32 tiled=0";
    note("record", hm::application::ReportDetectionBenchmark(section("detector.yaml", false), configs, asked));
    YAML::Node own = section("detector.yaml", false);
    own["model-engine-file"] = "/engines/own.engine";
    note("record of the section's engine", hm::application::ReportDetectionBenchmark(own, configs, "what was asked"));
    note(
        "record without an engine",
        hm::application::ReportDetectionBenchmark(section("no-engine.yaml", false), configs, asked));
    note("record unreadable", hm::application::ReportDetectionBenchmark(section("broken.yaml", false), configs, asked));
  } else if (name == "detector-device") {
    // The check of a detector's device before a first preroll, with this program's own check behind it.
    StandIn stand_in;
    _AppCtx& app = *stand_in.app;
    std::set<unsigned> checked;
    const auto ask = [&](const std::string& key) {
      const size_t before = devices_checked.size();
      const absl::Status status = hm::application::CheckDetectorDevice(app, checked);
      std::string devices;
      for (size_t index = before; index < devices_checked.size(); ++index)
        devices += (devices.empty() ? "" : ",") + std::to_string(devices_checked[index]);
      std::string passed;
      for (const unsigned device : checked)
        passed += (passed.empty() ? "" : ",") + std::to_string(device);
      note(
          key,
          absl::StatusCodeToString(status.code()) + " " + std::string(status.message()) + "| asked [" + devices +
              "] passed [" + passed + "]");
    };
    app.config.primary_gie_config.plugin_type = NV_DS_GIE_PLUGIN_INFER;
    ask("no detector");
    auto* detector = reinterpret_cast<StandInDetector*>(g_object_new(stand_in_detector_get_type(), nullptr));
    app.pipeline.common_elements.primary_gie_bin.primary_gie = reinterpret_cast<GstElement*>(detector);
    detector->gpu_id = 2;
    app.config.primary_gie_config.plugin_type = NV_DS_GIE_PLUGIN_INFER_SERVER;
    ask("another plugin");
    app.config.primary_gie_config.plugin_type = NV_DS_GIE_PLUGIN_INFER;
    detector->tensor_input = TRUE;
    ask("tensor input");
    detector->tensor_input = FALSE;
    ask("device 2");
    ask("device 2 again");
    detector->gpu_id = kRefusedDevice;
    ask("a device that fails");
    ask("a device that fails, again");
    detector->gpu_id = 0;
    ask("device 0");
    app.pipeline.common_elements.primary_gie_bin.primary_gie = nullptr;
    g_object_unref(detector);
  } else if (name == "verify-nothing") {
    note("status", hm::application::VerifyFrameSamples(work / "no-such-samples"));
  } else if (name == "verify-no-game") {
    write_text(work / "samples/samples.json", "{\"game\": \"\", \"generation\": \"g\", \"sources\": []}\n");
    note("status", hm::application::VerifyFrameSamples(work / "samples"));
  } else if (name == "verify-no-keys") {
    write_text(work / "samples/samples.json", "{\"schema\": 1}\n");
    note("status", hm::application::VerifyFrameSamples(work / "samples"));
  } else {
    std::cerr << "no case named " << name << '\n';
    return 2;
  }
  note("ended", name);
  return 0;
}

// The player models' builder, as far as the preparation asks it before it fetches a model.
int builder(int argc, char* argv[]) {
  bool runtime = false;
  for (int index = 1; index < argc; ++index)
    runtime = runtime || std::string(argv[index]) == "--runtime-info";
  if (!runtime) {
    std::cerr << "the test's builder is asked to build\n";
    return 42;
  }
  std::cout << "{\"tensorrt_version\":\"10.3.0\",\"tensorrt_build_version\":30,\"cuda_runtime_version\":12060,"
               "\"gpu_name\":\"Test GPU\",\"compute_capability\":\"8.7\"}\n";
  return 0;
}

// ---------------------------------------------------------------------------------------------
// The parent: the cases, and what is expected of each.

int failures = 0;
int children = 0;
int limits = 0;
fs::path root;
fs::path program;

std::string read_file(const fs::path& path) {
  std::ifstream file(path);
  std::stringstream text;
  text << file.rdbuf();
  return text.str();
}

struct Child {
  std::string name;
  int status = -1;
  bool ended = false;
  std::string out;
  std::string err;
  std::string transcript;
  fs::path work;
  bool printed = false;

  std::string shown() const {
    return "case " + name + "\n--- status " + std::to_string(status) + (ended ? "" : " (did not end)") +
        "\n--- transcript\n" + transcript + "--- standard output\n" + out + "--- standard error\n" + err + "---";
  }
  void expect(bool condition, const std::string& message) {
    if (condition)
      return;
    ++failures;
    std::cerr << "FAILED: " << name << ": " << message << '\n';
    if (!printed)
      std::cerr << shown() << '\n';
    printed = true;
  }
  // The values the transcript holds under `key`, in order.
  std::vector<std::string> values(const std::string& key) const {
    std::vector<std::string> found;
    std::stringstream stream(transcript);
    const std::string prefix = key + ": ";
    for (std::string line; std::getline(stream, line);)
      if (line.rfind(prefix, 0) == 0)
        found.push_back(line.substr(prefix.size()));
    return found;
  }
  // The one value under `key`; a failed expectation, and nothing, where there is none or more than one.
  std::string value(const std::string& key) {
    const std::vector<std::string> found = values(key);
    expect(
        found.size() == 1, "the transcript holds \"" + key + "\" once, and holds it " + std::to_string(found.size()));
    return found.size() == 1 ? found[0] : std::string();
  }
  void expect_value(const std::string& key, const std::string& wanted, const std::string& message) {
    const std::string got = value(key);
    expect(got == wanted, message + "\n  " + key + "\n  got    " + got + "\n  wanted " + wanted);
  }
  void expect_like(const std::string& key, const std::string& pattern, const std::string& message) {
    const std::string got = value(key);
    expect(
        std::regex_match(got, std::regex(pattern)),
        message + "\n  " + key + "\n  got    " + got + "\n  like   " + pattern);
  }
};

const int kChildSeconds = 30;

// `text` as a regular expression that matches it and nothing else.
std::string escaped(const std::string& text) {
  std::string pattern;
  for (const char c : text) {
    if (std::strchr("\\^$.|?*+()[]{}", c))
      pattern += '\\';
    pattern += c;
  }
  return pattern;
}

Child run(
    const std::string& name,
    const std::vector<std::pair<const char*, std::optional<std::string>>>& environment = {},
    const std::string& directory = {}) {
  Child child;
  child.name = directory.empty() ? name : directory;
  child.work = root / child.name;
  fs::create_directories(child.work / "home");
  fs::create_directories(child.work / "tmp");
  ++children;
  std::cout.flush();
  std::cerr.flush();
  const pid_t process = fork();
  if (process == 0) {
    for (const char* variable : {"HSTREAM_UI_PARENT_PID", "CUDA_VISIBLE_DEVICES"})
      unsetenv(variable);
    setenv("HOME", (child.work / "home").c_str(), 1);
    setenv("TMPDIR", (child.work / "tmp").c_str(), 1);
    setenv("XDG_CONFIG_HOME", (child.work / "xdg-config").c_str(), 1);
    setenv("XDG_STATE_HOME", (child.work / "xdg-state").c_str(), 1);
    setenv("XDG_CACHE_HOME", (child.work / "xdg-cache").c_str(), 1);
    setenv("CUDA_CACHE_PATH", (child.work / "cuda-cache").c_str(), 1);
    setenv("HSTREAM_TENSORRT_CACHE_DIR", (child.work / "tensorrt").c_str(), 1);
    setenv("HTTP_PROXY", "http://127.0.0.1:1", 1);
    setenv("HTTPS_PROXY", "http://127.0.0.1:1", 1);
    for (const auto& [variable, value] : environment) {
      if (value)
        setenv(variable, value->c_str(), 1);
      else
        unsetenv(variable);
    }
    if (!std::freopen((child.work / "out").c_str(), "w", stdout) ||
        !std::freopen((child.work / "err").c_str(), "w", stderr) || !std::freopen("/dev/null", "r", stdin))
      _exit(125);
    execl(program.c_str(), program.c_str(), "--case", name.c_str(), child.work.c_str(), static_cast<char*>(nullptr));
    _exit(127);
  }
  int status = 0;
  const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(kChildSeconds);
  for (;;) {
    const pid_t waited = process > 0 ? waitpid(process, &status, WNOHANG) : -1;
    if (waited == process) {
      child.ended = true;
      break;
    }
    if (waited < 0 && errno != EINTR)
      break;
    if (std::chrono::steady_clock::now() > limit) {
      kill(process, SIGKILL);
      waitpid(process, &status, 0);
      break;
    }
    usleep(2000);
  }
  if (child.ended && WIFEXITED(status))
    child.status = WEXITSTATUS(status);
  child.out = read_file(child.work / "out");
  child.err = read_file(child.work / "err");
  child.transcript = read_file(child.work / "transcript");
  if (!child.ended) {
    child.expect(false, "the case ends within " + std::to_string(kChildSeconds) + " s");
    if (++limits >= 2) {
      // Every case after these would wait as long: the test ends here.
      std::cout << "FAILED: " << children << " cases started, two of which did not end\n";
      std::exit(1);
    }
    return child;
  }
  child.expect(child.status == 0, "the case's process ends with status 0");
  child.expect_value("ended", name, "the case runs to its end");
  return child;
}

const char* const kNoDevices = "";

// The preparation's first line, which begins the start-up stage a desktop shows.
const char* const kStage = "Preparing TensorRT models and engine caches";

void test_nothing() {
  Child child = run("nothing");
  child.expect_value("status", "OK ", "a pipeline that names no model is prepared");
  child.expect_value("announce", kStage, "the stage's line is announced whatever the pipeline names");
  child.expect_value("announced", "1", "and nothing else is said of it");
  child.expect_value("cache", "none", "and no cache is made for it");
  child.expect(
      child.out.find("TensorRT") == std::string::npos && child.out.find("Player models") == std::string::npos &&
          child.values("printed").empty(),
      "nothing is printed of a model");
  child.expect_value("released", "with nothing kept", "a release with nothing kept returns");
}

void expect_name_refused(Child& child, const std::string& what) {
  child.expect_like(
      "status", "FAILED_PRECONDITION Cannot identify CUDA GPU 0: .*", what + ": the device's name is refused");
  child.expect_value("config-file", "detector.yaml", what + ": the pipeline keeps the file it named");
  child.expect(child.value("lock after the preparation") != "held", what + ": no lock is kept");
  child.expect(child.out.find("TensorRT engine cache") == std::string::npos, what + ": no engine is named");
}

void test_staged(const absl::StatusOr<std::string>& device) {
  Child none = run("staged", {{"CUDA_VISIBLE_DEVICES", kNoDevices}}, "staged-no-device");
  expect_name_refused(none, "with CUDA told to use no device");

  Child child = run("staged");
  if (!device.ok()) {
    expect_name_refused(child, "on a host without a CUDA device");
    return;
  }
  const std::string name = escaped(*device);
  const std::string directory = escaped((child.work / "tensorrt").string()) + "/[0-9a-f]{16}-[0-9a-f]{16}-" + name;
  child.expect_value("status", "OK ", "a detector whose model is there is prepared");
  child.expect_like(
      "config-file",
      directory + "/detector\\.[0-9a-f]{64}\\.runtime\\.yaml",
      "the pipeline names the runtime inference file, in the cache, in a directory that carries device 0's name");
  child.expect_like(
      "onnx-file", directory + "/detector_" + name + "\\.onnx", "which names the staged model, with the device's name");
  child.expect_like(
      "model-engine-file",
      directory + "/detector_" + name + "\\.onnx_b1_gpu0_fp32\\.engine",
      "and the engine DeepStream derives from it");
  const std::string engine = child.value("model-engine-file");
  child.expect(
      child.out.find("TensorRT engine cache miss: \"" + engine + "\"\n") != std::string::npos,
      "the engine that is not there yet is named once on standard output");
  child.expect(fs::is_regular_file(child.value("onnx-file")), "the staged model is a file");
  child.expect_value("lock after the preparation", "held", "the cache's lock is kept after the preparation");
  child.expect_value("lock after the release", "free", "and let go by the release");
  child.expect_value("lock after a second release", "free", "and a second release changes nothing");
  child.expect_value("announce", kStage, "the stage's line is announced before the detector is prepared");
  child.expect_value("announced", "1", "and nothing else is announced for a detector");
  child.expect(child.values("printed").empty(), "and nothing is printed through GLib");

  Child refused = run("staged-then-refused");
  refused.expect_value(
      "status",
      "FAILED_PRECONDITION Player analytics and ReID require pipeline.tracker.enable=1",
      "with a detector prepared, the player models are looked at next and their refusal is the call's");
  refused.expect(
      refused.out.find("TensorRT engine cache miss: \"") != std::string::npos,
      "after the detector's engine was named");
  refused.expect_value("lock after the preparation", "held", "the call that failed kept the detector's lock");
  refused.expect_value("lock after the release", "free", "and the release lets it go");
}

void test_missing_model() {
  Child child = run("missing-model");
  child.expect_value(
      "status",
      "NOT_FOUND Configured ONNX model does not exist: " + (child.work / "models/detector.onnx").string(),
      "a detector whose model is not there ends the preparation, before the player models are looked at");
  child.expect_value("config-file", "detector.yaml", "the pipeline keeps the file it named");
  child.expect(child.value("lock after the preparation") != "held", "no lock is kept");
}

void test_player_refused() {
  Child child = run("player-refused");
  child.expect_value(
      "status",
      "FAILED_PRECONDITION Player analytics and ReID require pipeline.tracker.enable=1",
      "with no detector to prepare, the player models are looked at and their refusal is the call's");
}

void test_tracks() {
  Child live = run("tracks-live");
  live.expect_value(
      "status",
      "FAILED_PRECONDITION ReID requires the NVIDIA native multiobject tracker library",
      "a launch that tracks by itself has its appearance model looked at");
  Child recorded = run("tracks-recorded");
  recorded.expect_value("status", "OK ", "a launch that replays recorded tracks prepares no appearance model");
  recorded.expect_value("asked", "0", "and asks nothing");
}

void test_cancelled() {
  Child detector = run("detector-cancelled");
  detector.expect_value(
      "status", "CANCELLED BF16 engine preparation cancelled", "a launch told to stop ends a detector's preparation");
  detector.expect(detector.value("asked") != "0", "which asked whether to stop");
  Child player = run("player-cancelled");
  player.expect_value(
      "status",
      "CANCELLED Player model preparation cancelled",
      "a launch told to stop ends the player models' preparation");
  player.expect(player.value("asked") != "0", "which asked whether to stop");
}

void test_detector_progress() {
  // With CUDA told to use no device the engine's validation ends at the device, on any host.
  Child child = run("detector-progress", {{"CUDA_VISIBLE_DEVICES", kNoDevices}});
  std::error_code error;
  const std::string engine = (fs::weakly_canonical(child.work / "configs", error) / "detector_bf16.engine").string();
  child.expect_value(
      "status",
      "NOT_FOUND Selected BF16 source has no cached identity",
      "a BF16 detector without its source is refused");
  const std::vector<std::string> printed = child.values("printed");
  const std::string prefix = "Preparing selected BF16 detector engine: " + engine + " (";
  child.expect(
      printed.size() == 1 && printed[0].rfind(prefix, 0) == 0 && printed[0].size() > prefix.size() + 3 &&
          printed[0].compare(printed[0].size() - 3, 3, ")\\n") == 0,
      "what the detector's preparation says is printed once, as it was said and with a line end\n  wanted " + prefix +
          "...)\\n\n  got    " + (printed.empty() ? std::string("nothing") : printed[0]));
  child.expect_value("announce", kStage, "and only the stage's own line is announced as a start-up stage");
  child.expect_value("announced", "1", "once");
  child.expect(child.value("lock after the preparation") != "held", "no lock is kept after the refusal");
}

void test_player_progress() {
  const hm::player_analytics::CatalogModel* model =
      hm::player_analytics::FindModel("pose", hm::player_analytics::DefaultModelId("pose"));
  if (!model) {
    ++failures;
    std::cerr << "FAILED: the catalog has a default pose model\n";
    return;
  }
  const std::string word = std::string("Downloading ") + model->label;
  // On the console: a line of the player models, and nothing announced.
  Child console = run("player-progress");
  console.expect_value("status", "CANCELLED Asset preparation cancelled", "the fetch is cancelled before it starts");
  console.expect_value("announce", kStage, "without a desktop only the stage's line is announced");
  console.expect_value("announced", "1", "once");
  const std::vector<std::string> printed = console.values("printed");
  console.expect(
      printed.size() == 1 && printed[0] == "Player models: " + word + "\\n",
      "without a desktop the player models' word is one line of standard output\n  wanted Player models: " + word +
          "\\n\n  got    " + (printed.empty() ? std::string("nothing") : printed[0]));
  console.expect(
      fs::is_directory(console.work / "home/.hstream/player-models/bundles"),
      "the player models' cache is the launch's home's");
  // Under a desktop: announced as the start-up stage, and no line.
  Child desktop = run("player-progress", {{"HSTREAM_UI_PARENT_PID", std::string("1")}}, "player-progress-desktop");
  desktop.expect_value("status", "CANCELLED Asset preparation cancelled", "the fetch is cancelled before it starts");
  desktop.expect(
      desktop.values("announce") == std::vector<std::string>{kStage, word},
      "under a desktop the stage's line and then the player models' word are announced");
  desktop.expect_value("announced", "2", "each once");
  desktop.expect(desktop.values("printed").empty(), "and no line is printed");
}

void expect_no_sampler(Child& child, const std::string& status, const std::string& message) {
  child.expect_value("status", status, message);
  child.expect_value("sampler", "none", "and no sampler is made");
}

void test_sampler() {
  const std::string unfit =
      "FAILED_PRECONDITION INT8 sampling: requires two recorded cameras, completed stitching and at most 4 megapixel "
      "detector input";
  Child bare = run("sampler-no-pipeline");
  expect_no_sampler(bare, unfit, "without a pipeline a plan that is taken leads to the refusal of the pipeline");
  bare.expect_value("output", "none", "and no output is made");

  Child plan = run("sampler-plan");
  expect_no_sampler(
      plan,
      "INVALID_ARGUMENT INT8 sampling requires 16..256 frames and a recording between 0.1s per sample and 24h",
      "the duration and the count the other way round are refused as a plan");
  plan.expect_value("output", "none", "and no output is made");

  Child size = run("sampler-size");
  const std::vector<std::string> statuses = size.values("status");
  size.expect(statuses.size() == 4, "four sizes are tried");
  for (const std::string& status : statuses)
    size.expect(
        status == unfit, "a size outside 16 to 4096 a side or over four megapixels is refused\n  got " + status);
  size.expect_value("output", "none", "and no output is made");

  Child exists = run("sampler-output-exists");
  expect_no_sampler(
      exists,
      "FAILED_PRECONDITION INT8 sampling: sample output must be a new directory",
      "an output that is there is refused");

  Child game = run("sampler-no-game");
  expect_no_sampler(
      game,
      "INVALID_ARGUMENT A game directory is required",
      "with a plan, a pipeline, the largest size and a new output, the game that is none is refused");
  game.expect_value("output", "made", "after the output was made");
}

void test_verify() {
  Child nothing = run("verify-nothing");
  nothing.expect_like(
      "status", "FAILED_PRECONDITION INT8 sampling: .+", "a directory without its manifest is refused as a sampling");
  Child game = run("verify-no-game");
  game.expect_value(
      "status",
      "INVALID_ARGUMENT A game directory is required",
      "a manifest whose game is none is refused by the game");
  Child keys = run("verify-no-keys");
  keys.expect_like(
      "status", "FAILED_PRECONDITION INT8 sampling: .+", "a manifest without its keys is refused as a sampling");
}

void test_benchmark() {
  Child child = run("benchmark");
  child.expect_value(
      "selected fp32",
      "OK config=detector.yaml precision=fp32 tiled=0",
      "what is asked is the inference file's name, its precision and whether two tiles are on");
  child.expect_value(
      "selected bf16 tiled", "OK config=bf16.yaml precision=bf16 tiled=1", "a declared precision and tiling are said");
  const std::string no_file = "INVALID_ARGUMENT The detection benchmark requires pipeline.primary-gie.config-file";
  child.expect_value("selected no file", no_file, "a section that names no inference file is refused");
  child.expect_value("selected not a map", no_file, "and one that is no map");
  child.expect_value("selected a word", no_file, "and one that is a word, which is never asked for a key");
  child.expect_value(
      "selected of a document without the section", no_file, "and the section of a document that has none");
  child.expect_value("selected a list of files", no_file, "and one whose file is a list");
  child.expect_like(
      "selected unknown precision",
      "INVALID_ARGUMENT Cannot tell the detector precision of .*/configs/unknown\\.yaml",
      "a network mode nobody knows is refused by the file's name");
  child.expect_like(
      "selected unreadable",
      "INVALID_ARGUMENT Cannot read .*/configs/broken\\.yaml: .+",
      "a file that is no YAML is refused by its name and the reader's words");
  child.expect_like(
      "selected absent",
      "INVALID_ARGUMENT Cannot read .*/configs/absent\\.yaml: .+",
      "and so is a file that is not there");
  child.expect_like(
      "selected without tiling",
      "INVALID_ARGUMENT Invalid tiled-inference configuration: .*tiled-inference.*",
      "a section without its tiling settings is refused in the settings' reader's words");
  child.expect_value(
      "selected with tiling that is no map",
      "INVALID_ARGUMENT Missing tiled-inference configuration from baseline",
      "and so is one whose tiling settings are no map");
  child.expect_value("record", "OK ", "the record of a prepared detector is printed");
  child.expect_value("record of the section's engine", "OK ", "and of one whose section names the engine");
  child.expect_like(
      "record without an engine",
      "FAILED_PRECONDITION The prepared detector names no engine: .*/configs/no-engine\\.yaml",
      "a prepared detector that names no engine is refused by its file");
  child.expect_like(
      "record unreadable",
      "INVALID_ARGUMENT Cannot read the prepared detector configuration: .+",
      "and one that cannot be read by the reader's words");
  const std::vector<std::string> printed = child.values("printed");
  const std::string record = "HSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists ";
  const std::string asked = "config=detector.yaml precision=fp32 tiled=0";
  child.expect(
      printed.size() == 2 && printed[0] == record + asked + " sink=fake engine=../models/detector.engine\\n" &&
          printed[1] == record + "what was asked sink=fake engine=/engines/own.engine\\n",
      "two records, each one line: the backend, the source, what was asked as it was given, the sink, and the engine "
      "the section names or else the file\n  got " +
          std::to_string(printed.size()) + (printed.empty() ? std::string() : ": " + printed[0]));
}

void test_detector_device() {
  Child child = run("detector-device");
  child.expect_value("no detector", "OK | asked [] passed []", "a pipeline without a detector is not checked");
  child.expect_value("another plugin", "OK | asked [] passed []", "nor one whose detector is another plugin's");
  child.expect_value("tensor input", "OK | asked [] passed []", "nor a detector that is handed tensors");
  child.expect_value("device 2", "OK | asked [2] passed [2]", "a detector's device is checked and remembered");
  child.expect_value("device 2 again", "OK | asked [] passed [2]", "and not checked a second time");
  const std::string refused = "FAILED_PRECONDITION this program's check refuses device 5| asked [5] passed [2]";
  child.expect_value("a device that fails", refused, "a check that fails is the call's error and adds no device");
  child.expect_value("a device that fails, again", refused, "so the device is checked again the next time");
  child.expect_value("device 0", "OK | asked [0] passed [0,2]", "and another device is checked beside the first");
}

// A tree like a build's, with this program and, under the builder's name, this program again.
bool make_tree() {
  std::error_code error;
  const fs::path self = fs::read_symlink("/proc/self/exe", error);
  if (error || self.empty()) {
    std::cerr << "cannot name this program: " << error.message() << '\n';
    return false;
  }
  // .../bin/src/apps/hstream-cli/<this program>: the build's libraries are beside `bin`'s own entries.
  const fs::path bin = self.parent_path().parent_path().parent_path().parent_path();
  const fs::path tree_bin = root / "tree/out/bin";
  const fs::path directory = tree_bin / "src/apps/hstream-cli";
  fs::create_directories(directory, error);
  program = directory / "model_preparation_test";
  fs::copy_file(self, program, error);
  if (error) {
    std::cerr << "cannot copy this program: " << error.message() << '\n';
    return false;
  }
  fs::copy_file(self, directory / "player-model-builder", error);
  if (error) {
    std::cerr << "cannot copy this program as the builder: " << error.message() << '\n';
    return false;
  }
  for (const auto& entry : fs::directory_iterator(bin, error)) {
    const std::string name = entry.path().filename().string();
    if (name.rfind("_solib_", 0) == 0)
      fs::create_directory_symlink(entry.path(), tree_bin / name, error);
  }
  return true;
}

} // namespace

// This program's own check of a detector's preprocessing, in place of NVIDIA's, which asks the device:
// it writes down the device it was asked for and refuses one of them. The side under test is this
// program's own object, so its call comes here.
absl::Status hm::pipeline::CheckDetectorPreprocessing(unsigned gpu_id) {
  devices_checked.push_back(gpu_id);
  if (gpu_id == kRefusedDevice)
    return absl::FailedPreconditionError("this program's check refuses device 5");
  return absl::OkStatus();
}

int main(int argc, char* argv[]) {
  const std::string invoked = fs::path(argc ? argv[0] : "").filename().string();
  if (invoked == "player-model-builder")
    return builder(argc, argv);
  if (argc == 4 && std::string(argv[1]) == "--case")
    return run_case(argv[2], argv[3]);

  const char* directory = std::getenv("TEST_TMPDIR");
  root = fs::path(directory && *directory ? directory : "/tmp") / ("model-preparation-" + std::to_string(getpid()));
  fs::create_directories(root / "home");
  // Before this program's own question to CUDA.
  setenv("HOME", (root / "home").c_str(), 1);
  setenv("CUDA_CACHE_PATH", (root / "cuda-cache").c_str(), 1);
  if (!make_tree())
    return 2;

  // What this host's device 0 is called, asked as the preparation asks it.
  const auto device = hm::inference::TensorRtGpuName(0);
  std::cout << "device 0: " << (device.ok() ? *device : std::string(device.status().message())) << '\n';

  test_nothing();
  test_staged(device);
  test_missing_model();
  test_player_refused();
  test_tracks();
  test_cancelled();
  test_detector_progress();
  test_player_progress();
  test_sampler();
  test_verify();
  test_benchmark();
  test_detector_device();

  std::error_code ignored;
  fs::remove_all(root, ignored);
  if (failures) {
    std::cerr << failures << " checks failed in " << children << " cases\n";
    return 1;
  }
  std::cout << "model preparation: " << children << " cases answered as expected\n";
  return 0;
}
