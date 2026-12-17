#pragma once

#include "absl/status/status.h"

namespace hm::program {
// Resolve the converter and videoprep factories from this executable's build.
absl::Status LoadAmdGraphPlugins();
} // namespace hm::program
