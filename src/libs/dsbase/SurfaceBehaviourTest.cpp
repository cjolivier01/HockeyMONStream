// What first-party code relies on from DeepStream's surface library and buffer
// pool, which NVIDIA does not publish. The cases run against the SDK's own
// libraries on NVIDIA and against the HIP implementation written here on AMD.
// Each run also prints what it observed, so that a difference between the
// backends that no case forbids is still visible.

#include <gst/gst.h>
#include <gst/video/video.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "gstnvdsbufferpool.h"
#if defined(HSTREAM_USE_HIP)
#include "hstream/src/libs/dsbase/PoolCounters.h"
#endif
#include "hstream/src/libs/gpu/PackedInterpolationReference.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "nvbufsurface.h"
#include "nvbufsurftransform.h"

namespace {
void require(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}

struct Format {
  NvBufSurfaceColorFormat format;
  const char* name;
  const char* caps;
  unsigned planes;
  unsigned luma_bytes;
};
const Format kFormats[] = {
    {NVBUF_COLOR_FORMAT_RGBA, "RGBA", "RGBA", 1, 4},
    {NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709, "RGBA_10_10_10_2_709", nullptr, 1, 4},
    {NVBUF_COLOR_FORMAT_NV12, "NV12", "NV12", 2, 1},
    {NVBUF_COLOR_FORMAT_NV12_10LE, "NV12_10LE", "P010_10LE", 2, 2},
};
constexpr unsigned kWidth = 322; // Not a multiple of four, so pitch and width differ.
constexpr unsigned kHeight = 180;

NvBufSurface* create(const Format& format, unsigned batch, NvBufSurfaceMemType memory = NVBUF_MEM_CUDA_DEVICE,
                     unsigned width = kWidth, unsigned height = kHeight) {
  NvBufSurfaceCreateParams params{};
  params.gpuId = 0;
  params.width = width;
  params.height = height;
  params.colorFormat = format.format;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.memType = memory;
  NvBufSurface* surface = nullptr;
  require(NvBufSurfaceCreate(&surface, batch, &params) == 0 && surface, std::string("create failed: ") + format.name);
  return surface;
}

// Every plane of one entry lies inside that entry's allocation, and the
// fields a consumer reads describe it. Consumers take the layout from these
// fields, never from the format.
void layouts() {
  for (const Format& format : kFormats) {
    NvBufSurface* surface = create(format, 2);
    require(surface->batchSize == 2, "batchSize is not the requested size");
    require(surface->gpuId == 0, "gpuId differs");
    std::cout << format.name << ": memType=" << surface->memType << " numFilled=" << surface->numFilled
              << " isContiguous=" << surface->isContiguous;
    const void* previous = nullptr;
    for (unsigned index = 0; index < 2; ++index) {
      const NvBufSurfaceParams& entry = surface->surfaceList[index];
      require(entry.width == kWidth && entry.height == kHeight, "entry size differs");
      require(entry.colorFormat == format.format, "entry format differs");
      require(entry.layout == NVBUF_LAYOUT_PITCH, "entry layout differs");
      require(entry.dataPtr && entry.dataPtr != previous, "entries share or lack device memory");
      previous = entry.dataPtr;
      require(entry.planeParams.num_planes == format.planes, std::string("plane count differs: ") + format.name);
      require(entry.pitch == entry.planeParams.pitch[0], "pitch and the first plane's pitch differ");
      require(entry.pitch >= kWidth * format.luma_bytes, "pitch is narrower than a row");
      for (unsigned plane = 0; plane < format.planes; ++plane) {
        const auto& planes = entry.planeParams;
        require(planes.pitch[plane] > 0 && planes.height[plane] > 0 && planes.width[plane] > 0, "an empty plane");
        require(planes.psize[plane] >= planes.pitch[plane] * planes.height[plane], "a plane is smaller than its rows");
        require(planes.offset[plane] + planes.psize[plane] <= entry.dataSize, "a plane lies outside the entry");
        if (plane > 0)
          require(planes.offset[plane] >= planes.offset[plane - 1] + planes.pitch[plane - 1] * planes.height[plane - 1],
              "planes overlap");
        if (index == 0)
          std::cout << " plane" << plane << "{" << planes.width[plane] << "x" << planes.height[plane]
                    << " pitch=" << planes.pitch[plane] << " offset=" << planes.offset[plane]
                    << " psize=" << planes.psize[plane] << " bytesPerPix=" << planes.bytesPerPix[plane] << "}";
      }
      require(entry.planeParams.offset[0] == 0, "the first plane does not start the entry");
      require(entry.planeParams.height[0] == kHeight && entry.planeParams.width[0] == kWidth, "the first plane's size");
      if (format.planes == 2)
        require(entry.planeParams.height[1] == kHeight / 2, "the chroma plane's height");
      if (index == 0)
        std::cout << " dataSize=" << entry.dataSize;
    }
    std::cout << '\n';
    require(NvBufSurfaceDestroy(surface) == 0, "destroy failed");
  }
  // How pitch and plane height follow the size, for a diff between backends.
  const NvBufSurfaceColorFormat more[] = {NVBUF_COLOR_FORMAT_RGBA, NVBUF_COLOR_FORMAT_RGB, NVBUF_COLOR_FORMAT_GRAY8,
      NVBUF_COLOR_FORMAT_NV12, NVBUF_COLOR_FORMAT_NV12_10LE, NVBUF_COLOR_FORMAT_YUV420};
  for (NvBufSurfaceColorFormat format : more) {
    std::cout << "sizes format=" << format << ":";
    for (unsigned size : {2u, 66u, 130u, 322u, 510u, 514u, 1000u, 1920u, 3840u, 7680u}) {
      NvBufSurfaceCreateParams params{};
      params.width = size;
      params.height = size == 7680 ? 4320 : (size * 9 / 16 + 1) / 2 * 2;
      params.colorFormat = format;
      params.layout = NVBUF_LAYOUT_PITCH;
      params.memType = NVBUF_MEM_CUDA_DEVICE;
      NvBufSurface* sized = nullptr;
      if (NvBufSurfaceCreate(&sized, 1, &params) != 0 || !sized) {
        std::cout << ' ' << size << "x" << params.height << "=refused";
        continue;
      }
      const auto& planes = sized->surfaceList[0].planeParams;
      std::cout << ' ' << size << "x" << params.height << "=";
      for (unsigned plane = 0; plane < planes.num_planes; ++plane)
        std::cout << (plane ? "," : "") << planes.pitch[plane] << "*" << planes.height[plane] << "@" << planes.offset[plane];
      NvBufSurfaceDestroy(sized);
    }
    std::cout << '\n';
  }
  // The default memory type is device memory, and says so, except on a Jetson,
  // where it is the SDK's surface array.
  NvBufSurface* surface = create(kFormats[0], 1, NVBUF_MEM_DEFAULT);
  std::cout << "NVBUF_MEM_DEFAULT: memType=" << surface->memType << '\n';
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  require(surface->memType == NVBUF_MEM_SURFACE_ARRAY, "the Jetson's default memory is not a surface array");
#else
  require(surface->memType == NVBUF_MEM_CUDA_DEVICE, "default memory does not report device memory");
  require(surface->surfaceList[0].dataPtr, "default memory has no device pointer");
  require(cudaMemset(surface->surfaceList[0].dataPtr, 0x5a, surface->surfaceList[0].dataSize) == cudaSuccess,
      "default memory is not device memory");
#endif
  require(NvBufSurfaceDestroy(surface) == 0, "destroy failed");

  // Consumers write the descriptor they are handed: how many entries are
  // filled, and the stitcher the logical size of its canvas. Destroy still
  // frees what was allocated.
  surface = create(kFormats[0], 2);
  surface->numFilled = 2;
  surface->surfaceList[0].width = 100;
  surface->surfaceList[0].height = 50;
  require(NvBufSurfaceDestroy(surface) == 0, "destroy failed on a descriptor a consumer wrote");
}

std::vector<uint8_t> pattern(const NvBufSurfaceParams& entry, unsigned seed) {
  std::vector<uint8_t> bytes(entry.dataSize);
  for (size_t i = 0; i < bytes.size(); ++i)
    bytes[i] = static_cast<uint8_t>((i * 31 + seed * 17 + (i >> 8)) & 0xff);
  return bytes;
}

std::vector<uint8_t> download(const NvBufSurfaceParams& entry) {
  std::vector<uint8_t> bytes(entry.dataSize);
  require(cudaMemcpy(bytes.data(), entry.dataPtr, bytes.size(), cudaMemcpyDeviceToHost) == cudaSuccess, "download failed");
  return bytes;
}

#if defined(HSTREAM_USE_HIP)
// Whether the runtime holds a device allocation at this address. For an
// address it does not know, the query fails on some releases and reports
// unregistered memory on others.
bool allocated(void* memory) {
  hipPointerAttribute_t attributes{};
  return hipPointerGetAttributes(&attributes, memory) == hipSuccess && attributes.type == hipMemoryTypeDevice;
}
#endif

// What is in device memory now. The read goes through a stream of the test's
// own that synchronises with no other, so it waits for nothing: work still
// running on any stream, the default one included, shows as unfinished. A
// plain synchronous copy would wait for every stream that synchronises with
// the default one, and so hide it.
std::vector<uint8_t> read_now(const void* memory, size_t bytes) {
  static cudaStream_t stream = nullptr;
  if (!stream)
    require(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess, "no stream");
  std::vector<uint8_t> out(bytes);
  require(cudaMemcpyAsync(out.data(), memory, bytes, cudaMemcpyDeviceToHost, stream) == cudaSuccess &&
          cudaStreamSynchronize(stream) == cudaSuccess,
      "download failed");
  return out;
}

// Whether three rows of a four-byte surface hold `value` in every sampled
// pixel, read without waiting.
bool filled_now(const NvBufSurfaceParams& surface, uint8_t value) {
  bool filled = true;
  for (unsigned line : {0u, surface.height / 2, surface.height - 1}) {
    const std::vector<uint8_t> row = read_now(
        static_cast<const uint8_t*>(surface.dataPtr) + static_cast<size_t>(line) * surface.pitch,
        static_cast<size_t>(surface.width) * 4);
    for (size_t pixel = 0; pixel < row.size(); pixel += 4 * 61)
      filled = filled && row[pixel] == value;
  }
  return filled;
}

// How often a read straight after NvBufSurfaceCopy sees a copy that is not
// done. The runtime's own device-to-device copy returns before it has run.
unsigned unfinished_copies(unsigned rounds) {
  const Format& rgba = kFormats[0];
  NvBufSurface* source = nullptr;
  NvBufSurface* target = nullptr;
  for (NvBufSurface** surface : {&source, &target}) {
    NvBufSurfaceCreateParams params{};
    params.width = 7680;
    params.height = 4320;
    params.colorFormat = rgba.format;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    require(NvBufSurfaceCreate(surface, 1, &params) == 0 && *surface, "create failed");
    (*surface)->numFilled = 1;
  }
  require(cudaMemset(source->surfaceList[0].dataPtr, 0x6b, source->surfaceList[0].dataSize) == cudaSuccess, "fill failed");
  unsigned unfinished = 0;
  for (unsigned round = 0; round < rounds; ++round) {
    require(cudaMemset(target->surfaceList[0].dataPtr, 0, target->surfaceList[0].dataSize) == cudaSuccess &&
            cudaDeviceSynchronize() == cudaSuccess,
        "clear failed");
    require(NvBufSurfaceCopy(source, target) == 0, "copy failed");
    unfinished += filled_now(target->surfaceList[0], 0x6b) ? 0 : 1;
  }
  require(cudaDeviceSynchronize() == cudaSuccess, "device wait failed");
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
  return unfinished;
}

// The rows of every plane, without the padding between a row's end and the
// pitch, which a copy need not preserve.
std::vector<uint8_t> rows(const NvBufSurfaceParams& entry, const std::vector<uint8_t>& bytes, unsigned luma_bytes) {
  std::vector<uint8_t> out;
  for (unsigned plane = 0; plane < entry.planeParams.num_planes; ++plane) {
    const auto& planes = entry.planeParams;
    const size_t row_bytes = static_cast<size_t>(entry.width) * luma_bytes;
    for (unsigned row = 0; row < planes.height[plane]; ++row) {
      const uint8_t* start = bytes.data() + planes.offset[plane] + static_cast<size_t>(row) * planes.pitch[plane];
      out.insert(out.end(), start, start + row_bytes);
    }
  }
  return out;
}

// NvBufSurfaceCopy copies pixels entry by entry between surfaces of one layout.
void copy() {
  for (const Format& format : kFormats) {
    NvBufSurface* source = create(format, 2);
    NvBufSurface* target = create(format, 2);
    source->numFilled = target->numFilled = 2;
    std::vector<std::vector<uint8_t>> written;
    for (unsigned index = 0; index < 2; ++index) {
      const NvBufSurfaceParams& entry = source->surfaceList[index];
      written.push_back(pattern(entry, index + 1));
      require(cudaMemcpy(entry.dataPtr, written.back().data(), entry.dataSize, cudaMemcpyHostToDevice) == cudaSuccess,
          "upload failed");
      require(cudaMemset(target->surfaceList[index].dataPtr, 0, target->surfaceList[index].dataSize) == cudaSuccess,
          "clear failed");
    }
    require(NvBufSurfaceCopy(source, target) == 0, std::string("copy failed: ") + format.name);
    for (unsigned index = 0; index < 2; ++index)
      require(rows(target->surfaceList[index], download(target->surfaceList[index]), format.luma_bytes) ==
              rows(source->surfaceList[index], written[index], format.luma_bytes),
          std::string("the copy differs: ") + format.name);
    require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
  }
  // A copy takes every entry of the batch, whatever the source's count says,
  // and leaves the target's count alone.
  for (unsigned filled : {0u, 1u}) {
    NvBufSurface* source = create(kFormats[0], 2);
    NvBufSurface* target = create(kFormats[0], 2);
    source->numFilled = filled;
    target->numFilled = 0;
    for (unsigned index = 0; index < 2; ++index) {
      require(cudaMemset(source->surfaceList[index].dataPtr, 0x11 * (index + 1), source->surfaceList[index].dataSize) ==
              cudaSuccess && cudaMemset(target->surfaceList[index].dataPtr, 0, target->surfaceList[index].dataSize) ==
              cudaSuccess,
          "fill failed");
    }
    const int status = NvBufSurfaceCopy(source, target);
    std::cout << "copy with source numFilled=" << filled << ": returns " << status << ", target numFilled="
              << target->numFilled << ", entries copied:";
    bool all = true;
    for (unsigned index = 0; index < 2; ++index) {
      const bool copied = download(target->surfaceList[index])[0] == 0x11 * (index + 1);
      std::cout << ' ' << (copied ? "yes" : "no");
      all = all && copied;
    }
    std::cout << '\n';
    require(status == 0 && all, "a copy did not take every entry of the batch");
    require(target->numFilled == 0, "a copy changed the target's count");
    NvBufSurfaceDestroy(source);
    NvBufSurfaceDestroy(target);
  }
  // A copy between different sizes or formats.
  {
    NvBufSurface* source = create(kFormats[0], 1);
    NvBufSurface* smaller = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, 160, 90);
    NvBufSurface* other = create(kFormats[2], 1);
    source->numFilled = smaller->numFilled = other->numFilled = 1;
    const int into_smaller = NvBufSurfaceCopy(source, smaller);
    const int into_other = NvBufSurfaceCopy(source, other);
    std::cout << "copy into a smaller surface returns " << into_smaller << ", into another format returns " << into_other
              << '\n';
    require(into_smaller == -1 && into_other == -1, "a copy between surfaces of different sizes was not refused");
    NvBufSurfaceDestroy(source);
    NvBufSurfaceDestroy(smaller);
    NvBufSurfaceDestroy(other);
  }
}

