#pragma once

#ifndef HSTREAM_USE_HIP
#include <cuda_runtime.h>
#include <cstring>
#include <nppi.h>
#endif

#include <iostream>
#include <optional>
#include <vector>

#include "hstream/src/libs/common/Surface.h"
#include "nvdsmeta.h"

#include "hockeymon/csrc/play_tracker/BoxUtils.h"

namespace hm {

inline bool CUDA_CHECK_(gint e, gint iLine, const gchar* szFile) {
  if (e != cudaSuccess) {
    std::cout << "CUDA runtime error " << e << " at line " << iLine << " in file " << szFile << std::endl;
    return false;
  }
  return true;
}

#define cuda_ck(call) CUDA_CHECK_(call, __LINE__, __FILE__)

#define BAIL_IF_FALSE(x, err, code) \
  do {                              \
    if (!(x)) {                     \
      err = code;                   \
      goto bail;                    \
    }                               \
  } while (0)

/**
 * Function to get core Dewarper library version.
 *
 * @return  The version number.
 */
uint32_t gst_videoprep_version();

std::vector<std::optional<hm::BBox>> get_object_boxes_by_frame(
    NvDsBatchMeta* batch_meta,
    int class_id_low,
    int class_id_hi);

#ifdef HSTREAM_USE_HIP
inline cudaStream_t MakeCropResizeContext(cudaStream_t stream, int /*gpu_id*/) {
  return stream;
}

// The cropper's RGBA diagnostic uses the existing GPU stream and writes
// only the destination rectangle. Pixel storage remains on the device.
CudaStatus cropAndResizeNvBufSurface(
    const hm::surface::Surface& input,
    const BBox& source,
    hm::surface::Surface output,
    const BBox& destination,
    cudaStream_t stream);
#else
cudaError_t mapNppStatusToCudaError(const NppStatus& status);

CudaStatus cropSurface(
    const hm::surface::Surface& in_surface,
    const hm::BBox& src_rect,
    hm::surface::Surface out_surface,
    const NppStreamContext& nppStreamContext);

CudaStatus rotateNvBufSurfaceWithNPP(
    const hm::surface::Surface& in_surface,
    const hm::BBox& src_rect,
    hm::surface::Surface out_surface,
    const hm::BBox& dest_rect,
    float angleDegrees,
    const Point& anchor_point,
    const NppStreamContext& nppStreamContext);

CudaStatus cropAndResizeNvBufSurface(
    const hm::surface::Surface& in_surface,
    const BBox& src_rect,
    hm::surface::Surface out_surface,
    const BBox& dest_rect,
    const NppStreamContext& nppStreamContext);

inline NppStreamContext MakeCropResizeContext(cudaStream_t stream, int gpu_id) {
  NppStreamContext context;
  std::memset(&context, 0, sizeof(context));
  context.hStream = stream;
  context.nStreamFlags = 0;
  context.nCudaDeviceId = gpu_id;
  return context;
}

template <typename T>
inline NppiSize get_nppisize(const T& box) {
  return NppiSize{.width = (int)box.width(), .height = (int)box.height()};
}

inline NppiRect get_nppirect(const hm::surface::Surface& surface) {
  return NppiRect{.x = 0, .y = 0, .width = (int)surface.width(), .height = (int)surface.height()};
}

template <typename T>
inline NppiRect get_nppirect(const T& box) {
  return NppiRect{.x = (int)box.left, .y = (int)box.top, .width = (int)box.width(), .height = (int)box.height()};
}

#endif

} // namespace hm
