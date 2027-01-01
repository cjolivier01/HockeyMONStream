#pragma once

#include <filesystem>
#include <optional>
#include <string>

#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-cli/amd_sides/ProgramLaunch.h"

// What the AMD start-up does for a benchmark (Startup.cpp calls these): the decode benchmark, which ends in
// the start-up, and the detection benchmark's line, which goes on to the application.
//
// The decode benchmark: `--benchmark-decode GAME ...` selects the runtime as every launch does and is then
// finished as the AMD launcher's main finishes it, under diagnostics of its own: GStreamer starts, the VA
// plugin has to be the selected runtime's, and the shared benchmark reads its own command line and decodes.
// It claims no game and writes nothing into one.
//
// The application's detection benchmark is its stitched playback with the detector on every frame, into
// the sink that discards: `--benchmark-detection` on a line that is otherwise a playback's, with a time
// limit and without the stage's flag, which the application sets for itself. The start-up reads such a
// line as the stitched playback's from its table of options on, and so opens it under the stitched
// playback's rules for the line's words, its environment and its game (the saved output's rotation, the saved
// maps' canvas, a rotation left authorized, of the calibration's settings only what a line may name; a game it
// would calibrate or turn is refused by name) and refuses it in the stitched playback's words (settings that do
// not resolve are "a stitched playback whose settings do not resolve"). Of what the AMD launcher's own benchmark ends a
// launch for, three things are refused here before the claim, in the launcher's words, read from the
// resolved launch: a stitched output that is rotated, a launch whose stitching is off, and a launch that
// replays a recording, which has no detector to measure.
//
// What the start-up does not see meets model preparation, behind the claim: a detector the AMD build does
// not prepare (a prebuilt precision). What the detector's section asks is asked before the claim (unit 30a).
// Such a launch leaves its game as a playback leaves it, and no claim. The detector's interval is not among
// these: the application writes the section's interval as 0 for a benchmark's pipeline before the models
// are prepared (DetectionBenchmark.h of the application), and the section's number stands in the inference
// file's place (DetectorRequest.h), so a benchmark's detector reads every frame whatever interval the
// launch's settings or the inference file name.
//
// `--benchmark-stitching` is no option of the application's: its stitching benchmark is the stitched
// playback's own line, and a line that holds the word is refused as any launch the start-up does not open.
// docs/gpu-backend-one-application-plan.md, unit 31c.
namespace hm::application::amd {

// The decode benchmark, from the diagnostics it starts to its status: what the AMD launcher's main does for
// `--benchmark-decode GAME ...` once the runtime is selected (AmdPipelineApp.cpp), for a launch that ends in
// the start-up. `selected_va_plugin` is the file the runtime's selection chose for the VA plugin
// (StartUpRecord.h). The diagnostics are a cleanup's with two handlers more: what the benchmark says through
// g_print and what GLib or GStreamer logs go into the log, the second by the launcher's handler. Then the
// launcher's statements: GStreamer starts, the VA plugin has to be the one the selection chose, loaded from
// that file, and the shared benchmark decodes. A benchmark on another VA plugin gives numbers nobody can tell
// from right ones. amd_benchmark_text_test holds that handler, the statements from gst_init on and the file
// the start-up hands over to the launcher's text.
int FinishDecodeBenchmark(int argc, char* argv[], const std::filesystem::path& selected_va_plugin);

// The launch a line is read as from the start-up's table of options on: `launch` itself where its line is
// no detection benchmark's; the stitched playback's, which is the stage the application plays for a
// benchmark, where it is a benchmark the application can be asked for; nothing where it is one it cannot be
// asked for, so that the line is refused as any launch the start-up does not open. A benchmark is asked
// for into the sink that discards alone and with a time limit: the application asks a limit of a
// benchmark, and the launcher's takes a clip's end for one where the application does not. The launcher's
// parser has refused the stage's flag beside the benchmark's.
std::optional<hm::program::AmdPipelineOptions> ReadAsItsPlayback(const hm::program::AmdPipelineOptions& launch);

// The detection benchmark's flag by its long name: both option tables take it bare.
inline constexpr char kDetectionBenchmarkFlag[] = "benchmark-detection";

// What the AMD launcher's benchmark ends a launch for, in its words (AmdPipelineApp.cpp, RunBenchmark);
// amd_benchmark_text_test holds each to the launcher's text.
inline constexpr char kBenchmarkIsUnrotated[] =
    "A benchmark measures the unrotated stitch: its settings rotate the stitched output "
    "(stitching.post_stitch_rotate_degrees)";
inline constexpr char kBenchmarkIsStitched[] = "The detection benchmark measures stitched frames";
inline constexpr char kBenchmarkNeedsADetector[] =
    "The detection benchmark needs a detector: turn off historical telemetry reuse";

// Why the one application does not run the detection benchmark of a resolved launch, as the words of a
// refusal; nothing where it runs it. "a benchmark the AMD launcher refuses: ..." with the launcher's
// sentence for a rotation, for stitching that is off and for a replay, and with the reader's own words for
// a rotation or a replay's selection that does not read.
std::optional<std::string> DetectionBenchmarkNotRun(const ProgramLaunch& launch);

} // namespace hm::application::amd
