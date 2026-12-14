// The cases of docs/gpu-backend-element-contracts.md, "VA imports", on a real
// GPU. Each runs under every way of importing; what a mode changes is how many
// imports a case may make and free.
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"
#include "hstream/src/libs/gpu/vaapi/VaOutputPool.h"

#include <dlfcn.h>
#include <gst/va/gstva.h>
#include <gst/video/video.h>
#include <va/va_drmcommon.h>

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <iostream>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace {
using hm::gpu::VaExportedLayout;
using hm::gpu::VaHipFrame;
using hm::gpu::VaImportCountsNow;
using hm::gpu::VaImportMode;

[[noreturn]] void Fail(const std::string& message) {
  std::cerr << "va_import_test: " << message << std::endl;
  std::_Exit(1);
}
void Check(bool ok, const std::string& message) {
  if (!ok)
    Fail(message);
}
// A case that could not be set up: a fixture, a pipeline, a pool, the load.
// That is no failed check of the facility, and a line that begins this way
// says so to whatever reads this test's output.
void Setup(bool ok, const std::string& message) {
  if (!ok)
    Fail("SETUP: " + message);
}
// HIP work through what a use gave: a check like any other.
void Hip(hipError_t error, const char* what) {
  if (error != hipSuccess)
    Fail(std::string(what) + ": " + hipGetErrorString(error));
}
void HipSetup(hipError_t error, const char* what) {
  Setup(error == hipSuccess, std::string(what) + ": " + hipGetErrorString(error));
}
void Ok(const absl::Status& status, const std::string& what) {
  if (!status.ok())
    Fail(what + ": " + status.ToString());
}
// A refusal for the reason given, not another.
void Refused(const absl::Status& status, absl::StatusCode code, const std::string& text, const std::string& what) {
  Check(
      status.code() == code && status.message().find(text) != absl::string_view::npos,
      what + ": expected a refusal saying \"" + text + "\", got " + status.ToString());
}

VaImportMode g_mode;
bool Keeps() {
  return g_mode != VaImportMode::kPerUse;
}
bool Checks() {
  return g_mode == VaImportMode::kKeptChecked;
}

struct Stream {
  hipStream_t stream{};
  Stream() {
    HipSetup(hipSetDevice(0), "hipSetDevice");
    HipSetup(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking), "hipStreamCreate");
  }
  ~Stream() {
    HipSetup(hipStreamSynchronize(stream), "hipStreamSynchronize");
    HipSetup(hipStreamDestroy(stream), "hipStreamDestroy");
  }
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;
};

// Host memory that is page-locked. A copy on a stream into memory that is not
// has finished when the call returns; into this it is work the stream still
// has to do, which is what a use's completion waits for.
struct Pinned {
  uint8_t* data{nullptr};
  size_t size{0};
  void Need(size_t bytes) {
    if (bytes <= size)
      return;
    if (data)
      HipSetup(hipHostFree(data), "hipHostFree");
    void* fresh = nullptr;
    HipSetup(hipHostMalloc(&fresh, bytes, hipHostMallocDefault), "hipHostMalloc");
    data = static_cast<uint8_t*>(fresh);
    size = bytes;
  }
  ~Pinned() {
    if (data)
      (void)hipHostFree(data);
  }
};

size_t Descriptors() {
  size_t count = 0;
  for ([[maybe_unused]] const auto& entry : std::filesystem::directory_iterator("/proc/self/fd"))
    ++count;
  return count;
}

// ---------------------------------------------------------------------------
// Sums of a frame's visible bytes: the last rows of each plane, the last plane
// first, and then the whole of it. A producer that writes in the order of
// memory writes the first of those last.

constexpr uint64_t kBasis = 1469598103934665603ull, kPrime = 1099511628211ull;
uint64_t Sum(uint64_t sum, const uint8_t* bytes, size_t count) {
  size_t i = 0;
  for (; i + 8 <= count; i += 8) {
    uint64_t word;
    memcpy(&word, bytes + i, 8);
    sum = (sum ^ word) * kPrime;
  }
  for (; i < count; ++i)
    sum = (sum ^ bytes[i]) * kPrime;
  return sum;
}
struct Sums {
  uint64_t tail{kBasis}, whole{kBasis};
  bool operator==(const Sums& other) const {
    return tail == other.tail && whole == other.whole;
  }
};
struct Rows {
  const uint8_t* bytes;
  size_t pitch, row_bytes;
  uint32_t count;
};
uint64_t Sum(uint64_t sum, const Rows& rows) {
  for (uint32_t row = 0; row < rows.count; ++row)
    sum = Sum(sum, rows.bytes + static_cast<size_t>(row) * rows.pitch, rows.row_bytes);
  return sum;
}
constexpr uint32_t kTailRows = 16;

// Reads a frame as an importer does: a use, work on the use's stream, and its
// completion. Nothing here waits for the frame's producer but the use itself.
Sums ReadThroughHip(GstBuffer* buffer, hipStream_t stream, Pinned* host) {
  auto imported = VaHipFrame::Import(buffer, stream, VaHipFrame::Access::kRead);
  Ok(imported.status(), "importing a frame to read it");
  auto& frame = **imported;
  size_t need = 0;
  for (unsigned p = 0; p < frame.plane_count(); ++p)
    need += 2 * (static_cast<size_t>(frame.plane(p).height - 1) * frame.plane(p).pitch + frame.plane(p).row_bytes);
  host->Need(need);
  uint8_t* at = host->data;
  std::vector<Rows> tails, wholes;
  const auto copy = [&](const VaHipFrame::Plane& plane, uint32_t first, std::vector<Rows>* into) {
    const uint32_t rows = plane.height - first;
    const size_t bytes = static_cast<size_t>(rows - 1) * plane.pitch + plane.row_bytes;
    Hip(hipMemcpyAsync(
            at,
            static_cast<const uint8_t*>(plane.data) + static_cast<size_t>(first) * plane.pitch,
            bytes,
            hipMemcpyDeviceToHost,
            stream),
        "hipMemcpyAsync to the host");
    into->push_back({at, plane.pitch, plane.row_bytes, rows});
    at += bytes;
  };
  for (int p = static_cast<int>(frame.plane_count()) - 1; p >= 0; --p)
    copy(frame.plane(p), frame.plane(p).height - std::min(frame.plane(p).height, kTailRows), &tails);
  for (unsigned p = 0; p < frame.plane_count(); ++p)
    copy(frame.plane(p), 0, &wholes);
  Ok(frame.Complete(), "completing a read");
  Sums sums;
  for (const auto& rows : tails)
    sums.tail = Sum(sums.tail, rows);
  for (const auto& rows : wholes)
    sums.whole = Sum(sums.whole, rows);
  return sums;
}

// ---------------------------------------------------------------------------
// Pipelines.

