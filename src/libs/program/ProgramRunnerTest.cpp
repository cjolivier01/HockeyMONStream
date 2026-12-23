#include "hstream/src/libs/program/ProgramRunner.h"

#include <iostream>
#include <string>

namespace {
int failures = 0;
void Check(bool ok, const std::string& what) {
  if (!ok) {
    std::cerr << "FAILED: " << what << '\n';
    ++failures;
  }
}
} // namespace

int main() {
  using hm::program::StreamingRunnerRequested;
  // Without a request the build and the run decide.
  for (const char* value : {static_cast<const char*>(nullptr), "", "default"}) {
    const auto requested = StreamingRunnerRequested(value);
    Check(
        requested.ok() && !*requested, std::string("No request must select no runner: ") + (value ? value : "(unset)"));
  }
  const auto streaming = StreamingRunnerRequested("streaming");
  Check(streaming.ok() && *streaming, "streaming must ask for the shared graph");
  // A request that is neither word is refused by the variable's name, whatever it resembles.
  for (const char* value :
       {"Streaming", "streaming ", " streaming", "1", "0", "true", "legacy", "shared", "defaults"}) {
    const auto requested = StreamingRunnerRequested(value);
    Check(
        absl::IsInvalidArgument(requested.status()) &&
            requested.status().message().find(hm::program::kProgramRunnerVariable) != std::string_view::npos,
        std::string("An unknown runner must be refused by name: ") + value);
  }
  return failures ? 1 : 0;
}
