#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "absl/status/statusor.h"
#include "hstream/src/libs/program/PreviewOverlayRuntime.h"

namespace hm::program {
// Owns a duplicate of the input descriptor without changing its flags. Call
// Service only between complete audio/video frame submissions, on the same
// thread as the outputs. No operation deadline may span a prepared SIGSTOP.
class ProgramRuntimeControl {
 public:
  struct Callbacks {
    // An archive-only graph may leave pause empty to reject the command without stopping.
    std::function<absl::Status(bool)> pause;
    std::function<absl::StatusOr<size_t>(bool)> mute;
    std::function<void(const std::string&)> emit;
    std::function<bool()> cancelled;
    // Callbacks own acknowledgment/validation of their application state.
    // A failed status retires playback. Rejected requests return OK after their
    // failure acknowledgment, without partially modifying the graph.
    std::function<absl::Status(uint64_t)> reset_progress;
    // Amount is a nonnegative run-relative position, or a signed relative jump.
    // Returns whether the run was moved. A request the run refuses, after
    // answering it, leaves the run where it was and returns false.
    std::function<absl::StatusOr<bool>(int64_t, bool, uint64_t)> seek;
    std::function<absl::Status(const std::string&, uint64_t)> preview;
    std::function<absl::Status(const pipeline_internal::PreviewOverlayCommand&)> overlays;
    // Explicit quit requests may drain completed frames. EOF/cancellation do
    // not invoke this callback and must not masquerade as an operator stop.
    std::function<void()> stop;
    // The three below are a runner's choice. Without one, its commands are
    // answered as this runner cannot take them, and nothing else happens.
    //
    // `@set-property` and `@set-properties`: the text after the command word,
    // and whether the command is the second, which holds several assignments.
    // The callback answers the command.
    std::function<absl::Status(const std::string&, bool)> properties;
    // `@set-player-drawing GENERATION LAYERS`: the layers the Program picture
    // is to draw, of the five the command knows. Returns whether the run has
    // something that draws them. This class answers the command.
    std::function<absl::StatusOr<bool>(uint32_t)> player_drawing;
    // An `@inspect-` line without its `@`. The callback answers it.
    std::function<absl::Status(const std::string&)> inspect;
    // A runner's choice too, answered the same way without it:
    // `@capture-preview-frame CHANNEL PATH`, one diagnostic picture of what a
    // preview channel shows, written to PATH, which is the rest of the line
    // and may hold spaces. The callback answers the command, in the NVIDIA
    // application's `runtime preview frame` records.
    std::function<absl::Status(const std::string&, const std::string&)> capture;
  };
  static absl::StatusOr<std::unique_ptr<ProgramRuntimeControl>> Create(
      int input_fd,
      size_t maximum_line_bytes,
      uint64_t cancellation_poll_ns,
      Callbacks callbacks);
  ~ProgramRuntimeControl();
  // Processes bounded pending input; while paused, waits for resume/cancel.
  // Malformed/stale commands report failure without changing runtime state.
  // EOF while paused cancels the run; ordinary EOF leaves playback running.
  // A seek that moved the run ends the call: the run looks at where the seek
  // put it, which may be the recording's end, before the next command is
  // taken. A seek the run refused does not: the commands queued behind it
  // are taken in the same call, as they would be without it.
  absl::Status Service();
  // What the run goes on doing while it is paused: called each time the wait
  // for a command has passed one poll period without one. An error ends the
  // wait, and is Service's.
  void SetPauseCapture(std::function<void(uint64_t)> capture) {
    capture_ = std::move(capture);
  }
  void SetBeforeResume(std::function<void(uint64_t)> callback) {
    before_resume_ = std::move(callback);
  }
  void SetIdle(std::function<absl::Status()> idle) {
    idle_ = std::move(idle);
  }

 private:
  ProgramRuntimeControl(int fd, size_t maximum, int poll_ms, Callbacks callbacks);
  absl::Status Command(const std::string& line);
  int fd_, poll_ms_;
  size_t maximum_;
  Callbacks callbacks_;
  std::function<absl::Status()> idle_;
  std::function<void(uint64_t)> capture_, before_resume_;
  std::string line_;
  uint64_t generation_{0};
  uint64_t seek_generation_{0};
  uint64_t drawing_generation_{0};
  bool paused_{false}, eof_{false}, dropping_{false}, sought_{false};
};
} // namespace hm::program
