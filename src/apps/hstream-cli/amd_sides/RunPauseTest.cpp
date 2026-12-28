// The process's pause across the AMD sides (RunPause.h), with stand-ins for the parties: the order of a
// pause and of a resume, a pause and a resume said again, a party with nothing to pause, parties that
// cannot be paused or resumed, a stop, parties that join and leave while the process is paused, a leave
// that waits for a call under way, and the process's own record. Nothing is paused: no device, no element.
// docs/gpu-backend-one-application-plan.md, unit 27.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/RunPause.h"

namespace {
using hm::application::amd::RunPause;
using Rank = RunPause::Rank;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
  }
}

using Log = std::vector<std::string>;

std::string Told(const Log& log) {
  std::string told;
  for (const std::string& entry : log)
    told += (told.empty() ? "" : ", ") + entry;
  return told.empty() ? "nothing" : told;
}

void ExpectAsked(Log& log, const Log& expected, const std::string& what) {
  Expect(log == expected, what + ": asked " + Told(log) + ", expected " + Told(expected));
  log.clear();
}

// A party that writes down what it is asked. `pauses` says what its pauses answer, one letter a pause and
// the last letter from then on: `p` it is paused, `n` there was nothing to pause, `f` it could not be.
// `resumes` likewise: `o` it is resumed, `f` it could not be.
RunPause::Party StandIn(
    Rank rank,
    const std::string& name,
    Log* log,
    std::string pauses = "p",
    std::string resumes = "o") {
  struct Turns {
    std::string pauses, resumes;
    size_t pause = 0, resume = 0;
  };
  auto turns = std::make_shared<Turns>(Turns{std::move(pauses), std::move(resumes)});
  RunPause::Party party;
  party.rank = rank;
  party.pause = [=]() -> absl::StatusOr<bool> {
    log->push_back("pause " + name);
    const char answer = turns->pauses[std::min(turns->pause++, turns->pauses.size() - 1)];
    if (answer == 'f')
      return absl::DeadlineExceededError(name + " could not be paused");
    return answer == 'p';
  };
  party.resume = [=]() -> absl::Status {
    log->push_back("resume " + name);
    const char answer = turns->resumes[std::min(turns->resume++, turns->resumes.size() - 1)];
    return answer == 'f' ? absl::InternalError(name + " could not be resumed") : absl::OkStatus();
  };
  return party;
}

void TestTheOrder() {
  Log log;
  RunPause run;
  // Joined out of their order: an output, a source, an output, a source.
  run.Join(StandIn(Rank::kOutput, "output 1", &log));
  run.Join(StandIn(Rank::kSource, "source 1", &log));
  run.Join(StandIn(Rank::kOutput, "output 2", &log));
  run.Join(StandIn(Rank::kSource, "source 2", &log));
  ExpectAsked(log, {}, "joining a process that is not paused");
  Expect(!run.Paused(), "nothing said: not paused");

  Expect(run.Process(true).ok(), "the pause is made");
  ExpectAsked(
      log,
      {"pause source 1", "pause source 2", "pause output 1", "pause output 2"},
      "a pause: the sources as they joined, then the outputs as they joined");
  Expect(run.Paused(), "paused after the pause");

  Expect(run.Process(false).ok(), "the resume is made");
  ExpectAsked(
      log,
      {"resume output 2", "resume output 1", "resume source 2", "resume source 1"},
      "a resume: the outputs in reverse, then the sources in reverse");
  Expect(!run.Paused(), "not paused after the resume");

  // A second time, the same.
  Expect(run.Process(true).ok() && run.Process(false).ok(), "a second pause and resume are made");
  ExpectAsked(
      log,
      {"pause source 1",
       "pause source 2",
       "pause output 1",
       "pause output 2",
       "resume output 2",
       "resume output 1",
       "resume source 2",
       "resume source 1"},
      "a second pause and resume");
}

void TestSaidAgain() {
  Log log;
  RunPause run;
  run.Join(StandIn(Rank::kSource, "source", &log));
  run.Join(StandIn(Rank::kOutput, "output", &log));
  Expect(run.Process(false).ok() && !run.Paused(), "a resume without a pause is nothing");
  ExpectAsked(log, {}, "a resume without a pause");
  Expect(run.Process(true).ok(), "the pause");
  log.clear();
  Expect(
      run.Process(true).ok() && run.Paused(),
      "a second pause without a resume is nothing, and the process stays paused");
  ExpectAsked(log, {}, "a second pause without a resume");
  Expect(run.Process(false).ok(), "the resume");
  ExpectAsked(log, {"resume output", "resume source"}, "one resume after two pauses");
  Expect(run.Process(false).ok() && !run.Paused(), "a second resume is nothing");
  ExpectAsked(log, {}, "a second resume");
}

