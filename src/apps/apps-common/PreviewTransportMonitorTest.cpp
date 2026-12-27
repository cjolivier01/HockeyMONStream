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
// An access unit and a packet at a time in milliseconds: a frame's is its sequence.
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
// What a frame that needs a keyframe leaves behind when the encoder keys its
// carrier (`keyed` 1) or the frame itself (2): the counts, the events and the
// identity are one frame's in both, and the page is told the RTP timestamp of
// the access unit that was sent.
bool carried_frame(unsigned keyed) {
  hm::preview::TransportMonitor monitor(4, 8, 4);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a carried preview");
  // Frames 10 ms apart; in this file's milliseconds the frame is at 10 and its carrier at 9.
  auto frame = identity("program", 1, 1);
  frame.presentation_pts = 10 * GST_MSECOND;
  frame.pair_pts = 330 * GST_MSECOND;
  passed &= expect(!monitor.Carry(), "A carrier was admitted before its frame");
  const auto admission = monitor.Admit(&frame);
  passed &= expect(admission.accepted && admission.force_keyframe, "The frame was not admitted");
  monitor.KeyframeRequest(true);
  uint64_t marker = 0;
  // The admission: the carrier, its access unit, and then the frame unless the carrier was it.
  const auto pts = monitor.Carry();
  passed &= expect(pts && *pts == 9 * GST_MSECOND && monitor.Carrying(), "The carrier was not admitted at its time");
  const bool carrier_keyed = keyed == 1;
  passed &= expect(
      encode(monitor, 9, carrier_keyed) == carrier_keyed && !monitor.Carrying(),
      "The carrier was not judged by its access unit");
  if (!carrier_keyed)
    passed &= expect(monitor.TakeEvents().empty(), "A dropped carrier was reported");
  const bool submit = monitor.Release();
  passed &= expect(
      submit == !carrier_keyed, "A frame its carrier had replaced was to be submitted, or one it had not was not");
  if (submit)
    passed &= expect(encode(monitor, 10, true), "The frame behind its carrier was not kept");
  const std::uint64_t sent_at = submit ? 10 : 9;
  GstBuffer* packet = rtp_buffer(sent_at, true);
  passed &= expect(monitor.Rtp(packet, &marker) && marker == 1, "The frame did not reach RTP under its own identity");
  gst_buffer_unref(packet);
  monitor.ConfirmHandoff(marker);
  const auto events = monitor.TakeEvents();
  passed &= expect(
      events.size() == 2 && events[0].kind == hm::preview::TransportEvent::Kind::kEncoded &&
          events[1].kind == hm::preview::TransportEvent::Kind::kPacketized && events[1].frame.sequence == 1 &&
          events[1].frame.presentation_pts == sent_at * GST_MSECOND &&
          events[1].frame.source_pts == 3600 * GST_SECOND + GST_MSECOND &&
          events[1].frame.pair_pts == 330 * GST_MSECOND && !events[1].frame.carrier &&
          events[1].rtp_timestamp == 90000 + sent_at * 90,
      "The frame was not reported once, as itself, under the RTP timestamp of the access unit that was sent");
  passed &= expect(
      monitor.Presented({events[1].frame, events[1].rtp_timestamp, events[1].ssrc}).has_value() &&
          monitor.ReceiverFrame("program", 1, 1),
      "The frame could not be presented under its own identity");
  const auto counters = monitor.counters();
  passed &= expect(
      counters.admitted == 1 && counters.encoded == 1 && counters.packetized == 1 && counters.packets == 1 &&
          counters.rejected_encoded == 0 && counters.rejected_rtp == 0 && counters.keyframe_requests == 1 &&
          counters.presented == 1 && counters.carriers == 1 && counters.carrier_frames == (submit ? 0u : 1u) &&
          counters.carriers_unlisted == 0 && monitor.pending() == 0,
      "A carrier was counted as a frame of its own");
  frame = identity("program", 1, 2);
  frame.presentation_pts = 20 * GST_MSECOND;
  passed &= expect(
      !monitor.Admit(&frame).force_keyframe && !monitor.Carry() && monitor.Release() && encode(monitor, 20, false),
      "The carried frame did not end the recovery");
  return passed;
}
// A carrier that is kept after its frame was released is sent, and the page is told nothing of it.
bool unlisted_carrier() {
  hm::preview::TransportMonitor monitor(4, 8, 4);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a carried preview");
  auto frame = identity("program", 1, 1);
  frame.presentation_pts = 10 * GST_MSECOND;
  monitor.Admit(&frame);
  const auto pts = monitor.Carry();
  passed &= expect(pts && monitor.Release(), "The frame was not released while its carrier was out");
  uint64_t marker = 0;
  GstBuffer* packet = rtp_buffer(9, true);
  passed &= expect(
      encode(monitor, 9, true) && monitor.Rtp(packet, &marker) && marker == 0 && monitor.TakeEvents().empty(),
      "A kept carrier was not sent, or was reported or handed off under an identity");
  gst_buffer_unref(packet);
  // The page can know nothing of it: a receipt that names its packet is refused.
  hm::preview::PacketFrame guess{};
  guess.channel = "program";
  guess.operation = guess.sequence = guess.peer = 1;
  guess.rtp_timestamp = 90000 + 9 * 90;
  guess.ssrc = 456;
  passed &= expect(!monitor.Presented(guess), "An unlisted carrier was presentable");
  packet = rtp_buffer(10, true);
  passed &= expect(
      encode(monitor, 10, false) && monitor.Rtp(packet, &marker) && marker == 1,
      "The frame after a kept carrier did not reach RTP");
  gst_buffer_unref(packet);
  const auto events = monitor.TakeEvents();
  const auto counters = monitor.counters();
  passed &= expect(
      events.size() == 2 && events[1].frame.presentation_pts == 10 * GST_MSECOND && counters.admitted == 1 &&
          counters.encoded == 1 && counters.packetized == 1 && counters.packets == 2 && counters.carriers == 1 &&
          counters.carrier_frames == 0 && counters.carriers_unlisted == 1 && counters.rejected_encoded == 0,
      "An unlisted carrier changed what is reported or counted of its frame");
  return passed;
}
// A rejected frame is one of three things. One that was in the encoder when
// its peer or route went is nobody's when it comes back. One the ledger lists
// came back as a delta while a keyframe was needed: before anything asked for
// that keyframe it is what a closed endpoint's frames are, and after, it is a
// frame that a request the encoder had not answered cost. Only that is a miss.
bool missed_keyframe() {
  hm::preview::TransportMonitor monitor(4, 8, 4);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a preview");
  auto frame = identity("program", 1, 1);
  frame.presentation_pts = 10 * GST_MSECOND;
  monitor.Admit(&frame);
  passed &= expect(monitor.SetPeer(2), "Cannot replace the peer");
  // The next peer's first frame has asked by the time the access unit of the
  // frame before it comes back.
  frame = identity("program", 1, 2);
  frame.presentation_pts = 20 * GST_MSECOND;
  monitor.Admit(&frame);
  monitor.KeyframeRequest(true);
  passed &= expect(!encode(monitor, 10, false), "A frame outlived its peer");
  auto counters = monitor.counters();
  passed &= expect(
      counters.rejected_encoded == 1 && counters.keyframe_misses == 0,
      "A frame that was in the encoder when its peer went was counted as a missed keyframe");
  // The same at a route change, and for a frame that came back keyed.
  passed &= expect(monitor.Select("source0", 2) && !encode(monitor, 20, true), "A frame outlived its route");
  counters = monitor.counters();
  passed &= expect(
      counters.rejected_encoded == 2 && counters.keyframe_misses == 0,
      "A frame that was in the encoder when its route went was counted as a missed keyframe");
  // A listed frame that nothing asked a keyframe for, as while the endpoint is
  // closed: rejected, and no request's miss.
  frame = identity("source0", 2, 3);
  frame.presentation_pts = 30 * GST_MSECOND;
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && !encode(monitor, 30, false),
      "A delta was kept while a keyframe was needed");
  counters = monitor.counters();
  passed &= expect(
      counters.rejected_encoded == 3 && counters.keyframe_misses == 0,
      "A frame that no request had been made for was counted as a missed keyframe");
  // Asked for: a carrier that comes back as a delta is no frame, and its frame
  // behind it, listed and a delta too, is the miss. The request cost it.
  frame = identity("source0", 2, 4);
  frame.presentation_pts = 40 * GST_MSECOND;
  passed &= expect(monitor.Admit(&frame).force_keyframe, "The recovery ended without a keyframe");
  monitor.KeyframeRequest(true);
  passed &= expect(
      monitor.Carry() && !encode(monitor, 39, false) && monitor.Release() && !encode(monitor, 40, false),
      "A delta was kept while a keyframe was needed");
  counters = monitor.counters();
  passed &= expect(
      counters.rejected_encoded == 4 && counters.keyframe_misses == 1 && counters.carriers == 1 &&
          counters.carriers_unlisted == 0,
      "A listed frame that came back as a delta after its keyframe was asked for was not counted as one miss");
  // A route change while a frame is carried: the carrier and the frame behind
  // it both come back as nobody's. Two rejected access units of one frame,
  // and no miss.
  frame = identity("source0", 2, 5);
  frame.presentation_pts = 50 * GST_MSECOND;
  monitor.Admit(&frame);
  monitor.KeyframeRequest(true);
  passed &= expect(
      monitor.Carry() && monitor.Select("program", 3) && !encode(monitor, 49, false) && monitor.Release() &&
          !encode(monitor, 50, true),
      "A carried frame outlived its route");
  counters = monitor.counters();
  passed &= expect(
      counters.rejected_encoded == 6 && counters.keyframe_misses == 1 && counters.carriers == 2 &&
          counters.carriers_unlisted == 0 && counters.carrier_frames == 0,
      "A frame and its carrier that were in the encoder when their route went were not two rejected access units");
  // A request that was refused asked for nothing.
  frame = identity("program", 3, 6);
  frame.presentation_pts = 60 * GST_MSECOND;
  monitor.Admit(&frame);
  monitor.KeyframeRequest(false);
  passed &= expect(
      !encode(monitor, 60, false) && monitor.counters().keyframe_misses == 1 &&
          monitor.counters().keyframe_failures == 1,
      "A refused request's frame was counted as a miss of the encoder's");
  return passed;
}
// An IDR that is owed is not asked for again. The encoder's property is set
// once for a request, and not again until an IDR access unit has come back: a
// recovery or a receiver's report that finds a request outstanding is served
// by it. An encoder's first submission since it was opened is owed an IDR
// without any request. Behind a request the property was set for, the second
// frame that still needs the keyframe asks again whatever is outstanding
// (behind an opened encoder's first submission no frame does: opening_burst),
// and a request that was spent on a frame nobody was sent is made again at
// once.
bool outstanding_request() {
  using Ask = hm::preview::TransportMonitor::KeyframeAsk;
  hm::preview::TransportMonitor monitor(4, 8, 4);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a preview that asks");
  const auto requests = [&] { return monitor.counters().keyframe_requests; };
  // The stream's first submission: it asks, and sets nothing. So does a report meanwhile.
  auto frame = identity("program", 1, 1);
  const auto first = monitor.Admit(&frame);
  passed &= expect(
      first.force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kServed && requests() == 1,
      "A stream's first frame set the property, or was not counted as asked");
  passed &= expect(!monitor.AskPictureKeyframe() && requests() == 1, "A report before the stream's first IDR asked");
  passed &= expect(encode(monitor, 1, true), "The stream's first IDR was not kept");
  // A recovery after it sets the property; its next frame waits; the one after that asks again.
  passed &= expect(monitor.SetPeer(2), "Cannot replace the peer");
  frame = identity("program", 1, 2);
  const auto second = monitor.Admit(&frame);
  passed &= expect(
      second.force_keyframe && monitor.AskKeyframe(second.recovery) == Ask::kSet && requests() == 2,
      "A recovery's first frame did not make and count the request");
  passed &= expect(
      monitor.AskKeyframe(second.recovery) == Ask::kWait && requests() == 2, "The frame after a request asked again");
  passed &= expect(
      monitor.AskKeyframe(second.recovery) == Ask::kSet && requests() == 3,
      "The second frame that still needed the keyframe did not make the request again");
  // A newer recovery, and a receiver's report, while that request is unanswered.
  passed &= expect(monitor.SetPeer(3), "Cannot replace the peer again");
  frame = identity("program", 1, 3);
  const auto third = monitor.Admit(&frame);
  passed &= expect(
      third.force_keyframe && third.recovery != second.recovery &&
          monitor.AskKeyframe(third.recovery) == Ask::kServed && requests() == 4,
      "A recovery that found a request outstanding set the property again, or was not counted as asked");
  passed &= expect(
      !monitor.AskPictureKeyframe() && requests() == 4,
      "A report that found a request outstanding made or counted one of its own");
  // The frame the served recovery asked for is a miss when it comes back as a delta.
  passed &= expect(
      !encode(monitor, 3, false) && monitor.counters().keyframe_misses == 1,
      "A frame served by an outstanding request was not counted as that recovery's miss");
  // A delta answers nothing; an IDR does, kept or not.
  passed &= expect(!monitor.AskPictureKeyframe(), "A delta access unit answered a request");
  // An IDR nobody lists answers the request without giving this recovery its
  // keyframe: the request is spent, and the recovery's next frame asks again
  // at once. The frame after that one waits for it.
  encode(monitor, 98, true);
  passed &= expect(
      monitor.AskKeyframe(third.recovery) == Ask::kSet && requests() == 5,
      "A recovery whose request was spent on a frame nobody was sent waited a frame before it asked again");
  passed &= expect(
      monitor.AskKeyframe(third.recovery) == Ask::kWait && requests() == 5,
      "The frame after a request that is outstanding asked again");
  // A report's request serves the recovery that follows it.
  passed &= expect(monitor.SetPeer(4), "Cannot replace the peer a third time");
  encode(monitor, 99, true);
  passed &= expect(
      monitor.AskPictureKeyframe() && requests() == 6, "A report after the IDR did not make and count a request");
  frame = identity("program", 1, 4);
  const auto fourth = monitor.Admit(&frame);
  passed &= expect(
      monitor.AskKeyframe(fourth.recovery) == Ask::kServed && requests() == 7,
      "A recovery that found a report's request outstanding set the property again");
  passed &= expect(encode(monitor, 4, true), "The IDR of the report's request was not kept as the recovery's");
  passed &= expect(monitor.SetPeer(5), "Cannot replace the peer a fourth time");
  frame = identity("program", 1, 5);
  const auto fifth = monitor.Admit(&frame);
  passed &= expect(
      monitor.AskKeyframe(fifth.recovery) == Ask::kSet && requests() == 8,
      "A recovery after the IDR did not set the property");
  // An encoder that was closed and opened again owes its first submission an
  // IDR as a new one does. Should that submission come back as a delta, the
  // claim ends with it and the next frame sets the property.
  passed &= expect(
      monitor.Select("", 2) && monitor.ResetMediaEpoch() && monitor.Select("program", 3),
      "Cannot reset the stopped preview");
  frame = identity("program", 3, 6);
  const auto reopened = monitor.Admit(&frame);
  passed &= expect(
      reopened.force_keyframe && monitor.AskKeyframe(reopened.recovery) == Ask::kServed && requests() == 9,
      "A reopened encoder's first frame set the property, or was not counted as asked");
  passed &= expect(
      !encode(monitor, 6, false) && monitor.counters().keyframe_misses == 2,
      "A first submission that came back as a delta was not the miss of the frame that asked");
  frame = identity("program", 3, 7);
  const auto next = monitor.Admit(&frame);
  passed &= expect(
      next.recovery == reopened.recovery && monitor.AskKeyframe(next.recovery) == Ask::kSet && requests() == 10,
      "The frame after a first submission that came back as a delta did not set the property");
  return passed;
}
bool packet(hm::preview::TransportMonitor& monitor, std::uint64_t sequence, bool marker = true) {
  GstBuffer* buffer = rtp_buffer(sequence, marker);
  const bool result = monitor.Rtp(buffer);
  gst_buffer_unref(buffer);
  return result;
}
// A recovery's keyframe that has been kept still has to leave: the need for it
// ends with its last packet, and a frame admitted until then still needs it.
// It waits, since the keyframe exists. The count of frames that still need the
// keyframe starts again when it is kept, so a frame that waited for it to come
// back is not held against the one admitted while its packets leave: three
// frames admitted inside one keyframe's way out, as after a seek while the
// preview plays, make one IDR. The second frame behind a kept keyframe asks
// again, for a keyframe that was lost on its way.
bool kept_keyframe() {
  using Ask = hm::preview::TransportMonitor::KeyframeAsk;
  hm::preview::TransportMonitor monitor(8, 16, 8);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a preview that asks");
  const auto requests = [&] { return monitor.counters().keyframe_requests; };
  // One frame behind the stream's first keyframe, which is back and has not left.
  auto frame = identity("program", 1, 1);
  const auto first = monitor.Admit(&frame);
  passed &= expect(
      first.force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kServed && encode(monitor, 1, true),
      "The stream's first frame was not its kept IDR");
  frame = identity("program", 1, 2);
  const auto behind = monitor.Admit(&frame);
  passed &= expect(
      behind.force_keyframe && behind.recovery == first.recovery,
      "A frame admitted before the keyframe's last packet had left did not still need it");
  passed &= expect(
      monitor.AskKeyframe(behind.recovery) == Ask::kWait && requests() == 1,
      "A frame admitted behind a kept keyframe, before its last packet had left, asked for another");
  frame = identity("program", 1, 3);
  passed &= expect(
      packet(monitor, 1) && !monitor.Admit(&frame).force_keyframe,
      "A frame admitted after the keyframe's last packet had left still needed one");
  // The same behind a recovery's own request.
  passed &= expect(monitor.SetPeer(2), "Cannot replace the peer");
  frame = identity("program", 1, 4);
  const auto recovery = monitor.Admit(&frame);
  passed &= expect(
      recovery.force_keyframe && monitor.AskKeyframe(recovery.recovery) == Ask::kSet && requests() == 2 &&
          encode(monitor, 4, true),
      "A recovery's first frame was not its requested, kept IDR");
  frame = identity("program", 1, 5);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(recovery.recovery) == Ask::kWait && requests() == 2,
      "A frame admitted behind a recovery's kept keyframe asked for another");
  // The second frame behind it asks again: the keyframe may have been lost on its way.
  frame = identity("program", 1, 6);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(recovery.recovery) == Ask::kSet && requests() == 3,
      "The second frame admitted behind a kept keyframe that had not left did not ask again");
  // A burst behind a recovery's own request (the IDR nobody lists answers
  // the request the last frame made): the first frame sets the property, the
  // second waits for the IDR to come back, the IDR is kept, and the third,
  // admitted before its last packet has left, waits too. Its last packet
  // leaves, and nothing asks.
  encode(monitor, 98, true);
  passed &= expect(monitor.SetPeer(3), "Cannot replace the peer again");
  frame = identity("program", 1, 7);
  const auto burst = monitor.Admit(&frame);
  passed &= expect(
      burst.force_keyframe && monitor.AskKeyframe(burst.recovery) == Ask::kSet && requests() == 4,
      "A recovery's first frame did not make and count the request");
  frame = identity("program", 1, 8);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(burst.recovery) == Ask::kWait && requests() == 4,
      "The frame behind a recovery's first asked before its IDR was back");
  passed &= expect(encode(monitor, 7, true), "The recovery's IDR was not kept");
  frame = identity("program", 1, 9);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(burst.recovery) == Ask::kWait && requests() == 4,
      "The third frame of a burst, admitted behind the kept IDR before its last packet had left, asked for a second "
      "IDR: the frame that waited for the IDR to come back was counted against it");
  frame = identity("program", 1, 10);
  passed &= expect(
      packet(monitor, 7) && !monitor.Admit(&frame).force_keyframe && requests() == 4,
      "A frame admitted after the burst's IDR had left still needed a keyframe");
  return passed;
}

