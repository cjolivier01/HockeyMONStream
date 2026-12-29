#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "absl/status/status.h"

// A seek across the AMD sides of a run.
//
// The application seeks by putting new sources where the old ones were, under a pipeline that stays
// (ApplicationSources.h, the nine steps of the replacement). On AMD that concerns two sides: the sources'
// side, whose steps flush the graph and replace the source, and whoever holds an output of the run, which
// plays behind the graph in a pipeline of its own and has work of the old place in it. Neither side knows
// the other, and the steps name no output. This is where they meet, as they meet for a run's record
// (RunRecord.h): whoever holds outputs joins as a party when it makes them and leaves when it lets them go,
// and the sources' side says the moments of a seek.
//
// The moments, in the order the steps reach them:
//   Begin(sequence)  before the graph is flushed. Each party is asked to begin the seek under the number the
//                    flush's two events carry: it retires its work on the old place, and takes data again
//                    behind the end of the flush that carries that number. A seek is under way from here.
//   Flushed()        the flush is over. Every picture that reaches an output from here on is the new
//                    place's: each party that began the seek is told so, and is owed that place's first
//                    picture.
//   End()            the seek is over for the pipeline: the new source has been let go, or the pipeline goes
//                    down. No seek is under way from here.
//
// TakeFirst() answers yes once for each party that is owed a first picture. A party asks it for a picture it
// is about to take, and on a yes does what a place's first picture needs before it takes the picture.
//
// UnderWay() is for whoever follows the pipeline's state: the application pauses its pipeline around the
// replacement, and what a pause of the pipeline pauses is not to be paused for that one.
//
// A party that cannot begin a seek has said why itself, where it says such things, and is left out from
// then on: it is not asked at a later seek and is owed nothing. Begin() answers the first failure, and the
// seek does not begin without that party: the sources' side fails the seek on it (SeekSteps.h). An output
// the run can go on without keeps such a failure to itself and answers that it began, as a Stitched or
// camera preview of the AMD launcher's does (program/VaProgramBridge.h, BeginSeek).
//
// A party that joins while a seek is under way is not asked to begin it and is owed nothing: it holds
// nothing of the old place, and its first picture is its own first. It is asked at the next seek. A party
// that leaves is asked nothing more and is owed nothing.
//
// A seek and the stream's end can meet: the application takes a seek for as long as its pipeline plays, and
// an AMD source ends its stream by itself. An output shows its run once, so a party whose output has had
// the end cannot play a new place. A party says whether the end has reached it (`ended`), and
// EndAtAParty() is asked before a seek is taken, where the sinks' side answers the application
// (deepstream_sinks.h, sink_type_admits_seek). The end can still come between that question and the seek's
// beginning: such a party cannot begin the seek, and says so there.
//
// One lock guards the parties, and a party's `begin` and `flushed` are called under it: a party never
// calls Join(), Leave(), Begin() or Flushed() from there, and whoever calls Leave() has it return only when
// no call into its party is under way. Under the lock a party's function also posts no message of an
// element and calls nothing of the application: a message reaches the application's synchronous bus handler
// on the thread that posts it, and that handler would then run under this lock. A party that cannot begin
// a seek answers so, and the sources' side says it (SeekSteps.h); one that has a failure of its own to say
// says it from another thread (ElementError.h). What is owed is under a lock of its own, which no call
// into a party is made under: a thread that brings a party a picture never waits for a seek that is
// beginning, which can be waiting for that thread's work.
// docs/gpu-backend-one-application-plan.md, unit 29.
namespace hm::application::amd {

class RunSeek {
 public:
  struct Party {
    // Begins the seek for what the party has, under the number of the seek's flush. A status: it could
    // not, and the seek does not begin. A party that gives none has nothing to retire and begins every
    // seek.
    std::function<absl::Status(uint32_t sequence)> begin;
    // The flush of a seek the party began is over: nothing of the old place comes any more, and nothing
    // of the new one has come. A party that counts its pictures begins its count again here. One that
    // gives none is told nothing.
    std::function<void()> flushed;
    // Whether the stream's end has reached what the party has. A party that gives none has nothing an end
    // finishes.
    std::function<bool()> ended;
  };

  // A party joins. The number is what it leaves with and takes its first pictures by; it is never 0.
  uint64_t Join(Party party);
  // The party of this number leaves. Nothing for a number no party has.
  void Leave(uint64_t party);

  // A seek begins, under the number its flush carries. Every party that has not failed is asked, in the
  // order the parties joined and whatever another answered; the answer is the first failure, or OK. What
  // an earlier seek still owed is owed no more.
  absl::Status Begin(uint32_t sequence);
  // The flush of the seek that began is over: each party that began it is told so, in the order the
  // parties joined, and is owed a first picture. Said again, or with no seek begun, it tells nobody and
  // owes nothing more.
  void Flushed();
  // The seek is over for the pipeline. What is owed stays owed: a first picture comes after this.
  void End();

  // Whether the party of this number is owed a first picture: yes once for each seek whose flush is over.
  // Any thread; it waits for no call into a party.
  bool TakeFirst(uint64_t party);

  // Whether the stream's end has reached a party, as the parties say it now. Asked under the parties' lock,
  // as a party's `begin` is.
  bool EndAtAParty() const;

  // Whether a seek is under way: from Begin() to End(). Any thread.
  bool UnderWay() const;
  // The number of the seek that began last, and 0 before any. Any thread.
  uint32_t Sequence() const;
  // How many parties there are: who has joined and has not left.
  size_t Parties() const;

  // The process's own.
  static RunSeek& OfTheRun();

 private:
  struct Joined {
    uint64_t number;
    Party party;
    // It began the seek under way, whose flush is not over yet.
    bool began = false;
    // It could not begin a seek: it is not asked again.
    bool failed = false;
  };

  mutable std::mutex mutex_;
  // In the order they joined.
  std::vector<Joined> joined_;
  uint64_t last_ = 0;
  std::atomic<bool> under_way_{false};
  std::atomic<uint32_t> sequence_{0};

  // The numbers of the parties that are owed a first picture, and how many they are: a picture's thread
  // reads the count before it takes the lock, so a run that does not seek pays one load a picture.
  std::mutex owed_mutex_;
  std::vector<uint64_t> owed_;
  std::atomic<size_t> owing_{0};
};

} // namespace hm::application::amd
