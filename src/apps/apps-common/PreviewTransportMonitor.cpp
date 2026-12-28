#include "PreviewTransportMonitor.h"

#include <gst/rtp/gstrtpbuffer.h>

#include <stdexcept>
#include <utility>

namespace hm::preview {
TransportMonitor::TransportMonitor(std::size_t frames, std::size_t events, std::size_t history)
    : frames_(frames), history_(history), receiver_capacity_(history), event_capacity_(events) {
  if (!frames || !events || events > 65536)
    throw std::invalid_argument("Preview transport requires explicit nonzero frame/event capacities");
}

void TransportMonitor::ClearHistory() {
  history_.Clear();
  presented_.reset();
  pending_handoff_sequence_ = 0;
  confirmed_sequence_ = 0;
  receiver_frames_.clear();
}

bool TransportMonitor::SetPeer(std::uint64_t peer) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!frames_.SetPeer(peer))
    return false;
  events_.clear();
  ClearHistory();
  return true;
}

void TransportMonitor::Recover() {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.DiscardPending();
  events_.clear();
  ClearHistory();
}

bool TransportMonitor::ResetMediaEpoch() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!channel_.empty())
    return false;
  frames_.ResetMediaEpoch();
  events_.clear();
  ClearHistory();
  // The caller has closed the encoder and opened it again, and withdraws
  // whatever request it had not taken as soon as this returns: it holds none,
  // and owes its first submission an IDR as a new one does. Until that
  // submission a report is left to the opening's IDR (AskPictureKeyframe).
  opening_ = true;
  first_ = outstanding_ = owed_by_opening_ = false;
  return true;
}

bool TransportMonitor::Select(const std::string& channel, std::uint64_t operation) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!operation || operation < operation_ || channel.size() > 64)
    return false;
  frames_.DiscardPending();
  events_.clear();
  ClearHistory();
  channel_ = channel;
  operation_ = operation;
  return true;
}

TransportFrames::Admission TransportMonitor::Admit(const FrameIdentityMeta* identity) {
  std::lock_guard<std::mutex> lock(mutex_);
  TransportFrames::Admission result;
  if (identity && identity->channel && !channel_.empty() && identity->channel == channel_ &&
      identity->operation == operation_)
    result = frames_.Admit(*identity);
  if (result.accepted) {
    if (result.force_keyframe)
      ClearHistory();
    ++counters_.admitted;
    first_ = opening_;
    opening_ = false;
  } else
    ++counters_.rejected_raw;
  return result;
}

std::optional<GstClockTime> TransportMonitor::Carry() {
  std::lock_guard<std::mutex> lock(mutex_);
  const auto pts = frames_.Carry();
  if (pts)
    ++counters_.carriers;
  return pts;
}

void TransportMonitor::KeyframeRequest(bool accepted) {
  std::lock_guard<std::mutex> lock(mutex_);
  ++counters_.keyframe_requests;
  if (accepted)
    requested_recovery_ = frames_.recovery();
  else
    ++counters_.keyframe_failures;
}

TransportMonitor::KeyframeAsk TransportMonitor::AskKeyframe(std::uint64_t recovery) {
  std::lock_guard<std::mutex> lock(mutex_);
  const bool again = recovery == asked_recovery_;
  // An opened encoder's first access unit is an IDR whatever is asked, so
  // there is no request for it to lose, and Encoded ends the claim with the
  // first unit it can read. The frames behind the first submission are
  // submitted while they wait, so they are not counted: they all wait. The
  // opening owes the claim only while it is outstanding, so the middle term
  // decides nothing: it is there to be read.
  if (again && outstanding_ && owed_by_opening_)
    return KeyframeAsk::kWait;
  if (again && (outstanding_ || answered_recovery_ == recovery) && ++waiting_ < 2)
    return KeyframeAsk::kWait;
  asked_recovery_ = recovery;
  waiting_ = 0;
  ++counters_.keyframe_requests;
  requested_recovery_ = recovery;
  if (first_) {
    first_ = false;
    outstanding_ = owed_by_opening_ = true;
    return KeyframeAsk::kServed;
  }
  if (outstanding_ && !again)
    return KeyframeAsk::kServed;
  outstanding_ = true;
  owed_by_opening_ = false;
  return KeyframeAsk::kSet;
}

bool TransportMonitor::AskPictureKeyframe() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (outstanding_ || opening_)
    return false;
  outstanding_ = true;
  owed_by_opening_ = false;
  ++counters_.keyframe_requests;
  requested_recovery_ = frames_.recovery();
  return true;
}

void TransportMonitor::ProbeFailure() noexcept {
  std::lock_guard<std::mutex> lock(mutex_);
  frames_.DiscardPending();
  ClearHistory();
  events_.clear();
  ++counters_.probe_failures;
}

void TransportMonitor::Push(TransportEvent event) {
  if (events_.size() == event_capacity_) {
    events_.pop_front();
    ++counters_.events_dropped;
  }
  events_.push_back(std::move(event));
}

