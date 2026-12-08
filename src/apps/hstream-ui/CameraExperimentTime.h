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

} // namespace hm::ui
