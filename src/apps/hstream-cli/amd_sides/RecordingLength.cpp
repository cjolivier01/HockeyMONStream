// A saved recording's length, read as far as a question needs it (RecordingLength.h): the bound the chapters
// read so far give, one chapter more at a time, and the whole length where the bound does not decide.
// docs/gpu-backend-one-application-plan.md, unit 30j.
#include "src/apps/hstream-cli/amd_sides/RecordingLength.h"

#include <gst/gst.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

#include "src/apps/hstream-cli/ChapterLengths.h"

namespace hm::application::amd {

std::optional<uint64_t> RecordedChapterNanoseconds(const std::string& file) {
  // The application's statements (PipelineApp.cpp, duration_for_source_ns), written a second time.
  const hm::application::ChapterLength info = hm::application::RecordedChapterLength(file);
  if (info.fps <= 0.0 || info.frame_count == 0)
    return std::nullopt;
  const double seconds = static_cast<double>(info.frame_count) / info.fps;
  if (!std::isfinite(seconds) || seconds <= 0.0)
    return std::nullopt;
  return static_cast<uint64_t>(seconds * static_cast<double>(GST_SECOND));
}

RecordingLength::RecordingLength(std::vector<RecordedCamera> cameras, ChapterNanoseconds reader)
    : reader_(std::move(reader)) {
  cameras_.reserve(cameras.size());
  for (RecordedCamera& camera : cameras)
    cameras_.push_back(Camera{std::move(camera), {}, 0, false});
}

bool RecordingLength::ReadNext(Camera& camera) {
  if (camera.lengths.size() >= camera.recorded.files.size())
    return false;
  const std::optional<uint64_t> length = reader_(camera.recorded.files[camera.lengths.size()]);
  ++asked_;
  camera.lengths.push_back(length);
  // A sum that does not fit is no length (the application's own sum would wrap there; no header gives one).
  if (!length || *length > std::numeric_limits<uint64_t>::max() - camera.total_ns)
    camera.unread = true;
  else
    camera.total_ns += *length;
  return true;
}

uint64_t RecordingLength::BehindItsOffset(const Camera& camera) {
  return camera.total_ns > camera.recorded.offset_ns ? camera.total_ns - camera.recorded.offset_ns : 0;
}

bool RecordingLength::CertainlyPasses(uint64_t need_ns, uint64_t margin_ns) {
  if (cameras_.empty() || need_ns > std::numeric_limits<uint64_t>::max() - margin_ns)
    return false;
  const uint64_t passed_ns = need_ns + margin_ns;
  for (;;) {
    // The camera that holds the bound back: the least behind its offset, the lowest where two are level.
    Camera* least = nullptr;
    for (Camera& camera : cameras_) {
      if (camera.unread)
        return false;
      if (!least || BehindItsOffset(camera) < BehindItsOffset(*least))
        least = &camera;
    }
    if (BehindItsOffset(*least) >= passed_ns)
      return true;
    if (!ReadNext(*least))
      return false;
  }
}

std::optional<uint64_t> RecordingLength::Whole() {
  // The application's sum, camera by camera and chapter by chapter, ended at the first that does not read.
  uint64_t duration = std::numeric_limits<uint64_t>::max();
  for (Camera& camera : cameras_) {
    while (!camera.unread && ReadNext(camera)) {
    }
    if (camera.unread)
      return std::nullopt;
    duration = std::min(duration, BehindItsOffset(camera));
  }
  return duration;
}

} // namespace hm::application::amd
