#include "WebRtcSignaling.h"
#include "WebRtcEndpoint.h"

#include <gst/sdp/sdp.h>
#include <gst/webrtc/webrtc.h>
#include <libsoup/soup.h>
#include <sys/stat.h>
#include <unistd.h>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
std::string webrtc_client_html(bool muted) {
  return std::string(R"html(<!doctype html>
<html>
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>HStream WebRTC Preview</title>
  <style>
    html, body {
      background: #111;
      color: #eee;
      font-family: system-ui, sans-serif;
      height: 100%;
      margin: 0;
    }
    body {
      display: grid;
      grid-template-rows: 1fr auto;
    }
    video {
      background: #000;
      height: 100%;
      object-fit: contain;
      width: 100%;
    }
    #status {
      font-size: 14px;
      padding: 10px 12px;
    }
  </style>
</head>
<body>
  <video id="video" autoplay )html") +
      (muted ? "muted " : "") + R"html(playsinline controls></video>
  <div id="status">Connecting...</div>
  <script>
    const video = document.getElementById('video');
    const status = document.getElementById('status');
    // This page makes the offer, so that the browser's ICE agent, not the
    // sender's, chooses the pair the media uses.
    const signaling = new URL("ws?offer=browser", location.href);
    signaling.protocol = location.protocol === "https:" ? "wss:" : "ws:";
    const ws = new WebSocket(signaling);
    const pc = new RTCPeerConnection();
    const inboundStream = new MediaStream();
    video.srcObject = inboundStream;

    const pendingCandidates = [];
    let playback = 'Waiting for video…';
    const showState = () => {
      status.textContent = pc.connectionState === 'connected' ? playback : `WebRTC ${pc.connectionState}`;
    };
    video.addEventListener('playing', () => { playback = 'Playing'; showState(); });
    video.addEventListener('pause', () => { playback = 'Paused'; showState(); });
    video.addEventListener('waiting', () => { playback = 'Waiting for video…'; showState(); });
    pc.ontrack = (event) => {
      inboundStream.addTrack(event.track);
      if (event.track.kind === 'video') {
        video.play().catch(error => {
          if (error.name === 'AbortError') return;
          playback = error.name === 'NotAllowedError' ? 'Press Play to start the preview.' : 'Video playback failed.';
          showState();
        });
      }
    };
    pc.onconnectionstatechange = showState;
    pc.onicecandidate = (event) => {
      if (!event.candidate || ws.readyState !== WebSocket.OPEN) return;
      ws.send(JSON.stringify({
        type: 'candidate',
        sdpMLineIndex: event.candidate.sdpMLineIndex,
        candidate: event.candidate.candidate
      }));
    };
    ws.onopen = async () => {
      status.textContent = 'Negotiating...';
      pc.addTransceiver('video', {direction: 'recvonly'});
      pc.addTransceiver('audio', {direction: 'recvonly'});
      await pc.setLocalDescription(await pc.createOffer());
      ws.send(JSON.stringify({type: 'offer', sdp: pc.localDescription.sdp}));
    };
    ws.onmessage = async (event) => {
      const message = JSON.parse(event.data);
      if (message.type === 'answer') {
        await pc.setRemoteDescription({type: 'answer', sdp: message.sdp});
        while (pendingCandidates.length) await pc.addIceCandidate(pendingCandidates.shift());
      } else if (message.type === 'candidate' && message.candidate) {
        const candidate = {candidate: message.candidate, sdpMLineIndex: message.sdpMLineIndex};
        if (pc.remoteDescription) await pc.addIceCandidate(candidate);
        else pendingCandidates.push(candidate);
      } else if (message.type === 'error') {
        status.textContent = message.message;
      }
    };
    ws.onerror = () => {
      status.textContent = 'WebSocket error';
    };
    ws.onclose = () => {
      if (pc.connectionState !== 'connected') status.textContent = 'Disconnected';
    };
  </script>
</body>
</html>
)html";
}

