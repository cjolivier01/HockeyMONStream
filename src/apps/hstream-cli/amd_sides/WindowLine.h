#pragma once

#include <optional>
#include <string>

#include "src/apps/hstream-cli/amd_sides/CalibrationLaunch.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "yaml-cpp/yaml.h"

// What the AMD start-up reads of the desktop's main window's line, where the line plays.
//
// The main window puts some forty options on every line it writes (HStreamWindow::pipelineArguments), and two
// of them name settings the stitching's calibration is made from: the cameras' synchronization method
// (`stitching.sync_method`) and the stitcher's precision (`pipeline.hmstitcher.properties.high-bit-depth`). A
// playback line names none of those settings but what its table opens (ProgramLaunch.h, kOpenPlaybackSettings),
// because the application's configurator, as on NVIDIA, can make a calibration again for one. The two are open
// on a line the start-up sees play WHERE NAMING THEM CHANGES NOTHING OF THE GAME THAT THE CONFIGURATOR DECIDES,
// and each has its question here, asked with the readers the configurator decides by: the method where it is
// the launch's without the word; the precision where its mode is, or where no kept frame is of another
// precision than the word gives. Eight bits by the launch's own word is opened as ten bits is: an eight-bit
// stitch plays (unit 30k). A line the start-up sees calibrate names both by the window's table of such a
// line, each under a rule of its own there (unit 30i; WindowCalibration.h).
//
// What else the window's line holds is the merged units' to read, word by word: amd_sides/WindowLine.py has the
// list, with the statement of the window's source that makes each word, key and variable, and
// amd_window_line_statements_test holds that list to the source in the places it reads.
// docs/gpu-backend-one-application-plan.md, unit 30h.
namespace hm::application::amd {

// The two keys, as the window writes them.
inline constexpr char kSynchronizationMethod[] = "stitching.sync_method";
inline constexpr char kStitchPrecision[] = "pipeline.hmstitcher.properties.high-bit-depth";
// The older key the configurator reads the precision from beside the stitcher's own.
inline constexpr char kStitchPrecisionOfTheControls[] = "hstream_ui.camera_controls.Use_10_Bit_Grading";

// Why a launch is not opened for the synchronization method its options or its overlay name, as the words of a
// refusal; nothing where they name none, and nothing where naming it changes nothing.
//
// The configurator reads the method in one place, where it gathers the cameras
// (hm::stitching::GatherCalibrationPlaylists): it parses it for every launch that stitches, synchronizes with
// it where the cameras are synchronized again, and compares it, as one field of the record of a game's
// synchronization (`game.stitching.source_identity`), where the game's generated Left and Right roles would
// expire without that record. With another method than the recorded one it removes the game's saved roles,
// offsets and record from the game's settings and infers and synchronizes them again. Nothing reads the key's
// rank. So the line's method is open where it is the method the launch resolves WITHOUT its own word for it:
// the game's, else the account's, else the baseline's, read from the resolver's own layers under the launch's
// (hm::config::ProgramConfiguration::layers, merged as the resolver merges them). To every reader of the key
// that launch is the line without the key, which the units before this one play. The main window's own planner
// calibrates a game whose control is not the saved method, so the window's playing line names the saved one.
//   - "a synchronization method that does not read (stitching.sync_method): ..." where the launch's value is
//     no one text, or none the library takes (hm::stitching::parse_synchronization_method, in its words): the
//     configurator would end the launch for it once the game is claimed;
//   - "synchronizing the cameras again: ..." where it is another method than the one under the launch's own
//     word, with both. A line that calibrates is asked by its own rule (WindowCalibration.h,
//     SynchronizationNotOpened).
std::optional<std::string> SynchronizationIsNotTheSavedGames(const ProgramLaunch& launch);

// The precision a launch stitches at, as the configurator names its mode.
enum class StitchPrecisionMode { kAuto, kOn, kOff };

// The mode a value of the stitcher's key or of the controls' key names, as the configurator reads one
// (Configurator::configure_source_bit_depth): one text, of any case, that is `auto`, `true`, `1`, `false` or
// `0`. Nothing for any other value: the configurator ends the launch for it.
std::optional<StitchPrecisionMode> ReadStitchPrecisionMode(const YAML::Node& value);

// The key a document takes the precision's mode from, with the ranks of its leaves, and that key's value, by
// the configurator's rule: of the stitcher's key and the controls' key, each where it holds a value, the one
// of the higher rank, and the stitcher's own where the ranks are equal. Nothing where neither holds one. It
// is the one place this side writes that selection: every reader of the mode asks it (unit 30k).
struct ChosenStitchPrecision {
  std::string key;
  YAML::Node value;
};
std::optional<ChosenStitchPrecision> ChooseStitchPrecision(
    const YAML::Node& document,
    const hm::config::LeafRanks& ranks);

// The mode a document gives with the ranks of its leaves: the mode of the chosen key's value
// (ChooseStitchPrecision); `auto` where neither key holds one. Nothing where the chosen value names no mode.
std::optional<StitchPrecisionMode> ResolveStitchPrecisionMode(
    const YAML::Node& document,
    const hm::config::LeafRanks& ranks);

// Why a launch is not opened for the stitcher's precision its options or its overlay name, as the words of a
// refusal; nothing where they name none, and nothing where naming it changes nothing.
//
// At the launch's own rank the key's value IS the launch's mode: the configurator takes the mode from the
// stitcher's key and the controls' key by rank, and no rank is above the launch's. `auto` stitches at the
// cameras' own precision, ten bits where every chapter's header says ten or more; `true` and `1` at ten bits;
// `false` and `0` at eight. What the configurator then decides by the precision is one thing: where the game's
// rink mask is of a selected time and keeps the frame it was made from, a frame kept at another precision
// makes the mask again in a pass of its own (Configurator::finalize_rink_mask_input_precision). Two rules, in
// this order:
//   (i) The line's mode is the mode the launch resolves without its own word (ResolveStitchPrecisionMode of
//       the layers under the launch's): open, and nothing is read. The comparison is of modes, not of texts:
//       the window's Save Preset writes a forced mode into the game's file as a boolean, where the line says
//       `1` or `0`. It is the rule the window's ordinary Play meets: the window loads its control from the
//       saved game and writes nothing of it before it launches.
//   (ii) It is another mode (the operator moved the box since the game was saved). Then the precision the
//       line gives decides, and for `auto` it is read: every saved chapter's header, with the configurator's
//       own reader (hm::stitching::ReadCameraTrackFormat, which remembers a header for the process, so the
//       application's own ask opens no chapter a second time).
//       The precision is held to the kept frame's, eight bits as ten, where `line` makes a rink mask, the
//       launch's mask is of a selected time and the saved game names a kept frame
//       (`rink.mask_frame.input_id`): the frame's format is read from its manifest, held to the name the game
//       gives the frame, to the launch's limits of a kept frame and to its payload's length
//       (KeptFrameFormat.h; `half4-bits` is ten bits and `rgba8` eight); no byte of the payload is read.
//       Where nothing is compared (a mask of the first frame, the panorama's line without its mask, a game
//       that names no kept frame), the launch plays at the precision named. A player scan's line is held
//       as Program's is, though a scan's graph makes no mask and its configurator reads no kept frame: the
//       start-up's own question leaves a scan out (unit 30k, StitchPrecision.h), and this rule does not yet.
// The start-up asks the precision of every line before this question (unit 30k, StitchPrecision.h): there a
// kept frame of another precision than the launch's makes the launch one that is seen to make its mask. That
// question is of the launch as rule (i) leaves it, the line without the key; a launch whose word moves the
// mode (LaunchMovesTheStitchPrecision) it leaves to rule (ii), which refuses the same kept frame by name.
//   - "a stitch precision that does not read: ..." in the configurator's words, for a value that names no
//     mode;
//   - "making the rink mask again at another precision: ..." where the kept frame is of another precision
//     than the line gives, and where the kept frame does not read, a frame over the launch's limits among
//     that. A line that calibrates is asked by its own rule (WindowCalibration.h, PrecisionNotOpened);
//   - "stitching at a precision the launch's own word gives: ..." (or, where a kept frame or the stitched
//     archive is compared, the sentence above) where `auto` meets a game that saves no cameras or a chapter
//     whose header gives no depth: the configurator asks a decoder then, once the game is claimed;
//   - "a stitched archive from a panorama that is not the stitcher's ten-bit one (...)", the sinks' side's own
//     words (ArchiveLaunch.h), where the line's sinks hold the stitched archive and the precision is eight
//     bits: for a forced mode always, since that reads nothing, and for `auto` under rule (ii), where the
//     headers are read. Under rule (i) with `auto` nothing is read, and the sinks' side says it as before.
//
// What is written here a second time is the configurator's: which two keys give the mode and how one is
// chosen, the mode's five words, and the automatic decision. kStitchPrecisionStatements names those
// statements as they stand in configurator.cpp, and amd_window_line_test holds each to standing there once.
// The AMD launcher reads none of this: it stitches at ten bits whatever the key says.
std::optional<std::string> StitchPrecisionIsNotTheKeptFrames(const ProgramLaunch& launch, const CalibratingLine& line);

// Whether the launch's own options or overlay give the stitcher's precision another mode than the launch
// resolves without them: the launch rule (ii) above answers for. False where the launch names no precision
// and where it names the mode the layers under its own give (rule (i)); true for a word that names no mode,
// which the question above refuses. Nothing of the game is read.
bool LaunchMovesTheStitchPrecision(const ProgramLaunch& launch);

// The configurator's statements that the two functions above write a second time, and the one that writes
// the precision it decided over the stitcher's switch as 1 or 0: where the start-up's reading and the
// sources' side's meet (StitchPrecision.h).
inline constexpr const char* kStitchPrecisionStatements[] = {
    "add_mode_candidate(\"pipeline.hmstitcher.properties.high-bit-depth\", 2);",
    "add_mode_candidate(\"hstream_ui.camera_controls.Use_10_Bit_Grading\", 1);",
    "const auto add_mode_candidate = [&](const char* path, int priority) {",
    "mode_candidates.push_back({YAML::Clone(*value), path, std::max(0, explicit_value_rank(path)), priority});",
    "if (!selected_mode || candidate.rank > selected_mode->rank ||",
    "(candidate.rank == selected_mode->rank && candidate.priority > selected_mode->priority)) {",
    "if (!selected_mode->value.IsScalar())",
    "return absl::InvalidArgumentError(selected_mode->path + \" must be auto or a boolean\");",
    "std::string normalized = selected_mode->value.as<std::string>();",
    "if (normalized == \"auto\") {",
    "} else if (normalized == \"true\" || normalized == \"1\") {",
    "} else if (normalized == \"false\" || normalized == \"0\") {",
    "return absl::InvalidArgumentError(selected_mode->path + \" must be auto, true, false, 1, or 0\");",
    "if (!depth.has_value() || *depth == 0) {",
    "decision.source_count > 0 && decision.unknown_source_count == 0 && decision.minimum_source_bit_depth >= 10;",
    "if (format.ok() && format->bit_depth > 0) {",
    "stitcher_properties[\"high-bit-depth\"] = high_bit_depth ? 1 : 0;",
    "const int high_bit_depth = pipeline[\"hmstitcher\"][\"properties\"][\"high-bit-depth\"].as<int>();",
    "const std::string expected_format = high_bit_depth ? \"half4-bits\" : \"rgba8\";",
    "const bool changed = *retained_rink_mask_input_format_ != expected_format;",
    "retained_rink_mask_input_format_ = retained->description.format;",
    "if (calibrate_field_mask && mask_time != \"auto\") {",
};

// Why the main window's line is not played for a setting of the calibration it names, of the two questions
// above; nothing where it is. For a launch the start-up sees play: one it sees calibrate is asked for both
// keys by the window's table of such a line before this (WindowCalibration.h), and is not asked here. A
// launch it sees turn the saved output with nothing calibrated (unit 30c) keeps its calibration and is
// asked here as a launch that plays is: both keys are lines of the window's table on such a line too (unit
// 30n), and that table's own questions of the two are not asked of it.
std::optional<std::string> WindowLineNotPlayed(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen);

} // namespace hm::application::amd
