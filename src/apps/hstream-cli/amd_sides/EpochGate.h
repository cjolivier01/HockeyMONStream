#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

// The gate an epoch's command waits at, on AMD.
//
// The desktop's Rotation control turns the stitched output of a running Play through the stitcher's
// property `stitched-output-epoch`, which the application sets where its command names it and asks no side
// first (PipelineApp.cpp, set_element_property_runtime and set_element_properties_runtime). Given an epoch
// of another output, the stitcher's worker makes that output's rink mask at its next pair and publishes it
// as the game's saved one; a frame that still has its own output's mask to read from the game then finds
// another's, and the run ends (TurnedOutput.h, Unread). The worker reads its epoch with no lock, so nothing
// that learns of an epoch where it is set can keep it from the next pair. What stands before the
// application's set on AMD is the launch's input: the application is handed its input a byte at a time
// (hm::application::TakeCommandByte, Startup.cpp), and it acts on a command when it reads the command's end.
// So the end of a command that gives the stitcher an epoch is kept there while such a frame is on its way,
// and handed on when none is: a command gives the stitcher an epoch only once no frame has its mask still to
// read, which is the AMD launcher's rule (program/StreamingProgram.cpp, admit_rotation), and the command's
// acknowledgment waits with it, as the launcher's does. Two things give the stitcher an epoch all the same:
// a command whose wait has run to its deadline (below), and the application itself, which sets the property
// in two places that are no command and pass no gate: where it gives a recorded epoch back to a pipeline it
// makes again (reapply_runtime_properties; AskTheRun, below) and where it gives the corners chosen on a
// turned output as that epoch's own (give_stitcher_scoreboard_corners).
//
// What a kept end means for the input. The application has the command's text and not its end, so it has
// no command yet; what stands behind that end waits with it, in its order: nothing is reordered or dropped.
// The application's poll asks for a byte at every tick of its timer, with new input or without
// (PipelineApp.cpp, event_thread_func), so a kept end is asked about again at every tick. A stop by signal
// is no command and is not kept. The wait has the run's deadline for an operation
// (`runtime.amd.operation_timeout_ms`), on the wall's clock, since what would end a pause stands behind
// the kept end: behind it the end is handed on as without the gate, with one line that says so.
// docs/gpu-backend-one-application-plan.md, unit 30p.
namespace hm::application::amd::epoch {

// The application's reading of its input, as far as it has been handed on.
//
// The application reads its input a byte at a time (PipelineApp.cpp, event_thread_func and
// read_runtime_command_line). Outside a command a byte is a key, and an `@` begins a command. A command runs
// to the next line feed or carriage return, where the application acts on it, and is dropped where it would
// be longer than 4,096 bytes: what follows is read as keys again. So a command the application ends is what
// stands between an `@` and the first line feed or carriage return behind it, 4,096 bytes at most, and the
// seam cannot know which `@` it was: a key can take the byte behind it for its own (the sample's tiled
// display does), and a command that was dropped for its length leaves the application among keys in the
// middle of a line. So every `@` that was handed on since the last line's end is asked as a command's
// beginning, which is the application's reading or more than it.
//
// The input is handed on in pieces that need not end where a command does: a line longer than any command
// is cut without its end (TakeCommandByte), and a command can end at a carriage return in the middle of a
// piece. So this goes by the bytes and not by the pieces.
class Reading {
 public:
  // Whether a command that gives the stitcher an epoch ends if the application is handed a line feed or a
  // carriage return next: one of the `@` it was handed since the last line's end begins such a command.
  bool AnEpochsCommandEndsNext() const;
  // `byte` is handed on.
  void HandedOn(char byte);

