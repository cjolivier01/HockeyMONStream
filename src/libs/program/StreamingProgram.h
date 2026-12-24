#pragma once

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "hstream/src/libs/common/PreviewResolution.h"
#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/pipeline_controller/GstPropertyService.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/PreviewOverlayRuntime.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramDiagnosticDrawing.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramRinkFraming.h"
#include "hstream/src/libs/program/VaProgramBridge.h"
#include "hstream/src/libs/program/VaProgramSink.h"

namespace hm::program {
// One consumer of the run's pictures: of the cropped Program picture, or of the
// uncropped panorama. Each has its own VA surfaces and, when the game has
// recorded audio, its own reader of that track.
struct StreamingOutput {
  std::string name; // The launch's sink name, for diagnostics.
  // kHevcMp4 or kH264Mp4 writes an archive. kDiscard converts the picture,
  // takes the audio and writes nothing. kPreview shows the picture in a
  // window, as the request's preview says. A run has at most one preview of
  // Program, which plays the audio, and with it at most one of the panorama
  // and one of each camera.
  VaProgramSinkKind kind;
  int width, height;
  // Archives only. output_fd is the caller's empty, writable regular file.
  unsigned bitrate_kbps, keyframe_interval;
  int output_fd;
  // The filter that fits Program to this output. An output without one takes
  // the nearest pixel, which copies a picture of Program's own size.
  std::optional<ArchiveInterpolation> interpolation;
  // The uncropped panorama, where another output takes the cropper's picture.
  // An archive of it is the stitched archive: HEVC, taken after the stitcher.
  // width and height are the panorama as the selected encoder takes it, and
  // interpolation is set. A preview of it is the Stitched preview: taken
  // after the play tracker, with the frame's tracked players, at the size
  // the desktop's preview budget allows (hm::preview::NativePreviewSize with
  // StreamingPreview::resolution), or at FittedPreviewSize where the caller
  // gives no budget. It is shown as it comes and has no audio: the Program
  // preview keeps the run's pace and its sound.
  bool panorama = false;
  // A source channel's preview: camera 0's or camera 1's picture as the
  // stitcher is given it, corrected and in packed RGB, at the size the same
  // rule gives that picture. It is shown as it comes, has no audio, and
  // nothing is drawn on it. Not with `panorama`. Otherwise -1.
  int camera = -1;
};

// A picture as a Stitched or source preview shows it where the caller gives
// no preview budget: fitted inside the Program picture's size in the
// picture's own shape, with even sides, and never enlarged. With a budget,
// Program's size does not bound such a preview.
absl::StatusOr<std::pair<int, int>> FittedPreviewSize(int width, int height, int program_width, int program_height);

// The previews: the outputs of kind kPreview.
struct StreamingPreview {
  // The X11 window Program is drawn in, or zero for a window of the sink's own.
  uintptr_t window;
  // An offscreen display's context, where the preview draws into no window,
  // or null. The caller's, and it outlives the run.
  GstContext* gl_context;
  // Paced to the source clock. Otherwise pictures are shown as they come.
  bool realtime;
  // The recorded audio starts muted.
  bool muted;
  // The desktop's preview channels that have a window, and the one the run
  // starts on, where the run was launched with them. The run then answers
  // `@set-preview-active` and reports the first picture a selection shows.
  // Empty: a plain window, shown from the first picture on.
  std::set<std::string> channels;
  std::string active;
  // The reviewed rink map each preview draws, with the desktop's run number,
  // or none. It is the previews' own: archives take the request's.
  std::optional<VaBridgeRinkMap> rink_map;
  // The X11 window the Stitched preview is drawn in, or zero for a window of
  // the sink's own. Read where an output is the Stitched preview.
  uintptr_t stitched_window = 0;
  // The same for each camera's preview, read where an output is that one.
  std::array<uintptr_t, 2> camera_windows{};
  std::optional<hm::preview::DesktopResolution> resolution;
  std::optional<std::pair<unsigned, unsigned>> overlay_reference;
  // The launch may ask for the Players layer alone, as on the default AMD
  // runner. `@set-preview-overlays` with the Play or the Rink layer is then
  // answered as that runner answers it, `unsupported-layer`, and changes
  // nothing. The desktop keeps a layer a run has taken as its choice for the
  // next launch, which may be one that is refused it.
  bool players_layer_only = false;
};

// A run that records the play tracker's DriveGPT database.
struct StreamingTelemetry {
  // The database's working directory, and the game's name the database
  // carries and is named by; empty, the play tracker names it after the
  // directory. Neither may hold ';' or '='.
  std::filesystem::path directory;
  std::string game_id;
  // The `hstream-run-configuration-v1` archive stored with the run, given the
  // time of the run's first pair on the synchronized game clock. The
  // recording's samples count their time from that pair.
  std::function<std::string(GstClockTime first_sample)> run_configuration;
};

// Where a run stands once every output has taken one more pair.
struct StreamingProgress {
  // The run's place from the requested start, and its horizon: the end of
  // the recording, of the clip, or of the time limit. A forward seek can take
  // a run with a time limit past its horizon, since the limit counts video.
  uint64_t position_ns, horizon_ns;
  // The pair's own length, and the pair clock's rate.
  GstClockTime duration;
  int fps_n, fps_d;
  // The newest reset request the run has acknowledged.
  uint64_t generation;
};

struct StreamingProgramRequest {
  const ProgramLaunchConfig& launch;
  // Geometry of the cropper's one picture, and the tone the stitcher gives
  // the panorama under it. Every Program output is a copy of that picture;
  // the stitched archive takes the panorama.
  const ProgramOutputConfig& program;
  const std::vector<StreamingOutput>& outputs;
  const ProgramCalibrationRequest& calibration;
  gpu::VaStereoVideo& reader;
  // The recorded track every output reads and every archive carries, or null
  // for video alone.
  const ProgramAudioConfig* audio;
  GstClockTime audio_offset, start;
  // With neither bound the run ends with the recording.
  std::optional<GstClockTime> limit, clip_end;
  std::function<bool()> abort, drain;
  std::function<void()> stop, poll_owner;
  // Null: the run records nothing.
  const StreamingTelemetry* telemetry = nullptr;
  // The reviewed rink map that every archive draws on its own pictures, or
  // null. The play tracker then leaves each frame its tracked players, which
  // the map shows. A discarded picture is not drawn on.
  const VaBridgeRinkMap* rink_map = nullptr;
  // The rink-aware adjustments the Program camera makes over its native
  // trajectory, or none. The play tracker prepares the game's reviewed rink
  // map itself and stops the run when the map does not fit a frame.
  std::optional<ProgramRinkFraming> rink_framing;
  // Called once every output has ended, with the count of pairs the run
  // completed, before the run is declared complete and before a recording is
  // told its outcome. An error fails the run. A run that records and writes
  // an archive is refused at its start without one.
  std::function<absl::Status(uint64_t frames)> verify;
  // The run's playback record. `progress` is called for each pair every
  // output has taken, in the pairs' order and one call at a time, from an
  // output's thread. `reset_rates` is called from the run's own thread when
  // rates measured so far no longer hold: when the run is ready for its first
  // pair, at a resume, and at a reset request newer than the last. Both are
  // required.
  std::function<void(const StreamingProgress&)> progress;
  std::function<void()> reset_rates;
  // Required with an output of kind kPreview, and refused without one.
  const StreamingPreview* preview = nullptr;
  // The previews' diagnostic layers: the selection the run starts with, and
  // the one `@set-preview-overlays` last changed it to. Required. This runner
  // draws the Players, Play and Rink layers, on Program and on Stitched.
  pipeline_internal::PreviewOverlayRuntimeState* overlays = nullptr;
  // The diagnostic drawing the shared cropper and play tracker are asked for.
  // The players' boxes are drawn on the Program picture, which every Program
  // output then carries.
  ProgramDiagnosticDrawing drawing{};
  // Which properties `@set-property` and `@set-properties` may change, by the
  // element's name and the property's. The stitcher is `hmstitcher0`, the
  // play tracker `dsplaytracker0` and the cropper `playcropper0`, the names
  // the desktop addresses. Without this the two commands are refused.
  std::function<bool(std::string_view, std::string_view)> runtime_property;
  // At a seek, gives the play tracker the camera a recording of the game
  // holds for the new place. It is called with that place on the game's
  // clock, with the generation of the stitched output the run is on, which a
  // live rotation changes, and with what hands a recorded state to the play
  // tracker, which says whether the play tracker took it. It reports what it
  // found. Without it, or where it finds nothing, the camera stays where the
  // run left it.
  std::function<void(uint64_t, const std::string&, const std::function<bool(const std::string&)>&)> seed_camera;
  // Given the graph's elements and links once the graph plays, and again
  // after a seek has replaced the cameras' elements. For a terminal screen
  // that shows the graph.
  std::function<void(const pipeline::GstPipelineGraphInfo&)> topology;
  // During calibration playback the primary output is the whole panorama.
  // It owns the monitor audio and clock; optional camera previews stay on
  // their source taps. The graph has no Program analytics or cropper.
  bool stitching_only = false;
  // Called each time the cropper begins to wait for the operator's
  // scoreboard corners, from the cropper's thread, before the selector is
  // prepared. The graph plays then: it has brought a picture as far as the
  // cropper. The pair that picture belongs to, and `progress` with it, waits
  // for the operator.
  std::function<void()> selecting;
};

struct StreamingProgramResult {
  // Pairs that every output accepted.
  uint64_t frames, tracks;
  // Why the run ended: "source-eos", "end-boundary", "time-limit" or "interrupted".
  const char* reason;
  // The closed database of a run that recorded and completed. A run that fails
  // or is aborted leaves its database marked failed, and returns no result.
  std::filesystem::path telemetry;
};

// Returns only after graph and mux EOS and GPU teardown. The application
// retains its uncommitted archives and game claim until it decides to commit.
absl::StatusOr<StreamingProgramResult> RunStreamingProgram(const StreamingProgramRequest& request);
} // namespace hm::program
