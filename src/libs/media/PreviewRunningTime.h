#pragma once

#include <gst/gst.h>

namespace hm::preview {
inline GstClockTime PlayingRunningTime(GstElement* element) {
  // A non-live source can deliver preroll after GstPipeline assigns the clock
  // but before it distributes the playback base time. Read both values while the element is
  // playing so the preview never schedules pictures against system uptime.
  GST_OBJECT_LOCK(element);
  GstClock* clock = GST_STATE(element) == GST_STATE_PLAYING && GST_STATE_TARGET(element) == GST_STATE_PLAYING
      ? GST_ELEMENT_CLOCK(element)
      : nullptr;
  const GstClockTime base = element->base_time;
  if (clock)
    gst_object_ref(clock);
  GST_OBJECT_UNLOCK(element);
  if (!clock)
    return GST_CLOCK_TIME_NONE;
  const auto now = gst_clock_get_time(clock);
  gst_object_unref(clock);
  return GST_CLOCK_TIME_IS_VALID(now) && GST_CLOCK_TIME_IS_VALID(base) && now >= base ? now - base
                                                                                      : GST_CLOCK_TIME_NONE;
}
} // namespace hm::preview
