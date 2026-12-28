#include "hstream/src/libs/common/GameOperationOwner.h"

#include "hstream/src/libs/common/GameStorage.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

// The cancellation watch: the look at a game's operation record made on a
// thread of the library, so that the thread that asks never waits on the
// game's file system.
//
// This program puts its own flock and read in front of the C library's. A
// look takes the shared admission with flock and gives it back when the look
// is over, so the calls of any thread but this program's first are the
// watch's looks: they are counted here. And a look reads the owner record
// once it has its admission: that read can be made to last, as it does when
// it waits on a file server. Its own getenv is there to hold a start of the
// watch between its two halves.
namespace {
namespace op = hm::game_operation;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

std::thread::id first_thread;
std::atomic<int> looks_begun{0};
std::atomic<int> looks_ended{0};
std::atomic<int> looks_now{0};
std::atomic<int> most_at_once{0};
// How long the watch's next looks wait at their read of the owner record,
// with the shared admission held.
std::atomic<int> look_lasts_ms{0};
// The descriptor this thread's look holds its shared admission on.
thread_local int looking_on = -1;
// How many looks were under way when this program's first thread last asked
// for an exclusive admission.
std::atomic<int> looks_at_exclusive{0};
// The looks this program's first thread made itself: its shared admissions.
std::atomic<int> own_looks{0};
// The watch's requests for a shared admission that the lock refused.
std::atomic<int> refused{0};
// The looks that had begun when this program's first thread last asked for an
// exclusive admission, and when that request returned.
std::atomic<int> begun_at_exclusive{0};
std::atomic<int> begun_after_exclusive{0};
// How long this program's first thread is held when the library asks the
// environment for an inherited authorization, which a start of the watch does
// after it has stopped the watch before and before it begins its own; and
// whether that thread is there now.
std::atomic<int> start_waits_ms{0};
std::atomic<bool> start_held{false};
// The test's directory, removed when the process exits: after the library has
// stopped a watch that was left running, whose look would make it again.
std::string doomed;

// The threads of this process as /proc lists them: the watch is one more while
// it runs. A thread that was waited for is listed a moment longer (the wait
// ends when the thread has exited, the list forgets it when the kernel has
// released it), so "the thread is gone" is waited for and never read at once:
// see gone().
int threads() {
  int count = 0;
  for (const auto& entry : std::filesystem::directory_iterator("/proc/self/task")) {
    (void)entry;
    ++count;
  }
  return count;
}

void require(bool value, const char* message) {
  if (!value)
    throw std::runtime_error(message);
}
template <typename T>
T take(absl::StatusOr<T> result) {
  if (!result.ok())
    throw std::runtime_error(result.status().ToString());
  return std::move(*result);
}
void check(absl::Status status) {
  if (!status.ok())
    throw std::runtime_error(status.ToString());
}
// Waits for what a look or two will bring, a minute at the most: nothing in
// these tests is measured against a clock.
template <typename Condition>
bool comes(Condition condition) {
  const auto limit = Clock::now() + std::chrono::seconds(60);
  while (!condition()) {
    if (Clock::now() > limit)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return true;
}
// Whether this process comes back to `count` threads. That the caller waited
// for the watch's look is what the look counters say; this says that no
// thread stays.
bool gone(int count) {
  return comes([count] { return threads() == count; });
}
} // namespace

extern "C" int flock(int descriptor, int operation) {
  const bool watch = std::this_thread::get_id() != first_thread;
  if (!watch && (operation & LOCK_EX)) {
    looks_at_exclusive = looks_now.load();
    begun_at_exclusive = looks_begun.load();
  }
  const int result = static_cast<int>(::syscall(SYS_flock, descriptor, operation));
  if (!watch && (operation & LOCK_EX))
    begun_after_exclusive = looks_begun.load();
  if (!watch && result == 0 && (operation & LOCK_SH))
    ++own_looks;
  if (watch && result != 0 && (operation & LOCK_SH))
    ++refused;
  if (!watch || result != 0)
    return result;
  if (operation & LOCK_SH) {
    looking_on = descriptor;
    ++looks_begun;
    const int now = ++looks_now;
    int most = most_at_once.load();
    while (now > most && !most_at_once.compare_exchange_weak(most, now)) {
    }
  } else if ((operation & LOCK_UN) && descriptor == looking_on) {
    // The look gives its admission back, also one whose admission this
    // process took away meanwhile. A look that never had one is not counted.
    looking_on = -1;
    --looks_now;
    ++looks_ended;
  }
  return result;
}

extern "C" char* getenv(const char* name) {
  if (std::this_thread::get_id() == first_thread && std::strcmp(name, "HSTREAM_GAME_OPERATION_GAME") == 0) {
    if (const int waits = start_waits_ms.load()) {
      start_held = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(waits));
    }
  }
  const size_t length = std::strlen(name);
  for (char** entry = environ; entry && *entry; ++entry)
    if (std::strncmp(*entry, name, length) == 0 && (*entry)[length] == '=')
      return *entry + length + 1;
  return nullptr;
}

