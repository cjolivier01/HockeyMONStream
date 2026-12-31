#pragma once

#include <gst/gst.h>
#include <gstnvdsmeta.h>

#include "absl/status/status.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "hstream/src/apps/apps-common/deepstream_primary_gie.h"
#include "hstream/src/apps/apps-common/deepstream_tracker.h"
#include "hstream/src/libs/tracking/NativeTracker.h"
#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"

// The three bins of Program's detection for AMD, as the application's builders fill their structs
// (deepstream_primary_gie.h, deepstream_dsfieldmask.h, deepstream_tracker.h). Each bin holds one element,
// the one the AMD launcher's graph has at that place and made by the launcher's own function for it
// (CreatePanoramaInfer, CreateSavedFieldMask, CreatePanoramaTracker), under the names NVIDIA's bin and
// element have, with the element's pads `sink` and `src` as the bin's. No queue and no converter stands
// inside: the launcher's graph has none between the three.
//
// A builder writes its struct only where it succeeds, and then whole: the bin and the element, and null
// for the members NVIDIA's bin has besides. Where it fails nothing it made is left alive.
//
// What leaves the detector's bin carries the border an object has when it leaves the SDK's detector
// element, and so does what leaves the tracker's: an object the SDK's tracker element adds itself leaves it
// with the border its class's detected objects have (GiveDetectionBorders). The application's Program
// cropper draws a player's box in the colour the player's object has, and the AMD launcher's detector and
// tracker give an object none.
// docs/gpu-backend-one-application-plan.md, units 25 and 27.
namespace hm::application::amd {

// The detector's bin, `primary_gie_bin`, around the detector of the configuration's request, which is
// named `primary_gie`: the detector model preparation kept for that request, where no other bin has it,
// or one `make` makes now (PreparedDetector.h). The kept detector stays kept: the bin of a pipeline that
// is built again gets the same element. What the request's reading refuses is refused here.
absl::Status BuildDetectorBin(const NvDsGieConfig* config, const DetectorMaker& make, NvDsPrimaryGieBin* bin);

// The border a detected object has when it leaves the SDK's detector element: width 3, red and opaque,
// and no background. Every object of `component` in `batch` gets it; an object of another component is
// left as it is. Returns how many objects got one. It writes under the batch's own lock, into the
// metadata every reference of the buffer shares: where the objects were written, and whether or not the
// buffer may be written.
//
// The detector's bin calls it for every buffer that leaves its detector, before the mask and the tracker
// see the objects, with the component the detector says its objects carry (DescribePanoramaInfer). For an
// element that is no panorama detector, a test's, the component is the section's where it names one, and
// without one nothing is given. The tracker's bin calls it for every buffer that leaves its tracker, with
// the component it tracks: on a frame the detector passed by, the objects are the tracker's own.
guint GiveDetectionBorders(NvDsBatchMeta* batch, int component);

// The two ratios a detection is tested against the rink mask with, as the mask's bin is built with them:
// the two properties the configurator wrote into the mask's section, each one's text read as a double and
// narrowed, and the last one named where a name stands twice. An error where a ratio is not set or is no
// finite number, and for any other property but `require-existing-mask`, which is refused by its name in
// the builder's. The mask's element has no property to ask afterwards, so what is said of a built bin's
// ratios (the player scan's report: ScanGraph.h, unit 31f) is read by this one function too.
struct MaskRatios {
  float raise_bbox_center_by_height_ratio;
  float lower_bbox_bottom_by_height_ratio;
};
absl::StatusOr<MaskRatios> MaskRatiosOf(const NvDsDsFieldMaskConfig& config);

// The field mask's bin, `dsfieldmask_bin`, around the reader of a game's saved rink mask, which is named
// `dsfieldmask0`. The game is the one whose saved mask the configuration names (`detection_mask_file`),
// and the two ratios a detection is tested with are the two properties the configurator wrote
// (MaskRatiosOf); a configuration without either is refused, and so is any other property but
// `require-existing-mask`, which changes nothing here: this reader always requires the saved mask and
// makes none.
absl::Status BuildFieldMaskBin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin);

// The tracker's bin, `tracking_bin`, around the panorama's tracker, which is named `tracking_tracker`.
// Nothing of the configuration is taken: its library, its file and its sizes name NVIDIA's tracker.
// What it turns on that this tracker does not do is refused by name: appearance reassociation, an input
// tensor and sub-batches. `tuning` is the launch's `runtime.amd.tracker` and `component` the component
// of the detector whose objects are tracked: neither is in the configuration the builder is handed, so
// its caller reads both from the launch the bin belongs to.
absl::Status BuildTrackerBin(
    const NvDsTrackerConfig* config,
    const hm::tracking::TrackerConfig& tuning,
    int component,
    NvDsTrackerBin* bin);

// How many tracked objects have left the tracker of a bin BuildTrackerBin made since it was made. Zero
// for a bin it did not make. The same count goes to the run's record as it is made (RunRecord.h), which
// says it in the run's last line.
guint64 TrackObservations(const NvDsTrackerBin& bin);

// What a seam's builder hands the application for the status of one of these: TRUE for a bin that was
// built, and nothing said. For one that was not, FALSE, with one line on stderr: the status's own words
// where they are the AMD application's refusal of a thing by name, and otherwise
// "The AMD application could not make WHAT (FUNCTION): STATUS".
gboolean Built(const char* function, const char* what, const absl::Status& status);

} // namespace hm::application::amd
