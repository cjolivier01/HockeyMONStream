// The pairs a cropper took and does not hand on, from its own end on (CropperPairs.h).
// docs/gpu-backend-one-application-plan.md, unit 31i.
#include "src/apps/hstream-cli/amd_sides/CropperPairs.h"

#include <mutex>

namespace hm::application::amd {

// What the two probes share. A probe keeps it for as long as GStreamer keeps the probe, so a probe that is
// still being called when the watch ends writes into counts that are still there.
struct CropperPairs::State {
  mutable std::mutex mutex;
  uint64_t taken = 0;
  uint64_t handed_on = 0;
  bool ended = false;

  void Took(uint64_t pairs) {
    std::lock_guard lock(mutex);
    taken += pairs;
  }

  void HandedOn(uint64_t pairs) {
    std::lock_guard lock(mutex);
    handed_on += pairs;
  }

  // The stream's end has left the cropper: nothing that is inside comes any more, and nothing it takes
  // from here on.
  void Ended() {
    std::lock_guard lock(mutex);
    ended = true;
  }

  // A flush's end reached the cropper: what was inside is the place a seek left, and the count begins anew.
  void Flushed() {
    std::lock_guard lock(mutex);
    taken = handed_on = 0;
    ended = false;
  }
};

namespace {
// How many buffers a probe is called with: one, or a list's.
uint64_t Buffers(GstPadProbeInfo* info) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)
    return 1;
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER_LIST)
    return gst_buffer_list_length(GST_PAD_PROBE_INFO_BUFFER_LIST(info));
  return 0;
}

// The event a probe is called with, asked of GStreamer; nothing where it is called with a buffer.
const GstEvent* EventOf(GstPadProbeInfo* info) {
  return (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) ? gst_pad_probe_info_get_event(info)
                                                                               : nullptr;
}
} // namespace

std::unique_ptr<CropperPairs> CropperPairs::Watch(GstElement* cropper) {
  if (!cropper)
    return nullptr;
  GstPad* sink = gst_element_get_static_pad(cropper, "sink");
  GstPad* source = gst_element_get_static_pad(cropper, "src");
  if (!sink || !source) {
    if (sink)
      gst_object_unref(sink);
    if (source)
      gst_object_unref(source);
    return nullptr;
  }
  std::unique_ptr<CropperPairs> watch(new CropperPairs());
  watch->state_ = std::make_shared<CropperPairs::State>();
  watch->sink_ = sink;
  watch->source_ = source;
  const auto shared = [&] { return new std::shared_ptr<CropperPairs::State>(watch->state_); };
  const GDestroyNotify forget = +[](gpointer data) { delete static_cast<std::shared_ptr<CropperPairs::State>*>(data); };
  const auto data_and_events = static_cast<GstPadProbeType>(
      GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
      GST_PAD_PROBE_TYPE_EVENT_FLUSH);
  // What the cropper is given: each pair, and a flush's end, behind which it starts again.
  watch->sink_probe_ = gst_pad_add_probe(
      sink,
      data_and_events,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        auto& state = **static_cast<std::shared_ptr<CropperPairs::State>*>(data);
        if (const uint64_t pairs = Buffers(info))
          state.Took(pairs);
        if (const GstEvent* event = EventOf(info); event && GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP)
          state.Flushed();
        return GST_PAD_PROBE_OK;
      },
      shared(),
      forget);
  // What it hands on: each picture, and the stream's end, behind which nothing comes.
  watch->source_probe_ = gst_pad_add_probe(
      source,
      data_and_events,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        auto& state = **static_cast<std::shared_ptr<CropperPairs::State>*>(data);
        if (const uint64_t pairs = Buffers(info))
          state.HandedOn(pairs);
        if (const GstEvent* event = EventOf(info); event && GST_EVENT_TYPE(event) == GST_EVENT_EOS)
          state.Ended();
        return GST_PAD_PROBE_OK;
      },
      shared(),
      forget);
  return watch;
}

CropperPairs::~CropperPairs() {
  // A watch is made with both pads and both probes, or it is not made.
  gst_pad_remove_probe(sink_, sink_probe_);
  gst_object_unref(sink_);
  gst_pad_remove_probe(source_, source_probe_);
  gst_object_unref(source_);
}

uint64_t CropperPairs::Taken() const {
  std::lock_guard lock(state_->mutex);
  return state_->taken;
}

uint64_t CropperPairs::HandedOn() const {
  std::lock_guard lock(state_->mutex);
  return state_->handed_on;
}

bool CropperPairs::Ended() const {
  std::lock_guard lock(state_->mutex);
  return state_->ended;
}

uint64_t CropperPairs::NotHandedOn() const {
  std::lock_guard lock(state_->mutex);
  return state_->ended && state_->taken > state_->handed_on ? state_->taken - state_->handed_on : 0;
}

} // namespace hm::application::amd