struct WebRtcSignalServer : std::enable_shared_from_this<WebRtcSignalServer> {
  std::recursive_mutex mutex;
  GstElement* endpoint{nullptr};
  GstElement* webrtc{nullptr};
  SoupServer* server{nullptr};
  SoupWebsocketConnection* connection{nullptr};
  GMainContext* context{g_main_context_ref_thread_default()};
  guint64 generation{0};
  GSource* offer_source{nullptr};
  GSource* frame_source{nullptr};
  std::shared_ptr<hm::preview::WebPreviewSignaling> preview;
  // A client that connects to `ws?offer=browser` makes the offer and this side
  // answers it; any other client is sent this side's offer, as before.
  bool browser_offers{false};
  std::shared_ptr<GstWebRTCSessionDescription> browser_offer;
  bool offer_sent{false};
  bool answer_received{false};
  bool remote_ready{false};
  std::vector<std::pair<guint, std::string>> pending_candidates;
  bool stopped{false};
  guint port{0};
  std::string page_path{"/"};
  ~WebRtcSignalServer() {
    if (webrtc)
      gst_object_unref(webrtc);
    if (endpoint)
      gst_object_unref(endpoint);
    g_main_context_unref(context);
  }
};

std::vector<std::shared_ptr<WebRtcSignalServer>> webrtc_signal_servers;
GMutex webrtc_signal_servers_lock;

struct WebRtcPeerCallback {
  std::shared_ptr<WebRtcSignalServer> server;
  guint64 generation;
  GstElement* webrtc;
  explicit WebRtcPeerCallback(WebRtcSignalServer* state)
      : server(state->shared_from_this()),
        generation(state->generation),
        webrtc(GST_ELEMENT(gst_object_ref(state->webrtc))) {}
  ~WebRtcPeerCallback() {
    gst_object_unref(webrtc);
  }
};

const gchar* const kNoFormat = "The browser's offer has no format this preview can be sent in";

// GstPromise and ICE callbacks run on streaming threads. All Soup operations and
// peer mutations run on the signaling context, with the originating peer fenced.
void dispatch_webrtc_peer(WebRtcPeerCallback* peer, std::function<void(WebRtcSignalServer*)> callback) {
  auto state = peer->server;
  const guint64 generation = peer->generation;
  auto* task = new std::function<void()>([state, generation, callback = std::move(callback)] {
    std::lock_guard<std::recursive_mutex> lock(state->mutex);
    if (!state->stopped && state->connection && state->generation == generation)
      callback(state.get());
  });
  GSource* source = g_idle_source_new();
  g_source_set_callback(
      source,
      [](gpointer data) -> gboolean {
        (*static_cast<std::function<void()>*>(data))();
        return G_SOURCE_REMOVE;
      },
      task,
      [](gpointer data) { delete static_cast<std::function<void()>*>(data); });
  g_source_attach(source, state->context);
  g_source_unref(source);
}

const gchar* json_string_member(JsonObject* object, const gchar* member) {
  if (!json_object_has_member(object, member)) {
    return nullptr;
  }
  JsonNode* node = json_object_get_member(object, member);
  if (!JSON_NODE_HOLDS_VALUE(node) || json_node_get_value_type(node) != G_TYPE_STRING) {
    return nullptr;
  }
  return json_object_get_string_member(object, member);
}

gint json_int_member(JsonObject* object, const gchar* member, gint default_value) {
  if (!json_object_has_member(object, member)) {
    return default_value;
  }
  JsonNode* node = json_object_get_member(object, member);
  if (!JSON_NODE_HOLDS_VALUE(node)) {
    return default_value;
  }
  return json_object_get_int_member(object, member);
}

void send_websocket_text(WebRtcSignalServer* signal_server, const gchar* text) {
  if (signal_server->connection &&
      soup_websocket_connection_get_state(signal_server->connection) == SOUP_WEBSOCKET_STATE_OPEN) {
    soup_websocket_connection_send_text(signal_server->connection, text);
  }
}

void send_json_message(JsonBuilder* builder, WebRtcSignalServer* signal_server) {
  JsonGenerator* generator = json_generator_new();
  JsonNode* root = json_builder_get_root(builder);
  json_generator_set_root(generator, root);
  gchar* text = json_generator_to_data(generator, nullptr);
  send_websocket_text(signal_server, text);
  g_free(text);
  json_node_free(root);
  g_object_unref(generator);
}

void start_preview_observer(const std::shared_ptr<WebRtcSignalServer>& state) {
  if (!state->preview)
    return;
  state->frame_source = g_timeout_source_new(state->preview->observer->poll_interval_ms());
  g_source_set_callback(
      state->frame_source,
      [](gpointer data) -> gboolean {
        auto state = static_cast<std::weak_ptr<WebRtcSignalServer>*>(data)->lock();
        if (!state)
          return G_SOURCE_REMOVE;
        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (state->stopped)
          return G_SOURCE_REMOVE;
        const auto message = state->preview->observer->Poll();
        if (message && state->connection)
          send_websocket_text(state.get(), message->c_str());
        return G_SOURCE_CONTINUE;
      },
      new std::weak_ptr<WebRtcSignalServer>(state),
      [](gpointer data) { delete static_cast<std::weak_ptr<WebRtcSignalServer>*>(data); });
  g_source_attach(state->frame_source, state->context);
}

