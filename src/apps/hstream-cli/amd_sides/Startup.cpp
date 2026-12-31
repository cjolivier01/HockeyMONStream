// The start of a launch for AMD, in the one application (ApplicationStartup.h).
//
// What a launch gets here is what the AMD launcher's main gives it, in that order (AmdPipelineApp.cpp), and
// one thing the launcher has no need of and the application has: the choice of the stream mux, which NVIDIA's
// side of this seam makes for its application too.
//
// 1. The command line is read once by the launcher's parser, and nothing is printed. That reading says one
//    thing: whether the launch is a valid cleanup.
// 2. Every launch but a valid cleanup selects the private runtimes (gpu/AmdRuntime.h), which may execute the
//    process again, and takes a VA driver that another vendor's session named out of the environment. A
//    runtime that cannot be selected ends the launch with one line and 78. What the selection found is kept
//    for the log (StartUpRecord.h). Then the replacement stream mux is selected, unless the caller chose:
//    that is the application's step, not the launcher's, which has no such mux.
// 3. A cleanup ends in this call. A valid one cleans as the launcher does, CleanStitching, with
//    diagnostics of its own around it and the game's claim released before the call returns: no runtime is
//    selected for it and the process is not executed again. A command line that holds a cleanup's word and
//    is no valid cleanup ends here too, so that no such line reaches the application's own cleaner: with the
//    parser's words and the launcher's status where the launcher's parser turns the line down, and with the
//    refusal of a launch where the parser takes the word for another option's value.
// 4. A question goes on: the application answers it and starts nothing. A launch asks a question only when
//    every word after the program's name is a question's word.
// 5. In the program built to capture the configurator's document, a launch that is given the place for the
//    document goes on (docs/reference-run.md), unless it asks for the game to be configured anew: the
//    application then cleans the game by its own route. A capture still makes the configuration's own writes.
// 6. A stitched playback of a saved game into a sink that discards goes on (unit 24): the one launch the
//    application has a graph for on AMD. The start-up opens a line only where its reading and the
//    application's are shown to agree on the game, the sources, the sinks and the stage, and where it cannot
//    show that it refuses:
//    - every word of the line is one of eleven options a playback may be given, written in a form both
//      option tables read alike, or such an option's value, which begins with no dash where it is a word
//      of its own; the game, the sinks and the sources are each named, once: the application's table
//      takes each as a list and the launcher's as one, and where a line names no sources the launcher
//      reads the saved cameras and the application enables none; a rotation is none of the eleven;
//    - what a line may leave out both readers take from the same place: the structural file (the bundled
//      one of the configuration's directory), the start (`playback.start_seconds` of the launch's
//      configuration) and a limit (none);
//    - the launcher's parser reads the line as a stitched playback into `FAKE` alone, with no window;
//    - the process's environment asks for no calibration, names no calibration's revision the launch
//      expects, asks for no managed run and names no runner of the launcher's;
//    - the game's saved calibration is complete, read without a lock and without creating anything: its
//      settings are there and say `complete` under an owner, no view edit is pending, the saved cameras
//      and the alignment's files are there. A game the application would calibrate first is refused by
//      name: the one application for AMD does not calibrate yet.
//    - the launch's rotation of the stitched output is the one the game's saved output is of (unit 25).
//      The launch is resolved as the AMD launcher would resolve it, without writing anything
//      (ProgramLaunch.h), so the rotation is seen whichever layer names it: an option, an overlay, the
//      account's settings or the game's own (the line names none). The application's configurator, as NVIDIA's,
//      drops a game's rink mask, stitched still and scoreboard corners at a launch of another rotation,
//      by the saved output's name or by its own record, with the settings still saying complete; the
//      launcher plays such a line and leaves the game as a playback leaves it. Until the application
//      calibrates on AMD the line is refused by name. So is a launch whose settings do not resolve.
//    - the saved maps are of the canvas width the launch's settings ask for, where their record reads
//      (unit 25, SavedMapsAreOfAnotherCanvas): the width is a setting of the view that an account's
//      settings can name where the line cannot, and the launcher makes the calibration again for it.
//    - the game's saved settings hold no rotation that was authorized while the game played and neither
//      published nor taken back (unit 25): the configurator settles one when it loads the game, which
//      publishes into it (SavedRotationLeftAuthorized).
//    - the line's options and overlay name no setting the stitching's calibration is made from (unit 25,
//      LaunchNamesTheCalibration). For a frame count of the command line's rank that is not the saved
//      frame plan's the configurator replaces the plan and deletes the calibration's files; for another
//      view, another calibration choice or another bit depth of the stitcher it publishes the game as
//      pending. Each ended in a refusal after the game was written.
//    What the start-up cannot see meets the sources' side: what an option or an overlay makes of the
//    stage, maps that are not the launch's other than by their canvas width or whose record does not
//    read, a game that changes before it is claimed, and a game the configurator takes for stale with no
//    option named: by its files' times, or by a setting of the view, other than the canvas width, that a
//    lower layer names and the game does not.
//    Such a launch goes on from here with the one thing the application's graph needs before a
//    configuration is read: the build's one converter serves both saved names. The plugin path and the
//    registry's place stay what the runtime's selection left, as in the launcher: this build's graph
//    plugins are loaded by file once GStreamer has started (ModelSteps.h), and are never on the path the
//    registry's scanner reads.
// 7. Program of a saved game into a sink that discards goes on (unit 25): the same line without the stage's
//    flag, under the same rules for its words and its environment, for a game whose saved calibration is
//    complete, and only where the launch as the AMD launcher would resolve it, read here without writing
//    anything (ProgramLaunch.h), is one the launcher would play without calibrating first, replays no
//    recording, passes the launcher's admission, has no scoreboard in use (its own camera, a reading
//    layout, saved corners at which it is drawn: no launch of the application has played one), is sized
//    by its settings as the launcher sizes it, is of the saved output's rotation, finds no rotation left
//    authorized and names no setting of the calibration, as for the stitched playback. Each of those is
//    refused by name. What the start-up cannot see meets model
//    preparation, the sources' side and the builders: what the application's own configurator makes of
//    the options (a section that runs a model AMD prepares none for), a game the configurator takes for
//    stale with no option named, and a game that changes before it is claimed.
// 8. Program of a saved game into its archives goes on (unit 26): Program's line with the sinks named as
//    the Program archive, the 4K copy, the mobile copy and the stitched archive, any of them and no
//    other, under item 7's rules for the game and the launch, with two differences (ProgramLaunch.h). A
//    scoreboard that is read with a layout or drawn at saved corners is played on such a line, whose run
//    keeps the readings' timeline; its own camera is not. And what the outputs do not do as the launcher
//    does is refused by name: a container or a profile the outputs do not write. The game's rink map on
//    the archives and the launcher's own bitrate key are played (unit 31b). Such a launch may be a managed
//    run's: the application registers each archive and its supervisor publishes them. What the start-up
//    cannot see meets the sinks' builder: what the application's own parse makes of a sink's settings (an
//    encoder AMD has not, a size of its own), and a stitched archive whose stitch turns out not to be
//    ten-bit.
// 9. Program of a saved game with a preview goes on (unit 28): Program's line with a render sink among its
//    sinks, which is Program's preview: alone, with the sink that discards beside it, or with archives
//    beside it, under items 7 and 8's rules. Four more options may stand on such a line, each read alike
//    by both tables: the desktop's windows and the channel it shows first (`--ui-preview-windows`,
//    `--ui-preview-active`), the launch's own window (`--render-window-id`) and the pace
//    (`--render-realtime`). The launcher's parser takes none of them without the render sink, the
//    desktop's windows only with a window for Program and with the channel shown first, and not beside
//    the launch's own window; a line it turns down is no line here. A scoreboard in use is not played on
//    a line with a preview, with archives beside it or without. What a launch asks of a recording, and
//    the four settings a line without a preview plays since unit 31b, are played beside a preview that
//    stands alone or beside archives (unit 31e); beside a preview and the sink that discards each kind
//    of recording, a camera framed by the rink map and a detector that passes frames by are refused by
//    name (RecordingLaunch.h, SettingsBesideAPreview.h). The environment is read as the launcher
//    reads it before it starts GStreamer, and refused in the launcher's words: whether the preview draws
//    into no window (HSTREAM_AMD_PREVIEW_OFFSCREEN, 0 or 1), a GL platform that is not EGL, and for a
//    window the launch names a window system that is not X11. The launch then goes on with what the
//    launcher gives a preview before GStreamer starts: EGL selected, the window system for a named window
//    or for none at all, and Xlib told of its threads; the record keeps that the launch draws
//    (StartUpRecord.h), which is the preview's side's answer to the application's question for a renderer.
// 10. A stitched playback of a saved game under a window goes on (unit 29b): item 6's line with a render
//    sink, alone or with the sink that discards beside it, under item 6's rules for the game and the
//    launch and with item 9's four options, its environment and its preparation. The render sink of such
//    a launch is the stitched monitor (StitchedMonitor.h), and the desktop's windows name `stitched` and
//    the cameras: the launcher's parser takes the desktop's windows of such a line only with a window for
//    Stitched. Refused by name, before the launcher's reading is looked at (StitchedLaunch.h): the
//    stitching benchmark with the render sink, an archive beside the window, a window for Program, and a
//    managed run. What the render sink's own section may not name is item 9's. The desktop's rink map
//    is asked for by the environment and is not drawn: the launch goes on without it.
// 11. A benchmark (unit 31c, BenchmarkLaunch.h). The decode benchmark, `--benchmark-decode GAME ...`, ends
//    in this call: once the runtime is selected it is finished as the launcher's main finishes it, under
//    diagnostics of its own, and claims no game. The detection benchmark's flag on the stitched playback's
//    line, into the sink that discards and with a time limit, is read as that playback under item 6's
//    rules, and three things the launcher's benchmark ends a launch for are refused before the claim, in
//    its words: a rotated stitched output, stitching that is off, a replay. A detector the AMD build does
//    not prepare meets model preparation. Of what item 6 leaves of a game, the configurator still drops a
//    stale game's rink masks, stitched still and canvas keys and still asks for a view edit a lower layer
//    names; it does not check the maps for the stitcher's start and claims no calibration. None was played.
//    With the render sink, alone or beside the sink that discards, the benchmark's line is no line (item
//    12): it is read as a stitched playback's only into the sink that discards alone, so item 10 never
//    opens it. So what item 9 refuses beside a preview and that sink is never asked of it: those readings
//    are Program's, as the rink map's settings are (ProgramLaunch.h), which the launcher resolves in its
//    Program launch alone and not in its benchmark or its stitched playback.
// 12. Every other launch is refused by name, before diagnostics, before GStreamer and before a game is
//    claimed: a launch that wrote a game's configuration and then ended at a refusal would leave the game
//    changed for nothing.
// docs/gpu-backend-one-application-plan.md, units 22 to 26, 28, 29b, 31b, 31c and 31e.
#include "src/apps/hstream-cli/ApplicationStartup.h"

