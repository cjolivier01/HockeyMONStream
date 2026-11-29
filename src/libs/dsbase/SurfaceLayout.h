#pragma once

// The plane layout the AMD surface library gives each colour format, and the
// surface format its buffer pool makes of video caps. NVIDIA publishes neither
// rule. Both follow what DeepStream 9.2 does on x86, as SurfaceBehaviourTest
// prints it there, so that a surface looks the same to its consumers on either
// backend.

#include <gst/video/video.h>

#include <cstdint>

#include "nvbufsurface.h"

namespace hm::dsbase {

struct PlaneLayout {
  uint32_t width;
  uint32_t height;
  uint32_t pitch;
  uint32_t offset;
  uint32_t size;
  uint32_t bytes_per_pixel;
};

struct SurfaceLayout {
  uint32_t planes;
  PlaneLayout plane[3];
  uint32_t size;
};

// False for a format this library does not allocate.
bool LayoutOf(NvBufSurfaceColorFormat format, uint32_t width, uint32_t height, SurfaceLayout* layout);

// The surface format for buffers of these caps. False for caps the pool does
// not take.
bool FormatOfCaps(const GstVideoInfo& info, NvBufSurfaceColorFormat* format);

} // namespace hm::dsbase
