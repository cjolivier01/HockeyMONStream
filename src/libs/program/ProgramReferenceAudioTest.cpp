#include "hstream/src/libs/program/ProgramReferenceAudio.h"

#include "hstream/src/libs/media/TestMp4.h"

int main() {
  using namespace hm::media::test;
  try {
    Directory directory;
    const auto check = [&](const char* name, const std::string& audio, bool expected) {
      const auto path = directory.path / (std::string(name) + ".mp4");
      std::vector<std::string> args{"-f", "lavfi", "-i", "color=s=128x96:r=25:d=1"};
      if (!audio.empty())
        args.insert(args.end(), {"-f", "lavfi", "-i", audio, "-c:a", "aac"});
      args.insert(args.end(), {"-c:v", "libx264", path.string()});
      Ffmpeg(std::move(args));
      const auto status = hm::program::CheckProgramReferenceAudio(path, {5000000000, 1024 * 1024, 4096}, 1000000000);
      Check(status.ok() == expected, std::string(name) + ": " + status.ToString());
    };
    check("valid", "anullsrc=r=48000:cl=stereo:d=1", true);
    check("video-only", "", false);
    check("short", "anullsrc=r=48000:cl=stereo:d=0.5", false);
    check("long", "anullsrc=r=48000:cl=stereo:d=1.5", false);
    check("mono", "anullsrc=r=48000:cl=mono:d=1", false);
    check("rate", "anullsrc=r=44100:cl=stereo:d=1", false);
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
