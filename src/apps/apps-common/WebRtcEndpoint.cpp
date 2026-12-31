#include "WebRtcEndpoint.h"

#include <gst/webrtc/webrtc.h>

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace hstream {
namespace {
struct Track {
  GstElement* valve = nullptr; // Also retained through in-flight peer notifications.
  GstElement* drain = nullptr;
  GstElement* map = nullptr; // Between the valve and a peer that answered a browser's offer.
  GstPad* peer_pad = nullptr; // Owned reference.
  GstCaps* caps = nullptr;
  bool eos = false;
};
// Whether the peer is done with the local description it was given: it applied
// or refused it, or was closed with it still queued, which webrtcbin does by
// dropping the promise unanswered.
struct Described {
  std::mutex mutex;
  std::condition_variable changed;
  bool done = false;
  void finish() {
    std::lock_guard<std::mutex> lock(mutex);
    done = true;
    changed.notify_all();
  }
  void wait() {
    std::unique_lock<std::mutex> lock(mutex);
    changed.wait(lock, [this] { return done; });
  }
};
struct Endpoint {
  std::mutex mutex;
  std::recursive_mutex lifecycle;
  std::string stun;
  guint64 generation = 0;
  bool transitioning = false;
  bool managed_readiness = false;
  bool connected = false;
  std::uint64_t connection_revision = 0;
  GstElement* peer = nullptr; // Owned by endpoint.
  std::shared_ptr<Described> describing; // The peer's local description, once it was given one. Under lifecycle.
  std::vector<Track> tracks;
  ~Endpoint() {
    for (auto& track : tracks) {
      if (track.peer_pad)
        gst_object_unref(track.peer_pad);
      gst_caps_unref(track.caps);
      gst_object_unref(track.valve);
    }
  }
};
constexpr const char* kData = "hstream-webrtc-endpoint";
Endpoint* data(GstElement* element) {
  auto* holder = static_cast<std::shared_ptr<Endpoint>*>(g_object_get_data(G_OBJECT(element), kData));
  return holder ? holder->get() : nullptr;
}
bool configure_sender_clock(GstElement* peer) {
  // Both encoded tracks use the pipeline's presentation running time. A
  // retained peer must use that same clock in its sender reports: wallclock
  // NTP advances through PAUSED while RTP does not, changing the fitted RTP/NTP
  // relation on every Resume. Configure the shared manager before any session
  // is created; rtpbin propagates this setting to all of its sessions.
  GstElement* rtp = gst_bin_get_by_name(GST_BIN(peer), "rtpbin");
  if (!rtp)
    return false;
  GParamSpec* property = g_object_class_find_property(G_OBJECT_GET_CLASS(rtp), "ntp-time-source");
  bool configured = false;
  if (property && G_IS_PARAM_SPEC_ENUM(property)) {
    auto* values = G_ENUM_CLASS(g_type_class_ref(G_PARAM_SPEC_VALUE_TYPE(property)));
    const GEnumValue* running = g_enum_get_value_by_nick(values, "running-time");
    if (running) {
      g_object_set(rtp, "ntp-time-source", running->value, nullptr);
      gint actual = -1;
      g_object_get(rtp, "ntp-time-source", &actual, nullptr);
      configured = actual == running->value;
    }
    g_type_class_unref(values);
  }
  gst_object_unref(rtp);
  return configured;
}

// Sends one track to one peer under the payload type that peer's offer gave
// the track's format. Nothing else in a packet changes, and the peer's
// preferences do not reach the payloader: this pad answers from its template.
typedef struct _GstHmRtpPayloadMap {
  GstElement parent;
  GstPad *sink, *src;
  guint8 payload;
  gchar* profile_level_id; // The offer's spelling of the track's H.264 profile, if it gave one.
} GstHmRtpPayloadMap;
typedef struct _GstHmRtpPayloadMapClass {
  GstElementClass parent_class;
} GstHmRtpPayloadMapClass;
G_DEFINE_TYPE(GstHmRtpPayloadMap, gst_hm_rtp_payload_map, GST_TYPE_ELEMENT)

GstStaticPadTemplate map_input =
    GST_STATIC_PAD_TEMPLATE("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS("application/x-rtp"));
GstStaticPadTemplate map_output =
    GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS("application/x-rtp"));

GstFlowReturn map_chain(GstPad*, GstObject* parent, GstBuffer* packet) {
  auto* self = reinterpret_cast<GstHmRtpPayloadMap*>(parent);
  packet = gst_buffer_make_writable(packet);
  guint8 second = 0; // The marker bit and the payload type.
  if (gst_buffer_extract(packet, 1, &second, 1) == 1) {
    second = (second & 0x80) | self->payload;
    gst_buffer_fill(packet, 1, &second, 1);
  }
  return gst_pad_push(self->src, packet);
}
gboolean map_event(GstPad* pad, GstObject* parent, GstEvent* event) {
  if (GST_EVENT_TYPE(event) != GST_EVENT_CAPS)
    return gst_pad_event_default(pad, parent, event);
  auto* self = reinterpret_cast<GstHmRtpPayloadMap*>(parent);
  GstCaps* caps = nullptr;
  gst_event_parse_caps(event, &caps);
  caps = gst_caps_copy(caps);
  for (guint index = 0; index < gst_caps_get_size(caps); ++index) {
    GstStructure* format = gst_caps_get_structure(caps, index);
    gst_structure_set(format, "payload", G_TYPE_INT, static_cast<int>(self->payload), nullptr);
    if (self->profile_level_id)
      gst_structure_set(format, "profile-level-id", G_TYPE_STRING, self->profile_level_id, nullptr);
    // GStreamer's own name for the profile, which a payloader fed avc writes
    // and the peer would hold against the name it gives the offer's spelling.
    // The format was chosen by the profile already.
    gst_structure_remove_field(format, "profile");
  }
  GstEvent* renumbered = gst_event_new_caps(caps);
  gst_event_set_seqnum(renumbered, gst_event_get_seqnum(event));
  gst_caps_unref(caps);
  gst_event_unref(event);
  return gst_pad_push_event(self->src, renumbered);
}
void map_finalize(GObject* object) {
  g_free(reinterpret_cast<GstHmRtpPayloadMap*>(object)->profile_level_id);
  G_OBJECT_CLASS(gst_hm_rtp_payload_map_parent_class)->finalize(object);
}
void gst_hm_rtp_payload_map_class_init(GstHmRtpPayloadMapClass* type) {
  G_OBJECT_CLASS(type)->finalize = map_finalize;
  auto* element = GST_ELEMENT_CLASS(type);
  gst_element_class_set_static_metadata(
      element, "RTP payload type map", "Generic", "Renumbers one track for one peer", "HStream");
  gst_element_class_add_static_pad_template(element, &map_input);
  gst_element_class_add_static_pad_template(element, &map_output);
}
void gst_hm_rtp_payload_map_init(GstHmRtpPayloadMap* self) {
  self->sink = gst_pad_new_from_static_template(&map_input, "sink");
  self->src = gst_pad_new_from_static_template(&map_output, "src");
  // The valve before this hands a payloader's list over one packet at a time.
  gst_pad_set_chain_function(self->sink, map_chain);
  gst_pad_set_event_function(self->sink, map_event);
  gst_element_add_pad(GST_ELEMENT(self), self->sink);
  gst_element_add_pad(GST_ELEMENT(self), self->src);
}

// The profile a profile-level-id names. RFC 6184 (table 5) gives one profile
// several spellings of profile_idc and profile-iop, and a browser offers one of
// them: these are the rows libwebrtc reads, which are the table's for the
// profiles it decodes and constrained High. Any other spelling names itself.
unsigned h264_profile(const char* profile_level_id) {
  unsigned long value = 0x42000a; // Baseline, where the parameter is absent.
  if (profile_level_id) {
    char* end = nullptr;
    value = std::strtoul(profile_level_id, &end, 16);
    if (std::strlen(profile_level_id) != 6 || *end)
      return 0;
  }
  const unsigned idc = static_cast<unsigned>(value >> 16), iop = static_cast<unsigned>(value >> 8) & 0xff;
  static const struct {
    unsigned idc, mask, flags, profile;
  } kSpellings[] = {
      {0x42, 0x4f, 0x40, 1}, // Constrained Baseline, and its two other spellings
      {0x4d, 0x8f, 0x80, 1},
      {0x58, 0xcf, 0xc0, 1},
      {0x42, 0x4f, 0x00, 2}, // Baseline, and its other spelling
      {0x58, 0xcf, 0x80, 2},
      {0x4d, 0xaf, 0x00, 3}, // Main
      {0x64, 0xff, 0x00, 4}, // High
      {0x64, 0xff, 0x0c, 5}, // Constrained High
      {0xf4, 0xff, 0x00, 6}, // High 4:4:4 Predictive
  };
  for (const auto& spelling : kSpellings)
    if (spelling.idc == idc && (iop & spelling.mask) == spelling.flags)
      return spelling.profile;
  return 0x10000 | idc << 8 | iop;
}
// What an H.264 track's caps say it carries, as a profile-level-id. A
// payloader fed byte-stream, as the preview's are, publishes the parameter
// sets and not this: the first three bytes after an SPS's header are it. Empty
// until the caps have either.
std::string h264_profile_level_id(const GstStructure* track) {
  if (const char* stated = gst_structure_get_string(track, "profile-level-id"))
    return stated;
  const char* sets = gst_structure_get_string(track, "sprop-parameter-sets");
  if (!sets)
    return {};
  std::string found;
  gchar** entries = g_strsplit(sets, ",", -1);
  for (gchar** entry = entries; *entry && found.empty(); ++entry) {
    gsize size = 0;
    guchar* unit = **entry ? g_base64_decode(*entry, &size) : nullptr;
    if (unit && size >= 4 && (unit[0] & 0x1f) == 7) {
      gchar* text = g_strdup_printf("%02x%02x%02x", unit[1], unit[2], unit[3]);
      found = text;
      g_free(text);
    }
    g_free(unit);
  }
  g_strfreev(entries);
  return found;
}
bool is_h264(const GstStructure* track) {
  const char* encoding = gst_structure_get_string(track, "encoding-name");
  return encoding && !g_ascii_strcasecmp(encoding, "H264");
}
const char* h264_packetization(const GstStructure* format) {
  const char* mode = gst_structure_get_string(format, "packetization-mode");
  return mode ? mode : "0";
}
bool has_attribute(const GstSDPMedia* media, const char* key) {
  for (guint index = 0; index < gst_sdp_media_attributes_len(media); ++index)
    if (!g_strcmp0(gst_sdp_media_get_attribute(media, index)->key, key))
      return true;
  return false;
}
// A parameter of the a=fmtp line the offer gives a payload type; empty where
// the line or the parameter is absent. The profile is read here and not from
// the caps GStreamer makes of a section: 1.24.2 leaves the profile-level-id
// out of those for a format that allows level asymmetry, as each H.264 format
// Chrome 159 offers does, and 1.28.2 keeps it.
std::string format_parameter(const GstSDPMedia* media, int payload, const char* name) {
  for (guint index = 0;; ++index) {
    const char* line = gst_sdp_media_get_attribute_val_n(media, "fmtp", index);
    if (!line)
      return {};
    char* rest = nullptr;
    if (std::strtol(line, &rest, 10) != payload || rest == line)
      continue;
    std::string found;
    gchar** parameters = g_strsplit(rest, ";", -1);
    for (gchar** parameter = parameters; *parameter && found.empty(); ++parameter) {
      gchar** pair = g_strsplit(*parameter, "=", 2);
      if (pair[0] && pair[1] && !g_ascii_strcasecmp(g_strstrip(pair[0]), name))
        found = g_strstrip(pair[1]);
      g_strfreev(pair);
    }
    g_strfreev(parameters);
    return found;
  }
}
struct OfferedFormat {
  guint payload = 0;
  std::string profile_level_id;
  bool same_profile = true; // False where the offer has no format of an H.264 track's profile.
};
// The first format of an untaken media section that will receive what `caps`
// carries. webrtcbin binds a section to the track whose caps intersect one of
// the section's formats, so the choice is checked the way it will be read.
// An H.264 track whose profile the offer does not name takes the first H.264
// format of its packetization mode: until the browser made the offer the
// preview's payloaders named no profile, the browser answered with one of its
// own and was sent the stream.
bool offered_format(const GstSDPMessage* offer, const GstCaps* caps, std::vector<bool>& taken, OfferedFormat* chosen) {
  const GstStructure* track = gst_caps_get_structure(caps, 0);
  const char* kind = gst_structure_get_string(track, "media");
  if (!kind || !gst_structure_has_field(track, "encoding-name"))
    return false;
  const bool h264 = is_h264(track);
  const unsigned profile = h264 ? h264_profile(h264_profile_level_id(track).c_str()) : 0;
  bool other = false; // Whether `chosen` holds a format of another profile.
  guint other_section = 0;
  for (guint section = 0; section < gst_sdp_message_medias_len(offer); ++section) {
    const GstSDPMedia* media = gst_sdp_message_get_media(offer, section);
    // A bundled section after the first is offered at port zero.
    if (taken[section] || g_strcmp0(gst_sdp_media_get_media(media), kind) ||
        (!gst_sdp_media_get_port(media) && !has_attribute(media, "bundle-only")) || has_attribute(media, "sendonly") ||
        has_attribute(media, "inactive"))
      continue;
    for (guint index = 0; index < gst_sdp_media_formats_len(media); ++index) {
      const int payload = std::atoi(gst_sdp_media_get_format(media, index));
      GstCaps* offered = payload >= 0 && payload <= 127 ? gst_sdp_media_get_caps_from_media(media, payload) : nullptr;
      if (!offered)
        continue;
      offered = gst_caps_make_writable(offered);
      gst_structure_set_name(gst_caps_get_structure(offered, 0), "application/x-rtp");
      GstCaps* sent = gst_caps_copy(caps);
      GstStructure* ours = gst_caps_get_structure(sent, 0);
      gst_structure_set(ours, "payload", G_TYPE_INT, payload, nullptr);
      const std::string spelling = h264 ? format_parameter(media, payload, "profile-level-id") : std::string();
      bool receives = true, same_profile = true;
      if (h264) {
        // A format that names no packetization mode means single NAL units.
        const std::string mode = format_parameter(media, payload, "packetization-mode");
        receives = (mode.empty() ? "0" : mode) == h264_packetization(ours);
        same_profile = profile && profile == h264_profile(spelling.empty() ? nullptr : spelling.c_str());
        if (!spelling.empty())
          gst_structure_set(ours, "profile-level-id", G_TYPE_STRING, spelling.c_str(), nullptr);
        // GStreamer names the profile of an offered format, and of a track
        // whose payloader is fed avc, in a field of its own. The comparison
        // above is the one that counts, here and in what the peer is given.
        gst_structure_remove_field(ours, "profile");
        gst_structure_remove_field(gst_caps_get_structure(offered, 0), "profile");
      }
      receives = receives && gst_caps_can_intersect(offered, sent);
      gst_caps_unref(sent);
      gst_caps_unref(offered);
      if (!receives || (!same_profile && other))
        continue;
      chosen->payload = static_cast<guint>(payload);
      chosen->profile_level_id = spelling;
      chosen->same_profile = same_profile;
      if (same_profile) {
        taken[section] = true;
        return true;
      }
      other = true;
      other_section = section;
    }
  }
  if (other)
    taken[other_section] = true;
  return other;
}
gboolean give_sticky_event(GstPad*, GstEvent** event, gpointer pad) {
  if (GST_EVENT_TYPE(*event) != GST_EVENT_EOS)
    gst_pad_send_event(GST_PAD(pad), gst_event_ref(*event));
  return TRUE;
}
struct InputProbe {
  GWeakRef endpoint;
  size_t index;
};
void drain_eos(GstElement* endpoint, gpointer requested) {
  auto* state = data(endpoint);
  if (!state)
    return;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  if (GST_STATE(endpoint) < GST_STATE_PAUSED)
    return;
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    if (state->generation != *static_cast<guint64*>(requested))
      return;
    for (const auto& track : state->tracks)
      if (!track.eos)
        return;
  }
  webrtc_endpoint_detach_peer(endpoint);
}
GstPadProbeReturn input_event(GstPad*, GstPadProbeInfo* info, gpointer user_data) {
  auto* probe = static_cast<InputProbe*>(user_data);
  GstElement* endpoint = GST_ELEMENT(g_weak_ref_get(&probe->endpoint));
  if (!endpoint)
    return GST_PAD_PROBE_OK;
  auto* state = data(endpoint);
  bool drain = false;
  bool all_ended = false;
  guint64 generation = 0;
  GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    if (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP)
      state->tracks[probe->index].eos = false;
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
      state->tracks[probe->index].eos = true;
      drain = state->peer != nullptr || state->transitioning;
      all_ended = true;
      for (const auto& track : state->tracks)
        all_ended = all_ended && track.eos;
      generation = state->generation;
    }
  }
  // EOS must not enter a transport waiting for SDP/DTLS. Move graph changes
  // off the streaming thread, then replay each ended input to its drain.
  if (drain && all_ended)
    gst_element_call_async(
        endpoint, drain_eos, new guint64(generation), [](gpointer p) { delete static_cast<guint64*>(p); });
  gst_object_unref(endpoint);
  return drain ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
}
void connection_changed(GObject* peer, GParamSpec*, gpointer user_data) {
  auto* state = static_cast<std::shared_ptr<Endpoint>*>(user_data)->get();
  std::lock_guard<std::mutex> lock(state->mutex);
  if (G_OBJECT(state->peer) != peer)
    return;
  GstWebRTCPeerConnectionState connection;
  g_object_get(peer, "connection-state", &connection, nullptr);
  state->connected = connection == GST_WEBRTC_PEER_CONNECTION_STATE_CONNECTED;
  ++state->connection_revision;
  for (auto& track : state->tracks) {
    g_object_set(track.valve, "drop", state->managed_readiness || !state->connected, nullptr);
  }
}
// What a peer says once the endpoint has begun to retire it. Called on the thread that posts, which can be one of the
// peer's own while the endpoint waits for it: this takes no lock of the endpoint's.
GstBusSyncReply retired_peer_message(GstBus*, GstMessage* message, gpointer peer) {
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
    GError* error = nullptr;
    gchar* debug = nullptr;
    gst_message_parse_error(message, &error, &debug);
    if (debug)
      g_strdelimit(debug, "\n", ' ');
    g_printerr(
        "WebRTC preview: the peer %s was being retired; the error it reported is dropped: %s (%s)\n",
        static_cast<const char*>(peer),
        error && error->message ? error->message : "no message",
        debug ? debug : (GST_MESSAGE_SRC(message) ? GST_OBJECT_NAME(GST_MESSAGE_SRC(message)) : "no source"));
    g_clear_error(&error);
    g_free(debug);
  }
  gst_message_unref(message);
  return GST_BUS_DROP;
}
// A peer that is being retired answers to nobody. GStreamer's receive bin keeps the transport's source playing until
// everything that source feeds has stopped, and the source of a peer that was being taken down has posted an ERROR
// ("Internal data stream error", reason not-negotiated). On the pipeline's bus such an ERROR is the run's failure: a
// stop that waits for its end of stream reads it as one, and so does the loop of a pipeline that plays while a viewer
// is replaced. From here on the peer posts to a bus of its own, which keeps nothing and says an ERROR in one line.
// The peer holds the only reference to that bus: gst_bin_remove() takes it from the element.
void take_off_the_bus(GstElement* peer) {
  GstBus* bus = GST_BUS(g_object_new(GST_TYPE_BUS, "enable-async", FALSE, nullptr));
  gst_object_ref_sink(bus);
  gst_bus_set_sync_handler(bus, retired_peer_message, gst_element_get_name(peer), g_free);
  gst_element_set_bus(peer, bus);
  gst_object_unref(bus);
}
// Closing the valves first also masks an in-flight push's FLUSHING result
// while NULL releases the old transport. Never hold our mutex across NULL:
// transport teardown can synchronously finish a connection notification.
void remove_peer(GstElement* endpoint, Endpoint* state) {
  GstElement* old;
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    old = state->peer;
    state->peer = nullptr;
    state->connected = false;
    ++state->connection_revision;
    state->transitioning = true;
    for (auto& track : state->tracks)
      g_object_set(track.valve, "drop", TRUE, nullptr);
  }
  if (old)
    take_off_the_bus(old);
  // The last thing a peer does with its local description is start gathering
  // candidates. Closed during that, libnice 0.1.23 hands back credentials it
  // did not fill and webrtcbin frees them: let the peer finish with the
  // description. One that the pipeline closed first never applies it, and
  // that ends the wait as well.
  if (auto described = std::move(state->describing))
    described->wait();
  if (old) {
    g_signal_handlers_disconnect_matched(
        old, G_SIGNAL_MATCH_FUNC, 0, 0, nullptr, reinterpret_cast<gpointer>(connection_changed), nullptr);
    gst_element_set_state(old, GST_STATE_NULL);
  }
  // A detached fakesink can hold the input stream lock in PAUSED preroll.
  // Release every downstream wait before taking that lock to relink the input.
  for (auto& track : state->tracks) {
    if (track.drain)
      gst_element_set_state(track.drain, GST_STATE_NULL);
  }
  for (auto& track : state->tracks) {
    GstPad* src = gst_element_get_static_pad(track.valve, "src");
    GstPad* input = gst_element_get_static_pad(track.valve, "sink");
    GST_PAD_STREAM_LOCK(input);
    GstPad* sink = gst_pad_get_peer(src);
    if (sink) {
      gst_pad_unlink(src, sink);
      gst_object_unref(sink);
    }
    if (track.peer_pad) {
      gst_element_release_request_pad(old, track.peer_pad);
      gst_object_unref(track.peer_pad);
      track.peer_pad = nullptr;
    }
    GST_PAD_STREAM_UNLOCK(input);
    gst_object_unref(input);
    gst_object_unref(src);
    if (track.drain) {
      gst_bin_remove(GST_BIN(endpoint), track.drain);
      track.drain = nullptr;
    }
    if (track.map) {
      gst_element_set_state(track.map, GST_STATE_NULL);
      gst_bin_remove(GST_BIN(endpoint), track.map);
      track.map = nullptr;
    }
  }
  if (old)
    gst_bin_remove(GST_BIN(endpoint), old);
}
// Puts a track's packets through the format the browser offered for them, and
// gives the peer the track's caps under that format now: the peer reads what a
// track carries from the caps its pad was sent, which the closed valve would
// otherwise send with the first packet of a connected peer.
bool map_track(GstElement* endpoint, Track& track, const OfferedFormat& format) {
  auto* map = reinterpret_cast<GstHmRtpPayloadMap*>(g_object_new(gst_hm_rtp_payload_map_get_type(), nullptr));
  map->payload = static_cast<guint8>(format.payload);
  if (!format.profile_level_id.empty())
    map->profile_level_id = g_strdup(format.profile_level_id.c_str());
  track.map = GST_ELEMENT(map);
  gst_bin_add(GST_BIN(endpoint), track.map);
  GstPad* src = gst_element_get_static_pad(track.valve, "src");
  GstPad* input = gst_element_get_static_pad(track.valve, "sink");
  GST_PAD_STREAM_LOCK(input);
  gst_pad_unlink(src, track.peer_pad);
  const bool mapped = gst_pad_link(src, map->sink) == GST_PAD_LINK_OK &&
      gst_pad_link(map->src, track.peer_pad) == GST_PAD_LINK_OK && gst_element_sync_state_with_parent(track.map);
  if (mapped)
    gst_pad_sticky_events_foreach(input, give_sticky_event, map->sink);
  GST_PAD_STREAM_UNLOCK(input);
  gst_object_unref(input);
  gst_object_unref(src);
  return mapped;
}
bool install_drain(GstElement* endpoint, Track& track) {
  track.drain = gst_element_factory_make("fakesink", nullptr);
  if (!track.drain)
    return false;
  g_object_set(track.drain, "sync", FALSE, "async", FALSE, nullptr);
  gst_bin_add(GST_BIN(endpoint), track.drain);
  if (!gst_element_link(track.valve, track.drain))
    return false;
  gst_element_sync_state_with_parent(track.drain);
  g_object_set(track.valve, "drop", FALSE, nullptr);
  return true;
}
} // namespace

