#pragma once

#include <optional>
#include <string>

namespace hm::program {
// The integers are part of the saved YAML/INI schema.
enum class ArchiveInterpolation { kNearest = 0, kBilinear, kCubic, kSuper, kLanczos, kNicest, kDefault };

std::optional<ArchiveInterpolation> ParseArchiveInterpolation(const std::string& value);
} // namespace hm::program

namespace hm {
// Existing native sink and configurator interface.
std::optional<int> interpolation_method_from_string(const std::string& value);
} // namespace hm
