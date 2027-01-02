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
// application's set on AMD is the launch's input: a command is handed to the application when its line has
// ended (hm::application::TakeCommandByte, Startup.cpp). So a line that gives the stitcher an epoch is kept
// there, whole, while such a frame is on its way, and handed on when none is: the stitcher is given an
// epoch only once no frame has its mask still to read, which is the AMD launcher's rule
// (program/StreamingProgram.cpp, admit_rotation), and the command's acknowledgment waits with it, as the
// launcher's does.
//
// What a kept line means for the input. The lines behind it wait with it, in their order: nothing is
// reordered or dropped. The application's poll asks for a byte at every tick of its timer, with new input
// or without (PipelineApp.cpp, event_thread_func), so a kept line is asked about again at every tick. A
// stop by signal is no command and is not kept. The wait has the run's deadline for an operation
// (`runtime.amd.operation_timeout_ms`), on the wall's clock, since what would end a pause stands behind
// the kept line: behind it the line is handed on as without the gate, with one line that says so.
// docs/gpu-backend-one-application-plan.md, unit 30p.
namespace hm::application::amd::epoch {

// Whether a line of the launch's input, as the application reads it, holds a command that gives the
// stitcher an epoch. `line` is the input's line with or without its end.
//
// The application reads a line's bytes as keys until an `@`, which begins a command that runs to the next
// line feed or carriage return; so one line of the input can hold several commands, and each is asked.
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
// refused there. The third form refuses every text property (inspector_property_editable). A line that is
// kept and then refused is refused a little later and is otherwise as it was; a form this does not read is
// handed on as without the gate, which is the behaviour before it and never a command lost or changed.
bool GivesTheStitcherAnEpoch(std::string_view line);

// What the run says of an epoch's command that stands first in its input.
struct Answer {
  // A frame is on its way that still has its rink mask to read from the game, or can be: the command waits.
  bool unread = false;
  // The longest it waits, in microseconds (`runtime.amd.operation_timeout_ms`); 0 where the run says none,
  // and a command is then not kept.
  int64_t operation_us = 0;
};

// The run's answer: the watch at its stitcher's (turned::OfTheRun, Unread), or, for a graph with a stitcher
// and a mask's reader that has not taken its first event and so has no watch yet, that its first frame has
// not read. Nothing to wait for where no graph has a stitcher. Asked on the application's main thread.
// (Sources.cpp: the sources' side knows the graph before its first event.)
Answer AskTheRun();

// The gate itself: what the input's seam asks of each line that has ended, before it hands its first byte
// on. Not synchronized: the application's main thread alone asks it.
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

  // Whether the line that stands first in the input is handed on now. A line that gives the stitcher no
  // epoch always is. One that does is kept while the run answers that a frame is unread, from the first
  // time it is asked about until the run's deadline has passed; it is then handed on with `say`'s line.
  // Asked again for a kept line at every poll; a line that was handed on is not asked about again.
  bool HandsOn(std::string_view line);

  // The line the gate says where the deadline hands an epoch on, `waited_ms` being how long it was kept.
  static std::string HandedOnAtTheDeadline(int64_t waited_ms);

 private:
  Run run_;
  // The line that is kept has been since this time; nothing is kept where `kept_` is false.
  bool kept_ = false;
  int64_t since_us_ = 0;
};

} // namespace hm::application::amd::epoch
