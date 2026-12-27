#include "hstream/src/apps/apps-common/PreviewTransportFrames.h"

#include <iostream>

namespace {
bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}
hm::preview::FrameIdentityMeta frame(const char* channel, std::uint64_t operation, std::uint64_t sequence) {
  hm::preview::FrameIdentityMeta value{};
  value.channel = const_cast<char*>(channel);
  value.operation = operation;
  value.sequence = sequence;
  value.source_pts = (1000 - sequence) * GST_SECOND; // Source time deliberately moves backward.
  value.presentation_pts = sequence * GST_MSECOND;
  return value;
}
} // namespace

int main() {
  hm::preview::TransportFrames ledger(3);
  bool passed = expect(!ledger.Admit(frame("program", 1, 1)).accepted, "Admitted an unbound peer");
  const std::uint8_t idr[]{0, 0, 0, 1, 0x67, 0x12, 0, 0, 1, 0x65, 0x99};
  const std::uint8_t ordinary_intra[]{0, 0, 1, 0x41, 0x12, 0, 0, 0, 1, 0x06, 0x99};
  passed &= expect(
      hm::preview::H264AccessUnitHasIdr(idr, sizeof(idr)) &&
          !hm::preview::H264AccessUnitHasIdr(ordinary_intra, sizeof(ordinary_intra)) &&
          !hm::preview::H264AccessUnitHasIdr(idr, 4) && !hm::preview::H264AccessUnitHasIdr(nullptr, 1),
      "Access-unit IDR admission accepted a non-IDR or truncated packet");
  passed &= expect(ledger.SetPeer(1) && !ledger.SetPeer(1) && !ledger.SetPeer(0), "Peer generations were not fenced");
  auto admission = ledger.Admit(frame("program", 1, 1));
  passed &= expect(admission.accepted && admission.force_keyframe, "First peer frame did not request an IDR");
  passed &= expect(!ledger.Encoded(GST_MSECOND, false), "Initial delta frame was admitted");
  passed &= expect(!ledger.Rtp(GST_MSECOND, 123, 456, true).accepted, "Rejected delta frame reached RTP");
  admission = ledger.Admit(frame("program", 1, 2));
  passed &= expect(admission.accepted && admission.force_keyframe, "Missing IDR was not retried");
  auto encoded = ledger.Encoded(2 * GST_MSECOND, true);
  passed &= expect(
      encoded && encoded->peer == 1 && encoded->source_pts == 998 * GST_SECOND,
      "Encoded identity lost the independent source timeline");
  passed &= expect(!ledger.Encoded(2 * GST_MSECOND, true), "Duplicate encoded notification was admitted");
  auto packet = ledger.Rtp(2 * GST_MSECOND, 0xfffffffe, 456, false);
  passed &= expect(
      packet.accepted && !packet.completed && ledger.pending() == 1,
      "RTP identity completed before the access-unit marker");
  packet = ledger.Rtp(2 * GST_MSECOND, 0xfffffffe, 456, true);
  passed &= expect(
      packet.accepted && packet.completed && packet.completed->rtp_timestamp == 0xfffffffe &&
          packet.completed->ssrc == 456 && packet.completed->operation == 1 && ledger.pending() == 0,
      "RTP marker did not publish exact identity");
  passed &=
      expect(!ledger.Rtp(2 * GST_MSECOND, 0xfffffffe, 456, true).accepted, "Duplicate packet marker was admitted");
  admission = ledger.Admit(frame("program", 1, 3));
  passed &= expect(admission.accepted && !admission.force_keyframe, "Stable route requested an unnecessary IDR");
  admission = ledger.Admit(frame("source0", 2, 4));
  passed &= expect(
      admission.accepted && admission.force_keyframe && !ledger.Encoded(3 * GST_MSECOND, true),
      "New route retained an old route's delayed encoding");
  passed &= expect(
      !ledger.Admit(frame("program", 1, 5)).accepted && !ledger.Admit(frame("program", 2, 5)).accepted &&
          !ledger.Admit(frame("source0", 2, 4)).accepted,
      "Stale/conflicting route identity was admitted");
  passed &= expect(ledger.Encoded(4 * GST_MSECOND, true).has_value(), "New route IDR was lost");
  passed &= expect(
      ledger.SetPeer(2) && !ledger.Rtp(4 * GST_MSECOND, 100, 456, true).accepted,
      "Replaced peer retained delayed packets");
  admission = ledger.Admit(frame("source0", 2, 5));
  passed &= expect(admission.accepted && admission.force_keyframe, "New peer did not require an IDR");
  for (std::uint64_t i = 6; i <= 10; ++i)
    passed &= expect(ledger.Admit(frame("source0", 2, i)).accepted, "Bounded backlog rejected a newer frame");
  passed &= expect(ledger.pending() == 3 && !ledger.Encoded(5 * GST_MSECOND, true), "Backlog exceeded its bound");
  passed &= expect(ledger.Encoded(10 * GST_MSECOND, true).has_value(), "Newest bounded frame was lost");
  packet = ledger.Rtp(10 * GST_MSECOND, 2, 789, true);
  passed &= expect(
      packet.accepted && packet.completed && packet.completed->peer == 2 && packet.completed->rtp_timestamp == 2 &&
          ledger.pending() == 0,
      "RTP timestamp rollover or retired missing frames corrupted identity");
  hm::preview::TransportFrames invalid(0);
  invalid.SetPeer(1);
  passed &= expect(!invalid.Admit(frame("program", 1, 1)).accepted, "Missing capacity silently chose a default");

  hm::preview::TransportFrames bounded(1);
  bounded.SetPeer(1);
  bounded.Admit(frame("program", 1, 1));
  passed &= expect(bounded.Encoded(GST_MSECOND, true).has_value(), "Initial IDR was not encoded");
  admission = bounded.Admit(frame("program", 1, 2));
  passed &= expect(
      admission.accepted && admission.force_keyframe && !bounded.Rtp(GST_MSECOND, 100, 456, true).accepted &&
          !bounded.Encoded(2 * GST_MSECOND, false),
      "Overflow before the initial IDR marker admitted an undecodable delta");
  admission = bounded.Admit(frame("program", 1, 3));
  passed &= expect(
      admission.force_keyframe && bounded.Encoded(3 * GST_MSECOND, true).has_value() &&
          bounded.Rtp(3 * GST_MSECOND, 300, 456, true).accepted,
      "Recovery IDR did not reach the RTP boundary");
  admission = bounded.Admit(frame("program", 1, 4));
  passed &= expect(
      !admission.force_keyframe && bounded.Encoded(4 * GST_MSECOND, false).has_value(),
      "Delivered IDR did not enable its following delta");
  admission = bounded.Admit(frame("program", 1, 5));
  passed &= expect(
      admission.force_keyframe && !bounded.Rtp(4 * GST_MSECOND, 400, 456, true).accepted &&
          !bounded.Encoded(5 * GST_MSECOND, false),
      "Overflow after a delivered IDR admitted a delta referencing a dropped picture");
  admission = bounded.Admit(frame("program", 1, 6));
  passed &= expect(
      admission.force_keyframe && bounded.Encoded(6 * GST_MSECOND, true).has_value() &&
          bounded.Rtp(6 * GST_MSECOND, 600, 456, true).accepted,
      "Reference-loss recovery did not admit a new IDR");
  hm::preview::TransportFrames delayed_idr(4);
  delayed_idr.SetPeer(1);
  delayed_idr.Admit(frame("program", 1, 1));
  delayed_idr.Encoded(GST_MSECOND, true);
  delayed_idr.Admit(frame("program", 1, 2));
  passed &= expect(
      !delayed_idr.Encoded(2 * GST_MSECOND, false) && !delayed_idr.Rtp(GST_MSECOND, 100, 456, true).accepted &&
          delayed_idr.Admit(frame("program", 1, 3)).force_keyframe && !delayed_idr.Encoded(3 * GST_MSECOND, false),
      "Delayed older IDR admitted a delta after an encoded reference picture was rejected");
  delayed_idr.Admit(frame("program", 1, 4));
  passed &= expect(
      delayed_idr.Encoded(4 * GST_MSECOND, true).has_value() &&
          delayed_idr.Rtp(4 * GST_MSECOND, 400, 456, true).accepted,
      "Delayed-IDR reference loss did not recover at a newly admitted IDR");

  hm::preview::TransportFrames missing_packet(8);
  missing_packet.SetPeer(1);
  missing_packet.Admit(frame("program", 1, 1));
  missing_packet.Encoded(GST_MSECOND, true);
  missing_packet.Rtp(GST_MSECOND, 100, 456, true);
  for (std::uint64_t i = 2; i <= 3; ++i) {
    missing_packet.Admit(frame("program", 1, i));
    passed &= expect(missing_packet.Encoded(i * GST_MSECOND, false).has_value(), "Delta was not encoded");
  }
  passed &= expect(
      !missing_packet.Rtp(3 * GST_MSECOND, 300, 456, true).accepted &&
          missing_packet.Admit(frame("program", 1, 4)).force_keyframe &&
          missing_packet.Encoded(4 * GST_MSECOND, true).has_value() &&
          missing_packet.Rtp(4 * GST_MSECOND, 400, 456, true).accepted,
      "Missing earlier encoded access unit did not require an IDR at the RTP boundary");

  // An encoder that answers a request one frame late makes the frame admitted
  // behind the rejected delta the IDR. Only that delta and older frames retire.
  hm::preview::TransportFrames late_idr(4);
  late_idr.SetPeer(1);
  late_idr.Admit(frame("program", 1, 1));
  late_idr.Admit(frame("program", 1, 2));
  passed &= expect(
      !late_idr.Encoded(GST_MSECOND, false) && late_idr.pending() == 1 &&
          late_idr.Encoded(2 * GST_MSECOND, true).has_value() && late_idr.Rtp(2 * GST_MSECOND, 200, 456, true).accepted,
      "A rejected delta retired the IDR admitted behind it");

  // A frame that needs a keyframe is submitted twice: its carrier first.
  // Frames here are 10 ms apart, which leaves room for the carrier.
  using hm::preview::kCarrierLead;
  using Unit = hm::preview::TransportFrames::Unit;
  const auto apart = [](const char* channel, std::uint64_t operation, std::uint64_t sequence) {
    auto value = frame(channel, operation, sequence);
    value.presentation_pts = sequence * 10 * GST_MSECOND;
    return value;
  };
  const auto time = [](std::uint64_t sequence) { return sequence * 10 * GST_MSECOND; };
  Unit unit = Unit::kFrame;
  {
    // The carrier is a delta and the frame is keyed: the measured encoder,
    // which takes the request when the carrier's access unit leaves. The
    // carrier is dropped and the frame is sent as itself.
    hm::preview::TransportFrames carried(4);
    passed &= expect(!carried.Carry() && carried.Release(), "A carrier was admitted without a frame");
    carried.SetPeer(1);
    passed &= expect(!carried.Carry(), "A carrier was admitted before any frame of the peer");
    admission = carried.Admit(apart("program", 1, 1));
    const auto recovery = admission.recovery;
    const auto pts = carried.Carry();
    passed &= expect(
        admission.force_keyframe && pts && *pts == time(1) - kCarrierLead && carried.pending() == 2 &&
            carried.Carrying() && carried.Held() && !carried.Carry(),
        "A frame's carrier was not admitted once, one lead before the frame, with the frame held behind it");
    passed &= expect(
        !carried.Encoded(*pts, false, &unit) && unit == Unit::kCarrier && carried.pending() == 1 &&
            !carried.Carrying() && carried.Held(),
        "A carrier encoded as a delta was kept, took its frame with it or released it");
    passed &= expect(
        !carried.Carry() && carried.Release() && !carried.Held(),
        "A frame had a second carrier, or was not to be submitted");
    encoded = carried.Encoded(time(1), true, &unit);
    passed &= expect(encoded && unit == Unit::kFrame && !encoded->carrier, "The frame behind its carrier was not kept");
    packet = carried.Rtp(time(1), 100, 456, true);
    passed &= expect(
        packet.accepted && packet.completed && !packet.completed->carrier && !packet.lost_reference &&
            carried.pending() == 0,
        "The carried frame did not reach RTP as itself");
    admission = carried.Admit(apart("program", 1, 2));
    passed &= expect(
        !admission.force_keyframe && admission.recovery == recovery && !carried.Carry() && carried.Release(),
        "A delivered keyframe left a recovery open, or a frame that needs no keyframe was carried");
  }
  {
    // The carrier is keyed: an encoder's first submission, or an encoder that
    // keys the submission it is asked with. That access unit is the frame, and
    // the frame is not submitted.
    hm::preview::TransportFrames keyed(4);
    keyed.SetPeer(1);
    keyed.Admit(apart("program", 1, 1));
    const auto pts = keyed.Carry();
    encoded = pts ? keyed.Encoded(*pts, true, &unit) : std::nullopt;
    passed &= expect(
        encoded && unit == Unit::kReplacement && !encoded->carrier && encoded->sequence == 1 &&
            encoded->presentation_pts == time(1) - kCarrierLead && encoded->source_pts == 999 * GST_SECOND &&
            keyed.pending() == 1 && !keyed.Carrying() && !keyed.Held(),
        "A keyed carrier did not become its frame, or left the frame it replaced in the ledger");
    passed &=
        expect(!keyed.Carry() && !keyed.Release() && keyed.Release(), "A replaced frame was to be submitted again");
    packet = keyed.Rtp(time(1) - kCarrierLead, 90, 456, true);
    passed &= expect(
        packet.accepted && packet.completed && !packet.completed->carrier && packet.completed->sequence == 1 &&
            !packet.lost_reference && keyed.pending() == 0 && !keyed.Admit(apart("program", 1, 2)).force_keyframe,
        "The carrier that became the frame did not end the recovery as that frame");
  }
  {
    // Neither is keyed, a request that was not answered within its frame:
    // nothing is sent, the recovery is the same one, and a keyframe one frame
    // late ends it.
    hm::preview::TransportFrames unanswered(4);
    unanswered.SetPeer(1);
    admission = unanswered.Admit(apart("program", 1, 1));
    const auto recovery = admission.recovery;
    const auto pts = unanswered.Carry();
    passed &= expect(pts && !unanswered.Encoded(*pts, false), "A delta carrier was kept");
    passed &= expect(
        unanswered.Release() && !unanswered.Encoded(time(1), false) && unanswered.pending() == 0,
        "A frame without a keyframe was sent");
    admission = unanswered.Admit(apart("program", 1, 2));
    passed &= expect(
        admission.force_keyframe && admission.recovery == recovery && unanswered.Encoded(time(2), true) &&
            unanswered.Rtp(time(2), 200, 456, true).completed,
        "An unanswered frame began another recovery, or its late keyframe was refused");
  }
  {
    // A carrier that comes back after its frame was released (the encoder was
    // slower than the admission would wait) cannot stand for it: the frame is
    // on its way too. A kept one is sent ahead of the frame, as itself.
    hm::preview::TransportFrames late(4);
    late.SetPeer(1);
    late.Admit(apart("program", 1, 1));
    const auto pts = late.Carry();
    passed &= expect(pts && late.Release(), "A frame whose carrier is still out was not released for submission");
    encoded = late.Encoded(*pts, true, &unit);
    passed &= expect(
        encoded && unit == Unit::kCarrier && encoded->carrier && late.pending() == 2,
        "A carrier that came back after its frame was released took the frame's place");
    packet = late.Rtp(*pts, 90, 456, true);
    passed &= expect(
        packet.accepted && packet.completed && packet.completed->carrier && late.pending() == 1,
        "A kept carrier did not cross RTP as a carrier");
    encoded = late.Encoded(time(1), false, &unit);
    passed &= expect(
        encoded && unit == Unit::kFrame, "The frame after a kept carrier was dropped: the encoder predicts from it");
    packet = late.Rtp(time(1), 100, 456, true);
    passed &= expect(
        packet.accepted && packet.completed && !packet.completed->carrier && !packet.lost_reference &&
            !late.Admit(apart("program", 1, 2)).force_keyframe,
        "A kept carrier and its frame did not end the recovery");
  }
  {
    // A carrier that is kept while its frame is held is the frame whatever it
    // is: here a delta, because an earlier keyframe's last packet left while
    // the carrier was in the encoder.
    hm::preview::TransportFrames settled(4);
    settled.SetPeer(1);
    settled.Admit(apart("program", 1, 1));
    passed &= expect(settled.Encoded(time(1), true).has_value(), "The stream's keyframe was not encoded");
    admission = settled.Admit(apart("program", 1, 2));
    const auto pts = settled.Carry();
    passed &= expect(admission.force_keyframe && pts, "A frame behind an undelivered keyframe was not carried");
    passed &= expect(settled.Rtp(time(1), 100, 456, true).completed.has_value(), "The keyframe did not leave");
    encoded = settled.Encoded(*pts, false, &unit);
    passed &= expect(
        encoded && unit == Unit::kReplacement && !settled.Release() && settled.Rtp(*pts, 190, 456, true).completed &&
            settled.pending() == 0,
        "A delta carrier in a stream that needs no keyframe did not become its frame");
  }
  {
    // A recovery while a frame is carried: its carrier answers nothing.
    hm::preview::TransportFrames recovered(4);
    recovered.SetPeer(1);
    admission = recovered.Admit(apart("program", 1, 1));
    const auto pts = recovered.Carry();
    recovered.DiscardPending();
    passed &= expect(
        pts && !recovered.Carrying() && !recovered.Held() && !recovered.Encoded(*pts, true, &unit) &&
            !recovered.Carry() && recovered.Release() &&
            recovered.Admit(apart("program", 1, 2)).recovery != admission.recovery,
        "A carrier outlived the recovery that took its frame, or the recovery kept its number");
    // What the recovery found in the encoder comes back as nobody's, keyed or
    // not; the frame admitted after it is listed, and its delta is a frame's.
    passed &= expect(
        unit == Unit::kUnknown && !recovered.Encoded(time(1), false, &unit) && unit == Unit::kUnknown &&
            !recovered.Encoded(time(2), false, &unit) && unit == Unit::kFrame,
        "A frame the recovery cleared was told from nothing, or a listed frame's delta was not");
  }
  {
    // No room: a frame one lead after the one before has no carrier, a stream's
    // first frame has one where its time allows, and a full ledger has none.
    hm::preview::TransportFrames tight(3);
    tight.SetPeer(1);
    tight.Admit(frame("program", 1, 1));
    const auto pts = tight.Carry();
    passed &= expect(
        pts && *pts == 0 && !tight.Encoded(0, false) && !tight.Carry(),
        "The first frame of a stream, one lead in, did not have its carrier");
    tight.Admit(frame("program", 1, 2));
    passed &= expect(!tight.Carry() && tight.Release(), "A carrier was given the time of the frame before");
    hm::preview::TransportFrames full(1);
    full.SetPeer(1);
    full.Admit(apart("program", 1, 1));
    passed &= expect(!full.Carry() && full.pending() == 1, "A carrier overflowed the ledger");
  }
  {
    // Every way of needing a keyframe anew has a number of its own.
    hm::preview::TransportFrames numbered(2);
    numbered.SetPeer(1);
    auto last = numbered.Admit(apart("program", 1, 1)).recovery;
    const auto changed = [&](hm::preview::TransportFrames::Admission next) {
      const bool result = next.accepted && next.force_keyframe && next.recovery != last;
      last = next.recovery;
      return result;
    };
    numbered.SetPeer(2);
    passed &= expect(changed(numbered.Admit(apart("program", 1, 2))), "A new peer kept the recovery's number");
    passed &= expect(changed(numbered.Admit(apart("source0", 2, 3))), "A new route kept the recovery's number");
    numbered.Admit(apart("source0", 2, 4));
    passed &= expect(changed(numbered.Admit(apart("source0", 2, 5))), "An overflow kept the recovery's number");
    numbered.ResetMediaEpoch();
    passed &= expect(changed(numbered.Admit(apart("source0", 2, 6))), "A media reset kept the recovery's number");
  }
  return passed ? 0 : 1;
}
