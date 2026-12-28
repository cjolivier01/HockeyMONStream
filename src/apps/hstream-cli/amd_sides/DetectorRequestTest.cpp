// The detector's request (DetectorRequest.h): what each of its two readings takes from a `primary-gie`
// section, what it passes over and what it refuses, in the words spelled out here; that the document's
// reading and the reading of the application's own parse of that document give one request once model
// preparation has written its file into the document; and what the detector is compiled from.
// No GPU is needed and no element is made: sections and inference files are this test's own.
// docs/gpu-backend-one-application-plan.md, unit 25.
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"

namespace {
namespace fs = std::filesystem;
using hm::application::amd::DetectorRequest;
using hm::application::amd::DetectorRequestOfConfig;
using hm::application::amd::DetectorRequestOfSection;
using hm::application::amd::ReadDetectorInference;
using hm::application::amd::WritePreparedDetector;

int failures = 0;
int checked = 0;

void Expect(bool condition, const std::string& what) {
  ++checked;
  if (!condition) {
    ++failures;
    std::cout << "FAILED: " << what << std::endl;
  }
}

void Write(const fs::path& file, const std::string& text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

// A section as the launch's resolved document holds it for the reference game, with `more` after it.
YAML::Node Section(const std::string& more = "") {
  return YAML::Load(
      "enable: 1\n"
      "gpu-id: 0\n"
      "batch-size: 2\n"
      "bbox-border-color0: 1;0;0;1\n"
      "interval: 0\n"
      "gie-unique-id: 1\n"
      "nvbuf-memory-type: 0\n"
      "config-file: detector.yaml\n"
      "tiled-inference: {enable: 0, overlap: 0.2, merge-iou: 0.5}\n" +
      more);
}

// A section that names the inference file and nothing else, with `more` after it.
YAML::Node Bare(const std::string& more = "") {
  return YAML::Load("config-file: detector.yaml\n" + more);
}

std::string Words(const char* function, const char* what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")";
}

bool Is(const absl::Status& status, absl::StatusCode code, const std::string& message) {
  return status.code() == code && status.message() == message;
}

std::string Told(const DetectorRequest& request) {
  return request.inference_file.string() + " interval " + (request.interval ? std::to_string(*request.interval) : "-") +
      " component " + (request.component ? std::to_string(*request.component) : "-") + " tiling " +
      (request.tiling ? std::to_string(request.tiling->overlap) + "/" + std::to_string(request.tiling->merge_iou)
                      : "-") +
      " device " + std::to_string(request.device);
}

// The application's own parse of a section, as it parses the document after model preparation.
bool Parse(const YAML::Node& section, const fs::path& directory, NvDsGieConfig* config) {
  *config = NvDsGieConfig{};
  return parse_gie_yaml(config, "primary-gie", section, directory.string()) != FALSE;
}

// What the document's reading takes from a section.
void TestSection(const fs::path& directory) {
  const fs::path file = fs::canonical(directory / "detector.yaml");
  {
    const auto request = DetectorRequestOfSection(Section(), directory);
    Expect(request.ok(), "the reference section is read: " + request.status().ToString());
    if (request.ok())
      Expect(
          request->inference_file == file && request->interval == std::optional<int>(0) &&
              request->component == std::optional<int>(1) && !request->tiling && request->device == 0,
          "the reference section's request: " + Told(*request));
  }
  {
    const auto request = DetectorRequestOfSection(Bare(), directory);
    Expect(
        request.ok() && request->inference_file == file && !request->interval && !request->component &&
            !request->tiling && request->device == 0,
        "a section that names its file alone leaves the file's interval and component and has no tiling");
  }
  {
    const auto request = DetectorRequestOfSection(
        Bare("interval: 3\ngie-unique-id: 7\ngpu-id: 2\ntiled-inference: {enable: 1, overlap: 0.3, merge-iou: 0.6}\n"),
        directory);
    Expect(request.ok(), "a section with every setting is read: " + request.status().ToString());
    if (request.ok())
      Expect(
          request->interval == std::optional<int>(3) && request->component == std::optional<int>(7) &&
              request->device == 2 && request->tiling && request->tiling->overlap == 0.3 &&
              request->tiling->merge_iou == 0.6f,
          "the interval, the component, the device and the tiling are the section's: " + Told(*request));
  }
  // The file's name, by the seams' rule, and then by the file system's.
  Write(directory / "home/models/named.yaml", "property: {}\n");
  fs::create_directories(directory / "elsewhere");
  fs::create_symlink(directory / "home/models/named.yaml", directory / "elsewhere/link.yaml");
  setenv("HOME", (directory / "home").c_str(), 1);
  const fs::path named = fs::canonical(directory / "home/models/named.yaml");
  for (const std::string& name :
       {std::string("$HOME/models/named.yaml"),
        std::string("${HOME}/models/named.yaml"),
        std::string("~/models/named.yaml"),
        std::string("home/models/../models/named.yaml"),
        std::string("elsewhere/link.yaml"),
        (directory / "home/models/named.yaml").string()}) {
    const auto request = DetectorRequestOfSection(YAML::Load("config-file: " + name + "\n"), directory);
    Expect(
        request.ok() && request->inference_file == named,
        "the file named " + name + " is " + (request.ok() ? request->inference_file.string() : "not read"));
  }
  // What only NVIDIA means is passed over, set or not, and so is the section's own switch: whether a
  // section runs is its caller's to read.
  {
    const auto plain = DetectorRequestOfSection(Bare("interval: 0\ngie-unique-id: 1\n"), directory);
    const auto more = DetectorRequestOfSection(
        Bare(
            "interval: 0\ngie-unique-id: 1\nmodel-engine-file: nowhere.engine\nlabelfile-path: nowhere.txt\n"
            "batch-size: 9\nnvbuf-memory-type: 3\nbbox-bg-color0: 0;0;0;1\nbbox-border-color0: 1;0;0;1\n"
            "workspace-size: 64\noperate-on-gie-id: 4\nenable: 0\n"),
        directory);
    Expect(
        plain.ok() && more.ok() && *plain == *more,
        "an engine, labels, a batch size, a memory type, colours and the section's switch change nothing");
  }
  // What the section turns off is not refused.
  {
    const auto request = DetectorRequestOfSection(
        Bare("plugin-type: 0\ninput-tensor-meta: 0\nprocessing-width: 0\nprocessing-height: 0\n"), directory);
    Expect(request.ok(), "a section that names each unsupported thing as off is read");
  }
}

// What each reading refuses, and in which order.
void TestRefusals(const fs::path& directory) {
  const char* preparation = "hm::application::PrepareModels";
  const char* builder = "create_primary_gie_bin";
  const char* server = "a detector on an inference server (plugin-type)";
  const char* tensor = "a detector that is handed its input as a tensor (input-tensor-meta)";
  const char* own_size = "a detector that reads at a size of its own (processing-width, processing-height)";
  const char* raw_output = "writing a detector's raw output to files (infer-raw-output-dir)";
  const std::vector<std::pair<std::string, const char*>> sections = {
      {"plugin-type: 1\n", server},
      {"input-tensor-meta: 1\n", tensor},
      {"processing-width: 1312\n", own_size},
      {"processing-height: 480\n", own_size},
      {"processing-width: 1312\nprocessing-height: 480\n", own_size},
      {"infer-raw-output-dir: out\n", raw_output},
      // The first of several, in the order the words are listed.
      {"plugin-type: 1\ninput-tensor-meta: 1\nprocessing-width: 8\ninfer-raw-output-dir: out\n", server},
      {"input-tensor-meta: 1\nprocessing-width: 8\ninfer-raw-output-dir: out\n", tensor},
      {"processing-height: 8\ninfer-raw-output-dir: out\n", own_size},
  };
  for (const auto& [text, what] : sections) {
    const auto request = DetectorRequestOfSection(Bare(text), directory);
    Expect(
        Is(request.status(), absl::StatusCode::kUnimplemented, Words(preparation, what)),
        "the section with " + text + " is refused: " + request.status().ToString());
  }
  NvDsGieConfig config{};
  const std::string file = (directory / "detector.yaml").string();
  const auto fresh = [&] {
    config = NvDsGieConfig{};
    config.config_file_path = const_cast<gchar*>(file.c_str());
  };
  const auto refused = [&](const char* what, const std::string& member) {
    const auto request = DetectorRequestOfConfig(config);
    Expect(
        Is(request.status(), absl::StatusCode::kUnimplemented, Words(builder, what)),
        "the configuration with " + member + " is refused: " + request.status().ToString());
  };
  fresh();
  Expect(DetectorRequestOfConfig(config).ok(), "a configuration that names its file alone is read");
  fresh();
  config.plugin_type = NV_DS_GIE_PLUGIN_INFER_SERVER;
  refused(server, "plugin_type");
  fresh();
  config.input_tensor_meta = TRUE;
  refused(tensor, "input_tensor_meta");
  fresh();
  config.processing_width = 1312;
  refused(own_size, "processing_width");
  fresh();
  config.processing_height = 480;
  refused(own_size, "processing_height");
  fresh();
  gchar directory_name[] = "out";
  config.raw_output_directory = directory_name;
  refused(raw_output, "raw_output_directory");
  config.processing_height = 8;
  refused(own_size, "raw_output_directory and processing_height");
  config.input_tensor_meta = TRUE;
  refused(tensor, "raw_output_directory, processing_height and input_tensor_meta");
  config.plugin_type = NV_DS_GIE_PLUGIN_INFER_SERVER;
  refused(server, "all four");
}

// What neither reading can read.
void TestUnread(const fs::path& directory) {
  const std::vector<std::pair<std::string, std::string>> sections = {
      {"interval: -1\n", "pipeline.primary-gie.interval must not be negative"},
      {"interval: soon\n", "pipeline.primary-gie.interval is not a whole number"},
      {"interval: 1.5\n", "pipeline.primary-gie.interval is not a whole number"},
      {"interval: ~\n", "pipeline.primary-gie.interval is not a whole number"},
      {"gie-unique-id: -2\n", "pipeline.primary-gie.gie-unique-id must not be negative"},
      {"gie-unique-id: one\n", "pipeline.primary-gie.gie-unique-id is not a whole number"},
      {"gpu-id: -1\n", "pipeline.primary-gie.gpu-id must not be negative"},
      {"gpu-id: first\n", "pipeline.primary-gie.gpu-id is not a whole number"},
      {"plugin-type: nvinfer\n", "pipeline.primary-gie.plugin-type is not a whole number"},
      {"plugin-type: -1\n", "pipeline.primary-gie.plugin-type must not be negative"},
      {"input-tensor-meta: yes\n", "pipeline.primary-gie.input-tensor-meta is not a whole number"},
      {"processing-width: wide\n", "pipeline.primary-gie.processing-width is not a whole number"},
      {"processing-height: -4\n", "pipeline.primary-gie.processing-height must not be negative"},
      // The first that cannot be read, in the order they are read; and before anything is refused.
      {"gpu-id: first\ninterval: -1\n", "pipeline.primary-gie.interval must not be negative"},
      {"interval: -1\nplugin-type: nvinfer\n", "pipeline.primary-gie.plugin-type is not a whole number"},
      {"plugin-type: 1\ngie-unique-id: one\n", "pipeline.primary-gie.gie-unique-id is not a whole number"},
  };
  for (const auto& [text, message] : sections) {
    const auto request = DetectorRequestOfSection(Bare(text), directory);
    Expect(
        Is(request.status(), absl::StatusCode::kInvalidArgument, message),
        "the section with " + text + " cannot be read: " + request.status().ToString());
  }
  for (const char* text : {"detector.yaml", "[1, 2]", "~"}) {
    const auto request = DetectorRequestOfSection(YAML::Load(text), directory);
    Expect(
        Is(request.status(), absl::StatusCode::kInvalidArgument, "pipeline.primary-gie is not a map"),
        std::string("a section that is ") + text + " is no map: " + request.status().ToString());
  }
  const std::string no_file = "pipeline.primary-gie.config-file names no inference file";
  for (const char* text : {"interval: 0\n", "config-file: ''\n", "config-file: {a: b}\n", "config-file: ~\n"}) {
    const auto request = DetectorRequestOfSection(YAML::Load(text), directory);
    Expect(
        Is(request.status(), absl::StatusCode::kInvalidArgument, no_file),
        std::string("the section ") + text + " names no file: " + request.status().ToString());
  }
  {
    const auto request = DetectorRequestOfSection(YAML::Load("config-file: absent.yaml\n"), directory);
    const std::string begins = "The detector's inference file " + (directory / "absent.yaml").string() + ": ";
    Expect(
        request.status().code() == absl::StatusCode::kNotFound && request.status().message().rfind(begins, 0) == 0 &&
            request.status().message().size() > begins.size(),
        "a file that is not there is named: " + request.status().ToString());
  }
  // Tiling, read by the reader the application's parser and the AMD launcher read it with.
  {
    const auto wide =
        DetectorRequestOfSection(Bare("tiled-inference: {enable: 1, overlap: 1.5, merge-iou: 0.5}\n"), directory);
    Expect(
        Is(wide.status(),
           absl::StatusCode::kInvalidArgument,
           "Tiled inference requires overlap in [0,1) and merge-iou in (0,1]"),
        "an overlap of the whole tile is the tiling reader's refusal: " + wide.status().ToString());
    const auto unknown = DetectorRequestOfSection(
        Bare("tiled-inference: {enable: 1, overlap: 0.2, merge-iou: 0.5, rows: 2}\n"), directory);
    Expect(
        Is(unknown.status(), absl::StatusCode::kInvalidArgument, "Unknown tiled-inference setting: rows"),
        "a tiling key nobody knows is the tiling reader's refusal: " + unknown.status().ToString());
    const auto off =
        DetectorRequestOfSection(Bare("tiled-inference: {enable: 0, overlap: 0.3, merge-iou: 0.6}\n"), directory);
    Expect(off.ok() && !off->tiling, "tiling that is off is no tiling, whatever its numbers");
  }

  NvDsGieConfig config{};
  const std::string file = (directory / "detector.yaml").string();
  const auto fresh = [&] {
    config = NvDsGieConfig{};
    config.config_file_path = const_cast<gchar*>(file.c_str());
  };
  const auto unread = [&](const std::string& message, const std::string& member) {
    const auto request = DetectorRequestOfConfig(config);
    Expect(
        Is(request.status(), absl::StatusCode::kInvalidArgument, message),
        "the configuration with " + member + " cannot be read: " + request.status().ToString());
  };
  fresh();
  config.interval = 4000000000u;
  Expect(
      DetectorRequestOfConfig(config).ok() && !DetectorRequestOfConfig(config)->interval,
      "an interval the section did not set is not read");
  config.is_interval_set = TRUE;
  unread("pipeline.primary-gie.interval is out of range", "an interval past the detector's number");
  fresh();
  config.unique_id = 4000000000u;
  Expect(
      DetectorRequestOfConfig(config).ok() && !DetectorRequestOfConfig(config)->component,
      "a component the section did not set is not read");
  config.is_unique_id_set = TRUE;
  unread("pipeline.primary-gie.gie-unique-id is out of range", "a component past the detector's number");
  config.interval = 4000000000u;
  config.is_interval_set = TRUE;
  unread("pipeline.primary-gie.interval is out of range", "an interval and a component past it");
  fresh();
  config.gpu_id = 3000000000u;
  unread("pipeline.primary-gie.gpu-id is out of range", "a device past the detector's number");
  config.plugin_type = NV_DS_GIE_PLUGIN_INFER_SERVER;
  unread("pipeline.primary-gie.gpu-id is out of range", "a device past it and an inference server");
  fresh();
  config.interval = 2147483647u;
  config.is_interval_set = TRUE;
  config.gpu_id = 2147483647u;
  {
    const auto request = DetectorRequestOfConfig(config);
    Expect(
        request.ok() && request->interval == std::optional<int>(2147483647) && request->device == 2147483647,
        "the largest numbers the detector takes are read");
  }
  fresh();
  config.config_file_path = nullptr;
  unread(no_file, "no file");
  gchar empty[] = "";
  config.config_file_path = empty;
  unread(no_file, "an empty file name");
  const std::string absent = (directory / "absent.yaml").string();
  config.config_file_path = const_cast<gchar*>(absent.c_str());
  Expect(
      DetectorRequestOfConfig(config).status().code() == absl::StatusCode::kNotFound &&
          DetectorRequestOfConfig(config).status().message().rfind(
              "The detector's inference file " + absent + ": ", 0) == 0,
      "a configuration whose file is not there names it: " + DetectorRequestOfConfig(config).status().ToString());
  fresh();
  config.tiled_inference = TRUE;
  config.tile_overlap = 1.5;
  config.tile_merge_iou = 0.5f;
  unread("Tiled inference requires overlap in [0,1) and merge-iou in (0,1]", "an overlap of the whole tile");
  config.tile_overlap = 0.25;
  {
    const auto request = DetectorRequestOfConfig(config);
    Expect(
        request.ok() && request->tiling && request->tiling->overlap == 0.25 && request->tiling->merge_iou == 0.5f,
        "the configuration's tiling is the request's");
  }
  config.tiled_inference = FALSE;
  Expect(
      DetectorRequestOfConfig(config).ok() && !DetectorRequestOfConfig(config)->tiling,
      "tiling that is off is no tiling, whatever its numbers");
}

// The two readings give one request: the document's, and the reading of the application's own parse of
// the document once model preparation has written the prepared file into it.
void TestAgreement(const fs::path& directory) {
  const std::vector<std::string> sections = {
      "",
      "interval: 4\n",
      "gie-unique-id: 9\n",
      "gpu-id: 1\n",
      "interval: 0\ngie-unique-id: 1\ngpu-id: 0\n",
      "tiled-inference: {enable: 1, overlap: 0.2, merge-iou: 0.5}\n",
      "tiled-inference: {enable: 1, overlap: 0.35, merge-iou: 0.75}\ngpu-id: 3\ngie-unique-id: 2\n",
      "tiled-inference: {enable: 0, overlap: 0.2, merge-iou: 0.5}\ninterval: 2\n",
      "model-engine-file: nowhere.engine\nbatch-size: 2\nnvbuf-memory-type: 0\nbbox-border-color0: 1;0;0;1\n"
      "workspace-size: 64\nenable: 1\n",
  };
  const std::vector<std::string> names = {
      "detector.yaml", "$HOME/models/named.yaml", "~/models/named.yaml", "elsewhere/link.yaml"};
  for (const std::string& name : names) {
    for (const std::string& text : sections) {
      YAML::Node section = YAML::Load("config-file: " + name + "\n" + text);
      const std::string told = "the section " + name + " with " + text;
      const auto prepared = DetectorRequestOfSection(section, directory);
      Expect(prepared.ok(), told + " is read: " + prepared.status().ToString());
      if (!prepared.ok())
        continue;
      WritePreparedDetector(*prepared, section);
      NvDsGieConfig config{};
      Expect(Parse(section, directory, &config), told + " is parsed by the application once it is prepared");
      const auto built = DetectorRequestOfConfig(config);
      Expect(built.ok(), told + ": its parse is read: " + built.status().ToString());
      if (built.ok())
        Expect(
            *built == *prepared, told + ": the builder asks for " + Told(*built) + ", prepared was " + Told(*prepared));
    }
  }
  // Why the file is written into the document: the parser reads a name that begins with $HOME as a
  // name under the configuration's directory, where no such file is.
  {
    const YAML::Node section = YAML::Load("config-file: $HOME/models/named.yaml\n");
    NvDsGieConfig config{};
    Expect(Parse(section, directory, &config), "the section as it was is parsed");
    Expect(
        DetectorRequestOfConfig(config).status().code() == absl::StatusCode::kNotFound,
        "the parser's own reading of a name under $HOME is another file, which is not there: " +
            std::string(config.config_file_path ? config.config_file_path : "(none)"));
  }
}

void TestEquality(const fs::path& directory) {
  const auto read = DetectorRequestOfSection(
      Bare("interval: 3\ngie-unique-id: 7\ngpu-id: 2\ntiled-inference: {enable: 1, overlap: 0.3, merge-iou: 0.6}\n"),
      directory);
  if (!read.ok()) {
    Expect(false, "the request to compare is read: " + read.status().ToString());
    return;
  }
  const DetectorRequest request = *read;
  DetectorRequest other = request;
  Expect(request == other && !(request != other), "a request equals its copy");
  other.inference_file = directory / "home/models/named.yaml";
  Expect(request != other && !(request == other), "another file is another request");
  other = request;
  other.interval = 4;
  Expect(request != other, "another interval is another request");
  other.interval.reset();
  Expect(request != other, "the file's own interval is another request than the section's");
  other = request;
  other.component = 8;
  Expect(request != other, "another component is another request");
  other.component.reset();
  Expect(request != other, "the file's own component is another request than the section's");
  other = request;
  other.device = 3;
  Expect(request != other, "another device is another request");
  other = request;
  other.tiling.reset();
  Expect(request != other && other != request, "no tiling is another request than tiling");
  other = request;
  other.tiling->overlap = 0.31;
  Expect(request != other, "another overlap is another request");
  other = request;
  other.tiling->merge_iou = 0.61f;
  Expect(request != other, "another merge threshold is another request");
  DetectorRequest plain = request, same = request;
  plain.tiling.reset();
  same.tiling.reset();
  Expect(plain == same, "two requests without tiling are equal");
}

// What model preparation writes into the document.
void TestWrite() {
  YAML::Node section = Section("workspace-size: 64\nmodel-engine-file: nowhere.engine\n");
  const size_t keys = section.size();
  DetectorRequest request;
  request.inference_file = "/somewhere/prepared.yaml";
  WritePreparedDetector(request, section);
  Expect(
      section["config-file"].as<std::string>() == "/somewhere/prepared.yaml", "the file is the request's, by its name");
  Expect(!section["workspace-size"].IsDefined(), "workspace-size is taken out");
  Expect(section.size() == keys - 1, "nothing else is added or taken out");
  Expect(
      section["interval"].as<int>() == 0 && section["gie-unique-id"].as<int>() == 1 &&
          section["model-engine-file"].as<std::string>() == "nowhere.engine" && section["enable"].as<int>() == 1,
      "the section's other settings are as they were");
  YAML::Node without = Section();
  const size_t before = without.size();
  WritePreparedDetector(request, without);
  Expect(
      without.size() == before && without["config-file"].as<std::string>() == "/somewhere/prepared.yaml",
      "a section with no workspace-size gets the file and nothing else");
}

// What the detector is compiled from.
void TestInference(const fs::path& directory) {
  Write(
      directory / "inference.yaml",
      "property:\n  interval: 4\n  gie-unique-id: 9\n  network-mode: 2\nclass-attrs-all:\n  topk: 300\n");
  DetectorRequest request;
  request.inference_file = directory / "inference.yaml";
  {
    const auto inference = ReadDetectorInference(request);
    Expect(inference.ok(), "the inference file is read: " + inference.status().ToString());
    if (inference.ok())
      Expect(
          (*inference)["property"]["interval"].as<int>() == 4 &&
              (*inference)["property"]["gie-unique-id"].as<int>() == 9 &&
              (*inference)["property"]["network-mode"].as<int>() == 2 &&
              (*inference)["class-attrs-all"]["topk"].as<int>() == 300 && (*inference)["property"].size() == 3 &&
              inference->size() == 2,
          "a request with neither leaves the file's interval and component, and everything else");
  }
  request.interval = 0;
  {
    const auto inference = ReadDetectorInference(request);
    Expect(
        inference.ok() && (*inference)["property"]["interval"].as<int>() == 0 &&
            (*inference)["property"]["gie-unique-id"].as<int>() == 9,
        "the request's interval replaces the file's, and the component stays");
  }
  request.interval.reset();
  request.component = 1;
  {
    const auto inference = ReadDetectorInference(request);
    Expect(
        inference.ok() && (*inference)["property"]["interval"].as<int>() == 4 &&
            (*inference)["property"]["gie-unique-id"].as<int>() == 1,
        "the request's component replaces the file's, and the interval stays");
  }
  request.interval = 2;
  {
    const auto inference = ReadDetectorInference(request);
    Expect(
        inference.ok() && (*inference)["property"]["interval"].as<int>() == 2 &&
            (*inference)["property"]["gie-unique-id"].as<int>() == 1 &&
            (*inference)["property"]["network-mode"].as<int>() == 2 && (*inference)["property"].size() == 3,
        "both replace the file's, and nothing else of the map changes");
  }
  Write(directory / "bare.yaml", "property: {}\n");
  request.inference_file = directory / "bare.yaml";
  {
    const auto inference = ReadDetectorInference(request);
    Expect(
        inference.ok() && (*inference)["property"]["interval"].as<int>() == 2 &&
            (*inference)["property"]["gie-unique-id"].as<int>() == 1,
        "a file that has neither gets the request's");
  }
  const auto unread = [&](const std::string& name, const std::string& text, const std::string& ends) {
    Write(directory / name, text);
    request.inference_file = directory / name;
    const auto inference = ReadDetectorInference(request);
    const std::string begins = "The detector's inference file " + (directory / name).string();
    const std::string message(inference.status().message());
    Expect(
        inference.status().code() == absl::StatusCode::kInvalidArgument && message.rfind(begins, 0) == 0 &&
            (ends.empty() ? message.size() > begins.size() + 2 : message == begins + ends),
        "the inference file " + text + " is refused: " + inference.status().ToString());
  };
  unread("list.yaml", "[1, 2]\n", " has no property map");
  unread("text.yaml", "just text\n", " has no property map");
  unread("empty.yaml", "", " has no property map");
  unread("scalar.yaml", "property: 3\n", " has no property map");
  unread("none.yaml", "class-attrs-all: {topk: 300}\n", " has no property map");
  unread("broken.yaml", "property: [\n", "");
  request.inference_file = directory / "absent.yaml";
  Expect(
      ReadDetectorInference(request).status().code() == absl::StatusCode::kInvalidArgument &&
          ReadDetectorInference(request).status().message().rfind(
              "The detector's inference file " + (directory / "absent.yaml").string() + ": ", 0) == 0,
      "an inference file that is not there is named: " + ReadDetectorInference(request).status().ToString());
}
} // namespace

int main() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  const fs::path directory = fs::path(scratch && *scratch ? scratch : fs::temp_directory_path().string()) /
      ("detector-request-" + std::to_string(getpid()));
  fs::remove_all(directory);
  Write(directory / "detector.yaml", "property: {}\n");
  const fs::path resolved = fs::canonical(directory);
  TestSection(resolved);
  TestRefusals(resolved);
  TestUnread(resolved);
  TestAgreement(resolved);
  TestEquality(resolved);
  TestWrite();
  TestInference(resolved);
  fs::remove_all(directory);
  std::cout << checked << " checks, " << failures << " failed" << std::endl;
  return failures == 0 ? 0 : 1;
}
