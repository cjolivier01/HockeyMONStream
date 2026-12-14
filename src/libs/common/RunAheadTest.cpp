#include "hstream/src/libs/common/RunAhead.h"

#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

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
  return ok ? 0 : 1;
}