// Null when the pool does not take these caps.
GstBufferPool* pool_for(const char* format, const char* colorimetry, unsigned batch, unsigned buffers) {
  GstBufferPool* pool = gst_nvds_buffer_pool_new();
  require(pool, "no pool");
  GstCaps* caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, format, "width", G_TYPE_INT, int(kWidth),
      "height", G_TYPE_INT, int(kHeight), "framerate", GST_TYPE_FRACTION, 30, 1, nullptr);
  if (colorimetry)
    gst_caps_set_simple(caps, "colorimetry", G_TYPE_STRING, colorimetry, nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
  GstStructure* config = gst_buffer_pool_get_config(pool);
  gst_buffer_pool_config_set_params(config, caps, sizeof(NvBufSurface), buffers, buffers);
  gst_structure_set(config, "memtype", G_TYPE_UINT, guint(NVBUF_MEM_CUDA_DEVICE), "gpu-id", G_TYPE_UINT, 0u,
      "batch-size", G_TYPE_UINT, batch, nullptr);
  gst_caps_unref(caps);
  if (!gst_buffer_pool_set_config(pool, config) || !gst_buffer_pool_set_active(pool, TRUE)) {
    gst_object_unref(pool);
    return nullptr;
  }
  return pool;
}

NvBufSurface* descriptor(GstBuffer* buffer) {
  GstMapInfo map;
  require(gst_buffer_map(buffer, &map, GST_MAP_READ), "the buffer does not map");
  require(map.size == sizeof(NvBufSurface), "the mapped size is not a descriptor");
  auto* surface = reinterpret_cast<NvBufSurface*>(map.data);
  gst_buffer_unmap(buffer, &map);
  // The pointer stays valid after unmap, for as long as the memory lives.
  return surface;
}

// Which surface format the pool makes of each caps format and colorimetry. The
// first five are what first-party elements ask for and must work; the rest are
// recorded.
void pool_formats() {
  struct Case {
    const char* format;
    const char* colorimetry;
    bool required;
  };
  for (const Case& entry : {Case{"RGBA", nullptr, true}, Case{"RGB10A2_LE", "bt709", true},
           Case{"NV12", nullptr, true}, Case{"P010_10LE", nullptr, true}, Case{"I420", nullptr, true},
           Case{"RGB10A2_LE", nullptr, false}, Case{"RGB10A2_LE", "bt2020", false}, Case{"BGR10A2_LE", "bt709", false},
           Case{"NV12", "bt709", false}, Case{"NV12", "bt2020", false}, Case{"P010_10LE", "bt709", false},
           Case{"P010_10LE", "bt2020", false}, Case{"BGRA", nullptr, false}, Case{"GRAY8", nullptr, false},
           Case{"RGB", nullptr, false}, Case{"I420", "bt709", false}, Case{"I420", "bt2020", false},
           Case{"I420", "bt601", false}, Case{"NV12", "bt601", false}, Case{"NV12", "1:3:5:1", false},
           Case{"NV12", "1:4:0:0", false}, Case{"NV12", "1:9:16:9", false}, Case{"I420", "1:3:5:1", false},
           Case{"I420", "1:4:0:0", false}, Case{"P010_10LE", "1:3:5:1", false}, Case{"P010_10LE", "bt601", false},
           Case{"P010_10LE", "bt2100-pq", false}, Case{"P010_10LE", "bt2100-hlg", false},
           Case{"BGR10A2_LE", nullptr, false}, Case{"BGR10A2_LE", "bt2020", false}, Case{"RGBx", nullptr, false},
           Case{"BGRx", nullptr, false}, Case{"BGR", nullptr, false}, Case{"NV21", nullptr, false},
           Case{"YV12", nullptr, false}, Case{"UYVY", nullptr, false}, Case{"Y444", nullptr, false}}) {
    const std::string name = std::string(entry.format) + (entry.colorimetry ? std::string("/") + entry.colorimetry : "");
    GstBufferPool* pool = pool_for(entry.format, entry.colorimetry, 1, 1);
    GstBuffer* buffer = nullptr;
    if (!pool || gst_buffer_pool_acquire_buffer(pool, &buffer, nullptr) != GST_FLOW_OK) {
      require(!entry.required, "the pool does not take caps an element uses: " + name);
      std::cout << "pool caps " << name << ": not taken\n";
      if (pool)
        gst_object_unref(pool);
      continue;
    }
    GstMapInfo map;
    require(gst_buffer_map(buffer, &map, GST_MAP_READ), "the buffer does not map");
    const NvBufSurfaceParams& surface = reinterpret_cast<NvBufSurface*>(map.data)->surfaceList[0];
    std::cout << "pool caps " << name << ": colorFormat=" << surface.colorFormat << " planes=" << surface.planeParams.num_planes
              << " pitch=" << surface.pitch << " dataSize=" << surface.dataSize << '\n';
    require(surface.width == kWidth && surface.height == kHeight && surface.dataPtr, "a pooled entry differs: " + name);
    gst_buffer_unmap(buffer, &map);
    gst_buffer_unref(buffer);
    gst_buffer_pool_set_active(pool, FALSE);
    gst_object_unref(pool);
  }
}

