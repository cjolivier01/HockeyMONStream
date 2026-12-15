#pragma once

// Source compatibility for HStream-owned kernels only. This is not a CUDA
// driver shim: HIP builds must never pass these handles to NVIDIA libraries.
// Selection is explicit and uniform across a target's host and device code.
#if defined(HSTREAM_USE_HIP)
#if !defined(__HIPCC__)
#pragma push_macro("__noinline__")
#endif
#if defined(__HIPCC__)
#include <hip/hip_runtime.h>
#else
// Host code only needs the runtime API. Device host-defines (notably
// __noinline__) conflict with ordinary system headers such as GLib.
#include <hip/hip_runtime_api.h>
#endif
#if !defined(__HIPCC__)
#pragma pop_macro("__noinline__")
#endif

#define cudaError_t hipError_t
#define cudaStream_t hipStream_t
#define cudaEvent_t hipEvent_t
#define cudaDeviceProp hipDeviceProp_t
#define cudaSuccess hipSuccess
#define cudaErrorInvalidValue hipErrorInvalidValue
#define cudaErrorUnknown hipErrorUnknown
#define cudaErrorLaunchFailure hipErrorLaunchFailure
#define cudaErrorNotReady hipErrorNotReady
#define cudaErrorMemoryAllocation hipErrorOutOfMemory
#define cudaStreamNonBlocking hipStreamNonBlocking
#ifndef hipStreamLegacy
#define hipStreamLegacy ((hipStream_t)1)
#endif
#define cudaStreamLegacy hipStreamLegacy
#define cudaEventDisableTiming hipEventDisableTiming
#define cudaHostAllocDefault hipHostMallocDefault
#define cudaMemcpyHostToDevice hipMemcpyHostToDevice
#define cudaMemcpyDeviceToHost hipMemcpyDeviceToHost
#define cudaMemcpyDeviceToDevice hipMemcpyDeviceToDevice
#define cudaGetDevice hipGetDevice
#define cudaSetDevice hipSetDevice
#define cudaGetDeviceCount hipGetDeviceCount
#define cudaMemGetInfo hipMemGetInfo
#define cudaGetDeviceProperties hipGetDeviceProperties
#define cudaGetLastError hipGetLastError
#define cudaGetErrorString hipGetErrorString
#define cudaDeviceSynchronize hipDeviceSynchronize
#define cudaPointerAttributes hipPointerAttribute_t
#define cudaPointerGetAttributes hipPointerGetAttributes
#define cudaMallocAsync hipMallocAsync
#define cudaFreeAsync hipFreeAsync
#define cudaHostAlloc hipHostMalloc
#define cudaFreeHost hipHostFree
#define cudaMemset hipMemset
#define cudaMemsetAsync hipMemsetAsync
#define cudaMemcpy hipMemcpy
#define cudaMemcpyAsync hipMemcpyAsync
#define cudaMemcpy2D hipMemcpy2D
#define cudaMemcpy2DAsync hipMemcpy2DAsync
#define cudaStreamCreate hipStreamCreate
#define cudaStreamCreateWithFlags hipStreamCreateWithFlags
#define cudaStreamSynchronize hipStreamSynchronize
#define cudaStreamQuery hipStreamQuery
#define cudaStreamDestroy hipStreamDestroy
#define cudaStreamWaitEvent hipStreamWaitEvent
#define cudaLaunchHostFunc hipLaunchHostFunc
#define cudaEventCreate hipEventCreate
#define cudaEventCreateWithFlags hipEventCreateWithFlags
#define cudaEventRecord hipEventRecord
#define cudaEventQuery hipEventQuery
#define cudaEventSynchronize hipEventSynchronize
#define cudaEventElapsedTime hipEventElapsedTime
#define cudaEventDestroy hipEventDestroy
#else
#if defined(__CUDACC__)
#include <cuda_runtime.h>
#else
#include <cuda_runtime_api.h>
#endif
#endif

// Legacy APIs without a caller stream promise immediately usable storage and
// complete retirement on return. Keep those boundaries explicit while using
// the stream-ordered allocator. Stream-owned paths should call the async APIs
// directly on their owning stream instead.
namespace hm {
namespace gpu {
template <typename T>
inline cudaError_t AllocateDeviceReady(T** pointer, size_t bytes) {
  if (!pointer)
    return cudaErrorInvalidValue;
  *pointer = nullptr;
  auto status = cudaMallocAsync(reinterpret_cast<void**>(pointer), bytes, cudaStreamLegacy);
  if (status != cudaSuccess)
    return status;
  status = cudaStreamSynchronize(cudaStreamLegacy);
  if (status != cudaSuccess) {
    // The caller gets this failure. Giving the storage back is best effort, and said so: HIP marks
    // these results nodiscard, and a target built with -Werror does not compile without it.
    (void)cudaFreeAsync(*pointer, cudaStreamLegacy);
    (void)cudaStreamSynchronize(cudaStreamLegacy);
    *pointer = nullptr;
  }
  return status;
}
inline cudaError_t FreeDeviceReady(void* pointer) {
  if (!pointer)
    return cudaSuccess;
  // A streamless owner may be destroyed while another GPU is current.
  cudaPointerAttributes attributes{};
  auto status = cudaPointerGetAttributes(&attributes, pointer);
  if (status != cudaSuccess)
    return status;
  int previous = -1;
  status = cudaGetDevice(&previous);
  if (status != cudaSuccess)
    return status;
  const int device = attributes.device;
  if (device != previous && (status = cudaSetDevice(device)) != cudaSuccess)
    return status;
  // No stream is supplied by this API, so consumers may be on any stream.
  status = cudaDeviceSynchronize();
  // A reported execution error must not skip the retirement attempt.
  const auto released = cudaFreeAsync(pointer, cudaStreamLegacy);
  const auto completed = released == cudaSuccess ? cudaStreamSynchronize(cudaStreamLegacy) : released;
  if (status == cudaSuccess)
    status = completed;
  // The release's status is the one reported. Going back to the caller's device is best effort.
  if (previous != device)
    (void)cudaSetDevice(previous);
  return status;
}
} // namespace gpu
} // namespace hm