#include <glib.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/common/UserConfig.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/gpu/AmdRuntime.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramRunner.h"
#include "hstream/src/libs/program/VideoConverterAmd.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/StitchFrameTimeOverride.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"
#include "hstream/src/libs/stitching/TransactionState.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/InputPoll.h"
#include "src/apps/hstream-cli/PipelineRuntimeEnvironment.h"
#include "src/apps/hstream-cli/PipelineRuntimePaths.h"
#include "src/apps/hstream-cli/RunningExecutablePath.h"
#include "src/apps/hstream-cli/StitcherOnePassConfig.h"
#include "src/apps/hstream-cli/amd_sides/BenchmarkLaunch.h"
#include "src/apps/hstream-cli/amd_sides/PreviewSettings.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"
#include "src/apps/hstream-cli/amd_sides/RecordingLaunch.h"
#include "src/apps/hstream-cli/amd_sides/Refusal.h"
#include "src/apps/hstream-cli/amd_sides/SettingsBesideAPreview.h"
#include "src/apps/hstream-cli/amd_sides/StartUpRecord.h"
#include "src/apps/hstream-cli/amd_sides/StitchedLaunch.h"

// Xlib's call that says threads use it (X11/Xlib.h), declared here without the header: the header's macros
// take names this file has of its own.
extern "C" int XInitThreads(void);