// The pool as videoprep configures it: caps, a batch size, a maximum.
void pool() {
  for (const Format& format : kFormats) {
    if (!format.caps)
      continue;
    GstBufferPool* pool = pool_for(format.caps, nullptr, 2, 2);
    require(pool, std::string("the pool rejected its configuration: ") + format.name);
    GstBuffer* first = nullptr;
    GstBuffer* second = nullptr;
    require(gst_buffer_pool_acquire_buffer(pool, &first, nullptr) == GST_FLOW_OK, "acquire failed");
    require(gst_buffer_pool_acquire_buffer(pool, &second, nullptr) == GST_FLOW_OK, "second acquire failed");
    NvBufSurface* surface = descriptor(first);
    require(descriptor(first) == surface, "the descriptor moved between maps");
    require(surface != descriptor(second), "two buffers share a descriptor");
    require(surface->batchSize == 2, "the pool ignored batch-size");
    std::cout << "pool " << format.name << ": memType=" << surface->memType << " numFilled=" << surface->numFilled
              << " memories=" << gst_buffer_n_memory(first) << " allocator="
              << (gst_buffer_peek_memory(first, 0)->allocator ? gst_buffer_peek_memory(first, 0)->allocator->mem_type : "none")
              << '\n';
    for (unsigned index = 0; index < 2; ++index) {
      const NvBufSurfaceParams& entry = surface->surfaceList[index];
      require(entry.width == kWidth && entry.height == kHeight && entry.colorFormat == format.format && entry.dataPtr,
          std::string("a pooled entry differs from the caps: ") + format.name);
    }
    require(cudaMemset(surface->surfaceList[1].dataPtr, 0x33, surface->surfaceList[1].dataSize) == cudaSuccess,
        "pooled memory is not device memory");

    // At its maximum the pool gives nothing more. It does not allocate past it.
    GstBufferPoolAcquireParams no_wait{};
    no_wait.flags = GST_BUFFER_POOL_ACQUIRE_FLAG_DONTWAIT;
    GstBuffer* third = nullptr;
    const GstFlowReturn exhausted = gst_buffer_pool_acquire_buffer(pool, &third, &no_wait);
    require(exhausted != GST_FLOW_OK && !third, "the pool allocated past its maximum");
    // videoprep reads this result as "exhausted".
    require(exhausted == GST_FLOW_EOS, "an exhausted pool did not return EOS to a caller that will not wait");

    // A released buffer comes back with the same descriptor and device memory.
    void* const device = surface->surfaceList[0].dataPtr;
    surface->numFilled = 2;
    gst_buffer_unref(first);
    require(gst_buffer_pool_acquire_buffer(pool, &first, nullptr) == GST_FLOW_OK, "re-acquire failed");
    require(descriptor(first) == surface && surface->surfaceList[0].dataPtr == device, "the pool did not reuse its buffer");
    std::cout << "pool " << format.name << ": numFilled after reuse=" << surface->numFilled << '\n';
    require(surface->numFilled == 2, "the pool reset a descriptor it kept");

    // Copying a buffer's memory copies the descriptor, not the pixels.
#if defined(HSTREAM_USE_HIP)
    const unsigned long copies_before = hm_dsbase_descriptor_copies();
#endif
    GstBuffer* copy = gst_buffer_copy_deep(first);
#if defined(HSTREAM_USE_HIP)
    require(hm_dsbase_descriptor_copies() == copies_before + 1, "a descriptor copy was not counted");
#endif
    NvBufSurface* copied = descriptor(copy);
    std::cout << "pool " << format.name << ": deep copy " << (copied == surface ? "shares the descriptor" : "has its own descriptor")
              << ", " << (copied->surfaceList[0].dataPtr == device ? "the same" : "different") << " device memory\n";
    require(copied->surfaceList[0].dataPtr == device, "a deep copy allocated device memory");
    gst_buffer_unref(copy);
    require(descriptor(first) == surface && surface->surfaceList[0].dataPtr == device, "freeing a copy freed the original");
    require(cudaMemset(device, 0x44, surface->surfaceList[0].dataSize) == cudaSuccess, "freeing a copy freed device memory");

    gst_buffer_unref(first);
    gst_buffer_unref(second);
    require(gst_buffer_pool_set_active(pool, FALSE), "the pool did not stop");
    gst_object_unref(pool);
  }
}

// An acquire without DONTWAIT must stay asleep at the maximum. Release, flush
// and deactivation wake it with different results. Bound both waits so a
// broken shutdown cannot hang the rest of the hardware suite.
void pool_wait() {
  enum class Wake { ReturnBuffer, Flush, Stop };
  for (Wake wake : {Wake::ReturnBuffer, Wake::Flush, Wake::Stop}) {
    GstBufferPool* pool = pool_for("RGBA", nullptr, 1, 1);
    require(pool, "could not start the pool for the wait test");
    GstBuffer* held = nullptr;
    require(gst_buffer_pool_acquire_buffer(pool, &held, nullptr) == GST_FLOW_OK, "could not fill the pool");
    NvBufSurface* original = descriptor(held);
    GstBuffer* next = nullptr;
    std::promise<void> entering;
    auto started = entering.get_future();
    auto result = std::async(std::launch::async, [&] {
      entering.set_value();
      return gst_buffer_pool_acquire_buffer(pool, &next, nullptr);
    });
    started.wait();
    require(result.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout,
        "a blocking acquire returned while the pool was full");
    if (wake == Wake::ReturnBuffer) {
      gst_buffer_unref(held);
      held = nullptr;
    } else if (wake == Wake::Flush) {
      gst_buffer_pool_set_flushing(pool, TRUE);
    } else {
      gst_buffer_pool_set_active(pool, FALSE);
    }
    if (result.wait_for(std::chrono::seconds(5)) != std::future_status::ready) {
      // A future's destructor would join the stuck acquire.
      std::cerr << "exhausted pool did not wake its waiting caller\n";
      std::abort();
    }
    const auto flow = result.get();
    if (wake == Wake::ReturnBuffer) {
      require(flow == GST_FLOW_OK && next && descriptor(next) == original, "pool did not return the released surface");
      gst_buffer_unref(next);
    } else {
      require(flow == GST_FLOW_FLUSHING && !next, "pool did not cancel the waiting acquire");
      gst_buffer_unref(held);
    }
    require(gst_buffer_pool_set_active(pool, FALSE), "pool did not stop after the wait test");
    gst_object_unref(pool);
  }
}

// The mux copies entries into a batch descriptor, leaving their pixels with
// the individual owners. Select entry one from each owner so an implementation
// that looks up an allocation and always takes its first entry is observable.
void borrowed_surfaces() {
  NvBufSurface* source = create(kFormats[0], 2);
  NvBufSurface* target = create(kFormats[0], 2);
  auto source_entry = source->surfaceList[1];
  auto target_entry = target->surfaceList[1];
  NvBufSurface input = *source;
  NvBufSurface output = *target;
  input.batchSize = input.numFilled = output.batchSize = output.numFilled = 1;
  input.surfaceList = &source_entry;
  output.surfaceList = &target_entry;
  require(cudaMemset(source->surfaceList[0].dataPtr, 0x15, source->surfaceList[0].dataSize) == cudaSuccess &&
          cudaMemset(target->surfaceList[0].dataPtr, 0x39, target->surfaceList[0].dataSize) == cudaSuccess,
      "failed to fill neighbouring surfaces");
  const auto image = pattern(source_entry, 7);
  require(cudaMemcpy(source_entry.dataPtr, image.data(), image.size(), cudaMemcpyHostToDevice) == cudaSuccess,
      "could not fill borrowed input");
  const auto expected = rows(source_entry, image, 4);
  // The Jetson default compute engine uses surface arrays. These owners hold device memory.
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "GPU session refused");
  for (bool transform : {false, true}) {
    require(cudaMemset(target_entry.dataPtr, 0, target_entry.dataSize) == cudaSuccess &&
            cudaDeviceSynchronize() == cudaSuccess, "could not clear borrowed output");
    if (transform) {
      NvBufSurfTransformParams params{};
      params.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
      params.transform_filter = NvBufSurfTransformInter_Nearest;
      require(NvBufSurfTransform(&input, &output, &params) == NvBufSurfTransformError_Success,
          "transform refused a borrowed descriptor");
    } else {
      require(NvBufSurfaceCopy(&input, &output) == 0, "copy refused a borrowed descriptor");
    }
    require(rows(target->surfaceList[1], download(target->surfaceList[1]), 4) == expected,
        "borrowed output did not write the owner's selected pixels");
    const auto neighbour = download(target->surfaceList[0]);
    require(std::all_of(neighbour.begin(), neighbour.end(), [](uint8_t value) { return value == 0x39; }),
        "borrowed output overwrote the neighbouring surface");
  }
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed on the owners");
}

