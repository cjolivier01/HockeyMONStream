// Source-only 8K workload from docs/reference-run.md. reference_run.py samples
// VRAM outside this process. Progress counts actual downstream stereo batches.
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <array>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <string_view>

#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"

namespace {
constexpr unsigned kPairs = 120, kWidth = 7680, kHeight = 4320;
constexpr unsigned kRateN = 60000, kRateD = 1001;
using hm::program::VaStereoGraphSource;

void CheckPackedEntries(GstBuffer* buffer, const NvDsBatchMeta& batch) {
  GstMapInfo descriptor = GST_MAP_INFO_INIT;
  g_assert_true(gst_buffer_map(buffer, &descriptor, GST_MAP_READ));
  g_assert_cmpuint(descriptor.size, ==, sizeof(NvBufSurface));
  const auto* surface = reinterpret_cast<const NvBufSurface*>(descriptor.data);
  g_assert_nonnull(surface->surfaceList);
  g_assert_cmpint(surface->memType, ==, NVBUF_MEM_CUDA_DEVICE);
  g_assert_cmpuint(surface->numFilled, ==, 2);
  g_assert_cmpuint(surface->batchSize, >=, surface->numFilled);
  std::array<void*, 2> allocations{};
  for (auto* node = batch.frame_meta_list; node; node = node->next) {
    const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
    g_assert_cmpuint(frame->batch_id, <, surface->numFilled);
    g_assert_null(allocations[frame->batch_id]);
    const auto& entry = surface->surfaceList[frame->batch_id];
    g_assert_true(
        entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709 ||
        entry.colorFormat == NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_2020);
    g_assert_cmpint(entry.layout, ==, NVBUF_LAYOUT_PITCH);
    g_assert_cmpuint(entry.width, ==, kWidth);
    g_assert_cmpuint(entry.height, ==, kHeight);
    g_assert_cmpuint(entry.pitch, >=, kWidth * 4);
    g_assert_nonnull(entry.dataPtr);
    allocations[frame->batch_id] = entry.dataPtr;
  }
  g_assert_nonnull(allocations[0]);
  g_assert_nonnull(allocations[1]);
  g_assert_true(allocations[0] != allocations[1]);
  gst_buffer_unmap(buffer, &descriptor);
}

struct Progress {
  std::array<GQuark, 2> chapters{};
  std::array<GstClockTime, 2> first_physical{};
  std::mutex mutex;
  std::condition_variable changed;
  unsigned delivered = 0, generation_start = 0;
  unsigned target_seconds = 60;
  unsigned long baseline_surfaces = hm_dsbase_live_surfaces();
  VaStereoGraphSource* source = nullptr;
  bool failed = false;

  static GstPadProbeReturn Observe(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Progress*>(data);
    if (!(GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)) {
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_FLUSH_STOP)
        g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, self.baseline_surfaces);
      return GST_PAD_PROBE_OK;
    }
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    const auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 2);
    const auto index = self.delivered - self.generation_start;
    if (index == 0)
      CheckPackedEntries(buffer, *batch);
    std::array<bool, 2> seen{};
    for (auto* node = batch->frame_meta_list; node; node = node->next) {
      const auto* frame = static_cast<const NvDsFrameMeta*>(node->data);
      auto provenance = hm::decoded_frame_sequence(frame);
      g_assert_true(provenance.has_value());
      g_assert_cmpuint(frame->source_id, <, seen.size());
      g_assert_false(seen[frame->source_id]);
      seen[frame->source_id] = true;
      g_assert_cmpuint(provenance->source_id, ==, frame->source_id);
      g_assert_cmpuint(provenance->source_uri, ==, self.chapters[frame->source_id]);
      g_assert_cmpuint(frame->source_frame_width, ==, kWidth);
      g_assert_cmpuint(frame->source_frame_height, ==, kHeight);
      g_assert_cmpuint(frame->frame_num, ==, index);
      g_assert_cmpuint(provenance->sequence, ==, index);
      g_assert_true(GST_CLOCK_TIME_IS_VALID(provenance->source_pts));
      if (index == 0) {
        g_assert_cmpuint(frame->buf_pts, ==, 0);
        self.first_physical[frame->source_id] = provenance->source_pts;
        // Camera zero has the frozen 1.062687-frame source offset. Allow for
        // that offset, the frame planner's rounding and MP4 track time scale.
        const auto expected = self.target_seconds * GST_SECOND;
        const auto delta =
            provenance->source_pts > expected ? provenance->source_pts - expected : expected - provenance->source_pts;
        g_assert_cmpuint(delta, <, 3 * gst_util_uint64_scale_ceil(GST_SECOND, kRateD, kRateN));
      }
      const auto first = self.first_physical[frame->source_id];
      g_assert_cmpuint(provenance->source_pts, >=, first);
      const auto elapsed = gst_util_uint64_scale(index, GST_SECOND * kRateD, kRateN);
      // The frozen camera tracks use a 60 kHz MP4 timescale.
      for (auto clock : {provenance->source_pts - first, frame->buf_pts}) {
        const auto difference = clock > elapsed ? clock - elapsed : elapsed - clock;
        g_assert_cmpuint(difference, <=, gst_util_uint64_scale_ceil(1, GST_SECOND, kRateN));
      }
    }
    g_assert_true(seen[0] && seen[1]);
    ++self.delivered;
    if (self.delivered == 1 || self.delivered % 30 == 0)
      std::cout << "HSTREAM_PROGRESS processed_ns="
                << gst_util_uint64_scale(self.delivered, GST_SECOND * kRateD, kRateN) << std::endl;
    self.changed.notify_one();
    return GST_PAD_PROBE_OK;
  }

  static GstBusSyncReply OnMessage(GstBus*, GstMessage* message, gpointer data) {
    if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
      auto& self = **static_cast<const std::shared_ptr<Progress>*>(data);
      GError* error = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_error(message, &error, &debug);
      std::cerr << (error ? error->message : "Graph error") << ": " << (debug ? debug : "") << '\n';
      g_clear_error(&error);
      g_free(debug);
      std::lock_guard lock(self.mutex);
      self.failed = true;
      if (self.source)
        self.source->Interrupt();
      self.changed.notify_one();
    }
    return GST_BUS_PASS;
  }
};