GstElement* webrtc_endpoint_create(const char* name, const char* stun_server) {
  GstElement* endpoint = gst_bin_new(name);
  auto* holder = new std::shared_ptr<Endpoint>(std::make_shared<Endpoint>());
  if (stun_server)
    (*holder)->stun = stun_server;
  g_object_set_data_full(
      G_OBJECT(endpoint), kData, holder, [](gpointer p) { delete static_cast<std::shared_ptr<Endpoint>*>(p); });
  return endpoint;
}

GstPad* webrtc_endpoint_add_track(GstElement* endpoint, GstCaps* caps) {
  auto* state = data(endpoint);
  if (!state || state->peer || !caps)
    return nullptr;
  Track track;
  track.valve = gst_element_factory_make("valve", nullptr);
  if (!track.valve)
    return nullptr;
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(track.valve), "drop-mode"))
    g_object_set(track.valve, "drop-mode", 1, nullptr); // forward-sticky-events
  track.caps = gst_caps_ref(caps);
  gst_bin_add(GST_BIN(endpoint), track.valve);
  if (!install_drain(endpoint, track)) {
    if (track.drain)
      gst_bin_remove(GST_BIN(endpoint), track.drain);
    gst_bin_remove(GST_BIN(endpoint), track.valve);
    gst_caps_unref(track.caps);
    return nullptr;
  }
  GstPad* target = gst_element_get_static_pad(track.valve, "sink");
  const auto name = "sink_" + std::to_string(state->tracks.size());
  GstPad* ghost = gst_ghost_pad_new(name.c_str(), target);
  gst_object_unref(target);
  gst_element_add_pad(endpoint, ghost);
  gst_object_ref(track.valve);
  state->tracks.push_back(track);
  auto* probe = new InputProbe;
  g_weak_ref_init(&probe->endpoint, endpoint);
  probe->index = state->tracks.size() - 1;
  GstPad* input = gst_element_get_static_pad(track.valve, "sink");
  gst_pad_add_probe(
      input,
      GstPadProbeType(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH),
      input_event,
      probe,
      [](gpointer p) {
        auto* probe = static_cast<InputProbe*>(p);
        g_weak_ref_clear(&probe->endpoint);
        delete probe;
      });
  gst_object_unref(input);
  return GST_PAD(gst_object_ref(ghost));
}

