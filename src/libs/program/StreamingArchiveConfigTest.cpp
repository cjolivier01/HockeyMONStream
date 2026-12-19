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

    // The shipped AMD Program size is the 4K bound, which both copies now also carry, so this
    // runner resizes neither of them. This structural file gives its sinks no bitrate, so the
    // 4K copy carries Program's picture and Program's bitrate, differing only in sink id, kind,
    // filename and the filter it records; the H.264 copy has a bitrate of its own as well.
    auto archives = resolve({}, 3840, 2160);
    const auto* four = &archives.at("ENCODE_PROGRAM_4K_FILE");
    const auto* phone = &archives.at("ENCODE_PROGRAM_MOBILE_FILE");
    Check(
        four->sink_id == 6 && four->kind == "program-4k" && four->hevc && four->interpolation == Method::kSuper &&
            four->output.width == 3840 && four->output.height == 2160 &&
            // Program's own bitrate, which this archive inherits because amd_streaming_archive.yaml
            // gives sink6 none. Pin it so the mobile copy's independent number has something to be
            // compared against here; the default structural file supplies 45000 instead.
            four->output.bitrate_kbps == 20000 &&
            four->path == directory / "program_4k_output.mp4",
        "The 4K copy is not HEVC inside 3840x2160 with the baseline filter");
    Check(
        phone->sink_id == 7 && phone->kind == "program-mobile" && !phone->hevc &&
            phone->interpolation == Method::kSuper && phone->output.width == 3840 && phone->output.height == 2160 &&
            phone->output.bitrate_kbps == 24000 && phone->output.keyframe_interval == 120 &&
            phone->path == directory / "program_mobile_output.mp4",
        "The mobile copy is not H.264 inside the baseline's box, bitrate and keyframe interval");

    // A larger Program is fitted to both copies, which the runner's branches then resize.
    archives = resolve({"runtime.amd.output.width=7680,runtime.amd.output.height=4320"}, 7680, 4320);
    four = &archives.at("ENCODE_PROGRAM_4K_FILE");
    phone = &archives.at("ENCODE_PROGRAM_MOBILE_FILE");
    Check(
        four->output.width == 3840 && four->output.height == 2160 && phone->output.width == 3840 &&
            phone->output.height == 2160,
        "A larger Program was not fitted to its copies");

    // The stitched archive has the panorama's shape as the encoder takes it, which the caller supplies. It
    // inherits the cameras' bits per pixel, and nothing of Program's size, bitrate or filename.
    const auto stitched = [&](const std::vector<std::string>& options,
                              const std::optional<hm::program::StitchedArchiveSource>& source,
                              const YAML::Node& structural = YAML::Node()) {
      const auto config = hm::config::ResolveProgramConfiguration(
          baseline, empty, empty, structural.IsDefined() && !structural.IsNull() ? structural : app, options);
      Check(config.ok(), config.status().ToString());
      const auto program = hm::program::ResolveProgramOutputConfig(*config);
      Check(program.ok(), program.status().ToString());
      return hm::program::ResolveProgramArchives(
          *config, {"ENCODE_FILE", "ENCODE_STITCHED_FILE"}, *program, directory, std::nullopt, rate, source);
    };
    // 100 Mbit/s over 3840x2160 is 12.056 bits for each pixel and second.
    const auto density = hm::make_bitrate_per_pixel(100000000, 3840, 2160);
    // The highest bitrate the VA HEVC encoder of GStreamer 1.28 states, in kbit/s.
    constexpr unsigned kEncoderMaximum = 2048000;
    const hm::program::StitchedArchiveSource panorama{8192, 2160, density, kEncoderMaximum};
    auto both = stitched({}, panorama);
    Check(both.ok(), both.status().ToString());
    Check(both->size() == 2, "The stitched archive was not resolved beside Program's");
    const auto& wide = both->at("ENCODE_STITCHED_FILE");
    Check(
        wide.sink_id == 5 && wide.kind == "stitched" && wide.hevc && wide.interpolation == Method::kDefault &&
            wide.output.width == 8192 && wide.output.height == 2160 && wide.path == directory / "stitched_output.mp4",
        "The stitched archive is not HEVC at the panorama's encoded size");
    // 8192x2160 pixels at that density, rounded up to a whole kilobit.
    Check(wide.output.bitrate_kbps == 213334, "The stitched bitrate is not the cameras' density over its pixels");
    // Without a keyframe interval of its own it keeps Program's.
    Check(
        wide.output.keyframe_interval == both->at("ENCODE_FILE").output.keyframe_interval,
        "The stitched archive did not keep Program's keyframe interval");
    // Program's archive is what it is without the stitched one beside it.
    {
      const auto config = hm::config::ResolveProgramConfiguration(baseline, empty, empty, app, {});
      Check(config.ok(), config.status().ToString());
      const auto program = hm::program::ResolveProgramOutputConfig(*config);
      Check(program.ok(), program.status().ToString());
      const auto alone =
          hm::program::ResolveProgramArchives(*config, {"ENCODE_FILE"}, *program, directory, std::nullopt, rate);
      Check(alone.ok() && alone->size() == 1, "Program's archive did not resolve alone");
      const auto& with = both->at("ENCODE_FILE");
      const auto& without = alone->at("ENCODE_FILE");
      Check(
          with.sink_id == without.sink_id && with.kind == without.kind && with.path == without.path &&
              with.hevc == without.hevc && with.interpolation == without.interpolation &&
              with.output.width == without.output.width && with.output.height == without.output.height &&
              with.output.bitrate_kbps == without.output.bitrate_kbps &&
              with.output.keyframe_interval == without.output.keyframe_interval &&
              with.output.realtime == without.output.realtime && with.output.start_ns == without.output.start_ns,
          "The stitched archive changed Program's");
      // And so is how Program is rendered into it.
      const auto& drawn = with.output.render;
      const auto& alone_drawn = without.output.render;
      Check(
          drawn.no_crop == alone_drawn.no_crop &&
              drawn.fixed_edge_rotation_angle_left == alone_drawn.fixed_edge_rotation_angle_left &&
              drawn.fixed_edge_rotation_angle_right == alone_drawn.fixed_edge_rotation_angle_right &&
              drawn.shadow_lift_percent == alone_drawn.shadow_lift_percent &&
              drawn.lift_shadow_black_point == alone_drawn.lift_shadow_black_point &&
              drawn.exposure == alone_drawn.exposure &&
              drawn.scoreboard.has_value() == alone_drawn.scoreboard.has_value() && !drawn.rink_map &&
              !alone_drawn.rink_map && !drawn.scoreboard_source && !alone_drawn.scoreboard_source,
          "The stitched archive changed how Program is rendered");
    }
    // Program's filename and its two bitrate settings stay Program's.
    both = stitched({"video_out.output_video_path=/tmp/named.mp4,video_out.bit_rate=5000000"}, panorama);
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").path == directory / "stitched_output.mp4" &&
            both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 213334 &&
            both->at("ENCODE_FILE").path == "/tmp/named.mp4" && both->at("ENCODE_FILE").output.bitrate_kbps == 5000,
        "Program's filename or bitrate reached the stitched archive");
    both = stitched({"runtime.amd.output.bitrate_kbps=7000"}, panorama);
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 213334 &&
            both->at("ENCODE_FILE").output.bitrate_kbps == 7000,
        "Program's AMD bitrate reached the stitched archive");
    // Its own sink settings name the file, the bitrate, the filter and the keyframe interval.
    both = stitched(
        {"pipeline.sink5.output-file=/tmp/wide.mp4,pipeline.sink5.bitrate=40000000,"
         "pipeline.sink5.interpolation-method=algo3,pipeline.sink5.iframeinterval=15"},
        panorama);
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").path == "/tmp/wide.mp4" &&
            both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 40000 &&
            both->at("ENCODE_STITCHED_FILE").interpolation == Method::kLanczos &&
            both->at("ENCODE_STITCHED_FILE").output.keyframe_interval == 15 &&
            both->at("ENCODE_FILE").output.keyframe_interval != 15,
        "The stitched sink's own settings were not used");
    // A density that scales past what the encoder takes is held at the encoder's highest bitrate. Over
    // 1280x720, 110 Mbit/s is 2,112,000 kbit/s here, between the encoder's limit and the integer range of
    // bits a second; 120 Mbit/s is 2,304,000 kbit/s, past both; and the third is far past both.
    for (const auto& oversized :
         {hm::make_bitrate_per_pixel(110000000, 1280, 720),
          hm::make_bitrate_per_pixel(120000000, 1280, 720),
          hm::make_bitrate_per_pixel(2000000000, 64, 36)}) {
      both = stitched({}, hm::program::StitchedArchiveSource{8192, 2160, oversized, kEncoderMaximum});
      Check(
          both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == kEncoderMaximum,
          "An oversized derived stitched bitrate was not held at the encoder's highest");
    }
    // Only the encoder's limit holds the rate: an encoder that takes more is given the rate itself, and
    // the rate just under the limit is given as it is.
    both = stitched(
        {}, hm::program::StitchedArchiveSource{8192, 2160, hm::make_bitrate_per_pixel(120000000, 1280, 720), 3000000});
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 2304000,
        "A derived stitched bitrate was held below what its encoder takes");
    both = stitched(
        {}, hm::program::StitchedArchiveSource{8192, 2160, hm::make_bitrate_per_pixel(110000000, 1280, 720), 2112000});
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 2112000,
        "A derived stitched bitrate at the encoder's limit was changed");
    both = stitched({}, hm::program::StitchedArchiveSource{8192, 2160, density, 100000});
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 100000,
        "A derived stitched bitrate was not held at a smaller encoder's highest");
    Check(
        !stitched({}, hm::program::StitchedArchiveSource{8192, 2160, density, 0}).ok(),
        "A derived stitched bitrate was resolved without the encoder's highest");
    // Without the cameras' density the structural file's bitrate, where it has one, is used.
    auto with_bitrate = YAML::Clone(app);
    with_bitrate["sink5"]["bitrate"] = 30000000;
    both = stitched({}, hm::program::StitchedArchiveSource{8192, 2160, std::nullopt, kEncoderMaximum}, with_bitrate);
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").output.bitrate_kbps == 30000,
        "The structural stitched bitrate was not used without the cameras' density");
    // The filter comes from configuration: the shipped structural file names it. A sink that ends up without
    // one is refused, and one that a launch gives its filter is not.
    auto without_filter = YAML::Clone(app);
    without_filter["sink5"].remove("interpolation-method");
    Check(!stitched({}, panorama, without_filter).ok(), "A stitched archive without a configured filter was accepted");
    both = stitched({"pipeline.sink5.interpolation-method=algo1"}, panorama, without_filter);
    Check(
        both.ok() && both->at("ENCODE_STITCHED_FILE").interpolation == Method::kCubic,
        "A launch could not give the stitched archive its filter");
    // Refused: no encoded size, a size of its own, a filter that is not one, and no bitrate from anywhere.
    Check(!stitched({}, std::nullopt).ok(), "A stitched archive without the panorama's size was accepted");
    Check(!stitched({"pipeline.sink5.width=4096"}, panorama).ok(), "A stitched archive took a size from its sink");
    Check(
        !stitched({"pipeline.sink5.interpolation-method=sharpest"}, panorama).ok(),
        "An unknown stitched filter was accepted");
    Check(
        !stitched({}, hm::program::StitchedArchiveSource{8192, 2160, std::nullopt, kEncoderMaximum}).ok(),
        "A stitched archive without any bitrate was accepted");
    Check(!std::filesystem::exists(directory), "Resolution created an output directory");
    std::cout << "streaming archive configuration: ok\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
