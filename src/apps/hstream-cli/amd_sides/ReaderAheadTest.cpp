// A making that runs ahead (ReaderAhead.h), with things in the place of readers: what a making makes goes
// to the slot; the first that waits for it finds it there, within a bound, past which the making is stopped
// and what it made ends with it; each way a making is ended, and what becomes of what it made; the wake of
// a call that asks for no stop; the thread's signals; the process's own making, and the process's end: with
// a making in a call that does not return, which the process waits for; with one that never returns, which
// the watchdog ends, as it ends one that does not end at a wait's bound; that the process's object is made
// where the first making is begun, so that what was registered for the process's end before that runs
// behind the making's end; and that a thread of a shared pool which the making asks for takes the signals
// the process takes. And the end of what a process holds of a reader (EndWhatStands): the making, then what
// was given to a holder that never took it, then the slot's, in that order and under one watchdog, which
// ends a process whose given thing does not end; nothing done where nothing stands; that the process's
// object is made where a reader is first given, in a process that began no making; and that a making which
// does not end at a release is ended by the watchdog too. No device, no reader and no GStreamer pipeline.
// docs/gpu-backend-one-application-plan.md, unit 24c.
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "src/apps/hstream-cli/amd_sides/ReaderAhead.h"

namespace {
using hm::application::amd::Ahead;
using hm::application::amd::AheadStop;
using hm::application::amd::EndWhatStands;
using hm::application::amd::GivenNote;
using hm::application::amd::LentSlot;
using std::chrono::milliseconds;
using std::chrono::seconds;
using std::chrono::steady_clock;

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

// Waits until `done` answers yes, for five seconds at most.
template <typename Done>
bool Until(Done done) {
  const auto bound = steady_clock::now() + seconds(5);
  while (!done()) {
    if (steady_clock::now() > bound)
      return false;
    std::this_thread::sleep_for(milliseconds(1));
  }
  return true;
}

// Where things ended: each one's name and the thread it ended on.
struct Ends {
  std::mutex mutex;
  std::vector<std::pair<std::string, std::thread::id>> all;
  size_t Count() {
    std::lock_guard<std::mutex> lock(mutex);
    return all.size();
  }
  // The thread the thing `name` ended on, once; nothing where it has not ended or ended twice.
  std::optional<std::thread::id> Of(const std::string& name) {
    std::lock_guard<std::mutex> lock(mutex);
    std::optional<std::thread::id> found;
    for (const auto& [ended, thread] : all) {
      if (ended != name)
        continue;
      if (found)
        return std::nullopt;
      found = thread;
    }
    return found;
  }
};

// A thing in a reader's place: it ends once, where its last holder lets it go.
class Thing {
 public:
  Thing(std::string name, Ends* ends) : name_(std::move(name)), ends_(ends) {}
  Thing(Thing&& other) noexcept : name_(std::move(other.name_)), ends_(other.ends_) {
    other.ends_ = nullptr;
  }
  Thing& operator=(Thing&& other) noexcept {
    if (this != &other) {
      Finish();
      name_ = std::move(other.name_);
      ends_ = other.ends_;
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
  void Finish() {
    if (!ends_)
      return;
    std::lock_guard<std::mutex> lock(ends_->mutex);
    ends_->all.emplace_back(name_, std::this_thread::get_id());
    ends_ = nullptr;
  }
  std::string name_;
  Ends* ends_;
};

// What a making saw of itself.
struct Seen {
  std::atomic<bool> began{false}, asked{false}, returned{false};
  std::thread::id thread;
};

// A making that makes `name` at once.
Ahead<Thing>::Work Makes(const std::string& name, Ends* ends, Seen* seen = nullptr) {
  return [name, ends, seen](AheadStop&) -> std::optional<Thing> {
    if (seen) {
      seen->thread = std::this_thread::get_id();
      seen->began = true;
      seen->returned = true;
    }
    return Thing(name, ends);
  };
}

// A making that has made `name` and works on until it is let go (`release`) or stopped. Stopped, it ends
// what it made, as a making is to; let go, it hands it on.
Ahead<Thing>::Work Works(const std::string& name, Ends* ends, Seen* seen, std::atomic<bool>* release) {
  return [name, ends, seen, release](AheadStop& stop) -> std::optional<Thing> {
    seen->thread = std::this_thread::get_id();
    std::optional<Thing> made(Thing(name, ends));
    seen->began = true;
    while (!stop.Asked() && !release->load())
      std::this_thread::sleep_for(milliseconds(1));
    seen->asked = stop.Asked();
    seen->returned = true;
    if (stop.Asked())
      return std::nullopt;
    return made;
  };
}

void TestBegunAndWaitedFor() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  Expect(!ahead.Standing(), "nothing stands before a making is begun");
  Expect(ahead.Await(seconds(0)), "a wait with no making stands for nothing");
  Seen seen;
  Expect(ahead.Begin(Makes("first", &ends, &seen)), "a making is begun");
  Expect(ahead.Standing(), "and stands until it is waited for or ended");
  Expect(ahead.Await(seconds(5)), "the wait ends with the making");
  Expect(!ahead.Standing(), "a making that was waited for stands no longer");
  Expect(seen.thread != std::this_thread::get_id(), "the making ran on a thread of its own");
  auto taken = slot.Take();
  Expect(taken && taken->name() == "first", "what it made stands in the slot");
  Expect(ends.Count() == 0, "and has not ended");
  taken.reset();
  Expect(ends.Of("first") == std::this_thread::get_id(), "it ends where its holder lets it go");
  // A making that is let go while the wait stands: the wait ends with it.
  Seen works;
  std::atomic<bool> release{false};
  Expect(ahead.Begin(Works("second", &ends, &works, &release)), "a making that works on is begun");
  Expect(Until([&] { return works.began.load(); }), "it is at work");
  std::thread later([&] {
    std::this_thread::sleep_for(milliseconds(50));
    release = true;
  });
  const auto before = steady_clock::now();
  Expect(ahead.Await(seconds(5)), "a wait that began while the making worked ends with it");
  const auto waited = steady_clock::now() - before;
  later.join();
  Expect(waited >= milliseconds(40) && waited < seconds(4), "and lasted as long as the making");
  Expect(!works.asked, "a making that was waited for was not stopped");
  taken = slot.Take();
  Expect(taken && taken->name() == "second", "what it made stands in the slot");
}

void TestTheBound() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  Seen seen;
  std::atomic<bool> never{false};
  Expect(ahead.Begin(Works("late", &ends, &seen, &never)), "a making that does not end is begun");
  const auto before = steady_clock::now();
  Expect(!ahead.Await(milliseconds(60)), "a wait that passes its bound says so");
  const auto waited = steady_clock::now() - before;
  Expect(waited >= milliseconds(60) && waited < seconds(4), "the wait lasted its bound and little more");
  Expect(seen.returned && seen.asked, "past the bound the making was stopped, and waited for");
  Expect(!ahead.Standing(), "nothing stands behind it");
  Expect(!slot.Holds(), "nothing of it went to the slot");
  Expect(
      ends.Of("late") == seen.thread && seen.thread != std::this_thread::get_id(),
      "what it had made ended with it, on its own thread");
  // A bound of nothing stops a making that works at once.
  Seen again;
  Expect(ahead.Begin(Works("later", &ends, &again, &never)), "another is begun");
  Expect(Until([&] { return again.began.load(); }), "it is at work");
  Expect(!ahead.Await(seconds(0)) && again.returned && again.asked, "a bound of nothing stops it");
  Expect(!slot.Holds() && ends.Of("later") == again.thread, "and it made nothing that stands");
}

void TestEnded() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  ahead.End();
  Expect(!ahead.Standing() && ends.Count() == 0, "an end with no making does nothing");
  // Ended in the making.
  Seen seen;
  std::atomic<bool> never{false};
  Expect(ahead.Begin(Works("stopped", &ends, &seen, &never)), "a making is begun");
  Expect(Until([&] { return seen.began.load(); }), "it is at work");
  ahead.End();
  Expect(seen.returned && seen.asked, "an end stops the making and waits for its thread");
  Expect(!ahead.Standing() && !slot.Holds(), "nothing stands and nothing went to the slot");
  Expect(ends.Of("stopped") == seen.thread, "what it had made ended on its own thread");
  // Ended behind its end: what it put in the slot stays, for the slot's owner.
  Expect(ahead.Begin(Makes("made", &ends)), "a making that ends by itself is begun");
  Expect(Until([&] { return slot.Holds(); }), "what it made is in the slot");
  ahead.End();
  Expect(!ahead.Standing() && slot.Holds(), "an end behind the making's own leaves the slot as it is");
  Expect(ends.Count() == 1, "and ends nothing");
  auto taken = slot.Take();
  Expect(taken && taken->name() == "made", "the slot's owner has it");
  // A making that makes nothing.
  Expect(ahead.Begin([](AheadStop&) -> std::optional<Thing> { return std::nullopt; }), "a making that fails is begun");
  Expect(ahead.Await(seconds(5)) && !slot.Holds(), "it is waited for, and nothing stands in the slot");
  // A making that hands on what it made although it was stopped: the thing does not go to the slot.
  std::atomic<bool> began{false};
  Expect(
      ahead.Begin([&](AheadStop& stop) -> std::optional<Thing> {
        began = true;
        while (!stop.Asked())
          std::this_thread::sleep_for(milliseconds(1));
        return Thing("too late", &ends);
      }),
      "a making that returns a thing behind its stop is begun");
  Expect(Until([&] { return began.load(); }), "it is at work");
  ahead.End();
  Expect(!slot.Holds(), "what a stopped making returns does not go to the slot");
  Expect(
      ends.Of("too late").has_value() && ends.Of("too late") != std::this_thread::get_id(),
      "it ends on the making's thread");
}