// fakesink answers no allocation query, and a DMA-BUF output is not negotiated
// without video layout metadata.
GstPadProbeReturn TakesVideoMeta(GstPad*, GstPadProbeInfo* info, gpointer) {
  auto* query = GST_PAD_PROBE_INFO_QUERY(info);
  if (GST_QUERY_TYPE(query) != GST_QUERY_ALLOCATION)
    return GST_PAD_PROBE_OK;
  gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
  return GST_PAD_PROBE_HANDLED;
}
GstElement* Launch(const std::string& text) {
  GError* error = nullptr;
  auto* pipeline = gst_parse_launch(text.c_str(), &error);
  Setup(pipeline && !error, std::string("cannot make a pipeline: ") + (error ? error->message : "") + "\n" + text);
  if (auto* tap = gst_bin_get_by_name(GST_BIN(pipeline), "tap")) {
    auto* pad = gst_element_get_static_pad(tap, "sink");
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM, TakesVideoMeta, nullptr, nullptr);
    gst_object_unref(pad);
    gst_object_unref(tap);
  }
  return pipeline;
}
void Tap(GstElement* pipeline, GCallback handoff, gpointer data) {
  auto* tap = gst_bin_get_by_name(GST_BIN(pipeline), "tap");
  g_signal_connect(tap, "handoff", handoff, data);
  gst_object_unref(tap);
}
// A pipeline's own error, if it has posted one.
void NoError(GstBus* bus, GstMessage* message) {
  if (!message || GST_MESSAGE_TYPE(message) != GST_MESSAGE_ERROR)
    return;
  GError* error = nullptr;
  gchar* debug = nullptr;
  gst_message_parse_error(message, &error, &debug);
  Setup(false, std::string("a pipeline failed: ") + error->message + ": " + (debug ? debug : ""));
}
void PlayToEnd(GstElement* pipeline) {
  Setup(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "a pipeline did not start");
  auto* bus = gst_element_get_bus(pipeline);
  auto* message = gst_bus_timed_pop_filtered(
      bus, 300 * GST_SECOND, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
  Setup(message != nullptr, "a pipeline did not finish in five minutes");
  NoError(bus, message);
  gst_message_unref(message);
  gst_object_unref(bus);
}
void Stop(GstElement* pipeline) {
  Setup(gst_element_set_state(pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE, "a pipeline did not stop");
}

struct Video {
  std::string codec, format, drm;
  unsigned width, height, frames;
  std::string file;
  std::vector<Sums> reference;
};
const std::string& Scratch() {
  static const std::string directory = [] {
    const char* test = getenv("TEST_TMPDIR");
    return std::string(test ? test : g_get_tmp_dir());
  }();
  return directory;
}
std::string Decode(const Video& video) {
  return "filesrc location=" + video.file + " ! " + video.codec + "parse ! va" + video.codec + "dec";
}
// The frames as the readers deliver them: the decoder, then a linear DMA-BUF
// surface the postprocessor copies each one into.
std::string AsReadersDo(const Video& video) {
  return Decode(video) + " ! vapostproc disable-passthrough=true ! video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format=" +
      video.drm + " ! identity name=tap signal-handoffs=true ! fakesink sync=false";
}

// A stream in which every 8x8 block of luma changes with every frame, and what
// each of its frames is by the decoder's own download into host memory, which
// no import has a part in.
Video Make(const std::string& codec, unsigned width, unsigned height, unsigned frames) {
  Video video;
  video.codec = codec;
  video.format = codec == "h265" ? "P010_10LE" : "NV12";
  video.drm = codec == "h265" ? "P010" : "NV12";
  video.width = width;
  video.height = height;
  video.frames = frames;
  video.file = Scratch() + "/va-import-" + std::to_string(getpid()) + "-" + std::to_string(width) + "." + codec;
  {
    auto* pipeline = Launch(
        "videotestsrc num-buffers=" + std::to_string(frames) + " pattern=snow ! video/x-raw,format=I420,width=" +
        std::to_string(width / 8) + ",height=" + std::to_string(height / 8) +
        ",framerate=30/1 ! videoscale method=nearest-neighbour ! videoconvert ! video/x-raw,format=" + video.format +
        ",width=" + std::to_string(width) + ",height=" + std::to_string(height) +
        " ! vapostproc ! video/x-raw(memory:VAMemory),format=" + video.format + " ! va" + codec + "enc ! " + codec +
        "parse ! video/x-" + codec + ",stream-format=byte-stream ! filesink location=" + video.file);
    PlayToEnd(pipeline);
    Stop(pipeline);
    gst_object_unref(pipeline);
  }
  struct Host {
    Video* video;
    GstVideoInfo info;
    bool known{false};
  } host{&video, {}, false};
  auto* pipeline = Launch(
      Decode(video) + " ! video/x-raw,format=" + video.format +
      " ! identity name=tap signal-handoffs=true ! fakesink sync=false");
  Tap(
      pipeline,
      G_CALLBACK(+[](GstElement* element, GstBuffer* buffer, gpointer data) {
        auto& host = *static_cast<Host*>(data);
        if (!host.known) {
          auto* pad = gst_element_get_static_pad(element, "sink");
          auto* caps = gst_pad_get_current_caps(pad);
          Setup(caps && gst_video_info_from_caps(&host.info, caps), "no caps for the decoder's download");
          gst_caps_unref(caps);
          gst_object_unref(pad);
          host.known = true;
        }
        GstVideoFrame frame;
        Setup(gst_video_frame_map(&frame, &host.info, buffer, GST_MAP_READ), "cannot map the decoder's download");
        const size_t sample = GST_VIDEO_INFO_FORMAT(&host.info) == GST_VIDEO_FORMAT_P010_10LE ? 2 : 1;
        Sums sums;
        for (int p = 1; p >= 0; --p) {
          const uint32_t rows = p ? host.info.height / 2 : host.info.height;
          const uint32_t tail = std::min(rows, kTailRows);
          const auto pitch = static_cast<size_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&frame, p));
          const auto* bytes = static_cast<const uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, p));
          sums.tail = Sum(sums.tail, Rows{bytes + (rows - tail) * pitch, pitch, host.info.width * sample, tail});
        }
        for (int p = 0; p < 2; ++p) {
          const uint32_t rows = p ? host.info.height / 2 : host.info.height;
          const auto pitch = static_cast<size_t>(GST_VIDEO_FRAME_PLANE_STRIDE(&frame, p));
          const auto* bytes = static_cast<const uint8_t*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, p));
          sums.whole = Sum(sums.whole, Rows{bytes, pitch, host.info.width * sample, rows});
        }
        gst_video_frame_unmap(&frame);
        host.video->reference.push_back(sums);
      }),
      &host);
  PlayToEnd(pipeline);
  Stop(pipeline);
  gst_object_unref(pipeline);
  Setup(video.reference.size() == frames, "the decoder did not download every frame");
  Setup(
      static_cast<unsigned>(host.info.width) == width && static_cast<unsigned>(host.info.height) == height,
      "the decoder's download has another size");
  // A read of a surface's earlier frame has to be another sum, or it would pass.
  for (unsigned i = 1; i < frames; ++i) {
    Setup(
        video.reference[i].whole != video.reference[i - 1].whole && video.reference[i].tail != video.reference[i - 1].tail,
        "two frames of the stream are the same");
  }
  return video;
}

// HIP and VA work beside a case, for a busy GPU: both running before the case
// starts, and both still at work when it ends.
class Load {
 public:
  explicit Load(const Video& video) {
    hip_ = std::thread([this] {
      Stream stream;
      const size_t bytes = 32u << 20;
      void *a = nullptr, *b = nullptr;
      HipSetup(hm::gpu::AllocateDeviceReady(&a, bytes), "hipMalloc");
      HipSetup(hm::gpu::AllocateDeviceReady(&b, bytes), "hipMalloc");
      int value = 0;
      while (!stop_) {
        HipSetup(hipMemsetAsync(a, ++value & 255, bytes, stream.stream), "hipMemsetAsync");
        HipSetup(hipMemcpyAsync(b, a, bytes, hipMemcpyDeviceToDevice, stream.stream), "hipMemcpyAsync");
        HipSetup(hipStreamSynchronize(stream.stream), "hipStreamSynchronize");
        ++hip_rounds_;
      }
      HipSetup(hm::gpu::FreeDeviceReady(a), "hipFree");
      HipSetup(hm::gpu::FreeDeviceReady(b), "hipFree");
    });
    va_ = Launch(
        "multifilesrc location=" + video.file + " loop=true ! " + video.codec + "parse ! va" + video.codec +
        "dec ! vapostproc ! video/x-raw(memory:VAMemory),width=640,height=368 ! identity name=tap "
        "signal-handoffs=true ! fakesink sync=false");
    Tap(
        va_,
        G_CALLBACK(+[](GstElement*, GstBuffer*, gpointer data) { ++*static_cast<std::atomic<unsigned long>*>(data); }),
        &va_frames_);
    Setup(gst_element_set_state(va_, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "the load did not start");
    const gint64 until = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
    while (!hip_rounds_ || va_frames_ < 4) {
      Setup(g_get_monotonic_time() < until, "the load beside a case did not get going");
      g_usleep(1000);
    }
    hip_started_ = hip_rounds_;
    va_started_ = va_frames_;
  }
  ~Load() {
    const auto hip = hip_rounds_ - hip_started_;
    const auto va = va_frames_ - va_started_;
    auto* bus = gst_element_get_bus(va_);
    NoError(bus, gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR));
    gst_object_unref(bus);
    stop_ = true;
    hip_.join();
    Stop(va_);
    gst_object_unref(va_);
    Setup(
        hip >= 4 && va >= 16,
        "the load beside a case did too little while it ran: " + std::to_string(hip) + " rounds of HIP work and " +
            std::to_string(va) + " frames of VA work");
  }

 private:
  std::atomic<bool> stop_{false};
  std::atomic<unsigned long> hip_rounds_{0}, va_frames_{0};
  unsigned long hip_started_{0}, va_started_{0};
  std::thread hip_;
  GstElement* va_{};
};

// ---------------------------------------------------------------------------
// Many frames through a pool of K surfaces.

