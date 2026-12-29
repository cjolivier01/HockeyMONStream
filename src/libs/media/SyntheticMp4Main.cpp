// synthetic_mp4 h264|hevc|reordered OUT.mp4 [PICTURES] [index-first]: writes the hand-made MP4 of
// SyntheticMp4.h, for tests that are scripts. `reordered` is the H.264 file with composition offsets
// that present its pictures in another order than they are decoded, as B frames do.
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>

#include "hstream/src/libs/media/SyntheticMp4.h"

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "Usage: synthetic_mp4 h264|hevc|reordered OUT.mp4 [PICTURES] [index-first]\n";
    return 2;
  }
  const std::string kind = argv[1];
  hm::media::test::SyntheticMp4 shape;
  shape.hevc = kind == "hevc";
  if (kind == "reordered")
    shape.composition_offsets = {1024, 0};
  else if (kind != "h264" && kind != "hevc") {
    std::cerr << "synthetic_mp4: unknown kind\n";
    return 2;
  }
  for (int i = 3; i < argc; ++i) {
    if (std::string(argv[i]) == "index-first")
      shape.index_first = true;
    else
      shape.pictures = static_cast<uint32_t>(std::strtoul(argv[i], nullptr, 10));
  }
  std::ofstream out(argv[2], std::ios::binary | std::ios::trunc);
  const std::string bytes = hm::media::test::MakeSyntheticMp4(shape);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close();
  return out.good() ? 0 : 1;
}
