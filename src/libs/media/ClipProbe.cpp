// clip_probe [--video] FILE: what a published MP4 holds, as one JSON line, read the way the product reads its
// own recordings: the video track's header with ReadMp4VideoTrack, and the audio by decoding it with
// Mp4AudioReader. With --video the audio is left alone, which is what a camera chapter of many gigabytes wants.
// The clip length tests on both GPU backends compare an archive's frame count and audio length with the rule in
// docs/gpu-backend-parity-design.md, "Which frames a bounded run holds".
#include <cstdint>
#include <iostream>
#include <string>

#include "hstream/src/libs/media/Mp4AudioReader.h"
#include "hstream/src/libs/media/Mp4VideoTrack.h"

int main(int argc, char** argv) {
  using namespace hm::media;
  const bool video_only = argc == 3 && std::string(argv[1]) == "--video";
  if (argc != 2 && !video_only) {
    std::cerr << "usage: clip_probe [--video] FILE\n";
    return 2;
  }
  const char* file = argv[argc - 1];
  constexpr int64_t kTimeoutNs = 60'000'000'000;
  const auto video = ReadMp4VideoTrack(file, kTimeoutNs, {});
  if (!video.ok()) {
    std::cerr << "clip_probe: " << video.status().ToString() << "\n";
    return 1;
  }
  std::cout << "{\"codec\": \"" << (video->codec == VideoCodec::kHevc ? "hevc" : "h264")
            << "\", \"width\": " << video->width << ", \"height\": " << video->height << ", \"fps_n\": " << video->fps_n
            << ", \"fps_d\": " << video->fps_d << ", \"frames\": " << video->frames
            << ", \"video_start_ns\": " << video->start_ns << ", \"video_duration_ns\": " << video->duration_ns
            << ", \"constant_rate\": " << (video->constant_rate ? "true" : "false");
  // A file without an audio track has no audio fields.
  auto reader = Mp4AudioReader::Create({kTimeoutNs, 1024 * 1024, 8192});
  if (!video_only && reader.ok() && (*reader)->Open(file).ok() && (*reader)->Seek(0).ok()) {
    int64_t first = -1, end = 0;
    uint64_t frames = 0;
    for (;;) {
      const auto frame = (*reader)->Read();
      if (!frame.ok()) {
        std::cerr << "clip_probe: " << frame.status().ToString() << "\n";
        return 1;
      }
      if (!*frame)
        break;
      if (first < 0)
        first = (*frame)->sample;
      end = (*frame)->sample + static_cast<int64_t>((*frame)->samples());
      ++frames;
    }
    std::cout << ", \"audio_rate\": " << (*reader)->format().rate
              << ", \"audio_channels\": " << (*reader)->format().channels << ", \"audio_first_sample\": " << first
              << ", \"audio_end_sample\": " << end << ", \"audio_frames\": " << frames;
  }
  std::cout << "}\n";
  return 0;
}
