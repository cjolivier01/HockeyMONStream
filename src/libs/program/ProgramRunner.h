#pragma once

#include "absl/status/statusor.h"

namespace hm::program {
// The ROCm CLI has two Program runners: the default one, and the shared graph
// (`StreamingProgram`), which the standard CLI otherwise selects only for a run
// that records telemetry, whose stitched output is rotated after stitching, or
// whose scoreboard has no saved corners. This variable asks one launch for a
// runner, so that the desktop, which starts the CLI beside it with its own
// arguments, and the lifecycle suite can be run against either without another
// build.
inline constexpr char kProgramRunnerVariable[] = "HSTREAM_AMD_PROGRAM_RUNNER";

// Whether `value`, the variable's text, asks for the shared graph. `streaming`
// asks for it. `default`, an empty text and a variable that is not set (null)
// ask for nothing: the build and the run decide as they do without it. Any
// other text is refused, so a misspelled request cannot pass for a run of the
// runner it did not select.
absl::StatusOr<bool> StreamingRunnerRequested(const char* value);
} // namespace hm::program
