#pragma once

#include "nvbufsurface.h"
#include "nvdsmeta.h"

#include <string>

#include "absl/status/status.h"

#define MAX_LABEL_SIZE 128

typedef struct DsFieldMaskCtx DsFieldMaskCtx;

// Init parameters structure as input, required for instantiating dsfieldmask_lib
typedef struct {
  std::string detection_mask_file;
  float raise_bbox_center_by_height_ratio{0.0F};
  float lower_bbox_bottom_by_height_ratio{0.0F};
  bool require_existing_mask{false};
  std::string expected_mask_fingerprint;
} DsFieldMaskInitParams;

// Initialize library context
DsFieldMaskCtx* DsFieldMaskCtxInit(DsFieldMaskInitParams* init_params);

absl::Status DsFieldMaskProcessFrame(
    NvBufSurface* surface,
    size_t frame_index,
    NvDsFrameMeta* frame_meta,
    DsFieldMaskCtx* ctx,
    bool draw);

// Prunes a frame with the saved mask its context holds for the frame's output, calibration and authorization.
// Playback's reader fills the context first (PlayedMaskReader.h). A context that is not filled is refused.
absl::Status DsFieldMaskProcessSavedFrame(NvDsFrameMeta* frame, DsFieldMaskCtx* ctx);

// Deinitialize library context
void DsFieldMaskCtxDeinit(DsFieldMaskCtx* ctx);