void send_error_message(WebRtcSignalServer* signal_server, const gchar* message) {
  JsonBuilder* builder = json_builder_new();
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "type");
  json_builder_add_string_value(builder, "error");
  json_builder_set_member_name(builder, "message");
  json_builder_add_string_value(builder, message);
  json_builder_end_object(builder);
  send_json_message(builder, signal_server);
  g_object_unref(builder);
}

void send_description_message(WebRtcSignalServer* signal_server, const gchar* type, const gchar* sdp) {
  JsonBuilder* builder = json_builder_new();
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "type");
  json_builder_add_string_value(builder, type);
  json_builder_set_member_name(builder, "sdp");
  json_builder_add_string_value(builder, sdp);
  json_builder_end_object(builder);
  send_json_message(builder, signal_server);
  g_object_unref(builder);
}

void send_candidate_message(WebRtcSignalServer* signal_server, guint mline_index, const gchar* candidate) {
  JsonBuilder* builder = json_builder_new();
  json_builder_begin_object(builder);
  json_builder_set_member_name(builder, "type");
  json_builder_add_string_value(builder, "candidate");
  json_builder_set_member_name(builder, "sdpMLineIndex");
  json_builder_add_int_value(builder, mline_index);
  json_builder_set_member_name(builder, "candidate");
  json_builder_add_string_value(builder, candidate);
  json_builder_end_object(builder);
  send_json_message(builder, signal_server);
  g_object_unref(builder);
}

void on_webrtc_ice_candidate(GstElement*, guint mline_index, gchar* candidate, gpointer user_data) {
  auto* peer = static_cast<WebRtcPeerCallback*>(user_data);
  const std::string value = candidate ? candidate : "";
  dispatch_webrtc_peer(peer, [mline_index, value](WebRtcSignalServer* state) {
    send_candidate_message(state, mline_index, value.c_str());
  });
}

// This side's description: its offer, or its answer to the browser's.
void on_webrtc_description_created(GstPromise* promise, gpointer user_data) {
  auto* peer = static_cast<WebRtcPeerCallback*>(user_data);
  const GstStructure* reply =
      gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED ? gst_promise_get_reply(promise) : nullptr;
  GstWebRTCSessionDescription* description = nullptr;
  if (reply)
    gst_structure_get(
        reply,
        gst_structure_has_field(reply, "answer") ? "answer" : "offer",
        GST_TYPE_WEBRTC_SESSION_DESCRIPTION,
        &description,
        NULL);
  std::shared_ptr<GstWebRTCSessionDescription> owned(description, [](GstWebRTCSessionDescription* value) {
    if (value)
      gst_webrtc_session_description_free(value);
  });
  dispatch_webrtc_peer(peer, [owned](WebRtcSignalServer* state) {
    if (!owned) {
      send_error_message(
          state, state->browser_offers ? "Failed to create WebRTC answer" : "Failed to create WebRTC offer");
      return;
    }
    // A track the answer left out would fill its pad once the peer connected.
    if (state->browser_offers && !hstream::webrtc_endpoint_answer_sends_tracks(state->endpoint, owned->sdp)) {
      send_error_message(state, kNoFormat);
      return;
    }
    if (!hstream::webrtc_endpoint_set_local_description(state->endpoint, owned.get()))
      return;
    gchar* sdp = gst_sdp_message_as_text(owned->sdp);
    if (sdp) {
      state->offer_sent = !state->browser_offers;
      send_description_message(state, state->browser_offers ? "answer" : "offer", sdp);
      g_free(sdp);
    }
  });
  gst_promise_unref(promise);
}

void on_webrtc_remote_description_set(GstPromise* promise, gpointer user_data) {
  auto* peer = static_cast<WebRtcPeerCallback*>(user_data);
  const GstStructure* reply =
      gst_promise_wait(promise) == GST_PROMISE_RESULT_REPLIED ? gst_promise_get_reply(promise) : nullptr;
  const bool failed =
      gst_promise_wait(promise) != GST_PROMISE_RESULT_REPLIED || (reply && gst_structure_has_field(reply, "error"));
  dispatch_webrtc_peer(peer, [failed](WebRtcSignalServer* state) {
    if (failed) {
      send_error_message(
          state, state->browser_offers ? "Failed to apply browser SDP offer" : "Failed to apply browser SDP answer");
      return;
    }
    state->remote_ready = true;
    for (const auto& candidate : state->pending_candidates) {
      g_signal_emit_by_name(state->webrtc, "add-ice-candidate", candidate.first, candidate.second.c_str());
    }
    state->pending_candidates.clear();
    if (state->browser_offers) {
      GstPromise* answer = gst_promise_new_with_change_func(
          on_webrtc_description_created, new WebRtcPeerCallback(state), [](gpointer value) {
            delete static_cast<WebRtcPeerCallback*>(value);
          });
      g_signal_emit_by_name(state->webrtc, "create-answer", NULL, answer);
    }
  });
  gst_promise_unref(promise);
}