bool webrtc_endpoint_prepare_offer(GstElement* endpoint) {
  auto* state = data(endpoint);
  if (!state)
    return false;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  if (!state->peer || state->tracks.empty())
    return false;
  std::vector<GstCaps*> actual;
  for (const auto& track : state->tracks) {
    GstPad* input = gst_element_get_static_pad(track.valve, "sink");
    GstCaps* caps = gst_pad_get_current_caps(input);
    gst_object_unref(input);
    if (!caps || !gst_caps_is_fixed(caps)) {
      if (caps)
        gst_caps_unref(caps);
      for (auto* retained : actual)
        gst_caps_unref(retained);
      return false;
    }
    actual.push_back(caps);
  }
  bool ready = true;
  for (size_t index = 0; index < state->tracks.size(); ++index) {
    GstWebRTCRTPTransceiver* transceiver = nullptr;
    g_object_get(state->tracks[index].peer_pad, "transceiver", &transceiver, nullptr);
    if (transceiver) {
      g_object_set(transceiver, "codec-preferences", actual[index], nullptr);
      gst_object_unref(transceiver);
    } else
      ready = false;
    gst_caps_unref(actual[index]);
  }
  return ready;
}

WebRtcOffer webrtc_endpoint_accept_offer(GstElement* endpoint, const GstSDPMessage* offer) {
  auto* state = data(endpoint);
  if (!state || !offer)
    return WebRtcOffer::kRejected;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  // A peer that the end of every track retired has nothing to answer with.
  if (!state->peer)
    return WebRtcOffer::kWaiting;
  if (state->tracks.empty())
    return WebRtcOffer::kRejected;
  std::vector<OfferedFormat> formats;
  std::vector<bool> taken(gst_sdp_message_medias_len(offer));
  for (const auto& track : state->tracks) {
    if (track.map || !track.peer_pad)
      return WebRtcOffer::kRejected;
    GstPad* input = gst_element_get_static_pad(track.valve, "sink");
    GstCaps* caps = gst_pad_get_current_caps(input);
    gst_object_unref(input);
    // A payloader's first caps can come before the parameter sets that say
    // which profile it carries.
    const GstStructure* carried = caps && gst_caps_is_fixed(caps) ? gst_caps_get_structure(caps, 0) : nullptr;
    if (!carried || (is_h264(carried) && h264_profile_level_id(carried).empty())) {
      if (caps)
        gst_caps_unref(caps);
      return WebRtcOffer::kWaiting;
    }
    OfferedFormat format;
    const bool offered = offered_format(offer, caps, taken, &format);
    gst_caps_unref(caps);
    // A track the answer left out would fill its pad once the peer connected.
    if (!offered)
      return WebRtcOffer::kRejected;
    formats.push_back(std::move(format));
  }
  for (size_t index = 0; index < state->tracks.size(); ++index)
    if (!map_track(endpoint, state->tracks[index], formats[index]))
      return WebRtcOffer::kRejected;
  // Said once the tracks are bound, not each time an offer is looked at while
  // another track still waits for its caps.
  for (const auto& format : formats)
    if (!format.same_profile)
      g_printerr(
          "WebRTC preview: the browser offers no H.264 format of the stream's profile; sending it as payload type %u%s%.6s\n",
          format.payload,
          format.profile_level_id.empty() ? "" : ", profile-level-id ",
          format.profile_level_id.c_str());
  return WebRtcOffer::kAccepted;
}

