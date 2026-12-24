#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/common/PackedFrameColor.h"
#include "hstream/src/libs/common/StitchingFramePairMeta.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/ProgramArchiveConfig.h"
#include "hstream/src/libs/program/ProgramHandoffSink.h"
#include "hstream/src/libs/program/VaOffscreenDisplay.h"
#include "hstream/src/libs/stitching/StitchedOutputGenerationPayload.h"

#include <fcntl.h>
#include <gstnvdsmeta.h>
#include <nvbufsurface.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <mutex>
#include <optional>
#include <thread>

namespace {
using namespace hm::program;
using hm::media::test::Check;
using namespace std::chrono_literals;

void Ok(const absl::Status& status) {
  Check(status.ok(), status.ToString());
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Ok(result.status());
  return std::move(*result);
}

const GstVideoColorimetry kRgb709{
    GST_VIDEO_COLOR_RANGE_0_255,
    GST_VIDEO_COLOR_MATRIX_RGB,
    GST_VIDEO_TRANSFER_BT709,
    GST_VIDEO_COLOR_PRIMARIES_BT709};
enum class Damage { kNone, kMemory, kLayout, kColor };
GstBuffer* Frame(
    GstClockTime pts,
    const GstVideoColorimetry* color = &kRgb709,
    int width = 72,
    int height = 48,
    Damage damage = Damage::kNone) {
  NvBufSurfaceCreateParams params{};
  params.width = width;
  params.height = height;
  params.layout = NVBUF_LAYOUT_PITCH;
  params.colorFormat = NVBUF_COLOR_FORMAT_RGBA;
  params.memType = NVBUF_MEM_CUDA_DEVICE;
  NvBufSurface* surface = nullptr;
  Check(!NvBufSurfaceCreate(&surface, 1, &params), "allocate bridge input");
  surface->numFilled = 1;
  Check(hipMemset(surface->surfaceList[0].dataPtr, 255, surface->surfaceList[0].dataSize) == hipSuccess, "fill frame");
  auto& slot = surface->surfaceList[0];
  if (damage == Damage::kMemory)
    std::memset(&surface->memType, 0xff, sizeof(surface->memType));
  if (damage == Damage::kLayout)
    std::memset(&slot.layout, 0xff, sizeof(slot.layout));
  if (damage == Damage::kColor)
    std::memset(&slot.colorFormat, 0xff, sizeof(slot.colorFormat));
  auto* buffer = gst_buffer_new_wrapped_full(
      GST_MEMORY_FLAG_READONLY, surface, sizeof(*surface), 0, sizeof(*surface), surface, [](gpointer ptr) {
        // Only the submitted descriptor is corrupt. The allocation retains its original ownership.
        auto* owned = static_cast<NvBufSurface*>(ptr);
        owned->memType = NVBUF_MEM_CUDA_DEVICE;
        owned->surfaceList[0].layout = NVBUF_LAYOUT_PITCH;
        owned->surfaceList[0].colorFormat = NVBUF_COLOR_FORMAT_RGBA;
        NvBufSurfaceDestroy(owned);
      });
  GST_BUFFER_PTS(buffer) = 7 * GST_SECOND; // The mux counter is deliberately unusable.
  auto* batch = nvds_create_batch_meta(1);
  auto* meta =
      gst_buffer_add_nvds_meta(buffer, batch, nullptr, nvds_batch_meta_copy_func, nvds_batch_meta_release_func);
  meta->meta_type = NVDS_BATCH_GST_META;
  batch->base_meta.batch_meta = batch;
  batch->base_meta.copy_func = nvds_batch_meta_copy_func;
  batch->base_meta.release_func = nvds_batch_meta_release_func;
  auto* frame = nvds_acquire_frame_meta_from_pool(batch);
  frame->batch_id = 0;
  frame->buf_pts = pts;
  nvds_add_frame_meta_to_batch(batch, frame);
  if (color)
    Check(hm::set_packed_frame_color(buffer, *color), "attach negotiated RGB color");
  return buffer;
}

struct Graph {
  GstElement* branch = NewProgramHandoffSink(16);
  GstElement* graph = gst_pipeline_new("bridge");
  GstPad* output = gst_pad_new("src", GST_PAD_SRC);
  GstPad* input = gst_element_get_static_pad(branch, "sink");
  Graph() {
    Check(
        gst_bin_add(GST_BIN(graph), branch) && gst_pad_set_active(output, TRUE) &&
            gst_pad_link(output, input) == GST_PAD_LINK_OK,
        "link bridge fixture");
  }
  ~Graph() {
    gst_element_set_state(graph, GST_STATE_NULL);
    gst_pad_unlink(output, input);
    gst_pad_set_active(output, FALSE);
    gst_object_unref(output);
    gst_object_unref(input);
    gst_object_unref(graph);
  }
  void Event(GstEvent* event) {
    Check(gst_pad_push_event(output, event), "push graph event");
  }
  void Segment() {
    GstSegment segment;
    gst_segment_init(&segment, GST_FORMAT_TIME);
    Event(gst_event_new_segment(&segment));
  }
  void Play(int width = 72, int height = 48, int rate_n = 25, int rate_d = 1) {
    Check(gst_element_set_state(graph, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "play branch");
    Event(gst_event_new_stream_start("test"));
    auto* caps = gst_caps_from_string("video/x-raw(memory:NVMM),format=RGBA,colorimetry=1:1:5:1");
    gst_caps_set_simple(
        caps,
        "width",
        G_TYPE_INT,
        width,
        "height",
        G_TYPE_INT,
        height,
        "framerate",
        GST_TYPE_FRACTION,
        rate_n,
        rate_d,
        nullptr);
    Event(gst_event_new_caps(caps));
    gst_caps_unref(caps);
    Segment();
  }
  void Flush(guint32 sequence) {
    Event(gst_event_new_flush_start());
    auto* event = gst_event_new_flush_stop(TRUE);
    gst_event_set_seqnum(event, sequence);
    Event(event);
    Segment();
  }
  void Push(GstBuffer* b) {
    Check(gst_pad_push(output, b) == GST_FLOW_OK, "submit graph frame");
  }
};

VaProgramSinkConfig Config() {
  GstVideoInfo info{};
  Check(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_NV12, 384, 192), "VA caps");
  info.fps_n = 25;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "output matrix");
  return {
      VaProgramSinkKind::kDiscard,
      0,
      info,
      2,
      5 * GST_SECOND,
      GST_MSECOND,
      false,
      -1,
      1000,
      25,
      4 * 1024 * 1024,
      0,
      nullptr,
      std::nullopt};
}
void SeekAndAbort() {
  Graph graph;
  auto bridge = Take(VaProgramBridge::Create(graph.branch, Config(), hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
  graph.Play();
  graph.Push(Frame(200 * GST_MSECOND));
  Ok(bridge->SetPaused(true));
  auto pending = std::async(std::launch::async, [&] { graph.Push(Frame(240 * GST_MSECOND)); });
  Check(pending.wait_for(60ms) == std::future_status::timeout, "paused bridge consumed the next frame");
  Ok(bridge->SetPaused(false));
  pending.get();

  Check(absl::IsFailedPrecondition(bridge->SetAudioOrigin(0)), "bridge without audio took an audio origin");
  const guint32 previous = gst_util_seqnum_next(), requested = gst_util_seqnum_next();
  Ok(bridge->BeginSeek(previous));
  Ok(bridge->BeginSeek(requested));
  graph.Flush(previous);
  graph.Push(gst_buffer_new()); // An obsolete flush must not admit this missing descriptor.
  graph.Flush(requested);
  graph.Push(Frame(0));
  graph.Push(Frame(40 * GST_MSECOND));
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
  {
    Graph idle;
    auto abort = Take(VaProgramBridge::Create(idle.branch, Config(), hm::gpu::RgbResizeFilter::kArea, std::nullopt));
    abort->Cancel(); // Owner is waiting for a graph which has never activated.
    Check(absl::IsCancelled(abort->Wait()), "abort did not release the inactive read");
  }
}
void TerminalProducer() {
  for (const bool abort : {false, true}) {
    Graph graph;
    auto bridge =
        Take(VaProgramBridge::Create(graph.branch, Config(), hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
    graph.Play();
    if (abort)
      Ok(bridge->SetPaused(true));
    else
      graph.Push(gst_buffer_new()); // No batch metadata.
    auto next = std::async(std::launch::async, [&] { return gst_pad_push(graph.output, Frame(0)); });
    if (abort) {
      Check(next.wait_for(30ms) == std::future_status::timeout, "frame was not parked");
      bridge->Cancel();
    }
    if (next.wait_for(1s) != std::future_status::ready) {
      gst_element_set_state(graph.graph, GST_STATE_NULL);
      throw std::runtime_error("terminal bridge left the streaming thread waiting");
    }
    const auto flow = next.get();
    Check(flow == GST_FLOW_FLUSHING || (!abort && flow == GST_FLOW_ERROR), "incorrect terminal producer flow");
    const auto status = bridge->Wait();
    if (abort) {
      Check(absl::IsCancelled(status), "bridge did not acknowledge abort");
    } else {
      Check(absl::IsInvalidArgument(status), "missing frame metadata did not fail the branch");
      auto* bus = gst_element_get_bus(graph.graph);
      auto* message = gst_bus_timed_pop_filtered(bus, GST_SECOND, GST_MESSAGE_ERROR);
      Check(message && GST_MESSAGE_SRC(message) == GST_OBJECT(graph.branch), "missing worker error on upstream bus");
      gst_message_unref(message);
      gst_object_unref(bus);
    }
  }
}

void RejectFrameColor() {
  const GstVideoColorimetry disagree{
      GST_VIDEO_COLOR_RANGE_0_255,
      GST_VIDEO_COLOR_MATRIX_RGB,
      GST_VIDEO_TRANSFER_BT2020_10,
      GST_VIDEO_COLOR_PRIMARIES_BT2020};
  for (const auto* carried : {static_cast<const GstVideoColorimetry*>(nullptr), &disagree}) {
    Graph graph;
    auto bridge =
        Take(VaProgramBridge::Create(graph.branch, Config(), hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
    graph.Play();
    graph.Push(Frame(0, carried));
    const auto status = bridge->Wait();
    Check(absl::IsInvalidArgument(status), "Program accepted missing or contradictory carried color");
  }
}

void RejectMalformedDescriptor() {
  for (auto field : {Damage::kMemory, Damage::kLayout, Damage::kColor}) {
    Graph graph;
    auto bridge =
        Take(VaProgramBridge::Create(graph.branch, Config(), hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
    graph.Play();
    graph.Push(Frame(0, &kRgb709, 72, 48, field));
    Check(absl::IsInvalidArgument(bridge->Wait()), "An invalid C descriptor reached VA conversion");
  }
}

void CancelPreroll() {
  Graph graph;
  auto bridge = Take(VaProgramBridge::Create(graph.branch, Config(), hm::gpu::RgbResizeFilter::kNearest, std::nullopt));
  graph.Play();
  graph.Push(Frame(0));
  Check(gst_element_set_state(graph.graph, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE, "pause upstream graph");
  auto pending = std::async(std::launch::async, [&] { return gst_pad_push(graph.output, Frame(40 * GST_MSECOND)); });
  Check(
      gst_element_get_state(graph.graph, nullptr, nullptr, GST_SECOND) == GST_STATE_CHANGE_SUCCESS,
      "reach base-sink preroll");
  Check(pending.wait_for(30ms) == std::future_status::timeout, "base-sink preroll did not hold frame");
  bridge->Cancel();
  if (pending.wait_for(1s) != std::future_status::ready) {
    gst_element_set_state(graph.graph, GST_STATE_NULL);
    throw std::runtime_error("terminal bridge left GstBaseSink parked in PAUSED");
  }
  Check(pending.get() == GST_FLOW_FLUSHING, "terminal base-sink preroll flow");
  Check(absl::IsCancelled(bridge->Wait()), "cancelled preroll branch did not exit");
}

// The recording's tone lasts its first 0.4 s, and silence follows. An archive
// of pictures from 0.2 s carries the tone when the track's origin is the
// recording's, and silence when the bridge is given an origin 0.25 s on
// before its first picture.
void Archive(bool moved) {
  hm::media::test::Directory dir;
  const auto chapter = dir.path / "camera.mp4", file = dir.path / "program.mp4";
  hm::media::test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=s=384x192:r=25:d=0.8",
       "-f",
       "lavfi",
       "-i",
       "sine=frequency=997:sample_rate=48000:duration=0.4,apad=whole_dur=0.8",
       "-c:v",
       "libx264",
       "-c:a",
       "aac",
       "-ac",
       "2",
       chapter.string()});
  auto config = Config();
  config.kind = VaProgramSinkKind::kHevcMp4;
  config.output_fd = open(file.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
  Check(config.output_fd >= 0, "create archive");
  config.audio = VaProgramAudioConfig{{48000, 2}, 4096, 192000, "", false};
  const VaBridgeAudio track{{5 * GST_SECOND, 1024 * 1024, 4096}, {chapter}, 20 * GST_MSECOND};
  Graph graph;
  auto bridge = Take(VaProgramBridge::Create(graph.branch, config, hm::gpu::RgbResizeFilter::kArea, track));
  close(config.output_fd);
  graph.Play();
  Check(absl::IsFailedPrecondition(bridge->BeginSeek(gst_util_seqnum_next())), "archive accepted seek");
  Check(absl::IsInvalidArgument(bridge->SetAudioOrigin(GST_CLOCK_TIME_NONE)), "bridge took an origin that is no time");
  if (moved)
    Ok(bridge->SetAudioOrigin(250 * GST_MSECOND));
  for (int i = 0; i < 8; ++i)
    graph.Push(Frame((200 + 40 * i) * GST_MSECOND));
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
  const auto video = Take(hm::media::ReadMp4VideoTrack(file, 5 * GST_SECOND, {}));
  Check(video.frames == 8 && video.duration_ns == 320 * GST_MSECOND, "incorrect archive frame clock");
  auto audio = Take(hm::media::AudioPlaylist::Create(track.reader, {file}));
  Ok(audio->Seek(0));
  int64_t samples = 0;
  double energy = 0;
  while (auto block = Take(audio->ReadUntil(video.duration_ns))) {
    Check(block->sample == samples, "archive PCM gap");
    samples += block->samples();
    for (float value : block->pcm)
      energy += value * value;
  }
  Check(samples == 15360, "archive audio has the wrong final watermark");
  Check(
      moved ? energy < 0.01 : energy > 1,
      (moved ? "archive did not read its audio from the new origin: " : "archive missing recorded audio: ") +
          std::to_string(energy));
}
// A paced preview presents a picture once it has the audio up to the picture's end, and the bridge gives each
// picture all of that with the picture. At 60000/1001 pictures a second a picture is 800.8 samples of 48 kHz
// long. From an origin six tenths of a sample past a sample, the samples up to the one nearest the first
// picture's end are 800, which end 16.7 us before the picture does: given those alone, the picture waits for
// the next one's audio. No second picture is given here, and the one given is drawn: at the timeline's
// start, and after a seek to another such place. It draws offscreen, into no window, and plays to the null
// device the test defines.
void PacedAudio() {
  hm::media::test::Directory dir;
  const auto chapter = dir.path / "camera.mp4";
  hm::media::test::Chapter(chapter, "red", "0");
  const auto display = Take(VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
  auto config = Config();
  config.kind = VaProgramSinkKind::kPreview;
  config.realtime = true;
  config.gl_context = display->context();
  config.video.fps_n = 60000;
  config.video.fps_d = 1001;
  config.audio = VaProgramAudioConfig{
      {48000, 2},
      4096,
      192000,
      "hstream_null",
      false,
      hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND}};
  // 12,500 ns is six tenths of a sample.
  const GstClockTime first = 12500, second = 20 * GST_MSECOND + 12500;
  const VaBridgeAudio track{{5 * GST_SECOND, 1024 * 1024, 4096}, {chapter}, first};
  Graph graph;
  auto bridge = Take(VaProgramBridge::Create(graph.branch, config, hm::gpu::RgbResizeFilter::kArea, track));
  graph.Play(72, 48, 60000, 1001);
  const auto drawn = [&](const char* what) {
    // The mapping gives a picture up after three seconds without its audio, and the preview fails then.
    const auto deadline = std::chrono::steady_clock::now() + 6s;
    while (!Take(bridge->PreviewReady()) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(10ms);
    Check(Take(bridge->PreviewReady()), what);
  };
  graph.Push(Frame(0));
  drawn("a paced preview did not draw a picture with the picture's own audio");
  const auto sequence = gst_util_seqnum_next();
  Ok(bridge->BeginSeek(sequence));
  Ok(bridge->SetAudioOrigin(second));
  graph.Flush(sequence);
  Check(!Take(bridge->PreviewReady()), "a seek kept the old timeline's picture as the new one's");
  graph.Push(Frame(0));
  drawn("a paced preview did not draw the first picture after a seek with that picture's own audio");
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
}
// Exercise selection from the effective config through a real encoder branch.
// The Stitched preview and a source channel's: a preview of the whole
// panorama, or of one camera's picture, that converts nothing while it is
// hidden. It draws offscreen, into no window.
void HiddenPreview(bool whole_panorama) {
  const auto display = Take(VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
  auto config = Config();
  config.kind = VaProgramSinkKind::kPreview;
  config.gl_context = display->context();
  const auto filter = hm::gpu::RgbResizeFilter::kArea;
  const std::pair<int, int> panorama{768, 384};
  {
    // It is a preview, shown as it comes, without audio, and never enlarged.
    Graph refused;
    auto archive = config, paced = config;
    archive.kind = VaProgramSinkKind::kDiscard;
    paced.realtime = true;
    for (const auto& [sink, size] :
         {std::make_pair(archive, panorama),
          std::make_pair(paced, panorama),
          std::make_pair(config, std::make_pair(382, 192))})
      Check(
          absl::IsInvalidArgument(
              VaProgramBridge::CreateStitchedPreview(refused.branch, sink, filter, size, {}).status()),
          "a Stitched preview that is no unpaced preview of a larger panorama was opened");
    for (const auto& sink : {archive, paced})
      Check(
          absl::IsInvalidArgument(VaProgramBridge::CreateCameraPreview(refused.branch, sink, filter, {}).status()),
          "a camera's preview that is no unpaced preview was opened");
  }
  Graph graph;
  std::mutex mutex;
  std::vector<uint64_t> taken;
  const auto count = [&] {
    std::lock_guard<std::mutex> lock(mutex);
    return taken.size();
  };
  const auto completed = [&](uint64_t sequence, GstClockTime, GstClockTime) {
    std::lock_guard<std::mutex> lock(mutex);
    taken.push_back(sequence);
  };
  auto bridge = Take(
      whole_panorama ? VaProgramBridge::CreateStitchedPreview(graph.branch, config, filter, panorama, completed)
                     : VaProgramBridge::CreateCameraPreview(graph.branch, config, filter, completed));
  graph.Play(panorama.first, panorama.second);
  const auto wait = [&](size_t frames) {
    for (int i = 0; i < 500 && count() < frames; ++i)
      std::this_thread::sleep_for(10ms);
    Check(count() == frames, "the hidden preview did not take a picture");
  };
  // It starts hidden. Each picture is taken, in its turn, and none is shown.
  // One whose descriptor cannot be converted is taken too: nothing reads it.
  graph.Push(Frame(0, &kRgb709, panorama.first, panorama.second));
  graph.Push(Frame(40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second, Damage::kLayout));
  graph.Push(Frame(80 * GST_MSECOND, &kRgb709, panorama.first, panorama.second));
  wait(3);
  Check(!Take(bridge->PreviewReady()), "a hidden preview showed a picture");
  // Selected for pictures from 160 ms on, it takes an older one that was on
  // its way without reading it: a damaged one does not stop it.
  if (whole_panorama)
    Ok(bridge->SetPreviewLayers(true, true));
  Ok(bridge->SetPreviewVisible(true, 160 * GST_MSECOND));
  graph.Push(Frame(120 * GST_MSECOND, &kRgb709, panorama.first, panorama.second, Damage::kLayout));
  wait(4);
  Check(!Take(bridge->PreviewReady()), "a preview showed a picture older than its selection");
  // It shows the next picture, and says so once that one is drawn. A
  // camera's picture has the camera's own size, which the caps of its branch
  // do not name: they are the pair's.
  const auto picture = whole_panorama ? panorama : std::make_pair(640, 320);
  bool ready = false;
  size_t frames = 4;
  for (; frames < 60 && !ready; ++frames) {
    graph.Push(Frame(frames * 40 * GST_MSECOND, &kRgb709, picture.first, picture.second));
    wait(frames + 1);
    for (int i = 0; i < 20 && !ready; ++i) {
      ready = Take(bridge->PreviewReady());
      if (!ready)
        std::this_thread::sleep_for(10ms);
    }
  }
  Check(ready, "a selected preview did not show a picture");
  Ok(bridge->SetPaused(true));
  Check(
      bridge->PausedFramePts() == (frames - 1) * 40 * GST_MSECOND,
      "the paused VA window lost its displayed source frame");
  Ok(bridge->SetPaused(false));
  // Hidden again, it is back to taking pictures it does not read.
  Ok(bridge->SetPreviewVisible(false, 0));
  graph.Push(Frame(frames * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second, Damage::kLayout));
  wait(++frames);
  Check(!Take(bridge->PreviewReady()), "a preview hidden again still says it shows a picture");
  Ok(bridge->SetPaused(true));
  Check(!GST_CLOCK_TIME_IS_VALID(bridge->PausedFramePts()), "a hidden preview reused a prior display");
  Ok(bridge->SetPaused(false));
  // Selected, the same picture is read, and cannot be converted. That is the
  // preview's own failure and not its branch's: it keeps what it failed with,
  // takes the pair, and shows nothing more. It refuses to be selected again,
  // and a pause, a look at its pipeline and the pairs after it go on as for a
  // hidden preview.
  Ok(bridge->PreviewFailure());
  Ok(bridge->SetPreviewVisible(true, 0));
  // The damage is the surface's format, which the bridge reads before it asks
  // the pool for a surface. A layout the conversion finds instead would go
  // unseen whenever both surfaces of this pool are still held, and the pair
  // would rightly count unread.
  graph.Push(Frame(frames * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second, Damage::kColor));
  wait(++frames);
  Check(
      absl::IsInvalidArgument(bridge->PreviewFailure()),
      "a preview that could not convert a picture did not keep the failure");
  Check(!Take(bridge->PreviewReady()), "a preview that has failed says it shows a picture");
  Check(absl::IsFailedPrecondition(bridge->SetPreviewVisible(true, 0)), "a preview that has failed was selected");
  Ok(bridge->Poll());
  Ok(bridge->SetPaused(true));
  Ok(bridge->SetPaused(false));
  graph.Push(Frame(frames * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second));
  wait(++frames);
  {
    std::lock_guard<std::mutex> lock(mutex);
    for (size_t i = 0; i < taken.size(); ++i)
      Check(taken[i] == i, "the preview's pictures were not taken in their order");
    taken.clear();
  }
  // A seek goes on without it: the pairs of the new place are taken from
  // their first, and the stream's end is no error.
  const auto sequence = gst_util_seqnum_next();
  Ok(bridge->BeginSeek(sequence));
  graph.Flush(sequence);
  graph.Push(Frame(0, &kRgb709, panorama.first, panorama.second));
  wait(1);
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
  Check(!Take(bridge->PreviewReady()), "a preview that has failed says after its end that it showed a picture");
  Check(absl::IsInvalidArgument(bridge->PreviewFailure()), "a failed preview lost its failure at its end");
  {
    std::lock_guard<std::mutex> lock(mutex);
    Check(taken == std::vector<uint64_t>{0}, "a failed preview did not take the new place's first pair as its first");
  }
}

// What the run printed, for a case that waits for a record.
std::mutex said_mutex;
std::string said;
void Say(const gchar* text) {
  std::lock_guard<std::mutex> lock(said_mutex);
  said += text;
}
bool Said(const char* text) {
  std::lock_guard<std::mutex> lock(said_mutex);
  return said.find(text) != std::string::npos;
}

// The Rink layer's mask is one stitched output's. A rotation during the run
// puts a frame of another output next to that one's before the run has read
// the next mask, and the preview tints no such frame. A drawer says once that
// it has its mask on the device, at the first picture it tints: that record is
// how a tint is seen here.
void RinkLayerOutput() {
  const auto display = Take(VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
  auto config = Config();
  config.kind = VaProgramSinkKind::kPreview;
  config.gl_context = display->context();
  const std::pair<int, int> panorama{768, 384};
  Graph graph;
  std::mutex mutex;
  size_t taken = 0;
  const auto completed = [&](uint64_t, GstClockTime, GstClockTime) {
    std::lock_guard<std::mutex> lock(mutex);
    ++taken;
  };
  auto bridge = Take(
      VaProgramBridge::CreateStitchedPreview(
          graph.branch, config, hm::gpu::RgbResizeFilter::kArea, panorama, completed));
  graph.Play(panorama.first, panorama.second);
  auto mask = std::make_shared<hm::gpu_preview::RinkMaskImage>();
  mask->width = mask->canvas_width = panorama.first;
  mask->height = mask->canvas_height = panorama.second;
  mask->alpha.assign(static_cast<size_t>(panorama.first) * panorama.second, 255);
  Ok(bridge->SetPreviewLayers(false, false, mask, "RINK-LAYER", "turned", "by-this"));
  Ok(bridge->SetPreviewVisible(true, 0));
  {
    std::lock_guard<std::mutex> lock(said_mutex);
    said.clear();
  }
  const auto previous = g_set_print_handler(Say);
  size_t pushed = 0;
  // Pictures of one output until the window has drawn `drawn` more of them.
  const auto show = [&](const char* generation, const char* authorization, uint64_t drawn) {
    const auto before = Take(bridge->PreviewDrawn()).pictures;
    for (int tries = 0; tries < 200 && Take(bridge->PreviewDrawn()).pictures < before + drawn; ++tries) {
      auto* buffer = Frame(pushed * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second);
      auto* frame = static_cast<NvDsFrameMeta*>(gst_buffer_get_nvds_batch_meta(buffer)->frame_meta_list->data);
      frame->base_meta.batch_meta = gst_buffer_get_nvds_batch_meta(buffer);
      Check(
          hm::stitching::add_stitched_output_generation_meta(frame, generation, authorization, {}, "maps"),
          "name the picture's output");
      graph.Push(buffer);
      ++pushed;
      for (int i = 0; i < 500; ++i) {
        {
          std::lock_guard<std::mutex> lock(mutex);
          if (taken == pushed)
            break;
        }
        std::this_thread::sleep_for(10ms);
      }
      std::this_thread::sleep_for(20ms);
    }
    Check(Take(bridge->PreviewDrawn()).pictures >= before + drawn, "the preview drew no picture of an output");
  };
  // Another output, and the mask's own under another authorization: drawn, and not tinted.
  show("flat", "", 3);
  show("turned", "by-another", 3);
  Check(!Said("RINK-LAYER status=loaded"), "a picture of another output was tinted with the mask");
  // The mask's own output.
  show("turned", "by-this", 3);
  Check(Said("RINK-LAYER status=loaded"), "a picture of the mask's output was not tinted");
  g_set_print_handler(previous);
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
}

// A preview keeps what its selection had drawn past the end of its stream.
// The run asks after the end, when the last pictures have been drawn: a
// selection that was waiting for one of them is answered then.
void PreviewEnd() {
  const auto display = Take(VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
  auto config = Config();
  config.kind = VaProgramSinkKind::kPreview;
  config.gl_context = display->context();
  const std::pair<int, int> panorama{768, 384};
  for (const bool selected : {true, false}) {
    Graph graph;
    auto bridge = Take(
        VaProgramBridge::CreateStitchedPreview(graph.branch, config, hm::gpu::RgbResizeFilter::kArea, panorama, {}));
    graph.Play(panorama.first, panorama.second);
    if (selected)
      Ok(bridge->SetPreviewVisible(true, 0));
    for (int i = 0; i < 3; ++i)
      graph.Push(Frame(i * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second));
    graph.Event(gst_event_new_eos());
    Ok(bridge->Wait());
    Check(
        Take(bridge->PreviewReady()) == selected,
        selected ? "a preview that drew its pictures does not say so after its end"
                 : "a hidden preview says after its end that it showed a picture");
  }
}

// A capture says of its picture what the bridge read of that picture's frame.
// The bridge keeps that by the preview's own time, which starts at zero
// whatever the graph's time was at the timeline's first picture, and it
// forgets a timeline's pictures at a seek.
void CapturedPicture() {
  const auto display = Take(VaOffscreenDisplay::Create(Take(hm::gpu::VaOutputPool::RenderNodeForDevice(0))));
  auto config = Config();
  config.kind = VaProgramSinkKind::kPreview;
  config.gl_context = display->context();
  const std::pair<int, int> panorama{768, 384};
  Graph graph;
  std::atomic<size_t> taken{0};
  auto bridge = Take(
      VaProgramBridge::CreateStitchedPreview(
          graph.branch, config, hm::gpu::RgbResizeFilter::kArea, panorama, [&](uint64_t, GstClockTime, GstClockTime) {
            ++taken;
          }));
  graph.Play(panorama.first, panorama.second);
  Ok(bridge->SetPreviewVisible(true, 0));
  // Three pictures from `start` in the graph's time, each with a camera pair
  // that names its picture's time there, and a capture once all are taken.
  const auto capture = [&](GstClockTime start) {
    const size_t before = taken;
    for (int i = 0; i < 3; ++i) {
      auto* frame = Frame(start + i * 40 * GST_MSECOND, &kRgb709, panorama.first, panorama.second);
      hm::StitchingFramePair pair;
      pair.left.source_pts = pair.right.source_pts = start + i * 40 * GST_MSECOND;
      Check(
          hm::add_stitching_frame_pair_meta(
              static_cast<NvDsFrameMeta*>(gst_buffer_get_nvds_batch_meta(frame)->frame_meta_list->data), pair),
          "name a picture's camera pair");
      graph.Push(frame);
    }
    for (int i = 0; i < 500 && taken < before + 3; ++i)
      std::this_thread::sleep_for(10ms);
    Check(taken == before + 3, "the preview did not take its pictures");
    std::optional<hm::preview::CaptureMetadata> metadata;
    const auto picture = Take(bridge->CapturePresented(kMaximumPreviewFrameCaptureBytes, &metadata));
    Check(
        picture.width == 384 && picture.height == 192 && picture.current && picture.time <= 80 * GST_MSECOND,
        "a capture is not one of its timeline's pictures");
    Check(
        metadata && metadata->pair && metadata->pair->left.source_pts == start + picture.time,
        "a capture does not name the camera pair of the picture at its time");
  };
  capture(2 * GST_SECOND);
  const auto sequence = gst_util_seqnum_next();
  Ok(bridge->BeginSeek(sequence));
  graph.Flush(sequence);
  capture(5 * GST_SECOND);
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
}

void ConfiguredMobile(const hm::config::ProgramConfiguration& effective) {
  hm::media::test::Directory dir;
  const auto program = Take(ResolveProgramOutputConfig(effective));
  const auto archives = Take(ResolveProgramArchives(
      effective, {"ENCODE_PROGRAM_MOBILE_FILE"}, program, dir.path, std::nullopt, std::pair{25, 1}));
  const auto& mobile = archives.at("ENCODE_PROGRAM_MOBILE_FILE");
  Check(
      mobile.interpolation == ArchiveInterpolation::kLanczos && !mobile.hevc && program.width == 768 &&
          program.height == 384 && mobile.output.width == 384 && mobile.output.height == 192,
      "resolve mobile archive");
  auto sink = Config();
  sink.kind = VaProgramSinkKind::kH264Mp4;
  sink.bitrate_kbps = mobile.output.bitrate_kbps;
  sink.keyframe_interval = mobile.output.keyframe_interval;
  Check(sink.video.width == mobile.output.width && sink.video.height == mobile.output.height, "mobile encoder caps");
  sink.output_fd = open(mobile.path.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
  Check(sink.output_fd >= 0, "create configured mobile archive");
  Graph graph;
  auto opened = VaProgramBridge::Create(graph.branch, sink, *mobile.interpolation, std::nullopt);
  close(sink.output_fd);
  auto bridge = Take(std::move(opened));
  graph.Play(program.width, program.height);
  graph.Push(Frame(0, &kRgb709, program.width, program.height));
  graph.Event(gst_event_new_eos());
  Ok(bridge->Wait());
  const auto video = Take(hm::media::ReadMp4VideoTrack(mobile.path, 5 * GST_SECOND, {}));
  Check(
      video.frames == 1 && video.width == mobile.output.width && video.height == mobile.output.height,
      "configured archive geometry or frame count");
}
} // namespace
int main(int argc, char** argv) {
  // The Stitched preview draws into no window: see VaOffscreenDisplay.
  g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  g_setenv("GST_GL_API", "gles2", TRUE);
  // The previews keep what a capture says of a picture.
  g_setenv("HSTREAM_PREVIEW_CAPTURE_METADATA", "1", TRUE);
  gst_init(&argc, &argv);
  try {
    Check(argc == 2, "Expected baseline YAML");
    // The paced preview plays to ALSA's null device behind a wrapper that offers linear PCM alone, as
    // va_program_sink_test's does: GStreamer 1.24 does not finish probing the bare one.
    hm::media::test::Directory sound;
    const auto devices = sound.path / "asound.conf";
    Check(
        g_file_set_contents(
            devices.c_str(),
            "</usr/share/alsa/alsa.conf>\npcm.hstream_null { type linear slave { pcm null format S16_LE } }\n",
            -1,
            nullptr),
        "write the test's ALSA devices");
    g_setenv("ALSA_CONFIG_PATH", devices.c_str(), TRUE);
    const YAML::Node empty(YAML::NodeType::Map);
    const auto topology = YAML::Load("sink7: {type: 10, sink-id: 7, enc-type: 0, output-file: mobile.mp4}");
    const auto effective = Take(
        hm::config::ResolveProgramConfiguration(
            YAML::LoadFile(argv[1]),
            empty,
            empty,
            topology,
            {"runtime.amd.output.width=768,runtime.amd.output.height=384,video_out.program_mobile.max_width=384,"
             "video_out.program_mobile.max_height=192,pipeline.sink7.interpolation-method=ALGO-3"}));
    return hm::gpu::va_import_testing::UnderEachMode([&] {
      SeekAndAbort();
      TerminalProducer();
      RejectFrameColor();
      RejectMalformedDescriptor();
      CancelPreroll();
      Archive(false);
      Archive(true);
      PacedAudio();
      ConfiguredMobile(effective);
      HiddenPreview(true);
      HiddenPreview(false);
      RinkLayerOutput();
      PreviewEnd();
      CapturedPicture();
      return 0;
    });
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
