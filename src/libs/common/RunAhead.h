#pragma once

#include <cstddef>
#include <future>
#include <memory>
#include <system_error>
#include <utility>
#include <vector>

namespace hm {

// Starts `work` on a thread of its own and returns the future of its result.
// The future is std::async's: its destructor waits for the work, so a caller
// that returns early leaves no thread behind, and get() rethrows what the work
// threw. Where no thread can be started the work runs on the thread that asks
// for the result, when it asks; a result nobody asks for is then never made.
template <typename Work>
auto RunAhead(Work work) -> std::future<decltype(work())> {
  try {
    return std::async(std::launch::async, work);
  } catch (const std::system_error&) {
    return std::async(std::launch::deferred, std::move(work));
  }
}

// Starts `works` on one thread of their own, which runs them one after the
// other in the order given, so that no two of them run at once, and returns a
// future for each one's result. A future's get() waits for its own work and
// rethrows what that work threw; a work that throws does not keep the later
// ones from running. The thread is waited for when the last of the futures
// goes, so a caller that returns early leaves no thread behind. get() lets its
// future go, so get() on the last future still held also waits for the works
// after its own. The futures are deferred ones: wait_for and wait_until never
// report one ready. Where no thread can be started each work runs on the
// thread that asks for its result, when it asks; a result nobody asks for is
// then never made.
template <typename Work>
auto RunAheadInTurn(std::vector<Work> works) -> std::vector<std::future<decltype(std::declval<Work&>()())>> {
  using Result = decltype(std::declval<Work&>()());
  struct Turns {
    std::vector<std::packaged_task<Result()>> tasks;
    std::vector<std::future<Result>> results;
    // The last member, so the first to go: its destructor waits for the
    // thread, which runs the tasks.
    std::future<void> thread;
  };
  auto turns = std::make_shared<Turns>();
  for (auto& work : works) {
    turns->tasks.emplace_back(std::move(work));
    turns->results.push_back(turns->tasks.back().get_future());
  }
  try {
    turns->thread = std::async(std::launch::async, [tasks = &turns->tasks] {
      for (auto& task : *tasks)
        task();
    });
  } catch (const std::system_error&) {
  }
  // Each future keeps the turns, and the last one to go ends them.
  std::vector<std::future<Result>> futures;
  for (std::size_t turn = 0; turn < turns->tasks.size(); ++turn) {
    futures.push_back(std::async(std::launch::deferred, [turns, turn] {
      if (!turns->thread.valid())
        turns->tasks[turn]();
      return turns->results[turn].get();
    }));
  }
  return futures;
}

} // namespace hm
