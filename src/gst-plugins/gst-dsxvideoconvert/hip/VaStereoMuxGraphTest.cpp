#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <vector>

#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"

namespace {
using hm::media::test::Check;
constexpr GstClockTime kFrame = 40 * GST_MSECOND;

template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

GQuark Uri(const std::filesystem::path& file) {
  gchar* uri = gst_filename_to_uri(file.c_str(), nullptr);
  g_assert_nonnull(uri);
  auto result = g_quark_from_string(uri);
  g_free(uri);
  return result;
}

struct Generation {
  const std::array<GQuark, 3> chapters;
  const unsigned start;
  const NvBufSurfaceColorFormat packed_format;
  unsigned pairs = 0;
  std::array<void*, 2> storage{};
  GstPad* left;
  std::atomic<bool> left_buffer{false}, right_caps{false};

  static GstPadProbeReturn FirstLeft(GstPad*, GstPadProbeInfo*, gpointer data) {
    static_cast<Generation*>(data)->left_buffer = true;
    return GST_PAD_PROBE_REMOVE;
  }

  static GstPadProbeReturn RightEvent(GstPad*, GstPadProbeInfo* info, gpointer data) {
    if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_CAPS) {
      auto& self = *static_cast<Generation*>(data);
      g_assert_true(self.left_buffer.load());
      auto* caps = gst_pad_get_current_caps(self.left);
      g_assert_nonnull(caps);
      GstVideoInfo left{};
      g_assert_true(gst_video_info_from_caps(&left, caps));
      g_assert_cmpint(left.width, ==, 384);
      g_assert_cmpint(left.height, ==, 192);
      g_assert_cmpint(left.fps_n, ==, 25);
      g_assert_cmpint(left.fps_d, ==, 1);
      gst_caps_unref(caps);
      GstCaps* right_caps{};
      gst_event_parse_caps(GST_PAD_PROBE_INFO_EVENT(info), &right_caps);
      GstVideoInfo right{};
      g_assert_true(gst_video_info_from_caps(&right, right_caps));
      g_assert_cmpint(right.width, ==, 256);
      g_assert_cmpint(right.height, ==, 128);
      g_assert_cmpint(right.fps_n, ==, 25);
      g_assert_cmpint(right.fps_d, ==, 1);
      self.right_caps = true;
    }
    return GST_PAD_PROBE_OK;
  }

  static GstPadProbeReturn Batch(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Generation*>(data);
    g_assert_true(self.right_caps.load());
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    auto* meta = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(meta);
    g_assert_cmpuint(meta->num_frames_in_batch, ==, 2);
    GstMapInfo map = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
    g_assert_cmpuint(map.size, ==, sizeof(NvBufSurface));
    const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
    g_assert_cmpuint(surface->numFilled, ==, 2);
    std::array<bool, 2> seen{};
    for (auto* node = meta->frame_meta_list; node; node = node->next) {
      const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
      const auto id = frame->source_id;
      g_assert_cmpuint(id, <, 2);
      g_assert_false(seen[id]);
      seen[id] = true;
      g_assert_cmpuint(frame->batch_id, <, 2);
      const auto& image = surface->surfaceList[frame->batch_id];
      g_assert_cmpuint(image.width, ==, id == 0 ? 384 : 256);
      g_assert_cmpuint(image.height, ==, id == 0 ? 192 : 128);
      g_assert_cmpint(image.colorFormat, ==, self.packed_format);
      g_assert_nonnull(image.dataPtr);
      if (!self.storage[id])
        self.storage[id] = image.dataPtr;
      g_assert_true(image.dataPtr == self.storage[id]);
      const auto sequence = hm::decoded_frame_sequence(frame);
      g_assert_true(sequence.has_value());
      const unsigned physical = self.start + self.pairs;
      const auto chapter = id ? 2 : (physical >= 3 ? 1 : 0);
      g_assert_cmpuint(sequence->source_uri, ==, self.chapters[chapter]);
      g_assert_cmpuint(sequence->source_pts, ==, (chapter == 1 ? physical - 3 : physical) * kFrame);
      g_assert_cmpuint(sequence->sequence, ==, self.pairs);
      g_assert_cmpuint(sequence->source_id, ==, id);
      g_assert_cmpuint(frame->frame_num, ==, self.pairs);
      g_assert_cmpuint(frame->buf_pts, ==, self.pairs * kFrame);
    }
    g_assert_true(seen[0] && seen[1] && self.storage[0] != self.storage[1]);
    gst_buffer_unmap(buffer, &map);
    ++self.pairs;
    return GST_PAD_PROBE_OK;
  }
};