namespace {
// What the launcher's cleaner asks of the file that includes it: the signal a stop came by, the handler
// that keeps it, and a status thrown as an exception. They are the launcher's, word for word.
static_assert(std::atomic<int>::is_always_lock_free, "Signal cancellation requires lock-free atomics");
std::atomic<int> interrupted{0};
void Stop(int signal) {
  // SIGINT is the desktop's graceful Stop. SIGTERM (including parent death)
  // always cancels, and a later SIGINT must never downgrade that cancellation.
  if (signal == SIGTERM)
    interrupted.store(signal, std::memory_order_relaxed);
  else {
    int running = 0;
    interrupted.compare_exchange_strong(running, signal, std::memory_order_relaxed);
  }
}
struct Failure : std::runtime_error {
  absl::Status status;
  explicit Failure(absl::Status value) : std::runtime_error(value.ToString()), status(std::move(value)) {}
};
void Status(const absl::Status& status) {
  if (!status.ok())
    throw Failure(status);
}
template <class T>
T Take(absl::StatusOr<T> result) {
  Status(result.status());
  return std::move(*result);
}
void Require(bool ok, const std::string& message) {
  if (!ok)
    throw Failure(absl::InvalidArgumentError(message));
}

// The game's claim and CleanStitching: the launcher's text, which it includes where this stood in it.
#include "src/apps/hstream-cli/AmdCleanStitching.inc"

hm::application::amd::StartUpRecord record;

// A word that asks the application about itself: its option table or its version.
bool IsAQuestion(const char* word) {
  for (const char* question : {"--help", "-h", "-?", "--help-all", "--help-gst", "--version", "-v", "--version-all"}) {
    if (std::strcmp(word, question) == 0)
      return true;
  }
  return false;
}

// Whether the command line asks a question the application answers without starting anything. It does when
// it is one of the three forms main answers through a seam's function, matched as main matches them, which
// that function then refuses for itself; or when every word of it is a question. One question word among
// others makes no question: an option takes the next word as its value whatever that word begins with, so
// `--label -v` names a run `-v`, and once the version is answered nothing asks a seam before the game is
// claimed. No option is named here, so an option that the application's table gains cannot open that again.
bool AsksAQuestion(int argc, char* argv[]) {
  if (argc == 2 && std::strcmp(argv[1], "--tensorrt-runtime-info") == 0)
    return true;
  if (argc == 3 &&
      (std::strcmp(argv[1], "--resolve-engine-path") == 0 || std::strcmp(argv[1], "--int8-sample-verify") == 0))
    return true;
  if (argc < 2)
    return false;
  for (int index = 1; index < argc; ++index) {
    if (!IsAQuestion(argv[index]))
      return false;
  }
  return true;
}

// Whether a word of the command line is one of the two cleanups, bare or spelled with a value: GLib takes
// a flag that is given one. The word counts wherever it stands, also where a parser would take it for
// another option's value: such a line is not let through to a second reading.
bool NamesACleanup(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    for (const std::string cleanup : {"--clean", "--clean-from-control-points"}) {
      if (word == cleanup || word.substr(0, cleanup.size() + 1) == cleanup + "=")
        return true;
    }
  }
  return false;
}

// Whether a word of the command line asks the application to configure the game anew, which makes it clean
// the game by its own route: `--force-reconfigure`, bare or given a value, or its letter `f` in a word of
// letters. Like a cleanup's word it counts wherever it stands.
bool ForcesReconfiguration(int argc, char* argv[]) {
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word == "--force-reconfigure" || word.substr(0, 20) == "--force-reconfigure=")
      return true;
    if (word.size() > 1 && word[0] == '-' && word[1] != '-' &&
        word.substr(0, word.find('=')).find('f') != std::string_view::npos)
      return true;
  }
  return false;
}

// Whether the launch captures the configurator's document. Only the program built to capture does that,
// configurator_guard_one, which compiles this side with the capture's definition as it compiles the
// application's own sources with it; and only where the launch is given the place for the document, which
// the application asks for once it has run the configurator.
bool Captures() {
#ifdef HSTREAM_CONFIGURATOR_GUARD
  const char* output = std::getenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT");
  return output && *output;
#else
  return false;
#endif
}

