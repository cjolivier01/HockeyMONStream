// The names of the backend's elements, the detector's and the tracker's bins and the player scan's graph
// for AMD, in the one application (FactoryTable.h, deepstream_primary_gie.h, deepstream_tracker.h,
// DeepStreamPlayerFrameScan.h).
//
// The detector's bin and the tracker's are made (unit 25, ProgramBins.h): each holds the element the AMD
// launcher's graph has at that place, made by the launcher's own function. What a builder needs and is not
// handed, the launch's `runtime.amd` and the detector whose objects the tracker tracks, it reads from the
// context its bin belongs to (ResolvedDocument.h).
//
// No element of a graph is named by a factory's name here: such a name is refused where it is asked for,
// and what is handed back is a name no factory has. Two names are asked while a launch is configured and
// are answered: the converter of a launch whose configuration names none, and the H.264 encoder of an
// archive the configurator would write as H.264 (unit 26).
//
// The player scan's graph is what the shared scan asks of the context whose pipeline was just built
// (unit 31f, ScanGraph.h).
// docs/gpu-backend-one-application-plan.md, units 22, 23, 25, 26 and 31f.
#include "src/apps/apps-common/FactoryTable.h"

#include <filesystem>
#include <mutex>
#include <string>

#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/program/AmdProgramSettings.h"
#include "hstream/src/libs/program/VideoConverter.h"
#include "src/apps/hstream-cli/DeepStreamPlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/EncoderLimits.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"
#include "src/apps/hstream-cli/amd_sides/ProgramBins.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/ReplayTracker.h"
#include "src/apps/hstream-cli/amd_sides/ResolvedDocument.h"
#include "src/apps/hstream-cli/amd_sides/ScanGraph.h"
#include "src/apps/hstream-cli/deepstream_app.h"

using hm::application::amd::SayUnsupported;

namespace {
// The context a bin is being made for and its launch's `runtime.amd`.
struct Launch {
  HmApp* context;
  hm::program::AmdProgramSettings settings;
};

absl::StatusOr<Launch> LaunchOf(const void* bin, const char* what) {
  HmApp* context = hm::application::amd::ContextOf(bin);
  if (!context)
    return absl::InternalError(std::string(what) + " is no part of a pipeline of the stage the application is on");
  auto settings = hm::program::ResolveAmdProgramSettings(context->configurator().config());
  if (!settings.ok())
    return settings.status();
  return Launch{context, *settings};
}

// The component of the detector whose objects a context's tracker tracks: the detector's section's where
// it names one, else its inference file's own, as the detector itself takes it.
absl::StatusOr<int> DetectorsComponent(const NvDsGieConfig& detector) {
  const auto request = hm::application::amd::DetectorRequestOfConfig(detector);
  if (!request.ok())
    return request.status();
  if (request->component)
    return *request->component;
  const auto inference = hm::application::amd::ReadDetectorInference(*request);
  if (!inference.ok())
    return inference.status();
  const YAML::Node property = (*inference)["property"];
  const YAML::Node id = property.IsDefined() && property.IsMap() ? property["gie-unique-id"] : YAML::Node();
  try {
    if (id.IsDefined() && id.IsScalar())
      return id.as<int>();
  } catch (const YAML::Exception&) {
  }
  return absl::InvalidArgumentError(
      "The detector's inference file " + request->inference_file.string() + " names no gie-unique-id");
}
} // namespace

