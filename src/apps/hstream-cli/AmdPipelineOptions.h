#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

namespace hm::program {
enum class AmdCleanMode { kNone, kAll, kControlPoints };
struct AmdPipelineOptions {
  std::string game, settings_overlay;
  std::vector<std::string> applications;
  AmdCleanMode clean = AmdCleanMode::kNone;
  std::vector<std::string> options;
  std::set<std::string> sinks;
  std::optional<uint64_t> start, limit, clip_end;
  // The start and the clip end as they were written, for the clip's exact length.
  std::string start_text, clip_end_text;
  bool realtime;
  bool calibration_only = false, calibration_with_mask = false, force_reconfigure = false;
  std::optional<double> show_scale;
  bool benchmark_stitching = false;
  bool benchmark_detection = false;
  bool require_telemetry_replay = false;
  uintptr_t window;
  std::map<std::string, uintptr_t> preview_windows;
  std::string preview_active;
  std::optional<std::string> saved_stitch_time, expected_invalidation;
  // The terminal progress screen, `--progress-ui`, and what a launch said of
  // it. A number that was not given is the screen's own.
  bool progress_ui = false, progress_graph = true, progress_capture = true;
  std::optional<int> progress_lines, progress_refresh_ms, progress_start_threshold;
};
// Includes argv[0]. Parse and reject unsupported modes before opening a game,
// loading GPU libraries or modifying output files. --help uses GLib's help, which
// prints and exits; without `help` it is an unknown option and nothing is printed.
absl::StatusOr<AmdPipelineOptions> ParseAmdPipelineOptions(std::vector<std::string> arguments, bool help = true);
} // namespace hm::program