// A cleanup, from the diagnostics it starts to the claim it lets go: the launcher's main around its
// cleaner, for a launch that ends in the start-up. `options` is the launcher's reading of the command line:
// a valid cleanup, or the error of a line that holds a cleanup's word and that the parser turned down,
// which is said here as the launcher says it. The line is not read a second time: the launcher's parser
// would print its own usage for a help word, and the usage of this program is the application's.
int CleanUp(char* argv[], absl::StatusOr<hm::program::AmdPipelineOptions> options) {
  // The application starts its diagnostics after the start-up. A launch that ends in it has them from
  // here, under the launcher's name. Of the launcher's three GLib handlers a cleanup gets the one it
  // reaches, in the launcher's words: what this function says through g_printerr, where the diagnostics
  // are and what the runtime's selection found, goes into the log as well. A cleanup prints nothing through
  // g_print, and nothing it runs logs through GLib.
  hm::diagnostics::Initialize("hstream-cli", argv[0]);
  g_set_printerr_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stderr", message ? message : "");
    if (message) {
      std::fputs(message, stderr);
      std::fflush(stderr);
    }
  });
  if (!hm::diagnostics::Directory().empty())
    g_printerr("HStream diagnostics: %s\n", hm::diagnostics::Directory().c_str());
  hm::application::amd::SayStartUpRecord();
  int result = 0;
  std::filesystem::path owned_game;
  std::string owned_token;
  int64_t cleanup_grace = 0, cleanup_poll = 0;
  try {
    const auto baseline = Take(hm::baseline_config::load());
    cleanup_grace = baseline.values["workflow"]["shutdown_timeout_seconds"].as<int64_t>() * 1000;
    cleanup_poll = baseline.values["workflow"]["poll_interval_ms"].as<int64_t>();
    const auto args = Take(std::move(options));
    CleanStitching(args, owned_game, owned_token);
  } catch (const std::exception& error) {
    hm::diagnostics::Log("amd-error", error.what());
    std::cerr << "hstream-cli: " << error.what() << '\n';
    result = interrupted ? 128 + interrupted : 1;
    try {
      hm::publication::CompletePipeline(false, 0);
    } catch (const std::exception& publication_error) {
      std::cerr << "hstream-cli could not record failed publication: " << publication_error.what() << '\n';
    }
  }
  hm::diagnostics::Finish(result);
  if (!owned_token.empty()) {
    const auto retired = hm::game_operation::RetireIsolatedChildren(cleanup_grace, cleanup_poll);
    const auto released = retired.ok() ? hm::game_operation::ReleaseLocal(owned_game, owned_token, true) : retired;
    if (!released.ok()) {
      std::cerr << released << '\n';
      result = result ? result : 1;
    }
    hm::game_operation::ForgetAuthorization(owned_game, owned_token);
  }
  return result;
}

// ---- The launch the application plays on AMD (unit 24) ----

// The options a stitched playback may be given, by their long names: the ten that take a value, which
// both option tables take one for, and the stage's flag. `--options` and `--cfg-file` aside, the two tables
// give no option of these a different kind; the three the application takes as a list are counted below.
// `--stitch-rotate-degrees` is not among them, though both tables take it alike. Where the rotation is not
// the saved output's, the application's configurator drops the game's saved rink mask, its stitched still
// and the scoreboard's corners, as on NVIDIA, and the launcher's stitched playback leaves them: a playback
// that plays does not take from a game what the launcher's did not. A line that names a rotation is
// refused until the unit that gives the application its calibration and its rotation on AMD (unit 30).
constexpr const char* kPlaybackValues[] = {
    "game-id",
    "enable-sources",
    "enable-sinks",
    "start-time",
    "time-limit",
    "clip-end-time",
    "options",
    "settings-overlay",
    "output-label",
    "label"};
constexpr char kPlaybackStage[] = "stitching-calibration-only";
// The terminal progress screen, `--progress-ui`, and what a line says of it (unit 27): four flags, which
// both tables take bare, and four numbers, which both take as a value. The two tables do not read a number
// alike: the application's reads it with the C library, in whatever base it spells (`010` is eight there)
// and with a sign or a space before it; the launcher's parser reads decimal digits and nothing else. So a
// line is one both read alike only where each number is written in decimal digits with no nought before
// them, and is short enough for an `int`. What else the launcher's parser asks of them (the numbers' least
// values, the screen's options only with the screen, one of the two spellings of the lines) the
// application does not ask, and a line the launcher's parser turns down is no line here.
constexpr const char* kProgressFlags[] = {
    "progress-ui",
    "progress-ui-graph",
    "progress-ui-no-graph",
    "progress-ui-no-capture"};
constexpr const char* kProgressNumbers[] = {
    "progress-bar-lines",
    "progress-ui-lines",
    "progress-ui-refresh-ms",
    "progress-ui-start-threshold"};

// What a line with a render sink says of its preview (unit 28): three options that both tables take a value
// for, and the pace, which both take bare.
// `--ui-preview-windows` is a list of CHANNEL:WINDOW. The launcher's parser takes `program`, `stitched`,
// `source0`, `source1` and `source2`, a window's number in decimal digits that is not nought, each channel
// and each window once, and no empty entry. The application's table takes all of that alike; beyond it,
// it would take blanks around a name or a number and a camera of any number, which the launcher's parser
// turns down, and a line that parser turns down is no line here. `--ui-preview-active` is one of the
// channels' names or `none` for both, and has to name a channel with a window for both.
// `--render-window-id` is a number to both tables, each of which reads it with GLib's own reader; it is
// held to decimal digits with no nought before them, as the progress screen's numbers are, which is how
// the desktop writes a window's number.
constexpr const char* kPreviewValues[] = {"ui-preview-windows", "ui-preview-active", "render-window-id"};
constexpr char kPreviewWindow[] = "render-window-id";
constexpr char kPreviewPace[] = "render-realtime";

bool PlainNumber(std::string_view text) {
  if (text.empty() || text.size() > 9 || (text.size() > 1 && text[0] == '0'))
    return false;
  return std::all_of(text.begin(), text.end(), [](char digit) { return digit >= '0' && digit <= '9'; });
}

