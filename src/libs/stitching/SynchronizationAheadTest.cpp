#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <new>
#include <random>
#include <string>
#include <vector>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
}

#include "hstream/src/libs/stitching/Synchronization.h"

// Audio synchronization from audio that was read before the cameras' sides
// were known: the same offsets as when it reads the audio itself, whichever
// camera turns out to be Left, and the same report when a camera cannot be
// read. The recordings are muxed here, Motion JPEG pictures and PCM sound in
// AVI, so the test needs no ffmpeg and no encoder and runs wherever the
// library builds.

namespace fs = std::filesystem;
using namespace hm::stitching;

// While this is not zero, operator new refuses that many bytes or more: how a
// camera's audio read is made to throw, in the vector its samples go to.
static std::atomic<std::size_t> refused_allocation_bytes{0};

void* operator new(std::size_t bytes) {
  const std::size_t refused = refused_allocation_bytes.load(std::memory_order_relaxed);
  if (refused != 0 && bytes >= refused)
    throw std::bad_alloc();
  if (void* memory = std::malloc(bytes ? bytes : 1))
    return memory;
  throw std::bad_alloc();
}

void operator delete(void* memory) noexcept {
  std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
  std::free(memory);
}

namespace {

bool expect(bool ok, const char* message) {
  if (!ok)
    std::cerr << "FAIL: " << message << '\n';
  return ok;
}

// How many times `call` reads a camera's synchronization audio: each read
// leaves one timing record on stdout, which still reaches stdout afterwards.
template <class Call>
int audio_reads(const fs::path& capture, Call&& call) {
  std::cout.flush();
  std::fflush(stdout);
  const int original = ::dup(STDOUT_FILENO);
  const int file = ::open(capture.c_str(), O_CREAT | O_TRUNC | O_WRONLY | O_CLOEXEC, 0600);
  if (original < 0 || file < 0 || ::dup2(file, STDOUT_FILENO) < 0)
    return -1;
  ::close(file);
  call();
  std::cout.flush();
  std::fflush(stdout);
  ::dup2(original, STDOUT_FILENO);
  ::close(original);
  std::ifstream text(capture, std::ios::binary);
  std::string line;
  int count = 0;
  while (std::getline(text, line)) {
    count += line.rfind("HSTREAM_TIMING scope=startup step=sync-audio ms=", 0) == 0;
    std::cout << line << '\n';
  }
  return count;
}

// Noise at `rate` for `seconds`, after `silence` seconds without any.
std::vector<int16_t> noise(unsigned seed, int rate, double seconds, double silence = 0) {
  std::mt19937 generator(seed);
  std::uniform_int_distribution<int> sample(-8000, 8000);
  std::vector<int16_t> samples(static_cast<size_t>(std::llround(seconds * rate)), 0);
  for (size_t i = static_cast<size_t>(std::llround(silence * rate)); i < samples.size(); ++i)
    samples[i] = static_cast<int16_t>(sample(generator));
  return samples;
}

// A recording of `seconds` at `fps`: one black picture repeated, and the given
// mono sound at `rate` where there is any.
bool write_recording(const std::string& path, int fps, double seconds, int rate, const std::vector<int16_t>& samples) {
  std::vector<uchar> picture;
  if (!cv::imencode(".jpg", cv::Mat(16, 16, CV_8UC3, cv::Scalar(0, 0, 0)), picture))
    return false;
  AVFormatContext* context = nullptr;
  if (avformat_alloc_output_context2(&context, nullptr, "avi", path.c_str()) < 0 || !context)
    return false;
  AVStream* video = avformat_new_stream(context, nullptr);
  AVStream* audio = samples.empty() ? nullptr : avformat_new_stream(context, nullptr);
  bool ok = video && (samples.empty() || audio);
  if (ok) {
    video->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    video->codecpar->codec_id = AV_CODEC_ID_MJPEG;
    video->codecpar->width = 16;
    video->codecpar->height = 16;
    video->time_base = AVRational{1, fps};
    video->avg_frame_rate = AVRational{fps, 1};
  }
  if (ok && audio) {
    audio->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    audio->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
    audio->codecpar->sample_rate = rate;
    audio->codecpar->bits_per_coded_sample = 16;
    audio->codecpar->block_align = 2;
    audio->codecpar->bit_rate = int64_t(rate) * 16;
#if LIBAVUTIL_VERSION_MAJOR >= 57
    av_channel_layout_default(&audio->codecpar->ch_layout, 1);
#else
    audio->codecpar->channels = 1;
    audio->codecpar->channel_layout = AV_CH_LAYOUT_MONO;
#endif
    audio->time_base = AVRational{1, rate};
  }
  ok =
      ok && avio_open(&context->pb, path.c_str(), AVIO_FLAG_WRITE) >= 0 && avformat_write_header(context, nullptr) >= 0;
  AVPacket* packet = av_packet_alloc();
  ok = ok && packet;
  const int frames = static_cast<int>(std::llround(seconds * fps));
  size_t written = 0;
  // The muxer copies what a packet points at: these point into the buffers above.
  const auto write =
      [&](AVStream* stream, const void* data, size_t bytes, int64_t at, int64_t length, AVRational unit) {
        av_packet_unref(packet);
        packet->data = const_cast<uint8_t*>(static_cast<const uint8_t*>(data));
        packet->size = static_cast<int>(bytes);
        packet->stream_index = stream->index;
        packet->pts = packet->dts = av_rescale_q(at, unit, stream->time_base);
        packet->duration = av_rescale_q(length, unit, stream->time_base);
        packet->flags = AV_PKT_FLAG_KEY;
        return av_interleaved_write_frame(context, packet) >= 0;
      };
  for (int frame = 0; ok && frame < frames; ++frame) {
    ok = write(video, picture.data(), picture.size(), frame, 1, AVRational{1, fps});
    const size_t end = std::min(samples.size(), static_cast<size_t>((frame + 1) * int64_t(rate) / fps));
    if (ok && audio && end > written) {
      ok = write(audio, &samples[written], (end - written) * 2, written, end - written, AVRational{1, rate});
      written = end;
    }
  }
  ok = ok && av_write_trailer(context) >= 0;
  av_packet_free(&packet);
  if (context->pb)
    avio_closep(&context->pb);
  avformat_free_context(context);
  return ok;
}

} // namespace

