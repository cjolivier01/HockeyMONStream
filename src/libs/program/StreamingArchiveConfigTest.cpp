// The archives the streaming Program runner offers, as its own structural
// file and the shared baseline define them.
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/program/ProgramArchiveConfig.h"

namespace {
void Check(bool condition, const std::string& detail) {
  if (!condition)
    throw std::runtime_error(detail);
}
} // namespace

int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected the baseline and the streaming structural YAML");
    const auto baseline = YAML::LoadFile(argv[1]);
    const auto app = YAML::LoadFile(argv[2]);
    const auto empty = YAML::Node(YAML::NodeType::Map);
    const auto directory = std::filesystem::absolute("unused-streaming-archive-test-output");
    const std::set<std::string> sinks{"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "FAKE"};
    // 59.94 fps, as the GoPro sources record.
    const std::pair<int, int> rate{60000, 1001};
    using Method = hm::program::ArchiveInterpolation;
    const auto resolve = [&](const std::vector<std::string>& options, int width, int height) {
      const auto config = hm::config::ResolveProgramConfiguration(baseline, empty, empty, app, options);
      Check(config.ok(), config.status().ToString());
      const auto program = hm::program::ResolveProgramOutputConfig(*config);
      Check(program.ok(), program.status().ToString());
      Check(program->width == width && program->height == height, "Unexpected Program size");
      auto archives = hm::program::ResolveProgramArchives(*config, sinks, *program, directory, std::nullopt, rate);
      Check(archives.ok(), archives.status().ToString());
      // FAKE writes nothing, so it names no archive.
      Check(archives->size() == 3, "The structural file does not define exactly the three Program archives");
      const auto& full = archives->at("ENCODE_FILE");
      Check(
          full.sink_id == 2 && full.kind == "program" && full.hevc && !full.interpolation &&
              full.output.width == width && full.output.height == height &&
              full.path == directory / "program_output.mp4",
          "The Program archive is not HEVC at the Program size");
      return std::move(*archives);
    };

    // The shipped AMD Program size is the 4K bound, so only the phone copy is smaller.
    auto archives = resolve({}, 3840, 2160);
    const auto* four = &archives.at("ENCODE_PROGRAM_4K_FILE");
    const auto* phone = &archives.at("ENCODE_PROGRAM_MOBILE_FILE");
    Check(
        four->sink_id == 6 && four->kind == "program-4k" && four->hevc && four->interpolation == Method::kSuper &&
            four->output.width == 3840 && four->output.height == 2160 &&
            four->path == directory / "program_4k_output.mp4",
        "The 4K copy is not HEVC inside 3840x2160 with the baseline filter");
    Check(
        phone->sink_id == 7 && phone->kind == "program-mobile" && !phone->hevc &&
            phone->interpolation == Method::kSuper && phone->output.width == 1920 && phone->output.height == 1080 &&
            phone->output.bitrate_kbps == 6000 && phone->output.keyframe_interval == 120 &&
            phone->path == directory / "program_mobile_output.mp4",
        "The mobile copy is not H.264 inside the baseline's box, bitrate and keyframe interval");

    // A larger Program is fitted to both copies, which the runner's branches then resize.
    archives = resolve({"runtime.amd.output.width=7680,runtime.amd.output.height=4320"}, 7680, 4320);
    four = &archives.at("ENCODE_PROGRAM_4K_FILE");
    phone = &archives.at("ENCODE_PROGRAM_MOBILE_FILE");
    Check(
        four->output.width == 3840 && four->output.height == 2160 && phone->output.width == 1920 &&
            phone->output.height == 1080,
        "A larger Program was not fitted to its copies");
    Check(!std::filesystem::exists(directory), "Resolution created an output directory");
    std::cout << "streaming archive configuration: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