// A stream can change its pool as it runs: gst-va 1.24 gives a stream that was
// stopped and started again a new pool at its next keyframe. The surfaces of
// the pool it leaves come back within a few frames and take their imports with
// them, and the new pool's are imported as they are first used. This many
// frames after a change the stream has settled.
constexpr unsigned kSettled = 16;
struct Streamed {
  const Video* video;
  hipStream_t stream;
  Pinned host;
  std::deque<GstBuffer*> recent; // So that the pool has several surfaces in use at once.
  unsigned frames{0};
  unsigned keep_at{~0u};
  GstBuffer* kept{nullptr};
  // The pool the frames come from now, when it last changed, and its surfaces seen.
  GstBufferPool* pool{nullptr};
  unsigned pool_changed_at{0}, pool_changes{0};
  std::set<GstMemory*> surfaces;
  // The last frame at which an import was made or freed.
  uint64_t made{0}, freed{0};
  unsigned changed_at{0};
};
void OnFrame(GstElement*, GstBuffer* buffer, gpointer data) {
  auto& run = *static_cast<Streamed*>(data);
  HipSetup(hipSetDevice(0), "hipSetDevice");
  Setup(run.frames < run.video->reference.size(), "the readers' path gave more frames than the stream has");
  // The decoder's thread, the moment the postprocessor hands the frame over.
  const auto sums = ReadThroughHip(buffer, run.stream, &run.host);
  Check(
      sums == run.video->reference[run.frames],
      "frame " + std::to_string(run.frames) + " read through HIP is not the frame the decoder made: " +
          (sums.whole == (run.frames ? run.video->reference[run.frames - 1].whole : 0)
               ? "it is the frame before it"
               : "it was read before its producer finished, or from other storage"));
  if (buffer->pool != run.pool) {
    if (run.pool)
      ++run.pool_changes;
    run.pool = buffer->pool;
    run.pool_changed_at = run.frames;
    run.surfaces.clear();
  }
  run.surfaces.insert(gst_buffer_peek_memory(buffer, 0));
  const auto counts = VaImportCountsNow();
  if (counts.made != run.made || counts.freed != run.freed)
    run.changed_at = run.frames;
  run.made = counts.made;
  run.freed = counts.freed;
  if (run.frames == run.keep_at)
    run.kept = gst_buffer_ref(buffer);
  run.recent.push_back(gst_buffer_ref(buffer));
  if (run.recent.size() > 3) {
    gst_buffer_unref(run.recent.front());
    run.recent.pop_front();
  }
  ++run.frames;
}
void Release(Streamed* run) {
  for (auto* buffer : run->recent)
    gst_buffer_unref(buffer);
  run->recent.clear();
}

// What a stream cost, from before its first frame to its end. Once it has
// settled on a pool no import is made and none is freed, and the imports alive
// are those of that pool's surfaces.
void CheckStream(
    const hm::gpu::VaImportCounts& before,
    const hm::gpu::VaImportCounts& after,
    const Streamed& run,
    const std::string& what) {
  const auto made = after.made - before.made, freed = after.freed - before.freed;
  if (Keeps()) {
    Check(
        run.changed_at < run.pool_changed_at + kSettled,
        what + ": an import was made or freed at frame " + std::to_string(run.changed_at) +
            ", in a stream settled since frame " + std::to_string(run.pool_changed_at + kSettled));
    Check(after.kept == run.surfaces.size(), what + ": one import alive for each surface in use, no more");
    Check(made - freed == after.kept - before.kept, what + ": imports made, freed and alive do not add up");
    Check(
        after.checked - before.checked == (Checks() ? run.frames - made : 0),
        what + ": every use after a surface's first is checked, in the checking mode alone");
  } else {
    Check(made == run.frames && freed == run.frames, what + ": an import for each use, freed with it");
    Check(after.kept == 0 && after.checked == before.checked, what + ": nothing kept and nothing checked");
  }
}
// The same for uses that are not a stream: `uses` of `surfaces` surfaces that nothing had imported.
void CheckCost(
    const hm::gpu::VaImportCounts& before,
    const hm::gpu::VaImportCounts& after,
    uint64_t uses,
    uint64_t surfaces,
    const std::string& what) {
  if (Keeps()) {
    Check(after.made - before.made == surfaces, what + ": one import for each surface, no more");
    Check(after.freed == before.freed, what + ": an import was freed while its pool ran");
    Check(after.kept == before.kept + surfaces, what + ": every surface keeps its import");
    Check(
        after.checked - before.checked == (Checks() ? uses - surfaces : 0),
        what + ": every use after a surface's first is checked, in the checking mode alone");
  } else {
    Check(after.made - before.made == uses, what + ": an import for each use");
    Check(after.freed - before.freed == uses, what + ": each use's import freed with it");
    Check(after.kept == 0 && after.checked == before.checked, what + ": nothing kept and nothing checked");
  }
}

void ManyFrames(const Video& video, bool busy) {
  const std::string what = video.format + (busy ? ", busy" : ", idle");
  std::unique_ptr<Load> load;
  if (busy)
    load = std::make_unique<Load>(video);
  Stream stream;
  Streamed run{&video, stream.stream};
  auto* pipeline = Launch(AsReadersDo(video));
  Tap(pipeline, G_CALLBACK(OnFrame), &run);
  size_t surfaces[2];
  unsigned settled[2], pool_changes[2];
  // Twice: the pool stops and starts again, which every chapter change does.
  for (int pass = 0; pass < 2; ++pass) {
    const std::string which = what + (pass ? ", restarted" : "");
    const auto before = VaImportCountsNow();
    Check(before.kept == 0, which + ": imports alive before the stream");
    run.frames = 0;
    run.changed_at = 0;
    run.made = before.made;
    run.freed = before.freed;
    run.pool = nullptr;
    run.pool_changed_at = 0;
    run.pool_changes = 0;
    run.surfaces.clear();
    PlayToEnd(pipeline);
    Check(run.frames == video.frames, which + ": frames were lost");
    surfaces[pass] = run.surfaces.size();
    settled[pass] = run.changed_at;
    pool_changes[pass] = run.pool_changes;
    // Long enough settled that every surface was used again and again.
    Check(
        surfaces[pass] >= 2 && run.frames >= run.pool_changed_at + kSettled + 8 * surfaces[pass],
        which + ": the stream did not reuse its surfaces");
    CheckStream(before, VaImportCountsNow(), run, which);
    // The pool stops: every import goes with its surface.
    Release(&run);
    Stop(pipeline);
    const auto stopped = VaImportCountsNow();
    Check(stopped.kept == 0, which + ": an import outlived its pool's stop");
    Check(stopped.made - before.made == stopped.freed - before.freed, which + ": an import was made and not freed");
  }
  gst_object_unref(pipeline);
  Check(VaImportCountsNow().kept == 0, what + ": an import outlived its pipeline");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": " << what << ": " << video.frames << " frames through "
            << surfaces[0] << " surfaces, then again through " << surfaces[1]
            << ", each the frame the decoder made; the last import made or freed at frames " << settled[0] << " and "
            << settled[1] << ", the pool changed " << pool_changes[0] << " and " << pool_changes[1] << " times"
            << std::endl;
}

// A frame held past the stop, read again and released on other threads, after
// the stream that imported it and the pipeline that made it are gone.
void HeldPastTheStop(const Video& video) {
  const unsigned at = 20;
  auto stream = std::make_unique<Stream>();
  Streamed run{&video, stream->stream};
  run.keep_at = at;
  auto* pipeline = Launch(AsReadersDo(video));
  Tap(pipeline, G_CALLBACK(OnFrame), &run);
  const auto before = VaImportCountsNow();
  PlayToEnd(pipeline);
  Setup(run.kept != nullptr, "no frame was held");
  Release(&run);
  Stop(pipeline);
  gst_object_unref(pipeline);
  stream.reset();
  // GStreamer stops a pool when the last buffer out of it comes back, so until
  // then the held frame's import is alive, and the pool's others may be.
  const auto held = VaImportCountsNow().kept;
  Check(Keeps() ? held >= 1 : held == 0, "the held frame's import outlives the stop");
  const auto made = VaImportCountsNow().made;
  std::thread([&] {
    Stream other;
    Pinned host;
    Check(
        ReadThroughHip(run.kept, other.stream, &host) == video.reference[at],
        "a frame held past its pool's stop no longer reads as the frame it was");
  }).join();
  Check(VaImportCountsNow().made == made + (Keeps() ? 0u : 1u), "the held frame was imported again");
  const auto freed = VaImportCountsNow().freed;
  // A thread that has never used HIP, and has no stream: the import frees itself.
  std::thread([&] { gst_buffer_unref(run.kept); }).join();
  const auto after = VaImportCountsNow();
  Check(after.kept == 0, "the held frame's import outlived the frame");
  Check(after.freed == freed + held, "the held frame's import was not freed with it");
  Check(after.made - before.made == after.freed - before.freed, "an import was made and not freed");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": a frame held past the stop, with " << held
            << " imports alive, read and released on other threads" << std::endl;
}