bool webrtc_endpoint_answer_sends_tracks(GstElement* endpoint, const GstSDPMessage* answer) {
  auto* state = data(endpoint);
  if (!state || !answer)
    return false;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  int video = 0, audio = 0; // Tracks of a kind, less the answer's sections that send one.
  for (const auto& track : state->tracks)
    ++(g_strcmp0(gst_structure_get_string(gst_caps_get_structure(track.caps, 0), "media"), "audio") ? video : audio);
  for (guint section = 0; section < gst_sdp_message_medias_len(answer); ++section) {
    const GstSDPMedia* media = gst_sdp_message_get_media(answer, section);
    if (gst_sdp_media_get_port(media) && has_attribute(media, "sendonly"))
      --(g_strcmp0(gst_sdp_media_get_media(media), "audio") ? video : audio);
  }
  return !video && !audio;
}

bool webrtc_endpoint_set_local_description(GstElement* endpoint, GstWebRTCSessionDescription* description) {
  auto* state = data(endpoint);
  if (!state || !description)
    return false;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  if (!state->peer)
    return false;
  state->describing = std::make_shared<Described>();
  // The peer holds the only reference to this promise once it has been given
  // it, so a description that is dropped unanswered still ends the promise.
  GstPromise* promise = gst_promise_new_with_change_func(
      [](GstPromise*, gpointer held) { (*static_cast<std::shared_ptr<Described>*>(held))->finish(); },
      new std::shared_ptr<Described>(state->describing),
      [](gpointer held) {
        auto* described = static_cast<std::shared_ptr<Described>*>(held);
        (*described)->finish();
        delete described;
      });
  g_signal_emit_by_name(state->peer, "set-local-description", description, promise);
  gst_promise_unref(promise);
  return true;
}

