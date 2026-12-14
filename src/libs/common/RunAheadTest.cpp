#include "hstream/src/libs/common/RunAhead.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <sys/resource.h>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

} // namespace

int main() {
  bool ok = true;
  const auto caller = std::this_thread::get_id();
  {
    // The work runs beside its caller: here it ends only once the caller has
    // gone on, which work that ran inside the call could not see.
    std::atomic<bool> caller_went_on{false};
    auto result = hm::RunAhead([&] {
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      while (!caller_went_on && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return std::make_pair(std::this_thread::get_id(), caller_went_on.load());
    });
    caller_went_on = true;
    const auto [worker, saw_the_caller_go_on] = result.get();
    ok &= expect(worker != caller, "the work runs on a thread of its own");
    ok &= expect(saw_the_caller_go_on, "the caller goes on while the work runs");
  }
  {
    // A future nobody asks waits for its work when it goes.
    std::atomic<bool> done{false};
    {
      auto abandoned = hm::RunAhead([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        done = true;
      });
    }
    ok &= expect(done, "a future that goes waits for its work");
  }
  {
    // What the work throws reaches whoever asks for its result.
    auto failing = hm::RunAhead([]() -> int { throw std::runtime_error("no result"); });
    std::string caught;
    try {
      failing.get();
    } catch (const std::runtime_error& error) {
      caught = error.what();
    }
    ok &= expect(caught == "no result", "the work's exception is rethrown where its result is asked for");
  }
  {
    // Works begun in turn run one after the other on one thread, beside the
    // caller. The first here ends only once the caller lets it, and the
    // second has not begun by then, however long the caller looks.
    std::atomic<int> begun{0};
    std::atomic<bool> first_may_end{false};
    std::vector<std::function<std::thread::id()>> works;
    works.push_back([&] {
      ++begun;
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
      while (!first_may_end && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return std::this_thread::get_id();
    });
    works.push_back([&] {
      ++begun;
      return std::this_thread::get_id();
    });
    auto results = hm::RunAheadInTurn(std::move(works));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (begun == 0 && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    const int begun_beside_the_first = begun;
    first_may_end = true;
    ok &= expect(results.size() == 2, "each work begun in turn has a future");
    if (results.size() == 2) {
      // Asked in the other order: a result waits for its own work only.
      const auto second = results[1].get();
      const auto first = results[0].get();
      ok &= expect(begun_beside_the_first == 1, "a work begun in turn does not begin while the one before it runs");
      ok &= expect(first == second && first != caller, "works begun in turn run on one thread of their own");
    }
  }
  {
    // What one of them throws reaches whoever asks for that one's result, and
    // the works after it still run.
    std::vector<std::function<int()>> works;
    works.push_back([]() -> int { throw std::runtime_error("no first result"); });
    works.push_back([] { return 2; });
    auto results = hm::RunAheadInTurn(std::move(works));
    std::string caught;
    try {
      results[0].get();
    } catch (const std::runtime_error& error) {
      caught = error.what();
    }
    ok &= expect(caught == "no first result", "a work's exception is rethrown where its own result is asked for");
    ok &= expect(results[1].get() == 2, "a work that throws does not keep the next from running");
  }
  {
    // Futures nobody asks wait for every work when the last of them goes.
    std::atomic<int> done{0};
    {
      std::vector<std::function<void()>> works(2, [&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        ++done;
      });
      auto abandoned = hm::RunAheadInTurn(std::move(works));
      // One future gone leaves the works to the other.
      abandoned.pop_back();
    }
    ok &= expect(done == 2, "the last future to go waits for every work begun in turn");
  }
  {
    // Where no thread can be started, a work runs on the thread that asks for
    // its result, when it asks. The limit on this user's tasks is lowered to
    // none while the works are begun, which refuses a new thread to anyone
    // but root; where a thread started all the same, there is nothing to hold.
    rlimit tasks{};
    std::atomic<int> ran{0};
    std::vector<std::thread::id> ran_on(3);
    std::future<int> alone;
    std::vector<std::future<int>> in_turn;
    bool lowered = ::getrlimit(RLIMIT_NPROC, &tasks) == 0;
    if (lowered) {
      rlimit none = tasks;
      none.rlim_cur = 0;
      lowered = ::setrlimit(RLIMIT_NPROC, &none) == 0;
    }
    if (lowered) {
      alone = hm::RunAhead([&] {
        ran_on[0] = std::this_thread::get_id();
        ++ran;
        return 1;
      });
      std::vector<std::function<int()>> works;
      for (int work = 1; work <= 2; ++work)
        works.push_back([&ran_on, &ran, work] {
          ran_on[work] = std::this_thread::get_id();
          ++ran;
          return work + 1;
        });
      in_turn = hm::RunAheadInTurn(std::move(works));
      ::setrlimit(RLIMIT_NPROC, &tasks);
    }
    if (lowered && in_turn.size() == 2) {
      const int ran_before_any_was_asked = ran;
      const int first = alone.get();
      // The second of the pair is asked before the first.
      const int third = in_turn[1].get();
      const int ran_when_two_were_asked = ran;
      const int second = in_turn[0].get();
      ok &= expect(first == 1 && second == 2 && third == 3, "works begun under the lowered limit give their results");
      if (ran_on[0] == caller && ran_on[2] == caller) {
        ok &= expect(
            ran_before_any_was_asked == 0 && ran_when_two_were_asked == 2,
            "without a thread a work runs only when its result is asked for");
        ok &= expect(ran_on[1] == caller, "without a thread a work runs on the thread that asks for its result");
      } else {
        std::cout << "NOTE: a thread started under the lowered limit; the case without one was not held\n";
      }
    } else {
      std::cout << "NOTE: the task limit could not be lowered; the case without a thread was not held\n";
    }
  }
  return ok ? 0 : 1;
}