int Run(const std::filesystem::path& game, bool seek) {
  const auto mode = hm::gpu::SetVaImportMode(hm::gpu::VaImportMode::kKept);
  if (!mode.ok()) {
    std::cerr << mode << '\n';
    return 1;
  }
  char pci[32]{};
  g_assert_cmpint(hipDeviceGetPCIBusId(pci, sizeof(pci), 0), ==, hipSuccess);
  const hm::gpu::VaVideoReaderConfig decode{
      hm::gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      std::string("/dev/dri/by-path/pci-") + pci + "-render",
      2,
      30 * GST_SECOND,
      10 * GST_MSECOND,
      8};
  const std::array chapters{game / "GX010107.MP4", game / "GX010106.MP4"};
  auto reader =
      hm::gpu::VaStereoVideo::Create({{decode, decode}, {{{chapters[0]}, {chapters[1]}}}, {1.062687, 0.0}}, {});
  if (!reader.ok()) {
    std::cerr << reader.status() << '\n';
    return 1;
  }
  auto* graph = gst_pipeline_new(nullptr);
  auto free_graph = absl::MakeCleanup([&] { gst_object_unref(graph); });
  auto* sink = gst_element_factory_make("fakesink", nullptr);
  g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  g_assert_true(gst_bin_add(GST_BIN(graph), sink));
  auto* pad = gst_element_get_static_pad(sink, "sink");
  auto free_pad = absl::MakeCleanup([&] { gst_object_unref(pad); });
  auto observer = std::make_shared<Progress>();
  auto& progress = *observer;
  for (size_t camera = 0; camera < chapters.size(); ++camera) {
    gchar* uri = gst_filename_to_uri(chapters[camera].c_str(), nullptr);
    g_assert_nonnull(uri);
    progress.chapters[camera] = g_quark_from_string(uri);
    g_free(uri);
  }
  const auto probe = gst_pad_add_probe(
      pad,
      GstPadProbeType(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
      Progress::Observe,
      &progress,
      nullptr);
  auto remove_probe = absl::MakeCleanup([&] { gst_pad_remove_probe(pad, probe); });
  const hm::program::VaStereoSourceConfig config{{{{{}, kWidth, kHeight}, {{}, kWidth, kHeight}}}, 0, 1, 1};
  auto source = VaStereoGraphSource::Create(graph, pad, config, **reader, 60 * GST_SECOND);
  if (!source.ok()) {
    std::cerr << source.status() << '\n';
    return 1;
  }
  progress.source = source->get();
  auto* bus = gst_element_get_bus(graph);
  // An error may already be in the synchronous callback when teardown
  // removes the handler. Its registration keeps the observer alive.
  gst_bus_set_sync_handler(bus, Progress::OnMessage, new std::shared_ptr<Progress>(observer), [](gpointer data) {
    delete static_cast<std::shared_ptr<Progress>*>(data);
  });
  auto stop = absl::MakeCleanup([&] {
    {
      std::lock_guard lock(progress.mutex);
      progress.source = nullptr;
    }
    gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
    source->reset();
    gst_object_unref(bus);
  });
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  const auto copies = hm_dsbase_descriptor_copies();
  for (auto seconds : {60u, 90u, 30u}) {
    unsigned goal;
    {
      std::lock_guard lock(progress.mutex);
      goal = progress.delivered + kPairs;
      if (seek) {
        progress.generation_start = progress.delivered;
        progress.target_seconds = seconds;
      }
    }
    if (seek && seconds != 60) {
      const auto status = (*source)->Seek(seconds * GST_SECOND, gst_util_seqnum_next(), [](GstMessage*) {});
      if (!status.ok()) {
        std::cerr << status << '\n';
        return 1;
      }
    }
    for (unsigned i = 0; i < kPairs; ++i) {
      const auto issued = (*source)->PushNext();
      if (!issued.ok() || !*issued) {
        std::cerr << "Unexpected end of the stereo source: " << issued.status() << '\n';
        return 1;
      }
    }
    std::unique_lock lock(progress.mutex);
    g_assert_true(progress.changed.wait_for(
        lock, std::chrono::seconds(30), [&] { return progress.failed || progress.delivered == goal; }));
    g_assert_false(progress.failed);
  }
  std::move(stop).Invoke();
  g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, progress.baseline_surfaces);
  g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  if (argc != 4 || (std::string_view(argv[3]) != "continuous" && std::string_view(argv[3]) != "seek")) {
    std::cerr << "Usage: va_stereo_seek_reference CONVERTER_SO REFERENCE_GAME continuous|seek\n";
    return 2;
  }
  GError* error = nullptr;
  auto* plugin = gst_plugin_load_file(argv[1], &error);
  g_assert_no_error(error);
  g_assert_nonnull(plugin);
  const int result = Run(argv[2], std::string_view(argv[3]) == "seek");
  gst_object_unref(plugin);
  return result;
}