bool TransportMonitor::Encoded(GstBuffer* buffer) {
  std::lock_guard<std::mutex> lock(mutex_);
  GstMapInfo map{};
  std::optional<TransportFrame> frame;
  auto unit = TransportFrames::Unit::kFrame;
  if (buffer && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
    const bool idr = H264AccessUnitHasIdr(map.data, map.size);
    gst_buffer_unmap(buffer, &map);
    // An IDR, kept or not, is the encoder's answer to the request outstanding.
    // A first submission that came back as a delta ends the opening's claim.
    if (idr || owed_by_opening_)
      outstanding_ = false;
    owed_by_opening_ = false;
    frame = frames_.Encoded(GST_BUFFER_PTS(buffer), idr, &unit);
  } else {
    // Unknown compressed output may be a decoder reference; no later delta
    // can be trusted until a newly requested IDR has crossed the RTP boundary.
    frames_.DiscardPending();
    ClearHistory();
    unit = TransportFrames::Unit::kUnknown;
  }
  if (unit == TransportFrames::Unit::kCarrier) {
    // Not a frame: dropped, or sent unreported ahead of its frame.
    if (frame)
      ++counters_.carriers_unlisted;
    return frame.has_value();
  }
  if (unit == TransportFrames::Unit::kReplacement)
    ++counters_.carrier_frames;
  if (!frame) {
    ++counters_.rejected_encoded;
    if (unit == TransportFrames::Unit::kFrame && requested_recovery_ == frames_.recovery())
      ++counters_.keyframe_misses;
    return false;
  }
  ++counters_.encoded;
  if (frame->keyframe) {
    // The recovery has its keyframe. The frames admitted until its last packet
    // has left still need it, and the count of them starts again here: a frame
    // that waited for the keyframe to come back is not held against them.
    answered_recovery_ = frames_.recovery();
    waiting_ = 0;
  }
  Push({TransportEvent::Kind::kEncoded, std::move(*frame)});
  return true;
}

bool TransportMonitor::Rtp(GstBuffer* buffer, uint64_t* marker_sequence) {
  std::lock_guard<std::mutex> lock(mutex_);
  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
  TransportFrames::Packet packet;
  if (buffer && gst_rtp_buffer_map(buffer, GST_MAP_READ, &rtp)) {
    packet = frames_.Rtp(
        GST_BUFFER_PTS(buffer),
        gst_rtp_buffer_get_timestamp(&rtp),
        gst_rtp_buffer_get_ssrc(&rtp),
        gst_rtp_buffer_get_marker(&rtp));
    gst_rtp_buffer_unmap(&rtp);
  } else {
    frames_.DiscardPending();
    ClearHistory();
  }
  if (packet.lost_reference)
    ClearHistory();
  if (!packet.accepted) {
    ++counters_.rejected_rtp;
    return false;
  }
  ++counters_.packets;
  // A carrier that was sent has no identity to report, to hand off or to be
  // presented under: its frame follows with all three.
  if (packet.completed && !packet.completed->carrier) {
    ++counters_.packetized;
    history_.Record(*packet.completed);
    if (marker_sequence) {
      *marker_sequence = pending_handoff_sequence_ = packet.completed->sequence;
    }
    Push({
        TransportEvent::Kind::kPacketized,
        *packet.completed,
        packet.completed->rtp_timestamp,
        packet.completed->ssrc,
    });
  }
  return true;
}

bool TransportMonitor::FilterRtp(GstBufferList* list, uint64_t* marker_sequence) {
  if (!list || !gst_buffer_list_is_writable(list)) {
    ProbeFailure();
    return false;
  }
  for (guint index = 0; index < gst_buffer_list_length(list);) {
    if (Rtp(gst_buffer_list_get(list, index), marker_sequence))
      ++index;
    else
      gst_buffer_list_remove(list, index, 1);
  }
  return gst_buffer_list_length(list) != 0;
}

void TransportMonitor::ConfirmHandoff(uint64_t marker_sequence) {
  if (!marker_sequence)
    return;
  std::lock_guard<std::mutex> lock(mutex_);
  if (marker_sequence == pending_handoff_sequence_) {
    confirmed_sequence_ = marker_sequence;
    pending_handoff_sequence_ = 0;
  }
}

std::optional<PacketFrame> TransportMonitor::ReceiverFrame(
    const std::string& channel,
    uint64_t operation,
    std::optional<uint64_t> sequence) const {
  std::lock_guard<std::mutex> lock(mutex_);
  if (channel != channel_ || operation != operation_)
    return {};
  for (auto it = receiver_frames_.rbegin(); it != receiver_frames_.rend(); ++it) {
    if (!sequence || it->sequence == *sequence) {
      if (it->sequence <= confirmed_sequence_ && GST_CLOCK_TIME_IS_VALID(it->pair_pts))
        return *it;
      return {};
    }
  }
  return {};
}

std::vector<TransportEvent> TransportMonitor::TakeEvents() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<TransportEvent> result;
  result.reserve(events_.size());
  while (!events_.empty()) {
    result.push_back(std::move(events_.front()));
    events_.pop_front();
  }
  return result;
}

TransportCounters TransportMonitor::counters() const {
  std::lock_guard<std::mutex> lock(mutex_);
  auto result = counters_;
  result.history_evicted = history_.evicted();
  return result;
}

std::size_t TransportMonitor::pending() const {
  return frames_.pending();
}

std::optional<PacketFrame> TransportMonitor::Presented(const PacketFrame& receipt) {
  std::lock_guard<std::mutex> lock(mutex_);
  auto result = history_.Presented(receipt);
  if (result) {
    ++counters_.presented;
    presented_ = result;
    if (receiver_frames_.size() == receiver_capacity_)
      receiver_frames_.pop_front();
    receiver_frames_.push_back(*result);
  } else
    ++counters_.rejected_presented;
  return result;
}

std::optional<PacketFrame> TransportMonitor::TakePresented() {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::exchange(presented_, std::nullopt);
}
} // namespace hm::preview
