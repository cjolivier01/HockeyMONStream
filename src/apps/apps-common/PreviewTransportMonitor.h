#pragma once

#include "hstream/src/apps/apps-common/PreviewPresentationHistory.h"
#include "hstream/src/apps/apps-common/PreviewTransportFrames.h"

#include <deque>
#include <vector>

namespace hm::preview {

// Encoded/packetized are sender boundaries, never browser presentation. Events
// contain metadata only and are polled by their owner; streaming threads never
// invoke signaling callbacks or schedule an unbounded number of context tasks.
struct TransportEvent {
  enum class Kind { kEncoded, kPacketized };
  Kind kind;
  TransportFrame frame;
  std::uint32_t rtp_timestamp{0}, ssrc{0};
};
struct TransportCounters {
  std::uint64_t admitted{0}, encoded{0}, packets{0}, packetized{0};
  std::uint64_t rejected_raw{0}, rejected_encoded{0}, rejected_rtp{0};
  // Of rejected_encoded: the frames the ledger still listed that came back as
  // deltas after the keyframe their recovery needs had been asked for. Each
  // is a frame the request cost, because the encoder had not answered it yet.
  // Not among them: what was in the encoder when its peer or route went, which
  // the ledger no longer lists, and what is encoded while nothing asks because
  // the endpoint is closed.
  std::uint64_t keyframe_misses{0};
  std::uint64_t keyframe_requests{0}, keyframe_failures{0}, events_dropped{0};
  std::uint64_t probe_failures{0};
  std::uint64_t presented{0}, rejected_presented{0}, history_evicted{0};
  // Carriers are not frames: none of the counts above includes one the
  // ledger lists, except that a carrier which took its frame's place is
  // counted there as that frame. A carrier that was in the encoder when its
  // peer or route went is nobody's when it comes back, like the frame behind
  // it, and each is one of rejected_encoded. Here: the carriers admitted,
  // those that became their frame, and those that were sent unreported ahead
  // of a frame that had been released.
  std::uint64_t carriers{0}, carrier_frames{0}, carriers_unlisted{0};
};

class TransportMonitor {
 public:
  // All capacities are mandatory; zero is invalid. No shipped defaults.
  TransportMonitor(std::size_t frame_capacity, std::size_t event_capacity, std::size_t history_capacity);
  bool SetPeer(std::uint64_t peer);
  // A newly connected transport must start from a newly admitted IDR; frames
  // encoded while its endpoint was gated did not establish decoder references.
  void Recover();
  // Caller must stop and drain the encoder/payloader first. Requires a closed
  // route and retains sequence/operation/peer admission fences.
  bool ResetMediaEpoch();
  // Called after closing route gates, before opening a replacement. Empty
  // channel disables admission immediately, including delayed encoder output.
  bool Select(const std::string& channel, std::uint64_t operation);
  TransportFrames::Admission Admit(const FrameIdentityMeta* identity);
  // The frame admitted last is submitted to the encoder ahead of itself, at
  // the returned time, to carry a keyframe request; and it is then submitted
  // itself unless Release says a carrier took its place. TransportFrames::Carry.
  std::optional<GstClockTime> Carry();
  bool Carrying() const {
    return frames_.Carrying();
  }
  bool Held() const {
    return frames_.Held();
  }
  bool Release() {
    return frames_.Release();
  }
  void KeyframeRequest(bool accepted);
  // An exception after encoder admission may have dropped a reference picture.
  void ProbeFailure() noexcept;
  // Only compressed bytes/RTP headers are mapped. Raw GPU pixels never are.
  bool Encoded(GstBuffer* buffer);
  bool Rtp(GstBuffer* buffer, uint64_t* marker_sequence = nullptr);
  // Filters a caller-owned writable list packet by packet. Dropping a whole
  // mixed list after accepting its IDR marker would falsely end recovery.
  bool FilterRtp(GstBufferList* list, uint64_t* marker_sequence = nullptr);
  // Confirm the native source identity only after the marker's downstream
  // push succeeds. A peer change, recovery or a new route retires old markers.
  void ConfirmHandoff(uint64_t marker_sequence);
  // These receiver-acknowledged identities survive TakePresented(). An exact
  // request may name an earlier validated picture still held by this epoch.
  std::optional<PacketFrame> ReceiverFrame(
      const std::string& channel,
      uint64_t operation,
      std::optional<uint64_t> sequence = {}) const;
  std::vector<TransportEvent> TakeEvents();
  std::optional<PacketFrame> Presented(const PacketFrame& receipt);
  std::optional<PacketFrame> TakePresented();
  TransportCounters counters() const;
  // Frames and carriers admitted and not yet through the RTP boundary or given up.
  std::size_t pending() const;
  std::size_t event_capacity() const {
    return event_capacity_;
  }

 private:
  void Push(TransportEvent event);
  mutable std::mutex mutex_;
  TransportFrames frames_;
  PresentationHistory history_;
  std::optional<PacketFrame> presented_;
  uint64_t pending_handoff_sequence_{0};
  uint64_t confirmed_sequence_{0};
  std::deque<PacketFrame> receiver_frames_;
  const size_t receiver_capacity_;
  void ClearHistory();
  const std::size_t event_capacity_;
  std::uint64_t operation_{0};
  // The ledger's number of the recovery the last accepted request was made in.
  std::uint64_t requested_recovery_{0};
  std::string channel_;
  std::deque<TransportEvent> events_;
  TransportCounters counters_;
};

} // namespace hm::preview
