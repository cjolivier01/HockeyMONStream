// Model preparation and the frame sampler for AMD, in the one application (ModelPreparation.h). A launch
// is prepared in steps (ModelSteps.h has them and their order): its sections are held to one device; a
// section that runs a model AMD prepares none for is refused by its name; Program's size as AMD renders
// it is written into the document, and the stitcher's output buffers as the AMD launcher has them, with
// the workspace a layer chooses (unit 25b); the detector is compiled, kept for the builder of its bin and
// written into the document (unit 25); and the graph's plugins are loaded. The compile is the launch's
// `models` stage: a stop is seen before and behind it, and a detector AMD cannot run ends the launch before a
// graph exists. The kept detector is let go when the application releases what was prepared and no bin
// has it: a pipeline that is built again is given the same element (PreparedDetector.h).
// The low-memory profile keeps the detector in force: on AMD a detector's precision is its inference
// file's own. The detection benchmark's two questions are answered (unit 31c, DetectionBenchmark.h of
// this directory). No frame is sampled yet. The release of what was prepared also lets go of a reader that
// a source left and no source took (unit 29d, LentReader.h). For a launch that has a detector to make, the
// recording's reader is begun on a thread of the process's own just ahead of the compile, and its cameras
// are opened and placed beside it: the launch's first source takes that reader (unit 24c, ReaderAhead.h).
// A preparation that fails behind that ends what it began.
// docs/gpu-backend-one-application-plan.md, units 22 to 25, 24c, 25b, 29d and 31c.
#include "src/apps/hstream-cli/ModelPreparation.h"

#include <utility>

#include "hstream/src/libs/program/AmdGraphPlugins.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "src/apps/hstream-cli/amd_sides/DetectionBenchmark.h"
#include "src/apps/hstream-cli/amd_sides/LentReader.h"
#include "src/apps/hstream-cli/amd_sides/ModelSteps.h"
#include "src/apps/hstream-cli/amd_sides/PanoramaCopy.h"
#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ReplayTracker.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/deepstream_app.h"

namespace {
// Whether a section of the pipeline is enabled, as the application's readers of an inference section take
// its flag: a section that has none is enabled.
bool Enabled(const YAML::Node& section) {
  const YAML::Node value = section["enable"];
  if (!value || !value.IsScalar())
    return true;
  try {
    return value.as<int>() != 0;
  } catch (...) {
    try {
      return value.as<bool>();
    } catch (...) {
      return true;
    }
  }
}

// Whether a feature's switch is on: 0 and 1, or a YAML boolean. One that is neither counts as on: the
// launch is then not taken for one that runs no model.
bool On(const YAML::Node& flag) {
  if (!flag || flag.IsNull())
    return false;
  if (flag.IsScalar() && (flag.Scalar() == "0" || flag.Scalar() == "1"))
    return flag.Scalar() == "1";
  try {
    return flag.as<bool>();
  } catch (...) {
    return true;
  }
}

// The sections the graph has, so far, for the one device's rule (ModelSteps.h): the sources and the sinks
// that are enabled, the mux, the stitcher where it is enabled, and Program's stages where each is enabled:
// the detector, the field mask, the tracker, the play tracker and the cropper. A unit that adds a stage to
// the graph adds its section here.
struct DeviceSection {
  const char* name;
  // The section is one of several, numbered behind the name (source0, sink3).
  bool numbered;
  // The section is in the graph only where its `enable` is on; else always.
  bool by_its_flag;
};
constexpr DeviceSection kDeviceSections[] = {
    {"source", true, true},
    {"streammux", false, false},
    {"hmstitcher", false, true},
    {"sink", true, true},
    {"primary-gie", false, true},
    {"ds-fieldmask", false, true},
    {"tracker", false, true},
    {"ds-playtracker", false, true},
    {"hmplaycropper", false, true},
};

// The detector's section: `primary-gie` itself.
constexpr char kDetector[] = "primary-gie";

} // namespace

