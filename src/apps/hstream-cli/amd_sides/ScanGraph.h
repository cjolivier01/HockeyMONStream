#pragma once

#include <gst/gst.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/libs/detection/TileInference.h"
#include "src/apps/hstream-cli/PlayerFrameScan.h"

struct _AppCtx;
typedef struct _AppCtx AppCtx;

// The player scan's graph for AMD, in the one application: what the scan both applications share asks of
// the graph that runs it (PlayerFrameScan.h, PlayerFrameScanGraph), answered from the application's context
// as the AMD launcher's scan answers it from its own graph (AmdPlayerFrameScan.cpp), so that the two programs
// say one report of one game under one compiled detector.
//
//   the rotation             the stitcher's section's, as NVIDIA's side reads it
//   the detector's inputs    the MIGraphX model identity (PlayerFrameDetectorIdentity.h) of the inference file
//                            with its text, the component the detector's objects carry, the ONNX model the
//                            detector says it runs, the label file the inference file names, and what the
//                            launch adds to the detector's own configuration, in the launcher's words
//   what was compiled        the compiled program's key in the model cache
//   the component            the detector's own word
//   the elements             the pipeline; the detector's ELEMENT, not its bin; the mask's bin; the
//                            stitcher's canvas limit; the mask's two ratios as its bin's builder read them;
//                            and that the mask is required, which AMD's reader of a saved mask always does
//
// The detector is described by its element because the scan puts its gate at that element's pad `sink`, and
// the gate has to stand behind the bin's own pad: the pairs the gate drops are counted there (GatedPairs.h),
// and describing the graph begins that count.
//
// Everything the scan asks for after the graph has stopped is copied when the adapter is made, on the thread
// that builds the graph, and the two answers the scan asks from the streaming thread read those copies under
// no lock. The inference file's text is read then: the detector was prepared from that file before the graph
// was made, and the identity is refused for a file that no longer holds the text, also when the scan asks
// again at its end.
//
// A scan identifies what was compiled by the program's key, which only the model cache gives. A detector
// without one is refused in the AMD launcher's sentence where the scan first asks for the detector's
// identity, which is before a graph runs.
// docs/gpu-backend-one-application-plan.md, unit 31f.
namespace hm::application::amd::scan {

// What a prepared detector's element says it detects with: the element's own word
// (hm::program::DescribePanoramaInfer), or a test's.
using ModelOf = std::function<absl::StatusOr<hm::program::PanoramaInferModel>(GstElement*)>;

// What a launch adds to the detector's own configuration, in the words the AMD launcher's scan gives the
// model identity (AmdPlayerFrameScan.cpp): two-tile inference's two numbers, or that it is off.
// amd_scan_text_test holds the statements to the launcher's.
std::string DetectorSettings(const std::optional<hm::detection::TileInferenceSettings>& tiling);

// The two ratios a detection is tested against the mask with, as the builder of the mask's bin reads them
// from its section's properties (ProgramBins.cpp, BuildFieldMaskBin): each one's text read as a double and
// narrowed, the last one named where a name stands twice. The mask's element has no property to ask.
// amd_scan_text_test holds the reading of one ratio to the builder's. An error where a ratio is not set
// or is no finite number, in the builder's words.
struct MaskRatios {
  float raise_bbox_center_by_height_ratio;
  float lower_bbox_bottom_by_height_ratio;
};
absl::StatusOr<MaskRatios> MaskRatiosOf(const NvDsDsFieldMaskConfig& config);

// The sentence the AMD launcher's scan ends a launch with whose detector was compiled without the model
// cache (AmdPlayerFrameScan.cpp); amd_scan_text_test holds it to the launcher's text.
inline constexpr char kScanNeedsTheModelCache[] =
    "A player scan identifies its detector by the compiled model's cache key: enable runtime.amd.model_cache";

// The scan's graph of a context whose pipeline is built: what hm::pipeline::DeepStreamPlayerFrameScanGraph
// hands the application on AMD. Null for no context. What cannot be read of the context's detector is
// kept and answered where the scan asks for the detector's identity; what is missing of its graph is
// answered where the scan asks for the elements. `model` is asked once, here, of the detector the context's
// bin houses.
std::shared_ptr<hm::pipeline::PlayerFrameScanGraph> GraphOf(
    AppCtx* app,
    const ModelOf& model = hm::program::DescribePanoramaInfer);

} // namespace hm::application::amd::scan
