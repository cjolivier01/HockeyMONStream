#pragma once

#include "hstream/src/apps/apps-common/PreviewRouteOwner.h"
#include "hstream/src/apps/apps-common/PreviewTransportFrames.h"
#include "hstream/src/apps/apps-common/RotationFrameFence.h"
#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"
#include "hstream/src/libs/program/PreviewOverlayRuntime.h"

#include <gst/gst.h>
#include <yaml-cpp/yaml.h>
#include "absl/status/status.h"
#include "absl/status/statusor.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>

typedef struct _AppCtx AppCtx;

namespace hm::stitching {
struct PlaybackRinkMap;
}

// The browser's preview session of one native graph, as the backend the application is built for has it.
// The application's own files hold the session through this class and get it from the factory below:
// they name no backend's class for it. Each backend's build links one definition of the factory:
// NVIDIA's is in WebPreviewSession.cpp, beside the class that is its session. This header names no type
// of a backend. docs/gpu-backend-one-application-plan.md, unit 14.
namespace hm::preview {

// One session for one graph generation. Its owner gets it from the factory before the graph is built,
// attaches it once the graph stands, calls Stop before the graph's teardown and destroys it only after
// the pipeline is NULL.
class BrowserSession {
 public:
  virtual ~BrowserSession() = default;

  // Startup only, before Attach. Without a map the video stays available and the reason is reported.
  virtual void ConfigureRinkMiniMap(
      std::shared_ptr<const stitching::PlaybackRinkMap> map,
      draw_display::RinkMiniMapOptions options,
      std::string unavailable_reason) = 0;
  // Installs the session's routes in the constructed graph and starts signaling. The session keeps
  // `reconcile_overlays` for the routes it opens.
  virtual absl::Status Attach(const std::function<bool()>& reconcile_overlays) = 0;
  virtual void SetOverlays(pipeline_internal::PreviewOverlaySelection selection, uint64_t generation) = 0;
  // The application calls this after it has published the answer to an overlay query: for every such query
  // it answers while it holds a session and rebuilds no graph, with the identity the query named. That
  // identity need not be the session's own. A query of another identity was answered as stale, and a
  // session must replay nothing for it.
  virtual void RefreshOverlayStatus(const RouteOwner::Session& session) = 0;
  // Retires signaling and status callbacks on their main context. Closing the routes stays Stop's.
  virtual void RetireCallbacks() = 0;

  // A seek that replaces the sources under a graph that stays, in the order the application calls them:
  // BeginSourceSeek, DetachSeekSources, AttachSeekSources with the new topology's identity, and
  // ResumeSourceSeek. OwnsSourceBridge says whether a source's pad feeds the session itself.
  virtual absl::Status BeginSourceSeek() = 0;
  virtual bool OwnsSourceBridge(GstPad* pad) const = 0;
  virtual absl::Status DetachSeekSources() = 0;
  virtual absl::Status AttachSeekSources(RouteOwner::Session identity) = 0;
  virtual absl::Status ResumeSourceSeek() = 0;
  virtual bool source_seek_pending() const = 0;

  virtual void Stop() = 0;
  virtual std::string Capability(const pipeline_internal::PreviewOverlayRuntimeState& overlays, bool seek) const = 0;
  virtual void SetPlayerDrawingLayers(unsigned layers) = 0;
  // Admits only frames of the given rotation from here on, and gives the route operation that begins it.
  virtual absl::StatusOr<uint64_t> RearmRotation(RotationFrameFence fence) = 0;
  // The reply to a route request.
  virtual std::string Command(const RouteOwner::Request& request) = 0;
  // Why a mutation may not run now. Empty when it may.
  virtual std::string MutationBlockReason() const = 0;
  virtual const RouteOwner::Session& identity() const = 0;
  virtual std::string selection() const = 0;
  // A process pause, around the application's change of its pipelines to PAUSED and in this order: Begin
  // before it asks them to pause, Finish after it, whether or not they paused. A session sends what it was
  // handed before its own transport pauses, and Finish returns when the pause may be acknowledged.
  virtual void BeginProcessPause() = 0;
  virtual void FinishProcessPause() = 0;
  // A process resume that named the request which asked for it, called once the pipelines play again and
  // before the application prints its line: a session tells its browser of that request and of the pause's
  // generation, and waits for nothing.
  virtual void AcknowledgeResume(uint64_t request, uint64_t generation) = 0;
  // Holds the outgoing packets of the selected Program or Stitched route for a pause. With a `sequence`
  // it also gives the picture a browser named, where the session has it.
  virtual std::optional<PacketFrame> PausedProgramFrame(std::optional<uint64_t> sequence) const = 0;
  virtual uint64_t operation() const = 0;
  virtual bool available() const = 0;
};

// The session for `app`'s graph, made before the graph is built. `resolved` is the launch's resolved
// configuration, `identity` the run, stage and topology the session answers under, `retained_selection`
// the channel a rebuilt graph opens on, empty for the configured one, and `game_dir` the selected game's
// directory. An error is the launch's own: the application returns it.
absl::StatusOr<std::unique_ptr<BrowserSession>> PrepareBrowserSession(
    AppCtx& app,
    const YAML::Node& resolved,
    RouteOwner::Session identity,
    const std::string& retained_selection,
    const std::string& game_dir);

} // namespace hm::preview
