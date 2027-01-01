// The slot of a lent reader (LentReader.h), with things in the place of readers: what is put stays until
// it is taken, replaced or let go; what leaves without being handed on ends on the thread that made it
// leave, with the slot's lock free, so that an end may ask the slot; four threads at once, with every
// thing told by its name; and the process's slot is one, which the end of a pass empties. And the note of
// a giving (GivenNote, unit 24c), with holders of the test's own in the place of elements: what was given
// comes back through the note once, from a holder that still is and has not taken it; the note is dropped
// where its holder says it took the thing, where the thing is asked back, and where another giving is
// noted; a holder that is gone is found gone by the asking and never touched; a holder that is not named
// is never asked; and a holder's own taking beside a taking back, on two threads, leaves the thing with
// one of them. No device, no reader and no GStreamer.
// docs/gpu-backend-one-application-plan.md, units 29d and 24c.
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/LentReader.h"

namespace {
using hm::application::amd::GivenNote;
using hm::application::amd::LentSlot;

int failures = 0;
int checks = 0;

void Expect(bool ok, const std::string& what) {
  ++checks;
  if (!ok) {
    ++failures;
    std::cerr << "FAILED: " << what << std::endl;
    // A sweep of single edits asks one thing of a run: whether anything fails.
    if (std::getenv("HSTREAM_TEST_ENDS_AT_FIRST_FAILURE")) {
      std::cout << checks << " checks, " << failures << " failed" << std::endl;
      std::_Exit(1);
    }
  }
}

// One end of a thing: its name, the thread it ended on, whether the slot answered a question asked from
// another thread while the thing ended (it does not while its lock is held), and what it answered.
struct End {
  std::string name;
  std::thread::id thread;
  bool slot_answered = false;
  bool slot_held = false;
};

struct Ends {
  std::mutex mutex;
  std::vector<End> all;
  std::atomic<int> count{0};
};

// A thing in a reader's place. Its end asks the slot it was put in, from another thread and with a bound:
// a slot that ended it under its own lock would not answer.
class Thing {
 public:
  Thing(std::string name, Ends* ends, LentSlot<Thing>* slot) : name_(std::move(name)), ends_(ends), slot_(slot) {}
  Thing(Thing&& other) noexcept : name_(std::move(other.name_)), ends_(other.ends_), slot_(other.slot_) {
    other.ends_ = nullptr;
  }
  Thing& operator=(Thing&& other) noexcept {
    if (this != &other) {
      Finish();
      name_ = std::move(other.name_);
      ends_ = other.ends_;
      slot_ = other.slot_;
      other.ends_ = nullptr;
    }
    return *this;
  }
  ~Thing() {
    Finish();
  }
  const std::string& name() const {
    return name_;
  }

