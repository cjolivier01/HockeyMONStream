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
  // route and retains sequence/operation/peer admission fences. The caller
  // also opens the encoder anew and leaves it no keyframe request: the next
  // submission is counted as owed an IDR, and no request as outstanding.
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
  // For a sender that asks its encoder with an event and says whether the
  // encoder took it, as the CPU test server does. It marks nothing
  // outstanding: the target asks through AskKeyframe and AskPictureKeyframe.
  void KeyframeRequest(bool accepted);
  // An IDR that is owed is not asked for again. The hardware encoder is asked
  // for a keyframe by setting a property, which it clears when it has taken
  // the request: when an access unit next leaves it. Its submission after that
  // is the IDR. From the set until an IDR access unit has come back the
  // request is outstanding, and the property is not set again. Set while the
  // encoder has taken the first request and not yet answered it, a second one
  // is taken behind that IDR and makes another: so a request whose frame a
  // newer peer overtook, or a receiver's report made while an access unit was
  // still leaving, cost the next recovery two IDRs. An encoder that has just
  // been opened owes one too: the first access unit of a stream is an IDR
  // whatever is asked, so a property set with the first submission keyed the
  // second as well, in most runs on the hardware and not in every one. The
  // first submission since the encoder was opened (at the start, and after
  // ResetMediaEpoch) therefore counts as a request that is outstanding, until
  // its access unit is back: as an IDR, or, should an encoder ever start on a
  // delta, as what ends the claim.
  enum class KeyframeAsk {
    // The frame goes in as it is, with no carrier. What it waits behind is
    // given more time: the request made for this recovery, its kept keyframe,
    // or an opened encoder's first access unit.
    kWait,
    // The frame carries a request, and the one outstanding serves it.
    kServed,
    // The frame carries a request, and the caller sets the property.
    kSet,
  };
  // For the admission of a frame that needs the keyframe of `recovery`
  // (TransportFrames::Admission::recovery) while the endpoint is open. One
  // request a recovery. The frame after it waits while the request can still
  // be answered for this recovery: it is outstanding, or its keyframe was kept
  // and has not left yet. A request that was spent on a frame nobody was sent
  // is made again at once. How many frames wait depends on what they wait
  // behind. Behind a request the property was set for, one: the second frame
  // asks again, and then the property is set whatever is outstanding, for an
  // encoder that lost the request. Behind a kept keyframe whose last packet
  // has not left, one more, counted from when it was kept: the second asks
  // again, for a keyframe lost on its way. A keyed carrier that comes back
  // after its frame was released is sent ahead of that frame unlisted and is
  // not such a keyframe: the next frame asks at once. Behind an opened
  // encoder's first submission, every frame, until an access unit is back:
  // that unit is an IDR whatever is asked, so there is no request to lose,
  // and the first unit that can be read ends the claim, IDR or not. A frame
  // that waits is submitted all the same: the answer decides what is asked of
  // the encoder and whether a carrier goes first, never whether the frame
  // goes in. So a unit follows unless the encoder returns none, and then
  // there is no stream for a request to mend: nothing times this wait and
  // nothing new records it. A recovery that asks counts as a request whoever
  // set the property.
  KeyframeAsk AskKeyframe(std::uint64_t recovery);
  // For a receiver's picture-loss report: whether the caller sets the
  // property. A report that finds a request outstanding is answered by that
  // request's IDR and counts as none. The request is outstanding from this
  // call, a moment before the caller sets the property. An admission of a new
  // recovery that is served in that moment, and whose carrier's access unit
  // leaves before the property is set, finds the property pending afterwards
  // with nothing left to take it: it waits its interval and its frame goes in
  // as a delta. That takes a reporting thread held for a carrier's round trip
  // during a peer or route change, and costs that one frame. Held until the
  // served frame's own access unit has left as well, it costs the next frame
  // too: that one waits and is a delta, and the third asks again.
  bool AskPictureKeyframe();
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
  // The recovery an admission last asked for, and the admissions since that
  // still needed its keyframe. No recovery has the number 0: the ledger's
  // count starts at 1.
  std::uint64_t asked_recovery_{0};
  unsigned waiting_{0};
  // The encoder's property was set, and no IDR access unit has come back since.
  bool outstanding_{false};
  // The recovery in which an IDR was last kept as a frame.
  std::uint64_t answered_recovery_{0};
  // Nothing has been submitted since the encoder was opened; the admission
  // accepted last is that first submission; and the request outstanding is the
  // opening's, no property having been set for it.
  bool opening_{true}, first_{false}, owed_by_opening_{false};
  std::string channel_;
  std::deque<TransportEvent> events_;
  TransportCounters counters_;
};

} // namespace hm::preview
