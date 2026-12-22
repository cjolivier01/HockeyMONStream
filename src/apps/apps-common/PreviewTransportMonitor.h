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
  std::uint64_t keyframe_requests{0}, keyframe_failures{0}, events_dropped{0};
  std::uint64_t probe_failures{0};
  std::uint64_t presented{0}, rejected_presented{0}, history_evicted{0};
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
  GstClockTime LastHandoffPairPts(const std::string& channel, uint64_t operation) const;
  std::vector<TransportEvent> TakeEvents();
  std::optional<PacketFrame> Presented(const PacketFrame& receipt);
  std::optional<PacketFrame> TakePresented();
  TransportCounters counters() const;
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
  GstClockTime pending_pair_pts_{GST_CLOCK_TIME_NONE}, handed_off_pair_pts_{GST_CLOCK_TIME_NONE};
  void ClearHistory();
  const std::size_t event_capacity_;
  std::uint64_t operation_{0};
  std::string channel_;
  std::deque<TransportEvent> events_;
  TransportCounters counters_;
};

} // namespace hm::preview
