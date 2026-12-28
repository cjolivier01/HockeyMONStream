#pragma once

#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/libs/program/PreviewOverlayRuntime.h"
#include "hstream/src/libs/program/RotationControls.h"
#include "hstream/src/libs/tracking/PlayTrackerRuntimeControls.h"

#include <yaml-cpp/yaml.h>
#include "absl/status/statusor.h"
#include "hstream/src/libs/common/PreviewResolution.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace hm::preview {

// All settings come from the resolved canonical baseline/overlay. This type
// deliberately has no usable defaults and is shared with the CPU admission test.
struct WebPreviewVideoOptions {
  unsigned width, height, rate_numerator, rate_denominator, bitrate, idr_interval, h264_profile, pending_frames,
      browser_max_age_ms;
};
absl::StatusOr<WebPreviewVideoOptions> ReadWebPreviewVideoOptions(const YAML::Node& web_preview);

struct WebPreviewOptions : WebPreviewVideoOptions {
  unsigned surface_pool_frames, conversion_pool_frames, audio_bitrate, interpolation;
  unsigned encoder_tuning, rtp_payload;
  unsigned pending_events, presentation_history;
  unsigned poll_interval_ms, events_per_batch, queue_frames;
  unsigned browser_max_frames;
  unsigned authored_connect_timeout_ms, authored_disconnect_timeout_ms;
  unsigned program_reference_width, program_reference_height;
  unsigned source_reference_width, source_reference_height;
  std::string initial_channel;
  std::string stun_server;
};

absl::StatusOr<WebPreviewOptions> ReadWebPreviewOptions(const YAML::Node& resolved);
struct WebPreviewRinkMapOptions {
  bool enabled;
  std::string size, position;
};
// Only the code crosses this public boundary; helper output and private paths
// belong in native diagnostics, never in the bounded frame-status protocol.
std::string WebPreviewRinkMapFailureReason(absl::StatusCode code);
// The admitted environment overrides required baseline-backed preferences.
absl::StatusOr<WebPreviewRinkMapOptions> ReadWebPreviewRinkMapOptions(
    const YAML::Node& resolved,
    const char* enabled,
    const char* size,
    const char* position);
bool ValidWebPreviewRun(const std::string& run);
absl::StatusOr<RouteOwner::Request> ParseWebPreviewRoute(const std::string& json);
std::string WebPreviewRouteReply(const RouteOwner::Request& request, const RouteOwner::Result& result);
struct WebPreviewSeekRequest {
  RouteOwner::Session session;
  uint64_t request_id, position_ns;
  std::optional<int64_t> delta_ns;
};
absl::StatusOr<WebPreviewSeekRequest> ParseWebPreviewSeek(const std::string& json);
std::string WebPreviewSeekReply(
    const WebPreviewSeekRequest& request,
    const std::string& status,
    const std::string& reason,
    uint64_t resulting_topology,
    std::optional<uint64_t> position_ns = std::nullopt,
    std::optional<uint64_t> source_pts_ns = std::nullopt);
// What a browser's signaling socket is sent when a process resume that named its request has made the
// pipelines play again: the session the frame reports name, the request, and the pause's generation.
// `kind` is "resume", the one kind there is.
std::string WebPreviewPlaybackAck(const RouteOwner::Session& session, uint64_t request_id, uint64_t generation);
struct WebPreviewOverlayRequest {
  RouteOwner::Session session;
  std::string request_id;
  pipeline_internal::PreviewOverlayCommand command;
  bool query{false};
};
struct WebPlayerDrawingRequest {
  RouteOwner::Session session;
  std::string request_id;
  unsigned layers{0};
  bool query{false};
};

struct WebCameraControlsRequest {
  RouteOwner::Session session;
  std::string request_id;
  hm::tracking::CameraControlValues controls;
  bool force_all_targets{false};
  bool query{false};
};
absl::StatusOr<WebCameraControlsRequest> ParseWebCameraControls(
    const std::string& json,
    const hm::tracking::CameraControlValues& defaults,
    bool query = false);
