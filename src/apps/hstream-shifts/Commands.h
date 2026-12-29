#pragma once

#include <string>
#include <vector>

#include "absl/status/status.h"

// hstream-shifts, the command-line tool for shift videos. Each command is one source file; main.cpp
// names them, reads what every command takes and watches for a stop.
namespace hm::shifts_tool {

// One table of exit statuses for every command, so that a caller can tell "try again" from "wrong".
enum ExitStatus {
  kDone = 0,
  kFailed = 1, // an I/O error, a damaged file, an internal error
  kUsage = 64, // a command line the tool does not take
  kRefused = 65, // an input refused by name
  kMissing = 69, // something the command needs is not there
  kStopped = 130, // a signal, a line `q` or `quit`, the end of input under --follow-stdin
};
// The status a library's answer ends a command with.
int ExitStatusOf(const absl::Status& status);

// Whether the command was asked to stop: by SIGINT or SIGTERM and, where it was started with
// --follow-stdin, by a line `q` or `quit` or the end of its standard input. It never blocks, so a
// command asks before every piece of long work.
bool StopRequested();

// A command line a command does not take. main prints the message under the command's synopsis.
struct UsageError {
  std::string message;
};

// cut SOURCE.mp4 OUT.mp4 RANGES.txt [--idr-only] [--no-end-of-sequence]
int Cut(const std::vector<std::string>& arguments);

} // namespace hm::shifts_tool
