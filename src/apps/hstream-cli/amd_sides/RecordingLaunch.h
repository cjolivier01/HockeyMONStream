#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/program/ProgramTelemetryConfig.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of a Program launch that has to do with a recording, before the application
// claims its game: a recording the launch replays, a camera planned over one, what the launch records
// itself, a managed run for the telemetry alone, and the structural file a line may name. Each is a
// function here, asked by the start-up (Startup.cpp) or by its reading of a Program launch
// (ProgramLaunch.cpp) on the launch as the AMD launcher would resolve it, and none writes anything.
//
// The rule is the start-up's (units 24 and 25): a line is opened only for what a launch for real has shown,
// and everything else is refused by name before the claim.
//
// - A REPLAY of a recording's detections or tracks is played: the application opens the recording behind
//   the claim, as on NVIDIA and as the launcher does, and a recording that does not fit the launch is
//   refused there by the shared reader. Before the claim: a selection that does not read, and a replay that
//   the line requires (`--require-telemetry-replay`) where the settings select none, each in the launcher's
//   words. On a launch that calibrates its game first no replay is played: a selection that reads is
//   refused there by name, as a later part's of unit 30 (CalibrationLaunch.h, CalibrationOfALaterPart).
// - A CAMERA PLANNED over the recording (`rink.camera.look_ahead.enabled`) is the one thing the application
//   plays that the AMD launcher does not: the launcher's admission refuses the key. The start-up asks the
//   shared hm::tracking::ResolveLookAheadLaunch on its own reading, so a plan without a replay of tracks,
//   or beside rink framing, is refused before the claim in the shared words; where the launch plans, the
//   launcher's admission is asked about the launch without the key.
// - WHAT THE LAUNCH RECORDS is the AMD launcher's answer (program/ProgramTelemetryConfig.h), asked here for
//   the kind of launch the environment makes it: a managed run, a desktop's, or neither. What that resolver
//   refuses is refused in its words. A directory set to null, which a layer of settings can do and an
//   option cannot, is refused by name: the launcher takes it for unset and the application's configurator
//   for a directory of the null's name. And one answer of the
//   launcher's that the application has not is kept as a rule of the AMD side: a desktop's launch whose own
//   layer switches the recording off (`hstream_ui.job.capture_telemetry`) records nothing, whatever
//   directory is named, the game's saved one or the line's own. The application's configurator reads that
//   switch for a managed run and an encode job alone, so the answer is kept here and model preparation takes
//   the directory out of the play tracker's section (DropSwitchedOffRecording).
// - A MANAGED RUN (`HSTREAM_JOB_MANIFEST`) publishes what its manifest admits: archives, or, for a run that
//   is for the telemetry alone, its database and no archive. The manifest is read once, bounded and with no
//   lock; a line whose sinks are not the manifest's kind, and a run for the telemetry alone that records
//   nothing, are refused in the launcher's words before anything is played.
// - THE STRUCTURAL FILE a line names (`-c FILE`, `--cfg-file`) is the one the launch reads anyway, the
//   bundled `ds_hockey_app_config.yaml`, by the file's identity and its directory's; any other file, and two
//   files, are refused by name.
// - BESIDE A PREVIEW (the line has the render sink) each of these is played as without one, where the
//   preview stands alone or beside archives: a replay and a camera planned over it, a recording the launch
//   makes, a managed run for the telemetry alone or into archives, and a desktop's launch whose recording
//   is switched off. With the sink that discards beside the preview none of them has been played, and each
//   is refused by name (RecordingNotPlayedBesideAPreview): the desktop names that sink only where it names
//   no other.
// docs/gpu-backend-one-application-plan.md, units 31a and 31e.
namespace hm::application::amd {

// The options a line may hold for a recording, by their long names, beside a playback's (Startup.cpp): a
// flag both option tables take bare, and a value both take as a list of file names.
inline constexpr const char* kRecordingFlags[] = {"require-telemetry-replay"};
inline constexpr const char* kRecordingValues[] = {"cfg-file"};

// The structural files a playback line names, in its order: the values of `-c`, `--cfg-file FILE` and
// `--cfg-file=FILE`. The line is one whose every word is an option or an option's value and whose values,
// where they are words of their own, begin with no dash (the start-up's IsAPlaybackLine): on such a line a
// word of one of those three forms is the option itself.
std::vector<std::string> StructuralFilesNamed(int argc, char* argv[]);

// Why a line that names those structural files is not opened; nothing where it names none, or the one file
// both programs read for a line that names none: `ds_hockey_app_config.yaml` of the configuration's
// directory (hm::baseline_config::resolve_root), the same file by its identity, in the same directory by the
// directory's. The directory counts because a structural file's relative references are read from beside it:
// a link to the file from elsewhere is the same file and another launch.
std::optional<std::string> StructuralFileNotRead(const std::vector<std::string>& named);

// A resolved Program launch as its recordings are played.
struct RecordedLaunch {
  // Why the launch is not played for its replay or its planned camera; nothing where it is.
  std::optional<std::string> refused;
  // The launch as the AMD launcher's admission is asked about it: the launch itself, but for one that plans
  // its camera, which is asked without the planned camera's key.
  hm::config::ProgramConfiguration admitted;
};

// What the one application makes of the recording a resolved Program launch replays and of a camera
// planned over it. `refused` is "a Program launch the AMD launcher refuses: ..." for a selection that does
// not read, and "a camera planned over a recording: ..." with the shared resolver's words for a planned
// camera the launch cannot have. Otherwise the launch is played, and `admitted` is what the launcher's
// admission is asked about.
RecordedLaunch AsRecordingsArePlayed(const ProgramLaunch& launch);

// What the AMD launcher's resolver says a resolved Program launch records, for the kind of launch the
// environment makes it, as the launcher's main decides that: a managed run where `HSTREAM_JOB_MANIFEST`
// names a manifest, else a desktop's where `HSTREAM_UI_PARENT_PID` and `HSTREAM_UI_PREVIEW_OVERLAYS` are
// both set, else a launch of neither. `game_id` is the line's.
//
// Nothing is made: for a managed run this looks first. The launcher's resolver confines a managed run's
// directory to the game, and for a directory inside the game it makes the game's state directory where that
// is not there (game_storage::ConfineWorkDirectory). A managed run of a game without its state directory is
// therefore not asked about: an error, "a managed run of a game that has no state directory".
absl::StatusOr<hm::program::ProgramTelemetryConfig> LaunchersRecording(
    const ProgramLaunch& launch,
    const std::string& game_id);

// Whether a run's manifest is for the telemetry alone (`telemetry_only`), read once, bounded and with no
// lock, as the publication reads the mark: one that is not there, or is no switch, is no such run. An
// error for a manifest that does not read, is no map or is not running, the last in the publication's words.
absl::StatusOr<bool> ManifestIsForTelemetryAlone(const std::filesystem::path& manifest);

// Why a resolved Program launch is not opened for what it asks of a recording; nothing where it is.
// `options` is the launcher's reading of the line and `into_archives` whether the line writes archives.
//
// "a Program launch the AMD launcher refuses: ..." for a replay the line requires and the settings do not
// select, and for what the launcher's resolver of a launch's recording refuses; "a telemetry directory set
// to null (...)" by the key; "a managed run the AMD launcher refuses: ..." for a line that writes an archive
// under a manifest for the telemetry alone, one that writes none under a manifest that is not, and a run
// for the telemetry alone that records nothing; "a managed run whose manifest does not read
// (HSTREAM_JOB_MANIFEST): ..." for a manifest that cannot be read; "a managed run of a game that has no state
// directory (DIRECTORY)" for a game the launcher's resolver would make that directory in. A name of the
// manifest that is empty is no managed run, as the launcher and the publication read it.
//
// Where the launch is opened, what the launcher records of it is kept for model preparation
// (RecordingSwitchedOff), with whether the launch's own layer is the reason: this is the one function of the
// start-up's reading that keeps something, and it writes nothing.
std::optional<std::string> RecordingLaunchNotPlayed(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& options,
    bool into_archives);

// Why the one application does not play what a resolved Program launch has to do with a recording on a line
// that has the render sink, as the words of a refusal; nothing where it plays it, or where the launch has
// nothing of that kind. `beside_the_discard_sink` is whether the sink that discards stands beside the
// render sink. Asked after RecordingLaunchNotPlayed has said what the AMD launcher refuses of the same
// launch.
//
// A preview alone or beside archives: nothing is refused here. Each of these has been played beside a
// preview by a launch for real (unit 31e of the plan): a recording's replay and a camera planned over one,
// a managed run for the telemetry alone and one into archives, a recording the launch makes itself, and a
// desktop's launch whose own layer switches its recording off.
//
// A preview and the sink that discards: no launch has played one of them there, and each is refused by
// name: a recording's replay; a managed run (`HSTREAM_JOB_MANIFEST`, where it names a manifest); and a
// telemetry directory the launch's settings name (a key of either spelling that holds a text of some
// length), whether the AMD launcher records into it or the launch's own layer switches the recording off.
// The AMD launcher plays each of them.
std::optional<std::string> RecordingNotPlayedBesideAPreview(const ProgramLaunch& launch, bool beside_the_discard_sink);

// Whether the launch the start-up opened is one the AMD launcher records nothing of while it is no managed
// run: a desktop's launch whose own layer switched the recording off, or a launch that names no directory.
// False until the start-up has opened a Program launch.
bool RecordingSwitchedOff();
// For a test: the answer the start-up would keep, and whether the launch's own layer is its reason
// (`hstream_ui.job.capture_telemetry`) or the launch names no directory to the launcher.
void KeepRecordingSwitchedOff(bool off, bool by_layer = true);

// Model preparation's step for it (ModelSteps.h): where RecordingSwitchedOff, every key of
// `pipeline.ds-playtracker.private-properties` that names the telemetry directory (`telemetry-db-dir`,
// `telemetry-csv-dir`, with `_` for `-`) is taken out, so that the application's play tracker records
// nothing, as the launcher's does not. Returns the directory that was taken out, and says on stderr, in one
// line, that the launch records nothing and that the directory is not written, with the key the launch's own
// layer switched it off by where that is the reason; nothing is returned or said where no directory was named
// or nothing is switched off. Settings that are no map are left as they are.
std::optional<std::string> DropSwitchedOffRecording(YAML::Node pipeline);

} // namespace hm::application::amd
