// synthetic_mp4_file h264|hevc|reordered OUT.mp4 [PICTURES] [index-first] [silent] [other-track] [late]:
// writes the hand-made MP4 of SyntheticMp4.h, for tests that are scripts. `reordered` is the H.264 file
// with composition offsets that present its pictures in another order than they are decoded, as B
// frames do. `silent` leaves the sound out, `other-track` adds a track that is neither pictures nor
// sound, and `late` begins the pictures half a second into the movie.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "hstream/src/libs/media/SyntheticMp4.h"

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "Usage: synthetic_mp4_file h264|hevc|reordered OUT.mp4 [PICTURES] [index-first] [silent] "
                 "[other-track] [late]\n";
    return 2;
  }
  const std::string kind = argv[1];
  hm::media::test::SyntheticMp4 shape;
  shape.hevc = kind == "hevc";
  if (kind == "reordered")
    shape.composition_offsets = {1024, 0};
  else if (kind != "h264" && kind != "hevc") {
    std::cerr << "synthetic_mp4_file: unknown kind\n";
    return 2;
  }
  for (int i = 3; i < argc; ++i) {
    const std::string word = argv[i];
    if (word == "index-first")
      shape.index_first = true;
    else if (word == "silent")
      shape.sound = false;
    else if (word == "other-track")
      shape.other_track = true;
    else if (word == "late")
      shape.video_starts_ms = 500;
    else
      shape.pictures = static_cast<uint32_t>(std::strtoul(argv[i], nullptr, 10));
  }
  std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
  const std::string bytes = hm::media::test::MakeSyntheticMp4(shape);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close();
  return out.good() ? 0 : 1;
}