extern "C" ssize_t read(int descriptor, void* buffer, size_t count) {
  if (looking_on >= 0)
    if (const int lasts = look_lasts_ms.load())
      std::this_thread::sleep_for(std::chrono::milliseconds(lasts));
  return ::syscall(SYS_read, descriptor, buffer, count);
}

int main() {
  first_thread = std::this_thread::get_id();
  char pattern[] = "/tmp/hstream-game-operation-watch-XXXXXX";
  const char* temporary = ::mkdtemp(pattern);
  if (!temporary)
    return 1;
  const fs::path root(temporary);
  // Registered before the library registers its own exit handler, so that it
  // runs after it.
  doomed = root.string();
  std::atexit([] {
    std::error_code ignored;
    fs::remove_all(doomed, ignored);
  });
  struct Cleanup {
    bool leave_running{false};
    ~Cleanup() {
      if (!leave_running)
        op::StopCancellationWatch();
    }
  } cleanup;
  const auto period = std::chrono::milliseconds(20);
  try {
    check(op::EnableIsolatedChildProof());
    ::unsetenv("HSTREAM_GAME_OPERATION_GAME");
    ::unsetenv("HSTREAM_GAME_OPERATION_TOKEN");
    const int alone = threads();
    {
      // Without an authorization there is nothing to look at, and no thread.
      op::StartCancellationWatch({}, period);
      require(threads() == alone, "a process without an authorization must not start a thread");
      std::this_thread::sleep_for(period * 10);
      require(looks_begun == 0, "a process without an authorization must not look");
      require(!op::CancellationObserved(), "nothing was observed where nothing was looked at");
      op::StopCancellationWatch();
    }
    {
      // No watch runs: the read is the look itself, on the caller's thread,
      // as it was before there was a watch, and a stop is seen.
      const fs::path unwatched = root / "unwatched";
      fs::create_directory(unwatched);
      auto owner = op::LocalOwner("pipeline", "unwatched", take(op::NewToken()));
      check(take(op::Lock::Acquire(unwatched))->Claim(owner));
      op::RegisterAuthorization(unwatched, owner.token);
      const int own = own_looks;
      require(!op::CancellationObserved(), "an unchanged owner is no cancellation without a watch either");
      require(own_looks > own, "without a watch the caller must look itself");
      check(take(op::Lock::Acquire(unwatched))->RequestCancel(owner.token, owner.revision));
      require(op::CancellationObserved(), "a stop must be seen without a watch");
      op::ForgetAuthorization(unwatched, owner.token);
      require(threads() == alone && looks_begun == 0, "a read without a watch must start no thread");
    }
    const fs::path game = root / "game";
    fs::create_directory(game);
    auto owner = op::LocalOwner("pipeline", "local", take(op::NewToken()));
    check(take(op::Lock::Acquire(game))->Claim(owner));
    op::RegisterAuthorization(game, owner.token);
    {
      // The look goes on, a period apart, and answers nothing while the
      // owner is as it was.
      std::atomic<int> told{0};
      std::atomic<int> told_at{0};
      // The library counts its looks, from before the watch's first one.
      const uint64_t counted = op::CancellationLooks();
      const int given = looks_begun;
      op::StartCancellationWatch(
          [&told, &told_at] {
            told_at = looks_begun.load();
            ++told;
          },
          period);
      require(threads() == alone + 1, "the watch must be one thread");
      const int own = own_looks;
      require(comes([] { return looks_ended >= 5; }), "the watch must go on looking");
      // Each admission a look was given is within one counted look.
      const int given_since = looks_begun - given;
      require(
          given_since > 0 && op::CancellationLooks() - counted >= static_cast<uint64_t>(given_since),
          "the library must count the watch's looks");
      require(!op::CancellationObserved() && told == 0, "an unchanged owner is no cancellation");
      // A stop is noticed by the first look that begins after it was written,
      // and the observer is told once. The looks are counted under the stop's
      // own exclusive admission, where none begins.
      int before = 0;
      {
        auto transaction = take(op::Lock::Acquire(game));
        before = looks_begun;
        check(transaction->RequestCancel(owner.token, owner.revision));
      }
      require(comes([] { return op::CancellationObserved(); }), "a stop must be observed");
      require(comes([&told] { return told == 1; }), "the observer must be told");
      // The observer runs on the watch's thread, straight after the look that
      // observed and before the next one begins.
      require(told_at == before + 1, "a stop must be observed by the first look that begins after it");
      require(comes([before] { return looks_begun >= before + 6; }), "the watch must go on after an observation");
      require(told == 1, "the observer must be told once");
      // All that time the thread that asked made no look of its own.
      require(own_looks == own, "with a watch the caller must not look itself");
      // Stopped, the thread is gone: no look begins afterwards.
      op::StopCancellationWatch();
      const int stopped = looks_begun;
      const uint64_t counted_when_stopped = op::CancellationLooks();
      require(looks_ended == stopped, "a stopped watch must have ended its last look");
      require(gone(alone), "a stopped watch must have no thread");
      std::this_thread::sleep_for(period * 10);
      require(looks_begun == stopped, "a stopped watch must not look again");
      require(op::CancellationLooks() == counted_when_stopped, "a stopped watch must count no look");
      // A watch started again has observed nothing yet.
      op::StartCancellationWatch({}, period);
      require(comes([] { return op::CancellationObserved(); }), "a watch started again must observe the stop anew");
      op::StopCancellationWatch();
    }
    {
      // A look that lasts longer than the period is followed by the next at
      // once and never by two: one thread makes them.
      look_lasts_ms = 100;
      const int before = looks_ended;
      most_at_once = 0;
      op::StartCancellationWatch({}, period);
      require(comes([before] { return looks_ended >= before + 4; }), "long looks must follow one another");
      // Stopped during a look, the caller waits for that look.
      require(comes([] { return looks_now == 1; }), "a look must be under way");
      op::StopCancellationWatch();
      require(looks_now == 0 && looks_begun == looks_ended, "stopping must wait for the look under way");
      require(most_at_once == 1, "two looks must never run at once");
      look_lasts_ms = 0;
    }
    {
      // An exclusive admission taken through the same copy of the library, as
      // every one of this test's is, does not wait for a look that holds the
      // shared admission: it takes it away. Here a look lasts two seconds, as
      // one does that waits on a file server.
      look_lasts_ms = 2000;
      std::atomic<int> observed_by{0};
      op::StartCancellationWatch([&observed_by] { observed_by = looks_begun.load(); }, period);
      require(comes([] { return looks_now == 1; }), "a look must be under way");
      const int under_way = looks_begun;
      {
        auto transaction = take(op::Lock::Acquire(game));
        require(looks_begun == under_way && looks_ended == under_way - 1, "the admission must not wait for the look");
        check(transaction->Authorize(owner.token));
      }
      look_lasts_ms = 0;
      // The look whose admission was taken answers nothing, though the owner
      // it read was stopped: the look after it, with its admission, observes.
      require(comes([&observed_by] { return observed_by > 0; }), "a look after the transaction must observe");
      require(looks_ended >= under_way, "the long look must have ended");
      require(observed_by > under_way, "a look without its admission is no observation");
      // While the exclusive admission is held through this copy the watch
      // gets no shared one: it asks every period and the lock refuses it. The
      // refusal is the lock's, and the library does not ask less. It goes on
      // afterwards.
      {
        auto transaction = take(op::Lock::Acquire(game));
        const int held = looks_begun;
        const int asked = refused;
        require(comes([asked] { return refused >= asked + 3; }), "the watch must go on asking under a held admission");
        require(looks_begun == held, "the watch must get no shared admission under an exclusive one");
      }
      const int released = looks_begun;
      require(comes([released] { return looks_begun > released; }), "the watch must look again after the transaction");
      op::StopCancellationWatch();
      // An exclusive admission of another game is on another lock: it takes
      // nothing from the look, which observes when its read returns.
      const fs::path other = root / "other";
      fs::create_directory(other);
      // The look lasts two seconds, so that this thread acts within it on a busy computer too.
      look_lasts_ms = 2000;
      std::atomic<int> kept{0};
      op::StartCancellationWatch([&kept] { kept = looks_begun.load(); }, period);
      require(comes([] { return looks_now == 1; }), "a look must be under way");
      const int lasting = looks_begun;
      { auto elsewhere = take(op::Lock::Acquire(other)); }
      look_lasts_ms = 0;
      require(comes([&kept] { return kept > 0; }), "the look that kept its admission must observe");
      require(kept == lasting, "an exclusive admission of another game must leave the look its admission");
      op::StopCancellationWatch();
    }
    {
      // While an exclusive admission is being taken through this copy the
      // watch asks for no shared one. Another process holds a shared admission
      // here for ten periods, so the exclusive one waits that long, and a
      // watch that asked meanwhile would be given its own beside the other
      // process's.
      const fs::path lock_file = hm::game_storage::StateDirectory(game) / ".game-operation.lock";
      int ready[2];
      require(::pipe(ready) == 0, "a pipe for the other process");
      const pid_t holder = ::fork();
      if (holder == 0) {
        const int file = ::open(lock_file.c_str(), O_RDWR | O_CLOEXEC);
        if (file < 0 || ::syscall(SYS_flock, file, LOCK_SH) != 0 || ::syscall(SYS_write, ready[1], "r", 1) != 1)
          ::_exit(2);
        ::usleep(static_cast<useconds_t>(std::chrono::duration_cast<std::chrono::microseconds>(period * 10).count()));
        ::_exit(0);
      }
      // Without this end of the pipe open here, a child that could not hold its admission ends the read.
      ::close(ready[1]);
      char byte = 0;
      require(holder > 0 && ::syscall(SYS_read, ready[0], &byte, 1) == 1, "the other process must hold its admission");
      const int beside = looks_begun;
      op::StartCancellationWatch({}, period);
      require(comes([beside] { return looks_begun > beside; }), "the watch must look beside the other process");
      { auto transaction = take(op::Lock::Acquire(game)); }
      require(
          begun_after_exclusive == begun_at_exclusive,
          "the watch must ask for no shared admission while an exclusive one is being taken");
      op::StopCancellationWatch();
      int status = 0;
      require(
          ::waitpid(holder, &status, 0) == holder && WIFEXITED(status) && WEXITSTATUS(status) == 0,
          "the other process");
      ::close(ready[0]);
    }
    {
      // A look that ends after the watch was stopped is not reported. The
      // owner here is stopped already, and the watch's first look is still at
      // its read when the stop comes: the read lasts two seconds.
      look_lasts_ms = 2000;
      std::atomic<int> late{0};
      const int before = looks_begun;
      op::StartCancellationWatch([&late] { ++late; }, period);
      require(comes([before] { return looks_begun > before && looks_now == 1; }), "the first look must be under way");
      op::StopCancellationWatch();
      require(looks_now == 0 && late == 0, "a look that ended after the watch was stopped must tell no observer");
      // Two threads stop the watch at once during a look: each returns only
      // when the look is over.
      op::StartCancellationWatch({}, period);
      require(comes([] { return looks_now == 1; }), "a look must be under way");
      std::atomic<int> under_way_for_other{-1};
      std::thread other([&under_way_for_other] {
        op::StopCancellationWatch();
        under_way_for_other = looks_now.load();
      });
      op::StopCancellationWatch();
      const int under_way = looks_now;
      other.join();
      look_lasts_ms = 0;
      require(under_way == 0 && under_way_for_other == 0, "each of two stops at once must wait for the look under way");
      require(gone(alone), "two stops at once must leave no thread");
      // The observer may stop the watch: its call returns at once, the watch
      // ends with that look, and a stop from another thread waits for it.
      std::atomic<int> stopped_itself{0};
      op::StartCancellationWatch(
          [&stopped_itself] {
            op::StopCancellationWatch();
            ++stopped_itself;
          },
          period);
      require(comes([&stopped_itself] { return stopped_itself == 1; }), "the observer must be told");
      op::StopCancellationWatch();
      require(gone(alone), "a watch that its observer stopped must leave no thread");
      // Two threads start the watch at once. A start stops the watch before
      // and then begins its own. This thread is held between the two, and
      // the other thread starts the watch meanwhile. Kept apart, that start
      // waits for this one and stops its watch, and one watch is left;
      // otherwise this start would give the watch a thread while it has the
      // other's, which ends the process.
      start_held = false;
      start_waits_ms = 200;
      std::thread starter([period] {
        while (!start_held)
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        op::StartCancellationWatch({}, period);
      });
      op::StartCancellationWatch({}, period);
      start_waits_ms = 0;
      starter.join();
      require(comes([alone] { return threads() == alone + 1; }), "two starts at once must leave one watch");
      op::StopCancellationWatch();
      require(gone(alone), "the watch that two starts left must stop");
    }
    {
      // Forgetting the authorization ends the watch before the authorization
      // is gone, and so does releasing the admission.
      // Each is called while a look is under way, one that waits at its read.
      look_lasts_ms = 300;
      op::StartCancellationWatch({}, period);
      require(comes([] { return looks_now == 1; }), "a look must be under way");
      op::ForgetAuthorization(game, owner.token);
      const int forgotten = looks_begun;
      require(looks_now == 0 && looks_ended == forgotten, "forgetting must wait for the look under way");
      require(gone(alone), "forgetting must leave no thread");
      std::this_thread::sleep_for(period * 10);
      require(looks_begun == forgotten, "no look with an authorization the process no longer has");
      op::RegisterAuthorization(game, owner.token);
      op::StartCancellationWatch({}, period);
      require(comes([] { return looks_now == 1; }), "a look must be under way again");
      looks_at_exclusive = -1;
      check(op::ReleaseLocal(game, owner.token, true));
      const int released = looks_begun;
      // The release takes the exclusive admission: the watch was gone by
      // then, not taken from under a look.
      require(looks_at_exclusive == 0, "releasing must stop the watch before it takes the admission");
      require(looks_now == 0 && looks_ended == released, "releasing must wait for the look under way");
      require(gone(alone), "releasing must leave no thread");
      look_lasts_ms = 0;
      std::this_thread::sleep_for(period * 10);
      require(looks_begun == released, "no look after the admission was released");
    }
    {
      // An authorization inherited through the environment is watched too.
      const fs::path inherited = root / "inherited";
      fs::create_directory(inherited);
      auto other = op::LocalOwner("workflow", "outer", take(op::NewToken()));
      check(take(op::Lock::Acquire(inherited))->Claim(other));
      ::setenv("HSTREAM_GAME_OPERATION_GAME", inherited.c_str(), 1);
      ::setenv("HSTREAM_GAME_OPERATION_TOKEN", other.token.c_str(), 1);
      const int before = looks_begun;
      op::StartCancellationWatch({}, period);
      require(comes([before] { return looks_begun > before + 2; }), "an inherited authorization must be watched");
      require(!op::CancellationObserved(), "an inherited owner that goes on is no cancellation");
      check(take(op::Lock::Acquire(inherited))->RequestCancel(other.token, other.revision));
      require(comes([] { return op::CancellationObserved(); }), "a stop of the inherited owner must be observed");
      op::StopCancellationWatch();
      // This process exits while a watch runs. The library stops it when the
      // process exits, before what a look reads is destroyed: a thread left
      // running then would end the process with an abort.
      op::StartCancellationWatch({}, period);
      require(comes([alone] { return threads() == alone + 1; }), "the watch that the exit finds must run");
      cleanup.leave_running = true;
    }
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
