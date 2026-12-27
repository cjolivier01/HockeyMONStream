#pragma once

#include "hstream/src/apps/apps-common/PreviewGpuSurface.h"
#include "hstream/src/apps/apps-common/PreviewTransportMonitor.h"
#include "hstream/src/apps/apps-common/SelectedPreviewStream.h"
#include "hstream/src/apps/apps-common/WebPreviewObserver.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace hm::preview {

struct WebPreviewConfig {
  std::string name, stream_id, eof_channel;
  GpuSurfaceConfig surface;
  std::uint32_t conversion_pool_frames{0}, bitrate{0}, idr_interval{0};
  std::optional<std::uint32_t> h264_profile;
  std::optional<std::uint32_t> encoder_tuning;
  std::uint32_t rtp_payload{0};
  std::size_t pending_frames{0}, pending_events{0}, presentation_history{0};
  // An explicitly empty string means no STUN server.
  std::optional<std::string> stun_server;
};

// GPU browser target. Its graph owner starts signaling, advertises capability
// and installs native taps; this component alone does not claim workflow parity.
// Every configurable value is supplied by the caller's resolved configuration.
// There is no software encoder or system-memory fallback.
//
// The graph owner serializes route/peer mutations, closes ingress and drain
// gates around route changes, and stops the parent pipeline before destruction.
// One instance is used for one pipeline lifetime. Borrowed endpoint identity
// remains stable so the audio owner can add its track before peer construction.
class WebPreviewTarget {
 public:
  static std::unique_ptr<WebPreviewTarget> Create(
      const WebPreviewConfig& config,
      SurfacePainter painter,
      std::string* error);
  static bool Validate(const WebPreviewConfig& config, std::string* error);
  ~WebPreviewTarget();
  WebPreviewTarget(const WebPreviewTarget&) = delete;
  WebPreviewTarget& operator=(const WebPreviewTarget&) = delete;

  // Borrowed references. bin() owns all elements; add it to the parent with
  // gst_bin_add(). This object retains its own strong reference.
  GstElement* bin() const {
    return bin_;
  }
  GstElement* endpoint() const {
    return endpoint_;
  }
  // Returned route pad is an owned reference; remove only with gates closed.
  // Selecting a different active channel requires a newer operation number.
  GstPad* AddRoute(const std::string& channel);
  void RemoveRoute(GstPad* route);
  bool Select(GstPad* route, std::uint64_t operation);
  bool Active(GstPad* route, std::uint64_t operation) const;
  // Reset presentation clock bounds only with all routes closed and the
  // encoder/payloader stopped at READY, after retiring signaling.
  //
  // This is also where the encoder's device is closed and opened again, and
  // whoever stops the target has to call it before starting the target again.
  // An nvv4l2h264enc that has encoded must never be restarted from READY: its
  // device stays open there, and libcuvidv4l2.so (DeepStream 9.2.0) goes on
  // with the same NVENC context for it. After every start the library's own
  // per-stream thread calls cuvidv4l2_reconfig_enc() once, and from then on
  // that context's encodeConfig points into that thread's stack. Stopping the
  // stream ends the thread and keeps the device; the next start's
  // cuvidv4l2_init_enc_context() then writes through the pointer, into
  // whatever that address is by then: a stack glibc has cached, one another
  // thread is using, or nothing mapped. Only NULL closes the device.
  //
  // The encoder's keyframe request does not go with the device. One it had
  // not taken still reads back when it is open again, and would be taken
  // behind the first access unit of the next start, which is an IDR anyway,
  // and key the second: the call writes the property back.
  bool ResetMediaEpoch();
  // A pause of the parent pipeline that the graph owner acknowledges, on its
  // thread: Begin before the pipeline is asked to pause, Finish after it, with
  // whether it did pause.
  //
  // A frame's packets wait in the peer's transport for the frame's time, and a
  // paused transport keeps them: at the next peer they are gone, with whatever
  // the encoder still held behind them. So the endpoint stays out of the
  // pipeline's pause. It goes on at the time it had and sends what was
  // admitted, which the paused encoder and payloader still deliver; nothing
  // new is admitted, because the pipeline's own sinks have stopped the frames
  // before this target. Finish waits for that, at most kRtpGatePauseBound,
  // holds whatever comes later through resume, and then lets the endpoint
  // follow its parent. It returns the bound after it was called, or the bound
  // after the peer was last sent a packet where that is sooner, so a peer
  // that was sent nothing lately waits for nothing: the owner's
  // acknowledgment follows, and what that may be followed by has to wait for
  // the receiver to have shown what it was sent.
  void BeginPause();
  void FinishPause(bool paused);
  bool SetFrameAdmission(FrameAdmission admission, PairTimestamp pair_timestamp = {});
  std::optional<PacketFrame> PausedFrame(const std::string& channel, uint64_t operation, std::optional<uint64_t> sequence)
      const;
  bool SetPresentationMapper(PresentationMapper mapper, std::function<void()> wake);
  bool CancelRoutePresentation(GstPad* route, std::uint64_t operation);
  // Sole peer lifecycle entry points, called on the signaling owner. Do not
  // detach/reset endpoint() directly. These close compressed output, release
  // old downstream waits, drain accepted pushes, then retire/replace the peer.
  // Replace returns an owned peer reference. It admits video only after the
  // connection is ready and a newly admitted IDR establishes decoder recovery.
  // Managed endpoint notifications defer reopening until accepted pushes drain;
  // destruction joins that bounded readiness worker after the parent is NULL.
  // Detach resumes the disconnected drain, which does not imply presentation.
  GstElement* ReplacePeer(std::uint64_t generation);
  bool DetachPeer(std::uint64_t generation);
  // Construct once, before signaling starts. Stop signaling before destroying
  // this target. Retained callbacks fail safely after target destruction.
  std::shared_ptr<WebPreviewSignaling> Signaling(const WebPreviewObserverConfig& config);
  std::vector<TransportEvent> TakeEvents();
  TransportCounters counters() const;

 private:
  explicit WebPreviewTarget(const WebPreviewConfig& config);
  bool Build(const WebPreviewConfig& config, SurfacePainter painter, std::string* error);
  bool Probe(GstElement* element, const char* pad, GstPadProbeCallback callback, gpointer data, GDestroyNotify destroy);
  GstElement* bin_{nullptr};
  GstElement* selected_{nullptr};
  GstElement* encoder_{nullptr};
  GstElement* endpoint_{nullptr};
  GstElement* rtp_gate_{nullptr};
  struct Route {
    GstPad* selected;
    std::string channel;
  };
  std::map<GstPad*, Route> routes_;
  std::vector<std::pair<GstPad*, gulong>> probes_;
  std::shared_ptr<TransportMonitor> monitor_;
  struct PeerLifetime;
  std::shared_ptr<PeerLifetime> peer_lifetime_;
  std::weak_ptr<WebPreviewSignaling> signaling_;
  std::uint64_t next_route_{0};
  GstPad* active_route_{nullptr};
  std::uint64_t operation_{0};
  std::uint64_t peer_generation_{0};
};

} // namespace hm::preview
