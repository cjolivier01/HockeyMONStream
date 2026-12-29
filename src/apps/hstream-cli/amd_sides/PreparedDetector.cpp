#include "src/apps/hstream-cli/amd_sides/PreparedDetector.h"

#include <cstdio>
#include <mutex>
#include <string>
#include <utility>

#include "hstream/src/gst-plugins/gst-hminfer/PanoramaInfer.h"

namespace hm::application::amd {
namespace {
// The one kept detector and what it was made from.
struct Slot {
  std::mutex mutex;
  DetectorRequest request;
  GstElement* detector = nullptr;
};

Slot& Kept() {
  static Slot slot;
  return slot;
}
} // namespace

void KeepDetector(const DetectorRequest& request, GstElement* detector) {
  Slot& slot = Kept();
  GstElement* before = nullptr;
  {
    const std::lock_guard<std::mutex> lock(slot.mutex);
    before = std::exchange(slot.detector, GST_ELEMENT(gst_object_ref_sink(detector)));
    slot.request = request;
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

void ReleaseDetector() {
  Slot& slot = Kept();
  GstElement* kept = nullptr;
  {
    const std::lock_guard<std::mutex> lock(slot.mutex);
    kept = std::exchange(slot.detector, nullptr);
  }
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
  if (GstElement* kept = TakeDetector(request))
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

DetectorMaker PanoramaDetectorMaker(
    size_t maximum_io_bytes,
    std::optional<hm::gpu::MigraphxCacheConfig> cache,
    std::function<bool()> cancelled) {
  return [maximum_io_bytes, cache = std::move(cache), cancelled = std::move(cancelled)](
             const DetectorRequest& request) -> absl::StatusOr<GstElement*> {
    const auto inference = ReadDetectorInference(request);
    if (!inference.ok())
      return inference.status();
    return hm::program::CreatePanoramaInfer(
        request.inference_file, *inference, request.device, maximum_io_bytes, cache, request.tiling, cancelled);
  };
}

} // namespace hm::application::amd
