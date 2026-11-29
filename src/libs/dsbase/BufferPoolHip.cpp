// gst_nvds_buffer_pool_new on HIP: the pool that DeepStream's elements, and
// ours, take batched surfaces from. NVIDIA publishes its declaration in
// gstnvdsbufferpool.h and not the library.
//
// A buffer holds one memory. Mapping it returns the NvBufSurface descriptor,
// whose address stays the same for the life of the memory. The configuration
// is what the SDK's pool reads: video caps, and "memtype", "gpu-id" and
// "batch-size" in the config structure. Waiting at the maximum, and waking on
// flush, are GstBufferPool's.

#include <gst/gst.h>
#include <gst/video/video.h>

#include <atomic>
#include <cstring>

#include "gstnvdsbufferpool.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/dsbase/SurfaceLayout.h"
#include "nvbufsurface.h"

namespace {
struct SurfaceMemory {
  GstMemory memory;
  NvBufSurface* surface;
};

std::atomic<unsigned long> descriptor_copies{0};
std::atomic<unsigned long> pool_discards{0};
} // namespace

extern "C" unsigned long hm_dsbase_descriptor_copies(void) {
  return descriptor_copies.load();
}

extern "C" unsigned long hm_dsbase_pool_discards(void) {
  return pool_discards.load();
}

G_BEGIN_DECLS
#define HM_TYPE_NVDS_ALLOCATOR (hm_nvds_allocator_get_type())
G_DECLARE_FINAL_TYPE(HmNvdsAllocator, hm_nvds_allocator, HM, NVDS_ALLOCATOR, GstAllocator)
G_END_DECLS

struct _HmNvdsAllocator {
  GstAllocator parent;
};
G_DEFINE_TYPE(HmNvdsAllocator, hm_nvds_allocator, GST_TYPE_ALLOCATOR)

static gpointer memory_map(GstMemory* memory, gsize, GstMapFlags) {
  return reinterpret_cast<SurfaceMemory*>(memory)->surface;
}

static void memory_unmap(GstMemory*) {}

// A share is another view of the same descriptor. It keeps its parent, and
// through it the device memory, alive. Only the whole memory can be shared:
// GStreamer adds a memory's offset to the pointer a map returns, so a share of
// part of it would map to the middle of the descriptor.
static GstMemory* memory_share(GstMemory* memory, gssize offset, gssize size) {
  if (offset != 0 || (size != -1 && static_cast<gsize>(size) != memory->size))
    return nullptr;
  auto* shared = g_new0(SurfaceMemory, 1);
  GstMemory* parent = memory->parent ? memory->parent : memory;
  gst_memory_init(
      GST_MEMORY_CAST(shared),
      static_cast<GstMemoryFlags>(GST_MINI_OBJECT_FLAGS(parent) | GST_MINI_OBJECT_FLAG_LOCK_READONLY),
      memory->allocator,
      parent,
      memory->maxsize,
      memory->align,
      memory->offset + offset,
      size == -1 ? memory->size - offset : static_cast<gsize>(size));
  shared->surface = reinterpret_cast<SurfaceMemory*>(memory)->surface;
  return GST_MEMORY_CAST(shared);
}

// What GStreamer's own copy does with the SDK's allocator, which has none:
// the mapped bytes, that is the descriptor, into ordinary memory. The pixels
// are not copied and the copy does not keep them alive. It is spelled out
// here only so that it can be counted.
static GstMemory* memory_copy(GstMemory* memory, gssize offset, gssize size) {
  ++descriptor_copies;
  const gsize bytes = size == -1 ? memory->size - offset : static_cast<gsize>(size);
  GstMemory* copy = gst_allocator_alloc(nullptr, bytes, nullptr);
  GstMapInfo target;
  if (!copy || !gst_memory_map(copy, &target, GST_MAP_WRITE)) {
    if (copy)
      gst_memory_unref(copy);
    return nullptr;
  }
  std::memcpy(
      target.data,
      reinterpret_cast<const guint8*>(reinterpret_cast<SurfaceMemory*>(memory)->surface) + memory->offset + offset,
      bytes);
  gst_memory_unmap(copy, &target);
  return copy;
}

