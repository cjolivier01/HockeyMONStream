#include "AmdPipelineOptions.h"

#include "hstream/src/libs/media/ClipFrames.h"

#include <sys/wait.h>
#include <unistd.h>

#include <iostream>
#include <stdexcept>

namespace {
void Check(bool ok, const char* message) {
  if (!ok)
    throw std::runtime_error(message);
}
} // namespace
int main() {
  try {
    const auto parse = [](const std::vector<std::string>& extra) {
      std::vector<std::string> args{"hstream-cli", "-g", "game", "--enable-sinks=FAKE"};
      args.insert(args.end(), extra.begin(), extra.end());
      return hm::program::ParseAmdPipelineOptions(std::move(args));
    };
    for (const auto& spelling : {"--output-label", "--label"}) {
      auto labeled = parse({spelling, "camera trial-2"});
      Check(labeled.ok() && labeled->options.back() == "output.label=camera_trial_2", "Label normalization");
      Check(!parse({spelling, "../escape"}).ok(), "Unsafe label rejected before opening a game");
      auto cleared = parse({spelling, ""});
      Check(cleared.ok() && cleared->options.back() == "output.label=", "Empty label clears inherited setting");
    }
    for (const auto& extra : std::vector<std::vector<std::string>>{{"-t", "2"}, {"-t=2"}, {"--time-limit=00:02"}}) {
      auto result = parse(extra);
      Check(result.ok() && result->limit == 2000000000 && !result->start, "Duration forms differ");
    }
    std::vector<std::string> repeat{
        "hstream-cli-one", "-g", "game", "--enable-sinks=FAKE", "--benchmark-stitching-only", "-t", "5"};
    Check(!hm::program::ParseAmdPipelineOptions(repeat).ok(), "The launcher has no batch repeater");
    const auto shared = hm::program::ParseAmdPipelineOptions(repeat, false, true);
    Check(
        shared.ok() && shared->calibration_only,
        "The shared graph must admit the stitching benchmark as stitched playback");
    repeat.push_back("--clean");
    Check(!hm::program::ParseAmdPipelineOptions(repeat, false, true).ok(), "A benchmark cannot clean a game");
    auto benchmark = parse({"--benchmark-detection", "-t", "5"});
    Check(
        benchmark.ok() && benchmark->benchmark_detection && !benchmark->benchmark_stitching,
        "Detection benchmark selection lost");
    benchmark = parse({"--benchmark-stitching", "-t", "5"});
    Check(
        benchmark.ok() && benchmark->benchmark_stitching && !benchmark->benchmark_detection,
        "Stitching benchmark selection lost");
    Check(!parse({"--benchmark-stitching", "--benchmark-detection", "-t", "5"}).ok(), "Two benchmarks in one launch");
    Check(parse({}).ok() && !parse({})->benchmark_detection, "Program launch selected a benchmark");
    auto result = parse({"--require-telemetry-replay"});
    Check(result.ok() && result->require_telemetry_replay, "Historical observation requirement was lost");
    result = parse(
        {"--stitching-calibration-only",
         "--stitching-calibration-with-ice-mask",
         "-f",
         "--enable-sinks=RENDER",
         "--ui-preview-windows=stitched:11,source0:12",
         "--ui-preview-active=none"});
    Check(
        result.ok() && result->calibration_only && result->calibration_with_mask && result->force_reconfigure &&
            result->preview_windows.at("stitched") == 11 && result->preview_active == "none",
        "The desktop's calibration preview was lost");
    result = parse({"--stitching-calibration-only", "--enable-sinks=RENDER", "--show-scaled=0.5"});
    Check(result.ok() && result->show_scale == 0.5, "External calibration preview scale was lost");
    Check(
        !parse({"--stitching-calibration-with-ice-mask"}).ok() &&
            !parse({"--benchmark-detection", "--force-reconfigure"}).ok() &&
            !parse({"--stitching-calibration-only", "--enable-sinks=ENCODE_FILE"}).ok(),
        "Invalid calibration mode was accepted");
    {
      // `--stitch-rotate-degrees` is the NVIDIA application's option: its reading of the number, and the two
      // settings that application makes of it, after the launch's own option groups so that it wins over them.
      const std::string canonical = "stitching.post_stitch_rotate_degrees=";
      const std::string native = ",pipeline.hmstitcher.post-stitch-rotate-degrees=";
      auto turned = parse({"--stitch-rotate-degrees=-2.5", "--options=stitching.post_stitch_rotate_degrees=1"});
      Check(
          turned.ok() && turned->options.size() == 2 && turned->options.front() == canonical + "1" &&
              turned->options.back() == canonical + "-2.500000" + native + "-2.500000",
          "The stitched output's rotation was lost or does not win over an option group");
      turned = parse({"--stitch-rotate-degrees", " 3 ", "--label", "tilted"});
      Check(
          turned.ok() && turned->options.size() == 2 &&
              turned->options.back() == canonical + "3.000000" + native + "3.000000",
          "A rotation with spaces around it was not read as the NVIDIA application reads it");
      Check(parse({}).ok() && parse({})->options.empty(), "A launch without a rotation named one");
      for (const auto* unread : {"", "three", "3x", "3 degrees", "nan", "inf", "-inf", "1e999"})
        Check(
            !parse({std::string("--stitch-rotate-degrees=") + unread}).ok(),
            "A rotation that is no finite number was accepted");
      // A benchmark measures the default runner's stitch stage, which does not rotate, so it takes no
      // rotation: one it accepted would be measured as if it were not there.
      for (const auto* benchmark : {"--benchmark-stitching", "--benchmark-detection"}) {
        Check(parse({benchmark, "-t", "5"}).ok(), "A benchmark without a rotation was refused");
        for (const auto* angle : {"3", "0"})
          Check(
              !parse({benchmark, "-t", "5", std::string("--stitch-rotate-degrees=") + angle}).ok(),
              "A benchmark took a rotation it does not apply");
      }
    }
    {
      // A cleanup opens no sink and takes every application stage; Play takes one of each.
      using hm::program::AmdCleanMode;
      const auto bare = [](const std::vector<std::string>& flags) {
        std::vector<std::string> args{"hstream-cli", "-g", "game"};
        args.insert(args.end(), flags.begin(), flags.end());
        return hm::program::ParseAmdPipelineOptions(std::move(args));
      };
      auto clean = bare({"--clean"});
      Check(clean.ok() && clean->clean == AmdCleanMode::kAll && clean->sinks.empty(), "A cleanup needs no sink");
      clean = bare({"--clean-from-control-points", "--clean-expected-invalidation-id=solve"});
      Check(
          clean.ok() && clean->clean == AmdCleanMode::kControlPoints && clean->expected_invalidation == "solve",
          "Control-point cleanup lost its scope or its guard");
      clean = bare({"--clean", "--clean-from-control-points"});
      Check(clean.ok() && clean->clean == AmdCleanMode::kAll, "Full cleanup wins when both scopes are named");
      clean = bare({"--clean", "-c", "first.yaml", "-c", "second.yaml"});
      Check(
          clean.ok() && clean->applications == std::vector<std::string>{"first.yaml", "second.yaml"},
          "A cleanup takes every application stage");
      Check(!parse({"-c", "first.yaml", "-c", "second.yaml"}).ok(), "Play took a second application YAML");
      Check(!bare({}).ok(), "Play started without a sink");
      Check(parse({}).ok() && parse({})->clean == AmdCleanMode::kNone, "Play selected a cleanup");
      Check(
          !bare({"--clean", "--benchmark-stitching"}).ok() &&
              !bare({"--clean-from-control-points", "--benchmark-detection"}).ok(),
          "A benchmark cleaned stitching artifacts");
      // GLib takes a value on a flag: these name the same cleanups.
      clean = bare({"--clean=1"});
      Check(clean.ok() && clean->clean == AmdCleanMode::kAll, "--clean=1 is not a full cleanup");
      clean = bare({"--clean-from-control-points=1"});
      Check(clean.ok() && clean->clean == AmdCleanMode::kControlPoints, "--clean-from-control-points=1 lost its scope");
      // What a launch without a game or a sink is told is unchanged, and a cleanup needs only the game.
      for (const auto& incomplete :
           {bare({}), hm::program::ParseAmdPipelineOptions({"hstream-cli", "--enable-sinks=FAKE"})})
        Check(
            !incomplete.ok() && incomplete.status().message() == "Program requires --game-id and --enable-sinks",
            "A launch without a game or a sink got another message");
      const auto no_game = hm::program::ParseAmdPipelineOptions({"hstream-cli", "--clean"});
      Check(!no_game.ok() && no_game.status().message() == "--game-id is required", "A cleanup without a game");
      // An empty name is no name, for the game and for the sinks, and a cleanup's sinks are parsed too.
      for (const auto& [arguments, message] : std::vector<std::pair<std::vector<std::string>, const char*>>{
               {{"hstream-cli", "--clean", "--game-id="}, "--game-id is required"},
               {{"hstream-cli", "--game-id=", "--enable-sinks=FAKE"}, "Program requires --game-id and --enable-sinks"},
               {{"hstream-cli", "-g", "ice", "--enable-sinks="}, "Program requires --game-id and --enable-sinks"},
               {{"hstream-cli", "-g", "ice", "--clean", "--enable-sinks="}, "Empty Program sink"}}) {
        const auto empty = hm::program::ParseAmdPipelineOptions(arguments);
        const std::string wanted = std::string("An empty game or sink name was not refused with: ") + message;
        Check(!empty.ok() && empty.status().message() == message, wanted.c_str());
      }
    }
    result = parse({"--clip-end-time=01:02.5"});
    Check(result.ok() && result->clip_end == 62500000000ULL, "Absolute clip end lost");
    // The times a run seeks with are cut at the nanosecond, and its lengths come from the same times read to the
    // nearest one. This start is cut a nanosecond short, which would make sixty frame periods at 60000/1001 a
    // sixty-first frame.
    result = parse({"--start-time=60.077", "--clip-end-time=61.078"});
    Check(
        result.ok() && result->start == 60076999999ULL && result->clip_end == 61078000000ULL &&
            result->start_nearest == 60077000000ULL && result->clip_end_nearest == 61078000000ULL && !result->limit &&
            !result->limit_nearest &&
            hm::media::ClipFrameCount(*result->clip_end_nearest - *result->start_nearest, 60000, 1001) == 60,
        "A clip of whole frame periods gained a frame from the parse of its start");
    // A limit only has to cover the clip. Cut at the nanosecond this clip is a nanosecond more than its limit of
    // one second; read to the nearest it is that second, and a limit a frame shorter still does not cover it.
    result = parse({"--start-time=0.3", "--clip-end-time=1.3", "-t", "1"});
    Check(
        result.ok() && *result->clip_end - *result->start == 1000000001ULL && result->limit_nearest == 1000000000ULL &&
            *result->clip_end_nearest - *result->start_nearest == *result->limit_nearest,
        "A limit of the clip's own length does not cover it");
    result = parse({"--start-time=0.3", "--clip-end-time=1.3", "-t", "0.966"});
    Check(
        result.ok() && *result->limit_nearest < *result->clip_end_nearest - *result->start_nearest,
        "A limit a frame short of the clip covers it");
    // A limit is a length too: sixty periods written as 1.001 are sixty frames' worth, not a nanosecond less.
    result = parse({"--time-limit=1.001"});
    Check(
        result.ok() && result->limit == 1000999999ULL && result->limit_nearest == 1001000000ULL &&
            !result->start_nearest && !result->clip_end_nearest,
        "A limit of whole frame periods was read a nanosecond short");
    result = parse({"--settings-overlay", "ordered,inputs=2.yaml"});
    Check(result.ok() && result->settings_overlay == "ordered,inputs=2.yaml", "Overlay filename was split");
    result = parse({"--start-time=01:02.5", "-c", "app.yaml", "--options=a=1", "-o", "b=2"});
    Check(
        result.ok() && result->start == 62500000000 && result->applications == std::vector<std::string>{"app.yaml"} &&
            result->options == std::vector<std::string>{"a=1", "b=2"},
        "Launch options lost");
    result = parse({"--enable-sinks=RENDER,ENCODE_FILE", "--render-window-id=1234", "--render-realtime", "--show"});
    Check(
        result.ok() && result->window == 1234 && result->realtime && result->sinks.size() == 2,
        "Preview controls lost");
    result = parse({"--enable-sinks=RENDER,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE"});
    Check(result.ok() && result->sinks.size() == 3, "Independent Program archives rejected");
    // The runner decides whether it can write the stitched archive; the name is a sink's.
    result = parse({"--enable-sinks=ENCODE_STITCHED_FILE,ENCODE_FILE"});
    Check(result.ok() && result->sinks.count("ENCODE_STITCHED_FILE"), "The stitched archive sink was rejected");
    result = parse({"--stitch-frame-time=00:03:39", "--clean-expected-invalidation-id=saved-revision"});
    Check(
        result.ok() && result->saved_stitch_time == "00:03:39" && result->expected_invalidation == "saved-revision",
        "Saved calibration requirements lost");
    result = parse(
        {"--enable-sinks=RENDER",
         "--ui-preview-windows=program:12,stitched:13,source0:14,source1:15",
         "--ui-preview-active=none"});
    Check(
        result.ok() && result->preview_windows.size() == 4 && result->preview_windows.at("program") == 12 &&
            result->preview_active == "none",
        "Desktop preview mapping lost");
    for (const auto& windows :
         {"",
          "program:0",
          "program:-1",
          "program:+1",
          "program:18446744073709551616",
          "program:1,",
          "program:1,,source0:2",
          "program:1,program:2",
          "program:1,stitched:1",
          "program:1,source3:2",
          "stitched:1",
          "program:1:2"})
      Check(
          !parse(
               {"--enable-sinks=RENDER", std::string("--ui-preview-windows=") + windows, "--ui-preview-active=program"})
               .ok(),
          "Invalid desktop targets accepted");
    Check(
        !parse({"--enable-sinks=RENDER", "--ui-preview-windows=program:12"}).ok(), "Missing initial preview accepted");
    Check(!parse({"--enable-sinks=RENDER", "--ui-preview-active=program"}).ok(), "Missing preview windows accepted");
    Check(
        !parse({"--ui-preview-windows=program:12", "--ui-preview-active=program"}).ok(),
        "Fake output accepted desktop preview");
    Check(
        !parse({"--enable-sinks=RENDER", "--ui-preview-windows=program:12", "--ui-preview-active=stitched"}).ok(),
        "Unmapped initial preview accepted");
    Check(
        !parse({"--enable-sinks=RENDER",
                "--render-window-id=13",
                "--ui-preview-windows=program:12",
                "--ui-preview-active=program"})
             .ok(),
        "Conflicting preview window forms accepted");
    for (const auto& extra : std::vector<std::vector<std::string>>{
             {"-c", "first.yaml", "-c", "second.yaml"},
             {"--cfg-file="},
             {"--stitch-frame-time="},
             {"--clean-expected-invalidation-id="},
             {"--enable-sinks=FAKE,"},
             {"--enable-sinks=FAKE,,RENDER"},
             {"--enable-sinks=FAKE,FAKE"},
             {"--enable-sinks=WEBRTC"},
             {"--enable-sources=URI"},
             {"--enable-sinks="},
             {"--render-window-id=-1"},
             {"--render-window-id=12"},
             {"--show"},
             {"--render-realtime"},
             {"--clip-end-time=0"},
             {"--clip-end-time=bad"},
             {"--start-time=-1"},
             {"--start-time=nan"},
             {"--start-time=123garbage"},
             {"-t=0"},
             {"-t=0.0000000001"},
             {"--time-limit=9223372037"},
             {"--unknown"},
             {"positional"}})
      Check(!parse(extra).ok(), "Unsupported or malformed launch accepted");
    // The terminal progress screen. Without the option there is none, and a number that was not given is
    // left to the screen.
    result = parse({});
    Check(
        result.ok() && !result->progress_ui && result->progress_graph && result->progress_capture &&
            !result->progress_lines && !result->progress_refresh_ms && !result->progress_start_threshold,
        "A launch without the progress screen has one, or a number for it");
    result = parse({"--progress-ui"});
    Check(
        result.ok() && result->progress_ui && result->progress_graph && result->progress_capture &&
            !result->progress_lines && !result->progress_refresh_ms && !result->progress_start_threshold,
        "The progress screen's own values were replaced");
    result = parse(
        {"--progress-ui",
         "--progress-bar-lines=7",
         "--progress-ui-refresh-ms=250",
         "--progress-ui-start-threshold=0",
         "--progress-ui-no-graph",
         "--progress-ui-no-capture"});
    Check(
        result.ok() && result->progress_ui && !result->progress_graph && !result->progress_capture &&
            result->progress_lines == 7 && result->progress_refresh_ms == 250 && result->progress_start_threshold == 0,
        "The progress screen's options were lost");
    result = parse({"--progress-ui", "--progress-ui-lines=3", "--progress-ui-graph"});
    Check(result.ok() && result->progress_lines == 3 && result->progress_graph, "The other name for the lines");
    for (const auto& extra : std::vector<std::vector<std::string>>{
             // The screen's options without the screen.
             {"--progress-bar-lines=7"},
             {"--progress-ui-lines=7"},
             {"--progress-ui-refresh-ms=250"},
             {"--progress-ui-start-threshold=1"},
             {"--progress-ui-graph"},
             {"--progress-ui-no-graph"},
             {"--progress-ui-no-capture"},
             // Numbers the screen cannot take, the lines given twice, and two options that disagree.
             {"--progress-ui", "--progress-bar-lines=0"},
             {"--progress-ui", "--progress-bar-lines=-1"},
             {"--progress-ui", "--progress-ui-refresh-ms=-1"},
             {"--progress-ui", "--progress-ui-start-threshold=-1"},
             {"--progress-ui", "--progress-bar-lines=many"},
             {"--progress-ui", "--progress-ui-refresh-ms=0"},
             // The most negative whole number was once the mark for an option that was not given, and
             // escaped every one of these refusals by being it.
             {"--progress-bar-lines=-2147483648"},
             {"--progress-ui", "--progress-bar-lines=-2147483648"},
             {"--progress-ui", "--progress-ui-refresh-ms=-2147483648"},
             {"--progress-ui", "--progress-ui-start-threshold=-2147483648"},
             {"--progress-ui", "--progress-bar-lines=7", "--progress-ui-lines=-2147483648"},
             // A number too large for the screen, and one with something after it.
             {"--progress-ui", "--progress-bar-lines=2147483648"},
             {"--progress-ui", "--progress-ui-refresh-ms=12ms"},
             {"--progress-ui", "--progress-bar-lines=7", "--progress-ui-lines=7"},
             {"--progress-ui", "--progress-ui-graph", "--progress-ui-no-graph"}})
      Check(!parse(extra).ok(), "A malformed progress screen launch was accepted");
    {
      // The player frame scan of Stitching Experiments, and the materialization of its selected frames.
      const std::vector<std::string> scan{
          "--stitching-player-scan-output=/tmp/report.yaml",
          "--stitching-player-scan-interval-ms=500",
          "--stitching-player-scan-frame-count=2",
          "-t=10"};
      const auto with = [&](std::vector<std::string> extra) {
        extra.insert(extra.begin(), scan.begin(), scan.end());
        return parse(extra);
      };
      const auto refused = [](const absl::StatusOr<hm::program::AmdPipelineOptions>& parsed, const char* message) {
        if (parsed.ok() || parsed.status().message() != message)
          std::cerr << "expected \"" << message << "\", got "
                    << (parsed.ok() ? "an accepted launch" : parsed.status().ToString()) << '\n';
        return !parsed.ok() && parsed.status().message() == message;
      };
      result = with({"--start-time=60"});
      Check(
          result.ok() && result->player_scan_output == "/tmp/report.yaml" && result->player_scan_interval_ms == 500 &&
              result->player_scan_frame_count == 2 && result->limit == 10000000000 && result->start == 60000000000 &&
              !result->player_scan_reference && !result->player_scan_playback_start && !result->calibration_only &&
              !result->materialize_selected_frames,
          "A player scan from a start time was lost");
      result = with({"--stitching-player-scan-reference=-00:00:03", "--stitching-player-scan-playback-start=00:00:10"});
      Check(
          result.ok() && result->player_scan_reference == "-00:00:03" &&
              result->player_scan_playback_start == "00:00:10",
          "The dialog's wrapped player scan was lost");
      // A number the launch does not give is left for the configuration.
      result = parse({"--stitching-player-scan-output=/tmp/report.yaml", "-t=300"});
      Check(
          result.ok() && !result->player_scan_interval_ms && !result->player_scan_frame_count,
          "A scan's missing interval or frame count was made up");
      for (const auto& bounds : std::vector<std::vector<std::string>>{
               {"--stitching-player-scan-interval-ms=100", "--stitching-player-scan-frame-count=16", "-t=1"},
               {"--stitching-player-scan-interval-ms=10000", "--stitching-player-scan-frame-count=2", "-t=300"}}) {
        auto edge = bounds;
        edge.insert(edge.begin(), "--stitching-player-scan-output=/tmp/report.yaml");
        Check(parse(edge).ok(), "A scan at the edge of its bounds was refused");
      }
      // The NVIDIA application's refusals, in its words.
      constexpr char invalid[] = "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300";
      for (const auto& extra : std::vector<std::vector<std::string>>{
               {"--stitching-calibration-only"},
               {"--force-reconfigure"},
               {"--clean"},
               {"--clean-from-control-points"},
               {"--clean-expected-invalidation-id=owner"},
               {"--stitch-frame-time=00:00:05"},
               {"-t=301"},
               {"-t=1.5"},
               {"--stitching-player-scan-interval-ms=99"},
               {"--stitching-player-scan-interval-ms=10001"},
               {"--stitching-player-scan-interval-ms=-500"},
               {"--stitching-player-scan-interval-ms=99999999999"},
               {"--stitching-player-scan-frame-count=1"},
               {"--stitching-player-scan-frame-count=17"},
               {"--stitching-player-scan-output="},
               {"--enable-sinks=RENDER", "--ui-preview-windows=program:11", "--ui-preview-active=program"}})
        Check(refused(with(extra), invalid), "An invalid player scan was accepted or refused in other words");
      Check(
          refused(
              parse({"--stitching-player-scan-output=/tmp/report.yaml", "--stitching-player-scan-frame-count=2"}),
              invalid),
          "A player scan without a search duration");
      constexpr char wrapped[] = "A wrapped player scan requires reference, Playback start and report path";
      Check(
          refused(with({"--stitching-player-scan-reference=00:00:05"}), wrapped) &&
              refused(with({"--stitching-player-scan-playback-start=00:00:05"}), wrapped) &&
              refused(
                  parse(
                      {"--stitching-player-scan-reference=00:00:05",
                       "--stitching-player-scan-playback-start=00:00:05",
                       "-t=10"}),
                  wrapped),
          "Half of a wrapped player scan");
      Check(
          refused(
              with({"--stitching-player-scan-reference=00:00:05", "--stitching-player-scan-playback-start=-00:00:05"}),
              "Player scan Playback start must be nonnegative") &&
              // Each with the other half a time, so that the half under test is what refuses the launch.
              refused(
                  with({"--stitching-player-scan-reference=soon", "--stitching-player-scan-playback-start=00:00:00"}),
                  "Expected HH:MM:SS or HH:MM:SS.mmm: soon") &&
              refused(
                  with({"--stitching-player-scan-reference=00:00:05", "--stitching-player-scan-playback-start=0"}),
                  "Expected HH:MM:SS or HH:MM:SS.mmm: 0"),
          "A wrapped player scan with a time it cannot have");
      // A scan has no output: the sinks its launch names are not looked at, as in the NVIDIA application.
      for (const char* sinks : {"--enable-sinks=RENDER", "--enable-sinks=FAKE,ENCODE_FILE"}) {
        result = parse({sinks, "--stitching-player-scan-output=/tmp/report.yaml", "-t=10"});
        Check(result.ok() && result->player_scan_output == "/tmp/report.yaml", "A scan was refused for its sinks");
      }
      // This runner's own: what cannot mean anything to a scan here.
      Check(
          refused(
              with({"--clip-end-time=00:00:20"}),
              "A player scan ends by its search duration: --clip-end-time does not apply") &&
              refused(
                  with({"--require-telemetry-replay"}),
                  "A player scan runs the detector itself: --require-telemetry-replay does not apply") &&
              refused(with({"--benchmark-stitching"}), "Benchmarks cannot run a player scan") &&
              refused(with({"--benchmark-detection"}), "Benchmarks cannot run a player scan") &&
              refused(
                  with({"--stitching-player-scan-interval-ms=half"}),
                  "--stitching-player-scan-interval-ms must be a whole number") &&
              refused(
                  with({"--stitching-player-scan-frame-count=2.5"}),
                  "--stitching-player-scan-frame-count must be a whole number") &&
              refused(
                  parse({"--stitching-player-scan-interval-ms=500", "-t=10"}),
                  "The player scan's interval and frame count require --stitching-player-scan-output") &&
              refused(
                  parse({"--stitching-player-scan-frame-count=2", "-t=10"}),
                  "The player scan's interval and frame count require --stitching-player-scan-output"),
          "A player scan this runner cannot run was accepted");
      // Materialization is a stitching-only launch under its owner.
      const std::vector<std::string> materialize{
          "--stitching-materialize-selected-frames",
          "--clean-expected-invalidation-id=owner",
          "--stitch-frame-time=00:00:05",
          "--start-time=00:00:10",
          "-t=1"};
      result = parse(materialize);
      Check(
          result.ok() && result->materialize_selected_frames && result->calibration_only &&
              result->expected_invalidation == "owner" && result->saved_stitch_time == "00:00:05" &&
              !result->player_scan_output,
          "Selected-frame materialization was lost");
      Check(
          refused(
              parse({"--stitching-materialize-selected-frames", "-t=1"}),
              "Frame materialization requires --clean-expected-invalidation-id"),
          "Materialization without its owner");
      for (const auto& extra : std::vector<std::vector<std::string>>{
               {"--stitching-calibration-with-ice-mask"},
               {"--stitching-player-scan-output=/tmp/report.yaml"},
               {"--force-reconfigure"},
               {"--clean"},
               {"--clean-from-control-points"},
               {"--show-scaled=0"},
               {"--enable-sinks=RENDER"},
               {"--enable-sinks=RENDER", "--show"},
               {"--enable-sinks=RENDER", "--ui-preview-windows=stitched:11", "--ui-preview-active=stitched"}}) {
        auto launch = materialize;
        launch.insert(launch.end(), extra.begin(), extra.end());
        Check(
            refused(parse(launch), "Frame materialization cannot run previews, publication, scans, masks or cleanup"),
            "Materialization beside what it cannot run");
      }
      // A materialization is a calibration-only launch, and a benchmark requires a saved calibration.
      // The launch has its owner, so that the benchmark is what refuses it.
      for (const char* benchmark : {"--benchmark-stitching", "--benchmark-detection"}) {
        auto launch = materialize;
        launch.emplace_back(benchmark);
        Check(refused(parse(launch), "Benchmarks require a saved calibration"), "Materialization beside a benchmark");
      }
    }
    Check(!hm::program::ParseAmdPipelineOptions({"hstream-cli", "--enable-sinks=FAKE"}).ok(), "Missing game accepted");
    // GLib's own help prints the usage and ends the process with 0. Without it --help is an option
    // nobody knows. The parse runs in a child, so that an exit from inside it is seen as one.
    const pid_t child = fork();
    Check(child >= 0, "Cannot fork the parse without help");
    if (child == 0) {
      const auto silent =
          hm::program::ParseAmdPipelineOptions({"hstream-cli", "-g", "game", "--clean", "--help"}, /*help=*/false);
      _exit(silent.ok() ? 1 : 17);
    }
    int status = 0;
    Check(
        waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 17,
        "A parse without help took --help or ended the process");
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
