#include "hstream/src/libs/media/AudioCoverage.h"
#include "hstream/src/libs/media/AudioPlaylist.h"
#include "hstream/src/libs/media/TestMp4.h"

#include <tuple>

namespace {
using namespace hm::media;
using test::Check;
using Wide = __int128;
constexpr int64_t kSecond = 1000000000;
template <class T>
T Take(absl::StatusOr<T> result) {
  Check(result.ok(), result.status().ToString());
  return std::move(*result);
}
void Ok(absl::Status status) {
  Check(status.ok(), status.ToString());
}
int64_t Nearest(int64_t time, int rate) {
  return static_cast<int64_t>((Wide(time) * rate + 500000000) / kSecond);
}
// What this host's ffmpeg lacks of what the recordings need: nothing, or the names. A host that lacks one
// runs audio_coverage_test alone, which holds the same arithmetic without a playlist.
std::string Missing() {
  const char* named = std::getenv("HSTREAM_TEST_FFMPEG");
  const std::string ffmpeg = named ? named : "/usr/bin/ffmpeg";
  const auto lists = [&](const char* what, const char* name) {
    std::string output;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    const int status = hm::run_command(
        {ffmpeg, "-hide_banner", what},
        {},
        {},
        [&](const auto& err, const auto& out) { output += err + out + "\n"; },
        [&] { return std::chrono::steady_clock::now() >= deadline; });
    return status == 0 && output.find(name) != std::string::npos;
  };
  std::string missing;
  for (const auto& [what, name, said] :
       {std::tuple{"-formats", " lavfi ", "the lavfi input"},
        std::tuple{"-encoders", " libx264 ", "the libx264 encoder"},
        std::tuple{"-encoders", " aac ", "the AAC encoder"}})
    if (!lists(what, name))
      missing += std::string(missing.empty() ? "" : ", ") + said;
  return missing;
}
// A recording whose audio is a tone at `rate`. Its picture is small and slow: only its length is read.
void Recording(const std::filesystem::path& path, int rate, int seconds) {
  test::Ffmpeg(
      {"-f",
       "lavfi",
       "-i",
       "color=s=64x64:r=5:d=" + std::to_string(seconds),
       "-f",
       "lavfi",
       "-i",
       "sine=frequency=997:sample_rate=" + std::to_string(rate) + ":duration=" + std::to_string(seconds),
       "-c:v",
       "libx264",
       "-c:a",
       "aac",
       "-ac",
       "2",
       path.string()});
}
// Reads the playlist to a watermark, as both AMD runners do: each block follows the last one given.
int64_t Read(AudioPlaylist& playlist, int64_t watermark, int64_t first, int64_t given, const std::string& name) {
  while (auto frame = Take(playlist.ReadUntil(watermark))) {
    Check(frame->sample == first + given, name + ": a sample was given twice or left out");
    given += frame->samples();
  }
  return given;
}

struct Rate {
  int n, d;
};
// What the playlist gives a timeline's pictures, for more than a minute of them. Returns how many pictures
// the nearest sample would have left short.
uint64_t Timeline(AudioPlaylist& playlist, int64_t origin, Rate fps, bool beside) {
  const int rate = playlist.format().rate;
  const std::string name = std::to_string(fps.n) + "/" + std::to_string(fps.d) + " pictures a second at " +
      std::to_string(rate) + " Hz from " + std::to_string(origin) + " ns" + (beside ? ", beside other outputs" : "");
  Ok(playlist.Seek(origin));
  const int64_t first = Nearest(origin, rate);
  int64_t given = 0;
  uint64_t short_before = 0;
  for (int64_t picture = 0; Wide(picture) * kSecond * fps.d < Wide(61) * kSecond * fps.n; ++picture) {
    const auto end = static_cast<int64_t>(Wide(picture + 1) * kSecond * fps.d / fps.n);
    Check(origin + end + kSecond / 1000 < playlist.duration_ns(), name + ": the recording is too short");
    const int64_t nearest = Nearest(origin + end, rate) - first;
    if (beside) {
      // The default runner's order: every output's read to the nearest sample, which gives the outputs beside
      // a paced preview what they are given without one, and then the paced preview's read.
      given = Read(playlist, origin + end, first, given, name);
      Check(given == nearest, name + ": the read to the picture's end did not stop at the nearest sample");
    }
    given = Read(playlist, CoveringAudioWatermark(origin, end, rate), first, given, name);
    Check(given == CoveringAudioSamples(end, rate), name + ": the watermark did not read to the covering count");
    Check(Wide(given) * kSecond >= Wide(end) * rate, name + ": the audio ends before the picture does");
    Check(Wide(given - 1) * kSecond < Wide(end) * rate, name + ": the audio runs a sample past the picture");
    Check(given == nearest || given == nearest + 1, name + ": more than the one sample past the nearest was read");
    short_before += given != nearest;
  }
  return short_before;
}

void Run() {
  if (const auto missing = Missing(); !missing.empty()) {
    std::cout << "audio_coverage_playlist_test skipped: this host's ffmpeg lacks " << missing << '\n';
    return;
  }
  test::Directory directory;
  const Rate pictures[] = {{60000, 1001}, {30000, 1001}, {25, 1}, {30, 1}, {50, 1}, {60, 1}};
  // A timeline's origin is its first picture's time and the camera's audio offset: the recording's start;
  // where a run of the reference recording begins, and a place a seek goes to, both six tenths of a sample
  // past one at 48 kHz, where the nearest sample gives a first picture of 800.8 samples 800; and a first pair
  // with an offset of three such pictures.
  const int64_t origins[] = {0, 15637505, 1359304171, 632920838 + 50050000};
  for (const int rate : {48000, 44100}) {
    const auto file = directory.path / (std::to_string(rate) + ".mp4");
    Recording(file, rate, 63);
    auto playlist = Take(AudioPlaylist::Create({5 * kSecond, 1024 * 1024, 4096}, {file}));
    Check(playlist->format().rate == rate, "The recording's audio has another rate");
    uint64_t short_before = 0;
    for (const auto fps : pictures)
      for (const int64_t origin : origins)
        for (const bool beside : {false, true}) {
          const auto found = Timeline(*playlist, origin, fps, beside);
          short_before += found;
          if (rate == 48000 && fps.n == 60000 && (origin == 15637505 || origin == 1359304171))
            Check(found > 0, "A timeline that begins short of its first picture was not met");
        }
    std::cout << "A playlist at " << rate << " Hz read every picture's covering audio; the nearest sample left "
              << short_before << " pictures short\n";
  }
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
