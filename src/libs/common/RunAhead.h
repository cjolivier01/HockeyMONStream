#pragma once

#include <future>
#include <system_error>
#include <utility>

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

} // namespace hm