// A making's two parts (ahead::OpenedThenPlaced): the opening is whole whatever comes, and the placing is
// under the stop. A stop that comes while the opening runs waits for it to end: the opening is given no stop
// and is not cut, the placing is not begun behind it, and what was opened ends on the making's thread.
void TestOpenedThenPlaced() {
  using hm::application::amd::ahead::OpenedThenPlaced;
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  struct Parts {
    std::atomic<bool> opening{false}, opened{false}, placing{false}, woken{false};
    std::atomic<int> placed{0};
  };
  // An opening that takes `lasts`, and a placing that works until it is let go or woken.
  const auto work = [&ends](Parts* parts, milliseconds lasts, std::atomic<bool>* release, bool lend = true) {
    return OpenedThenPlaced<Thing>(
        [parts, lasts, &ends]() -> std::optional<Thing> {
          parts->opening = true;
          std::this_thread::sleep_for(lasts);
          parts->opened = true;
          return Thing("opened", &ends);
        },
        [parts, release, lend](Thing&, AheadStop& stop) {
          parts->placing = true;
          std::atomic<bool> woken{false};
          stop.During(
              [&] { woken = true; },
              [&] {
                while (!woken.load() && !(release && release->load()))
                  std::this_thread::sleep_for(milliseconds(1));
              });
          parts->woken = woken.load();
          ++parts->placed;
          return lend;
        });
  };
  // Both parts by themselves: what was opened is lent as the placing left it.
  {
    Parts parts;
    std::atomic<bool> release{true};
    Expect(ahead.Begin(work(&parts, milliseconds(0), &release)), "a making of two parts is begun");
    Expect(ahead.Await(seconds(5)), "and ends by itself");
    auto lent = slot.Take();
    Expect(lent && lent->name() == "opened" && parts.placed == 1 && !parts.woken, "what was opened is placed and lent");
  }
  Expect(ends.Count() == 1, "and ends with its holder");
  // A stop inside the opening.
  {
    Parts parts;
    std::atomic<bool> release{false};
    Expect(ahead.Begin(work(&parts, milliseconds(150), &release)), "a making whose opening lasts is begun");
    Expect(Until([&] { return parts.opening.load(); }), "it is opening");
    const auto from = steady_clock::now();
    ahead.End();
    const auto waited = steady_clock::now() - from;
    Expect(parts.opened, "a stop inside the opening waits for the opening to end: it is not cut");
    Expect(
        waited >= milliseconds(100) && waited < seconds(4),
        "the stop lasted as long as the opening under way: " +
            std::to_string(std::chrono::duration_cast<milliseconds>(waited).count()) + " ms");
    Expect(!parts.placing && parts.placed == 0, "the placing is not begun behind a stop");
    Expect(!slot.Holds() && !ahead.Standing(), "nothing is lent and nothing stands");
    Expect(
        ends.Count() == 2 && ends.all.back().second != std::this_thread::get_id(),
        "what was opened ended on the making's thread");
  }
  // A stop inside the placing reaches it.
  {
    Parts parts;
    std::atomic<bool> release{false};
    Expect(ahead.Begin(work(&parts, milliseconds(0), &release)), "a making whose placing lasts is begun");
    Expect(Until([&] { return parts.placing.load(); }), "it is placing");
    ahead.End();
    Expect(parts.woken && parts.placed == 1, "a stop inside the placing wakes it");
    Expect(!slot.Holds() && ends.Count() == 3, "what a stopped placing leaves is not lent, and ends");
  }
  // A placing that says no, and an opening that makes nothing.
  {
    Parts parts;
    std::atomic<bool> release{true};
    Expect(ahead.Begin(work(&parts, milliseconds(0), &release, false)), "a making whose placing refuses is begun");
    Expect(
        ahead.Await(seconds(5)) && !slot.Holds() && ends.Count() == 4, "what a placing refuses is not lent, and ends");
    std::atomic<bool> placing{false};
    Expect(
        ahead.Begin(
            OpenedThenPlaced<Thing>(
                []() -> std::optional<Thing> { return std::nullopt; },
                [&](Thing&, AheadStop&) {
                  placing = true;
                  return true;
                })),
        "a making whose opening makes nothing is begun");
    Expect(ahead.Await(seconds(5)) && !slot.Holds() && !placing, "nothing is placed and nothing is lent");
  }
}