void set_webrtc_remote_description(WebRtcSignalServer* state, GstWebRTCSessionDescription* description) {
  GstPromise* promise = gst_promise_new_with_change_func(
      on_webrtc_remote_description_set, new WebRtcPeerCallback(state), [](gpointer data) {
        delete static_cast<WebRtcPeerCallback*>(data);
      });
  g_signal_emit_by_name(state->webrtc, "set-remote-description", description, promise);
}

// Null, after telling the browser why, for SDP that does not parse.
GstWebRTCSessionDescription* browser_description(
    WebRtcSignalServer* state,
    GstWebRTCSDPType type,
    const gchar* sdp_text) {
  GstSDPMessage* sdp = nullptr;
  if (gst_sdp_message_new(&sdp) != GST_SDP_OK) {
    send_error_message(state, "Failed to allocate SDP message");
    return nullptr;
  }
  if (gst_sdp_message_parse_buffer(reinterpret_cast<const guint8*>(sdp_text), strlen(sdp_text), sdp) != GST_SDP_OK) {
    gst_sdp_message_free(sdp);
    send_error_message(
        state,
        type == GST_WEBRTC_SDP_TYPE_OFFER ? "Failed to parse browser SDP offer" : "Failed to parse browser SDP answer");
    return nullptr;
  }
  return gst_webrtc_session_description_new(type, sdp);
}

void handle_webrtc_answer(WebRtcSignalServer* state, const gchar* sdp_text) {
  if (!state->offer_sent || state->answer_received) {
    send_error_message(state, "Unexpected WebRTC answer");
    return;
  }
  GstWebRTCSessionDescription* answer = browser_description(state, GST_WEBRTC_SDP_TYPE_ANSWER, sdp_text);
  if (!answer)
    return;
  state->answer_received = true;
  set_webrtc_remote_description(state, answer);
  gst_webrtc_session_description_free(answer);
}

// Asks webrtcbin for this peer's offer once every track has negotiated caps.
// The caller holds state->mutex.
bool request_webrtc_offer(WebRtcSignalServer* state) {
  if (!hstream::webrtc_endpoint_prepare_offer(state->endpoint))
    return false;
  GstPromise* promise = gst_promise_new_with_change_func(
      on_webrtc_description_created, new WebRtcPeerCallback(state), [](gpointer value) {
        delete static_cast<WebRtcPeerCallback*>(value);
      });
  g_signal_emit_by_name(state->webrtc, "create-offer", NULL, promise);
  return true;
}

// Gives the peer the browser's offer once every track has negotiated caps: the
// tracks are bound to the formats the offer names before the peer reads it.
// The caller holds state->mutex.
bool apply_webrtc_offer(WebRtcSignalServer* state) {
  switch (hstream::webrtc_endpoint_accept_offer(state->endpoint, state->browser_offer->sdp)) {
    case hstream::WebRtcOffer::kWaiting:
      return false;
    case hstream::WebRtcOffer::kRejected:
      send_error_message(state, kNoFormat);
      return true;
    case hstream::WebRtcOffer::kAccepted:
      break;
  }
  set_webrtc_remote_description(state, state->browser_offer.get());
  return true;
}

bool start_webrtc_negotiation(WebRtcSignalServer* state) {
  return state->browser_offers ? apply_webrtc_offer(state) : request_webrtc_offer(state);
}

