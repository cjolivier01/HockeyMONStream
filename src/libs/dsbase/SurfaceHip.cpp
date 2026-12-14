// NvBufSurfaceCreate, NvBufSurfaceDestroy and NvBufSurfaceCopy on HIP.
//
// NVIDIA publishes their declarations in nvbufsurface.h and not the library
// behind them. These are the three allocation functions first-party code
// calls. The memory is device memory of the process's GPU runtime, under the
// names the header gives it: NVBUF_MEM_DEFAULT and NVBUF_MEM_CUDA_DEVICE. Any
// other memory type is refused.
//
// SurfaceBehaviourTest holds these to what the SDK's own library does.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/dsbase/SurfaceLayout.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"

namespace {
// Selects a device for the calling thread and puts the previous one back.
class DeviceScope {
 public:
  explicit DeviceScope(uint32_t device) {
    restore_ = cudaGetDevice(&previous_) == cudaSuccess;
    selected_ = cudaSetDevice(static_cast<int>(device)) == cudaSuccess;
  }
  ~DeviceScope() {
    if (restore_ && selected_)
      (void)cudaSetDevice(previous_);
  }
  bool ok() const {
    return selected_;
  }

 private:
  int previous_{0};
  bool restore_{false};
  bool selected_{false};
};

// What NvBufSurfaceCreate allocated for one descriptor. Consumers write the
// descriptor they are handed: numFilled, and the stitcher its canvas's logical
// size. So destroy frees by this record, on the device it was made on, and not
// by what the descriptor says when it comes back.
struct Allocation {
  uint32_t device{0};
  NvBufSurfaceParams* entries{nullptr};
  std::vector<void*> memory;
};

struct Registry {
  std::mutex mutex;
  std::unordered_map<const NvBufSurface*, Allocation> surfaces;
};

// Never destroyed: a pool may release its surfaces after static destructors
// have begun.
Registry& registry() {
  static auto* instance = new Registry;
  return *instance;
}

// Counts down to the surface a test asked to have refused. Zero: none.
std::atomic<unsigned long> refusal{0};

bool Refused() {
  unsigned long left = refusal.load();
  while (left != 0 && !refusal.compare_exchange_weak(left, left - 1)) {
  }
  return left == 1;
}

int Release(const Allocation& allocation) {
  int status = 0;
  const DeviceScope device(allocation.device);
  for (void* memory : allocation.memory)
    if (hm::gpu::FreeDeviceReady(memory) != cudaSuccess)
      status = -1;
  std::free(allocation.entries);
  return status;
}
} // namespace

