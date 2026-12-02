#include <fcntl.h>
#include <gst/app/gstappsrc.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>

#include <future>

#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/dsbase/PoolCounters.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraSourceInput.h"
#include "hstream/src/libs/gpu/vaapi/VaCameraTestFile.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaVideoPlaylist.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/program/VaStitchedArchiveBranch.h"

namespace {
using hm::media::test::Check;
using namespace hm::program;
constexpr unsigned kFrames = 8;
constexpr GstClockTime kDuration = 40 * GST_MSECOND;

template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}

hm::gpu::VaVideoReaderConfig ReaderConfig() {
  char pci[32]{};
  Check(hipDeviceGetPCIBusId(pci, sizeof(pci), 0) == hipSuccess, "Missing HIP test GPU");
  return {
      hm::gpu::VaVideoCodec::kHevc,
      GST_VIDEO_FORMAT_P010_10LE,
      std::string("/dev/dri/by-path/pci-") + pci + "-render",
      2,
      5 * GST_SECOND,
      GST_MSECOND,
      2};
}

void CheckColor(const GstVideoColorimetry& color, bool packed) {
  g_assert_cmpint(color.matrix, ==, packed ? GST_VIDEO_COLOR_MATRIX_RGB : GST_VIDEO_COLOR_MATRIX_BT2020);
  g_assert_cmpint(color.range, ==, packed ? GST_VIDEO_COLOR_RANGE_0_255 : GST_VIDEO_COLOR_RANGE_16_235);
  g_assert_cmpint(color.primaries, ==, GST_VIDEO_COLOR_PRIMARIES_BT2020);
  g_assert_cmpint(color.transfer, ==, GST_VIDEO_TRANSFER_BT2020_10);
}

// One independent, backpressured source per camera. Each reader and its linear
// DMA-BUF samples stay on that camera's owner thread.
void PushCamera(GstElement* input, const std::filesystem::path& recording) {
  auto reader = Take(hm::gpu::VaVideoPlaylist::Create(ReaderConfig(), {recording}, {}));
  const auto positioned = reader->SeekFrame(0);
  Check(positioned.ok(), positioned.ToString());
  hm::gpu::VaCameraSourceInput source(0, {}, reader->video_info().displayWidth(), reader->video_info().displayHeight());
  unsigned n = 0;
  while (auto frame = Take(reader->Read())) {
    CheckColor(frame->info.colorimetry, false);
    Check(frame->time == n * kDuration, "Decoded file clock");
    auto sample = Take(source.Prepare(*frame, n, frame->time, frame->duration));
    Check(gst_app_src_push_sample(GST_APP_SRC(input), sample.get()) == GST_FLOW_OK, "Push camera sample");
    ++n;
  }
  Check(n == kFrames, "Camera decode frame count");
  Check(gst_app_src_end_of_stream(GST_APP_SRC(input)) == GST_FLOW_OK, "Camera EOS");
}