void schedule_webrtc_negotiation(WebRtcSignalServer* state) {
  // Calibration may not have produced encoded media yet. Wait for actual caps
  // instead of advertising guessed H.264 profile/level or browser payload IDs.
  // A peer that replaces one mid-run already has them, so look now and poll
  // only while that look finds none.
  if (start_webrtc_negotiation(state))
    return;
  state->offer_source = g_timeout_source_new(200);
  g_source_set_callback(
      state->offer_source,
      [](gpointer data) -> gboolean {
        auto* peer = static_cast<WebRtcPeerCallback*>(data);
        auto state = peer->server;
        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (state->stopped || !state->connection || state->generation != peer->generation)
          return G_SOURCE_REMOVE;
        if (!start_webrtc_negotiation(state.get()))
          return G_SOURCE_CONTINUE;
        GSource* source = state->offer_source;
        state->offer_source = nullptr;
        g_source_unref(source);
        return G_SOURCE_REMOVE;
      },
      new WebRtcPeerCallback(state),
      [](gpointer data) { delete static_cast<WebRtcPeerCallback*>(data); });
  g_source_attach(state->offer_source, state->context);
}

void handle_webrtc_offer(WebRtcSignalServer* state, const gchar* sdp_text) {
  if (!state->browser_offers || state->browser_offer) {
    send_error_message(state, "Unexpected WebRTC offer");
    return;
  }
  GstWebRTCSessionDescription* offer = browser_description(state, GST_WEBRTC_SDP_TYPE_OFFER, sdp_text);
  if (!offer)
    return;
  state->browser_offer.reset(offer, gst_webrtc_session_description_free);
  schedule_webrtc_negotiation(state);
}

void handle_webrtc_candidate(WebRtcSignalServer* signal_server, JsonObject* object) {
  const gchar* candidate = json_string_member(object, "candidate");
  if (!candidate) {
    return;
  }
  const gint mline_index = json_int_member(object, "sdpMLineIndex", 0);
  if (mline_index < 0 || strlen(candidate) > 4096)
    return;
  if (!signal_server->remote_ready) {
    if (signal_server->pending_candidates.size() < 256)
      signal_server->pending_candidates.emplace_back(mline_index, candidate);
    return;
  }
  g_signal_emit_by_name(signal_server->webrtc, "add-ice-candidate", mline_index, candidate);
}

void on_webrtc_ws_message(
    SoupWebsocketConnection* connection,
    SoupWebsocketDataType type,
    GBytes* message,
    gpointer user_data) {
  auto owned = *static_cast<std::shared_ptr<WebRtcSignalServer>*>(user_data);
  auto* signal_server = owned.get();
  std::lock_guard<std::recursive_mutex> lock(signal_server->mutex);
  if (signal_server->stopped || signal_server->connection != connection || !signal_server->webrtc)
    return;
  if (type != SOUP_WEBSOCKET_DATA_TEXT) {
    return;
  }

  gsize size = 0;
  const gchar* data = static_cast<const gchar*>(g_bytes_get_data(message, &size));
  JsonParser* parser = json_parser_new();
  GError* error = nullptr;
  if (!json_parser_load_from_data(parser, data, size, &error)) {
    if (error) {
      g_printerr("WebRTC signaling JSON parse failed: %s\n", error->message);
      g_error_free(error);
    }
    send_error_message(signal_server, "Invalid signaling JSON");
    g_object_unref(parser);
    return;
  }

  JsonNode* root = json_parser_get_root(parser);
  if (!JSON_NODE_HOLDS_OBJECT(root)) {
    send_error_message(signal_server, "Signaling message must be a JSON object");
    g_object_unref(parser);
    return;
  }
  JsonObject* object = json_node_get_object(root);
  const gchar* message_type = json_string_member(object, "type");
  if (!message_type) {
    send_error_message(signal_server, "Signaling message is missing type");
  } else if (!g_strcmp0(message_type, "answer")) {
    const gchar* sdp = json_string_member(object, "sdp");
    if (sdp) {
      handle_webrtc_answer(signal_server, sdp);
    } else {
      send_error_message(signal_server, "Answer is missing SDP");
    }
  } else if (!g_strcmp0(message_type, "offer")) {
    const gchar* sdp = json_string_member(object, "sdp");
    if (sdp) {
      handle_webrtc_offer(signal_server, sdp);
    } else {
      send_error_message(signal_server, "Offer is missing SDP");
    }
  } else if (!g_strcmp0(message_type, "candidate")) {
    handle_webrtc_candidate(signal_server, object);
  } else if (
      signal_server->preview && size <= 4096 &&
      signal_server->preview->observer->Handle(object) != hm::preview::WebPreviewObserver::Message::kUnrecognized) {
    // Receipt validity is observable in the bounded observer/monitor counters.
    // Do not reflect arbitrary receipt traffic into another outgoing queue.
  } else {
    send_error_message(signal_server, "Expected SDP or an ICE candidate; refresh the preview client");
  }
  g_object_unref(parser);
}

