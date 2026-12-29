// The process's pause across the AMD sides of a run (RunPause.h).
// docs/gpu-backend-one-application-plan.md, unit 27.
#include "src/apps/hstream-cli/amd_sides/RunPause.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace hm::application::amd {

absl::Status RunPause::Pause(Joined& joined) {
  if (joined.failed)
    return absl::OkStatus();
  const absl::StatusOr<bool> paused = joined.party.pause();
  if (!paused.ok()) {
    joined.failed = true;
    return paused.status();
  }
  joined.paused = *paused;
  return absl::OkStatus();
}

uint64_t RunPause::Join(Party party) {
  std::lock_guard lock(mutex_);
  joined_.push_back({++last_, std::move(party)});
  // The process is paused: so is whoever joins it. A party that cannot be paused has said so itself.
  if (paused_)
    (void)Pause(joined_.back());
  return last_;
}

void RunPause::Leave(uint64_t party) {
  // What the party held goes once the lock is given back: it can be the last reference of an element.
  std::vector<Joined> left;
  std::lock_guard lock(mutex_);
  const auto from = std::stable_partition(
      joined_.begin(), joined_.end(), [party](const Joined& joined) { return joined.number != party; });
  left.assign(std::make_move_iterator(from), std::make_move_iterator(joined_.end()));
  joined_.erase(from, joined_.end());
}

absl::Status RunPause::Process(bool paused) {
  std::lock_guard lock(mutex_);
  if (paused == paused_)
    return absl::OkStatus();
  paused_ = paused;
  absl::Status first;
  if (paused) {
    for (const Rank rank : {Rank::kSource, Rank::kOutput})
      for (Joined& joined : joined_)
        if (joined.party.rank == rank)
          first.Update(Pause(joined));
    return first;
  }
  for (const Rank rank : {Rank::kOutput, Rank::kSource})
    for (auto joined = joined_.rbegin(); joined != joined_.rend(); ++joined) {
      if (joined->party.rank != rank || !joined->paused)
        continue;
      joined->paused = false;
      const absl::Status resumed = joined->party.resume();
      if (!resumed.ok()) {
        joined->failed = true;
        first.Update(resumed);
      }
    }
  return first;
}

absl::Status RunPause::EndForStop() {
  return Process(false);
}

bool RunPause::Paused() const {
  std::lock_guard lock(mutex_);
  return paused_;
}

size_t RunPause::Parties(Rank rank) const {
  std::lock_guard lock(mutex_);
  return static_cast<size_t>(std::count_if(
      joined_.begin(), joined_.end(), [rank](const Joined& joined) { return joined.party.rank == rank; }));
}

RunPause& RunPause::OfTheRun() {
  // Never destroyed: a thread of a side can still ask while the process ends.
  static RunPause* const run = new RunPause;
  return *run;
}

} // namespace hm::application::amd