// Whether every word of the line is one of those options or the value of one, in a form both readers take
// alike: `--name=value`, `--name value`, the stage's flag bare, `-g`, `-s` or `-t` before its value, and
// `-t=value`, which both readers rewrite alike. Anything else is no such line: another option, a group of
// letters, a letter with its value attached, a word that stands alone, and `--`, which ends the options.
// A value that stands as a word of its own does not begin with a dash: both tables would take such a word
// for the value, but a line that holds an option's word in a value's place is not one to open on that
// (`--label --force-reconfigure`); a value that begins with one is written `--name=value`.
// The game, the sinks and the sources are each named, once. The launcher's parser reads a line without
// its sources as the saved cameras; the application's table enables a source only where the option names
// its type, and the structural file's sources are off: the two would differ on the sources, so the line
// names them.
bool IsAPlaybackLine(int argc, char* argv[]) {
  int games = 0, sinks = 0, sources = 0;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    std::string_view name;
    bool has_value = false;
    if (word.substr(0, 2) == "--") {
      name = word.substr(2, word.find('=') == std::string_view::npos ? word.npos : word.find('=') - 2);
      has_value = word.find('=') != std::string_view::npos;
      bool flag = name == kPlaybackStage || name == "benchmark-stitching-only" || name == kPreviewPace;
      for (const char* progress : kProgressFlags)
        flag = flag || name == progress;
      // A recording's replay may be required of a line, by a flag both tables take bare (RecordingLaunch.h).
      for (const char* recording : hm::application::amd::kRecordingFlags)
        flag = flag || name == recording;
      // The detection benchmark's flag, which both tables take bare (BenchmarkLaunch.h, unit 31c).
      flag = flag || name == hm::application::amd::kDetectionBenchmarkFlag;
      if (flag) {
        if (has_value)
          return false;
        continue;
      }
      bool number = name == kPreviewWindow;
      for (const char* progress : kProgressNumbers)
        number = number || name == progress;
      bool known = number;
      for (const char* value : kPlaybackValues)
        known = known || name == value;
      for (const char* value : kPreviewValues)
        known = known || name == value;
      // The structural file a line may name, which both tables take as a file's name (RecordingLaunch.h).
      for (const char* recording : hm::application::amd::kRecordingValues)
        known = known || name == recording;
      if (!known)
        return false;
      if (number) {
        // The number where it stands: behind the `=`, or as the next word.
        const std::string_view text =
            has_value ? word.substr(word.find('=') + 1) : std::string_view(index + 1 < argc ? argv[index + 1] : "");
        if (!PlainNumber(text))
          return false;
      }
    } else if (word == "-g") {
      name = "game-id";
    } else if (word == "-s") {
      name = "start-time";
    } else if (word == "-t") {
      name = "time-limit";
    } else if (word == "-c") {
      // The structural file's letter, before its value (RecordingLaunch.h).
      name = "cfg-file";
    } else if (word.substr(0, 3) == "-t=") {
      name = "time-limit";
      has_value = true;
    } else {
      return false;
    }
    games += name == "game-id";
    sinks += name == "enable-sinks";
    sources += name == "enable-sources";
    // The next word is the option's value.
    if (!has_value && (++index >= argc || argv[index][0] == '-'))
      return false;
  }
  return games == 1 && sinks == 1 && sources == 1;
}

// Why the saved stitching calibration of a game is not complete, or nothing where it is: the saved state
// as the desktop reads it for its calibration editors (one bounded file, no lock, nothing created), judged
// as the AMD launcher judges it before it chooses a launch's stages.
std::optional<std::string> IncompleteCalibration(const std::string& game_id) {
  // The game's directory as the application will name it, without the first run's preferences.
  YAML::Node account(YAML::NodeType::Map);
  if (const auto snapshot = hm::user_config::load_snapshot(); snapshot.ok())
    account = snapshot->values;
  const auto root = hm::user_config::game_root(account);
  const std::filesystem::path game = (root.ok() ? *root : std::filesystem::path("/games")) / game_id;
  const std::filesystem::path settings = hm::game_storage::StatePath(game, "config.yaml");
  std::error_code ignored;
  if (!std::filesystem::exists(std::filesystem::symlink_status(settings, ignored)))
    return "no saved settings";
  const auto text = hm::stitching::read_bounded_regular_file_no_follow(settings, 4 * 1024 * 1024, "game settings");
  if (!text.ok())
    return "settings that cannot be read";
  try {
    const YAML::Node saved = YAML::Load(*text);
    if (!saved.IsMap())
      return "settings that cannot be read";
    const YAML::Node ui = saved["hstream_ui"];
    const YAML::Node calibration =
        ui.IsDefined() && ui.IsMap() ? ui["stitching_calibration"] : YAML::Node(YAML::NodeType::Undefined);
    if (!calibration.IsDefined() || !calibration.IsMap())
      return "no saved calibration";
    const YAML::Node status = calibration["status"];
    const std::string state = status.IsDefined() && status.IsScalar() ? status.as<std::string>() : std::string();
    if (state != "complete")
      return "status " + (state.empty() ? std::string("none") : state);
    const YAML::Node owner = calibration["invalidation_id"];
    hm::program::ProgramCalibrationRequest request;
    request.invalidation_id = owner.IsDefined() && owner.IsScalar() ? owner.as<std::string>() : std::string();
    if (request.invalidation_id->empty() || !hm::program::ValidateProgramCalibrationSelection(saved, request).ok())
      return "no owner";
    if (hm::stitching::HasStitchingReframeIntent(saved))
      return "a view edit is pending";
    const auto inputs = hm::program::InspectSavedProgramCalibrationInputs(game, saved);
    if (!inputs.ok() || !inputs->has_sources)
      return "no saved cameras";
    if (!inputs->has_alignment)
      return "a file of the alignment is missing";
  } catch (const std::exception&) {
    return "settings that cannot be read";
  }
  return std::nullopt;
}

// Whether the structural file a line that names none is given is one file for both readers. The launcher
// takes `ds_hockey_app_config.yaml` of the configuration's directory (hm::baseline_config::resolve_root),
// which HM_CONFIG_ROOT can name; the application takes `configs/ds_hockey_app_config.yaml` of its runtime
// root (PipelineApp.cpp). In a tree as it is built or installed the two are one file.
bool OneStructuralFile() {
  const auto launchers = hm::baseline_config::resolve_root();
  if (!launchers.ok())
    return false;
  const auto runtime = hm::pipeline_internal::select_runtime_paths(
      hm::pipeline_internal::running_executable_path(nullptr).value_or(std::filesystem::path()),
      std::filesystem::current_path());
  std::error_code failed;
  const bool same = std::filesystem::equivalent(
      *launchers / "ds_hockey_app_config.yaml", runtime.root / "configs" / "ds_hockey_app_config.yaml", failed);
  return same && !failed;
}