 private:
  // What was handed on since the last line's end: the last bytes of it, an `@` and a command's length.
  std::string since_the_end_;
};

// Whether a text of the launch's input, read from outside a command, holds a command that gives the
// stitcher an epoch: whether the application, handed `text` a byte at a time, would end one. `text` is one
// line or several, and its last line is asked with or without its end.
//
// A command gives the stitcher an epoch in one of three forms, read as the application's handler parses
// them (PipelineApp.cpp, parse_runtime_set_property, parse_runtime_set_properties, parse_inspector_command):
//   set-property ELEMENT PROPERTY=VALUE
//   set-properties ELEMENT PROPERTY=VALUE;ELEMENT PROPERTY=VALUE;...     (any of its assignments)
//   inspect-set-property REQUEST STAGE GENERATION INSTANCE PATH PROPERTY VALUE     (the last three in base64)
// where the element is the stitcher's (`hmstitcher0`; the third form names its element by a path in the
// graph, which is not asked) and the property is the epoch's in a spelling GObject finds it by
// (`stitched-output-epoch`, with `_` for any `-`).
//
// That is more than sets an epoch today, on purpose. The two text forms pass the application's list of
// live properties, which compares names exactly (RuntimePropertyAllowlist.h): an underscore spelling is
// refused there. The third form refuses every text property (inspector_property_editable). A command whose
// end is kept and that is then refused is refused a little later and is otherwise as it was; a form this does
// not read is handed on as without the gate, which is the behaviour before it and never a command lost or changed.
bool GivesTheStitcherAnEpoch(std::string_view text);

// What the run says of an epoch's command that stands first in its input.
struct Answer {
  // A frame is on its way that still has its rink mask to read from the game, or can be: the command waits.
  bool unread = false;
  // The longest it waits, in microseconds (`runtime.amd.operation_timeout_ms`); 0 where the run says none,
  // and a command is then not kept.
  int64_t operation_us = 0;
};

// The run's answer.
//
// For a graph that still calibrates: that a frame is unread, whatever has left that graph's reader. The
// application gives what a command set back to a pipeline it makes again (PipelineApp.cpp,
// reapply_runtime_properties), behind no gate and beside that pipeline's first pair, and on AMD the one
// pipeline it makes again is a calibration's. So an epoch is not set in a graph that calibrates while its
// wait lasts: the wait goes on across the remake, until the graph that plays has handed its first frame
// past its reader. Which graph calibrates is the record its sources began it with (CalibrationRecord.h):
// one that prepares a calibration and is retired for it does for as long as it is there; one that
// calibrates and is kept does until its stitcher has handed on its first output, which comes when the
// calibration is complete. The wait keeps its deadline there: an epoch whose deadline passes while its
// graph calibrates is set as its command names it, and the application gives it back to the graph it makes
// again.
//
// For any other graph: the watch at its stitcher's (turned::OfTheRun, Unread), or, for a graph with a
// stitcher and a mask's reader that has not taken its first event and so has no watch yet, that its first
// frame has not read. Nothing to wait for where no graph has a stitcher. Asked on the application's main
// thread. (Sources.cpp: the sources' side knows the graph before its first event.)
Answer AskTheRun();

// The gate itself: what the input's seam asks of each byte before it hands it on. Not synchronized: the
// application's main thread alone asks it.
class Gate {
 public:
  // What the gate asks and says. `ask` is AskTheRun, `now_us` a monotonic clock in microseconds, and `say`
  // takes one line without its end.
  struct Run {
    std::function<Answer()> ask;
    std::function<int64_t()> now_us;
    std::function<void(const std::string&)> say;
  };
  explicit Gate(Run run);

  // Whether `byte`, the next of the launch's input, is handed on now. Every byte is but one: a line feed or
  // a carriage return that ends a command that gives the stitcher an epoch (Reading) is kept while the run
  // answers that a frame is unread, from the first time it is asked about until the run's deadline has
  // passed; it is then handed on with `say`'s line. Asked again for a kept byte at every poll, and for the
  // byte behind one that was handed on: each byte is asked about until it is handed on, and not again.
  bool HandsOn(char byte);

  // The line the gate says where the deadline hands an epoch on, `waited_ms` being how long it was kept.
  static std::string HandedOnAtTheDeadline(int64_t waited_ms);

 private:
  Run run_;
  // What the application has been handed.
  Reading reading_;
  // The end that is kept has been since this time; nothing is kept where `kept_` is false.
  bool kept_ = false;
  int64_t since_us_ = 0;
};

} // namespace hm::application::amd::epoch
