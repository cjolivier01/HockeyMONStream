#include "AmdPipelineOptions.h"
#include "PlayerFrameScanTiming.h"
#include "hstream/src/libs/common/OutputLabel.h"

#include <glib.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include "hstream/src/libs/common/utils.h"

namespace hm::program {
namespace {
struct RawOptions {
  gchar *game{}, *sources{}, *sinks{}, *start{}, *limit{}, *clip_end{}, *preview_windows{}, *preview_active{};
  gchar *output_label{}, *stitch_time{}, *invalidation{}, *settings_overlay{}, *rotation{};
  // The scan's two numbers are read as text, like the screen's below.
  gchar *scan_output{}, *scan_reference{}, *scan_playback{}, *scan_interval{}, *scan_count{};
  gboolean materialize{false};
  gchar **applications{}, **options{};
  gboolean realtime{false}, show{false}, benchmark_stitching{false}, benchmark_detection{false};
  gboolean require_telemetry_replay{false}, calibration_only{false}, calibration_with_mask{false},
      force_reconfigure{false};
  gboolean clean{false}, clean_from_points{false};
  gdouble show_scale{-1};
  gboolean progress_ui{false}, progress_graph{false}, progress_no_graph{false}, progress_no_capture{false};
  // Read as text, so that a number the launch did not give is a null pointer
  // and no value of the option's own can be mistaken for one.
  gchar* progress_lines{};
  gchar* progress_alias_lines{};
  gchar* progress_refresh_ms{};
  gchar* progress_start_threshold{};
  gint64 window{};
  ~RawOptions() {
    for (auto* value :
         {output_label,
          game,
          sources,
          sinks,
          start,
          limit,
          clip_end,
          preview_windows,
          preview_active,
          stitch_time,
          invalidation,
          settings_overlay,
          rotation,
          scan_output,
          scan_reference,
          scan_playback,
          scan_interval,
          scan_count,
          progress_lines,
          progress_alias_lines,
          progress_refresh_ms,
          progress_start_threshold})
      g_free(value);
    g_strfreev(applications);
    g_strfreev(options);
  }
};
void Require(bool ok, const std::string& detail) {
  if (!ok)
    throw std::invalid_argument(detail);
}
uint64_t Time(const char* text) {
  const auto time = hhmmss_to_nanoseconds(text);
  Require(time <= uint64_t(INT64_MAX), "Time exceeds the signed video clock");
  return time;
}
uint64_t NearestTime(const char* text) {
  return hhmmss_to_nearest_nanoseconds(text);
}
} // namespace
absl::StatusOr<AmdPipelineOptions> ParseAmdPipelineOptions(
    std::vector<std::string> arguments,
    bool help,
    bool shared_application) {
  try {
    Require(!arguments.empty(), "Missing executable name");
    std::vector<char*> pointers;
    for (auto& argument : arguments) {
      if (argument.rfind("-t=", 0) == 0)
        argument = "--time-limit=" + argument.substr(3);
      pointers.push_back(argument.data());
    }
    pointers.push_back(nullptr);
    auto* argv = pointers.data();
    int argc = arguments.size();
    RawOptions raw;
    GOptionEntry entries[] = {
        {"benchmark-stitching",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.benchmark_stitching,
         "Measure saved VA/HIP stitching throughput",
         nullptr},
        {"benchmark-detection",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.benchmark_detection,
         "Measure the detector on stitched frames: VA pairs, the saved HIP stitcher and MIGraphX detection",
         nullptr},
        {"output-label", 0, 0, G_OPTION_ARG_STRING, &raw.output_label, "Optional output artifact label", "LABEL"},
        {"label", 0, 0, G_OPTION_ARG_STRING, &raw.output_label, "Alias for --output-label", "LABEL"},
        {"game-id", 'g', 0, G_OPTION_ARG_STRING, &raw.game, "Saved calibrated game", "ID"},
        {"cfg-file", 'c', 0, G_OPTION_ARG_FILENAME_ARRAY, &raw.applications, "One application YAML", "FILE"},
        {"enable-sources", 0, 0, G_OPTION_ARG_STRING, &raw.sources, "Saved camera chapters", "URI-MULTIPLE"},
        {"enable-sinks",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.sinks,
         "Program outputs",
         "FAKE,RENDER,ENCODE_FILE,ENCODE_PROGRAM_4K_FILE,ENCODE_PROGRAM_MOBILE_FILE,ENCODE_STITCHED_FILE"},
        {"options", 'o', 0, G_OPTION_ARG_STRING_ARRAY, &raw.options, "Configuration overrides", "KEY=VALUE,..."},
        {"require-telemetry-replay",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.require_telemetry_replay,
         "Require historical observation replacement support",
         nullptr},
        {"settings-overlay",
         0,
         0,
         G_OPTION_ARG_FILENAME,
         &raw.settings_overlay,
         "Apply a run-only root YAML mapping",
         "FILE"},
        {"start-time", 's', 0, G_OPTION_ARG_STRING, &raw.start, "Synchronized start time", "SECONDS|HH:MM:SS"},
        {"clip-end-time", 0, 0, G_OPTION_ARG_STRING, &raw.clip_end, "Stop at this source time", "SECONDS|HH:MM:SS"},
        {"time-limit", 't', 0, G_OPTION_ARG_STRING, &raw.limit, "Completed video duration", "SECONDS|HH:MM:SS"},
        {"render-realtime", 0, 0, G_OPTION_ARG_NONE, &raw.realtime, "Pace preview to source time", nullptr},
        {"render-window-id", 0, 0, G_OPTION_ARG_INT64, &raw.window, "Native preview window", "XID"},
        {"stitch-frame-time", 0, 0, G_OPTION_ARG_STRING, &raw.stitch_time, "Saved calibration reference", "TIME"},
        {"stitch-rotate-degrees",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.rotation,
         "Rotate the stitched panorama about its center after stitching",
         "DEGREES"},
        {"clean", 0, 0, G_OPTION_ARG_NONE, &raw.clean, "Clean stitching artifacts and exit", nullptr},
        {"clean-from-control-points",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.clean_from_points,
         "Clean stitching artifacts while keeping synchronized inputs",
         nullptr},
        {"clean-expected-invalidation-id",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.invalidation,
         "Expected saved calibration revision",
         "ID"},
        {"ui-preview-windows",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.preview_windows,
         "Desktop preview windows",
         "CHANNEL:XID,..."},
        {"ui-preview-active",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.preview_active,
         "Initial desktop preview",
         "CHANNEL|none"},
        {"stitching-calibration-only",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.calibration_only,
         "Calibrate and play the stitched panorama",
         nullptr},
        {"stitching-calibration-with-ice-mask",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.calibration_with_mask,
         "Prepare the rink mask in stitching-only mode",
         nullptr},
        {"stitching-materialize-selected-frames",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.materialize,
         "Capture and verify a frozen selected-frame bundle without solving calibration",
         nullptr},
        {"stitching-player-scan-output",
         0,
         0,
         G_OPTION_ARG_FILENAME,
         &raw.scan_output,
         "Analyze rink-filtered people and write a frame-selection report",
         "PATH"},
        {"stitching-player-scan-reference",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.scan_reference,
         "Signed calibration reference for a bounded player scan that wraps at EOS",
         "TIME"},
        {"stitching-player-scan-playback-start",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.scan_playback,
         "Frozen Playback start to resume at after the player scan reaches EOS",
         "TIME"},
        {"stitching-player-scan-interval-ms",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.scan_interval,
         "Player scan sample cadence in milliseconds",
         "MS"},
        {"stitching-player-scan-frame-count",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.scan_count,
         "Number of reference pairs to select, including the anchor",
         "COUNT"},
        {"force-reconfigure", 'f', 0, G_OPTION_ARG_NONE, &raw.force_reconfigure, "Force reconfiguration", nullptr},
        {"show-scaled", 0, 0, G_OPTION_ARG_DOUBLE, &raw.show_scale, "Scale the external stitched preview", "RATIO"},
        {"show", 0, 0, G_OPTION_ARG_NONE, &raw.show, "Show the selected render output", nullptr},
        {"progress-ui",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.progress_ui,
         "Full-screen terminal progress: a status table, a progress bar, the run's output and its graph",
         nullptr},
        {"progress-bar-lines", 0, 0, G_OPTION_ARG_STRING, &raw.progress_lines, "Lines of output in --progress-ui", "N"},
        {"progress-ui-lines",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.progress_alias_lines,
         "The same as --progress-bar-lines",
         "N"},
        {"progress-ui-refresh-ms",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.progress_refresh_ms,
         "Least time between two drawings of --progress-ui",
         "MS"},
        {"progress-ui-start-threshold",
         0,
         0,
         G_OPTION_ARG_STRING,
         &raw.progress_start_threshold,
         "Progress updates to wait for before --progress-ui draws",
         "N"},
        {"progress-ui-graph", 0, 0, G_OPTION_ARG_NONE, &raw.progress_graph, "Show the graph in --progress-ui", nullptr},
        {"progress-ui-no-graph",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.progress_no_graph,
         "Hide the graph in --progress-ui",
         nullptr},
        {"progress-ui-no-capture",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.progress_no_capture,
         "Leave the run's output out of --progress-ui",
         nullptr},
        {nullptr}};
    auto* context = g_option_context_new("— native AMD Program playback");
    g_option_context_add_main_entries(context, entries, nullptr);
    // Only the shared graph has the batch repeater. Classify its benchmark as
    // stitched playback for AMD admission, before the application parses it.
    gboolean repeat_batch = FALSE;
    GOptionEntry shared[] = {
        {"benchmark-stitching-only", 0, 0, G_OPTION_ARG_NONE, &repeat_batch, "Repeat a camera pair", nullptr},
        {nullptr}};
    if (shared_application)
      g_option_context_add_main_entries(context, shared, nullptr);
    g_option_context_set_help_enabled(context, help);
    GError* error{};
    const bool parsed = g_option_context_parse(context, &argc, &argv, &error);
    const std::string detail = error ? error->message : "";
    g_clear_error(&error);
    g_option_context_free(context);
    Require(parsed && argc == 1, detail.empty() ? "Unexpected positional argument" : detail);
    if (repeat_batch)
      Require(
          !raw.calibration_only && !raw.calibration_with_mask && !raw.materialize && !raw.force_reconfigure,
          "The stitching benchmark requires ordinary playback of a saved calibration");
    // Both modes use the stitched playback graph.
    if (raw.materialize || repeat_batch)
      raw.calibration_only = TRUE;
    const bool clean_only = raw.clean || raw.clean_from_points;
    if (clean_only)
      Require(raw.game && *raw.game, "--game-id is required");
    else
      Require(raw.game && *raw.game && raw.sinks && *raw.sinks, "Program requires --game-id and --enable-sinks");
    Require(
        clean_only || !raw.applications || !raw.applications[1],
        "AMD Program accepts one application YAML; two-stage calibration is not supported");
    Require(
        !raw.sources || std::string(raw.sources) == "URI-MULTIPLE", "AMD Program requires URI-MULTIPLE saved cameras");
    Require(raw.window >= 0 && uint64_t(raw.window) <= UINTPTR_MAX, "Invalid native window ID");
    AmdPipelineOptions result;
    result.game = raw.game;
    if (clean_only) {
      result.clean = raw.clean ? AmdCleanMode::kAll : AmdCleanMode::kControlPoints;
      Require(
          !repeat_batch && !raw.benchmark_stitching && !raw.benchmark_detection,
          "Benchmarks cannot clean stitching artifacts");
    }
    Require(!raw.benchmark_stitching || !raw.benchmark_detection, "Select one benchmark");
    result.calibration_only = raw.calibration_only;
    result.calibration_with_mask = raw.calibration_with_mask;
    result.force_reconfigure = raw.force_reconfigure;
    Require(
        !raw.calibration_with_mask || raw.calibration_only,
        "--stitching-calibration-with-ice-mask requires --stitching-calibration-only");
    Require(
        !(raw.calibration_only || raw.force_reconfigure) || !(raw.benchmark_stitching || raw.benchmark_detection),
        "Benchmarks require a saved calibration");
    // A benchmark measures the default runner's stitch stage, which does not rotate.
    Require(
        !raw.rotation || !(raw.benchmark_stitching || raw.benchmark_detection),
        "Benchmarks measure the unrotated stitch and take no --stitch-rotate-degrees");
    if (raw.show_scale != -1) {
      Require(
          std::isfinite(raw.show_scale) && raw.show_scale >= 0 && raw.calibration_only,
          "--show-scaled requires a nonnegative stitched-preview scale in calibration-only mode");
      result.show_scale = raw.show_scale;
    }
    result.benchmark_stitching = raw.benchmark_stitching;
    result.benchmark_detection = raw.benchmark_detection;
    result.require_telemetry_replay = raw.require_telemetry_replay;
    if (raw.settings_overlay)
      result.settings_overlay = raw.settings_overlay;
    if (raw.stitch_time) {
      Require(*raw.stitch_time, "Empty saved calibration reference");
      result.saved_stitch_time = raw.stitch_time;
    }
    if (raw.invalidation) {
      Require(*raw.invalidation, "Empty saved calibration revision");
      result.expected_invalidation = raw.invalidation;
    }
    if (raw.applications) {
      for (auto** app = raw.applications; *app; ++app) {
        Require(**app, "Empty application YAML path");
        result.applications.emplace_back(*app);
      }
    }
    if (raw.options)
      for (auto** option = raw.options; *option; ++option)
        result.options.emplace_back(*option);
    if (raw.output_label)
      result.options.emplace_back("output.label=" + hm::output_label::Normalize(raw.output_label));
    if (raw.rotation) {
      // The NVIDIA application's reading of the number, and the two settings
      // it makes of it, after every --options group and printed as it prints
      // them.
      errno = 0;
      char* end = nullptr;
      const double degrees = std::strtod(raw.rotation, &end);
      bool read = *raw.rotation && end != raw.rotation && errno != ERANGE && std::isfinite(degrees);
      while (read && *end && std::isspace(static_cast<unsigned char>(*end)))
        ++end;
      Require(read && !*end, std::string("Invalid --stitch-rotate-degrees value: ") + raw.rotation);
      const auto text = std::to_string(degrees);
      result.options.emplace_back(
          "stitching.post_stitch_rotate_degrees=" + text + ",pipeline.hmstitcher.post-stitch-rotate-degrees=" + text);
    }
    const std::string sinks = raw.sinks ? raw.sinks : "";
    Require(!raw.sinks || (!sinks.empty() && sinks.back() != ','), "Empty Program sink");
    std::istringstream names(sinks);
    for (std::string name; std::getline(names, name, ',');) {
      Require(
          name == "FAKE" || name == "RENDER" || name == "ENCODE_FILE" || name == "ENCODE_PROGRAM_4K_FILE" ||
              name == "ENCODE_PROGRAM_MOBILE_FILE" || name == "ENCODE_STITCHED_FILE",
          "Unsupported AMD Program sink: " + name);
      Require(result.sinks.insert(name).second, "Duplicate Program sink: " + name);
    }
    Require(
        (!raw.show && !raw.window && !raw.realtime && !raw.preview_windows && !raw.preview_active) ||
            result.sinks.count("RENDER"),
        "Preview options require the RENDER sink");
    if (raw.calibration_only)
      Require(
          std::all_of(
              result.sinks.begin(),
              result.sinks.end(),
              [](const auto& sink) { return sink == "RENDER" || sink == "FAKE"; }),
          "Stitched calibration playback supports the RENDER and FAKE sinks");
    if (raw.preview_windows || raw.preview_active) {
      Require(
          raw.preview_windows && *raw.preview_windows && raw.preview_active && *raw.preview_active,
          "Desktop preview requires both windows and an initial channel");
      Require(!raw.window, "Desktop preview windows cannot accompany --render-window-id");
      Require(std::string(raw.preview_windows).back() != ',', "Empty desktop preview target");
      std::set<uintptr_t> ids;
      std::istringstream windows(raw.preview_windows);
      for (std::string part; std::getline(windows, part, ',');) {
        const auto colon = part.find(':');
        Require(colon != std::string::npos, "Preview target must be CHANNEL:XID");
        const auto channel = part.substr(0, colon), id = part.substr(colon + 1);
        Require(
            channel == "program" || channel == "stitched" || channel == "source0" || channel == "source1" ||
                channel == "source2",
            "Unknown AMD desktop preview channel");
        uintptr_t window = 0;
        const auto parsed = std::from_chars(id.data(), id.data() + id.size(), window);
        Require(parsed.ec == std::errc{} && parsed.ptr == id.data() + id.size() && window, "Invalid desktop window ID");
        Require(
            result.preview_windows.emplace(channel, window).second && ids.insert(window).second,
            "Duplicate desktop preview target");
      }
      const char* required = raw.calibration_only ? "stitched" : "program";
      Require(
          result.preview_windows.count(required), std::string("Desktop preview requires a ") + required + " window");
      result.preview_active = raw.preview_active;
      Require(
          result.preview_active == "none" || result.preview_windows.count(result.preview_active),
          "Initial preview channel must have a window");
    }
    if (raw.start) {
      result.start = Time(raw.start);
      result.start_nearest = NearestTime(raw.start);
    }
    if (raw.clip_end) {
      result.clip_end = Time(raw.clip_end);
      result.clip_end_nearest = NearestTime(raw.clip_end);
      Require(*result.clip_end > 0, "--clip-end-time must be positive");
    }
    if (raw.limit) {
      result.limit = Time(raw.limit);
      result.limit_nearest = NearestTime(raw.limit);
      Require(*result.limit > 0, "Time limit must be positive");
    }
    result.realtime = raw.realtime;
    result.window = raw.window;
    // The player frame scan and the selected-frame materialization of
    // Stitching Experiments. Their refusals are the NVIDIA application's, in
    // its words. Neither has an output. A scan uses none of the sinks its
    // launch names, as in that application. A materialization runs through
    // calibration, where this runner takes RENDER for a preview, so it takes
    // FAKE alone. A scan refuses what cannot mean anything to it here: a clip
    // end, and required telemetry reuse.
    const bool scan = raw.scan_output != nullptr;
    if (raw.materialize) {
      Require(
          !raw.calibration_with_mask && !scan && !raw.force_reconfigure && !clean_only && !raw.preview_windows &&
              !raw.show && raw.show_scale == -1 && result.sinks == std::set<std::string>{"FAKE"},
          "Frame materialization cannot run previews, publication, scans, masks or cleanup");
      Require(
          result.expected_invalidation.has_value(), "Frame materialization requires --clean-expected-invalidation-id");
      result.materialize_selected_frames = true;
    }
    if (raw.scan_reference || raw.scan_playback) {
      Require(
          scan && raw.scan_reference && raw.scan_playback,
          "A wrapped player scan requires reference, Playback start and report path");
      (void)hm::stitch_frame_time_to_nanoseconds(raw.scan_reference);
      Require(
          hm::stitch_frame_time_to_nanoseconds(raw.scan_playback) >= 0,
          "Player scan Playback start must be nonnegative");
      result.player_scan_reference = raw.scan_reference;
      result.player_scan_playback_start = raw.scan_playback;
    }
    Require(
        scan || (!raw.scan_interval && !raw.scan_count),
        "The player scan's interval and frame count require --stitching-player-scan-output");
    if (scan) {
      const auto whole = [](const gchar* text, const char* option) {
        std::optional<int> given;
        if (!text)
          return given;
        const std::string_view said(text);
        int value = 0;
        const auto read = std::from_chars(said.data(), said.data() + said.size(), value);
        // A number too large for an int is out of every range the scan has.
        Require(
            read.ec == std::errc::result_out_of_range ||
                (read.ec == std::errc{} && read.ptr == said.data() + said.size()),
            std::string(option) + " must be a whole number");
        given = read.ec == std::errc{} ? value : std::numeric_limits<int>::max();
        return given;
      };
      result.player_scan_interval_ms = whole(raw.scan_interval, "--stitching-player-scan-interval-ms");
      result.player_scan_frame_count = whole(raw.scan_count, "--stitching-player-scan-frame-count");
      constexpr uint64_t second = 1000000000;
      // The NVIDIA application takes its time limit in whole seconds.
      Require(
          *raw.scan_output && !raw.calibration_only && !raw.force_reconfigure && !clean_only && !raw.invalidation &&
              !raw.stitch_time && !raw.preview_windows && result.limit && *result.limit % second == 0 &&
              hm::pipeline::PlayerFrameScanArgumentsInRange(
                  static_cast<int64_t>(*result.limit / second),
                  result.player_scan_interval_ms,
                  result.player_scan_frame_count),
          "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300");
      Require(!result.clip_end, "A player scan ends by its search duration: --clip-end-time does not apply");
      Require(
          !raw.require_telemetry_replay,
          "A player scan runs the detector itself: --require-telemetry-replay does not apply");
      Require(!raw.benchmark_stitching && !raw.benchmark_detection, "Benchmarks cannot run a player scan");
      result.player_scan_output = raw.scan_output;
    }
    // The screen's options mean something only with the screen. Each number is
    // read from its own text, so an option that was not given is a null
    // pointer and no value can stand in for one.
    const auto number = [](const gchar* text, const char* option, int least) {
      std::optional<int> given;
      if (!text)
        return given;
      const std::string_view said(text);
      long long value = 0;
      const auto read = std::from_chars(said.data(), said.data() + said.size(), value);
      const std::string range = std::string(option) + " must be at least " + std::to_string(least) + " and at most " +
          std::to_string(std::numeric_limits<int>::max());
      Require(read.ec != std::errc::result_out_of_range, range);
      Require(
          read.ec == std::errc{} && read.ptr == said.data() + said.size(),
          std::string(option) + " must be a whole number, in ten");
      Require(value >= least && value <= std::numeric_limits<int>::max(), range);
      given = static_cast<int>(value);
      return given;
    };
    const bool said_of_screen = raw.progress_graph || raw.progress_no_graph || raw.progress_no_capture ||
        raw.progress_lines || raw.progress_alias_lines || raw.progress_refresh_ms || raw.progress_start_threshold;
    Require(raw.progress_ui || !said_of_screen, "The --progress-ui options require --progress-ui");
    Require(
        !raw.progress_lines || !raw.progress_alias_lines,
        "--progress-bar-lines and --progress-ui-lines are one option; give one");
    const auto lines = raw.progress_lines ? number(raw.progress_lines, "--progress-bar-lines", 1)
                                          : number(raw.progress_alias_lines, "--progress-ui-lines", 1);
    const auto refresh = number(raw.progress_refresh_ms, "--progress-ui-refresh-ms", 1);
    const auto threshold = number(raw.progress_start_threshold, "--progress-ui-start-threshold", 0);
    Require(!raw.progress_graph || !raw.progress_no_graph, "--progress-ui-graph and --progress-ui-no-graph disagree");
    result.progress_ui = raw.progress_ui;
    result.progress_graph = !raw.progress_no_graph;
    result.progress_capture = !raw.progress_no_capture;
    result.progress_lines = lines;
    result.progress_refresh_ms = refresh;
    result.progress_start_threshold = threshold;
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace hm::program
