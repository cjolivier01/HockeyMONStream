#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "absl/status/statusor.h"
#include "hstream/src/libs/program/OutputEpochs.h"

namespace hm::program {
// The run a rotation is asked of while it plays.
struct LiveRotationRun {
  std::filesystem::path game;
  // The stitching maps the run loaded, and its stitched canvas.
  std::string hugin_generation;
  uint32_t width = 0, height = 0;
  // Program binds a rink mask to every output, and its stitcher makes the mask
  // of an output that has none. Stitched playback binds nothing to its output.
  bool makes_mask = false;
  // Program whose mask is of a selected recording time: the stitcher makes the
  // mask of a changed output from the frame the game kept at that time, which
  // it reads in this encoding (`stitching::RinkMaskInputDescription::format`).
  // Unset where the mask's time is `auto`: that mask is made from the frame
  // being stitched.
  std::optional<std::string> kept_frame_format;
  // A run that replays a recording: the output the recording is of, which is
  // the only one the run may produce. Empty where the run replays none.
  std::string fixed_output;
};

struct LiveRotation {
  double degrees = 0;
  // What the stitcher's frames carry from the first one it stitches with it.
  OutputEpoch epoch;
  // The output the game's saved mask was of when the epoch was checked, by
  // the name the game gives it. Empty where the game names none.
  std::string completed;
};

// Checks the value the desktop gives the stitcher's `stitched-output-epoch`
// before anything is set, and says which output the stitcher will produce.
//
// The desktop owns the transaction (`stitching::LiveRotationConfigOwner`): it
// writes the authorization into the game and then sends the epoch that names
// it. The epoch is checked against the game's settings: it names the pending
// authorization, of a process that still runs, for the output it asks for,
// which is the run's own calibration and canvas turned by its angle, and it
// retires the corners where that output is another than the completed one.
// The corners it brings for the completed output, a turn back before the
// first mask is published, are taken as the authorization fixed them. The
// desktop sends an epoch without an authorization, and without corners, where
// its authorization came back empty, which is when nothing has to be made:
// the rotation is the one the game's completed output has and no
// authorization is pending, or the game names no output at all, which only a
// run that binds nothing to its output accepts.
//
// A run that binds a mask to its output is refused a rotation NVIDIA's
// stitcher is not given unchanged (`ValidateMaskRotation`): the stitcher would
// make that output's mask, and no mask is made for such an angle.
//
// It reads the game's settings, and for a mask of a selected time the kept
// frame's description, and takes no lock but the settings' own.
// `stitching::validate_live_output_epoch`, the check
// `hstream-calibration-export --validate-epoch` makes for HockeyMON's Python
// runner, also takes the artifacts' lock and hashes the calibration's files
// again. The stitcher's worker holds that lock for as long as a mask takes,
// and on a network filesystem the hashing alone takes seconds, where the
// desktop gives a command three and stops a run that does not answer.
// Program's one-pass stitcher makes those checks itself, under that lock,
// when it comes to the epoch. Stitched playback's stitcher binds nothing to
// its output and checks nothing more.
//
// The NVIDIA application sets the property unchecked and its stitcher stalls
// on an epoch the game does not back. This runner counts every pair it gives
// the cameras, so it has to know the output it is about to produce, and it
// refuses a stale epoch instead.
//
// Where the stitcher would have to make a mask of a selected time and the game
// kept no frame it can make it from, the stitcher's attempt would end the run.
// The epoch is refused by name before that: where the saved mask names no kept
// frame, or the frame's own description is of another calibration, canvas or
// encoding than the run's. The description is read and the frame is not: the
// stitcher checks the frame itself, which takes seconds on a network
// filesystem.
absl::StatusOr<LiveRotation> AdmitLiveRotation(const LiveRotationRun& run, std::string_view value);

// The value the runner gives the stitcher's `stitched-output-epoch` once more when a selection has saved the
// scoreboard's `corners` on the output the stitcher is on. `epoch` is the value the stitcher has.
//
// The stitcher leaves the corners its epoch carries untoned before the ones it is given. A rotation's epoch
// carries its own: none for a turned output. Corners chosen on such an output are that epoch's from then on, or
// the reader would read them from a toned board for as long as the stitcher kept the epoch: the answer is the
// epoch with them, of the same rotation and authorization, so the stitcher makes no mask for it and its frames
// are of the same output.
//
// Empty where the stitcher keeps its epoch: one that carries no corners, under which the stitcher uses the
// corners it is given for the epoch's rotation, one that carries these already, and a value that does not read.
std::string EpochWithChosenCorners(std::string_view epoch, std::string_view corners);
} // namespace hm::program
