// A seek across the AMD sides of a run (RunSeek.h).
// docs/gpu-backend-one-application-plan.md, unit 29.
#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace hm::application::amd {

uint64_t RunSeek::Join(Party party) {
  std::lock_guard lock(mutex_);
  joined_.push_back({++last_, std::move(party)});
  return last_;
}

void RunSeek::Leave(uint64_t party) {
  // What the party held goes once the lock is given back: it can be the last reference of an element.
  std::vector<Joined> left;
  std::lock_guard lock(mutex_);
  const auto from = std::stable_partition(
      joined_.begin(), joined_.end(), [party](const Joined& joined) { return joined.number != party; });
  left.assign(std::make_move_iterator(from), std::make_move_iterator(joined_.end()));
  joined_.erase(from, joined_.end());
  std::lock_guard owed(owed_mutex_);
  owed_.erase(std::remove(owed_.begin(), owed_.end(), party), owed_.end());
  owing_.store(owed_.size());
}

absl::Status RunSeek::Begin(uint32_t sequence) {
  std::lock_guard lock(mutex_);
  sequence_.store(sequence);
  under_way_.store(true);
  {
    // The place this seek leaves owes nobody its first picture any more.
    std::lock_guard owed(owed_mutex_);
    owed_.clear();
    owing_.store(0);
  }
  absl::Status first;
  for (Joined& joined : joined_) {
    joined.began = false;
    if (joined.failed)
      continue;
    const absl::Status began = joined.party.begin ? joined.party.begin(sequence) : absl::OkStatus();
    if (began.ok()) {
      joined.began = true;
      continue;
    }
    joined.failed = true;
    if (!joined.party.spared)
      first.Update(began);
  }
  return first;
}

void RunSeek::Flushed() {
  std::lock_guard lock(mutex_);
  // Each party is told before any is owed a picture: a party's count begins again before a picture's
  // thread can be answered that the first of the new place is here. No call into a party is made under
  // the lock of what is owed.
  std::vector<uint64_t> began;
  for (Joined& joined : joined_) {
    if (!joined.began)
      continue;
    joined.began = false;
    if (joined.party.flushed)
      joined.party.flushed();
    began.push_back(joined.number);
  }
  std::lock_guard owed(owed_mutex_);
  owed_.insert(owed_.end(), began.begin(), began.end());
  owing_.store(owed_.size());
}

void RunSeek::End() {
  under_way_.store(false);
}

bool RunSeek::TakeFirst(uint64_t party) {
  if (!owing_.load())
    return false;
  std::lock_guard owed(owed_mutex_);
  const auto found = std::find(owed_.begin(), owed_.end(), party);
  if (found == owed_.end())
    return false;
  owed_.erase(found);
  owing_.store(owed_.size());
  return true;
}

bool RunSeek::EndAtAParty() const {
  std::lock_guard lock(mutex_);
  for (const Joined& joined : joined_)
    if (joined.party.ended && joined.party.ended())
      return true;
  return false;
}

bool RunSeek::UnderWay() const {
  return under_way_.load();
}

uint32_t RunSeek::Sequence() const {
  return sequence_.load();
}

size_t RunSeek::Parties() const {
  std::lock_guard lock(mutex_);
  return joined_.size();
}

RunSeek& RunSeek::OfTheRun() {
  // Never destroyed: a thread of a side can still ask while the process ends.
  static RunSeek* const run = new RunSeek;
  return *run;
}

} // namespace hm::application::amd
