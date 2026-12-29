// A seek across the AMD sides (RunSeek.h), with stand-ins for the parties: who is asked to begin a seek, in
// which order and under which number; parties that cannot begin one, with and without which the run goes
// on; the first picture each party is owed once the flush is over, and that it is taken once; who is told
// that the flush is over, and that it is told before a first picture is owed; parties that
// join and leave around a seek; a leave that waits for a call under way; a picture's thread that asks while
// a seek begins; from when to when a seek is under way; and the process's own record. Nothing is flushed
// and nothing is sought: no device, no element.
// docs/gpu-backend-one-application-plan.md, unit 29.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/RunSeek.h"

namespace {
using hm::application::amd::RunSeek;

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

// A party that writes down what it is asked, with the number it is asked under. `begins` says what its
// beginnings answer, one letter a seek and the last letter from then on: `o` it began the seek, `f` it
// could not.
RunSeek::Party StandIn(const std::string& name, Log* log, std::string begins = "o", bool spared = false) {
  struct Turns {
    std::string begins;
    size_t begin = 0;
  };
  auto turns = std::make_shared<Turns>(Turns{std::move(begins)});
  RunSeek::Party party;
  party.spared = spared;
  party.begin = [=](uint32_t sequence) -> absl::Status {
    log->push_back("begin " + name + " under " + std::to_string(sequence));
    const char answer = turns->begins[std::min(turns->begin++, turns->begins.size() - 1)];
    return answer == 'f' ? absl::DeadlineExceededError(name + " could not begin the seek") : absl::OkStatus();
  };
  return party;
}

// Which of these parties answer yes to their first picture now, by their names' order.
std::string Taken(RunSeek& run, const std::vector<std::pair<std::string, uint64_t>>& parties) {
  std::string taken;
  for (const auto& [name, number] : parties)
    if (run.TakeFirst(number))
      taken += (taken.empty() ? "" : ", ") + name;
  return taken.empty() ? "nobody" : taken;
}

void TestTheOrder() {
  Log log;
  RunSeek run;
  Expect(!run.UnderWay() && run.Sequence() == 0, "before any seek: none under way, and the number is 0");
  const uint64_t first = run.Join(StandIn("first", &log));
  const uint64_t second = run.Join(StandIn("second", &log));
  const uint64_t third = run.Join(StandIn("third", &log));
  ExpectAsked(log, {}, "joining asks nothing");
  Expect(first != 0 && second != 0 && third != 0, "a party's number is never 0");
  Expect(first != second && second != third && first != third, "each party has a number of its own");
  Expect(run.Parties() == 3, "three parties have joined");

  Expect(run.Begin(41).ok(), "the seek begins");
  ExpectAsked(
      log,
      {"begin first under 41", "begin second under 41", "begin third under 41"},
      "a seek: each party in the order they joined, under the seek's number, before Begin returns");
  Expect(run.Sequence() == 41, "the number of the seek that began");

  // The next seek has another number, and the parties are asked again.
  run.Flushed();
  run.End();
  Expect(run.Begin(97).ok(), "the next seek begins");
  ExpectAsked(log, {"begin first under 97", "begin second under 97", "begin third under 97"}, "the next seek");
  Expect(run.Sequence() == 97, "the number of the next seek");
}

void TestAPartyThatFails() {
  Log log;
  RunSeek run;
  const uint64_t sound = run.Join(StandIn("sound", &log));
  const uint64_t stuck = run.Join(StandIn("stuck", &log, "f"));
  const uint64_t spare = run.Join(StandIn("spare", &log, "f", true));
  const uint64_t after = run.Join(StandIn("after", &log));
  const std::vector<std::pair<std::string, uint64_t>> all{
      {"sound", sound}, {"stuck", stuck}, {"spare", spare}, {"after", after}};

  const absl::Status began = run.Begin(7);
  Expect(
      absl::IsDeadlineExceeded(began) && began.message() == "stuck could not begin the seek",
      "the answer is the failure of the party the run does not go on without: " + began.ToString());
  ExpectAsked(
      log,
      {"begin sound under 7", "begin stuck under 7", "begin spare under 7", "begin after under 7"},
      "every party is asked whatever another answered");
  Expect(run.UnderWay(), "a seek that a party could not begin is under way all the same: its caller ends it");
  run.Flushed();
  Expect(Taken(run, all) == "sound, after", "a party that could not begin the seek is owed no first picture");

  // A party that failed is left out from then on.
  Expect(run.Begin(8).ok(), "the next seek, without the parties that failed");
  ExpectAsked(log, {"begin sound under 8", "begin after under 8"}, "a party that failed is not asked again");
  run.Flushed();
  Expect(Taken(run, all) == "sound, after", "and is owed nothing at the next seek");

  // The run goes on without a party that says so: its failure changes no answer.
  RunSeek spared;
  spared.Join(StandIn("spare", &log, "f", true));
  spared.Join(StandIn("sound", &log));
  Expect(spared.Begin(9).ok(), "a seek that only a spared party could not begin is begun");
  ExpectAsked(log, {"begin spare under 9", "begin sound under 9"}, "the spared party was asked");

  // The first failure is the answer, among those the run does not go on without.
  RunSeek two;
  two.Join(StandIn("spare", &log, "f", true));
  two.Join(StandIn("one", &log, "f"));
  two.Join(StandIn("two", &log, "f"));
  Expect(two.Begin(10).message() == "one could not begin the seek", "the first failure is the answer");
  log.clear();

  // A party that fails at its second seek began the first.
  RunSeek later;
  const uint64_t once = later.Join(StandIn("once", &log, "of"));
  Expect(later.Begin(11).ok(), "its first seek");
  later.Flushed();
  Expect(later.TakeFirst(once), "it is owed the first seek's first picture");
  Expect(!later.Begin(12).ok(), "its second seek fails");
  later.Flushed();
  Expect(!later.TakeFirst(once), "and it is owed nothing for the seek it could not begin");
  log.clear();

  // The same where the first seek's flush was never said over, as where a step behind the flush failed: what
  // the party began then is no beginning of the next seek.
  RunSeek unended;
  const uint64_t turned = unended.Join(StandIn("turned", &log, "of"));
  Expect(unended.Begin(16).ok(), "a seek whose flush is never said over");
  Expect(!unended.Begin(17).ok(), "the next seek, which the party cannot begin");
  unended.Flushed();
  Expect(!unended.TakeFirst(turned), "it is owed nothing for that seek, whatever it began before");
  log.clear();

  // A party with nothing to retire gives no function, and begins every seek.
  RunSeek plain;
  const uint64_t taker = plain.Join(RunSeek::Party{});
  Expect(plain.Begin(13).ok(), "a seek with a party that gives no function");
  plain.Flushed();
  Expect(plain.TakeFirst(taker) && !plain.TakeFirst(taker), "it is owed its first picture, once");
}

void TestTheFirstPicture() {
  Log log;
  RunSeek run;
  const uint64_t one = run.Join(StandIn("one", &log));
  const uint64_t two = run.Join(StandIn("two", &log));
  const std::vector<std::pair<std::string, uint64_t>> both{{"one", one}, {"two", two}};
  Expect(Taken(run, both) == "nobody", "a run that has not sought owes no first picture");

  Expect(run.Begin(1).ok(), "the seek begins");
  Expect(Taken(run, both) == "nobody", "while the flush is not over a picture is the old place's: nothing is owed");
  run.Flushed();
  Expect(run.TakeFirst(one), "once the flush is over the first party is owed its first picture");
  Expect(!run.TakeFirst(one), "and takes it once");
  run.End();
  Expect(run.TakeFirst(two), "the second party's is still owed after the seek is over for the pipeline");
  Expect(Taken(run, both) == "nobody", "each took its own, once");
  Expect(!run.TakeFirst(0) && !run.TakeFirst(two + 100), "a number no party has is owed nothing");

  // The flush's end said again owes nothing more, and so does one with no seek begun.
  run.Flushed();
  Expect(Taken(run, both) == "nobody", "the flush's end said again owes nothing more");
  RunSeek idle;
  const uint64_t alone = idle.Join(StandIn("alone", &log));
  idle.Flushed();
  Expect(!idle.TakeFirst(alone), "the end of a flush with no seek begun owes nothing");

  // A first picture that was never taken is not owed twice: the next seek owes one.
  Expect(run.Begin(2).ok(), "the second seek begins");
  run.Flushed();
  Expect(run.TakeFirst(one), "the second seek's first picture, taken by the first party alone");
  Expect(run.Begin(3).ok(), "the third seek begins before the second party took the second's");
  Expect(Taken(run, both) == "nobody", "what the place before owed is owed no more once the next seek begins");
  run.Flushed();
  Expect(Taken(run, both) == "one, two", "the third seek owes each party one first picture");
  Expect(Taken(run, both) == "nobody", "and no second one");
  log.clear();
}

// A party that is told when the flush is over, and writes down whether its first picture was owed while it
// was told.
RunSeek::Party Counting(
    const std::string& name,
    Log* log,
    RunSeek* run,
    const uint64_t* number,
    std::string begins = "o") {
  RunSeek::Party party = StandIn(name, log, std::move(begins));
  party.flushed = [=] { log->push_back("flushed " + name + (run->TakeFirst(*number) ? " and owed" : "")); };
  return party;
}

void TestToldWhenTheFlushIsOver() {
  Log log;
  RunSeek run;
  uint64_t one = 0, stuck = 0, plain = 0, two = 0;
  one = run.Join(Counting("one", &log, &run, &one));
  stuck = run.Join(Counting("stuck", &log, &run, &stuck, "f"));
  plain = run.Join(StandIn("plain", &log));
  two = run.Join(Counting("two", &log, &run, &two));
  run.Flushed();
  ExpectAsked(log, {}, "the end of a flush with no seek begun tells nobody");

  Expect(!run.Begin(5).ok(), "a seek one party cannot begin");
  log.clear();
  run.Flushed();
  ExpectAsked(
      log,
      {"flushed one", "flushed two"},
      "each party that began the seek is told that its flush is over, in the order they joined; one that could "
      "not begin it and one that gives no function are not; and none is owed its first picture while it is told");
  Expect(
      run.TakeFirst(one) && run.TakeFirst(plain) && run.TakeFirst(two) && !run.TakeFirst(stuck),
      "the first pictures are owed once every party has been told");
  run.Flushed();
  ExpectAsked(log, {}, "the flush's end said again tells nobody");
  run.End();

  // A party that left before the flush was over is told nothing; one that joined meanwhile neither.
  Expect(run.Begin(6).ok(), "the next seek, without the party that failed");
  log.clear();
  run.Leave(one);
  uint64_t late = 0;
  late = run.Join(Counting("late", &log, &run, &late));
  run.Flushed();
  ExpectAsked(log, {"flushed two"}, "a party that left is not told, and one that joined after the seek began is not");
  run.End();
}

void TestJoiningAndLeaving() {
  Log log;
  RunSeek run;
  const uint64_t early = run.Join(StandIn("early", &log));
  const uint64_t leaver = run.Join(StandIn("leaver", &log));
  run.Leave(0);
  run.Leave(leaver + 100);
  Expect(run.Parties() == 2, "a number nobody has takes no party with it");

  // A party made while a seek is under way: before its flush is over, and after.
  Expect(run.Begin(21).ok(), "the seek begins");
  log.clear();
  const uint64_t during = run.Join(StandIn("during", &log));
  run.Flushed();
  const uint64_t behind = run.Join(StandIn("behind", &log));
  ExpectAsked(log, {}, "a party that joins while a seek is under way is not asked to begin it");
  Expect(during != early && during != leaver && behind != during, "a number is not given a second time");
  const std::vector<std::pair<std::string, uint64_t>> all{
      {"early", early}, {"leaver", leaver}, {"during", during}, {"behind", behind}};
  Expect(Taken(run, all) == "early, leaver", "and is owed no first picture: its first is its own");
  run.End();

  // It is asked at the next seek, and a party that left is not.
  run.Leave(leaver);
  Expect(run.Parties() == 3, "one party has left");
  Expect(run.Begin(22).ok(), "the next seek begins");
  ExpectAsked(
      log,
      {"begin early under 22", "begin during under 22", "begin behind under 22"},
      "the next seek: who is here now, in the order they joined");

  // A party that leaves while it is owed a first picture is owed none, and neither is one that leaves
  // between the beginning and the flush's end.
  run.Leave(during);
  run.Flushed();
  run.Leave(behind);
  Expect(Taken(run, all) == "early", "who left is owed nothing");
  run.Leave(early);
  run.Leave(early);
  Expect(run.Parties() == 0, "all have left, and who has left does not leave again");
  Expect(run.Begin(23).ok(), "a seek with no party begins");
  ExpectAsked(log, {}, "and asks nobody");
  Expect(run.UnderWay() && run.Sequence() == 23, "it is under way under its number all the same");
}

void TestALeaveWaits() {
  // A party is beginning a seek; whoever lets it go meanwhile has to wait until that call is over.
  std::mutex mutex;
  std::condition_variable changed;
  bool entered = false, release = false;
  std::atomic<bool> left{false};
  RunSeek run;
  RunSeek::Party party;
  party.begin = [&](uint32_t) -> absl::Status {
    std::unique_lock lock(mutex);
    entered = true;
    changed.notify_all();
    changed.wait(lock, [&] { return release; });
    return absl::OkStatus();
  };
  const uint64_t number = run.Join(std::move(party));
  std::thread beginning([&] { (void)run.Begin(31); });
  {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return entered; });
  }
  std::thread leaving([&] {
    run.Leave(number);
    left.store(true);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  Expect(!left.load(), "a leave does not return while its party is beginning a seek");
  {
    std::lock_guard lock(mutex);
    release = true;
  }
  changed.notify_all();
  beginning.join();
  leaving.join();
  Expect(left.load(), "the leave returns once the beginning is over");
  run.Flushed();
  Expect(!run.TakeFirst(number), "and the party that left is owed nothing");
}

// What a party's function holds goes when the party leaves, once the seek's own lock is given back:
// letting it go can ask the seek again, as an element's last reference does on its way.
void TestWhatAPartyHeld() {
  struct Held {
    RunSeek* run;
    bool* gone;
    size_t* parties;
    ~Held() {
      *parties = run->Parties();
      *gone = true;
    }
  };
  RunSeek run;
  bool gone = false;
  size_t parties = 99;
  std::shared_ptr<Held> held(new Held{&run, &gone, &parties});
  RunSeek::Party party;
  party.begin = [held](uint32_t) { return absl::OkStatus(); };
  held.reset();
  const uint64_t number = run.Join(std::move(party));
  party = {};
  Expect(!gone, "what a party holds is kept while it is joined");
  run.Leave(number + 1);
  Expect(!gone, "and while another number leaves");
  run.Leave(number);
  Expect(gone, "what a party held goes as it leaves");
  Expect(parties == 0, "and can ask the seek as it goes: the seek's lock is given back by then");
}

// A thread that brings a party a picture asks for its first while a seek is beginning, which is waiting for
// that thread: the question is answered, without the lock the beginning holds.
void TestAPictureWhileASeekBegins() {
  RunSeek run;
  uint64_t number = 0;
  std::atomic<int> answered{-1};
  RunSeek::Party party;
  party.begin = [&](uint32_t) -> absl::Status {
    // The party retires its work: it waits for its picture's thread, which asks meanwhile.
    std::thread picture([&] { answered.store(run.TakeFirst(number) ? 1 : 0); });
    picture.join();
    return absl::OkStatus();
  };
  number = run.Join(std::move(party));
  // The seek before left its first picture owed.
  (void)run.Begin(50);
  run.Flushed();
  answered.store(-1);
  // The seek that is watched: a beginning that never returns is a failure, not a test that never ends.
  auto began = std::async(std::launch::async, [&] { return run.Begin(51); });
  if (began.wait_for(std::chrono::seconds(20)) != std::future_status::ready) {
    std::cerr << "FAILED: a picture's thread waited for the seek that was waiting for it" << std::endl;
    std::_Exit(1);
  }
  Expect(began.get().ok(), "the seek begins while a picture's thread asks");
  Expect(answered.load() == 0, "the picture is the old place's: what the seek before owed is owed no more");
  run.Flushed();
  Expect(run.TakeFirst(number), "and the new place's first picture is owed once the flush is over");
}

void TestUnderWay() {
  Log log;
  RunSeek run;
  run.Join(StandIn("party", &log));
  Expect(!run.UnderWay(), "no seek is under way before one begins");
  run.End();
  run.Flushed();
  Expect(!run.UnderWay(), "an end and a flush's end with no seek begun leave none under way");
  Expect(run.Begin(61).ok() && run.UnderWay(), "a seek is under way from its beginning");
  run.Flushed();
  Expect(run.UnderWay(), "and while its flush is over and the pipeline does not play the new place yet");
  run.End();
  Expect(!run.UnderWay(), "not once it is over for the pipeline");
  run.End();
  Expect(!run.UnderWay(), "an end said again is nothing");
  Expect(run.Sequence() == 61, "the last seek's number stays");
  // A seek that ends before its flush is over, as one that failed does.
  Expect(run.Begin(62).ok() && run.UnderWay(), "the next seek is under way");
  run.End();
  Expect(!run.UnderWay(), "a seek that ended before its flush was over is not under way");
  // A seek that begins while one is under way is the one under way.
  Expect(run.Begin(63).ok() && run.Begin(64).ok(), "two beginnings");
  Expect(run.UnderWay() && run.Sequence() == 64, "the later one's number");
  run.End();
  Expect(!run.UnderWay(), "one end ends it");
  log.clear();
}

// Whether the stream's end has reached a party: each party's own word, as it stands when it is asked, of
// the parties that are joined. A party that gives none has nothing an end finishes, and a seek changes no
// answer.
void TestTheStreamsEnd() {
  RunSeek run;
  Expect(!run.EndAtAParty(), "no party, no end");
  Log log;
  run.Join(StandIn("plain", &log));
  Expect(!run.EndAtAParty(), "a party that does not say has had none");
  bool first = false, second = false;
  int asked = 0;
  RunSeek::Party one, two;
  one.ended = [&] {
    ++asked;
    return first;
  };
  two.ended = [&] {
    ++asked;
    return second;
  };
  run.Join(std::move(one));
  const uint64_t last = run.Join(std::move(two));
  Expect(!run.EndAtAParty() && asked == 2, "every party that says is asked, and none has had the end");
  second = true;
  Expect(run.EndAtAParty(), "the end has reached the last party");
  first = true;
  second = false;
  Expect(run.EndAtAParty(), "or an earlier one");
  first = false;
  second = true;
  Expect(run.Begin(81).ok(), "a seek begins over parties that give no beginning");
  Expect(run.EndAtAParty(), "a seek changes no party's word");
  run.Flushed();
  run.End();
  run.Leave(last);
  Expect(!run.EndAtAParty(), "a party that has left is not asked");
  ExpectAsked(log, {"begin plain under 81"}, "the party that begins was asked to");
}

void TestTheRunsOwn() {
  RunSeek& run = RunSeek::OfTheRun();
  Expect(&run == &RunSeek::OfTheRun(), "the process has one");
  Expect(!run.UnderWay() && run.Sequence() == 0 && run.Parties() == 0, "it begins with no seek and no party");
  Log log;
  const uint64_t party = run.Join(StandIn("output", &log));
  Expect(run.Begin(71).ok() && run.UnderWay(), "it begins a seek");
  run.Flushed();
  run.End();
  Expect(run.TakeFirst(party) && !run.UnderWay(), "and owes its party the first picture");
  ExpectAsked(log, {"begin output under 71"}, "the process's own");
  run.Leave(party);
  Expect(run.Begin(72).ok(), "with no party");
  run.End();
  ExpectAsked(log, {}, "the process's own with no party");
}
} // namespace

int main() {
  TestTheOrder();
  TestAPartyThatFails();
  TestTheFirstPicture();
  TestToldWhenTheFlushIsOver();
  TestJoiningAndLeaving();
  TestALeaveWaits();
  TestWhatAPartyHeld();
  TestAPictureWhileASeekBegins();
  TestUnderWay();
  TestTheStreamsEnd();
  TestTheRunsOwn();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
