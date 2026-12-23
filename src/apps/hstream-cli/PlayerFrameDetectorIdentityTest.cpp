#include "PlayerFrameDetectorIdentity.h"

#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string_view>

#include <yaml-cpp/yaml.h>

namespace fs = std::filesystem;
namespace {
bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}
void write_config(const fs::path& path, const YAML::Node& config) {
  std::ofstream(path) << config;
}

// Enough of an ONNX file for its external tensors to be found: a length-delimited protobuf field,
// and a tensor whose data is in another file.
std::string protobuf_bytes(unsigned field, const std::string& bytes) {
  // Every length here is under 128, one byte.
  return std::string(1, static_cast<char>((field << 3) | 2)) + std::string(1, static_cast<char>(bytes.size())) + bytes;
}
std::string external_tensor(const std::string& location) {
  // TensorProto.data_location = EXTERNAL, and an external_data entry that names the file.
  return std::string("\x70\x01", 2) + protobuf_bytes(13, protobuf_bytes(1, "location") + protobuf_bytes(2, location));
}
} // namespace

int main() {
  using namespace hm::pipeline;
  bool ok = true;
  const fs::path directory = fs::temp_directory_path() / ("player-detector-identity-" + std::to_string(getpid()));
  fs::create_directories(directory);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code e;
      fs::remove_all(path, e);
    }
  } cleanup{directory};
  const fs::path config_path = directory / "inference.yaml";
  const fs::path model_path = directory / "model.onnx";
  const fs::path engine_path = directory / "generated.engine";
  const fs::path labels = directory / "labels.txt";
  // Valid protobuf metadata containing ModelProto.ir_version = 8; no tensor payloads.
  std::ofstream(model_path, std::ios::binary).write("\x08\x08", 2);
  std::ofstream(labels) << "person\n";
  YAML::Node config;
  config["property"]["onnx-file"] = "model.onnx";
  config["property"]["model-engine-file"] = "generated.engine";
  config["property"]["labelfile-path"] = "labels.txt";
  // Exercise actual dynamic-loader basename resolution with an installed library.
  config["property"]["custom-lib-path"] = "libm.so.6";
  write_config(config_path, config);
  auto before_engine = PlayerFrameDetectorModelIdentity(config_path, 1);
  ok &= expect(before_engine.ok(), "semantic model identity is available before expected engine construction");
  if (!before_engine.ok()) {
    std::cerr << before_engine.status() << '\n';
    return 1;
  }
  ok &= expect(
      !PlayerFrameDetectorRuntimeIdentity(config_path, engine_path).ok(),
      "runtime binding requires an actual engine file");
  std::ofstream(engine_path) << "engine-generated-at-preroll";
  auto after_engine = PlayerFrameDetectorModelIdentity(config_path, 1);
  auto runtime = PlayerFrameDetectorRuntimeIdentity(config_path, engine_path);
  ok &= expect(
      after_engine.ok() && *after_engine == *before_engine && runtime.ok(),
      "expected engine creation preserves model identity and supplies runtime identity");
  std::ofstream(engine_path, std::ios::app) << "changed";
  auto changed_runtime = PlayerFrameDetectorRuntimeIdentity(config_path, engine_path);
  ok &= expect(
      runtime.ok() && changed_runtime.ok() && *runtime != *changed_runtime,
      "engine bytes are bound even when ONNX remains unchanged");
  auto after_changed_engine = PlayerFrameDetectorModelIdentity(config_path, 1);
  ok &= expect(
      after_changed_engine.ok() && *after_changed_engine == *before_engine,
      "engine mutation belongs to runtime verification, not expected engine creation semantics");
  std::ofstream(labels) << "observer\n";
  auto changed_labels = PlayerFrameDetectorModelIdentity(config_path, 1);
  ok &= expect(
      changed_labels.ok() && *changed_labels != *before_engine, "label content participates in semantic identity");
  config["property"]["custom-lib-path"] = "hstream-nonexistent-parser-fixture.so";
  write_config(config_path, config);
  ok &= expect(
      !PlayerFrameDetectorModelIdentity(config_path, 1).ok() &&
          !PlayerFrameDetectorRuntimeIdentity(config_path, engine_path).ok(),
      "unresolved parser basenames fail instead of silently dropping identity");
  config["property"]["custom-lib-path"] = (directory / "absent-parser.so").string();
  write_config(config_path, config);
  ok &= expect(!PlayerFrameDetectorModelIdentity(config_path, 1).ok(), "missing explicit parser paths fail");
  config["property"].remove("custom-lib-path");
  config["property"].remove("onnx-file");
  write_config(config_path, config);
  auto engine_only = PlayerFrameDetectorModelIdentity(config_path, 1);
  std::ofstream(engine_path, std::ios::app) << "another-change";
  auto engine_only_changed = PlayerFrameDetectorModelIdentity(config_path, 1);
  ok &= expect(
      engine_only.ok() && engine_only_changed.ok() && *engine_only != *engine_only_changed,
      "engine-only detectors bind existing engine bytes during preparation");
  fs::remove(labels);
  ok &= expect(!PlayerFrameDetectorModelIdentity(config_path, 1).ok(), "missing configured labels fail");

  // The same detector files as MIGraphX runs them. Its identities are of another kind: a scan made
  // with one runtime is never taken for the other's, whatever configuration and model they share.
  {
    const fs::path amd_config = directory / "amd-inference.yaml";
    const fs::path amd_model = directory / "amd-model.onnx";
    const fs::path amd_labels = directory / "amd-labels.txt";
    std::ofstream(amd_model, std::ios::binary).write("\x08\x08", 2);
    std::ofstream(amd_labels) << "person\n";
    YAML::Node shared;
    shared["property"]["onnx-file"] = "amd-model.onnx";
    shared["property"]["labelfile-path"] = "amd-labels.txt";
    write_config(amd_config, shared);
    // The configuration as a launch read it, which the detector is prepared from.
    const auto read = [](const fs::path& path) {
      std::ifstream input(path, std::ios::binary);
      return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    };
    const auto identity = [&](uint32_t component, const fs::path& labels_file, const std::string& settings) {
      return PlayerFrameMigraphxModelIdentity(
          amd_config, read(amd_config), component, amd_model, labels_file, settings);
    };
    const auto model = identity(1, amd_labels, "tiling=off");
    const auto nvinfer = PlayerFrameDetectorModelIdentity(amd_config, 1);
    ok &= expect(model.ok() && model->size() == 64, "the MIGraphX model identity is a SHA-256");
    if (!model.ok()) {
      std::cerr << model.status() << '\n';
      return 1;
    }
    ok &= expect(
        identity(1, amd_labels, "tiling=off").ok() && *identity(1, amd_labels, "tiling=off") == *model,
        "the MIGraphX model identity is stable");
    ok &= expect(
        nvinfer.ok() && *nvinfer != *model,
        "one configuration and model have different identities under nvinfer and under MIGraphX");
    ok &= expect(
        identity(2, amd_labels, "tiling=off").ok() && *identity(2, amd_labels, "tiling=off") != *model,
        "the detector's component is part of the MIGraphX model identity");
    ok &= expect(
        identity(1, amd_labels, "tiling=overlap:0.25,merge-iou:0.5").ok() &&
            *identity(1, amd_labels, "tiling=overlap:0.25,merge-iou:0.5") != *model,
        "the launch's own detector settings are part of the MIGraphX model identity");
    ok &= expect(
        identity(1, {}, "tiling=off").ok() && *identity(1, {}, "tiling=off") != *model,
        "a label file is part of the MIGraphX model identity where the detector has one");
    ok &= expect(!identity(1, directory / "absent-labels.txt", "tiling=off").ok(), "missing labels fail");
    std::ofstream(amd_labels) << "observer\n";
    ok &= expect(
        identity(1, amd_labels, "tiling=off").ok() && *identity(1, amd_labels, "tiling=off") != *model,
        "label content is part of the MIGraphX model identity");
    std::ofstream(amd_labels) << "person\n";
    ok &= expect(*identity(1, amd_labels, "tiling=off") == *model, "restored inputs restore the identity");
    std::ofstream(amd_model, std::ios::binary).write("\x08\x09", 2);
    ok &= expect(
        identity(1, amd_labels, "tiling=off").ok() && *identity(1, amd_labels, "tiling=off") != *model,
        "model bytes are part of the MIGraphX model identity");
    std::ofstream(amd_model, std::ios::binary).write("\x08\x08", 2);
    {
      // A model that keeps its weights in a file of their own: those bytes are the model's too.
      const fs::path split_model = directory / "split-model.onnx";
      const fs::path weights = directory / "weights/split.bin";
      fs::create_directories(weights.parent_path());
      std::ofstream(weights, std::ios::binary) << "weights";
      // ModelProto.ir_version = 8, and a graph with one initializer.
      std::ofstream(split_model, std::ios::binary)
          << std::string("\x08\x08", 2) << protobuf_bytes(7, protobuf_bytes(5, external_tensor("weights/split.bin")));
      const auto split = [&] {
        return PlayerFrameMigraphxModelIdentity(amd_config, read(amd_config), 1, split_model, amd_labels, "tiling=off");
      };
      const auto with_weights = split();
      ok &= expect(
          with_weights.ok() && *with_weights != *model, "a model with an external tensor file has an identity");
      if (!with_weights.ok())
        std::cerr << with_weights.status() << '\n';
      std::ofstream(weights, std::ios::binary) << "other weights";
      ok &= expect(
          with_weights.ok() && split().ok() && *split() != *with_weights,
          "an external tensor file's bytes are part of the MIGraphX model identity");
      fs::remove(weights);
      ok &= expect(!split().ok(), "a missing external tensor file fails");
    }
    shared["property"]["network-mode"] = 2;
    write_config(amd_config, shared);
    ok &= expect(
        identity(1, amd_labels, "tiling=off").ok() && *identity(1, amd_labels, "tiling=off") != *model,
        "the inference configuration's bytes are part of the MIGraphX model identity");
    ok &= expect(
        !PlayerFrameMigraphxModelIdentity(directory / "absent.yaml", "", 1, amd_model, {}, "").ok() &&
            !PlayerFrameMigraphxModelIdentity(amd_config, read(amd_config), 1, directory / "absent.onnx", {}, "").ok(),
        "a missing configuration or model fails");
    // A file edited after the launch read it is not what the detector was prepared from.
    const std::string launched = read(amd_config);
    shared["property"]["network-mode"] = 0;
    write_config(amd_config, shared);
    const auto edited = PlayerFrameMigraphxModelIdentity(amd_config, launched, 1, amd_model, amd_labels, "tiling=off");
    ok &= expect(
        !edited.ok() &&
            edited.status().message().find("detector configuration changed after the launch read it") !=
                std::string_view::npos,
        "a configuration that changed after the launch read it has no identity");
    ok &= expect(
        PlayerFrameMigraphxModelIdentity(amd_config, read(amd_config), 1, amd_model, amd_labels, "tiling=off").ok(),
        "the configuration a launch read just now has an identity");

    const auto ran = PlayerFrameMigraphxRuntimeIdentity("0123abcd");
    // SHA-256 of "player-detector-runtime-migraphx-v1:program:0123abcd": the key is hashed with its kind and
    // version, so a saved report's identity means the same in a later build.
    ok &= expect(
        ran.ok() && *ran == "eeae6cde320f2a128cd6c6b6f69a4df0a0b85fcbf1c2924814b5a48fd903289c",
        "the compiled program's key, with its kind, gives the MIGraphX runtime identity");
    ok &= expect(
        ran.ok() && PlayerFrameMigraphxRuntimeIdentity("0123abce").ok() &&
            *ran != *PlayerFrameMigraphxRuntimeIdentity("0123abce"),
        "another compiled program has another runtime identity");
    ok &= expect(
        !PlayerFrameMigraphxRuntimeIdentity("").ok(),
        "a detector compiled without the model cache has no key, and no runtime identity");
    // The nvinfer runtime identity of an engine whose bytes are a program key is still of nvinfer's kind.
    const fs::path keyed_engine = directory / "keyed.engine";
    std::ofstream(keyed_engine) << "0123abcd";
    const auto engine_runtime = PlayerFrameDetectorRuntimeIdentity(amd_config, keyed_engine);
    ok &= expect(
        ran.ok() && engine_runtime.ok() && *engine_runtime != *ran,
        "an engine and a compiled program never share a runtime identity");
  }
  return ok ? 0 : 1;
}