void RunGeneration(
    hm::gpu::VaStereoVideo& reader,
    const std::array<GQuark, 3>& chapters,
    unsigned start,
    GstVideoFormat decoded_format) {
  const hm::program::VaStereoSourceConfig config{{{{{}, 384, 192}, {{}, 256, 128}}}, 0, 1, 1};
  auto source = Take(hm::program::VaStereoSourceBin::Create(config));
  auto* graph = gst_pipeline_new(nullptr);
  auto* sink = gst_element_factory_make("fakesink", nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  gst_bin_add_many(GST_BIN(graph), source->element(), sink, nullptr);
  g_assert_true(gst_element_link(source->element(), sink));
  auto* mux = gst_bin_get_by_name(GST_BIN(source->element()), "mux");
  auto* left = gst_element_get_static_pad(mux, "sink_0");
  auto* right = gst_element_get_static_pad(mux, "sink_1");
  auto* batch = gst_element_get_static_pad(mux, "src");
  Generation observed{
      chapters,
      start,
      decoded_format == GST_VIDEO_FORMAT_NV12 ? NVBUF_COLOR_FORMAT_RGBA : NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709,
      0,
      {},
      left};
  // Observe arrival before the pump's data probe wakes the right camera.
  // A later data probe can run after that camera has already negotiated caps.
  gst_pad_add_probe(
      left,
      GstPadProbeType(GST_PAD_PROBE_TYPE_BLOCK | GST_PAD_PROBE_TYPE_BUFFER),
      Generation::FirstLeft,
      &observed,
      nullptr);
  gst_pad_add_probe(right, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Generation::RightEvent, &observed, nullptr);
  gst_pad_add_probe(batch, GST_PAD_PROBE_TYPE_BUFFER, Generation::Batch, &observed, nullptr);
  auto status = reader.Seek(start * kFrame);
  Check(status.ok(), status.ToString());
  auto* bus = gst_element_get_bus(graph);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  auto watcher = std::async(std::launch::async, [&] {
    auto* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    if (!message || GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
      source->pump().Interrupt();
    return message;
  });
  unsigned issued = 0;
  while (true) {
    const auto next = source->pump().PushNext(reader);
    if (!next.ok()) {
      status = next.status();
      break;
    }
    if (!*next)
      break;
    ++issued;
  }
  auto* message = watcher.get();
  if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    GError* reason{};
    gchar* debug{};
    gst_message_parse_error(message, &reason, &debug);
    g_error("Stereo mux: %s (%s)", reason->message, debug);
  }
  Check(status.ok(), status.ToString());
  g_assert_nonnull(message);
  g_assert_cmpuint(observed.pairs, ==, 8 - start);
  g_assert_cmpuint(issued, ==, observed.pairs);
  gst_element_set_state(graph, GST_STATE_NULL);
  source.reset();
  gst_message_unref(message);
  for (GstObject* object :
       {GST_OBJECT(bus), GST_OBJECT(batch), GST_OBJECT(left), GST_OBJECT(right), GST_OBJECT(mux), GST_OBJECT(graph)})
    gst_object_unref(object);
}

struct SeekEvents {
  std::mutex mutex;
  std::condition_variable changed;
  guint32 sequence = GST_SEQNUM_INVALID;
  size_t flush_starts = 0, flush_stops = 0;
  bool hold = false, blocked = false;
  std::shared_future<GstFlowReturn> mapping;
  std::vector<std::array<GstClockTime, 3>> frames;
  const unsigned long initial_surfaces = hm_dsbase_live_surfaces();

  static GstPadProbeReturn Observe(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<SeekEvents*>(data);
    std::unique_lock lock(self.mutex);
    if (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) {
      auto* frame = static_cast<NvDsFrameMeta*>(
          gst_buffer_get_nvds_batch_meta(GST_PAD_PROBE_INFO_BUFFER(info))->frame_meta_list->data);
      auto source = hm::decoded_frame_sequence(frame);
      g_assert_true(source.has_value());
      self.frames.push_back({frame->buf_pts, source->sequence, source->source_pts});
      self.blocked = self.hold;
      self.changed.notify_all();
      if (self.blocked) {
        g_assert_true(self.changed.wait_for(lock, std::chrono::seconds(5), [&] { return !self.hold; }));
        self.blocked = false;
      }
    } else {
      auto* event = GST_PAD_PROBE_INFO_EVENT(info);
      if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START) {
        if (self.sequence != GST_SEQNUM_INVALID)
          g_assert_cmpuint(gst_event_get_seqnum(event), ==, self.sequence);
        if (self.mapping.valid()) {
          g_assert_true(self.mapping.wait_for(std::chrono::seconds(1)) == std::future_status::ready);
          g_assert_cmpint(self.mapping.get(), ==, GST_FLOW_FLUSHING);
        }
        ++self.flush_starts;
        self.hold = false;
        self.changed.notify_all();
      } else if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP) {
        g_assert_cmpuint(gst_event_get_seqnum(event), ==, self.sequence);
        gboolean reset = FALSE, preserve = FALSE;
        gst_event_parse_flush_stop(event, &reset);
        g_assert_true(reset);
        g_assert_true(
            gst_structure_get_boolean(gst_event_get_structure(event), "hstream-preserve-playtracker", &preserve));
        g_assert_true(preserve);
        g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, self.initial_surfaces);
        ++self.flush_stops;
      }
    }
    return GST_PAD_PROBE_OK;
  }
};

