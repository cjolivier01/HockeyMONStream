#pragma once

#include <string>
#include <vector>

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/VaProgramSink.h"

namespace hm::program {
// One consumer of the cropped Program picture. Each has its own VA surfaces
// and, when the game has recorded audio, its own reader of that track.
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
};

struct StreamingProgramRequest {
  const ProgramLaunchConfig& launch;
  // Geometry and tone of the cropper's one picture. Every output is a copy of it.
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
};

struct StreamingProgramResult {
  // Pairs that every output accepted.
  uint64_t frames, tracks;
  // Why the run ended: "source-eos", "end-boundary", "time-limit" or "interrupted".
  const char* reason;
};

// Returns only after graph and mux EOS and GPU teardown. The application
// retains its anonymous archives and game claim until it decides to commit.
absl::StatusOr<StreamingProgramResult> RunStreamingProgram(const StreamingProgramRequest& request);
} // namespace hm::program