void webrtc_endpoint_set_active(GstElement* endpoint, bool active) {
  auto* state = data(endpoint);
  if (!state)
    return;
  std::lock_guard<std::mutex> lock(state->mutex);
  if (state->managed_readiness)
    return;
  for (auto& track : state->tracks)
    g_object_set(track.valve, "drop", state->peer && !active, nullptr);
}

bool webrtc_endpoint_manage_readiness(GstElement* endpoint) {
  auto* state = data(endpoint);
  if (!state)
    return false;
  std::lock_guard<std::mutex> lock(state->mutex);
  if (state->peer || state->transitioning)
    return false;
  state->managed_readiness = true;
  return true;
}

bool webrtc_endpoint_connected(GstElement* endpoint) {
  auto* state = data(endpoint);
  if (!state)
    return false;
  std::lock_guard<std::mutex> lock(state->mutex);
  return state->peer && !state->transitioning && state->connected;
}

bool webrtc_endpoint_connection_snapshot(
    GstElement* endpoint,
    GstElement* peer,
    std::uint64_t* revision,
    bool* connected) {
  auto* state = data(endpoint);
  if (!state || !revision || !connected)
    return false;
  std::lock_guard<std::mutex> lock(state->mutex);
  if (!peer || state->peer != peer || state->transitioning)
    return false;
  *revision = state->connection_revision;
  *connected = state->connected;
  return true;
}

