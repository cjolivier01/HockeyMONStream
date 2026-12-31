#pragma once

#include <gst/gst.h>

#include <string>
#include <utility>

// A stand-in for the detector's bin of a player scan's graph, for the tests of the sides that count a scan's
// pairs (CalibrationRecord.h, Sources.cpp): a bin with the two ghost pads the detector's bin has, around an
// element that lets the pictures a case marks go inside the call that gave it them, as the scan's gate drops
// what is no sample at the detector, and hands the others on to a pad that takes them. No detector, no
// picture and no device. amd_gated_pairs_test has a stand-in of its own, which does more.
// docs/gpu-backend-one-application-plan.md, unit 31f.
namespace hm::application::amd::scan {

struct StandInDetector {
  // The bin, with a reference of the stand-in's own; its pad `sink`; and the pad behind its pad `src`.
  GstElement* bin = nullptr;
  GstPad* sink = nullptr;
  GstPad* taker = nullptr;

  // `stream` names the stream the bin is given.
  explicit StandInDetector(std::string stream) : stream_(std::move(stream)) {
    bin = GST_ELEMENT(gst_object_ref_sink(gst_bin_new("stand-in-detector")));
    GstElement* inside = gst_element_factory_make("identity", nullptr);
    g_object_set(G_OBJECT(inside), "drop-buffer-flags", GST_BUFFER_FLAG_DROPPABLE, nullptr);
    gst_bin_add(GST_BIN(bin), inside);
    for (const char* name : {"sink", "src"}) {
      GstPad* inner = gst_element_get_static_pad(inside, name);
      gst_element_add_pad(bin, gst_ghost_pad_new(name, inner));
      gst_object_unref(inner);
    }
    sink = gst_element_get_static_pad(bin, "sink");
    taker = gst_pad_new("taker", GST_PAD_SINK);
    gst_pad_set_chain_function(
        taker, +[](GstPad*, GstObject*, GstBuffer* picture) {
          gst_buffer_unref(picture);
          return GST_FLOW_OK;
        });
    gst_pad_set_active(taker, TRUE);
    GstPad* out = gst_element_get_static_pad(bin, "src");
    gst_pad_link(out, taker);
    gst_object_unref(out);
  }
  ~StandInDetector() {
    gst_element_set_state(bin, GST_STATE_NULL);
    gst_pad_set_active(taker, FALSE);
    gst_object_unref(taker);
    gst_object_unref(sink);
    gst_object_unref(bin);
  }
  StandInDetector(const StandInDetector&) = delete;
  StandInDetector& operator=(const StandInDetector&) = delete;

  // The stream begins: the bin plays and has its segment.
  void Begin() {
    gst_element_set_state(bin, GST_STATE_PLAYING);
    gst_pad_send_event(sink, gst_event_new_stream_start(stream_.c_str()));
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    gst_pad_send_event(sink, gst_event_new_segment(&segment));
  }
  // One picture given to the bin: a sample, which is handed on, or one the gate takes out.
  GstFlowReturn Give(GstClockTime time, bool sample) {
    GstBuffer* picture = gst_buffer_new();
    GST_BUFFER_PTS(picture) = time;
    if (!sample)
      GST_BUFFER_FLAG_SET(picture, GST_BUFFER_FLAG_DROPPABLE);
    return gst_pad_chain(sink, picture);
  }

 private:
  const std::string stream_;
};

} // namespace hm::application::amd::scan
