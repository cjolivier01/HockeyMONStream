#include "PreviewTransportFrames.h"

#include <algorithm>
#include <cstring>

namespace hm::preview {
bool H264AccessUnitHasIdr(const std::uint8_t* bytes, std::size_t size) {
  if (!bytes)
    return false;
  for (std::size_t index = 0; index + 3 < size; ++index) {
    if (bytes[index] || bytes[index + 1])
      continue;
    std::size_t header = index + 3;
    if (bytes[index + 2] == 0 && bytes[index + 3] == 1)
      ++header;
    else if (bytes[index + 2] != 1)
      continue;
    if (header < size && !(bytes[header] & 0x80) && (bytes[header] & 0x1f) == 5)
      return true;
  }
  return false;
}

TransportFrames::TransportFrames(std::size_t capacity) : capacity_(capacity) {}

void TransportFrames::Recover() {
  need_keyframe_ = true;
  ++recovery_;
  // What was being carried no longer answers anything: no carrier takes its
  // frame's place from here. One that already did still has.
  carriable_ = held_ = false;
}

bool TransportFrames::SetPeer(std::uint64_t peer) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!peer || peer <= peer_)
    return false;
  peer_ = peer;
  frames_.clear();
  Recover();
  return true;
}

void TransportFrames::DiscardPending() {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.clear();
  Recover();
}

void TransportFrames::ResetMediaEpoch() {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.clear();
  Recover();
  last_pts_ = earlier_pts_ = GST_CLOCK_TIME_NONE;
}

TransportFrames::Admission TransportFrames::Admit(const FrameIdentityMeta& frame) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!capacity_ || !peer_ || !frame.channel || !*frame.channel || std::strlen(frame.channel) > 64 ||
      !frame.operation || !frame.sequence || frame.operation < operation_ || frame.sequence <= sequence_ ||
      !GST_CLOCK_TIME_IS_VALID(frame.presentation_pts) ||
      (GST_CLOCK_TIME_IS_VALID(last_pts_) && frame.presentation_pts <= last_pts_) ||
      (frame.operation == operation_ && frame.channel != channel_))
    return {};
  if (frame.operation != operation_) {
    frames_.clear();
    operation_ = frame.operation;
    channel_ = frame.channel;
    Recover();
  }
  if (frames_.size() >= capacity_) {
    // Losing any pending reference picture invalidates later deltas. Retire
    // the whole outstanding set so an older IDR cannot subsequently clear
    // recovery even though a newer reference picture was discarded.
    frames_.clear();
    Recover();
  }
  frames_.push_back({frame.channel, frame.operation, frame.sequence, peer_, frame.source_pts, frame.presentation_pts, false, false, frame.pair_pts});
  sequence_ = frame.sequence;
  earlier_pts_ = last_pts_;
  last_pts_ = frame.presentation_pts;
  // A carrier has a time of its own between this frame and the one before.
  carriable_ =
      GST_CLOCK_TIME_IS_VALID(earlier_pts_) ? last_pts_ - earlier_pts_ > kCarrierLead : last_pts_ >= kCarrierLead;
  held_ = replaced_ = false;
  return {true, need_keyframe_, recovery_};
}

std::optional<GstClockTime> TransportFrames::Carry() {
  std::lock_guard<std::mutex> lock(mutex_);
  // The frame admitted last, still whole (a recovery since then took it away),
  // still in need, and with no carrier on the way.
  if (!need_keyframe_ || !carriable_ || frames_.empty() || frames_.size() >= capacity_ || frames_.back().carrier ||
      frames_.back().encoded || frames_.back().presentation_pts != last_pts_ ||
      std::any_of(frames_.begin(), frames_.end(), [](const auto& frame) { return frame.carrier && !frame.encoded; }))
    return std::nullopt;
  carriable_ = false;
  auto carrier = frames_.back();
  carrier.carrier = true;
  carrier.presentation_pts = last_pts_ - kCarrierLead;
  const GstClockTime pts = carrier.presentation_pts;
  // In the order the encoder is given them.
  frames_.insert(std::prev(frames_.end()), std::move(carrier));
  held_ = true;
  return pts;
}

