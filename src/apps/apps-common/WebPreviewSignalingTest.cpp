#include "WebPreviewObserver.h"
#include "WebRtcEndpoint.h"
#include "deepstream_sinks.h"

#include <gst/app/gstappsrc.h>
#include <gst/rtp/gstrtpbuffer.h>
#include <libsoup/soup.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <sys/stat.h>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <regex>
#include <thread>
#include <vector>

// Tests the actual Soup handlers/context drain using synthetic identities.
// There is no video decoder here, and receipts do not establish visible pixels.
GST_DEBUG_CATEGORY(NVDS_APP);
namespace {
void check(bool value, const char* message) {
  if (!value) {
    std::cerr << message << '\n';
    std::abort();
  }
}
bool pump(const std::function<bool()>& ready, unsigned milliseconds = 3000) {
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
  do {
    while (g_main_context_iteration(nullptr, FALSE)) {
    }
    if (ready())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  } while (std::chrono::steady_clock::now() < deadline);
  return ready();
}
guint free_port() {
  int socket_fd = socket(AF_INET, SOCK_STREAM, 0);
  check(socket_fd >= 0, "Could not reserve test port");
  sockaddr_in address{};
  address.sin_family = AF_INET;
  address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  check(bind(socket_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "Could not bind test port");
  socklen_t length = sizeof(address);
  check(getsockname(socket_fd, reinterpret_cast<sockaddr*>(&address), &length) == 0, "Could not inspect test port");
  close(socket_fd);
  return ntohs(address.sin_port);
}
struct Client {
  SoupWebsocketConnection* connection{nullptr};
  bool complete{false};
  std::vector<std::string> messages;
  ~Client() {
    if (connection) {
      g_signal_handlers_disconnect_by_data(connection, this);
      g_object_unref(connection);
    }
  }
  void Connect(SoupSession* session, guint port, const std::string& path = "/ws", bool allowed = true) {
    const auto uri = "http://127.0.0.1:" + std::to_string(port) + path;
    auto* message = soup_message_new("GET", uri.c_str());
    soup_session_websocket_connect_async(
        session,
        message,
        nullptr,
        nullptr,
#if SOUP_MAJOR_VERSION >= 3
        G_PRIORITY_DEFAULT,
#endif
        nullptr,
        [](GObject* source, GAsyncResult* result, gpointer data) {
          auto* self = static_cast<Client*>(data);
          GError* error = nullptr;
          self->connection = soup_session_websocket_connect_finish(SOUP_SESSION(source), result, &error);
          if (error) {
            std::cerr << error->message << '\n';
            g_error_free(error);
          }
          self->complete = true;
          if (self->connection)
            g_signal_connect(
                self->connection,
                "message",
                G_CALLBACK(+[](SoupWebsocketConnection*, gint, GBytes* bytes, gpointer data) {
                  gsize size = 0;
                  auto* text = static_cast<const char*>(g_bytes_get_data(bytes, &size));
                  static_cast<Client*>(data)->messages.emplace_back(text, size);
                }),
                self);
        },
        this);
    g_object_unref(message);
    check(pump([&] { return complete; }) && (connection != nullptr) == allowed, "Unexpected WebSocket authorization");
  }
  void Send(const std::string& message) {
    soup_websocket_connection_send_text(connection, message.c_str());
  }
};
void deliver(hm::preview::TransportMonitor& monitor, std::uint64_t sequence) {
  hm::preview::FrameIdentityMeta identity{};
  identity.channel = const_cast<char*>("program");
  identity.operation = 1;
  identity.sequence = sequence;
  identity.source_pts = 3600 * GST_SECOND + sequence * GST_MSECOND;
  identity.presentation_pts = sequence * GST_MSECOND;
  check(monitor.Admit(&identity).accepted, "Synthetic identity admission failed");
  const guint8 bytes[]{0, 0, 0, 1, 0x65, 0x80};
  auto* encoded = gst_buffer_new_allocate(nullptr, sizeof(bytes), nullptr);
  gst_buffer_fill(encoded, 0, bytes, sizeof(bytes));
  GST_BUFFER_PTS(encoded) = identity.presentation_pts;
  check(monitor.Encoded(encoded), "Synthetic IDR admission failed");
  gst_buffer_unref(encoded);
  auto* packet = gst_rtp_buffer_new_allocate(2, 0, 0);
  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
  gst_rtp_buffer_map(packet, GST_MAP_WRITE, &rtp);
  gst_rtp_buffer_set_timestamp(&rtp, sequence * 90);
  gst_rtp_buffer_set_ssrc(&rtp, 456);
  gst_rtp_buffer_set_marker(&rtp, true);
  gst_rtp_buffer_unmap(&rtp);
  GST_BUFFER_PTS(packet) = identity.presentation_pts;
  check(monitor.Rtp(packet), "Synthetic marker admission failed");
  gst_buffer_unref(packet);
}
// Which side offers is the client's choice, made in the address it connects
// to. The track here is as the preview's are: High profile H.264 as payload
// type 96, from a payloader that publishes its parameter sets and no
// profile-level-id. The browser's offer gives High the number 112.
void negotiation_direction(SoupSession* session) {
  auto* pipeline = gst_pipeline_new("direction-test");
  auto* source = gst_element_factory_make("appsrc", nullptr);
  auto* endpoint = hstream::webrtc_endpoint_create("endpoint", nullptr);
  auto* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "sprop-parameter-sets=(string)\"Z2QAM6w=,aM48gA==\",ssrc=(uint)456");
  auto* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  check(source && endpoint && input, "Could not create the negotiated track");
  g_object_set(source, "caps", caps, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_caps_unref(caps);
  gst_object_unref(input);
  gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
  check(gst_element_link_pads(source, "src", endpoint, "sink_0"), "Could not link the negotiated track");
  check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Track did not start");
  auto* packet = gst_rtp_buffer_new_allocate(2, 0, 0);
  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
  gst_rtp_buffer_map(packet, GST_MAP_WRITE, &rtp);
  gst_rtp_buffer_set_payload_type(&rtp, 96);
  gst_rtp_buffer_set_ssrc(&rtp, 456);
  gst_rtp_buffer_unmap(&rtp);
  GST_BUFFER_PTS(packet) = 0;
  check(gst_app_src_push_buffer(GST_APP_SRC(source), packet) == GST_FLOW_OK, "Track did not accept a packet");
  NvDsSinkEncoderConfig config{};
  config.webrtc_port = free_port();
  check(start_webrtc_signaling_for_sink(endpoint, &config), "Direction signaling startup failed");
  const std::string offer =
      "v=0\\r\\no=- 1 2 IN IP4 127.0.0.1\\r\\ns=-\\r\\nt=0 0\\r\\na=group:BUNDLE 0\\r\\n"
      "m=video 9 UDP/TLS/RTP/SAVPF 96 102 112\\r\\nc=IN IP4 0.0.0.0\\r\\na=mid:0\\r\\na=recvonly\\r\\na=rtcp-mux\\r\\n"
      "a=rtpmap:96 VP8/90000\\r\\na=rtpmap:102 H264/90000\\r\\n"
      "a=fmtp:102 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=42e01f\\r\\n"
      "a=rtpmap:112 H264/90000\\r\\n"
      "a=fmtp:112 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64001f\\r\\n"
      "a=ice-ufrag:test\\r\\na=ice-pwd:0123456789abcdef01234567\\r\\na=setup:actpass\\r\\n"
      "a=fingerprint:sha-256 "
      "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\\r\\n";
  const auto offered = [&](const std::string& sdp) { return "{\"type\":\"offer\",\"sdp\":\"" + sdp + "\"}"; };
  // Candidates follow a description, so look through all a client was sent.
  const auto sent = [](const Client& client, std::initializer_list<const char*> texts) {
    for (const auto& message : client.messages) {
      bool all = true;
      for (const char* text : texts)
        all = all && message.find(text) != std::string::npos;
      if (all)
        return true;
    }
    return false;
  };
  const auto answered = [&](const Client& client) {
    return sent(
        client,
        {"\"type\":\"answer\"",
         "m=video 9 UDP/TLS/RTP/SAVPF 112\\r\\n",
         "a=sendonly",
         "profile-level-id=64001f",
         "a=setup:active"});
  };
  {
    // A client that says nothing is sent this side's offer, under this side's
    // numbers, and may not offer. The offer binds a retransmission format to
    // the video and takes the receiver's reports of what it is missing.
    Client answering;
    answering.Connect(session, config.webrtc_port);
    check(
        pump([&] {
          return sent(
              answering,
              {"\"type\":\"offer\"",
               "m=video 9 UDP/TLS/RTP/SAVPF 96 ",
               " rtx/90000\\r\\n",
               " apt=96\\r\\n",
               "a=rtcp-fb:96 nack\\r\\n",
               "a=sendonly"});
        }),
        "A client that did not ask to offer was not sent this side's offer");
    answering.Send(offered(offer));
    check(pump([&] { return sent(answering, {"Unexpected WebRTC offer"}); }), "A second offerer was not refused");
    // Its answer is still read, once: this one describes no media.
    answering.Send("{\"type\":\"answer\",\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 127.0.0.1\\r\\ns=-\\r\\nt=0 0\\r\\n\"}");
    check(
        pump([&] { return sent(answering, {"Failed to apply browser SDP answer"}); }),
        "The answer to this side's offer was not read");
    answering.Send("{\"type\":\"answer\",\"sdp\":\"v=0\"}");
    check(pump([&] { return sent(answering, {"Unexpected WebRTC answer"}); }), "A second answer was not refused");
  }
  {
    Client offering;
    offering.Connect(session, config.webrtc_port, "/ws?offer=browser");
    pump([] { return false; }, 300);
    check(offering.messages.empty(), "A client that asked to offer was sent an offer");
    offering.Send("{\"type\":\"answer\",\"sdp\":\"v=0\"}");
    check(pump([&] { return sent(offering, {"Unexpected WebRTC answer"}); }), "An answer to no offer was not refused");
    offering.Send("{\"type\":\"offer\"}");
    check(pump([&] { return sent(offering, {"Offer is missing SDP"}); }), "An offer without SDP was not refused");
    offering.Send(offered(offer));
    check(pump([&] { return answered(offering); }), "The browser's offer was not answered under its payload type");
    check(!sent(offering, {"\"type\":\"offer\""}), "Both sides offered");
    offering.Send(offered(offer));
    check(pump([&] { return sent(offering, {"Unexpected WebRTC offer"}); }), "A second offer was not refused");
    // It was answered, not offered to: an answer from it is still refused.
    const auto refusals = [&] {
      return std::count_if(offering.messages.begin(), offering.messages.end(), [](const std::string& message) {
        return message.find("Unexpected WebRTC answer") != std::string::npos;
      });
    };
    check(refusals() == 1, "An answer to no offer was refused more than once");
    offering.Send("{\"type\":\"answer\",\"sdp\":\"v=0\"}");
    check(pump([&] { return refusals() == 2; }), "A client that offered was let answer");
  }
  {
    // Only that query asks to offer: a client with another is offered to.
    Client other;
    other.Connect(session, config.webrtc_port, "/ws?offer=browsers");
    check(
        pump([&] { return sent(other, {"\"type\":\"offer\"", "m=video 9 UDP/TLS/RTP/SAVPF 96 "}); }),
        "A client with another query was not sent this side's offer");
  }
  // A client can leave the moment it has this side's description, which is
  // when the peer has just begun to apply it and to gather candidates. The
  // peer is retired once that is done: libnice 0.1.23 corrupts the heap of a
  // peer closed in the middle. Each next client is served.
  for (int leaving = 0; leaving < 6; ++leaving) {
    Client offering;
    offering.Connect(session, config.webrtc_port, "/ws?offer=browser");
    offering.Send(offered(offer));
    check(pump([&] { return answered(offering); }), "A browser after one that left on its answer was not answered");
  }
  for (int leaving = 0; leaving < 6; ++leaving) {
    Client answering;
    answering.Connect(session, config.webrtc_port);
    check(
        pump([&] { return sent(answering, {"\"type\":\"offer\""}); }),
        "A client after one that left on this side's offer was not offered to");
  }
  // A browser that does not offer the track's profile is answered under its
  // first H.264 format of the track's packetization mode: until browsers made
  // the offer the preview named no profile and was sent whatever one answered.
  {
    Client other_profile;
    other_profile.Connect(session, config.webrtc_port, "/ws?offer=browser");
    std::string other = offer;
    other.replace(other.find("profile-level-id=64001f"), 23, "profile-level-id=4d001f");
    other_profile.Send(offered(other));
    check(
        pump([&] {
          return sent(
              other_profile,
              {"\"type\":\"answer\"", "m=video 9 UDP/TLS/RTP/SAVPF 102\\r\\n", "profile-level-id=42e01f"});
        }),
        "A browser without the track's profile was not answered under its first format");
  }
  // An offer with no format for the track is refused, and not left waiting:
  // here the browser receives single NAL units alone.
  {
    Client unusable;
    unusable.Connect(session, config.webrtc_port, "/ws?offer=browser");
    std::string other = offer;
    for (auto found = other.find("packetization-mode=1"); found != std::string::npos;
         found = other.find("packetization-mode=1"))
      other.replace(found, 20, "packetization-mode=0");
    unusable.Send(offered(other));
    check(
        pump([&] { return sent(unusable, {"no format this preview can be sent in"}); }),
        "An offer without the track's format was not refused");
    check(!sent(unusable, {"\"type\":\"answer\""}), "An offer without the track's format was answered");
  }
  // So is one whose answer would leave the track out: webrtcbin rejects a
  // section that names no direction, and a track without a section would fill
  // its pad once the peer connected.
  {
    Client undirected;
    undirected.Connect(session, config.webrtc_port, "/ws?offer=browser");
    std::string other = offer;
    other.erase(other.find("a=recvonly\\r\\n"), 14);
    undirected.Send(offered(other));
    check(
        pump([&] { return sent(undirected, {"no format this preview can be sent in"}); }),
        "An answer that left the track out was sent");
    check(!sent(undirected, {"\"type\":\"answer\""}), "An answer that left the track out was sent");
  }
  prepare_webrtc_sinks_for_stop(pipeline);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}
// A browser can connect before anything is encoded, as during a calibration.
// Its offer waits for the track's caps: nothing is sent meanwhile, this side
// makes no offer of its own, and a client that leaves while its offer waits
// does not hold up the next.
void offer_before_caps(SoupSession* session) {
  auto* pipeline = gst_pipeline_new("waiting-test");
  auto* source = gst_element_factory_make("appsrc", nullptr);
  auto* endpoint = hstream::webrtc_endpoint_create("endpoint", nullptr);
  auto* caps = gst_caps_from_string(
      "application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000,packetization-mode=(string)1,"
      "sprop-parameter-sets=(string)\"Z2QAM6w=,aM48gA==\",ssrc=(uint)456");
  auto* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  check(source && endpoint && input, "Could not create the waiting track");
  // The source has no caps until it is given them below.
  g_object_set(source, "is-live", TRUE, "format", GST_FORMAT_TIME, nullptr);
  gst_object_unref(input);
  gst_bin_add_many(GST_BIN(pipeline), source, endpoint, nullptr);
  check(gst_element_link_pads(source, "src", endpoint, "sink_0"), "Could not link the waiting track");
  check(gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE, "Waiting track did not start");
  NvDsSinkEncoderConfig config{};
  config.webrtc_port = free_port();
  check(start_webrtc_signaling_for_sink(endpoint, &config), "Waiting signaling startup failed");
  const std::string offer =
      "{\"type\":\"offer\",\"sdp\":\"v=0\\r\\no=- 1 2 IN IP4 127.0.0.1\\r\\ns=-\\r\\nt=0 0\\r\\na=group:BUNDLE 0\\r\\n"
      "m=video 9 UDP/TLS/RTP/SAVPF 112\\r\\nc=IN IP4 0.0.0.0\\r\\na=mid:0\\r\\na=recvonly\\r\\na=rtcp-mux\\r\\n"
      "a=rtpmap:112 H264/90000\\r\\n"
      "a=fmtp:112 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=64001f\\r\\n"
      "a=ice-ufrag:test\\r\\na=ice-pwd:0123456789abcdef01234567\\r\\na=setup:actpass\\r\\n"
      "a=fingerprint:sha-256 "
      "00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF\\r\\n\"}";
  const auto told = [](const Client& client, const char* text) {
    return std::any_of(client.messages.begin(), client.messages.end(), [&](const std::string& message) {
      return message.find(text) != std::string::npos;
    });
  };
  {
    Client leaving;
    leaving.Connect(session, config.webrtc_port, "/ws?offer=browser");
    leaving.Send(offer);
    pump([] { return false; }, 300);
    check(leaving.messages.empty(), "A client was sent something before the track had caps");
  }
  Client waiting;
  waiting.Connect(session, config.webrtc_port, "/ws?offer=browser");
  waiting.Send(offer);
  // Longer than three looks at the track.
  pump([] { return false; }, 700);
  check(waiting.messages.empty(), "An offer was answered before the track had caps");
  gst_app_src_set_caps(GST_APP_SRC(source), caps);
  gst_caps_unref(caps);
  auto* packet = gst_rtp_buffer_new_allocate(2, 0, 0);
  GstRTPBuffer rtp = GST_RTP_BUFFER_INIT;
  gst_rtp_buffer_map(packet, GST_MAP_WRITE, &rtp);
  gst_rtp_buffer_set_payload_type(&rtp, 96);
  gst_rtp_buffer_set_ssrc(&rtp, 456);
  gst_rtp_buffer_unmap(&rtp);
  GST_BUFFER_PTS(packet) = 0;
  check(gst_app_src_push_buffer(GST_APP_SRC(source), packet) == GST_FLOW_OK, "Waiting track did not accept a packet");
  check(
      pump([&] { return told(waiting, "\"type\":\"answer\""); }),
      "A waiting offer was not answered once the track had caps");
  check(
      told(waiting, "m=video 9 UDP/TLS/RTP/SAVPF 112\\r\\n"),
      "A waiting offer was not answered under its payload type");
  check(!told(waiting, "\"type\":\"offer\""), "This side offered to a client whose offer was waiting");
  prepare_webrtc_sinks_for_stop(pipeline);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
}
// A text handed to an endpoint's server goes to the client that is connected, whole and once, without waiting
// for the frame reports' period; without a client it goes nowhere and is not kept for the next one; an
// endpoint without a server, and one whose server has stopped, take none.
void direct_text(SoupSession* session) {
  auto* pipeline = gst_pipeline_new("direct-text-test");
  auto* endpoint = hstream::webrtc_endpoint_create("endpoint", nullptr);
  auto* other = hstream::webrtc_endpoint_create("other", nullptr);
  check(endpoint && other && gst_bin_add(GST_BIN(pipeline), endpoint), "Could not create the direct-text endpoint");
  gst_object_ref_sink(other);
  auto* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  auto* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  check(input != nullptr, "Could not add the direct-text track");
  gst_object_unref(input);
  gst_caps_unref(caps);
  const std::string text =
      R"({"type":"playback-ack","version":1,"run":"signal-test","stage":0,"topology":"1","kind":"resume",)"
      R"("requestId":"4503599627370495","generation":"3"})";
  check(!send_webrtc_signaling_text(endpoint, text), "An endpoint without a server took a text");
  check(!send_webrtc_signaling_text(nullptr, text), "No endpoint took a text");
  NvDsSinkEncoderConfig config{};
  config.webrtc_port = free_port();
  check(start_webrtc_signaling_for_sink(endpoint, &config), "Direct-text signaling startup failed");
  check(!send_webrtc_signaling_text(other, text), "Another endpoint's server took a text");
  // Nobody is connected: the server takes it and sends it to nobody.
  check(send_webrtc_signaling_text(endpoint, text), "A server without a client refused a text");
  const auto count = [&](const Client& client) {
    return std::count(client.messages.begin(), client.messages.end(), text);
  };
  {
    // The client is to make the offer, so this side sends it nothing of its own.
    Client client;
    client.Connect(session, config.webrtc_port, "/ws?offer=browser");
    pump([] { return false; }, 50);
    check(count(client) == 0, "A text sent before a client connected was kept for it");
    check(send_webrtc_signaling_text(endpoint, text), "A server with a client refused a text");
    // Sent from the thread that runs the server's context, it has left when the call returns: one turn
    // of the context delivers it, and no timer's period passes.
    check(pump([&] { return count(client) == 1; }, 1000), "The connected client was not sent the text");
    check(send_webrtc_signaling_text(endpoint, text), "A second text was refused");
    check(pump([&] { return count(client) == 2; }, 1000), "A second text did not follow the first");
    // From another thread, while this one owns the server's context, the other thread cannot take that
    // context: its text is queued there and leaves at the context's next turn. A text this thread hands over
    // meanwhile leaves at once, so the client has it first. A send made from the other thread itself would
    // put that thread's text ahead.
    const std::string queued =
        R"({"type":"playback-ack","version":1,"run":"signal-test","stage":0,"topology":"1","kind":"resume",)"
        R"("requestId":"4503599627370495","generation":"4"})";
    const std::string direct =
        R"({"type":"playback-ack","version":1,"run":"signal-test","stage":0,"topology":"1","kind":"resume",)"
        R"("requestId":"4503599627370495","generation":"5"})";
    check(g_main_context_acquire(g_main_context_default()), "The test's thread could not own the default context");
    std::thread([&] {
      check(send_webrtc_signaling_text(endpoint, queued), "Another thread's text was refused");
    }).join();
    check(send_webrtc_signaling_text(endpoint, direct), "The owning thread's text was refused");
    g_main_context_release(g_main_context_default());
    const auto arrival = [&](const std::string& value) {
      return std::find(client.messages.begin(), client.messages.end(), value);
    };
    const auto both = [&] {
      return arrival(queued) != client.messages.end() && arrival(direct) != client.messages.end();
    };
    check(pump(both, 1000), "A text from another thread was not sent");
    check(arrival(direct) < arrival(queued), "Another thread's text did not wait for the context's next turn");
  }
  // The client left: the next text goes nowhere, and the next client is not sent it.
  pump([] { return false; }, 50);
  check(send_webrtc_signaling_text(endpoint, text), "A server whose client left refused a text");
  Client next;
  next.Connect(session, config.webrtc_port, "/ws?offer=browser");
  pump([] { return false; }, 50);
  check(count(next) == 0, "A text sent between two clients reached the second");
  prepare_webrtc_sinks_for_stop(pipeline);
  check(!send_webrtc_signaling_text(endpoint, text), "A stopped server took a text");
  pump([] { return false; }, 50);
  check(count(next) == 0, "A stopped server sent a text");
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  gst_object_unref(other);
}
std::string envelope(const char* type, std::uint64_t peer) {
  return std::string("{\"type\":\"") + type +
      "\",\"version\":1,\"run\":\"signal-test\",\"stage\":0,\"topology\":\"1\",\"peer\":\"" + std::to_string(peer) +
      "\"";
}
std::string receipt(std::uint64_t sequence, std::uint64_t peer) {
  return envelope("preview-presented", peer) + ",\"channel\":\"program\",\"operation\":\"1\",\"sequence\":\"" +
      std::to_string(sequence) + "\",\"rtpTimestamp\":" + std::to_string(sequence * 90) +
      ",\"ssrc\":456,\"observation\":\"video-frame-callback\"}";
}
} // namespace

int main(int argc, char** argv) {
  gst_init(&argc, &argv);
  auto monitor = std::make_shared<hm::preview::TransportMonitor>(4, 8, 8);
  auto observer = std::make_shared<hm::preview::WebPreviewObserver>(
      monitor, hm::preview::WebPreviewObserverConfig{{"signal-test", 0, 1}, 5, 2});
  auto preview = std::make_shared<hm::preview::WebPreviewSignaling>();
  preview->observer = observer;
  preview->initial_peer_generation = 40;
  check(monitor->SetPeer(40), "Could not initialize previously draining target");
  auto* pipeline = gst_pipeline_new("observer-test");
  auto* endpoint = hstream::webrtc_endpoint_create("endpoint", nullptr);
  check(endpoint && gst_bin_add(GST_BIN(pipeline), endpoint), "Could not create test endpoint");
  auto* caps = gst_caps_from_string("application/x-rtp,media=video,encoding-name=H264,payload=96,clock-rate=90000");
  auto* input = hstream::webrtc_endpoint_add_track(endpoint, caps);
  check(input != nullptr, "Could not add test track");
  gst_object_unref(input);
  gst_caps_unref(caps);
  std::uint64_t peer = 40, last_sequence = 0;
  unsigned replacements = 0, detachments = 0;
  auto retire = [&](std::uint64_t generation) {
    check(generation > peer, "Signaling reused a peer generation");
    if (last_sequence) {
      hm::preview::PacketFrame old{};
      old.peer = peer;
      old.operation = 1;
      old.sequence = last_sequence;
      old.channel = "program";
      old.rtp_timestamp = last_sequence * 90;
      old.ssrc = 456;
      check(!monitor->Presented(old), "Endpoint mutation preceded receipt retirement");
    }
    check(monitor->SetPeer(generation), "Monitor rejected delegated peer generation");
    peer = generation;
  };
  preview->replace_peer = [&](std::uint64_t generation) {
    retire(generation);
    ++replacements;
    return hstream::webrtc_endpoint_reset_peer(endpoint);
  };
  preview->detach_peer = [&](std::uint64_t generation) {
    retire(generation);
    ++detachments;
    hstream::webrtc_endpoint_detach_peer(endpoint);
    return true;
  };
  NvDsSinkEncoderConfig config{};
  config.webrtc_port = free_port();
  check(start_webrtc_signaling_for_preview(endpoint, &config, preview), "Observer signaling startup failed");
  auto* session = soup_session_new();
  Client first;
  first.Connect(session, config.webrtc_port);
  check(
      replacements == 1 && detachments == 1 && peer == 42 && monitor->Select("program", 1),
      "Signaling bypassed delegated target lifecycle");
  deliver(*monitor, ++last_sequence);
  check(pump([&] { return !first.messages.empty(); }), "Context source did not drain frame metadata");
  check(
      first.messages.size() == 1 && first.messages.front().find("preview-frames") != std::string::npos,
      "Unexpected metadata message");
  for (unsigned index = 0; index < 20; ++index) {
    deliver(*monitor, ++last_sequence);
    check(
        pump([&] {
          return index < 3 ? first.messages.size() == index + 2 : observer->dropped_events() == 2 * (index - 2);
        }),
        "Observer did not dispatch or discard the pending frame within its deadline");
  }
  check(
      first.messages.size() == 4 && observer->dropped_events() == 34,
      "Unacknowledged client grew the outgoing metadata queue");
  first.Send(envelope("preview-frames-ack", peer) + ",\"batch\":\"1\"}");
  check(pump([&] { return observer->acknowledged_batches() == 1; }), "Observer did not receive batch credit");
  deliver(*monitor, ++last_sequence);
  check(pump([&] { return first.messages.size() == 5; }), "Acknowledgment did not restore one batch of credit");
  first.Send(receipt(last_sequence, peer));
  check(pump([&] { return monitor->counters().presented == 1; }), "Actual WebSocket handler rejected exact receipt");
  deliver(*monitor, ++last_sequence);
  const auto old_peer = peer;
  Client second;
  second.Connect(session, config.webrtc_port);
  check(
      replacements == 2 && detachments == 2 && peer == 44 && !observer->TakePresented(),
      "Replacement did not retire the old context/receipt");
  second.Send(receipt(last_sequence, old_peer));
  pump([] { return false; }, 20);
  check(monitor->counters().presented == 1, "Replacement accepted old-peer presentation");
  deliver(*monitor, ++last_sequence);
  check(pump([&] { return !second.messages.empty(); }), "Replacement observer did not resume");
  second.Send(receipt(last_sequence, peer));
  check(pump([&] { return monitor->counters().presented == 2; }), "Replacement exact receipt failed");
  prepare_webrtc_sinks_for_stop(pipeline);
  check(detachments == 3 && !observer->TakePresented(), "Stop did not retire peer/receipts");
  // Seek admission retires Soup on its context before graph reconstruction.
  // The worker's ordinary teardown must find nothing left to close or drain.
  std::thread reconstruction([&] { prepare_webrtc_sinks_for_stop(pipeline); });
  reconstruction.join();
  check(detachments == 3, "Worker teardown repeated a retired signaling mutation");
  const auto dropped = observer->dropped_events();
  deliver(*monitor, ++last_sequence);
  pump([] { return false; }, 30);
  check(
      observer->dropped_events() == dropped && !monitor->TakeEvents().empty(),
      "Stopped signaling retained its frame-drain source");
  std::weak_ptr<hm::preview::WebPreviewSignaling> retired = preview;
  preview.reset();
  check(retired.expired(), "Stopped async connections retained the old topology observer");
  // A batch viewer reconnects through a private loopback endpoint. A stale URL
  // and the ordinary public /ws route cannot attach to this run.
  gchar* temporary = g_dir_make_tmp("hstream-batch-preview-XXXXXX", nullptr);
  check(temporary != nullptr, "Could not create a private test directory");
  g_setenv("HSTREAM_BATCH_PREVIEW_DIR", temporary, TRUE);
  check(start_webrtc_signaling_for_sink(endpoint, &config), "Batch signaling startup failed");
  const std::filesystem::path file = std::filesystem::path(temporary) / "program-preview.json";
  struct stat info {};
  check(!stat(file.c_str(), &info) && (info.st_mode & 0777) == 0600, "Preview endpoint permissions changed");
  std::ifstream description(file);
  std::string line;
  std::getline(description, line);
  std::smatch fields;
  check(
      std::regex_match(line, fields, std::regex(R"json(\{"port":([0-9]+),"path":"(/[0-9a-f-]{36}/)"\})json")),
      "Invalid private endpoint");
  const auto private_port = static_cast<guint>(std::stoi(fields[1]));
  Client denied;
  denied.Connect(session, private_port, "/ws", false);
  Client private_viewer;
  private_viewer.Connect(session, private_port, fields[2].str() + "ws");
  prepare_webrtc_sinks_for_stop(pipeline);
  g_unsetenv("HSTREAM_BATCH_PREVIEW_DIR");
  std::filesystem::remove_all(temporary);
  g_free(temporary);
  negotiation_direction(session);
  offer_before_caps(session);
  direct_text(session);
  soup_session_abort(session);
  g_object_unref(session);
  gst_element_set_state(pipeline, GST_STATE_NULL);
  gst_object_unref(pipeline);
  return 0;
}
