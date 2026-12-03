// Source and stitched 8K workloads from docs/reference-run.md. reference_run.py samples
// VRAM outside this process. Progress counts actual downstream stereo batches.
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <array>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <string_view>

#include <gst/video/video.h>
#include "VaStereoReference.h"
#include "absl/cleanup/cleanup.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/program/VaStereoGraphSource.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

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
  unsigned received = 0, delivered = 0, generation_start = 0;
  unsigned target_seconds = 60;
  unsigned long baseline_surfaces = hm_dsbase_live_surfaces();
  VaStereoGraphSource* source = nullptr;
  bool failed = false;
  bool program = false;
  unsigned panoramas = 0, program_goal = 0;

  std::string hugin_generation;
  void* output_allocation = nullptr;

  void Report() {
    ++delivered;
    if (delivered == 1 || delivered % 30 == 0 || delivered == program_goal)
      std::cout << "HSTREAM_PROGRESS processed_ns=" << gst_util_uint64_scale(delivered, GST_SECOND * kRateD, kRateN)
                << std::endl;
    changed.notify_one();
  }

  static GstPadProbeReturn Panorama(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Progress*>(data);
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    const auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
    const auto* frame = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpuint(frame->source_id, ==, 0);
    g_assert_cmpuint(frame->batch_id, ==, 0);
    const auto pair = hm::stitching_frame_pair(frame);
    g_assert_true(pair.has_value());
    const auto index = self.panoramas++ - self.generation_start;
    const auto elapsed = gst_util_uint64_scale(index, GST_SECOND * kRateD, kRateN);
    g_assert_cmpuint(frame->frame_num, ==, index);
    g_assert_cmpuint(pair->timeline_pts, ==, frame->buf_pts);
    // Before demux the batch's outer GstBuffer may have no PTS. The frame owns its clock.
    const auto pts = frame->buf_pts;
    g_assert_cmpuint(
        pts > elapsed ? pts - elapsed : elapsed - pts, <=, gst_util_uint64_scale_ceil(1, GST_SECOND, kRateN));
    for (const auto* camera : {&pair->left, &pair->right}) {
      g_assert_cmpuint(camera->source_id, ==, camera == &pair->left ? 0 : 1);
      g_assert_cmpuint(camera->source_uri, ==, self.chapters[camera->source_id]);
      g_assert_cmpuint(camera->sequence, ==, index);
      const auto expected = self.first_physical[camera->source_id] + elapsed;
      const auto delta = camera->source_pts > expected ? camera->source_pts - expected : expected - camera->source_pts;
      g_assert_cmpuint(delta, <=, gst_util_uint64_scale_ceil(1, GST_SECOND, kRateN));
    }
    const auto* generation = hm::stitching::find_stitched_output_generation_meta(frame);
    g_assert_nonnull(generation);
    g_assert_cmpstr(generation->hugin_generation().c_str(), ==, self.hugin_generation.c_str());
    g_assert_false(generation->generation().empty());
    GstMapInfo descriptor = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &descriptor, GST_MAP_READ));
    g_assert_cmpuint(descriptor.size, ==, sizeof(NvBufSurface));
    const auto* surface = reinterpret_cast<const NvBufSurface*>(descriptor.data);
    g_assert_nonnull(surface->surfaceList);
    g_assert_cmpint(surface->memType, ==, NVBUF_MEM_CUDA_DEVICE);
    g_assert_cmpuint(surface->numFilled, ==, 1);
    g_assert_cmpuint(surface->batchSize, >=, surface->numFilled);
    g_assert_cmpuint(frame->batch_id, <, surface->numFilled);
    const auto& packed = surface->surfaceList[frame->batch_id];
    g_assert_cmpint(packed.colorFormat, ==, NVBUF_COLOR_FORMAT_RGBA);
    g_assert_cmpint(packed.layout, ==, NVBUF_LAYOUT_PITCH);
    g_assert_cmpuint(packed.width, ==, 12348);
    g_assert_cmpuint(packed.height, ==, 3258);
    g_assert_cmpuint(packed.pitch, >=, packed.width * 4);
    g_assert_nonnull(packed.dataPtr);
    if (!self.output_allocation)
      self.output_allocation = packed.dataPtr;
    g_assert_true(self.output_allocation == packed.dataPtr);
    gst_buffer_unmap(buffer, &descriptor);
    if (!self.program)
      self.Report();
    return GST_PAD_PROBE_OK;
  }

  static GstPadProbeReturn ProgramOutput(GstPad* pad, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Progress*>(data);
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    const auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
    const auto* frame = static_cast<const NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpuint(frame->batch_id, ==, 0);
    g_assert_cmpuint(frame->frame_num, ==, self.delivered);
    g_assert_cmpuint(GST_BUFFER_PTS(buffer), ==, frame->buf_pts);
    if (!self.delivered) {
      auto* caps = gst_pad_get_current_caps(pad);
      GstVideoInfo video{};
      g_assert_true(caps && gst_video_info_from_caps(&video, caps));
      g_assert_cmpint(GST_VIDEO_INFO_FORMAT(&video), ==, GST_VIDEO_FORMAT_RGBA);
      g_assert_cmpint(video.width, ==, 3840);
      g_assert_cmpint(video.height, ==, 2160);
      gst_caps_unref(caps);
    }
    self.Report();
    return GST_PAD_PROBE_OK;
  }

  static GstPadProbeReturn Observe(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Progress*>(data);
    if (!(GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER)) {
      if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_FLUSH_STOP)
        g_assert_cmpuint(
            hm_dsbase_live_surfaces(), ==, self.baseline_surfaces + (self.hugin_generation.empty() ? 0 : 1));
      return GST_PAD_PROBE_OK;
    }
    std::lock_guard lock(self.mutex);
    auto* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
    const auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 2);
    const auto index = self.received++ - self.generation_start;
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
    if (self.hugin_generation.empty())
      self.Report();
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

