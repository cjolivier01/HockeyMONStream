#include "hstream/src/libs/program/OutputEpochs.h"

#include <utility>

namespace hm::program {
OutputEpochs::OutputEpochs(OutputEpoch launch) {
  epochs_.push_back({std::move(launch), 0});
}

bool OutputEpochs::Admit(OutputEpoch epoch) {
  if (epoch == newest())
    return false;
  epochs_.push_back({std::move(epoch), submitted_});
  return true;
}

void OutputEpochs::Retract() {
  if (epochs_.size() > 1)
    epochs_.pop_back();
}

void OutputEpochs::Submitted(uint64_t time) {
  times_.push_back(time);
  ++submitted_;
}

void OutputEpochs::Withdraw() {
  if (!times_.empty() && submitted_) {
    times_.pop_back();
    --submitted_;
  }
}

void OutputEpochs::Entered() {
  if (entered_ < submitted_)
    ++entered_;
}

absl::StatusOr<uint64_t> OutputEpochs::Stitched(uint64_t time, const OutputEpoch& epoch) {
  // The frames come in the pairs' order: the pairs before this frame's that
  // put out none were dropped.
  size_t passed = 0;
  while (passed < times_.size() && times_[passed] != time)
    ++passed;
  if (passed == times_.size())
    return absl::FailedPreconditionError("The stitcher put out a frame of no pair the run gave it");
  // Its pair's place among the pairs given to the cameras since the last seek.
  const uint64_t place = stitched_ + dropped_ + passed;
  // The last epoch admitted before this pair was given: the frame is of that one or a later one.
  size_t earliest = 0;
  for (size_t index = 1; index < epochs_.size(); ++index)
    if (epochs_[index].before <= place)
      earliest = index;
  size_t found = earliest;
  while (found < epochs_.size() && !(epochs_[found].epoch == epoch))
    ++found;
  if (found == epochs_.size())
    return absl::FailedPreconditionError("The stitched frame belongs to a different output generation");
  // The same output under another authorization is the picture it was.
  if (epochs_[found].epoch.generation != current().generation)
    before_current_ = stitched_;
  epochs_.erase(epochs_.begin(), epochs_.begin() + found);
  times_.erase(times_.begin(), times_.begin() + passed + 1);
  dropped_ += passed;
  ++stitched_;
  return passed;
}

void OutputEpochs::Ended() {
  dropped_ += times_.size();
  times_.clear();
}

void OutputEpochs::Sought() {
  times_.clear();
  submitted_ = entered_ = stitched_ = dropped_ = before_current_ = 0;
  // Every pair from here on is given after every epoch admitted so far.
  for (auto& admitted : epochs_)
    admitted.before = 0;
}

void OutputEpochs::Read(const OutputEpoch& epoch) {
  if (read_ != epoch.generation)
    read_ = epoch.generation;
}

bool OutputEpochs::Unread(const std::string& completed) const {
  if (pending() && newest().generation == completed && current().generation != completed)
    return true;
  // The reader holds the mask of the output the frames are of: none reads the game.
  if (read_ == current().generation)
    return false;
  // It does not. The pairs that have left the stitcher as that output since the
  // last seek, or still can: those given before the next epoch was admitted,
  // less the ones the stitcher dropped.
  return (pending() ? epochs_[1].before : submitted_) > dropped_;
}
} // namespace hm::program