void TestBegunTwice() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  Seen first;
  std::atomic<bool> never{false};
  Expect(ahead.Begin(Works("one", &ends, &first, &never)), "a making is begun");
  Expect(Until([&] { return first.began.load(); }), "it is at work");
  Expect(ahead.Begin(Makes("two", &ends)), "a second is begun while the first stands");
  Expect(first.returned && first.asked, "the first was stopped and waited for before the second began");
  Expect(ends.Of("one") == first.thread, "and what it had made ended with it");
  Expect(ahead.Await(seconds(5)), "the second is waited for");
  auto taken = slot.Take();
  Expect(taken && taken->name() == "two", "and the slot holds what the second made");
}

// The wake of a call that asks for no stop: a stop that comes while the call runs wakes it, once, from the
// thread that stops; a stop that came before wakes it ahead of the call.
void TestTheWake() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  struct Call {
    std::mutex mutex;
    std::condition_variable changed;
    bool in_call = false, woken = false;
    int wakes = 0;
    std::thread::id woke_on;
    std::atomic<bool> asked_in_call{false}, returned{false};
  } call;
  const auto work = [&](AheadStop& stop) -> std::optional<Thing> {
    stop.During(
        [&] {
          std::lock_guard<std::mutex> lock(call.mutex);
          call.woken = true;
          ++call.wakes;
          call.woke_on = std::this_thread::get_id();
          call.changed.notify_all();
        },
        [&] {
          std::unique_lock<std::mutex> lock(call.mutex);
          call.in_call = true;
          call.changed.notify_all();
          call.changed.wait(lock, [&] { return call.woken; });
          return 0;
        });
    call.asked_in_call = stop.Asked();
    call.returned = true;
    return std::nullopt;
  };
  Expect(ahead.Begin(work), "a making whose call asks for no stop is begun");
  {
    std::unique_lock<std::mutex> lock(call.mutex);
    Expect(call.changed.wait_for(lock, seconds(5), [&] { return call.in_call; }), "it is in its call");
    Expect(!call.woken, "and is not woken while nobody stops it");
  }
  ahead.End();
  Expect(call.returned && call.asked_in_call, "the stop woke the call, and the making ended");
  Expect(call.wakes == 1 && call.woke_on == std::this_thread::get_id(), "once, from the thread that stopped it");
  // A stop ahead of the call: the wake comes first, on the making's own thread, and the call returns at once.
  Call early;
  std::atomic<bool> stopped{false};
  std::thread::id making;
  Expect(
      ahead.Begin([&](AheadStop& stop) -> std::optional<Thing> {
        making = std::this_thread::get_id();
        while (!stop.Asked())
          std::this_thread::sleep_for(milliseconds(1));
        stopped = true;
        stop.During(
            [&] {
              std::lock_guard<std::mutex> lock(early.mutex);
              early.woken = true;
              ++early.wakes;
              early.woke_on = std::this_thread::get_id();
            },
            [&] {
              std::unique_lock<std::mutex> lock(early.mutex);
              early.in_call = true;
              early.changed.wait(lock, [&] { return early.woken; });
              return 0;
            });
        early.returned = true;
        return std::nullopt;
      }),
      "a making that is stopped ahead of its call is begun");
  ahead.End();
  Expect(stopped && early.returned, "the call of a making that was stopped before it returns");
  Expect(early.wakes == 1 && early.woke_on == making, "woken once, ahead of the call, on the making's thread");
  // A wake that is forgotten when its call has returned: a later stop calls none.
  int late_wakes = 0;
  std::atomic<bool> done{false};
  Expect(
      ahead.Begin([&](AheadStop& stop) -> std::optional<Thing> {
        stop.During([&] { ++late_wakes; }, [] { return 0; });
        done = true;
        while (!stop.Asked())
          std::this_thread::sleep_for(milliseconds(1));
        return std::nullopt;
      }),
      "a making whose call has returned is begun");
  Expect(Until([&] { return done.load(); }), "its call has returned");
  ahead.End();
  Expect(late_wakes == 0, "a stop behind a call that returned wakes nothing");
}

// The owner's end: a making that stands is stopped and waited for, and what it had made ends with it, as at
// any end.
void TestTheOwnerGoes() {
  Ends ends;
  LentSlot<Thing> slot;
  Seen seen;
  std::atomic<bool> never{false};
  {
    Ahead<Thing> ahead(&slot);
    Expect(ahead.Begin(Works("made", &ends, &seen, &never)), "a making is begun");
    Expect(Until([&] { return seen.began.load(); }), "it is at work");
  }
  Expect(seen.returned && seen.asked, "an owner that goes stops its making and waits for it");
  Expect(
      ends.Of("made") == seen.thread && seen.thread != std::this_thread::get_id() && !slot.Holds(),
      "what the making had made ended with it, on its own thread, and nothing was lent");
  // A thing a making returns behind such a stop ends too.
  std::atomic<bool> began{false};
  {
    Ahead<Thing> ahead(&slot);
    Expect(
        ahead.Begin([&](AheadStop& stop) -> std::optional<Thing> {
          began = true;
          while (!stop.Asked())
            std::this_thread::sleep_for(milliseconds(1));
          return Thing("returned", &ends);
        }),
        "a making that returns a thing behind its stop is begun");
    Expect(Until([&] { return began.load(); }), "it is at work");
  }
  Expect(
      ends.Of("returned").has_value() && ends.Of("returned") != std::this_thread::get_id() && !slot.Holds(),
      "and what it returns ends on the making's thread");
  // An owner that goes with nothing standing, and with a making that has ended: nothing to wait for.
  {
    Ahead<Thing> ahead(&slot);
    Expect(ahead.Begin(Makes("kept", &ends)), "a making that ends by itself is begun");
    Expect(Until([&] { return slot.Holds(); }), "what it made is in the slot");
  }
  Expect(slot.Holds() && ends.Count() == 2, "an owner that goes behind its making's end leaves the slot as it is");
}

