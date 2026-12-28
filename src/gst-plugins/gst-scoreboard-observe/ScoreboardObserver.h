#pragma once

#include <gst/base/gstbasesink.h>

#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardPolygon.h"

namespace hm::scoreboard {
struct Observer;
struct UnrefObserver {
  void operator()(Observer* element) const {
    gst_object_unref(element);
  }
};
using ObserverPtr = std::unique_ptr<Observer, UnrefObserver>;

// The GPU planes and stream belong to the producer. A buffer carrying this view
// must own them until consumption completes. Its PTS is synchronized game time.
struct BoardFrame {
  gpu::Image image;
  Polygon corners;
  Orientation flip;
  cudaStream_t stream;
  int device;
  bool toned = false;
};
// Use a created stream or the explicit legacy stream when attaching a view to a pad buffer.
bool AttachBoardFrame(GstBuffer* owner, const BoardFrame& frame);

// One stream owns an observer. Configure before starting the sink, or between
// synchronous submissions on the processing thread. The cropper and AMD
// graph already hold the selected image on their processing thread, so they call
// Observe directly, without building a second buffer or changing the GPU stream.
struct Observer {
  GstBaseSink parent;
  Reader* reader;
  bool record;
  uint64_t toned_frames;

  static bool Register();
  absl::Status Configure(const ReadingSettings& settings);
  static absl::StatusOr<ObserverPtr> Create(const ReadingSettings& settings);
  static bool ApplyEditorLayout(uint64_t pause, ReadingSettings& settings, ObserverPtr& observer);
  void Reset();
  bool AcceptPanorama(bool selected, bool toned) {
    if (!toned && !toned_frames)
      return selected;
    return UpdateTone(selected, toned);
  }
  absl::Status Observe(
      const gpu::Image& image,
      const Polygon& corners,
      Orientation flip,
      uint64_t time,
      cudaStream_t stream,
      GstElement* publisher) {
    if (!publisher || !record)
      return reader->Observe(image, corners, flip, time, stream);
    const Observation* publication;
    auto status = reader->Observe(image, corners, flip, time, stream, &publication);
    if (publication)
      Post(*publication, publisher);
    return status;
  }
  // When the caller does not own the current device (a pad thread or the AMD launcher),
  // select the image's device for this call and restore the previous one.
  absl::Status ObserveOnDevice(const BoardFrame& frame, uint64_t time, GstElement* publisher);
  const Observation* latest() const {
    return reader->latest();
  }
  uint64_t reads() const {
    return reader->reads();
  }

 private:
  bool UpdateTone(bool selected, bool toned);
  static void Post(const Observation& reading, GstElement* publisher);
};
} // namespace hm::scoreboard