// The burst a stream starts with. An opened encoder's first access unit is an
// IDR whatever is asked, so the frames admitted before a unit is back all
// wait, however many, and so does a receiver's report: nothing is set and one
// IDR is made. Behind that IDR, once it is kept, one frame waits while its
// packets leave and the second asks again, as behind any kept keyframe.
bool opening_burst() {
  using Ask = hm::preview::TransportMonitor::KeyframeAsk;
  hm::preview::TransportMonitor monitor(8, 16, 8);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a preview that asks");
  const auto requests = [&] { return monitor.counters().keyframe_requests; };
  auto frame = identity("program", 1, 1);
  const auto first = monitor.Admit(&frame);
  passed &= expect(
      first.force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kServed && requests() == 1,
      "A stream's first frame set the property, or was not counted as asked");
  for (std::uint64_t sequence = 2; sequence <= 4; ++sequence) {
    frame = identity("program", 1, sequence);
    passed &= expect(
        monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kWait && requests() == 1,
        "A frame behind an opened encoder's first submission asked before an access unit was back: the opening owes "
        "that unit an IDR and has no request to lose");
  }
  passed &= expect(
      !monitor.AskPictureKeyframe() && requests() == 1,
      "A report asked while frames waited behind an opened encoder's first submission");
  passed &= expect(encode(monitor, 1, true), "The stream's first IDR was not kept");
  frame = identity("program", 1, 5);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kWait && requests() == 1,
      "The frame admitted behind the opening's kept IDR, before its last packet had left, asked for another");
  frame = identity("program", 1, 6);
  passed &= expect(
      monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(first.recovery) == Ask::kSet && requests() == 2,
      "The second frame admitted behind the opening's kept IDR, which had not left, did not ask again");
  // What ends the wait is the first access unit that can be read, whatever it
  // is. A reopened encoder whose first unit is a delta: the frames behind the
  // first wait for it, and the frame after it sets the property at once.
  passed &= expect(
      monitor.Select("", 2) && monitor.ResetMediaEpoch() && monitor.Select("program", 3),
      "Cannot reset the stopped preview");
  frame = identity("program", 3, 7);
  const auto reopened = monitor.Admit(&frame);
  passed &= expect(
      reopened.force_keyframe && monitor.AskKeyframe(reopened.recovery) == Ask::kServed && requests() == 3,
      "A reopened encoder's first frame set the property, or was not counted as asked");
  for (std::uint64_t sequence = 8; sequence <= 9; ++sequence) {
    frame = identity("program", 3, sequence);
    passed &= expect(
        monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(reopened.recovery) == Ask::kWait && requests() == 3,
        "A frame behind a reopened encoder's first submission asked before an access unit was back");
  }
  passed &= expect(!encode(monitor, 7, false), "A first submission that came back as a delta was kept");
  frame = identity("program", 3, 10);
  const auto next = monitor.Admit(&frame);
  passed &= expect(
      next.force_keyframe && next.recovery == reopened.recovery && monitor.AskKeyframe(next.recovery) == Ask::kSet &&
          requests() == 4,
      "The frame after a first access unit that was a delta did not set the property at once");
  // A unit that cannot be read ends nothing: it discards what was admitted,
  // the claim stays, and the frames of the recovery that follows go on
  // waiting, with a report, until a unit that can be read is back.
  passed &= expect(
      monitor.Select("", 4) && monitor.ResetMediaEpoch() && monitor.Select("program", 5),
      "Cannot reset the stopped preview again");
  frame = identity("program", 5, 11);
  const auto unread = monitor.Admit(&frame);
  passed &= expect(
      unread.force_keyframe && monitor.AskKeyframe(unread.recovery) == Ask::kServed && requests() == 5,
      "A reopened encoder's first frame set the property, or was not counted as asked, the second time");
  passed &= expect(!monitor.Encoded(nullptr), "An access unit that could not be read was kept");
  frame = identity("program", 5, 12);
  const auto after = monitor.Admit(&frame);
  passed &= expect(
      after.force_keyframe && after.recovery != unread.recovery &&
          monitor.AskKeyframe(after.recovery) == Ask::kServed && requests() == 6,
      "The recovery after an access unit that could not be read was not served by the opening's claim");
  for (std::uint64_t sequence = 13; sequence <= 14; ++sequence) {
    frame = identity("program", 5, sequence);
    passed &= expect(
        monitor.Admit(&frame).force_keyframe && monitor.AskKeyframe(after.recovery) == Ask::kWait && requests() == 6,
        "A frame asked behind an opening's claim that an access unit nobody could read had left outstanding");
  }
  passed &= expect(
      !monitor.AskPictureKeyframe() && requests() == 6,
      "A report asked behind an opening's claim that an access unit nobody could read had left outstanding");
  passed &= expect(!encode(monitor, 12, false), "A delta was kept while a keyframe was needed");
  frame = identity("program", 5, 15);
  const auto mended = monitor.Admit(&frame);
  passed &= expect(
      mended.force_keyframe && monitor.AskKeyframe(mended.recovery) == Ask::kSet && requests() == 7,
      "The frame after the first access unit that could be read did not set the property at once");
  return passed;
}
// An encoder that has just been opened owes its first submission an IDR, so a
// receiver's report before that submission asks for nothing: at a stream's
// start, and after the encoder was opened again.
bool report_before_first_frame() {
  hm::preview::TransportMonitor monitor(4, 8, 4);
  bool passed = expect(monitor.Select("program", 1) && monitor.SetPeer(1), "Cannot start a preview that asks");
  const auto requests = [&] { return monitor.counters().keyframe_requests; };
  passed &= expect(
      !monitor.AskPictureKeyframe() && requests() == 0,
      "A report before a stream's first frame asked: the opened encoder owes that frame an IDR");
  // The stream runs, and a report then asks, so the next refusal is the opening's.
  auto frame = identity("program", 1, 1);
  const auto first = monitor.Admit(&frame);
  passed &= expect(
      monitor.AskKeyframe(first.recovery) == hm::preview::TransportMonitor::KeyframeAsk::kServed &&
          encode(monitor, 1, true) && packet(monitor, 1),
      "The stream's first frame was not sent as its IDR");
  passed &= expect(monitor.AskPictureKeyframe() && requests() == 2, "A report while the stream ran did not ask");
  encode(monitor, 98, true);
  passed &= expect(
      monitor.Select("", 2) && monitor.ResetMediaEpoch() && monitor.Select("program", 3),
      "Cannot reset the stopped preview");
  passed &= expect(
      !monitor.AskPictureKeyframe() && requests() == 2,
      "A report between the reset and the first frame asked: the reopened encoder owes that frame an IDR");
  return passed;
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
  passed &= expect(carried_frame(1), "A frame whose carrier the encoder keyed changed the ledger");
  passed &= expect(carried_frame(2), "A frame the encoder keyed behind its carrier changed the ledger");
  passed &= expect(unlisted_carrier(), "A carrier kept after its frame was released changed the ledger");
  passed &= expect(missed_keyframe(), "A missed keyframe was not told from a frame in flight");
  passed &= expect(outstanding_request(), "A request was made again while one was outstanding");
  passed &= expect(kept_keyframe(), "A frame behind a keyframe that was kept and had not left asked for another");
  passed &= expect(opening_burst(), "A frame behind an opened encoder's first submission asked, or never did");
  passed &= expect(report_before_first_frame(), "A report asked before an opened encoder's first frame");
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