// NvBufSurfTransform as PreviewGpuSurface uses it: scale one RGBA surface into
// another on the GPU, with source and destination rectangles.
void transform() {
  const Format& rgba = kFormats[0];
  NvBufSurface* source = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 640, 360);
  NvBufSurface* target = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 320, 180);
  source->numFilled = target->numFilled = 1;
  const NvBufSurfaceParams& in = source->surfaceList[0];
  const NvBufSurfaceParams& out = target->surfaceList[0];
  // Left half one colour, right half another.
  std::vector<uint8_t> image(in.dataSize, 0);
  for (unsigned row = 0; row < 360; ++row)
    for (unsigned column = 0; column < 640; ++column) {
      uint8_t* pixel = image.data() + static_cast<size_t>(row) * in.pitch + column * 4;
      const bool left = column < 320;
      pixel[0] = left ? 200 : 20;
      pixel[1] = left ? 40 : 220;
      pixel[2] = left ? 60 : 120;
      pixel[3] = 255;
    }
  require(cudaMemcpy(in.dataPtr, image.data(), image.size(), cudaMemcpyHostToDevice) == cudaSuccess, "upload failed");
  require(cudaMemset(out.dataPtr, 0, out.dataSize) == cudaSuccess, "clear failed");

  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  session.gpu_id = 0;
  session.cuda_stream = nullptr;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");

  const auto pixel_at = [&](const std::vector<uint8_t>& bytes, unsigned column, unsigned row) {
    return bytes.data() + static_cast<size_t>(row) * out.pitch + column * 4;
  };
  const auto is_colour = [](const uint8_t* pixel, int r, int g, int b) {
    return std::abs(pixel[0] - r) <= 2 && std::abs(pixel[1] - g) <= 2 && std::abs(pixel[2] - b) <= 2;
  };

  // The whole source into the whole target.
  NvBufSurfTransformParams whole{};
  whole.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
  whole.transform_filter = NvBufSurfTransformInter_Bilinear;
  require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Success, "transform failed");
  // The work is complete when the call returns: nothing is waited for here.
  std::vector<uint8_t> result = download(out);
  require(is_colour(pixel_at(result, 80, 90), 200, 40, 60), "the scaled left half differs");
  require(is_colour(pixel_at(result, 240, 90), 20, 220, 120), "the scaled right half differs");

  // The right half of the source into the left half of the target.
  require(cudaMemset(out.dataPtr, 0, out.dataSize) == cudaSuccess, "clear failed");
  NvBufSurfTransformRect from{0, 320, 320, 360};
  NvBufSurfTransformRect to{0, 0, 160, 180};
  NvBufSurfTransformParams cropped{};
  cropped.transform_flag = NVBUFSURF_TRANSFORM_FILTER | NVBUFSURF_TRANSFORM_CROP_SRC | NVBUFSURF_TRANSFORM_CROP_DST;
  cropped.transform_filter = NvBufSurfTransformInter_Bilinear;
  cropped.src_rect = &from;
  cropped.dst_rect = &to;
  require(NvBufSurfTransform(source, target, &cropped) == NvBufSurfTransformError_Success, "cropped transform failed");
  result = download(out);
  require(is_colour(pixel_at(result, 80, 90), 20, 220, 120), "the destination rectangle was not written from the crop");
  const uint8_t* outside = pixel_at(result, 240, 90);
  require(outside[0] == 0 && outside[1] == 0 && outside[2] == 0, "the transform wrote outside its destination rectangle");

  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
}

// What the pool does with a buffer whose memory a second buffer also holds,
// which is how a header-only handoff shares a frame. A pool of one shows it.
// The pool does not reset a descriptor it keeps and a new one has no entry
// marked filled, so the count on the next buffer says which happened. Its
// address would not: a freed descriptor's address is the next one's.
void pool_sharing() {
  struct Case {
    const char* name;
    bool shared;
    bool parent_meta;
    bool header_first;
  };
  for (const Case& entry : {Case{"no second buffer", false, false, false},
           Case{"a second buffer with the same memory and a parent meta", true, true, false},
           Case{"a second buffer with the same memory and no parent meta, released after the pooled one", true, false, false},
           Case{"a second buffer with the same memory and no parent meta, released before the pooled one", true, false, true}}) {
    GstBufferPool* pool = pool_for("RGBA", nullptr, 1, 1);
    require(pool, "the pool rejected its configuration");
    GstBuffer* pooled = nullptr;
    require(gst_buffer_pool_acquire_buffer(pool, &pooled, nullptr) == GST_FLOW_OK, "acquire failed");
    NvBufSurface* const surface = descriptor(pooled);
    require(surface->numFilled == 0, "a new pooled surface has entries marked filled");
    surface->numFilled = 1;
    void* const device = surface->surfaceList[0].dataPtr;
    require(cudaMemset(device, 0x5c, surface->surfaceList[0].dataSize) == cudaSuccess && cudaDeviceSynchronize() == cudaSuccess,
        "fill failed");
#if defined(HSTREAM_USE_HIP)
    const unsigned long discards_before = hm_dsbase_pool_discards();
#endif
    if (!entry.shared) {
      gst_buffer_unref(pooled);
    } else {
      GstBuffer* header = gst_buffer_new();
      gst_buffer_append_memory(header, gst_memory_ref(gst_buffer_peek_memory(pooled, 0)));
      if (entry.parent_meta)
        require(gst_buffer_add_parent_buffer_meta(header, pooled) != nullptr, "no parent meta");
      if (entry.header_first) {
        gst_buffer_unref(header);
        gst_buffer_unref(pooled);
      } else {
        gst_buffer_unref(pooled);
        // The second holder still has the descriptor and the device memory
        // behind it, whatever the pool did with its buffer.
        require(descriptor(header) == surface && surface->surfaceList[0].dataPtr == device,
            "the shared memory changed under its second holder");
#if defined(HSTREAM_USE_HIP)
        require(allocated(device), "the pool freed device memory a second buffer still holds");
#endif
        const std::vector<uint8_t> held = read_now(device, 4096);
        require(held.front() == 0x5c && held.back() == 0x5c, "the device memory a second buffer holds lost its contents");
        gst_buffer_unref(header);
      }
    }
    GstBuffer* next = nullptr;
    require(gst_buffer_pool_acquire_buffer(pool, &next, nullptr) == GST_FLOW_OK, "acquire after sharing failed");
    const bool kept = descriptor(next)->numFilled == 1;
    std::cout << "pool, " << entry.name << ": " << (kept ? "kept" : "freed and allocated again");
    require(kept == (!entry.shared || entry.parent_meta || entry.header_first),
        std::string("the pool did not do what consumers rely on with ") + entry.name);
#if defined(HSTREAM_USE_HIP)
    const unsigned long discarded = hm_dsbase_pool_discards() - discards_before;
    std::cout << ", discards counted " << discarded;
    require(discarded == (kept ? 0u : 1u), "the discard count disagrees with what the pool did");
#endif
    std::cout << '\n';
    gst_buffer_unref(next);
    require(gst_buffer_pool_set_active(pool, FALSE), "the pool did not stop");
#if defined(HSTREAM_USE_HIP)
    require(hm_dsbase_pool_discards() - discards_before == discarded, "stopping the pool counted as a discard");
#endif
    gst_object_unref(pool);
  }
}

NvBufSurfTransformParams bilinear() {
  NvBufSurfTransformParams params{};
  params.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
  params.transform_filter = NvBufSurfTransformInter_Bilinear;
  return params;
}

// How often work is not done when the transform returns, with a session that
// names a stream which does not synchronise with the default one. Two signs,
// both taken before anything waits: the named stream still has work on it,
// or a read that waits for nothing sees pixels the transform has not written.
// Neither can prove completion; they catch a return that came too early,
// which a build with the wait removed shows.
unsigned unfinished_reads(unsigned rounds) {
  cudaStream_t stream = nullptr;
  require(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess, "no stream");
  const Format& rgba = kFormats[0];
  NvBufSurface* source = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 1920, 1080);
  NvBufSurface* target = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 7680, 4320);
  source->numFilled = target->numFilled = 1;
  const NvBufSurfaceParams& out = target->surfaceList[0];
  require(cudaMemset(source->surfaceList[0].dataPtr, 0x7f, source->surfaceList[0].dataSize) == cudaSuccess, "fill failed");
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  session.gpu_id = 0;
  session.cuda_stream = stream;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");
  NvBufSurfTransformParams whole = bilinear();
  unsigned unfinished = 0;
  for (unsigned round = 0; round < rounds; ++round) {
    // The clear is itself queued; wait for it, so that only the transform's
    // completion is in question.
    require(cudaMemset(out.dataPtr, 0, out.dataSize) == cudaSuccess && cudaDeviceSynchronize() == cudaSuccess, "clear failed");
    require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Success, "transform on a named stream failed");
#if defined(HSTREAM_USE_HIP)
    const bool idle = hipStreamQuery(stream) == hipSuccess;
#else
    const bool idle = cudaStreamQuery(stream) == cudaSuccess;
#endif
    unfinished += idle && filled_now(out, 0x7f) ? 0 : 1;
  }
  session.cuda_stream = nullptr;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");
  require(cudaStreamSynchronize(stream) == cudaSuccess && cudaStreamDestroy(stream) == cudaSuccess, "stream teardown failed");
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
  return unfinished;
}

