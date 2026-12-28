#pragma once

#include "BrowserSession.h"
#include "WebPreviewOptions.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "hstream/src/apps/apps-common/RotationFrameFence.h"
#include "hstream/src/apps/apps-common/WebPreviewTarget.h"
#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"

#include <memory>

struct PipelineSeekAdmissionTestAccess;

namespace hm::stitching {
struct PlaybackRinkMap;
}

namespace hm::preview {

// One native graph generation. Prepare supplies the single WEBRTC sink's
// stable endpoint before audio construction; Attach installs native route taps
// after graph construction, then starts signaling. The owner calls Stop before
// graph teardown and destroys this object only after the pipeline is NULL.
class WebPreviewSession final : public BrowserSession {
 public:
  static absl::StatusOr<std::unique_ptr<WebPreviewSession>> Prepare(
      AppCtx& app,
      const YAML::Node& resolved,
      RouteOwner::Session identity,
      const std::string& retained_selection,
      const std::string& game_dir);
  ~WebPreviewSession() override;
  // Startup only, before Attach. The map is prepared once outside the video
  // callback; a missing optional map keeps video available with a fenced notice.
  void ConfigureRinkMiniMap(
      std::shared_ptr<const stitching::PlaybackRinkMap> map,
      draw_display::RinkMiniMapOptions options,
      std::string unavailable_reason) override;
  absl::Status Attach(const std::function<bool()>& reconcile_overlays) override;
  void SetOverlays(pipeline_internal::PreviewOverlaySelection selection, uint64_t generation) override;
  // Called after publishing a matching query acknowledgment, including paused readback.
  void RefreshOverlayStatus(const RouteOwner::Session& session) override;
  // Retire signaling and status callbacks on their main context before a seek
  // worker can replace the graph. Stop remains responsible for native gates.
  void RetireCallbacks() override;
  absl::Status BeginSourceSeek() override;
  bool OwnsSourceBridge(GstPad* pad) const override;
  absl::Status DetachSeekSources() override;
  absl::Status AttachSeekSources(RouteOwner::Session identity) override;
  absl::Status ResumeSourceSeek() override;
  bool source_seek_pending() const override {
    return source_seek_pending_;
  }
  void Stop() override;
  std::string Capability(const pipeline_internal::PreviewOverlayRuntimeState& overlays, bool seek) const override;
  void SetPlayerDrawingLayers(unsigned layers) override;
  // A newer route operation is published only after native metadata admission
  // requires the exact rotation/crop that produced its pixels.
  absl::StatusOr<uint64_t> RearmRotation(RotationFrameFence fence) override;
  std::string Command(const RouteOwner::Request& request) override;
  std::string MutationBlockReason() const override;
  const RouteOwner::Session& identity() const override {
    return routes_.session();
  }
  std::string selection() const override;
  // Around a process pause's change of the pipeline to PAUSED, in this order:
  // the browser's transport sends what was admitted before it pauses too. See
  // WebPreviewTarget::BeginPause.
  void BeginProcessPause() override;
  void FinishProcessPause() override;
  // The browser's signaling socket is sent `playback-ack` at once: see WebPreviewPlaybackAck.
  void AcknowledgeResume(uint64_t request, uint64_t generation) override;
  // Fence outgoing packets on pause. A browser that supplies a sequence can
  // retrieve its verified picture even if the receiver later displayed another.
  std::optional<PacketFrame> PausedProgramFrame(std::optional<uint64_t> sequence) const override;
  uint64_t operation() const override {
    return routes_.operation_generation();
  }
  bool available() const override {
    return !stopped_ && !channels_.empty();
  }

 private:
  friend struct ::PipelineSeekAdmissionTestAccess;
  struct PaintState;
  struct RouteState;
  WebPreviewSession(AppCtx& app, WebPreviewOptions options);
  void DrainOverlayStatus();
  guint overlay_status_source_{0};
  absl::Status AddRoute(const std::string& channel, RouteTap tap);
  absl::Status AddSources();
  absl::Status StartCallbacks();
  AppCtx& app_;
  WebPreviewOptions options_;
  NvDsSinkEncoderConfig* sink_config_{nullptr};
  std::shared_ptr<PaintState> paint_;
  std::unique_ptr<WebPreviewTarget> target_;
  std::map<std::string, std::shared_ptr<RouteState>> channels_;
  std::shared_ptr<WebPreviewSignaling> signaling_;
  RouteOwner routes_;
  bool stopped_{false};
  bool overlays_ready_{false};
  bool source_seek_pending_{false};
  std::string seek_selection_;
  std::function<bool()> reconcile_overlays_;
};

} // namespace hm::preview