bool webrtc_endpoint_apply_readiness(GstElement* endpoint, GstElement* peer, std::uint64_t revision, bool ready) {
  auto* state = data(endpoint);
  if (!state)
    return false;
  std::lock_guard<std::mutex> lock(state->mutex);
  if (!state->managed_readiness || !peer || state->peer != peer || state->transitioning ||
      state->connection_revision != revision ||
      (ready &&
       (!state->connected || GST_STATE(endpoint) < GST_STATE_PAUSED || GST_STATE_TARGET(endpoint) < GST_STATE_PAUSED)))
    return false;
  for (auto& track : state->tracks)
    g_object_set(track.valve, "drop", !ready, nullptr);
  return true;
}

void webrtc_endpoint_detach_peer(GstElement* endpoint) {
  auto* state = data(endpoint);
  if (!state)
    return;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  remove_peer(endpoint, state);
  for (auto& track : state->tracks)
    install_drain(endpoint, track);
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->transitioning = false;
  }
  for (auto& track : state->tracks) {
    bool ended;
    {
      std::lock_guard<std::mutex> lock(state->mutex);
      ended = track.eos;
    }
    if (ended && track.drain) {
      GstPad* sink = gst_element_get_static_pad(track.drain, "sink");
      gst_pad_send_event(sink, gst_event_new_eos());
      gst_object_unref(sink);
    }
  }
}