// Holds a stream: a callback queued on it does not return until the test opens
// the gate, and nothing queued behind the callback can start before it does.
struct Gate {
  std::mutex mutex;
  std::condition_variable changed;
  bool reached{false};
  bool open{false};
};

#if defined(HSTREAM_USE_HIP)
void hold(hipStream_t, hipError_t, void* data) {
#else
void CUDART_CB hold(cudaStream_t, cudaError_t, void* data) {
#endif
  auto* gate = static_cast<Gate*>(data);
  std::unique_lock<std::mutex> lock(gate->mutex);
  gate->reached = true;
  gate->changed.notify_all();
  gate->changed.wait(lock, [gate] { return gate->open; });
}

// For a wait that ran out while the runtime still holds a callback or a thread
// of this test. Neither can be unwound, so the process ends.
[[noreturn]] void give_up(const std::string& message) {
  std::cerr << message << std::endl;
  std::_Exit(1);
}

// Whether a transform waits for the stream its session names. The stream is
// held by a callback, and the source's fill is queued behind it. A transform
// that is ordered behind that stream's work cannot finish while the stream is
// held, and reads the source filled once it is let go. One that is not
// finishes while the stream is still held.
//
// What this observes is order and completion, not which stream the kernel ran
// on. A transform that waited for the session's stream and then ran somewhere
// else would pass, and would serve a caller the same.
//
// A transform that waits cannot return early, however busy the GPU is, so the
// case cannot fail one. One that does not wait is caught when it gets through
// its work within the two seconds the stream stays held after the calling
// thread says it is about to call. Held up for longer, on its way into the
// call, inside it or on the device, it would find the source filled and pass.
//
// Every wait is bounded, and one that runs out fails the case.
bool transform_follows_its_stream() {
  const auto patience = std::chrono::seconds(30);
  cudaStream_t stream = nullptr;
  require(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess, "no stream");
  const Format& rgba = kFormats[0];
  NvBufSurface* source = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 640, 360);
  NvBufSurface* target = create(rgba, 1, NVBUF_MEM_CUDA_DEVICE, 320, 180);
  source->numFilled = target->numFilled = 1;
  const NvBufSurfaceParams& in = source->surfaceList[0];
  const NvBufSurfaceParams& out = target->surfaceList[0];
  require(cudaMemset(in.dataPtr, 0, in.dataSize) == cudaSuccess && cudaMemset(out.dataPtr, 0, out.dataSize) == cudaSuccess &&
          cudaDeviceSynchronize() == cudaSuccess,
      "clear failed");
  Gate gate;
#if defined(HSTREAM_USE_HIP)
  require(hipStreamAddCallback(stream, hold, &gate, 0) == hipSuccess, "no stream callback");
#else
  require(cudaStreamAddCallback(stream, hold, &gate, 0) == cudaSuccess, "no stream callback");
#endif
  require(cudaMemsetAsync(in.dataPtr, 0x7f, in.dataSize, stream) == cudaSuccess, "fill failed");
  // Nothing is measured before the callback holds the stream.
  {
    std::unique_lock<std::mutex> lock(gate.mutex);
    if (!gate.changed.wait_for(lock, patience, [&gate] { return gate.reached; }))
      give_up("the stream's callback did not run");
  }
  // Where the thread that transforms has got to, under the gate's lock.
  bool calling = false;
  bool returned = false;
  const auto reach = [&gate](bool* step) {
    const std::lock_guard<std::mutex> lock(gate.mutex);
    *step = true;
    gate.changed.notify_all();
  };
  NvBufSurfTransform_Error result = NvBufSurfTransformError_Execution_Error;
  std::thread worker([&] {
    NvBufSurfTransformConfigParams session{};
    session.compute_mode = NvBufSurfTransformCompute_GPU;
    session.gpu_id = 0;
    session.cuda_stream = stream;
    NvBufSurfTransformParams whole = bilinear();
    const bool ready = cudaSetDevice(0) == cudaSuccess &&
                       NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success;
    reach(&calling);
    if (ready)
      result = NvBufSurfTransform(source, target, &whole);
    reach(&returned);
  });
  bool ran_ahead = false;
  {
    std::unique_lock<std::mutex> lock(gate.mutex);
    if (!gate.changed.wait_for(lock, patience, [&calling] { return calling; }))
      give_up("the thread that transforms did not start");
    // The stream is held and the transform is being called. One that does
    // not wait for the stream has two seconds to come back, far more than the
    // work takes.
    ran_ahead = gate.changed.wait_for(lock, std::chrono::seconds(2), [&returned] { return returned; });
    gate.open = true;
    gate.changed.notify_all();
    if (!gate.changed.wait_for(lock, patience, [&returned] { return returned; }))
      give_up("a transform did not return after its stream was let go");
  }
  worker.join();
  require(result == NvBufSurfTransformError_Success, "transform on a held stream failed");
  require(cudaDeviceSynchronize() == cudaSuccess, "device wait failed");
  const bool filled = filled_now(out, 0x7f);
  require(cudaStreamDestroy(stream) == cudaSuccess, "stream teardown failed");
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
  std::cout << "transform on a held stream: " << (ran_ahead ? "returned while the stream was held" : "waited for the stream")
            << ", and read its source " << (filled ? "after" : "before") << " the fill queued ahead of it\n";
  return !ran_ahead && filled;
}

// Session parameters belong to the calling thread. Two threads transform at
// once, each with its own stream, and what a third thread sets leaves this
// thread's alone.
void transform_threads() {
  const auto worker = [](uint8_t value, std::string* error) {
    try {
      require(cudaSetDevice(0) == cudaSuccess, "no GPU on a second thread");
      cudaStream_t stream = nullptr;
      require(cudaStreamCreateWithFlags(&stream, cudaStreamNonBlocking) == cudaSuccess, "no stream");
      NvBufSurfTransformConfigParams session{};
      session.compute_mode = NvBufSurfTransformCompute_GPU;
      session.gpu_id = 0;
      session.cuda_stream = stream;
      require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");
      NvBufSurface* source = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, 640, 360);
      NvBufSurface* target = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, 320, 180);
      source->numFilled = target->numFilled = 1;
      require(cudaMemset(source->surfaceList[0].dataPtr, value, source->surfaceList[0].dataSize) == cudaSuccess, "fill failed");
      NvBufSurfTransformParams whole = bilinear();
      for (unsigned round = 0; round < 20; ++round) {
        require(cudaMemset(target->surfaceList[0].dataPtr, 0, target->surfaceList[0].dataSize) == cudaSuccess &&
                cudaStreamSynchronize(nullptr) == cudaSuccess,
            "clear failed");
        require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Success, "transform failed on a thread");
        require(cudaStreamSynchronize(stream) == cudaSuccess, "stream wait failed");
        const std::vector<uint8_t> result = download(target->surfaceList[0]);
        require(result[0] == value && result[static_cast<size_t>(179) * target->surfaceList[0].pitch + 319 * 4] == value,
            "a thread's transform wrote another thread's pixels");
      }
      require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");
      require(cudaStreamDestroy(stream) == cudaSuccess, "stream teardown failed");
    } catch (const std::exception& failure) {
      *error = failure.what();
    }
  };
  std::string first_error, second_error;
  std::thread first(worker, uint8_t{0x21}, &first_error);
  std::thread second(worker, uint8_t{0x42}, &second_error);
  first.join();
  second.join();
  require(first_error.empty(), first_error);
  require(second_error.empty(), second_error);

  // This thread's parameters name one stream. Another thread sets and reads
  // back its own, and then asks for a GPU that does not exist; this thread's
  // are still what it set.
  cudaStream_t mine = nullptr;
  require(cudaStreamCreateWithFlags(&mine, cudaStreamNonBlocking) == cudaSuccess, "no stream");
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  session.gpu_id = 0;
  session.cuda_stream = mine;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");
  bool other_reads_its_own = false;
  bool other_kept_its_own = false;
  int refused = 0;
  std::thread other([&] {
    cudaStream_t theirs = nullptr;
    if (cudaSetDevice(0) != cudaSuccess || cudaStreamCreateWithFlags(&theirs, cudaStreamNonBlocking) != cudaSuccess)
      return;
    NvBufSurfTransformConfigParams own{};
    own.compute_mode = NvBufSurfTransformCompute_GPU;
    own.gpu_id = 0;
    own.cuda_stream = theirs;
    NvBufSurfTransformConfigParams read{};
    other_reads_its_own = NvBufSurfTransformSetSessionParams(&own) == NvBufSurfTransformError_Success &&
        NvBufSurfTransformGetSessionParams(&read) == NvBufSurfTransformError_Success && read.cuda_stream == theirs &&
        read.gpu_id == 0 && read.compute_mode == NvBufSurfTransformCompute_GPU;
    NvBufSurfTransformConfigParams unusable = own;
    unusable.gpu_id = 4096;
    refused = NvBufSurfTransformSetSessionParams(&unusable);
    read = {};
    other_kept_its_own = NvBufSurfTransformGetSessionParams(&read) == NvBufSurfTransformError_Success &&
        read.cuda_stream == theirs && read.gpu_id == 0 && read.compute_mode == NvBufSurfTransformCompute_GPU;
    (void)cudaStreamDestroy(theirs);
  });
  other.join();
  require(other_reads_its_own, "a thread did not read back the session parameters it set");
  NvBufSurfTransformConfigParams read{};
  require(NvBufSurfTransformGetSessionParams(&read) == NvBufSurfTransformError_Success && read.cuda_stream == mine &&
          read.gpu_id == 0 && read.compute_mode == NvBufSurfTransformCompute_GPU,
      "another thread's session parameters replaced this thread's");
  std::cout << "session parameters for a GPU that does not exist: returns " << refused << ", the thread's own are "
            << (other_kept_its_own ? "kept" : "changed") << '\n';
  require(refused == NvBufSurfTransformError_Invalid_Params, "session parameters for a GPU that does not exist were taken");
  require(other_kept_its_own, "refused session parameters replaced the thread's own");
  session.cuda_stream = nullptr;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "session parameters rejected");
  require(cudaStreamDestroy(mine) == cudaSuccess, "stream teardown failed");
}

