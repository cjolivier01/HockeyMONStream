#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "yaml-cpp/yaml.h"

struct _AppCtx;

// The models of a launch, as the backend the application is built for prepares them, and the
// sampler of frames a detector is calibrated with. The application's own files ask through these
// eight functions and this class and name nothing of an inference runtime. Each backend's build
// links one definition of them: NVIDIA's are DeepStreamModelPreparation.cpp and, for the one
// question the configurator asks, DeepStreamLowMemoryDetector.cpp, and for the detection
// benchmark's two, DeepStreamDetectionBenchmark.cpp.
//
// One answer differs between the backends on purpose and keeps what its backend does: which
// detector the low-memory profile takes. docs/gpu-backend-one-application-plan.md, unit 16.
namespace hm::application {

// What the application gives the preparation of a launch's models.
struct ModelPreparation {
  // Whether the launch has been told to stop. Asked while a model is fetched or built.
  std::function<bool()> cancelled;
  // Says what is being prepared as the launch's start-up stage, which a desktop that follows the
  // launch shows. Always set: the preparation says its first line through it before anything else,
  // in its backend's words, and that line begins the stage.
  std::function<void(const char*)> announce;
  // The launch replays recorded tracks, so no model is prepared that only tells tracks apart.
  bool recorded_tracks = false;
};

// Prepares the models the launch's pipeline names, before the pipeline is created: `pipeline` is
// the launch's resolved pipeline document and `config_directory` the directory its relative paths
// start from. What the detector's bin and the other bins that run a model are given is written
// into the document, which the application parses after the call. What the call keeps for the
// time the models initialise is let go by ReleasePreparedModels, and a call that fails after a
// part of it succeeded may have kept that part's.
absl::Status PrepareModels(
    YAML::Node pipeline,
    const std::filesystem::path& config_directory,
    const ModelPreparation& preparation);

// Lets go of what PrepareModels keeps while a pipeline's models initialise. The application calls
// it once the pipeline has them, and again when a preparation pass ends, however it ends. A call
// with nothing kept does nothing.
void ReleasePreparedModels();

// What a detection benchmark is asked to measure, in the words of its record. Asked before the models
// are prepared, because preparation rewrites what the detector's section names. `detector` is the
// pipeline document's detector section and `config_directory` as for PrepareModels. An error where
// the section names no inference file, or the file cannot be read or says nothing a backend knows.
absl::StatusOr<std::string> SelectedBenchmarkDetector(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory);

// Prints the detection benchmark's one record, once the models are prepared: the backend that
// measures, what it reads from and discards into, `selected` as SelectedBenchmarkDetector gave it,
// and what the prepared launch runs the detector from. The benchmark's driver reads the line
// (scripts/benchmark_detection.py). An error where the prepared detector names nothing to run from.
absl::Status ReportDetectionBenchmark(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory,
    const std::string& selected);

// Before a pipeline of `app` prerolls its first buffer: whether the detector `app` holds can prepare
// its own input on the device it runs on. A device is checked once in a process: `checked` holds the
// devices that passed, and a device that passes is added to it. Nothing, and no error, where the
// pipeline has no detector that prepares its own input.
absl::Status CheckDetectorDevice(const _AppCtx& app, std::set<unsigned>& checked);

// The inference file the low-memory profile takes in place of `detector`, the file in force, where
// that is the file of a bundled detector as it is shipped. `bundled` holds the bundled detectors'
// file names without their ".yaml". No value: the profile keeps the file in force.
std::optional<std::string> LowMemoryDetectorFile(
    const std::filesystem::path& detector,
    const std::vector<std::string>& bundled);

// Takes a bounded number of frames out of a recording that plays, at the size a detector reads
// them, for a tool that calibrates a detector outside the application. The application makes one
// for a launch that samples, once its pipeline is created, and destroys it before the pipeline.
class FrameSampler {
 public:
  virtual ~FrameSampler() = default;
  // Whether every frame has been taken. The application then stops the run.
  virtual bool complete() const = 0;
  // Publishes what was taken, once playback has ended. An error where a frame is missing or what
  // the frames were taken from has changed.
  virtual absl::Status Finish() = 0;
};

// The sampler for the pipeline `app` holds: `count` frames spread over `duration_ns` of the
// recordings of the game at `game`, `width` by `height`, into the new directory `output`.
absl::StatusOr<std::unique_ptr<FrameSampler>> CreateFrameSampler(
    _AppCtx* app,
    const std::filesystem::path& game,
    const std::filesystem::path& output,
    uint64_t duration_ns,
    size_t count,
    int width,
    int height);

// Whether the samples in `directory` still belong to what they were taken from. It is what
// `--int8-sample-verify` answers.
absl::Status VerifyFrameSamples(const std::filesystem::path& directory);

} // namespace hm::application