// Why the process cannot be prepared for a launch's preview as the AMD launcher prepares its own, in the
// launcher's words, or nothing where it can: what the environment says of a preview that draws into no
// window, a GL platform that is not EGL, and for a window the launch names a window system that is not
// X11. A variable that is set to nothing is not set.
std::optional<std::string> PreviewNotPrepared(const hm::program::AmdPipelineOptions& launch) {
  // In the name of the line it is: Program's, or a stitched playback's under a window (unit 29b).
  const std::string refuses =
      std::string(launch.calibration_only ? "a stitched playback" : "a Program launch") + " the AMD launcher refuses: ";
  const auto environment = hm::application::amd::ReadPreviewEnvironment();
  if (!environment.ok())
    return refuses + std::string(environment.status().message());
  const auto another = [](const char* variable, const char* value) {
    const char* set = std::getenv(variable);
    return set && *set && std::strcmp(set, value) != 0;
  };
  if (another("GST_GL_PLATFORM", "egl"))
    return refuses + "AMD Program preview requires GST_GL_PLATFORM=egl";
  if (!environment->offscreen && (launch.window || !launch.preview_windows.empty()) && another("GST_GL_WINDOW", "x11"))
    return refuses + "AMD Program preview in an X11 window requires GST_GL_WINDOW=x11";
  return std::nullopt;
}