bool browser_makes_offer(SoupWebsocketConnection* connection) {
#if SOUP_MAJOR_VERSION >= 3
  GUri* uri = soup_websocket_connection_get_uri(connection);
  const char* query = uri ? g_uri_get_query(uri) : nullptr;
#else
  SoupURI* uri = soup_websocket_connection_get_uri(connection);
  const char* query = uri ? soup_uri_get_query(uri) : nullptr;
#endif
  return !g_strcmp0(query, "offer=browser");
}

void detach_webrtc_peer(WebRtcSignalServer* state) {
  ++state->generation;
  if (state->preview)
    state->preview->observer->Retire(state->generation);
  state->browser_offer.reset();
  state->offer_sent = false;
  state->answer_received = false;
  state->remote_ready = false;
  state->pending_candidates.clear();
  if (state->offer_source) {
    g_source_destroy(state->offer_source);
    g_source_unref(state->offer_source);
    state->offer_source = nullptr;
  }
  if (state->webrtc) {
    g_signal_handlers_disconnect_matched(
        state->webrtc,
        G_SIGNAL_MATCH_FUNC,
        0,
        0,
        nullptr,
        reinterpret_cast<gpointer>(on_webrtc_ice_candidate),
        nullptr);
    if (!state->preview)
      hstream::webrtc_endpoint_detach_peer(state->endpoint);
    gst_object_unref(state->webrtc);
    state->webrtc = nullptr;
  }
  if (state->preview)
    state->preview->detach_peer(state->generation);
}

void on_webrtc_ws_closed(SoupWebsocketConnection* connection, gpointer user_data) {
  auto owned = *static_cast<std::shared_ptr<WebRtcSignalServer>*>(user_data);
  auto* state = owned.get();
  std::lock_guard<std::recursive_mutex> lock(state->mutex);
  if (state->connection != connection)
    return;
  g_signal_handlers_disconnect_matched(
      connection, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_message), nullptr);
  g_signal_handlers_disconnect_matched(
      connection, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_closed), nullptr);
  state->connection = nullptr;
  g_object_unref(connection);
  detach_webrtc_peer(state);
}

void on_webrtc_ws_connected(
    SoupServer* server,
#if SOUP_MAJOR_VERSION >= 3
    SoupServerMessage* message,
    const char* path,
    SoupWebsocketConnection* connection,
#else
    SoupWebsocketConnection* connection,
    const char* path,
    SoupClientContext* client,
#endif
    gpointer user_data) {
  (void)server;
  (void)path;
#if SOUP_MAJOR_VERSION >= 3
  (void)message;
#else
  (void)client;
#endif
  auto owned = *static_cast<std::shared_ptr<WebRtcSignalServer>*>(user_data);
  auto* signal_server = owned.get();
  std::lock_guard<std::recursive_mutex> lock(signal_server->mutex);
  if (signal_server->stopped)
    return;

  // SDP can be larger than a receipt, but both are bounded before JSON parsing.
  // This is a protocol admission limit for the optional preview adapter.
  if (signal_server->preview)
    soup_websocket_connection_set_max_incoming_payload_size(connection, 256 * 1024);

  if (signal_server->connection) {
    auto* old = signal_server->connection;
    signal_server->connection = nullptr;
    g_signal_handlers_disconnect_matched(
        old, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_message), nullptr);
    g_signal_handlers_disconnect_matched(
        old, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_closed), nullptr);
    soup_websocket_connection_close(old, SOUP_WEBSOCKET_CLOSE_NORMAL, "replaced");
    g_object_unref(old);
  }
  detach_webrtc_peer(signal_server);
  if (signal_server->preview) {
    ++signal_server->generation;
    signal_server->preview->observer->Retire(signal_server->generation);
    signal_server->webrtc = signal_server->preview->replace_peer(signal_server->generation);
    if (signal_server->webrtc)
      signal_server->preview->observer->Activate(signal_server->generation);
  } else {
    signal_server->webrtc = hstream::webrtc_endpoint_reset_peer(signal_server->endpoint);
  }
  if (!signal_server->webrtc) {
    soup_websocket_connection_close(connection, SOUP_WEBSOCKET_CLOSE_SERVER_ERROR, "preview initialization failed");
    return;
  }
  signal_server->connection = SOUP_WEBSOCKET_CONNECTION(g_object_ref(connection));
  signal_server->browser_offers = browser_makes_offer(connection);
  g_signal_connect_data(
      signal_server->webrtc,
      "on-ice-candidate",
      G_CALLBACK(on_webrtc_ice_candidate),
      new WebRtcPeerCallback(signal_server),
      [](gpointer data, GClosure*) { delete static_cast<WebRtcPeerCallback*>(data); },
      static_cast<GConnectFlags>(0));
  for (const auto& entry :
       {std::make_pair("message", G_CALLBACK(on_webrtc_ws_message)),
        std::make_pair("closed", G_CALLBACK(on_webrtc_ws_closed))}) {
    g_signal_connect_data(
        connection,
        entry.first,
        entry.second,
        new std::shared_ptr<WebRtcSignalServer>(owned),
        [](gpointer data, GClosure*) { delete static_cast<std::shared_ptr<WebRtcSignalServer>*>(data); },
        static_cast<GConnectFlags>(0));
  }
  if (!signal_server->browser_offers)
    schedule_webrtc_negotiation(signal_server);
}