void TestNothingToPause() {
  Log log;
  RunPause run;
  run.Join(StandIn(Rank::kSource, "source", &log));
  // Its output has ended: nothing to pause, at this pause and at the next.
  run.Join(StandIn(Rank::kOutput, "ended", &log, "n"));
  run.Join(StandIn(Rank::kOutput, "output", &log));
  Expect(run.Process(true).ok(), "a party with nothing to pause is no failure");
  ExpectAsked(log, {"pause source", "pause ended", "pause output"}, "a pause with a party that has ended");
  Expect(run.Process(false).ok(), "the resume");
  ExpectAsked(log, {"resume output", "resume source"}, "a party with nothing to pause is not resumed");
  Expect(run.Process(true).ok() && run.Process(false).ok(), "the next pause and resume");
  ExpectAsked(
      log,
      {"pause source", "pause ended", "pause output", "resume output", "resume source"},
      "a party with nothing to pause is asked at the next pause all the same");

  // A source that has queued its end, alone: the pause is made, holds nothing, and its resume asks nobody.
  RunPause alone;
  alone.Join(StandIn(Rank::kSource, "at its end", &log, "n"));
  Expect(alone.Process(true).ok() && alone.Paused(), "a pause that holds nothing is made");
  Expect(alone.Process(false).ok() && !alone.Paused(), "and is resumed");
  ExpectAsked(log, {"pause at its end"}, "a pause that holds nothing");
}

void TestAPartyThatFails() {
  {
    // A party that cannot be paused: the others are paused and resumed, it is not resumed, and it is not
    // asked a second time.
    Log log;
    RunPause run;
    run.Join(StandIn(Rank::kSource, "source", &log));
    run.Join(StandIn(Rank::kOutput, "stuck", &log, "f"));
    run.Join(StandIn(Rank::kOutput, "output", &log));
    const absl::Status paused = run.Process(true);
    Expect(
        paused.code() == absl::StatusCode::kDeadlineExceeded && paused.message() == "stuck could not be paused",
        "a party that cannot be paused: its status is the pause's: " + paused.ToString());
    ExpectAsked(log, {"pause source", "pause stuck", "pause output"}, "the parties after it are paused all the same");
    Expect(run.Paused(), "the process is paused all the same");
    Expect(run.Process(false).ok(), "the resume of the others is no failure");
    ExpectAsked(log, {"resume output", "resume source"}, "a party that could not be paused is not resumed");
    Expect(run.Process(true).ok() && run.Process(false).ok(), "the next pause and resume say nothing of it");
    ExpectAsked(
        log,
        {"pause source", "pause output", "resume output", "resume source"},
        "a party that could not be paused is not asked again");
  }
  {
    // Two that cannot be paused: the first asked is the one told.
    Log log;
    RunPause run;
    run.Join(StandIn(Rank::kOutput, "output", &log, "f"));
    run.Join(StandIn(Rank::kSource, "source", &log, "f"));
    const absl::Status paused = run.Process(true);
    Expect(paused.message() == "source could not be paused", "two that cannot be paused: " + paused.ToString());
    ExpectAsked(log, {"pause source", "pause output"}, "both are asked");
    Expect(run.Process(false).ok(), "nothing to resume");
    ExpectAsked(log, {}, "neither is resumed");
  }
  {
    // A party that cannot be resumed: the others are resumed, and it is asked nothing from then on.
    Log log;
    RunPause run;
    run.Join(StandIn(Rank::kSource, "source", &log));
    run.Join(StandIn(Rank::kOutput, "stuck", &log, "p", "f"));
    run.Join(StandIn(Rank::kOutput, "second", &log, "p", "f"));
    Expect(run.Process(true).ok(), "the pause");
    log.clear();
    const absl::Status resumed = run.Process(false);
    Expect(
        resumed.code() == absl::StatusCode::kInternal && resumed.message() == "second could not be resumed",
        "parties that cannot be resumed: the first asked is the one told: " + resumed.ToString());
    ExpectAsked(log, {"resume second", "resume stuck", "resume source"}, "the others are resumed all the same");
    Expect(!run.Paused(), "the process is resumed all the same");
    Expect(run.Process(true).ok() && run.Process(false).ok(), "the next pause and resume");
    ExpectAsked(log, {"pause source", "resume source"}, "a party that could not be resumed is not asked again");
  }
  {
    // Paused and resumed once, then not to be paused: no resume of the second pause reaches it.
    Log log;
    RunPause run;
    run.Join(StandIn(Rank::kOutput, "output", &log, "pf"));
    Expect(run.Process(true).ok() && run.Process(false).ok(), "the first pause and resume");
    ExpectAsked(log, {"pause output", "resume output"}, "the first pause and resume");
    Expect(!run.Process(true).ok(), "the second pause fails");
    Expect(run.Process(false).ok(), "the second resume");
    ExpectAsked(log, {"pause output"}, "a party that could not be paused the second time is not resumed");
  }
}