void SeekInRetainedGraph(hm::gpu::VaStereoVideo& reader, bool destroy_playing) {
  auto* graph = gst_pipeline_new(nullptr);
  auto* sink = gst_element_factory_make("fakesink", nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  g_assert_true(gst_bin_add(GST_BIN(graph), sink));
  auto* peer = gst_element_get_static_pad(sink, "sink");
  SeekEvents observed;
  const auto probe = gst_pad_add_probe(
      peer,
      GstPadProbeType(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH | GST_PAD_PROBE_TYPE_BUFFER),
      SeekEvents::Observe,
      &observed,
      nullptr);
  const hm::program::VaStereoSourceConfig config{{{{{}, 384, 192}, {{}, 256, 128}}}, 0, 1, 1};
  auto source = Take(hm::program::VaStereoGraphSource::Create(graph, peer, config, reader, 0));
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  auto* bus = gst_element_get_bus(graph);
  // Both cameras use their first chapter for these target positions, so the
  // source-local PTS is the same whichever mux entry happens to come first.
  for (unsigned target : {0u, 2u, 1u}) {
    if (target) {
      const auto sequence = gst_util_seqnum_next();
      {
        std::lock_guard lock(observed.mutex);
        observed.sequence = sequence;
      }
      g_assert_true(gst_bus_post(bus, gst_message_new_eos(GST_OBJECT(graph))));
      g_assert_true(gst_bus_post(
          bus,
          gst_message_new_application(GST_OBJECT(sink), gst_structure_new_empty("hstream-test-retained-downstream"))));
      source->Interrupt();
      unsigned retained = 0;
      const auto status = source->Seek(target * kFrame, sequence, [&](GstMessage* message) {
        g_assert_cmpint(GST_MESSAGE_TYPE(message), !=, GST_MESSAGE_EOS);
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_APPLICATION &&
            gst_structure_has_name(gst_message_get_structure(message), "hstream-test-retained-downstream"))
          ++retained;
      });
      Check(status.ok(), status.ToString());
      g_assert_cmpuint(retained, ==, 1);
      g_assert_null(gst_bus_pop_filtered(bus, GST_MESSAGE_EOS));
    }
    {
      std::lock_guard lock(observed.mutex);
      observed.hold = true;
      observed.frames.clear();
    }
    g_assert_true(Take(source->PushNext()));
    std::unique_lock lock(observed.mutex);
    g_assert_true(observed.changed.wait_for(lock, std::chrono::seconds(5), [&] { return observed.blocked; }));
    g_assert_cmpuint(observed.frames.size(), ==, 1);
    g_assert_cmpuint(observed.frames.front()[0], ==, 0);
    g_assert_cmpuint(observed.frames.front()[1], ==, 0);
    g_assert_cmpuint(observed.frames.front()[2], ==, target * kFrame);
  }
  // Park a real mapping on the upstream side of the retained sink. FLUSH_START
  // enters the sink directly, so the source driver must wake this waiter first.
  auto* ingress = gst_pad_get_peer(peer);
  auto paced =
      hm::gst::PacedPlayback::Create(graph, ingress, {16683, 4170, 0, 64, 5 * GST_SECOND, 1, 16384, 2, GST_SECOND});
  gst_object_unref(ingress);
  g_assert_nonnull(paced.get());
  auto parked = std::async(std::launch::async, [&] {
                  GstSegment segment;
                  gst_segment_init(&segment, GST_FORMAT_TIME);
                  GstClockTime presentation;
                  return paced->PresentationTime(segment, GST_SECOND, &presentation);
                }).share();
  g_assert_true(parked.wait_for(std::chrono::milliseconds(40)) == std::future_status::timeout);
  {
    std::lock_guard lock(observed.mutex);
    observed.sequence = GST_SEQNUM_INVALID;
    observed.mapping = parked;
    g_assert_cmpuint(observed.flush_starts, ==, 2);
    g_assert_cmpuint(observed.flush_stops, ==, 2);
  }
  if (destroy_playing) {
    source.reset();
  } else {
    const auto failure = source->Seek(0, GST_SEQNUM_INVALID, [](GstMessage*) {});
    g_assert_true(absl::IsInvalidArgument(failure));
    g_assert_true(source->PushNext().status() == failure);
    source.reset();
  }
  GstState state;
  gst_element_get_state(graph, &state, nullptr, 0);
  g_assert_cmpint(state, ==, GST_STATE_NULL);
  {
    std::lock_guard lock(observed.mutex);
    observed.frames.clear();
    observed.mapping = {};
  }
  // A fresh driver on the retained graph can start without stale flushing state.
  source = Take(hm::program::VaStereoGraphSource::Create(graph, peer, config, reader, 0));
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_true(Take(source->PushNext()));
  {
    std::unique_lock lock(observed.mutex);
    g_assert_true(observed.changed.wait_for(lock, std::chrono::seconds(5), [&] { return !observed.frames.empty(); }));
    observed.sequence = gst_util_seqnum_next();
  }
  const auto failure = source->Seek(reader.duration() + kFrame, observed.sequence, [](GstMessage*) {});
  g_assert_true(absl::IsOutOfRange(failure));
  g_assert_true(source->PushNext().status() == failure);
  source.reset();
  gst_pad_remove_probe(peer, probe);
  gst_object_unref(peer);
  gst_object_unref(bus);
  gst_object_unref(graph);
}