 private:
  // What was moved out of ends nothing.
  void Finish() {
    if (!ends_)
      return;
    End end{name_, std::this_thread::get_id()};
    if (slot_) {
      auto asked = std::make_shared<std::promise<bool>>();
      auto answer = asked->get_future();
      std::thread([slot = slot_, asked] { asked->set_value(slot->Holds()); }).detach();
      end.slot_answered = answer.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
      end.slot_held = end.slot_answered && answer.get();
    }
    ends_->count.fetch_add(1);
    std::lock_guard<std::mutex> lock(ends_->mutex);
    ends_->all.push_back(std::move(end));
    ends_ = nullptr;
  }
  std::string name_;
  Ends* ends_;
  LentSlot<Thing>* slot_;
};

void TestOneThread() {
  Ends ends;
  LentSlot<Thing> slot;
  const auto here = std::this_thread::get_id();
  Expect(
      !slot.Holds() && !slot.Take() && !slot.LetGo(), "an empty slot holds nothing, gives nothing and lets nothing go");

  // What is put stays until it is taken, and a thing that is taken has not ended.
  slot.Put(Thing("first", &ends, &slot));
  Expect(slot.Holds() && ends.count == 0, "a thing that is put stands in the slot, and has not ended");
  {
    auto taken = slot.Take();
    Expect(taken && taken->name() == "first", "what is taken is what was put");
    Expect(!slot.Holds() && !slot.Take(), "and the slot is empty from then on");
    Expect(ends.count == 0, "a thing that is taken has not ended");
  }
  Expect(ends.count == 1 && ends.all[0].name == "first", "it ends with whoever took it");

  // A second thing put on a first: the first ends where the second is put, with the lock free, and the
  // slot holds the second by then.
  slot.Put(Thing("second", &ends, &slot));
  slot.Put(Thing("third", &ends, &slot));
  Expect(ends.count == 2 && ends.all[1].name == "second", "a thing that is put ends the one that stood there");
  Expect(ends.all[1].thread == here, "on the thread that put it");
  Expect(
      ends.all[1].slot_answered && ends.all[1].slot_held,
      "with the slot's lock free, and the new thing in the slot already");
  Expect(slot.Holds(), "the slot holds the thing that was put last");

  // Let go: the thing ends here, with the lock free and the slot empty.
  Expect(slot.LetGo(), "a slot that holds a thing lets it go");
  Expect(ends.count == 3 && ends.all[2].name == "third" && ends.all[2].thread == here, "which ends on this thread");
  Expect(ends.all[2].slot_answered && !ends.all[2].slot_held, "with the slot's lock free and the slot empty");
  Expect(!slot.Holds() && !slot.LetGo(), "and a second time there is nothing to let go");

  // A slot that goes with a thing in it ends the thing.
  {
    LentSlot<Thing> short_lived;
    short_lived.Put(Thing("last", &ends, nullptr));
  }
  Expect(ends.count == 4 && ends.all[3].name == "last", "a slot that goes ends what it holds");
}

void TestTwoThreads() {
  // Two threads put, twenty thousand things each, while a third takes and a fourth lets go, all four from
  // one start and with nothing between two calls. Every thing has a name, so what became of each is told:
  // it ended once; what the third thread took was a thing that was put, was taken once and ended with that
  // thread; and that thread ended nothing it did not take. The slot's lock is what this holds, and it holds
  // it as far as the threads meet: how often an exchange without the lock fails it is in the plan's section.
  Ends ends;
  LentSlot<Thing> slot;
  constexpr int kEach = 20000;
  std::atomic<bool> go{false};
  std::atomic<int> putting{2};
  std::vector<std::string> taken;
  std::atomic<int> let_go{0};
  std::thread::id taker;
  std::vector<std::thread> threads;
  for (int putter = 0; putter < 2; ++putter)
    threads.emplace_back([&, putter] {
      while (!go.load())
        std::this_thread::yield();
      for (int i = 0; i < kEach; ++i)
        slot.Put(Thing(std::to_string(putter) + ":" + std::to_string(i), &ends, nullptr));
      putting.fetch_sub(1);
    });
  threads.emplace_back([&] {
    while (!go.load())
      std::this_thread::yield();
    while (putting.load() > 0)
      if (auto thing = slot.Take())
        taken.push_back(thing->name());
  });
  taker = threads.back().get_id();
  threads.emplace_back([&] {
    while (!go.load())
      std::this_thread::yield();
    while (putting.load() > 0)
      if (slot.LetGo())
        let_go.fetch_add(1);
  });
  go.store(true);
  for (auto& thread : threads)
    thread.join();
  slot.LetGo();
  Expect(!slot.Holds(), "the slot is empty when every thread is done");
  // Each thing's ends by its name, and the names that ended with the thread that takes.
  std::map<std::string, int> ended;
  std::set<std::string> with_the_taker;
  for (const auto& end : ends.all) {
    ++ended[end.name];
    if (end.thread == taker)
      with_the_taker.insert(end.name);
  }
  bool each_once = static_cast<int>(ended.size()) == 2 * kEach;
  for (int putter = 0; each_once && putter < 2; ++putter)
    for (int i = 0; each_once && i < kEach; ++i) {
      const auto found = ended.find(std::to_string(putter) + ":" + std::to_string(i));
      each_once = found != ended.end() && found->second == 1;
    }
  Expect(
      ends.count == 2 * kEach && static_cast<int>(ends.all.size()) == 2 * kEach && each_once,
      "every thing two threads put ended once, by its name: " + std::to_string(ends.count.load()) + " ends of " +
          std::to_string(ended.size()) + " names");
  const std::set<std::string> names(taken.begin(), taken.end());
  Expect(
      names.size() == taken.size() && names == with_the_taker,
      "what was taken was a thing that was put, taken once, and ended with the thread that took it and nowhere "
      "else; and that thread ended nothing more: " +
          std::to_string(taken.size()) + " taken, " + std::to_string(names.size()) + " names, " +
          std::to_string(with_the_taker.size()) + " ended with that thread");
  std::cout << "two threads put " << 2 * kEach << " things: " << taken.size() << " were taken, " << let_go.load()
            << " let go, and the others ended where the next was put or with the last" << std::endl;
}

void TestTheProcesssSlot() {
  auto& slot = hm::application::amd::LentReaderOfTheProcess();
  Expect(&slot == &hm::application::amd::LentReaderOfTheProcess(), "the process has one slot of a lent reader");
  Expect(!slot.Holds(), "which is empty before any source has run");
  // With no element there is nothing to lend and nothing to give to.
  Expect(!hm::application::amd::LendReaderOf(nullptr), "nothing is lent of no element");
  Expect(!hm::application::amd::GiveLentReaderTo(nullptr), "an empty slot gives nothing");
  // A reader that stands in the slot and is given to nothing ends there: the slot is empty afterwards.
  hm::program::VaStereoLentReader lent;
  lent.config.frame_offsets = {1.5, 0};
  slot.Put(std::move(lent));
  Expect(slot.Holds(), "a reader's place is taken");
  Expect(
      !hm::application::amd::GiveLentReaderTo(nullptr) && !slot.Holds(),
      "what nothing takes ends, and the slot is empty");
  Expect(!slot.LetGo(), "so there is nothing left to let go");
  // The end at a pass's end: nothing for an empty slot; what stands there ends, under a bound that an end
  // which comes at once never meets, and under none where the reader's own time is none.
  Expect(!hm::application::amd::EndLentReader(), "an empty slot has no reader to end");
  for (const GstClockTime operation : {GstClockTime{0}, GstClockTime{5 * GST_SECOND}}) {
    hm::program::VaStereoLentReader last;
    last.config.readers[0].operation_timeout = operation;
    slot.Put(std::move(last));
    Expect(
        hm::application::amd::EndLentReader() && !slot.Holds(),
        "what stands in the slot at a pass's end ends there, and the slot is empty");
  }
  Expect(!hm::application::amd::EndLentReader(), "and a second end has nothing to end");
}

// A holder in an element's place: it holds what it was given until it takes it for its own, as an element's
// thread does where it starts, or gives it back; both under its one lock, so that one of the two has the
// thing. It counts how often it was asked for the thing back.
struct Holder {
  std::mutex mutex;
  std::optional<Thing> given, own;
  int asked = 0;

