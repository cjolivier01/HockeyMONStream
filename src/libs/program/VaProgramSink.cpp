#include "hstream/src/libs/program/VaProgramSink.h"

#include <fcntl.h>
#include <gst/app/gstappsrc.h>
#include <gst/audio/audio.h>
#include <gst/gl/gl.h>
#include <gst/gl/gstglfuncs.h>
#include <gst/video/videooverlay.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>

#include "hstream/src/libs/common/GlPreviewSampling.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/gpu/vaapi/VaElement.h"
#include "hstream/src/libs/media/Mp4AudioEdit.h"
#include "hstream/src/libs/program/EncodedColorimetry.h"

// OpenGL 3 and OpenGL ES 3 names, for a build whose GL headers are OpenGL ES 2's.
#ifndef GL_PIXEL_PACK_BUFFER
#define GL_PIXEL_PACK_BUFFER 0x88EB
#endif
#ifndef GL_PIXEL_PACK_BUFFER_BINDING
#define GL_PIXEL_PACK_BUFFER_BINDING 0x88ED
#endif

namespace hm::program {
namespace {
using Clock = std::chrono::steady_clock;
bool Encoded(VaProgramSinkKind kind) {
  return kind == VaProgramSinkKind::kHevcMp4 || kind == VaProgramSinkKind::kH264Mp4;
}
Clock::time_point Deadline(GstClockTime timeout) {
  const auto now = Clock::now();
  const auto delay = std::chrono::nanoseconds(timeout);
  return delay > Clock::time_point::max() - now ? Clock::time_point::max() : now + delay;
}
bool SetUnsigned(GstElement* element, const char* name, unsigned number) {
  auto* spec = element ? g_object_class_find_property(G_OBJECT_GET_CLASS(element), name) : nullptr;
  if (!spec || G_PARAM_SPEC_VALUE_TYPE(spec) != G_TYPE_UINT)
    return false;
  GValue value = G_VALUE_INIT;
  g_value_init(&value, G_TYPE_UINT);
  g_value_set_uint(&value, number);
  const bool valid = !g_param_value_validate(spec, &value);
  if (valid)
    g_object_set_property(G_OBJECT(element), name, &value);
  g_value_unset(&value);
  return valid;
}
struct PreviewEpoch {
  bool visible;
  GstClockTime minimum_time;
  // Draw no picture older than this, the one glimagesink holds included.
  // Zero draws any picture.
  GstClockTime drawn_from;
  std::atomic<GstClockTime> drawn_pts{GST_CLOCK_TIME_NONE};
  bool presented{false}; // Processing owner only.
  PreviewEpoch(bool visible, GstClockTime time, GstClockTime drawn_from)
      : visible(visible), minimum_time(time), drawn_from(drawn_from) {}
};
absl::Status NothingPresented() {
  return absl::NotFoundError("GPU preview has not presented a frame");
}
// One diagnostic capture, armed by the processing owner and answered by the
// GL thread at the sink's next draw: with the picture that draw presents, or
// with none where it clears the window.
struct PreviewCapture {
  size_t maximum_bytes{};
  std::mutex mutex;
  std::condition_variable answered;
  bool done{false};
  absl::StatusOr<PreviewFrameCapture> result = NothingPresented();
  void Answer(absl::StatusOr<PreviewFrameCapture> answer) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      result = std::move(answer);
      done = true;
    }
    answered.notify_all();
  }
};
struct PreviewState {
  std::shared_ptr<PreviewEpoch> epoch = std::make_shared<PreviewEpoch>(true, 0, 0);
  // What the GL callback has done since the sink was made: let a picture be
  // drawn, or cleared the window instead.
  std::atomic<uint64_t> pictures{0}, cleared{0};
  // How many of the pictures drawn had another time than the one drawn before
  // it on the same timeline, and that one's time.
  std::atomic<uint64_t> different{0};
  std::atomic<GstClockTime> last_drawn{GST_CLOCK_TIME_NONE};
  std::atomic<bool> sampling_failed{false};
  // The armed capture, if any. `capturing` lets a draw that has none pass
  // with one load.
  std::atomic<bool> capturing{false};
  std::shared_ptr<PreviewCapture> capture;
  // The capture a draw has to answer, taken from the state.
  std::shared_ptr<PreviewCapture> TakeCapture() {
    if (!capturing.load(std::memory_order_acquire))
      return {};
    return std::atomic_exchange(&capture, std::shared_ptr<PreviewCapture>());
  }
  // The picture the sink is given is made from the pushed VA surface by the GL
  // colour converter, and the GPU runs that conversion only when something
  // makes it, which a draw at the picture's time need not do: in a display
  // without a surface, a picture that had been drawn was still made from its
  // VA surface when it was next read back. So a picture reads its surface for
  // as long as the sink has it, drawn or not, and the surface has to stay out
  // of the pool for all of that time: while the picture waits for its time
  // and while it is on the window. The upload's output names the pushed
  // buffer as its parent. GStreamer 1.24's converter copies its input's metas
  // to its output, that one among them, so there the surface lives as long as
  // the picture. 1.28's converter copies none: it lets its input go when it
  // has issued the conversion, the pool hands the surface out again, the next
  // picture is rendered into it, and the picture in the sink then shows that
  // one. So the converter's output is given the converter's input as its
  // parent here, whatever the converter does. The surface goes back to the
  // pool when the sink lets the picture go: for a newer one, when it drops
  // the picture, or when the timeline is flushed. An output that waits for a
  // surface waits for the sink then, and one that does not wait leaves a
  // picture out.
  // `converting` is the input the converter has been given and has not yet
  // answered with an output; both probes run on the stream's own thread.
  std::atomic<GstBuffer*> converting{nullptr};
  void Converting(GstBuffer* input) {
    if (auto* earlier = converting.exchange(input, std::memory_order_acq_rel))
      gst_buffer_unref(earlier);
  }
  ~PreviewState() {
    Converting(nullptr);
  }
};
// The converter is given a picture: it is kept until the converter's output has it.
GstPadProbeReturn ConverterInput(GstPad*, GstPadProbeInfo* info, gpointer data) noexcept {
  const auto& state = *static_cast<std::shared_ptr<PreviewState>*>(data);
  if (auto* input = GST_PAD_PROBE_INFO_BUFFER(info))
    state->Converting(gst_buffer_ref(input));
  return GST_PAD_PROBE_OK;
}
// The converter's output for that picture: where it is another buffer, it keeps its input, and with the
// input the surface the input was uploaded from.
GstPadProbeReturn ConverterOutput(GstPad*, GstPadProbeInfo* info, gpointer data) noexcept {
  const auto& state = *static_cast<std::shared_ptr<PreviewState>*>(data);
  auto* picture = GST_PAD_PROBE_INFO_BUFFER(info);
  auto* input = picture ? state->converting.exchange(nullptr, std::memory_order_acq_rel) : nullptr;
  if (!input)
    return GST_PAD_PROBE_OK;
  if (input != picture) {
    picture = gst_buffer_make_writable(picture);
    gst_buffer_add_parent_buffer_meta(picture, input);
    GST_PAD_PROBE_INFO_DATA(info) = picture;
  }
  gst_buffer_unref(input);
  return GST_PAD_PROBE_OK;
}
// The one readback of a preview picture: the texture a draw is about to
// present, at the first level of its mip pyramid that fits the request's
// bound. FilterGlPreview has just built the pyramid and checked that the
// sample is one 2D GL texture. The rows of a GStreamer video texture start at
// the picture's top, and so do the rows read here.
absl::StatusOr<PreviewFrameCapture> ReadPresented(
    GstGLContext* context,
    GstSample* sample,
    bool current,
    size_t maximum_bytes) noexcept {
  absl::StatusOr<PreviewFrameCapture> result = absl::UnavailableError("OpenGL presented-frame readback failed");
  try {
    auto* buffer = gst_sample_get_buffer(sample);
    auto* image = reinterpret_cast<GstGLMemory*>(gst_buffer_peek_memory(buffer, 0));
    const auto level = PreviewFrameCaptureLevel(
        static_cast<unsigned>(gst_gl_memory_get_texture_width(image)),
        static_cast<unsigned>(gst_gl_memory_get_texture_height(image)),
        maximum_bytes);
    // A level other than the texture itself can be attached from OpenGL 3 and OpenGL ES 3 on.
    const bool levels =
        gst_gl_context_check_gl_version(context, GstGLAPI(GST_GL_API_OPENGL | GST_GL_API_OPENGL3), 3, 0) ||
        gst_gl_context_check_gl_version(context, GST_GL_API_GLES2, 3, 0);
    if (!level.width) {
      result = absl::OutOfRangeError("The capture bound holds no pixel of the presented frame");
    } else if (level.level && !levels) {
      result =
          absl::OutOfRangeError("The presented frame exceeds the capture bound and this OpenGL reads no reduced level");
    } else {
      PreviewFrameCapture picture;
      picture.rgba.resize(static_cast<size_t>(level.width) * level.height * 4u);
      const auto* gl = context->gl_vtable;
      // Attribute errors to this readback, not to an earlier draw.
      for (int i = 0; i < 16 && gl->GetError() != GL_NO_ERROR; ++i) {
      }
      GLint framebuffer = 0, alignment = 4, pack_buffer = 0;
      gl->GetIntegerv(GL_FRAMEBUFFER_BINDING, &framebuffer);
      gl->GetIntegerv(GL_PACK_ALIGNMENT, &alignment);
      if (levels) {
        // A bound pack buffer would take the pixels instead of the host's memory.
        gl->GetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack_buffer);
        if (pack_buffer)
          gl->BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
      }
      GLuint target = 0;
      gl->GenFramebuffers(1, &target);
      gl->BindFramebuffer(GL_FRAMEBUFFER, target);
      gl->FramebufferTexture2D(
          GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gst_gl_memory_get_texture_id(image), GLint(level.level));
      const bool complete = gl->CheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
      if (complete) {
        gl->PixelStorei(GL_PACK_ALIGNMENT, 1);
        gl->ReadPixels(
            0, 0, GLsizei(level.width), GLsizei(level.height), GL_RGBA, GL_UNSIGNED_BYTE, picture.rgba.data());
        gl->PixelStorei(GL_PACK_ALIGNMENT, alignment);
      }
      // The draw that follows finds the state it left.
      gl->BindFramebuffer(GL_FRAMEBUFFER, GLuint(framebuffer));
      gl->DeleteFramebuffers(1, &target);
      if (pack_buffer)
        gl->BindBuffer(GL_PIXEL_PACK_BUFFER, GLuint(pack_buffer));
      if (complete && gl->GetError() == GL_NO_ERROR) {
        picture.width = level.width;
        picture.height = level.height;
        picture.time = GST_BUFFER_PTS(buffer);
        picture.current = current;
        result = std::move(picture);
      }
    }
  } catch (const std::bad_alloc&) {
    result = absl::ResourceExhaustedError("presented-frame capture allocation failed");
  } catch (...) {
    result = absl::InternalError("presented-frame capture failed with a C++ exception");
  }
  return result;
}
gboolean PreviewDraw(GstElement*, GstGLContext* context, GstSample* sample, gpointer data) noexcept {
  const auto& state = *static_cast<std::shared_ptr<PreviewState>*>(data);
  const auto epoch = std::atomic_load(&state->epoch);
  auto* buffer = sample ? gst_sample_get_buffer(sample) : nullptr;
  const bool timed = buffer && GST_BUFFER_PTS_IS_VALID(buffer);
  const bool current = timed && GST_BUFFER_PTS(buffer) >= epoch->minimum_time;
  const bool drawable = !epoch->drawn_from || (timed && GST_BUFFER_PTS(buffer) >= epoch->drawn_from);
  if (!epoch->visible || !drawable) {
    context->gl_vtable->ClearColor(0, 0, 0, 1);
    context->gl_vtable->Clear(GL_COLOR_BUFFER_BIT);
    state->cleared.fetch_add(1, std::memory_order_relaxed);
    // An armed capture is answered by the sink's next draw, and this one presents nothing.
    if (const auto capture = state->TakeCapture())
      capture->Answer(NothingPresented());
    return TRUE; // Suppress glimagesink's video drawing, including exposes.
  }
  if (sample && !hm::preview::FilterGlPreview(context, sample)) {
    state->sampling_failed.store(true, std::memory_order_release);
    return TRUE;
  }
  if (current)
    epoch->drawn_pts.store(GST_BUFFER_PTS(buffer), std::memory_order_release);
  state->pictures.fetch_add(1, std::memory_order_relaxed);
  if (timed && state->last_drawn.exchange(GST_BUFFER_PTS(buffer), std::memory_order_relaxed) != GST_BUFFER_PTS(buffer))
    state->different.fetch_add(1, std::memory_order_relaxed);
  // An armed capture reads the picture this draw presents. Any other draw
  // passes with one load.
  if (const auto capture = state->TakeCapture())
    capture->Answer(sample ? ReadPresented(context, sample, current, capture->maximum_bytes) : NothingPresented());
  return FALSE; // Let glimagesink render the imported GPU texture.
}
void FencePreview(GstElement* sink) {
  GstGLContext* context{};
  g_object_get(sink, "context", &context, nullptr);
  if (!context)
    return; // No GL context means no draw has started yet.
  // This is called from the processing owner, never a GL callback. The
  // synchronous message runs after the current draw callback and buffer swap.
  // Scheduling an async message *inside* client-draw is insufficient: GLib
  // may dispatch it immediately on the same thread, before the default draw.
  gst_gl_context_thread_add(context, [](GstGLContext*, gpointer) {}, nullptr);
  gst_object_unref(context);
}
// Asks the sink to draw the picture it holds once more, and returns when the
// GL thread has done so. A sink that holds none draws nothing: one that has
// not taken its timeline's first picture yet. Called from the processing
// owner.
void RedrawPreview(GstElement* sink) {
  GstGLContext* context{};
  g_object_get(sink, "context", &context, nullptr);
  if (!context)
    return; // No GL context means no draw has started yet.
  gst_video_overlay_expose(GST_VIDEO_OVERLAY(sink));
  gst_gl_context_thread_add(context, [](GstGLContext*, gpointer) {}, nullptr);
  gst_object_unref(context);
}
} // namespace
struct VaProgramSink::Impl {
  VaProgramSinkConfig config;
  std::unique_ptr<gpu::VaOutputPool> pool;
  GstElement *pipeline{}, *input{}, *sink{}, *audio_input{};
  GstBus* bus{};
  int fd{-1};
  GstClockTime previous{GST_CLOCK_TIME_NONE};
  int64_t audio_samples{};
  bool retired{false}, eos_sent{false}, finished{false}, audio_finalized{false};
  bool paused{false};
  // The pipeline waits in PAUSED until the first picture of its timeline has
  // reached its sink, and plays from the owner's next call on.
  bool started{false};
  std::atomic<bool> arrived{false};
  std::shared_ptr<PreviewState> preview;
  std::shared_ptr<hm::gst::PacedPlayback> paced_playback;
  gulong preview_draw_handler{};
  std::atomic<bool> cancelled{false};
  std::atomic<bool> timeline_interrupted{false};
  std::mutex wait_mutex;
  std::condition_variable wait_changed;
  // The time and length each picture of an archive was pushed with, until its
  // packet has left the parser, and where the encoder put the first of them.
  std::mutex pushed_mutex;
  std::deque<std::pair<GstClockTime, GstClockTime>> pushed;
  std::optional<gint64> encoder_origin;
  // The packets that left the parser and took no picture's time: one without
  // a time of its own, or one more than the pictures pushed.
  uint64_t unmatched{};
  // An archive's pictures keep their own times. A VA encoder of GStreamer
  // 1.24 stamps each packet by its count, one frame length after the
  // one before, from a start of its own choosing, whatever time its picture
  // came with. That closes a gap between two pictures, as the pairs a
  // superseded live rotation drops leave one, and everything after it would be
  // shown early against the sound. No archive has B-frames, so the parser's
  // access units leave in the pictures' order, one for each. Each is moved to
  // where its picture stands from the first one, on the encoder's own scale:
  // the first packet stays where the encoder put it, and so does the segment
  // that goes with it. An encoder that keeps the pictures' times, as 1.28's
  // do, is left as it is by the same arithmetic. A packet takes its picture's
  // time by its place alone. One that has no picture to take a time from is
  // counted, and `Finish` fails where the two did not stay in step.
  static GstPadProbeReturn OwnTime(GstPad*, GstPadProbeInfo* info, gpointer data) {
    auto& self = *static_cast<Impl*>(data);
    std::pair<GstClockTime, GstClockTime> picture;
    {
      std::lock_guard<std::mutex> lock(self.pushed_mutex);
      if (!GST_BUFFER_PTS_IS_VALID(GST_PAD_PROBE_INFO_BUFFER(info)) || self.pushed.empty()) {
        ++self.unmatched;
        return GST_PAD_PROBE_OK;
      }
      picture = self.pushed.front();
      self.pushed.pop_front();
    }
    auto* packet = gst_buffer_make_writable(GST_PAD_PROBE_INFO_BUFFER(info));
    GST_PAD_PROBE_INFO_DATA(info) = packet;
    const auto stamped = static_cast<gint64>(GST_BUFFER_PTS(packet));
    if (!self.encoder_origin)
      self.encoder_origin = stamped - static_cast<gint64>(picture.first);
    const gint64 own = *self.encoder_origin + static_cast<gint64>(picture.first);
    if (own < 0)
      return GST_PAD_PROBE_OK;
    // The decode time keeps its distance from the picture's.
    if (GST_BUFFER_DTS_IS_VALID(packet) && static_cast<gint64>(GST_BUFFER_DTS(packet)) + own - stamped >= 0)
      GST_BUFFER_DTS(packet) = static_cast<GstClockTime>(static_cast<gint64>(GST_BUFFER_DTS(packet)) + own - stamped);
    GST_BUFFER_PTS(packet) = static_cast<GstClockTime>(own);
    GST_BUFFER_DURATION(packet) = picture.second;
    return GST_PAD_PROBE_OK;
  }
  ~Impl() {
    if (paced_playback)
      paced_playback->Cancel();
    if (pipeline)
      gst_element_set_state(pipeline, GST_STATE_NULL);
    if (preview)
      preview->Converting(nullptr);
    if (sink && preview_draw_handler)
      g_signal_handler_disconnect(sink, preview_draw_handler);
    if (bus)
      gst_object_unref(bus);
    if (input)
      gst_object_unref(input);
    if (audio_input)
      gst_object_unref(audio_input);
    if (sink)
      gst_object_unref(sink);
    if (pipeline)
      gst_object_unref(pipeline);
    if (fd >= 0)
      close(fd);
  }
  absl::Status Retire(absl::Status status) {
    retired = true;
    return status;
  }
  // No sink of this graph changes state asynchronously, so a change is complete
  // in every element when this returns, whatever a sink holds, and the next one
  // never finds it pending. Asked for a state while an earlier change is
  // pending, a GStreamer pipeline only notes it: a resume then left the sound
  // sink paused, where its device may not start, and a pause that met the end
  // of an asynchronous start was never carried out.
  absl::Status SetState(GstState state, const char* refused) {
    const auto result = gst_element_set_state(pipeline, state);
    if (result == GST_STATE_CHANGE_SUCCESS)
      return absl::OkStatus();
    return Retire(
        absl::UnavailableError(
            result == GST_STATE_CHANGE_FAILURE ? refused : "Program output left a state change pending"));
  }
  // The pipeline, and with it the clock, starts once the timeline's first
  // picture is in the sink, as it did when the sink's own preroll started it,
  // or once the end of a stream without pictures is. A picture that came to a
  // clock already running would be late by its way there, and a sink that
  // drops late pictures would drop it and, never having rendered one, every
  // late picture after it. A paused output stays where it is.
  bool StartDue() const {
    return !started && !paused && arrived.load(std::memory_order_acquire);
  }
  absl::Status Start() {
    if (!StartDue())
      return absl::OkStatus();
    const auto status = SetState(GST_STATE_PLAYING, "Program output could not start");
    started = status.ok();
    return status;
  }
  // The timeline's first buffer, or its end, has reached the output's sink.
  // An owner that is waiting looks at once.
  static GstPadProbeReturn Arrived(GstPad*, GstPadProbeInfo* info, gpointer data) noexcept {
    auto& impl = *static_cast<Impl*>(data);
    const auto type = GST_PAD_PROBE_INFO_TYPE(info);
    const bool first = (type & (GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST)) ||
        GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS;
    if (first && !impl.arrived.load(std::memory_order_acquire))
      impl.Signal(impl.arrived);
    return GST_PAD_PROBE_OK;
  }
  absl::Status Poll(bool submitting = false) {
    if (preview && preview->sampling_failed.load(std::memory_order_acquire))
      return Retire(absl::UnavailableError("Could not filter the native GL preview"));
    if (cancelled.load(std::memory_order_relaxed))
      return absl::CancelledError("Program output cancelled");
    if (retired)
      return absl::FailedPreconditionError("Program output retired after failure");
    if (submitting && timeline_interrupted.load(std::memory_order_relaxed))
      return absl::AbortedError("Program submission interrupted for timeline reset");
    while (auto* message = gst_bus_pop_filtered(
               bus, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_EOS | GST_MESSAGE_LATENCY))) {
      if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_LATENCY) {
        const bool configured = gst_bin_recalculate_latency(GST_BIN(pipeline));
        gst_message_unref(message);
        if (!configured)
          return Retire(absl::UnavailableError("Cannot configure Program presentation latency"));
        continue;
      }
      if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
        GError* error{};
        gchar* debug{};
        gst_message_parse_error(message, &error, &debug);
        const std::string detail =
            std::string(error ? error->message : "Unknown output error") + (debug ? std::string(": ") + debug : "");
        g_clear_error(&error);
        g_free(debug);
        gst_message_unref(message);
        return Retire(absl::UnavailableError(detail));
      }
      gst_message_unref(message);
      if (!eos_sent)
        return Retire(absl::DataLossError("Program output ended before input EOS"));
      finished = true;
    }
    return Start();
  }
  void PauseUntil(Clock::time_point deadline, bool submitting = false) {
    std::unique_lock<std::mutex> lock(wait_mutex);
    // The pool and appsrc don't notify us when they have capacity. Recheck
    // them at the configured interval; seek and cancellation wake immediately.
    wait_changed.wait_until(lock, std::min(deadline, Deadline(config.cancellation_poll)), [&] {
      return cancelled.load(std::memory_order_relaxed) || StartDue() ||
          (submitting && timeline_interrupted.load(std::memory_order_relaxed));
    });
  }
  void Signal(std::atomic<bool>& flag) {
    {
      std::lock_guard<std::mutex> lock(wait_mutex);
      flag.store(true, std::memory_order_relaxed);
    }
    wait_changed.notify_one();
  }
};
VaProgramSink::VaProgramSink(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VaProgramSink::~VaProgramSink() = default;
absl::StatusOr<std::unique_ptr<VaProgramSink>> VaProgramSink::Create(const VaProgramSinkConfig& config) {
  if (!config.pool_frames || !config.operation_timeout || config.operation_timeout > uint64_t(INT64_MAX) ||
      !config.cancellation_poll || config.cancellation_poll > config.operation_timeout || config.video.fps_n <= 0 ||
      config.video.fps_d <= 0)
    return absl::InvalidArgumentError("Program output requires explicit positive bounds and frame rate");
  if (config.audio &&
      (config.audio->format.rate <= 0 || config.audio->format.rate > 96000 || config.audio->format.channels < 1 ||
       config.audio->format.channels > 2 || !config.audio->queue_samples ||
       config.audio->queue_samples > size_t(INT64_MAX) / (2 * sizeof(float)) || config.audio->bitrate <= 0))
    return absl::InvalidArgumentError("Program audio requires explicit mono/stereo format, bitrate and queue bound");
  std::string graph;
  switch (config.kind) {
    case VaProgramSinkKind::kDiscard:
      graph = "appsrc name=frames format=time ! fakesink name=output enable-last-sample=false";
      break;
    case VaProgramSinkKind::kH264Mp4:
    case VaProgramSinkKind::kHevcMp4:
      if (config.output_fd < 0 || !config.bitrate_kbps || !config.keyframe_interval ||
          !config.maximum_encoded_packet_bytes)
        return absl::InvalidArgumentError(
            "Encoded output requires a descriptor, bitrate, key interval and packet bound");
      break;
    case VaProgramSinkKind::kPreview:
      if (config.pool_frames < 2)
        return absl::InvalidArgumentError(
            "GL preview requires two surfaces so a displayed frame cannot block its replacement");
      graph =
          "appsrc name=frames format=time ! glupload ! glcolorconvert name=convert ! "
          "video/x-raw(memory:GLMemory),format=RGBA,texture-target=2D ! glimagesink name=output";
      break;
    default:
      return absl::InvalidArgumentError("Unknown Program output kind");
  }
  auto impl = std::make_unique<Impl>();
  impl->config = config;
  auto pool = gpu::VaOutputPool::Create(config.device, config.video, config.pool_frames);
  if (!pool.ok())
    return pool.status();
  impl->pool = std::move(*pool);
  if (Encoded(config.kind)) {
    const bool hevc = config.kind == VaProgramSinkKind::kHevcMp4;
    auto* selected = gpu::MakeVaElement(hevc ? "h265enc" : "h264enc", impl->pool->render_node());
    if (!selected)
      return absl::UnavailableError("No requested VA encoder on the selected HIP render node");
    const std::string factory = gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(gst_element_get_factory(selected)));
    gst_object_unref(selected);
    graph = "appsrc name=frames format=time ! " + factory + " name=encoder b-frames=0 ! " +
        (hevc ? "h265parse" : "h264parse") + " name=parser ! ";
    if (config.audio) {
      // Cover AAC-LC's input accumulation and priming plus the mux's retained
      // current/next audio packets (four 1024-sample units). Keep this encoded
      // video in a bounded queue so mux preroll cannot pin the VA surfaces
      // required to submit the corresponding PCM (especially at low rates).
      const auto samples = static_cast<__int128>(4 * 1024) * config.video.fps_n;
      const auto denominator = int64_t(config.audio->format.rate) * config.video.fps_d;
      const auto packets = (samples + denominator - 1) / denominator + 1;
      if (packets > UINT_MAX || packets > SIZE_MAX / config.maximum_encoded_packet_bytes)
        return absl::OutOfRangeError("AAC preroll queue exceeds its encoded packet bounds");
      graph +=
          "queue max-size-bytes=0 max-size-time=0 max-size-buffers=" + std::to_string(static_cast<unsigned>(packets)) +
          " ! ";
    }
    graph += "mp4mux name=mux interleave-time=0 fdsink name=output enable-last-sample=false";
    // Sequential bounded submission requires the mux to choose the earliest
    // packet each time. Its default chunk batching holds one stream while
    // waiting for future frames of the other, deadlocking the producer when
    // that held stream's queue fills before the chunk boundary.
  }
  if (config.audio) {
    graph += " appsrc name=audio format=time ! ";
    switch (config.kind) {
      case VaProgramSinkKind::kH264Mp4:
      case VaProgramSinkKind::kHevcMp4: {
        // The mux retains a picture until its successor determines its
        // duration. Cover that lookahead and the producer's current frame
        // interval, plus two audio access units for packet lookahead.
        const auto samples = int64_t(2) * config.audio->format.rate * config.video.fps_d;
        const auto denominator = int64_t(1024) * config.video.fps_n;
        const auto packets = (samples + denominator - 1) / denominator + 2;
        if (packets > UINT_MAX)
          return absl::OutOfRangeError("Video frame interval exceeds the AAC packet queue bound");
        graph += "avenc_aac name=aac ! aacparse ! queue max-size-bytes=0 max-size-time=0 max-size-buffers=" +
            std::to_string(packets) + " ! mux.";
      } break;
      case VaProgramSinkKind::kPreview:
        graph += "audioconvert ! audioresample ! volume name=volume ! alsasink name=audio_output";
        break;
      case VaProgramSinkKind::kDiscard:
        graph += "fakesink name=audio_output enable-last-sample=false";
        break;
    }
  }
  GError* error{};
  impl->pipeline = gst_parse_launch(graph.c_str(), &error);
  if (error || !impl->pipeline) {
    const std::string detail = error ? error->message : "Program output graph creation failed";
    g_clear_error(&error);
    return absl::UnavailableError(detail);
  }
  impl->input = gst_bin_get_by_name(GST_BIN(impl->pipeline), "frames");
  impl->sink = gst_bin_get_by_name(GST_BIN(impl->pipeline), "output");
  impl->bus = gst_element_get_bus(impl->pipeline);
  if (!impl->input || !impl->sink || !impl->bus)
    return absl::InternalError("Program output graph is missing an endpoint");
  if (Encoded(config.kind)) {
    auto* mux = gst_bin_get_by_name(GST_BIN(impl->pipeline), "mux");
    if (!mux)
      return absl::InternalError("Program output graph is missing the archive muxer");
    const bool linked = gst::LinkArchiveWriter(GST_BIN(impl->pipeline), mux, impl->sink, config.archive_queue);
    gst_object_unref(mux);
    if (!linked)
      return absl::UnavailableError("Cannot link the archive writer");
  }
  impl->pool->SetDisplayContext(impl->pipeline);
  if (config.gl_context)
    gst_element_set_context(impl->pipeline, config.gl_context);
  gst_app_src_set_caps(GST_APP_SRC(impl->input), impl->pool->caps());
  // The surface pool bounds every in-flight frame, including the appsrc queue.
  // Never block inside push_buffer: Acquire owns cancellable backpressure.
  g_object_set(
      impl->input, "block", FALSE, "max-bytes", guint64(0), "max-buffers", guint64(config.pool_frames), nullptr);
  g_object_set(impl->sink, "sync", config.realtime, nullptr);
  if (config.kind == VaProgramSinkKind::kPreview && config.realtime) {
    // A paced preview draws every picture it is given, a late one late, as
    // the paced NVIDIA sinks do. A video sink's own settings drop a picture
    // that comes more than 5 ms after its interval has ended and tell the GL
    // elements before it to skip the pictures that follow, by times that do
    // not have the paced mapping in them. A sound device that keeps no time
    // makes every picture late. glimagesink hands both on to its renderer.
    g_object_set(impl->sink, "max-lateness", gint64{-1}, "qos", FALSE, nullptr);
  }
  if (config.audio) {
    impl->audio_input = gst_bin_get_by_name(GST_BIN(impl->pipeline), "audio");
    if (!impl->audio_input)
      return absl::InternalError("Program audio graph is missing its input");
    GstAudioInfo audio_info{};
    gst_audio_info_set_format(
        &audio_info, GST_AUDIO_FORMAT_F32LE, config.audio->format.rate, config.audio->format.channels, nullptr);
    auto* caps = gst_audio_info_to_caps(&audio_info);
    if (!caps)
      return absl::InvalidArgumentError("Cannot describe Program audio format");
    gst_app_src_set_caps(GST_APP_SRC(impl->audio_input), caps);
    gst_caps_unref(caps);
    g_object_set(
        impl->audio_input,
        "block",
        FALSE,
        "max-bytes",
        guint64(config.audio->queue_samples * config.audio->format.channels * sizeof(float)),
        nullptr);
    if (Encoded(config.kind)) {
      auto* encoder = gst_bin_get_by_name(GST_BIN(impl->pipeline), "aac");
      if (!encoder)
        return absl::InternalError("Program audio graph is missing its encoder");
      g_object_set(encoder, "bitrate", config.audio->bitrate, nullptr);
      gst_object_unref(encoder);
    } else {
      auto* output = gst_bin_get_by_name(GST_BIN(impl->pipeline), "audio_output");
      if (!output)
        return absl::InternalError("Program audio graph is missing its output");
      g_object_set(output, "sync", config.realtime, "async", FALSE, nullptr);
      if (config.kind == VaProgramSinkKind::kPreview) {
        // The shared owner selects the physical clock only for paced audio,
        // after configuring bounded device lead and validating video retention.
        // Unpaced monitoring must not supply a pipeline clock.
        g_object_set(output, "provide-clock", FALSE, nullptr);
        if (config.realtime) {
          auto* video_ingress = gst_element_get_static_pad(impl->input, "src");
          impl->paced_playback = config.audio->paced_playback
              ? hm::gst::PacedPlayback::Create(impl->pipeline, video_ingress, *config.audio->paced_playback)
              : nullptr;
          gst_object_unref(video_ingress);
          if (!impl->paced_playback || !impl->paced_playback->AttachAudioSink(output)) {
            gst_object_unref(output);
            return absl::InvalidArgumentError("Paced Program audio requires resolved shared presentation settings");
          }
          // glimagesink wraps its clocked GstBaseSink in GstGLSinkBin. Keep
          // visibility/window ownership on the bin, but pace the renderer
          // that actually waits for and presents each GPU frame.
          GstElement* renderer = nullptr;
          g_object_get(impl->sink, "sink", &renderer, nullptr);
          const bool attached = renderer && impl->paced_playback->AttachVideoSink(renderer, config.pool_frames);
          if (renderer)
            gst_object_unref(renderer);
          if (!attached) {
            gst_object_unref(output);
            return absl::InternalError("Paced Program preview has no clocked GL renderer");
          }
        }
        if (!config.audio->alsa_device.empty())
          g_object_set(output, "device", config.audio->alsa_device.c_str(), nullptr);
        auto* volume = gst_bin_get_by_name(GST_BIN(impl->pipeline), "volume");
        g_object_set(volume, "mute", config.audio->muted, nullptr);
        gst_object_unref(volume);
        // An unpaced monitor observes processing; it must not throttle archive
        // audio. The appsrc bound drops the oldest monitor-only PCM on overload.
        if (!config.realtime)
          gst_app_src_set_leaky_type(GST_APP_SRC(impl->audio_input), GST_APP_LEAKY_TYPE_DOWNSTREAM);
      }
      gst_object_unref(output);
    }
  }
  if (Encoded(config.kind)) {
    impl->fd = fcntl(config.output_fd, F_DUPFD_CLOEXEC, 0);
    struct stat file{};
    if (impl->fd < 0 || lseek(impl->fd, 0, SEEK_CUR) != 0 || fstat(impl->fd, &file) || !S_ISREG(file.st_mode) ||
        file.st_size != 0)
      return absl::InvalidArgumentError("MP4 output descriptor must select an empty regular file at offset zero");
    const auto flags = fcntl(impl->fd, F_GETFL);
    if (flags < 0 || (flags & O_ACCMODE) == O_RDONLY || (flags & O_APPEND))
      return absl::InvalidArgumentError("MP4 output requires a writable descriptor without append mode");
    if (config.audio && (flags & O_ACCMODE) != O_RDWR)
      return absl::InvalidArgumentError("AAC MP4 output requires a read/write descriptor for its final edit");
    g_object_set(impl->sink, "fd", impl->fd, nullptr);
    auto* encoder = gst_bin_get_by_name(GST_BIN(impl->pipeline), "encoder");
    auto* encoder_input = encoder ? gst_element_get_static_pad(encoder, "sink") : nullptr;
    auto* supported = encoder_input ? gst_pad_query_caps(encoder_input, nullptr) : nullptr;
    const bool compatible = supported && gst_caps_can_intersect(supported, impl->pool->caps());
    std::string supported_description;
    if (supported && !compatible) {
      gchar* text = gst_caps_to_string(supported);
      if (text) {
        supported_description = text;
        g_free(text);
      }
    }
    if (supported)
      gst_caps_unref(supported);
    if (encoder_input)
      gst_object_unref(encoder_input);
    if (!compatible) {
      // Name the size and what the encoder offered. An archive carries the
      // size its configuration resolved and the readback requires that size
      // exactly, so there is nothing to fit it to: the run has to stop, and the
      // operator needs to see which number to lower. The mobile route is the
      // one this became reachable for, its ceiling having moved to UHD; at
      // 1080p every VCN took it.
      if (supported_description.empty())
        supported_description = "nothing";
      const char* const format = gst_video_format_to_string(GST_VIDEO_INFO_FORMAT(&config.video));
      if (!encoder)
        return absl::InternalError("The encoded output graph has no encoder to negotiate with");
      auto status = absl::InvalidArgumentError(
          "The selected VA encoder cannot accept " + std::to_string(GST_VIDEO_INFO_WIDTH(&config.video)) + "x" +
          std::to_string(GST_VIDEO_INFO_HEIGHT(&config.video)) + " " + (format ? format : "an unnamed format") +
          "; it accepts " + supported_description);
      gst_object_unref(encoder);
      return status;
    }
    if (!SetUnsigned(encoder, "bitrate", config.bitrate_kbps) ||
        !SetUnsigned(encoder, "key-int-max", config.keyframe_interval)) {
      if (encoder)
        gst_object_unref(encoder);
      return absl::InvalidArgumentError("Archive bitrate or key interval exceeds the selected encoder's limits");
    }
    const auto color = InstallEncodedColorimetry(
        encoder,
        config.kind == VaProgramSinkKind::kHevcMp4 ? EncodedCodec::kHevc : EncodedCodec::kH264,
        config.video,
        config.maximum_encoded_packet_bytes);
    gst_object_unref(encoder);
    if (!color.ok())
      return color;
    auto* parser = gst_bin_get_by_name(GST_BIN(impl->pipeline), "parser");
    auto* parsed = parser ? gst_element_get_static_pad(parser, "src") : nullptr;
    if (parsed) {
      gst_pad_add_probe(parsed, GST_PAD_PROBE_TYPE_BUFFER, Impl::OwnTime, impl.get(), nullptr);
      gst_object_unref(parsed);
    }
    if (parser)
      gst_object_unref(parser);
    if (!parsed)
      return absl::InternalError("The encoded output graph has no parser to time its packets at");
  } else if (config.kind == VaProgramSinkKind::kPreview) {
    impl->preview = std::make_shared<PreviewState>();
    impl->preview_draw_handler = g_signal_connect_data(
        impl->sink,
        "client-draw",
        G_CALLBACK(PreviewDraw),
        new std::shared_ptr<PreviewState>(impl->preview),
        [](gpointer data, GClosure*) { delete static_cast<std::shared_ptr<PreviewState>*>(data); },
        GConnectFlags(0));
    if (config.window)
      gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(impl->sink), config.window);
    // The converter's output keeps the surface its picture is made from.
    auto* converter = gst_bin_get_by_name(GST_BIN(impl->pipeline), "convert");
    auto* taken = converter ? gst_element_get_static_pad(converter, "sink") : nullptr;
    auto* given = converter ? gst_element_get_static_pad(converter, "src") : nullptr;
    const auto watch = [&](GstPad* pad, GstPadProbeCallback probe) {
      auto* state = new std::shared_ptr<PreviewState>(impl->preview);
      const auto forget = [](gpointer data) { delete static_cast<std::shared_ptr<PreviewState>*>(data); };
      return gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, probe, state, forget) != 0;
    };
    const bool watched = taken && given && watch(taken, ConverterInput) && watch(given, ConverterOutput);
    if (taken)
      gst_object_unref(taken);
    if (given)
      gst_object_unref(given);
    if (converter)
      gst_object_unref(converter);
    if (!watched)
      return absl::InternalError("Program preview graph is missing its colour converter");
  }
  // The output's own sink does not wait for a buffer to reach PAUSED, and the
  // sound sink beside it never did: see Impl::SetState. The pipeline waits in
  // PAUSED until its first picture is in that sink: see Impl::Start.
  // glimagesink is a bin around the sink that takes the buffers.
  g_object_set(impl->sink, "async", FALSE, nullptr);
  GstElement* terminal = nullptr;
  if (config.kind == VaProgramSinkKind::kPreview)
    g_object_get(impl->sink, "sink", &terminal, nullptr);
  else
    terminal = GST_ELEMENT(gst_object_ref(impl->sink));
  auto* arrival = terminal ? gst_element_get_static_pad(terminal, "sink") : nullptr;
  const auto buffers_and_end = static_cast<GstPadProbeType>(
      GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM);
  const bool watched = arrival && gst_pad_add_probe(arrival, buffers_and_end, Impl::Arrived, impl.get(), nullptr);
  if (arrival)
    gst_object_unref(arrival);
  if (terminal)
    gst_object_unref(terminal);
  if (!watched)
    return absl::InternalError("Program output graph has no sink to start from");
  if (gst_element_set_state(impl->pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_SUCCESS) {
    const auto status = impl->Poll();
    return status.ok() ? absl::UnavailableError("Program output could not start") : status;
  }
  return std::unique_ptr<VaProgramSink>(new VaProgramSink(std::move(impl)));
}
absl::StatusOr<GstBuffer*> VaProgramSink::Acquire() {
  auto& impl = *impl_;
  const auto status = impl.Poll(true);
  if (!status.ok())
    return status;
  if (impl.paused)
    return absl::FailedPreconditionError("Cannot acquire Program output while paused");
  const auto deadline = Deadline(impl.config.operation_timeout);
  for (;;) {
    const auto status = impl.Poll(true);
    if (!status.ok())
      return status;
    if (impl.eos_sent)
      return absl::FailedPreconditionError("Cannot acquire Program output after EOS");
    auto buffer = impl.pool->Acquire();
    if (buffer.ok())
      return buffer;
    if (!absl::IsResourceExhausted(buffer.status()))
      return impl.Retire(buffer.status());
    if (Clock::now() >= deadline)
      return impl.Retire(absl::DeadlineExceededError("Program output pool stalled"));
    impl.PauseUntil(deadline, true);
  }
}
absl::StatusOr<GstBuffer*> VaProgramSink::TryAcquire() {
  auto& impl = *impl_;
  const auto status = impl.Poll(true);
  if (!status.ok())
    return status;
  if (impl.paused || impl.eos_sent)
    return absl::FailedPreconditionError("Cannot acquire Program output while paused or after EOS");
  auto buffer = impl.pool->Acquire();
  if (buffer.ok())
    return buffer;
  if (absl::IsResourceExhausted(buffer.status()))
    return nullptr;
  return impl.Retire(buffer.status());
}
absl::Status VaProgramSink::Push(GstBuffer* buffer, GstClockTime time, GstClockTime duration) {
  std::unique_ptr<GstBuffer, decltype(&gst_buffer_unref)> owner(buffer, gst_buffer_unref);
  auto& impl = *impl_;
  const auto status = impl.Poll(true);
  if (!status.ok())
    return status;
  if (impl.paused)
    return absl::FailedPreconditionError("Cannot push Program output while paused");
  if (impl.eos_sent)
    return absl::FailedPreconditionError("Cannot push Program output after EOS");
  if (!buffer || !gst_buffer_is_writable(buffer) || !GST_CLOCK_TIME_IS_VALID(time) ||
      !GST_CLOCK_TIME_IS_VALID(duration) || !duration || duration > uint64_t(INT64_MAX) ||
      time > uint64_t(INT64_MAX) - duration || (GST_CLOCK_TIME_IS_VALID(impl.previous) && time <= impl.previous))
    return impl.Retire(
        absl::InvalidArgumentError("Program output requires an owned surface and increasing finite timestamps"));
  GST_BUFFER_PTS(buffer) = time;
  GST_BUFFER_DTS(buffer) = GST_CLOCK_TIME_NONE;
  GST_BUFFER_DURATION(buffer) = duration;
  if (Encoded(impl.config.kind)) {
    std::lock_guard<std::mutex> lock(impl.pushed_mutex);
    impl.pushed.emplace_back(time, duration);
  }
  if (gst_app_src_push_buffer(GST_APP_SRC(impl.input), owner.release()) != GST_FLOW_OK)
    return impl.Retire(absl::UnavailableError("Program output refused a frame"));
  impl.previous = time;
  return absl::OkStatus();
}
absl::Status VaProgramSink::Finish() {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (impl.paused)
    return absl::FailedPreconditionError("Resume Program output before EOS");
  if (impl.finished)
    return absl::OkStatus();
  if (!impl.eos_sent) {
    impl.eos_sent = true;
    if (gst_app_src_end_of_stream(GST_APP_SRC(impl.input)) != GST_FLOW_OK)
      return impl.Retire(absl::UnavailableError("Program output refused EOS"));
    if (impl.audio_input && gst_app_src_end_of_stream(GST_APP_SRC(impl.audio_input)) != GST_FLOW_OK)
      return impl.Retire(absl::UnavailableError("Program audio refused EOS"));
  }
  const auto deadline = Deadline(impl.config.operation_timeout);
  for (;;) {
    const auto polled = impl.Poll();
    if (!polled.ok())
      return polled;
    if (impl.finished) {
      if (Encoded(impl.config.kind)) {
        // The stream has ended: every picture has had its packet. Where one
        // has not, or a packet went without a picture, some packet has taken
        // another picture's time.
        std::lock_guard<std::mutex> lock(impl.pushed_mutex);
        if (!impl.pushed.empty() || impl.unmatched)
          return impl.Retire(
              absl::DataLossError(
                  "Program archive pictures and their packets fell out of step: " + std::to_string(impl.pushed.size()) +
                  " pictures without a packet, " + std::to_string(impl.unmatched) + " packets without a picture"));
      }
      if (Encoded(impl.config.kind) && impl.config.audio && !impl.audio_finalized) {
        const auto edited = media::FinalizeMp4Audio(impl.fd, impl.config.audio->format.rate, impl.audio_samples);
        if (!edited.ok())
          return impl.Retire(edited);
        impl.audio_finalized = true;
      }
      return impl.Poll();
    }
    if (Clock::now() >= deadline)
      return impl.Retire(absl::DeadlineExceededError("Program output did not finish EOS"));
    impl.PauseUntil(deadline);
  }
}
absl::Status VaProgramSink::ReleaseOutputDescriptor() {
  auto& impl = *impl_;
  if (!Encoded(impl.config.kind) || impl.fd < 0)
    return absl::OkStatus();
  if (!impl.finished)
    return absl::FailedPreconditionError("Program output must finish EOS before releasing its descriptor");
  // Finish() marks finished before the AAC edit runs, and a failed edit retires
  // the sink without clearing it. Releasing then would close the descriptor
  // under a half-applied edit, so check what every other mutator checks.
  if (impl.retired)
    return absl::FailedPreconditionError("Program output retired after failure");
  // The descriptor is shared with ProgramFileOutput, and its number is reused
  // by the next open. Require a settled NULL before closing so no sink thread
  // can still write, as the streaming runner's teardown does.
  GstState state = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
  if (gst_element_set_state(impl.pipeline, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE ||
      gst_element_get_state(impl.pipeline, &state, &pending, 0) != GST_STATE_CHANGE_SUCCESS ||
      state != GST_STATE_NULL || pending != GST_STATE_VOID_PENDING)
    return absl::UnavailableError("Program output did not stop before descriptor release");
  const int fd = impl.fd;
  impl.fd = -1;
  // DataLoss, distinct from the teardown failures above, because this one does
  // speak for the bytes: on NFS close() runs the writeback, so EIO or ENOSPC
  // here means the archive was not written. The descriptor is a F_DUPFD of
  // ProgramFileOutput's, one open file description and so one writeback-error
  // cursor, and whether Commit's fsync re-reports what close() already
  // returned is kernel-dependent. The caller must not publish over this.
  if (close(fd))
    return absl::DataLossError(std::string("Cannot close Program output descriptor: ") + std::strerror(errno));
  return absl::OkStatus();
}
absl::Status VaProgramSink::PushAudio(const media::AudioFrame& frame) {
  auto& impl = *impl_;
  auto status = impl.Poll(true);
  if (!status.ok())
    return status;
  if (impl.paused)
    return absl::FailedPreconditionError("Cannot push Program audio while paused");
  if (!impl.audio_input || impl.eos_sent)
    return absl::FailedPreconditionError("Program audio requires an active audio input");
  const auto& config = *impl.config.audio;
  if (frame.format.rate != config.format.rate || frame.format.channels != config.format.channels ||
      frame.sample != impl.audio_samples || frame.pcm.empty() || frame.pcm.size() % config.format.channels ||
      frame.samples() > config.queue_samples || frame.samples() > size_t(INT64_MAX - impl.audio_samples) ||
      !std::all_of(frame.pcm.begin(), frame.pcm.end(), [](float value) { return std::isfinite(value); }))
    return impl.Retire(
        absl::InvalidArgumentError("Program audio requires bounded contiguous PCM with the configured format"));
  const auto bytes = frame.pcm.size() * sizeof(float);
  const auto maximum = config.queue_samples * config.format.channels * sizeof(float);
  const auto deadline = Deadline(impl.config.operation_timeout);
  const bool observational = impl.config.kind == VaProgramSinkKind::kPreview && !impl.config.realtime;
  while (!observational && gst_app_src_get_current_level_bytes(GST_APP_SRC(impl.audio_input)) > maximum - bytes) {
    if (Clock::now() >= deadline)
      return impl.Retire(absl::DeadlineExceededError("Program audio output stalled"));
    impl.PauseUntil(deadline, true);
    // A seek can wake this wait after the consumer freed space. Observe it
    // before testing capacity again or submitting the old timeline's audio.
    status = impl.Poll(true);
    if (!status.ok())
      return status;
  }
  const auto end = impl.audio_samples + frame.samples();
  const auto time = gst_util_uint64_scale(impl.audio_samples, GST_SECOND, config.format.rate);
  const auto next = gst_util_uint64_scale(end, GST_SECOND, config.format.rate);
  if (next > uint64_t(INT64_MAX) || next <= time)
    return impl.Retire(absl::OutOfRangeError("Program audio exceeded its sample clock"));
  auto* buffer = gst_buffer_new_allocate(nullptr, bytes, nullptr);
  if (!buffer)
    return impl.Retire(absl::ResourceExhaustedError("Cannot allocate Program audio buffer"));
  gst_buffer_fill(buffer, 0, frame.pcm.data(), bytes);
  GST_BUFFER_PTS(buffer) = time;
  GST_BUFFER_DURATION(buffer) = next - time;
  GST_BUFFER_OFFSET(buffer) = impl.audio_samples;
  GST_BUFFER_OFFSET_END(buffer) = end;
  if (gst_app_src_push_buffer(GST_APP_SRC(impl.audio_input), buffer) != GST_FLOW_OK)
    return impl.Retire(absl::UnavailableError("Program output refused audio"));
  impl.audio_samples = end;
  return absl::OkStatus();
}
absl::Status VaProgramSink::SetWindow(uintptr_t window) {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (impl.config.kind != VaProgramSinkKind::kPreview || !window || impl.eos_sent)
    return absl::FailedPreconditionError("An active preview and positive window ID are required");
  gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(impl.sink), window);
  const auto epoch = std::atomic_load(&impl.preview->epoch);
  std::atomic_store(
      &impl.preview->epoch,
      std::make_shared<PreviewEpoch>(
          epoch->visible, GST_CLOCK_TIME_IS_VALID(impl.previous) ? impl.previous + 1 : 0, epoch->drawn_from));
  FencePreview(impl.sink);
  return absl::OkStatus();
}
absl::Status VaProgramSink::SetPreviewVisible(bool visible, GstClockTime minimum_time, GstClockTime drawn_from) {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (!impl.preview || impl.eos_sent || !GST_CLOCK_TIME_IS_VALID(minimum_time) || minimum_time > uint64_t(INT64_MAX) ||
      !GST_CLOCK_TIME_IS_VALID(drawn_from) || drawn_from > minimum_time)
    return absl::FailedPreconditionError("Preview visibility requires an active preview and finite frame times");
  std::atomic_store(&impl.preview->epoch, std::make_shared<PreviewEpoch>(visible, minimum_time, drawn_from));
  FencePreview(impl.sink);
  return impl.Poll();
}
void VaProgramSink::HidePreview() noexcept {
  auto& impl = *impl_;
  if (!impl.preview)
    return;
  // No look at the output's state and no wait for the GL thread: this is for
  // an output that has failed. A draw that has begun may still finish.
  const auto epoch = std::atomic_load(&impl.preview->epoch);
  std::atomic_store(&impl.preview->epoch, std::make_shared<PreviewEpoch>(false, epoch->minimum_time, 0));
}
absl::StatusOr<bool> VaProgramSink::PreviewReady() {
  auto& impl = *impl_;
  auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (!impl.preview)
    return absl::FailedPreconditionError("Readiness requires a Program preview");
  const auto epoch = std::atomic_load(&impl.preview->epoch);
  if (!epoch->visible || !GST_CLOCK_TIME_IS_VALID(epoch->drawn_pts.load(std::memory_order_acquire)))
    return false;
  if (!epoch->presented) {
    FencePreview(impl.sink);
    status = impl.Poll();
    if (!status.ok())
      return status;
    epoch->presented = true;
  }
  return true;
}
GstClockTime VaProgramSink::PausedPreviewPts() {
  auto& impl = *impl_;
  if (!impl.preview || !impl.paused || !impl.Poll().ok())
    return GST_CLOCK_TIME_NONE;
  GstState state = GST_STATE_VOID_PENDING;
  // A PAUSED request can still have a preroll draw outstanding. If a
  // settled output has no more pictures to complete it, decline capture.
  const auto settled = gst_element_get_state(impl.pipeline, &state, nullptr, 0);
  if (settled == GST_STATE_CHANGE_FAILURE)
    return GST_CLOCK_TIME_NONE;
  FencePreview(impl.sink);
  const auto epoch = std::atomic_load(&impl.preview->epoch);
  const auto drawn = epoch->drawn_pts.load(std::memory_order_acquire);
  // An empty queue can wait indefinitely for a future preroll. If its
  // final submitted picture already drew, no later picture can replace it.
  if (!epoch->visible || (drawn != impl.previous && (settled == GST_STATE_CHANGE_ASYNC || state != GST_STATE_PAUSED)))
    return GST_CLOCK_TIME_NONE;
  return drawn;
}
absl::StatusOr<VaProgramSink::PreviewDraws> VaProgramSink::PreviewDrawn() {
  auto& impl = *impl_;
  if (!impl.preview)
    return absl::FailedPreconditionError("Draw counts require a Program preview");
  return PreviewDraws{
      impl.preview->pictures.load(std::memory_order_relaxed),
      impl.preview->cleared.load(std::memory_order_relaxed),
      impl.preview->different.load(std::memory_order_relaxed)};
}
absl::Status VaProgramSink::CapturePresented(size_t maximum_bytes, absl::StatusOr<PreviewFrameCapture>* captured) {
  auto& impl = *impl_;
  auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (!impl.preview || !captured || !maximum_bytes)
    return absl::FailedPreconditionError("A capture needs a preview, a place for its picture and a size bound");
  *captured = NothingPresented();
  const auto capture = std::make_shared<PreviewCapture>();
  capture->maximum_bytes = maximum_bytes;
  std::atomic_store(&impl.preview->capture, capture);
  impl.preview->capturing.store(true, std::memory_order_release);
  // The sink draws the picture it holds once more, and that draw answers:
  // with the picture, or with none where the preview is hidden or holds a
  // picture older than its selection draws.
  RedrawPreview(impl.sink);
  // No draw means the sink holds no picture yet. Where one has been pushed on
  // this timeline, the run's first or a seek's, it is on its way to the sink,
  // and its draw answers. Otherwise the capture has no picture, at once.
  if (GST_CLOCK_TIME_IS_VALID(impl.previous)) {
    const auto deadline = Deadline(impl.config.operation_timeout);
    while (status.ok() && Clock::now() < deadline) {
      {
        std::unique_lock<std::mutex> lock(capture->mutex);
        if (capture->answered.wait_until(
                lock, std::min(deadline, Deadline(impl.config.cancellation_poll)), [&] { return capture->done; }))
          break;
      }
      // A failure of the output, its cancellation or a seek's interruption ends the wait.
      status = impl.Poll();
      if (impl.timeline_interrupted.load(std::memory_order_relaxed))
        break;
    }
  }
  // Withdraw the request. A draw that has taken it is answering now.
  impl.preview->capturing.store(false, std::memory_order_release);
  if (std::atomic_exchange(&impl.preview->capture, std::shared_ptr<PreviewCapture>()) != capture) {
    std::unique_lock<std::mutex> lock(capture->mutex);
    capture->answered.wait(lock, [&] { return capture->done; });
  }
  if (!status.ok())
    return status;
  std::lock_guard<std::mutex> lock(capture->mutex);
  if (capture->done)
    *captured = std::move(capture->result);
  return absl::OkStatus();
}
absl::Status VaProgramSink::SetPaused(bool paused) {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (impl.eos_sent)
    return absl::FailedPreconditionError("Cannot pause Program output after EOS");
  // Before its timeline's first picture the pipeline waits in PAUSED, and no
  // clock runs: there a pause and a resume change nothing in it.
  if (paused != impl.paused && impl.started) {
    if (paused && impl.paced_playback && !impl.paced_playback->PreparePause())
      return impl.Retire(absl::UnavailableError("Program audio did not quiesce before pause"));
    const auto changed =
        impl.SetState(paused ? GST_STATE_PAUSED : GST_STATE_PLAYING, "Program output refused pause/resume");
    if (!changed.ok())
      return changed;
    // The sound sink is PLAYING again by now, where its device may start.
    if (!paused && impl.paced_playback && !impl.paced_playback->ResumeAudioClock())
      return impl.Retire(absl::UnavailableError("Program audio device refused resume"));
  }
  impl.paused = paused;
  return impl.Poll();
}
absl::Status VaProgramSink::Poll() {
  return impl_->Poll();
}
absl::Status VaProgramSink::SetAudioMuted(bool muted) {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (impl.config.kind != VaProgramSinkKind::kPreview || !impl.config.audio || impl.eos_sent)
    return absl::FailedPreconditionError("Mute requires an active Program audio preview");
  auto* volume = gst_bin_get_by_name(GST_BIN(impl.pipeline), "volume");
  if (!volume)
    return impl.Retire(absl::InternalError("Program preview lost its audio volume control"));
  g_object_set(volume, "mute", muted, nullptr);
  gst_object_unref(volume);
  return absl::OkStatus();
}
absl::Status VaProgramSink::ResetTimeline() {
  auto& impl = *impl_;
  const auto status = impl.Poll();
  if (!status.ok())
    return status;
  if (Encoded(impl.config.kind) || impl.paused || impl.eos_sent)
    return absl::FailedPreconditionError("Timeline reset requires unpaused local Program output before EOS");
  // Consume the pending seek before restarting. An interrupt that arrives
  // during this restart belongs to the next reset and must remain pending.
  impl.timeline_interrupted.store(false, std::memory_order_relaxed);
  if (gst_element_set_state(impl.pipeline, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE)
    return impl.Retire(absl::UnavailableError("Program output could not flush its timeline"));
  if (impl.preview) {
    const auto epoch = std::atomic_load(&impl.preview->epoch);
    // The new timeline starts at zero, and the sink holds no picture of the old one.
    std::atomic_store(&impl.preview->epoch, std::make_shared<PreviewEpoch>(epoch->visible, 0, 0));
    // Its first picture is another one, whatever time the last one drawn had.
    impl.preview->last_drawn.store(GST_CLOCK_TIME_NONE, std::memory_order_relaxed);
    impl.preview->Converting(nullptr);
  }
  impl.previous = GST_CLOCK_TIME_NONE;
  impl.audio_samples = 0;
  // The new timeline's first picture starts the clock again.
  impl.started = false;
  impl.arrived.store(false, std::memory_order_release);
  const auto waiting = impl.SetState(GST_STATE_PAUSED, "Program output could not restart its timeline");
  return waiting.ok() ? impl.Poll() : waiting;
}
bool VaProgramSink::InterruptTimeline() noexcept {
  if (Encoded(impl_->config.kind))
    return false;
  impl_->Signal(impl_->timeline_interrupted);
  return true;
}
void VaProgramSink::Cancel() noexcept {
  impl_->Signal(impl_->cancelled);
  if (impl_->paced_playback)
    impl_->paced_playback->Cancel();
}
const GstVideoInfo& VaProgramSink::video_info() const {
  return impl_->config.video;
}
} // namespace hm::program