// ---------------------------------------------------------------------------
// Output surfaces.

GstVideoInfo Info(GstVideoFormat format, unsigned width, unsigned height) {
  GstVideoInfo info{};
  Setup(gst_video_info_set_format(&info, format, width, height), "cannot describe an output format");
  info.fps_n = 25;
  info.fps_d = 1;
  info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
  Setup(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "cannot describe an output's colour");
  return info;
}
std::unique_ptr<hm::gpu::VaOutputPool> Pool(GstVideoFormat format, unsigned width, unsigned height, unsigned buffers) {
  auto pool = hm::gpu::VaOutputPool::Create(0, Info(format, width, height), buffers);
  Setup(pool.ok(), "creating an output pool: " + pool.status().ToString());
  return std::move(pool).value();
}
GstBuffer* Acquire(hm::gpu::VaOutputPool* pool) {
  auto buffer = pool->Acquire();
  Setup(buffer.ok(), "acquiring an output surface: " + buffer.status().ToString());
  return *buffer;
}

// Two threads that both use a surface first, at once. The facility calls
// HoldFirstUsers from a use that found no import on its surface, before that
// use takes the lock to make one: the first to arrive waits there for the
// second, so both have found none before either imports.
std::atomic<int> g_first_users{0};
void HoldFirstUsers() {
  ++g_first_users;
  const gint64 until = g_get_monotonic_time() + 30 * G_USEC_PER_SEC;
  while (g_first_users < 2)
    Check(g_get_monotonic_time() < until, "only one of two first users found its surface without an import");
}
void TwoFirstUsers() {
  const unsigned count = 12;
  auto pool = Pool(GST_VIDEO_FORMAT_NV12, 640, 360, count);
  std::vector<GstBuffer*> buffers;
  for (unsigned i = 0; i < count; ++i)
    buffers.push_back(Acquire(pool.get()));
  hm::gpu::va_import_testing::SetFirstUseHook(HoldFirstUsers);
  for (auto* buffer : buffers) {
    const auto before = VaImportCountsNow();
    g_first_users = 0;
    std::atomic<int> ready{0};
    std::atomic<bool> go{false};
    void* data[2]{};
    std::thread users[2];
    for (int user = 0; user < 2; ++user) {
      users[user] = std::thread([&, user] {
        Stream stream;
        ++ready;
        while (!go) {
        }
        auto frame = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead);
        Ok(frame.status(), "one of two first users");
        data[user] = (*frame)->plane(0).data;
        Ok((*frame)->Complete(), "completing one of two first users");
      });
    }
    while (ready != 2) {
    }
    go = true;
    users[0].join();
    users[1].join();
    const auto after = VaImportCountsNow();
    if (Keeps()) {
      Check(g_first_users == 2, "two first users did not both find their surface without an import");
      Check(after.made == before.made + 1, "two first users of a surface made other than one import");
      Check(data[0] && data[0] == data[1], "two users of a surface were given different imports");
      Check(after.kept == before.kept + 1 && after.freed == before.freed, "the one import was not kept");
    } else {
      Check(g_first_users == 0, "a use that imports for itself looked for a kept import");
      Check(after.made == before.made + 2 && after.freed == before.freed + 2, "each use imports for itself");
    }
  }
  hm::gpu::va_import_testing::SetFirstUseHook(nullptr);
  for (auto* buffer : buffers)
    gst_buffer_unref(buffer);
  pool.reset();
  Check(VaImportCountsNow().kept == 0, "an import outlived its output pool");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": two first users of each of " << count << " surfaces"
            << std::endl;
}

uint8_t Pattern(unsigned round, unsigned plane, size_t x, size_t y) {
  return static_cast<uint8_t>(x * 7 + y * 13 + round * 29 + plane * 101 + 3);
}
struct Planes {
  unsigned count;
  size_t row_bytes[2];
  uint32_t rows[2];
  VaHipFrame::Format format;
};
Planes Shape(GstVideoFormat format, unsigned width, unsigned height) {
  const bool ten_bit = format == GST_VIDEO_FORMAT_P010_10LE;
  const size_t sample = ten_bit ? 2 : 1;
  return {2,
          {width * sample, width * sample},
          {height, height / 2},
          ten_bit ? VaHipFrame::Format::kP010 : VaHipFrame::Format::kNv12};
}

// Work on the device for a use to wait for. A copy on a stream from host
// memory that is not page-locked has finished when the call returns, so a
// write is made from device memory here, behind work that takes the stream a
// while: when the use ends, its write has not begun.
class Staging {
 public:
  Staging() {
    HipSetup(hipSetDevice(0), "hipSetDevice");
    HipSetup(hm::gpu::AllocateDeviceReady(&slow_, kSlow), "hipMalloc");
  }
  ~Staging() {
    for (auto* pattern : patterns_)
      (void)hm::gpu::FreeDeviceReady(pattern);
    (void)hm::gpu::FreeDeviceReady(slow_);
  }
  Staging(const Staging&) = delete;
  Staging& operator=(const Staging&) = delete;
  void Delay(hipStream_t stream) {
    for (int i = 0; i < 2; ++i)
      HipSetup(hipMemsetAsync(slow_, ++value_ & 255, kSlow, stream), "hipMemsetAsync");
  }
  // Rows [first, last) of one plane's pattern, on the device.
  void* Rows(unsigned round, unsigned plane, size_t row_bytes, uint32_t first, uint32_t last) {
    std::vector<uint8_t> host(row_bytes * (last - first));
    for (uint32_t y = first; y < last; ++y)
      for (size_t x = 0; x < row_bytes; ++x)
        host[(y - first) * row_bytes + x] = Pattern(round, plane, x, y);
    void* device = nullptr;
    HipSetup(hm::gpu::AllocateDeviceReady(&device, host.size()), "hipMalloc");
    HipSetup(hipMemcpy(device, host.data(), host.size(), hipMemcpyHostToDevice), "hipMemcpy to the device");
    patterns_.push_back(device);
    return device;
  }

 private:
  static constexpr size_t kSlow = size_t{256} << 20;
  void* slow_{nullptr};
  int value_{0};
  std::vector<void*> patterns_;
};
// Queues a write of a pattern into rows [first, last) of one plane of a use.
void Write(VaHipFrame* frame, hipStream_t stream, Staging* staging, unsigned plane, uint32_t first, uint32_t last,
           unsigned round) {
  const auto& target = frame->plane(plane);
  Hip(hipMemcpy2DAsync(
          static_cast<uint8_t*>(target.data) + static_cast<size_t>(first) * target.pitch,
          target.pitch,
          staging->Rows(round, plane, target.row_bytes, first, last),
          target.row_bytes,
          target.row_bytes,
          last - first,
          hipMemcpyDeviceToDevice,
          stream),
      "hipMemcpy2DAsync to a surface");
}
// What the surface holds, by a CPU mapping of its DMA-BUF: gst-va waits for the
// surface and GStreamer brackets the access, and HIP has no part in it. So it
// waits for no HIP work: what a use did not wait for is not there yet.
void ExpectThroughCpu(GstBuffer* buffer, const Planes& shape, const std::function<unsigned(unsigned, uint32_t)>& round,
                      const std::string& what) {
  const auto* meta = gst_buffer_get_video_meta(buffer);
  Setup(meta && gst_buffer_n_memory(buffer) == 1, "an output surface of one memory with its layout");
  GstMapInfo map;
  Setup(gst_buffer_map(buffer, &map, GST_MAP_READ), "cannot map an output surface for the CPU");
  for (unsigned p = 0; p < shape.count; ++p) {
    for (uint32_t y = 0; y < shape.rows[p]; ++y) {
      const uint8_t* row = map.data + meta->offset[p] + static_cast<size_t>(y) * meta->stride[p];
      for (size_t x = 0; x < shape.row_bytes[p]; ++x) {
        if (row[x] != Pattern(round(p, y), p, x, y)) {
          Fail(
              what + ": plane " + std::to_string(p) + " row " + std::to_string(y) + " byte " + std::to_string(x) +
              " of the surface is not what HIP wrote there");
        }
      }
    }
  }
  gst_buffer_unmap(buffer, &map);
}

