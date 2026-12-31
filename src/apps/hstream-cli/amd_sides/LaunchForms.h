#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>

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
// - a detection benchmark whose duration is a clip's end: the launcher's benchmark takes one for its
//   duration, and the application's asks a time limit;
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
// A SCALED WINDOW (ShowScaledRefused): `--show-scaled=R` is the panorama's own window, R times a base size.
// It is taken with R above nought on the panorama's line with the render sink, which is how the desktop
// writes it where it cannot embed a window. R of nought, which the launcher reads as no picture, and the
// option on any other line are named.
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

} // namespace hm::application::amd::forms