extern "C" int NvBufSurfaceCreate(NvBufSurface** surf, uint32_t batchSize, NvBufSurfaceCreateParams* params) {
  if (!surf || !params || batchSize == 0)
    return -1;
  if (params->memType != NVBUF_MEM_DEFAULT && params->memType != NVBUF_MEM_CUDA_DEVICE)
    return -1;
  // A nonzero size asks the SDK for that many bytes and makes it ignore the
  // geometry. No first-party caller sets it. Refused, so that nobody is
  // handed fewer bytes than they asked for.
  if (params->size != 0)
    return -1;
  hm::dsbase::SurfaceLayout layout{};
  if (!hm::dsbase::LayoutOf(params->colorFormat, params->width, params->height, &layout))
    return -1;
  const DeviceScope device(params->gpuId);
  if (!device.ok())
    return -1;
  // Only a creation that would otherwise go on to allocate takes a turn.
  if (Refused())
    return -1;
  auto* surface = static_cast<NvBufSurface*>(std::calloc(1, sizeof(NvBufSurface)));
  Allocation allocation;
  allocation.device = params->gpuId;
  allocation.entries = static_cast<NvBufSurfaceParams*>(std::calloc(batchSize, sizeof(NvBufSurfaceParams)));
  // Whatever fails from here on, what was allocated so far is released, and
  // nothing is thrown through this C function.
  const auto fail = [&] {
    (void)Release(allocation);
    std::free(surface);
    return -1;
  };
  if (!surface || !allocation.entries)
    return fail();
  try {
    allocation.memory.reserve(batchSize);
  } catch (...) {
    return fail();
  }
  surface->gpuId = params->gpuId;
  surface->batchSize = batchSize;
  // The SDK leaves a new surface with no entry marked filled. Callers set it.
  surface->numFilled = 0;
  surface->isContiguous = false;
  surface->memType = NVBUF_MEM_CUDA_DEVICE;
  surface->surfaceList = allocation.entries;
  for (uint32_t index = 0; index < batchSize; ++index) {
    NvBufSurfaceParams& entry = allocation.entries[index];
    entry.width = params->width;
    entry.height = params->height;
    entry.pitch = layout.plane[0].pitch;
    entry.colorFormat = params->colorFormat;
    entry.layout = NVBUF_LAYOUT_PITCH;
    entry.dataSize = layout.size;
    entry.planeParams.num_planes = layout.planes;
    for (uint32_t plane = 0; plane < layout.planes; ++plane) {
      entry.planeParams.width[plane] = layout.plane[plane].width;
      entry.planeParams.height[plane] = layout.plane[plane].height;
      entry.planeParams.pitch[plane] = layout.plane[plane].pitch;
      entry.planeParams.offset[plane] = layout.plane[plane].offset;
      entry.planeParams.psize[plane] = layout.plane[plane].size;
      entry.planeParams.bytesPerPix[plane] = layout.plane[plane].bytes_per_pixel;
    }
    if (hm::gpu::AllocateDeviceReady(&entry.dataPtr, layout.size) != cudaSuccess) {
      entry.dataPtr = nullptr;
      return fail();
    }
    // Reserved above, so this does not allocate.
    allocation.memory.push_back(entry.dataPtr);
  }
  try {
    Registry& known = registry();
    const std::lock_guard<std::mutex> lock(known.mutex);
    // The record is copied in, so that a failure here leaves it to release.
    known.surfaces.emplace(surface, allocation);
  } catch (...) {
    return fail();
  }
  *surf = surface;
  return 0;
}

extern "C" unsigned long hm_dsbase_live_surfaces(void) {
  Registry& known = registry();
  const std::lock_guard<std::mutex> lock(known.mutex);
  return known.surfaces.size();
}

extern "C" unsigned long hm_dsbase_refuse_surface(unsigned long nth) {
  return refusal.exchange(nth);
}

// Frees what NvBufSurfaceCreate allocated for this descriptor. A descriptor
// this library did not create is refused and left alone: nothing of it is
// ours to free.
extern "C" int NvBufSurfaceDestroy(NvBufSurface* surf) {
  if (!surf)
    return -1;
  Allocation allocation;
  {
    Registry& known = registry();
    const std::lock_guard<std::mutex> lock(known.mutex);
    const auto found = known.surfaces.find(surf);
    if (found == known.surfaces.end())
      return -1;
    allocation = std::move(found->second);
    known.surfaces.erase(found);
  }
  const int status = Release(allocation);
  std::free(surf);
  return status;
}

// Every entry of the batch is copied, whatever numFilled says, and the
// target's numFilled is left alone: that is what the SDK does. The copy has
// completed when this returns: a device-to-device copy is only queued when
// the runtime's call returns, so this waits for it, after a failure too.
extern "C" int NvBufSurfaceCopy(NvBufSurface* srcSurf, NvBufSurface* dstSurf) {
  if (!srcSurf || !dstSurf || !srcSurf->surfaceList || !dstSurf->surfaceList ||
      srcSurf->batchSize != dstSurf->batchSize)
    return -1;
  for (uint32_t index = 0; index < srcSurf->batchSize; ++index) {
    const NvBufSurfaceParams& source = srcSurf->surfaceList[index];
    const NvBufSurfaceParams& target = dstSurf->surfaceList[index];
    if (!source.dataPtr || !target.dataPtr || source.dataSize != target.dataSize)
      return -1;
  }
  const DeviceScope device(srcSurf->gpuId);
  if (!device.ok())
    return -1;
  int status = 0;
  for (uint32_t index = 0; index < srcSurf->batchSize && status == 0; ++index) {
    const NvBufSurfaceParams& source = srcSurf->surfaceList[index];
    if (cudaMemcpy(dstSurf->surfaceList[index].dataPtr, source.dataPtr, source.dataSize, cudaMemcpyDeviceToDevice) !=
        cudaSuccess)
      status = -1;
  }
  if (cudaStreamSynchronize(nullptr) != cudaSuccess)
    status = -1;
  return status;
}
