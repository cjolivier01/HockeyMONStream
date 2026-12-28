#pragma once

#include <array>
#include <memory>
#include <optional>
#include <string_view>

#include "hstream/src/libs/gpu/Image.h"
#include "hstream/src/libs/gpu/Runtime.h"
#include "hstream/src/libs/scoreboard/ReadingFields.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlacement.h"
#include "hstream/src/libs/scoreboard/ScoreboardTeams.h"
#include "yaml-cpp/yaml.h"

namespace hm::scoreboard {
enum class DisplayMode { kReal, kGenerated, kBoth, kNone };
struct ReadingSettings {
  DisplayMode display;
  std::string profile;
  // Readings published a second: rink.scoreboard.readings.per_second, 1 to kMaximumReadingsPerSecond.
  uint64_t per_second;
  bool log_readings; // Opt-in HSTREAM_SCOREBOARD_READING records on stdout.
  std::optional<Teams> teams; // Generated and Both displays only.
  std::string layout_key;
  std::optional<LayoutBox> alignment;
  // Load the profile selected for this playback. A generation restricts a hot
  // update to that pause. Graph reconstruction can recover the last selection.
  absl::StatusOr<bool> LoadEditorLayout(uint64_t generation = 0);
  // A later corner review can change the active fit before a seek rebuilds the cropper.
  absl::Status SaveEditorAlignment() const;
  absl::Status ReadAlignment(const YAML::Node& alignment_node);
  absl::StatusOr<std::unique_ptr<class Reader>> CreateReader() const;
  // rink.scoreboard.readings.record: the run keeps its readings as a timeline beside its archives, at most
  // record_max_bytes of them. The cropper is told only whether, so a decoded property has no bound. Last, so
  // that a list of the members above still initializes them.
  bool record_timeline{false};
  uint64_t record_max_bytes{0};
};
absl::StatusOr<Teams> ReadScoreboardTeams(const YAML::Node& teams);
// Refuses, by name, a rate that is not a whole number in that range, and, where a layout is in use, a
// configuration that still carries the key of the interval this rate replaced: it is not read as an alias.
absl::StatusOr<ReadingSettings> ResolveReadingSettings(const YAML::Node& config);

// Reads the board on a schedule of its own and publishes on another. One frame can show a value the board never
// held, so ReadingFilter decides what is published from the reads around it.
// - A frame is read when the filter asks for it: every 100 ms, and every frame while the game clock is in its last
//   minute. A read gives the filter what each field read, the offset the kernel applied to the game clock's cells
//   and whether it found the clock's lamps there. What is read does not depend on per_second.
// - An observation is due at the first frame after a reset and then at the first frame at or after each multiple
//   of 1 s / per_second from there, in whole nanoseconds rounded down: at every frame that comes at least that
//   step after the frame before it. That is every frame of a recording with exact frame times where per_second
//   is at least its frame rate; docs/scoreboard-readings.md, "When it reads", has the frames that the rounded
//   times of a container pass by. It holds what the filter gives at that frame, with that frame's time. When
//   log_readings is enabled, it also writes one HSTREAM_SCOREBOARD_READING record to stdout. A due frame is not
//   read for being due, so every rate publishes the same value at a frame they share.
// - After a reset the first frame publishes what it read. A change of corners, orientation or source size and a
//   time that goes back reset the reader.
class Reader {
 public:
  static absl::StatusOr<std::unique_ptr<Reader>> Create(
      std::string_view profile,
      uint64_t per_second,
      bool log_readings);
  ~Reader();
  // Forgets the reads, the last observation and the schedule.
  void Reset();
  // End this stream and release its device workspace. The next stream may use another GPU.
  absl::Status Stop();
  // The observation of the last due frame, until the next Observe or Reset. Null before the first.
  const Observation* latest() const;
  // Frames read since the reader was made, for tests and measurements.
  uint64_t reads() const;
  // Observations made since the reader was made. A caller that keeps each one compares this around Observe.
  uint64_t published() const;
  // The source belongs to the caller. A frame that was read leaves nothing pending on the stream.
  absl::Status Observe(
      const gpu::Image& image,
      const std::array<std::array<float, 2>, 4>& polygon,
      Orientation flip,
      uint64_t game_time_ns,
      cudaStream_t stream);
  // With a publication receiver, return the observation made by this frame, or
  // nullptr when none was due. Its lifetime is the same as latest().
  absl::Status Observe(
      const gpu::Image& image,
      const std::array<std::array<float, 2>, 4>& polygon,
      Orientation flip,
      uint64_t game_time_ns,
      cudaStream_t stream,
      const Observation** published);

 private:
  struct Impl;
  explicit Reader(std::unique_ptr<Impl> impl);
  // Reads the board of this frame and gives the filter what it read.
  absl::Status Read(const gpu::Image& image, uint64_t game_time_ns, cudaStream_t stream);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::scoreboard
