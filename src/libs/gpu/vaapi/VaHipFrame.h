#pragma once

#include <gst/gst.h>
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportMode.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace hm::gpu {

// The process imports VA surfaces one way, so that no surface has imports of
// two kinds. An application sets the mode it resolved from
// `runtime.amd.va_import` before its first import: there is no mode until
// then, and VaHipFrame::Import fails without one. Another mode is refused
// while any use or any kept import is alive; the same mode is always accepted.
absl::Status SetVaImportMode(VaImportMode mode);

// What this process's imports have cost. Playback through kept imports makes
// one for each surface of a pool and frees none until the pool stops.
struct VaImportCounts {
  uint64_t made;    // Imports made: an export, HIP's import and its mapping.
  uint64_t freed;   // Imports freed. Each waits for the whole device.
  uint64_t checked; // Uses that exported their surface again and compared it.
  uint64_t kept;    // Kept imports alive now.
  uint64_t uses;    // Uses alive now.
};
VaImportCounts VaImportCountsNow();

// What a surface's export says of its storage: what a kept import records, and
// what kKeptChecked compares at every later use. An object's device and inode
// are those of its DMA-BUF descriptor, and one DMA-BUF has one inode.
struct VaExportedLayout {
  struct Object {
    uint64_t device, inode, modifier;
    uint32_t size;
  };
  struct Plane {
    uint32_t object, offset, pitch;
  };
  uint32_t fourcc, width, height, object_count, layer_count, layer_format, plane_count;
  std::array<Object, 4> objects;
  std::array<Plane, 4> planes;
};

namespace va_import_testing {
// For the import suite alone. Every export is passed to this before any of it
// is judged or compared, so a test can stand for a driver that exports
// something the facility must refuse, or that moved a surface.
void SetExportHook(void (*alter)(VaExportedLayout*));
// A use that finds no import on its surface calls this before it takes the
// lock to make one, so a test can hold two such uses there together.
void SetFirstUseHook(void (*arrived)());
} // namespace va_import_testing

namespace va_import_internal {
struct Storage;
}

// One use of a VA-API frame from HIP. No pixel mapping or host copy.
// Import waits for VA's producer; Complete waits for the caller's HIP stream
// before a VA consumer may use the frame. The buffer is retained until destruction.
// The stream must belong to the current HIP device and outlive this object.
// All work using the pointers must use this stream and precede Complete().
// Destruction also drains the stream on error/early-return paths.
//
// The HIP import behind a use belongs to the surface unless the mode is
// kPerUse. It is made at the surface's first use, kept on the surface's
// GstMemory and freed with that memory, on whichever thread frees it and
// however long after its first user is gone. It holds no buffer and no stream.
// Every use of the surface, on any thread, reads and writes through it.
class VaHipFrame {
 public:
  enum class Access { kRead, kWrite };
  enum class Format { kRgba8, kBgra8, kNv12, kP010 };
  struct Plane {
    void* data;
    size_t pitch;
    size_t row_bytes;
    uint32_t height;
  };

  // Only linear VA surfaces are accepted. Negotiate memory:DMABuf and a linear
  // DRM format through vapostproc for decoder surfaces with a tiled layout.
  // kWrite requires exclusive buffer/memory ownership before taking our ref.
  static absl::StatusOr<std::unique_ptr<VaHipFrame>> Import(GstBuffer* buffer, hipStream_t stream, Access access);
  ~VaHipFrame();
  VaHipFrame(const VaHipFrame&) = delete;
  VaHipFrame& operator=(const VaHipFrame&) = delete;

  int device() const { return device_; }
  Format format() const {
    return format_;
  }
  uint32_t width() const {
    return width_;
  }
  uint32_t height() const {
    return height_;
  }
  unsigned plane_count() const {
    return plane_count_;
  }
  const Plane& plane(unsigned index) const {
    return planes_.at(index);
  }
  absl::Status Complete();

 private:
  VaHipFrame();
  // Whether this use counts among those that hold the process's mode.
  bool admitted_{false};
  GstBuffer* buffer_{nullptr};
  hipStream_t stream_{nullptr};
  int device_{-1};
  bool complete_{false};
  Format format_{};
  uint32_t width_{0}, height_{0};
  unsigned plane_count_{0};
  std::array<Plane, 4> planes_{};
  // kPerUse: the import made for this use alone.
  std::unique_ptr<va_import_internal::Storage> owned_;
};

} // namespace hm::gpu
