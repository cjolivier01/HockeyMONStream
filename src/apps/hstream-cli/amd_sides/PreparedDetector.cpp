#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"

#include <cstdio>
#include <ios>
#include <iostream>
#include <mutex>
#include <string>
#include <utility>

#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"

namespace hm::application::amd {
namespace {
// The one kept detector and what it was made from. The slot lives as long as the process; what it holds
// when the process ends is left: no destructor here lets go of an element.
struct Slot {
  std::mutex mutex;
  DetectorRequest request;
  GstElement* detector = nullptr;
  // A builder was handed the detector and has not said that it housed it.
  bool housing = false;
};

Slot& Kept() {
  static Slot slot;
  return slot;
}

// A text stream's format state, its flags and its precision, put back where this goes.
class KeptFormat {
 public:
  explicit KeptFormat(std::ostream& stream)
      : stream_(stream), flags_(stream.flags()), precision_(stream.precision()) {}
  ~KeptFormat() {
    stream_.flags(flags_);
    stream_.precision(precision_);
  }
  KeptFormat(const KeptFormat&) = delete;
  KeptFormat& operator=(const KeptFormat&) = delete;

 private:
  std::ostream& stream_;
  const std::ios_base::fmtflags flags_;
  const std::streamsize precision_;
};

// Whether no bin has `detector`: it has no parent, is in NULL and is on its way to no other state.
bool Free(GstElement* detector) {
  GST_OBJECT_LOCK(detector);
  const bool free = GST_OBJECT_PARENT(detector) == nullptr && GST_STATE(detector) == GST_STATE_NULL &&
      GST_STATE_PENDING(detector) == GST_STATE_VOID_PENDING;
  GST_OBJECT_UNLOCK(detector);
  return free;
}
} // namespace

void KeepDetector(const DetectorRequest& request, GstElement* detector) {
  Slot& slot = Kept();
  GstElement* before = nullptr;
  {
    const std::lock_guard<std::mutex> lock(slot.mutex);
    before = std::exchange(slot.detector, GST_ELEMENT(gst_object_ref_sink(detector)));
    slot.request = request;
    slot.housing = false;
  }
  // Outside the lock: the last reference frees a model.
  if (before)
    gst_object_unref(before);
}

GstElement* TakeDetector(const DetectorRequest& request) {
  Slot& slot = Kept();
  const std::lock_guard<std::mutex> lock(slot.mutex);
  // An empty slot hands out nothing either way.
  if (slot.request != request)
    return nullptr;
  return std::exchange(slot.detector, nullptr);
}

GstElement* ShareDetector(const DetectorRequest& request) {
  Slot& slot = Kept();
  const std::lock_guard<std::mutex> lock(slot.mutex);
  if (!slot.detector || slot.request != request || slot.housing || !Free(slot.detector))
    return nullptr;
  slot.housing = true;
  return GST_ELEMENT(gst_object_ref(slot.detector));
}

void DetectorHoused(GstElement* detector) {
  Slot& slot = Kept();
  const std::lock_guard<std::mutex> lock(slot.mutex);
  // The pointer is compared and not looked through: a builder that gave up may have let its element go.
  if (slot.detector == detector)
    slot.housing = false;
}

void ReleaseDetector() {
  Slot& slot = Kept();
  GstElement* kept = nullptr;
  {
    const std::lock_guard<std::mutex> lock(slot.mutex);
    if (slot.detector && !slot.housing && Free(slot.detector))
      kept = std::exchange(slot.detector, nullptr);
  }
  // Outside the lock: the last reference frees a model.
  if (kept)
    gst_object_unref(kept);
}

absl::StatusOr<std::filesystem::path> KeptDetectorModel(const DetectorRequest& request) {
  Slot& slot = Kept();
  const std::lock_guard<std::mutex> lock(slot.mutex);
  if (!slot.detector || slot.request != request)
    return absl::FailedPreconditionError("no detector is kept for " + request.inference_file.string());
  const auto model = hm::program::DescribePanoramaInfer(slot.detector);
  if (!model.ok())
    return model.status();
  return model->onnx;
}

absl::StatusOr<GstElement*> DetectorFor(const DetectorRequest& request, const DetectorMaker& make) {
  if (GstElement* kept = ShareDetector(request))
    return kept;
  const std::string line = "The AMD application prepares the detector of " + request.inference_file.string() +
      " as its bin is built: none was kept for it\n";
  std::fputs(line.c_str(), stderr);
  auto made = make(request);
  if (!made.ok())
    return made.status();
  if (!*made)
    return absl::InternalError("The detector of " + request.inference_file.string() + " was made as no element");
  return GST_ELEMENT(gst_object_ref_sink(*made));
}

absl::StatusOr<GstElement*> MakeWithStreamFormatsKept(const DetectorMaker& make, const DetectorRequest& request) {
  const KeptFormat out(std::cout);
  const KeptFormat err(std::cerr);
  const KeptFormat log(std::clog);
  return make(request);
}

absl::Status RequireVaPlugin() {
  return hm::gpu::RequireAmdGstPlugin("va", StartUpKept().va_plugin);
}

DetectorMaker PanoramaDetectorMaker(
    size_t maximum_io_bytes,
    std::optional<hm::gpu::MigraphxCacheConfig> cache,
    std::function<bool()> cancelled) {
  DetectorMaker create = [maximum_io_bytes, cache = std::move(cache), cancelled = std::move(cancelled)](
                             const DetectorRequest& request) -> absl::StatusOr<GstElement*> {
    const auto inference = ReadDetectorInference(request);
    if (!inference.ok())
      return inference.status();
    // The cache is asked with what the AMD launcher has loaded when it asks: the launch's VA plugin.
    if (cache) {
      if (const absl::Status va = RequireVaPlugin(); !va.ok())
        return va;
    }
    return hm::program::CreatePanoramaInfer(
        request.inference_file, *inference, request.device, maximum_io_bytes, cache, request.tiling, cancelled);
  };
  // The SDK's compile leaves std::cout in fixed notation, and a load from the cache does not: the streams'
  // format state is kept over the detector's making, so that a launch prints the same either way.
  return [create = std::move(create)](const DetectorRequest& request) {
    return MakeWithStreamFormatsKept(create, request);
  };
}

} // namespace hm::application::amd