void Writes(GstVideoFormat format) {
  const unsigned width = 640, height = 360, surfaces = 3, rounds = 12;
  const auto shape = Shape(format, width, height);
  const std::string what = std::string("writes, ") + gst_video_format_to_string(format);
  auto pool = Pool(format, width, height, surfaces);
  Staging staging;
  const auto before = VaImportCountsNow();
  std::set<GstMemory*> seen;
  {
    Stream stream;
    // A pool hands back the surface released last. Releasing only the oldest
    // of those still out sends the frames round all three.
    std::deque<GstBuffer*> before_it;
    for (unsigned round = 0; round < rounds; ++round) {
      if (before_it.size() == surfaces) {
        gst_buffer_unref(before_it.front());
        before_it.pop_front();
      }
      auto* buffer = Acquire(pool.get());
      seen.insert(gst_buffer_peek_memory(buffer, 0));
      {
        auto frame = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite);
        Ok(frame.status(), what + ": importing to write");
        Check((*frame)->format() == shape.format, what + ": the format of a use");
        Check((*frame)->plane_count() == shape.count, what + ": plane count");
        Check((*frame)->width() == width && (*frame)->height() == height, what + ": the size of a use");
        staging.Delay(stream.stream);
        for (unsigned p = 0; p < shape.count; ++p) {
          Check(
              (*frame)->plane(p).row_bytes == shape.row_bytes[p] && (*frame)->plane(p).height == shape.rows[p],
              what + ": plane shape");
          Write(frame->get(), stream.stream, &staging, p, 0, shape.rows[p], round);
        }
        // Both ways a use ends: its completion, and its destructor's. Either waits for the write.
        if (round % 2)
          Ok((*frame)->Complete(), what + ": completing a write");
        frame->reset();
      }
      ExpectThroughCpu(buffer, shape, [round](unsigned, uint32_t) { return round; }, what);
      before_it.push_back(buffer);
    }
    for (auto* buffer : before_it)
      gst_buffer_unref(buffer);
  }
  Check(seen.size() == surfaces && rounds >= 3 * seen.size(), what + ": the frames did not go round the pool");
  CheckCost(before, VaImportCountsNow(), rounds, seen.size(), what);

  // One surface, three users on three threads and three streams: a writer, a
  // second writer over part of it, and a reader.
  auto* buffer = Acquire(pool.get());
  const uint32_t half = shape.rows[0] / 2;
  const auto imports = VaImportCountsNow().made;
  const bool first_use = !seen.count(gst_buffer_peek_memory(buffer, 0));
  std::thread([&] {
    Stream stream;
    auto frame = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite);
    Ok(frame.status(), what + ": the first writer");
    staging.Delay(stream.stream);
    for (unsigned p = 0; p < shape.count; ++p)
      Write(frame->get(), stream.stream, &staging, p, 0, shape.rows[p], 100);
    Ok((*frame)->Complete(), what + ": the first writer's completion");
  }).join();
  std::thread([&] {
    Stream stream;
    auto frame = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite);
    Ok(frame.status(), what + ": the second writer");
    staging.Delay(stream.stream);
    Write(frame->get(), stream.stream, &staging, 0, half, shape.rows[0], 200);
    // This one ends without a completion of its own.
  }).join();
  std::thread([&] {
    Stream stream;
    Pinned host;
    auto frame = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead);
    Ok(frame.status(), what + ": the reader");
    size_t bytes = 0;
    for (unsigned p = 0; p < shape.count; ++p)
      bytes += (*frame)->plane(p).row_bytes * (*frame)->plane(p).height;
    host.Need(bytes);
    memset(host.data, 0, bytes);
    // Every copy is queued behind work the stream has yet to do, and the use is completed once.
    staging.Delay(stream.stream);
    size_t at = 0;
    for (unsigned p = 0; p < shape.count; ++p) {
      const auto& plane = (*frame)->plane(p);
      Hip(hipMemcpy2DAsync(
              host.data + at,
              plane.row_bytes,
              plane.data,
              plane.pitch,
              plane.row_bytes,
              plane.height,
              hipMemcpyDeviceToHost,
              stream.stream),
          "hipMemcpy2DAsync from a surface");
      at += plane.row_bytes * plane.height;
    }
    Ok((*frame)->Complete(), what + ": the reader's completion");
    at = 0;
    for (unsigned p = 0; p < shape.count; ++p) {
      const auto& plane = (*frame)->plane(p);
      for (uint32_t y = 0; y < plane.height; ++y)
        for (size_t x = 0; x < plane.row_bytes; ++x)
          Check(
              host.data[at + y * plane.row_bytes + x] == Pattern(p == 0 && y >= half ? 200 : 100, p, x, y),
              what + ": a reader did not see what the two writers before it wrote");
      at += plane.row_bytes * plane.height;
    }
  }).join();
  ExpectThroughCpu(
      buffer, shape, [half](unsigned p, uint32_t y) { return p == 0 && y >= half ? 200u : 100u; }, what + ", three users");
  Check(
      VaImportCountsNow().made == imports + (Keeps() ? (first_use ? 1u : 0u) : 3u),
      what + ": three users of one surface made the wrong number of imports");

  // A write needs the buffer to itself, and the buffer's memory to itself.
  {
    Stream stream;
    auto* shared = gst_buffer_ref(buffer);
    Refused(
        VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite).status(),
        absl::StatusCode::kInvalidArgument,
        "exclusively owned",
        what + ": a shared buffer imported to write");
    Ok(VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead).status(), what + ": a shared buffer read");
    gst_buffer_unref(shared);
    // Another buffer of the same surface: this one is still its only holder's, and its memory is not.
    auto* other = gst_buffer_new();
    gst_buffer_append_memory(other, gst_memory_ref(gst_buffer_peek_memory(buffer, 0)));
    Setup(gst_buffer_is_writable(buffer), "a buffer with one holder");
    Refused(
        VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite).status(),
        absl::StatusCode::kInvalidArgument,
        "exclusively owned",
        what + ": a buffer whose memory is shared imported to write");
    Ok(VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead).status(),
       what + ": a buffer whose memory is shared read");
    gst_buffer_unref(other);
    Ok(VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kWrite).status(),
       what + ": a buffer that is its holder's alone again");
  }
  gst_buffer_unref(buffer);
  pool.reset();
  Check(VaImportCountsNow().kept == 0, what + ": an import outlived its output pool");

  // A surface whose first use reads it and whose second writes it: one import serves both.
  {
    auto one = Pool(format, width, height, 1);
    auto* surface = Acquire(one.get());
    Stream stream;
    const auto made = VaImportCountsNow().made;
    Ok(VaHipFrame::Import(surface, stream.stream, VaHipFrame::Access::kRead).status(), what + ": a first use that reads");
    {
      auto frame = VaHipFrame::Import(surface, stream.stream, VaHipFrame::Access::kWrite);
      Ok(frame.status(), what + ": a write after a first use that read");
      staging.Delay(stream.stream);
      for (unsigned p = 0; p < shape.count; ++p)
        Write(frame->get(), stream.stream, &staging, p, 0, shape.rows[p], 300);
      Ok((*frame)->Complete(), what + ": completing a write after a read");
    }
    ExpectThroughCpu(surface, shape, [](unsigned, uint32_t) { return 300u; }, what + ", written after it was read");
    Check(VaImportCountsNow().made == made + (Keeps() ? 1u : 2u), what + ": a read and then a write of one surface");
    gst_buffer_unref(surface);
  }
  Check(VaImportCountsNow().kept == 0, what + ": an import outlived its output pool");

  // A use holds its buffer. With every other reference gone and the pool
  // stopped, the surface and the import behind the use stay until the use ends.
  {
    auto one = Pool(format, width, height, 2);
    auto* surface = Acquire(one.get());
    Stream stream;
    Pinned host;
    {
      auto frame = VaHipFrame::Import(surface, stream.stream, VaHipFrame::Access::kWrite);
      Ok(frame.status(), what + ": a write before the last reference");
      for (unsigned p = 0; p < shape.count; ++p)
        Write(frame->get(), stream.stream, &staging, p, 0, shape.rows[p], 400);
      Ok((*frame)->Complete(), what + ": completing a write before the last reference");
    }
    auto frame = VaHipFrame::Import(surface, stream.stream, VaHipFrame::Access::kRead);
    Ok(frame.status(), what + ": the use that will hold the last reference");
    gst_buffer_unref(surface);
    one.reset();
    Check(
        VaImportCountsNow().kept == (Keeps() ? 1u : 0u),
        what + ": the import behind a use went while the use was alive");
    size_t bytes = 0;
    for (unsigned p = 0; p < shape.count; ++p)
      bytes += (*frame)->plane(p).row_bytes * (*frame)->plane(p).height;
    host.Need(bytes);
    memset(host.data, 0, bytes);
    size_t at = 0;
    for (unsigned p = 0; p < shape.count; ++p) {
      const auto& plane = (*frame)->plane(p);
      Hip(hipMemcpy2DAsync(
              host.data + at,
              plane.row_bytes,
              plane.data,
              plane.pitch,
              plane.row_bytes,
              plane.height,
              hipMemcpyDeviceToHost,
              stream.stream),
          "hipMemcpy2DAsync from a surface only its use holds");
      at += plane.row_bytes * plane.height;
    }
    Ok((*frame)->Complete(), what + ": completing the use that holds the last reference");
    at = 0;
    for (unsigned p = 0; p < shape.count; ++p) {
      const auto& plane = (*frame)->plane(p);
      for (uint32_t y = 0; y < plane.height; ++y)
        for (size_t x = 0; x < plane.row_bytes; ++x)
          Check(
              host.data[at + y * plane.row_bytes + x] == Pattern(400, p, x, y),
              what + ": a surface only its use holds no longer reads as it was written");
      at += plane.row_bytes * plane.height;
    }
    frame->reset();
    Check(VaImportCountsNow().kept == 0 && VaImportCountsNow().uses == 0, what + ": the last reference left an import");
  }
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": " << what << ": " << rounds << " frames through " << seen.size()
            << " surfaces, three users of one, a write after a read, and a use that holds the last reference"
            << std::endl;
}

