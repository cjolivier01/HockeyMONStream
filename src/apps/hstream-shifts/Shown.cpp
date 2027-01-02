// What `list` and `correct` read of the baseline, said for the command where a key is missing: the read itself
// is the library's (ShiftShown.h).
#include "src/apps/hstream-shifts/Shown.h"

#include <iostream>

namespace hm::shifts_tool {

std::optional<ShiftSettings> ReadShiftSettings(const std::string& command, bool writes) {
  const auto settings = shifts::ReadShiftSettings(writes);
  if (!settings.ok()) {
    std::cerr << "hstream-shifts " + command + ": " + std::string(settings.status().message()) + "\n";
    return std::nullopt;
  }
  return *settings;
}

} // namespace hm::shifts_tool