void TestAStop() {
  Log log;
  RunPause run;
  run.Join(StandIn(Rank::kSource, "source", &log));
  run.Join(StandIn(Rank::kOutput, "output", &log));
  Expect(run.EndForStop().ok() && !run.Paused(), "a stop of a run that is not paused");
  ExpectAsked(log, {}, "a stop of a run that is not paused");
  Expect(run.Process(true).ok(), "the pause");
  log.clear();
  Expect(run.EndForStop().ok(), "a stop of a paused run");
  ExpectAsked(log, {"resume output", "resume source"}, "a stop resumes a paused run, as a resume does");
  Expect(!run.Paused(), "a stopped run is not paused");
  // The application's own resume can still come, and is nothing then.
  Expect(run.Process(false).ok(), "the resume after a stop");
  ExpectAsked(log, {}, "the resume after a stop");
  // A stop that cannot resume a party says so.
  RunPause stuck;
  stuck.Join(StandIn(Rank::kOutput, "stuck", &log, "p", "f"));
  Expect(stuck.Process(true).ok(), "the pause before a stop");
  Expect(stuck.EndForStop().message() == "stuck could not be resumed", "a stop that cannot resume a party");
}

void TestJoiningAndLeaving() {
  Log log;
  RunPause run;
  const uint64_t source = run.Join(StandIn(Rank::kSource, "source", &log));
  const uint64_t first = run.Join(StandIn(Rank::kOutput, "first", &log));
  const uint64_t second = run.Join(StandIn(Rank::kOutput, "second", &log));
  Expect(source != 0 && first != 0 && second != 0, "a party's number is never 0");
  Expect(source != first && first != second && source != second, "each party has a number of its own");

  // Leaving with a number nobody has is nothing.
  run.Leave(0);
  run.Leave(second + 100);
  // The second of the three leaves: the two others stay.
  run.Leave(first);
  Expect(run.Process(true).ok(), "the pause");
  ExpectAsked(log, {"pause source", "pause second"}, "a party that left is not paused, and the others are");

  // Joining a paused process: paused at once, and resumed in its turn.
  const uint64_t late = run.Join(StandIn(Rank::kOutput, "late", &log));
  ExpectAsked(log, {"pause late"}, "a party that joins a paused process is paused as it joins");
  Expect(late != source && late != first && late != second, "a number is not given a second time");
  // One that has nothing to pause as it joins, and one that cannot be paused as it joins.
  run.Join(StandIn(Rank::kOutput, "late and ended", &log, "n"));
  run.Join(StandIn(Rank::kSource, "late and stuck", &log, "f"));
  ExpectAsked(log, {"pause late and ended", "pause late and stuck"}, "two more that join a paused process");
  // Leaving a paused process: no resume.
  run.Leave(second);
  ExpectAsked(log, {}, "a party that leaves while it is paused is asked nothing");
  Expect(run.Paused(), "the process is still paused");
  Expect(run.Process(false).ok(), "the resume");
  ExpectAsked(log, {"resume late", "resume source"}, "the resume: those that were paused and are still here");

  // Joining a process that is not paused: nothing is asked.
  run.Join(StandIn(Rank::kOutput, "after", &log));
  ExpectAsked(log, {}, "a party that joins a process that is not paused is asked nothing");
  Expect(run.Process(true).ok() && run.Process(false).ok(), "the next pause and resume");
  ExpectAsked(
      log,
      {"pause source",
       "pause late",
       "pause late and ended",
       "pause after",
       "resume after",
       "resume late",
       "resume source"},
      "the next pause and resume: every party that is here and can be paused");
}

