// The sinks' bin for a sink that discards (FakeSinks.h).
// docs/gpu-backend-one-application-plan.md, unit 24.
#include "src/apps/hstream-cli/amd_sides/FakeSinks.h"

#include <string>

#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/RunRecord.h"

namespace hm::application::amd {
namespace {
GstPadProbeReturn AtSink(GstPad*, GstPadProbeInfo* info, gpointer) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)
    run::PictureOut(GST_BUFFER_PTS(GST_PAD_PROBE_INFO_BUFFER(info)));
  else if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
    run::EndOut();
  return GST_PAD_PROBE_OK;
}

// An element in `parent`, or nothing where it could not be made or the bin did not take it: a bin gives
// up, itself, the new element it does not take.
GstElement* Add(GstElement* parent, GstElement* element) {
  return element && gst_bin_add(GST_BIN(parent), element) ? element : nullptr;
}

bool Ghost(GstElement* bin, GstElement* inner) {
  GstPad* pad = gst_element_get_static_pad(inner, "sink");
  const bool added = pad && gst_element_add_pad(bin, gst_ghost_pad_new("sink", pad));
  if (pad)
    gst_object_unref(pad);
  return added;
}
} // namespace

absl::Status MakeFakeSinks(guint count, NvDsSinkSubBinConfig* configs, NvDsSinkBin* bin, guint index) {
  if (!configs || !bin)
    return absl::InvalidArgumentError("The sinks' bin was asked for without its configuration or its place");
  int place = -1;
  for (guint at = 0; at < count && at < MAX_SINK_BINS; ++at) {
    const NvDsSinkSubBinConfig& config = configs[at];
    if (!config.enable || config.source_id != index || config.link_to_demux)
      continue;
    if (config.type != NV_DS_SINK_FAKE)
      return Unsupported(
          "create_sink_bin", ("a sink of type " + std::to_string(static_cast<int>(config.type))).c_str());
    if (place >= 0)
      return Unsupported("create_sink_bin", "more than one sink for a source");
    place = static_cast<int>(at);
  }
  if (place < 0)
    return Unsupported("create_sink_bin", "a source without a sink");
  NvDsSinkSubBinConfig& config = configs[place];

  // The branch is made whole before the bin takes it: a bin counts as a sink, for the end of a stream,
  // from the sinks it holds when it is added to its parent.
  const std::string number = std::to_string(place);
  GstElement* branch = gst_bin_new(("sink_sub_bin" + number).c_str());
  GstElement* branch_queue = Add(branch, gst_element_factory_make(NVDS_ELEM_QUEUE, ("render_queue" + number).c_str()));
  GstElement* sink =
      Add(branch, gst_element_factory_make(NVDS_ELEM_SINK_FAKESINK, ("sink_sub_bin_sink" + number).c_str()));
  GstElement* parent = gst_bin_new("sink_bin");
  GstElement* queue = Add(parent, gst_element_factory_make(NVDS_ELEM_QUEUE, "sink_bin_queue"));
  GstElement* tee = Add(parent, gst_element_factory_make(NVDS_ELEM_TEE, "sink_bin_tee"));
  bool made = branch_queue && sink && gst_element_link(branch_queue, sink) && Ghost(branch, branch_queue);
  if (!Add(parent, branch))
    made = false;
  if (made && queue && tee) {
    g_object_set(G_OBJECT(tee), "allow-not-linked", TRUE, nullptr);
    g_object_set(
        G_OBJECT(sink),
        "enable-last-sample",
        FALSE,
        "sync",
        config.sync,
        "max-lateness",
        gint64{-1},
        "async",
        FALSE,
        "qos",
        config.render_config.qos,
        nullptr);
    made = gst_element_link(queue, tee) && Ghost(parent, queue) && link_element_to_tee_src_pad(tee, branch);
  } else {
    made = false;
  }
  if (!made) {
    gst_object_unref(gst_object_ref_sink(parent));
    return absl::InternalError("Could not make the sinks' bin for a sink that discards");
  }
  GstPad* input = gst_element_get_static_pad(sink, "sink");
  gst_pad_add_probe(
      input,
      GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
      AtSink,
      nullptr,
      nullptr);
  gst_object_unref(input);

  config.render_config.type = config.type;
  config.render_config.sync = config.sync;
  bin->bin = parent;
  bin->queue = queue;
  bin->tee = tee;
  bin->num_bins = 1;
  bin->sub_bins[place].bin = branch;
  bin->sub_bins[place].queue = branch_queue;
  bin->sub_bins[place].sink = sink;
  return absl::OkStatus();
}

} // namespace hm::application::amd
