#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>

#include <chrono>
#include <functional>
#include <utility>

#include "hstream/src/libs/common/StepTiming.h"

// What a calibration dialog spends on its own work, as HSTREAM_TIMING records
// with scope=dialog (docs/calibration-wall-time.md). Whoever owns the run log
// sets the sink. A dialog can work before anyone has had the chance, as the
// leveling dialog does while it is constructed, so records wait here until a
// sink arrives. Without one nothing is printed.
class CalibrationDialogTiming {
 public:
  using Clock = std::chrono::steady_clock;
  using Sink = std::function<void(const QString&)>;

  void setSink(Sink sink) {
    sink_ = std::move(sink);
    if (!sink_)
      return;
    for (const QString& record : std::exchange(waiting_, {}))
      sink_(record);
  }

  // The step ran from `started` until now.
  void report(const char* step, Clock::time_point started, const QString& detail = {}) {
    const QString record =
        QString::fromStdString(hm::StepTimingRecord("dialog", step, Clock::now() - started, detail.toStdString()));
    if (sink_)
      sink_(record);
    else
      waiting_.push_back(record);
  }

 private:
  Sink sink_;
  QStringList waiting_;
};