// What the start-up makes of a launch that may be a playback the application plays on AMD: nothing where
// the line is none, so that it is refused as any other launch is; else the words it is refused with, which
// are empty where it goes on. The two playbacks are the stitched panorama alone (unit 24: the line has the
// stage's flag) and Program (unit 25: it has not). Program is played into the sink that discards, or
// into its archives (unit 26).
std::optional<std::string> Playback(
    int argc,
    char* argv[],
    const absl::StatusOr<hm::program::AmdPipelineOptions>& read) {
  if (!IsAPlaybackLine(argc, argv))
    return std::nullopt;
  // A structural file the line names is the one the launch reads anyway, or the line is refused by name:
  // another file, and two files, which the launcher's parser turns down (RecordingLaunch.h).
  if (const auto file =
          hm::application::amd::StructuralFileNotRead(hm::application::amd::StructuralFilesNamed(argc, argv)))
    return *file;
  // A stitched playback under a window (unit 29b): what such a line may not hold is refused by its name,
  // from the line's own words, before the launcher's reading, which turns some of these lines down.
  if (const auto refused = hm::application::amd::StitchedPreviewLineRefused(argc, argv))
    return *refused;
  if (!read.ok())
    return std::nullopt;
  // A detection benchmark's line is read from here on as the stitched playback's, which is the stage the
  // application plays for it, or is no line (BenchmarkLaunch.h, unit 31c).
  const auto line = hm::application::amd::ReadAsItsPlayback(*read);
  if (!line)
    return std::nullopt;
  const hm::program::AmdPipelineOptions& launch = *line;
  // The launcher's reading: a playback into the sink that discards, alone, or Program into its archives
  // (the Program archive, the 4K copy, the mobile copy, the stitched archive: any of them and no other
  // sink), with no window.
  static const std::set<std::string> kArchives{
      "ENCODE_FILE", "ENCODE_PROGRAM_4K_FILE", "ENCODE_PROGRAM_MOBILE_FILE", "ENCODE_STITCHED_FILE"};
  // A render sink is Program's preview (unit 28), or on a stitched playback's line the stitched monitor
  // (unit 29b). What stands beside it is what a line without one may hold, or nothing: the sink that
  // discards alone, or on Program's line archives alone.
  const bool renders = launch.sinks.count("RENDER") != 0;
  std::set<std::string> beside = launch.sinks;
  beside.erase("RENDER");
  const bool discards = beside == std::set<std::string>{"FAKE"};
  const bool archives = !beside.empty() && !launch.calibration_only &&
      std::includes(kArchives.begin(), kArchives.end(), beside.begin(), beside.end());
  const bool alone = renders && beside.empty();
  // A window, the desktop's channels and the pace are a preview's: the launcher's parser takes none of them
  // without the render sink.
  if ((!discards && !archives && !alone) || launch.calibration_with_mask || launch.force_reconfigure ||
      launch.materialize_selected_frames || launch.player_scan_output || launch.player_scan_reference ||
      launch.player_scan_playback_start || launch.player_scan_interval_ms || launch.player_scan_frame_count ||
      launch.benchmark_stitching || launch.benchmark_detection || launch.show_scale || launch.saved_stitch_time ||
      launch.expected_invalidation)
    return std::nullopt;
  // A replay is required of Program's line alone (RecordingLaunch.h): a stitched playback replays nothing.
  if (launch.require_telemetry_replay && launch.calibration_only)
    return std::nullopt;
  // The environment: a calibration that a supervisor left pending is completed by the configurator, a
  // launch that is given the calibration's revision it expects fails where the game's is another, and a
  // managed run publishes what it wrote. The first two are never this launch; the third is Program's alone,
  // which publishes its archives or, for the telemetry alone, its database (RecordingLaunch.h reads the
  // run's manifest for which). Nor is this launch one that names a runner
  // of the launcher's: the launcher says a record of its own for the shared graph and refuses any other
  // name (program/ProgramRunner.h), and the application has no runner to choose.
  const char* pending = std::getenv("HSTREAM_CALIBRATION_PENDING");
  if ((pending && std::strcmp(pending, "0") != 0) || std::getenv("HSTREAM_CALIBRATION_INVALIDATION_ID") ||
      (std::getenv("HSTREAM_JOB_MANIFEST") && launch.calibration_only))
    return std::nullopt;
  // Nor one that is to leave the picture a paused run shows for the scoreboard's layout: for that the
  // application pauses its pipeline at a pause of the process and holds the frame its preview presents, and
  // no launch of the one application for AMD has played that (unit 30). This is the stricter test: the application
  // takes the variable for a request only where its value begins with `/` (PausedLayoutFrame::Requested,
  // and the reader's EditorLayoutPath), so an empty or a relative value asks it for nothing; here the
  // variable is refused whatever it holds.
  if (std::getenv("HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR"))
    return std::nullopt;
  if (const auto runner = hm::program::StreamingRunnerRequested(std::getenv(hm::program::kProgramRunnerVariable));
      !runner.ok() || *runner)
    return std::nullopt;
  // What the line leaves out. The start is `playback.start_seconds` of the launch's configuration for
  // both readers and a limit is none for both; the structural file has to be one file for both.
  if (!OneStructuralFile())
    return std::nullopt;
  if (const auto incomplete = IncompleteCalibration(launch.game))
    return "calibrating: the saved stitching calibration of " + launch.game + " is not complete (" + *incomplete + ")";
  // Either line: the launch as the AMD launcher would resolve it, read without writing anything.
  const auto resolved = hm::application::amd::ResolveProgramLaunch(launch);
  if (!resolved.ok())
    return std::string(launch.calibration_only ? "a stitched playback" : "a Program launch") +
        " whose settings do not resolve: " + std::string(resolved.status().message());
  // What the AMD launcher's own benchmark would end the launch for, in its words (BenchmarkLaunch.h).
  if (read->benchmark_detection)
    if (const auto refused = hm::application::amd::DetectionBenchmarkNotRun(*resolved))
      return *refused;
  if (!launch.calibration_only) {
    // The two forms of a scoreboard that a line into archives plays are played into archives alone: with a
    // preview beside them no launch has.
    if (const auto refused = hm::application::amd::ProgramLaunchNotPlayed(*resolved, archives && !renders))
      return *refused;
    if (archives)
      if (const auto refused = hm::application::amd::ProgramArchivesNotWritten(*resolved, launch.sinks))
        return *refused;
    if (renders)
      if (const auto refused = hm::application::amd::ProgramPreviewNotShown(*resolved))
        return *refused;
    // What the line asks of a recording (RecordingLaunch.h): a replay it requires, what the launch itself
    // records, and a managed run's kind. What the launch's own layer says of its recording is kept there
    // for model preparation.
    if (const auto refused = hm::application::amd::RecordingLaunchNotPlayed(*resolved, launch, archives))
      return *refused;
    // Beside a preview and the sink that discards, what no launch has played of a recording
    // (RecordingLaunch.h): a replay, a managed run, and a telemetry directory the launch names.
    if (renders)
      if (const auto refused = hm::application::amd::RecordingNotPlayedBesideAPreview(*resolved, discards))
        return *refused;
    // Beside a preview and the sink that discards, what no launch has played of the settings a line without
    // a preview plays since unit 31b (SettingsBesideAPreview.h): a camera framed by the rink map and a
    // detector that passes frames by.
    if (renders)
      if (const auto refused = hm::application::amd::SettingsNotPlayedBesideAPreview(*resolved, launch.sinks))
        return *refused;
  } else if (const auto canvas = hm::application::amd::SavedMapsAreOfAnotherCanvas(*resolved)) {
    // The stitched line's share of that reading: the saved maps against the canvas the settings ask for.
    return *canvas;
  }
  // A stitched playback under a window (unit 29b): its render sink is the stitched monitor, and what the
  // render sink's own section may not name is what Program's preview may not.
  if (renders && launch.calibration_only)
    if (const auto refused = hm::application::amd::StitchedPreviewNotShown(*resolved))
      return *refused;
  // The launch's rotation against the game's saved output, for both lines: the application's configurator
  // would drop the saved output of another rotation after the game is claimed.
  if (const auto turned = hm::application::amd::LaunchTurnsTheSavedOutput(*resolved))
    return *turned;
  // A rotation the game's settings hold as authorized and unfinished: the configurator settles it when it
  // loads the game, which publishes into it.
  if (const auto authorized = hm::application::amd::SavedRotationLeftAuthorized(*resolved))
    return *authorized;
  // What the options and the overlay name, for both lines: a setting the calibration is made from makes
  // the configurator replace a frame plan and delete the calibration, or publish the game as pending.
  if (const auto named = hm::application::amd::LaunchNamesTheCalibration(*resolved))
    return *named;
  // A preview: the process's environment as the launcher reads it before it starts GStreamer.
  if (renders)
    if (const auto unprepared = PreviewNotPrepared(launch))
      return *unprepared;
  return std::string();
}

// What the launcher gives a launch with a preview before GStreamer starts (AmdPipelineApp.cpp), for a
// launch the start-up has opened: the pictures are imported through EGL, which GStreamer's GL does not
// choose for an X11 window by itself; a launch that draws into no window makes none, on the display the
// preview's side opens for it; a window the launch names is an X11 window, also in a session of another
// window system; and Xlib is told that threads use it. The record keeps that the launch draws.
void PrepareThePreview(const hm::program::AmdPipelineOptions& launch) {
  g_setenv("GST_GL_PLATFORM", "egl", TRUE);
  const auto environment = hm::application::amd::ReadPreviewEnvironment();
  if (environment.ok() && environment->offscreen) {
    g_setenv("GST_GL_WINDOW", "surfaceless", TRUE);
    g_setenv("GST_GL_API", "gles2", TRUE);
  } else if (launch.window || !launch.preview_windows.empty()) {
    g_setenv("GST_GL_WINDOW", "x11", TRUE);
  }
  XInitThreads();
  record.draws = true;
}

// `--time-limit` as the AMD command line gives it: seconds, or hours, minutes and seconds.
uint64_t time_limit_ns = 0;

