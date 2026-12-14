// hm::InputReady reports input only when a read would return at once, and hm::TakeReadyByte never waits.
#include "InputPoll.h"

#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <iostream>

namespace {

// The application's stdin under the desktop: a pipe whose other end stays open. While nothing is
// written, a read of it waits.
struct Input {
  int read_end, write_end;
  Input() {
    int ends[2];
    if (pipe(ends) != 0)
      std::abort();
    read_end = ends[0];
    write_end = ends[1];
  }
  void Write(char byte) const {
    if (write(write_end, &byte, 1) != 1)
      std::abort();
  }
};

// How often a case's own select() was asked.
int asked = 0;

// What select() does when a signal handler runs during the call: -1 with EINTR, and the sets as
// they were passed, the descriptor still in them.
int Interrupted(int, fd_set*, fd_set*, fd_set*, struct timeval*) {
  ++asked;
  errno = EINTR;
  return -1;
}

// Any other failure leaves the sets alone too.
int Failed(int, fd_set*, fd_set*, fd_set*, struct timeval*) {
  ++asked;
  errno = EINVAL;
  return -1;
}

// A count for some other descriptor: this one is not in the set that comes back.
int ReadyElsewhere(int, fd_set* read, fd_set*, fd_set*, struct timeval*) {
  ++asked;
  FD_ZERO(read);
  return 1;
}

// No descriptor is ready, and the set was not cleared.
int NoneReady(int, fd_set*, fd_set*, fd_set*, struct timeval*) {
  ++asked;
  return 0;
}

// Would call anything input.
int AlwaysReady(int, fd_set*, fd_set*, fd_set*, struct timeval*) {
  ++asked;
  return 1;
}

volatile sig_atomic_t handled = 0;
// What the kernel's own call returned in SelectDuringInterrupt.
struct {
  int result, error;
  bool still_set;
} kernel{};

// The kernel's own select() with a SIGINT handled during the call. The signal is made pending
// while it is blocked, and pselect() lets it through for the length of the call: nothing here
// depends on when the signal arrives.
int SelectDuringInterrupt(int count, fd_set* read, fd_set* write, fd_set* error, struct timeval* timeout) {
  ++asked;
  sigset_t interrupt, previous;
  sigemptyset(&interrupt);
  sigaddset(&interrupt, SIGINT);
  pthread_sigmask(SIG_BLOCK, &interrupt, &previous);
  raise(SIGINT);
  const timespec wait{timeout->tv_sec, timeout->tv_usec * 1000};
  const int result = pselect(count, read, write, error, &wait, &previous);
  const int failure = errno;
  pthread_sigmask(SIG_SETMASK, &previous, nullptr);
  kernel = {result, failure, FD_ISSET(count - 1, read) != 0};
  errno = failure;
  return result;
}

// Each case returns what went wrong, or nothing.

const char* NoInput() {
  const Input input;
  char byte = '-';
  if (hm::InputReady(input.read_end))
    return "an empty pipe was reported ready";
  return hm::TakeReadyByte(input.read_end, &byte) || byte != '-' ? "a byte was taken from an empty pipe" : nullptr;
}

const char* NowhereToPutIt() {
  const Input input;
  input.Write('k');
  // The byte is waiting: only the missing place for it keeps it from being taken.
  if (hm::TakeReadyByte(input.read_end, nullptr))
    return "a byte was taken with nowhere to put it";
  char byte = '-';
  return hm::TakeReadyByte(input.read_end, &byte) && byte == 'k' ? nullptr : "the byte that had nowhere to go was lost";
}

const char* InputInOrder() {
  const Input input;
  input.Write('a');
  input.Write('b');
  char first = 0, second = 0, third = '-';
  if (!hm::InputReady(input.read_end))
    return "pending input was not reported";
  if (!hm::TakeReadyByte(input.read_end, &first) || !hm::TakeReadyByte(input.read_end, &second))
    return "pending input was not taken";
  if (first != 'a' || second != 'b')
    return "input was taken out of order";
  return hm::TakeReadyByte(input.read_end, &third) || third != '-' ? "a byte was taken after the last one" : nullptr;
}

const char* EndOfInput() {
  const Input input;
  input.Write('z');
  close(input.write_end);
  char byte = 0;
  if (!hm::TakeReadyByte(input.read_end, &byte) || byte != 'z')
    return "the last byte before the end was not taken";
  // The end is ready, as select() has it: the read returns at once, with nothing.
  if (!hm::InputReady(input.read_end))
    return "the end of the input was not reported ready";
  return hm::TakeReadyByte(input.read_end, &byte) || hm::TakeReadyByte(input.read_end, &byte)
      ? "the end of the input was taken for a byte"
      : nullptr;
}

const char* InterruptedPoll() {
  const Input input;
  char byte = '-';
  if (hm::InputReady(input.read_end, Interrupted))
    return "an interrupted poll was taken for input";
  // A read here would wait: the pipe is empty and its other end is open.
  if (hm::TakeReadyByte(input.read_end, &byte, Interrupted) || byte != '-')
    return "a byte was taken after an interrupted poll";
  if (asked != 2)
    return "the poll was not asked once for each call";
  // The next poll is not interrupted, and sees what arrived.
  input.Write('q');
  return hm::TakeReadyByte(input.read_end, &byte) && byte == 'q' ? nullptr : "input after an interrupted poll was lost";
}

const char* SignalDuringPoll() {
  // As the application installs its handler: without SA_RESTART, which select() ignores in any case.
  struct sigaction action{};
  action.sa_handler = [](int) { handled = handled + 1; };
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGINT, &action, nullptr) != 0)
    return "could not install the handler";
  const Input input;
  char byte = '-';
  const bool taken = hm::TakeReadyByte(input.read_end, &byte, SelectDuringInterrupt);
  if (asked != 1 || handled != 1)
    return "the signal was not handled once during the poll";
  if (kernel.result != -1 || kernel.error != EINTR || !kernel.still_set)
    return "the kernel did not interrupt the poll and leave the descriptor in the set";
  if (taken || byte != '-')
    return "a byte was taken after a poll that a signal interrupted";
  input.Write('q');
  return hm::TakeReadyByte(input.read_end, &byte) && byte == 'q' ? nullptr : "input after the signal was lost";
}

