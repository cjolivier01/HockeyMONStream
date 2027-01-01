// The run's record of the AMD sides (RunRecord.h).
// docs/gpu-backend-one-application-plan.md, units 24, 29 and 30a.
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

#include <atomic>
#include <mutex>
#include <string>
#include <utility>

namespace hm::application::amd::run {
namespace {
// The function and what it answered, and the cameras' positions, which the sinks' threads and the thread
// that begins a run share.
std::mutex mutex;
std::function<std::optional<FirstPair>()> first_pair;
std::optional<FirstPair> first;
std::optional<Positions> positions;
std::optional<Recordings> recordings;
std::atomic<uint64_t> pictures{0};
// The pictures of the runs of pairs before the last seek.
std::atomic<uint64_t> earlier{0};
std::atomic<uint64_t> observations{0};
std::atomic<uint64_t> detections{0};
std::atomic<bool> ended{false};
// Whether the run's records are said: not for a graph that prepares a calibration and is retired for it.
std::atomic<bool> said{true};
// The launch's, not a run's: no run's beginning takes it back.
std::atomic<bool> detections_reported{false};
} // namespace

void Begin(std::function<std::optional<FirstPair>()> asked, bool says) {
  std::lock_guard lock(mutex);
  said.store(says);
  first_pair = std::move(asked);
  first.reset();
  positions.reset();
  recordings.reset();
  pictures.store(0);
  earlier.store(0);
  observations.store(0);
  detections.store(0);
  ended.store(false);
}

void Sought(std::function<std::optional<FirstPair>()> asked) {
  std::lock_guard lock(mutex);
  first_pair = std::move(asked);
  first.reset();
  positions.reset();
  earlier.fetch_add(pictures.exchange(0));
  // An end that reached the sinks was the end of the run of pairs this seek leaves: the application takes a
  // seek for as long as its pipeline plays. The new run of pairs has its own end to come.
  ended.store(false);
}

void ForgetSource() {
  std::lock_guard lock(mutex);
  first_pair = nullptr;
}

bool NamesASource() {
  std::lock_guard lock(mutex);
  return static_cast<bool>(first_pair);
}

std::optional<FirstPair> First() {
  std::lock_guard lock(mutex);
  if (!first && first_pair)
    first = first_pair();
  return first;
}

void Position(const Positions& given) {
  std::lock_guard lock(mutex);
  positions = given;
}

std::optional<Positions> Positioned() {
  std::lock_guard lock(mutex);
  return positions;
}

void Recorded(Recordings given) {
  std::lock_guard lock(mutex);
  recordings = std::move(given);
}

std::optional<Recordings> Recording() {
  std::lock_guard lock(mutex);
  return recordings;
}

void PictureOut(GstClockTime timestamp) {
  // The record first: a source that waits for this picture ends the stream once it is counted.
  const uint64_t sequence = pictures.load();
  if (said.load()) {
    // A picture's time is the first pair's and its buffer's timestamp; a source that names no first pair
    // leaves the timestamp alone.
    const auto pair = First();
    const GstClockTime from = pair ? pair->time : 0;
    g_print(
        "HSTREAM_AMD_FRAME sequence=%" G_GUINT64_FORMAT " time-ns=%" G_GUINT64_FORMAT "\n", sequence, from + timestamp);
  }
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

void Detections(uint64_t more) {
  detections.fetch_add(more);
}

void ReportDetections() {
  detections_reported.store(true);
}

bool DetectionsReported() {
  return detections_reported.load();
}

void SayComplete(bool ended_well, const std::string& before) {
  if (ended.exchange(false) && ended_well && said.load()) {
    if (!before.empty())
      g_print("%s\n", before.c_str());
    g_print(
        "HSTREAM_AMD_COMPLETE frames=%" G_GUINT64_FORMAT " track-observations=%" G_GUINT64_FORMAT "\n",
        earlier.load() + pictures.load(),
        observations.load());
    if (detections_reported.load())
      g_print(
          "HSTREAM_DETECTION_BENCHMARK_COMPLETE frames=%" G_GUINT64_FORMAT " detections=%" G_GUINT64_FORMAT "\n",
          earlier.load() + pictures.load(),
          detections.load());
  }
  std::lock_guard lock(mutex);
  first_pair = nullptr;
}

} // namespace hm::application::amd::run
