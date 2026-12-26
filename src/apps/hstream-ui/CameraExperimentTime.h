#pragma once

#include <QtCore/QString>

#include <cstdint>

namespace hm::ui {

inline QString format_camera_experiment_video_time(std::uint64_t nanoseconds) {
  const std::uint64_t hundredths = nanoseconds / 10000000ULL + (nanoseconds % 10000000ULL >= 5000000ULL);
  const std::uint64_t total_seconds = hundredths / 100;
  const std::uint64_t total_minutes = total_seconds / 60;
  const auto pad = [](std::uint64_t value) {
    return QString::number(static_cast<qulonglong>(value)).rightJustified(2, QLatin1Char('0'));
  };
  const QString seconds = pad(total_seconds % 60) + "." + pad(hundredths % 100);
  const std::uint64_t hours = total_minutes / 60;
  return hours ? pad(hours) + ":" + pad(total_minutes % 60) + ":" + seconds : pad(total_minutes) + ":" + seconds;
}

// The Program rectangle of a frame as its label prints it: "(left, top) width×height", one
// decimal each. The edges are single-precision; the size is their difference taken in double
// precision, where it is exact, and rounded once. Subtracting in single precision rounds the
// difference before the print rounds it again, and then about one frame in a thousand prints a
// tenth away from what the browser prints for the same edges.
inline QString format_camera_experiment_program_box(float left, float top, float right, float bottom) {
  return QString("(%1, %2) %3×%4")
      .arg(left, 0, 'f', 1)
      .arg(top, 0, 'f', 1)
      .arg(static_cast<double>(right) - static_cast<double>(left), 0, 'f', 1)
      .arg(static_cast<double>(bottom) - static_cast<double>(top), 0, 'f', 1);
}

} // namespace hm::ui
