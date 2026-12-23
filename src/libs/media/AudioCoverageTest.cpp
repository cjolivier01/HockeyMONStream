#include "hstream/src/libs/media/AudioCoverage.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using hm::media::CoveringAudioSamples;
using hm::media::CoveringAudioWatermark;
using Wide = __int128;
constexpr int64_t kSecond = 1000000000;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
// The sample AudioPlaylist seeks an origin to and reads a watermark to: the nearest one, a half rounded up.
// audio_playlist_test holds the playlist to that, and audio_coverage_playlist_test reads these watermarks
// from a real one.
int64_t Nearest(int64_t time, int rate) {
  return static_cast<int64_t>((Wide(time) * rate + 500000000) / kSecond);
}
int64_t Floor(Wide numerator, Wide denominator) {
  return static_cast<int64_t>(numerator / denominator);
}
int64_t Ceil(Wide numerator, Wide denominator) {
  return static_cast<int64_t>((numerator + denominator - 1) / denominator);
}

struct Rate {
  int n, d;
};
// A part of a picture, as a fraction: where a timeline's first picture stands on the pair clock.
struct Phase {
  int64_t p, q;
};
// How a runner times its pictures.
//   kPairClock   the default runner: the pair clock's own times, each cut at the nanosecond, and each
//                picture as long as the time to the next one.
//   kFrameCount  the shared graph's bridge: the same times, and a length from the picture's count.
//   kFixed       every picture the period cut at the nanosecond, which can end one before the next begins.
enum class Timing { kPairClock, kFrameCount, kFixed };

// Where each picture of a timeline ends, in nanoseconds from the timeline's start.
std::vector<int64_t> PictureEnds(Rate fps, Phase phase, Timing timing, int seconds) {
  const auto time = [&](int64_t index) {
    return Floor((Wide(index) * phase.q + phase.p) * kSecond * fps.d, Wide(fps.n) * phase.q);
  };
  const auto counted = [&](int64_t index) { return Floor(Wide(index) * kSecond * fps.d, fps.n); };
  const int64_t count = Ceil(Wide(seconds) * fps.n, fps.d);
  std::vector<int64_t> ends;
  for (int64_t index = 0; index < count; ++index) {
    const auto begins = time(index) - time(0);
    ends.push_back(
        timing == Timing::kPairClock        ? time(index + 1) - time(0)
            : timing == Timing::kFrameCount ? begins + counted(index + 1) - counted(index)
                                            : begins + counted(1));
  }
  return ends;
}

// What one timeline's pictures are given, and how many of them the nearest sample would have left short.
uint64_t Timeline(int64_t origin, const std::vector<int64_t>& ends, int rate, const std::string& name) {
  const auto fail = [&](size_t picture, const char* what) {
    return name + ", picture " + std::to_string(picture) + ": " + what;
  };
  const int64_t first = Nearest(origin, rate);
  int64_t given = 0, watermark = origin;
  uint64_t short_before = 0;
  for (size_t picture = 0; picture < ends.size(); ++picture) {
    const int64_t end = ends[picture];
    const int64_t samples = CoveringAudioSamples(end, rate);
    // The audio ends at or past the picture's end, and less than one sample past it. So the total over
    // any number of pictures is within a sample of the exact one.
    Check(Wide(samples) * kSecond >= Wide(end) * rate, fail(picture, "its audio ends before the picture does"));
    Check(
        Wide(samples - 1) * kSecond < Wide(end) * rate,
        fail(picture, "its audio runs a sample or more past the picture's end"));
    // No sample is given twice: the count never goes back.
    Check(samples >= given, fail(picture, "the audio given went back"));
    // The watermark reads the playlist to exactly that count.
    const int64_t covering = CoveringAudioWatermark(origin, end, rate);
    Check(
        Nearest(covering, rate) - first == samples, fail(picture, "the watermark does not read to the covering count"));
    // A read to it can follow the read to the nominal watermark, and the next picture's reads can follow it.
    Check(covering >= origin + end, fail(picture, "the watermark is earlier than the picture's end"));
    Check(covering >= watermark, fail(picture, "the watermark went back"));
    if (picture + 1 < ends.size())
      Check(covering <= origin + ends[picture + 1], fail(picture, "the watermark is past the next picture's end"));
    // It is the nearest sample's count, or one more.
    const int64_t nearest = Nearest(origin + end, rate) - first;
    Check(samples == nearest || samples == nearest + 1, fail(picture, "more than one sample past the nearest"));
    short_before += samples != nearest;
    // What the paced mapping compares with the picture's end: where the last block given ends, by the
    // timestamp the output gives the block and the length the mapping reads from its size. The block can
    // begin where the picture before ended, at the nearest sample when the one past it is given alone, or
    // anywhere up to the last sample.
    for (const int64_t begins : {given, nearest, samples - 1}) {
      if (begins < given || begins >= samples)
        continue;
      const int64_t admitted = Floor(Wide(begins) * kSecond, rate) + Ceil(Wide(samples - begins) * kSecond, rate);
      Check(admitted >= end, fail(picture, "the mapping would hold the picture for more audio"));
    }
    given = samples;
    watermark = covering;
  }
  return short_before;
}

