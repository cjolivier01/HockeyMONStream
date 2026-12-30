#include "hstream/src/libs/gpu/vaapi/VaVideoReader.h"
#include "hstream/src/libs/gpu/vaapi/VaElement.h"

#include <gst/app/gstappsink.h>
#include <gst/base/gstbasetransform.h>
#include <gst/video/video-info-dma.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>
#include <vector>

namespace hm::gpu {
namespace {
using Clock = std::chrono::steady_clock;

struct Mp4Input {
  GstElement* pipeline;
  GstElement* parser;
  std::vector<GstElement*> discards;
  // qtdemux may keep delivering audio after video EOS. An unlinked audio
  // tail becomes NOT_LINKED once the video pad is done. Discard compressed
  // non-selected streams without decoding them or retaining their buffers.
  // Only the streaming callback mutates discards until NULL joins that thread.
  static void LinkPad(GstElement* demux, GstPad* pad, gpointer data) noexcept {
    auto& self = *static_cast<Mp4Input*>(data);
    GstElement* target = self.parser;
    try {
      if (g_strcmp0(GST_PAD_NAME(pad), "video_0") != 0) {
        target = gst_element_factory_make("valve", nullptr);
        if (!target) {
          GST_ELEMENT_ERROR(demux, CORE, MISSING_PLUGIN, ("Missing compressed-stream discard sink"), (nullptr));
          return;
        }
        // A closed valve consumes buffers/events without preroll. A sink on
        // the demux thread can block before a reordered decoder prerolls.
        g_object_set(target, "drop", TRUE, "drop-mode", 0, nullptr);
        if (!gst_bin_add(GST_BIN(self.pipeline), target)) {
          gst_object_unref(target);
          GST_ELEMENT_ERROR(demux, CORE, FAILED, ("Cannot add compressed-stream discard sink"), (nullptr));
          return;
        }
        self.discards.push_back(target);
        if (!gst_element_sync_state_with_parent(target)) {
          GST_ELEMENT_ERROR(demux, CORE, STATE_CHANGE, ("Cannot start compressed-stream discard sink"), (nullptr));
          return;
        }
      }
      auto* sink = gst_element_get_static_pad(target, "sink");
      const bool linked = sink && gst_pad_link(pad, sink) == GST_PAD_LINK_OK;
      if (sink)
        gst_object_unref(sink);
      if (!linked)
        GST_ELEMENT_ERROR(demux, CORE, PAD, ("Cannot link MP4 stream"), ("%s", GST_PAD_NAME(pad)));
    } catch (...) {
      GST_ELEMENT_ERROR(demux, CORE, FAILED, ("Cannot prepare MP4 stream"), (nullptr));
    }
  }

