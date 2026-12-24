#pragma once

// The layout of the field-mask context, which dsfieldmask_lib.h only names.
// Two sources fill one. dsfieldmask_lib.cpp, which NVIDIA's plugin compiles,
// includes this after every header it needs, and compiles to the object it
// would with the definition written in place. PlayedMaskReader.cpp gives a
// context the mask playback takes for a frame, and no NVIDIA product links
// that source.

#include <opencv2/core.hpp>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "dsfieldmask_lib.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

struct DsFieldMaskCtx {
  DsFieldMaskInitParams initParams;
  size_t total_frame_count{0};
  cv::Mat detection_bit_mask;
  cv::Mat detection_u8_mask;
  cv::Point2f detection_mask_centroid;
  cv::Rect2i field_box;
  bool logged_mask_size_mismatch{false};
  std::string loaded_output_generation;
  std::string saved_hugin_generation;
  std::string loaded_output_authorization_id;
  std::optional<std::string> superseded_output_generation;
  std::string superseded_output_authorization_id;
  std::unique_ptr<hm::stitching::FieldMaskPublicationAuthorityMonitor> superseded_authority_monitor;
  std::string calibration_invalidation_id;
  std::optional<std::filesystem::file_time_type> required_mask_mtime;
  uintmax_t required_mask_size{0};
};
