#pragma once

#include <signal.h>

#include <atomic>
#include <chrono>
#include <thread>

namespace hm {

// Sends SIGINT to one object, and only while that object lives.
//
// The handler stays installed for the rest of the process. Once the route is
// closed it finds no target and returns, so a signal that arrives later, while
// exit() runs for instance, neither reaches an object that is gone nor ends
// the process.
class InterruptRoute {
 public:
  // Called from the signal handler, on whichever thread took the signal.
  using Receiver = void (*)(void* target, int signal);

  InterruptRoute(void* target, Receiver receive) : target_(target), receive_(receive) {}
  InterruptRoute(const InterruptRoute&) = delete;
  InterruptRoute& operator=(const InterruptRoute&) = delete;
  ~InterruptRoute() {
    Close();
  }

  // Makes this the route SIGINT takes and installs the handler. Opening it
  // again installs the handler again.
  void Open() {
    open_.store(this);
    struct sigaction action{};
    action.sa_handler = Deliver;
    sigemptyset(&action.sa_mask);
    ::sigaction(SIGINT, &action, nullptr);
  }

  // Ends deliveries and returns once no handler is still in a receiver, so the
  // target can be destroyed as soon as this returns. The route is cleared
  // before the wait begins: a handler that starts after that finds none. One
  // that read the route earlier, on another thread, counted itself in before it
  // did, and is waited for. A handler that interrupted this thread has returned
  // before this goes on. Not to be called from a receiver.
  //
  // The wait has no bound: a receiver that never returns keeps this from
  // returning. A delivery is short, so the wait yields at first; one that is
  // held up is then slept on, a millisecond at a time.
  void Close() {
    InterruptRoute* self = this;
    open_.compare_exchange_strong(self, nullptr);
    for (int yields = 0; delivering_.load() != 0;) {
      if (yields < kYields) {
        ++yields;
        std::this_thread::yield();
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    }
  }

 private:
  static void Deliver(int signal) {
    // Counted in before the route is read and out after its last use: Close()
    // clears the route first and then waits for the count to reach zero.
    delivering_.fetch_add(1);
    if (InterruptRoute* route = open_.load())
      route->receive_(route->target_, signal);
    delivering_.fetch_sub(1);
  }

  static_assert(
      std::atomic<InterruptRoute*>::is_always_lock_free && std::atomic<int>::is_always_lock_free,
      "The signal handler uses these, so they must be lock-free");
  static inline std::atomic<InterruptRoute*> open_{nullptr};
  static inline std::atomic<int> delivering_{0};
  // How often Close() yields before it sleeps.
  static constexpr int kYields = 256;

  void* const target_;
  const Receiver receive_;
};

} // namespace hm
