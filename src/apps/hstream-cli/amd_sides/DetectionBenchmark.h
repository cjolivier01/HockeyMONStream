#pragma once

#include <filesystem>
#include <functional>
#include <string>

#include <gst/gst.h>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "yaml-cpp/yaml.h"

// The detection benchmark for AMD, in the one application: the two questions the application asks around
// model preparation in a launch with `--benchmark-detection` (ModelPreparation.h), and the count the
// benchmark's last record says.
//
// The application's benchmark is its stitched playback with the detector on every frame, into the sink that
// discards (DetectionBenchmark.h of the application): the two recorded cameras as one source, the shared
// stitcher, the detector's bin and that sink. It says what it measures in the AMD launcher's words, which
// the benchmark's driver reads (scripts/benchmark_detection.py):
//   HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo config=FILE precision=fp16|fp32 tiled=0|1
//       sink=discard model=ONNX                     once the models are prepared, before the graph is made
//   HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=N detections=M
//                                                   after the run's last record, for a run that ended well
// The second is the run's record's (RunRecord.h): N is the pictures that reached the sink, a seek's runs of
// pairs together, and M the objects the detector's component put on the frames that left the detector.
//
// The numbers are not the launcher's benchmark's: that one is a loop of its own over raw pairs and the
// launcher's own stitch stage, and this is the application's graph.
// docs/gpu-backend-one-application-plan.md, unit 31c.
namespace hm::application::amd::benchmark {

// What a detection benchmark is asked to measure, in the words of its record: `config=FILE precision=P
// tiled=T`. FILE is the name of the inference file the section names, as it names it; P is the precision
// the file asks for, read as the application's own helper reads one (a prebuilt precision the file
// declares, else its network mode); T is 1 where the section turns two-tile inference on. For every file
// AMD prepares, P is the launcher's word: `fp16` where the file's network mode is 2 and `fp32` where it is
// 0. A file AMD does not prepare is refused by model preparation, which the application asks next, and its
// record is never said.
//
// The section is read as model preparation reads it (DetectorRequestOfSection): what that reading refuses
// is refused here in its words. An error too where the file cannot be read or names no precision.
absl::StatusOr<std::string> SelectedDetector(const YAML::Node& detector, const std::filesystem::path& config_directory);

// The benchmark's record, without its line's end: `selected` as SelectedDetector gave it and `model`, the
// ONNX model the prepared detector runs.
std::string Record(const std::string& selected, const std::filesystem::path& model);

// What the detector kept for a request runs: the kept detector's own word (KeptDetectorModel), or a test's.
using ModelOf = std::function<absl::StatusOr<std::filesystem::path>(const DetectorRequest&)>;

// Says the record, once the models are prepared: the model is the one the detector that model preparation
// kept for the section says it runs (`model`, asked with the section's request). From here on the launch
// is a detection benchmark's: its run's record says the benchmark's last record too, and a detector's bin
// counts what leaves its detector. An error, with nothing said and nothing begun, where the section does
// not read, no detector is kept for it or the kept one does not say what it runs.
absl::Status Report(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory,
    const std::string& selected,
    const ModelOf& model = KeptDetectorModel);

// Counts the objects of `component` on every buffer that leaves `detector`, for the benchmark's last
// record (run::Detections), in a launch that is a detection benchmark's; nothing in any other launch.
// Once an element: a detector that is already counted is not counted twice, however often a builder is
// asked for a bin around it. The count is a probe on the detector's `src` pad that reads the buffer's own
// metadata on the thread that pushes it, under no lock. Returns whether the detector is counted now.
bool CountDetections(GstElement* detector, int component);

} // namespace hm::application::amd::benchmark
