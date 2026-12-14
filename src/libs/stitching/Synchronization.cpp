#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/media/DisplayMatrix.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <numeric>
#include <optional>
#include <string_view>

#include <sys/stat.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/parseutils.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
}

#include "hstream/src/libs/common/RunAhead.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/stitching/CrossCorrelation.h"

namespace hm::stitching {
namespace {
// How much of each camera's window audio synchronization correlates, and the
// least it can do with.
constexpr double kAudioSeconds = 15;
constexpr double kMinimumAudioSeconds = 0.5;

absl::Status sample_rate_mismatch() {
  return absl::FailedPreconditionError("Synchronization audio tracks must have matching sample rates");
}

struct AudioInput {
  AVFormatContext* format{nullptr};
  AVCodecContext* codec{nullptr};
  SwrContext* resampler{nullptr};
  AVPacket* packet{nullptr};
  AVFrame* frame{nullptr};
  std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  ~AudioInput() {
    av_frame_free(&frame);
    av_packet_free(&packet);
    swr_free(&resampler);
    avcodec_free_context(&codec);
    avformat_close_input(&format);
  }
  absl::Status Open(const std::string& file, bool probe_packets = true) {
    if ((avformat_version() >> 16) != LIBAVFORMAT_VERSION_MAJOR ||
        (avcodec_version() >> 16) != LIBAVCODEC_VERSION_MAJOR || (avutil_version() >> 16) != LIBAVUTIL_VERSION_MAJOR)
      return absl::FailedPreconditionError("Synchronization requires matching FFmpeg headers and runtime libraries");
    format = avformat_alloc_context();
    if (!format)
      return absl::ResourceExhaustedError("Cannot allocate synchronization demuxer");
    format->interrupt_callback = {
        [](void* value) { return int(std::chrono::steady_clock::now() > static_cast<AudioInput*>(value)->deadline); },
        this};
    if (avformat_open_input(&format, file.c_str(), nullptr, nullptr) < 0 ||
        (probe_packets && avformat_find_stream_info(format, nullptr) < 0))
      return absl::NotFoundError("Cannot read synchronization source: " + file);
    return absl::OkStatus();
  }
};

absl::StatusOr<double> VideoDuration(AudioInput& input, int video, double fps) {
  const auto* stream = input.format->streams[video];
  const double unit = av_q2d(stream->time_base);
  if (stream->duration != AV_NOPTS_VALUE && stream->duration > 0)
    return stream->duration * unit;
  const double origin = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time * unit;
  // Matroska commonly records only a per-track end timestamp. Its container
  // duration includes audio tails and must never define the video chapter clock.
  if (const auto* tag = av_dict_get(stream->metadata, "DURATION", nullptr, 0)) {
    int64_t end = 0;
    if (av_parse_time(&end, tag->value, 1) == 0 && end / double(AV_TIME_BASE) > origin)
      return end / double(AV_TIME_BASE) - origin;
  }
  if (stream->nb_frames > 0)
    return stream->nb_frames / fps;
  // Use the container end only as a seek hint, then inspect compressed video
  // timestamps. Never decode the recording to discover its duration. The input
  // deadline and packet cap also bound containers with absent/broken indexes.
  if (input.format->duration == AV_NOPTS_VALUE || input.format->duration <= 0 || unit <= 0)
    return absl::FailedPreconditionError("Camera chapter has no video duration or seekable end");
  for (unsigned index = 0; index < input.format->nb_streams; ++index)
    if (int(index) != video)
      input.format->streams[index]->discard = AVDISCARD_ALL;
  const auto end_hint = av_rescale_q(input.format->duration, AVRational{1, AV_TIME_BASE}, stream->time_base);
  if (av_seek_frame(input.format, video, end_hint, AVSEEK_FLAG_BACKWARD) < 0)
    return absl::FailedPreconditionError("Cannot seek camera video to determine its duration");
  input.packet = av_packet_alloc();
  if (!input.packet)
    return absl::ResourceExhaustedError("Cannot allocate camera duration packet");
  double end = origin;
  for (size_t packets = 0; packets < 100000; ++packets) {
    if (std::chrono::steady_clock::now() > input.deadline)
      break;
    const int status = av_read_frame(input.format, input.packet);
    if (status == AVERROR_EOF && end > origin)
      return end - origin;
    if (status < 0)
      return absl::FailedPreconditionError("Cannot read camera video end timestamps");
    if (input.packet->stream_index == video && input.packet->pts != AV_NOPTS_VALUE)
      end = std::max(
          end, input.packet->pts * unit + (input.packet->duration > 0 ? input.packet->duration * unit : 1.0 / fps));
    av_packet_unref(input.packet);
  }
  return absl::FailedPreconditionError("Camera video duration inspection exceeded its bounded window");
}

absl::StatusOr<std::vector<float>> ReadAudio(const CameraRecordingWindow& window, double seconds, int& rate) {
  std::vector<float> output;
  double elapsed = 0;
  for (const auto& chapter : window.chapters) {
    if (seconds <= 0)
      break;
    const double duration = std::min(seconds, chapter.duration_seconds);
    AudioInput input;
    auto status = input.Open(chapter.file);
    if (!status.ok())
      return status;
    const int audio = av_find_best_stream(input.format, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    const int video = av_find_best_stream(input.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (audio < 0 || video < 0)
      return absl::FailedPreconditionError("Synchronization requires video and audio tracks: " + chapter.file);
    auto* stream = input.format->streams[audio];
    const auto* decoder = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!decoder || !(input.codec = avcodec_alloc_context3(decoder)) ||
        avcodec_parameters_to_context(input.codec, stream->codecpar) < 0 ||
        avcodec_open2(input.codec, decoder, nullptr) < 0)
      return absl::FailedPreconditionError("Cannot decode synchronization audio: " + chapter.file);
    if (rate == 0)
      rate = input.codec->sample_rate;
    if (rate <= 0 || input.codec->sample_rate != rate)
      return sample_rate_mismatch();
#if LIBAVUTIL_VERSION_MAJOR >= 57
    AVChannelLayout mono = AV_CHANNEL_LAYOUT_MONO;
    if (swr_alloc_set_opts2(
            &input.resampler,
            &mono,
            AV_SAMPLE_FMT_FLT,
            rate,
            &input.codec->ch_layout,
            input.codec->sample_fmt,
            rate,
            0,
            nullptr) < 0)
      return absl::ResourceExhaustedError("Cannot allocate synchronization audio conversion");
#else
    const auto layout = input.codec->channel_layout ? input.codec->channel_layout
                                                    : av_get_default_channel_layout(input.codec->channels);
    input.resampler = swr_alloc_set_opts(
        nullptr, AV_CH_LAYOUT_MONO, AV_SAMPLE_FMT_FLT, rate, layout, input.codec->sample_fmt, rate, 0, nullptr);
#endif
    if (!input.resampler || swr_init(input.resampler) < 0)
      return absl::FailedPreconditionError("Cannot initialize synchronization audio conversion");
    const auto* video_stream = input.format->streams[video];
    const double origin =
        video_stream->start_time == AV_NOPTS_VALUE ? 0 : video_stream->start_time * av_q2d(video_stream->time_base);
    const double start = chapter.start_seconds + origin;
    for (unsigned index = 0; index < input.format->nb_streams; ++index)
      if (int(index) != audio)
        input.format->streams[index]->discard = AVDISCARD_ALL;
    if (av_seek_frame(input.format, audio, std::llround(start / av_q2d(stream->time_base)), AVSEEK_FLAG_BACKWARD) < 0)
      return absl::FailedPreconditionError("Cannot seek synchronization audio to camera start: " + chapter.file);
    input.packet = av_packet_alloc();
    input.frame = av_frame_alloc();
    if (!input.packet || !input.frame)
      return absl::ResourceExhaustedError("Cannot allocate synchronization audio frame");
    // Keep chapter boundaries on one sample grid; independently rounded
    // slice lengths can otherwise lose a sample at fractional-frame boundaries.
    const size_t base = std::llround(elapsed * rate);
    const size_t count = std::llround((elapsed + duration) * rate) - base;
    output.resize(base + count, 0);
    bool finished = false;
    int code = 0;
    while (!finished && (code = av_read_frame(input.format, input.packet)) >= 0) {
      if (input.packet->stream_index == audio) {
        if (avcodec_send_packet(input.codec, input.packet) < 0)
          return absl::DataLossError("Cannot decode synchronization audio packet");
        for (;;) {
          const int decoded = avcodec_receive_frame(input.codec, input.frame);
          if (decoded == AVERROR(EAGAIN) || decoded == AVERROR_EOF)
            break;
          if (decoded < 0 || input.frame->best_effort_timestamp == AV_NOPTS_VALUE)
            return absl::DataLossError("Synchronization audio is missing decoded timestamps");
          const int64_t position =
              std::llround((input.frame->best_effort_timestamp * av_q2d(stream->time_base) - start + elapsed) * rate) -
              base;
          std::vector<float> pcm(input.frame->nb_samples);
          uint8_t* destination = reinterpret_cast<uint8_t*>(pcm.data());
          const int converted = swr_convert(
              input.resampler,
              &destination,
              pcm.size(),
              const_cast<const uint8_t**>(input.frame->extended_data),
              input.frame->nb_samples);
          if (converted < 0)
            return absl::DataLossError("Cannot convert synchronization audio");
          for (int i = std::max<int64_t>(0, -position); i < converted && position + i < int64_t(count); ++i)
            output[base + position + i] = pcm[i];
          finished = position + converted >= int64_t(count);
          av_frame_unref(input.frame);
          if (finished)
            break;
        }
      }
      av_packet_unref(input.packet);
    }
    if (code < 0 && code != AVERROR_EOF)
      return absl::DataLossError("Failed or timed out reading synchronization audio");
    seconds -= duration;
    elapsed += duration;
  }
  return output;
}

// One camera's audio as one read found it.
struct AudioRead {
  // The window read and how much of it.
  CameraRecordingWindow window;
  double seconds{0};
  // The sample rate: the one the read was given, or that of the camera's
  // first chapter once a read that was given none has got that far.
  int rate{0};
  absl::StatusOr<std::vector<float>> samples = absl::UnknownError("The synchronization audio was not read");
};

// Reads `seconds` of a window at `rate`, where zero stands for the rate the read finds.
AudioRead read_audio(const CameraRecordingWindow& window, double seconds, int rate = 0) {
  AudioRead read{window, seconds, rate};
  hm::ScopedStepTimer timer(
      "startup",
      "sync-audio",
      window.chapters.empty() ? std::string()
                              : std::filesystem::path(window.chapters.front().file).filename().string());
  read.samples = ReadAudio(window, seconds, read.rate);
  return read;
}

// Whether two windows are the same audio: ReadAudio reads nothing else of a window.
bool same_audio(const CameraRecordingWindow& one, const CameraRecordingWindow& other) {
  return std::equal(
      one.chapters.begin(),
      one.chapters.end(),
      other.chapters.begin(),
      other.chapters.end(),
      [](const CameraChapterSlice& a, const CameraChapterSlice& b) {
        return std::filesystem::path(a.file).lexically_normal() == std::filesystem::path(b.file).lexically_normal() &&
            a.start_seconds == b.start_seconds && a.duration_seconds == b.duration_seconds;
      });
}
} // namespace

struct SynchronizationAudioAhead::Impl {
  // Reads on their way, and the ones that have ended and nobody has taken.
  std::vector<std::future<std::optional<AudioRead>>> begun;
  std::vector<AudioRead> ended;

