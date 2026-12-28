#pragma once

#include <filesystem>
#include <optional>
#include <set>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a Program launch before the application claims its game: the launch as
// the AMD launcher would resolve it, read without writing anything.
//
// The launcher's own loader (program/ProgramLaunchConfig.h) is not read-only: it makes the account's first
// preferences, takes the game's configuration lock, which leaves a lock's file in a game that had none,
// and repairs and publishes the game's settings where a frame selection needs it. A launch that is refused
// must leave its game and its account as they were, so the start-up resolves with the loader's own public
// pieces instead, in the loader's order: the baseline, the account's settings as they stand, the game's
// settings read once and bounded with no lock, the structural file, the launch's options and its overlay,
// through hm::config::ResolveProgramConfiguration. For a game the launcher would play, the configuration
// is the one the loader resolves; amd_program_launch_test holds that on a copy of a game. One difference:
// in an account that has no preferences yet the loader's has the first-run file's `paths.output-root`,
// which nothing asked here reads.
//
// The reading says whether the one application plays the launch: Program of a saved, calibrated game,
// into the launcher's shared graph's stages. What would make the launcher calibrate first (a game with no
// rink mask, maps of another canvas, a mask of another time or of another rotation) is refused by name:
// the one application for AMD does not calibrate yet, and the application's configurator would drop a
// saved mask before an AMD side could refuse. So is a launch that replays a recording, one the launcher's
// admission refuses, one that asks for what the launcher's shared graph plays and the one application has
// not been shown to play yet (a camera framed by the rink map, the diagnostic drawings, a detector that
// passes frames by, a rotated stitched output), and one that needs the scoreboard's selector.
// docs/gpu-backend-one-application-plan.md, unit 25.
namespace hm::application::amd {

// A Program launch as the start-up resolved it.
struct ProgramLaunch {
  // The game's directory, as the application will name it.
  std::filesystem::path game;
  // The game's saved settings as they were read.
  YAML::Node saved;
  // The baseline with the account's settings over it: what a game's own preference stands on.
  YAML::Node lower;
  // What the launcher's loader resolves for the launch.
  hm::config::ProgramConfiguration configuration;
};

// Resolves a Program launch of the launcher's reading of the command line, writing nothing. An error
// where a layer cannot be read or the layers do not resolve, in the loader's words where it has them.
absl::StatusOr<ProgramLaunch> ResolveProgramLaunch(const hm::program::AmdPipelineOptions& options);

// Why the one application does not play a resolved Program launch, as the words of a refusal; nothing
// where it plays it. "calibrating: ..." where the launcher would calibrate first, with the reason; "a
// Program launch the AMD launcher refuses: ..." with the launcher's own words where the launcher would end
// the launch (a record of the maps that does not read, a rotation its settings do not resolve); the
// admission's sentence, under "what the AMD launcher's admission refuses: " or, for what only the one
// application does not play yet, under "what the one application does not play yet: "; a replay; the
// scoreboard's selector.
std::optional<std::string> ProgramLaunchNotPlayed(const ProgramLaunch& launch);

// Why a resolved launch of either playback line, the stitched panorama's or Program's, is not opened for its
// rotation of the stitched output; nothing where it is.
//
// The application's configurator, as on NVIDIA, takes a game's rink mask, stitched still and scoreboard
// corners for stale at a launch whose rotation is not the one they were saved for, by the saved output's
// name or by its own record of the rotation the last mask was made for, and drops them, with the settings
// still saying complete (Configurator::invalidate_rotation_dependent_cache_if_needed). The AMD launcher
// plays a stitched playback at any rotation and leaves the game as a playback leaves it, and for Program
// it makes the mask again under a calibration it reserves. Until the one application calibrates on AMD
// (unit 30), a launch the configurator would drop a game's saved output for is refused before the game is
// claimed, whichever layer names the rotation: an option, an overlay, the account's settings or the game's
// own (a playback line names none). "turning the stitched output: ..." with the launch's rotation and what the game
// holds against it; where the launcher itself ends a launch for its rotation (a key of the stitcher's own that names
// another angle), "a launch the AMD launcher refuses: ..." with the launcher's words.
//
// The readers are the launcher's: ResolveCalibrationRotation for the launch's angle, which is the angle the
// configurator resolves, and MaskRotationRecordIsStale and SavedOutputIsOfAnotherRotation for the two
// halves of the configurator's rule. The configurator keeps a saved output of another rotation in two
// cases this does not tell apart: while a rotation of a running game is authorized, and an output of the
// six digits its stitcher is given for an angle of more. Both are refused here.
std::optional<std::string> LaunchTurnsTheSavedOutput(const ProgramLaunch& launch);

// Why the one application does not write the archives of a resolved Program launch it plays, as the words
// of a refusal; nothing where it writes them (unit 26). `sinks` are the line's, by the names its option takes.
//
// The rink map on an archive: the launcher draws it in each archive's output, and no output of the one
// application has been given the map; settings of it that do not resolve are refused in the resolver's
// words.
//
// The launcher's own bitrate, `runtime.amd.output.bitrate_kbps`, where the launcher would write an archive
// of the line at it: a layer above the baseline names the key, the line has the Program archive or the 4K
// copy, and no bitrate of that archive's sink outranks the key (for the Program archive the canonical
// `video_out.bit_rate` stands in the sink's place where it outranks both). The one application's archives
// take their sink's bitrate, as NVIDIA's do, and read that key nowhere, so the line would be written at
// another bitrate without a word. A line on which the launcher would not use the key is not refused for it.
//
// A container or a profile that a layer above the baseline names for the sink of one of the line's
// archives and that the AMD outputs do not write: a container other than MP4, and a profile other than
// Main 10 for an HEVC archive or High for an H.264 one. The launcher refuses both by the key's rank and asks
// no profile of its mobile copy, and neither does this. The stitched archive is HEVC; the Program archive
// and the 4K copy are H.264 where their sink names it, HEVC otherwise, and either where the launch prefers
// H.264 (`video_out.prefer_h264`), which the configurator settles on the device. The structural file's own
// values of the two fields are no layer's: the outputs write MP4, Main 10 and High whatever they are.
std::optional<std::string> ProgramArchivesNotWritten(const ProgramLaunch& launch, const std::set<std::string>& sinks);

} // namespace hm::application::amd