  void Give(Thing thing) {
    std::lock_guard<std::mutex> lock(mutex);
    given.emplace(std::move(thing));
  }
  // Its own taking. True where it took the thing.
  bool TakeForItsOwn() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!given)
      return false;
    own.emplace(std::move(*given));
    given.reset();
    return true;
  }
  // The thing back, where it has not taken it.
  std::optional<Thing> Back() {
    std::lock_guard<std::mutex> lock(mutex);
    ++asked;
    std::optional<Thing> back = std::move(given);
    given.reset();
    return back;
  }
  int Asked() {
    std::lock_guard<std::mutex> lock(mutex);
    return asked;
  }
};

// What a giver lets the note ask of a holder: over a weak reference, as the sources' side asks an element.
GivenNote<Thing>::Back BackOf(const std::shared_ptr<Holder>& holder) {
  const std::weak_ptr<Holder> weak = holder;
  return [weak]() -> std::optional<Thing> {
    const auto held = weak.lock();
    return held ? held->Back() : std::nullopt;
  };
}

void TestTheNote() {
  Ends ends;
  GivenNote<Thing> note;
  const auto here = std::this_thread::get_id();
  int other = 0;
  Expect(!note.Noted() && !note.TakeBack() && !note.Drop(&other), "an empty note names nobody, gives nothing back and drops nothing");

  // A giving that is noted: the thing comes back through the note, once, and has not ended.
  auto first = std::make_shared<Holder>();
  first->Give(Thing("first", &ends, nullptr));
  note.Note(first.get(), BackOf(first));
  Expect(note.Noted(), "a giving that is noted names its holder");
  {
    auto back = note.TakeBack();
    Expect(back && back->name() == "first" && ends.count == 0, "what was given comes back through the note, and has not ended");
    Expect(!note.Noted() && first->Asked() == 1, "the note is dropped with it, and the holder was asked once");
    Expect(!note.TakeBack() && first->Asked() == 1, "a second taking back finds no note, and asks nobody");
  }
  Expect(ends.count == 1 && ends.all[0].name == "first" && ends.all[0].thread == here, "it ends with whoever took it back");

  // The holder's own taking, and its word: the note is dropped, and the holder is not asked again.
  auto second = std::make_shared<Holder>();
  second->Give(Thing("second", &ends, nullptr));
  note.Note(second.get(), BackOf(second));
  Expect(!note.Drop(&other) && note.Noted(), "the word of one the note does not name drops nothing");
  Expect(second->TakeForItsOwn() && note.Drop(second.get()), "a holder takes the thing for its own and says so");
  Expect(!note.Noted(), "the note is dropped where its holder says it took the thing");
  Expect(!note.TakeBack() && second->Asked() == 0, "nothing comes back, and a holder that took its thing is never asked");
  Expect(!note.Drop(second.get()), "and its word a second time drops nothing");
  Expect(ends.count == 1, "what a holder took is the holder's: it has not ended");

  // A holder that took the thing and whose word has not come yet: it still is, so the note names it, and it
  // answers under its own lock that it has nothing to give back.
  auto third = std::make_shared<Holder>();
  third->Give(Thing("third", &ends, nullptr));
  note.Note(third.get(), BackOf(third));
  Expect(third->TakeForItsOwn() && note.Noted(), "a holder that took its thing and has not said so is still named");
  Expect(!note.TakeBack() && third->Asked() == 1 && ends.count == 1, "asked for the thing back it gives none: the holder's lock decides");
  Expect(!note.Noted() && !note.Drop(third.get()), "and the note is dropped: its word, when it comes, finds none");

  // A holder that is gone. What it held ended with it. The note stands until it is asked, and says nothing
  // of its holder; asked, it finds nobody, touches nothing and is dropped.
  auto fourth = std::make_shared<Holder>();
  fourth->Give(Thing("fourth", &ends, nullptr));
  note.Note(fourth.get(), BackOf(fourth));
  fourth.reset();
  Expect(ends.count == 2 && ends.all[1].name == "fourth", "a holder that goes ends what it was given");
  Expect(note.Noted(), "a note whose holder is gone stands until it is asked");
  Expect(!note.TakeBack() && !note.Noted(), "asked, nothing comes back from a holder that is gone, and the note is dropped");

  // A second giving is noted in the first's place: the first holder keeps its thing and is not asked.
  auto fifth = std::make_shared<Holder>(), sixth = std::make_shared<Holder>();
  fifth->Give(Thing("fifth", &ends, nullptr));
  sixth->Give(Thing("sixth", &ends, nullptr));
  note.Note(fifth.get(), BackOf(fifth));
  note.Note(sixth.get(), BackOf(sixth));
  Expect(!note.Drop(fifth.get()) && note.Noted(), "a later giving takes the note: the earlier holder's word drops nothing");
  {
    auto back = note.TakeBack();
    Expect(back && back->name() == "sixth" && fifth->Asked() == 0 && sixth->Asked() == 1, "what comes back is the later holder's, and the earlier one is not asked");
  }
  Expect(ends.count == 3 && ends.all[2].name == "sixth", "and it ends with whoever took it back");
  fifth.reset();
  Expect(ends.count == 4 && ends.all[3].name == "fifth", "the earlier holder's thing ends with that holder");
}