  // The read begun for this window at this length, where there is one. Waits for every read begun.
  std::optional<AudioRead> Take(const CameraRecordingWindow& window, double seconds) {
    for (auto& reading : begun)
      if (auto read = reading.get())
        ended.push_back(std::move(*read));
    begun.clear();
    for (auto read = ended.begin(); read != ended.end(); ++read) {
      if (read->seconds != seconds || !same_audio(read->window, window))
        continue;
      std::optional<AudioRead> taken(std::move(*read));
      ended.erase(read);
      return taken;
    }
    return std::nullopt;
  }
};

SynchronizationAudioAhead::SynchronizationAudioAhead() : impl_(std::make_unique<Impl>()) {}

SynchronizationAudioAhead::~SynchronizationAudioAhead() = default;

void SynchronizationAudioAhead::Begin(std::vector<std::string> files, double start_seconds) {
  impl_->begun.push_back(hm::RunAhead([files = std::move(files), start_seconds]() -> std::optional<AudioRead> {
    // A camera this cannot read is left to the call that synchronizes: it
    // meets the same obstacle and reports it in its own turn. What a read
    // throws is left to it too: asked for here, it would be rethrown when the
    // first camera is taken, whichever camera's read it was.
    try {
      const auto window = CameraRecordingWindowAt(files, start_seconds, kSynchronizationWindowSeconds);
      if (!window.ok())
        return std::nullopt;
      // As long as synchronization reads unless the other camera has less to give, which a read here cannot know.
      const double seconds = std::min(kAudioSeconds, window->duration_seconds);
      if (seconds < kMinimumAudioSeconds)
        return std::nullopt;
      return read_audio(*window, seconds);
    } catch (...) {
      return std::nullopt;
    }
  }));
}

absl::StatusOr<media::DisplayTransform> ReadCameraDisplayTransform(const std::string& file) {
  AudioInput input;
  auto status = input.Open(file, false);
  if (!status.ok())
    return status;
  const int index = av_find_best_stream(input.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (index < 0)
    return media::DisplayTransform{}; // Audio-only URI.
  return media::StreamDisplayTransform(*input.format->streams[index]);
}

// libavformat learns a track's pixel format from a decoder. Only FFmpeg's own
// decoder for the codec reads it from the recording. A build whose decoders for
// the codec all wrap a hardware API, as the Jetson's do for H.264 and HEVC,
// reports that API's output format instead: 8 bits for a 10-bit recording.
//
// The two codecs are what the cameras record, and what the comparison with the
// discoverer covers (configurator_rink_mask_precision_test
// --compare-source-bit-depth). For any other codec the discoverer is asked, as
// it was before the header was.
bool TrackHeaderStatesBitDepth(int codec_id, const AVCodec* decoder) {
  if (codec_id != AV_CODEC_ID_H264 && codec_id != AV_CODEC_ID_HEVC)
    return false;
  return decoder && decoder->id == codec_id && !decoder->wrapper_name;
}

namespace {
// Luma and chroma precision of the track's pixel format. An alpha plane is not
// source precision, and a format the header does not name has none to report.
// Nor has a header this FFmpeg cannot vouch for: the caller asks the discoverer.
int header_bit_depth(const AVCodecParameters& parameters) {
  if (!TrackHeaderStatesBitDepth(
          parameters.codec_id, avcodec_find_decoder_by_name(avcodec_get_name(parameters.codec_id))))
    return 0;
  const auto* description = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(parameters.format));
  if (!description)
    return 0;
  int depth = 0;
  for (int component = 0; component < std::min<int>(description->nb_components, 3); ++component) {
    const int bits = description->comp[component].depth;
    depth = depth == 0 ? bits : std::min(depth, bits);
  }
  // Where the parser counted the bits itself, the two have to agree.
  if (parameters.bits_per_raw_sample > 0 && parameters.bits_per_raw_sample != depth)
    return 0;
  return depth;
}

absl::StatusOr<CameraTrackFormat> read_track_format(const std::string& file) {
  AudioInput input;
  const auto status = input.Open(file);
  if (!status.ok())
    return status;
  const int index = av_find_best_stream(input.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
  if (index < 0)
    return absl::NotFoundError("Camera has no video: " + file);
  const auto* stream = input.format->streams[index];
  const auto fps = stream->avg_frame_rate;
  if (fps.num <= 0 || fps.den <= 0 || stream->codecpar->width <= 0 || stream->codecpar->height <= 0)
    return absl::FailedPreconditionError("Camera requires known geometry and frame rate: " + file);
  const auto display = media::StreamDisplayTransform(*stream);
  if (!display.ok())
    return display.status();
  return CameraTrackFormat{
      display->transpose ? stream->codecpar->height : stream->codecpar->width,
      display->transpose ? stream->codecpar->width : stream->codecpar->height,
      fps.num,
      fps.den,
      av_cmp_q(fps, stream->r_frame_rate) == 0,
      av_rescale_q_rnd(1, stream->time_base, {1, 1000000000}, AV_ROUND_UP),
      header_bit_depth(*stream->codecpar)};
}

// What identifies a chapter's bytes without reading them: the key
// read_cached_metadata builds in VideoLensMetadata.cpp, whose cache this one
// follows in its bound and in reading the file's state again after the read.
std::string file_identity(const struct stat& info) {
  return std::to_string(info.st_dev) + ":" + std::to_string(info.st_ino) + ":" + std::to_string(info.st_size) + ":" +
      std::to_string(info.st_mtim.tv_sec) + ":" + std::to_string(info.st_mtim.tv_nsec) + ":" +
      std::to_string(info.st_ctim.tv_sec) + ":" + std::to_string(info.st_ctim.tv_nsec);
}
} // namespace

absl::StatusOr<CameraTrackFormat> ReadCameraTrackFormat(const std::string& file) {
  struct stat before{};
  if (::stat(file.c_str(), &before) != 0 || !S_ISREG(before.st_mode))
    return read_track_format(file);
  const std::string key = file_identity(before);
  static std::mutex mutex;
  static std::map<std::string, CameraTrackFormat> remembered;
  {
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = remembered.find(key);
    if (found != remembered.end())
      return found->second;
  }
  auto format = read_track_format(file);
  struct stat after{};
  // Remember only what was read from a file that stayed the same while it was read.
  if (format.ok() && ::stat(file.c_str(), &after) == 0 && file_identity(after) == key) {
    std::lock_guard<std::mutex> lock(mutex);
    if (remembered.size() >= 256)
      remembered.erase(remembered.begin());
    remembered.insert_or_assign(key, *format);
  }
  return format;
}

absl::StatusOr<CameraRecordingWindow> CameraRecordingWindowAt(
    const std::vector<std::string>& files,
    double start_seconds,
    double duration_seconds) {
  if (files.empty() || !std::isfinite(start_seconds) || start_seconds < 0 || !std::isfinite(duration_seconds) ||
      duration_seconds <= 0)
    return absl::InvalidArgumentError("Camera synchronization requires chapters and finite positive window bounds");
  CameraRecordingWindow result{{}, 0, 0};
  double skipped = 0;
  for (const auto& file : files) {
    AudioInput input;
    const auto status = input.Open(file);
    if (!status.ok())
      return status;
    const int video = av_find_best_stream(input.format, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (video < 0)
      return absl::NotFoundError("Camera chapter has no video: " + file);
    const auto* stream = input.format->streams[video];
    const double fps = av_q2d(stream->avg_frame_rate);
    if (!std::isfinite(fps) || fps <= 0)
      return absl::FailedPreconditionError("Camera chapter requires a known frame rate: " + file);
    const auto measured = VideoDuration(input, video, fps);
    if (!measured.ok())
      return absl::FailedPreconditionError(std::string(measured.status().message()) + ": " + file);
    const double duration = *measured;
    if (!std::isfinite(duration) || duration <= 0)
      return absl::FailedPreconditionError("Camera chapter requires a known duration and frame rate: " + file);
    if (result.fps != 0 && std::abs(result.fps - fps) > 1e-5)
      return absl::FailedPreconditionError("Camera chapters have different frame rates");
    result.fps = fps;
    if (start_seconds >= skipped + duration) {
      skipped += duration;
      continue;
    }
    const double local = std::max(0.0, start_seconds - skipped);
    const double take = std::min(duration - local, duration_seconds - result.duration_seconds);
    const double origin = stream->start_time == AV_NOPTS_VALUE ? 0 : stream->start_time * av_q2d(stream->time_base);
    const bool matroska = std::string_view(input.format->iformat->name).find("matroska") != std::string_view::npos;
    const auto display = media::StreamDisplayTransform(*stream);
    if (!display.ok())
      return display.status();
    result.chapters.push_back({file, local, take, origin, matroska, *display});
    result.duration_seconds += take;
    if (result.duration_seconds >= duration_seconds)
      break;
    skipped += duration;
  }
  if (result.chapters.empty())
    return absl::OutOfRangeError(
        "Camera start " + std::to_string(start_seconds) + " seconds reaches or exceeds " + files.front() +
        " recording duration " + std::to_string(skipped) + " seconds");
  return result;
}

absl::StatusOr<std::pair<double, double>> synchronize_by_audio(
    const CameraRecordingWindow& left,
    const CameraRecordingWindow& right,
    SynchronizationAudioAhead* ahead) {
  const double seconds = std::min({kAudioSeconds, left.duration_seconds, right.duration_seconds});
  if (seconds < kMinimumAudioSeconds)
    return absl::FailedPreconditionError("Camera starts leave less than half a second for audio synchronization");
  // A camera's audio at `rate`, which the first camera read sets: read here,
  // or taken from a read that began ahead of this call with no rate. Such a
  // read whose first chapter has another rate than `rate` would have failed
  // there, on the rate, had it begun with it. One that has the same rate, or
  // that never got as far as its rate, did what a read at `rate` does.
  int rate = 0;
  const auto audio = [&](const CameraRecordingWindow& window) -> absl::StatusOr<std::vector<float>> {
    auto read = ahead ? ahead->impl_->Take(window, seconds) : std::nullopt;
    if (!read)
      read = read_audio(window, seconds, rate);
    else if (rate != 0 && read->rate > 0 && read->rate != rate)
      return sample_rate_mismatch();
    if (rate == 0)
      rate = read->rate;
    return std::move(read->samples);
  };
  auto a = audio(left);
  if (!a.ok())
    return a.status();
  auto b = audio(right);
  if (!b.ok())
    return b.status();
  if (a->size() != b->size() || a->empty())
    return absl::FailedPreconditionError("Camera starts leave unequal audio synchronization windows");
  for (auto* samples : {&*a, &*b}) {
    const double mean = std::accumulate(samples->begin(), samples->end(), 0.0) / samples->size();
    for (auto& value : *samples)
      value -= mean;
  }
  hm::ScopedStepTimer correlate_timer("startup", "sync-correlate");
  const auto correlation = full_correlate_fft(*a, *b);
  correlate_timer.Stop();
  const auto peak = std::max_element(correlation.begin(), correlation.end());
  const auto lag = int64_t(a->size()) - 1 - std::distance(correlation.begin(), peak);
  double aa = 0, bb = 0, ab = 0;
  const int64_t begin = std::max<int64_t>(0, -lag), end = std::min<int64_t>(b->size(), a->size() - lag);
  for (int64_t i = begin; i < end; ++i) {
    const double x = (*a)[i + lag], y = (*b)[i];
    aa += x * x;
    bb += y * y;
    ab += x * y;
  }
  if (end - begin < int64_t(a->size() / 2) || aa <= 0 || bb <= 0 || ab / std::sqrt(aa * bb) < 0.1)
    return absl::FailedPreconditionError(
        "Audio synchronization could not find a reliable match. Set each camera's source start to roughly the same "
        "event before retrying synchronization.");
  const double offset = double(lag) / rate;
  std::cout << "Audio synchronization residual left-minus-right skip: " << offset << " seconds\n";
  return std::make_pair(std::max(0.0, offset), std::max(0.0, -offset));
}
} // namespace hm::stitching
