#include "hstream/src/libs/program/ProgramArchiveConfig.h"

#include <iostream>
#include <stdexcept>

namespace {
void Check(bool condition, const std::string& detail) {
  if (!condition)
    throw std::runtime_error(detail);
}
} // namespace
int main(int argc, char** argv) {
  try {
    Check(argc == 3, "Expected baseline and application YAML");
    const auto baseline = YAML::LoadFile(argv[1]);
    const auto app = YAML::LoadFile(argv[2]);
    const auto empty = YAML::Node(YAML::NodeType::Map);
    const auto directory = std::filesystem::absolute("unused-archive-test-output");
    const std::set<std::string> sinks{"RENDER", "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE"};
    // 59.94 fps, as the GoPro sources record.
    const std::pair<int, int> rate{60000, 1001};
    const auto resolve_sinks = [&](const std::set<std::string>& selected,
                                   const std::vector<std::string>& options = {},
                                   const YAML::Node& game = YAML::Node(YAML::NodeType::Map),
                                   const std::optional<hm::BitratePerPixel>& source = std::nullopt,
                                   const std::optional<std::pair<int, int>>& fps = std::nullopt) {
      const auto config = hm::config::ResolveProgramConfiguration(baseline, empty, game, app, options);
      Check(config.ok(), config.status().ToString());
      const auto output = hm::program::ResolveProgramOutputConfig(*config);
      Check(output.ok(), output.status().ToString());
      return hm::program::ResolveProgramArchives(*config, selected, *output, directory, source, fps);
    };
    const auto resolve = [&](const std::vector<std::string>& options = {},
                             const YAML::Node& game = YAML::Node(YAML::NodeType::Map),
                             const std::optional<hm::BitratePerPixel>& source = std::nullopt) {
      return resolve_sinks(sinks, options, game, source);
    };
    auto result = resolve();
    Check(result.ok(), result.status().ToString());
    Check(
        result->size() == 2 && result->at("ENCODE_FILE").sink_id == 2 &&
            result->at("ENCODE_FILE").path == directory / "program_8k_output.mp4" &&
            result->at("ENCODE_PROGRAM_4K_FILE").kind == "program-4k" &&
            result->at("ENCODE_PROGRAM_4K_FILE").path == directory / "program_4k_output.mp4" &&
            result->at("ENCODE_FILE").output.bitrate_kbps == 20000 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.bitrate_kbps == 45000,
        "Native archive defaults or publication identities changed");
    Check(!std::filesystem::exists(directory), "Resolution created an output directory");
    const auto source = hm::make_bitrate_per_pixel(100000000, 5312, 2988);
    result = resolve({"runtime.amd.output.width=7680,runtime.amd.output.height=4320"}, empty, source);
    Check(result.ok(), result.status().ToString());
    const auto& full = result->at("ENCODE_FILE");
    const auto& small = result->at("ENCODE_PROGRAM_4K_FILE");
    Check(
        full.output.width == 7680 && full.output.height == 4320 && small.output.width == 3840 &&
            small.output.height == 2160 &&
            full.output.bitrate_kbps == (*hm::scale_bitrate(*source, 7680, 4320) + 999) / 1000 &&
            small.output.bitrate_kbps == (*hm::scale_bitrate(*source, 3840, 2160) + 999) / 1000,
        "Independent archive sizes or source bitrate density lost");
    result = resolve({"runtime.amd.output.width=4096,runtime.amd.output.height=2048"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_4K_FILE").output.width == 3840 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.height == 1920,
        "4K fitting distorted Program aspect");
    result = resolve({"video_out.output_width=1280"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_4K_FILE").output.width == 1280 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.height == 720,
        "4K archive upscaled smaller Program");
    result = resolve({"video_out.bit_rate=1234567,pipeline.sink6.bitrate=7654321"}, empty, source);
    Check(
        result.ok() && result->at("ENCODE_FILE").output.bitrate_kbps == 1235 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.bitrate_kbps == 7655,
        "Explicit archive bitrates ignored");
    result = resolve({"video_out.bit_rate=1234567,runtime.amd.output.bitrate_kbps=5000"}, empty, source);
    Check(
        result.ok() && result->at("ENCODE_FILE").output.bitrate_kbps == 5000 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.bitrate_kbps == 5000,
        "AMD bitrate lost same-layer precedence");
    result =
        resolve({"video_out.bit_rate=10000000"}, YAML::Load("runtime: {amd: {output: {bitrate_kbps: 5000}}}"), source);
    Check(
        result.ok() && result->at("ENCODE_FILE").output.bitrate_kbps == 10000 &&
            result->at("ENCODE_PROGRAM_4K_FILE").output.bitrate_kbps == 5000,
        "Higher Program-only bitrate leaked into the independent 4K branch");
    auto game = YAML::Load("pipeline: {sink2: {bitrate: 7000000, output-file: saved.mp4}}");
    result = resolve({"video_out.bit_rate=8000000,video_out.output_video_path=launch.mp4"}, game, source);
    Check(
        result.ok() && result->at("ENCODE_FILE").output.bitrate_kbps == 8000 &&
            result->at("ENCODE_FILE").path == std::filesystem::absolute("launch.mp4"),
        "Higher canonical layer did not override native sink");
    for (const auto* clear : {"video_out.output_video_path=null", "pipeline.sink2.output-file=null"}) {
      result = resolve({clear}, game);
      Check(
          result.ok() && result->at("ENCODE_FILE").path == directory / "program_8k_output.mp4",
          "Cleared archive filename retained the lower-layer saved filename");
    }
    result =
        resolve({"video_out.bit_rate=8000000,pipeline.sink2.bitrate=9000000,"
                 "video_out.output_video_path=canonical.mp4,pipeline.sink2.output-file=native.mp4"});
    Check(
        result.ok() && result->at("ENCODE_FILE").output.bitrate_kbps == 9000 &&
            result->at("ENCODE_FILE").path == directory / "native.mp4",
        "Native archive settings lost same-layer precedence");
    using hm::program::ArchiveInterpolation;
    Check(
        !result->at("ENCODE_FILE").interpolation &&
            result->at("ENCODE_PROGRAM_4K_FILE").interpolation == ArchiveInterpolation::kSuper,
        "Baseline archive interpolation changed");
    for (const auto& [choice, expected] : std::vector<std::pair<std::string, int>>{
             {"0", 0},       {" nEaReSt ", 0}, {"1", 1},       {"bilinear", 1}, {"2", 2},      {"cubic", 2},
             {"bicubic", 2}, {"algo1", 2},     {"algo-1", 2},  {"3", 3},        {"super", 3},  {"algo2", 3},
             {"ALGO_2", 3},  {"4", 4},         {"lanczos", 4}, {"algo3", 4},    {"algo-3", 4}, {"5", 5},
             {"nicest", 5},  {"algo4", 5},     {"ALGO_4", 5},  {"6", 6},        {"default", 6}}) {
      Check(hm::interpolation_method_from_string(choice) == expected, "Archive filter alias: " + choice);
    }
    for (const auto* invalid : {"", " ", "7", "-1", "3.0", "algo__2", "a lgo3", "lanczos3"})
      Check(!hm::interpolation_method_from_string(invalid), "Accepted invalid filter: " + std::string(invalid));
    result = resolve({"video_out.program_4k_interpolation=lanczos,pipeline.sink6.interpolation-method=2"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_4K_FILE").interpolation == ArchiveInterpolation::kCubic,
        "A same-layer native archive filter lost to the canonical path");
    result = resolve(
        {"video_out.program_4k_interpolation=lanczos"},
        YAML::Load("pipeline: {sink6: {interpolation-method: invalid}}"));
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_4K_FILE").interpolation == ArchiveInterpolation::kLanczos,
        "Lower-layer native filter defeated a canonical override");
    Check(
        !resolve({"pipeline.sink6.interpolation-method=bogus"}).ok() &&
            !resolve({"video_out.program_4k_interpolation=7"}).ok() &&
            !resolve({}, YAML::Load("pipeline: {sink6: {interpolation-method: null}}")).ok(),
        "Invalid winning archive filter accepted");
    for (const auto* invalid :
         {"pipeline.sink6.codec=1",
          "pipeline.sink2.enc-type=1",
          "pipeline.sink2.profile=0",
          "pipeline.sink2.container=2",
          "pipeline.sink6.sink-id=2",
          "pipeline.sink2.bitrate=-1",
          "pipeline.sink2.output-file=output.mkv",
          "pipeline.sink2.width=1280",
          "pipeline.sink6.width=1920",
          "pipeline.sink2.output-file=same.mp4,pipeline.sink6.output-file=same.mp4"})
      Check(!resolve({invalid}).ok(), std::string("Unsupported archive setting accepted: ") + invalid);

    // The mobile copy: a configured ceiling, its own bitrate, and a keyframe
    // interval expressed in seconds against the source rate.
    const std::set<std::string> mobile_sinks{"ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE"};
    const auto mobile = [&](const std::vector<std::string>& options = {},
                            const std::optional<hm::BitratePerPixel>& source = std::nullopt) {
      return resolve_sinks(mobile_sinks, options, YAML::Node(YAML::NodeType::Map), source, rate);
    };
    result = mobile();
    Check(result.ok(), result.status().ToString());
    {
      // The baseline ceiling is UHD, so this copy carries the 4K copy's
      // picture. What separates them here is codec, bitrate and, on this
      // resolver's Main 10 archives, bit depth.
      const auto& phone = result->at("ENCODE_PROGRAM_MOBILE_FILE");
      const auto& upload = result->at("ENCODE_PROGRAM_4K_FILE");
      Check(
          result->size() == 3 && phone.kind == "program-mobile" && phone.sink_id == 7 &&
              phone.path == directory / "program_mobile_output.mp4" && phone.output.width == 3840 &&
              phone.output.height == 2160 && phone.output.bitrate_kbps == 24000 &&
              // This fixture gives no source density, so ENCODE_FILE keeps Program's own bitrate.
              // The clause catches the mobile write landing on the shared Program struct rather
              // than on this archive; the literal above is what pins the value itself.
              phone.output.bitrate_kbps != result->at("ENCODE_FILE").output.bitrate_kbps &&
              phone.output.keyframe_interval == 120 &&
              !phone.hevc && result->at("ENCODE_FILE").hevc && upload.hevc,
          "Baseline mobile archive geometry, bitrate or keyframe interval changed");
    }
    // The case above cannot tell the ceiling from Program: the shipped
    // runtime.amd.output is 3840x2160, so the fit is scale 1.0 either way and
    // the assertion holds even with no ceiling in the resolver at all. Only a
    // Program larger than the ceiling separates them, so pin it here as well.
    // Use the real Program shape rather than a round multiple: 7466x4200 is
    // height-bound and truncates to 3838, so this also pins the even mask that
    // a 2x reduction would hide.
    result = mobile({"runtime.amd.output.width=7466,runtime.amd.output.height=4200"});
    Check(
        result.ok() && result->at("ENCODE_FILE").output.width == 7466 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.width == 3838 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.height == 2160,
        "The baseline mobile ceiling did not bound a Program larger than it");
    // Every other mobile case here is height-bound against a 16:9 Program, so
    // the baseline's max_width could hold any value at all and they would all
    // still pass. A Program wider than 16:9 is what reads it. Dropping the
    // width leg entirely stays invisible even here, because the compiled-in
    // UHD clamp this route falls back to carries the same 3840; that is a
    // consequence of the shipped ceiling equalling the clamp, not a gap a
    // config case can close.
    result = mobile({"runtime.amd.output.width=5120,runtime.amd.output.height=2160"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.width == 3840 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.height == 1620,
        "The baseline mobile ceiling's width did not bound a wider Program");
    result = mobile({"video_out.program_mobile.interpolation=nicest,pipeline.sink6.interpolation-method=bilinear"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").interpolation == ArchiveInterpolation::kNicest &&
            result->at("ENCODE_PROGRAM_4K_FILE").interpolation == ArchiveInterpolation::kBilinear,
        "Derived copies lost their independent archive filters");
    result = mobile({"pipeline.sink7.codec=2,pipeline.sink7.profile=1"});
    Check(result.ok() && !result->at("ENCODE_PROGRAM_MOBILE_FILE").hevc,
          "A saved HEVC mobile preset defeated the H.264 format policy");
    // The camera's bits-per-pixel is what this route exists to not inherit.
    result = mobile({}, hm::make_bitrate_per_pixel(100000000, 5312, 2988));
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.bitrate_kbps == 24000,
        "Source bitrate density leaked into the mobile archive");
    // Distinct from the baseline's own mobile bitrate, so a leak is visible in the result.
    result = mobile({"video_out.bit_rate=33000000"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.bitrate_kbps == 24000,
        "Program-wide bitrate leaked into the independent mobile branch");
    result = mobile({"video_out.program_mobile.bitrate=4000000,video_out.program_mobile.max_height=720"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.bitrate_kbps == 4000 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.width == 1280 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.height == 720,
        "Configured mobile ceiling or bitrate ignored");
    result = mobile({"video_out.program_mobile.keyframe_interval_seconds=0.5"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.keyframe_interval == 30,
        "Mobile keyframe seconds did not resolve against the source rate");
    // A ceiling above Program must not upscale it.
    result = mobile({"video_out.program_mobile.max_width=99999,video_out.program_mobile.max_height=99999"});
    Check(
        result.ok() &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.width == result->at("ENCODE_FILE").output.width,
        "Mobile archive upscaled a smaller Program");
    Check(
        !resolve_sinks(mobile_sinks).ok(),
        "The mobile archive resolved a seconds-based keyframe interval without a source frame rate");
    // video_out.output_video_path names the Program video. Applying it to a
    // derived copy resolves two archives to one filename.
    result = mobile({"video_out.output_video_path=named.mp4"});
    Check(
        result.ok() && result->at("ENCODE_FILE").path == std::filesystem::absolute("named.mp4") &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").path == directory / "program_mobile_output.mp4" &&
            result->at("ENCODE_PROGRAM_4K_FILE").path == directory / "program_4k_output.mp4",
        "The Program filename leaked into a derived archive copy");
    // Sink-local overrides must resolve the same effective values as NVIDIA.
    result = mobile({"pipeline.sink7.max-output-width=1280,pipeline.sink7.max-output-height=720"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.width == 1280 &&
            result->at("ENCODE_PROGRAM_MOBILE_FILE").output.height == 720,
        "Native mobile ceiling overrides were ignored");
    result = mobile({"pipeline.sink7.iframeinterval=15"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.keyframe_interval == 15,
        "Native mobile keyframe override was ignored");
    // Canonical seconds at a higher layer beat a lower-layer native interval;
    // the game layer below cannot defeat the CLI override above it.
    result = resolve_sinks(
        mobile_sinks,
        {"video_out.program_mobile.keyframe_interval_seconds=1"},
        YAML::Load("pipeline: {sink7: {iframeinterval: 15}}"),
        std::nullopt,
        rate);
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.keyframe_interval == 60,
        "A lower-layer native keyframe interval defeated a higher-layer canonical one");
    // A canonical value that lost must not be able to fail the run, and a
    // winning native interval needs no source frame rate at all.
    result = resolve_sinks(
        mobile_sinks,
        {"pipeline.sink7.iframeinterval=15"},
        YAML::Load("video_out: {program_mobile: {keyframe_interval_seconds: 0}}"),
        std::nullopt,
        rate);
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.keyframe_interval == 15,
        "An overridden canonical keyframe value still failed startup");
    result = resolve_sinks(mobile_sinks, {"pipeline.sink7.iframeinterval=15"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.keyframe_interval == 15,
        "A winning native keyframe interval still demanded the source frame rate");
    // The legacy out.mkv rewrite is NVIDIA-only; this resolver rejects any
    // non-mp4 name instead. An explicit per-sink name must still stay its own.
    Check(
        !mobile({"pipeline.sink7.output-file=out.mkv"}).ok(),
        "A non-mp4 mobile archive filename was accepted");
    result = mobile({"pipeline.sink7.output-file=phone.mp4"});
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").path == directory / "phone.mp4" &&
            result->at("ENCODE_FILE").path == directory / "program_8k_output.mp4",
        "An explicit mobile filename did not stay its own");
    // A defined sink-local bitrate wins over the canonical default at the same
    // or a lower layer, and loses to a canonical value from a higher one, the
    // way every other native-versus-canonical pair in this resolver behaves.
    result = resolve_sinks(
        mobile_sinks, {}, YAML::Load("pipeline: {sink7: {bitrate: 12000000}}"), std::nullopt, rate);
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.bitrate_kbps == 12000,
        "A game-layer native mobile bitrate lost to the canonical default");
    result = resolve_sinks(
        mobile_sinks,
        {"video_out.program_mobile.bitrate=9000000"},
        YAML::Load("pipeline: {sink7: {bitrate: 12000000}}"),
        std::nullopt,
        rate);
    Check(
        result.ok() && result->at("ENCODE_PROGRAM_MOBILE_FILE").output.bitrate_kbps == 9000,
        "A higher-layer canonical mobile bitrate lost to a lower-layer native one");
    for (const auto* invalid :
         {"video_out.program_mobile.max_width=0",
          "video_out.program_mobile.max_height=-1",
          "video_out.program_mobile.bitrate=0",
          "video_out.program_mobile.keyframe_interval_seconds=0",
          "video_out.program_mobile.keyframe_interval_seconds=-2",
          "pipeline.sink7.width=1920",
          "pipeline.sink7.sink-id=6"})
      Check(!mobile({invalid}).ok(), std::string("Unsupported mobile archive setting accepted: ") + invalid);
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
