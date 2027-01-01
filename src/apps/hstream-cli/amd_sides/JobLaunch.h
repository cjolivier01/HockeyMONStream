#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

// The exported job, at the start of a launch of the one application on AMD: what the start-up reads of a line
// that holds the job's flag, `--encode-job`, before the game is claimed. It is the line `hstream-job` writes
// into a script, which `hstream-finalize` runs under a manifest:
//
//   hstream-finalize --game-dir GAME --new-run [--options K=V]... --
//     hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE [the saved recipe's words]
//         --enable-sinks=ENCODE_FILE[,ENCODE_PROGRAM_4K_FILE][,ENCODE_PROGRAM_MOBILE_FILE][,ENCODE_STITCHED_FILE]
//         --encode-job [--options=hstream_ui.job.capture_telemetry=true|false] [--options=pipeline.hmaudio.enable=1]
//
// The start-up reads such a line as the managed run into archives that it already opens (Startup.cpp, item
// 8), plus one flag. What the flag makes of a launch in the application's own files is little under a
// manifest, where every sink of the line is a file encoder (Configurator::configure_encode_job, and the
// option's own tests in PipelineApp.cpp):
//
//   every sink that is no file encoder is switched off: the line has none, and the launch's options and
//   overlay name no sink's switch (CalibrationLaunch.h, LineNamesItsSinksOrSources);
//
//   `show` of the stitcher, the play tracker and the cropper is set to nought: that only takes away what a
//   layer switched on;
//
//   the launch never takes the paced default of `playback.realtime`. On AMD the pace is read by a preview
//   and by the sides' record of a graph that calibrates, which is kept or made again by it
//   (CalibrationRecord.h): a job has no preview, and a job that calibrates and is opened makes a rink mask in
//   passes of their own, which no pace keeps or makes again: the job of a game short of its mask, and
//   Program's job that turns the saved output (JobNotPlayedYet, below);
//
//   the job's telemetry is resolved as a managed run's is (Configurator::configure_job_telemetry), which a
//   managed run without the flag asks too.
//
// So a job of a game that plays is the managed run the start-up read, or narrower, and never wider. Four
// things make it another launch, and each is held here by the line's own words and the environment, refused
// by its name:
//
//   the flag beside a benchmark's flag, the frames' materialization or a player scan's words. The first two
//   the application's own parser refuses, in the sentences said here; a scan writes its report and no archive;
//
//   a sink that is no file encoder among the line's, or no sink at all: the application would switch the
//   first off unseen and refuses the second, in the sentence said here;
//
//   the panorama's line (`--stitching-calibration-only`) with a Program archive, which the application
//   refuses, in the sentence said here;
//
//   no manifest: without one the application names its working files `.mp4`, records by default into the
//   output root and publishes nothing, which is no managed run and no launch the start-up reads; and a
//   browser's watch (`HSTREAM_BATCH_PREVIEW_DIR`, whatever it holds), for which the application switches
//   the WebRTC sink on.
//
// The AMD launcher's parser has no word for the flag, so the reading of the line that every other question
// of the start-up asks is made of the line without it (WithoutTheJobsFlag). No line of the launcher's parser
// changes for it.
//
// The stitched-only job is the panorama's line into the stitched archive alone, which the exporter writes
// wherever the one encoder of a job is the stitched archive:
//
//   hstream-cli-one -g GAME --enable-sources=URI-MULTIPLE [the saved recipe's words] --stitching-calibration-only
//       --enable-sinks=ENCODE_STITCHED_FILE --encode-job --options=hstream_ui.job.capture_telemetry=false
//
// The application plays it as a stitched playback whose one sink is that archive, and its run publishes the
// archive and no recording. The launcher's parser takes no archive on the panorama's line, so the reading
// is made of the line without the flag and without the stage's word, Program's line into the stitched
// archive alone, and the start-up puts the stage back on what the parser read (IsTheStitchedOnlyJob,
// WithoutTheJobsFlagAndTheStage). What the start-up asks of a stitched playback it asks of that reading, and
// of Program's line's questions the four that an archive in a managed run owes: the launcher's outputs'
// settings (`runtime.amd.output`) and the rink map's (`output.rink-map`), both of which the sinks' side
// resolves when it makes the archive's sink, behind the claim, the second to draw the game's map by
// (ArchiveRinkMap.h); what the outputs do not write of the archive's sink (a container, a profile); and the
// manifest's kind.
//
// Two things the application would end a job for in its own sentence are refused before the claim as forms
// of a line, of a job's line as of any other (unit 31h, LaunchForms.h): settings that switch
// `pipeline.application.complete-configuration` off ("An encoding job requires a game and complete
// configuration"), and a structural file that is the bundled one under a name that ends in neither `.yaml`
// nor `.yml`, which the application's parser refuses of a job.
// docs/gpu-backend-one-application-plan.md, units 31g and 31j.
namespace hm::application::amd {

// The job's flag by its long name: both the application's table and the exporter write it bare.
inline constexpr char kJobFlag[] = "encode-job";

// The application's sentences that JobLineRefused says a second time, as the application says them.
inline constexpr char kJobNeedsAFileEncoder[] = "An encoding job requires at least one enabled file encoder";
inline constexpr char kPanoramaJobSavesTheStitchedArchive[] =
    "Stitching Calibration encoding jobs can only save Archive Stitched";
inline constexpr char kBenchmarkPublishesNothing[] =
    " needs a time limit and cannot run calibration, cleanup, scans, previews, pacing or publication";
inline constexpr char kMaterializationPublishesNothing[] =
    "Frame materialization cannot run previews, publication, scans, masks or cleanup";

// The application's statements those sentences and the tests around them stand in, as they are written in
// configurator.cpp and in PipelineApp.cpp: which sinks are file encoders, the test of a browser's watch, the
// two refusals of configure_encode_job and its one call, for every stage's pipeline, and the option's tests
// beside a benchmark and beside the frames'
// materialization. amd_job_launch_test holds each to standing once in its source, so that a change of a
// listed statement, here or there, is seen. A statement the application adds beside one is not: the lists
// hold what they name.
inline constexpr const char* kJobConfiguratorStatements[] = {
    "const bool watch = std::getenv(\"HSTREAM_BATCH_PREVIEW_DIR\") != nullptr;",
    "const bool encoder = type == sink_schema::kEncodeFile || type == sink_schema::kEncodeStitchedFile ||",
    "type == sink_schema::kEncodeProgram4KFile || type == sink_schema::kEncodeProgramMobileFile;",
    "if (stitching_calibration_only && is_enabled(sink) && type != sink_schema::kEncodeStitchedFile)",
    "return absl::InvalidArgumentError(\"Stitching Calibration encoding jobs can only save Archive Stitched\");",
    "return absl::InvalidArgumentError(\"An encoding job requires at least one enabled file encoder\");",
    "if (encode_job_ && hm::publication::EnvironmentManifest().empty())",
    "HM_RETURN_IF_ERROR(configure_encode_job(pipeline, stitching_calibration_only));",
};
inline constexpr const char* kJobApplicationStatements[] = {
    "render_window_id_ || headless_render_video_ || encode_job_ || show_ || show_scaled_scale_ > 0 ||",
    "std::string(benchmark_detection_ ? \"The detection benchmark\" : \"The stitching benchmark\") +",
    "\" needs a time limit and cannot run calibration, cleanup, scans, previews, pacing or publication\");",
    "!ui_preview_window_ids_.empty() || encode_job_ || show_ || show_render_scale_ >= 0)",
    "\"Frame materialization cannot run previews, publication, scans, masks or cleanup\");",
};

// The application's statements a job's rink mask in passes stands on (unit 31j, JobNotPlayedYet), as they
// are written in PipelineApp.cpp and IN THEIR ORDER there: the settings' pace is asked of a launch that is
// no job's; the configurator is handed the line's own stage and never "this stage is a pass", so that
// configure_encode_job asks of a pass of Program's job what it asks of Program's line; and the pass's
// pipeline is shaped after the configurator, by the application's own function, which leaves it the sink
// that discards alone (StitchingCalibrationMode.h, which the start-up's own shaping of a pass calls:
// CalibrationLaunch.h, PipelinesOf). amd_job_launch_test holds each to standing once and the three to
// their order. The configurator's call of configure_encode_job for every stage is a statement of the list
// above.
inline constexpr const char* kJobPassStatements[] = {
    "(!encode_job_ && !headless_render_video_ && !benchmark_detection_ && !benchmark_stitching_only_ &&",
    "stitching_calibration_only_ || int8_sample_output_,",
    "hm::pipeline_internal::configure_rink_mask_preparation_pipeline(",
};

// Whether a word of the line is the job's flag: `--encode-job`, bare, behind the program's own name. A
// flag that is given a value is none to the start-up's reading of a playback's line (IsAPlaybackLine).
bool LineHoldsTheJobsFlag(int argc, char* argv[]);

// The line without the job's flag, the program's own name first: what the AMD launcher's parser is handed
// for a job's line. Asked of a line whose every word is a playback's option or its value in a form both
// option tables read alike (the start-up's IsAPlaybackLine), where a value that stands as a word of its
// own begins with no dash: on such a line every word that is the flag as it is written is the flag,
// wherever it stands and however often.
std::vector<std::string> WithoutTheJobsFlag(int argc, char* argv[]);

// Whether the line is the stitched-only job's: the job's flag and the stage's, `--stitching-calibration-only`,
// each bare, and the stitched archive the one sink of the line's last list. The exporter writes that line
// wherever the one encoder of a job is the stitched archive.
bool IsTheStitchedOnlyJob(int argc, char* argv[]);

// The stitched-only job's line without the job's flag and without the stage's: Program's line into the
// stitched archive alone, which is what the AMD launcher's parser is handed for it. That parser takes no
// archive on the panorama's line; the start-up reads the line with it as far as the parser goes and puts
// the stage back on what it read. Asked of a line as WithoutTheJobsFlag is.
std::vector<std::string> WithoutTheJobsFlagAndTheStage(int argc, char* argv[]);

// What a line that holds the job's flag says that the one application does not play as a job, as the words
// of a refusal, or nothing: for a line without the flag, and for a job's line that holds none of these.
// `argc`, `argv`: a playback's line as IsAPlaybackLine takes one, read here by its words: the launcher's
// parser is not asked about the flag. `variable`: the environment; none: the process's.
//
// Asked before the launcher's reading of the line is looked at, in this order:
//
//   "an encode job that is a benchmark (--encode-job with --benchmark-detection|--benchmark-stitching-only):
//   The detection|stitching benchmark needs a time limit and cannot run calibration, cleanup, scans, previews,
//   pacing or publication": the application's sentence, the detection benchmark's where the line has both;
//
//   "an encode job that materializes selected frames (--encode-job with
//   --stitching-materialize-selected-frames): Frame materialization cannot run previews, publication, scans,
//   masks or cleanup": the application's sentence;
//
//   "an encode job that scans for players (--encode-job with OPTION): a player scan writes its report and
//   no archive", by the first of the scan's five options the line holds;
//
//   "an encode job with no file encoder (--enable-sinks names none): An encoding job requires at least one
//   enabled file encoder", the application's sentence, for a line whose sinks' list is empty or not there;
//
//   "an encode job's line that names a sink that is no file encoder (SINK): a job writes archives alone
//   (ENCODE_FILE, ENCODE_PROGRAM_4K_FILE, ENCODE_PROGRAM_MOBILE_FILE, ENCODE_STITCHED_FILE)", by the first
//   such name of the line's list, as it is written: an empty name, a name in another case and a name with a
//   blank are each no file encoder's;
//
//   on the panorama's line (`--stitching-calibration-only`): "a Stitching Calibration encode job with a
//   Program archive (--encode-job with --stitching-calibration-only and SINK): Stitching Calibration encoding
//   jobs can only save Archive Stitched", the application's sentence, by the first archive of the list that
//   is not the stitched one. The stitched archive alone is the stitched-only job, which nothing here
//   refuses;
//
//   "an encode job outside a managed run (--encode-job without HSTREAM_JOB_MANIFEST): run the script
//   hstream-job exports", where the manifest is not named or its name is empty, as the publication reads it;
//
//   "watching a batch run in a browser (--encode-job under HSTREAM_BATCH_PREVIEW_DIR): export the job
//   without --watch-program", where the variable is set, whatever it holds: the application asks no more.
//
// Where the line names its sinks twice the last list is read, as both option tables keep the last of an
// option that is given twice; the start-up opens no line that names them twice.
std::optional<std::string> JobLineRefused(
    int argc,
    char* argv[],
    const std::function<const char*(const char*)>& variable = {});

// A job is played of a game that plays, of a game that is short of its rink mask alone where the mask is of
// a selected time, and at a rotation that turns the saved output (unit 31j). JobNotPlayedYet says what a
// launch with the job's flag does that no launch with it has played, as the words of a refusal, and nothing
// for a launch that is played. It leans on no other question of the start-up: what it refuses stays refused
// whatever another unit opens of the same line without the flag.
//
// THE MASK IN PASSES. A rink mask of a selected time is made in passes of their own, before the graph the
// line asks for (PipelineApp.cpp, `rink_mask_preparation_`). With the flag the application's configurator
// still shapes every stage's sinks by it (Configurator::configure_encode_job, which switches off every sink
// that is no file encoder), and for a pass the application then shapes the pipeline itself, after
// everything of the launch (configure_rink_mask_preparation_pipeline, down to use_only_fake_sink): every
// `sink*` and every `hmaudio*` section off and one sink that discards. So a pass of a job has the sink
// that discards alone and no audio branch, as a pass of the line without the flag has, whatever the line's
// own switch of the recorded sound says; and no pace keeps a pass or makes it again. The graph that follows
// is the job's own, of a game that plays. Such a job is played by both roles (the job's case
// `mask_passes`), and nothing here refuses it.
//
// THE TURN. A job at a rotation that is not the saved output's is its line's launch that turns (unit 30c,
// TurnedLaunch.h): the configurator drops the game's saved rink mask, stitched still and scoreboard corners
// once the game is claimed. The stitched-only job then plays the turned panorama into its archive and
// leaves the game without the three, as the panorama's line does. Program's job makes the turned output's
// mask, in passes where it is of a selected time, and plays; its corners are retired, so a board it draws
// or reads is asked for at its first picture, by the environment the job runs in, and the page there, behind
// the mask's passes and under an archive, is the scoreboard's own question to refuse (ScoreboardLaunch.h).
// Both are played by both roles (the job's cases `turned_stitched` and `turned_program`), and nothing here
// refuses a turn.
//
// What no launch with the flag has played stays refused by the job's name, "an encode job of a game that
// would be calibrated first: GAME (WHY): " and then, in this order:
//
//   "a job has no operator to answer a calibration's prompt (VARIABLES)", for a launch that calibrates, in
//   whatever way, while a prompt's variable asks for its prompt (PromptLaunch.h: the leveling's, the crop's
//   and the ice mask's review's, each at exactly `1`; a job exported with `--calibration-prompts` keeps
//   them). The stitching library waits for a prompt's answer with no deadline, and under a finalizer
//   nobody answers;
//
//   "a job plays a saved alignment, and makes a rink mask only where it is of a selected time, in passes of
//   its own", for a launch that makes its alignment;
//
//   "a job frames no saved alignment again", for a launch that frames the saved alignment again (a pending
//   view edit, saved or staged by the line: unit 30g, ViewEditLaunch.h), whichever graph frames it;
//
//   the sentence of a launch that makes its alignment once more, for one that calibrates in the graph it
//   asks for: a mask of the first frame, which the application makes in the line's graph and then keeps
//   that graph or makes it again by the pace, and a completion the environment asks for. Kept or made
//   again, from the recording's beginning or from later, at the settings' pace or not (the application
//   never takes the settings' pace for a job): no launch with the flag has played either;
//
//   "a job makes no rink mask again for a frame the game keeps at another precision than the launch
//   stitches at". The pass is the one a job plays, but the launch stitches at another precision than the
//   game's mask was made at (eight bits over a ten-bit frame, or ten over eight), and the AMD launcher,
//   whose control a job is held to, stitches at ten bits whatever a game says: no launch has played that
//   job;
//
//   "the launch's settings switch the stitcher's own rink mask off
//   (pipeline.hmstitcher.private-properties.calibrate-field-mask), so the application would make none and
//   the job would play without one", for Program's job that the start-up sees make its mask, of a game
//   short of one or at a turn, while the stitcher's own switch of the mask is off in the launch's resolved
//   pipeline. The start-up takes a mask to be made by the game's state and the mask's time; the
//   application also asks that switch, of whichever layer names it (StitcherOnePassConfig.h,
//   hm::StitcherCalibratesFieldMask, which the configurator asks of its pipeline and the start-up of the
//   launch's), and with it off makes no pass and no mask: the job's own graph would play a game without
//   one, which is not the job the start-up saw. On the panorama's stage the application writes the switch
//   itself, by the line's own word for the mask (StitchingCalibrationMode.h), so no layer's value decides
//   there and nothing is asked of it. The line without the flag is as it was: what the start-up does not
//   see of such a line is told with unit 30b (CalibrationRecord.h).
//
// What the start-up sees of a job's launch that decides it (CalibrationLaunch.h, SeeCalibration;
// StitchPrecision.h; PromptLaunch.h).
struct JobsCalibration {
  // The launch makes its alignment.
  bool solves = false;
  // It frames the saved alignment again.
  bool reframes = false;
  // It calibrates in the graph the line asks for.
  bool in_its_own_graph = false;
  // It makes a rink mask, by the game's state and the mask's time.
  bool masks = false;
  // The stitcher's own switch of the mask is off in the launch's resolved pipeline, on Program's line: the
  // application then makes none.
  bool stitcher_makes_no_mask = false;
  // It makes that mask only because the frame the game keeps of it is of another precision than the launch
  // stitches at.
  bool for_another_precision = false;
  // The prompts' variables that ask for their prompt, by name and joined with ", "; empty where none asks.
  std::string prompted;
  // The start-up's few words for why the launch calibrates.
  std::string why;

