#include "hstream/src/apps/apps-common/PreviewTransportMonitor.h"

#include <gst/rtp/gstrtpbuffer.h>

#include <iostream>
#include <stdexcept>

namespace {
bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}
hm::preview::FrameIdentityMeta identity(const char* channel, std::uint64_t operation, std::uint64_t sequence) {
  hm::preview::FrameIdentityMeta result{};
  result.channel = const_cast<char*>(channel);
  result.operation = operation;
  result.sequence = sequence;
  result.source_pts = 3600 * GST_SECOND + sequence * GST_MSECOND;
  result.presentation_pts = sequence * GST_MSECOND;
  return result;
}
bool encode(hm::preview::TransportMonitor& monitor, std::uint64_t sequence, bool idr) {
  const guint8 bytes[]{0, 0, 0, 1, static_cast<guint8>(idr ? 0x65 : 0x41), 0x80};
  GstBuffer* buffer = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
  gst_buffer_fill(buffer, 0, bytes, sizeof(bytes));
  GST_BUFFER_PTS(buffer) = sequence * GST_MSECOND;
  const bool result = monitor.Encoded(buffer);
  gst_buffer_unref(buffer);
  return result;
}
GstBuffer* rtp_buffer(std::uint64_t sequence, bool marker) {
  GstBuffer* buffer = gst_rtp_buffer_new_allocate(2, 0, 0);
  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
  gst_rtp_buffer_map(buffer, GST_MAP_WRITE, &rtp);
  gst_rtp_buffer_set_timestamp(&rtp, 90000 + sequence * 90);
  gst_rtp_buffer_set_ssrc(&rtp, 456);
  gst_rtp_buffer_set_marker(&rtp, marker);
  gst_rtp_buffer_unmap(&rtp);
  GST_BUFFER_PTS(buffer) = sequence * GST_MSECOND;
  return buffer;
}
bool packet(hm::preview::TransportMonitor& monitor, std::uint64_t sequence, bool marker = true) {
  GstBuffer* buffer = rtp_buffer(sequence, marker);
  const bool result = monitor.Rtp(buffer);
  gst_buffer_unref(buffer);
  return result;
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  bool passed = true;
  try {
    hm::preview::TransportMonitor invalid(0, 2, 4);
    passed &= expect(false, "Zero transport capacity was admitted");
  } catch (const std::invalid_argument&) {
  }
  {
    hm::preview::TransportMonitor gate(4, 8, 4);
    passed &= expect(gate.Select("stitched", 1) && gate.SetPeer(1), "Cannot start queued preview");
    auto send = [&](uint64_t sequence, bool acknowledge) {
      auto frame = identity("stitched", 1, sequence);
      frame.pair_pts = sequence * 33 * GST_MSECOND;
      passed &= expect(
          gate.Admit(&frame).accepted && encode(gate, sequence, sequence == 1 || sequence == 9),
          "Cannot queue picture");
      auto* packet = rtp_buffer(sequence, true);
      uint64_t marker = 0;
      passed &= expect(gate.Rtp(packet, &marker) && marker == sequence, "Missing final packet");
      gst_buffer_unref(packet);
      auto event = gate.TakeEvents().back();
      hm::preview::PacketFrame receipt{event.frame, event.rtp_timestamp, event.ssrc};
      if (acknowledge) {
        passed &= expect(gate.Presented(receipt).has_value(), "Valid receiver receipt rejected");
        passed &= expect(!gate.ReceiverFrame("stitched", 1, sequence), "Accepted a receipt before the marker left");
      }
      gate.ConfirmHandoff(marker);
      return receipt;
    };
    send(1, false);
    passed &= expect(!gate.ReceiverFrame("stitched", 1), "Sender handoff masqueraded as browser presentation");
    send(2, true);
    const auto third = send(3, false);
    const auto shown = gate.ReceiverFrame("stitched", 1);
    passed &= expect(
        shown && shown->sequence == 2 && shown->pair_pts == 66 * GST_MSECOND && gate.TakePresented() &&
            !gate.TakePresented() && gate.ReceiverFrame("stitched", 1, 2) && !gate.ReceiverFrame("program", 1) &&
            !gate.ReceiverFrame("stitched", 1, 3),
        "Queued but unpresented last picture advanced the scoreboard or TakePresented drained it");
    passed &= expect(
        gate.Presented(third) && gate.ReceiverFrame("stitched", 1, 2) && gate.ReceiverFrame("stitched", 1, 3),
        "A late receiver callback lost the paused lookup");
    send(4, true);
    send(5, true);
    send(6, true);
    passed &= expect(
        !gate.ReceiverFrame("stitched", 1, 2) && gate.ReceiverFrame("stitched", 1, 3),
        "Accepted receiver history exceeded its bound or evicted a newer picture");
    auto seventh = identity("stitched", 1, 7);
    auto eighth = identity("stitched", 1, 8);
    passed &= expect(
        gate.Admit(&seventh).accepted && encode(gate, 7, false) && gate.Admit(&eighth).accepted &&
            encode(gate, 8, false) && !packet(gate, 8) && !gate.ReceiverFrame("stitched", 1) &&
            !gate.ReceiverFrame("stitched", 1, 6),
        "A lost reference retained the previous receiver receipt");
    send(9, true);
    gate.SetPeer(2);
    gate.ConfirmHandoff(9);
    passed &= expect(!gate.ReceiverFrame("stitched", 1, 9), "Validated picture survived a peer change");
  }
  hm::preview::TransportMonitor monitor(1, 2, 4);
  passed &= expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Initial binding failed");
  auto frame = identity("program", 1, 1);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && encode(monitor, 1, true) && packet(monitor, 1, false),
      "Initial IDR admission failed");
  passed &= expect(
      monitor.Select("", 2) && !packet(monitor, 1) && !monitor.Admit(&frame).accepted && monitor.TakeEvents().empty(),
      "Render off retained an old marker, raw frame or event");
  passed &= expect(monitor.Select("source0", 3) && !monitor.Select("program", 1), "Route fencing failed");
  frame = identity("source0", 3, 2);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && encode(monitor, 2, true) && packet(monitor, 2),
      "Replacement route failed to recover");
  auto events = monitor.TakeEvents();
  passed &= expect(
      events.size() == 2 && events[0].kind == hm::preview::TransportEvent::Kind::kEncoded &&
          events[1].kind == hm::preview::TransportEvent::Kind::kPacketized && events[1].frame.peer == 1 &&
          events[1].frame.operation == 3 && events[1].frame.source_pts == 3600 * GST_SECOND + 2 * GST_MSECOND &&
          events[1].frame.presentation_pts == 2 * GST_MSECOND && events[1].rtp_timestamp == 90180 &&
          events[1].ssrc == 456,
      "Sender events lost exact source/presentation/RTP identity");
  frame = identity("source0", 3, 3);
  passed &= expect(
      monitor.Admit(&frame).accepted && encode(monitor, 3, false) && monitor.SetPeer(2) && !monitor.SetPeer(1) &&
          !packet(monitor, 3) && monitor.TakeEvents().empty(),
      "Peer replacement leaked old output/events");
  frame = identity("source0", 3, 4);
  passed &= expect(monitor.Admit(&frame).force_keyframe && encode(monitor, 4, true), "New peer IDR failed");
  frame = identity("source0", 3, 5);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && !packet(monitor, 4) && !encode(monitor, 5, false),
      "Backlog eviction admitted a missing reference");
  for (std::uint64_t sequence = 6; sequence < 30; ++sequence) {
    frame = identity("source0", 3, sequence);
    passed &= expect(
        monitor.Admit(&frame).accepted && encode(monitor, sequence, sequence == 6) && packet(monitor, sequence),
        "Recovery/continuous compressed stream failed");
  }
  events = monitor.TakeEvents();
  passed &= expect(
      events.size() == 2 && events.back().frame.sequence == 29 && events.back().frame.peer == 2 &&
          monitor.TakeEvents().empty() && monitor.counters().events_dropped >= 46,
      "Unpolled sender events were not bounded or latest identity was lost");
  monitor.KeyframeRequest(false);
  passed &= expect(
      monitor.counters().keyframe_requests == 1 && monitor.counters().keyframe_failures == 1 &&
          monitor.counters().rejected_raw > 0 && monitor.counters().rejected_encoded > 0 &&
          monitor.counters().rejected_rtp > 0,
      "Transport rejection counters lost failed work");
  frame = identity("source0", 3, 30);
  passed &= expect(
      monitor.Admit(&frame).accepted && encode(monitor, 30, false) && !monitor.Rtp(nullptr),
      "Missing compressed packet was admitted");
  frame = identity("source0", 3, 31);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && !packet(monitor, 30) && !encode(monitor, 31, false),
      "Unreadable RTP did not invalidate the reference chain");
  frame = identity("source0", 3, 32);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && encode(monitor, 32, true) && packet(monitor, 32),
      "Unreadable RTP recovery failed");
  monitor.ProbeFailure();
  frame = identity("source0", 3, 33);
  passed &= expect(
      monitor.counters().probe_failures == 1 && monitor.Admit(&frame).force_keyframe,
      "Exceptional probe loss did not require a fresh IDR");
  monitor.TakeEvents();
  passed &= expect(encode(monitor, 33, true), "Mixed-list IDR was not encoded");
  GstBufferList* packets = gst_buffer_list_new();
  gst_buffer_list_add(packets, rtp_buffer(33, true));
  gst_buffer_list_add(packets, rtp_buffer(30, true));
  passed &= expect(
      monitor.FilterRtp(packets) && gst_buffer_list_length(packets) == 1 &&
          GST_BUFFER_PTS(gst_buffer_list_get(packets, 0)) == 33 * GST_MSECOND,
      "A stale packet caused an accepted IDR to disappear from a mixed list");
  gst_buffer_list_unref(packets);
  events = monitor.TakeEvents();
  passed &= expect(
      events.size() == 2 && events.back().frame.sequence == 33 &&
          events.back().kind == hm::preview::TransportEvent::Kind::kPacketized,
      "Mixed-list delivery lost its accepted IDR identity");
  hm::preview::TransportMonitor epochs(4, 8, 8);
  auto before = identity("program", 1, 1);
  before.presentation_pts = 60 * GST_SECOND;
  passed &= expect(
      epochs.SetPeer(1) && epochs.Select("program", 1) && epochs.Admit(&before).accepted &&
          encode(epochs, 60000, true) && packet(epochs, 60000) && !epochs.ResetMediaEpoch(),
      "Active preview epoch reset was admitted");
  passed &= expect(
      epochs.Select("", 2) && epochs.ResetMediaEpoch() && epochs.TakeEvents().empty() && !packet(epochs, 60000) &&
          epochs.SetPeer(2) && epochs.Select("program", 3) && !epochs.Admit(&before).accepted,
      "Stopped media reset retained old output or lost identity fences");
  auto after = identity("program", 3, 2);
  after.presentation_pts = 0;
  passed &= expect(
      epochs.Admit(&after).force_keyframe && !encode(epochs, 0, false),
      "New media clock was rejected or old decoder references survived reset");
  after.sequence = 3;
  after.presentation_pts = 33 * GST_MSECOND;
  passed &= expect(
      epochs.Admit(&after).force_keyframe && encode(epochs, 33, true) && packet(epochs, 33) && !epochs.SetPeer(1) &&
          !epochs.Select("program", 1),
      "Replacement media did not resume through exact encoded/RTP boundaries");
  return passed ? 0 : 1;
}
