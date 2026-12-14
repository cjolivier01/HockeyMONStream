// SIGINT reaches an object through hm::InterruptRoute while the object lives, and nothing after.
//
// Not held here: the order of the two steps in the handler (it counts itself in, then reads the
// route) and in Close() (it clears the route, then waits). With either pair swapped every case
// still passes. Telling them apart takes a handler on another thread that races a destructor,
// which only a stress produces.
#include "InterruptRoute.h"

#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <new>
#include <string>
#include <thread>

namespace {

// Stands for the application: it owns its route, and its destructor closes the route first.
struct Application {
  // What a case reads, kept outside the object so that it can be read once the object is gone.
  static inline std::atomic<int> entered{0}, finished{0};
  static inline std::atomic<bool> hold{false};
  // Whether the destructor closes the route, as the application's does, or leaves it to the route.
  static inline bool closes_route = true;
  std::atomic<int> seen{0};
  hm::InterruptRoute route{this, Receive};

  static void Receive(void* target, int signal) {
    entered.fetch_add(1);
    while (hold.load())
      sched_yield();
    // A delivery ends by writing to its target, as the application's does.
    static_cast<Application*>(target)->seen.fetch_add(signal == SIGINT ? 1 : 0);
    finished.fetch_add(1);
  }
  ~Application() {
    if (closes_route)
      route.Close();
  }
};

// An Application in a page of its own, which becomes inaccessible when the application is
// destroyed. A handler that touches the application after that faults, whatever its memory held.
class Lifetime {
 public:
  Lifetime() {
    page_ = mmap(nullptr, kPage, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (page_ == MAP_FAILED)
      std::abort();
    application_ = new (page_) Application;
  }
  ~Lifetime() {
    End();
  }
  void End() {
    if (!application_)
      return;
    application_->~Application();
    application_ = nullptr;
    if (mprotect(page_, kPage, PROT_NONE) != 0)
      std::abort();
  }
  Application* operator->() {
    return application_;
  }

 private:
  static constexpr size_t kPage = 4096;
  static_assert(sizeof(Application) <= kPage);
  void* page_;
  Application* application_;
};

constexpr int kOwnStatus = 42;

// The processor time the calling thread has used.
std::chrono::nanoseconds ThreadCpuTime() {
  timespec used{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &used);
  return std::chrono::seconds(used.tv_sec) + std::chrono::nanoseconds(used.tv_nsec);
}

int WhileAlive() {
  Lifetime application;
  application->route.Open();
  raise(SIGINT);
  if (Application::finished != 1 || application->seen != 1)
    return 1;
  // Each stage opens the route again, and an application that never opened its route comes and
  // goes: the open route still gets one delivery for one signal.
  application->route.Open();
  {
    Lifetime other;
  }
  raise(SIGINT);
  return Application::finished == 2 && application->seen == 2 ? 0 : 2;
}

int NeverOpened() {
  struct sigaction before{}, after{};
  if (sigaction(SIGINT, nullptr, &before) != 0)
    return 1;
  {
    Lifetime application;
  }
  if (sigaction(SIGINT, nullptr, &after) != 0)
    return 2;
  return before.sa_handler == after.sa_handler ? 0 : 3;
}

int AfterDestruction() {
  {
    Lifetime application;
    application->route.Open();
    raise(SIGINT);
    if (Application::finished != 1)
      return 1;
  }
  // The handler is still installed, or the default action would end the process here. It finds
  // nothing to deliver to.
  raise(SIGINT);
  return Application::entered == 1 ? 0 : 2;
}

int LeftToTheRoute() {
  // An owner that does not close its route: the route closes itself when it is destroyed.
  Application::closes_route = false;
  return AfterDestruction();
}

int DuringExit() {
  {
    Lifetime application;
    application->route.Open();
  }
  // What the entry point's caller does once main() has returned and its application is gone.
  std::atexit([] {
    raise(SIGINT);
    if (Application::entered != 0)
      _exit(3);
  });
  std::exit(kOwnStatus);
}

int HandlerOnAnotherThread() {
  Lifetime application;
  application->route.Open();
  Application::hold = true;
  std::atomic<bool> done{false};
  std::thread interrupted([&] {
    while (!done)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  });
  pthread_kill(interrupted.native_handle(), SIGINT);
  while (Application::entered == 0)
    sched_yield();
  // The handler is inside the delivery on the other thread, and stays there until the releaser
  // lets it go, well after a destructor that did not wait for it would have finished.
  std::atomic<bool> destroying{false};
  std::thread releaser([&] {
    while (!destroying)
      sched_yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    Application::hold = false;
  });
  destroying = true;
  const auto began = std::chrono::steady_clock::now();
  const auto used_before = ThreadCpuTime();
  application.End();
  const auto used = ThreadCpuTime() - used_before;
  const auto waited = std::chrono::steady_clock::now() - began;
  if (Application::finished != 1)
    _exit(1);
  done = true;
  releaser.join();
  interrupted.join();
  raise(SIGINT);
  if (Application::entered != 1)
    return 2;
  // The destructor slept through most of that wait. Spinning, it would have used a core for it.
  return used * 4 < waited ? 0 : 3;
}

// Runs one case in a process of its own. Returns how that process ended, or nothing when it
// exited with the expected status.
std::string Outcome(int (*run)(), int expected) {
  const pid_t child = fork();
  if (child == 0) {
    // A case that fails by faulting leaves no core. A core limit of zero would not do: the kernel
    // still pipes the core to a program registered for it, as Ubuntu's apport is.
    prctl(PR_SET_DUMPABLE, 0);
    // A case that hangs ends here. Every case hanging still fits the timeout of a small test, so
    // each is reported by name.
    alarm(5);
    _exit(run());
  }
  int status = 0;
  if (child < 0 || waitpid(child, &status, 0) != child)
    return "could not run";
  if (WIFSIGNALED(status))
    return "ended by signal " + std::to_string(WTERMSIG(status));
  if (WEXITSTATUS(status) != expected)
    return "exit status " + std::to_string(WEXITSTATUS(status));
  return {};
}

} // namespace

int main() {
  // Whatever the caller left in the mask, these cases need SIGINT delivered.
  sigset_t interrupt;
  sigemptyset(&interrupt);
  sigaddset(&interrupt, SIGINT);
  pthread_sigmask(SIG_UNBLOCK, &interrupt, nullptr);
  const struct {
    const char* name;
    int (*run)();
    int status;
  } cases[] = {
      {"a live target gets one delivery for each interrupt", WhileAlive, 0},
      {"a route that was never opened leaves SIGINT as it was", NeverOpened, 0},
      {"an interrupt after destruction reaches nothing and ends nothing", AfterDestruction, 0},
      {"a route that its owner did not close is closed when it is destroyed", LeftToTheRoute, 0},
      {"an interrupt during exit() leaves the exit status alone", DuringExit, kOwnStatus},
      {"destruction waits for a handler that is running on another thread", HandlerOnAnotherThread, 0},
  };
  bool ok = true;
  for (const auto& test : cases) {
    const std::string outcome = Outcome(test.run, test.status);
    if (outcome.empty())
      continue;
    ok = false;
    std::cerr << "FAIL: " << test.name << ": " << outcome << '\n';
  }
  return ok ? 0 : 1;
}
