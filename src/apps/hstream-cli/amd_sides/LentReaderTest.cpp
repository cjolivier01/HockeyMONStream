// The slot of a lent reader (LentReader.h), with things in the place of readers: what is put stays until
// it is taken, replaced or let go; what leaves without being handed on ends on the thread that made it
// leave, with the slot's lock free, so that an end may ask the slot; two threads; and the process's slot is
// one, which the end of a pass empties. No device, no reader and no GStreamer.
// docs/gpu-backend-one-application-plan.md, unit 29d.
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/LentReader.h"

namespace {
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
  // Two threads put, one takes and one lets go, a thousand times each: every thing ends once, or is taken
  // once, and none is lost.
  Ends ends;
  LentSlot<Thing> slot;
  constexpr int kEach = 1000;
  std::atomic<int> taken{0};
  std::vector<std::thread> threads;
  for (int putter = 0; putter < 2; ++putter)
    threads.emplace_back([&, putter] {
      for (int i = 0; i < kEach; ++i)
        slot.Put(Thing(std::to_string(putter) + ":" + std::to_string(i), &ends, nullptr));
    });
  threads.emplace_back([&] {
    for (int i = 0; i < kEach; ++i) {
      if (auto thing = slot.Take())
        taken.fetch_add(1);
      std::this_thread::yield();
    }
  });
  threads.emplace_back([&] {
    for (int i = 0; i < kEach; ++i) {
      slot.LetGo();
      std::this_thread::yield();
    }
  });
  for (auto& thread : threads)
    thread.join();
  slot.LetGo();
  Expect(!slot.Holds(), "the slot is empty when every thread is done");
  Expect(
      ends.count == 2 * kEach && static_cast<int>(ends.all.size()) == 2 * kEach,
      "every thing two threads put ended once: " + std::to_string(ends.count.load()));
  Expect(taken.load() <= 2 * kEach, "and none was taken twice: " + std::to_string(taken.load()));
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
} // namespace

int main() {
  TestOneThread();
  TestTwoThreads();
  TestTheProcesssSlot();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
