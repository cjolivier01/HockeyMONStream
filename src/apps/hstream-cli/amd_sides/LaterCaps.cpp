// A batch demux's later caps, handed on to its source pads (LaterCaps.h).
// docs/gpu-backend-one-application-plan.md, unit 30m.
#include "src/apps/hstream-cli/amd_sides/LaterCaps.h"

#include <vector>

namespace hm::application::amd {
namespace {

// The size a picture's caps name, where they name one.
bool SizeOf(const GstCaps* caps, int* width, int* height) {
  if (!caps || gst_caps_is_any(caps) || gst_caps_is_empty(caps))
    return false;
  const GstStructure* fields = gst_caps_get_structure(caps, 0);
  return gst_structure_get_int(fields, "width", width) && gst_structure_get_int(fields, "height", height) &&
      *width > 0 && *height > 0;
}

// An event on its way to the demux's pad `sink`. A caps event that names a size: every source pad whose
// caps name another one is given its own caps at that size. Every other event passes as it came.
GstPadProbeReturn AtTheDemux(GstPad* pad, GstPadProbeInfo* info, gpointer) {
  GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (!event || GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  GstCaps* said = nullptr;
  gst_event_parse_caps(event, &said);
  int width = 0, height = 0;
  if (!SizeOf(said, &width, &height))
    return GST_PAD_PROBE_OK;
  GstElement* demux = gst_pad_get_parent_element(pad);
  if (!demux)
    return GST_PAD_PROBE_OK;
  // The source pads as they stand, each kept: an event is pushed with no lock of the element's held.
  std::vector<GstPad*> sources;
  GST_OBJECT_LOCK(demux);
  for (const GList* item = demux->srcpads; item; item = item->next)
    sources.push_back(GST_PAD(gst_object_ref(item->data)));
  GST_OBJECT_UNLOCK(demux);
  for (GstPad* source : sources) {
    GstCaps* has = gst_pad_get_current_caps(source);
    int has_width = 0, has_height = 0;
    if (SizeOf(has, &has_width, &has_height) && (has_width != width || has_height != height)) {
      GstCaps* next = gst_caps_copy(has);
      gst_caps_set_simple(next, "width", G_TYPE_INT, width, "height", G_TYPE_INT, height, nullptr);
      // What stands behind the pad answers for itself: an output that does not take the caps is given a
      // picture of another size than the caps it has, and says so in its own words.
      gst_pad_push_event(source, gst_event_new_caps(next));
      gst_caps_unref(next);
    }
    if (has)
      gst_caps_unref(has);
    gst_object_unref(source);
  }
  gst_object_unref(demux);
  return GST_PAD_PROBE_OK;
}

} // namespace

bool HandOnLaterCaps(GstElement* demux) {
  GstPad* sink = demux ? gst_element_get_static_pad(demux, "sink") : nullptr;
  const gulong probe =
      sink ? gst_pad_add_probe(sink, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, AtTheDemux, nullptr, nullptr) : 0;
  if (sink)
    gst_object_unref(sink);
  // Said here, once, because neither caller has anything else to do with the answer: what stands behind the
  // demux then keeps the first size, and says so itself at its first picture of another.
  if (!probe)
    g_printerr(
        "A batch demux's later caps cannot be handed on: %s\n",
        !demux ? "there is no demux" : !sink ? "the demux has no pad named sink" : "its pad took no probe");
  return probe != 0;
}

bool SizeSaidAt(GstPad* pad, int* width, int* height) {
  GstCaps* said = pad ? gst_pad_get_current_caps(pad) : nullptr;
  int said_width = 0, said_height = 0;
  const bool sized = SizeOf(said, &said_width, &said_height);
  if (said)
    gst_caps_unref(said);
  if (sized) {
    *width = said_width;
    *height = said_height;
  }
  return sized;
}

GstEvent* CapsEventAtSize(GstEvent* event, int width, int height) {
  if (!event || GST_EVENT_TYPE(event) != GST_EVENT_CAPS || width <= 0 || height <= 0)
    return nullptr;
  GstCaps* said = nullptr;
  gst_event_parse_caps(event, &said);
  int said_width = 0, said_height = 0;
  if (!SizeOf(said, &said_width, &said_height) || (said_width == width && said_height == height))
    return nullptr;
  GstCaps* sized = gst_caps_copy(said);
  gst_caps_set_simple(sized, "width", G_TYPE_INT, width, "height", G_TYPE_INT, height, nullptr);
  GstEvent* made = gst_event_new_caps(sized);
  gst_caps_unref(sized);
  gst_event_set_seqnum(made, gst_event_get_seqnum(event));
  return made;
}

} // namespace hm::application::amd