gboolean TakeTimeLimit(const gchar*, const gchar* value, gpointer, GError** error) {
  try {
    const uint64_t time = hm::hhmmss_to_nanoseconds(value);
    if (time == 0 || time > static_cast<uint64_t>(INT64_MAX)) {
      g_set_error_literal(
          error,
          G_OPTION_ERROR,
          G_OPTION_ERROR_BAD_VALUE,
          time == 0 ? "Time limit must be positive" : "Time exceeds the signed video clock");
      return FALSE;
    }
    time_limit_ns = hm::hhmmss_to_nearest_nanoseconds(value);
    return TRUE;
  } catch (const std::exception& problem) {
    g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --time-limit: %s", problem.what());
    return FALSE;
  }
}
} // namespace

const hm::application::amd::StartUpRecord& hm::application::amd::StartUpKept() {
  return record;
}

void hm::application::amd::SayStartUpRecord() {
  // The installed libraries can lack what a pipeline needs. Say when they are in use, so that a later
  // failure has its cause beside it, in the launcher's words.
  for (const auto& note : record.runtime_notes)
    g_printerr("AMD runtime: %s. `make perf-rocm` prepares the private builds.\n", note.c_str());
  if (record.va_driver)
    g_printerr("AMD session: %s.\n", record.va_driver->c_str());
}

const char* hm::application::BackendName() {
  return "amd";
}

std::optional<int> hm::application::StartUp(int argc, char* argv[]) {
  record = {};
  // The decode benchmark reads its own command line, as in the launcher.
  const bool decode_benchmark = argc >= 2 && std::strcmp(argv[1], "--benchmark-decode") == 0;
  auto options = decode_benchmark
      ? absl::StatusOr<hm::program::AmdPipelineOptions>(absl::UnknownError(""))
      : hm::program::ParseAmdPipelineOptions({argv, argv + argc}, /*help=*/false, /*shared_application=*/true);
  const bool cleanup = options.ok() && options->clean != hm::program::AmdCleanMode::kNone;
  if (!cleanup) {
    // Before diagnostics, so that the process this may execute again owns the only report.
    if (const auto runtime = hm::gpu::UseAmdRuntime(argv, &record.runtime_notes, &record.va_plugin); !runtime.ok()) {
      std::cerr << "hstream-cli runtime setup failed: " << runtime << '\n';
      return amd::kRefusedLaunch;
    }
    // A session set up for another vendor's GPU can name its VA driver for every process.
    record.va_driver = hm::gpu::UseAmdVaDriver();
    // The configurator and the stream mux's bin read which mux a launch has: the replacement, unless the
    // caller chose.
    if (!hm::pipeline_internal::configure_streammux_runtime_environment()) {
      std::cerr << "hstream-cli runtime setup failed: could not select the replacement stream mux\n";
      return amd::kRefusedLaunch;
    }
  }
  if (cleanup)
    return CleanUp(argv, std::move(options));
  if (AsksAQuestion(argc, argv))
    return std::nullopt;
  if (!decode_benchmark) {
    if (NamesACleanup(argc, argv)) {
      // A cleanup's word in a line that is no valid cleanup: the parser's error where it has one. Where the
      // parser read the word as another option's value the line is a launch, and is refused as one below,
      // in the capture program too: the application would read the line again, with its own table.
      if (!options.ok())
        return CleanUp(argv, std::move(options));
    } else if (Captures() && !ForcesReconfiguration(argc, argv)) {
      // A capture goes on, but not one that would have the application clean the game first.
      return std::nullopt;
    } else if (const auto playback = Playback(argc, argv, options)) {
      // A playback of a saved game into a sink that discards, the stitched panorama's or Program's: it goes
      // on, or is refused by name for what the application would have to do first or does not do yet.
      if (playback->empty()) {
        // The application asks for its converter by the saved name: from here the build's one converter
        // serves both names.
        hm::deepstream::UseOneVideoConverter();
        if (options->sinks.count("RENDER"))
          PrepareThePreview(*options);
        return std::nullopt;
      }
      amd::SayUnsupported("hm::application::StartUp", playback->c_str());
      return amd::kRefusedLaunch;
    }
  } else {
    // The decode benchmark ends here, as it ends in the launcher's main (BenchmarkLaunch.h, unit 31c).
    return amd::FinishDecodeBenchmark(argc, argv, record.va_plugin);
  }
  std::string asked;
  for (int index = 1; index < argc; ++index)
    asked += std::string(asked.empty() ? "" : " ") + argv[index];
  const std::string what = "starting a launch" + (asked.empty() ? std::string() : ": " + asked);
  amd::SayUnsupported("hm::application::StartUp", what.c_str());
  return amd::kRefusedLaunch;
}

GOptionEntry hm::application::TimeLimitOption() {
  time_limit_ns = 0;
  return {
      "time-limit",
      't',
      0,
      G_OPTION_ARG_CALLBACK,
      reinterpret_cast<gpointer>(+TakeTimeLimit),
      "Completed video duration",
      "SECONDS|HH:MM:SS"};
}

uint64_t hm::application::TimeLimitNanoseconds() {
  return time_limit_ns;
}

bool hm::application::TakeCommandByte(char* out) {
  // On AMD a command is acted on when its line has ended, as the AMD launcher acts on one: a `q` is a
  // stop once the newline after it has come, and not before. The bytes of a line are kept until then
  // and handed on in order, the newline last. A line that is longer than any command is handed on as it
  // stands: the application says of it what it says of a command that is too long.
  // Asked on the application's main thread alone, by its input poll.
  static constexpr size_t kLongestLine = 4096;
  static std::string line, ended;
  static size_t next = 0;
  if (!out)
    return false;
  if (next >= ended.size()) {
    ended.clear();
    next = 0;
    char byte = 0;
    while (ended.empty() && hm::TakeReadyByte(STDIN_FILENO, &byte)) {
      line.push_back(byte);
      if (byte == '\n' || line.size() > kLongestLine)
        ended.swap(line);
    }
    if (ended.empty())
      return false;
  }
  *out = ended[next++];
  return true;
}