// ---------------------------------------------------------------------------
// What a driver exports, altered on its way in.

VaExportedLayout g_exported{};
unsigned g_exports = 0;
std::function<void(VaExportedLayout*)> g_alter;
void OnExport(VaExportedLayout* layout) {
  g_exported = *layout;
  ++g_exports;
  if (g_alter)
    g_alter(layout);
}

// What the driver exports for a buffer's surface, asked by this test itself.
VaExportedLayout AskedOfTheDriver(GstBuffer* buffer) {
  auto* display = gst_va_buffer_peek_display(buffer);
  Setup(display != nullptr, "a buffer that is no VA surface");
  VADRMPRIMESurfaceDescriptor descriptor{};
  Setup(
      vaExportSurfaceHandle(
          gst_va_display_get_va_dpy(display),
          gst_va_buffer_get_surface(buffer),
          VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
          VA_EXPORT_SURFACE_READ_ONLY | VA_EXPORT_SURFACE_COMPOSED_LAYERS,
          &descriptor) == VA_STATUS_SUCCESS,
      "the driver did not export a surface to the test");
  Setup(descriptor.num_objects >= 1 && descriptor.num_objects <= 4 && descriptor.num_layers == 1,
        "the driver exported something this suite does not expect");
  VaExportedLayout layout{};
  layout.fourcc = descriptor.fourcc;
  layout.width = descriptor.width;
  layout.height = descriptor.height;
  layout.object_count = descriptor.num_objects;
  layout.layer_count = descriptor.num_layers;
  layout.layer_format = descriptor.layers[0].drm_format;
  layout.plane_count = descriptor.layers[0].num_planes;
  for (unsigned i = 0; i < descriptor.num_objects; ++i) {
    struct stat identity {};
    Setup(fstat(descriptor.objects[i].fd, &identity) == 0, "fstat of an exported descriptor");
    layout.objects[i] = {identity.st_dev, identity.st_ino, descriptor.objects[i].drm_format_modifier,
                         descriptor.objects[i].size};
    close(descriptor.objects[i].fd);
  }
  for (unsigned i = 0; i < layout.plane_count && i < 4; ++i)
    layout.planes[i] = {descriptor.layers[0].object_index[i], descriptor.layers[0].offset[i],
                        descriptor.layers[0].pitch[i]};
  return layout;
}
// Whether the facility recorded of an export what the driver gave.
void RecordedAsExported(const VaExportedLayout& recorded, const VaExportedLayout& asked, const std::string& what) {
  Check(recorded.fourcc == asked.fourcc, what + ": the format recorded is not the driver's");
  Check(recorded.width == asked.width && recorded.height == asked.height, what + ": the size recorded is not the driver's");
  Check(
      recorded.object_count == asked.object_count && recorded.layer_count == asked.layer_count &&
          recorded.plane_count == asked.plane_count,
      what + ": the counts recorded are not the driver's");
  Check(recorded.layer_format == asked.layer_format, what + ": the layer's format recorded is not the driver's");
  for (unsigned i = 0; i < asked.object_count; ++i) {
    Check(
        recorded.objects[i].device == asked.objects[i].device && recorded.objects[i].inode == asked.objects[i].inode,
        what + ": the object recorded is not the one the driver exports");
    Check(recorded.objects[i].size == asked.objects[i].size, what + ": the object's size recorded is not the driver's");
    Check(
        recorded.objects[i].modifier == asked.objects[i].modifier,
        what + ": the modifier recorded is not the driver's");
  }
  for (unsigned i = 0; i < asked.plane_count && i < 4; ++i) {
    Check(
        recorded.planes[i].object == asked.planes[i].object && recorded.planes[i].offset == asked.planes[i].offset &&
            recorded.planes[i].pitch == asked.planes[i].pitch,
        what + ": a plane recorded is not as the driver exports it");
  }
}

