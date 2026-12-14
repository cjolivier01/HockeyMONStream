#ifndef KMCUDA_WRAPPERS_H
#define KMCUDA_WRAPPERS_H

#include "hstream/src/libs/gpu/Runtime.h"
#include <cuda_runtime_api.h>
#include <functional>
#include <memory>
#include <vector>

template <typename T>
using unique_devptr_parent = std::unique_ptr<T, std::function<void(T*)>>;

// Owned device arrays retire on the device that allocated them. Borrowed
// arrays (fake=true) are never freed.
template <typename T>
class unique_devptr : public unique_devptr_parent<T> {
 public:
  explicit unique_devptr(T* ptr, bool fake = false)
      : unique_devptr_parent<T>(ptr, deleter(fake)) {}
 private:
  static std::function<void(T*)> deleter(bool borrowed) {
    int device = -1;
    cudaGetDevice(&device);
    return [device, borrowed](T* pointer) {
      if (!pointer || borrowed)
        return;
      int previous = -1;
      cudaGetDevice(&previous);
      if (device >= 0)
        cudaSetDevice(device);
      hm::gpu::FreeDeviceReady(pointer);
      if (previous >= 0 && previous != device)
        cudaSetDevice(previous);
    };
  }
};

/// std::vector of unique_devptr-s. Used to pass device arrays inside .cu
/// wrapping functions.
/// @param T The type of the array element.
template <class T>
using udevptrs = std::vector<unique_devptr<T>>;

#endif //KMCUDA_WRAPPERS_H
