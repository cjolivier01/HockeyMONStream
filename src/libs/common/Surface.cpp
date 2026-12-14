#include "hstream/src/libs/common/Surface.h"
#include "hstream/src/libs/gpu/Runtime.h"

#include <cassert>
#include <iostream>

#if defined(__aarch64__)
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include "cudaEGL.h"
#endif

namespace hm {
namespace surface {

SurfaceList::SurfaceList(int gpu_id, size_t batch_size) {
  memset(&nv_surf_, 0, sizeof(nv_surf_));
  nv_surf_.gpuId = gpu_id;
  nv_surf_.batchSize = batch_size;
  nv_surf_.numFilled = 1;
  nv_surf_.memType = NVBUF_MEM_CUDA_DEVICE;
  nv_surf_.surfaceList = nullptr;
  // Just a guess on final size as batch size
  nv_surface_list_.reserve(batch_size);
}

SurfaceList::SurfaceList(const NvBufSurface* buf_surface) {
  memcpy(&nv_surf_, buf_surface, sizeof(nv_surf_));
  // which one?
  assert(buf_surface->numFilled == buf_surface->batchSize);
  for (size_t i = 0; i < buf_surface->batchSize; ++i) {
    add_surface(&buf_surface->surfaceList[i]);
  }
}

SurfaceList::~SurfaceList() {
  clear();
}

void SurfaceList::clear() {
  for (size_t i = 0, n = nv_surface_list_.size(); i < n; ++i) {
    if (owns_.at(i)) {
      if (nv_surface_list_[i].dataPtr) {
        (void)hm::gpu::FreeDeviceReady(nv_surface_list_[i].dataPtr);
      }
    }
  }
  nv_surface_list_.clear();
  owns_.clear();
}

void SurfaceList::add_surface(
    void* data,
    size_t width,
    size_t height,
    size_t pitch,
    size_t bytes_per_pixel,
    bool owns) {
  NvBufSurfaceParams& params = nv_surface_list_.emplace_back();
  owns_.emplace_back(owns);
  memset(&params, 0, sizeof(params));

  const gint surface_width = (gint)width, surface_height = (gint)height;

  params.pitch = pitch;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.width = surface_width;
  params.height = surface_height;
  params.planeParams.num_planes = 1;
  params.planeParams.width[0] = surface_width;
  params.planeParams.height[0] = surface_height;
  params.planeParams.pitch[0] = params.pitch;
  params.planeParams.psize[0] = surface_height * params.pitch;
  params.planeParams.bytesPerPix[0] = bytes_per_pixel;

  params.dataSize = params.planeParams.psize[0];
  params.dataPtr = (guint*)data;
  params.layout = NVBUF_LAYOUT_PITCH;

  // Reset the surface-list pointer
  nv_surf_.surfaceList = &nv_surface_list_[0];
}

void SurfaceList::add_surface(const NvBufSurfaceParams* surface_params) {
  NvBufSurfaceParams& params = nv_surface_list_.emplace_back();
  // We never own these right now
  owns_.emplace_back(false);
  memcpy(&params, surface_params, sizeof(params));
  // Reset the surface-list pointer
  nv_surf_.surfaceList = &nv_surface_list_[0];
}

void SurfaceList::add_surface(const Surface& surface) {
  add_surface(surface.get());
}

imageFormat Surface::get_image_format() const {
  switch ((*this)->colorFormat) {
    case NVBUF_COLOR_FORMAT_RGBA:
      return imageFormat::IMAGE_RGBA8;
    case NVBUF_COLOR_FORMAT_NV12:
      return imageFormat::IMAGE_NV12;
    default:
      assert(false);
      return imageFormat::IMAGE_UNKNOWN;
  }
}

#ifdef __aarch64__ /* Jetson */

EglSurfaceMapper::EglSurfaceMapper(NvBufSurface* surface, int index, bool read_only)
    : surface_(surface), index_(index), read_only_(read_only) {
  status_ = map();
}

EglSurfaceMapper::~EglSurfaceMapper() {
  unmap();
}

// if( CUDA_FAILED(cudaGraphicsEGLRegisterImage(&eglResource, eglImage, cudaGraphicsRegisterFlagsReadOnly)) )
// 	return -1;

// if( CUDA_FAILED(cudaGraphicsResourceGetMappedEglFrame(&eglFrame, eglResource, 0, 0)) )
// 	return -1;

// CUDA(cudaGraphicsUnregisterResource(eglResource));
// NvDestroyEGLImage(NULL, eglImage);

cudaError_t EglSurfaceMapper::map() {
  if (surface_->memType == NVBUF_MEM_CUDA_DEVICE || surface_->memType == NVBUF_MEM_CUDA_UNIFIED) {
    // A GPU converter can produce directly addressable CUDA storage on Jetson.
    // Only surface-array storage needs EGL registration; mapping a device
    // allocation as an EGL image fails (notably for packed 10-bit inputs).
    const auto& params = surface_->surfaceList[index_];
    if (!params.dataPtr || params.layout != NVBUF_LAYOUT_PITCH)
      return cudaErrorInvalidValue;
    surface_list_ = std::make_unique<SurfaceList>(surface_->gpuId, 1);
    surface_list_->add_surface(&params);
    return cudaSuccess;
  }
  assert(!surface_->surfaceList[index_].mappedAddr.eglImage);
  auto nv_error = NvBufSurfaceMapEglImage(surface_, index_);
  if (nv_error != 0) {
    const NvBufSurfaceParams* params = &surface_->surfaceList[index_];
    std::cerr << "NvBufSurfaceMapEglImage failed for surface index " << index_ << " (" << params->width << "x"
              << params->height << ", memType=" << surface_->memType << ", colorFormat=" << params->colorFormat << ")"
              << std::endl;
    return cudaErrorUnknown;
  }
  egl_image_mapped_ = true;
  NvBufSurfaceParams* surface_params = &surface_->surfaceList[index_];

  auto egl_image = surface_params->mappedAddr.eglImage;
  assert(egl_image);
  assert(!cuResource_);
  cudaError_t cuerr_result = cudaGraphicsEGLRegisterImage(
      &cuResource_,
      egl_image,
      read_only_ ? CU_GRAPHICS_MAP_RESOURCE_FLAGS_READ_ONLY : CU_GRAPHICS_MAP_RESOURCE_FLAGS_NONE);
  if (cuerr_result != cudaSuccess) {
    std::cerr << "cudaGraphicsEGLRegisterImage failed: " << cudaGetErrorString(cuerr_result) << std::endl;
    return cuerr_result;
  }

  cuerr_result = cudaGraphicsResourceGetMappedEglFrame(&eglFrame_, cuResource_, 0, 0);
  if (cuerr_result != cudaSuccess) {
    std::cerr << "cudaGraphicsResourceGetMappedEglFrame failed: " << cudaGetErrorString(cuerr_result) << std::endl;
    return cuerr_result;
  }

  pitch_memory_ = eglFrame_.frame.pPitch[0];
  assert(pitch_memory_.ptr);
  const cudaChannelFormatDesc& channel = eglFrame_.planeDesc->channelDesc;
  const bool rgba8 = eglFrame_.planeDesc->numChannels == 4 && channel.x == 8 && channel.y == 8 && channel.z == 8 &&
      channel.w == 8 && channel.f == cudaChannelFormatKindUnsigned;
  const bool rgb10a2 = eglFrame_.planeDesc->numChannels == 4 && channel.x == 10 && channel.y == 10 && channel.z == 10 &&
      channel.w == 2 && channel.f == cudaChannelFormatKindUnsigned;
  if (!rgba8 && !rgb10a2) {
    std::cerr << "Unsupported EGL CUDA surface channel layout: " << channel.x << "/" << channel.y << "/" << channel.z
              << "/" << channel.w << std::endl;
    return cudaErrorInvalidChannelDescriptor;
  }
#if 0
  // test write
  cuerr_result = cudaMemset(pitch_memory_.ptr, 128, pitch_memory_.ysize * pitch_memory_.pitch);
  if (cuerr_result != cudaSuccess) {
    std::cerr << "FAILED!!!" << std::endl;
    assert(false);
    return cuerr_result;
  }
#endif
  surface_list_ = std::make_unique<SurfaceList>(/*gpu_id=*/0, /*batch_size=*/1);
  surface_list_->add_surface(
      pitch_memory_.ptr,
      pitch_memory_.xsize,
      pitch_memory_.ysize,
      pitch_memory_.pitch,
      /*bytes_per_pixel=*/4,
      /*owns=*/false);
  surface_list_->operator[](0).get_mutable()->colorFormat = surface_params->colorFormat;

  return cudaSuccess;
}

cudaError_t EglSurfaceMapper::unmap() {
  cudaError_t cuerr_result = cudaSuccess;
  if (cuResource_) {
    cuerr_result = cudaGraphicsUnregisterResource(cuResource_);
    if (cuerr_result != cudaSuccess) {
      std::cerr << "cudaGraphicsUnregisterResource failed: " << cudaGetErrorString(cuerr_result) << std::endl;
      return cuerr_result;
    }
    cuResource_ = nullptr;
  }
  if (surface_ && egl_image_mapped_) {
    /* Destroy the EGLImage */
    auto nvresult = NvBufSurfaceUnMapEglImage(surface_, index_);
    if (nvresult != 0) {
      std::cerr << "NvBufSurfaceUnMapEglImage failed for surface index " << index_ << std::endl;
      return cudaErrorAssert;
    }
    egl_image_mapped_ = false;
  }
  memset(&pitch_memory_, 0, sizeof(pitch_memory_));
  surface_list_.reset();
  return cuerr_result;
}

#endif // __aarch64__

} // namespace surface
} // namespace hm