absl::Status hm::application::amd::models::OneDevice(const YAML::Node& pipeline, int device) {
  if (!pipeline || !pipeline.IsMap())
    return absl::OkStatus();
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    for (const DeviceSection& section : kDeviceSections) {
      const std::string prefix = section.name;
      bool named = name == prefix;
      if (section.numbered) {
        named = name.size() > prefix.size() && name.compare(0, prefix.size(), prefix) == 0 &&
            name.find_first_not_of("0123456789", prefix.size()) == std::string::npos;
      }
      if (!named || (section.by_its_flag && !On(entry.second["enable"])))
        continue;
      // A section that names no device is read as device 0; the application's parsers give it the global one if set.
      int own = 0;
      if (const YAML::Node id = entry.second["gpu-id"]; id.IsDefined() && !id.IsNull()) {
        try {
          own = id.as<int>();
        } catch (...) {
          return absl::InvalidArgumentError("pipeline." + name + ".gpu-id names no device");
        }
      }
      if (own != device)
        return absl::InvalidArgumentError(
            "pipeline." + name + ".gpu-id is " + std::to_string(own) + " and runtime.amd.gpu_id is " +
            std::to_string(device) + ": an AMD launch runs on one device (hm::application::PrepareModels)");
    }
  }
  return absl::OkStatus();
}

namespace {
// The first section of the pipeline that runs a model AMD prepares none for: an enabled inference section
// other than the detector's (secondary-gie*, and a section whose name only begins as the detector's does),
// the player analytics with a feature on, or the tracker with its appearance model on where the launch
// tracks for itself. With the detector's, they are the sections NVIDIA's preparation prepares a model for.
std::optional<std::string> SectionWithAModelNotPrepared(const YAML::Node& pipeline, bool recorded_tracks) {
  if (!pipeline || !pipeline.IsMap())
    return std::nullopt;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name == kDetector)
      continue;
    if ((name.rfind("primary-gie", 0) == 0 || name.rfind("secondary-gie", 0) == 0) && Enabled(entry.second))
      return name;
  }
  const YAML::Node analytics = pipeline["player-analytics"];
  if (analytics && analytics.IsMap())
    for (const char* feature : {"pose", "jersey", "action", "team"})
      if (analytics[feature] && analytics[feature].IsMap() && On(analytics[feature]["enable"]))
        return std::string("player-analytics.") + feature;
  const YAML::Node tracker = pipeline["tracker"];
  if (!recorded_tracks && tracker && tracker.IsMap() && On(tracker["enable"]) && On(tracker["reid-enable"]))
    return std::string("tracker.reid-enable");
  return std::nullopt;
}
} // namespace

absl::Status hm::application::amd::models::NoOtherModel(const YAML::Node& pipeline, bool recorded_tracks) {
  if (const auto section = SectionWithAModelNotPrepared(pipeline, recorded_tracks))
    return amd::Unsupported("hm::application::PrepareModels", ("preparing the models of " + *section).c_str());
  return absl::OkStatus();
}

absl::StatusOr<std::optional<hm::application::amd::DetectorRequest>> hm::application::amd::models::DetectorOf(
    const YAML::Node& pipeline,
    const std::filesystem::path& config_directory) {
  if (!pipeline.IsDefined() || !pipeline.IsMap())
    return std::nullopt;
  const YAML::Node detector = pipeline[kDetector];
  if (!detector.IsDefined() || !detector.IsMap() || !On(detector["enable"]))
    return std::nullopt;
  auto request = DetectorRequestOfSection(detector, config_directory);
  if (!request.ok())
    return request.status();
  return std::optional<DetectorRequest>(std::move(*request));
}

absl::Status hm::application::amd::models::CompileDetector(const DetectorRequest& request, const DetectorMaker& make) {
  auto made = make(request);
  if (!made.ok())
    return made.status();
  if (!*made)
    return absl::InternalError("The detector of " + request.inference_file.string() + " was made as no element");
  KeepDetector(request, *made);
  return absl::OkStatus();
}