GstElement* webrtc_endpoint_reset_peer(GstElement* endpoint) {
  auto* state = data(endpoint);
  if (!state)
    return nullptr;
  std::lock_guard<std::recursive_mutex> lifecycle(state->lifecycle);
  remove_peer(endpoint, state);
  GstElement* peer = gst_element_factory_make("webrtcbin", nullptr);
  if (!peer) {
    webrtc_endpoint_detach_peer(endpoint);
    return nullptr;
  }
  if (!configure_sender_clock(peer)) {
    GST_ERROR_OBJECT(endpoint, "WebRTC requires running-time RTCP sender reports for its presentation clock");
    gst_object_unref(peer);
    webrtc_endpoint_detach_peer(endpoint);
    return nullptr;
  }
  g_object_set(peer, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, nullptr);
  if (!state->stun.empty())
    g_object_set(peer, "stun-server", state->stun.c_str(), nullptr);
  gst_bin_add(GST_BIN(endpoint), peer);
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    state->peer = peer;
    state->transitioning = false;
    ++state->generation;
  }
  bool linked = true;
  for (auto& track : state->tracks) {
    GstPadTemplate* templ = gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(peer), "sink_%u");
    track.peer_pad = gst_element_request_pad(peer, templ, nullptr, nullptr);
    GstPad* src = gst_element_get_static_pad(track.valve, "src");
    if (!track.peer_pad || gst_pad_link(src, track.peer_pad) != GST_PAD_LINK_OK)
      linked = false;
    gst_object_unref(src);
    if (track.peer_pad) {
      GstWebRTCRTPTransceiver* transceiver = nullptr;
      g_object_get(track.peer_pad, "transceiver", &transceiver, nullptr);
      if (transceiver) {
        g_object_set(transceiver, "direction", GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDONLY, nullptr);
        // A receiver that offers retransmission is answered with it, and what
        // it reports missing is sent again from the peer's own history. Video
        // alone: a delta frame is useless without every packet before it, so
        // one lost packet cost the picture until an IDR arrived whole, and a
        // receiver conceals a lost audio packet.
        if (!g_strcmp0(gst_structure_get_string(gst_caps_get_structure(track.caps, 0), "media"), "video"))
          g_object_set(transceiver, "do-nack", TRUE, nullptr);
        gst_object_unref(transceiver);
      }
    }
  }
  if (!linked) {
    webrtc_endpoint_detach_peer(endpoint);
    return nullptr;
  }
  auto* holder = static_cast<std::shared_ptr<Endpoint>*>(g_object_get_data(G_OBJECT(endpoint), kData));
  g_signal_connect_data(
      peer,
      "notify::connection-state",
      G_CALLBACK(connection_changed),
      new std::shared_ptr<Endpoint>(*holder),
      [](gpointer p, GClosure*) { delete static_cast<std::shared_ptr<Endpoint>*>(p); },
      GConnectFlags(0));
  if (!gst_element_sync_state_with_parent(peer)) {
    webrtc_endpoint_detach_peer(endpoint);
    return nullptr;
  }
  bool ended = true;
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    for (const auto& track : state->tracks)
      ended = ended && track.eos;
  }
  if (ended) {
    webrtc_endpoint_detach_peer(endpoint);
    return nullptr;
  }
  return GST_ELEMENT(gst_object_ref(peer));
}
} // namespace hstream
