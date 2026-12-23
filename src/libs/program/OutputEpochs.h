#pragma once

#include <cstdint>
#include <deque>
#include <string>

#include "absl/status/statusor.h"

namespace hm::program {
// One stitched output of a run, as its frames name it: the output's generation
// and the live authorization the stitcher was given with it, which is empty
// for the output the run was launched on.
struct OutputEpoch {
  std::string generation, authorization;
  bool operator==(const OutputEpoch& other) const {
    return generation == other.generation && authorization == other.authorization;
  }
  // The name the field mask's payload and a recording's geometry carry.
  std::string revision() const {
    return generation + ":" + authorization;
  }
};

// The stitched outputs one run produces, in the order the stitcher was given
// them, and what became of the pairs the run gave its cameras.
//
// A run starts on one output. A live rotation gives the stitcher another, and
// its frames follow the frames of the one before: frames come in the order
// their epochs were admitted. An epoch can be passed over, when a newer one
// reached the stitcher before a frame of it, and is never returned to.
//
// While an admitted epoch has not reached a frame, the change is pending. The
// stitcher then makes the new output's rink mask on its worker, and where that
// mask's publication is superseded it drops the pairs it has, without a word.
// The frames it does put out come in the pairs' order, so a pair that a later
// frame passed over was dropped.
//
// Not synchronized: the runner calls it under the lock of its observations.
class OutputEpochs {
 public:
  explicit OutputEpochs(OutputEpoch launch);

  // The stitcher is about to be given `epoch`. Asking again for the newest one
  // changes nothing, and answers false.
  bool Admit(OutputEpoch epoch);
  // The stitcher was not given the epoch admitted last after all.
  void Retract();
  // A pair the cameras are about to be given, by its time since the last seek.
  // Times rise from one pair to the next.
  void Submitted(uint64_t time);
  // The pair registered last was not given to the cameras after all.
  void Withdraw();
  // A batch of the cameras reached the stitcher.
  void Entered();
  // A frame the stitcher put out: its pair's time and the epoch it carries.
  // The epoch becomes the current one, and the pairs before this one that put
  // out no frame are counted as dropped: how many they are is the answer. A
  // pair given to the cameras after an epoch was admitted is stitched as that
  // epoch or a later one, so its frame is not taken for an earlier epoch of
  // the same name. An error for a frame of no admitted epoch, of an epoch its
  // pair came too late for, or of no submitted pair: the run fails.
  absl::StatusOr<uint64_t> Stitched(uint64_t time, const OutputEpoch& epoch);
  // The stream has ended: every pair that put out no frame was dropped.
  void Ended();
  // A seek. The pairs are counted from nothing again, and the epochs stay: the
  // stitcher keeps the output it has through a seek.
  void Sought();
  // A frame has left the rink mask's reader. The reader holds the mask of the
  // output its last frame was of, and reads the game for a frame of another:
  // for the first frame of an output, and for the run's first.
  void Read(const OutputEpoch& epoch);
  // Whether a frame that still has to read its output's mask from the game is
  // on its way to the reader, or can be. Given another epoch, the stitcher's
  // worker publishes that output's mask when it begins its next pair, and a
  // frame that reads the game after that finds another output's mask: so the
  // stitcher is given an epoch only where this answers false. Such a frame is
  // - the first frame of an output whose mask is published and which the
  //   stitcher has yet to put out. `completed` is the output the game's saved
  //   mask is of, read after the desktop wrote the authorization of the epoch
  //   that is asked about: a pending output that is not `completed` by then
  //   has been superseded, and is never published;
  // - a frame of the current output where the reader does not hold that
  //   output's mask: one the stitcher has put out since the last seek, or a
  //   pair that can still leave it as that output. A pair given to the cameras
  //   before the next epoch was admitted can, wherever it is on its way: the
  //   stitcher reads its epoch when it begins a pair.
  bool Unread(const std::string& completed) const;

  // The epoch of the last frame the stitcher put out, or the launch's.
  const OutputEpoch& current() const {
    return epochs_.front().epoch;
  }
  // The epoch the stitcher was last given.
  const OutputEpoch& newest() const {
    return epochs_.back().epoch;
  }
  // An admitted epoch has not reached a frame.
  bool pending() const {
    return epochs_.size() > 1;
  }
  // Since the last seek: the frames the stitcher put out, the pairs known to
  // have been dropped, and the pairs given to the cameras that have not
  // reached the stitcher.
  uint64_t stitched() const {
    return stitched_;
  }
  uint64_t dropped() const {
    return dropped_;
  }
  uint64_t waiting() const {
    return submitted_ - entered_;
  }
  // Since the last seek: the frames the stitcher had put out before the first
  // frame of the output it is on now. Until the run's outputs have taken that
  // many, a picture of an output the run has left is still on its way.
  uint64_t before_current() const {
    return before_current_;
  }

 private:
  struct Admitted {
    OutputEpoch epoch;
    // How many pairs had been given to the cameras when the stitcher was given
    // this epoch: those pairs can still be stitched as an earlier one.
    uint64_t before;
  };
  std::deque<Admitted> epochs_;
  std::deque<uint64_t> times_; // Of the pairs that have neither put out a frame nor been counted as dropped.
  uint64_t submitted_ = 0, entered_ = 0, stitched_ = 0, dropped_ = 0, before_current_ = 0;
  std::string read_; // The output of the last frame that left the mask's reader.
};
} // namespace hm::program