  bool Calibrates() const {
    return solves || reframes || in_its_own_graph || masks;
  }
};
std::optional<std::string> JobNotPlayedYet(const std::string& game, const JobsCalibration& seen);

struct ProgramLaunch;

// A job's scoreboard, on Program's line; the panorama's draws and reads none. A job's scoreboard is its
// line's: what the start-up asks of a scoreboard on every line (ScoreboardLaunch.h, unit 30d) it asks of a
// job, in the line's own words, with one refusal that is the job's own (below: behind a calibration).
//
// A board that is drawn at saved corners and a board that is read with a layout are played by a job as by
// every line into archives (unit 26): the job's archives are its managed run's, and a job that reads a
// board keeps the readings' timeline, which its run publishes as one file more.
//
// Corners nobody has chosen, on a job of a game that plays (unit 31j). The shared cropper answers a first
// picture without corners by its environment, and the exported script neither sets nor unsets the two
// variables it reads: a job runs with its caller's.
//   - A detached run (`HSTREAM_PROGRAM_BATCH=1`, which the cluster's stage that runs the exported script
//     sets): nobody is asked and nothing is saved, and the job plays without a scoreboard.
//   - Prompts disabled (`HM_NO_SCOREBOARD=1`): the four zeros that switch the scoreboard off are saved into
//     the game, and the job plays without one.
//   - Either of them with a reading layout in use: the run would end at its first picture, and the launch
//     is refused before the claim in the cropper's sentence (FirstPictureEndsTheLaunch).
//   - Neither: the selector's page opens at the job's first picture and the job waits for its operator for
//     as long as the page lives, thirty minutes. Under a finalizer the page's address is a line of the run's
//     log alone. That is the shared application's answer on both backends; an unattended job is run detached.
// Each is the answer of the same line without the flag, and nothing here refuses one.
//
// Behind a calibration (the mask's passes of unit 31j's second part, a turn of the saved output) no job has
// come to a first picture without corners, and the scoreboard's question refuses such a job
// (ScoreboardLaunch.h, ScoreboardLaunchNotOpened). With an operator to ask it is the line's own refusal, the
// page behind a calibration in a managed run. Run detached or with prompts disabled, with a board that is
// drawn and not read, it is the job's own ("an encode job whose scoreboard has no corners behind a
// calibration, with nobody to ask (--encode-job with VARIABLE=1): ...", and of a job that turns "... behind
// a turn of the saved output, with nobody to ask ..."), where the same line without the flag goes on; a
// board that is read with a layout is refused there as on every line, in the first picture's sentence,
// which is asked first.
//
// One use is not played by a job, and is refused by the job's name for a resolved launch, by the start-up's
// reading of a launch's scoreboard (ScoreboardLaunch.h, ReadScoreboardUse); nothing for any other launch:
//
//   "an encode job with a scoreboard from its own camera (--encode-job with rink.scoreboard.camera.enabled):
//   no launch has played a job with a scoreboard's camera".
//
// Nothing where that reading refuses the launch's settings: that is the line's own question's to say, in
// the launcher's words.
std::optional<std::string> JobsScoreboardNotPlayed(const ProgramLaunch& launch);

} // namespace hm::application::amd