int Run() {
  hm::program::VaStereoSourceConfig invalid{{{{{}, 384, 192}, {{}, 256, 128}}}, 0, 1, 1};
  invalid.cameras[1].display_width = 0;
  g_assert_true(absl::IsInvalidArgument(hm::program::VaStereoSourceBin::Create(invalid).status()));
  invalid.cameras[1].display_width = 256;
  invalid.converter_buffers = 0;
  g_assert_true(absl::IsInvalidArgument(hm::program::VaStereoSourceBin::Create(invalid).status()));
  hm::media::test::Directory dir;
  const auto a = dir.path / "left 1.mp4", b = dir.path / "left 2.mp4", c = dir.path / "right.mp4";
  hm::gpu::test::WriteMain10Camera(a, 384, 192, 25, 3, 96);
  hm::gpu::test::WriteMain10Camera(b, 384, 192, 25, 5, 80);
  hm::gpu::test::WriteMain10Camera(c, 256, 128, 50, 16, 120);
  char pci[32]{};
  g_assert_cmpint(hipDeviceGetPCIBusId(pci, sizeof(pci), 0), ==, hipSuccess);
  hm::gpu::VaVideoReaderConfig config{
      hm::gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      std::string("/dev/dri/by-path/pci-") + pci + "-render",
      2,
      5 * GST_SECOND,
      GST_MSECOND,
      8};
  const std::array<GQuark, 3> chapters{Uri(a), Uri(b), Uri(c)};
  for (auto format : {GST_VIDEO_FORMAT_P010_10LE, GST_VIDEO_FORMAT_NV12}) {
    config.format = format;
    auto reader = Take(hm::gpu::VaStereoVideo::Create({{config, config}, {{{a, b}, {c}}}, {0, 0}}, {}));
    for (unsigned start : {0u, 3u, 1u}) {
      const auto live = hm_dsbase_live_surfaces(), copies = hm_dsbase_descriptor_copies(),
                 discarded = hm_dsbase_pool_discards();
      RunGeneration(*reader, chapters, start, format);
      g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, live);
      g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
      g_assert_cmpuint(hm_dsbase_pool_discards(), ==, discarded);
    }
    SeekInRetainedGraph(*reader, format == GST_VIDEO_FORMAT_NV12);
  }
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  g_assert_cmpint(argc, ==, 2);
  GError* error{};
  auto* plugin = gst_plugin_load_file(argv[1], &error);
  g_assert_no_error(error);
  g_assert_nonnull(plugin);
  try {
    const int result = hm::gpu::va_import_testing::UnderEachMode(Run);
    gst_object_unref(plugin);
    return result;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