// Exports the facility refuses to import, each for its own reason, and what it
// leaves behind when it does: nothing.
void RefusedExports() {
  const unsigned width = 640, height = 360;
  auto pool = Pool(GST_VIDEO_FORMAT_NV12, width, height, 4);
  Stream stream;
  hm::gpu::va_import_testing::SetExportHook(OnExport);
  // What the driver really exports.
  auto* buffer = Acquire(pool.get());
  Ok(VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead).status(), "an unaltered import");
  const VaExportedLayout real = g_exported;
  RecordedAsExported(real, AskedOfTheDriver(buffer), "an output surface");
  Setup(
      real.object_count >= 1 && real.layer_count == 1 && real.plane_count == 2 && real.width >= width &&
          real.height >= height && real.objects[0].size > 0 && real.objects[0].modifier == 0 &&
          real.objects[0].inode != 0,
      "the driver exported something this suite does not expect");

  // What a buffer says of itself, on a surface imported as the driver exports it.
  auto* meta = gst_buffer_get_video_meta(buffer);
  const auto meta_width = meta->width, meta_height = meta->height;
  const auto refused = [&](GstBuffer* from, const char* text, const char* what) {
    const auto before = VaImportCountsNow();
    Refused(
        VaHipFrame::Import(from, stream.stream, VaHipFrame::Access::kRead).status(),
        absl::StatusCode::kInvalidArgument,
        text,
        what);
    const auto after = VaImportCountsNow();
    Check(
        after.made == before.made && after.freed == before.freed && after.kept == before.kept && after.uses == 0,
        std::string(what) + ": a refused import left something behind");
  };
  meta->width = meta_width - 1;
  refused(buffer, "even dimensions", "an odd width of a subsampled image");
  meta->width = meta_width;
  meta->height = meta_height - 1;
  refused(buffer, "even dimensions", "an odd height of a subsampled image");
  meta->height = 0;
  refused(buffer, "video layout metadata", "a buffer of no height");
  meta->height = meta_height;
  meta->width = 0;
  refused(buffer, "video layout metadata", "a buffer of no width");
  meta->width = real.width + 2;
  refused(buffer, "object/layer layout", "a buffer wider than its surface");
  meta->width = meta_width;
  meta->height = real.height + 2;
  refused(buffer, "object/layer layout", "a buffer taller than its surface");
  // A part of the surface is a use like any other.
  meta->width = meta_width - 2;
  meta->height = meta_height - 2;
  {
    auto part = VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead);
    Ok(part.status(), "a buffer that shows part of its surface");
    Check(
        (*part)->width() == meta_width - 2 && (*part)->height() == meta_height - 2 &&
            (*part)->plane(0).row_bytes == meta_width - 2 && (*part)->plane(0).height == meta_height - 2 &&
            (*part)->plane(1).row_bytes == meta_width - 2 && (*part)->plane(1).height == (meta_height - 2) / 2,
        "a use is not the size its buffer says");
  }
  meta->width = meta_width;
  meta->height = meta_height;
  // The surface without the buffer that describes it, and what is no surface at all.
  auto* bare = gst_buffer_new();
  gst_buffer_append_memory(bare, gst_memory_ref(gst_buffer_peek_memory(buffer, 0)));
  refused(bare, "video layout metadata", "a surface without its layout");
  gst_buffer_unref(bare);
  auto* plain = gst_buffer_new_allocate(nullptr, 64, nullptr);
  refused(plain, "video layout metadata", "a buffer that is no VA surface");
  Refused(
      VaHipFrame::Import(plain, nullptr, VaHipFrame::Access::kRead).status(),
      absl::StatusCode::kInvalidArgument,
      "explicit HIP stream",
      "no stream");
  Refused(
      VaHipFrame::Import(nullptr, stream.stream, VaHipFrame::Access::kRead).status(),
      absl::StatusCode::kInvalidArgument,
      "explicit HIP stream",
      "no buffer");
  gst_buffer_unref(plain);

  // What the driver says of a surface that has no import yet.
  auto* fresh = Acquire(pool.get());
  const auto size = real.objects[real.planes[1].object].size;
  const struct {
    const char* what;
    std::function<void(VaExportedLayout*)> alter;
    const char* refusal;
  } cases[] = {
      {"no objects", [](auto* l) { l->object_count = 0; }, "object/layer layout"},
      {"five objects", [](auto* l) { l->object_count = 5; }, "object/layer layout"},
      {"no layer", [](auto* l) { l->layer_count = 0; }, "object/layer layout"},
      {"two layers", [](auto* l) { l->layer_count = 2; }, "object/layer layout"},
      {"five planes", [](auto* l) { l->plane_count = 5; }, "object/layer layout"},
      {"a modifier that is not linear", [](auto* l) { l->objects[0].modifier = 1; }, "linear DMA-BUF storage"},
      {"an object of no size", [](auto* l) { l->objects[0].size = 0; }, "linear DMA-BUF storage"},
      {"a plane in an object there is not", [&](auto* l) { l->planes[1].object = real.object_count; },
       "plane object index"},
      {"narrower than the buffer", [&](auto* l) { l->width = width - 1; }, "object/layer layout"},
      {"shorter than the buffer", [&](auto* l) { l->height = height - 1; }, "object/layer layout"},
      {"another format", [](auto* l) { l->fourcc = 0x32315659; }, "Unsupported VA pixel format"},
      {"one plane for two", [](auto* l) { l->plane_count = 1; }, "Unexpected VA plane count"},
      {"three planes for two", [](auto* l) { l->plane_count = 3; }, "Unexpected VA plane count"},
      {"a pitch under a row", [&](auto* l) { l->planes[0].pitch = width - 1; }, "plane extent"},
      {"a chroma pitch under a row", [&](auto* l) { l->planes[1].pitch = width - 1; }, "plane extent"},
      {"a plane that starts past its object", [&](auto* l) { l->planes[1].offset = size + 1; }, "plane extent"},
      {"a plane whose first row ends past its object", [&](auto* l) { l->planes[1].offset = size - width + 1; },
       "plane extent"},
      {"a plane whose last row ends past its object",
       [&](auto* l) { l->planes[1].offset = size - (height / 2 - 1) * real.planes[1].pitch - width + 1; },
       "plane extent"},
  };
  for (const auto& test : cases) {
    g_alter = test.alter;
    refused(fresh, test.refusal, test.what);
  }
  // The largest plane that still fits is taken. Nothing reads through it.
  g_alter = [&](auto* l) { l->planes[1].offset = size - (height / 2 - 1) * real.planes[1].pitch - width; };
  Ok(VaHipFrame::Import(fresh, stream.stream, VaHipFrame::Access::kRead).status(), "a plane that just fits");
  // The two packed formats, four bytes a pixel in one plane. Neither host's
  // driver gives a pool of them, so the export says it of part of a surface.
  const struct {
    uint32_t fourcc;
    VaHipFrame::Format format;
  } packed[] = {{0x41424752, VaHipFrame::Format::kRgba8}, {0x41524742, VaHipFrame::Format::kBgra8}};
  std::vector<GstBuffer*> packed_surfaces;
  for (const auto& one : packed) {
    // Each on a surface of its own that nothing has imported: a kept import is exported once.
    auto* surface = Acquire(pool.get());
    packed_surfaces.push_back(surface);
    auto* its = gst_buffer_get_video_meta(surface);
    its->width = 64;
    its->height = 63;
    g_alter = [&](auto* l) {
      l->fourcc = one.fourcc;
      l->plane_count = 1;
    };
    {
      auto frame = VaHipFrame::Import(surface, stream.stream, VaHipFrame::Access::kRead);
      Ok(frame.status(), "a packed format");
      Check(
          (*frame)->format() == one.format && (*frame)->plane_count() == 1 && (*frame)->plane(0).row_bytes == 64 * 4 &&
              (*frame)->plane(0).height == 63 && (*frame)->plane(0).pitch == real.planes[0].pitch,
          "a packed format is not four bytes a pixel in one plane");
    }
    its->width = meta_width;
    its->height = meta_height;
  }
  for (auto* surface : packed_surfaces)
    gst_buffer_unref(surface);
  g_alter = nullptr;
  hm::gpu::va_import_testing::SetExportHook(nullptr);
  gst_buffer_unref(fresh);
  gst_buffer_unref(buffer);
  pool.reset();
  Check(VaImportCountsNow().kept == 0 && VaImportCountsNow().uses == 0, "a refusal left something behind");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": " << std::size(cases)
            << " exports and 10 buffers refused, each for its reason" << std::endl;
}

// A decoder's own surface, which the readers never hand over. Where a driver
// exports it tiled, as the Radeon 780M's does, the facility has to refuse it by
// the modifier its export gives: imported as if it were linear it would read as
// noise. A driver whose decoder surfaces are linear, as the RX 9060 XT's are,
// has them taken.
void DecoderSurface(const Video& video) {
  struct State {
    hipStream_t stream;
    unsigned frames{0}, refused{0}, taken{0};
    uint64_t modifier{0};
  };
  Stream stream;
  State state{stream.stream};
  g_alter = nullptr;
  hm::gpu::va_import_testing::SetExportHook(OnExport);
  auto* pipeline = Launch(
      Decode(video) + " ! video/x-raw(memory:VAMemory) ! identity name=tap signal-handoffs=true ! fakesink sync=false");
  Tap(
      pipeline,
      G_CALLBACK(+[](GstElement*, GstBuffer* buffer, gpointer data) {
        auto& state = *static_cast<State*>(data);
        if (state.frames++ >= 8)
          return;
        HipSetup(hipSetDevice(0), "hipSetDevice");
        const auto asked = AskedOfTheDriver(buffer);
        const auto exports = g_exports;
        const auto status = VaHipFrame::Import(buffer, state.stream, VaHipFrame::Access::kRead).status();
        if (g_exports != exports)
          RecordedAsExported(g_exported, asked, "a decoder's surface");
        state.modifier = asked.objects[0].modifier;
        if (asked.objects[0].modifier != 0) {
          Refused(status, absl::StatusCode::kInvalidArgument, "linear DMA-BUF storage", "a surface that is not linear");
          ++state.refused;
        } else {
          Ok(status, "a decoder's surface that is linear");
          ++state.taken;
        }
      }),
      &state);
  PlayToEnd(pipeline);
  Stop(pipeline);
  gst_object_unref(pipeline);
  hm::gpu::va_import_testing::SetExportHook(nullptr);
  Setup(state.refused + state.taken > 0, "no decoder surface reached the test");
  Check(VaImportCountsNow().kept == 0 && VaImportCountsNow().uses == 0, "a decoder's surface left something imported");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": a decoder's own " << video.format << " surface: " << std::hex
            << (state.refused ? "refused, its modifier 0x" : "linear and taken, its modifier 0x") << state.modifier
            << std::dec << std::endl;
}