const char* FailedPoll() {
  const Input input;
  char byte = '-';
  if (hm::InputReady(input.read_end, Failed) || hm::TakeReadyByte(input.read_end, &byte, Failed))
    return "a failed poll was taken for input";
  // The kernel's own failure: the descriptor is not open.
  close(input.read_end);
  return hm::InputReady(input.read_end) || hm::TakeReadyByte(input.read_end, &byte)
      ? "a closed descriptor was reported ready"
      : nullptr;
}

const char* CountWithoutDescriptor() {
  const Input input;
  char byte = '-';
  if (hm::InputReady(input.read_end, ReadyElsewhere) || hm::TakeReadyByte(input.read_end, &byte, ReadyElsewhere))
    return "a count that did not include the descriptor was taken for input";
  if (hm::InputReady(input.read_end, NoneReady) || hm::TakeReadyByte(input.read_end, &byte, NoneReady))
    return "a count of zero was taken for input";
  return asked == 4 ? nullptr : "the poll was not asked once for each call";
}

const char* OutOfRange() {
  char byte = '-';
  if (hm::InputReady(-1, AlwaysReady) || hm::InputReady(FD_SETSIZE, AlwaysReady) ||
      hm::TakeReadyByte(-1, &byte, AlwaysReady) || hm::TakeReadyByte(FD_SETSIZE, &byte, AlwaysReady))
    return "a descriptor that no set can hold was reported ready";
  return asked == 0 ? nullptr : "select() was asked about a descriptor that no set can hold";
}

// Runs one case in a process of its own, so that a case which waits for input is ended and not
// the test.
bool Passes(const char* name, const char* (*run)()) {
  const pid_t child = fork();
  if (child == 0) {
    // A case that fails by a fault or an abort leaves no core. A core limit of zero would not do:
    // the kernel still pipes the core to a program registered for it, as Ubuntu's apport is.
    prctl(PR_SET_DUMPABLE, 0);
    // A case that waits ends here. Every case waiting still fits the timeout of a small test, so
    // each is reported by name.
    alarm(5);
    const char* failure = run();
    if (failure)
      std::cerr << "FAIL: " << name << ": " << failure << '\n';
    _exit(failure ? 1 : 0);
  }
  int status = 0;
  if (child < 0 || waitpid(child, &status, 0) != child) {
    std::cerr << "FAIL: " << name << ": could not run\n";
    return false;
  }
  if (WIFSIGNALED(status)) {
    std::cerr << "FAIL: " << name << ": ";
    if (WTERMSIG(status) == SIGALRM)
      std::cerr << "waited for input that was not there\n";
    else
      std::cerr << "ended by signal " << WTERMSIG(status) << '\n';
    return false;
  }
  return WEXITSTATUS(status) == 0;
}

} // namespace

int main() {
  // Whatever the caller left in the mask, the signal case needs SIGINT delivered.
  sigset_t interrupt;
  sigemptyset(&interrupt);
  sigaddset(&interrupt, SIGINT);
  pthread_sigmask(SIG_UNBLOCK, &interrupt, nullptr);
  const struct {
    const char* name;
    const char* (*run)();
  } cases[] = {
      {"an empty pipe has no input", NoInput},
      {"a caller with nowhere to put a byte takes none", NowhereToPutIt},
      {"pending input is taken a byte at a time, in order", InputInOrder},
      {"the end of the input is ready and is not a byte", EndOfInput},
      {"an interrupted poll is not input", InterruptedPoll},
      {"a signal handled during the poll does not leave the caller waiting", SignalDuringPoll},
      {"a failed poll is not input", FailedPoll},
      {"a count without the descriptor is not input", CountWithoutDescriptor},
      {"a descriptor that no set can hold is never asked about", OutOfRange},
  };
  bool ok = true;
  for (const auto& test : cases)
    ok = Passes(test.name, test.run) && ok;
  return ok ? 0 : 1;
}