absl::Status hm::application::amd::models::LoadGraphPlugins() {
  if (const absl::Status loaded = hm::program::LoadAmdGraphPlugins(); !loaded.ok())
    return absl::Status(
        loaded.code(),
        "The graph's plugins could not be loaded: " + std::string(loaded.message()) +
            " (hm::application::PrepareModels)");
  return absl::OkStatus();
}

hm::application::amd::models::Makers hm::application::amd::models::LaunchMakers() {
  return {amd::PanoramaDetectorMaker, amd::ahead::OpenCameras};
}

absl::Status hm::application::amd::models::Prepare(
    YAML::Node pipeline,
    const std::filesystem::path& config_directory,
    const hm::application::ModelPreparation& preparation,
    const Makers& makers) {
  preparation.announce("Preparing MIGraphX models and compiled programs");
  // What AMD's preparation is configured by, the model cache's policy among it, is `runtime.amd` of the
  // launch's resolved document, which `pipeline` is a part of. It has to resolve before anything is
  // prepared, as the AMD launcher resolves it before it prepares a GPU.
  const auto document = amd::ResolvedDocument();
  if (!document.ok())
    return document.status();
  const YAML::Node& resolved = *document;
  if (const YAML::Node own = resolved["pipeline"]; !own.IsDefined() || !own.is(pipeline))
    return absl::InternalError("Model preparation was handed a pipeline that is not its stage's resolved document's");
  const auto settings = hm::program::ResolveAmdProgramSettings(*document);
  if (!settings.ok())
    return settings.status();
  // The steps, in the order ModelSteps.h gives them.
  if (const absl::Status one = amd::models::OneDevice(pipeline, settings->gpu_id); !one.ok())
    return one;
  if (const absl::Status none = amd::models::NoOtherModel(pipeline, preparation.recorded_tracks); !none.ok())
    return none;
  // A launch the AMD launcher records nothing of, a desktop's that switched its recording off, records
  // nothing here either: the telemetry directory is taken out of the play tracker's section, and the launch
  // says so once (RecordingLaunch.h).
  amd::DropSwitchedOffRecording(pipeline);
  // Program's size is the cropper's: a launch whose cropper is off renders no Program, and its section is
  // left as the configurator wrote it.
  if (pipeline.IsMap()) {
    const YAML::Node& sections = pipeline;
    if (const YAML::Node cropper = sections["hmplaycropper"];
        cropper.IsDefined() && cropper.IsMap() && On(cropper["enable"])) {
      if (const absl::Status size = amd::FitProgramSize(resolved, pipeline); !size.ok())
        return size;
    }
    // The stitcher's output buffers are the AMD launcher's, and its workspace a layer's choice by the
    // launcher's key, where the stitcher is on and the launch's layers were read (LauncherStitcher.h):
    // written, like the size, before the parse.
    if (const YAML::Node stitcher = sections["hmstitcher"];
        stitcher.IsDefined() && stitcher.IsMap() && On(stitcher["enable"]))
      amd::GiveStitcherTheLaunchers(resolved, pipeline, amd::KeptLauncherStitcher());
  }
  const auto detector = amd::models::DetectorOf(pipeline, config_directory);
  if (!detector.ok())
    return detector.status();
  // Whether this preparation began the recording's reader ahead (step 6b).
  bool begun = false;
  if (*detector) {
    // The detector's interval is its section's (DetectorInterval.h, unit 31b).
    if (const absl::Status sections = amd::models::IntervalIsTheSections(**detector); !sections.ok())
      return sections;
    if (const absl::Status cache = amd::RequireMiopenKernelCache(); !cache.ok())
      return cache;
    // The launch's maker: the compile, through the launch's model cache and under the launch's stop.
    const amd::DetectorMaker make =
        makers.detector(settings->maximum_inference_io_bytes, settings->model_cache, preparation.cancelled);
    // The recording's reader is begun here, on a thread of the process's own: its cameras are opened and
    // put where the launch's first source will begin, beside the compile, which is what takes the time
    // (ReaderAhead.h, unit 24c). Every step that refuses by the document has passed. The beginning
    // requires the launch's VA plugin on this thread, as the maker does before it asks the model cache,
    // so the cache is asked with what it was asked with before; and it says nothing.
    begun = amd::ahead::Begin(resolved, pipeline, makers.reader);
    if (const absl::Status kept = amd::models::CompileDetector(**detector, make); !kept.ok()) {
      // What was begun beside a compile that failed or was stopped ends with it.
      if (begun)
        amd::EndLentReader();
      return kept;
    }
    amd::WritePreparedDetector(**detector, pipeline[kDetector]);
  }
  const absl::Status plugins = amd::models::LoadGraphPlugins();
  if (!plugins.ok() && begun)
    amd::EndLentReader();
  return plugins;
}

