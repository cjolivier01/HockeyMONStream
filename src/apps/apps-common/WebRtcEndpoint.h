#pragma once

#include <gst/gst.h>
#include <gst/sdp/sdp.h>
#include <gst/webrtc/webrtc.h>
#include <cstdint>

namespace hstream {
// External lifecycle operations run on the signaling main context; internal
// asynchronous EOS draining is serialized with them. Track registration finishes
// before PLAYING. Returned elements/pads are owned references, except
// create(), which follows the usual floating GstElement factory convention.
// Managed readiness snapshots/application are thread-safe nonstructural updates;
// the readiness worker may apply them after draining its upstream RTP boundary.
// RTP and RTCP sender reports share pipeline running time across Pause/Resume.
// Replacing the pipeline clock origin requires retiring the peer first.
GstElement* webrtc_endpoint_create(const char* name, const char* stun_server);
GstPad* webrtc_endpoint_add_track(GstElement* endpoint, GstCaps* caps);
GstElement* webrtc_endpoint_reset_peer(GstElement* endpoint);
// Populate offer preferences from actual encoded input caps; false while waiting.
bool webrtc_endpoint_prepare_offer(GstElement* endpoint);
// A browser that makes the offer numbers the payload types itself. Before the
// peer is given that offer, bind every track to the format the offer names for
// what the track carries: the same codec, clock rate, channels, H.264
// packetization mode and H.264 profile. The profile is the caps'
// profile-level-id or, where a payloader fed byte-stream writes none, the one
// in its parameter sets; the offer's is read from its a=fmtp lines. The level
// is not compared: the Chrome 159 this was measured with offered level 3.1 for
// every profile and decoded a 1600x900 preview, which is larger than that
// level allows. A profile the offer does not name goes out under the offer's
// first H.264 format of the same packetization mode, as it did when the
// sender offered without naming one. The peer then sends each track under the
// browser's number; payloaders, RTP timestamps, sequence numbers and SSRCs are
// as they were. kWaiting while a track has no encoded caps, or H.264 caps that
// do not say its profile yet, or there is no peer; kRejected for an offer that
// leaves a track without a format, and for a second offer.
enum class WebRtcOffer { kAccepted, kWaiting, kRejected };
WebRtcOffer webrtc_endpoint_accept_offer(GstElement* endpoint, const GstSDPMessage* offer);
// Whether the answer the peer made sends every track: a section of its kind,
// with a port, marked sendonly, for each. A track the answer leaves out would
// fill its pad once the peer connected, so such an answer must not be set.
bool webrtc_endpoint_answer_sends_tracks(GstElement* endpoint, const GstSDPMessage* answer);
// Set the peer's offer or answer through the endpoint: a peer is not retired
// while its local description is being applied. False if there is no peer.
// Call it from the signaling context and not from the peer's own thread: a
// thread that is retiring the peer holds the endpoint and waits for that one.
bool webrtc_endpoint_set_local_description(GstElement* endpoint, GstWebRTCSessionDescription* description);
void webrtc_endpoint_detach_peer(GstElement* endpoint);
void webrtc_endpoint_set_active(GstElement* endpoint, bool active);
// Opt in before peer creation. Managed connection notifications close valves;
// only a revision-matched owner may reopen them after draining its RTP boundary.
bool webrtc_endpoint_connected(GstElement* endpoint);
bool webrtc_endpoint_manage_readiness(GstElement* endpoint);
bool webrtc_endpoint_connection_snapshot(
    GstElement* endpoint,
    GstElement* peer,
    std::uint64_t* revision,
    bool* connected);
bool webrtc_endpoint_apply_readiness(GstElement* endpoint, GstElement* peer, std::uint64_t revision, bool ready);
} // namespace hstream
