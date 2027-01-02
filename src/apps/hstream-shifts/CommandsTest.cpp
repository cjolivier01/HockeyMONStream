// What every command of the tool ends with: the exit status of an answer's class, and the line that says why
// the command refused, for a program that reads it. The line is said once a process, whatever is said after
// it; a line of one player's video is said for each player.
#include <fcntl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>

#include "absl/status/status.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "src/apps/hstream-shifts/Commands.h"

using namespace hm::shifts_tool;
namespace shifts = hm::shifts;

namespace {
bool ok = true;
// The test's own words go to the standard output: the standard error is a file while a call is held.
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cout << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted `" + wanted + "`\n  got    `" + got + "`");
}

// A file in the standard error's place, and what was written to it since it was last asked.
class StandardError {
 public:
  StandardError() {
    std::FILE* file = std::tmpfile();
    if (!file || (saved_ = ::dup(STDERR_FILENO)) < 0 || (file_ = ::dup(::fileno(file))) < 0 ||
        ::dup2(file_, STDERR_FILENO) < 0) {
      std::cout << "FAIL: the standard error cannot be put aside\n";
      std::exit(1);
    }
    std::fclose(file);
  }
  ~StandardError() {
    ::dup2(saved_, STDERR_FILENO);
    ::close(saved_);
    ::close(file_);
  }
  std::string Said() {
    std::string text;
    char buffer[4096];
    for (;;) {
      const ssize_t count = ::pread(file_, buffer, sizeof(buffer), read_);
      if (count <= 0)
        break;
      text.append(buffer, static_cast<size_t>(count));
      read_ += count;
    }
    return text;
  }

 private:
  int saved_ = -1, file_ = -1;
  off_t read_ = 0;
};
} // namespace

int main() {
  // The exit status is the answer's class's, by the library's one table.
  expect(ExitStatusOf(absl::OkStatus()) == kDone, "an answer that is OK ends a command well");
  expect(ExitStatusOf(absl::CancelledError("stopped")) == kStopped, "a stop");
  expect(ExitStatusOf(absl::NotFoundError("not there")) == kMissing, "something missing");
  for (const absl::Status& refused :
       {absl::InvalidArgumentError("x"), absl::FailedPreconditionError("x"), absl::AlreadyExistsError("x")})
    expect(ExitStatusOf(refused) == kRefused, "an input refused: " + refused.ToString());
  expect(ExitStatusOf(absl::AbortedError("busy")) == kTryLater, "try again later");
  for (const absl::Status& failed : {absl::InternalError("x"), absl::UnknownError("x"), absl::DataLossError("x")})
    expect(ExitStatusOf(failed) == kFailed, "a failure: " + failed.ToString());
  // A fault of the baseline has a refused input's code and is the configuration's all the same.
  expect(
      ExitStatusOf(shifts::ConfigurationFault(absl::InvalidArgumentError("a key is missing"))) == kConfiguration,
      "a baseline's fault");
  // What this computer lacks for a scan is missing, whatever the library's code.
  expect(
      ExitStatusOf(shifts::Refused(shifts::Refusal::kNoDecoder, absl::UnimplementedError("no decoder"))) == kMissing &&
          ExitStatusOf(shifts::Refused(shifts::Refusal::kNoModel, absl::UnavailableError("no network"))) == kMissing,
      "no decoder and no model");
  // A word changes no status otherwise.
  expect(
      ExitStatusOf(shifts::Refused(shifts::Refusal::kLockHeld, absl::AbortedError("held"))) == kTryLater &&
          ExitStatusOf(shifts::Refused(shifts::Refusal::kNoRoom, absl::FailedPreconditionError("full"))) == kRefused,
      "a word leaves the status its class");

  StandardError error;
  // An answer without a word says no line, and ends the command with its class's status.
  SayRefusal(absl::NotFoundError("the game has no list"));
  expect(EndWith(absl::NotFoundError("the game has no list")) == kMissing, "an answer without a word: its status");
  expect(EndWith(absl::OkStatus()) == kDone, "an answer that is OK");
  same(error.Said(), "", "an answer without a word says no line");
  // A line of one player's video is no word of the command's end: it is said for each player, and leaves the
  // command's own line to be said.
  SayRefusal(shifts::Refusal::kPlayerNotListed, shifts::PlayerKey{"home", "99"});
  SayRefusal(shifts::Refusal::kNothingToCut, shifts::PlayerKey{"away", "07"});
  same(
      error.Said(),
      "HSTREAM_SHIFTS refused=player-not-listed player=home:99\n"
      "HSTREAM_SHIFTS refused=nothing-to-cut player=away:07\n",
      "a line a player");
  // The first answer with a word: its line, whole, and the status of its class.
  expect(
      EndWith(shifts::Refused(shifts::Refusal::kNoRoster, absl::NotFoundError("the game has no roster"))) == kMissing,
      "an answer with a word: its status");
  same(error.Said(), "HSTREAM_SHIFTS refused=no-roster\n", "an answer with a word says its line");
  // The line is said once a process: a second answer with a word, the same or another, says nothing, in each
  // of the three ways a command says one. Its status is still its own.
  expect(
      EndWith(shifts::Refused(shifts::Refusal::kLockHeld, absl::AbortedError("held"))) == kTryLater,
      "a second answer with a word: its status");
  SayRefusal(shifts::Refused(shifts::Refusal::kNoRoster, absl::NotFoundError("the game has no roster")));
  SayRefusal(shifts::Refusal::kGameOwned);
  same(error.Said(), "", "a process says the line once");
  // A player's line is still said after it.
  SayRefusal(shifts::Refusal::kNothingToCut, shifts::PlayerKey{"home", "22"});
  same(error.Said(), "HSTREAM_SHIFTS refused=nothing-to-cut player=home:22\n", "a player's line after the command's");
  if (ok)
    std::cout << "commands_test passed\n";
  return ok ? 0 : 1;
}
