#include "hstream/src/libs/common/CompressedQueues.h"

#include <stdexcept>
#include <string>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::gst {
namespace {
// A muxer can forward memory from the encoder's small capture pool. Holding
// that memory while the disk is stalled would stop the encoder almost at once.
// Copy only the compressed bytes and their file offsets, timestamps and flags.
// In particular do not carry parent-buffer references into the queue.
GstBuffer* FileData(GstBuffer* buffer) {
  const auto flags = GstBufferCopyFlags(
      GST_BUFFER_COPY_MEMORY | GST_BUFFER_COPY_DEEP | GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS);
  return gst_buffer_copy_region(buffer, flags, 0, -1);
}

gboolean CopyPacket(GstBuffer** buffer, guint, gpointer) {
  auto* copy = FileData(*buffer);
  if (!copy)
    return FALSE;
  gst_buffer_unref(*buffer);
  *buffer = copy;
  return TRUE;
}

GstPadProbeReturn DetachPackets(GstPad*, GstPadProbeInfo* info, gpointer data) {
  if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER_LIST) {
    auto* list = gst_buffer_list_make_writable(GST_PAD_PROBE_INFO_BUFFER_LIST(info));
    GST_PAD_PROBE_INFO_DATA(info) = list;
    if (gst_buffer_list_foreach(list, CopyPacket, nullptr))
      return GST_PAD_PROBE_OK;
  } else {
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    if (CopyPacket(&buffer, 0, nullptr)) {
      GST_PAD_PROBE_INFO_DATA(info) = buffer;
      return GST_PAD_PROBE_OK;
    }
  }
  GST_ELEMENT_ERROR(GST_ELEMENT(data), RESOURCE, NO_SPACE_LEFT, ("Cannot buffer compressed archive data"), (nullptr));
  gst_mini_object_unref(GST_MINI_OBJECT_CAST(GST_PAD_PROBE_INFO_DATA(info)));
  GST_PAD_PROBE_INFO_DATA(info) = nullptr;
  GST_PAD_PROBE_INFO_FLOW_RETURN(info) = GST_FLOW_ERROR;
  return GST_PAD_PROBE_HANDLED;
}
} // namespace

absl::StatusOr<CompressedQueues> ReadCompressedQueues(const YAML::Node& config) {
  const auto bound = [&](const std::string& key, bool allow_zero = false) -> guint {
    const auto path = "playback." + key;
    const auto node = get_node(config, path);
    const auto value = node && node->IsScalar() ? node->as<gint64>(-1) : -1;
    if (value < (allow_zero ? 0 : 1) || value > G_MAXINT)
      throw std::invalid_argument("Missing or invalid compressed queue limit: " + path);
    return guint(value);
  };
  try {
    return CompressedQueues{
        {GstClockTime(bound("read_ahead.max_time_ms", true)) * GST_MSECOND,
         bound("read_ahead.max_bytes"),
         bound("read_ahead.max_buffers")},
        {bound("archive_queue.max_bytes", true), bound("archive_queue.max_buffers")}};
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

void ConfigureReadAhead(GstElement* element, ReadAhead limits) {
  if (limits.time)
    g_object_set(
        element,
        "max-size-time",
        limits.time,
        "max-size-bytes",
        limits.bytes,
        "max-size-buffers",
        limits.buffers,
        nullptr);
}

bool LinkArchiveWriter(GstBin* bin, GstElement* mux, GstElement* sink, ArchiveQueue limits) {
  if (!limits.bytes)
    return gst_element_link(mux, sink);
  auto* queue = gst_element_factory_make("queue", nullptr);
  if (!queue)
    return false;
  if (!gst_bin_add(bin, queue)) {
    gst_object_unref(queue);
    return false;
  }
  // Container headers and rewrites have no media clock. Keep their order
  // with the audio/video data and drain the queue before EOS reaches the file.
  g_object_set(
      queue, "max-size-time", guint64{0}, "max-size-bytes", limits.bytes, "max-size-buffers", limits.buffers, nullptr);
  auto* pad = gst_element_get_static_pad(queue, "sink");
  const auto mask = GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST);
  const auto probe = gst_pad_add_probe(pad, mask, DetachPackets, queue, nullptr);
  gst_object_unref(pad);
  return probe && gst_element_link_many(mux, queue, sink, nullptr);
}
} // namespace hm::gst