static void allocator_free(GstAllocator*, GstMemory* memory) {
  auto* surface_memory = reinterpret_cast<SurfaceMemory*>(memory);
  // Only the memory that was allocated owns the surface; a share borrows it.
  if (!memory->parent && surface_memory->surface)
    NvBufSurfaceDestroy(surface_memory->surface);
  g_free(surface_memory);
}

static void hm_nvds_allocator_class_init(HmNvdsAllocatorClass* klass) {
  GST_ALLOCATOR_CLASS(klass)->alloc = nullptr;
  GST_ALLOCATOR_CLASS(klass)->free = allocator_free;
}

static void hm_nvds_allocator_init(HmNvdsAllocator* self) {
  GstAllocator* allocator = GST_ALLOCATOR_CAST(self);
  allocator->mem_type = GST_NVDS_MEMORY_TYPE;
  allocator->mem_map = memory_map;
  allocator->mem_unmap = memory_unmap;
  allocator->mem_share = memory_share;
  allocator->mem_copy = memory_copy;
  GST_OBJECT_FLAG_SET(allocator, GST_ALLOCATOR_FLAG_CUSTOM_ALLOC);
}

struct _GstNvDsBufferPoolPrivate {
  GstAllocator* allocator;
  NvBufSurfaceCreateParams create;
  guint batch_size;
  gint stopping;
};

G_DEFINE_TYPE_WITH_PRIVATE(GstNvDsBufferPool, gst_nvds_buffer_pool, GST_TYPE_BUFFER_POOL)

static const gchar** pool_get_options(GstBufferPool*) {
  static const gchar* options[] = {GST_BUFFER_POOL_OPTION_VIDEO_META, GST_BUFFER_POOL_OPTION_NVDS_META, nullptr};
  return options;
}

static gboolean pool_set_config(GstBufferPool* pool, GstStructure* config) {
  GstNvDsBufferPoolPrivate* priv = GST_NVDS_BUFFER_POOL_CAST(pool)->priv;
  GstCaps* caps = nullptr;
  guint size = 0, minimum = 0, maximum = 0;
  if (!gst_buffer_pool_config_get_params(config, &caps, &size, &minimum, &maximum) || !caps) {
    GST_WARNING_OBJECT(pool, "configuration without caps");
    return FALSE;
  }
  GstVideoInfo info;
  NvBufSurfaceColorFormat format = NVBUF_COLOR_FORMAT_INVALID;
  if (!gst_video_info_from_caps(&info, caps) || !hm::dsbase::FormatOfCaps(info, &format)) {
    GST_WARNING_OBJECT(pool, "caps this pool does not allocate: %" GST_PTR_FORMAT, caps);
    return FALSE;
  }
  guint memory_type = NVBUF_MEM_DEFAULT, gpu = 0, batch = 1;
  gst_structure_get_uint(config, "memtype", &memory_type);
  gst_structure_get_uint(config, "gpu-id", &gpu);
  gst_structure_get_uint(config, "batch-size", &batch);
  if (batch == 0 || (memory_type != NVBUF_MEM_DEFAULT && memory_type != NVBUF_MEM_CUDA_DEVICE)) {
    GST_WARNING_OBJECT(pool, "memtype %u or batch-size %u is not available", memory_type, batch);
    return FALSE;
  }
  hm::dsbase::SurfaceLayout layout{};
  if (!hm::dsbase::LayoutOf(format, GST_VIDEO_INFO_WIDTH(&info), GST_VIDEO_INFO_HEIGHT(&info), &layout))
    return FALSE;
  priv->create = {};
  priv->create.gpuId = gpu;
  priv->create.width = GST_VIDEO_INFO_WIDTH(&info);
  priv->create.height = GST_VIDEO_INFO_HEIGHT(&info);
  priv->create.colorFormat = format;
  priv->create.layout = NVBUF_LAYOUT_PITCH;
  priv->create.memType = static_cast<NvBufSurfaceMemType>(memory_type);
  priv->batch_size = batch;
  // A buffer's size is its descriptor's, whatever the caller asked for.
  gst_buffer_pool_config_set_params(config, caps, sizeof(NvBufSurface), minimum, maximum);
  return GST_BUFFER_POOL_CLASS(gst_nvds_buffer_pool_parent_class)->set_config(pool, config);
}