void TestTheNoteOnTwoThreads() {
  // A holder's own taking, with its word behind it, beside a taking back through the note: two threads from
  // one start, five thousand times. Each time one of the two has the thing and the other finds none: the
  // holder took it and nothing came back, or it came back and the holder took nothing; and each thing ends
  // once, with the one that has it.
  Ends ends;
  constexpr int kRounds = 5000;
  int to_the_holder = 0, to_the_giver = 0, both = 0, neither = 0;
  for (int round = 0; round < kRounds; ++round) {
    GivenNote<Thing> note;
    auto holder = std::make_shared<Holder>();
    holder->Give(Thing(std::to_string(round), &ends, nullptr));
    note.Note(holder.get(), BackOf(holder));
    std::atomic<bool> go{false};
    bool took = false;
    std::optional<Thing> back;
    std::thread starts([&] {
      while (!go.load())
        std::this_thread::yield();
      took = holder->TakeForItsOwn();
      if (took)
        note.Drop(holder.get());
    });
    std::thread takes_back([&] {
      while (!go.load())
        std::this_thread::yield();
      back = note.TakeBack();
    });
    go.store(true);
    starts.join();
    takes_back.join();
    to_the_holder += took && !back;
    to_the_giver += !took && back && back->name() == std::to_string(round);
    both += took && back;
    neither += !took && !back;
  }
  Expect(
      both == 0 && neither == 0 && to_the_holder + to_the_giver == kRounds,
      "a holder's own taking beside a taking back: one of the two has the thing each time: " +
          std::to_string(to_the_holder) + " times the holder, " + std::to_string(to_the_giver) + " times the giver, " +
          std::to_string(both) + " both, " + std::to_string(neither) + " neither");
  std::map<std::string, int> ended;
  for (const auto& end : ends.all)
    ++ended[end.name];
  bool each_once = static_cast<int>(ended.size()) == kRounds;
  for (const auto& [name, times] : ended)
    each_once = each_once && times == 1;
  Expect(ends.count == kRounds && each_once, "and every thing ended once: " + std::to_string(ends.count.load()) + " ends");
}
} // namespace

int main() {
  TestOneThread();
  TestTwoThreads();
  TestTheProcesssSlot();
  TestTheNote();
  TestTheNoteOnTwoThreads();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
