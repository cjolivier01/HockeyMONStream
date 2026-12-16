#pragma once

#include "cupano/pano/controlMasks.h"
#include "cupano/pano/controlMasksN.h"

namespace hm::stitching {

// The hm-cupano class a setting of stitching.use_cuda_pano_n builds, as a log
// line or a benchmark's record names it.
inline const char* PanoStitcherClassName(bool use_cuda_pano_n) {
  return use_cuda_pano_n ? "CudaStitchPanoN" : "CudaStitchPano";
}

// Two cameras' control masks in the form hm-cupano's N-camera stitcher takes:
// the same maps and positions, and the seam as a camera index per pixel, 0
// where camera 0 is used and 1 where camera 1 is. ControlMasks holds the seam
// the other way round, 1 for camera 0. Nothing is copied but the seam. Masks
// that are not valid, or whose seam is not one 8-bit channel, give masks that
// are not valid, which the stitcher refuses.
inline hm::pano::ControlMasksN ControlMasksForN(const hm::pano::ControlMasks& masks) {
  hm::pano::ControlMasksN result;
  if (!masks.is_valid() || masks.whole_seam_mask_image.type() != CV_8UC1)
    return result;
  result.img_col = {masks.img1_col, masks.img2_col};
  result.img_row = {masks.img1_row, masks.img2_row};
  result.positions = masks.positions;
  result.whole_seam_mask_indexed = 1 - masks.whole_seam_mask_image;
  return result;
}

} // namespace hm::stitching
