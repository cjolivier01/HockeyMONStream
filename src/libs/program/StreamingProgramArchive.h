#pragma once

#include "hstream/src/libs/gpu/vaapi/VaStereoVideo.h"
#include "hstream/src/libs/program/ProgramArchiveConfig.h"
#include "hstream/src/libs/program/ProgramAudioConfig.h"
#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"

namespace hm::program {
struct StreamingArchiveRequest {
  const ProgramLaunchConfig& launch;
  const ProgramArchiveConfig& archive;
  const ProgramCalibrationRequest& calibration;
  gpu::VaStereoVideo& reader;
  int output_fd;
  const ProgramAudioConfig& audio;
  GstClockTime audio_offset, start;
  std::optional<GstClockTime> limit, clip_end;
  std::function<bool()> abort, drain;
  std::function<void()> stop, poll_owner;
};

struct StreamingArchiveResult {
  uint64_t frames, tracks;
  const char* reason;
};

// Returns only after graph and mux EOS and GPU teardown. The application
// retains its anonymous archive and game claim until it decides to commit.
absl::StatusOr<StreamingArchiveResult> RunStreamingProgramArchive(const StreamingArchiveRequest& request);
} // namespace hm::program
