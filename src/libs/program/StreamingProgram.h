#pragma once

#include <string>
#include <vector>

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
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
  // takes the audio and writes nothing.
  VaProgramSinkKind kind;
  int width, height;
  // Archives only. output_fd is the caller's empty, writable regular file.
  unsigned bitrate_kbps, keyframe_interval;
  int output_fd;
  // The filter that fits Program to this output. An output without one takes
  // the nearest pixel, which copies a picture of Program's own size.
  std::optional<ArchiveInterpolation> interpolation;
  // The stitched archive: an HEVC archive of the uncropped panorama, taken
  // after the stitcher and not from the cropper. width and height are the
  // panorama as the selected encoder takes it, and interpolation is set.
  bool panorama = false;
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
// retains its anonymous archives and game claim until it decides to commit.
absl::StatusOr<StreamingProgramResult> RunStreamingProgram(const StreamingProgramRequest& request);
} // namespace hm::program
