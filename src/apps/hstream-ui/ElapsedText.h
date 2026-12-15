#pragma once

#include <QtCore/QString>

namespace hm::ui {

// How long a finished step took, as the workflow graph and the stitching
// calibration dialog print it: tenths of a second below a minute ("7.2 s"),
// whole seconds below an hour ("3m 08s"), whole minutes after that ("1h 02m").
// Each range rounds to its own unit, so 59.96 s reads "1m 00s" and never
// "60.0 s". A negative time has no text.
//
// HockeyMONWeb's `stream-elapsed.js` prints the same text for the same
// milliseconds; change the two together.
inline QString elapsed_text(qint64 milliseconds) {
  if (milliseconds < 0)
    return {};
  const qint64 tenths = (milliseconds + 50) / 100;
  if (tenths < 600)
    return QString("%1.%2 s").arg(tenths / 10).arg(tenths % 10);
  const qint64 seconds = (milliseconds + 500) / 1000;
  if (seconds < 3600)
    return QString("%1m %2s").arg(seconds / 60).arg(seconds % 60, 2, 10, QChar('0'));
  const qint64 minutes = (milliseconds + 30000) / 60000;
  return QString("%1h %2m").arg(minutes / 60).arg(minutes % 60, 2, 10, QChar('0'));
}

} // namespace hm::ui
