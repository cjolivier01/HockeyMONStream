#pragma once

#include "hstream/src/apps/apps-common/SelectedPreviewStream.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

namespace hm::preview {

// The parser must negotiate byte-stream/alignment=au. GstBuffer's non-delta
// flag alone also admits non-IDR I pictures, which cannot start a new peer GOP.
bool H264AccessUnitHasIdr(const std::uint8_t* bytes, std::size_t size);

struct TransportFrame {
  std::string channel;
  std::uint64_t operation, sequence, peer;
  GstClockTime source_pts, presentation_pts;
  bool encoded{false};
  bool keyframe{false};
  GstClockTime pair_pts{GST_CLOCK_TIME_NONE};
  // A submission of the frame to the encoder ahead of the frame itself, made to
  // carry a keyframe request: see TransportFrames::Carry. It has the frame's
  // identity and a time of its own.
  bool carrier{false};
};
struct PacketFrame : TransportFrame {
  std::uint32_t rtp_timestamp, ssrc;
};

// How far ahead of its frame a carrier is in time. Two submissions of one
// picture must differ where a timestamp is coarser than a buffer's: V4L2 pairs
// the encoder's output with its input by microseconds, and RTP video counts in
// 90 kHz ticks. One millisecond is 1000 of one and 90 of the other, and no
// preview frame follows another that closely.
constexpr GstClockTime kCarrierLead = GST_MSECOND;
// A page finds a frame's picture by its RTP timestamp: two access units of one
// frame that were both sent must never share one.
static_assert(
    kCarrierLead >= GST_SECOND / 90000 + 1 && kCarrierLead >= GST_USECOND,
    "a carrier needs a timestamp of its own");

// Bounded identity bookkeeping for a single selected stream/encoder/payloader.
// Only compressed packets may be inspected for their RTP header; raw pixels are
// never read. Overflow retires all outstanding access units and requires a new
// IDR so no later delta can depend on a dropped reference. Presentation remains
// a separate browser acknowledgement.
class TransportFrames {
 public:
  explicit TransportFrames(std::size_t capacity);
  // The signaling owner must set its independently increasing peer generation
  // before replacing transport. Pending old-peer encoded/RTP output is rejected.
  bool SetPeer(std::uint64_t peer);
  // Route deactivation must retire delayed encoder/RTP output even when no
  // replacement raw frame will arrive. Preserve monotonic admission bounds.
  void DiscardPending();
  // Only after the encoder/payloader stop and old packets drain. Preserve
  // identity fences while allowing the replacement media clock to start at 0.
  void ResetMediaEpoch();
  struct Admission {
    bool accepted{false};
    bool force_keyframe{false};
    // Which recovery `force_keyframe` belongs to. It changes whenever what was
    // admitted can no longer establish a reference (a peer, a route, a closed
    // endpoint, an overflow, a lost access unit): a keyframe asked for under an
    // earlier number does not answer this one, and one asked for under this
    // number may still be on its way.
    std::uint64_t recovery{0};
  };
  Admission Admit(const FrameIdentityMeta& frame);
  // nvv4l2h264enc does not key the submission a keyframe request is made
  // with. On x86 DeepStream 9.1.1 and 9.2 it takes the request on its output
  // thread, when the next access unit leaves, and keys what is submitted after
  // that. So the frame that needs the keyframe is submitted twice: first ahead
  // of itself, as its carrier, so that an access unit leaves, and then as
  // itself.
  //
  // Carry admits the carrier of the frame admitted last, holds that frame
  // back and returns the carrier's time, one lead before the frame's; nothing
  // where the frame is gone, needs no keyframe or has been carried, a carrier
  // is still out, or there is no room in the ledger or between the frame and
  // the one before.
  //
  // The carrier's access unit is judged as any other. One that is dropped (a
  // delta while a keyframe is needed) changes nothing. One that is kept while
  // its frame is held back IS the frame from then on: it is reported, counted
  // and presented as the frame, and the frame is not submitted, so the encoder
  // never predicts from a picture that was not sent. Release says so. A
  // carrier that is kept after its frame was released has to be sent as well,
  // unreported, with the frame after it.
  std::optional<GstClockTime> Carry();
  // Whether a carrier was admitted whose access unit has not come back.
  bool Carrying() const;
  // Whether the frame admitted last is held back behind its carrier: from
  // Carry until Release, a recovery, or the carrier taking its place.
  bool Held() const;
  // The frame admitted last is about to be submitted and is held back no
  // longer. False when its carrier took its place: it must not be submitted.
  bool Release();
  // Whose access unit it was: a frame's, a carrier's that stayed one (dropped,
  // or kept after its frame was released), a carrier's that became its frame,
  // or nobody's: a recovery clears the ledger, so that is what comes back of
  // a frame or a carrier that was in the encoder when its peer or route went.
  enum class Unit { kFrame, kCarrier, kReplacement, kUnknown };
  // Drops stale output and delta frames until a new route/peer's first IDR.
  // A rejected delta retires itself and older frames; a frame admitted after
  // it can still be that IDR.
  std::optional<TransportFrame> Encoded(GstClockTime pts, bool keyframe, Unit* unit = nullptr);
  struct Packet {
    bool accepted{false};
    std::optional<PacketFrame> completed;
    bool lost_reference{false};
  };
  Packet Rtp(GstClockTime pts, std::uint32_t timestamp, std::uint32_t ssrc, bool marker);
  std::size_t pending() const;
  // The number Admit gives the recovery in progress, or gave the last one.
  std::uint64_t recovery() const;

 private:
  const std::size_t capacity_;
  mutable std::mutex mutex_;
  // What was admitted no longer establishes a reference.
  void Recover();
  std::deque<TransportFrame> frames_;
  std::uint64_t peer_{0}, operation_{0}, sequence_{0};
  std::string channel_;
  GstClockTime last_pts_{GST_CLOCK_TIME_NONE};
  // The time admitted before last_pts_: carriers go between the two.
  GstClockTime earlier_pts_{GST_CLOCK_TIME_NONE};
  bool need_keyframe_{true};
  std::uint64_t recovery_{1};
  // Of the frame admitted last: whether it may be carried, whether it is held
  // back for its carrier, and whether the carrier took its place.
  bool carriable_{false}, held_{false}, replaced_{false};
};

} // namespace hm::preview