constexpr NvBufSurfTransform_Flip kOrientations[] = {
    NvBufSurfTransform_None,
    NvBufSurfTransform_Rotate90,
    NvBufSurfTransform_Rotate180,
    NvBufSurfTransform_Rotate270,
    NvBufSurfTransform_FlipX,
    NvBufSurfTransform_FlipY,
    NvBufSurfTransform_Transpose,
    NvBufSurfTransform_InvTranspose};

bool swaps_axes(NvBufSurfTransform_Flip flip) {
  return flip == NvBufSurfTransform_Rotate90 || flip == NvBufSurfTransform_Rotate270 ||
      flip == NvBufSurfTransform_Transpose || flip == NvBufSurfTransform_InvTranspose;
}

// Map a source pixel's center forward into the output. This is independent
// of the HIP kernels, which run at output pixels and sample backwards.
std::pair<unsigned, unsigned> rotate_forward(
    NvBufSurfTransform_Flip flip,
    unsigned x,
    unsigned y,
    unsigned width,
    unsigned height) {
  switch (flip) {
    case NvBufSurfTransform_None:
      return {x, y};
    case NvBufSurfTransform_Rotate90:
      return {y, width - 1 - x};
    case NvBufSurfTransform_Rotate180:
      return {width - 1 - x, height - 1 - y};
    case NvBufSurfTransform_Rotate270:
      return {height - 1 - y, x};
    case NvBufSurfTransform_FlipX:
      return {width - 1 - x, y};
    case NvBufSurfTransform_FlipY:
      return {x, height - 1 - y};
    case NvBufSurfTransform_Transpose:
      return {y, x};
    case NvBufSurfTransform_InvTranspose:
      return {height - 1 - y, width - 1 - x};
  }
  throw std::runtime_error("unknown orientation");
}

void higher_order_resampling() {
  constexpr unsigned w = 64, h = 40, dw = 96, dh = 24;
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  require(
      NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success,
      "configure higher-order transform");
  for (bool ten : {false, true}) {
#ifndef HSTREAM_USE_HIP
    // SDK packed ten-bit resizing filters the storage bytes. AMD operates
    // on the color channels; compare the shared eight-bit format on NVIDIA.
    if (ten)
      continue;
#endif
    auto* in = create(kFormats[ten], 1, NVBUF_MEM_CUDA_DEVICE, w, h);
    auto* out = create(kFormats[ten], 1, NVBUF_MEM_CUDA_DEVICE, dw, dh);
    in->numFilled = 1;
    const auto& src = in->surfaceList[0];
    const auto& dst = out->surfaceList[0];
    const unsigned bits = ten ? 10 : 8, mask = (1u << bits) - 1, scale = ten ? 4 : 1;
    std::vector<uint32_t> pixels(w * h), result(dw * dh);
    for (unsigned y = 0; y < h; ++y)
      for (unsigned x = 0; x < w; ++x) {
        const auto red = (128 +
                          (x == 0        ? 80
                               : x == 20 ? 96
                                         : 0)) *
            scale,
                   green = (128 +
                            (y == h - 1    ? 90
                                 : y == 17 ? 100
                                           : 0)) *
            scale;
        pixels[y * w + x] = red | (green << bits) | (127 * scale << (bits * 2)) | ((ten ? 3u : 255u) << (bits * 3));
      }
    require(
        cudaMemcpy2D(src.dataPtr, src.pitch, pixels.data(), w * 4, w * 4, h, cudaMemcpyHostToDevice) == cudaSuccess,
        "upload filter impulses");
    for (bool lanczos : {false, true}) {
      NvBufSurfTransformParams params{};
      params.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
      params.transform_filter = lanczos ? NvBufSurfTransformInter_Algo3 : NvBufSurfTransformInter_Algo1;
      require(NvBufSurfTransform(in, out, &params) == NvBufSurfTransformError_Success, "filter packed impulses");
      require(
          cudaMemcpy2D(result.data(), dw * 4, dst.dataPtr, dst.pitch, dw * 4, dh, cudaMemcpyDeviceToHost) ==
              cudaSuccess,
          "read filter impulses");
      for (unsigned y = 0; y < dh; ++y)
        for (unsigned x = 0; x < dw; ++x) {
          const auto weight = [&](int s, int n, int d, int m) {
            return hm::gpu::testing::InterpolationWeight(lanczos, s, n, d, m);
          };
          const double red = scale * (128 + 80 * weight(0, w, x, dw) + 96 * weight(20, w, x, dw));
          const double green = scale * (128 + 90 * weight(h - 1, h, y, dh) + 100 * weight(17, h, y, dh));
          const auto p = result[y * dw + x];
          require(
              std::abs(static_cast<int>(p & mask) - std::lround(red)) <= 1 &&
                  std::abs(static_cast<int>((p >> bits) & mask) - std::lround(green)) <= 1 &&
                  ((p >> (2 * bits)) & mask) == 127 * scale && (p >> (3 * bits)) == (ten ? 3u : 255u),
              "higher-order impulse differs at " + std::to_string(x) + "," + std::to_string(y) + " (filter " +
                  std::to_string(params.transform_filter) + ")");
        }
    }
    require(NvBufSurfaceDestroy(in) == 0 && NvBufSurfaceDestroy(out) == 0, "release filter surfaces");
  }
}
void transform_packed_depths() {
  // Include every RGB10A2 color code and every RGBA alpha byte in one image.
  constexpr unsigned width = 66, height = 32;
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "configure depth session");
  for (const bool ten : {false, true}) {
    NvBufSurface* source = create(kFormats[ten], 1, NVBUF_MEM_CUDA_DEVICE, width, height);
    NvBufSurface* target = create(kFormats[!ten], 1, NVBUF_MEM_CUDA_DEVICE, width, height);
    source->numFilled = 1;
    const unsigned bits = ten ? 10 : 8, to_bits = ten ? 8 : 10;
    std::vector<uint32_t> words(width * height), wanted(words.size());
    for (unsigned i = 0; i < words.size(); ++i) {
      for (unsigned c = 0; c < 4; ++c) {
        const unsigned mask = c == 3 && ten ? 3 : (1u << bits) - 1;
        const unsigned value = (i + 193 * c) & mask;
        words[i] |= value << (bits * c);
        const unsigned output = c == 3 ? (value & 3) : ten ? value / 4 : value * 4;
        wanted[i] |= output << (to_bits * c);
      }
    }
    const auto& in = source->surfaceList[0];
    auto& out = target->surfaceList[0];
    require(
        cudaMemcpy2D(in.dataPtr, in.pitch, words.data(), width * 4, width * 4, height, cudaMemcpyHostToDevice) ==
            cudaSuccess,
        "upload all packed codes");
    NvBufSurfTransformParams params{};
    params.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
    params.transform_filter = NvBufSurfTransformInter_Nearest;
    require(NvBufSurfTransform(source, target, &params) == NvBufSurfTransformError_Success, "change packed depth");
    std::vector<uint32_t> actual(words.size());
    require(
        cudaMemcpy2D(actual.data(), width * 4, out.dataPtr, out.pitch, width * 4, height, cudaMemcpyDeviceToHost) ==
            cudaSuccess,
        "read all packed codes");
    require(actual == wanted, "packed depth RGB or alpha differs from the SDK");
#ifdef HSTREAM_USE_HIP
    auto* original = out.dataPtr;
    out.dataPtr = static_cast<unsigned char*>(in.dataPtr) + sizeof(uint32_t);
    require(
        NvBufSurfTransform(source, target, &params) == NvBufSurfTransformError_Invalid_Params,
        "accepted an aliased packed depth output");
    out.dataPtr = original;
    for (auto* image : {source, target}) {
      auto& format = image->surfaceList[0].colorFormat;
      const auto valid = format;
      std::memset(&format, 0xff, sizeof(format));
      require(
          NvBufSurfTransform(source, target, &params) == NvBufSurfTransformError_Unsupported,
          "accepts unsupported C color-format code");
      format = valid;
    }
#endif
    require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "release packed surfaces");
  }
}

// The high-bit stitcher's panorama holds blue in its low ten bits. On its way
// to eight-bit RGBA each colour loses its two low bits and the first and third
// change places; the two alpha bits are carried as they are.
void transform_blue_first_depth() {
  constexpr unsigned width = 66, height = 32;
  const Format blue_first{NVBUF_COLOR_FORMAT_BGRA_10_10_10_2_709, "BGRA_10_10_10_2_709", nullptr, 1, 4};
  NvBufSurfTransformConfigParams session{};
  session.compute_mode = NvBufSurfTransformCompute_GPU;
  require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "configure swap session");
  NvBufSurface* source = create(blue_first, 1, NVBUF_MEM_CUDA_DEVICE, width, height);
  NvBufSurface* target = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, width, height);
  source->numFilled = 1;
  // Every ten-bit code in each colour and every alpha, with the three colours
  // out of step so that a channel in the wrong place shows.
  std::vector<uint32_t> words(width * height), wanted(words.size());
  for (unsigned i = 0; i < words.size(); ++i) {
    const unsigned blue = i & 1023, green = (i + 193) & 1023, red = (i + 386) & 1023, alpha = (i + 579) & 3;
    words[i] = blue | (green << 10) | (red << 20) | (alpha << 30);
    wanted[i] = (red / 4) | ((green / 4) << 8) | ((blue / 4) << 16) | (alpha << 24);
  }
  const auto& in = source->surfaceList[0];
  const auto& out = target->surfaceList[0];
  require(
      cudaMemcpy2D(in.dataPtr, in.pitch, words.data(), width * 4, width * 4, height, cudaMemcpyHostToDevice) ==
          cudaSuccess,
      "upload all blue-first codes");
  NvBufSurfTransformParams params{};
  params.transform_flag = NVBUFSURF_TRANSFORM_FILTER;
  params.transform_filter = NvBufSurfTransformInter_Nearest;
  require(
      NvBufSurfTransform(source, target, &params) == NvBufSurfTransformError_Success,
      "change blue-first depth to RGBA");
  std::vector<uint32_t> actual(words.size());
  require(
      cudaMemcpy2D(actual.data(), width * 4, out.dataPtr, out.pitch, width * 4, height, cudaMemcpyDeviceToHost) ==
          cudaSuccess,
      "read all RGBA codes");
  for (unsigned i = 0; i < words.size(); ++i) {
    if (actual[i] == wanted[i])
      continue;
    char detail[160];
    std::snprintf(
        detail,
        sizeof(detail),
        "blue-first word %u: 0x%08x became 0x%08x, expected 0x%08x",
        i,
        words[i],
        actual[i],
        wanted[i]);
    require(false, detail);
  }
  std::cout << "blue-first ten-bit to RGBA: " << words.size() << " words as the SDK converts them\n";
