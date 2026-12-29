#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

// The process's pause across the AMD sides of a run.
//
// The desktop pauses a run by stopping its process. It asks first (`@process-pause N`), and stops every
// thread once the run has said that it is prepared; the application asks the sources' seam on the way
// (set_uri_playlist_process_paused). On AMD that question concerns two sides: the sources' side, whose
// cameras are to read no further pair, and the sinks' side, whose outputs each run a pipeline of their own
// with waits that a stopped process would run out. Neither side knows the other, and the question names no
// bin. This is where they meet, as they meet for a run's record (RunRecord.h): each side joins as a party
// when it makes what a pause concerns and leaves when it lets that go.
//
// The order. A pause holds the sources first and pauses the outputs after them, so that no pair is on its
// way in while an output is paused behind the picture it has. A resume goes the other way: the outputs take
// pictures again before the sources hand on the next pair. Among the parties of one rank a pause follows
// the order in which they joined, and a resume the reverse.
//
// A resume resumes what the pause paused, and nothing else: a party that had nothing to pause (its source
// has queued its end, its output has ended) is not asked to resume, and neither is one that could not be
// paused. A party that could not be paused or resumed has said why itself, where it says such things, and
// is left out from then on: its failure is said once.
//
// The application asks again for a second pause without a resume between, and for a resume it has made
// already: both are nothing. A party that joins while the process is paused is paused as it joins. A party
// that leaves while it is paused is not resumed: it is going.
//
// One lock guards everything, and a party's functions are called under it: a party never calls back into
// this, and whoever calls Leave has it return only when no call into its party is under way. Under the lock
// a party's function also posts no message of an element and calls nothing of the application: a message
// reaches the application's synchronous bus handler on the thread that posts it, and that handler would
// then run under this lock. A party that has a failure to say says it from another thread (ElementError.h).
// docs/gpu-backend-one-application-plan.md, unit 27.
namespace hm::application::amd {

class RunPause {
 public:
  // When a party is asked: the sources before the outputs at a pause, after them at a resume.
  enum class Rank { kSource, kOutput };

  struct Party {
    Rank rank = Rank::kSource;
    // Pauses what the party has. True: it is paused, and a resume is owed. False: there was nothing to
    // pause. A status: it could not be paused.
    std::function<absl::StatusOr<bool>()> pause;
    // Resumes what `pause` paused. Asked only after a `pause` that answered true.
    std::function<absl::Status()> resume;
  };

  // A party joins. The number is what it leaves with; it is never 0.
  uint64_t Join(Party party);
  // The party of this number leaves. Nothing for a number no party has.
  void Leave(uint64_t party);

  // The process is paused, or resumed. Every party is asked whatever another answered; the answer is the
  // first failure among them, or OK.
  absl::Status Process(bool paused);
  // A stop has begun: a run that is paused is resumed, so that it can end.
  absl::Status EndForStop();

  // Whether the process is paused, as this was told.
  bool Paused() const;
  // How many parties of this rank there are: who has joined and has not left.
  size_t Parties(Rank rank) const;

  // The process's own.
  static RunPause& OfTheRun();

 private:
  struct Joined {
    uint64_t number;
    Party party;
    // `pause` answered true and no resume has followed.
    bool paused = false;
    // It could not be paused or resumed: it is not asked again.
    bool failed = false;
  };
  absl::Status Pause(Joined& joined);

  mutable std::mutex mutex_;
  // In the order they joined.
  std::vector<Joined> joined_;
  uint64_t last_ = 0;
  bool paused_ = false;
};

} // namespace hm::application::amd
