#pragma once

#include "hstream/src/libs/playtracker_replay/ReplaySession.h"

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>
#include <QtCore/QtGlobal>
#include <memory>

// Words the desktop dialog and the browser's session both show. The first two name the views
// every experiment has before a trial exists; sync_stream_contract.py carries all three to the
// web service, which checks a recorded-only catalog's view by its name.
inline constexpr char kCameraExperimentRecordedView[] = "Recorded original";
inline constexpr char kCameraExperimentBaselineView[] = "Recomputed baseline";
inline constexpr char kCameraExperimentRinkMapMatches[] =
    "Reviewed map matches this recording. Edits create native and rink-aware views with identical camera overrides.";

// Why a reviewed rink map cannot be used, as the dialog and the browser's session both say it: the
// status's sentence without its code. The browser reads a session without a reason as a matching map,
// so a status that carries no sentence is named by its code.
inline std::string CameraExperimentRinkMapReason(const absl::Status& status) {
  return status.message().empty() ? absl::StatusCodeToString(status.code()) : std::string(status.message());
}

// Archived camera launch origin, shared by Qt and authenticated replay.
std::optional<qint64> CameraExperimentRecordingSourceOrigin(const hm::playtracker_replay::PrepareOptions& options);

// Full hstream-run-configuration-v1 text archived with the selected native run.
std::optional<std::string> CameraExperimentRecordingRunConfiguration(
    const hm::playtracker_replay::PrepareOptions& options);

// Resolve persisted aliases/null defaults with the production configuration
// semantics. Automatic grading requires every original chapter to be >=10 bit.
absl::Status ResolveExperimentStitchingSettings(
    const YAML::Node& config,
    bool automatic_high_bit_depth,
    hm::playtracker_replay::StitchingMedia* media,
    const YAML::Node& baseline = YAML::Node(),
    const YAML::Node& user = YAML::Node(),
    bool resolved_native_launch = false,
    std::optional<double> recorded_rotation = std::nullopt);

// Direct HockeyMON revisions are not native Hugin identities. They retain the
// selected/staged calibration fallback when no native generation was recorded.
bool ExperimentStitchingGenerationRequired(
    bool native_launch,
    bool sqlite_recording,
    bool archived,
    const std::string& output_generation);

// Encodes one local path without allowing a semicolon to split the playlist.
std::string ExperimentCameraUri(const std::string& path);

// Checks that selected artifacts reproduce the recording's stitched output.
absl::Status ValidateExperimentStitchingGeneration(
    const std::string& recorded_generation,
    const std::string& artifact_generation,
    double rotation,
    unsigned width,
    unsigned height);

// Accepts native launch envelopes and HockeyMON's direct resolved game map.
YAML::Node ExperimentLaunchConfiguration(const std::string& contents, bool* native_launch = nullptr);

// Converts the archived frame offset to native nanoseconds, preferring any
// archived native nanosecond field over decimal source frames.
double ExperimentCameraOffsetNs(
    const YAML::Node& config,
    unsigned camera,
    double fps,
    bool archived,
    bool direct_hockeymon = false);

// Resolves actual launch chapter URIs before the saved game list. Staged web
// replay uses only its admitted private playlist aliases.
std::vector<std::string> ExperimentLaunchCameraFiles(
    const YAML::Node& resolved,
    const YAML::Node& game,
    unsigned camera,
    bool staged_media = false);

// Resolves HockeyMON's ordered actual launch sources. Two inputs are Left/Right;
// longer lists must match the saved chapter partition exactly.
std::vector<std::string> ExperimentDirectHockeyMonCameraFiles(
    const YAML::Node& resolved,
    const YAML::Node& game,
    unsigned camera,
    const std::string& directory);

// Resolves the previously configured left/right playlists and validates the
// existing maps. Never recalibrates a historical experiment implicitly.
absl::StatusOr<hm::playtracker_replay::StitchingMedia> PrepareExperimentSources(
    const std::string& directory,
    unsigned width,
    unsigned height,
    const hm::playtracker_replay::PrepareOptions& recording,
    bool staged_media = false,
    const std::string& output_generation = {},
    std::optional<double> post_stitch_rotation = std::nullopt);

// Production URI playlist pairing and stitching, with no inference, encoding,
// audio output, or CPU video-frame access.
class CameraExperimentSource {
 public:
  CameraExperimentSource();
  ~CameraExperimentSource();
  bool Build(
      GstElement* graph,
      const hm::playtracker_replay::StitchingMedia& media,
      std::uint64_t start_ns,
      std::string* error);
  GstElement* output() const;
  void Suspend();
  void Resume();
  void Cancel();
  bool Position();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
