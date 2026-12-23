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
absl::StatusOr<ReadingSettings> ResolveReadingSettings(const YAML::Node& config);

// Reads the board more often than it publishes. One frame can show a value the board never held, so
// ReadingFilter decides what is published from the reads around it.
// - A frame is read when the filter asks for it, every 100 ms and every frame while the game clock is in its last
//   minute, or when an observation is due. A read gives the filter what each field read, the offset the kernel
//   applied to the game clock's cells and whether it found the clock's lamps there.
// - An observation is due at the first frame after a reset and then at the first frame at or after each multiple
//   of sample_ms from there. It holds what the filter gives at that frame, with that frame's time, and goes to
//   stdout as one HSTREAM_SCOREBOARD_READING record.
// - After a reset the first frame publishes what it read. A change of corners, orientation or source size and a
//   time that goes back reset the reader.
class Reader {
 public:
  static absl::StatusOr<std::unique_ptr<Reader>> Create(std::string_view profile, uint64_t sample_ms);
  ~Reader();
  // Forgets the reads, the last observation and the schedule.
  void Reset();
  // The observation of the last due frame, until the next Observe or Reset. Null before the first.
  const Observation* latest() const;
  // Frames read since the reader was made, for tests and measurements.
  uint64_t reads() const;
  // The source belongs to the caller. A frame that was read leaves nothing pending on the stream.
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
