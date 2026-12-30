#include "hstream/src/libs/program/VaProgramSink.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/gpu/vaapi/VaImportTestModes.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <fcntl.h>
#include <gbm.h>
#include <gst/app/gstappsrc.h>
#include <gst/gl/egl/gstgldisplay_egl.h>
#include <gst/gl/gl.h>
#include <unistd.h>

#include <atomic>
#include <cmath>
#include <fstream>
#include <future>
#include <map>
#include <thread>

#include "hstream/src/libs/gpu/vaapi/VaElement.h"
#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"
#include "hstream/src/libs/media/TestMp4.h"
#include "hstream/src/libs/program/VaProgramOutput.h"

namespace {
using hm::media::test::Check;
using Buffer = std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)>;
void Status(const absl::Status& status) {
  Check(status.ok(), status.ToString());
}
void Hip(hipError_t status) {
  Check(status == hipSuccess, hipGetErrorString(status));
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
// When each HEVC sample of an MP4 is shown, from the first, in the file's
// order: demultiplexed and not decoded.
std::vector<GstClockTime> SampleTimes(const std::filesystem::path& path) {
  GError* error = nullptr;
  auto* reader = gst_parse_launch(
      ("filesrc location=\"" + path.string() + "\" ! qtdemux ! video/x-h265 ! appsink name=out sync=false").c_str(),
      &error);
  Check(reader && !error, "Cannot read an MP4's samples back");
  auto* out = gst_bin_get_by_name(GST_BIN(reader), "out");
  Check(
      out && gst_element_set_state(reader, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE,
      "Cannot play an MP4's samples back");
  std::vector<GstClockTime> times;
  for (;;) {
    GstSample* sample = nullptr;
    g_signal_emit_by_name(out, "try-pull-sample", GstClockTime(10 * GST_SECOND), &sample);
    if (!sample)
      break;
    times.push_back(GST_BUFFER_PTS(gst_sample_get_buffer(sample)));
    gst_sample_unref(sample);
  }
  gst_element_set_state(reader, GST_STATE_NULL);
  gst_object_unref(out);
  gst_object_unref(reader);
  const auto first = times.empty() ? GstClockTime(0) : times.front();
  for (auto& time : times)
    time -= first;
  return times;
}
struct Graphics {
  int fd{-1};
  gbm_device* gbm{};
  EGLDisplay egl{EGL_NO_DISPLAY};
  GstGLDisplayEGL* display{};
  GstContext* context{};
  Graphics() {
    char pci[32]{};
    Hip(hipDeviceGetPCIBusId(pci, sizeof(pci), 0));
    const auto path = std::string("/dev/dri/by-path/pci-") + pci + "-render";
    fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
    Check(fd >= 0, "Cannot open test render node");
    gbm = gbm_create_device(fd);
    Check(gbm, "Cannot create test GBM display");
    egl = eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr);
    EGLint major{}, minor{};
    Check(eglInitialize(egl, &major, &minor), "Cannot initialize test EGL");
    display = gst_gl_display_egl_new_with_egl_display(egl);
    Check(display, "Cannot wrap test EGL display");
    context = gst_context_new(GST_GL_DISPLAY_CONTEXT_TYPE, TRUE);
    gst_context_set_gl_display(context, GST_GL_DISPLAY(display));
  }
  ~Graphics() {
    if (context)
      gst_context_unref(context);
    if (display)
      gst_object_unref(display);
    if (egl != EGL_NO_DISPLAY)
      eglTerminate(egl);
    if (gbm)
      gbm_device_destroy(gbm);
    if (fd >= 0)
      close(fd);
  }
};
// An output keeps its pipeline to itself. The cases about its states find the pipeline of the output made
// while a watch exists, and learn when that output has run dry, through its picture source, which the
// output's graph names `frames`: appsrc asks for data (need-data, on the source's own thread) when it starts
// and each time the push of the last picture it was given has returned, which is when no element of the
// graph holds a picture any more. A watch can hold a picture at that source, counts the pictures that reach
// the sink the graph names `output`, and can hold the thread that posts the pipeline's ASYNC_DONE. A
// pipeline posts one when the last of its sinks has reached PAUSED asynchronously, after it has noted that
// state and before it asks to go on to PLAYING.
// Declare the watch before its output, which has to go first.
struct OutputWatch {
  gpointer source_class = g_type_class_ref(GST_TYPE_APP_SRC);
  std::atomic<GstElement*> pipeline{nullptr};
  // How often the picture source has asked for data, and how many pictures have reached the sink.
  std::atomic<unsigned> asked{0}, reached{0};
  // Pictures wait at the source while this is set.
  std::atomic<bool> gate{false};
  std::atomic<bool> hold{false}, held{false}, released{false};
  gulong hook = g_signal_add_emission_hook(Signal(), 0, Asked, this, nullptr);
  ~OutputWatch() {
    g_signal_remove_emission_hook(Signal(), hook);
    if (auto* watched = pipeline.load()) {
      auto* bus = gst_element_get_bus(watched);
      gst_bus_set_sync_handler(bus, nullptr, nullptr, nullptr);
      gst_object_unref(bus);
      gst_object_unref(watched);
    }
    g_type_class_unref(source_class);
  }
  static guint Signal() {
    return g_signal_lookup("need-data", GST_TYPE_APP_SRC);
  }
  template <class Condition>
  static bool Wait(Condition met, int milliseconds = 5000) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (!met()) {
      if (std::chrono::steady_clock::now() >= deadline)
        return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
  }
  static gboolean Asked(GSignalInvocationHint*, guint, const GValue* values, gpointer data) {
    auto& watch = *static_cast<OutputWatch*>(data);
    auto* source = GST_ELEMENT(g_value_get_object(values));
    if (g_strcmp0(GST_OBJECT_NAME(source), "frames"))
      return TRUE;
    if (!watch.pipeline.load()) {
      auto* parent = GST_ELEMENT(gst_object_get_parent(GST_OBJECT(source)));
      watch.pipeline.store(parent);
      auto* bus = gst_element_get_bus(parent);
      gst_bus_set_sync_handler(bus, Posted, &watch, nullptr);
      gst_object_unref(bus);
      auto* leaving = gst_element_get_static_pad(source, "src");
      gst_pad_add_probe(leaving, GST_PAD_PROBE_TYPE_BUFFER, Gate, &watch, nullptr);
      gst_object_unref(leaving);
      auto* sink = gst_bin_get_by_name(GST_BIN(parent), "output");
      auto* arriving = gst_element_get_static_pad(sink, "sink");
      gst_pad_add_probe(arriving, GST_PAD_PROBE_TYPE_BUFFER, Reached, &watch, nullptr);
      gst_object_unref(arriving);
      gst_object_unref(sink);
    }
    watch.asked.fetch_add(1);
    return TRUE;
  }
  static GstPadProbeReturn Gate(GstPad*, GstPadProbeInfo*, gpointer data) {
    auto& watch = *static_cast<OutputWatch*>(data);
    Wait([&] { return !watch.gate.load(); });
    return GST_PAD_PROBE_OK;
  }
  static GstPadProbeReturn Reached(GstPad*, GstPadProbeInfo*, gpointer data) {
    static_cast<OutputWatch*>(data)->reached.fetch_add(1);
    return GST_PAD_PROBE_OK;
  }
  static GstBusSyncReply Posted(GstBus*, GstMessage* message, gpointer data) {
    auto& watch = *static_cast<OutputWatch*>(data);
    if (watch.hold.load() && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ASYNC_DONE &&
        GST_MESSAGE_SRC(message) == GST_OBJECT_CAST(watch.pipeline.load())) {
      watch.held.store(true);
      Wait([&] { return watch.released.load(); }, 2000);
    }
    return GST_BUS_PASS;
  }
  // The output's picture source has started, so its pipeline is known.
  void Found() {
    Check(Wait([&] { return asked.load() > 0; }), "The output's picture source did not start");
  }
  // No state change of the pipeline is pending.
  bool Quiet() {
    return gst_element_get_state(pipeline.load(), nullptr, nullptr, 0) != GST_STATE_CHANGE_ASYNC;
  }
  // The pipeline stands at this state with no state change pending.
  bool Settled(GstState state) {
    GstState current{}, pending{};
    return gst_element_get_state(pipeline.load(), &current, &pending, 0) == GST_STATE_CHANGE_SUCCESS &&
        current == state && pending == GST_STATE_VOID_PENDING;
  }
  // The pipeline's clock has passed this running time.
  bool Played(GstClockTime time) {
    return Wait([&] {
      auto* clock = gst_element_get_clock(pipeline.load());
      if (!clock)
        return false;
      const auto now = gst_clock_get_time(clock);
      gst_object_unref(clock);
      const auto base = gst_element_get_base_time(pipeline.load());
      return GST_CLOCK_TIME_IS_VALID(now) && now >= base && now - base >= time;
    });
  }
};
struct Tile {
  hipStream_t stream{};
  void* data{};
  Tile() {
    Hip(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking));
    const uint8_t rgba[] = {255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255};
    Hip(hm::gpu::AllocateDeviceReady(&data, sizeof(rgba)));
    // This bounded synthetic upload exists only in the hardware test.
    Hip(hipMemcpyAsync(data, rgba, sizeof(rgba), hipMemcpyHostToDevice, stream));
  }
  ~Tile() {
    (void)hipStreamSynchronize(stream);
    (void)hm::gpu::FreeDeviceReady(data);
    (void)hipStreamDestroy(stream);
  }
  void Render(GstBuffer* buffer, const GstVideoInfo& info) {
    auto frame = Take(hm::gpu::VaHipFrame::Import(buffer, stream, hm::gpu::VaHipFrame::Access::kWrite));
    const auto output = Take(hm::playcropper::DescribeVaProgramOutput(*frame, info));
    const hm::gpu::Image image{data, nullptr, 8, 0, 2, 2, hm::gpu::PixelFormat::kRgba8, 0, 0, 0, 0, 0, 0, 0};
    const hm::playcropper::FrameTransformGeometry transform{
        hm::BBox(0, 0, 2, 2), hm::Point{0, 0}, hm::BBox(0, 0, 1, 1), 0};
    Hip(hm::playcropper::RenderProgramYuv(image, output, transform, 0, false, 0, stream));
    Status(frame->Complete());
  }
};
// A picture of four quarters: red, green and blue, and a grey that names the frame. A capture of it says
// which way up it is and which frame it shows. This bounded synthetic upload exists only in the hardware test.
struct Quarters {
  static constexpr int kSide = 8;
  hipStream_t stream{};
  void* data{};
  Quarters() {
    Hip(hipStreamCreateWithFlags(&stream, hipStreamNonBlocking));
    Hip(hm::gpu::AllocateDeviceReady(&data, kSide * kSide * 4));
  }
  ~Quarters() {
    (void)hipStreamSynchronize(stream);
    (void)hm::gpu::FreeDeviceReady(data);
    (void)hipStreamDestroy(stream);
  }
  static int Grey(int frame) {
    return 48 + 12 * (frame % 16);
  }
  void Render(GstBuffer* buffer, const GstVideoInfo& info, int frame) {
    uint8_t rgba[kSide * kSide * 4];
    const uint8_t grey = static_cast<uint8_t>(Grey(frame));
    const uint8_t colours[4][3] = {{220, 40, 40}, {40, 200, 40}, {40, 40, 220}, {grey, grey, grey}};
    for (int y = 0; y < kSide; ++y)
      for (int x = 0; x < kSide; ++x) {
        const auto* colour = colours[(y >= kSide / 2) * 2 + (x >= kSide / 2)];
        auto* pixel = rgba + (y * kSide + x) * 4;
        pixel[0] = colour[0];
        pixel[1] = colour[1];
        pixel[2] = colour[2];
        pixel[3] = 255;
      }
    Hip(hipMemcpyAsync(data, rgba, sizeof(rgba), hipMemcpyHostToDevice, stream));
    Hip(hipStreamSynchronize(stream));
    auto target = Take(hm::gpu::VaHipFrame::Import(buffer, stream, hm::gpu::VaHipFrame::Access::kWrite));
    const auto output = Take(hm::playcropper::DescribeVaProgramOutput(*target, info));
    const hm::gpu::Image image{
        data, nullptr, kSide * 4, 0, kSide, kSide, hm::gpu::PixelFormat::kRgba8, 0, 0, 0, 0, 0, 0, 0};
    const hm::playcropper::FrameTransformGeometry transform{
        hm::BBox(0, 0, kSide, kSide), hm::Point{0, 0}, hm::BBox(0, 0, kSide, kSide), 0};
    Hip(hm::playcropper::RenderProgramYuv(image, output, transform, 0, false, 0, stream));
    Status(target->Complete());
  }
  // The frame a captured picture shows, or -1 for a picture that is not one of these: the middle of each
  // quarter has its colour, the first three where they were drawn.
  static int Shown(const hm::program::PreviewFrameCapture& picture) {
    const auto at = [&](unsigned x, unsigned y, int channel) {
      return int(picture.rgba[(size_t(y) * picture.width + x) * 4 + channel]);
    };
    const auto near = [&](unsigned x, unsigned y, int red, int green, int blue, int by = 10) {
      return std::abs(at(x, y, 0) - red) <= by && std::abs(at(x, y, 1) - green) <= by &&
          std::abs(at(x, y, 2) - blue) <= by;
    };
    const unsigned left = picture.width / 4, right = 3 * picture.width / 4, top = picture.height / 4,
                   bottom = 3 * picture.height / 4;
    if (picture.rgba.size() != size_t(picture.width) * picture.height * 4 || !near(left, top, 220, 40, 40) ||
        !near(right, top, 40, 200, 40) || !near(left, bottom, 40, 40, 220))
      return -1;
    // The greys are twelve levels apart: one is its frame's within five.
    const int frame = (at(right, bottom, 1) - 48 + 6) / 12;
    return frame >= 0 && frame < 16 && near(right, bottom, Grey(frame), Grey(frame), Grey(frame), 5) ? frame : -1;
  }
};
} // namespace
static int Exercise() {
  try {
    Hip(hipSetDevice(0));
    Tile tile;
    GstVideoInfo info{};
    Check(gst_video_info_set_format(&info, GST_VIDEO_FORMAT_NV12, 384, 192), "Cannot create test format");
    info.fps_n = 25;
    info.fps_d = 1;
    info.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
    Check(gst_video_colorimetry_from_string(&info.colorimetry, "bt709"), "Cannot select test color");
    hm::program::VaProgramSinkConfig config{
        hm::program::VaProgramSinkKind::kDiscard,
        0,
        info,
        2,
        10 * GST_SECOND,
        5 * GST_MSECOND,
        false,
        -1,
        1000,
        25,
        4 * 1024 * 1024,
        0,
        nullptr};
    const auto frames = [&](hm::program::VaProgramSink& sink) {
      for (unsigned i = 0; i < 5; ++i) {
        // A pause between two pictures, and its resume, leave an output as it would have been.
        if (i == 3) {
          Status(sink.SetPaused(true));
          Status(sink.SetPaused(false));
        }
        Buffer buffer(Take(sink.Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), sink.video_info());
        Status(sink.Push(buffer.release(), i * 40 * GST_MSECOND, 40 * GST_MSECOND));
      }
      Status(sink.Finish());
      Status(sink.Finish());
      Check(!sink.Acquire().ok(), "Output accepted a surface after EOS");
    };
    {
      auto pool = Take(hm::gpu::VaOutputPool::Create(0, info, 2));
      auto* selected = hm::gpu::MakeVaElement("h265enc", pool->render_node());
      Check(selected, "No HEVC encoder for the selected HIP device");
      gchar* device{};
      g_object_get(selected, "device-path", &device, nullptr);
      Check(device && std::filesystem::canonical(device) == pool->render_node(), "VA factory selected another GPU");
      g_free(device);
      gst_object_unref(selected);
      Check(!hm::gpu::MakeVaElement("h265enc", "/missing/render-node"), "Unknown render node fell back to default GPU");
    }
    auto sink = Take(hm::program::VaProgramSink::Create(config));
    Status(sink->SetPaused(true));
    Check(!sink->Acquire().ok() && !sink->Finish().ok(), "Paused output accepted submission/EOS");
    Status(sink->SetPaused(false));
    {
      Buffer before_seek(Take(sink->Acquire()), gst_buffer_unref);
      tile.Render(before_seek.get(), info);
      Status(sink->Push(before_seek.release(), GST_SECOND, 40 * GST_MSECOND));
      Status(sink->ResetTimeline());
    }
    frames(*sink);
    Check(!sink->SetPaused(true).ok(), "Finished output accepted pause");
    Check(!sink->SetAudioMuted(true).ok(), "Discard output accepted preview mute");
    Check(!sink->SetPreviewVisible(true, 0).ok() && !sink->PreviewReady().ok(), "Discard output claimed a preview");
    sink.reset();
    {
      auto blocked = Take(hm::program::VaProgramSink::Create(config));
      Buffer a(Take(blocked->Acquire()), gst_buffer_unref), b(Take(blocked->Acquire()), gst_buffer_unref);
      auto pending = std::async(std::launch::async, [&] { return blocked->Acquire().status(); });
      Check(pending.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout, "Pool bound was exceeded");
      blocked->Cancel();
      Check(
          pending.wait_for(std::chrono::seconds(1)) == std::future_status::ready && absl::IsCancelled(pending.get()),
          "Blocked output acquisition did not cancel promptly");
      blocked.reset();
      tile.Render(a.get(), info);
      tile.Render(b.get(), info);
    }
    {
      auto slow_poll = config;
      slow_poll.cancellation_poll = 3 * GST_SECOND;
      auto blocked = Take(hm::program::VaProgramSink::Create(slow_poll));
      Buffer a(Take(blocked->Acquire()), gst_buffer_unref), b(Take(blocked->Acquire()), gst_buffer_unref);
      auto pending = std::async(std::launch::async, [&] { return blocked->Acquire().status(); });
      Check(pending.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout, "pool should be full");
      Check(blocked->InterruptTimeline(), "discard sink must support seek");
      Check(
          pending.wait_for(std::chrono::seconds(1)) == std::future_status::ready && absl::IsAborted(pending.get()),
          "pool wait ignored seek");
      a.reset();
      Check(absl::IsAborted(blocked->Acquire().status()), "pool wake was lost before reset");
      Check(absl::IsAborted(blocked->Push(b.release(), 0, GST_SECOND)), "old generation reached the sink");
      Status(blocked->ResetTimeline());
      Buffer current(Take(blocked->Acquire()), gst_buffer_unref);
      tile.Render(current.get(), info);
      Status(blocked->Push(current.release(), 0, 40 * GST_MSECOND));
      blocked->Cancel();
      Check(absl::IsCancelled(blocked->ResetTimeline()), "seek revived permanent cancellation");
    }
    {
      auto limited = config;
      limited.operation_timeout = 40 * GST_MSECOND;
      auto blocked = Take(hm::program::VaProgramSink::Create(limited));
      Buffer a(Take(blocked->Acquire()), gst_buffer_unref), b(Take(blocked->Acquire()), gst_buffer_unref);
      Check(absl::IsDeadlineExceeded(blocked->Acquire().status()), "Output pool ignored its deadline");
      a.reset();
      b.reset();
      Check(!blocked->Acquire().ok(), "Timed-out output owner revived");
    }
    {
      auto invalid = Take(hm::program::VaProgramSink::Create(config));
      Buffer buffer(Take(invalid->Acquire()), gst_buffer_unref);
      Check(!invalid->Push(buffer.release(), 0, uint64_t(INT64_MAX) + 1).ok(), "Overflowing duration accepted");
      Check(!invalid->Finish().ok(), "Invalid timestamp did not retire output");
    }
    {
      auto paced = config;
      paced.realtime = true;
      auto clocked = Take(hm::program::VaProgramSink::Create(paced));
      for (unsigned i = 0; i < 2; ++i) {
        Buffer buffer(Take(clocked->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), info);
        Status(clocked->Push(buffer.release(), i * 500 * GST_MSECOND, 40 * GST_MSECOND));
      }
      Status(clocked->SetPaused(true));
      std::this_thread::sleep_for(std::chrono::milliseconds(600));
      Status(clocked->SetPaused(false));
      const auto resumed = std::chrono::steady_clock::now();
      Status(clocked->Finish());
      Check(
          std::chrono::steady_clock::now() - resumed >= std::chrono::milliseconds(250),
          "Paused wall time consumed the video clock");
    }
    {
      auto paced = config;
      paced.realtime = true;
      auto waiting = Take(hm::program::VaProgramSink::Create(paced));
      Buffer buffer(Take(waiting->Acquire()), gst_buffer_unref);
      tile.Render(buffer.get(), info);
      Status(waiting->Push(buffer.release(), 5 * GST_SECOND, 40 * GST_MSECOND));
      Status(waiting->SetPaused(true));
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      Status(waiting->SetPaused(false));
      auto completion = std::async(std::launch::async, [&] { return waiting->Finish(); });
      Check(
          completion.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout,
          "Clocked output unexpectedly finished before its future frame");
      waiting->Cancel();
      Check(
          completion.wait_for(std::chrono::seconds(1)) == std::future_status::ready &&
              absl::IsCancelled(completion.get()),
          "EOS wait did not cancel promptly");
      Check(!waiting->Finish().ok(), "Cancelled EOS was reported as completion");
    }
    {
      // An output's clock starts with its first picture: one due a quarter of a second after the first
      // leaves the output that much later, however long the output waited for the first, whether it was
      // paused and resumed meanwhile, and after a timeline reset as after its creation.
      auto paced = config;
      paced.realtime = true;
      const auto paces = [&](hm::program::VaProgramSink& output, const char* failure) {
        const auto given = std::chrono::steady_clock::now();
        for (const int milliseconds : {0, 250}) {
          Buffer buffer(Take(output.Acquire()), gst_buffer_unref);
          tile.Render(buffer.get(), info);
          Status(output.Push(buffer.release(), milliseconds * GST_MSECOND, 40 * GST_MSECOND));
        }
        Status(output.Finish());
        Check(std::chrono::steady_clock::now() - given >= std::chrono::milliseconds(200), failure);
      };
      const auto wait = [] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); };
      auto late = Take(hm::program::VaProgramSink::Create(paced));
      wait();
      paces(*late, "An output's clock ran before its first picture");
      auto resumed = Take(hm::program::VaProgramSink::Create(paced));
      Status(resumed->SetPaused(true));
      Status(resumed->SetPaused(false));
      wait();
      paces(*resumed, "A resume before the first picture started the output's clock");
      auto sought = Take(hm::program::VaProgramSink::Create(paced));
      Buffer old(Take(sought->Acquire()), gst_buffer_unref);
      tile.Render(old.get(), info);
      Status(sought->Push(old.release(), GST_SECOND, 40 * GST_MSECOND));
      Status(sought->ResetTimeline());
      wait();
      paces(*sought, "A timeline reset started the output's clock before its first picture");
      // An output that is given nothing ends all the same.
      auto empty = Take(hm::program::VaProgramSink::Create(config));
      Status(empty->Finish());
    }
    {
      // A pause that meets the end of an output's start. A pipeline whose sink reaches PAUSED
      // asynchronously goes on to PLAYING from another thread once its first picture has arrived. A pause
      // asked for between the two was noted and never carried out: the pipeline kept a state change
      // pending for good, a resume was noted the same way, the sink went on waiting in PAUSED, and the
      // output ended at "did not finish EOS". Should the output's pipeline post an ASYNC_DONE, the watch
      // holds its poster exactly there until the pause has been asked for.
      OutputWatch watch;
      auto paced = config;
      paced.realtime = true;
      auto starting = Take(hm::program::VaProgramSink::Create(paced));
      watch.Found();
      watch.hold = true;
      const auto submit = [&](int frame) {
        Buffer buffer(Take(starting->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), info);
        Status(starting->Push(buffer.release(), frame * 40 * GST_MSECOND, 40 * GST_MSECOND));
      };
      submit(0);
      // The pipeline has no state change pending, or that of its start is being posted.
      Check(
          OutputWatch::Wait([&] { return watch.held.load() || watch.Quiet(); }),
          "An output's first picture went nowhere");
      Status(starting->SetPaused(true));
      watch.released = true;
      Check(watch.Settled(GST_STATE_PAUSED), "A pause that met the end of an output's start was left pending");
      Status(starting->SetPaused(false));
      Check(watch.Quiet(), "The resume after a pause in an output's start was left pending");
      submit(1);
      submit(2);
      Status(starting->Finish());
    }
    {
      // An output plays once the first picture of its timeline has reached its sink, at its owner's next
      // call: not when the picture is given, and not while it is paused. A picture that came to a clock
      // already running would be late by its way to the sink.
      OutputWatch watch;
      auto paced = config;
      paced.realtime = true;
      auto first = Take(hm::program::VaProgramSink::Create(paced));
      watch.Found();
      Check(watch.Settled(GST_STATE_PAUSED), "An output played before it was given a picture");
      watch.gate = true;
      Buffer buffer(Take(first->Acquire()), gst_buffer_unref);
      tile.Render(buffer.get(), info);
      Status(first->Push(buffer.release(), 0, 40 * GST_MSECOND));
      Status(first->Poll());
      Check(watch.Settled(GST_STATE_PAUSED), "An output played before its first picture had reached its sink");
      Status(first->SetPaused(true));
      watch.gate = false;
      Check(OutputWatch::Wait([&] { return watch.reached.load() > 0; }), "An output's first picture went nowhere");
      Status(first->Poll());
      Check(watch.Settled(GST_STATE_PAUSED), "A paused output played once its first picture was there");
      Status(first->SetPaused(false));
      Check(watch.Settled(GST_STATE_PLAYING), "A resumed output whose first picture was there did not play");
      Status(first->Finish());
    }
    {
      // A timeline reset of an output that has played: it waits again, for the new timeline's first picture,
      // although the old timeline's had arrived.
      OutputWatch watch;
      auto paced = config;
      paced.realtime = true;
      auto again = Take(hm::program::VaProgramSink::Create(paced));
      watch.Found();
      Buffer old(Take(again->Acquire()), gst_buffer_unref);
      tile.Render(old.get(), info);
      Status(again->Push(old.release(), 0, 40 * GST_MSECOND));
      const auto playing = [&] {
        Status(again->Poll());
        return watch.Settled(GST_STATE_PLAYING);
      };
      Check(OutputWatch::Wait(playing), "An output did not play once its first picture was there");
      Status(again->ResetTimeline());
      Status(again->Poll());
      Check(watch.Settled(GST_STATE_PAUSED), "A timeline reset left the output playing");
      frames(*again);
    }
    {
      // An owner that is waiting when the picture arrives starts the output then, not at its next look,
      // which here is three seconds away.
      OutputWatch watch;
      auto slow = config;
      slow.realtime = true;
      slow.cancellation_poll = 3 * GST_SECOND;
      auto slept = Take(hm::program::VaProgramSink::Create(slow));
      watch.Found();
      watch.gate = true;
      for (int frame = 0; frame < 2; ++frame) {
        Buffer surface(Take(slept->Acquire()), gst_buffer_unref);
        tile.Render(surface.get(), info);
        Status(slept->Push(surface.release(), frame * 40 * GST_MSECOND, 40 * GST_MSECOND));
      }
      auto third = std::async(std::launch::async, [&] {
        auto surface = slept->Acquire();
        if (surface.ok())
          gst_buffer_unref(*surface);
        return surface.status();
      });
      Check(
          third.wait_for(std::chrono::milliseconds(30)) == std::future_status::timeout, "The pool had a third surface");
      watch.gate = false;
      Check(
          OutputWatch::Wait([&] { return watch.Settled(GST_STATE_PLAYING); }, 1000),
          "An output whose owner was waiting did not play when its first picture arrived");
      // The output that plays gives a surface back, which the owner may have found already.
      slept->Cancel();
      const auto waited = third.get();
      Check(waited.ok() || absl::IsCancelled(waited), "The owner's wait for a surface ended another way");
    }
    hm::media::test::Directory root;
    {
      auto audio_config = config;
      audio_config.realtime = true;
      audio_config.audio = hm::program::VaProgramAudioConfig{{48000, 2}, 4096, 192000, "", false};
      auto blocked = Take(hm::program::VaProgramSink::Create(audio_config));
      auto pending = std::async(std::launch::async, [&] {
        for (int64_t i = 0; i < 1000; ++i) {
          const auto status = blocked->PushAudio({i * 1024, {48000, 2}, std::vector<float>(2048)});
          if (!status.ok())
            return status;
        }
        return absl::OkStatus();
      });
      Check(
          pending.wait_for(std::chrono::milliseconds(40)) == std::future_status::timeout,
          "Unpaced audio escaped the queue bound");
      blocked->Cancel();
      Check(
          pending.wait_for(std::chrono::seconds(1)) == std::future_status::ready && absl::IsCancelled(pending.get()),
          "Blocked audio push did not cancel promptly");
    }
    {
      auto local = config;
      local.realtime = true;
      local.cancellation_poll = 3 * GST_SECOND;
      local.audio = hm::program::VaProgramAudioConfig{{48000, 2}, 4096, 192000, "", false};
      auto blocked = Take(hm::program::VaProgramSink::Create(local));
      // Supply video preroll so the running consumer can free audio space
      // while PushAudio is asleep on its three-second capacity poll.
      Buffer video(Take(blocked->Acquire()), gst_buffer_unref);
      Status(blocked->Push(video.release(), 0, 40 * GST_MSECOND));
      std::atomic<unsigned> submitted{0};
      auto pending = std::async(std::launch::async, [&] {
        for (int64_t i = 0; i < 1000; ++i) {
          const auto status = blocked->PushAudio({i * 1024, {48000, 2}, std::vector<float>(2048)});
          if (!status.ok())
            return status;
          ++submitted;
        }
        return absl::OkStatus();
      });
      Check(pending.wait_for(std::chrono::milliseconds(40)) == std::future_status::timeout, "audio should be blocked");
      const auto before_wake = submitted.load();
      Check(before_wake > 0, "audio consumer did not start");
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      Check(submitted.load() == before_wake, "producer should still be in the capacity wait");
      Check(blocked->InterruptTimeline(), "local audio supports seek");
      Check(
          pending.wait_for(std::chrono::seconds(1)) == std::future_status::ready && absl::IsAborted(pending.get()),
          "audio wait ignored seek");
      Check(submitted.load() == before_wake, "old audio was admitted when capacity and the seek arrived together");
      Status(blocked->ResetTimeline());
      Status(blocked->PushAudio({0, {48000, 2}, std::vector<float>(2048)}));
    }
    for (const auto format : {GST_VIDEO_FORMAT_NV12, GST_VIDEO_FORMAT_P010_10LE}) {
      const auto path = root.path / (format == GST_VIDEO_FORMAT_NV12 ? "eight.mp4" : "ten.mp4");
      auto encoded = config;
      encoded.kind = hm::program::VaProgramSinkKind::kHevcMp4;
      Check(gst_video_info_set_format(&encoded.video, format, 384, 192), "Invalid test format");
      encoded.video.fps_n = 25;
      encoded.video.fps_d = 1;
      encoded.video.colorimetry = info.colorimetry;
      encoded.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
      encoded.output_fd = open(path.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
      Check(encoded.output_fd >= 0, "Cannot create test MP4");
      auto writer = hm::program::VaProgramSink::Create(encoded);
      close(encoded.output_fd);
      sink = Take(std::move(writer));
      Check(!sink->InterruptTimeline() && !sink->ResetTimeline().ok(), "Archive output accepted a seek");
      frames(*sink);
      sink.reset();
      const auto meta = Take(hm::media::ReadMp4VideoTrack(path, 10 * GST_SECOND, {}));
      Check(
          meta.frames == 5 && meta.codec == hm::media::VideoCodec::kHevc && meta.width == 384 && meta.height == 192 &&
              meta.duration_ns == 200 * GST_MSECOND,
          "Mux EOS did not close the five-frame MP4");
      encoded.output_fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
      const auto existing = hm::program::VaProgramSink::Create(encoded);
      close(encoded.output_fd);
      Check(!existing.ok(), "Output owner accepted a nonempty file");
    }
    {
      // The pictures' own times reach the file: a gap between two of them stays one. A VA encoder of
      // GStreamer 1.24 stamps its packets by their count and would close it.
      const auto path = root.path / "gap.mp4";
      auto encoded = config;
      encoded.kind = hm::program::VaProgramSinkKind::kHevcMp4;
      Check(gst_video_info_set_format(&encoded.video, GST_VIDEO_FORMAT_NV12, 384, 192), "Invalid test format");
      encoded.video.fps_n = 25;
      encoded.video.fps_d = 1;
      encoded.video.colorimetry = info.colorimetry;
      encoded.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
      encoded.output_fd = open(path.c_str(), O_CREAT | O_EXCL | O_RDWR | O_CLOEXEC, 0600);
      Check(encoded.output_fd >= 0, "Cannot create test MP4");
      auto writer = hm::program::VaProgramSink::Create(encoded);
      close(encoded.output_fd);
      auto gapped = Take(std::move(writer));
      for (const unsigned at : {0u, 1u, 2u, 4u, 5u}) {
        Buffer buffer(Take(gapped->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), gapped->video_info());
        Status(gapped->Push(buffer.release(), at * 40 * GST_MSECOND, 40 * GST_MSECOND));
      }
      Status(gapped->Finish());
      gapped.reset();
      const auto meta = Take(hm::media::ReadMp4VideoTrack(path, 10 * GST_SECOND, {}));
      Check(
          meta.frames == 5 && meta.duration_ns == 240 * GST_MSECOND,
          "A gap between two pictures was closed in the MP4: " + std::to_string(meta.duration_ns));
      // The track's length says the gap is somewhere. Each sample is shown at its own picture's time.
      std::string shown;
      for (const auto time : SampleTimes(path))
        shown += std::to_string(time / GST_MSECOND) + " ";
      Check(
          shown == "0 40 80 160 200 ", "The MP4's pictures are not shown at the times they were pushed with: " + shown);
    }
    for (const auto& rates : {std::pair<int, int>{48000, 60}, {8000, 60}, {48000, 1}}) {
      const int rate = rates.first, fps = rates.second;
      const int seconds = fps == 1 ? 5 : 2;
      const auto path = root.path / ("audio-" + std::to_string(rate) + "-" + std::to_string(fps) + ".mp4");
      std::cout << "Testing continuous HEVC/AAC output at " << rate << " Hz / " << fps << " fps\n" << std::flush;
      auto encoded = config;
      encoded.kind = hm::program::VaProgramSinkKind::kHevcMp4;
      encoded.archive_queue = {1024 * 1024, 16};
      encoded.video.fps_n = fps;
      // Use intra-only low-rate input: this Mesa driver emits a filler-only
      // P access unit at 1 fps independently of the audio path.
      encoded.bitrate_kbps = fps == 1 ? 100 : 1000;
      encoded.keyframe_interval = fps == 1 ? 1 : 25;
      encoded.pool_frames = 8;
      encoded.audio = hm::program::VaProgramAudioConfig{{rate, 2}, 8192, 192000, "", false};
      // Smaller than AAC preroll at either rate: encoded buffering must free
      // surfaces while the sequential producer submits the required PCM.
      encoded.pool_frames = 2;
      encoded.output_fd = open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
      Check(encoded.output_fd >= 0, "Cannot create audio test MP4");
      Check(!hm::program::VaProgramSink::Create(encoded).ok(), "AAC finalizer accepted a write-only descriptor");
      close(encoded.output_fd);
      encoded.output_fd = open(path.c_str(), O_RDWR | O_CLOEXEC);
      Check(encoded.output_fd >= 0, "Cannot reopen audio test MP4");
      sink = Take(hm::program::VaProgramSink::Create(encoded));
      close(encoded.output_fd);
      for (int64_t i = 0; i < seconds * fps; ++i) {
        // A pause in the middle of an archive, and its resume, leave both of its tracks whole.
        if (i == seconds * fps / 2) {
          Status(sink->SetPaused(true));
          Status(sink->SetPaused(false));
        }
        auto acquired = sink->Acquire();
        Check(
            acquired.ok(),
            acquired.status().ToString() + " at frame " + std::to_string(i) + " rate " + std::to_string(rate));
        Buffer buffer(*acquired, gst_buffer_unref);
        tile.Render(buffer.get(), encoded.video);
        const auto start = gst_util_uint64_scale(i, GST_SECOND, fps);
        const auto end = gst_util_uint64_scale(i + 1, GST_SECOND, fps);
        Status(sink->Push(buffer.release(), start, end - start));
        const auto first_sample = i * rate / fps;
        const auto last_sample = (i + 1) * rate / fps;
        for (auto sample = first_sample; sample < last_sample;) {
          const auto sample_count = std::min<int64_t>(4096, last_sample - sample);
          hm::media::AudioFrame audio{sample, {rate, 2}, std::vector<float>(sample_count * 2)};
          for (int j = 0; j < sample_count; ++j)
            audio.pcm[j * 2] = audio.pcm[j * 2 + 1] = .1f * std::sin((audio.sample + j) * 2 * M_PI * 997 / rate);
          Status(sink->PushAudio(audio));
          sample += sample_count;
        }
      }
      Check(!sink->ReleaseOutputDescriptor().ok(), "Descriptor release preceded EOS");
      Status(sink->Finish());
      Status(sink->Finish());
      Status(sink->ReleaseOutputDescriptor());
      Status(sink->ReleaseOutputDescriptor());
      sink.reset();
      const auto video = Take(hm::media::ReadMp4VideoTrack(path, 10 * GST_SECOND, {}));
      Check(
          video.frames == uint64_t(seconds * fps) && video.duration_ns == seconds * GST_SECOND,
          "Audio changed encoded video duration");
      auto reader = Take(hm::media::Mp4AudioReader::Create({10 * GST_SECOND, 1024 * 1024, 4096}));
      Status(reader->Open(path));
      Status(reader->Seek(0));
      auto audio = Take(reader->Read());
      Check(audio && audio->sample == 0, "Encoded AAC retained audible priming");
      double error = 0;
      size_t count = 0;
      while (audio) {
        for (size_t i = 0; i < audio->samples(); ++i) {
          const auto sample = audio->sample + i;
          if (sample >= size_t(seconds * rate))
            break;
          error += std::abs(audio->pcm[i * 2] - .1 * std::sin(sample * 2 * M_PI * 997 / rate));
          ++count;
        }
        audio = Take(reader->Read());
      }
      Check(count == size_t(seconds * rate) && error / count < .005, "AAC edit shifted or lost audible samples");
    }
    {
      Graphics graphics;
      auto preview = config;
      preview.kind = hm::program::VaProgramSinkKind::kPreview;
      preview.pool_frames = 1;
      preview.gl_context = graphics.context;
      Check(
          !hm::program::VaProgramSink::Create(preview).ok(),
          "Single-surface preview cannot replace its retained picture");
      preview.pool_frames = 2;
      {
        // A pause of a preview that holds no picture, and the resume after it: with paced sound on a
        // device that keeps no time, paced on the system clock, and unpaced. Each picture is given when
        // the one before has left the graph, so the renderer holds none when the pause comes and none is
        // on its way. A renderer that reaches PAUSED asynchronously left such a pause pending; the resume
        // then only moved the pipeline's target, and with paced sound it found the sound sink still
        // paused, where the device may not start: "Program audio device refused resume".
        std::cout << "Testing pauses of a preview that holds no picture\n" << std::flush;
        for (const int kind : {2, 1, 0}) {
          auto pausing = preview;
          pausing.realtime = kind > 0;
          if (kind == 2)
            pausing.audio = hm::program::VaProgramAudioConfig{
                {48000, 2},
                8192,
                192000,
                "hstream_null",
                false,
                hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND}};
          OutputWatch watch;
          auto output = Take(hm::program::VaProgramSink::Create(pausing));
          watch.Found();
          const auto give = [&](int64_t frame) {
            const auto asked = watch.asked.load();
            Buffer buffer(Take(output->Acquire()), gst_buffer_unref);
            tile.Render(buffer.get(), pausing.video);
            Status(output->Push(buffer.release(), frame * 40 * GST_MSECOND, 40 * GST_MSECOND));
            if (pausing.audio)
              Status(output->PushAudio({frame * 1920, {48000, 2}, std::vector<float>(3840)}));
            // The source asks again when the picture has left the graph. The output plays from its
            // owner's next call once its first picture is in its sink.
            const auto left = [&] {
              Status(output->Poll());
              return watch.asked.load() > asked;
            };
            Check(OutputWatch::Wait(left), "A preview did not take its picture");
          };
          for (int64_t frame = 0; frame < 3; ++frame)
            give(frame);
          // The sound device has played past the pictures: it has started, and a resume will start it again.
          Check(
              !pausing.audio || watch.Played(3 * 40 * GST_MSECOND), "The sound device did not play past the pictures");
          Status(output->SetPaused(true));
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          Status(output->SetPaused(false));
          // Each is complete when its call returns.
          Status(output->SetPaused(true));
          Check(watch.Settled(GST_STATE_PAUSED), "A pause of a preview that holds no picture was left pending");
          Status(output->SetPaused(false));
          Check(watch.Settled(GST_STATE_PLAYING), "The resume of a preview that holds no picture was left pending");
          for (int64_t frame = 3; frame < 5; ++frame)
            give(frame);
          Status(output->Finish());
        }
      }
      auto preview_sink = Take(hm::program::VaProgramSink::Create(preview));
      Check(!Take(preview_sink->PreviewReady()), "Preview ready before its first frame");
      Check(!preview_sink->SetPreviewVisible(true, GST_CLOCK_TIME_NONE).ok(), "Invalid preview time accepted");
      const auto submit = [&](int frame) {
        Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), preview.video);
        Status(preview_sink->Push(buffer.release(), frame * 40 * GST_MSECOND, 40 * GST_MSECOND));
      };
      const auto wait_ready = [&] {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!Take(preview_sink->PreviewReady()) && std::chrono::steady_clock::now() < deadline)
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Check(Take(preview_sink->PreviewReady()), "No completed GL draw for the selected preview epoch");
      };
      Status(preview_sink->SetPreviewVisible(false, 0));
      for (int i = 0; i < 5; ++i)
        submit(i);
      Check(!Take(preview_sink->PreviewReady()), "Hidden preview became ready");
      Status(preview_sink->SetPreviewVisible(true, 5 * 40 * GST_MSECOND));
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      Check(!Take(preview_sink->PreviewReady()), "Queued old frames acknowledged a new preview epoch");
      for (int i = 5; i < 10; ++i)
        submit(i);
      wait_ready();
      Status(preview_sink->SetPreviewVisible(false, 10 * 40 * GST_MSECOND));
      submit(10);
      Check(!Take(preview_sink->PreviewReady()), "Disabled preview retained its old readiness");
      Status(preview_sink->ResetTimeline());
      Check(!Take(preview_sink->PreviewReady()), "Timeline reset lost hidden preview state");
      Status(preview_sink->SetPreviewVisible(true, 0));
      frames(*preview_sink);
      wait_ready();
      Check(!preview_sink->SetPreviewVisible(false, 0).ok(), "Completed preview accepted visibility changes");
      preview_sink.reset();
      // A picture older than the selection. A preview that draws any picture
      // draws it, as it draws the one it held when it was selected. A fenced
      // one, which draws none older than its selection, clears its window
      // instead. Neither is ready before a picture of the selection, which
      // both draw.
      for (const bool fenced : {false, true}) {
        preview_sink = Take(hm::program::VaProgramSink::Create(preview));
        const auto draws = [&] { return Take(preview_sink->PreviewDrawn()); };
        // The sink draws a buffer for its preroll as well as for its render, so its count of draws carries
        // one more than the count of pictures pushed, and a wait for one more draw can be met by the
        // picture before. Every reading below is taken once the GL thread has stopped moving the counts.
        const auto quiesced = [&] {
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
          auto last = draws();
          for (;;) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const auto now = draws();
            if ((now.pictures == last.pictures && now.cleared == last.cleared) ||
                std::chrono::steady_clock::now() >= deadline)
              return now;
            last = now;
          }
        };
        const auto settle = [&](uint64_t total) {
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
          while (draws().pictures + draws().cleared < total && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          Check(draws().pictures + draws().cleared >= total, "The preview did not come to draw its picture");
        };
        const GstClockTime selected = 10 * 40 * GST_MSECOND;
        Check(
            !preview_sink->SetPreviewVisible(true, selected, selected + 1).ok(),
            "A fence later than the selection was accepted");
        Status(preview_sink->SetPreviewVisible(true, selected, fenced ? selected : 0));
        submit(0);
        settle(1);
        const auto old = quiesced();
        Check(!Take(preview_sink->PreviewReady()), "A picture older than the selection made the preview ready");
        Check(
            fenced ? !old.pictures && old.cleared : old.pictures && !old.cleared,
            fenced ? "A fenced preview drew a picture older than its selection"
                   : "A preview that is not fenced cleared a picture older than its selection");
        // A new selection with the fence of the first one, which is what the
        // bridge gives this sink when a shown channel is asked for again.
        // Three pictures tell the two thresholds apart, since a picture can
        // only come after the last one: one under the fence, which a fenced
        // preview clears and a sink that dropped the fence would draw; one at
        // the fence and under the new selection, which is drawn without
        // making it ready; and one at the new selection. Which fence the
        // bridge chooses is not tested here: its own interface reports
        // readiness against the selection, not the fence.
        Status(preview_sink->SetPreviewVisible(true, 20 * 40 * GST_MSECOND, fenced ? selected : 0));
        const auto rearmed = old;
        submit(5);
        settle(rearmed.pictures + rearmed.cleared + 1);
        const auto after_low = quiesced();
        Check(
            fenced ? after_low.cleared > rearmed.cleared && after_low.pictures == rearmed.pictures
                   : after_low.pictures > rearmed.pictures,
            "A preview given a fence under its selection did not honour it");
        Check(!Take(preview_sink->PreviewReady()), "A picture under the fence made the preview ready");
        const auto again = after_low;
        submit(10);
        settle(again.pictures + again.cleared + 1);
        const auto after_fence = quiesced();
        Check(
            after_fence.pictures > again.pictures && after_fence.cleared == again.cleared,
            "A preview asked for again cleared a picture it had been shown since its first selection");
        Check(!Take(preview_sink->PreviewReady()), "A picture older than the second selection made it ready");
        submit(20);
        wait_ready();
        // A hidden preview clears its window, whatever state its owner
        // found the output in.
        if (fenced)
          preview_sink->HidePreview();
        else
          Status(preview_sink->SetPreviewVisible(false, 0));
        // A draw that had begun may finish as it was: hiding deliberately
        // lets a callback that already read the visible epoch run to its end.
        const auto before = quiesced();
        submit(21);
        settle(before.pictures + before.cleared + 1);
        Check(
            draws().pictures == before.pictures && draws().cleared > before.cleared, "A hidden preview drew a picture");
        preview_sink.reset();
      }
      {
        // A preview that does not wait for a surface is given none while both
        // are in use, and one again when one has come back.
        preview_sink = Take(hm::program::VaProgramSink::Create(preview));
        Buffer first(Take(preview_sink->TryAcquire()), gst_buffer_unref);
        Buffer second(Take(preview_sink->TryAcquire()), gst_buffer_unref);
        Check(first && second, "A preview with free surfaces was given none");
        // It answers at once. The configured operation timeout is ten
        // seconds: an implementation that waited it out and then returned no
        // surface would pass the rest of this, and would again let a side
        // preview hold a pair while a pause or a seek waits.
        const auto asked = std::chrono::steady_clock::now();
        Check(!Take(preview_sink->TryAcquire()), "A preview with no free surface was given one");
        Check(
            std::chrono::steady_clock::now() - asked < std::chrono::seconds(1),
            "A preview with no free surface waited for one");
        first.reset();
        Buffer third(Take(preview_sink->TryAcquire()), gst_buffer_unref);
        Check(third != nullptr, "A surface that came back was not given again");
        second.reset();
        third.reset();
        preview_sink.reset();
      }
      // The diagnostic capture: one picture of what the window presents, with its time on the output's
      // timeline. Each picture's grey quarter names the frame it was drawn from, and the time it was pushed
      // with names the same frame: a capture whose picture and time disagree fails here.
      for (const auto format : {GST_VIDEO_FORMAT_NV12, GST_VIDEO_FORMAT_P010_10LE}) {
        std::cout << "Testing the preview capture in " << gst_video_format_to_string(format) << '\n' << std::flush;
        auto shown = preview;
        // A pushed picture's surface is out of the pool for as long as the sink has the picture. This part
        // looks at a surface while the sink has the picture before it, so its pool has room for both and
        // for the one being rendered.
        shown.pool_frames = 4;
        Check(gst_video_info_set_format(&shown.video, format, 384, 192), "Invalid capture test format");
        shown.video.fps_n = 25;
        shown.video.fps_d = 1;
        shown.video.colorimetry = info.colorimetry;
        shown.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
        preview_sink = Take(hm::program::VaProgramSink::Create(shown));
        Quarters quarters;
        using Captured = absl::StatusOr<hm::program::PreviewFrameCapture>;
        const size_t whole = hm::program::kMaximumPreviewFrameCaptureBytes;
        // The frame pushed at each time of the current timeline.
        std::map<GstClockTime, int> pushed;
        // The surface of the picture pushed last: its memory's address, to tell surfaces apart.
        const GstMemory* last_surface = nullptr;
        const auto push = [&](int place, int frame) {
          Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
          quarters.Render(buffer.get(), shown.video, frame);
          last_surface = gst_buffer_peek_memory(buffer.get(), 0);
          Status(preview_sink->Push(buffer.release(), place * 40 * GST_MSECOND, 40 * GST_MSECOND));
          pushed[place * 40 * GST_MSECOND] = frame;
        };
        const auto capture = [&](size_t bound = hm::program::kMaximumPreviewFrameCaptureBytes) {
          Captured captured = absl::UnknownError("not answered");
          Status(preview_sink->CapturePresented(bound, &captured));
          return captured;
        };
        // A capture with a picture: its size, and the frame its pixels show is the frame its time names.
        const auto picture = [&](const Captured& captured, unsigned width, unsigned height, const char* when) {
          Check(captured.ok(), std::string(when) + ": " + captured.status().ToString());
          Check(captured->width == width && captured->height == height, std::string(when) + ": the picture's size");
          const auto named = pushed.find(captured->time);
          Check(named != pushed.end(), std::string(when) + ": the capture's time is no pushed picture's");
          Check(
              Quarters::Shown(*captured) == named->second,
              std::string(when) + ": the captured pixels show frame " + std::to_string(Quarters::Shown(*captured)) +
                  " and the capture's time names frame " + std::to_string(named->second));
          return captured->time;
        };
        // No picture: answered at once, long before the ten seconds a wait for a draw may take.
        const auto absent = [&](const char* when) {
          const auto asked = std::chrono::steady_clock::now();
          const auto captured = capture();
          Check(absl::IsNotFound(captured.status()), std::string(when) + ": " + captured.status().ToString());
          Check(
              std::chrono::steady_clock::now() - asked < std::chrono::seconds(2),
              std::string(when) + ": a capture with no picture on its way waited for one");
        };
        const auto ready = [&] {
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
          while (!Take(preview_sink->PreviewReady()) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          Check(Take(preview_sink->PreviewReady()), "No draw of the selected picture");
        };
        Captured unused = absl::UnknownError("unused");
        Check(
            absl::IsFailedPrecondition(preview_sink->CapturePresented(0, &unused)) &&
                absl::IsFailedPrecondition(preview_sink->CapturePresented(whole, nullptr)),
            "A capture without a bound or a place for its picture was taken");
        absent("before the first picture");
        // The first picture of the timeline is on its way to the window: the capture waits for its draw.
        push(0, 3);
        Check(picture(capture(), 384, 192, "the first picture") == 0, "the first picture's time");
        Check(capture()->current, "the first picture belongs to the selection");
        // The sink reads a picture's surface after the push, so the surface stays the picture's for as long
        // as the sink holds the picture: the pool hands out another one, and what is rendered into that
        // leaves the window's picture as it was.
        {
          Buffer next(Take(preview_sink->Acquire()), gst_buffer_unref);
          Check(
              gst_buffer_peek_memory(next.get(), 0) != last_surface,
              "the surface of the picture on the window was handed out again");
          quarters.Render(next.get(), shown.video, 9);
          picture(capture(), 384, 192, "the picture on the window while the next one is rendered");
        }
        // While pictures come, every capture's pixels and time are one picture's, and time does not go back.
        GstClockTime last = 0;
        for (int place = 1; place <= 12; ++place) {
          push(place, place + 3);
          const auto time = picture(capture(), 384, 192, "a picture in a run of them");
          Check(time >= last, "a capture went back in time");
          last = time;
        }
        // A bound under the picture's size reads a level of its pyramid: half each side, the same picture.
        picture(capture(100000), 192, 96, "a picture over the bound");
        picture(capture(384 * 192 * 4), 384, 192, "a picture of exactly the bound");
        const auto pixel = capture(4);
        Check(pixel.ok() && pixel->width == 1 && pixel->height == 1 && pixel->rgba.size() == 4, "one pixel");
        Check(absl::IsOutOfRange(capture(3).status()), "a bound that holds no pixel");
        // The window comes to show the newest picture it was given.
        const auto newest = [&] {
          const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
          for (;;) {
            const auto captured = capture();
            if (captured.ok() && captured->time == pushed.rbegin()->first)
              return;
            Check(std::chrono::steady_clock::now() < deadline, "The window did not come to show its newest picture");
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
          }
        };
        newest();
        // A paused output still holds its picture, and gives the same one twice.
        Status(preview_sink->SetPaused(true));
        const auto held = picture(capture(), 384, 192, "a paused picture");
        Check(picture(capture(), 384, 192, "a paused picture again") == held, "a paused output changed its picture");
        Status(preview_sink->SetPaused(false));
        // A hidden preview presents nothing.
        Status(preview_sink->SetPreviewVisible(false, 0));
        absent("a hidden preview");
        // Shown again for a later time, a preview that draws any picture shows the one it held, which is
        // older than the selection: the picture is captured and is not the selection's.
        Status(preview_sink->SetPreviewVisible(true, 20 * 40 * GST_MSECOND));
        auto older = capture();
        picture(older, 384, 192, "the picture a new selection found in the window");
        Check(!older->current && older->time < 20 * 40 * GST_MSECOND, "an older picture took the selection's place");
        push(20, 9);
        ready();
        older = capture();
        Check(
            picture(older, 384, 192, "the selection's picture") == 20 * 40 * GST_MSECOND && older->current, "selected");
        // A fenced preview draws no picture older than its selection: its window is cleared, and nothing
        // is captured, at once.
        Status(preview_sink->SetPreviewVisible(false, 0));
        Status(preview_sink->SetPreviewVisible(true, 30 * 40 * GST_MSECOND, 30 * 40 * GST_MSECOND));
        absent("a fenced preview holding an older picture");
        push(30, 11);
        ready();
        Check(picture(capture(), 384, 192, "the fenced selection's picture") == 30 * 40 * GST_MSECOND, "fenced");
        // A seek starts the timeline again, and the sink holds no picture of the old one: a capture
        // before the new timeline's first picture has none.
        Status(preview_sink->ResetTimeline());
        pushed.clear();
        absent("after the timeline started again");
        // The new timeline's first picture has the time the old one's first picture had, and is another
        // frame. The capture waits for its draw and shows it.
        push(0, 14);
        Check(picture(capture(), 384, 192, "the first picture after a seek") == 0, "the time after a seek");
        push(1, 15);
        picture(capture(), 384, 192, "the second picture after a seek");
        // A timeline whose first picture a hidden preview takes: the draw that would have answered clears
        // the window, and the capture has no picture then, not ten seconds later.
        Status(preview_sink->ResetTimeline());
        pushed.clear();
        Status(preview_sink->SetPreviewVisible(false, 0));
        push(0, 5);
        absent("a hidden preview taking its timeline's first picture");
        // Shown again, the picture the sink took while hidden is the selection's.
        Status(preview_sink->SetPreviewVisible(true, 0));
        Check(picture(capture(), 384, 192, "the picture a hidden preview took") == 0, "shown again");
        Check(capture()->current, "the picture a hidden preview took belongs to the selection that shows it");
        // A stream that has ended leaves its last picture in the window.
        push(1, 6);
        Status(preview_sink->Finish());
        Check(picture(capture(), 384, 192, "the picture a finished stream left") == 40 * GST_MSECOND, "the end");
        preview_sink.reset();
      }
      // The surface a picture was pushed in is the picture's for as long as the sink has it, shown or taken
      // while hidden. With the smallest pool, the picture in the sink and the other surface out, there is
      // none to give; what is rendered into the other one leaves the sink's picture as it was; and when
      // the sink has let the picture go for a newer one, its surface is given again.
      for (const bool hidden : {false, true}) {
        std::cout << "Testing the surface of a picture " << (hidden ? "a hidden preview took" : "on the window") << '\n'
                  << std::flush;
        auto held = preview;
        held.pool_frames = 2;
        preview_sink = Take(hm::program::VaProgramSink::Create(held));
        Quarters quarters;
        const auto capture = [&] {
          absl::StatusOr<hm::program::PreviewFrameCapture> captured = absl::UnknownError("not answered");
          Status(preview_sink->CapturePresented(hm::program::kMaximumPreviewFrameCaptureBytes, &captured));
          return captured;
        };
        if (hidden)
          Status(preview_sink->SetPreviewVisible(false, 0));
        {
          Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
          quarters.Render(buffer.get(), held.video, 3);
          Status(preview_sink->Push(buffer.release(), 0, 40 * GST_MSECOND));
        }
        // The sink has taken the picture once it has drawn it, or cleared its hidden window for it.
        const auto taken = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        const auto drawn = [&] {
          const auto draws = Take(preview_sink->PreviewDrawn());
          return hidden ? draws.cleared > 0 : draws.pictures > 0;
        };
        while (!drawn() && std::chrono::steady_clock::now() < taken)
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Check(drawn(), "The sink did not take its first picture");
        {
          Buffer other(Take(preview_sink->Acquire()), gst_buffer_unref);
          Check(!Take(preview_sink->TryAcquire()), "the surface of the picture the sink has was given again");
          quarters.Render(other.get(), held.video, 9);
        }
        if (hidden)
          Status(preview_sink->SetPreviewVisible(true, 0));
        auto captured = capture();
        Check(
            captured.ok() && captured->time == 0 && Quarters::Shown(*captured) == 3,
            "the picture in the sink changed with what was rendered into another surface");
        // A newer picture takes the window, and the first one's surface comes back: the pool's two are out
        // while the second waits here, and an output that kept the first one's would stall on the third.
        for (int place = 1; place <= 2; ++place) {
          Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
          quarters.Render(buffer.get(), held.video, 3 + place);
          Status(preview_sink->Push(buffer.release(), place * 40 * GST_MSECOND, 40 * GST_MSECOND));
        }
        preview_sink.reset();
      }
      // A paced sink has two pictures at a time: the one on the window and the one it has prepared and keeps
      // for its time. Each keeps its surface through all of that wait. With two surfaces, the first picture
      // drawn and the second due four seconds later, there is no surface to give while the second waits:
      // the pool is looked at for one second of the four. An output that kept only the surface of the
      // picture its converter was given last would give the shown picture's back as soon as the second had
      // passed the converter. A capture's redraw makes the sink present what it has prepared, so a capture
      // then has to be the waiting picture's. When it is answered is not checked: one answered by that
      // picture's own draw at four seconds would pass. A flush lets both surfaces go.
      // A host that stalls for three seconds here, between the first picture's draw and the last look,
      // fails the case with a message that is then not true: the second picture's time has come.
      {
        std::cout << "Testing the surfaces of a shown picture and of one waiting for its time\n" << std::flush;
        auto waiting = preview;
        waiting.pool_frames = 2;
        waiting.realtime = true;
        preview_sink = Take(hm::program::VaProgramSink::Create(waiting));
        Quarters quarters;
        const auto give = [&](int frame, GstClockTime time) {
          Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
          quarters.Render(buffer.get(), waiting.video, frame);
          Status(preview_sink->Push(buffer.release(), time, 40 * GST_MSECOND));
        };
        give(3, 0);
        const auto drawn = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        while (!Take(preview_sink->PreviewReady()) && std::chrono::steady_clock::now() < drawn)
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
        Check(Take(preview_sink->PreviewReady()), "The paced preview did not draw its first picture");
        give(4, 4 * GST_SECOND);
        const auto waited = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (std::chrono::steady_clock::now() < waited) {
          Buffer given(Take(preview_sink->TryAcquire()), gst_buffer_unref);
          Check(!given, "a surface was given while the sink had a shown picture and one waiting for its time");
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        absl::StatusOr<hm::program::PreviewFrameCapture> early = absl::UnknownError("not answered");
        Status(preview_sink->CapturePresented(hm::program::kMaximumPreviewFrameCaptureBytes, &early));
        Check(early.ok(), "the capture of a preview with a picture waiting: " + early.status().ToString());
        Check(
            early->time == 4 * GST_SECOND && Quarters::Shown(*early) == 4,
            "a capture taken a second after a picture due at four seconds was pushed names the picture at " +
                std::to_string(early->time) + " ns and shows frame " + std::to_string(Quarters::Shown(*early)));
        Status(preview_sink->ResetTimeline());
        Buffer first(Take(preview_sink->TryAcquire()), gst_buffer_unref);
        Buffer second(Take(preview_sink->TryAcquire()), gst_buffer_unref);
        Check(first && second, "a flushed timeline kept a surface of the pictures it had");
        first.reset();
        second.reset();
        preview_sink.reset();
      }
      // A paced preview whose producer is ahead of its clock: every surface is out, in the queue before the
      // sink and in the sink, and the producer waits for one at every picture. That wait is what keeps the
      // producer to the clock, so the surface it is given must be one the sink has let go: a picture the
      // sink still has, waiting for its time, would otherwise show the picture rendered next into its
      // surface. The pictures are due half a second after the output starts, so none is late, and a capture
      // every fourth one compares the pixels the window presents with the picture its time names: with
      // the pool the runners use, in both formats, and with the smallest pool.
      for (const auto [format, pool] :
           {std::pair{GST_VIDEO_FORMAT_NV12, 8u}, {GST_VIDEO_FORMAT_P010_10LE, 8u}, {GST_VIDEO_FORMAT_NV12, 2u}}) {
        std::cout << "Testing a paced preview pushed ahead of its clock in " << gst_video_format_to_string(format)
                  << " with " << pool << " surfaces\n"
                  << std::flush;
        auto ahead = preview;
        ahead.pool_frames = pool;
        ahead.realtime = true;
        Check(gst_video_info_set_format(&ahead.video, format, 384, 192), "Invalid paced test format");
        ahead.video.fps_n = 25;
        ahead.video.fps_d = 1;
        ahead.video.colorimetry = info.colorimetry;
        ahead.video.chroma_site = GST_VIDEO_CHROMA_SITE_JPEG;
        preview_sink = Take(hm::program::VaProgramSink::Create(ahead));
        Quarters quarters;
        constexpr int kPictures = 40;
        const GstClockTime start = 500 * GST_MSECOND;
        std::map<GstClockTime, int> pushed;
        int captures = 0, behind = 0;
        const auto look = [&](int newest) {
          absl::StatusOr<hm::program::PreviewFrameCapture> captured = absl::UnknownError("not answered");
          Status(preview_sink->CapturePresented(hm::program::kMaximumPreviewFrameCaptureBytes, &captured));
          Check(captured.ok(), "a paced preview's capture: " + captured.status().ToString());
          const auto named = pushed.find(captured->time);
          Check(named != pushed.end(), "a paced capture's time is no pushed picture's");
          Check(
              Quarters::Shown(*captured) == named->second % 16,
              "a paced preview's captured pixels show frame " + std::to_string(Quarters::Shown(*captured)) +
                  " of sixteen and the capture's time names picture " + std::to_string(named->second) +
                  ", with picture " + std::to_string(newest) + " pushed last");
          ++captures;
          behind += named->second < newest;
        };
        const auto began = std::chrono::steady_clock::now();
        for (int place = 0; place < kPictures; ++place) {
          Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
          quarters.Render(buffer.get(), ahead.video, place % 16);
          const GstClockTime time = start + place * 40 * GST_MSECOND;
          pushed[time] = place;
          Status(preview_sink->Push(buffer.release(), time, 40 * GST_MSECOND));
          if (place % 4 == 3)
            look(place);
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        Status(preview_sink->Finish());
        look(kPictures - 1);
        std::cout << "  " << kPictures << " pictures pushed in " << seconds << " s, " << captures << " captures, "
                  << behind << " of a picture older than the newest pushed\n"
                  << std::flush;
        // The clock held the producer back through the pool: the pictures took their time, and the window
        // was behind the producer when it was looked at.
        Check(seconds >= (kPictures - int(pool) - 8) * 0.040, "a paced preview did not hold its producer to the clock");
        Check(behind > 0, "the paced preview was never behind its producer: the test showed nothing");
        preview_sink.reset();
      }
      {
        // Only a preview has a picture to capture.
        auto discard = Take(hm::program::VaProgramSink::Create(config));
        absl::StatusOr<hm::program::PreviewFrameCapture> captured = absl::UnknownError("not answered");
        Check(
            absl::IsFailedPrecondition(
                discard->CapturePresented(hm::program::kMaximumPreviewFrameCaptureBytes, &captured)),
            "An output that is no preview took a capture");
      }
      preview.audio = hm::program::VaProgramAudioConfig{
          {48000, 2},
          8192,
          192000,
          "hstream_null",
          false,
          hm::gst::PacedPlaybackSettings{16683, 4170, 0, 64, 3 * GST_SECOND, 1, 16384, 2, 3 * GST_SECOND}};
      std::cout << "Testing clocked GL/ALSA preview\n" << std::flush;
      preview.realtime = true;
      preview_sink = Take(hm::program::VaProgramSink::Create(preview));
      for (int64_t i = 0; i < 5; ++i) {
        if (i == 2) {
          Status(preview_sink->SetPaused(true));
          Status(preview_sink->SetAudioMuted(true));
          std::this_thread::sleep_for(std::chrono::milliseconds(80));
          Status(preview_sink->SetAudioMuted(false));
          Status(preview_sink->SetPaused(false));
        }
        Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), preview.video);
        Status(preview_sink->Push(buffer.release(), i * 40 * GST_MSECOND, 40 * GST_MSECOND));
        Status(preview_sink->PushAudio({i * 1920, {48000, 2}, std::vector<float>(3840)}));
      }
      // Both PCM sample zero and video timestamp zero must be accepted after
      // flushing an active GL/ALSA timeline, without recreating the owner.
      Status(preview_sink->ResetTimeline());
      Check(!Take(preview_sink->PreviewReady()), "Seek retained preview readiness from the old timeline");
      for (int64_t i = 0; i < 5; ++i) {
        Buffer buffer(Take(preview_sink->Acquire()), gst_buffer_unref);
        tile.Render(buffer.get(), preview.video);
        Status(preview_sink->Push(buffer.release(), i * 40 * GST_MSECOND, 40 * GST_MSECOND));
        Status(preview_sink->PushAudio({i * 1920, {48000, 2}, std::vector<float>(3840)}));
      }
      Status(preview_sink->Finish());
    }
    std::cout << "Program output bounds, cancellation, deadlines, HEVC mux EOS and GL preview passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

int main(int argc, char** argv) {
  hm::media::test::Directory audio_environment;
  const auto alsa = audio_environment.path / "asound.conf";
  {
    std::ofstream config(alsa);
    // The unrestricted ALSA null device advertises DSD rates through UINT_MAX;
    // GStreamer 1.24's DSD probing overflows and loops forever. A PCM-only
    // conversion wrapper exercises ALSA without that unrelated driver probe.
    config << "</usr/share/alsa/alsa.conf>\npcm.hstream_null { type linear slave { pcm null format S16_LE } }\n";
    Check(bool(config), "Cannot prepare bounded ALSA test device");
  }
  g_setenv("ALSA_CONFIG_PATH", alsa.c_str(), TRUE);
  g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  g_setenv("GST_GL_API", "gles2", TRUE);
  gst_init(&argc, &argv);
  return hm::gpu::va_import_testing::UnderEachMode([&] { return Exercise(); });
}