using Factory = std::unique_ptr<GstElementFactory, decltype(&gst_object_unref)>;
Factory LoadFactory(const char* path, const char* name) {
  Factory factory(nullptr, gst_object_unref);
  GError* error = nullptr;
  GstPlugin* plugin = gst_plugin_load_file(path, &error);
  if (!plugin) {
    std::cerr << "Cannot load " << path << ": " << (error ? error->message : "unknown error") << '\n';
    g_clear_error(&error);
    return factory;
  }
  factory.reset(gst_element_factory_find(name));
  GstPlugin* owner = factory ? gst_plugin_feature_get_plugin(GST_PLUGIN_FEATURE(factory.get())) : nullptr;
  // A registry may already contain another element with the requested name.
  std::error_code ec;
  const char* filename = gst_plugin_get_filename(plugin);
  if (!owner) {
    std::cerr << "No active provider for the " << name << " factory\n";
    factory.reset();
  } else if (owner != plugin || !filename || !std::filesystem::equivalent(path, filename, ec)) {
    std::cerr << path << " does not provide the active " << name << " factory\n";
    factory.reset();
  }
  if (owner)
    gst_object_unref(owner);
  gst_object_unref(plugin);
  return factory;
}

int Run(
    const std::filesystem::path& game,
    bool seek,
    GstElementFactory* stitcher_factory,
    const char* application,
    const char* output_dir,
    unsigned program_pairs,
    hm::program::StereoReferenceFactory make_program) {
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
  std::unique_ptr<hm::program::StereoReferenceOutput> program;
  auto* sink = application ? nullptr : gst_element_factory_make("fakesink", nullptr);
  if (sink) {
    g_object_set(sink, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
    g_assert_true(gst_bin_add(GST_BIN(graph), sink));
  }

  auto observer = std::make_shared<Progress>();
  auto& progress = *observer;
  auto* entry = sink;
  if (stitcher_factory) {
    auto calibration = hm::stitching::lock_stitching_artifacts_for_load(game.string(), 0);
    if (!calibration.ok() || !calibration->artifact_lock || calibration->generation_id.empty()) {
      std::cerr << "Could not load the reference game's saved calibration: " << calibration.status() << '\n';
      return 1;
    }
    progress.hugin_generation = calibration->generation_id;
    entry = gst_element_factory_create(stitcher_factory, nullptr);
    g_assert_nonnull(entry);
    g_object_set(
        entry,
        "plugin-type",
        "hmstitcher",
        "config-file",
        game.c_str(),
        "num-output-buffers",
        1u,
        "output-pool-extra-buffers",
        0u,
        "plugin-private-config",
        "one-pass-mode=0;emit-frame-pair-meta=1;blend-mode=laplacian;compact-workspace=1;"
        "fused-rgb10-remap=1;high-bit-depth=1",
        nullptr);
    g_assert_true(gst_bin_add(GST_BIN(graph), entry));
    if (application) {
      progress.program = true;
      progress.program_goal = program_pairs;
      program = make_program(graph, entry, game, application, output_dir, 60 * GST_SECOND);
      sink = program->handoff();
    } else {
      g_assert_true(gst_element_link(entry, sink));
    }
  }
  auto* output = gst_element_get_static_pad(sink, "sink");
  auto free_output = absl::MakeCleanup([&] { gst_object_unref(output); });
  auto* stitched = stitcher_factory ? gst_element_get_static_pad(entry, "src") : nullptr;
  const auto panorama = stitcher_factory
      ? gst_pad_add_probe(stitched, GST_PAD_PROBE_TYPE_BUFFER, Progress::Panorama, &progress, nullptr)
      : 0;
  auto remove_panorama = absl::MakeCleanup([&] {
    if (panorama) {
      gst_pad_remove_probe(stitched, panorama);
      gst_object_unref(stitched);
    }
  });
  if (program)
    gst_pad_add_probe(output, GST_PAD_PROBE_TYPE_BUFFER, Progress::ProgramOutput, &progress, nullptr);
  auto* pad = gst_element_get_static_pad(entry, "sink");
  auto free_pad = absl::MakeCleanup([&] { gst_object_unref(pad); });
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
  auto fail_run = absl::MakeCleanup([&] {
    if (program)
      program->MarkTelemetry(false);
  });
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  const auto copies = hm_dsbase_descriptor_copies();
  const unsigned per_segment = program ? program_pairs : kPairs;
  for (auto seconds : {60u, 90u, 30u}) {
    unsigned goal;
    {
      std::lock_guard lock(progress.mutex);
      goal = progress.delivered + per_segment;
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
    for (unsigned i = 0; i < per_segment; ++i) {
      const auto issued = (*source)->PushNext();
      if (!issued.ok() || !*issued) {
        std::cerr << "Unexpected end of the stereo source: " << issued.status() << '\n';
        return 1;
      }
    }
    std::unique_lock lock(progress.mutex);
    if (!progress.changed.wait_for(
            lock, std::chrono::seconds(30), [&] { return progress.failed || progress.delivered == goal; }) ||
        progress.failed)
      throw std::runtime_error("Stereo graph failed or timed out waiting for the requested frames");
    if (program)
      break;
  }
  if (program) {
    if (!gst_element_send_event(graph, gst_event_new_eos()))
      throw std::runtime_error("Program graph refused end of stream");
    auto* message =
        gst_bus_timed_pop_filtered(bus, 60 * GST_SECOND, GstMessageType(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
    if (!message)
      throw std::runtime_error("Program graph timed out draining the requested frames");
    const bool eos = GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS;
    gst_message_unref(message);
    if (!eos) {
      return 1;
    }
    program->CheckArchive(program_pairs);
    program->MarkTelemetry(true);
  }
  std::move(fail_run).Cancel();
  std::move(stop).Invoke();
  if (program) {
    GstState state;
    if (gst_element_get_state(graph, &state, nullptr, 10 * GST_SECOND) == GST_STATE_CHANGE_FAILURE ||
        state != GST_STATE_NULL)
      throw std::runtime_error("Program graph did not finish shutting down");
    program->FinalizeTelemetry();
  }

  std::move(remove_probe).Invoke();
  std::move(remove_panorama).Invoke();
  std::move(free_pad).Invoke();
  std::move(free_output).Invoke();
  // The retained stitcher keeps its single output slot through NULL for
  // post-stop inspection. Release the actual element before counting leaks.
  std::move(free_graph).Invoke();
  g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, progress.baseline_surfaces);
  g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
  return 0;
}
} // namespace

int hm::program::RunVaStereoReference(int argc, char** argv, StereoReferenceFactory make_program) {
  gst_init(&argc, &argv);
  if (make_program) {
    if (argc != 7) {
      std::cerr
          << "Usage: va_program_reference CONVERTER_SO REFERENCE_GAME STITCHER_SO APP_YAML NEW_OUTPUT_DIR FRAMES\n";
      return 2;
    }
  } else if (
      (argc != 4 && argc != 5) || (std::string_view(argv[3]) != "continuous" && std::string_view(argv[3]) != "seek")) {
    std::cerr << "Usage: va_stereo_seek_reference CONVERTER_SO REFERENCE_GAME continuous|seek [STITCHER_SO]\n";
    return 2;
  }
  auto converter = LoadFactory(argv[1], "dsxvideoconvert");
  if (!converter)
    return 1;
  Factory stitcher(nullptr, gst_object_unref);
  if (argc == 5 || make_program) {
    const auto* plugin = make_program ? argv[3] : argv[4];
    stitcher = LoadFactory(plugin, "hmstitcher");
    if (!stitcher || (make_program && (!LoadFactory(plugin, "vpplaytracker") || !LoadFactory(plugin, "playcropper"))))
      return 1;
  }
  unsigned pairs = 0;
  if (make_program) {
    const std::string_view text = argv[6];
    auto parsed = std::from_chars(text.data(), text.data() + text.size(), pairs);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !pairs)
      return 2;
  }
  try {
    return Run(
        argv[2],
        std::string_view(argv[3]) == "seek",
        stitcher.get(),
        make_program ? argv[4] : nullptr,
        make_program ? argv[5] : nullptr,
        pairs,
        make_program);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
