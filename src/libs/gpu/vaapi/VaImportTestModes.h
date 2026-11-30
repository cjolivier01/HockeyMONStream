#pragma once

#include <cstdlib>
#include <iostream>
#include <string>
#include <type_traits>

#include "hstream/src/libs/gpu/vaapi/VaHipFrame.h"

// For the hardware tests that import VA surfaces.
namespace hm::gpu::va_import_testing {
inline constexpr char kModeVariable[] = "HSTREAM_TEST_VA_IMPORT";

// Runs a test's whole body once under each way of importing, each time from
// nothing: a body that leaves a use or a kept import behind fails here, and so
// does the change to the next mode. A body may take the mode it runs under.
//
// A process started with HSTREAM_TEST_VA_IMPORT set runs the one mode it names.
// That is a test's own child process, which inherits the mode its parent is
// running, or a run made to repeat one failure.
template <typename Body>
int UnderEachMode(Body&& body) {
  const char* only = std::getenv(kModeVariable);
  const std::string chosen = only ? only : "";
  unsigned ran = 0;
  for (const auto mode : kVaImportModes) {
    const std::string name(VaImportModeName(mode));
    if (only && name != chosen)
      continue;
    if (const auto set = SetVaImportMode(mode); !set.ok()) {
      std::cerr << name << ": " << set << std::endl;
      return 1;
    }
    if (!only)
      setenv(kModeVariable, name.c_str(), 1);
    std::cerr << "VA import: " << name << std::endl;
    int result;
    if constexpr (std::is_invocable_v<Body&, VaImportMode>)
      result = body(mode);
    else
      result = body();
    if (!only)
      unsetenv(kModeVariable);
    if (result != 0)
      return result;
    const auto counts = VaImportCountsNow();
    if (counts.kept != 0 || counts.uses != 0) {
      std::cerr << name << ": the test left " << counts.kept << " kept imports and " << counts.uses << " uses"
                << std::endl;
      return 1;
    }
    ++ran;
  }
  if (!ran) {
    std::cerr << kModeVariable << " names no import mode: " << chosen << std::endl;
    return 1;
  }
  return 0;
}
} // namespace hm::gpu::va_import_testing