std::atomic<pthread_t> handled_on;
std::atomic<int> handled{0};
void Handle(int) {
  handled_on = pthread_self();
  ++handled;
}

// The making's thread takes no signal: every signal but the faults' is blocked in it, and in a thread it
// makes; the thread that begins it has its own mask back; and a signal that is sent to the process while
// the making works is handled by another thread.
void TestTheSignals() {
  Ends ends;
  LentSlot<Thing> slot;
  Ahead<Thing> ahead(&slot);
  sigset_t before, after, making, child;
  sigemptyset(&making);
  sigemptyset(&child);
  Expect(pthread_sigmask(SIG_SETMASK, nullptr, &before) == 0, "this thread's mask is read");
  std::atomic<bool> began{false}, release{false};
  pthread_t making_thread{};
  Expect(
      ahead.Begin([&](AheadStop& stop) -> std::optional<Thing> {
        making_thread = pthread_self();
        pthread_sigmask(SIG_SETMASK, nullptr, &making);
        std::thread([&] { pthread_sigmask(SIG_SETMASK, nullptr, &child); }).join();
        began = true;
        while (!stop.Asked() && !release.load())
          std::this_thread::sleep_for(milliseconds(1));
        return std::nullopt;
      }),
      "a making is begun");
  Expect(pthread_sigmask(SIG_SETMASK, nullptr, &after) == 0, "this thread's mask is read again");
  bool same = true;
  for (int signal = 1; signal < NSIG; ++signal)
    same = same && sigismember(&before, signal) == sigismember(&after, signal);
  Expect(same, "the thread that began the making has the mask it had");
  Expect(Until([&] { return began.load(); }), "the making is at work");
  for (const int blocked : {SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGUSR1, SIGUSR2, SIGALRM, SIGCHLD, SIGPIPE})
    Expect(
        sigismember(&making, blocked) == 1 && sigismember(&child, blocked) == 1,
        "signal " + std::to_string(blocked) + " is blocked in the making's thread and in a thread it makes");
  for (const int fault : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGABRT, SIGSYS})
    Expect(
        sigismember(&making, fault) == 0 && sigismember(&child, fault) == 0,
        "the fault " + std::to_string(fault) + " is not");
  // A signal for the process, ten times, while the making works: another thread handles each.
  struct sigaction handler{};
  struct sigaction earlier{};
  handler.sa_handler = Handle;
  sigemptyset(&handler.sa_mask);
  Expect(sigaction(SIGUSR1, &handler, &earlier) == 0, "a handler is installed");
  bool elsewhere = true;
  for (int sent = 1; sent <= 10; ++sent) {
    kill(getpid(), SIGUSR1);
    Expect(Until([&] { return handled.load() == sent; }), "the signal is handled");
    elsewhere = elsewhere && !pthread_equal(handled_on.load(), making_thread);
  }
  Expect(elsewhere, "a signal sent to the process is never handled on the making's thread");
  sigaction(SIGUSR1, &earlier, nullptr);
  release = true;
  Expect(ahead.Await(seconds(5)), "the making is waited for");
}

// The process's own making, over the process's slot of a lent reader: what a making makes is given by the
// next giving; a wait with a bound; and the end of what model preparation kept ends a making that stands
// and empties the slot. The readers here have no cameras: each is told by an offset.
void TestTheProcessOwn() {
  using hm::application::amd::AwaitReaderAhead;
  using hm::application::amd::EndLentReader;
  using hm::application::amd::EndReaderAhead;
  using hm::application::amd::LentReaderOfTheProcess;
  using hm::application::amd::ReaderAheadOfTheProcess;
  using hm::application::amd::ahead::BeginWork;
  using hm::program::VaStereoLentReader;
  auto& ahead = ReaderAheadOfTheProcess();
  auto& slot = LentReaderOfTheProcess();
  Expect(&ahead == &ReaderAheadOfTheProcess(), "the process's making is one");
  Expect(!ahead.Standing() && !slot.Holds(), "nothing stands in a process that began none");
  Expect(AwaitReaderAhead(0), "a wait with none standing");
  EndReaderAhead();
  Expect(!EndLentReader(), "and an end with none standing and an empty slot");
  const auto told = [](double offset) {
    VaStereoLentReader lent;
    lent.config.frame_offsets = {offset, 0};
    lent.placed = 7;
    return lent;
  };
  Expect(
      BeginWork([&](AheadStop&) -> std::optional<VaStereoLentReader> { return told(1.5); }, 30 * GST_SECOND),
      "the process's making is begun");
  Expect(AwaitReaderAhead(5 * GST_SECOND), "and waited for");
  auto taken = slot.Take();
  Expect(
      taken && taken->config.frame_offsets[0] == 1.5 && taken->placed == GstClockTime{7},
      "what it made stands in the process's slot, with its place");
  // A making that stands when what model preparation kept is released: it is stopped and waited for, and
  // the slot is empty behind it.
  std::atomic<bool> began{false}, asked{false};
  Expect(
      BeginWork(
          [&](AheadStop& stop) -> std::optional<VaStereoLentReader> {
            began = true;
            while (!stop.Asked())
              std::this_thread::sleep_for(milliseconds(1));
            asked = true;
            return std::nullopt;
          },
          30 * GST_SECOND),
      "a making that works on is begun");
  Expect(Until([&] { return began.load(); }), "it is at work");
  Expect(!EndLentReader(), "the end of a lent reader finds the slot empty");
  Expect(asked && !ahead.Standing(), "and has stopped the making that stood, and waited for it");
  // One that had put its reader in the slot: the end ends it there.
  Expect(
      BeginWork([&](AheadStop&) -> std::optional<VaStereoLentReader> { return told(2.5); }, 30 * GST_SECOND),
      "a making that ends by itself is begun");
  Expect(Until([&] { return slot.Holds(); }), "what it made is in the slot");
  Expect(EndLentReader() && !slot.Holds() && !ahead.Standing(), "the end of a lent reader ends it, and nothing stands");
  // A wait past its bound.
  began = false;
  asked = false;
  Expect(
      BeginWork(
          [&](AheadStop& stop) -> std::optional<VaStereoLentReader> {
            began = true;
            while (!stop.Asked())
              std::this_thread::sleep_for(milliseconds(1));
            asked = true;
            return std::nullopt;
          },
          30 * GST_SECOND),
      "a making that does not end is begun");
  Expect(!AwaitReaderAhead(50 * GST_MSECOND) && asked && !slot.Holds(), "a wait past its bound stops it");
  Expect(
      ahead.Awaited() == std::optional<std::chrono::nanoseconds>(milliseconds(50)),
      "and the making says the bound its last wait was given, by its value");
}

