#include "hstream/src/libs/common/CompressedQueues.h"

#include <algorithm>
#include <stdexcept>
#include <string>

#include "hstream/src/libs/common/ConfigPath.h"

namespace hm::gst {
namespace {
// A hard time limit applies to every stream in decodebin's multiqueue. AAC
// can hit it before a reordered video decoder prerolls, also after a seek.
// A packet limit can grow while a sibling stream is starved. Derive it from
// the compressed video rate, before any frame decimation. For an unknown
// rate the configured buffer and byte limits still apply.
constexpr char kVideoTarget[] = "hstream-video-packet-target";

void FinishPacketTarget(GstElement* bin, gpointer data) {
  auto* target = g_object_get_data(G_OBJECT(bin), kVideoTarget);
  if (!target) {
    target = data;
    g_object_set(bin, "max-size-buffers", GPOINTER_TO_UINT(target), nullptr);
  }

  // decodebin may already have configured its multiqueue before the parser
  // reported the rate. Its property setter alone can leave that queue at 1.
  auto* queues = gst_bin_iterate_all_by_element_factory_name(GST_BIN(bin), "multiqueue");
  const auto apply = [](const GValue* item, gpointer count) {
    g_object_set(g_value_get_object(item), "max-size-buffers", GPOINTER_TO_UINT(count), nullptr);
  };
  while (gst_iterator_foreach(queues, apply, target) == GST_ITERATOR_RESYNC)
    gst_iterator_resync(queues);
  gst_iterator_free(queues);
}

gboolean VideoPacketTarget(GstElement* bin, GstPad*, GstCaps* caps, gpointer data) {
  const auto& limits = *static_cast<const ReadAhead*>(data);
  const auto* stream = gst_caps_get_size(caps) ? gst_caps_get_structure(caps, 0) : nullptr;
  gint n, d;
  if (stream && g_str_has_prefix(gst_structure_get_name(stream), "video/") &&
      gst_structure_get_fraction(stream, "framerate", &n, &d) && n > 0 && d > 0) {
    const auto packets = gst_util_uint64_scale_ceil(limits.time, n, GST_SECOND * d);
    const auto target = guint(std::min<guint64>(packets, limits.buffers));
    g_object_set_data(G_OBJECT(bin), kVideoTarget, GUINT_TO_POINTER(target));
    g_object_set(bin, "max-size-buffers", target, nullptr);
  }
  return TRUE;
}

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

// A sink that keeps the clock writes each buffer when its time has come and
// so paces everything before it. A queue there fills as fast as the encoder
// runs and stays full: it absorbs no stall, and the end of the stream waits
// behind all it holds at the clock's pace. A stop waits five seconds for it.
bool KeepsClock(GstElement* sink) {
  gboolean sync = FALSE;
  const auto* property = g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "sync");
  if (property && G_PARAM_SPEC_VALUE_TYPE(property) == G_TYPE_BOOLEAN)
    g_object_get(sink, "sync", &sync, nullptr);
  return sync;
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
    // Never shrink decodebin's automatic 8 MiB byte allowance. Unlike its
    // packet threshold this is a hard stop, even during A/V preroll.
    const auto bytes = bound("read_ahead.max_bytes");
    if (bytes < 8 * 1024 * 1024)
      return absl::InvalidArgumentError("playback.read_ahead.max_bytes must be at least 8388608 for A/V preroll");
    return CompressedQueues{
        {GstClockTime(bound("read_ahead.max_time_ms", true)) * GST_MSECOND, bytes, bound("read_ahead.max_buffers")},
        {bound("archive_queue.max_bytes", true), bound("archive_queue.max_buffers")}};
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}

void ConfigureReadAhead(GstElement* element, ReadAhead limits) {
  if (!limits.time)
    return;
  if (GST_IS_BIN(element)) {
    // The parser may be the first to report the rate. A multiqueue already
    // filled to a larger count can retain that depth until the next flush.
    g_object_set(element, "max-size-bytes", limits.bytes, "max-size-buffers", 1u, nullptr);
    g_signal_connect(element, "no-more-pads", G_CALLBACK(FinishPacketTarget), GUINT_TO_POINTER(limits.buffers));
    g_signal_connect_data(
        element,
        "autoplug-continue",
        G_CALLBACK(VideoPacketTarget),
        new ReadAhead(limits),
        [](gpointer data, GClosure*) { delete static_cast<ReadAhead*>(data); },
        G_CONNECT_DEFAULT);
  } else {
    // The explicit VA queue has only video. Audio cannot block the demuxer.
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
}

bool LinkArchiveWriter(GstBin* bin, GstElement* mux, GstElement* sink, ArchiveQueue limits) {
  if (!limits.bytes || KeepsClock(sink))
    return gst_element_link(mux, sink);
  auto* queue = gst_element_factory_make("queue", nullptr);
  if (!queue)
    return false;
  if (!gst_bin_add(bin, queue))
    return false;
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
