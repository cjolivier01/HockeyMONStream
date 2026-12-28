// The names of the backend's elements, the detector's and the tracker's bins and the player scan's graph
// for AMD, in the one application (FactoryTable.h, deepstream_primary_gie.h, deepstream_tracker.h,
// DeepStreamPlayerFrameScan.h). No graph is built yet, so no element of one is named: such a name is
// refused where it is asked for, and what is handed back is a name no factory has. One name is asked
// while a launch is configured and is answered: the converter of a launch whose configuration names none.
// docs/gpu-backend-one-application-plan.md, units 22 and 23.
#include "src/apps/apps-common/FactoryTable.h"

#include "hstream/src/libs/program/VideoConverter.h"
#include "src/apps/hstream-cli/DeepStreamPlayerFrameScan.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/deepstream_app.h"

using hm::application::amd::SayUnsupported;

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
  SayUnsupported("hm::factories::H264ArchiveEncoder", "naming an archive's H.264 encoder");
  return "";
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

gboolean create_primary_gie_bin(NvDsGieConfig*, NvDsPrimaryGieBin*) {
  SayUnsupported("create_primary_gie_bin", "the detector's bin");
  return FALSE;
}

gboolean create_tracking_bin(NvDsTrackerConfig*, NvDsTrackerBin*) {
  SayUnsupported("create_tracking_bin", "the tracker's bin");
  return FALSE;
}

std::shared_ptr<hm::pipeline::PlayerFrameScanGraph> hm::pipeline::DeepStreamPlayerFrameScanGraph(AppCtx*) {
  SayUnsupported("hm::pipeline::DeepStreamPlayerFrameScanGraph", "the player scan's graph");
  return nullptr;
}
