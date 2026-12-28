#pragma once

#include "absl/status/status.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"

// The Program path's copy of a ten-bit panorama, on AMD.
//
// Where a stitched archive is written from a ten-bit stitch, the application's stitcher bin gives the
// stitcher's ten-bit panorama to a tee. The archive takes the panorama as it is. Program works in
// eight-bit RGBA, so the bin's builder, which both backends share, puts a converter of the SDK's name
// behind the tee for Program, `hmstitcher_program_converter`, with a caps filter for RGBA behind it,
// `hmstitcher_program_caps`, and sets the converter's device and memory type and nothing else. On AMD
// that converter is the HIP one (gst-dsxvideoconvert/hip). Two things that the AMD launcher does in the
// graph it builds itself are then still to do, and they are done here:
//
//   The converter makes its pictures from a pool whose bound its caller names, and refuses its caps
//   without one. The bound is one picture, as the launcher's: the Program path takes one panorama at a
//   time, and a copy is a whole panorama of device memory.
//
//   A frame leaves the converter without its pipeline size: the batch layer's copy of a frame's metadata
//   does not carry it. NVIDIA's mask element fills it in from the surface. On AMD the detector comes
//   first and holds a frame's pipeline size to the frame's own, so each frame is given its own size
//   back as it leaves the caps filter.
//
// docs/gpu-backend-one-application-plan.md, unit 26.
namespace hm::application::amd {

// The pool bound of the copy's converter.
inline constexpr guint kPanoramaCopyPictures = 1;

// Prepares the copy of a stitcher bin that has one: once the application's bins stand, before a picture
// flows, and once for a bin. A bin without the converter, which is every bin but that of a stitched
// archive from a ten-bit stitch, is left as it is.
// A failed precondition where the bin's converter takes no pool bound or its caps filter has no pad to
// leave by: the bin is then not the one this was written for.
absl::Status PreparePanoramaCopy(const HmStitcherBin& bin);

} // namespace hm::application::amd
