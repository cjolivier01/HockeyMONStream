#include "hstream/src/libs/program/ProgramRunner.h"

#include <string>
#include <string_view>

namespace hm::program {
absl::StatusOr<bool> StreamingRunnerRequested(const char* value) {
  const std::string_view text = value ? value : "";
  if (text.empty() || text == "default")
    return false;
  if (text == "streaming")
    return true;
  return absl::InvalidArgumentError(std::string(kProgramRunnerVariable) + " is default or streaming");
}
} // namespace hm::program