namespace hm::application {
absl::Status PrepareModels(
    YAML::Node pipeline,
    const std::filesystem::path& config_directory,
    const ModelPreparation& preparation) {
  return amd::models::Prepare(pipeline, config_directory, preparation, amd::models::LaunchMakers());
}

void ReleasePreparedModels() {
  // The kept detector, where it is free: one no builder took, at the application's first call, and at
  // the pass's end the one whose pipeline is gone. Its last reference frees the model. One that stands in
  // a bin stays kept for a pipeline that is made again (PreparedDetector.h).
  amd::ReleaseDetector();
  // A reader that a source left and no source took (LentReader.h, unit 29d). At the application's first
  // call the pipeline's sources are made and have taken what was lent, so nothing stands there. At a
  // pass's end the pipeline that went has lent its reader, and no source of this pass follows: the reader
  // ends here, so that none is held past a launch's end and none crosses from one pass to the next.
  amd::EndLentReader();
}

absl::StatusOr<std::string> SelectedBenchmarkDetector(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory) {
  // The words of the benchmark's record for the section's detector, read before the detector is prepared
  // (DetectionBenchmark.h of this directory).
  return amd::benchmark::SelectedDetector(detector, config_directory);
}

absl::Status ReportDetectionBenchmark(
    const YAML::Node& detector,
    const std::filesystem::path& config_directory,
    const std::string& selected) {
  // The record, with the model the kept detector says it runs; from here on the launch counts its
  // detections for the benchmark's last record.
  return amd::benchmark::Report(detector, config_directory, selected);
}

absl::Status CheckDetectorDevice(const _AppCtx& app, std::set<unsigned>&) {
  // NVIDIA's side checks that its detector can prepare its own input on the device it runs on. AMD's
  // detector always prepares its own input, on the one device the launch runs on, which model
  // preparation held every section to: there is nothing to check, and no device is marked as checked.
  //
  // The tracks a recording's replay puts on a picture are counted for the run's last record from here on
  // (ReplayTracker.h): a replay of tracks has no tracker's bin to count them. Once a bin, however often
  // this is asked of it.
  amd::CountReplayedTracks(app.telemetry_replay.get(), app.pipeline.dsplaytracker_bin.bin);
  // The application asks this of a stage's context once the stage's bins stand and before a picture
  // flows, and of AMD's sides it is the one asked then. Where the stitcher's bin makes Program a copy of
  // a ten-bit panorama, the copy's converter is given here what the shared builder does not give it
  // (PanoramaCopy.h, unit 26).
  return amd::PreparePanoramaCopy(app.pipeline.hmstitcher_bin);
}

std::optional<std::string> LowMemoryDetectorFile(const std::filesystem::path&, const std::vector<std::string>&) {
  // The profile keeps the file in force. NVIDIA's takes the FP16 file of a bundled detector; the
  // difference is kept on purpose.
  return std::nullopt;
}

absl::StatusOr<std::unique_ptr<FrameSampler>> CreateFrameSampler(
    _AppCtx*,
    const std::filesystem::path&,
    const std::filesystem::path&,
    uint64_t,
    size_t,
    int,
    int) {
  return amd::Unsupported("hm::application::CreateFrameSampler", "sampling frames for a quantized detector");
}

absl::Status VerifyFrameSamples(const std::filesystem::path&) {
  return amd::Unsupported("hm::application::VerifyFrameSamples", "verifying sampled frames");
}
} // namespace hm::application
