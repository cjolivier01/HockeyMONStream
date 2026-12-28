#pragma once

#include "hstream/src/apps/apps-common/PreviewTransportMonitor.h"

#include <chrono>
#include <functional>
#include <memory>

namespace hm::preview {

// How long a pause waits for the transport: for a push that is in flight, and
// for what was admitted to be handed over.
constexpr std::chrono::milliseconds kRtpGatePauseBound{250};

// Serializes RTP admission through the entire downstream push. Pad probes alone
// cannot fence peer replacement after accepting a packet but before forwarding.
GstElement* rtp_gate_create(const char* name, std::shared_ptr<TransportMonitor> monitor);
// Lifecycle owner calls these in order: BeginTransition, release old downstream
// waits (NULL/detach), FinishTransition. Begin never waits on an in-flight push.
// Finish waits for it to return, retires metadata, then performs the replacement
// under the output barrier. A mutation must not wait for upstream frame progress.
bool rtp_gate_begin_transition(GstElement* gate, std::uint64_t peer);
bool rtp_gate_finish_transition(GstElement* gate, std::uint64_t peer, const std::function<bool()>& mutation);
// Connection notifications never wait on flow. The control closes the downstream
// endpoint immediately, then a single coalesced worker drains accepted pushes,
// renews IDR recovery and calls control(true) before reopening this gate. The
// control must be nonblocking and reject stale peer/connection revisions.
bool rtp_gate_set_ready(GstElement* gate, std::uint64_t peer, bool ready, std::function<bool(bool)> control);
// Once the pipeline is PAUSED, hold later RTP markers through resume. Return
// the exact native pair validated by the receiver for the current route.
std::optional<PacketFrame> rtp_gate_pause_presented(
    GstElement* gate,
    const std::string& channel,
    uint64_t operation,
    std::optional<uint64_t> sequence = {});
// For a pause that leaves what is downstream of the gate running while what is
// upstream stops being fed: wait until no packet is being pushed and the
// monitor holds nothing that was admitted and not handed over, or until the
// deadline, then hold later packets through resume as rtp_gate_pause_presented
// does. True when everything was handed over; a closed gate has nothing to
// hand over. The deadline is all the time this pause gives a push that is in
// flight: rtp_gate_pause_presented does not wait its own bound after it.
bool rtp_gate_drain(GstElement* gate, std::chrono::steady_clock::time_point deadline);
// When the gate last handed a packet to its peer; the clock's epoch if it never has.
std::chrono::steady_clock::time_point rtp_gate_handed_over(GstElement* gate);
bool rtp_gate_is_ready(GstElement* gate, std::uint64_t peer);
// Whether the gate is open (ready, not in a peer transition, not stopping),
// whichever peer owns it. The monitor may still reject a packet.
bool rtp_gate_is_open(GstElement* gate);
// rtp_gate_is_open for the thread that admits raw frames, called before it
// admits one. A gate that is closed, by a peer that is being replaced or has
// not connected, is given `bound` to open: readiness clears what was admitted,
// so a frame admitted before it is lost. The wait is made once for each time
// the gate closes or the element starts playing; a wait that ran out is not
// repeated until the gate has been open, so that a peer that never connects
// holds one frame and not each one. It ends at once when the gate stops or
// the element leaves PAUSED for READY. The caller holds its pad's stream lock:
// nothing that holds the gate's state lock may wait on that thread.
bool rtp_gate_wait_open(GstElement* gate, std::chrono::nanoseconds bound);
// For the same thread: wait until `done`, for at most `bound`, and no longer
// than the gate lets an admission wait: until it stops or the element leaves
// PAUSED for READY. `done` is asked with none of the gate's locks held, since
// it may read an element whose own thread is pushing into this gate. True
// when `done` said so.
bool rtp_gate_wait(GstElement* gate, std::chrono::nanoseconds bound, const std::function<bool()>& done);
// After parent NULL, retire requests and join the bounded readiness worker.
void rtp_gate_stop(GstElement* gate);

} // namespace hm::preview
