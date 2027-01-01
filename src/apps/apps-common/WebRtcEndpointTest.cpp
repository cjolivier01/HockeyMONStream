#include "WebRtcEndpoint.h"

#include <gst/app/gstappsrc.h>
#include <gst/sdp/sdp.h>
#include <gst/webrtc/webrtc.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace {
void expect(bool condition) {
  if (!condition) {
    std::fputs("WebRTC endpoint check failed\n", stderr);
    std::abort();
  }
}
void expect_eos(GstElement* pipeline) {
  GstBus* bus = gst_element_get_bus(pipeline);
  GstMessage* message =
      gst_bus_timed_pop_filtered(bus, 3 * GST_SECOND, GstMessageType(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
  if (message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    g_printerr("%s: %s\n", error->message, debug ? debug : "");
    g_clear_error(&error);
    g_free(debug);
  }
  expect(message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS);
  gst_message_unref(message);
  gst_object_unref(bus);
}

void connected_readiness(bool managed) {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("connection-endpoint", nullptr);
  GstElement* receiver = gst_element_factory_make("webrtcbin", nullptr);
  expect(source && receiver);
  if (managed)
    expect(hstream::webrtc_endpoint_manage_readiness(endpoint));
  GstCaps* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  gst_bin_add_many(GST_BIN(pipeline), source, endpoint, receiver, nullptr);
  expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
  g_signal_connect(
      receiver,
      "pad-added",
      G_CALLBACK(+[](GstElement*, GstPad* pad, gpointer parent) {
        GstElement* sink = gst_element_factory_make("fakesink", nullptr);
        g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
        gst_bin_add(GST_BIN(parent), sink);
        GstPad* input = gst_element_get_static_pad(sink, "sink");
        expect(gst_pad_link(pad, input) == GST_PAD_LINK_OK);
        gst_object_unref(input);
        gst_element_sync_state_with_parent(sink);
      }),
      pipeline);
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
  expect(peer);
  auto candidate = +[](GstElement*, guint index, gchar* text, gpointer other) {
    g_signal_emit_by_name(other, "add-ice-candidate", index, text);
  };
  g_signal_connect(peer, "on-ice-candidate", G_CALLBACK(candidate), receiver);
  g_signal_connect(receiver, "on-ice-candidate", G_CALLBACK(candidate), peer);
  // Only RTP headers/caps are needed to negotiate. There is no decoder or claim
  // of browser presentation in this connected transport/valve lifecycle test.
  const guint8 bytes[]{0x80, 0xe0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0x65, 0x80};
  GstBuffer* packet = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
  gst_buffer_fill(packet, 0, bytes, sizeof(bytes));
  GST_BUFFER_PTS(packet) = 0;
  expect(gst_app_src_push_buffer(GST_APP_SRC(source), packet) == GST_FLOW_OK);
  bool offer_ready = false;
  for (int i = 0; i < 200 && !offer_ready; ++i) {
    offer_ready = hstream::webrtc_endpoint_prepare_offer(endpoint);
    if (!offer_ready)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(offer_ready);
  auto create = [](GstElement* peer, const char* action, const char* field) {
    GstPromise* promise = gst_promise_new();
    g_signal_emit_by_name(peer, action, nullptr, promise);
    expect(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED);
    GstWebRTCSessionDescription* description = nullptr;
    expect(gst_structure_get(
        gst_promise_get_reply(promise), field, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &description, nullptr));
    gst_promise_unref(promise);
    return description;
  };
  auto set = [](GstElement* peer, const char* action, GstWebRTCSessionDescription* description) {
    GstPromise* promise = gst_promise_new();
    g_signal_emit_by_name(peer, action, description, promise);
    expect(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED);
    gst_promise_unref(promise);
  };
  auto* offer = create(peer, "create-offer", "offer");
  set(receiver, "set-remote-description", offer);
  set(peer, "set-local-description", offer);
  auto* answer = create(receiver, "create-answer", "answer");
  set(peer, "set-remote-description", answer);
  set(receiver, "set-local-description", answer);
  gst_webrtc_session_description_free(offer);
  gst_webrtc_session_description_free(answer);
  bool connected = false;
  std::uint64_t revision = 0;
  for (int i = 0; i < 1000 && !connected; ++i) {
    expect(hstream::webrtc_endpoint_connection_snapshot(endpoint, peer, &revision, &connected));
    if (!connected)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(connected);
  GstPad* valve_input = gst_ghost_pad_get_target(GST_GHOST_PAD(input));
  GstElement* valve = gst_pad_get_parent_element(valve_input);
  auto dropped = [&] {
    gboolean value = FALSE;
    g_object_get(valve, "drop", &value, nullptr);
    return value != FALSE;
  };
  expect(dropped() == managed); // Legacy peers still open automatically.
  if (managed) {
    hstream::webrtc_endpoint_set_active(endpoint, true);
    expect(dropped()); // Legacy bypass must not open a managed endpoint.
    expect(hstream::webrtc_endpoint_apply_readiness(endpoint, peer, revision, true) && !dropped());
    // A repeated real connected-state notification invalidates any previously
    // queued reopen. Only the latest endpoint revision may open its valves.
    g_object_notify(G_OBJECT(peer), "connection-state");
    expect(dropped() && !hstream::webrtc_endpoint_apply_readiness(endpoint, peer, revision, true));
    expect(hstream::webrtc_endpoint_connection_snapshot(endpoint, peer, &revision, &connected) && connected);
    expect(hstream::webrtc_endpoint_apply_readiness(endpoint, peer, revision, true) && !dropped());
  }
  g_signal_handlers_disconnect_by_data(peer, receiver);
  g_signal_handlers_disconnect_by_data(receiver, peer);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  if (managed)
    expect(!hstream::webrtc_endpoint_apply_readiness(endpoint, peer, revision, true));
  gst_object_unref(valve);
  gst_object_unref(valve_input);
  gst_object_unref(peer);
  gst_object_unref(input);
  gst_object_unref(pipeline);
}
GstWebRTCSessionDescription* describe(GstElement* peer, const char* action, const char* field) {
  GstPromise* promise = gst_promise_new();
  g_signal_emit_by_name(peer, action, nullptr, promise);
  expect(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED);
  GstWebRTCSessionDescription* description = nullptr;
  expect(gst_structure_get(
      gst_promise_get_reply(promise), field, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &description, nullptr));
  gst_promise_unref(promise);
  return description;
}
void apply(GstElement* peer, const char* action, GstWebRTCSessionDescription* description) {
  GstPromise* promise = gst_promise_new();
  g_signal_emit_by_name(peer, action, description, promise);
  expect(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED);
  const GstStructure* reply = gst_promise_get_reply(promise);
  expect(!reply || !gst_structure_has_field(reply, "error"));
  gst_promise_unref(promise);
}
GstBuffer* rtp_packet(guint8 payload, guint16 sequence, guint32 ssrc) {
  const guint8 bytes[]{
      0x80,
      static_cast<guint8>(0x80 | payload),
      static_cast<guint8>(sequence >> 8),
      static_cast<guint8>(sequence),
      0,
      0,
      0,
      0,
      static_cast<guint8>(ssrc >> 24),
      static_cast<guint8>(ssrc >> 16),
      static_cast<guint8>(ssrc >> 8),
      static_cast<guint8>(ssrc),
      0x65,
      0x80};
  GstBuffer* packet = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
  gst_buffer_fill(packet, 0, bytes, sizeof(bytes));
  GST_BUFFER_PTS(packet) = 0;
  return packet;
}
struct Sent {
  std::atomic<int> packets{0}, other{0};
  guint8 payload;
  guint32 ssrc;
};
GstPadProbeReturn sent(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto& seen = *static_cast<Sent*>(data);
  guint8 header[12]{};
  expect(gst_buffer_extract(GST_PAD_PROBE_INFO_BUFFER(info), 0, header, sizeof(header)) == sizeof(header));
  const guint32 ssrc = guint32(header[8]) << 24 | guint32(header[9]) << 16 | guint32(header[10]) << 8 | header[11];
  // The marker, like everything but the payload type, is the payloader's.
  if (header[1] == (0x80 | seen.payload) && ssrc == seen.ssrc)
    ++seen.packets;
  else
    ++seen.other;
  return GST_PAD_PROBE_OK;
}
// Whether the section is sent as `payload` alone, or as `payload` and the
// retransmission format bound to it where `retransmitted`.
bool has_format(
    const GstSDPMedia* media,
    const char* payload,
    const char* direction,
    const char* parameter,
    bool retransmitted = false) {
  bool directed = false;
  for (guint index = 0; index < gst_sdp_media_attributes_len(media); ++index)
    directed = directed || std::string(gst_sdp_media_get_attribute(media, index)->key) == direction;
  const char* fmtp = gst_sdp_media_get_attribute_val(media, "fmtp");
  return directed && gst_sdp_media_formats_len(media) == (retransmitted ? 2 : 1) &&
      std::string(gst_sdp_media_get_format(media, 0)) == payload &&
      (!parameter || (fmtp && std::string(fmtp).find(parameter) != std::string::npos));
}
// Whether the section has an attribute `key` whose value is `value`.
bool has_attribute_value(const GstSDPMedia* media, const char* key, const std::string& value) {
  for (guint index = 0;; ++index) {
    const char* found = gst_sdp_media_get_attribute_val_n(media, key, index);
    if (!found)
      return false;
    if (value == found)
      return true;
  }
}
// The retransmission format the section binds to `payload`: empty if none.
std::string retransmission_of(const GstSDPMedia* media, const std::string& payload) {
  const std::string bound = " apt=" + payload;
  for (guint index = 0;; ++index) {
    const char* found = gst_sdp_media_get_attribute_val_n(media, "fmtp", index);
    if (!found)
      return {};
    const std::string value = found;
    if (value.size() > bound.size() && !value.compare(value.size() - bound.size(), bound.size(), bound))
      return value.substr(0, value.size() - bound.size());
  }
}
// Whether the section is sent as `payload` and the retransmission format
// `again` bound to it, and takes the receiver's reports of what is missing.
bool retransmits(const GstSDPMedia* media, const std::string& payload, const std::string& again) {
  return gst_sdp_media_formats_len(media) == 2 && again == gst_sdp_media_get_format(media, 1) &&
      has_attribute_value(media, "rtpmap", again + " rtx/90000") &&
      has_attribute_value(media, "fmtp", again + " apt=" + payload) &&
      has_attribute_value(media, "rtcp-fb", payload + " nack");
}
// The element of a peer that keeps what it sent, to send it again.
GstElement* retransmitter(GstElement* peer) {
  GstElement* found = nullptr;
  GstIterator* all = gst_bin_iterate_recurse(GST_BIN(peer));
  GValue item = G_VALUE_INIT;
  while (!found && gst_iterator_next(all, &item) == GST_ITERATOR_OK) {
    auto* element = GST_ELEMENT(g_value_get_object(&item));
    if (std::string(G_OBJECT_TYPE_NAME(element)) == "GstRtpRtxSend")
      found = GST_ELEMENT(gst_object_ref(element));
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(all);
  return found;
}

// What a receiver takes of a track ends in a sink, which is where a decoder
// reports a picture it cannot have.
struct Received {
  GstElement* pipeline{nullptr};
  std::mutex mutex;
  std::vector<GstElement*> sinks;
};
void receive(GstElement*, GstPad* pad, gpointer data) {
  if (GST_PAD_DIRECTION(pad) != GST_PAD_SRC)
    return;
  auto& received = *static_cast<Received*>(data);
  GstElement* sink = gst_element_factory_make("fakesink", nullptr);
  g_object_set(sink, "sync", FALSE, "async", FALSE, nullptr);
  gst_bin_add(GST_BIN(received.pipeline), sink);
  GstPad* input = gst_element_get_static_pad(sink, "sink");
  expect(gst_pad_link(pad, input) == GST_PAD_LINK_OK);
  gst_object_unref(input);
  gst_element_sync_state_with_parent(sink);
  std::lock_guard<std::mutex> lock(received.mutex);
  received.sinks.push_back(sink);
}
// Counts the events that ask what feeds a track for a key unit.
GstPadProbeReturn key_unit_asked(GstPad*, GstPadProbeInfo* info, gpointer data) {
  auto* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (GST_EVENT_TYPE(event) == GST_EVENT_CUSTOM_UPSTREAM && gst_event_has_name(event, "GstForceKeyUnit"))
    ++*static_cast<std::atomic<int>*>(data);
  return GST_PAD_PROBE_OK;
}

// A browser that makes the offer numbers the payload types. The receiver
// stands for it: it offers the video's profile third, after another profile
// and another packetization mode, or `first`, and its own number for Opus. It
// offers to ask for lost video packets again, as a browser does. The receiver
// that puts the video's profile first offers the same for audio, which a
// browser does not: its answer shows that the endpoint takes that for video
// alone. Chrome binds a retransmission format to each of its video formats.
// GStreamer's own offer does that in 1.28 and binds one to its first format
// alone in 1.24, so only the offer that puts the video's profile first has one
// for it on both.
void browser_offer(bool first) {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* video = gst_element_factory_make("appsrc", nullptr);
  GstElement* audio = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("answering-endpoint", nullptr);
  GstElement* receiver = gst_element_factory_make("webrtcbin", nullptr);
  expect(video && audio && receiver);
  g_object_set(receiver, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, nullptr);
  GstCaps* video_caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "profile-level-id=(string)42c01e,ssrc=(uint)12345");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, video_caps);
  GstCaps* audio_caps = gst_caps_from_string(
      "application/x-rtp,media=audio,encoding-name=OPUS,payload=97,clock-rate=48000,encoding-params=(string)2,"
      "ssrc=(uint)54321");
  GstPad* audio_input = hstream::webrtc_endpoint_add_track(endpoint, audio_caps);
  // The sources say what they carry with their first packets, as an encoder does.
  g_object_set(video, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  g_object_set(audio, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  GstCaps* caps = nullptr;
  expect(input && audio_input);
  gst_bin_add_many(GST_BIN(pipeline), video, audio, endpoint, receiver, nullptr);
  expect(gst_element_link_pads(video, "src", endpoint, "sink_0"));
  expect(gst_element_link_pads(audio, "src", endpoint, "sink_1"));
  const std::string others =
      "application/x-rtp,media=video,encoding-name=H264,payload=102,clock-rate=90000,"
      "packetization-mode=(string)1,profile-level-id=(string)42001f;"
      "application/x-rtp,media=video,encoding-name=H264,payload=104,clock-rate=90000,"
      "packetization-mode=(string)0,profile-level-id=(string)42e01f";
  const std::string profile =
      "application/x-rtp,media=video,encoding-name=H264,payload=106,clock-rate=90000,"
      "packetization-mode=(string)1,profile-level-id=(string)42e01f";
  const std::string offers[]{
      first ? profile + ";" + others : others + ";" + profile,
      "application/x-rtp,media=audio,encoding-name=OPUS,payload=111,clock-rate=48000,encoding-params=(string)2"};
  for (const std::string& offered : offers) {
    caps = gst_caps_from_string(offered.c_str());
    GstWebRTCRTPTransceiver* transceiver = nullptr;
    g_signal_emit_by_name(
        receiver, "add-transceiver", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_RECVONLY, caps, &transceiver);
    expect(transceiver);
    if (first || offered.find("media=video") != std::string::npos)
      g_object_set(transceiver, "do-nack", TRUE, nullptr);
    gst_object_unref(transceiver);
    gst_caps_unref(caps);
  }
  Received received;
  received.pipeline = pipeline;
  g_signal_connect(receiver, "pad-added", G_CALLBACK(receive), &received);
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
  expect(peer);
  auto candidate = +[](GstElement*, guint index, gchar* text, gpointer other) {
    g_signal_emit_by_name(other, "add-ice-candidate", index, text);
  };
  g_signal_connect(peer, "on-ice-candidate", G_CALLBACK(candidate), receiver);
  g_signal_connect(receiver, "on-ice-candidate", G_CALLBACK(candidate), peer);
  auto* offer = describe(receiver, "create-offer", "offer");
  apply(receiver, "set-local-description", offer);
  expect(gst_sdp_message_medias_len(offer->sdp) == 2);
  // Nothing is encoded yet, as when a browser connects during calibration.
  expect(hstream::webrtc_endpoint_accept_offer(endpoint, offer->sdp) == hstream::WebRtcOffer::kWaiting);
  gst_app_src_set_caps(GST_APP_SRC(video), video_caps);
  gst_app_src_set_caps(GST_APP_SRC(audio), audio_caps);
  gst_caps_unref(video_caps);
  gst_caps_unref(audio_caps);
  expect(gst_app_src_push_buffer(GST_APP_SRC(video), rtp_packet(96, 1, 12345)) == GST_FLOW_OK);
  expect(gst_app_src_push_buffer(GST_APP_SRC(audio), rtp_packet(97, 1, 54321)) == GST_FLOW_OK);
  auto accepted = hstream::WebRtcOffer::kWaiting;
  for (int attempt = 0; attempt < 200 && accepted == hstream::WebRtcOffer::kWaiting; ++attempt) {
    accepted = hstream::webrtc_endpoint_accept_offer(endpoint, offer->sdp);
    if (accepted == hstream::WebRtcOffer::kWaiting)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(accepted == hstream::WebRtcOffer::kAccepted);
  // A peer reads one offer: a second changes nothing.
  const gint bound = GST_BIN_NUMCHILDREN(endpoint);
  expect(hstream::webrtc_endpoint_accept_offer(endpoint, offer->sdp) == hstream::WebRtcOffer::kRejected);
  expect(GST_BIN_NUMCHILDREN(endpoint) == bound);
  // The peer was given each track's caps under the browser's number.
  Sent video_sent{}, audio_sent{};
  video_sent.payload = 106;
  video_sent.ssrc = 12345;
  audio_sent.payload = 111;
  audio_sent.ssrc = 54321;
  for (const auto& [name, seen, payload] :
       {std::make_tuple("sink_0", &video_sent, 106), std::make_tuple("sink_1", &audio_sent, 111)}) {
    GstPad* pad = gst_element_get_static_pad(peer, name);
    expect(pad);
    GstCaps* given = gst_pad_get_current_caps(pad);
    expect(given);
    const GstStructure* format = gst_caps_get_structure(given, 0);
    int number = 0;
    expect(gst_structure_get_int(format, "payload", &number) && number == payload);
    if (payload == 106)
      expect(std::string(gst_structure_get_string(format, "profile-level-id")) == "42e01f");
    gst_caps_unref(given);
    gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BUFFER, sent, seen, nullptr);
    gst_object_unref(pad);
  }
  apply(peer, "set-remote-description", offer);
  auto* answer = describe(peer, "create-answer", "answer");
  expect(gst_sdp_message_medias_len(answer->sdp) == 2);
  const GstSDPMedia* answered = gst_sdp_message_get_media(answer->sdp, 0);
  // The video is answered with the retransmission format the offer binds to
  // its format, under the offer's number for it, and takes the receiver's
  // reports of what is missing; an offer that binds none to that format is
  // answered with the format alone. The audio is answered with its format
  // alone, also to the receiver that offers a retransmission format for it and
  // to report what is missing.
  const std::string again = retransmission_of(gst_sdp_message_get_media(offer->sdp, 0), "106");
  expect(!first || !again.empty());
  const GstSDPMedia* offered_audio = gst_sdp_message_get_media(offer->sdp, 1);
  expect(first == has_attribute_value(offered_audio, "rtcp-fb", "111 nack"));
  expect(first == !retransmission_of(offered_audio, "111").empty());
  expect(has_format(answered, "106", "sendonly", "profile-level-id=42e01f", !again.empty()));
  expect(has_format(answered, "106", "sendonly", "packetization-mode=1", !again.empty()));
  expect(again.empty() || retransmits(answered, "106", again));
  expect(has_format(gst_sdp_message_get_media(answer->sdp, 1), "111", "sendonly", nullptr));
  expect(!has_attribute_value(gst_sdp_message_get_media(answer->sdp, 1), "rtcp-fb", "111 nack"));
  expect(hstream::webrtc_endpoint_answer_sends_tracks(endpoint, answer->sdp));
  expect(hstream::webrtc_endpoint_set_local_description(endpoint, answer));
  apply(receiver, "set-remote-description", answer);
  gst_webrtc_session_description_free(answer);
  bool connected = false;
  std::uint64_t revision = 0;
  for (int attempt = 0; attempt < 1000 && !connected; ++attempt) {
    expect(hstream::webrtc_endpoint_connection_snapshot(endpoint, peer, &revision, &connected));
    if (!connected)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(connected);
  // Nothing asks what feeds the video for a key unit until the receiver
  // reports a lost picture, further down.
  std::atomic<int> asked{0};
  GstPad* fed = gst_element_get_static_pad(video, "src");
  const gulong asking = gst_pad_add_probe(fed, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM, key_unit_asked, &asked, nullptr);
  // The payloaders keep their numbers: a packet is renumbered alone or from a list.
  guint16 following = 2;
  for (int attempt = 0; attempt < 400 && (video_sent.packets < 6 || audio_sent.packets < 2); ++attempt) {
    const guint16 sequence = following;
    following = static_cast<guint16>(sequence + 3);
    expect(gst_app_src_push_buffer(GST_APP_SRC(video), rtp_packet(96, sequence, 12345)) == GST_FLOW_OK);
    GstBufferList* list = gst_buffer_list_new();
    gst_buffer_list_add(list, rtp_packet(96, sequence + 1, 12345));
    gst_buffer_list_add(list, rtp_packet(96, sequence + 2, 12345));
    expect(gst_app_src_push_buffer_list(GST_APP_SRC(video), list) == GST_FLOW_OK);
    expect(gst_app_src_push_buffer(GST_APP_SRC(audio), rtp_packet(97, sequence, 54321)) == GST_FLOW_OK);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(video_sent.packets >= 6 && audio_sent.packets >= 2);
  expect(!video_sent.other && !audio_sent.other);
  // A packet the receiver reports missing is sent again: the peer kept it
  // under the browser's number, which is the one the retransmission is bound
  // to. The report is the event the peer's session makes of a NACK.
  GstElement* history = again.empty() ? nullptr : retransmitter(peer);
  expect(again.empty() || history);
  if (history) {
    GstStructure* bound_formats = nullptr;
    g_object_get(history, "payload-type-map", &bound_formats, nullptr);
    expect(
        bound_formats && gst_structure_has_field(bound_formats, "106") &&
        !gst_structure_has_field(bound_formats, "111"));
    if (bound_formats)
      gst_structure_free(bound_formats);
    GstIterator* outputs = gst_element_iterate_src_pads(history);
    GValue output = G_VALUE_INIT;
    expect(gst_iterator_next(outputs, &output) == GST_ITERATOR_OK);
    expect(gst_pad_send_event(
        GST_PAD(g_value_get_object(&output)),
        gst_event_new_custom(
            GST_EVENT_CUSTOM_UPSTREAM,
            gst_structure_new(
                "GstRTPRetransmissionRequest", "seqnum", G_TYPE_UINT, 2u, "ssrc", G_TYPE_UINT, 12345u, nullptr))));
    g_value_unset(&output);
    gst_iterator_free(outputs);
    guint requests = 0, repeated = 0;
    for (int attempt = 0; attempt < 400 && !repeated; ++attempt) {
      g_object_get(history, "num-rtx-requests", &requests, "num-rtx-packets", &repeated, nullptr);
      if (!repeated)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(requests == 1 && repeated == 1);
    gst_object_unref(history);
  }
  // A receiver that cannot have a picture again reports that, and the peer's
  // session makes of the report the event that asks for a key unit. The event
  // comes out of the endpoint's input, through the peer, the renumbering and
  // the valve: that is where the preview's target takes it for its encoder.
  // The receiver's session sends its report with its next feedback packet, so
  // the report is repeated until the event arrives, as a decoder repeats it.
  // No such event came by itself while the packets above were sent.
  expect(!asked);
  for (int attempt = 0; attempt < 2000 && !asked; ++attempt) {
    if (attempt % 40 == 0) {
      std::lock_guard<std::mutex> lock(received.mutex);
      for (GstElement* sink : received.sinks)
        gst_element_send_event(
            sink,
            gst_event_new_custom(
                GST_EVENT_CUSTOM_UPSTREAM,
                gst_structure_new(
                    "GstForceKeyUnit",
                    "running-time",
                    GST_TYPE_CLOCK_TIME,
                    GST_CLOCK_TIME_NONE,
                    "all-headers",
                    G_TYPE_BOOLEAN,
                    FALSE,
                    "count",
                    G_TYPE_UINT,
                    static_cast<guint>(attempt / 40),
                    nullptr)));
    }
    expect(gst_app_src_push_buffer(GST_APP_SRC(video), rtp_packet(96, following++, 12345)) == GST_FLOW_OK);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(asked > 0);
  gst_pad_remove_probe(fed, asking);
  gst_object_unref(fed);
  // The next peer is not this browser's: the tracks drain under their own numbers again.
  hstream::webrtc_endpoint_detach_peer(endpoint);
  GstPad* valve_input = gst_ghost_pad_get_target(GST_GHOST_PAD(input));
  GstElement* valve = gst_pad_get_parent_element(valve_input);
  GstPad* valve_output = gst_element_get_static_pad(valve, "src");
  GstPad* drain_input = gst_pad_get_peer(valve_output);
  GstElement* drain = gst_pad_get_parent_element(drain_input);
  expect(std::string(G_OBJECT_TYPE_NAME(drain)) == "GstFakeSink");
  gst_object_unref(drain);
  gst_object_unref(drain_input);
  gst_object_unref(valve_output);
  gst_object_unref(valve);
  gst_object_unref(valve_input);
  g_signal_handlers_disconnect_by_data(peer, receiver);
  g_signal_handlers_disconnect_by_data(receiver, peer);
  // And the browser's next peer is bound afresh: nothing of the last one is left.
  GstElement* next = hstream::webrtc_endpoint_reset_peer(endpoint);
  expect(next && next != peer);
  expect(hstream::webrtc_endpoint_accept_offer(endpoint, offer->sdp) == hstream::WebRtcOffer::kAccepted);
  expect(GST_BIN_NUMCHILDREN(endpoint) == bound);
  gst_webrtc_session_description_free(offer);
  hstream::webrtc_endpoint_detach_peer(endpoint);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(next);
  gst_object_unref(peer);
  gst_object_unref(input);
  gst_object_unref(audio_input);
  gst_object_unref(pipeline);
}

// Each of an offer's formats against what a track carries. No transport is
// made: the peer reads the offer and answers it.
void offered_formats() {
  struct Case {
    const char* track; // What the track's caps say of its profile.
    const char* offer;
    const char* answered; // The format answered; kRefused, kWaits or kLeftOut.
    bool single = false; // The track is sent in single NAL units, not in mode 1.
  };
  static const char* const kRefused = "the endpoint refuses the offer";
  static const char* const kWaits = "the endpoint waits for the track's caps";
  static const char* const kLeftOut = "the peer's answer does not send the track";
  const std::string single = "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000";
  const std::string h264 = single + ",packetization-mode=(string)1";
  // A browser offers to ask for a lost packet of each video format again and
  // binds a retransmission format to it, the number after its own. Here every
  // H.264 format has both but 102, which has the reports and nothing bound.
  std::string browser =
      "m=video 9 UDP/TLS/RTP/SAVPF 96 100 101 102 104 105 106 107 108 109 110 111 114 115 112 113 116 117 118 119\r\n"
      "c=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:96 VP8/90000\r\n"
      // The first H.264 format in mode 1 is High 4:2:2, which no track below
      // carries: a track that is given it was given it for want of its own.
      "a=rtpmap:100 H264/90000\r\n"
      "a=fmtp:100 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=7a001f\r\n"
      // A format that names no profile is Baseline.
      "a=rtpmap:102 H264/90000\r\n"
      "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1\r\n"
      "a=rtpmap:104 H264/90000\r\n"
      "a=fmtp:104 level-asymmetry-allowed=1;packetization-mode=0;profile-level-id=42e01f\r\n"
      "a=rtpmap:106 H264/90000\r\n"
      "a=fmtp:106 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
      // Parameter names are matched whatever their case, and spaces dropped.
      "a=rtpmap:108 H264/90000\r\n"
      "a=fmtp:108 level-asymmetry-allowed=1; Packetization-Mode=1 ;Profile-Level-Id=4d001f\r\n"
      "a=rtpmap:110 H264/90000\r\n"
      "a=fmtp:110 level-asymmetry-allowed=1;profile-level-id=64001f\r\n"
      "a=rtpmap:114 H264/90000\r\n"
      "a=fmtp:114 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640c1f\r\n"
      "a=rtpmap:112 H264/90000\r\n"
      "a=fmtp:112 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64001f\r\n"
      "a=rtpmap:116 H264/90000\r\n"
      "a=fmtp:116 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=f4001f\r\n"
      "a=rtpmap:118 H264/90000\r\n"
      "a=fmtp:118 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=6e001f\r\n";
  for (int format : {100, 102, 104, 106, 108, 110, 114, 112, 116, 118}) {
    const std::string number = std::to_string(format), again = std::to_string(format + 1);
    browser += "a=rtcp-fb:" + number + " nack\r\na=rtcp-fb:" + number + " nack pli\r\n";
    if (format != 102)
      browser += "a=rtpmap:" + again + " rtx/90000\r\na=fmtp:" + again + " apt=" + number + "\r\n";
  }
  const std::string session = "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0\r\n";
  const std::string transport =
      "a=ice-ufrag:test\r\na=ice-pwd:0123456789abcdef01234567\r\na=setup:actpass\r\n"
      "a=fingerprint:sha-256 "
      "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n";
  const std::string offered = session + browser + transport;
  std::string sending = offered;
  sending.replace(sending.find("a=recvonly"), 10, "a=sendonly");
  std::string inactive = offered;
  inactive.replace(inactive.find("a=recvonly"), 10, "a=inactive");
  std::string undirected = offered;
  undirected.erase(undirected.find("a=recvonly\r\n"), 12);
  const std::string other_codec = session +
      "m=video 9 UDP/TLS/RTP/SAVPF 96\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:96 VP8/90000\r\n" +
      transport;
  const std::string audio_only = session +
      "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:111 opus/48000/2\r\n" +
      transport;
  const std::string single_only = session +
      "m=video 9 UDP/TLS/RTP/SAVPF 104 110\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:104 H264/90000\r\n"
      "a=fmtp:104 level-asymmetry-allowed=1;packetization-mode=0;profile-level-id=42e01f\r\n"
      "a=rtpmap:110 H264/90000\r\n"
      "a=fmtp:110 level-asymmetry-allowed=1;profile-level-id=64001f\r\n" +
      transport;
  const std::vector<Case> cases{
      // A payloader fed byte-stream, as the preview's are, publishes the
      // parameter sets and no profile-level-id: the SPS says what it carries,
      // here High at level 5.1, Constrained Baseline, and Main after a PPS.
      {"sprop-parameter-sets=(string)\"Z2QAM6w=,aM48gA==\"", offered.c_str(), "112"},
      {"sprop-parameter-sets=(string)\"Z0LAHow=,aM48gA==\"", offered.c_str(), "106"},
      {"sprop-parameter-sets=(string)\"aM48gA==,Z00AKKw=\"", offered.c_str(), "108"},
      // Its first caps can come before the parameter sets: nothing says yet.
      {"a-framerate=(string)30", offered.c_str(), kWaits},
      {"sprop-parameter-sets=(string)\"aM48gA==\"", offered.c_str(), kWaits},
      // Level 5.1 from the encoder, level 3.1 in the offer: one profile. The
      // format that names no packetization mode means single NAL units, and
      // constrained High, offered before High, is another profile. Main with
      // the flag of constraint set 1 is Main still.
      {"profile-level-id=(string)640033", offered.c_str(), "112"},
      {"profile-level-id=(string)640c33", offered.c_str(), "114"},
      {"profile-level-id=(string)f40033", offered.c_str(), "116"},
      {"profile-level-id=(string)4d0028", offered.c_str(), "108"},
      {"profile-level-id=(string)4d4028", offered.c_str(), "108"},
      // Constrained Baseline is spelled 42c0, 42e0, 4d80 and 58c0; Baseline,
      // which is another profile, 4200 and 5880. Its format is the one the
      // offer binds no retransmission to.
      {"profile-level-id=(string)42c01e", offered.c_str(), "106"},
      {"profile-level-id=(string)4d8028", offered.c_str(), "106"},
      {"profile-level-id=(string)58c01e", offered.c_str(), "106"},
      {"profile-level-id=(string)42001f", offered.c_str(), "102"},
      {"profile-level-id=(string)58801e", offered.c_str(), "102"},
      // High 10 is not a profile the table has and is offered last: a profile
      // the table does not have is itself and no other.
      {"profile-level-id=(string)6e0033", offered.c_str(), "118"},
      // CAVLC 4:4:4 Intra is not offered. It goes out under the browser's first
      // format of its packetization mode, as it did when the sender offered
      // without naming a profile; so does a track whose caps spell none.
      {"profile-level-id=(string)2c0033", offered.c_str(), "100"},
      {"profile-level-id=(string)64", offered.c_str(), "100"},
      // A payloader fed avc also writes GStreamer's name for its profile, and
      // GStreamer names the offer's too. Neither name decides anything: not for
      // a profile that is offered, nor for one of two spellings, nor for one
      // that is not offered.
      {"profile-level-id=(string)640c0c,profile=(string)constrained-high", offered.c_str(), "114"},
      {"profile-level-id=(string)4d8028,profile=(string)main", offered.c_str(), "106"},
      {"profile-level-id=(string)2c0033,profile=(string)cavlc-4:4:4-intra", offered.c_str(), "100"},
      // Single NAL units. VP8 comes first in the offer, with no mode and no
      // profile to its name, and is not what the track carries; Baseline has no
      // single NAL unit format there and Constrained Baseline's is the first.
      {"profile-level-id=(string)42e01f", offered.c_str(), "104", true},
      {"profile-level-id=(string)42000a", offered.c_str(), "104", true},
      // A browser that does not receive video, or H.264, or receives single
      // NAL units alone, or offers audio alone.
      {"profile-level-id=(string)640033", sending.c_str(), kRefused},
      {"profile-level-id=(string)640033", inactive.c_str(), kRefused},
      {"profile-level-id=(string)640033", other_codec.c_str(), kRefused},
      {"profile-level-id=(string)640033", single_only.c_str(), kRefused},
      {"profile-level-id=(string)640033", audio_only.c_str(), kRefused},
      // webrtcbin rejects a section that names no direction, whatever the
      // endpoint bound to it: the answer is the last word on what is sent.
      {"profile-level-id=(string)640033", undirected.c_str(), kLeftOut},
  };
  for (const auto& item : cases) {
    GstElement* pipeline = gst_pipeline_new(nullptr);
    GstElement* source = gst_element_factory_make("appsrc", nullptr);
    GstElement* endpoint = hstream::webrtc_endpoint_create("format-endpoint", nullptr);
    GstCaps* caps = gst_caps_from_string(((item.single ? single : h264) + "," + item.track).c_str());
    expect(caps);
    GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
    expect(input);
    g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
    expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
    expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
    expect(gst_app_src_push_buffer(GST_APP_SRC(source), rtp_packet(96, 1, 1)) == GST_FLOW_OK);
    GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
    expect(peer);
    GstSDPMessage* sdp = nullptr;
    expect(gst_sdp_message_new_from_text(item.offer, &sdp) == GST_SDP_OK);
    auto accepted = hstream::WebRtcOffer::kWaiting;
    for (int attempt = 0; attempt < (item.answered == kWaits ? 40 : 200) && accepted == hstream::WebRtcOffer::kWaiting;
         ++attempt) {
      accepted = hstream::webrtc_endpoint_accept_offer(endpoint, sdp);
      if (accepted == hstream::WebRtcOffer::kWaiting)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    expect(
        accepted ==
        (item.answered == kRefused     ? hstream::WebRtcOffer::kRejected
             : item.answered == kWaits ? hstream::WebRtcOffer::kWaiting
                                       : hstream::WebRtcOffer::kAccepted));
    if (accepted == hstream::WebRtcOffer::kAccepted) {
      auto* offer = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, sdp);
      apply(peer, "set-remote-description", offer);
      auto* answer = describe(peer, "create-answer", "answer");
      expect(gst_sdp_message_medias_len(answer->sdp) == 1);
      if (item.answered == kLeftOut) {
        expect(!hstream::webrtc_endpoint_answer_sends_tracks(endpoint, answer->sdp));
      } else {
        // The answer has the format and the retransmission format the offer
        // binds to it, and no other; a format the offer binds none to is
        // answered alone.
        const GstSDPMedia* answered = gst_sdp_message_get_media(answer->sdp, 0);
        const std::string again = retransmission_of(gst_sdp_message_get_media(offer->sdp, 0), item.answered);
        expect(again.empty() == (std::string(item.answered) == "102"));
        expect(has_format(answered, item.answered, "sendonly", nullptr, !again.empty()));
        expect(again.empty() || retransmits(answered, item.answered, again));
        expect(hstream::webrtc_endpoint_answer_sends_tracks(endpoint, answer->sdp));
        // A browser can leave the moment it has the answer. The peer is
        // retired once its description is applied, not during.
        expect(hstream::webrtc_endpoint_set_local_description(endpoint, answer));
        hstream::webrtc_endpoint_detach_peer(endpoint);
        // Nothing is left to answer with: an offer waits for the next peer,
        // and there is no peer to give a description.
        expect(hstream::webrtc_endpoint_accept_offer(endpoint, offer->sdp) == hstream::WebRtcOffer::kWaiting);
        expect(!hstream::webrtc_endpoint_set_local_description(endpoint, answer));
      }
      gst_webrtc_session_description_free(answer);
      gst_webrtc_session_description_free(offer);
    } else {
      gst_sdp_message_free(sdp);
    }
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(peer);
    gst_object_unref(input);
    gst_object_unref(pipeline);
  }
}

// An answer sends a track in a section of its kind that has a port and says
// sendonly; a section with either alone leaves the track out.
void answers() {
  GstElement* endpoint =
      GST_ELEMENT(gst_object_ref_sink(hstream::webrtc_endpoint_create("answered-endpoint", nullptr)));
  GstCaps* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  gst_caps_unref(caps);
  expect(input);
  const auto sends = [&](const char* kind, const char* port, const char* direction) {
    const std::string text = std::string("v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\nm=") + kind + " " + port +
        " UDP/TLS/RTP/SAVPF 106\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=" + direction + "\r\n";
    GstSDPMessage* sdp = nullptr;
    expect(gst_sdp_message_new_from_text(text.c_str(), &sdp) == GST_SDP_OK);
    const bool sent = hstream::webrtc_endpoint_answer_sends_tracks(endpoint, sdp);
    gst_sdp_message_free(sdp);
    return sent;
  };
  expect(sends("video", "9", "sendonly"));
  expect(!sends("video", "0", "sendonly"));
  expect(!sends("video", "9", "recvonly"));
  expect(!sends("video", "9", "inactive"));
  expect(!sends("audio", "9", "sendonly"));
  gst_object_unref(input);
  gst_object_unref(endpoint);
}

// A track that goes out under another profile's format is said so once, when
// the tracks are bound: not at each look at an offer while another track still
// waits for its caps.
std::atomic<int> said{0};
void said_once() {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* video = gst_element_factory_make("appsrc", nullptr);
  GstElement* audio = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("said-endpoint", nullptr);
  GstCaps* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "profile-level-id=(string)6e0033");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  g_object_set(video, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  GstCaps* audio_caps = gst_caps_from_string(
      "application/x-rtp,media=audio,encoding-name=OPUS,payload=97,clock-rate=48000,encoding-params=(string)2");
  GstPad* audio_input = hstream::webrtc_endpoint_add_track(endpoint, audio_caps);
  // The audio source has no caps until it is given them below.
  g_object_set(audio, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  expect(input && audio_input);
  gst_bin_add_many(GST_BIN(pipeline), video, audio, endpoint, nullptr);
  expect(gst_element_link_pads(video, "src", endpoint, "sink_0"));
  expect(gst_element_link_pads(audio, "src", endpoint, "sink_1"));
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  expect(gst_app_src_push_buffer(GST_APP_SRC(video), rtp_packet(96, 1, 1)) == GST_FLOW_OK);
  GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
  expect(peer);
  const std::string offer =
      "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0 1\r\n"
      "m=video 9 UDP/TLS/RTP/SAVPF 106\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:106 H264/90000\r\n"
      "a=fmtp:106 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
      "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\na=mid:1\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:111 opus/48000/2\r\n";
  GstSDPMessage* sdp = nullptr;
  expect(gst_sdp_message_new_from_text(offer.c_str(), &sdp) == GST_SDP_OK);
  GPrintFunc before = g_set_printerr_handler(+[](const gchar* text) {
    if (std::strstr(text, "no H.264 format"))
      ++said;
  });
  // The video's caps come within these looks; the audio's do not.
  for (int look = 0; look < 40; ++look) {
    expect(hstream::webrtc_endpoint_accept_offer(endpoint, sdp) == hstream::WebRtcOffer::kWaiting);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(!said);
  gst_app_src_set_caps(GST_APP_SRC(audio), audio_caps);
  gst_caps_unref(audio_caps);
  expect(gst_app_src_push_buffer(GST_APP_SRC(audio), rtp_packet(97, 1, 2)) == GST_FLOW_OK);
  auto accepted = hstream::WebRtcOffer::kWaiting;
  for (int attempt = 0; attempt < 200 && accepted == hstream::WebRtcOffer::kWaiting; ++attempt) {
    accepted = hstream::webrtc_endpoint_accept_offer(endpoint, sdp);
    if (accepted == hstream::WebRtcOffer::kWaiting)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(accepted == hstream::WebRtcOffer::kAccepted);
  expect(said == 1);
  g_set_printerr_handler(before);
  gst_sdp_message_free(sdp);
  hstream::webrtc_endpoint_detach_peer(endpoint);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(peer);
  gst_object_unref(input);
  gst_object_unref(audio_input);
  gst_object_unref(pipeline);
}

// A track that ended before the browser's peer is bound like the others, and
// its end is not handed to the new peer: the endpoint keeps that to itself.
void ended_track() {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* video = gst_element_factory_make("appsrc", nullptr);
  GstElement* audio = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("ended-endpoint", nullptr);
  GstCaps* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "sprop-parameter-sets=(string)\"Z0LAHow=,aM48gA==\"");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  g_object_set(video, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  caps = gst_caps_from_string(
      "application/x-rtp,media=audio,encoding-name=OPUS,payload=97,clock-rate=48000,encoding-params=(string)2");
  GstPad* audio_input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  g_object_set(audio, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  expect(input && audio_input);
  gst_bin_add_many(GST_BIN(pipeline), video, audio, endpoint, nullptr);
  expect(gst_element_link_pads(video, "src", endpoint, "sink_0"));
  expect(gst_element_link_pads(audio, "src", endpoint, "sink_1"));
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  expect(gst_app_src_push_buffer(GST_APP_SRC(video), rtp_packet(96, 1, 1)) == GST_FLOW_OK);
  expect(gst_app_src_push_buffer(GST_APP_SRC(audio), rtp_packet(97, 1, 2)) == GST_FLOW_OK);
  gst_app_src_end_of_stream(GST_APP_SRC(audio));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
  expect(peer);
  std::atomic<int> ended{0};
  GstPad* audio_pad = gst_element_get_static_pad(peer, "sink_1");
  expect(audio_pad);
  gst_pad_add_probe(
      audio_pad,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      +[](GstPad*, GstPadProbeInfo* info, gpointer data) {
        if (GST_EVENT_TYPE(GST_PAD_PROBE_INFO_EVENT(info)) == GST_EVENT_EOS)
          ++*static_cast<std::atomic<int>*>(data);
        return GST_PAD_PROBE_OK;
      },
      &ended,
      nullptr);
  const std::string offer =
      "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0 1\r\n"
      "m=video 9 UDP/TLS/RTP/SAVPF 106\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:106 H264/90000\r\n"
      "a=fmtp:106 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
      // G722 comes first, and is not what the audio track carries.
      "m=audio 9 UDP/TLS/RTP/SAVPF 9 111\r\nc=IN IP4 0.0.0.0\r\na=mid:1\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:9 G722/8000\r\na=rtpmap:111 opus/48000/2\r\n";
  GstSDPMessage* sdp = nullptr;
  expect(gst_sdp_message_new_from_text(offer.c_str(), &sdp) == GST_SDP_OK);
  auto accepted = hstream::WebRtcOffer::kWaiting;
  for (int attempt = 0; attempt < 200 && accepted == hstream::WebRtcOffer::kWaiting; ++attempt) {
    accepted = hstream::webrtc_endpoint_accept_offer(endpoint, sdp);
    if (accepted == hstream::WebRtcOffer::kWaiting)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(accepted == hstream::WebRtcOffer::kAccepted);
  gst_sdp_message_free(sdp);
  GstCaps* given = gst_pad_get_current_caps(audio_pad);
  int number = 0;
  expect(given && gst_structure_get_int(gst_caps_get_structure(given, 0), "payload", &number) && number == 111);
  gst_caps_unref(given);
  expect(!ended);
  gst_object_unref(audio_pad);
  hstream::webrtc_endpoint_detach_peer(endpoint);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(peer);
  gst_object_unref(input);
  gst_object_unref(audio_input);
  gst_object_unref(pipeline);
}

// A pipeline that stops under a busy peer closes it with its local description
// still queued, and webrtcbin drops that unanswered. The endpoint must not
// wait for it when the peer is retired afterwards.
void dropped_description() {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("dropped-endpoint", nullptr);
  GstCaps* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "sprop-parameter-sets=(string)\"Z0LAHow=,aM48gA==\"");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  expect(input);
  g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
  expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  expect(gst_app_src_push_buffer(GST_APP_SRC(source), rtp_packet(96, 1, 1)) == GST_FLOW_OK);
  struct Busy {
    GstElement* endpoint;
    GstElement* peer;
    std::atomic<bool> given{false};
  } busy{endpoint, hstream::webrtc_endpoint_reset_peer(endpoint)};
  expect(busy.peer);
  const std::string text =
      "v=0\r\no=- 1 2 IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\na=group:BUNDLE 0\r\n"
      "m=video 9 UDP/TLS/RTP/SAVPF 106\r\nc=IN IP4 0.0.0.0\r\na=mid:0\r\na=recvonly\r\na=rtcp-mux\r\n"
      "a=rtpmap:106 H264/90000\r\n"
      "a=fmtp:106 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\r\n"
      "a=ice-ufrag:test\r\na=ice-pwd:0123456789abcdef01234567\r\na=setup:actpass\r\n"
      "a=fingerprint:sha-256 "
      "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\r\n";
  GstSDPMessage* sdp = nullptr;
  expect(gst_sdp_message_new_from_text(text.c_str(), &sdp) == GST_SDP_OK);
  auto accepted = hstream::WebRtcOffer::kWaiting;
  for (int attempt = 0; attempt < 200 && accepted == hstream::WebRtcOffer::kWaiting; ++attempt) {
    accepted = hstream::webrtc_endpoint_accept_offer(endpoint, sdp);
    if (accepted == hstream::WebRtcOffer::kWaiting)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  expect(accepted == hstream::WebRtcOffer::kAccepted);
  auto* offer = gst_webrtc_session_description_new(GST_WEBRTC_SDP_TYPE_OFFER, sdp);
  apply(busy.peer, "set-remote-description", offer);
  gst_webrtc_session_description_free(offer);
  // The answer arrives on the peer's own thread. That thread gives the
  // endpoint the description and then stays busy until the peer has been told
  // to stop, so the description is still queued when the peer closes.
  GstPromise* created = gst_promise_new_with_change_func(
      +[](GstPromise* promise, gpointer data) {
        auto& busy = *static_cast<Busy*>(data);
        GstWebRTCSessionDescription* answer = nullptr;
        expect(gst_structure_get(
            gst_promise_get_reply(promise), "answer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &answer, nullptr));
        expect(hstream::webrtc_endpoint_set_local_description(busy.endpoint, answer));
        gst_webrtc_session_description_free(answer);
        busy.given = true;
        for (GstState target = GST_STATE_PLAYING; target != GST_STATE_NULL;) {
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
          GST_OBJECT_LOCK(busy.peer);
          target = GST_STATE_TARGET(busy.peer);
          GST_OBJECT_UNLOCK(busy.peer);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
      },
      &busy,
      nullptr);
  g_signal_emit_by_name(busy.peer, "create-answer", nullptr, created);
  for (int attempt = 0; attempt < 1000 && !busy.given; ++attempt)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  expect(busy.given);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_promise_unref(created);
  GstWebRTCSessionDescription* applied = nullptr;
  g_object_get(busy.peer, "current-local-description", &applied, nullptr);
  expect(!applied); // The peer closed before it reached the description.
  hstream::webrtc_endpoint_detach_peer(endpoint);
  gst_object_unref(busy.peer);
  gst_object_unref(input);
  gst_object_unref(pipeline);
}

void paused_drain_replacement() {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("paused-endpoint", nullptr);
  GstCaps* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  GstPad* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  expect(input);
  g_object_set(source, "caps", caps, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
  expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
  expect(gst_element_set_state(pipeline, GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE);
  for (int replacement = 0; replacement < 2; ++replacement) {
    GstPad* valve_input = gst_ghost_pad_get_target(GST_GHOST_PAD(input));
    GstElement* valve = gst_pad_get_parent_element(valve_input);
    GstPad* valve_output = gst_element_get_static_pad(valve, "src");
    GstPad* drain_input = gst_pad_get_peer(valve_output);
    GstElement* drain = gst_pad_get_parent_element(drain_input);
    std::atomic<bool> prerolled{false};
    g_object_set(drain, "signal-handoffs", TRUE, nullptr);
    g_signal_connect(
        drain,
        "preroll-handoff",
        G_CALLBACK(+[](GstElement*, GstBuffer*, GstPad*, gpointer data) {
          static_cast<std::atomic<bool>*>(data)->store(true);
        }),
        &prerolled);
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = 0;
    expect(gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK);
    for (int attempt = 0; attempt < 200 && !prerolled.load(); ++attempt)
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    expect(prerolled.load());
    // The streaming thread now holds the valve input lock waiting for PLAYING.
    // Replacing the drain must first unblock preroll, without needing Resume
    // on the same main context that is performing this replacement.
    GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
    expect(peer);
    hstream::webrtc_endpoint_detach_peer(endpoint);
    gst_object_unref(peer);
    gst_object_unref(drain);
    gst_object_unref(drain_input);
    gst_object_unref(valve_output);
    gst_object_unref(valve);
    gst_object_unref(valve_input);
  }
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  gst_app_src_end_of_stream(GST_APP_SRC(source));
  expect_eos(pipeline);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(input);
  gst_object_unref(pipeline);
}

void run(bool replace, bool detach) {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* source = gst_element_factory_make("appsrc", nullptr);
  GstElement* audio = gst_element_factory_make("appsrc", nullptr);
  GstElement* endpoint = hstream::webrtc_endpoint_create("endpoint", nullptr);
  GstCaps* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  GstPad* ghost = hstream::webrtc_endpoint_add_track(endpoint, caps);
  expect(ghost);
  caps = gst_caps_make_writable(caps);
  gst_caps_set_simple(
      caps,
      "payload",
      G_TYPE_INT,
      112,
      "packetization-mode",
      G_TYPE_STRING,
      "1",
      "profile-level-id",
      G_TYPE_STRING,
      "42c00b",
      "ssrc",
      G_TYPE_UINT,
      12345u,
      nullptr);
  g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  GstCaps* audio_caps =
      gst_caps_from_string("application/x-rtp,media=audio,encoding-name=OPUS,payload=97,clock-rate=48000");
  GstPad* audio_ghost = hstream::webrtc_endpoint_add_track(endpoint, audio_caps);
  expect(audio_ghost);
  audio_caps = gst_caps_make_writable(audio_caps);
  gst_caps_set_simple(audio_caps, "payload", G_TYPE_INT, 113, nullptr);
  g_object_set(audio, "caps", audio_caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(audio_caps);
  gst_bin_add_many(GST_BIN(pipeline), source, audio, endpoint, nullptr);
  expect(gst_element_link_pads(audio, "src", endpoint, "sink_1"));
  expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
  expect(!hstream::webrtc_endpoint_prepare_offer(endpoint));
  expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  auto push = [&] {
    GstBuffer* buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
    GST_BUFFER_PTS(buffer) = 0;
    expect(gst_app_src_push_buffer(GST_APP_SRC(source), buffer) == GST_FLOW_OK);
  };
  push();
  GstBuffer* audio_buffer = gst_buffer_new_allocate(nullptr, 16, nullptr);
  GST_BUFFER_PTS(audio_buffer) = 0;
  expect(gst_app_src_push_buffer(GST_APP_SRC(audio), audio_buffer) == GST_FLOW_OK);
  if (replace) {
    GstElement* previous = nullptr;
    for (int i = 0; i < 5; ++i) {
      GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
      expect(peer && peer != previous);
      GstWebRTCSessionDescription* description = nullptr;
      g_object_get(peer, "local-description", &description, nullptr);
      expect(!description);
      bool ready = false;
      for (int attempt = 0; attempt < 100 && !ready; ++attempt) {
        ready = hstream::webrtc_endpoint_prepare_offer(endpoint);
        if (!ready)
          std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
      expect(ready);
      GstPromise* promise = gst_promise_new();
      g_signal_emit_by_name(peer, "create-offer", nullptr, promise);
      expect(gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED);
      const GstStructure* reply = gst_promise_get_reply(promise);
      expect(gst_structure_get(reply, "offer", GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &description, nullptr));
      expect(gst_sdp_message_medias_len(description->sdp) == 2);
      // This side's own offer binds a retransmission format to the video and
      // takes the receiver's reports for it; the audio is offered alone.
      const GstSDPMedia* offered_video = gst_sdp_message_get_media(description->sdp, 0);
      const GstSDPMedia* offered_audio = gst_sdp_message_get_media(description->sdp, 1);
      expect(std::string(gst_sdp_media_get_format(offered_video, 0)) == "112");
      expect(retransmits(offered_video, "112", retransmission_of(offered_video, "112")));
      expect(gst_sdp_media_formats_len(offered_audio) == 1);
      expect(std::string(gst_sdp_media_get_format(offered_audio, 0)) == "113");
      const char* fmtp = gst_sdp_media_get_attribute_val(gst_sdp_message_get_media(description->sdp, 0), "fmtp");
      expect(fmtp && std::string(fmtp).find("profile-level-id=42c00b") != std::string::npos);
      gst_webrtc_session_description_free(description);
      gst_promise_unref(promise);
      GstPad* current = gst_element_get_static_pad(endpoint, "sink_0");
      expect(current == ghost);
      gst_object_unref(current);
      push();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      if (previous)
        gst_object_unref(previous);
      previous = peer;
    }
    gst_app_src_end_of_stream(GST_APP_SRC(audio));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    GstObject* parent = gst_object_get_parent(GST_OBJECT(previous));
    expect(parent == GST_OBJECT(endpoint)); // Audio EOF must not end video.
    gst_object_unref(parent);
    if (detach)
      hstream::webrtc_endpoint_detach_peer(endpoint);
    gst_object_unref(previous);
    push();
  }
  gst_app_src_end_of_stream(GST_APP_SRC(source));
  gst_app_src_end_of_stream(GST_APP_SRC(audio));
  expect_eos(pipeline);
  expect(hstream::webrtc_endpoint_reset_peer(endpoint) == nullptr);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(ghost);
  gst_object_unref(audio_ghost);
  gst_object_unref(pipeline);
}

// A stand-in for a part of a peer's transport. As it leaves PAUSED, which it does while its peer is taken down, it
// posts the error a transport's source has posted there, and it remembers the bus its peer had at that moment.
struct LeavingPart {
  GstElement parent;
};
struct LeavingPartClass {
  GstElementClass parent;
};
G_DEFINE_TYPE(LeavingPart, leaving_part, GST_TYPE_ELEMENT)
GWeakRef bus_while_leaving;
std::atomic<int> parts_left{0};
GstStateChangeReturn leaving_part_change_state(GstElement* part, GstStateChange transition) {
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    if (GstObject* peer = gst_object_get_parent(GST_OBJECT(part))) {
      GstBus* bus = gst_element_get_bus(GST_ELEMENT(peer));
      g_weak_ref_set(&bus_while_leaving, bus);
      if (bus)
        gst_object_unref(bus);
      gst_object_unref(peer);
    }
    GST_ELEMENT_ERROR(
        part, STREAM, FAILED, ("Internal data stream error."), ("streaming stopped, reason not-negotiated (-4)"));
    ++parts_left;
  }
  return GST_ELEMENT_CLASS(leaving_part_parent_class)->change_state(part, transition);
}
void leaving_part_class_init(LeavingPartClass* type) {
  GST_ELEMENT_CLASS(type)->change_state = leaving_part_change_state;
  gst_element_class_set_static_metadata(
      GST_ELEMENT_CLASS(type), "Leaving part", "Generic", "Posts an error as it leaves PAUSED", "HStream");
}
void leaving_part_init(LeavingPart*) {}

// The text of the first ERROR waiting on a pipeline's bus, or of the first to come within the wait. Empty: none.
std::string error_on_bus(GstElement* pipeline, GstClockTime wait) {
  GstBus* bus = gst_element_get_bus(pipeline);
  GstMessage* message = gst_bus_timed_pop_filtered(bus, wait, GST_MESSAGE_ERROR);
  gst_object_unref(bus);
  if (!message)
    return {};
  GError* error = nullptr;
  gst_message_parse_error(message, &error, nullptr);
  std::string text = error && error->message ? error->message : "an error without a message";
  g_clear_error(&error);
  gst_message_unref(message);
  return text;
}
void must(bool held, const std::string& otherwise) {
  if (!held) {
    std::fprintf(stderr, "WebRTC endpoint check failed: %s\n", otherwise.c_str());
    std::abort();
  }
}
struct Bench {
  GstElement* pipeline = gst_pipeline_new(nullptr);
  GstElement* endpoint = nullptr;
  GstPad* input = nullptr;
  explicit Bench(const char* name) {
    GstElement* source = gst_element_factory_make("appsrc", nullptr);
    endpoint = hstream::webrtc_endpoint_create(name, nullptr);
    GstCaps* caps = gst_caps_from_string(
        "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1");
    input = hstream::webrtc_endpoint_add_track(endpoint, caps);
    g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
    gst_caps_unref(caps);
    expect(source && input);
    gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
    expect(gst_element_link_pads(source, "src", endpoint, "sink_0"));
    expect(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE);
  }
  // A peer with a part in it that posts an error as the peer is taken down.
  std::pair<GstElement*, GstElement*> peer_with_part() {
    GstElement* peer = hstream::webrtc_endpoint_reset_peer(endpoint);
    expect(peer);
    GstElement* part = GST_ELEMENT(g_object_new(leaving_part_get_type(), nullptr));
    expect(gst_bin_add(GST_BIN(peer), part) && gst_element_sync_state_with_parent(part));
    return {peer, part};
  }
  ~Bench() {
    gst_element_set_state(pipeline, GST_STATE_NULL);
    gst_object_unref(input);
    gst_object_unref(pipeline);
  }
};
std::mutex retired_lines_lock;
std::vector<std::string> retired_lines;

// What a peer says once the endpoint has begun to retire it is no message of the pipeline's: a browser's last
// packets can meet a transport that is being taken down, and on the pipeline's bus the error that follows is the
// run's failure. The peer's own words before that, and every other element's at any time, are heard as before.
void retired_peer_is_not_heard() {
  g_weak_ref_init(&bus_while_leaving, nullptr);
  GPrintFunc before = g_set_printerr_handler(+[](const gchar* text) {
    if (std::strstr(text, "was being retired")) {
      std::lock_guard<std::mutex> lock(retired_lines_lock);
      retired_lines.emplace_back(text);
    }
    std::fputs(text, stderr);
  });
  {
    // A hundred peers one after another, as a long session has them: none is heard, each is named in one line,
    // and the bus each was given went with it.
    Bench bench("retiring-endpoint");
    for (int retired = 0; retired < 100; ++retired) {
      auto [peer, part] = bench.peer_with_part();
      gchar* name = gst_element_get_name(peer);
      hstream::webrtc_endpoint_detach_peer(bench.endpoint);
      const std::string heard = error_on_bus(bench.pipeline, 0);
      must(heard.empty(), "a peer that was being retired failed its pipeline: \"" + heard + "\" was on the bus");
      must(parts_left == retired + 1, "the peer's part did not leave PAUSED while the peer was retired");
      std::string line;
      {
        std::lock_guard<std::mutex> lock(retired_lines_lock);
        must(retired_lines.size() == static_cast<size_t>(retired) + 1, "a retired peer's error was not said once");
        line = retired_lines.back();
      }
      must(
          line.find(std::string("the peer ") + name + " was being retired") != std::string::npos &&
              line.find("Internal data stream error.") != std::string::npos &&
              line.find("reason not-negotiated (-4)") != std::string::npos && line.find('\n') == line.size() - 1,
          "the line of a retired peer's error does not name the peer, the error and its reason: " + line);
      gpointer kept = g_weak_ref_get(&bus_while_leaving);
      must(!kept, "the bus a retired peer was given outlived the peer's removal");
      GstBus* left = gst_element_get_bus(peer);
      must(!left, "a retired peer still has a bus");
      must(GST_OBJECT_PARENT(peer) == nullptr, "a retired peer is still in its endpoint");
      g_free(name);
      gst_object_unref(peer);
    }
  }
  {
    Bench bench("heard-endpoint");
    // A peer that is not being retired is the pipeline's to hear.
    auto [peer, part] = bench.peer_with_part();
    GST_ELEMENT_ERROR(part, STREAM, FAILED, ("A live peer's error"), (nullptr));
    std::string heard = error_on_bus(bench.pipeline, GST_SECOND);
    must(heard == "A live peer's error", "a live peer's error did not reach the pipeline's bus: \"" + heard + "\"");
    hstream::webrtc_endpoint_detach_peer(bench.endpoint);
    heard = error_on_bus(bench.pipeline, 0);
    must(heard.empty(), "a peer that was being retired failed its pipeline: \"" + heard + "\" was on the bus");
    // So is an element of the endpoint's own outside the peer, after a peer was retired: here the track's valve,
    // in the words of the preview's selected stream.
    GstPad* valve_input = gst_ghost_pad_get_target(GST_GHOST_PAD(bench.input));
    GstElement* valve = gst_pad_get_parent_element(valve_input);
    GST_ELEMENT_ERROR(valve, STREAM, FAILED, ("Could not map browser audio/video presentation"), (nullptr));
    heard = error_on_bus(bench.pipeline, GST_SECOND);
    must(
        heard == "Could not map browser audio/video presentation",
        "an error of the endpoint's own element did not reach the pipeline's bus: \"" + heard + "\"");
    gst_object_unref(valve);
    gst_object_unref(valve_input);
    gst_object_unref(peer);
  }
  g_set_printerr_handler(before);
  g_weak_ref_clear(&bus_while_leaving);
}
} // namespace
int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  connected_readiness(false);
  connected_readiness(true);
  browser_offer(false);
  browser_offer(true);
  offered_formats();
  answers();
  said_once();
  ended_track();
  dropped_description();
  paused_drain_replacement();
  run(false, false);
  run(true, true);
  run(true, false);
  retired_peer_is_not_heard();
}
