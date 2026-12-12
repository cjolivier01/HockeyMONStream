#pragma once

#include <yaml-cpp/yaml.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

namespace hm::recording {

enum class ReplayMode { kOff, kDetections, kTracks };

struct ReplaySelection {
  ReplayMode mode;
  std::string database;
  std::string run_id;
};

// All defaults come from the resolved baseline. A selected recording is never
// replaced with a different recording or live inference on an error.
absl::StatusOr<ReplaySelection> ReadReplaySelection(const YAML::Node& configuration);

// Cheap file identities for immutable recorded inputs; no video bytes are read.
absl::StatusOr<YAML::Node> SnapshotReplaySources(const YAML::Node& configuration, const std::filesystem::path& game);

struct ReplayRequest {
  ReplaySelection selection;
  std::filesystem::path game;
  std::string game_id;
  YAML::Node configuration;
  uint64_t start_ns;
  std::optional<uint64_t> end_ns;
};

struct ReplayObject {
  float left, top, width, height, score;
  int class_id;
  uint64_t id;
};

struct ReplaySample {
  uint64_t sample_id;
  bool inferred;
  std::vector<ReplayObject> detections;
  std::vector<ReplayObject> tracks;
};

// One read transaction pins the selected completed run. Two replacement
// elements share this reader; only bounded, indexed metadata is read per frame.
// No model, video decoder, GPU allocation or video readback belongs here.
class TelemetryReplay {
 public:
  static absl::StatusOr<std::shared_ptr<TelemetryReplay>> Open(const ReplayRequest& request);
  ~TelemetryReplay();
  absl::Status LimitEnd(uint64_t source_end_ns);
  absl::Status ConfigureClock(int fps_n, int fps_d, uint32_t width, uint32_t height);
  std::optional<uint64_t> end_time_ns() const;
  // First rebased frame PTS outside the requested range, after ConfigureClock.
  std::optional<uint64_t> end_pts_ns() const;
  absl::StatusOr<ReplaySample> Read(uint64_t pts_ns);
  const std::string& run_id() const;
  const std::string& mask_sha256() const;
  const std::string& output_generation() const;
  int component_id() const;
  uint64_t detector_origin_ns() const;
  uint64_t detector_interval() const;
  YAML::Node detector_configuration() const;
  const std::vector<std::string>& labels() const;
  ReplayMode mode() const;

 private:
  struct Impl;
  explicit TelemetryReplay(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};
} // namespace hm::recording
