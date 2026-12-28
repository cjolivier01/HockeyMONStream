// The run's record of the AMD sides (RunRecord.h).
// docs/gpu-backend-one-application-plan.md, unit 24.
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

#include <atomic>
#include <mutex>
#include <utility>

namespace hm::application::amd::run {
namespace {
// The function and the time it answered, which the sink's thread and the thread that begins a run share.
std::mutex mutex;
std::function<std::optional<GstClockTime>()> first_time;
std::optional<GstClockTime> origin;
std::atomic<uint64_t> pictures{0};
std::atomic<uint64_t> observations{0};
std::atomic<bool> ended{false};
} // namespace

void Begin(std::function<std::optional<GstClockTime>()> first_pair_time) {
  std::lock_guard lock(mutex);
  first_time = std::move(first_pair_time);
  origin.reset();
  pictures.store(0);
  observations.store(0);
  ended.store(false);
}

void PictureOut(GstClockTime timestamp) {
  GstClockTime from;
  {
    std::lock_guard lock(mutex);
    if (!origin)
      origin = first_time ? first_time().value_or(0) : 0;
    from = *origin;
  }
  // The record first: a source that waits for this picture ends the stream once it is counted.
  const uint64_t sequence = pictures.load();
  g_print(
      "HSTREAM_AMD_FRAME sequence=%" G_GUINT64_FORMAT " time-ns=%" G_GUINT64_FORMAT "\n", sequence, from + timestamp);
  pictures.store(sequence + 1);
}

uint64_t PicturesOut() {
  return pictures.load();
}

void TrackObservations(uint64_t more) {
  observations.fetch_add(more);
}

void EndOut() {
  ended.store(true);
}

void SayComplete() {
  if (ended.exchange(false))
    g_print(
        "HSTREAM_AMD_COMPLETE frames=%" G_GUINT64_FORMAT " track-observations=%" G_GUINT64_FORMAT "\n",
        pictures.load(),
        observations.load());
  std::lock_guard lock(mutex);
  first_time = nullptr;
}

} // namespace hm::application::amd::run
