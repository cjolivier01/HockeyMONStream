#pragma once

#include <filesystem>
#include <string>

#include "hstream/src/libs/common/ConfigLayers.h"

namespace hm::program {
struct ProgramTelemetryConfig {
  // The working directory of the DriveGPT database the play tracker writes.
  // Empty: the run records nothing.
  std::filesystem::path directory;
  // The game's name the database carries and is named by. Empty: the play
  // tracker names it after the directory.
  std::string game_id;
};

enum class TelemetryLaunch { Standalone, Desktop, Managed };

// Whether a Program run records telemetry, and where, as the NVIDIA
// application decides it from these settings. That application also lets a
// typed `plugin-private-config` replace the private properties; a runner that
// records refuses that setting at admission, so it is not read here.
//
// A direct run records when `pipeline.ds-playtracker.private-properties` names
// a directory with `telemetry-db-dir` (or its alias `telemetry-csv-dir`), and
// takes `telemetry-game-id` from the same place. A desktop launch with no
// manifest can explicitly disable a saved directory with its live checkbox.
//
// A managed run reads `telemetry.enabled`, which its effective configuration
// must hold, then `hstream_ui.job.capture_telemetry` where a launch or the
// saved job sets it; a job choice that is there must be a boolean. Its
// directory is the named one, else `managed_work`, else
// `<output root>/<game_id>`; one inside the game is mapped into the game's
// `_hockeymon/work` unless it is already under `_hockeymon`. Its database
// always carries `game_id`.
//
// In either run a directory set to null is unset. The NVIDIA application takes
// the null's text as the name: `null` where its job resolver reads it, for a
// managed run or an encode job, and `~` in a direct run.
absl::StatusOr<ProgramTelemetryConfig> ResolveProgramTelemetryConfig(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    const std::string& game_id,
    TelemetryLaunch launch,
    const std::filesystem::path& managed_work);
} // namespace hm::program