static GstFlowReturn pool_alloc_buffer(GstBufferPool* pool, GstBuffer** buffer, GstBufferPoolAcquireParams*) {
  GstNvDsBufferPoolPrivate* priv = GST_NVDS_BUFFER_POOL_CAST(pool)->priv;
  NvBufSurface* surface = nullptr;
  if (NvBufSurfaceCreate(&surface, priv->batch_size, &priv->create) != 0) {
    GST_ERROR_OBJECT(pool, "could not allocate %u surfaces of %ux%u", priv->batch_size, priv->create.width,
        priv->create.height);
    return GST_FLOW_ERROR;
  }
  auto* memory = g_new0(SurfaceMemory, 1);
  gst_memory_init(GST_MEMORY_CAST(memory), static_cast<GstMemoryFlags>(0), priv->allocator, nullptr,
      sizeof(NvBufSurface), 0, 0, sizeof(NvBufSurface));
  memory->surface = surface;
  *buffer = gst_buffer_new();
  gst_buffer_append_memory(*buffer, GST_MEMORY_CAST(memory));
  return GST_FLOW_OK;
}

// GstBufferPool frees a buffer in two places: when the pool stops, and when a
// buffer comes back that it will not keep. The second is counted.
static void pool_free_buffer(GstBufferPool* pool, GstBuffer* buffer) {
  if (!g_atomic_int_get(&GST_NVDS_BUFFER_POOL_CAST(pool)->priv->stopping))
    ++pool_discards;
  GST_BUFFER_POOL_CLASS(gst_nvds_buffer_pool_parent_class)->free_buffer(pool, buffer);
}

static gboolean pool_stop(GstBufferPool* pool) {
  GstNvDsBufferPoolPrivate* priv = GST_NVDS_BUFFER_POOL_CAST(pool)->priv;
  g_atomic_int_set(&priv->stopping, 1);
  const gboolean stopped = GST_BUFFER_POOL_CLASS(gst_nvds_buffer_pool_parent_class)->stop(pool);
  g_atomic_int_set(&priv->stopping, 0);
  return stopped;
}

// GstBufferPool's start allocates the minimum number of buffers. When one of
// those allocations fails it returns with the earlier ones still queued, and
// nothing frees them afterwards: stop only runs for a pool that started.
// Drain them here, or a failed activation would keep its device memory.
static gboolean pool_start(GstBufferPool* pool) {
  if (GST_BUFFER_POOL_CLASS(gst_nvds_buffer_pool_parent_class)->start(pool))
    return TRUE;
  (void)pool_stop(pool);
  return FALSE;
}

static void pool_finalize(GObject* object) {
  GstNvDsBufferPoolPrivate* priv = GST_NVDS_BUFFER_POOL_CAST(object)->priv;
  gst_clear_object(&priv->allocator);
  G_OBJECT_CLASS(gst_nvds_buffer_pool_parent_class)->finalize(object);
}

static void gst_nvds_buffer_pool_class_init(GstNvDsBufferPoolClass* klass) {
  G_OBJECT_CLASS(klass)->finalize = pool_finalize;
  GstBufferPoolClass* pool_class = GST_BUFFER_POOL_CLASS(klass);
  pool_class->get_options = pool_get_options;
  pool_class->set_config = pool_set_config;
  pool_class->alloc_buffer = pool_alloc_buffer;
  pool_class->free_buffer = pool_free_buffer;
  pool_class->start = pool_start;
  pool_class->stop = pool_stop;
}

static void gst_nvds_buffer_pool_init(GstNvDsBufferPool* pool) {
  pool->priv = static_cast<GstNvDsBufferPoolPrivate*>(gst_nvds_buffer_pool_get_instance_private(pool));
  pool->priv->allocator = GST_ALLOCATOR_CAST(g_object_new(HM_TYPE_NVDS_ALLOCATOR, nullptr));
  gst_object_ref_sink(pool->priv->allocator);
  pool->priv->batch_size = 1;
}

extern "C" GstBufferPool* gst_nvds_buffer_pool_new(void) {
  GstBufferPool* pool = GST_BUFFER_POOL_CAST(g_object_new(GST_TYPE_NVDS_BUFFER_POOL, nullptr));
  gst_object_ref_sink(pool);
  return pool;
}
