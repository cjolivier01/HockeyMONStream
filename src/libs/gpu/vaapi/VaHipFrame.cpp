#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"

#include <gst/va/gstva.h>
#include <gst/video/video.h>
#include <va/va_drmcommon.h>

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>

namespace hm::gpu {
namespace {
absl::Status HipStatus(hipError_t error, const char* operation) {
  return error == hipSuccess ? absl::OkStatus()
                             : absl::InternalError(std::string(operation) + ": " + hipGetErrorString(error));
}
absl::Status Invalid(const char* message) {
  return absl::InvalidArgumentError(message);
}

// HIP's device selection is thread-local; cleanup may run on another thread.
class DeviceScope {
 public:
  explicit DeviceScope(int device) {
    error_ = hipGetDevice(&previous_);
    if (error_ == hipSuccess && previous_ != device)
      error_ = hipSetDevice(device);
  }
  ~DeviceScope() {
    if (previous_ >= 0)
      (void)hipSetDevice(previous_);
  }
  hipError_t error() const {
    return error_;
  }

 private:
  int previous_{-1};
  hipError_t error_;
};

// The mode, and the uses that were admitted under it. A use takes this lock to
// be admitted and to leave, and for nothing in between.
std::mutex g_admission;
int g_mode = -1;
uint64_t g_uses = 0;
std::atomic<uint64_t> g_made{0}, g_freed{0}, g_checked{0}, g_kept{0};
std::atomic<void (*)(VaExportedLayout*)> g_export_hook{nullptr};
std::atomic<void (*)()> g_first_use_hook{nullptr};
// One surface has several users, possibly on different threads. Only one of
// them imports it.
std::mutex g_creation;
} // namespace

namespace va_import_internal {
// One export of a surface and HIP's side of it: the descriptors, HIP's handles
// for them and where it mapped them.
struct Storage {
  int device{-1};
  bool made{false};
  VaExportedLayout layout{};
  struct Object {
    int fd{-1};
    hipExternalMemory_t memory{nullptr};
    void* data{nullptr};
  };
  std::array<Object, 4> objects{};