// A later pass's wait. From its first main loop on the application keeps an interrupt for the pass's own
// look: a handler that sets a flag, with no restart of the call it interrupts. A process that has begun and
// ended makings before begins one that does not end, and the waiting thread is sent an interrupt inside the
// wait: the wait lasts its bound and no longer, the interrupt neither ends it early nor is lost, and past
// the bound the making is stopped, what it made ends, and nothing stands, so that the source makes its own.
void TestALaterPassesBound() {
  using hm::application::amd::AwaitReaderAhead;
  using hm::application::amd::LentReaderOfTheProcess;
  using hm::application::amd::ReaderAheadOfTheProcess;
  using hm::application::amd::ahead::BeginWork;
  using hm::program::VaStereoLentReader;
  auto& ahead = ReaderAheadOfTheProcess();
  auto& slot = LentReaderOfTheProcess();
  Expect(!ahead.Standing() && !slot.Holds(), "a later pass begins with nothing standing");
  struct sigaction keeps{};
  struct sigaction before{};
  keeps.sa_handler = Handle;
  sigemptyset(&keeps.sa_mask);
  Expect(sigaction(SIGINT, &keeps, &before) == 0, "the pass keeps an interrupt");
  handled = 0;
  std::atomic<bool> began{false}, asked{false};
  Expect(
      BeginWork(
          [&](AheadStop& stop) -> std::optional<VaStereoLentReader> {
            began = true;
            while (!stop.Asked())
              std::this_thread::sleep_for(milliseconds(1));
            asked = true;
            return VaStereoLentReader{};
          },
          30 * GST_SECOND),
      "a later pass's making, which does not end, is begun");
  Expect(Until([&] { return began.load(); }), "it is at work");
  const pthread_t waiting = pthread_self();
  std::thread interrupts([&] {
    std::this_thread::sleep_for(milliseconds(80));
    pthread_kill(waiting, SIGINT);
  });
  const auto from = steady_clock::now();
  const bool ended = AwaitReaderAhead(300 * GST_MSECOND);
  const auto waited = steady_clock::now() - from;
  interrupts.join();
  Expect(!ended, "a later pass's wait that passes its bound says so");
  Expect(
      waited >= milliseconds(300) && waited < seconds(4),
      "it lasted its bound and little more, with an interrupt inside it: " +
          std::to_string(std::chrono::duration_cast<milliseconds>(waited).count()) + " ms");
  Expect(
      handled == 1 && pthread_equal(handled_on.load(), waiting),
      "the interrupt was taken by the thread that waited, and is kept for the pass's look behind the wait");
  Expect(asked && !ahead.Standing(), "past the bound the making was stopped and waited for");
  Expect(!slot.Holds(), "what it had made ended with it: nothing stands, and the source makes its own");
  sigaction(SIGINT, &before, nullptr);
}

// A process that ends with its making in a call that does not return: the process's object is one of the
// process's statics, and where the process's statics go it stops the making and waits for its thread. Here
// the call is the read of a pipe nothing is written to. A copy of this process begins such a making, says
// that its thread is in the read, and ends as a process does: it is still there half a second later, and
// ends by 0 once the read has ended.
void TestTheProcessEnd() {
  int said[2] = {-1, -1}, held[2] = {-1, -1};
  Expect(pipe(said) == 0 && pipe(held) == 0, "two pipes");
  if (said[0] < 0 || held[0] < 0)
    return;
  std::cout.flush();
  std::fflush(nullptr);
  const pid_t child = fork();
  if (child == 0) {
    // The copy: it ends with this test if this test is ended.
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    std::signal(SIGPIPE, SIG_IGN);
    close(said[0]);
    close(held[1]);
    static std::atomic<bool> in_its_read{false};
    const int from = held[0];
    hm::application::amd::ReaderAheadOfTheProcess().Begin(
        [from](AheadStop&) -> std::optional<hm::program::VaStereoLentReader> {
          in_its_read = true;
          char byte = 0;
          // A call that asks for no stop and has no wake: it returns when the pipe has a byte or no writer.
          const ssize_t got = read(from, &byte, 1);
          (void)got;
          return std::nullopt;
        });
    const char told = Until([] { return in_its_read.load(); }) ? 'r' : 'n';
    const ssize_t written = write(said[1], &told, 1);
    (void)written;
    std::this_thread::sleep_for(milliseconds(50));
    // The process ends: its statics are destroyed, the process's making among them.
    std::exit(0);
  }
  close(said[1]);
  close(held[0]);
  Expect(child > 0, "a copy of the process");
  if (child <= 0) {
    close(said[0]);
    close(held[1]);
    return;
  }
  char in_its_read = 0;
  pollfd reads{said[0], POLLIN, 0};
  const bool told = poll(&reads, 1, 60000) == 1 && read(said[0], &in_its_read, 1) == 1;
  close(said[0]);
  Expect(told && in_its_read == 'r', "the copy's making is in its read of the pipe");
  std::this_thread::sleep_for(milliseconds(500));
  int status = 0;
  bool ended = waitpid(child, &status, WNOHANG) == child;
  Expect(!ended, "a process that ends with its making in a call waits for the call");
  // The read ends: the pipe's writer goes.
  close(held[1]);
  const auto bound = steady_clock::now() + seconds(60);
  while (!ended && steady_clock::now() < bound) {
    std::this_thread::sleep_for(milliseconds(5));
    ended = waitpid(child, &status, WNOHANG) == child;
  }
  if (!ended) {
    kill(child, SIGKILL);
    waitpid(child, &status, 0);
  }
  Expect(
      ended && WIFEXITED(status) && WEXITSTATUS(status) == 0,
      "and ends by 0 once the call has returned: status " + std::to_string(status));
}

// A holder in an element's place, for the note of a giving: it holds what it was given until it takes it
// for its own or gives it back, under its one lock, and counts how often it was asked for the thing back.
struct Holder {
  std::mutex mutex;
  std::optional<Thing> given, own;
  int asked = 0;

  void Give(Thing thing) {
    std::lock_guard<std::mutex> lock(mutex);
    given.emplace(std::move(thing));
  }
  bool TakeForItsOwn() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!given)
      return false;
    own.emplace(std::move(*given));
    given.reset();
    return true;
  }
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
GivenNote<Thing>::Back BackOf(const std::shared_ptr<Holder>& holder) {
  const std::weak_ptr<Holder> weak = holder;
  return [weak]() -> std::optional<Thing> {
    const auto held = weak.lock();
    return held ? held->Back() : std::nullopt;
  };
}

