// The batches a stitcher took and does not hand on (CalibrationPairs.h).
// docs/gpu-backend-one-application-plan.md, unit 30a.
#include "src/apps/hstream-cli/amd_sides/CalibrationPairs.h"

#include <deque>
#include <functional>
#include <mutex>

namespace hm::application::amd::calibration {

// What the two probes share. A probe keeps it for as long as GStreamer keeps the probe, so a probe that is
// still being called when the watch ends writes into counts that are still there.
struct StitcherPairs::State {
  std::mutex mutex;
  // The times of the batches inside, oldest first; GST_CLOCK_TIME_NONE for a batch without one.
  std::deque<GstClockTime> inside;
  uint64_t taken = 0;
  uint64_t handed_on = 0;
  uint64_t not_handed_on = 0;

  void Took(GstClockTime time) {
    std::lock_guard lock(mutex);
    ++taken;
    inside.push_back(time);
  }

  void HandedOn(GstClockTime time) {
    std::lock_guard lock(mutex);
    if (!GST_CLOCK_TIME_IS_VALID(time)) {
      // An output without a time hands on the oldest batch inside.
      if (!inside.empty()) {
        inside.pop_front();
        ++handed_on;
      }
      return;
    }
    // Every batch that is older than this output will not come. A batch without a time is older than none:
    // GST_CLOCK_TIME_NONE is the greatest time. The oldest batch is asked for with at() and not front():
    // where nothing is inside, which the test before it rules out, at() throws and front() is undefined.
    while (!inside.empty() && inside.at(0) < time) {
      inside.pop_front();
      ++not_handed_on;
    }
    // The output's own batch, or the oldest one where that has no time. An output that is neither is no
    // batch's.
    if (!inside.empty() && (inside.at(0) == time || !GST_CLOCK_TIME_IS_VALID(inside.at(0)))) {
      inside.pop_front();
      ++handed_on;
    }
  }

  // Nothing that is inside comes any more.
  void GaveUp() {
    std::lock_guard lock(mutex);
    not_handed_on += inside.size();
    inside.clear();
  }
};

namespace {
// Each buffer's time of what a probe is called with: one buffer's, or a list's in its order.
void Each(GstPadProbeInfo* info, const std::function<void(GstClockTime)>& buffer) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
    buffer(GST_BUFFER_PTS(GST_PAD_PROBE_INFO_BUFFER(info)));
  } else if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER_LIST) {
    GstBufferList* list = GST_PAD_PROBE_INFO_BUFFER_LIST(info);
    for (guint index = 0; index < gst_buffer_list_length(list); ++index)
      buffer(GST_BUFFER_PTS(gst_buffer_list_get(list, index)));
  }
}

// The event a probe is called with, asked of GStreamer; nothing where it is called with a batch.
const GstEvent* EventOf(GstPadProbeInfo* info) {
  return (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) ? gst_pad_probe_info_get_event(info)
                                                                               : nullptr;
}
} // namespace

std::unique_ptr<StitcherPairs> StitcherPairs::Watch(GstElement* stitcher) {
  if (!stitcher)
    return nullptr;
  GstPad* sink = gst_element_get_static_pad(stitcher, "sink");
  GstPad* source = gst_element_get_static_pad(stitcher, "src");
  if (!sink || !source) {
    if (sink)
      gst_object_unref(sink);
    if (source)
      gst_object_unref(source);
    return nullptr;
  }
  std::unique_ptr<StitcherPairs> watch(new StitcherPairs());
  watch->state_ = std::make_shared<StitcherPairs::State>();
  watch->sink_ = sink;
  watch->source_ = source;
  const auto shared = [&] { return new std::shared_ptr<StitcherPairs::State>(watch->state_); };
  const GDestroyNotify forget =
      +[](gpointer data) { delete static_cast<std::shared_ptr<StitcherPairs::State>*>(data); };
  const auto data_and_events = static_cast<GstPadProbeType>(
      GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
      GST_PAD_PROBE_TYPE_EVENT_FLUSH);
  // What the stitcher is given: each batch, and a flush's end, after which nothing inside comes out.
  watch->sink_probe_ = gst_pad_add_probe(
      sink,
      data_and_events,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        auto& state = **static_cast<std::shared_ptr<StitcherPairs::State>*>(data);
        Each(info, [&](GstClockTime time) { state.Took(time); });
        if (const GstEvent* event = EventOf(info); event && GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP)
          state.GaveUp();
        return GST_PAD_PROBE_OK;
      },
      shared(),
      forget);
  // What it hands on: each output, and the stream's end, behind which nothing comes.
  watch->source_probe_ = gst_pad_add_probe(
      source,
      data_and_events,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        auto& state = **static_cast<std::shared_ptr<StitcherPairs::State>*>(data);
        Each(info, [&](GstClockTime time) { state.HandedOn(time); });
        if (const GstEvent* event = EventOf(info); event && GST_EVENT_TYPE(event) == GST_EVENT_EOS)
          state.GaveUp();
        return GST_PAD_PROBE_OK;
      },
      shared(),
      forget);
  return watch;
}

StitcherPairs::~StitcherPairs() {
  // A watch is made with both pads and both probes, or it is not made.
  gst_pad_remove_probe(sink_, sink_probe_);
  gst_object_unref(sink_);
  gst_pad_remove_probe(source_, source_probe_);
  gst_object_unref(source_);
}

uint64_t StitcherPairs::Taken() const {
  std::lock_guard lock(state_->mutex);
  return state_->taken;
}

uint64_t StitcherPairs::HandedOn() const {
  std::lock_guard lock(state_->mutex);
  return state_->handed_on;
}

uint64_t StitcherPairs::NotHandedOn() const {
  std::lock_guard lock(state_->mutex);
  return state_->not_handed_on;
}

uint64_t StitcherPairs::Inside() const {
  std::lock_guard lock(state_->mutex);
  return state_->inside.size();
}

} // namespace hm::application::amd::calibration
