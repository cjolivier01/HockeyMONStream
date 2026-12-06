#include "AmdPipelineOptions.h"
#include "hstream/src/libs/common/OutputLabel.h"

#include <glib.h>

#include <charconv>
#include <sstream>
#include <stdexcept>

#include "hstream/src/libs/common/utils.h"

namespace hm::program {
namespace {
struct RawOptions {
  gchar *game{}, *sources{}, *sinks{}, *start{}, *limit{}, *clip_end{}, *preview_windows{}, *preview_active{};
  gchar *output_label{}, *stitch_time{}, *invalidation{}, *settings_overlay{};
  gchar **applications{}, **options{};
  gboolean realtime{false}, show{false};
  gboolean progress_ui{false}, progress_graph{false}, progress_no_graph{false}, progress_no_capture{false};
  // A number the launch did not give stays at this value, which none of them can be.
  gint progress_lines{G_MININT}, progress_alias_lines{G_MININT}, progress_refresh_ms{G_MININT};
  gint progress_start_threshold{G_MININT};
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
          settings_overlay})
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
} // namespace
absl::StatusOr<AmdPipelineOptions> ParseAmdPipelineOptions(std::vector<std::string> arguments) {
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
        {"show", 0, 0, G_OPTION_ARG_NONE, &raw.show, "Show the selected render output", nullptr},
        {"progress-ui",
         0,
         0,
         G_OPTION_ARG_NONE,
         &raw.progress_ui,
         "Full-screen terminal progress: a status table, a progress bar, the run's output and its graph",
         nullptr},
        {"progress-bar-lines", 0, 0, G_OPTION_ARG_INT, &raw.progress_lines, "Lines of output in --progress-ui", "N"},
        {"progress-ui-lines",
         0,
         0,
         G_OPTION_ARG_INT,
         &raw.progress_alias_lines,
         "The same as --progress-bar-lines",
         "N"},
        {"progress-ui-refresh-ms",
         0,
         0,
         G_OPTION_ARG_INT,
         &raw.progress_refresh_ms,
         "Least time between two drawings of --progress-ui",
         "MS"},
        {"progress-ui-start-threshold",
         0,
         0,
         G_OPTION_ARG_INT,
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
    GError* error{};
    const bool parsed = g_option_context_parse(context, &argc, &argv, &error);
    const std::string detail = error ? error->message : "";
    g_clear_error(&error);
    g_option_context_free(context);
    Require(parsed && argc == 1, detail.empty() ? "Unexpected positional argument" : detail);
    Require(raw.game && *raw.game && raw.sinks && *raw.sinks, "Program requires --game-id and --enable-sinks");
    Require(
        !raw.applications || !raw.applications[1],
        "AMD Program accepts one application YAML; two-stage calibration is not supported");
    Require(
        !raw.sources || std::string(raw.sources) == "URI-MULTIPLE", "AMD Program requires URI-MULTIPLE saved cameras");
    Require(raw.window >= 0 && uint64_t(raw.window) <= UINTPTR_MAX, "Invalid native window ID");
    AmdPipelineOptions result;
    result.game = raw.game;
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
      Require(*raw.applications[0], "Empty application YAML path");
      result.application = raw.applications[0];
    }
    if (raw.options)
      for (auto** option = raw.options; *option; ++option)
        result.options.emplace_back(*option);
    if (raw.output_label)
      result.options.emplace_back("output.label=" + hm::output_label::Normalize(raw.output_label));
    std::istringstream names(raw.sinks);
    Require(std::string(raw.sinks).back() != ',', "Empty Program sink");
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
      Require(result.preview_windows.count("program"), "AMD desktop preview requires a Program window");
      result.preview_active = raw.preview_active;
      Require(
          result.preview_active == "none" || result.preview_windows.count(result.preview_active),
          "Initial preview channel must have a window");
    }
    if (raw.start)
      result.start = Time(raw.start);
    if (raw.clip_end) {
      result.clip_end = Time(raw.clip_end);
      Require(*result.clip_end > 0, "--clip-end-time must be positive");
    }
    if (raw.limit) {
      result.limit = Time(raw.limit);
      Require(*result.limit > 0, "Time limit must be positive");
    }
    result.realtime = raw.realtime;
    result.window = raw.window;
    // The screen's options mean something only with the screen.
    constexpr gint kNotGiven = G_MININT;
    const bool said_of_screen = raw.progress_graph || raw.progress_no_graph || raw.progress_no_capture ||
        raw.progress_lines != kNotGiven || raw.progress_alias_lines != kNotGiven ||
        raw.progress_refresh_ms != kNotGiven || raw.progress_start_threshold != kNotGiven;
    Require(raw.progress_ui || !said_of_screen, "The --progress-ui options require --progress-ui");
    Require(
        raw.progress_lines == kNotGiven || raw.progress_alias_lines == kNotGiven,
        "--progress-bar-lines and --progress-ui-lines are one option; give one");
    const gint lines = raw.progress_lines != kNotGiven ? raw.progress_lines : raw.progress_alias_lines;
    Require(lines == kNotGiven || lines >= 1, "--progress-bar-lines must be at least 1");
    Require(
        raw.progress_refresh_ms == kNotGiven || raw.progress_refresh_ms >= 1,
        "--progress-ui-refresh-ms must be at least 1");
    Require(
        raw.progress_start_threshold == kNotGiven || raw.progress_start_threshold >= 0,
        "--progress-ui-start-threshold must not be negative");
    Require(!raw.progress_graph || !raw.progress_no_graph, "--progress-ui-graph and --progress-ui-no-graph disagree");
    result.progress_ui = raw.progress_ui;
    result.progress_graph = !raw.progress_no_graph;
    result.progress_capture = !raw.progress_no_capture;
    if (lines != kNotGiven)
      result.progress_lines = lines;
    if (raw.progress_refresh_ms != kNotGiven)
      result.progress_refresh_ms = raw.progress_refresh_ms;
    if (raw.progress_start_threshold != kNotGiven)
      result.progress_start_threshold = raw.progress_start_threshold;
    return result;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
}
} // namespace hm::program