// The end of what a process holds of a reader (EndWhatStands), with things: the order, who ends what, and
// that nothing is done where nothing stands.
void TestTheEndOfWhatStands() {
  Ends ends;
  LentSlot<Thing> slot;
  GivenNote<Thing> given;
  Ahead<Thing> ahead(&slot);
  int budgets = 0;
  const auto budget = [&budgets] {
    ++budgets;
    return gint64{30 * G_USEC_PER_SEC};
  };
  const auto here = std::this_thread::get_id();
  const auto end = [&] { return EndWhatStands(ahead, given, slot, "The end of what the test holds", budget); };
  // The name and the thread of the end numbered `index`.
  const auto ended = [&](size_t index, const std::string& name, std::thread::id thread) {
    std::lock_guard<std::mutex> lock(ends.mutex);
    return index < ends.all.size() && ends.all[index].first == name && ends.all[index].second == thread;
  };
  Expect(!end() && budgets == 0, "where nothing stands nothing is done: the watchdog's time is not asked");

  // All three stand: a making at work, which has made a thing; a thing given to a holder that never took
  // it; a thing in the slot. They end in that order: the making's with its making, on the making's thread;
  // the given one and the slot's here, on the thread that ends them.
  Seen seen;
  std::atomic<bool> release{false};
  Expect(ahead.Begin(Works("the making's", &ends, &seen, &release)), "a making is begun");
  Expect(Until([&] { return seen.began.load(); }), "and is at work, with a thing made");
  auto holder = std::make_shared<Holder>();
  holder->Give(Thing("the given", &ends));
  given.Note(holder.get(), BackOf(holder));
  slot.Put(Thing("the slot's", &ends));
  Expect(ends.Count() == 0, "nothing has ended before the end");
  Expect(end() && budgets == 1, "where something stands it is ended, under one watchdog whose time is asked once");
  Expect(ends.Count() == 3, "the three things have ended: " + std::to_string(ends.Count()));
  Expect(ended(0, "the making's", seen.thread) && seen.asked, "first the making, stopped and waited for, with what it made");
  Expect(ended(1, "the given", here), "then what was given, taken back from its holder and ended here");
  Expect(ended(2, "the slot's", here), "then what stood in the slot, ended here");
  Expect(
      !ahead.Standing() && !given.Noted() && !slot.Holds() && holder->Asked() == 1,
      "nothing stands behind the end, and the holder was asked once");
  Expect(!end() && budgets == 1 && holder->Asked() == 1, "a second end finds nothing, and asks nobody");

  // What was given alone.
  holder->Give(Thing("given alone", &ends));
  given.Note(holder.get(), BackOf(holder));
  Expect(end() && budgets == 2 && ended(3, "given alone", here), "a given thing that stands alone is taken back and ended");

  // A holder that took its thing and said so: its note is dropped, so nothing stands and nothing is done;
  // the thing is the holder's.
  holder->Give(Thing("the holder's own", &ends));
  given.Note(holder.get(), BackOf(holder));
  Expect(holder->TakeForItsOwn() && given.Drop(holder.get()), "a holder takes its thing and says so");
  const int asked = holder->Asked();
  Expect(
      !end() && budgets == 2 && holder->Asked() == asked && ends.Count() == 4,
      "what a holder took is not the end's: nothing is done, the holder is not asked, and its thing has not ended");

  // A holder that is gone, with what it held, while its note stands: the note says nothing of its holder,
  // so the end is made; its asking finds nobody, ends nothing, and drops the note.
  auto gone = std::make_shared<Holder>();
  gone->Give(Thing("gone with its holder", &ends));
  given.Note(gone.get(), BackOf(gone));
  gone.reset();
  Expect(ends.Count() == 5, "a holder that is gone ended what it held");
  Expect(
      end() && budgets == 3 && ends.Count() == 5 && !given.Noted(),
      "the end asks a note whose holder is gone, ends nothing by it, and drops it");
  Expect(!end() && budgets == 3, "and nothing stands behind it");

  // What stands in the slot alone, and a making alone.
  slot.Put(Thing("the slot's alone", &ends));
  Expect(end() && budgets == 4 && ended(5, "the slot's alone", here), "a thing that stands in the slot alone is ended");
  Seen alone;
  std::atomic<bool> never{false};
  Expect(ahead.Begin(Works("the making's alone", &ends, &alone, &never)), "a making alone is begun");
  Expect(Until([&] { return alone.began.load(); }), "and is at work");
  Expect(
      end() && budgets == 5 && ended(6, "the making's alone", alone.thread) && !ahead.Standing(),
      "a making that stands alone is stopped, waited for, and what it made ended");
}

// A copy of this program, run with one word for what it is to do, its stderr kept: how it ended, within a
// minute, and what it said there.
struct Copy {
  bool ended = false;
  int status = 0;
  std::string said;
  std::chrono::milliseconds lasted{0};
};
Copy RunCopy(const char* word) {
  Copy copy;
  int said[2] = {-1, -1};
  if (pipe(said) != 0)
    return copy;
  std::cout.flush();
  std::fflush(nullptr);
  const auto began = steady_clock::now();
  const pid_t child = fork();
  if (child == 0) {
    prctl(PR_SET_PDEATHSIG, SIGKILL);
    dup2(said[1], STDERR_FILENO);
    close(said[0]);
    close(said[1]);
    execl("/proc/self/exe", "reader-ahead-copy", word, static_cast<char*>(nullptr));
    std::_Exit(127);
  }
  close(said[1]);
  if (child < 0) {
    close(said[0]);
    return copy;
  }
  // What it says, until it has closed its end; it is ended where a minute has passed.
  const auto bound = began + seconds(60);
  fcntl(said[0], F_SETFL, fcntl(said[0], F_GETFL) | O_NONBLOCK);
  for (bool open = true; open;) {
    const auto left = std::chrono::duration_cast<milliseconds>(bound - steady_clock::now()).count();
    if (left <= 0) {
      kill(child, SIGKILL);
      break;
    }
    pollfd reads{said[0], POLLIN, 0};
    if (poll(&reads, 1, static_cast<int>(left)) <= 0)
      continue;
    char buffer[1024];
    const ssize_t got = read(said[0], buffer, sizeof buffer);
    if (got > 0)
      copy.said.append(buffer, static_cast<size_t>(got));
    else if (got == 0 || errno != EAGAIN)
      open = false;
  }
  close(said[0]);
  copy.ended = waitpid(child, &copy.status, 0) == child;
  copy.lasted = std::chrono::duration_cast<milliseconds>(steady_clock::now() - began);
  return copy;
}

