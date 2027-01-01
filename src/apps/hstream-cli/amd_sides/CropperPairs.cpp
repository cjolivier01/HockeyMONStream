// The pairs a cropper took and does not hand on, from its own end on (CropperPairs.h).
// docs/gpu-backend-one-application-plan.md, unit 31i.
#include "src/apps/hstream-cli/amd_sides/CropperPairs.h"

#include <gst-nvevent.h>

#include <mutex>

namespace hm::application::amd {

// What the two probes share. A probe keeps it for as long as GStreamer keeps the probe, so a probe that is
// still being called when the watch ends writes into counts that are still there.
struct CropperPairs::State {
  mutable std::mutex mutex;
  uint64_t taken = 0;
  uint64_t handed_on = 0;
  bool ended = false;
  // The cameras whose ends the demux behind the cropper needs; whether one of those ends has left the cropper
  // with the stream; and whether this file sent them for the cropper's own end.
  guint cameras = 0;
  bool camera_end_seen = false;
  bool cameras_ends_sent = false;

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

  // A flush's end reached the cropper: what was inside is the place a seek left, and the count begins anew,
  // and with it what is known of the cameras' ends.
  void Flushed() {
    std::lock_guard lock(mutex);
    taken = handed_on = 0;
    ended = false;
    camera_end_seen = cameras_ends_sent = false;
  }

  // A camera's end left the cropper with the stream: the stream ends in order, and nothing is owed.
  void CameraEndSeen() {
    std::lock_guard lock(mutex);
    camera_end_seen = true;
  }

  // A plain end is leaving the cropper. How many cameras' ends are owed ahead of it: every camera's where no
  // camera's end has left on this stream and none was sent for it, which is marked here; none otherwise.
  // No row of a test reaches the mark's second reading, because nothing can bring a second plain end to the
  // probe on one stream: GStreamer refuses a sticky event on a source pad that has ended before it runs the
  // pad's probes, and the cropper's worker sends its end once. The mark also answers whether the ends were
  // sent for the cropper's own end (CropperPairs::SentCamerasEnds).
  guint CamerasEndsOwed() {
    std::lock_guard lock(mutex);
    if (camera_end_seen || cameras_ends_sent || cameras == 0)
      return 0;
    cameras_ends_sent = true;
    return cameras;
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

std::unique_ptr<CropperPairs> CropperPairs::Watch(GstElement* cropper, guint cameras) {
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
  watch->state_->cameras = cameras;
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
  // What it hands on: each picture; a camera's end, which a stream that ends in order brings; and the
  // stream's end, behind which nothing comes. Where that end is the cropper's own, each camera's end is
  // sent to the pad's peer ahead of it, on this thread and with no lock held: the probe runs before the end
  // is handed to the peer.
  watch->source_probe_ = gst_pad_add_probe(
      source,
      data_and_events,
      +[](GstPad* pad, GstPadProbeInfo* info, gpointer data) -> GstPadProbeReturn {
        auto& state = **static_cast<std::shared_ptr<CropperPairs::State>*>(data);
        if (const uint64_t pairs = Buffers(info))
          state.HandedOn(pairs);
        if (const GstEvent* event = EventOf(info)) {
          if (static_cast<guint>(GST_EVENT_TYPE(event)) == static_cast<guint>(GST_NVEVENT_STREAM_EOS)) {
            state.CameraEndSeen();
          } else if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
            if (const guint cameras = state.CamerasEndsOwed()) {
              if (GstPad* peer = gst_pad_get_peer(pad)) {
                for (guint camera = 0; camera < cameras; ++camera)
                  gst_pad_send_event(peer, gst_nvevent_new_stream_eos(camera));
                gst_object_unref(peer);
              }
            }
            state.Ended();
          }
        }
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

bool CropperPairs::SentCamerasEnds() const {
  std::lock_guard lock(state_->mutex);
  return state_->cameras_ends_sent;
}

} // namespace hm::application::amd