#ifdef HSTREAM_USE_HIP
  // The other direction, and a ten-bit target, are not what the Program path
  // needs and are refused.
  target->numFilled = 1;
  require(
      NvBufSurfTransform(target, source, &params) == NvBufSurfTransformError_Unsupported,
      "accepted RGBA to blue-first ten-bit");
  NvBufSurface* ten = create(kFormats[1], 1, NVBUF_MEM_CUDA_DEVICE, width, height);
  require(
      NvBufSurfTransform(source, ten, &params) == NvBufSurfTransformError_Unsupported,
      "accepted blue-first to red-first ten-bit");
  require(NvBufSurfaceDestroy(ten) == 0, "release ten-bit surface");
#endif
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "release blue-first surfaces");
}

void transform_orientations() {
  constexpr unsigned width = 64, height = 48;
  for (const auto& format : {kFormats[0], kFormats[1]}) {
    NvBufSurface* source = create(format, 1, NVBUF_MEM_CUDA_DEVICE, width, height);
    source->numFilled = 1;
    const auto& in = source->surfaceList[0];
    const auto input = pattern(in, 213);
    require(
        cudaMemcpy(in.dataPtr, input.data(), input.size(), cudaMemcpyHostToDevice) == cudaSuccess,
        "orientation upload failed");
    NvBufSurfTransformConfigParams session{};
    session.compute_mode = NvBufSurfTransformCompute_GPU;
    require(NvBufSurfTransformSetSessionParams(&session) == NvBufSurfTransformError_Success, "configure flip session");
    for (const auto flip : kOrientations) {
      const bool swapped = swaps_axes(flip);
      NvBufSurface* target = create(format, 1, NVBUF_MEM_CUDA_DEVICE, width, height);
      target->numFilled = 1;
      const auto& out = target->surfaceList[0];
      NvBufSurfTransformRect from{6, 8, 24, 16};
      NvBufSurfTransformRect to{4, 12, swapped ? from.height : from.width, swapped ? from.width : from.height};
      NvBufSurfTransformParams params{};
      params.transform_flag = NVBUFSURF_TRANSFORM_FILTER | NVBUFSURF_TRANSFORM_FLIP | NVBUFSURF_TRANSFORM_CROP_SRC |
          NVBUFSURF_TRANSFORM_CROP_DST;
      params.transform_filter = NvBufSurfTransformInter_Nearest;
      params.transform_flip = flip;
      params.src_rect = &from;
      params.dst_rect = &to;
      require(
          cudaMemset(out.dataPtr, 0xa5, out.dataSize) == cudaSuccess && cudaDeviceSynchronize() == cudaSuccess,
          "initialize orientation output");
      require(NvBufSurfTransform(source, target, &params) == NvBufSurfTransformError_Success, "orient packed image");
      const auto actual = download(out);
      std::vector<uint8_t> expected(out.dataSize, 0xa5);
      for (unsigned y = 0; y < from.height; ++y) {
        for (unsigned x = 0; x < from.width; ++x) {
          auto [u, v] = rotate_forward(flip, x, y, from.width, from.height);
          std::memcpy(
              expected.data() + (to.top + v) * out.pitch + (to.left + u) * 4,
              input.data() + (from.top + y) * in.pitch + (from.left + x) * 4,
              4);
        }
      }
      require(
          expected == actual,
          "orientation or crop differs for " + std::string(format.name) +
              " flip=" + std::to_string(static_cast<unsigned>(flip)));
      require(NvBufSurfaceDestroy(target) == 0, "destroy orientation output");
    }
    require(NvBufSurfaceDestroy(source) == 0, "destroy orientation source");
  }
}

#if defined(HSTREAM_USE_HIP)
// Reference area average on a fine integer grid. Each destination pixel
// covers exactly from.width by from.height grid cells. Enumerating those
// cells independently checks the kernel's analytic overlap weights.
void amd_interpolation() {
  for (unsigned bits : {8u, 10u}) {
    const auto& format = kFormats[bits == 8 ? 0 : 1];
    NvBufSurface* src = create(format, 1, NVBUF_MEM_CUDA_DEVICE, 32, 24);
    NvBufSurface* dst = create(format, 1, NVBUF_MEM_CUDA_DEVICE, 32, 24);
    src->numFilled = dst->numFilled = 1;
    const auto& in = src->surfaceList[0];
    const auto& out = dst->surfaceList[0];
    const auto bytes = pattern(in, 42);
    require(cudaMemcpy(in.dataPtr, bytes.data(), bytes.size(), cudaMemcpyHostToDevice) == cudaSuccess, "upload failed");
    const NvBufSurfTransformRect from{3, 4, 17, 13};
    for (const auto to : {NvBufSurfTransformRect{1, 2, 7, 5}, NvBufSurfTransformRect{1, 2, 21, 17},
                          NvBufSurfTransformRect{1, 2, 5, 17}, NvBufSurfTransformRect{1, 2, 1, 1}}) {
      for (const auto filter : {NvBufSurfTransformInter_Algo2, NvBufSurfTransformInter_Default}) {
        require(cudaMemset(out.dataPtr, 0xa5, out.dataSize) == cudaSuccess &&
                cudaDeviceSynchronize() == cudaSuccess, "clear failed");
        auto source_rect = from;
        auto dest_rect = to;
        NvBufSurfTransformParams params{};
        params.transform_flag = NVBUFSURF_TRANSFORM_CROP_SRC | NVBUFSURF_TRANSFORM_CROP_DST | NVBUFSURF_TRANSFORM_FILTER;
        params.transform_filter = filter;
        params.src_rect = &source_rect;
        params.dst_rect = &dest_rect;
        require(NvBufSurfTransform(src, dst, &params) == NvBufSurfTransformError_Success, "interpolation failed");
        std::vector<uint8_t> expected(out.dataSize, 0xa5);
        const auto word_at = [&](unsigned x, unsigned y) {
          uint32_t pixel;
          std::memcpy(&pixel, bytes.data() + (from.top + y) * in.pitch + (from.left + x) * 4, sizeof(pixel));
          return pixel;
        };
        for (unsigned y = 0; y < to.height; ++y) {
          for (unsigned x = 0; x < to.width; ++x) {
            uint32_t pixel = 0;
            if (filter == NvBufSurfTransformInter_Default) {
              pixel = word_at((2 * x + 1) * from.width / (2 * to.width), (2 * y + 1) * from.height / (2 * to.height));
            } else {
              unsigned sum[4]{};
              const unsigned count = from.width * from.height;
              for (unsigned j = 0; j < from.height; ++j) {
                for (unsigned i = 0; i < from.width; ++i) {
                  const auto sample = word_at((x * from.width + i) / to.width, (y * from.height + j) / to.height);
                  for (unsigned c = 0; c < 4; ++c)
                    sum[c] += (sample >> (c * bits)) & ((1u << bits) - 1);
                }
              }
              for (unsigned c = 0; c < 4; ++c)
                pixel |= ((sum[c] + count / 2) / count) << (bits * c);
            }
            std::memcpy(expected.data() + (to.top + y) * out.pitch + (to.left + x) * 4, &pixel, sizeof(pixel));
          }
        }
        require(download(out) == expected, "interpolation result or destination padding differed");
        // Rotate the independently computed, scaled reference forward. The
        // kernel instead locates each destination pixel in the source crop.
        for (const auto flip : kOrientations) {
          if (flip == NvBufSurfTransform_None)
            continue;
          params.transform_flag |= NVBUFSURF_TRANSFORM_FLIP;
          params.transform_flip = flip;
          dest_rect = to;
          if (swaps_axes(flip))
            std::swap(dest_rect.width, dest_rect.height);
          require(
              cudaMemset(out.dataPtr, 0xa5, out.dataSize) == cudaSuccess && cudaDeviceSynchronize() == cudaSuccess,
              "clear oriented interpolation output");
          require(NvBufSurfTransform(src, dst, &params) == NvBufSurfTransformError_Success, "orient resampled crop");
          std::vector<uint8_t> rotated(out.dataSize, 0xa5);
          for (unsigned y = 0; y < to.height; ++y) {
            for (unsigned x = 0; x < to.width; ++x) {
              const auto [u, v] = rotate_forward(flip, x, y, to.width, to.height);
              std::memcpy(
                  rotated.data() + (to.top + v) * out.pitch + (to.left + u) * 4,
                  expected.data() + (to.top + y) * out.pitch + (to.left + x) * 4,
                  4);
            }
          }
          require(download(out) == rotated, "oriented interpolation differs from rotated CPU result");
        }
      }
    }
    require(NvBufSurfaceDestroy(src) == 0 && NvBufSurfaceDestroy(dst) == 0, "destroy failed");
  }
}

