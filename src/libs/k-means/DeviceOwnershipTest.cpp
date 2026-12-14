#include "hstream/src/libs/k-means/kmcuda/wrappers.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {
void Check(cudaError_t error) {
  if (error != cudaSuccess) {
    std::fprintf(stderr, "%s\n", cudaGetErrorString(error));
    std::exit(1);
  }
}
uint64_t Used(cudaMemPool_t pool) {
  uint64_t bytes = 0;
  Check(cudaMemPoolGetAttribute(pool, cudaMemPoolAttrUsedMemCurrent, &bytes));
  return bytes;
}
} // namespace

int main() {
  Check(cudaSetDevice(0));
  cudaMemPool_t pool{};
  Check(cudaDeviceGetMemPool(&pool, 0));
  const auto before = Used(pool);
  cudaStream_t stream{};
  Check(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking));
  for (int repetition = 0; repetition < 8; ++repetition) {
    unsigned char* allocation = nullptr;
    Check(hm::gpu::AllocateDeviceReady(&allocation, 1 << 20));
    {
      unique_devptr<unsigned char> borrowed(allocation, true);
    }
    // A borrowed wrapper must not retire the allocation.
    Check(cudaMemsetAsync(allocation, 0x5a, 1 << 20, stream));
    int devices = 0;
    Check(cudaGetDeviceCount(&devices));
    {
      unique_devptr<unsigned char> owned(allocation);
      if (devices > 1)
        Check(cudaSetDevice(1));
      // Destruction must retire queued work, select the allocation's device,
      // free exactly once, and restore the caller's selected device.
    }
    int current = -1;
    Check(cudaGetDevice(&current));
    if (current != (devices > 1 ? 1 : 0)) {
      std::fprintf(stderr, "Owned scratch changed the caller's selected device\n");
      return 1;
    }
    Check(cudaSetDevice(0));
    if (Used(pool) != before) {
      std::fprintf(stderr, "Owned scratch was retained after destruction\n");
      return 1;
    }
  }
  Check(cudaStreamDestroy(stream));
}