bool TransportFrames::Release() {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool submit = !replaced_;
  carriable_ = held_ = replaced_ = false;
  return submit;
}

bool TransportFrames::Carrying() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::any_of(frames_.begin(), frames_.end(), [](const auto& frame) { return frame.carrier && !frame.encoded; });
}

bool TransportFrames::Held() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return held_;
}

std::optional<TransportFrame> TransportFrames::Encoded(GstClockTime pts, bool keyframe, Unit* unit) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (unit)
    *unit = Unit::kFrame;
  const auto frame =
      std::find_if(frames_.begin(), frames_.end(), [pts](const auto& value) { return value.presentation_pts == pts; });
  if (frame == frames_.end() || frame->encoded) {
    if (unit)
      *unit = Unit::kUnknown;
    return std::nullopt;
  }
  if (unit && frame->carrier)
    *unit = Unit::kCarrier;
  if (need_keyframe_ && !keyframe) {
    // This delta already entered the encoder's reference chain. An older
    // pending IDR cannot establish recovery after we drop it: a later delta
    // could reference this omitted picture. Retire it with everything admitted
    // before it. A frame admitted after it is not encoded yet, and an encoder
    // that answers a request one frame late makes that frame the IDR. A
    // carrier that goes this way leaves its frame held back for the next one.
    frames_.erase(frames_.begin(), std::next(frame));
    return std::nullopt;
  }
  frame->encoded = true;
  frame->keyframe = keyframe;
  if (frame->carrier && held_) {
    // The frame has not been submitted behind this carrier, and now it will
    // not be: this access unit is the frame. The entry it was admitted with
    // follows its carrier.
    frame->carrier = false;
    const auto kept = frame - frames_.begin();
    const auto original = std::find_if(std::next(frame), frames_.end(), [&](const auto& later) {
      return !later.carrier && later.sequence == frame->sequence;
    });
    if (original != frames_.end())
      frames_.erase(original);
    held_ = false;
    replaced_ = true;
    if (unit)
      *unit = Unit::kReplacement;
    return frames_[kept];
  }
  return *frame;
}

TransportFrames::Packet TransportFrames::Rtp(
    GstClockTime pts,
    std::uint32_t timestamp,
    std::uint32_t ssrc,
    bool marker) {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto frame =
      std::find_if(frames_.begin(), frames_.end(), [pts](const auto& value) { return value.presentation_pts == pts; });
  if (frame == frames_.end() || !frame->encoded)
    return {};
  // Encoded AUs are ordered, but a caller may lose an earlier AU before this
  // packet boundary. That picture may be a reference even though its encoder
  // notification succeeded. Require an IDR across that missing packet gap too.
  const bool gap = std::any_of(frames_.begin(), frame, [](const auto& earlier) { return earlier.encoded; });
  if (gap)
    Recover();
  if (need_keyframe_ && !frame->keyframe) {
    // Whatever was admitted behind this delta, a requested keyframe among it,
    // goes with it.
    frames_.clear();
    if (!gap)
      Recover();
    return {false, std::nullopt, gap};
  }
  if (!marker)
    return {true, std::nullopt, gap};
  // Encoding is not delivery to the RTP boundary. Raw admission can run ahead
  // and retire this access unit; only its surviving final packet establishes
  // the reference picture on which later deltas may depend.
  if (frame->keyframe)
    need_keyframe_ = false;
  PacketFrame result{*frame, timestamp, ssrc};
  // One hardware encoder emits access units in order (B frames disabled).
  // Retire missing earlier frames as well, keeping metadata strictly bounded.
  frames_.erase(frames_.begin(), std::next(frame));
  return {true, std::move(result), gap};
}

std::size_t TransportFrames::pending() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return frames_.size();
}

std::uint64_t TransportFrames::recovery() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return recovery_;
}
} // namespace hm::preview
