#include "hstream/src/libs/scoreboard/SourceSegmentClock.h"

#include <gstnvdsmeta.h>

namespace hm::scoreboard {
namespace {

NvDsMetaType ClockType() {
  static const auto type = nvds_get_user_meta_type(const_cast<gchar*>("HSTREAM.SCOREBOARD.SOURCE_SEGMENT_CLOCK"));
  return type;
}

gpointer CopyTime(gpointer data, gpointer) {
  return new GstClockTime(*static_cast<GstClockTime*>(data));
}
void FreeTime(gpointer data, gpointer) {
  delete static_cast<GstClockTime*>(data);
}
gpointer CopyFrameTime(gpointer data, gpointer) {
  return CopyTime(static_cast<NvDsUserMeta*>(data)->user_meta_data, nullptr);
}
void FreeFrameTime(gpointer data, gpointer) {
  FreeTime(static_cast<NvDsUserMeta*>(data)->user_meta_data, nullptr);
}

struct SourceClock {
  GstClockTime trim;
  GstClockTime requested;
};

GstPadProbeReturn Stamp(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
  const auto& clock = *static_cast<SourceClock*>(data);
  auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
  GstClockTime time = GST_CLOCK_TIME_NONE;
  // Read the sticky segment on the serial source pad before nvstreammux drops
  // that segment. The old preroll can still be queued downstream of this pad.
  GstEvent* event = gst_pad_get_sticky_event(pad, GST_EVENT_SEGMENT, 0);
  if (event) {
    const GstSegment* segment;
    gst_event_parse_segment(event, &segment);
    if (segment->format == GST_FORMAT_TIME && segment->time >= clock.requested &&
        GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer))) {
      const auto stream_time = gst_segment_to_stream_time(segment, GST_FORMAT_TIME, GST_BUFFER_PTS(buffer));
      if (GST_CLOCK_TIME_IS_VALID(stream_time) && stream_time >= clock.trim)
        time = stream_time - clock.trim;
    }
    gst_event_unref(event);
  }
  buffer = gst_buffer_make_writable(buffer);
  GST_PAD_PROBE_INFO_DATA(info) = buffer;
  auto* stamp = new GstClockTime(time);
  auto* meta = gst_buffer_add_nvds_meta(buffer, stamp, nullptr, CopyTime, FreeTime);
  if (!meta) {
    delete stamp;
    auto* source = gst_pad_get_parent_element(pad);
    GST_ELEMENT_ERROR(source, STREAM, FAILED, ("Cannot stamp the scoreboard game clock"), (nullptr));
    gst_object_unref(source);
    return GST_PAD_PROBE_DROP;
  }
  meta->meta_type = ClockType();
  meta->gst_to_nvds_meta_transform_func = CopyFrameTime;
  meta->gst_to_nvds_meta_release_func = FreeFrameTime;
  return GST_PAD_PROBE_OK;
}
} // namespace

bool InstallSourceSegmentClock(GstElement* source, GstClockTime trim, GstClockTime requested) {
  auto* pad = gst_element_get_static_pad(source, "src");
  if (!pad)
    return false;
  const auto id =
      gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, Stamp, new SourceClock{trim, requested}, [](gpointer data) {
        delete static_cast<SourceClock*>(data);
      });
  gst_object_unref(pad);
  return id != 0;
}

std::optional<GstClockTime> SourceSegmentGameTime(const NvDsFrameMeta* frame) {
  for (const auto* item = frame->frame_user_meta_list; item; item = item->next) {
    const auto* meta = static_cast<const NvDsUserMeta*>(item->data);
    if (meta && meta->base_meta.meta_type == ClockType())
      return *static_cast<const GstClockTime*>(meta->user_meta_data);
  }
  return std::nullopt;
}
} // namespace hm::scoreboard