void on_webrtc_http_request(
    SoupServer* server,
#if SOUP_MAJOR_VERSION >= 3
    SoupServerMessage* msg,
#else
    SoupMessage* msg,
#endif
    const char* path,
    GHashTable* query,
#if SOUP_MAJOR_VERSION < 3
    SoupClientContext* client,
#endif
    gpointer user_data) {
  (void)server;
  (void)query;
#if SOUP_MAJOR_VERSION < 3
  (void)client;
#endif
  const auto* state = static_cast<WebRtcSignalServer*>(user_data);
  if (state->page_path != path && state->page_path + "index.html" != path) {
#if SOUP_MAJOR_VERSION >= 3
    soup_server_message_set_status(msg, SOUP_STATUS_NOT_FOUND, nullptr);
#else
    soup_message_set_status(msg, SOUP_STATUS_NOT_FOUND);
#endif
    return;
  }
  static const std::string private_viewer = webrtc_client_html(true);
  static const std::string public_viewer = webrtc_client_html(false);
  const auto& html = state->page_path == "/" ? public_viewer : private_viewer;
#if SOUP_MAJOR_VERSION >= 3
  soup_server_message_set_response(
      msg, "text/html; charset=utf-8", SOUP_MEMORY_STATIC, html.c_str(), html.size());
  soup_server_message_set_status(msg, SOUP_STATUS_OK, nullptr);
#else
  soup_message_set_response(
      msg, "text/html; charset=utf-8", SOUP_MEMORY_STATIC, html.c_str(), html.size());
  soup_message_set_status(msg, SOUP_STATUS_OK);
#endif
}

} // namespace