  static void CheckVideoPad(GstElement* demux, gpointer data) noexcept {
    auto& self = *static_cast<Mp4Input*>(data);
    auto* sink = gst_element_get_static_pad(self.parser, "sink");
    const bool linked = sink && gst_pad_is_linked(sink);
    if (sink)
      gst_object_unref(sink);
    if (!linked)
      GST_ELEMENT_ERROR(demux, STREAM, WRONG_TYPE, ("MP4 demuxer exposed no selected video track"), (nullptr));
  }
};
GstElement* AddElement(GstElement* pipeline, GstElement* element) {
  if (element && !gst_bin_add(GST_BIN(pipeline), element)) {
    gst_object_unref(element);
    return nullptr;
  }
  return element;
}
} // namespace

absl::StatusOr<VaMp4Input> AddVaMp4Input(
    GstElement* pipeline,
    VaVideoCodec codec,
    const std::filesystem::path& render,
    gst::ReadAhead read_ahead) {
  auto* file = AddElement(pipeline, gst_element_factory_make("filesrc", nullptr));
  auto* demux = AddElement(pipeline, gst_element_factory_make("qtdemux", nullptr));
  auto* parser =
      AddElement(pipeline, gst_element_factory_make(codec == VaVideoCodec::kHevc ? "h265parse" : "h264parse", nullptr));
  auto* decoder = AddElement(pipeline, MakeVaElement(codec == VaVideoCodec::kHevc ? "h265dec" : "h264dec", render));
  if (!file || !demux || !parser || !decoder || !gst_element_link(file, demux))
    return absl::UnavailableError("Cannot build MP4 hardware decoder on " + render.string());
  auto* before_decoder = parser;
  if (read_ahead.time) {
    before_decoder = AddElement(pipeline, gst_element_factory_make("queue", nullptr));
    if (!before_decoder || !gst_element_link(parser, before_decoder))
      return absl::UnavailableError("Cannot create compressed video read-ahead queue");
    gst::ConfigureReadAhead(before_decoder, read_ahead);
  }
  if (!gst_element_link(before_decoder, decoder))
    return absl::UnavailableError("Cannot link the MP4 hardware decoder");
  auto* input = new Mp4Input{pipeline, parser, {}};
  g_object_set_data_full(
      G_OBJECT(file), "hstream-mp4-input", input, [](gpointer p) { delete static_cast<Mp4Input*>(p); });
  g_signal_connect(demux, "pad-added", G_CALLBACK(Mp4Input::LinkPad), input);
  g_signal_connect(demux, "no-more-pads", G_CALLBACK(Mp4Input::CheckVideoPad), input);
  return VaMp4Input{file, decoder};
}

void VaMp4Input::SetFile(const std::filesystem::path& path) const {
  auto* input = static_cast<Mp4Input*>(g_object_get_data(G_OBJECT(file), "hstream-mp4-input"));
  for (auto* discard : input->discards)
    gst_bin_remove(GST_BIN(input->pipeline), discard);
  input->discards.clear();
  g_object_set(file, "location", path.c_str(), nullptr);
}

void VaVideoFrame::SetFrameRate(int numerator, int denominator) {
  if (int64_t(info.fps_n) * denominator == int64_t(numerator) * info.fps_d)
    return;
  sample.reset(gst_sample_make_writable(sample.release()));
  GstCaps* caps = gst_caps_copy(gst_sample_get_caps(sample.get()));
  gst_caps_set_simple(caps, "framerate", GST_TYPE_FRACTION, numerator, denominator, nullptr);
  gst_sample_set_caps(sample.get(), caps);
  gst_caps_unref(caps);
  info.fps_n = numerator;
  info.fps_d = denominator;
}

struct VaVideoReader::Impl {
  VaVideoReaderConfig config;
  GstElement* pipeline = nullptr;
  VaMp4Input input{};
  GstElement* convert = nullptr;
  GstElement* sink = nullptr;
  GstBus* bus = nullptr;
  std::atomic<bool> cancelled{false};
  absl::Status failure;
  bool opened = false;
  bool needs_seek = false;
  GstClockTime previous = GST_CLOCK_TIME_NONE;
  GstClockTime seek_start = GST_CLOCK_TIME_NONE;
  explicit Impl(const VaVideoReaderConfig& value) : config(value) {}
  void FlushOutputPool(bool flushing) {
    if (config.maximum_output_surfaces && convert) {
      if (auto* pool = gst_base_transform_get_buffer_pool(GST_BASE_TRANSFORM(convert))) {
        gst_buffer_pool_set_flushing(pool, flushing);
        gst_object_unref(pool);
      }
    }
  }