// What the AMD implementation guarantees where nothing relies on the SDK's
// behaviour, so that a mistake fails here and not as a fault on the device.
void amd_only() {
  // Destroy frees by its own record of what it allocated, on any descriptor
  // edit, and refuses a descriptor it did not create.
  NvBufSurface* surface = create(kFormats[0], 2);
  void* const memory[2] = {surface->surfaceList[0].dataPtr, surface->surfaceList[1].dataPtr};
  require(allocated(memory[0]) && allocated(memory[1]), "the runtime does not know a surface's memory");
  surface->surfaceList[1].dataPtr = nullptr;
  surface->batchSize = 1;
  require(NvBufSurfaceDestroy(surface) == 0, "destroy failed on an edited descriptor");
  require(!allocated(memory[0]) && !allocated(memory[1]), "destroy left device memory allocated");
  NvBufSurface foreign{};
  require(NvBufSurfaceDestroy(&foreign) == -1, "destroy accepted a descriptor it did not create");

  // A size given outright asks for that many bytes whatever the geometry. It
  // is refused, not answered with a surface of another size.
  {
    NvBufSurfaceCreateParams params{};
    params.width = 1;
    params.height = 1;
    params.size = 4096;
    params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
    params.layout = NVBUF_LAYOUT_PITCH;
    params.memType = NVBUF_MEM_CUDA_DEVICE;
    NvBufSurface* sized = nullptr;
    require(NvBufSurfaceCreate(&sized, 1, &params) != 0 && !sized, "a surface was created smaller than the size asked for");
  }

  // A pool whose second buffer cannot be allocated fails to start, and gives
  // back its first. The library is told to refuse the second surface, so the
  // case does not depend on how much device memory is free.
  {
    const unsigned long live_before = hm_dsbase_live_surfaces();
    const unsigned long discards_before = hm_dsbase_pool_discards();
    GstBufferPool* pool = gst_nvds_buffer_pool_new();
    GstCaps* caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "RGBA", "width", G_TYPE_INT, int(kWidth),
        "height", G_TYPE_INT, int(kHeight), "framerate", GST_TYPE_FRACTION, 30, 1, nullptr);
    gst_caps_set_features(caps, 0, gst_caps_features_new("memory:NVMM", nullptr));
    GstStructure* config = gst_buffer_pool_get_config(pool);
    gst_buffer_pool_config_set_params(config, caps, sizeof(NvBufSurface), 2, 2);
    gst_structure_set(config, "memtype", G_TYPE_UINT, guint(NVBUF_MEM_CUDA_DEVICE), "gpu-id", G_TYPE_UINT, 0u, "batch-size",
        G_TYPE_UINT, 1u, nullptr);
    gst_caps_unref(caps);
    require(gst_buffer_pool_set_config(pool, config), "the pool rejected its configuration");
    hm_dsbase_refuse_surface(2);
    const gboolean started = gst_buffer_pool_set_active(pool, TRUE);
    // Nothing left to wait for says the refusal happened: the pool asked for
    // its second surface, which it does only once it has the first. A first
    // surface that failed on its own would leave the refusal waiting.
    require(hm_dsbase_refuse_surface(0) == 0, "the pool did not get as far as its second surface");
    require(!started, "a pool whose second buffer could not be allocated started");
    require(hm_dsbase_live_surfaces() == live_before, "a pool that failed to start kept a surface");
    require(hm_dsbase_pool_discards() == discards_before, "a failed start counted its buffers as discarded");
    // The same pool starts once its buffers can be had, and gives them back.
    require(gst_buffer_pool_set_active(pool, TRUE) && hm_dsbase_live_surfaces() == live_before + 2, "the pool did not start");
    require(gst_buffer_pool_set_active(pool, FALSE) && hm_dsbase_live_surfaces() == live_before, "the pool kept a surface");
    gst_object_unref(pool);
  }

  // The transform refuses a descriptor that names another GPU than the
  // session's, and one whose pitch cannot hold its rows.
  NvBufSurface* source = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, 640, 360);
  NvBufSurface* target = create(kFormats[0], 1, NVBUF_MEM_CUDA_DEVICE, 320, 180);
  source->numFilled = target->numFilled = 1;
  NvBufSurfTransformParams whole = bilinear();
  std::memset(&whole.transform_flip, 0xff, sizeof(whole.transform_flip));
  require(
      NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Success,
      "used transform_flip without the flip flag");
  whole.transform_flag |= NVBUFSURF_TRANSFORM_FLIP;
  require(
      NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Unsupported,
      "accepted unknown orientation");
  whole.transform_flip = NvBufSurfTransform_FlipX;
  const auto original_target = target->surfaceList[0];
  for (const unsigned offset : {0u, 4u}) {
    target->surfaceList[0].dataPtr = static_cast<unsigned char*>(source->surfaceList[0].dataPtr) + offset;
    require(
        NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
        "accepted overlapping source and oriented output storage");
  }
  target->surfaceList[0] = original_target;
  {
    // The first output aliases a later input. Reject the entire call before
    // writing a caller-owned byte, including in the first batch slot.
    auto two_sources = *source, two_targets = *target;
    NvBufSurfaceParams inputs[2] = {source->surfaceList[0], target->surfaceList[0]};
    NvBufSurfaceParams outputs[2] = {target->surfaceList[0], source->surfaceList[0]};
    two_sources.batchSize = two_sources.numFilled = two_targets.batchSize = 2;
    two_sources.surfaceList = inputs;
    two_targets.surfaceList = outputs;
    const auto before = download(outputs[0]);
    require(
        NvBufSurfTransform(&two_sources, &two_targets, &whole) == NvBufSurfTransformError_Invalid_Params,
        "accepted a rotated output that aliases another source in the batch");
    require(download(outputs[0]) == before, "alias rejection changed an earlier output");
  }
  whole = bilinear();
  source->gpuId = 1;
  require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
      "the transform took a surface of another GPU than its session's");
  source->gpuId = 0;
  const uint32_t pitch = source->surfaceList[0].pitch;
  source->surfaceList[0].pitch = 640 * 4 - 4;
  require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
      "the transform took a pitch narrower than a row");
  source->surfaceList[0].pitch = pitch;
  for (auto* surface : {source, target}) {
    auto& entry = surface->surfaceList[0];
    const auto original = entry;
    entry.dataSize = (entry.height - 1) * entry.pitch + entry.width * 4 - 1;
    require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
        "transform accepted a truncated final row");
    entry = original;
    entry.dataPtr = static_cast<unsigned char*>(entry.dataPtr) + 1;
    require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
        "transform accepted unaligned packed pixels");
    entry = original;
    ++entry.pitch;
    require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Invalid_Params,
        "transform accepted unaligned packed rows");
    entry = original;
  }
  // A runtime call that failed leaves its error with the thread. The
  // transform must not report it as its own launch's.
  void* impossible = nullptr;
  require(hm::gpu::AllocateDeviceReady(&impossible, size_t(1) << 60) != hipSuccess, "an impossible allocation succeeded");
  require(NvBufSurfTransform(source, target, &whole) == NvBufSurfTransformError_Success,
      "a transform reported an earlier call's failure");
  // A flag that is not implemented is refused, not ignored.
  NvBufSurfTransformParams normalised = bilinear();
  normalised.transform_flag |= NVBUFSURF_TRANSFORM_NORMALIZE;
  require(NvBufSurfTransform(source, target, &normalised) == NvBufSurfTransformError_Unsupported,
      "a transform flag that is not implemented was ignored");
  require(NvBufSurfaceDestroy(source) == 0 && NvBufSurfaceDestroy(target) == 0, "destroy failed");

  // Only the whole of a pooled memory can be shared: part of a descriptor
  // means nothing.
  GstBufferPool* pool = pool_for("RGBA", nullptr, 1, 1);
  require(pool, "the pool rejected its configuration");
  GstBuffer* buffer = nullptr;
  require(gst_buffer_pool_acquire_buffer(pool, &buffer, nullptr) == GST_FLOW_OK, "acquire failed");
  GstMemory* pooled = gst_buffer_peek_memory(buffer, 0);
  require(gst_memory_share(pooled, 8, 16) == nullptr, "part of a descriptor was shared");
  GstMemory* whole_share = gst_memory_share(pooled, 0, -1);
  require(whole_share != nullptr, "the whole memory could not be shared");
  GstMapInfo map;
  require(gst_memory_map(whole_share, &map, GST_MAP_READ) && map.data == reinterpret_cast<guint8*>(descriptor(buffer)),
      "a share does not map to the descriptor");
  gst_memory_unmap(whole_share, &map);
  gst_memory_unref(whole_share);
  gst_buffer_unref(buffer);
  require(gst_buffer_pool_set_active(pool, FALSE), "the pool did not stop");
  gst_object_unref(pool);
}
#endif
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  try {
    require(cudaSetDevice(0) == cudaSuccess, "no GPU");
    layouts();
    copy();
    pool_formats();
    pool();
    pool_sharing();
    pool_wait();
    borrowed_surfaces();
    transform();
    const unsigned unfinished = unfinished_reads(20);
    std::cout << "transform on a named stream: " << unfinished << " of 20 returns came before the work was done\n";
    require(unfinished == 0, "the transform returned before its work on a named stream was complete");
    require(transform_follows_its_stream(), "the transform did not wait for the stream its session names");
    const unsigned copies = unfinished_copies(20);
    std::cout << "copy: " << copies << " of 20 returns came before the copy was done\n";
    require(copies == 0, "the copy returned before it was complete");
    transform_threads();
    transform_orientations();
    transform_packed_depths();
    transform_blue_first_depth();
    higher_order_resampling();
#if defined(HSTREAM_USE_HIP)
    amd_only();
    amd_interpolation();
#endif
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  std::cout << "Surface behaviour tests passed\n";
  return 0;
}
