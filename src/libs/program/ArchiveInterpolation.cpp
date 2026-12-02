#include "hstream/src/libs/program/ArchiveInterpolation.h"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <utility>

namespace hm::program {
std::optional<ArchiveInterpolation> ParseArchiveInterpolation(const std::string& value) {
  const auto content = [](unsigned char c) { return !std::isspace(c); };
  const auto begin = std::find_if(value.begin(), value.end(), content);
  if (begin == value.end())
    return std::nullopt;
  std::string name(begin, std::find_if(value.rbegin(), value.rend(), content).base());
  for (char& c : name)
    c = c == '-' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  using Method = ArchiveInterpolation;
  static constexpr std::pair<std::string_view, Method> names[] = {
      {"nearest", Method::kNearest}, {"0", Method::kNearest},       {"bilinear", Method::kBilinear},
      {"1", Method::kBilinear},      {"cubic", Method::kCubic},     {"bicubic", Method::kCubic},
      {"algo1", Method::kCubic},     {"algo_1", Method::kCubic},    {"2", Method::kCubic},
      {"super", Method::kSuper},     {"algo2", Method::kSuper},     {"algo_2", Method::kSuper},
      {"3", Method::kSuper},         {"lanczos", Method::kLanczos}, {"algo3", Method::kLanczos},
      {"algo_3", Method::kLanczos},  {"4", Method::kLanczos},       {"nicest", Method::kNicest},
      {"algo4", Method::kNicest},    {"algo_4", Method::kNicest},   {"5", Method::kNicest},
      {"default", Method::kDefault}, {"6", Method::kDefault},
  };
  for (const auto& [alias, method] : names)
    if (name == alias)
      return method;
  return std::nullopt;
}
} // namespace hm::program

namespace hm {
std::optional<int> interpolation_method_from_string(const std::string& value) {
  const auto method = program::ParseArchiveInterpolation(value);
  if (!method)
    return std::nullopt;
  return static_cast<int>(*method);
}
} // namespace hm