struct Probe {
  unsigned frames = 0;
  void* device_storage = nullptr;
  bool mux;
  GQuark source_uri;
  static GstPadProbeReturn Observe(GstPad*, GstPadProbeInfo* item, gpointer ptr) {
    auto& self = *static_cast<Probe*>(ptr);
    GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(item);
    auto* batch = gst_buffer_get_nvds_batch_meta(buffer);
    g_assert_nonnull(batch);
    g_assert_cmpuint(batch->num_frames_in_batch, ==, 1);
    auto* frame = static_cast<NvDsFrameMeta*>(batch->frame_meta_list->data);
    g_assert_cmpuint(frame->buf_pts, ==, self.frames * kDuration);
    g_assert_cmpuint(frame->source_id, ==, 0);
    const auto sequence = self.mux ? hm::decoded_frame_sequence(frame) : hm::decoded_frame_sequence(buffer);
    g_assert_true(sequence.has_value());
    g_assert_cmpuint(sequence->source_id, ==, 0);
    g_assert_cmpuint(sequence->sequence, ==, self.frames);
    g_assert_cmpuint(sequence->source_pts, ==, self.frames * kDuration);
    g_assert_cmpuint(sequence->source_uri, ==, self.source_uri);
    std::optional<GstVideoColorimetry> color;
    if (self.mux) {
      for (auto* p = frame->frame_user_meta_list; p; p = p->next) {
        const auto* user = static_cast<const NvDsUserMeta*>(p->data);
        if (user->base_meta.meta_type == static_cast<NvDsMetaType>(NVDS_BUFFER_GST_AS_FRAME_USER_META)) {
          const auto result = hm::packed_frame_color(static_cast<GstBuffer*>(user->user_meta_data));
          if (result) {
            g_assert_false(color.has_value());
            color = result;
          }
        }
      }
    } else {
      color = hm::packed_frame_color(buffer);
    }
    g_assert_true(color.has_value());
    CheckColor(*color, true);
    GstMapInfo map = GST_MAP_INFO_INIT;
    g_assert_true(gst_buffer_map(buffer, &map, GST_MAP_READ));
    g_assert_cmpuint(map.size, ==, sizeof(NvBufSurface)); // Map the descriptor, never the pixels.
    const auto* surface = reinterpret_cast<const NvBufSurface*>(map.data);
    g_assert_cmpuint(surface->numFilled, ==, 1);
    const auto& entry = surface->surfaceList[0];
    g_assert_cmpint(entry.colorFormat, ==, NVBUF_COLOR_FORMAT_RGBA_10_10_10_2_709);
    if (!self.frames)
      self.device_storage = entry.dataPtr;
    g_assert_nonnull(self.device_storage);
    g_assert_true(entry.dataPtr == self.device_storage);
    gst_buffer_unmap(buffer, &map);
    ++self.frames;
    return GST_PAD_PROBE_OK;
  }
};

