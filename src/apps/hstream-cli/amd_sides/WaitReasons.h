#pragma once

#include <glib.h>

// Why the waits of one AMD source stand still, and the clock such a wait is measured on.
//
// The application tells the sources' seam four things that mean "nothing can come out now, and that is
// no stall": its pipeline is paused (set_uri_playlist_waits_paused), a stage calibrates or waits for its
// operator's selection (the two phases, each nested by a depth), and the process is about to be stopped
// by its desktop (set_uri_playlist_process_paused). NVIDIA's playlists measure their stall budgets on a
// clock that stands while any of these holds. This is the same rule for AMD's source, kept beside what
// the side keeps of a bin: a set of the four reasons, "suspended" while any is set, and a clock that
// stands while it is suspended.
//
// Only the first reason stops the clock and only the last restarts it: reasons that overlap neither
// count the same time twice nor cut each other short.
//
// The object reads no clock. Every change and every reading is given the time it happens at, a monotonic
// time in microseconds that is never earlier than the one given before; whoever guards the object with
// a lock reads the time under that lock.
// docs/gpu-backend-one-application-plan.md, unit 27.
namespace hm::application::amd {

class WaitReasons {
 public:
  enum Reason : guint {
    // The application paused the source's pipeline.
    kPipelinePause = 1u << 0,
    // A stage is in a calibration phase.
    kCalibration = 1u << 1,
    // A stage waits for its operator's selection.
    kOperatorSelection = 1u << 2,
    // The process is paused: its desktop may stop every thread of it.
    kProcessPause = 1u << 3,
  };

  // Each of the four says one reason set or cleared, and returns whether "suspended" changed with it.
  // A pause that is said twice is one pause, and a resume without a pause is nothing.
  bool PausePipeline(bool paused, gint64 now_us);
  bool PauseProcess(bool paused, gint64 now_us);
  // A phase begins (`active`) or ends. Phases nest: the reason holds until the phase that began first
  // has ended. An end without a beginning is nothing.
  bool CalibrationPhase(bool active, gint64 now_us);
  bool OperatorSelectionPhase(bool active, gint64 now_us);

  bool Suspended() const {
    return reasons_ != 0;
  }
  // The reasons that hold, as a set of the bits above.
  guint Reasons() const {
    return reasons_;
  }

  // The time on the waits' clock: `now_us` less every microsecond the waits were suspended for. It stands
  // while they are suspended. A wait that is given a budget takes this time when it begins and has run
  // out when this time has advanced by the budget.
  gint64 Time(gint64 now_us) const;

  // How long ago the last calibration phase ended: 0 while one is active, G_MAXINT64 where none has
  // begun, never less than 0. What uri_playlist_calibration_idle_time_us answers.
  gint64 CalibrationIdle(gint64 now_us) const;

 private:
  bool Set(Reason reason, bool held, gint64 now_us);

  guint reasons_ = 0;
  // When the waits were last suspended, and every microsecond they were suspended for before that.
  gint64 suspended_at_us_ = 0, suspended_us_ = 0;
  guint calibration_depth_ = 0, selection_depth_ = 0;
  bool calibrated_ = false;
  gint64 calibration_finished_us_ = 0;
};

} // namespace hm::application::amd