namespace hm::webrtc {
bool Start(GstElement* webrtc, unsigned port, std::shared_ptr<hm::preview::WebPreviewSignaling> preview) {
  GError* error = nullptr;
  auto owned = std::make_shared<WebRtcSignalServer>();
  auto* signal_server = owned.get();
  signal_server->endpoint = GST_ELEMENT(gst_object_ref(webrtc));
  signal_server->preview = std::move(preview);
  if (signal_server->preview)
    signal_server->generation = signal_server->preview->initial_peer_generation;
  signal_server->port = port;
  signal_server->server = soup_server_new("server-header", "hstream-webrtc", NULL);
  if (!signal_server->server) {
    g_printerr("Failed to create WebRTC signaling server\n");
    return FALSE;
  }

  const gchar* batch_dir = g_getenv("HSTREAM_BATCH_PREVIEW_DIR");
  if (batch_dir) {
    struct stat info{};
    if (lstat(batch_dir, &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() || (info.st_mode & 0077)) {
      g_printerr("The Program preview requires a private job directory\n");
      g_object_unref(signal_server->server);
      return FALSE;
    }
    gchar* key = g_uuid_string_random();
    signal_server->page_path = "/" + std::string(key) + "/";
    g_free(key);
  }
  soup_server_add_handler(signal_server->server, "/", on_webrtc_http_request, signal_server, NULL);
  soup_server_add_websocket_handler(
      signal_server->server,
      (signal_server->page_path + "ws").c_str(),
      NULL,
      NULL,
      on_webrtc_ws_connected,
      new std::shared_ptr<WebRtcSignalServer>(owned),
      [](gpointer data) { delete static_cast<std::shared_ptr<WebRtcSignalServer>*>(data); });
  const bool listening = batch_dir
      ? soup_server_listen_local(signal_server->server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error)
      : soup_server_listen_all(signal_server->server, port, static_cast<SoupServerListenOptions>(0), &error);
  if (!listening) {
    g_printerr("Failed to listen for WebRTC signaling on port %u: %s\n", signal_server->port, error->message);
    g_error_free(error);
    g_object_unref(signal_server->server);
    return FALSE;
  }

  if (batch_dir) {
    // Publish only after bind, using the actual kernel-assigned TCP port. The private path
    // also fences a delayed viewer if a different run later gets the same loopback port.
    GSList* listeners = soup_server_get_listeners(signal_server->server);
    GSocketAddress* address = listeners ? g_socket_get_local_address(G_SOCKET(listeners->data), nullptr) : nullptr;
    g_slist_free(listeners);
    if (address && G_IS_INET_SOCKET_ADDRESS(address))
      signal_server->port = g_inet_socket_address_get_port(G_INET_SOCKET_ADDRESS(address));
    else
      signal_server->port = 0;
    g_clear_object(&address);
    const std::string location = std::string(batch_dir) + "/program-preview.json";
    const std::string description =
        "{\"port\":" + std::to_string(signal_server->port) + ",\"path\":\"" + signal_server->page_path + "\"}\n";
    if (!signal_server->port ||
        !g_file_set_contents_full(
            location.c_str(), description.data(), description.size(), G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error)) {
      g_printerr("Could not publish Program preview endpoint\n");
      g_clear_error(&error);
      g_object_unref(signal_server->server);
      return FALSE;
    }
  }
  start_preview_observer(owned);
  g_mutex_lock(&webrtc_signal_servers_lock);
  webrtc_signal_servers.push_back(std::move(owned));
  g_mutex_unlock(&webrtc_signal_servers_lock);

  if (batch_dir)
    g_print("Program preview is ready\n");
  else
    g_print("\n *** HStream: WebRTC preview signaling on http://0.0.0.0:%u/ ***\n\n", signal_server->port);
  return TRUE;
}

bool Send(GstElement* endpoint, std::string text) {
  std::shared_ptr<WebRtcSignalServer> state;
  g_mutex_lock(&webrtc_signal_servers_lock);
  for (const auto& server : webrtc_signal_servers) {
    if (server->endpoint == endpoint) {
      state = server;
      break;
    }
  }
  g_mutex_unlock(&webrtc_signal_servers_lock);
  if (!state)
    return false;
  auto* task = new std::function<void()>([state, text = std::move(text)] {
    std::lock_guard<std::recursive_mutex> lock(state->mutex);
    if (!state->stopped)
      send_websocket_text(state.get(), text.c_str());
  });
  // Called directly where this thread runs the context; queued on it otherwise.
  g_main_context_invoke_full(
      state->context,
      G_PRIORITY_DEFAULT,
      [](gpointer data) -> gboolean {
        (*static_cast<std::function<void()>*>(data))();
        return G_SOURCE_REMOVE;
      },
      task,
      [](gpointer data) { delete static_cast<std::function<void()>*>(data); });
  return true;
}

void Stop(GstElement* pipeline) {
  std::vector<std::shared_ptr<WebRtcSignalServer>> servers;
  g_mutex_lock(&webrtc_signal_servers_lock);
  for (auto it = webrtc_signal_servers.begin(); it != webrtc_signal_servers.end();) {
    if (!pipeline || gst_object_has_as_ancestor(GST_OBJECT((*it)->endpoint), GST_OBJECT(pipeline))) {
      servers.push_back(*it);
      it = webrtc_signal_servers.erase(it);
    } else {
      ++it;
    }
  }
  g_mutex_unlock(&webrtc_signal_servers_lock);

  for (const auto& state : servers) {
    std::lock_guard<std::recursive_mutex> lock(state->mutex);
    state->stopped = true;
    if (state->frame_source) {
      g_source_destroy(state->frame_source);
      g_source_unref(state->frame_source);
      state->frame_source = nullptr;
    }
    if (state->connection) {
      auto* connection = state->connection;
      state->connection = nullptr;
      g_signal_handlers_disconnect_matched(
          connection, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_message), nullptr);
      g_signal_handlers_disconnect_matched(
          connection, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(on_webrtc_ws_closed), nullptr);
      soup_websocket_connection_close(connection, SOUP_WEBSOCKET_CLOSE_NORMAL, "pipeline stopping");
      g_object_unref(connection);
    }
    detach_webrtc_peer(state.get());
    // Stopped async peer callbacks only observe stopped=true. Release the
    // retired observer now so a retained target can bind a new seek topology.
    state->preview.reset();
    if (state->server) {
      soup_server_disconnect(state->server);
      g_object_unref(state->server);
      state->server = nullptr;
    }
  }
}

} // namespace hm::webrtc