void Run() {
  const Rate pictures[] = {{60000, 1001}, {30000, 1001}, {25, 1}, {30, 1}, {50, 1}, {60, 1}};
  const int rates[] = {8000, 44100, 48000, 96000};
  // A timeline's origin on the playlist's clock is its first picture's time and the camera's audio offset.
  // Zero; one and a half samples at 48 kHz and a nanosecond to either side, where the first sample's
  // rounding turns; six tenths of a sample; a first pair half a second in, alone and with an offset of
  // three pictures; the three places named below; an hour in; and the end of a day.
  const int64_t origins[] = {
      0,
      1,
      31249,
      31250,
      31251,
      12500,
      15637505,
      632920838,
      682970838,
      10359304171,
      20953220838,
      3600000012500,
      86399999999999};
  // The pair clock begins on a picture, half a picture in, or where a camera 1.062687 frames late puts it.
  const Phase phases[] = {{0, 1}, {1, 2}, {937313, 1000000}};
  uint64_t timelines = 0, checked = 0, short_before = 0, short_sixty = 0;
  for (const auto fps : pictures)
    for (const auto phase : phases)
      for (const auto timing : {Timing::kPairClock, Timing::kFrameCount, Timing::kFixed}) {
        // More than a minute of pictures.
        const auto ends = PictureEnds(fps, phase, timing, 61);
        for (const int rate : rates)
          for (const int64_t origin : origins) {
            const auto found = Timeline(
                origin,
                ends,
                rate,
                std::to_string(fps.n) + "/" + std::to_string(fps.d) + " pictures a second at " + std::to_string(rate) +
                    " Hz from " + std::to_string(origin) + " ns, phase " + std::to_string(phase.p) + "/" +
                    std::to_string(phase.q) + ", timing " + std::to_string(static_cast<int>(timing)));
            ++timelines;
            checked += ends.size();
            short_before += found;
            if (fps.n == 60000 && rate == 48000)
              short_sixty += found;
          }
      }
  // The cases must hold what the change is for: pictures the nearest sample left short.
  Check(short_sixty > 0 && short_before > short_sixty, "no timeline had a picture the nearest sample left short");
  // Three places of the desktop's seek check on the reference recording, at 60000/1001 pictures a second and
  // 48 kHz: the first pair of every run, and the two seeks behind which the check stopped on the Radeon 780M.
  // The nearest sample gives the first picture 800 samples there, which end before it does.
  for (const int64_t origin : {int64_t(15637505), int64_t(10359304171), int64_t(20953220838)}) {
    Check(Nearest(origin + 16683333, 48000) - Nearest(origin, 48000) == 800, "the place is not a short one");
    Check(CoveringAudioSamples(16683333, 48000) == 801, "a picture of 800.8 samples needs 801");
    Check(
        Nearest(CoveringAudioWatermark(origin, 16683333, 48000), 48000) - Nearest(origin, 48000) == 801,
        "the watermark at a short place does not read 801 samples");
  }
  // A picture that ends on a sample boundary takes no sample past it.
  Check(CoveringAudioSamples(kSecond, 48000) == 48000 && CoveringAudioSamples(1, 48000) == 1, "boundary count");
  Check(CoveringAudioWatermark(0, kSecond, 48000) == kSecond, "a boundary's watermark is the boundary");
  std::cout << "Covering audio: " << checked << " pictures of " << timelines << " timelines, " << short_before
            << " of them short of their picture at the nearest sample\n";
}
} // namespace

int main() {
  try {
    Run();
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