// What a copy does for its word, and the status it ends by unless its end says another.
int AsACopy(const std::string& word) {
  using hm::application::amd::AwaitReaderAhead;
  using hm::application::amd::EndLentReader;
  using hm::application::amd::EndReaderAhead;
  using hm::application::amd::ahead::BeginWork;
  using hm::program::VaStereoLentReader;
  static std::atomic<bool> began{false}, returned{false};
  if (word == "made-at-the-first-begin") {
    // Everything a process asks of its making before it has begun one.
    const bool nothing = AwaitReaderAhead(0);
    EndReaderAhead();
    const bool empty = !EndLentReader();
    if (!nothing || !empty)
      return 43;
    // Registered for the process's end now, ahead of the first making: it runs behind the end of whatever
    // is made from here on, and says by the status whether the making had ended by then.
    std::atexit([] { std::_Exit(returned.load() ? 41 : 42); });
    const bool begun = BeginWork(
        [](AheadStop& stop) -> std::optional<VaStereoLentReader> {
          began = true;
          while (!stop.Asked())
            std::this_thread::sleep_for(milliseconds(1));
          // Still at work for a while behind its stop: a handler that ran beside it would find it so.
          std::this_thread::sleep_for(milliseconds(100));
          returned = true;
          return std::nullopt;
        },
        30 * GST_SECOND);
    if (!begun || !Until([] { return began.load(); }))
      return 44;
    std::exit(0);
  }
  if (word == "a-shared-pool's-thread") {
    // The signals this process's first thread takes.
    sigset_t first, making, pooled;
    pthread_sigmask(SIG_SETMASK, nullptr, &first);
    sigemptyset(&making);
    sigfillset(&pooled);
    struct Job {
      sigset_t* mask;
    } job{&pooled};
    const bool begun = BeginWork(
        [&](AheadStop&) -> std::optional<VaStereoLentReader> {
          pthread_sigmask(SIG_SETMASK, nullptr, &making);
          // A thread of a shared pool, asked for by the making's thread, as a camera's streaming thread is.
          GThreadPool* const pool = g_thread_pool_new(
              [](gpointer pushed, gpointer) { pthread_sigmask(SIG_SETMASK, nullptr, static_cast<Job*>(pushed)->mask); },
              nullptr,
              1,
              FALSE,
              nullptr);
          g_thread_pool_push(pool, &job, nullptr);
          // Waits for the job.
          g_thread_pool_free(pool, FALSE, TRUE);
          return std::nullopt;
        },
        30 * GST_SECOND);
    if (!begun || !AwaitReaderAhead(30 * GST_SECOND))
      return 44;
    if (sigismember(&making, SIGTERM) != 1 || sigismember(&making, SIGINT) != 1)
      return 51;
    for (int signal = 1; signal < NSIG; ++signal)
      if (sigismember(&pooled, signal) != sigismember(&first, signal))
        return 52;
    return 0;
  }
  if (word == "wedged-at-the-wait") {
    unsetenv("HM_SHUTDOWN_WATCHDOG_SECONDS");
    // A making that no stop ends, whose one operation may take a second, and a wait of a second: the
    // watchdog's time is the two together, and it says its time in whole seconds.
    const bool begun = BeginWork(
        [](AheadStop&) -> std::optional<VaStereoLentReader> {
          began = true;
          for (;;)
            std::this_thread::sleep_for(seconds(1));
        },
        1 * GST_SECOND);
    if (!begun || !Until([] { return began.load(); }))
      return 44;
    AwaitReaderAhead(1 * GST_SECOND);
    return 46;
  }
  if (word == "wedged-at-a-given-thing's-end") {
    unsetenv("HM_SHUTDOWN_WATCHDOG_SECONDS");
    // A thing whose end does not return, given to a holder that never took it; the end's watchdog has a
    // second.
    struct Wedged {
      bool whole = true;
      Wedged() = default;
      Wedged(Wedged&& other) noexcept : whole(other.whole) {
        other.whole = false;
      }
      ~Wedged() {
        while (whole)
          std::this_thread::sleep_for(seconds(1));
      }
    };
    LentSlot<Wedged> slot;
    GivenNote<Wedged> given;
    Ahead<Wedged> ahead(&slot);
    const auto holder = std::make_shared<std::optional<Wedged>>(std::in_place);
    given.Note(holder.get(), [holder]() -> std::optional<Wedged> {
      std::optional<Wedged> back = std::move(*holder);
      holder->reset();
      return back;
    });
    EndWhatStands(ahead, given, slot, "The cameras' reader at the process's end", [] { return gint64{G_USEC_PER_SEC}; });
    return 46;
  }
  if (word == "a-giving-makes-the-process's-end" || word == "no-giving-and-no-making") {
    // What stands in the process's slot where the process ends: ended by the process's object where a
    // reader was given (ReaderEndsWithTheProcess), in a process that began no making; left as it is in a
    // process that neither began nor gave. The handler is registered ahead of the giving, so it runs behind
    // the object's end, and says by the status whether the slot still holds the reader.
    std::atexit([] { std::_Exit(hm::application::amd::LentReaderOfTheProcess().Holds() ? 42 : 41); });
    if (!AwaitReaderAhead(0))
      return 43;
    EndReaderAhead();
    if (word == "a-giving-makes-the-process's-end")
      hm::application::amd::ReaderEndsWithTheProcess(1 * GST_SECOND);
    // Still no making: a wait and an end wait for nothing.
    if (!AwaitReaderAhead(0))
      return 43;
    EndReaderAhead();
    VaStereoLentReader stands;
    stands.config.frame_offsets = {1.5, 0};
    hm::application::amd::LentReaderOfTheProcess().Put(std::move(stands));
    std::exit(0);
  }
  if (word == "wedged-at-the-release") {
    unsetenv("HM_SHUTDOWN_WATCHDOG_SECONDS");
    // A making that no stop ends, whose one operation may take a second, and the end of a lent reader, as
    // the release of what model preparation kept makes it.
    const bool begun = BeginWork(
        [](AheadStop&) -> std::optional<VaStereoLentReader> {
          began = true;
          for (;;)
            std::this_thread::sleep_for(seconds(1));
        },
        1 * GST_SECOND);
    if (!begun || !Until([] { return began.load(); }))
      return 44;
    EndLentReader();
    return 46;
  }
  if (word == "wedged-at-the-end") {
    unsetenv("HM_SHUTDOWN_WATCHDOG_SECONDS");
    // A making that no stop ends, whose one operation may take a second.
    const bool begun = BeginWork(
        [](AheadStop&) -> std::optional<VaStereoLentReader> {
          began = true;
          for (;;)
            std::this_thread::sleep_for(seconds(1));
        },
        1 * GST_SECOND);
    if (!begun || !Until([] { return began.load(); }))
      return 44;
    std::exit(0);
  }
  return 45;
}