  static GstPadProbeReturn FlushEvent(GstPad*, GstPadProbeInfo* info, gpointer data) {
    const auto type = GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info));
    if (type == GST_EVENT_FLUSH_START || type == GST_EVENT_FLUSH_STOP)
      static_cast<Impl*>(data)->FlushOutputPool(type == GST_EVENT_FLUSH_START);
    return GST_PAD_PROBE_OK;
  }
  ~Impl() {
    FlushOutputPool(true);
    if (pipeline)
      gst_element_set_state(pipeline, GST_STATE_NULL);
    if (bus)
      gst_object_unref(bus);
    if (pipeline)
      gst_object_unref(pipeline);
  }

  absl::Status Retire(absl::Status status) {
    if (failure.ok())
      failure = std::move(status);
    return failure;
  }
  absl::Status Check(const std::function<bool()>& interrupt = {}) {
    if (!failure.ok())
      return failure;
    if (cancelled.load(std::memory_order_relaxed))
      return Retire(absl::CancelledError("VA video reader cancelled"));
    auto* message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR);
    if (!message) {
      if (interrupt && interrupt()) {
        needs_seek = true;
        return absl::AbortedError("VA read interrupted for seek");
      }
      return absl::OkStatus();
    }
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    const std::string detail =
        std::string(error ? error->message : "Unknown GStreamer error") + ": " + (debug ? debug : "");
    g_clear_error(&error);
    g_free(debug);
    gst_message_unref(message);
    return Retire(absl::UnavailableError(detail));
  }
  Clock::time_point Deadline() const {
    const auto now = Clock::now();
    const auto duration = std::chrono::nanoseconds(config.operation_timeout);
    return duration > Clock::time_point::max() - now ? Clock::time_point::max() : now + duration;
  }
  GstClockTime Poll(Clock::time_point deadline) const {
    const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(deadline - Clock::now()).count();
    return remaining <= 0 ? 0 : std::min<GstClockTime>(remaining, config.cancellation_poll_interval);
  }
  absl::Status WaitState(Clock::time_point deadline, const std::function<bool()>& interrupt) {
    for (;;) {
      auto status = Check(interrupt);
      if (!status.ok())
        return status;
      const auto wait = Poll(deadline);
      if (!wait)
        return Retire(absl::DeadlineExceededError("VA video state transition timed out"));
      const auto result = gst_element_get_state(pipeline, nullptr, nullptr, wait);
      if (result == GST_STATE_CHANGE_SUCCESS)
        return Check(interrupt);
      if (result != GST_STATE_CHANGE_ASYNC) {
        status = Check();
        return status.ok() ? Retire(absl::UnavailableError("VA video state transition failed")) : status;
      }
    }
  }
  absl::Status State(GstState state, Clock::time_point deadline, const std::function<bool()>& interrupt) {
    auto status = Check(interrupt);
    if (!status.ok())
      return status;
    if (state == GST_STATE_NULL)
      FlushOutputPool(true);
    if (gst_element_set_state(pipeline, state) == GST_STATE_CHANGE_FAILURE) {
      status = Check();
      return status.ok() ? Retire(absl::UnavailableError("Cannot change VA video state")) : status;
    }
    return WaitState(deadline, interrupt);
  }
  absl::Status Seek(GstClockTime time, Clock::time_point deadline, const std::function<bool()>& interrupt) {
    // A bounded postprocessor can be waiting for a surface in the old
    // segment. Flush it before waiting for preroll on the new segment.
    auto status = config.maximum_output_surfaces ? Check(interrupt) : State(GST_STATE_PAUSED, deadline, interrupt);
    if (!status.ok())
      return status;
    if (!gst_element_seek_simple(
            pipeline, GST_FORMAT_TIME, static_cast<GstSeekFlags>(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE), time))
      return Retire(absl::UnavailableError("VA video seek refused"));
    status = WaitState(deadline, interrupt);
    if (!status.ok())
      return status;
    previous = GST_CLOCK_TIME_NONE;
    seek_start = time;
    status = State(GST_STATE_PLAYING, deadline, interrupt);
    if (status.ok())
      needs_seek = false;
    return status;
  }
};

