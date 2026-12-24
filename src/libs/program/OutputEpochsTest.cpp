#include "hstream/src/libs/program/OutputEpochs.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using hm::program::OutputEpoch;
using hm::program::OutputEpochs;

void Check(bool ok, const std::string& message) {
  if (!ok)
    throw std::runtime_error(message);
}
// Gives the cameras `count` pairs, at times that go on rising across calls.
uint64_t next_time = 100;
void Submit(OutputEpochs& epochs, int count) {
  for (int i = 0; i < count; ++i) {
    epochs.Submitted(next_time);
    next_time += 10;
  }
}
} // namespace

int main() {
  try {
    const OutputEpoch launch{"flat", ""}, turned{"turned", "first"}, further{"further", "second"};
    Check(launch.revision() == "flat:" && turned.revision() == "turned:first", "An epoch's revision");
    Check(launch == OutputEpoch{"flat", ""} && !(launch == OutputEpoch{"flat", "first"}), "An epoch's identity");

    {
      // A run on the output it was launched on: every pair puts out a frame of it.
      OutputEpochs epochs(launch);
      Check(!epochs.pending() && epochs.current() == launch && epochs.newest() == launch, "A new run's epoch");
      next_time = 100;
      Submit(epochs, 3);
      for (const uint64_t time : {100, 110, 120})
        Check(epochs.Stitched(time, launch).ok(), "A frame of the launch's output was refused");
      Check(epochs.stitched() == 3 && epochs.dropped() == 0 && !epochs.pending(), "Three frames of three pairs");
      // The newest epoch asked for again is not another change.
      Check(!epochs.Admit(launch) && !epochs.pending(), "The same epoch again is pending");
      // An epoch the stitcher was not given after all, and a pair the cameras were not.
      Check(epochs.Admit(turned) && epochs.pending(), "A new epoch is a change");
      epochs.Retract();
      Check(!epochs.pending() && epochs.newest() == launch, "A retracted epoch is still pending");
      epochs.Retract();
      Check(epochs.current() == launch, "The launch's epoch was retracted");
      epochs.Submitted(125);
      epochs.Withdraw();
      Check(!epochs.Stitched(125, launch).ok(), "A withdrawn pair put out a frame");
      // With no pair registered a withdrawal takes none.
      epochs.Withdraw();
      // A frame of no pair, of an output nobody was given, and a pair twice.
      Check(!epochs.Stitched(500, launch).ok(), "A frame of no submitted pair was taken");
      Submit(epochs, 1);
      Check(!epochs.Stitched(130, turned).ok(), "A frame of an output the stitcher was not given was taken");
      Check(epochs.Stitched(130, launch).ok() && !epochs.Stitched(130, launch).ok(), "A pair put out two frames");
    }
    {
      // A live rotation. Pairs given before it can come out as either output; the change is pending
      // until a frame carries the new one, and from then on the old one is left.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 2);
      epochs.Admit(turned);
      Check(epochs.pending() && epochs.current() == launch && epochs.newest() == turned, "A change is pending");
      Submit(epochs, 2);
      Check(epochs.Stitched(100, launch).ok() && epochs.pending(), "A frame stitched before the change");
      Check(epochs.Stitched(110, turned).ok(), "A pair given before the change, stitched after it");
      Check(!epochs.pending() && epochs.current() == turned, "The change ended at its first frame");
      Check(!epochs.Stitched(120, launch).ok(), "A frame of the output the run has left was taken");
      Check(epochs.Stitched(120, turned).ok() && epochs.Stitched(130, turned).ok(), "The new output's frames");
    }
    {
      // A pair given after the stitcher has the new epoch cannot come out as the old output.
      OutputEpochs epochs(launch);
      next_time = 100;
      epochs.Admit(turned);
      Submit(epochs, 1);
      Check(!epochs.Stitched(100, launch).ok(), "A pair given after the change came out as the old output");
      Check(epochs.Stitched(100, turned).ok(), "And was then refused as the new one");
    }
    {
      // A newer epoch before a frame of the first: the first is passed over, and not returned to.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 1);
      epochs.Admit(turned);
      epochs.Admit(further);
      Submit(epochs, 2);
      Check(epochs.Stitched(100, launch).ok() && epochs.pending(), "Two changes pending");
      Check(epochs.Stitched(110, further).ok() && !epochs.pending(), "The newest epoch's frame ends both");
      Check(!epochs.Stitched(120, turned).ok(), "An epoch that was passed over came back");
    }
    {
      // Turned and turned back before a frame: the output's name is the launch's again. A pair given
      // before the first change may still be the launch's own; one given after the second is the
      // newest, and ends the change.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 1);
      epochs.Admit(turned);
      epochs.Admit(launch);
      Check(epochs.pending(), "Turned back is no change");
      Check(epochs.Stitched(100, launch).ok() && epochs.pending(), "An early pair ended a change it preceded");
      Submit(epochs, 2);
      Check(epochs.Stitched(110, launch).ok() && !epochs.pending(), "A late pair of the same name did not end it");
      Check(!epochs.Stitched(120, turned).ok(), "The output in between came after the one that followed it");
    }
    {
      // The stitcher drops what it has while a publication is superseded. Its frames come in the
      // pairs' order, so a later frame says which pairs put out none.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 1);
      epochs.Admit(turned);
      Submit(epochs, 3);
      const auto first = epochs.Stitched(100, launch);
      Check(first.ok() && *first == 0 && epochs.dropped() == 0, "Nothing dropped yet");
      const auto after = epochs.Stitched(130, turned);
      Check(after.ok() && *after == 2, "The frame after two dropped pairs");
      Check(epochs.stitched() == 2 && epochs.dropped() == 2, "Two pairs passed over are two dropped");
      Check(!epochs.Stitched(120, turned).ok(), "A dropped pair put out a frame after all");
      // At the stream's end whatever put out no frame was dropped.
      Submit(epochs, 2);
      epochs.Ended();
      Check(epochs.stitched() == 2 && epochs.dropped() == 4, "The pairs still out at the end are dropped");
      Check(!epochs.Stitched(140, turned).ok(), "A frame after the end");
    }
    {
      // A pair's place counts every pair before it, the dropped ones too. Turned and turned back after a
      // pair the stitcher dropped: a pair given after the second change is the newest epoch's.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 3);
      const auto first = epochs.Stitched(100, launch), third = epochs.Stitched(120, launch);
      Check(first.ok() && third.ok() && *third == 1 && epochs.dropped() == 1, "One pair passed over");
      epochs.Admit(turned);
      epochs.Admit(launch);
      Submit(epochs, 1);
      Check(
          epochs.Stitched(130, launch).ok() && !epochs.pending(),
          "A pair given after a dropped one was taken for the epoch before the change");
    }
    {
      // And the pairs its own frame passes over: given before the changes, they put out no frame.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 2);
      epochs.Admit(turned);
      epochs.Admit(launch);
      Submit(epochs, 1);
      const auto late = epochs.Stitched(120, launch);
      Check(
          late.ok() && *late == 2 && epochs.dropped() == 2 && !epochs.pending(),
          "A pair that passed two over was taken for the epoch before the change");
    }
    {
      // A seek counts the pairs from nothing and keeps the output: the stitcher has it still.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 2);
      epochs.Admit(turned);
      Check(epochs.Stitched(100, launch).ok() && epochs.Stitched(110, turned).ok(), "Before the seek");
      Submit(epochs, 1);
      epochs.Sought();
      Check(
          epochs.stitched() == 0 && epochs.dropped() == 0 && epochs.current() == turned, "A seek's counts and output");
      Check(!epochs.Stitched(120, turned).ok(), "A pair of the old place put out a frame after the seek");
      next_time = 100;
      Submit(epochs, 1);
      Check(!epochs.Stitched(100, launch).ok(), "The output the run left came back after a seek");
      Check(epochs.Stitched(100, turned).ok() && epochs.stitched() == 1, "The first frame of the new place");
    }
    {
      // Every pair of the new place is given after every epoch admitted before the seek.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 4);
      epochs.Admit(turned);
      epochs.Sought();
      next_time = 100;
      Submit(epochs, 1);
      Check(!epochs.Stitched(100, launch).ok(), "A pair given after a seek came out as the output before the change");
      Check(epochs.Stitched(100, turned).ok() && !epochs.pending(), "The pending output's frame after a seek");
    }
    {
      // How many frames the stitcher had put out before the output it is on now: the frames of the outputs
      // the run has left, which its outputs take before the first picture of this one.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 6);
      Check(epochs.before_current() == 0, "A run on its launch's output has frames of an output before it");
      Check(epochs.Stitched(100, launch).ok() && epochs.Stitched(110, launch).ok(), "Two frames of the launch's");
      epochs.Admit(turned);
      Check(epochs.before_current() == 0, "An epoch that has put out no frame moved the output's first frame");
      Check(
          epochs.Stitched(120, turned).ok() && epochs.before_current() == 2,
          "The frames before a turned output's first are not the two the stitcher had put out");
      Check(
          epochs.Stitched(130, turned).ok() && epochs.before_current() == 2,
          "A later frame of the same output moved the output's first frame");
      // The same output under another authorization is the same picture.
      epochs.Admit({"turned", "again"});
      Check(
          epochs.Stitched(140, {"turned", "again"}).ok() && epochs.before_current() == 2,
          "An output named again counted as another output");
      // A seek flushes what was on its way: nothing of an earlier output is left.
      epochs.Sought();
      Check(epochs.before_current() == 0, "Frames of an output before this one outlived a seek");
    }
    {
      // What the rink mask's reader holds, and whether a frame can still come that reads its mask
      // from the game. The game's saved mask is the launch's first.
      OutputEpochs epochs(launch);
      next_time = 100;
      Check(!epochs.Unread("flat"), "An epoch waited where the run had given no pair");
      // A pair can be begun under the epoch before wherever it is, and its frame is the run's first.
      Submit(epochs, 1);
      Check(epochs.Unread("flat"), "An epoch did not wait for a pair on its way to the stitcher or inside it");
      Check(
          epochs.Stitched(100, launch).ok() && epochs.Unread("flat"),
          "An epoch did not wait for the run's first frame on its way to the reader");
      epochs.Read(launch);
      Check(!epochs.Unread("flat"), "An epoch waited after the run's first frame was read");
      // From there a frame of that output reads nothing, wherever it is.
      Submit(epochs, 2);
      Check(!epochs.Unread("flat"), "An epoch waited for frames whose mask the reader holds");
      // A change whose mask is being made is not waited for. One whose mask is published is, until
      // its first frame has been read, and a frame of the output before it does not end the wait.
      epochs.Admit(turned);
      Check(!epochs.Unread("flat"), "An epoch waited for a change whose mask is not published");
      Check(epochs.Unread("turned"), "An epoch did not wait for a published output's first frame");
      Check(
          epochs.Stitched(110, launch).ok() && epochs.Stitched(120, turned).ok() && epochs.Unread("turned"),
          "An epoch did not wait for a changed output's first frame on its way to the reader");
      epochs.Read(launch);
      Check(epochs.Unread("turned"), "A frame of the output before it ended the wait for a changed output's");
      epochs.Read(turned);
      Check(!epochs.Unread("turned"), "An epoch waited after the changed output's first frame was read");
      // The same output under another authorization is the output the reader holds the mask of.
      epochs.Admit({"turned", "again"});
      Check(!epochs.Unread("turned"), "An epoch waited for the output the reader holds, named again");
    }
    {
      // Epochs given before the run's first pair: every pair is theirs, and none can come out as the
      // launch's output. A newer epoch is not held behind the mask the first one's pair is making.
      OutputEpochs epochs(launch);
      next_time = 100;
      epochs.Admit(turned);
      Submit(epochs, 2);
      Check(!epochs.Unread("flat"), "A second epoch waited behind the first one's mask at the start of a run");
      Check(
          epochs.Stitched(100, turned).ok() && epochs.Unread("turned"),
          "An epoch did not wait for the first frame of an epoch given before the run's pairs");
      epochs.Read(turned);
      Check(!epochs.Unread("turned"), "An epoch waited after that frame was read");
    }
    {
      // A seek leaves the reader what it holds, and where it holds nothing the next pair is the first.
      OutputEpochs epochs(launch);
      next_time = 100;
      epochs.Sought();
      Submit(epochs, 1);
      Check(epochs.Unread("flat"), "An epoch did not wait for the first pair after a seek");
      Check(epochs.Stitched(100, launch).ok(), "The first frame after a seek");
      epochs.Read(launch);
      epochs.Sought();
      next_time = 100;
      Submit(epochs, 1);
      Check(!epochs.Unread("flat"), "An epoch waited after a seek for the output the reader holds");
    }
    {
      // Pairs the stitcher dropped put out no frame for the reader.
      OutputEpochs epochs(launch);
      next_time = 100;
      Submit(epochs, 2);
      epochs.Ended();
      Check(!epochs.Unread("flat"), "An epoch waited for pairs the stitcher dropped");
    }
    {
      // A pair the cameras were not given after all is not among the pairs given. The run's first pair
      // withdrawn, no frame can be on its way, and an epoch admitted then is ahead of every pair: the
      // next pair cannot come out as the output before it.
      OutputEpochs epochs(launch);
      epochs.Submitted(100);
      epochs.Withdraw();
      Check(!epochs.Unread("flat"), "An epoch waited for a pair the cameras were not given");
      epochs.Admit(turned);
      epochs.Submitted(100);
      Check(
          !epochs.Stitched(100, launch).ok(),
          "A pair given after an epoch came out as the output before it, behind a withdrawn pair");
    }
    {
      // Two epochs pending at a run's start, the first given before any pair. However many pairs were
      // given before the second, none of them can come out as the launch's output, and a third epoch
      // waits for no frame of it.
      OutputEpochs epochs(launch);
      next_time = 100;
      epochs.Admit(turned);
      Submit(epochs, 2);
      epochs.Admit(further);
      Check(!epochs.Unread("flat"), "A third epoch waited for a frame of the launch's output that no pair can put out");
    }
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
