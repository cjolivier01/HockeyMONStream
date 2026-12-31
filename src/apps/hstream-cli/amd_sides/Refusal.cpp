#include "src/apps/hstream-cli/amd_sides/Refusal.h"

#include <cstdio>

namespace hm::application::amd {
std::string UnsupportedText(const char* function, const char* what) {
  return std::string("The AMD application does not yet support ") + what + " (" + function + ")";
}

absl::Status Unsupported(const char* function, const char* what) {
  return absl::UnimplementedError(UnsupportedText(function, what));
}

void SayUnsupported(const char* function, const char* what) {
  const std::string line = UnsupportedText(function, what) + "\n";
  std::fputs(line.c_str(), stderr);
}

std::string NotTakenText(const char* function, const char* what, const char* write) {
  return std::string("The AMD application does not take ") + what + ": " + write + " (" + function + ")";
}

void SayNotTaken(const char* function, const char* what, const char* write) {
  const std::string line = NotTakenText(function, what, write) + "\n";
  std::fputs(line.c_str(), stderr);
}
} // namespace hm::application::amd