void TestALeaveWaits() {
  // A party is being paused; whoever lets it go meanwhile has to wait until that call is over.
  std::mutex mutex;
  std::condition_variable changed;
  bool entered = false, release = false;
  std::atomic<bool> left{false};
  RunPause run;
  RunPause::Party party;
  party.rank = Rank::kOutput;
  party.pause = [&]() -> absl::StatusOr<bool> {
    std::unique_lock lock(mutex);
    entered = true;
    changed.notify_all();
    changed.wait(lock, [&] { return release; });
    return true;
  };
  party.resume = [] { return absl::OkStatus(); };
  const uint64_t number = run.Join(std::move(party));
  std::thread pausing([&] { (void)run.Process(true); });
  {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return entered; });
  }
  std::thread leaving([&] {
    run.Leave(number);
    left.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Expect(!left.load(), "a leave does not return while its party is being paused");
  {
    std::lock_guard lock(mutex);
    release = true;
  }
  changed.notify_all();
  pausing.join();
  leaving.join();
  Expect(left.load(), "the leave returns once the pause is over");
  Expect(run.Process(false).ok(), "the resume after the party left");
}

// What a party's functions hold goes when the party leaves, once the pause's own lock is given back:
// letting it go can ask the pause again, as an element's last reference does on its way.
void TestWhatAPartyHeld() {
  struct Held {
    RunPause* run;
    bool* gone;
    bool* paused;
    ~Held() {
      *paused = run->Paused();
      *gone = true;
    }
  };
  RunPause run;
  bool gone = false, paused = true;
  std::shared_ptr<Held> held(new Held{&run, &gone, &paused});
  RunPause::Party party;
  party.rank = Rank::kOutput;
  party.pause = [held]() -> absl::StatusOr<bool> { return true; };
  party.resume = [held] { return absl::OkStatus(); };
  held.reset();
  const uint64_t number = run.Join(std::move(party));
  party = {};
  Expect(!gone, "what a party holds is kept while it is joined");
  run.Leave(number + 1);
  Expect(!gone, "and while another number leaves");
  run.Leave(number);
  Expect(gone, "what a party held goes as it leaves");
  Expect(!paused, "and can ask the pause as it goes: the pause's lock is given back by then");
}

// How many parties of a rank there are: who has joined and has not left.
void TestTheCount() {
  RunPause run;
  Log log;
  const auto count = [&] { return std::make_pair(run.Parties(Rank::kSource), run.Parties(Rank::kOutput)); };
  Expect(count() == std::make_pair<size_t, size_t>(0, 0), "a pause begins with no party");
  const uint64_t first = run.Join(StandIn(Rank::kSource, "source", &log));
  Expect(count() == std::make_pair<size_t, size_t>(1, 0), "a source has joined");
  const uint64_t second = run.Join(StandIn(Rank::kOutput, "output", &log));
  const uint64_t third = run.Join(StandIn(Rank::kOutput, "another output", &log));
  Expect(count() == std::make_pair<size_t, size_t>(1, 2), "and two outputs, each counted in its rank");
  run.Leave(first + second + third);
  Expect(count() == std::make_pair<size_t, size_t>(1, 2), "a number nobody has takes no party with it");
  run.Leave(first);
  Expect(count() == std::make_pair<size_t, size_t>(0, 2), "the source has left");
  run.Leave(first);
  Expect(count() == std::make_pair<size_t, size_t>(0, 2), "who has left does not leave again");
  run.Leave(second);
  run.Leave(third);
  Expect(count() == std::make_pair<size_t, size_t>(0, 0), "all have left");
}

void TestTheRunsOwn() {
  RunPause& run = RunPause::OfTheRun();
  Expect(&run == &RunPause::OfTheRun(), "the process has one");
  Expect(!run.Paused(), "it begins not paused");
  Log log;
  const uint64_t party = run.Join(StandIn(Rank::kSource, "source", &log));
  Expect(run.Process(true).ok() && run.Paused() && run.EndForStop().ok() && !run.Paused(), "it pauses and is stopped");
  ExpectAsked(log, {"pause source", "resume source"}, "the process's own");
  run.Leave(party);
  Expect(run.Process(true).ok() && run.Process(false).ok(), "with no party");
  ExpectAsked(log, {}, "the process's own with no party");
}
} // namespace

int main() {
  TestTheOrder();
  TestSaidAgain();
  TestNothingToPause();
  TestAPartyThatFails();
  TestAStop();
  TestJoiningAndLeaving();
  TestALeaveWaits();
  TestWhatAPartyHeld();
  TestTheCount();
  TestTheRunsOwn();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