void CameraToArchive(const std::filesystem::path& recording, const std::filesystem::path& archive, bool stitched) {
  GError* parse_error = nullptr;
  GstElement* graph = gst_parse_launch(
      "appsrc name=camera format=time block=true max-buffers=1 ! dsxvideoconvert output-buffers=1 ! mux.sink_0 "
      "hstreamlosslessmux name=mux batch-size=1 sync-inputs=false ! tee name=panorama "
      "panorama. ! queue max-size-buffers=1 ! hstreambatchdemux name=demux",
      &parse_error);
  g_assert_no_error(parse_error);
  // The other tee branch retains its unmodified, full-sized picture.
  GstElement* handoff = stitched ? gst_element_factory_make("fakesink", nullptr) : NewProgramHandoffSink(24);
  if (stitched)
    g_object_set(handoff, "sync", FALSE, "enable-last-sample", FALSE, nullptr);
  g_assert_true(gst_bin_add(GST_BIN(graph), handoff));
  auto* input = gst_bin_get_by_name(GST_BIN(graph), "camera");
  auto* mux = gst_bin_get_by_name(GST_BIN(graph), "mux");
  auto* demux = gst_bin_get_by_name(GST_BIN(graph), "demux");
  GstPad* output = gst_element_request_pad_simple(demux, "src_0");
  GstPad* sink = gst_element_get_static_pad(handoff, "sink");
  GstPad* batch = gst_element_get_static_pad(mux, "src");
  g_assert_cmpint(gst_pad_link(output, sink), ==, GST_PAD_LINK_OK);
  gchar* uri = gst_filename_to_uri(recording.c_str(), nullptr);
  Check(uri, "Cannot form source URI");
  const GQuark chapter = g_quark_from_string(uri);
  g_free(uri);
  Probe batched{0, nullptr, true, chapter}, unbatched{0, nullptr, false, chapter};
  gst_pad_add_probe(batch, GST_PAD_PROBE_TYPE_BUFFER, Probe::Observe, &batched, nullptr);
  gst_pad_add_probe(output, GST_PAD_PROBE_TYPE_BUFFER, Probe::Observe, &unbatched, nullptr);

  GstVideoInfo info{};
  g_assert_true(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_P010_10LE, 384, 192));
  info.fps_n = 25;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  info.colorimetry = {
      GST_VIDEO_COLOR_RANGE_16_235,
      GST_VIDEO_COLOR_MATRIX_BT2020,
      GST_VIDEO_TRANSFER_BT2020_10,
      GST_VIDEO_COLOR_PRIMARIES_BT2020};
  int fd = open(archive.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
  Check(fd >= 0, "Open exclusive archive FD");
  VaProgramSinkConfig config{
      VaProgramSinkKind::kHevcMp4,
      0,
      info,
      2,
      5 * GST_SECOND,
      GST_MSECOND,
      false,
      fd,
      1000,
      25,
      4 * 1024 * 1024,
      0,
      nullptr,
      std::nullopt};
  std::unique_ptr<VaStitchedArchiveBranch> archive_branch;
  std::unique_ptr<VaProgramBridge> program_bridge;
  if (stitched) {
    archive_branch = Take(VaStitchedArchiveBranch::Create(config, std::nullopt, 1, 24, ArchiveInterpolation::kDefault));
    auto* panorama = gst_bin_get_by_name(GST_BIN(graph), "panorama");
    g_assert_true(gst_bin_add(GST_BIN(graph), archive_branch->element()));
    g_assert_true(gst_element_link(panorama, archive_branch->element()));
    gst_object_unref(panorama);
  } else {
    program_bridge = Take(VaProgramBridge::Create(handoff, config, hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
  }
  auto* bridge = stitched ? &archive_branch->bridge() : program_bridge.get();
  close(fd);
  auto* bus = gst_element_get_bus(graph);
  g_assert_cmpint(gst_element_set_state(graph, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  auto producer = std::async(std::launch::async, PushCamera, input, std::cref(recording));
  auto* msg = gst_bus_timed_pop_filtered(bus, 10 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  if (!msg || GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
    bridge->Cancel();
    gst_element_set_state(graph, GST_STATE_NULL);
    if (msg) {
      GError* error{};
      gchar* debug{};
      gst_message_parse_error(msg, &error, &debug);
      g_error("Camera graph: %s (%s)", error->message, debug);
    }
    producer.get();
    throw std::runtime_error("Camera graph EOS timed out");
  }
  producer.get();
  const auto finished = bridge->Wait();
  Check(finished.ok(), finished.ToString());
  g_assert_cmpuint(batched.frames, ==, kFrames);
  g_assert_cmpuint(unbatched.frames, ==, kFrames);
  g_assert_true(batched.device_storage == unbatched.device_storage);
  GstCaps* caps = gst_pad_get_current_caps(batch);
  g_assert_nonnull(caps);
  g_assert_false(gst_structure_has_field(gst_caps_get_structure(caps, 0), "colorimetry"));
  gst_caps_unref(caps);
  gst_element_set_state(graph, GST_STATE_NULL);
  archive_branch.reset();
  program_bridge.reset();
  gst_pad_unlink(output, sink);
  gst_element_release_request_pad(demux, output);
  gst_message_unref(msg);
  for (GstObject* object :
       {GST_OBJECT(bus),
        GST_OBJECT(batch),
        GST_OBJECT(sink),
        GST_OBJECT(output),
        GST_OBJECT(mux),
        GST_OBJECT(demux),
        GST_OBJECT(input),
        GST_OBJECT(graph)})
    gst_object_unref(object);
}

void CheckArchive(const std::filesystem::path& recording, const std::filesystem::path& archive, bool stitched) {
  const auto copies = hm_dsbase_descriptor_copies(), discards = hm_dsbase_pool_discards(),
             live = hm_dsbase_live_surfaces();
  CameraToArchive(recording, archive, stitched);
  g_assert_cmpuint(hm_dsbase_descriptor_copies(), ==, copies);
  g_assert_cmpuint(hm_dsbase_pool_discards(), ==, discards);
  g_assert_cmpuint(hm_dsbase_live_surfaces(), ==, live);
  auto track = Take(hm::media::ReadMp4VideoTrack(archive, 5 * GST_SECOND, {}));
  Check(track.frames == kFrames && track.duration_ns == kFrames * kDuration, "Wrong HEVC archive clock");
  auto reader = Take(hm::gpu::VaVideoReader::Create(ReaderConfig()));
  auto opened = reader->OpenFile(archive, 0);
  Check(opened.ok(), opened.ToString());
  hipStream_t stream{};
  g_assert_cmpint(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking), ==, hipSuccess);
  unsigned decoded = 0;
  while (auto frame = Take(reader->Read())) {
    Check(
        frame->time == decoded * kDuration && GST_VIDEO_INFO_FORMAT(&frame->info) == GST_VIDEO_FORMAT_P010_10LE,
        "Wrong re-decoded HEVC format or PTS");
    CheckColor(frame->info.colorimetry, false);
    auto image = Take(
        hm::gpu::VaHipFrame::Import(
            gst_sample_get_buffer(frame->sample.get()), stream, hm::gpu::VaHipFrame::Access::kRead));
    // Six test-only bytes distinguish dropped/repeated pictures and wrong UV.
    uint16_t codes[3]{};
    g_assert_cmpint(hipMemcpyAsync(codes, image->plane(0).data, 2, hipMemcpyDeviceToHost, stream), ==, hipSuccess);
    g_assert_cmpint(hipMemcpyAsync(codes + 1, image->plane(1).data, 4, hipMemcpyDeviceToHost, stream), ==, hipSuccess);
    // The source is uniform. Compare the first encoded chroma plane for the
    // stitched mark, and verify that the Program bridge leaves this input alone.
    if (decoded == 0) {
      const auto& uv = image->plane(1);
      std::vector<uint16_t> pixels(384 * 96);
      g_assert_cmpint(
          hipMemcpy2D(pixels.data(), 384 * 2, uv.data, uv.pitch, 384 * 2, 96, hipMemcpyDeviceToHost), ==, hipSuccess);
      unsigned marked = 0;
      for (unsigned y = 0; y < 96; ++y)
        for (unsigned x = 1; x < 384; x += 2) {
          if ((pixels[y * 384 + x] >> 6) < 4 * (192 + 5))
            continue;
          Check(stitched && x >= 32 && y >= 40, "unexpected red mark outside the stitched watermark region");
          ++marked;
        }
      Check(stitched ? marked > 100 : marked == 0, "wrong watermark in re-decoded archive");
    }
    const auto complete = image->Complete();
    Check(complete.ok(), complete.ToString());
    const int expected[] = {4 * (96 + 6 * static_cast<int>(decoded)), 4 * 97, 4 * 192};
    for (unsigned channel = 0; channel < 3; ++channel)
      g_assert_cmpint(std::abs((codes[channel] >> 6) - expected[channel]), <=, 8);
    ++decoded;
  }
  g_assert_cmpint(hipStreamDestroy(stream), ==, hipSuccess);
  Check(decoded == kFrames, "Re-decoded archive frame count");
}

int Run() {
  hm::media::test::Directory dir;
  auto recording = dir.path / "camera.mp4";
  hm::gpu::test::WriteMain10Camera(recording, 384, 192, 25, kFrames, 96);
  for (const auto format : {GST_VIDEO_FORMAT_NV12, GST_VIDEO_FORMAT_P010_10LE}) {
    const auto fitted = Take(VaStitchedArchiveBranch::OutputSize(0, format, 16000, 4000));
    Check(fitted.first < 16000 && fitted.first == 4 * fitted.second, "Oversized panorama did not fit actual encoder");
    Check(
        Take(VaStitchedArchiveBranch::OutputSize(0, format, 385, 193)) == std::make_pair(384, 192), "Odd panorama fit");
    Check(!VaStitchedArchiveBranch::OutputSize(0, format, 16000, 8).ok(), "Too-short panorama accepted");
  }
  CheckArchive(recording, dir.path / "program.mp4", false);
  CheckArchive(recording, dir.path / "stitched.mp4", true);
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
  g_assert_true(register_hstream_batch_demux());
  try {
    const int result = hm::gpu::va_import_testing::UnderEachMode(Run);
    gst_object_unref(plugin);
    return result;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
