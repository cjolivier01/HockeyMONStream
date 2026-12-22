#include "hstream/src/libs/media/VideoStill.h"

#include "hstream/src/libs/media/DisplayMatrix.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswscale/swscale.h>
}
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <vector>

namespace hm::media {
namespace {
using Clock = std::chrono::steady_clock;
struct Reader {
  AVFormatContext* format{avformat_alloc_context()};
  AVCodecContext* decoder{};
  AVPacket* packet{av_packet_alloc()};
  AVFrame* frame{av_frame_alloc()};
  AVFrame* rgba{av_frame_alloc()};
  AVFrame* covering_frame{};
  SwsContext* scaler{};
  Clock::time_point deadline;
  const std::function<bool()>& cancelled;
  Reader(int64_t timeout, const std::function<bool()>& cancel) : cancelled(cancel) {
    const auto now = Clock::now();
    const auto duration = std::chrono::nanoseconds(timeout);
    deadline = duration > Clock::time_point::max() - now ? Clock::time_point::max() : now + duration;
    if (format)
      format->interrupt_callback = {
          [](void* value) { return static_cast<Reader*>(value)->Check().ok() ? 0 : 1; }, this};
  }
  ~Reader() {
    sws_freeContext(scaler);
    av_frame_free(&covering_frame);
    av_frame_free(&rgba);
    av_frame_free(&frame);
    av_packet_free(&packet);
    avcodec_free_context(&decoder);
    avformat_close_input(&format);
  }
  absl::Status Check() const {
    if (cancelled && cancelled())
      return absl::CancelledError("Camera preview cancelled");
    if (Clock::now() >= deadline)
      return absl::DeadlineExceededError("Camera preview timed out");
    return absl::OkStatus();
  }
  absl::Status Error(const char* operation, int code) const {
    const auto status = Check();
    if (!status.ok())
      return status;
    char message[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(code, message, sizeof(message));
    return absl::DataLossError(std::string(operation) + ": " + message);
  }
};
absl::StatusOr<int> OpenVideoStream(
    Reader& reader,
    const std::string& source,
    bool live,
    int64_t maximum_source_pixels,
    bool header_only) {
  std::error_code error;
  if (live ? (source.rfind("rtsp://", 0) != 0 && source.rfind("rtsps://", 0) != 0)
           : !std::filesystem::is_regular_file(source, error))
    return absl::InvalidArgumentError("Camera preview requires a recording or RTSP feed");
  if (!reader.format || !reader.packet || !reader.frame || !reader.rgba)
    return absl::ResourceExhaustedError("Cannot allocate camera preview reader");
  auto status = reader.Check();
  if (!status.ok())
    return status;
  AVDictionary* options = nullptr;
  if (live)
    av_dict_set(&options, "rtsp_transport", "tcp", 0);
  else if (header_only)
    av_dict_set(&options, "protocol_whitelist", "file", 0);
  int result = avformat_open_input(&reader.format, source.c_str(), nullptr, &options);
  av_dict_free(&options);
  if (result < 0)
    return reader.Error("Cannot open camera preview", result);
  // MP4 and Matroska normally identify their video track in the container
  // header. When there is one known video, selection needs no sample data.
  // Ambiguous or headerless muxes use the same bounded discovery as capture.
  const auto streams = reader.format->streams;
  int index = header_only ? av_find_best_stream(reader.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0) : -1;
  const bool complete = index >= 0 && !(reader.format->ctx_flags & AVFMTCTX_NOHEADER) &&
      streams[index]->codecpar->width > 0 && streams[index]->codecpar->height > 0 &&
      streams[index]->codecpar->codec_id != AV_CODEC_ID_NONE &&
      std::count_if(streams, streams + reader.format->nb_streams, [](const AVStream* s) {
        return s->codecpar->codec_type == AVMEDIA_TYPE_VIDEO || s->codecpar->codec_type == AVMEDIA_TYPE_UNKNOWN;
      }) == 1;
  if (!complete) {
    // Stream inspection can itself open a decoder. Apply the same allocation
    // and thread bounds there as to the explicit still decoder below.
    std::vector<AVDictionary*> probe_options(reader.format->nb_streams, nullptr);
    for (auto& probe : probe_options) {
      av_dict_set_int(&probe, "max_pixels", maximum_source_pixels, 0);
      av_dict_set(&probe, "threads", "1", 0);
      if (header_only)
        av_dict_set(&probe, "skip_frame", "all", 0);
    }
    result = avformat_find_stream_info(reader.format, probe_options.data());
    for (auto& probe : probe_options)
      av_dict_free(&probe);
    if (result < 0)
      return reader.Error("Cannot inspect camera preview", result);
    index = av_find_best_stream(reader.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  }
  if (index < 0)
    return reader.Error("Camera preview has no video", index);
  auto* stream = reader.format->streams[index];
  const auto* parameters = stream->codecpar;
  if ((parameters->codec_id != AV_CODEC_ID_H264 && parameters->codec_id != AV_CODEC_ID_HEVC) || parameters->width < 2 ||
      parameters->height < 2 || int64_t(parameters->width) * parameters->height > maximum_source_pixels)
    return absl::InvalidArgumentError("Camera preview requires bounded H.264 or HEVC video");
  status = reader.Check();
  if (!status.ok())
    return status;
  return index;
}
} // namespace

absl::StatusOr<VideoStillSize> ProbeVideoStill(
    const std::string& file,
    int64_t maximum_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled) {
  if (timeout_ns <= 0 || maximum_source_pixels < 4 || maximum_source_pixels > INT_MAX / 4)
    return absl::InvalidArgumentError("Invalid camera preview bounds");
  Reader reader(timeout_ns, cancelled);
  const auto index = OpenVideoStream(reader, file, false, maximum_source_pixels, true);
  if (!index.ok())
    return index.status();
  const auto* stream = reader.format->streams[*index];
  if (!avcodec_find_decoder(stream->codecpar->codec_id))
    return absl::UnavailableError("Camera preview decoder unavailable");
  const auto display = StreamDisplayTransform(*stream);
  if (!display.ok())
    return display.status();
  const auto* parameters = stream->codecpar;
  std::optional<int64_t> duration;
  if (stream->duration > 0)
    duration = av_rescale_q(stream->duration, stream->time_base, AVRational{1, 1000000000});
  else if (reader.format->nb_streams == 1 && reader.format->duration > 0)
    duration = av_rescale_q(reader.format->duration, AV_TIME_BASE_Q, AVRational{1, 1000000000});
  return display->transpose ? VideoStillSize{parameters->height, parameters->width, duration}
                            : VideoStillSize{parameters->width, parameters->height, duration};
}

absl::StatusOr<VideoStill> ReadVideoStill(
    const std::string& source,
    bool live,
    int64_t time_ns,
    int maximum_dimension,
    int64_t maximum_source_pixels,
    int64_t timeout_ns,
    const std::function<bool()>& cancelled,
    std::optional<VideoStillRegion> region,
    const VideoStillCrop& select_crop) {
  if (time_ns < 0 || timeout_ns <= 0 || maximum_dimension < 2 || maximum_dimension > 8192 ||
      maximum_source_pixels < 4 || maximum_source_pixels > INT_MAX / 4)
    return absl::InvalidArgumentError("Invalid camera preview bounds");
  Reader reader(timeout_ns, cancelled);
  const auto opened = OpenVideoStream(reader, source, live, maximum_source_pixels, false);
  if (!opened.ok())
    return opened.status();
  const int index = *opened;
  auto* stream = reader.format->streams[index];
  const auto* parameters = stream->codecpar;
  if (select_crop) {
    if (region)
      return absl::InvalidArgumentError("Choose one camera crop");
    const auto display = StreamDisplayTransform(*stream);
    if (!display.ok())
      return display.status();
    const auto crop = select_crop(parameters->width, parameters->height, *display);
    if (!crop.ok())
      return crop.status();
    region = *crop;
  }
  const auto* codec = avcodec_find_decoder(parameters->codec_id);
  reader.decoder = avcodec_alloc_context3(codec);
  if (!codec || !reader.decoder)
    return absl::UnavailableError("Camera preview decoder unavailable");
  int result = avcodec_parameters_to_context(reader.decoder, parameters);
  if (result < 0)
    return reader.Error("Cannot configure camera preview", result);
  reader.decoder->pkt_timebase = stream->time_base;
  // An 8K HEVC seek can span a full second of frames between the previous
  // keyframe and the requested timestamp. Bound decoder parallelism rather
  // than letting FFmpeg allocate a frame worker per host CPU. A live source
  // or first-frame request needs no frame-thread queue.
  reader.decoder->thread_count = !live && time_ns > 0 ? 4 : 1;
  reader.decoder->max_pixels = maximum_source_pixels;
  if ((result = avcodec_open2(reader.decoder, codec, nullptr)) < 0)
    return reader.Error("Cannot open camera preview decoder", result);
  const int64_t origin = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time;
  const auto seek = av_rescale_q(time_ns, AVRational{1, 1000000000}, stream->time_base);
  if (seek > INT64_MAX - std::max<int64_t>(0, origin))
    return absl::OutOfRangeError("Camera preview seek overflow");
  const auto target = origin + seek;
  if (!live && time_ns && (result = av_seek_frame(reader.format, index, target, AVSEEK_FLAG_BACKWARD)) < 0)
    return reader.Error("Cannot seek camera preview", result);
  bool draining = false;
  for (;;) {
    auto status = reader.Check();
    if (!status.ok())
      return status;
    result = avcodec_receive_frame(reader.decoder, reader.frame);
    if (result == AVERROR(EAGAIN)) {
      if (draining)
        return absl::DataLossError("Camera preview decoder did not drain");
      do {
        av_packet_unref(reader.packet);
        result = av_read_frame(reader.format, reader.packet);
        status = reader.Check();
        if (!status.ok())
          return status;
      } while (result >= 0 && reader.packet->stream_index != index);
      if (result < 0 && result != AVERROR_EOF)
        return reader.Error("Cannot read camera preview", result);
      draining = result == AVERROR_EOF;
      result = avcodec_send_packet(reader.decoder, draining ? nullptr : reader.packet);
      if (result < 0)
        return reader.Error("Cannot decode camera preview", result);
      continue;
    }
    // Prefer the first PTS at or after the request. Inside the last displayed
    // frame there is no later PTS, so use its pixels after a clean decoder EOF.
    const bool use_last = result == AVERROR_EOF && reader.covering_frame && reader.covering_frame->buf[0];
    if (use_last)
      av_frame_move_ref(reader.frame, reader.covering_frame);
    else if (result < 0)
      return reader.Error("No camera frame at the selected preview time", result);
    auto* frame = reader.frame;
    const auto pts = frame->best_effort_timestamp;
    // RTP can start on a partial GOP before the demuxer has a usable time.
    // Select the first timestamped live frame. The normal read deadline also
    // bounds streams that never deliver one.
    if (live && (pts == AV_NOPTS_VALUE || pts < origin)) {
      av_frame_unref(frame);
      continue;
    }
    if (pts == AV_NOPTS_VALUE)
      return absl::DataLossError("Camera preview has no presentation timestamp");
    if (!live && !use_last && pts < target) {
      if (reader.covering_frame)
        av_frame_unref(reader.covering_frame);
#if LIBAVUTIL_VERSION_MAJOR >= 58
      const int64_t duration = frame->duration;
#else
      const int64_t duration = frame->pkt_duration;
#endif
      if (pts >= origin && (origin >= 0 || pts <= INT64_MAX + origin) && duration > 0 &&
          pts - origin <= INT64_MAX - duration &&
          av_compare_ts(pts - origin + duration, stream->time_base, time_ns, AVRational{1, 1000000000}) > 0) {
        if (!reader.covering_frame)
          reader.covering_frame = av_frame_alloc();
        if (!reader.covering_frame)
          return absl::ResourceExhaustedError("Cannot retain the final camera preview frame");
        av_frame_move_ref(reader.covering_frame, frame);
      }
      av_frame_unref(frame);
      continue;
    }
    if (frame->width != parameters->width || frame->height != parameters->height)
      return absl::DataLossError("Camera dimensions changed during preview");
    if (pts < origin || (origin < 0 && pts > INT64_MAX + origin))
      return absl::OutOfRangeError("Camera preview timestamp overflow");
    if (region) {
      if (region->width < 2 || region->height < 2 || region->left < 0 || region->top < 0 ||
          region->left > frame->width - region->width || region->top > frame->height - region->height ||
          region->left % 2 || region->top % 2)
        return absl::InvalidArgumentError("Camera preview crop does not fit the decoded source");
      frame->crop_left = region->left;
      frame->crop_top = region->top;
      frame->crop_right = frame->width - region->left - region->width;
      frame->crop_bottom = frame->height - region->top - region->height;
      if ((result = av_frame_apply_cropping(frame, AV_FRAME_CROP_UNALIGNED)) < 0)
        return reader.Error("Cannot crop the decoded scoreboard frame", result);
    }
    const int longest = std::max(frame->width, frame->height);
    if (region)
      maximum_dimension = longest;
    const int width = std::max(1, int(int64_t(frame->width) * std::min(longest, maximum_dimension) / longest));
    const int height = std::max(1, int(int64_t(frame->height) * std::min(longest, maximum_dimension) / longest));
    reader.scaler = sws_getContext(
        frame->width,
        frame->height,
        AVPixelFormat(frame->format),
        width,
        height,
        AV_PIX_FMT_RGBA,
        SWS_BILINEAR,
        nullptr,
        nullptr,
        nullptr);
    if (!reader.scaler)
      return absl::UnavailableError("Cannot scale camera preview");
    VideoStill output{
        parameters->width,
        parameters->height,
        width,
        height,
        av_rescale_q(pts - origin, stream->time_base, AVRational{1, 1000000000}),
        {}};
    // FFmpeg provides both the row alignment and tail padding required by its
    // optimized conversion kernels. The editor consumes packed RGBA rows.
    AVFrame* rgba = reader.rgba;
    rgba->format = AV_PIX_FMT_RGBA;
    rgba->width = width;
    rgba->height = height;
    if (av_frame_get_buffer(rgba, 0) < 0)
      return absl::ResourceExhaustedError("Cannot allocate the camera preview conversion frame");
    if (sws_scale(reader.scaler, frame->data, frame->linesize, 0, frame->height, rgba->data, rgba->linesize) != height)
      return absl::DataLossError("Incomplete camera preview conversion");
    const size_t row_bytes = size_t(width) * 4;
    output.rgba.resize(row_bytes * height);
    for (int y = 0; y < height; ++y) {
      std::memcpy(output.rgba.data() + y * row_bytes, rgba->data[0] + size_t(y) * rgba->linesize[0], row_bytes);
    }
    status = reader.Check();
    if (!status.ok())
      return status;
    return output;
  }
}
} // namespace hm::media
