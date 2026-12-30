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
  // The same three times read to the nearest nanosecond, where the ones above are cut at it. A run's lengths
  // come from these: its time limit, and its clip end less its start.
  std::optional<uint64_t> start_nearest, limit_nearest, clip_end_nearest;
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
  // The player frame scan of Stitching Experiments: where its report goes.
  // With it the launch samples a completed baseline through the detector and
  // the saved rink mask, and writes nothing but that report.
  std::optional<std::string> player_scan_output;
  // A scan that starts at a signed calibration reference and wraps to Playback
  // start at the recording's end. Both or neither.
  std::optional<std::string> player_scan_reference, player_scan_playback_start;
  // The scan's sampling interval and the pairs it selects. A value the launch
  // did not give is the configuration's.
  std::optional<int> player_scan_interval_ms, player_scan_frame_count;
  // Capture and verify the frozen selected frames of a pending calibration
  // without solving it. Sets calibration_only.
  bool materialize_selected_frames = false;
  // The terminal progress screen, `--progress-ui`, and what a launch said of
  // it. A number that was not given is the screen's own.
  bool progress_ui = false, progress_graph = true, progress_capture = true;
  std::optional<int> progress_lines, progress_refresh_ms, progress_start_threshold;
};
// Includes argv[0]. Parse and reject unsupported modes before opening a game,
// loading GPU libraries or modifying output files. --help uses GLib's help, which
// prints and exits; without `help` it is an unknown option and nothing is printed.
absl::StatusOr<AmdPipelineOptions> ParseAmdPipelineOptions(
    std::vector<std::string> arguments,
    bool help = true,
    bool shared_application = false);
} // namespace hm::program
