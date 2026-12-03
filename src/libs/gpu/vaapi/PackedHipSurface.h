#pragma once

#include <nvbufsurface.h>

#include "absl/status/statusor.h"
#include "hstream/src/libs/dsbase/SdkEnumCode.h"
#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"

namespace hm::gpu {
inline absl::StatusOr<PackedRgb> DescribePackedHipEntry(const NvBufSurfaceParams& entry) {
  const auto& planes = entry.planeParams;
  const uint64_t row_bytes = static_cast<uint64_t>(entry.width) * 4;
  const uint64_t extent = static_cast<uint64_t>(entry.pitch) * (entry.height - 1) + row_bytes;
  if (!entry.dataPtr || dsbase::SdkEnumCode(entry.layout) != NVBUF_LAYOUT_PITCH || entry.width == 0 ||
      entry.width >= (1u << 24) || entry.height == 0 || entry.height >= (1u << 24) || entry.pitch < row_bytes ||
      planes.num_planes != 1 || planes.offset[0] || planes.pitch[0] != entry.pitch || planes.width[0] != entry.width ||
      planes.height[0] != entry.height || planes.bytesPerPix[0] != 4 || extent > planes.psize[0] ||
      planes.psize[0] > entry.dataSize)
    return absl::InvalidArgumentError("Invalid packed RGB geometry or pitch");
  PixelFormat format;
  switch (dsbase::SdkEnumCode(entry.colorFormat)) {
    case NVBUF_COLOR_FORMAT_RGBA:
      format = PixelFormat::kRgba8;
      break;
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020:
      format = PixelFormat::kRgb10A2;
      break;
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709:
    case NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_2020:
      format = PixelFormat::kBgr10A2;
      break;
    default:
      return absl::InvalidArgumentError("Packed surface must be RGBA, RGB10A2 or BGR10A2");
  }
  return PackedRgb{entry.dataPtr, entry.pitch, static_cast<int>(entry.width), static_cast<int>(entry.height), format};
}
// Check a borrowed descriptor against the actual allocation before launching a writer.
inline absl::Status ValidatePackedHipStorage(const NvBufSurfaceParams& entry, unsigned gpu_id) {
  hipPointerAttribute_t attrs{};
  if (hipPointerGetAttributes(&attrs, entry.dataPtr) != hipSuccess || attrs.type != hipMemoryTypeDevice ||
      attrs.device != static_cast<int>(gpu_id))
    return absl::InvalidArgumentError("Packed pixels must belong to the configured HIP device");
  hipDeviceptr_t base{};
  size_t bytes = 0;
  if (hipMemGetAddressRange(&base, &bytes, entry.dataPtr) != hipSuccess)
    return absl::InvalidArgumentError("Cannot determine the bounds of packed HIP storage");
  const auto offset = reinterpret_cast<uintptr_t>(entry.dataPtr) - reinterpret_cast<uintptr_t>(base);
  if (offset > bytes || entry.dataSize > bytes - offset)
    return absl::InvalidArgumentError("Packed pixel descriptor exceeds its HIP allocation");
  return absl::OkStatus();
}

// The owner determines whether the entry is an exclusively owned output or an already filled input.
inline absl::StatusOr<PackedRgb> DescribePackedHipSurface(const NvBufSurface& surface) {
  if (surface.batchSize != 1 || !surface.surfaceList || dsbase::SdkEnumCode(surface.memType) != NVBUF_MEM_CUDA_DEVICE)
    return absl::InvalidArgumentError("Expected one HIP device surface");
  return DescribePackedHipEntry(surface.surfaceList[0]);
}
} // namespace hm::gpu