std::string WebCameraControlsReply(
    const WebCameraControlsRequest& request,
    const std::string& status,
    const std::string& reason,
    const std::optional<hm::tracking::CameraControlValues>& controls);

struct WebRotationControlsRequest {
  RouteOwner::Session session;
  std::string request_id;
  hm::program::RotationControlValues controls;
  bool query{false};
};
absl::StatusOr<WebRotationControlsRequest> ParseWebRotationControls(
    const std::string& json,
    const hm::program::RotationControlValues& range_reference,
    bool query = false);
// Authorization/finalization phases are observable independently of runtime
// property acknowledgement. A successful mutation returns the rearmed route
// operation; only its exact decoded presentation can confirm visible output.
std::string WebRotationControlsReply(
    const WebRotationControlsRequest& request,
    const std::string& status,
    const std::string& reason,
    const std::optional<hm::program::RotationControlValues>& controls,
    std::optional<uint64_t> operation = std::nullopt,
    bool fixed_edge_suppressed = false);

struct WebScoreboardRequest {
  RouteOwner::Session session;
  std::string request_id;
  std::string action;
  std::string position;
};
absl::StatusOr<WebScoreboardRequest> ParseWebScoreboard(const std::string& json);
std::string WebScoreboardSelectionPhase(const RouteOwner::Session& session, bool active);
std::string WebScoreboardReply(
    const WebScoreboardRequest& request,
    const std::string& status,
    const std::string& reason,
    const std::optional<std::string>& position);
absl::StatusOr<WebPlayerDrawingRequest> ParseWebPlayerDrawing(const std::string& json, bool query = false);
std::string WebPlayerDrawingReply(
    const WebPlayerDrawingRequest& request,
    const std::string& status,
    const std::string& reason,
    unsigned layers);
absl::StatusOr<WebPreviewOverlayRequest> ParseWebPreviewOverlays(const std::string& json, bool query = false);
// Validates session and generation before invoking the same native transaction
// used by Qt. Failed/stale requests never mutate or advance committed state.
std::string ApplyWebPreviewOverlays(
    const WebPreviewOverlayRequest& request,
    const RouteOwner::Session& session,
    pipeline_internal::PreviewOverlayRuntimeState& state,
    const std::string& mutation_blocked_reason,
    const std::function<bool(const pipeline_internal::PreviewOverlaySelection&)>& apply);
struct WebPreviewOverlayArtifact {
  RouteOwner::Session session;
  uint64_t operation, generation;
  std::string channel, status, reason;
  std::string artifact{"rink-mask"};
};
std::string WebPreviewOverlayArtifactEvent(const WebPreviewOverlayArtifact& artifact);
// Bounded producer-to-main-context status. Readback can replay the last status
// after an acknowledgment was lost, without waiting for another painted frame.
class WebPreviewOverlayArtifactMailbox {
 public:
  void Publish(WebPreviewOverlayArtifact artifact);
  void Replay(const RouteOwner::Session& session);
  std::optional<WebPreviewOverlayArtifact> Take(
      const RouteOwner::Session& session,
      uint64_t operation,
      const std::string& channel,
      const pipeline_internal::PreviewOverlayCommand& overlays);
  std::optional<WebPreviewOverlayArtifact> Take(
      const RouteOwner::Session& session,
      uint64_t operation,
      const std::string& channel,
      uint64_t generation,
      bool enabled);

 private:
  std::mutex mutex_;
  std::optional<WebPreviewOverlayArtifact> last_, pending_;
};

std::string WebPreviewCapability(
    const WebPreviewOptions& options,
    const RouteOwner& owner,
    const pipeline_internal::PreviewOverlayRuntimeState& overlays,
    bool seek = false);

} // namespace hm::preview