// When a surface is exported, and what a later export that differs does.
void LaterExports() {
  auto pool = Pool(GST_VIDEO_FORMAT_P010_10LE, 640, 360, 2);
  auto* first = Acquire(pool.get());
  auto* second = Acquire(pool.get());
  Stream stream;
  hm::gpu::va_import_testing::SetExportHook(OnExport);
  const auto use = [&](GstBuffer* buffer) { return VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead); };
  unsigned exports = g_exports;
  Ok(use(first).status(), "a surface's first use");
  Check(g_exports == exports + 1, "a first use exports its surface once");
  const VaExportedLayout one = g_exported;
  RecordedAsExported(one, AskedOfTheDriver(first), "a ten-bit output surface");
  Ok(use(second).status(), "another surface's first use");
  const VaExportedLayout two = g_exported;
  // Two surfaces are two DMA-BUFs, or comparing identities would compare nothing.
  Check(
      one.objects[0].device == two.objects[0].device && one.objects[0].inode != two.objects[0].inode,
      "two surfaces export the same object");
  exports = g_exports;
  const auto checked = VaImportCountsNow().checked;
  Ok(use(first).status(), "a surface's second use");
  // A kept import exports again only to be checked. Without the check a use touches the driver for its wait alone.
  Check(g_exports == exports + (Keeps() && !Checks() ? 0u : 1u), "a later use exported the wrong number of times");
  Check(VaImportCountsNow().checked == checked + (Checks() ? 1u : 0u), "a later use was checked, or was not");
  if (Checks()) {
    Check(
        g_exported.objects[0].inode == one.objects[0].inode && g_exported.objects[0].device == one.objects[0].device,
        "one surface exported twice is two objects");
  }
  const struct {
    const char* field;
    std::function<void(VaExportedLayout*)> alter;
  } changes[] = {
      {"the format", [](auto* l) { l->fourcc ^= 1; }},
      {"the size", [](auto* l) { l->width += 1; }},
      {"the size", [](auto* l) { l->height += 1; }},
      {"the number of objects", [](auto* l) { l->object_count += 1; }},
      {"the number of objects", [](auto* l) { l->object_count = 9; }},
      {"the number of layers", [](auto* l) { l->layer_count = 2; }},
      {"the layer's format", [](auto* l) { l->layer_format ^= 1; }},
      {"the number of planes", [](auto* l) { l->plane_count = 1; }},
      {"the number of planes", [](auto* l) { l->plane_count = 9; }},
      {"an object differs", [](auto* l) { l->objects[0].inode += 1; }},
      {"an object differs", [](auto* l) { l->objects[0].device += 1; }},
      {"an object differs", [&](auto* l) { l->objects[0] = two.objects[0]; }},
      {"an object's size", [](auto* l) { l->objects[0].size += 4096; }},
      {"an object's modifier", [](auto* l) { l->objects[0].modifier = 1; }},
      {"a plane's object", [](auto* l) { l->planes[0].object = 1; }},
      {"a plane's object", [](auto* l) { l->planes[1].object = 1; }},
      {"a plane's offset", [](auto* l) { l->planes[0].offset += 64; }},
      {"a plane's offset", [](auto* l) { l->planes[1].offset += 64; }},
      {"a plane's pitch", [](auto* l) { l->planes[0].pitch += 64; }},
      {"a plane's pitch", [](auto* l) { l->planes[1].pitch += 64; }},
  };
  for (const auto& change : changes) {
    // An import made for one use has nothing earlier to differ from.
    if (!Keeps())
      break;
    g_alter = change.alter;
    const auto status = use(first).status();
    if (Checks()) {
      Refused(status, absl::StatusCode::kDataLoss, change.field, "a surface whose export changed");
      Check(VaImportCountsNow().uses == 0, "a refused use stayed");
    } else {
      // Nothing asks the driver, so nothing can differ.
      Ok(status, "a kept import, unchecked");
    }
  }
  g_alter = nullptr;
  Ok(use(first).status(), "a surface whose export is what it was again");
  hm::gpu::va_import_testing::SetExportHook(nullptr);
  gst_buffer_unref(first);
  gst_buffer_unref(second);
  pool.reset();
  Check(VaImportCountsNow().kept == 0, "an import outlived its output pool");
  std::cout << hm::gpu::VaImportModeName(g_mode) << ": " << std::size(changes) << " changed exports "
            << (Checks() ? "refused, each by the field that changed" : Keeps() ? "not asked for" : "not compared")
            << std::endl;
}

// ---------------------------------------------------------------------------
// The mode itself. This runs first, in a process that has set none.

void ModeRules(const char* consumer_path) {
  using hm::gpu::SetVaImportMode;
  Check(hm::gpu::ParseVaImportMode("kept") == VaImportMode::kKept, "kept");
  Check(hm::gpu::ParseVaImportMode("kept-checked") == VaImportMode::kKeptChecked, "kept-checked");
  Check(hm::gpu::ParseVaImportMode("per-use") == VaImportMode::kPerUse, "per-use");
  for (const auto* name : {"", "Kept", "kept_checked", "peruse", "kept "})
    Check(!hm::gpu::ParseVaImportMode(name), std::string("a mode was made of ") + name);
  for (const auto mode : hm::gpu::kVaImportModes)
    Check(hm::gpu::ParseVaImportMode(hm::gpu::VaImportModeName(mode)) == mode, "a mode's name is not its own");

  auto pool = Pool(GST_VIDEO_FORMAT_NV12, 640, 360, 2);
  auto* buffer = Acquire(pool.get());
  Stream stream;
  const auto use = [&] { return VaHipFrame::Import(buffer, stream.stream, VaHipFrame::Access::kRead); };
  const auto refused = [](const absl::Status& status, const char* what) {
    Refused(status, absl::StatusCode::kFailedPrecondition, "cannot change", what);
  };
  Refused(use().status(), absl::StatusCode::kFailedPrecondition, "No VA import mode was set", "an import before any mode");
  Check(VaImportCountsNow().uses == 0 && VaImportCountsNow().made == 0, "a refused import left something");

  // An independently loaded element must contend for the same import mode.
  // Prefer the module's own definitions to catch a statically linked copy
  // even if the host happens to export the same symbols.
  void* consumer = dlopen(consumer_path, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
  Setup(consumer != nullptr, "loading the VA import consumer fixture");
  const auto change_to_per_use = reinterpret_cast<bool (*)()>(dlsym(consumer, "change_to_per_use"));
  Setup(change_to_per_use != nullptr, "loading the fixture's mode setter");
  Check(change_to_per_use(), "the consumer sets the first import mode for the host");
  {
    auto frame = use();
    Ok(frame.status(), "a use under the first mode");
    Check(VaImportCountsNow().uses == 1, "a use is not counted");
    refused(SetVaImportMode(VaImportMode::kKept), "another mode while a use made for itself is alive");
    Ok(SetVaImportMode(VaImportMode::kPerUse), "the same mode while a use is alive");
  }
  Check(VaImportCountsNow().uses == 0, "a use outlived itself");
  Ok(SetVaImportMode(VaImportMode::kKept), "another mode once nothing is in use");
  {
    auto frame = use();
    Ok(frame.status(), "a use that keeps its import");
    refused(SetVaImportMode(VaImportMode::kPerUse), "another mode while a use of a kept import is alive");
    refused(SetVaImportMode(VaImportMode::kKeptChecked), "the checking mode while a use is alive");
  }
  Check(VaImportCountsNow().uses == 0 && VaImportCountsNow().kept == 1, "the import was not kept");
  refused(SetVaImportMode(VaImportMode::kPerUse), "another mode while an import is kept");
  refused(SetVaImportMode(VaImportMode::kKeptChecked), "the checking mode while an import is kept");
  Ok(SetVaImportMode(VaImportMode::kKept), "the same mode while an import is kept");
  Check(!change_to_per_use(), "another module changed mode while an import was kept");
  gst_buffer_unref(buffer);
  pool.reset();
  Check(VaImportCountsNow().kept == 0, "the kept import outlived its pool");
  Check(change_to_per_use(), "the other module can change mode once the pool drains");
  dlclose(consumer);
  Ok(SetVaImportMode(VaImportMode::kKeptChecked), "another mode once nothing is kept");
  Ok(SetVaImportMode(VaImportMode::kPerUse), "and another");
  std::cout << "the mode: none until it is set, and no other while anything is imported" << std::endl;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  HipSetup(hipSetDevice(0), "hipSetDevice");
  Setup(argc == 2, "expected the VA import consumer fixture path");
  ModeRules(argv[1]);
  const auto ten_bit = Make("h265", 1920, 1080, 120);
  const auto eight_bit = Make("h264", 640, 360, 120);
  const auto small = Make("h265", 1280, 720, 120);
  size_t descriptors = 0;
  const int result = hm::gpu::va_import_testing::UnderEachMode([&](VaImportMode mode) {
    g_mode = mode;
    ManyFrames(ten_bit, false);
    ManyFrames(eight_bit, false);
    ManyFrames(small, true);
    HeldPastTheStop(eight_bit);
    TwoFirstUsers();
    for (const auto format : {GST_VIDEO_FORMAT_P010_10LE, GST_VIDEO_FORMAT_NV12})
      Writes(format);
    DecoderSurface(ten_bit);
    DecoderSurface(eight_bit);
    RefusedExports();
    LaterExports();
    // What the first pass opened and keeps, a display or a cache, every later pass has too.
    const auto now = Descriptors();
    Check(!descriptors || now == descriptors, "a pass left descriptors open: " + std::to_string(now));
    descriptors = now;
    return 0;
  });
  for (const auto* video : {&ten_bit, &eight_bit, &small})
    unlink(video->file.c_str());
  return result;
}