// The process's object is made where the first making is begun: what a process registered for its end
// before that runs behind the making's end, whatever the process asked of its making earlier. A copy asks
// everything a launch asks before a making (a wait, an end, the end of a lent reader), registers a handler
// for its end, begins a making and ends: the handler finds the making ended.
void TestMadeAtTheFirstBegin() {
  const Copy copy = RunCopy("made-at-the-first-begin");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 41,
      "a handler registered ahead of the first making runs behind the making's end: status " +
          std::to_string(copy.status) + " " + copy.said);
}

// The threads of GLib's shared pools, which a camera's streaming threads are, keep the signals the process's
// threads take: the process's making starts the helper those threads are made on before its own thread,
// which takes no signal, can be the first to ask for one. A copy, which has asked for no such pool, begins a
// making whose thread asks a shared pool for a thread: that thread has the mask of the copy's first thread,
// and the making's own has every signal blocked.
void TestASharedPoolsThread() {
  const Copy copy = RunCopy("a-shared-pool's-thread");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 0,
      "a shared pool's thread that the making asks for takes the signals the process's first thread takes: status " +
          std::to_string(copy.status) + " " + copy.said);
}

// A making that does not end at the process's end: the watchdog a reader's teardown has says so and ends
// the process, after the time of one operation of the reader that was begun.
void TestWedgedAtTheEnd() {
  const Copy copy = RunCopy("wedged-at-the-end");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 70,
      "a process whose making does not end is ended by the watchdog: status " + std::to_string(copy.status));
  Expect(
      copy.said.find("FATAL: The cameras' reader at the process's end did not finish within 1 s") != std::string::npos,
      "which says what did not finish: " + copy.said);
  Expect(
      copy.lasted >= milliseconds(1000) && copy.lasted < seconds(30),
      "after one operation's time: " + std::to_string(copy.lasted.count()) + " ms");
}

// A making that does not end where a release ends it (EndLentReader, which the release of what model
// preparation kept calls): the watchdog a reader's teardown has says so and ends the process, after one
// operation's time of the reader that was begun.
void TestWedgedAtTheRelease() {
  const Copy copy = RunCopy("wedged-at-the-release");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 70,
      "a process whose making does not end at a release is ended by the watchdog: status " +
          std::to_string(copy.status));
  Expect(
      copy.said.find("FATAL: The cameras' reader teardown did not finish within 1 s") != std::string::npos,
      "which says what did not finish: " + copy.said);
  Expect(
      copy.lasted >= milliseconds(1000) && copy.lasted < seconds(30),
      "after one operation's time: " + std::to_string(copy.lasted.count()) + " ms");
}

// A thing that was given and never taken, whose end does not return: the watchdog of the end of what a
// process holds says so and ends the process, after its time.
void TestWedgedAtAGivenThingsEnd() {
  const Copy copy = RunCopy("wedged-at-a-given-thing's-end");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 70,
      "a process whose given thing does not end is ended by the watchdog: status " + std::to_string(copy.status));
  Expect(
      copy.said.find("FATAL: The cameras' reader at the process's end did not finish within 1 s") != std::string::npos,
      "which says what did not finish: " + copy.said);
  Expect(
      copy.lasted >= milliseconds(1000) && copy.lasted < seconds(30),
      "after the watchdog's time: " + std::to_string(copy.lasted.count()) + " ms");
}

// The process's object is made where a reader is first given, in a process that began no making: a copy
// that gives, as a source's giving says it (ReaderEndsWithTheProcess), and then leaves a reader in the
// process's slot ends with the slot empty; a copy that neither began nor gave leaves the slot as it is.
void TestAGivingMakesTheProcesssEnd() {
  const Copy gave = RunCopy("a-giving-makes-the-process's-end");
  Expect(
      gave.ended && WIFEXITED(gave.status) && WEXITSTATUS(gave.status) == 41,
      "a process that gave a reader ends what stands in its slot where it ends: status " +
          std::to_string(gave.status) + " " + gave.said);
  const Copy neither = RunCopy("no-giving-and-no-making");
  Expect(
      neither.ended && WIFEXITED(neither.status) && WEXITSTATUS(neither.status) == 42,
      "a process that neither began a reader nor gave one leaves its slot as it is: status " +
          std::to_string(neither.status) + " " + neither.said);
}

// A making that does not end where the first source waits for it: past the wait's bound it is stopped and
// waited for, and where that does not end either the watchdog says so and ends the process, after the bound
// and one operation's time. The watchdog says its own time, in whole seconds: a bound of a second and an
// operation's time of a second are two, which is what holds the time by its value; the copy's own length
// holds only that it was not shorter.
void TestWedgedAtTheWait() {
  const Copy copy = RunCopy("wedged-at-the-wait");
  Expect(
      copy.ended && WIFEXITED(copy.status) && WEXITSTATUS(copy.status) == 70,
      "a process whose making does not end at its wait's bound is ended by the watchdog: status " +
          std::to_string(copy.status));
  Expect(
      copy.said.find("FATAL: The wait for the cameras' reader did not finish within 2 s") != std::string::npos,
      "which says what did not finish, and its time: the wait's bound and one operation's time: " + copy.said);
  Expect(
      copy.lasted >= milliseconds(2000) && copy.lasted < seconds(30),
      "after the bound and one operation's time: " + std::to_string(copy.lasted.count()) + " ms");
}
} // namespace

int main(int argc, char** argv) {
  if (argc == 2)
    return AsACopy(argv[1]);
  TestBegunAndWaitedFor();
  TestTheBound();
  TestEnded();
  TestOpenedThenPlaced();
  TestBegunTwice();
  TestTheWake();
  TestTheOwnerGoes();
  TestTheSignals();
  TestTheProcessOwn();
  TestALaterPassesBound();
  TestTheProcessEnd();
  TestTheEndOfWhatStands();
  TestMadeAtTheFirstBegin();
  TestASharedPoolsThread();
  TestWedgedAtTheEnd();
  TestWedgedAtTheRelease();
  TestWedgedAtAGivenThingsEnd();
  TestAGivingMakesTheProcesssEnd();
  TestWedgedAtTheWait();
  std::cout << checks << " checks, " << failures << " failed" << std::endl;
  return failures ? 1 : 0;
}