namespace hm::factories {
const char* SourceBatchDemux() {
  SayUnsupported("hm::factories::SourceBatchDemux", "naming the demux behind its sources");
  return "";
}

const char* FieldMask() {
  SayUnsupported("hm::factories::FieldMask", "naming the field mask's element");
  return "";
}

const char* H264ArchiveEncoder() {
  // The VA H.264 encoder of the launch's device, `runtime.amd.gpu_id`: a VA factory is bound to one render
  // node, so the name is that device's own. The configurator asks while it completes the configuration,
  // where the document holds the layers' `runtime.amd` already. A name that was found is kept for the
  // process, whose launches have one device. Where there is no stage to ask, or the device has no such
  // encoder, the name is one no factory has, and the configurator ends the launch by it.
  static std::mutex mutex;
  static std::string name;
  std::lock_guard<std::mutex> lock(mutex);
  if (name.empty()) {
    const auto document = hm::application::amd::ResolvedDocument();
    const auto amd = document.ok() ? hm::program::ResolveAmdProgramSettings(*document)
                                   : absl::StatusOr<hm::program::AmdProgramSettings>(document.status());
    const auto node = amd.ok() ? hm::gpu::VaOutputPool::RenderNodeForDevice(amd->gpu_id)
                               : absl::StatusOr<std::filesystem::path>(amd.status());
    if (node.ok())
      name = hm::application::amd::VaEncoderFactory(false, *node);
  }
  // Once a name is kept it is never written again, so its text stays where it is.
  return name.empty() ? "" : name.c_str();
}

const char* SinkWithItsOwnWindow() {
  SayUnsupported("hm::factories::SinkWithItsOwnWindow", "naming a sink that has a window of its own");
  return "";
}

const char* DefaultVideoConverter() {
  // The converter the AMD graphs are made with.
  return hm::deepstream::kDsxVideoConvertElement;
}

const char* PlayerAnalytics() {
  SayUnsupported("hm::factories::PlayerAnalytics", "naming the player analytics' element");
  return "";
}
} // namespace hm::factories

gboolean create_primary_gie_bin(NvDsGieConfig* config, NvDsPrimaryGieBin* bin) {
  namespace amd = hm::application::amd;
  constexpr char kFunction[] = "create_primary_gie_bin";
  constexpr char kWhat[] = "the detector's bin";
  if (!config || !bin)
    return amd::Built(
        kFunction, kWhat, absl::InvalidArgumentError("no configuration or no bin was handed to the builder"));
  const auto launch = LaunchOf(bin, kWhat);
  if (!launch.ok())
    return amd::Built(kFunction, kWhat, launch.status());
  // The detector model preparation kept for this configuration, which a pipeline that is built again
  // gets too; where none is kept, or a bin that still stands has it, one made now, with no stop to
  // interrupt the compile.
  const amd::DetectorMaker make = amd::PanoramaDetectorMaker(
      launch->settings.maximum_inference_io_bytes, launch->settings.model_cache, std::function<bool()>());
  return amd::Built(kFunction, kWhat, amd::BuildDetectorBin(config, make, bin));
}

gboolean create_tracking_bin(NvDsTrackerConfig* config, NvDsTrackerBin* bin) {
  namespace amd = hm::application::amd;
  constexpr char kFunction[] = "create_tracking_bin";
  constexpr char kWhat[] = "the tracker's bin";
  if (!config || !bin)
    return amd::Built(
        kFunction, kWhat, absl::InvalidArgumentError("no configuration or no bin was handed to the builder"));
  const auto launch = LaunchOf(bin, kWhat);
  if (!launch.ok())
    return amd::Built(kFunction, kWhat, launch.status());
  // A launch that replays a recording's detections tracks them: the component is the recording's detector's,
  // and its interval is held to the tracker's lost-frame budget (ReplayTracker.h).
  if (const auto& replay = launch->context->telemetry_replay)
    return amd::Built(kFunction, kWhat, amd::BuildReplayTrackerBin(config, launch->settings.tracker, *replay, bin));
  if (!launch->context->config.primary_gie_config.enable)
    return amd::Built(kFunction, kWhat, amd::Unsupported(kFunction, "tracking without the detector"));
  const auto component = DetectorsComponent(launch->context->config.primary_gie_config);
  if (!component.ok())
    return amd::Built(kFunction, kWhat, component.status());
  return amd::Built(kFunction, kWhat, amd::BuildTrackerBin(config, launch->settings.tracker, *component, bin));
}

std::shared_ptr<hm::pipeline::PlayerFrameScanGraph> hm::pipeline::DeepStreamPlayerFrameScanGraph(AppCtx* app) {
  // The scan's graph over the context's pipeline, which is built by now (unit 31f, ScanGraph.h). Nothing
  // for no context, for which the shared scan says that it has no pipeline.
  return hm::application::amd::scan::GraphOf(app);
}