VaVideoReader::VaVideoReader(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
VaVideoReader::~VaVideoReader() = default;

absl::StatusOr<std::unique_ptr<VaVideoReader>> VaVideoReader::Create(const VaVideoReaderConfig& config) {
  if (!gst_is_initialized() || (config.codec != VaVideoCodec::kH264 && config.codec != VaVideoCodec::kHevc) ||
      (config.format != GST_VIDEO_FORMAT_NV12 && config.format != GST_VIDEO_FORMAT_P010_10LE) ||
      !config.maximum_queued_frames || !config.operation_timeout || config.operation_timeout > G_MAXINT64 ||
      !config.cancellation_poll_interval || config.cancellation_poll_interval > config.operation_timeout)
    return absl::InvalidArgumentError("VA reader requires explicit codec, format, queue bound and finite deadlines");
  if (config.maximum_output_surfaces && *config.maximum_output_surfaces < 2)
    return absl::InvalidArgumentError("VA reader pool needs a replacement for the last delivered sample");
  std::error_code error;
  const auto render = std::filesystem::canonical(config.render_node, error);
  if (error || !std::filesystem::is_character_file(render, error) || error)
    return absl::InvalidArgumentError("VA reader requires an existing DRM render node");
  auto impl = std::make_unique<Impl>(config);
  impl->pipeline = gst_pipeline_new(nullptr);
  impl->bus = gst_element_get_bus(impl->pipeline);
  auto input = AddVaMp4Input(impl->pipeline, config.codec, render, config.read_ahead);
  if (!input.ok())
    return input.status();
  impl->input = *input;
  auto add = [&](GstElement* element) { return AddElement(impl->pipeline, element); };
  impl->convert = add(MakeVaElement("postproc", render));
  auto* filter = add(gst_element_factory_make("capsfilter", nullptr));
  impl->sink = add(gst_element_factory_make("appsink", nullptr));
  if (!impl->convert || !filter || !impl->sink)
    return absl::UnavailableError("Missing MP4/VA decoder, postprocessor or appsink on " + render.string());
  g_object_set(impl->convert, "disable-passthrough", TRUE, nullptr);
  if (config.maximum_output_surfaces) {
    // A flushing seek waits for the old demux streaming task. Wake its VA
    // pool acquisition on FLUSH_START and reopen it before the new segment.
    auto* sink_pad = gst_element_get_static_pad(impl->convert, "sink");
    gst_pad_add_probe(
        sink_pad,
        GstPadProbeType(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
        Impl::FlushEvent,
        impl.get(),
        nullptr);
    gst_object_unref(sink_pad);
  }
  auto* caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "DMA_DRM",
      "drm-format",
      G_TYPE_STRING,
      config.format == GST_VIDEO_FORMAT_NV12 ? "NV12" : "P010",
      nullptr);
  gst_caps_set_features(caps, 0, gst_caps_features_new("memory:DMABuf", nullptr));
  g_object_set(filter, "caps", caps, nullptr);
  gst_caps_unref(caps);
  g_object_set(
      impl->sink,
      "sync",
      FALSE,
      "max-buffers",
      config.maximum_queued_frames,
      "drop",
      FALSE,
      "wait-on-eos",
      FALSE,
      "enable-last-sample",
      FALSE,
      nullptr);
  GstAppSinkCallbacks callbacks{};
  callbacks.propose_allocation = [](GstAppSink*, GstQuery* query, gpointer data) -> gboolean {
    gst_query_add_allocation_meta(query, GST_VIDEO_META_API_TYPE, nullptr);
    const auto bound = static_cast<Impl*>(data)->config.maximum_output_surfaces;
    if (bound) {
      // vapostproc selects its native allocator and fills in the actual surface size.
      if (gst_query_get_n_allocation_pools(query))
        gst_query_set_nth_allocation_pool(query, 0, nullptr, 0, 1, *bound);
      else
        gst_query_add_allocation_pool(query, nullptr, 0, 1, *bound);
    }
    return TRUE;
  };
  gst_app_sink_set_callbacks(GST_APP_SINK(impl->sink), &callbacks, impl.get(), nullptr);
  if (!gst_element_link_many(input->decoder, impl->convert, filter, impl->sink, nullptr))
    return absl::UnavailableError("Cannot link VA video reader");
  return std::unique_ptr<VaVideoReader>(new VaVideoReader(std::move(impl)));
}

absl::Status VaVideoReader::OpenFile(
    const std::filesystem::path& path,
    GstClockTime start,
    const std::function<bool()>& interrupt) {
  impl_->opened = false;
  auto status = impl_->Check(interrupt);
  if (!status.ok())
    return status;
  std::error_code error;
  if (start > G_MAXINT64 || !std::filesystem::is_regular_file(path, error) || error)
    return impl_->Retire(absl::InvalidArgumentError("VA reader requires a regular local file and finite seek time"));
  const auto deadline = impl_->Deadline();
  // GStreamer 1.24's VA transform closes its filter on PAUSED -> READY but
  // opens it only on NULL -> READY. READY alone cannot renegotiate a chapter.
  // Keep the elements, but fully reset their driver state before changing files.
  status = impl_->State(GST_STATE_NULL, deadline, interrupt);
  if (!status.ok())
    return status;
  impl_->input.SetFile(path);
  status = impl_->State(GST_STATE_PAUSED, deadline, interrupt);
  if (!status.ok())
    return status;
  status = impl_->Seek(start, deadline, interrupt);
  if (status.ok())
    impl_->opened = true;
  return status;
}

absl::Status VaVideoReader::Seek(GstClockTime time) {
  auto status = impl_->Check();
  if (!status.ok())
    return status;
  if (!impl_->opened || time > G_MAXINT64)
    return impl_->Retire(absl::FailedPreconditionError("Seek requires an open video and finite time"));
  return impl_->Seek(time, impl_->Deadline(), {});
}

absl::StatusOr<std::optional<VaVideoFrame>> VaVideoReader::Read(const std::function<bool()>& interrupt) {
  auto status = impl_->Check(interrupt);
  if (!status.ok())
    return status;
  if (!impl_->opened)
    return impl_->Retire(absl::FailedPreconditionError("Open a video before reading"));
  if (impl_->needs_seek)
    return absl::FailedPreconditionError("Seek the interrupted VA reader before reading");
  const auto deadline = impl_->Deadline();
  for (;;) {
    status = impl_->Check(interrupt);
    if (!status.ok())
      return status;
    const auto wait = impl_->Poll(deadline);
    if (!wait)
      return impl_->Retire(absl::DeadlineExceededError("VA video frame timed out"));
    VaVideoFrame frame;
    frame.sample.reset(gst_app_sink_try_pull_sample(GST_APP_SINK(impl_->sink), wait));
    status = impl_->Check(interrupt);
    if (!status.ok())
      return status;
    if (!frame.sample) {
      if (gst_app_sink_is_eos(GST_APP_SINK(impl_->sink)))
        return std::nullopt;
      continue;
    }
    GstVideoInfoDmaDrm dma{};
    auto* buffer = gst_sample_get_buffer(frame.sample.get());
    const auto* segment = gst_sample_get_segment(frame.sample.get());
    if (!buffer || !segment || segment->format != GST_FORMAT_TIME ||
        !gst_video_info_dma_drm_from_caps(&dma, gst_sample_get_caps(frame.sample.get())) || dma.drm_modifier != 0 ||
        GST_VIDEO_INFO_FORMAT(&dma.vinfo) != impl_->config.format ||
        dma.vinfo.interlace_mode != GST_VIDEO_INTERLACE_MODE_PROGRESSIVE || dma.vinfo.fps_n <= 0 ||
        dma.vinfo.fps_d <= 0)
      return impl_->Retire(absl::DataLossError("VA decoder returned invalid linear video layout or timing"));
    frame.info = dma.vinfo;
    frame.time = gst_segment_to_stream_time(segment, GST_FORMAT_TIME, GST_BUFFER_PTS(buffer));
    frame.duration = GST_BUFFER_DURATION(buffer);
    const auto seek_start = std::exchange(impl_->seek_start, GST_CLOCK_TIME_NONE);
    if (GST_CLOCK_TIME_IS_VALID(seek_start) && GST_CLOCK_TIME_IS_VALID(frame.time)) {
      const auto seek_error = frame.time > seek_start ? frame.time - seek_start : seek_start - frame.time;
      // qtdemux can clip a preceding B-frame to a nanosecond-scale tail at
      // the seek boundary. It can share the requested frame's stream time.
      if (seek_error <= 2 && frame.duration <= 2)
        continue;
    }
    if (!GST_CLOCK_TIME_IS_VALID(frame.time) || !GST_CLOCK_TIME_IS_VALID(frame.duration) || !frame.duration ||
        (GST_CLOCK_TIME_IS_VALID(impl_->previous) && frame.time <= impl_->previous))
      return impl_->Retire(absl::DataLossError("VA decoder returned invalid or non-increasing frame timestamps"));
    impl_->previous = frame.time;
    return std::optional<VaVideoFrame>(std::move(frame));
  }
}

void VaVideoReader::Cancel() noexcept {
  impl_->cancelled.store(true, std::memory_order_relaxed);
}
} // namespace hm::gpu