  ~Storage() {
    bool imported = false;
    for (const auto& object : objects)
      imported = imported || object.data || object.memory;
    if (imported) {
      DeviceScope scope(device);
      for (auto& object : objects) {
        // hipExternalMemoryGetMappedBuffer requires hipFree to unmap this
        // imported VA allocation; it is not memory from a device allocator.
        if (object.data)
          (void)hipFree(object.data);
        if (object.memory)
          (void)hipDestroyExternalMemory(object.memory);
      }
    }
    // ROCm's external-memory import borrows the fd (unlike CUDA's opaque-fd import).
    for (auto& object : objects) {
      if (object.fd >= 0)
        close(object.fd);
    }
    if (made)
      g_freed.fetch_add(1);
  }
};
} // namespace va_import_internal

namespace {
using va_import_internal::Storage;

// A kept import serves the readers and the writers of its surface.
constexpr uint32_t kKeptFlags = VA_EXPORT_SURFACE_READ_WRITE | VA_EXPORT_SURFACE_COMPOSED_LAYERS;

// Exports the surface into `storage`, which owns the descriptors from here on,
// and records what the driver says of them. It judges nothing.
absl::Status Export(VADisplay display, VASurfaceID surface, uint32_t flags, Storage* storage) {
  VADRMPRIMESurfaceDescriptor descriptor{};
  const auto status =
      vaExportSurfaceHandle(display, surface, VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2, flags, &descriptor);
  if (status != VA_STATUS_SUCCESS) {
    return absl::InternalError(std::string("vaExportSurfaceHandle: ") + vaErrorStr(status));
  }
  // Adopt every returned descriptor before validation so all failure paths close them.
  for (unsigned i = 0; i < descriptor.num_objects && i < storage->objects.size(); ++i) {
    storage->objects[i].fd = descriptor.objects[i].fd;
  }
  auto& layout = storage->layout;
  layout.fourcc = descriptor.fourcc;
  layout.width = descriptor.width;
  layout.height = descriptor.height;
  layout.object_count = descriptor.num_objects;
  layout.layer_count = descriptor.num_layers;
  layout.layer_format = descriptor.num_layers ? descriptor.layers[0].drm_format : 0;
  for (unsigned i = 0; i < descriptor.num_objects && i < layout.objects.size(); ++i) {
    const auto& object = descriptor.objects[i];
    struct stat identity{};
    if (object.fd < 0 || fstat(object.fd, &identity) != 0)
      return absl::InternalError("Cannot identify a VA DMA-BUF descriptor");
    layout.objects[i] = {identity.st_dev, identity.st_ino, object.drm_format_modifier, object.size};
  }
  if (descriptor.num_layers == 1) {
    const auto& layer = descriptor.layers[0];
    layout.plane_count = layer.num_planes;
    for (unsigned i = 0; i < layer.num_planes && i < layout.planes.size(); ++i)
      layout.planes[i] = {layer.object_index[i], layer.offset[i], layer.pitch[i]};
  }
  if (const auto alter = g_export_hook.load())
    alter(&layout);
  return absl::OkStatus();
}

// What does not depend on which part of the surface a buffer shows.
absl::Status ValidateStorage(const VaExportedLayout& layout) {
  if (!layout.object_count || layout.object_count > layout.objects.size() || layout.layer_count != 1 ||
      layout.plane_count > layout.planes.size()) {
    return Invalid("Unsupported VA DMA-BUF object/layer layout");
  }
  for (unsigned i = 0; i < layout.object_count; ++i) {
    if (layout.objects[i].modifier != 0 || !layout.objects[i].size) {
      return Invalid("HIP requires linear DMA-BUF storage; insert a linear VA postprocessing output");
    }
  }
  for (unsigned i = 0; i < layout.plane_count; ++i) {
    if (layout.planes[i].object >= layout.object_count)
      return Invalid("Invalid VA plane object index");
  }
  return absl::OkStatus();
}

struct Use {
  VaHipFrame::Format format{};
  unsigned plane_count{0};
  std::array<VaHipFrame::Plane, 4> planes{};
};
// What one buffer's metadata asks of validated storage. Plane pointers are left
// for the caller: nothing is mapped yet when an import is being made.
absl::Status DescribeUse(const VaExportedLayout& layout, const GstVideoMeta& meta, Use* use) {
  if (layout.width < meta.width || layout.height < meta.height) {
    return Invalid("Unsupported VA DMA-BUF object/layer layout");
  }
  unsigned bytes_per_pixel = 0;
  switch (layout.fourcc) {
    case VA_FOURCC_RGBA:
      use->format = VaHipFrame::Format::kRgba8;
      bytes_per_pixel = 4;
      use->plane_count = 1;
      break;
    case VA_FOURCC_BGRA:
      use->format = VaHipFrame::Format::kBgra8;
      bytes_per_pixel = 4;
      use->plane_count = 1;
      break;
    case VA_FOURCC_NV12:
      use->format = VaHipFrame::Format::kNv12;
      bytes_per_pixel = 1;
      use->plane_count = 2;
      break;
    case VA_FOURCC_P010:
      use->format = VaHipFrame::Format::kP010;
      bytes_per_pixel = 2;
      use->plane_count = 2;
      break;
    default:
      return Invalid("Unsupported VA pixel format for HIP import");
  }
  if (layout.plane_count != use->plane_count)
    return Invalid("Unexpected VA plane count");
  if (use->plane_count == 2 && ((meta.width | meta.height) & 1)) {
    return Invalid("Subsampled VA images require even dimensions");
  }
  // Check extents before importing any object or exposing pointers.
  for (unsigned i = 0; i < use->plane_count; ++i) {
    auto& plane = use->planes[i];
    plane.row_bytes = static_cast<size_t>(meta.width) * bytes_per_pixel;
    plane.height = i ? meta.height / 2 : meta.height;
    plane.pitch = layout.planes[i].pitch;
    const size_t object_size = layout.objects[layout.planes[i].object].size;
    const size_t offset = layout.planes[i].offset;
    if (plane.pitch < plane.row_bytes || offset > object_size || plane.row_bytes > object_size - offset ||
        plane.height - 1 > (object_size - offset - plane.row_bytes) / plane.pitch) {
      return Invalid("VA plane extent exceeds its DMA-BUF object");
    }
  }
  return absl::OkStatus();
}

// Exports the surface, checks that this buffer can use what was exported, and
// only then imports it into HIP on `device`.
absl::StatusOr<std::unique_ptr<Storage>> MakeStorage(
    VADisplay display,
    VASurfaceID surface,
    uint32_t flags,
    const GstVideoMeta& meta,
    int device) {
  auto storage = std::make_unique<Storage>();
  storage->device = device;
  auto status = Export(display, surface, flags, storage.get());
  if (status.ok())
    status = ValidateStorage(storage->layout);
  Use use;
  if (status.ok())
    status = DescribeUse(storage->layout, meta, &use);
  if (!status.ok())
    return status;
  for (unsigned i = 0; i < storage->layout.object_count; ++i) {
    auto& object = storage->objects[i];
    hipExternalMemoryHandleDesc handle{};
    handle.type = hipExternalMemoryHandleTypeOpaqueFd;
    handle.handle.fd = object.fd;
    handle.size = storage->layout.objects[i].size;
    status = HipStatus(hipImportExternalMemory(&object.memory, &handle), "hipImportExternalMemory");
    if (!status.ok())
      return status;
    hipExternalMemoryBufferDesc mapping{};
    mapping.size = handle.size;
    status = HipStatus(
        hipExternalMemoryGetMappedBuffer(&object.data, object.memory, &mapping), "hipExternalMemoryGetMappedBuffer");
    if (!status.ok())
      return status;
  }
  storage->made = true;
  g_made.fetch_add(1);
  return storage;
}

GQuark KeptQuark() {
  static const GQuark quark = g_quark_from_static_string("hstream-va-hip-import");
  return quark;
}
Storage* KeptOn(GstMemory* memory) {
  return static_cast<Storage*>(gst_mini_object_get_qdata(GST_MINI_OBJECT_CAST(memory), KeptQuark()));
}
// Runs when the surface's memory is freed: when its pool stops, or when a frame
// held past the stop is released. That is any thread, and the element and the
// stream that first used the surface may be gone.
void DestroyKept(gpointer data) {
  delete static_cast<Storage*>(data);
  g_kept.fetch_sub(1);
}
// The import of this memory's surface, made here if this is its first use.
// gst-va exports a surface once at allocation and recycles its memory until the
// pool stops, so the memory is the surface's identity and its lifetime.
absl::StatusOr<Storage*> KeptFor(
    GstMemory* memory,
    VADisplay display,
    VASurfaceID surface,
    const GstVideoMeta& meta,
    int device,
    bool* made) {
  auto* kept = KeptOn(memory);
  if (kept)
    return kept;
  if (const auto arrived = g_first_use_hook.load())
    arrived();
  std::lock_guard<std::mutex> lock(g_creation);
  kept = KeptOn(memory);
  if (kept)
    return kept;
  auto storage = MakeStorage(display, surface, kKeptFlags, meta, device);
  if (!storage.ok())
    return storage.status();
  kept = storage->release();
  g_kept.fetch_add(1);
  gst_mini_object_set_qdata(GST_MINI_OBJECT_CAST(memory), KeptQuark(), kept, DestroyKept);
  *made = true;
  return kept;
}

const char* Difference(const VaExportedLayout& kept, const VaExportedLayout& now) {
  if (kept.fourcc != now.fourcc)
    return "the format";
  if (kept.width != now.width || kept.height != now.height)
    return "the size";
  if (kept.object_count != now.object_count)
    return "the number of objects";
  if (kept.layer_count != now.layer_count)
    return "the number of layers";
  if (kept.layer_format != now.layer_format)
    return "the layer's format";
  if (kept.plane_count != now.plane_count)
    return "the number of planes";
  for (unsigned i = 0; i < kept.object_count && i < kept.objects.size(); ++i) {
    if (kept.objects[i].device != now.objects[i].device || kept.objects[i].inode != now.objects[i].inode)
      return "an object";
    if (kept.objects[i].size != now.objects[i].size)
      return "an object's size";
    if (kept.objects[i].modifier != now.objects[i].modifier)
      return "an object's modifier";
  }
  for (unsigned i = 0; i < kept.plane_count && i < kept.planes.size(); ++i) {
    if (kept.planes[i].object != now.planes[i].object)
      return "a plane's object";
    if (kept.planes[i].offset != now.planes[i].offset)
      return "a plane's offset";
    if (kept.planes[i].pitch != now.planes[i].pitch)
      return "a plane's pitch";
  }
  return nullptr;
}
// A stale mapping raises no error. Ask the driver again what the surface is.
absl::Status CheckKept(const Storage& kept, VADisplay display, VASurfaceID surface) {
  Storage now; // Descriptors alone, closed as it goes.
  const auto status = Export(display, surface, kKeptFlags, &now);
  if (!status.ok())
    return status;
  g_checked.fetch_add(1);
  if (const char* field = Difference(kept.layout, now.layout)) {
    return absl::DataLossError(
        std::string("A VA surface is no longer the storage that was imported for it: ") + field + " differs");
  }
  return absl::OkStatus();
}
} // namespace

absl::Status SetVaImportMode(VaImportMode mode) {
  std::lock_guard<std::mutex> lock(g_admission);
  const int wanted = static_cast<int>(mode);
  // A use is admitted under this lock and makes any kept import while it is
  // counted here, so neither can appear between this test and the change.
  if (g_mode != wanted && (g_uses != 0 || g_kept.load() != 0)) {
    return absl::FailedPreconditionError(
        "The VA import mode cannot change while VA surfaces are in use or kept imports are alive");
  }
  g_mode = wanted;
  return absl::OkStatus();
}

VaImportCounts VaImportCountsNow() {
  std::lock_guard<std::mutex> lock(g_admission);
  return {g_made.load(), g_freed.load(), g_checked.load(), g_kept.load(), g_uses};
}

namespace va_import_testing {
void SetExportHook(void (*alter)(VaExportedLayout*)) {
  g_export_hook.store(alter);
}
void SetFirstUseHook(void (*arrived)()) {
  g_first_use_hook.store(arrived);
}
} // namespace va_import_testing

VaHipFrame::VaHipFrame() = default;

absl::StatusOr<std::unique_ptr<VaHipFrame>> VaHipFrame::Import(GstBuffer* buffer, hipStream_t stream, Access access) {
  if (!buffer || !stream)
    return Invalid("A VA buffer and an explicit HIP stream are required");
  if (access == Access::kWrite && (!gst_buffer_is_writable(buffer) || !gst_buffer_is_all_memory_writable(buffer))) {
    return Invalid("HIP writes require an exclusively owned VA buffer");
  }
  auto* display = gst_va_buffer_peek_display(buffer);
  const auto surface = gst_va_buffer_get_surface(buffer);
  const auto* meta = gst_buffer_get_video_meta(buffer);
  if (!display || surface == VA_INVALID_SURFACE || !meta || !meta->width || !meta->height) {
    return Invalid("Expected a VA surface with video layout metadata");
  }
  auto frame = std::unique_ptr<VaHipFrame>(new VaHipFrame());
  int mode;
  {
    std::lock_guard<std::mutex> lock(g_admission);
    mode = g_mode;
    if (mode < 0) {
      return absl::FailedPreconditionError("No VA import mode was set: an application sets runtime.amd.va_import");
    }
    ++g_uses;
    frame->admitted_ = true;
  }
  auto status = HipStatus(hipGetDevice(&frame->device_), "hipGetDevice");
  if (!status.ok())
    return status;
  frame->stream_ = stream;
  frame->buffer_ = gst_buffer_ref(buffer);
  auto va_display = gst_va_display_get_va_dpy(display);
  // The producer wait of every use, kept import or not.
  auto va_status = vaSyncSurface(va_display, surface);
  if (va_status != VA_STATUS_SUCCESS) {
    return absl::InternalError(std::string("vaSyncSurface: ") + vaErrorStr(va_status));
  }

  const Storage* storage = nullptr;
  if (mode == static_cast<int>(VaImportMode::kPerUse)) {
    auto made = MakeStorage(
        va_display,
        surface,
        (access == Access::kRead ? VA_EXPORT_SURFACE_READ_ONLY : VA_EXPORT_SURFACE_READ_WRITE) |
            VA_EXPORT_SURFACE_COMPOSED_LAYERS,
        *meta,
        frame->device_);
    if (!made.ok())
      return made.status();
    frame->owned_ = std::move(made).value();
    storage = frame->owned_.get();
  } else {
    bool made = false;
    auto kept = KeptFor(gst_buffer_peek_memory(buffer, 0), va_display, surface, *meta, frame->device_, &made);
    if (!kept.ok())
      return kept.status();
    storage = *kept;
    if (storage->device != frame->device_)
      return Invalid("The VA surface was imported on another HIP device");
    if (!made && mode == static_cast<int>(VaImportMode::kKeptChecked)) {
      status = CheckKept(*storage, va_display, surface);
      if (!status.ok())
        return status;
    }
  }

  Use use;
  status = DescribeUse(storage->layout, *meta, &use);
  if (!status.ok())
    return status;
  frame->width_ = meta->width;
  frame->height_ = meta->height;
  frame->format_ = use.format;
  frame->plane_count_ = use.plane_count;
  for (unsigned i = 0; i < use.plane_count; ++i) {
    frame->planes_[i] = use.planes[i];
    frame->planes_[i].data = static_cast<uint8_t*>(storage->objects[storage->layout.planes[i].object].data) +
        storage->layout.planes[i].offset;
  }
  return frame;
}

absl::Status VaHipFrame::Complete() {
  if (complete_)
    return absl::OkStatus();
  DeviceScope device(device_);
  auto status = HipStatus(device.error(), "hipSetDevice");
  if (status.ok())
    status = HipStatus(hipStreamSynchronize(stream_), "hipStreamSynchronize");
  if (status.ok())
    complete_ = true;
  return status;
}

VaHipFrame::~VaHipFrame() {
  if (device_ >= 0) {
    DeviceScope device(device_);
    if (!complete_ && stream_)
      (void)hipStreamSynchronize(stream_);
    owned_.reset();
    // A kept import goes with its memory, which this may be the last reference to.
    if (buffer_)
      gst_buffer_unref(buffer_);
  }
  if (admitted_) {
    std::lock_guard<std::mutex> lock(g_admission);
    --g_uses;
  }
}

} // namespace hm::gpu