int main() {
  const char* scratch = std::getenv("TEST_TMPDIR");
  std::string pattern = (fs::path(scratch ? scratch : "/tmp") / "hstream-synchronization-ahead-XXXXXX").string();
  if (!expect(::mkdtemp(pattern.data()) != nullptr, "temporary directory must be created"))
    return 1;
  const fs::path dir(pattern);
  struct Cleanup {
    fs::path path;
    ~Cleanup() {
      std::error_code error;
      fs::remove_all(path, error);
    }
  } cleanup{dir};
  bool ok = true;
  const auto capture = dir / "stdout.txt";
  const auto recording = [&](const char* name, int fps, double seconds, int rate, const std::vector<int16_t>& sound) {
    const auto file = (dir / name).string();
    ok &= expect(write_recording(file, fps, seconds, rate, sound), "Write a recording");
    return file;
  };
  // Left's noise; the same noise half a second later; no sound at all; the
  // noise at another sample rate; other noise; and Left's noise and its late
  // copy again, longer than the window synchronization looks at.
  const auto left = recording("left.avi", 25, 16, 8000, noise(42, 8000, 16));
  const auto late = recording("late.avi", 30, 16, 8000, noise(42, 8000, 16, 0.5));
  const auto mute = recording("mute.avi", 25, 16, 8000, {});
  const auto mute_too = recording("mute-too.avi", 30, 16, 8000, {});
  const auto wide = recording("wide.avi", 30, 16, 16000, noise(42, 16000, 16));
  const auto other = recording("other.avi", 30, 16, 8000, noise(7, 8000, 16));
  const auto long_left = recording("long.avi", 25, 37, 8000, noise(42, 8000, 37));
  const auto long_late = recording("long-late.avi", 30, 37, 8000, noise(42, 8000, 37, 0.5));
  if (!ok)
    return 1;

  using Files = std::vector<std::string>;
  struct Outcome {
    absl::StatusOr<Synchronization> synchronization = absl::UnknownError("not run");
    int reads{0};
    bool same(const Outcome& other) const {
      if (!synchronization.ok() || !other.synchronization.ok())
        return synchronization.status() == other.synchronization.status();
      return synchronization->video1_frame_offset == other.synchronization->video1_frame_offset &&
          synchronization->video2_frame_offset == other.synchronization->video2_frame_offset;
    }
  };
  // What synchronization returns, or the allocation it could not make.
  const auto synchronize = [](const std::string& a,
                              const std::string& b,
                              const std::array<double, 2>& starts,
                              SynchronizationAudioAhead* ahead) -> absl::StatusOr<Synchronization> {
    try {
      return calculate_stitching_synchronization(Files{a}, Files{b}, starts, SynchronizationMethod::kAudio, ahead);
    } catch (const std::bad_alloc&) {
      return absl::ResourceExhaustedError("std::bad_alloc left the synchronization");
    }
  };
  // Synchronizes `a` as Left and `b` as Right from the given starts: once
  // reading in the call, and once with both cameras begun ahead, Right first,
  // each from the start in `ahead_starts`.
  const auto both_ways = [&](const std::string& a,
                             const std::string& b,
                             const std::array<double, 2>& starts,
                             const std::array<double, 2>& ahead_starts) {
    std::array<Outcome, 2> outcomes;
    outcomes[0].reads = audio_reads(capture, [&] { outcomes[0].synchronization = synchronize(a, b, starts, nullptr); });
    outcomes[1].reads = audio_reads(capture, [&] {
      SynchronizationAudioAhead ahead;
      ahead.Begin(Files{b}, ahead_starts[1]);
      ahead.Begin(Files{a}, ahead_starts[0]);
      outcomes[1].synchronization = synchronize(a, b, starts, &ahead);
    });
    return outcomes;
  };

  // Whichever camera turns out to be Left, audio read ahead gives the offsets
  // synchronization arrives at by itself, to the last bit, from one read of
  // each camera.
  const auto left_first = both_ways(left, late, {0, 0}, {0, 0});
  ok &= expect(
      left_first[0].synchronization.ok() && left_first[0].synchronization->video1_frame_offset == 0 &&
          std::abs(left_first[0].synchronization->video2_frame_offset - 15) < 0.05,
      "The camera that hears the noise half a second late skips half a second");
  if (!left_first[0].synchronization.ok())
    std::cerr << left_first[0].synchronization.status() << '\n';
  ok &= expect(
      left_first[1].same(left_first[0]) && left_first[0].reads == 2 && left_first[1].reads == 2,
      "Audio read ahead must give the same offsets and be read once");
  const auto late_first = both_ways(late, left, {0, 0}, {0, 0});
  ok &= expect(
      late_first[0].synchronization.ok() && late_first[0].synchronization->video2_frame_offset == 0 &&
          std::abs(late_first[0].synchronization->video1_frame_offset - 15) < 0.05,
      "The other camera as Left skips the same half second");
  ok &= expect(
      late_first[1].same(late_first[0]) && late_first[1].reads == 2, "Audio read ahead serves either camera as Left");
  // A read from another start is not this window's audio, though it is as
  // long and of the same file: it is read again.
  const auto other_start = both_ways(long_left, long_late, {0, 0}, {0.25, 0});
  ok &= expect(
      other_start[0].synchronization.ok() && other_start[1].same(other_start[0]) && other_start[0].reads == 2 &&
          other_start[1].reads == 3,
      "Audio read ahead from another start must not be taken");
  // Left has eleven seconds from its start, so that is all synchronization
  // reads of either camera. Right was read ahead for fifteen and is read again.
  const auto shorter = both_ways(left, late, {5, 0}, {5, 0});
  ok &= expect(
      shorter[0].synchronization.ok() && shorter[1].same(shorter[0]) && shorter[1].reads == 3,
      "Audio read ahead at another length must not be taken");
  // An owner that goes away without synchronizing waits for what it began.
  const int abandoned = audio_reads(capture, [&] {
    SynchronizationAudioAhead ahead;
    ahead.Begin(Files{left}, 0);
    ahead.Begin(Files{late}, 0);
  });
  ok &= expect(abandoned == 2, "Reads begun ahead must have ended when their owner has gone");

  // What cannot be read is reported as when Left is read first and Right
  // second, at Left's sample rate, whichever read ended first.
  struct Unreadable {
    std::string left, right, message;
  };
  const std::string no_sound = "Synchronization requires video and audio tracks: ";
  const std::string rates = "Synchronization audio tracks must have matching sample rates";
  const Unreadable unreadable[] = {
      {mute, late, no_sound + mute},
      {left, mute, no_sound + mute},
      {mute, mute_too, no_sound + mute},
      {mute_too, mute, no_sound + mute_too},
      {left, wide, rates},
      {wide, left, rates},
      {mute, wide, no_sound + mute},
      {wide, mute, no_sound + mute},
      {left,
       other,
       "Audio synchronization could not find a reliable match. Set each camera's source start to roughly the same "
       "event before retrying synchronization."},
  };
  for (const auto& test : unreadable) {
    const auto outcomes = both_ways(test.left, test.right, {0, 0}, {0, 0});
    for (const auto& outcome : outcomes) {
      const auto& status = outcome.synchronization.status();
      const bool as_in_turn = absl::IsFailedPrecondition(status) && status.message() == test.message;
      ok &= expect(as_in_turn, "A camera that cannot be synchronized is reported as when Left is read first");
      if (!as_in_turn)
        std::cerr << test.left << " and " << test.right << ": " << status << '\n';
    }
  }

  // A read that throws is not reported out of turn either. Fifteen seconds of
  // these recordings are 480,000 bytes of samples, which no read gets here.
  // Left has no sound, which is what reading it first reports, and Right is
  // then never read: what Right's read threw when it began ahead stays there.
  refused_allocation_bytes = 256 * 1024;
  const auto thrown = both_ways(mute, late, {0, 0}, {0, 0});
  refused_allocation_bytes = 0;
  for (const auto& outcome : thrown) {
    const auto& status = outcome.synchronization.status();
    const bool as_in_turn = absl::IsFailedPrecondition(status) && status.message() == no_sound + mute;
    ok &= expect(as_in_turn, "What a read begun ahead throws must not be reported in another camera's turn");
    if (!as_in_turn)
      std::cerr << status << '\n';
  }
  // With the cameras the other way round it is Left's read that throws, and
  // it does so in Left's turn whether its audio was begun ahead or not.
  refused_allocation_bytes = 256 * 1024;
  const auto exhausted = both_ways(late, mute, {0, 0}, {0, 0});
  refused_allocation_bytes = 0;
  for (const auto& outcome : exhausted)
    ok &= expect(
        absl::IsResourceExhausted(outcome.synchronization.status()),
        "A read that throws in its camera's own turn still does, with audio begun ahead or without");
  return ok ? 0 : 1;
}
