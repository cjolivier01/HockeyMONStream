#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// The forms of a launch's line that the one application for AMD does not take, and will not: each by its
// name, with what to write instead.
//
// The AMD start-up opens a line only where its reading and the application's are shown to agree, and
// refuses every other launch before a game is claimed (Startup.cpp). Most of what it refuses is a launch a
// unit of the plan opens or has opened. What is left is the forms below: words the AMD launcher took and the
// application does not, words of the NVIDIA application that mean nothing on AMD, and forms the two option
// tables do not read alike. No unit opens them, so a refusal that says "does not yet support" is false of
// them, and one that prints the whole line back says nothing: each is refused in words of its own,
//
//   The AMD application does not take WHAT: WRITE (FUNCTION)
//
// where WHAT names the form as the line spells it and WRITE is what a line holds in its place.
//
// A WORD OF A LINE (LineFormRefused), by the first word of the line that is one:
//
// - the AMD launcher's own stitching benchmark, `--benchmark-stitching`, whose loop over raw pairs is not
//   the application's: `--benchmark-stitching-only` measures the application's graph;
// - options of the NVIDIA application that the AMD launcher never had: a stage's own window
//   (`--show-stitching`, `--show-playtracker`), a render sink without a picture (`--headless-render-video`),
//   the old name of a preview's pace (`--ui-preview-realtime`), the INT8 sampler's four, a browser's preview
//   session (`--web-preview-run-id`), the cameras' own render windows (`--source-render-window-ids`), the
//   tiled display's labels (`--tiledtext`), a dot file of the pipeline (`--dump-pipeline-dot`), the device's
//   number (`--gpu-id`) and one stream by its address (`--input-uri`);
// - a letter one of the two tables does not have: the launcher's `-o`, and the application's `-p`, `-e`,
//   `-k`, `-x`, `-d` and `-i`, each with the long form both tables read;
// - a question among other words (`--help`, `--version` and their forms, `--benchmark-backend`,
//   `--program-batch-capabilities`): the application answers one that stands alone;
// - what the two tables do not read alike: `--`, which ends the options; a word that is neither an option
//   nor an option's value; letters in a group, and a letter with its value attached; a value that begins
//   with a dash where it stands as a word of its own; a flag that is given a value; a number that is not
//   decimal digits with no nought before them; the game, the sinks or the sources named twice;
// - a line that names a game and its sinks and not its sources: the launcher reads the saved cameras, and
//   the application enables a source only where the option names its type;
// - a benchmark without a time limit, the stitching benchmark's or the detection benchmark's: the
//   application's own test of a benchmark's line asks one of both, and ends the launch without it once its
//   diagnostics are started. With a clip's end in the limit's place the line is named for that: the
//   launcher's benchmark takes a clip's end for its duration, and the application's asks a time limit;
// - a launch of no words.
//
// The words a line may hold are the start-up's to say: it hands this reading how its two tables take a long
// option (OptionKinds). A word neither that answer nor the list above knows is not named here, and neither
// is the word behind it, which may be its value: such a line stays refused as a launch nobody plays, in the
// start-up's own words, until the unit that opens the word. So nothing here has to change when a unit gives
// the start-up a word.
//
// A SET OF SINKS (SinkSetRefused): the sink that discards beside archives, with a preview or without. The
// sink adds nothing there, and the sets a line may name are closed.
//
// A SCALED WINDOW (ShowScaledRefused, and ShowScaledLineRefused for a line's own words): `--show-scaled=R`
// is the panorama's own window, R times the larger camera's picture and fitted to the panorama's shape, as
// the application's configurator writes the render sink's size for it and as the launcher sizes its own. It
// is taken with R above nought on the panorama's line with the render sink, which is how the desktop writes
// it where it embeds no window; the stitched monitor then has that size (ArchiveLaunch.h). R of nought,
// which the launcher reads as no picture, a ratio that is no number above nought, and the option on any
// other line are named.
//
// WHAT THE SETTINGS NAME, asked of the launch as it resolves, before the game is claimed:
//
// - the cropper's own property maps for its crop and its size (CropperMapsNamed):
//   `pipeline.hmplaycropper.properties` and `.private-properties` with `no-crop`, `output-width` or
//   `output-height`, in either spelling. The launcher reads the first of the three there and never a size;
//   the application's cropper would be built of another size than its sinks take, or not at all. The crop
//   has a setting of its own, and so has the size;
// - the output's rink map by settings that do not resolve, on a line that is not Program's
//   (RinkMapSettingsOfAnotherLine). The launcher resolves those settings for Program alone; the application
//   resolves them once its pipeline is made, for every launch that is no pass of a calibration, behind the
//   game's claim, and ends the launch;
// - the stitcher's own preview sink (StitchersPreviewSinkAsked): `pipeline.hmstitcher.ui-preview`, which
//   only a layer below the line can set. Under the desktop's windows the application decides the sink
//   itself; without them it asks its backend for the sink, behind the claim, and AMD has none.
//
// THE LAUNCHER'S RUNNER (RunnerVariableSaid): HSTREAM_AMD_PROGRAM_RUNNER chooses between the launcher's two
// Program graphs. The application has one; a launch under the variable is played, and says one line.
//
// WHAT THE APPLICATION ENDS A LAUNCH FOR ITSELF, asked before the game is claimed. What a line's options may
// name is open outside the calibration's names, and of a line's times the launcher's parser asks little.
// The application reads more, most of it once it holds the game; each of these is asked of the launch as it
// resolves, in the words of the program that says it:
//
// - what the AMD launcher's main asks of a launch before it claims the game, and the application's own
//   reading of the same two settings (PlaybackTimesRefused): the launch's output settings resolve
//   (hm::program::ResolveProgramOutputConfig: a start that is no number of seconds or lies before the
//   recording's beginning, a pace that is no truth value, and whatever else that resolver reads); the pace
//   reads as the application reads it, which takes `true` and `false` and not the launcher's `1` and `0`;
//   and a clip's end lies behind the launch's start and inside its time limit (hm::ClipEndWatchdogSeconds,
//   of the times read to the nearest nanosecond, as both programs ask it). The launcher's scan and its
//   benchmark do not ask the resolver, so a scan's line and a detection benchmark's are not asked it;
// - the video converter by an option of the line (ConverterByAnOption): the configurator takes the
//   converter's selection from a settings file alone and refuses its two keys where an option names one;
// - a configuration that is not completed (ConfigurationNotCompleted):
//   `pipeline.application.complete-configuration`, which the bundled structural file sets and a layer or a
//   line can take back. Without it the application reads no game: no cameras and no calibration;
// - a memory profile that is none (MemoryProfileIsNone): `runtime.gpu_memory_profile`, in either spelling,
//   by the baseline, the account or the line, chosen among them as the configurator chooses. The game's
//   layer is not read for it;
// - two tiles with a batch size that is not two, and tiled-inference settings that do not read
//   (TilesWithAnotherBatch): the configurator reads both for every launch that is no cleanup;
// - the sample application's tiled display on Program's line (TiledDisplaySwitchedOn): at 1 or 2 its bin is
//   NVIDIA's tiler, and at 3 another graph than the one a launch of this program has played. On every other
//   line the application switches it off itself.
//
// THE STRUCTURAL FILE, twice more. Where HM_CONFIG_ROOT names the configuration's directory, the file a
// line that names none is given has to be one file IN ONE DIRECTORY for the two readers
// (StructuralFileIsOneInOneDirectory): a structural file's relative references are read from beside it, so a
// link to the bundled file from another directory is the same file and another launch. Where nothing names
// the directory it is found beside the program, in a tree as it is built or installed, whose own views
// hold links for the files (a test's runfiles): there the file's identity is asked alone, as before. And a
// file a line names is held to a name the application reads as YAML (StructuralFileNameIsNoYaml): the
// application takes a name that ends in neither `.yaml` nor `.yml` for a text file of the sample
// application's.
// docs/gpu-backend-one-application-plan.md, unit 31h.
namespace hm::application::amd::forms {

// A form the application does not take: what it is, as the line spells it, and what to write instead.
struct NotTaken {
  std::string what;
  std::string write;
};

// "The AMD application does not take WHAT: WRITE (FUNCTION)".
std::string NotTakenText(const char* function, const NotTaken& form);

// How the start-up's two option tables take a long option, by its name without the dashes: not at all,
// bare, with a value, or with a value that is a number both have to read alike.
enum class Takes { kNoWord, kBare, kValue, kNumber };
using OptionKinds = std::function<Takes(std::string_view name)>;

// The letters a line may hold as words of their own, which both tables read alike: four before their
// value, and one bare. `-t=VALUE` is read as `-t VALUE` by both.
inline constexpr char kLettersWithAValue[] = "gstc";
inline constexpr char kBareLetters[] = "f";

// Why a line is none, by the first of its words that is a form of the list above; nothing where no word of
// it is one, and for a line whose every word is a question, which the application answers. `argv[0]` is the
// program's own name. `takes` says how the start-up's tables take a long option; a null `takes` knows no
// option.
std::optional<NotTaken> LineFormRefused(int argc, char* argv[], const OptionKinds& takes);

// Why a set of sinks that a line names is none, or nothing: for a set the start-up opens, and for the
// panorama's line, whose sets the launcher's parser has closed to the two that are open.
std::optional<NotTaken> SinkSetRefused(const std::set<std::string>& sinks, bool calibration_only);

// Why `--show-scaled=RATIO` is not taken on a line, or nothing where it is: with a ratio above nought on the
// panorama's line (`calibration_only`) with the render sink (`renders`).
std::optional<NotTaken> ShowScaledRefused(double ratio, bool calibration_only, bool renders);

// The same, asked of a line's own words: the start-up asks it before it looks at the launcher's reading,
// because the launcher's parser turns the option down on a line that is not the panorama's. Nothing for a
// line without the option. The ratio is read as both option tables read it, with the C library, and one
// that is no number is no ratio; the stage is the stage's flag, and the render sink is `RENDER` among the
// line's sinks.
std::optional<NotTaken> ShowScaledLineRefused(int argc, char* argv[]);

// The cropper's own property map that a layer of the launch names for its crop or its size, or nothing.
std::optional<NotTaken> CropperMapsNamed(const ProgramLaunch& launch);

// The output's rink map by settings that do not resolve, for a launch whose line is not Program's, or
// nothing where they resolve. Program's line is asked by the launcher's own resolver, in the launcher's
// words (ProgramLaunch.h).
std::optional<NotTaken> RinkMapSettingsOfAnotherLine(const ProgramLaunch& launch);

// The stitcher's own preview sink where the launch's settings ask for it, or nothing: where neither
// spelling of the key reads as a number that is not nought, and under the desktop's windows
// (`desktop_windows`), where the application decides the sink itself.
std::optional<NotTaken> StitchersPreviewSinkAsked(const ProgramLaunch& launch, bool desktop_windows);

// The line a launch says under the launcher's runner variable, or nothing: for no value and an empty one.
// `value` is the variable's text, null where it is not set.
std::optional<std::string> RunnerVariableSaid(const char* value);

// The words for a launch whose configuration root gives another structural file than the program's own
// (HM_CONFIG_ROOT): the start-up's own test finds it (Startup.cpp, OneStructuralFile).
NotTaken AnotherRootsStructuralFile();

// Whether the structural file the launcher reads for a line that names none (`launchers`) and the one the
// application reads (`applications`) are one file in one directory: the same file by its identity, and
// the two directories the same by theirs. False where either cannot be asked. The start-up asks it where
// HM_CONFIG_ROOT names the launcher's directory.
bool StructuralFileIsOneInOneDirectory(
    const std::filesystem::path& launchers,
    const std::filesystem::path& applications);

// A structural file a line names under a name the application does not read as YAML, or nothing: for a
// line that names none, and for names that end in `.yaml` or `.yml`. `named` is the line's structural
// files in its order (StructuralFilesNamed, RecordingLaunch.h).
std::optional<NotTaken> StructuralFileNameIsNoYaml(const std::vector<std::string>& named);

// What the AMD launcher's main ends a launch for before it claims the game, and the application for the
// same two settings once it has started, or nothing: output settings that do not resolve, in the
// launcher's words; a pace the application does not read, in the application's; a clip whose end is not
// behind the launch's start, or whose time limit is shorter than the clip, in the words both say. `line`
// is the launcher's reading of the command line. `launchers_main` says that the launcher's main asks the
// resolver of this line: every line but a scan's and a detection benchmark's.
std::optional<NotTaken> PlaybackTimesRefused(
    const ProgramLaunch& launch,
    const hm::program::AmdPipelineOptions& line,
    bool launchers_main);

// The video converter where an option of the line names it, by the key as the line writes it, or nothing.
std::optional<NotTaken> ConverterByAnOption(const ProgramLaunch& launch);

// A launch whose configuration the application would not complete, or nothing where
// `pipeline.application.complete-configuration` reads as a number that is not nought.
std::optional<NotTaken> ConfigurationNotCompleted(const ProgramLaunch& launch);

// A memory profile that is none of the three the configurator knows, or nothing: chosen among the
// baseline's, the account's and the line's as the configurator chooses.
std::optional<NotTaken> MemoryProfileIsNone(const ProgramLaunch& launch);

// Tiled-inference settings that do not read, or two tiles with a batch size a layer names that is not
// two; nothing otherwise.
std::optional<NotTaken> TilesWithAnotherBatch(const ProgramLaunch& launch);

// The sample application's tiled display where the launch's settings switch it on, on Program's line
// (`programs_line`); nothing on any other line, where the application switches it off itself.
std::optional<NotTaken> TiledDisplaySwitchedOn(const ProgramLaunch& launch, bool programs_line);

} // namespace hm::application::amd::forms
