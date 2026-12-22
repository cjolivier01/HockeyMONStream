#pragma once

#include <array>
#include <memory>
#include <string_view>

#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "yaml-cpp/yaml.h"

namespace hm::scoreboard {
enum class DisplayMode { kReal, kGenerated, kBoth, kNone };
struct ReadingSettings {
  DisplayMode display;
  std::string profile;
  uint64_t sample_ms;
};
absl::StatusOr<ReadingSettings> ResolveReadingSettings(const YAML::Node& scoreboard);

class Reader {
 public:
  static absl::StatusOr<std::unique_ptr<Reader>> Create(std::string_view profile, uint64_t sample_ms);
  ~Reader();
  void Reset();
  const Observation* latest() const;
  // The source belongs to the caller. A sampled observation is complete on return.
  absl::Status Observe(
      const gpu::Image& image,
      const std::array<std::array<float, 2>, 4>& polygon,
      Orientation flip,
      uint64_t game_time_ns,
      cudaStream_t stream);

 private:
  struct Impl;
  explicit Reader(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::scoreboard
