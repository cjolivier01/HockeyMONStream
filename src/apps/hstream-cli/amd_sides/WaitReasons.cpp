// Why the waits of one AMD source stand still, and the clock they are measured on (WaitReasons.h).
// docs/gpu-backend-one-application-plan.md, unit 27.
#include "src/apps/hstream-cli/amd_sides/WaitReasons.h"

#include <algorithm>

namespace hm::application::amd {

bool WaitReasons::Set(Reason reason, bool held, gint64 now_us) {
  const bool was = Suspended();
  reasons_ = held ? (reasons_ | reason) : (reasons_ & ~static_cast<guint>(reason));
  if (Suspended() == was)
    return false;
  if (was)
    suspended_us_ += now_us - suspended_at_us_;
  else
    suspended_at_us_ = now_us;
  return true;
}

bool WaitReasons::PausePipeline(bool paused, gint64 now_us) {
  return Set(kPipelinePause, paused, now_us);
}

bool WaitReasons::PauseProcess(bool paused, gint64 now_us) {
  return Set(kProcessPause, paused, now_us);
}

bool WaitReasons::CalibrationPhase(bool active, gint64 now_us) {
  if (active) {
    ++calibration_depth_;
    calibrated_ = true;
  } else if (calibration_depth_ && --calibration_depth_ == 0) {
    calibration_finished_us_ = now_us;
  }
  return Set(kCalibration, calibration_depth_ > 0, now_us);
}

bool WaitReasons::OperatorSelectionPhase(bool active, gint64 now_us) {
  if (active)
    ++selection_depth_;
  else if (selection_depth_)
    --selection_depth_;
  return Set(kOperatorSelection, selection_depth_ > 0, now_us);
}

gint64 WaitReasons::Time(gint64 now_us) const {
  return (Suspended() ? suspended_at_us_ : now_us) - suspended_us_;
}

gint64 WaitReasons::CalibrationIdle(gint64 now_us) const {
  if (!calibrated_)
    return G_MAXINT64;
  if (calibration_depth_)
    return 0;
  return std::max<gint64>(0, now_us - calibration_finished_us_);
}

} // namespace hm::application::amd
