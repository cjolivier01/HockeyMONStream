#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <future>

#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoSourcePump.h"
#include "hstream/src/libs/media/TestMp4.h"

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
  unsigned pairs = 0;
  std::array<void*, 2> storage{};
  GstPad* left;
  std::atomic<bool> left_buffer{false}, right_caps{false};

  static GstPadProbeReturn FirstLeft(GstPad*, GstPadProbeInfo*, gpointer data) {
    static_cast<Generation*>(data)->left_buffer = true;
    return GST_PAD_PROBE_OK;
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

void RunGeneration(hm::gpu::VaStereoVideo& reader, const std::array<GQuark, 3>& chapters, unsigned start) {
  GError* error{};
  auto* graph = gst_parse_launch(
      "appsrc name=left ! dsxvideoconvert output-buffers=1 ! mux.sink_0 "
      "appsrc name=right ! dsxvideoconvert output-buffers=1 ! mux.sink_1 "
      "hstreamlosslessmux name=mux batch-size=2 sync-inputs=false ! fakesink sync=false enable-last-sample=false",
      &error);
  g_assert_no_error(error);
  auto* mux = gst_bin_get_by_name(GST_BIN(graph), "mux");
  std::array<GstElement*, 2> sources{
      gst_bin_get_by_name(GST_BIN(graph), "left"), gst_bin_get_by_name(GST_BIN(graph), "right")};
  auto* left = gst_element_get_static_pad(mux, "sink_0");
  auto* right = gst_element_get_static_pad(mux, "sink_1");
  auto* batch = gst_element_get_static_pad(mux, "src");
  Generation observed{chapters, start, 0, {}, left};
  gst_pad_add_probe(left, GST_PAD_PROBE_TYPE_BUFFER, Generation::FirstLeft, &observed, nullptr);
  gst_pad_add_probe(right, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, Generation::RightEvent, &observed, nullptr);
  gst_pad_add_probe(batch, GST_PAD_PROBE_TYPE_BUFFER, Generation::Batch, &observed, nullptr);
  std::array<hm::gpu::VaCameraSourceInput, 2> inputs{
      hm::gpu::VaCameraSourceInput(0, {}, 384, 192), hm::gpu::VaCameraSourceInput(1, {}, 256, 128)};
  auto pump = Take(hm::gpu::VaStereoSourcePump::Create(sources, left, std::move(inputs), 1));
  auto status = reader.Seek(start * kFrame);
  Check(status.ok(), status.ToString());
  auto* bus = gst_element_get_bus(graph);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  auto watcher = std::async(std::launch::async, [&] {
    auto* message =
        gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    if (!message || GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR)
      pump->Interrupt();
    return message;
  });
  unsigned issued = 0;
  while (true) {
    const auto next = pump->PushNext(reader);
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
  pump.reset();
  gst_message_unref(message);
  for (GstObject* object :
       {GST_OBJECT(bus),
        GST_OBJECT(batch),
        GST_OBJECT(left),
        GST_OBJECT(right),
        GST_OBJECT(mux),
        GST_OBJECT(sources[0]),
        GST_OBJECT(sources[1]),
        GST_OBJECT(graph)})
    gst_object_unref(object);
}

int Run() {
  hm::media::test::Directory dir;
  const auto a = dir.path / "left 1.mp4", b = dir.path / "left 2.mp4", c = dir.path / "right.mp4";
  hm::gpu::test::WriteMain10Camera(a, 384, 192, 25, 3, 96);
  hm::gpu::test::WriteMain10Camera(b, 384, 192, 25, 5, 80);
  hm::gpu::test::WriteMain10Camera(c, 256, 128, 50, 16, 120);
  char pci[32]{};
  g_assert_cmpint(hipDeviceGetPCIBusId(pci, sizeof(pci), 0), ==, hipSuccess);
  const hm::gpu::VaVideoReaderConfig config{
      hm::gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      std::string("/dev/dri/by-path/pci-") + pci + "-render",
      2,
      5 * GST_SECOND,
      GST_MSECOND,
      8};
  auto reader = Take(hm::gpu::VaStereoVideo::Create({{config, config}, {{{a, b}, {c}}}, {0, 0}}, {}));
  const std::array<GQuark, 3> chapters{Uri(a), Uri(b), Uri(c)};
  for (unsigned start : {0u, 3u, 1u}) {
    const auto live = hm_dsbase_live_surfaces(), copies = hm_dsbase_descriptor_copies(),
               discarded = hm_dsbase_pool_discards();
    RunGeneration(*reader, chapters, start);
    g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, live);
    g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
    g_assert_cmpuint(hm_dsbase_pool_discards(), ==, discarded);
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
  g_assert_true(register_hstream_lossless_nvstreammux());
  try {
    const int result = hm::gpu::va_import_testing::UnderEachMode(Run);
    gst_object_unref(plugin);
    return result;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
