// The detection benchmark's two answers and its count for AMD (DetectionBenchmark.h of this directory).
// docs/gpu-backend-one-application-plan.md, unit 31c.
#include "src/apps/hstream-cli/amd_sides/DetectionBenchmark.h"

#include <gstnvdsmeta.h>

#include "src/apps/hstream-cli/AssetConfigPath.h"
#include "src/apps/hstream-cli/DetectionBenchmark.h"
#include "src/apps/hstream-cli/amd_sides/DetectorRequest.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace hm::application::amd::benchmark {
namespace {
namespace fs = std::filesystem;

// The name a detector is marked with once what leaves it is counted.
constexpr char kCounted[] = "hstream-amd-detections-counted";

// Counts the objects of the detector's component on a buffer that leaves the detector; `data` is the
// component. The buffer's metadata is read where it is, on the thread that pushes the buffer.
GstPadProbeReturn Count(GstPad*, GstPadProbeInfo* info, gpointer data) {
  guint64 objects = 0;
  if (NvDsBatchMeta* batch = gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info)))
    for (GList* frame = batch->frame_meta_list; frame; frame = frame->next)
      for (GList* node = static_cast<const NvDsFrameMeta*>(frame->data)->obj_meta_list; node; node = node->next)
        objects += static_cast<const NvDsObjectMeta*>(node->data)->unique_component_id == GPOINTER_TO_INT(data);
  run::Detections(objects);
  return GST_PAD_PROBE_OK;
}
} // namespace

absl::StatusOr<std::string> SelectedDetector(const YAML::Node& detector, const fs::path& config_directory) {
  const auto request = DetectorRequestOfSection(detector, config_directory);
  if (!request.ok())
    return request.status();
  // The file's name as the section names it: the request's is the file system's own name for the file.
  const fs::path named =
      hm::pipeline_internal::resolve_asset_config_path(detector["config-file"].Scalar(), config_directory);
  // The file as the detector is compiled from it: a document of this call's own.
  const auto inference = ReadDetectorInference(*request);
  if (!inference.ok())
    return inference.status();
  const std::string precision = hm::pipeline_internal::requested_detector_precision(*inference);
  if (precision.empty())
    return absl::InvalidArgumentError("Cannot tell the detector precision of " + request->inference_file.string());
  return "config=" + named.filename().string() + " precision=" + precision +
      " tiled=" + (request->tiling.has_value() ? "1" : "0");
}

std::string Record(const std::string& selected, const fs::path& model) {
  return "HSTREAM_DETECTION_BENCHMARK backend=amd source=va-stereo " + selected +
      " sink=discard model=" + model.string();
}

absl::Status Report(
    const YAML::Node& detector,
    const fs::path& config_directory,
    const std::string& selected,
    const ModelOf& model) {
  const auto request = DetectorRequestOfSection(detector, config_directory);
  if (!request.ok())
    return request.status();
  const auto runs = model(*request);
  if (!runs.ok())
    return absl::Status(
        runs.status().code(), "The detection benchmark's record: " + std::string(runs.status().message()));
  g_print("%s\n", Record(selected, *runs).c_str());
  run::ReportDetections();
  return absl::OkStatus();
}

bool CountDetections(GstElement* detector, int component) {
  if (!detector || !run::DetectionsReported())
    return false;
  if (g_object_get_data(G_OBJECT(detector), kCounted))
    return true;
  GstPad* out = gst_element_get_static_pad(detector, "src");
  if (!out)
    return false;
  gst_pad_add_probe(out, GST_PAD_PROBE_TYPE_BUFFER, Count, GINT_TO_POINTER(component), nullptr);
  gst_object_unref(out);
  g_object_set_data(G_OBJECT(detector), kCounted, GINT_TO_POINTER(1));
  return true;
}

} // namespace hm::application::amd::benchmark
