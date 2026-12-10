#include "VideoPlayerGtk.h"
#include "VideoPlayerUtils.h"

#include <X11/Xlib.h>
#include <gdk/gdkx.h>
#include <gst/gst.h>
#include <gst/pbutils/gstdiscoverer.h>
#include <gst/video/videooverlay.h>
#include <gtk/gtk.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace {

using hm::video_player::adjacent_playback_rate_index;
using hm::video_player::clamped_seek_position;
using hm::video_player::format_time_ns;
using hm::video_player::kNormalPlaybackRateIndex;
using hm::video_player::kPlaybackRates;
using hm::video_player::media_title_from_uri;
using hm::video_player::media_uri_from_input;

constexpr int kPlaylistTitleColumn = 0;
constexpr int kPlaylistUriColumn = 1;
constexpr int kPlaylistWeightColumn = 2;
constexpr int kPlaylistColumnCount = 3;

struct PlayerPipeline {
  GstElement* pipeline = nullptr;
  GstElement* source = nullptr;
  GstElement* video_queue = nullptr;
  GstElement* video_convert = nullptr;
  GstElement* video_caps = nullptr;
  GstElement* video_tee = nullptr;
  GstElement* display_queue = nullptr;
  GstElement* display_convert = nullptr;
  GstElement* display_caps = nullptr;
  GstElement* video_sink = nullptr;

  GstElement* encode_queue = nullptr;
  GstElement* encoder = nullptr;
  GstElement* h264parse = nullptr;
  GstElement* mux = nullptr;
  GstElement* encode_sink = nullptr;

  GstElement* audio_queue = nullptr;
  GstElement* audio_convert = nullptr;
  GstElement* audio_resample = nullptr;
  GstElement* audio_volume = nullptr;
  GstElement* audio_sink = nullptr;

  bool video_pad_linked = false;
  std::atomic<bool> audio_pad_linked{false};
  std::atomic<bool> silent_display_eos_received{false};
  std::atomic<bool> encode_eos_received{false};
  bool playback_announced = false;
  guint bus_watch_id = 0;

  void reset() {
    pipeline = nullptr;
    source = nullptr;
    video_queue = nullptr;
    video_convert = nullptr;
    video_caps = nullptr;
    video_tee = nullptr;
    display_queue = nullptr;
    display_convert = nullptr;
    display_caps = nullptr;
    video_sink = nullptr;
    encode_queue = nullptr;
    encoder = nullptr;
    h264parse = nullptr;
    mux = nullptr;
    encode_sink = nullptr;
    audio_queue = nullptr;
    audio_convert = nullptr;
    audio_resample = nullptr;
    audio_volume = nullptr;
    audio_sink = nullptr;
    video_pad_linked = false;
    audio_pad_linked.store(false, std::memory_order_release);
    silent_display_eos_received.store(false, std::memory_order_release);
    encode_eos_received.store(false, std::memory_order_release);
    playback_announced = false;
    bus_watch_id = 0;
  }
};

struct AppUi {
  GtkWidget* window = nullptr;
  GtkWidget* video_area = nullptr;
  GtkWidget* play_pause_btn = nullptr;
  GtkWidget* stop_btn = nullptr;
  GtkWidget* open_btn = nullptr;
  GtkWidget* seek_scale = nullptr;
  GtkWidget* time_label = nullptr;
  GtkWidget* volume_scale = nullptr;
  GtkWidget* mute_btn = nullptr;
  GtkWidget* fullscreen_btn = nullptr;
  GtkWidget* playlist_btn = nullptr;
  GtkWidget* playlist_panel = nullptr;
  GtkWidget* playlist_view = nullptr;
  GtkWidget* rate_combo = nullptr;
  GtkWidget* repeat_combo = nullptr;
  GtkWidget* shuffle_btn = nullptr;
  GtkWidget* status_label = nullptr;
  GtkListStore* playlist_store = nullptr;
  GtkTreeSelection* playlist_selection = nullptr;
};

struct PlaylistItem {
  std::string uri;
  std::string title;
  guint64 duration_ns = GST_CLOCK_TIME_NONE;
};

enum class RepeatMode {
  kOff = 0,
  kOne = 1,
  kAll = 2,
};

struct AppState {
  PlayerPipeline gst;
  AppUi ui;

  GMainLoop* main_loop = nullptr;
  guint ui_timer_id = 0;
  guint limit_timer_id = 0;
  guint gui_close_deadline_id = 0;
  guint64 duration_ns = GST_CLOCK_TIME_NONE;
  std::atomic<guint64> pipeline_generation{0};
  bool user_dragging_seek = false;
  bool updating_seek = false;
  bool updating_rate = false;
  bool pipeline_error = false;
  guint advance_source_id = 0;
  std::atomic<bool> stop_after_current{false};
  std::atomic<bool> gui_close_pending{false};
  bool fullscreen = false;
  bool muted = false;
  bool shuffle = false;
  bool playlist_visible = true;

  guintptr x11_window_handle = 0;
  std::string current_uri;
  std::string record_out;
  bool recording_started = false;
  std::vector<PlaylistItem> playlist;
  std::vector<int> play_order;
  int current_index = -1;
  int order_position = -1;
  double playback_rate = 1.0;
  RepeatMode repeat_mode = RepeatMode::kOff;
  std::atomic<gint64> decoded_position_ns{-1};

  bool headless = false;
  int time_limit_sec = 0;
};

static void prepend_env_path(const char* var, const std::string& path) {
  if (path.empty()) {
    return;
  }
  const char* current = g_getenv(var);
  if (current && std::strstr(current, path.c_str())) {
    return;
  }
  std::string next = path;
  if (current && *current) {
    next.append(":").append(current);
  }
  g_setenv(var, next.c_str(), TRUE);
}

static void ensure_deepstream_env() {
  const char* deepstream_root = "/opt/nvidia/deepstream/deepstream";
  if (!g_file_test(deepstream_root, G_FILE_TEST_IS_DIR)) {
    return;
  }
  prepend_env_path("GST_PLUGIN_PATH", std::string(deepstream_root) + "/lib/gst-plugins");
  prepend_env_path("LD_LIBRARY_PATH", std::string(deepstream_root) + "/lib");
}

static bool use_xvideo_display(bool with_ui_video_sink) {
#if defined(__x86_64__)
  return with_ui_video_sink;
#else
  (void)with_ui_video_sink;
  return false;
#endif
}

static void set_status(AppState* app, const char* text) {
  if (!app || !app->ui.status_label) {
    return;
  }
  gtk_label_set_text(GTK_LABEL(app->ui.status_label), text ? text : "");
}

static void set_button_icon(GtkWidget* button, const char* icon_name) {
  if (!button) {
    return;
  }
  GtkWidget* image = gtk_image_new_from_icon_name(icon_name, GTK_ICON_SIZE_BUTTON);
  gtk_button_set_image(GTK_BUTTON(button), image);
}

static void update_play_pause_ui(AppState* app, bool playing) {
  if (!app || !app->ui.play_pause_btn) {
    return;
  }
  gtk_button_set_label(GTK_BUTTON(app->ui.play_pause_btn), playing ? "Pause" : "Play");
  set_button_icon(app->ui.play_pause_btn, playing ? "media-playback-pause" : "media-playback-start");
  gtk_widget_set_tooltip_text(app->ui.play_pause_btn, playing ? "Pause (Space)" : "Play (Space)");
}

static void update_fullscreen_ui(AppState* app) {
  if (!app || !app->ui.fullscreen_btn) {
    return;
  }
  set_button_icon(app->ui.fullscreen_btn, app->fullscreen ? "view-restore" : "view-fullscreen");
  gtk_widget_set_tooltip_text(
      app->ui.fullscreen_btn, app->fullscreen ? "Leave fullscreen (F or F11)" : "Fullscreen (F or F11)");
}

static void update_volume_ui(AppState* app) {
  if (!app || !app->ui.mute_btn) {
    return;
  }
  const double volume = app->ui.volume_scale ? gtk_range_get_value(GTK_RANGE(app->ui.volume_scale)) : 100.0;
  const char* icon = "audio-volume-high";
  if (app->muted || volume <= 0.0) {
    icon = "audio-volume-muted";
  } else if (volume < 35.0) {
    icon = "audio-volume-low";
  } else if (volume < 70.0) {
    icon = "audio-volume-medium";
  }
  set_button_icon(app->ui.mute_btn, icon);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->ui.mute_btn), app->muted);
  gtk_widget_set_tooltip_text(app->ui.mute_btn, app->muted ? "Unmute (M)" : "Mute (M)");
}

static void apply_volume(AppState* app) {
  if (!app || !app->gst.audio_volume) {
    return;
  }
  const double volume = app->ui.volume_scale ? gtk_range_get_value(GTK_RANGE(app->ui.volume_scale)) : 100.0;
  g_object_set(G_OBJECT(app->gst.audio_volume), "volume", volume / 100.0, "mute", app->muted ? TRUE : FALSE, nullptr);
}

static void update_window_title(AppState* app) {
  if (!app || !app->ui.window) {
    return;
  }
  std::string title = "HStream Video Player";
  if (app->current_index >= 0 && app->current_index < static_cast<int>(app->playlist.size())) {
    title = app->playlist[app->current_index].title + " - " + title;
  }
  gtk_window_set_title(GTK_WINDOW(app->ui.window), title.c_str());
}

static void apply_video_overlay(AppState* app) {
  if (!app) {
    return;
  }
  GstElement* sink = app->gst.video_sink;
  if (!sink || app->x11_window_handle == 0) {
    return;
  }
  if (!GST_IS_VIDEO_OVERLAY(sink)) {
    g_printerr("Video sink does not implement GstVideoOverlay; embedding is unavailable.\n");
    return;
  }
  gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(sink), static_cast<gulong>(app->x11_window_handle));
}

static void finish_video_overlay_setup(AppState* app) {
  if (!app || !app->gst.video_sink || !app->ui.video_area || app->x11_window_handle == 0 ||
      !GST_IS_VIDEO_OVERLAY(app->gst.video_sink)) {
    return;
  }
  // Apply the external XID and rectangle once the sink is running, then keep
  // subsequent GTK resize notifications synchronized with that rectangle.
  apply_video_overlay(app);
  gst_video_overlay_handle_events(GST_VIDEO_OVERLAY(app->gst.video_sink), FALSE);
  GtkAllocation allocation;
  gtk_widget_get_allocation(app->ui.video_area, &allocation);
  const gint scale = gtk_widget_get_scale_factor(app->ui.video_area);
  gst_video_overlay_set_render_rectangle(
      GST_VIDEO_OVERLAY(app->gst.video_sink), 0, 0, allocation.width * scale, allocation.height * scale);
}

static void on_pad_added(GstElement* /*src*/, GstPad* new_pad, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !new_pad) {
    return;
  }

  GstCaps* caps = gst_pad_get_current_caps(new_pad);
  if (!caps) {
    caps = gst_pad_query_caps(new_pad, nullptr);
  }
  if (!caps || gst_caps_get_size(caps) == 0) {
    if (caps) {
      gst_caps_unref(caps);
    }
    return;
  }

  const gchar* name = gst_structure_get_name(gst_caps_get_structure(caps, 0));
  if (name && g_str_has_prefix(name, "video/") && !app->gst.video_pad_linked) {
    GstPad* sink_pad = gst_element_get_static_pad(app->gst.video_queue, "sink");
    if (!sink_pad) {
      gst_caps_unref(caps);
      return;
    }
    if (gst_pad_link(new_pad, sink_pad) != GST_PAD_LINK_OK) {
      g_printerr("Failed to link decoded video to the video chain.\n");
    } else {
      app->gst.video_pad_linked = true;
    }
    gst_object_unref(sink_pad);
  } else if (name && g_str_has_prefix(name, "audio/") && !app->gst.audio_pad_linked && app->gst.audio_queue) {
    GstPad* sink_pad = gst_element_get_static_pad(app->gst.audio_queue, "sink");
    if (!sink_pad) {
      gst_caps_unref(caps);
      return;
    }
    if (gst_pad_link(new_pad, sink_pad) != GST_PAD_LINK_OK) {
      g_printerr("Failed to link decoded audio to the audio chain.\n");
    } else {
      app->gst.audio_pad_linked = true;
      // Silent media leaves the audio sink locked out of preroll. Activate it
      // only when a real audio pad arrives so video-only files can play.
      gst_element_set_locked_state(app->gst.audio_sink, FALSE);
      gst_element_sync_state_with_parent(app->gst.audio_sink);
    }
    gst_object_unref(sink_pad);
  }

  gst_caps_unref(caps);
}

static GstPadProbeReturn on_video_timeline_buffer(GstPad* /*pad*/, GstPadProbeInfo* info, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
  if (app && buffer && GST_BUFFER_PTS_IS_VALID(buffer)) {
    app->decoded_position_ns.store(GST_BUFFER_PTS(buffer), std::memory_order_release);
  }
  return GST_PAD_PROBE_OK;
}

static gboolean gui_close_complete_cb(gpointer user_data);
static void schedule_end_of_stream(AppState* app);

struct VideoEosRequest {
  AppState* app;
  guint64 generation;
};

static gboolean video_only_eos_cb(gpointer user_data) {
  auto* request = static_cast<VideoEosRequest*>(user_data);
  AppState* app = request->app;
  const guint64 generation = request->generation;
  delete request;
  if (app && app->gst.pipeline && app->pipeline_generation.load(std::memory_order_acquire) == generation) {
    schedule_end_of_stream(app);
  }
  return G_SOURCE_REMOVE;
}

static void queue_video_only_eos(AppState* app) {
  if (!app) {
    return;
  }
  g_idle_add(video_only_eos_cb, new VideoEosRequest{app, app->pipeline_generation.load(std::memory_order_acquire)});
}

static void maybe_queue_silent_recording_eos(AppState* app) {
  if (app && !app->record_out.empty() && app->gst.silent_display_eos_received.load(std::memory_order_acquire) &&
      app->gst.encode_eos_received.load(std::memory_order_acquire)) {
    queue_video_only_eos(app);
  }
}

static GstPadProbeReturn on_video_sink_event(GstPad* /*pad*/, GstPadProbeInfo* info, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (!app || !event || GST_EVENT_TYPE(event) != GST_EVENT_EOS ||
      app->gst.audio_pad_linked.load(std::memory_order_acquire)) {
    return GST_PAD_PROBE_OK;
  }
  if (app->record_out.empty()) {
    queue_video_only_eos(app);
  } else {
    app->gst.silent_display_eos_received.store(true, std::memory_order_release);
    maybe_queue_silent_recording_eos(app);
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn on_encode_sink_event(GstPad* /*pad*/, GstPadProbeInfo* info, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
  if (!app || !event || GST_EVENT_TYPE(event) != GST_EVENT_EOS) {
    return GST_PAD_PROBE_OK;
  }
  app->gst.encode_eos_received.store(true, std::memory_order_release);
  if (app->stop_after_current.load(std::memory_order_acquire)) {
    // qtmux has already written the trailer when its downstream EOS arrives.
    if (app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
    if (app->gui_close_pending.exchange(false, std::memory_order_acq_rel)) {
      g_idle_add(gui_close_complete_cb, app);
    }
  } else {
    maybe_queue_silent_recording_eos(app);
  }
  return GST_PAD_PROBE_OK;
}

static bool query_position_seconds(AppState* app, double* seconds) {
  if (!app || !app->gst.pipeline || !seconds) {
    return false;
  }
  const gint64 decoded_position = app->decoded_position_ns.load(std::memory_order_acquire);
  if (decoded_position < 0) {
    return false;
  }
  *seconds = static_cast<double>(decoded_position) / GST_SECOND;
  return true;
}

static bool seek_to_seconds(AppState* app, double seconds, GstSeekFlags extra_flags = GST_SEEK_FLAG_KEY_UNIT) {
  if (!app || !app->gst.pipeline) {
    return false;
  }
  if (!app->record_out.empty()) {
    set_status(app, "Seeking and speed changes are disabled while recording");
    return false;
  }
  const gint64 target = static_cast<gint64>(std::llround(std::max(0.0, seconds) * GST_SECOND));
  const gboolean ok = gst_element_seek(
      app->gst.pipeline,
      app->playback_rate,
      GST_FORMAT_TIME,
      static_cast<GstSeekFlags>(GST_SEEK_FLAG_FLUSH | extra_flags),
      GST_SEEK_TYPE_SET,
      target,
      GST_SEEK_TYPE_NONE,
      GST_CLOCK_TIME_NONE);
  return ok == TRUE;
}

static void set_playback_rate(AppState* app, double rate) {
  if (!app) {
    return;
  }
  const int index = hm::video_player::nearest_playback_rate_index(rate);
  rate = kPlaybackRates[index];
  const double previous_rate = app->playback_rate;
  app->playback_rate = rate;
  if (app->gst.pipeline) {
    double position = 0.0;
    query_position_seconds(app, &position);
    if (!seek_to_seconds(app, position, GST_SEEK_FLAG_ACCURATE)) {
      app->playback_rate = previous_rate;
      if (app->ui.rate_combo) {
        app->updating_rate = true;
        gtk_combo_box_set_active(
            GTK_COMBO_BOX(app->ui.rate_combo), hm::video_player::nearest_playback_rate_index(previous_rate));
        app->updating_rate = false;
      }
      set_status(app, "This media cannot change playback speed");
      return;
    }
  }
  if (app->ui.rate_combo) {
    app->updating_rate = true;
    gtk_combo_box_set_active(GTK_COMBO_BOX(app->ui.rate_combo), index);
    app->updating_rate = false;
  }
  std::ostringstream status;
  status << "Playback speed: " << rate << "x";
  set_status(app, status.str().c_str());
}

static void adjust_playback_rate(AppState* app, int direction) {
  if (!app) {
    return;
  }
  set_playback_rate(app, kPlaybackRates[adjacent_playback_rate_index(app->playback_rate, direction)]);
}

static void skip_seconds(AppState* app, double offset_seconds) {
  double position = 0.0;
  if (!query_position_seconds(app, &position)) {
    return;
  }
  const double duration =
      app->duration_ns == GST_CLOCK_TIME_NONE ? -1.0 : static_cast<double>(app->duration_ns) / GST_SECOND;
  const double target = clamped_seek_position(position, offset_seconds, duration);
  if (seek_to_seconds(app, target)) {
    std::ostringstream status;
    status << (offset_seconds >= 0 ? "Skipped forward to " : "Skipped back to ") << format_time_ns(target * GST_SECOND);
    set_status(app, status.str().c_str());
  } else {
    set_status(app, "This media is not seekable");
  }
}

static void destroy_pipeline(AppState* app) {
  if (!app) {
    return;
  }
  if (app->advance_source_id != 0) {
    g_source_remove(app->advance_source_id);
    app->advance_source_id = 0;
  }
  if (app->gst.bus_watch_id != 0) {
    g_source_remove(app->gst.bus_watch_id);
    app->gst.bus_watch_id = 0;
  }
  if (app->gst.pipeline) {
    gst_element_set_state(app->gst.pipeline, GST_STATE_NULL);
    gst_object_unref(app->gst.pipeline);
  }
  // Old probes can only capture the preceding generation while teardown runs.
  // Advance it after NULL and the final unref have retired those probes.
  app->pipeline_generation.fetch_add(1, std::memory_order_acq_rel);
  app->gst.reset();
  app->duration_ns = GST_CLOCK_TIME_NONE;
  app->decoded_position_ns.store(-1, std::memory_order_release);
}

static bool link_tee_to_queue(GstElement* tee, GstElement* queue) {
  GstPad* tee_src = gst_element_request_pad_simple(tee, "src_%u");
  if (!tee_src) {
    return false;
  }
  GstPad* queue_sink = gst_element_get_static_pad(queue, "sink");
  if (!queue_sink) {
    gst_object_unref(tee_src);
    return false;
  }
  const GstPadLinkReturn result = gst_pad_link(tee_src, queue_sink);
  gst_object_unref(queue_sink);
  gst_object_unref(tee_src);
  return result == GST_PAD_LINK_OK;
}

static bool build_pipeline(AppState* app, const std::string& uri, bool with_ui_video_sink) {
  if (!app) {
    return false;
  }
  destroy_pipeline(app);
  app->pipeline_error = false;
  const bool use_xvideo = use_xvideo_display(with_ui_video_sink);

  app->gst.pipeline = gst_pipeline_new("hstream_video_player");
  app->gst.source = gst_element_factory_make("nvurisrcbin", "source");
  app->gst.video_queue = gst_element_factory_make("queue", "video_queue");
  app->gst.video_convert = gst_element_factory_make("nvvideoconvert", "video_convert");
  app->gst.video_caps = gst_element_factory_make("capsfilter", "video_caps");
  app->gst.video_tee = gst_element_factory_make("tee", "video_tee");
  app->gst.display_queue = gst_element_factory_make("queue", "display_queue");
  const char* sink_factory = with_ui_video_sink ? (use_xvideo ? "xvimagesink" : "nv3dsink") : "fakesink";
  app->gst.video_sink = gst_element_factory_make(sink_factory, "video_sink");
  if (use_xvideo) {
    app->gst.display_convert = gst_element_factory_make("nvvideoconvert", "display_convert");
    app->gst.display_caps = gst_element_factory_make("capsfilter", "display_caps");
  }
  app->gst.audio_queue = gst_element_factory_make("queue", "audio_queue");
  app->gst.audio_convert = gst_element_factory_make("audioconvert", "audio_convert");
  app->gst.audio_resample = gst_element_factory_make("audioresample", "audio_resample");
  app->gst.audio_volume = gst_element_factory_make("volume", "audio_volume");
  app->gst.audio_sink = gst_element_factory_make("autoaudiosink", "audio_sink");

  if (!app->gst.pipeline || !app->gst.source || !app->gst.video_queue || !app->gst.video_convert ||
      !app->gst.video_caps || !app->gst.video_tee || !app->gst.display_queue || !app->gst.video_sink ||
      !app->gst.audio_queue || !app->gst.audio_convert || !app->gst.audio_resample || !app->gst.audio_volume ||
      !app->gst.audio_sink || (use_xvideo && (!app->gst.display_convert || !app->gst.display_caps))) {
    g_printerr("Failed to create one or more required playback elements.\n");
    return false;
  }

  g_object_set(G_OBJECT(app->gst.source), "uri", uri.c_str(), "disable-audio", FALSE, nullptr);
  g_signal_connect(app->gst.source, "pad-added", G_CALLBACK(on_pad_added), app);

  g_object_set(G_OBJECT(app->gst.video_sink), "sync", with_ui_video_sink ? TRUE : FALSE, "async", FALSE, nullptr);
  if (with_ui_video_sink) {
    // Display underflow must never drop frames from the recording tee.
    const gboolean display_qos = app->record_out.empty() ? TRUE : FALSE;
    const gint64 max_lateness = app->record_out.empty() ? gint64{50 * GST_MSECOND} : gint64{-1};
    g_object_set(G_OBJECT(app->gst.video_sink), "qos", display_qos, "max-lateness", max_lateness, nullptr);
  }
  if (use_xvideo) {
    g_object_set(G_OBJECT(app->gst.video_sink), "force-aspect-ratio", TRUE, "handle-events", FALSE, nullptr);
    g_object_set(G_OBJECT(app->gst.display_convert), "nvbuf-memory-type", 1, nullptr);
  }

  GstCaps* caps = gst_caps_from_string("video/x-raw(memory:NVMM), format=NV12");
  if (!caps) {
    g_printerr("Failed to create NVMM caps.\n");
    return false;
  }
  g_object_set(G_OBJECT(app->gst.video_caps), "caps", caps, nullptr);
  gst_caps_unref(caps);

  if (use_xvideo) {
    // DeepStream 9.1's EGL sinks cannot drive this embedded window reliably.
    // Copy only the display NV12 planes to pinned memory; XVideo performs the
    // presentation scaling without a full BGRx CPU conversion.
    GstCaps* pinned_caps = gst_caps_from_string("video/x-raw, format=NV12");
    if (!pinned_caps) {
      g_printerr("Failed to create display conversion caps.\n");
      return false;
    }
    g_object_set(G_OBJECT(app->gst.display_caps), "caps", pinned_caps, nullptr);
    gst_caps_unref(pinned_caps);
  }

  gst_bin_add_many(
      GST_BIN(app->gst.pipeline),
      app->gst.source,
      app->gst.video_queue,
      app->gst.video_convert,
      app->gst.video_caps,
      app->gst.video_tee,
      app->gst.display_queue,
      app->gst.video_sink,
      app->gst.audio_queue,
      app->gst.audio_convert,
      app->gst.audio_resample,
      app->gst.audio_volume,
      app->gst.audio_sink,
      nullptr);
  if (use_xvideo) {
    gst_bin_add_many(GST_BIN(app->gst.pipeline), app->gst.display_convert, app->gst.display_caps, nullptr);
  }

  if (!app->record_out.empty()) {
    app->gst.encode_queue = gst_element_factory_make("queue", "encode_queue");
    app->gst.encoder = gst_element_factory_make("nvv4l2h264enc", "encoder");
    app->gst.h264parse = gst_element_factory_make("h264parse", "h264parse");
    app->gst.mux = gst_element_factory_make("qtmux", "mux");
    app->gst.encode_sink = gst_element_factory_make("filesink", "encode_sink");
    if (!app->gst.encode_queue || !app->gst.encoder || !app->gst.h264parse || !app->gst.mux || !app->gst.encode_sink) {
      g_printerr("Failed to create the requested recording branch.\n");
      return false;
    }
    g_object_set(G_OBJECT(app->gst.encoder), "insert-sps-pps", 1, "iframeinterval", 30, "bitrate", 8000000, nullptr);
    g_object_set(
        G_OBJECT(app->gst.encode_sink), "location", app->record_out.c_str(), "sync", FALSE, "async", FALSE, nullptr);
    gst_bin_add_many(
        GST_BIN(app->gst.pipeline),
        app->gst.encode_queue,
        app->gst.encoder,
        app->gst.h264parse,
        app->gst.mux,
        app->gst.encode_sink,
        nullptr);
  }

  if (!gst_element_link_many(
          app->gst.video_queue, app->gst.video_convert, app->gst.video_caps, app->gst.video_tee, nullptr)) {
    g_printerr("Failed to link the video decode chain.\n");
    return false;
  }
  if (!link_tee_to_queue(app->gst.video_tee, app->gst.display_queue)) {
    g_printerr("Failed to link the display queue.\n");
    return false;
  }
  const bool display_linked = use_xvideo
      ? gst_element_link_many(
            app->gst.display_queue, app->gst.display_convert, app->gst.display_caps, app->gst.video_sink, nullptr)
      : gst_element_link_many(app->gst.display_queue, app->gst.video_sink, nullptr);
  if (!display_linked) {
    g_printerr("Failed to link the display branch.\n");
    return false;
  }
  if (app->gst.encode_queue &&
      (!link_tee_to_queue(app->gst.video_tee, app->gst.encode_queue) ||
       !gst_element_link_many(
           app->gst.encode_queue, app->gst.encoder, app->gst.h264parse, app->gst.mux, app->gst.encode_sink, nullptr))) {
    g_printerr("Failed to link the recording branch.\n");
    return false;
  }
  if (app->gst.encode_sink) {
    GstPad* final_input = gst_element_get_static_pad(app->gst.encode_sink, "sink");
    if (!final_input) {
      g_printerr("Failed to find the recording completion pad.\n");
      return false;
    }
    gst_pad_add_probe(final_input, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, on_encode_sink_event, app, nullptr);
    gst_object_unref(final_input);
  }
  GstPad* display_input = gst_element_get_static_pad(app->gst.video_sink, "sink");
  if (!display_input) {
    g_printerr("Failed to find the display EOS pad.\n");
    return false;
  }
  gst_pad_add_probe(display_input, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, on_video_sink_event, app, nullptr);
  gst_object_unref(display_input);
  if (!gst_element_link_many(
          app->gst.audio_queue,
          app->gst.audio_convert,
          app->gst.audio_resample,
          app->gst.audio_volume,
          app->gst.audio_sink,
          nullptr)) {
    g_printerr("Failed to link audio; continuing without audio output.\n");
  }
  gst_element_set_locked_state(app->gst.audio_sink, TRUE);

  GstPad* timeline_pad = gst_element_get_static_pad(app->gst.video_queue, "sink");
  if (!timeline_pad) {
    g_printerr("Failed to find the decoded-video timeline pad.\n");
    return false;
  }
  gst_pad_add_probe(timeline_pad, GST_PAD_PROBE_TYPE_BUFFER, on_video_timeline_buffer, app, nullptr);
  gst_object_unref(timeline_pad);
  return true;
}

static gboolean on_bus_message(GstBus* bus, GstMessage* msg, gpointer user_data);

static bool install_bus_watch_and_start(AppState* app) {
  GstBus* bus = gst_element_get_bus(app->gst.pipeline);
  app->gst.bus_watch_id = gst_bus_add_watch(bus, on_bus_message, app);
  gst_object_unref(bus);
  apply_volume(app);
  if (gst_element_set_state(app->gst.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE ||
      gst_element_set_state(app->gst.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    g_printerr("Failed to start playback.\n");
    return false;
  }
  if (app->playback_rate != 1.0) {
    seek_to_seconds(app, 0.0, GST_SEEK_FLAG_ACCURATE);
  }
  update_play_pause_ui(app, true);
  set_status(app, app->record_out.empty() ? "Playing" : "Playing and recording");
  return true;
}

static void update_playlist_view(AppState* app) {
  if (!app || !app->ui.playlist_store) {
    return;
  }
  GtkTreeIter iter;
  gboolean valid = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(app->ui.playlist_store), &iter);
  int index = 0;
  while (valid) {
    gtk_list_store_set(
        app->ui.playlist_store,
        &iter,
        kPlaylistWeightColumn,
        index == app->current_index ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL,
        -1);
    valid = gtk_tree_model_iter_next(GTK_TREE_MODEL(app->ui.playlist_store), &iter);
    ++index;
  }
  if (app->ui.playlist_selection && app->current_index >= 0) {
    GtkTreePath* path = gtk_tree_path_new_from_indices(app->current_index, -1);
    hm::video_player::select_playlist_row(GTK_TREE_VIEW(app->ui.playlist_view), app->ui.playlist_selection, path);
    gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(app->ui.playlist_view), path, nullptr, FALSE, 0.0, 0.0);
    gtk_tree_path_free(path);
  }
}

static void rebuild_play_order(AppState* app) {
  app->play_order.resize(app->playlist.size());
  std::iota(app->play_order.begin(), app->play_order.end(), 0);
  if (app->shuffle && app->play_order.size() > 1) {
    std::shuffle(app->play_order.begin(), app->play_order.end(), std::mt19937{std::random_device{}()});
  }
  app->order_position = -1;
  for (int i = 0; i < static_cast<int>(app->play_order.size()); ++i) {
    if (app->play_order[i] == app->current_index) {
      app->order_position = i;
      break;
    }
  }
}

static guint64 discover_media_duration(const std::string& uri) {
  GError* error = nullptr;
  GstDiscoverer* discoverer = gst_discoverer_new(5 * GST_SECOND, &error);
  if (!discoverer) {
    if (error) {
      g_printerr("Could not initialize media discovery: %s\n", error->message);
      g_error_free(error);
    }
    return GST_CLOCK_TIME_NONE;
  }
  GstDiscovererInfo* info = gst_discoverer_discover_uri(discoverer, uri.c_str(), &error);
  guint64 duration = GST_CLOCK_TIME_NONE;
  if (info && gst_discoverer_info_get_result(info) == GST_DISCOVERER_OK) {
    const GstClockTime value = gst_discoverer_info_get_duration(info);
    if (GST_CLOCK_TIME_IS_VALID(value) && value > 0) {
      duration = value;
    }
  } else if (error) {
    g_printerr("Could not discover media duration for %s: %s\n", uri.c_str(), error->message);
  }
  if (error) {
    g_error_free(error);
  }
  if (info) {
    gst_discoverer_info_unref(info);
  }
  g_object_unref(discoverer);
  return duration;
}

static bool recording_playlist_locked(AppState* app) {
  if (!app || app->record_out.empty() || !app->recording_started) {
    return false;
  }
  g_printerr("Playlist changes are disabled while recording\n");
  set_status(app, "Playlist changes are disabled while recording");
  return true;
}

static bool play_index(AppState* app, int index) {
  if (!app || index < 0 || index >= static_cast<int>(app->playlist.size()) || recording_playlist_locked(app)) {
    return false;
  }
  app->current_index = index;
  app->current_uri = app->playlist[index].uri;
  for (int i = 0; i < static_cast<int>(app->play_order.size()); ++i) {
    if (app->play_order[i] == index) {
      app->order_position = i;
      break;
    }
  }
  update_playlist_view(app);
  update_window_title(app);
  PlaylistItem& item = app->playlist[index];
  if (!app->record_out.empty()) {
    app->recording_started = true;
  }
  if (item.duration_ns == GST_CLOCK_TIME_NONE) {
    set_status(app, "Opening media");
    item.duration_ns = discover_media_duration(item.uri);
  }
  if (!build_pipeline(app, app->current_uri, !app->headless) || !install_bus_watch_and_start(app)) {
    destroy_pipeline(app);
    set_status(app, "Failed to start playback");
    return false;
  }
  app->duration_ns = item.duration_ns;
  if (app->ui.seek_scale) {
    app->updating_seek = true;
    gtk_range_set_range(
        GTK_RANGE(app->ui.seek_scale),
        0.0,
        item.duration_ns == GST_CLOCK_TIME_NONE ? 1.0 : static_cast<double>(item.duration_ns) / GST_SECOND);
    gtk_range_set_value(GTK_RANGE(app->ui.seek_scale), 0.0);
    app->updating_seek = false;
  }
  if (app->ui.time_label) {
    const std::string duration = item.duration_ns == GST_CLOCK_TIME_NONE ? "--:--" : format_time_ns(item.duration_ns);
    gtk_label_set_text(GTK_LABEL(app->ui.time_label), ("00:00 / " + duration).c_str());
  }
  return true;
}

static int adjacent_playlist_index(AppState* app, int direction) {
  if (!app || app->play_order.empty() || app->order_position < 0) {
    return -1;
  }
  int next = app->order_position + (direction >= 0 ? 1 : -1);
  if (next < 0 || next >= static_cast<int>(app->play_order.size())) {
    if (app->repeat_mode != RepeatMode::kAll) {
      return -1;
    }
    next = next < 0 ? static_cast<int>(app->play_order.size()) - 1 : 0;
  }
  return app->play_order[next];
}

static gboolean play_deferred_index(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return G_SOURCE_REMOVE;
  }
  app->advance_source_id = 0;
  if (app->stop_after_current && app->headless) {
    if (app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
    return G_SOURCE_REMOVE;
  }
  int index = -1;
  if (app->repeat_mode == RepeatMode::kOne) {
    index = app->current_index;
  } else {
    index = adjacent_playlist_index(app, 1);
  }
  if (index >= 0) {
    if (!play_index(app, index) && app->headless && app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
    return G_SOURCE_REMOVE;
  }
  if (app->headless) {
    if (app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
  } else if (app->gst.pipeline) {
    gst_element_set_state(app->gst.pipeline, GST_STATE_PAUSED);
    if (app->record_out.empty()) {
      seek_to_seconds(app, 0.0);
    }
    update_play_pause_ui(app, false);
    set_status(app, app->record_out.empty() ? "Playback finished" : "Recording finished");
  }
  return G_SOURCE_REMOVE;
}

static void schedule_end_of_stream(AppState* app) {
  if (!app || app->advance_source_id != 0) {
    return;
  }
  app->advance_source_id = g_idle_add(play_deferred_index, app);
}

static gboolean on_bus_message(GstBus* /*bus*/, GstMessage* msg, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !msg) {
    return TRUE;
  }
  switch (GST_MESSAGE_TYPE(msg)) {
    case GST_MESSAGE_ERROR: {
      GError* error = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_error(msg, &error, &debug);
      g_printerr("GStreamer error: %s\n", error ? error->message : "unknown");
      if (debug) {
        g_printerr("Debug: %s\n", debug);
      }
      set_status(app, error ? error->message : "GStreamer error");
      if (error) {
        g_error_free(error);
      }
      if (debug) {
        g_free(debug);
      }
      app->pipeline_error = true;
      update_play_pause_ui(app, false);
      if (app->main_loop) {
        g_main_loop_quit(app->main_loop);
      }
      break;
    }
    case GST_MESSAGE_WARNING: {
      GError* warning = nullptr;
      gchar* debug = nullptr;
      gst_message_parse_warning(msg, &warning, &debug);
      g_printerr("GStreamer warning: %s\n", warning ? warning->message : "unknown");
      if (warning) {
        g_error_free(warning);
      }
      if (debug) {
        g_free(debug);
      }
      break;
    }
    case GST_MESSAGE_EOS:
      if (GST_MESSAGE_SRC(msg) == GST_OBJECT(app->gst.pipeline)) {
        schedule_end_of_stream(app);
      }
      break;
    case GST_MESSAGE_DURATION_CHANGED:
      // nvurisrcbin emits this after startup without answering time queries.
      // Retain the duration found by the bounded metadata discoverer.
      app->duration_ns = app->current_index >= 0 && app->current_index < static_cast<int>(app->playlist.size())
          ? app->playlist[app->current_index].duration_ns
          : GST_CLOCK_TIME_NONE;
      break;
    case GST_MESSAGE_BUFFERING: {
      gint percent = 0;
      gst_message_parse_buffering(msg, &percent);
      if (percent < 100) {
        std::ostringstream status;
        status << "Buffering " << percent << "%";
        set_status(app, status.str().c_str());
      } else {
        set_status(app, "Playing");
      }
      break;
    }
    case GST_MESSAGE_STATE_CHANGED:
      if (GST_MESSAGE_SRC(msg) == GST_OBJECT(app->gst.pipeline)) {
        GstState old_state = GST_STATE_NULL;
        GstState new_state = GST_STATE_NULL;
        GstState pending_state = GST_STATE_NULL;
        gst_message_parse_state_changed(msg, &old_state, &new_state, &pending_state);
        (void)old_state;
        (void)pending_state;
        if (new_state == GST_STATE_PLAYING) {
          if (!app->headless) {
            finish_video_overlay_setup(app);
          }
          update_play_pause_ui(app, true);
          set_status(app, app->record_out.empty() ? "Playing" : "Playing and recording");
          if (!app->gst.playback_announced) {
            g_print("Playback started: %s\n", app->current_uri.c_str());
            std::fflush(stdout);
            app->gst.playback_announced = true;
          }
        } else if (new_state == GST_STATE_PAUSED) {
          update_play_pause_ui(app, false);
          set_status(app, "Paused");
          if (app->gst.playback_announced) {
            g_print("Playback paused: %s\n", app->current_uri.c_str());
            std::fflush(stdout);
          }
        }
      }
      break;
    default:
      break;
  }
  return TRUE;
}

static gboolean ui_update_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.seek_scale || !app->ui.time_label) {
    return G_SOURCE_CONTINUE;
  }
  if (!app->gst.pipeline) {
    gtk_label_set_text(GTK_LABEL(app->ui.time_label), "--:-- / --:--");
    return G_SOURCE_CONTINUE;
  }

  // nvurisrcbin can block element and pad time queries on the GTK thread.
  // Duration comes from bounded discovery and position from decoded PTS.
  double position_seconds = 0.0;
  if (!query_position_seconds(app, &position_seconds)) {
    return G_SOURCE_CONTINUE;
  }
  if (!app->user_dragging_seek) {
    app->updating_seek = true;
    gtk_range_set_value(GTK_RANGE(app->ui.seek_scale), std::max(0.0, position_seconds));
    app->updating_seek = false;
  }
  const std::string duration = app->duration_ns == GST_CLOCK_TIME_NONE ? "--:--" : format_time_ns(app->duration_ns);
  const std::string label = format_time_ns(position_seconds * GST_SECOND) + " / " + duration;
  gtk_label_set_text(GTK_LABEL(app->ui.time_label), label.c_str());
  return G_SOURCE_CONTINUE;
}

enum class RecordingEosResult {
  kSent,
  kAlreadyComplete,
  kError,
};

static RecordingEosResult inject_recording_eos(AppState* app) {
  if (!app || !app->gst.encode_queue) {
    return RecordingEosResult::kError;
  }
  GstPad* queue_sink = gst_element_get_static_pad(app->gst.encode_queue, "sink");
  GstPad* branch_source = queue_sink ? gst_pad_get_peer(queue_sink) : nullptr;
  if (queue_sink) {
    gst_object_unref(queue_sink);
  }
  const bool event_sent = branch_source && gst_pad_push_event(branch_source, gst_event_new_eos());
  const GstFlowReturn branch_flow = branch_source ? gst_pad_get_last_flow_return(branch_source) : GST_FLOW_ERROR;
  if (branch_source) {
    gst_object_unref(branch_source);
  }
  if (event_sent) {
    return RecordingEosResult::kSent;
  }
  if (app->gst.encode_eos_received.load(std::memory_order_acquire)) {
    return RecordingEosResult::kAlreadyComplete;
  }
  // Tee EOS only proves the event entered the encode queue. Wait for the
  // downstream filesink barrier when qtmux is still finishing the trailer.
  return branch_flow == GST_FLOW_EOS ? RecordingEosResult::kSent : RecordingEosResult::kError;
}

static gboolean headless_force_quit_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (app && app->main_loop) {
    g_printerr("Timed EOS did not complete; closing the pipeline.\n");
    if (!app->record_out.empty()) {
      app->pipeline_error = true;
    }
    g_main_loop_quit(app->main_loop);
  }
  return G_SOURCE_REMOVE;
}

static gboolean headless_timeout_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return G_SOURCE_REMOVE;
  }
  app->limit_timer_id = 0;
  app->stop_after_current = true;
  if (app->record_out.empty()) {
    g_print("Time limit reached; closing the player.\n");
    if (app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
  } else {
    g_print("Time limit reached; sending EOS to finish the recording.\n");
    if (app->gst.pipeline) {
      const RecordingEosResult result = inject_recording_eos(app);
      if (result == RecordingEosResult::kAlreadyComplete) {
        g_main_loop_quit(app->main_loop);
      } else if (result == RecordingEosResult::kError) {
        g_printerr("Failed to inject EOS into the recording branch.\n");
        app->pipeline_error = true;
        g_main_loop_quit(app->main_loop);
      } else {
        g_timeout_add_seconds(5, headless_force_quit_cb, app);
      }
    } else if (app->main_loop) {
      g_main_loop_quit(app->main_loop);
    }
  }
  return G_SOURCE_REMOVE;
}

static gboolean gui_close_deadline_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return G_SOURCE_REMOVE;
  }
  app->gui_close_deadline_id = 0;
  if (app->gui_close_pending.exchange(false, std::memory_order_acq_rel)) {
    g_printerr("Timed GUI recording did not finish; closing the pipeline.\n");
    app->pipeline_error = true;
    if (app->ui.window) {
      gtk_widget_destroy(app->ui.window);
    }
  }
  return G_SOURCE_REMOVE;
}

static gboolean gui_close_complete_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return G_SOURCE_REMOVE;
  }
  if (app->gui_close_deadline_id != 0) {
    g_source_remove(app->gui_close_deadline_id);
    app->gui_close_deadline_id = 0;
  }
  if (app->ui.window) {
    gtk_widget_destroy(app->ui.window);
  }
  return G_SOURCE_REMOVE;
}

static void request_window_close(AppState* app) {
  if (!app || !app->ui.window) {
    return;
  }
  if (app->record_out.empty() || !app->gst.pipeline) {
    gtk_widget_destroy(app->ui.window);
    return;
  }
  if (app->gui_close_pending.load(std::memory_order_acquire)) {
    return;
  }

  set_status(app, "Finishing recording");
  app->stop_after_current.store(true, std::memory_order_release);
  app->gui_close_pending.store(true, std::memory_order_release);
  if (!app->gst.encode_eos_received.load(std::memory_order_acquire)) {
    // A paused queue retains EOS instead of draining it through the muxer.
    gst_element_set_state(app->gst.pipeline, GST_STATE_PLAYING);
  }
  const RecordingEosResult result = inject_recording_eos(app);
  if (result == RecordingEosResult::kSent) {
    app->gui_close_deadline_id = g_timeout_add_seconds(5, gui_close_deadline_cb, app);
    return;
  }

  app->gui_close_pending.store(false, std::memory_order_release);
  if (result == RecordingEosResult::kError) {
    g_printerr("Failed to inject EOS into the GUI recording branch.\n");
    app->pipeline_error = true;
  }
  gtk_widget_destroy(app->ui.window);
}

static gboolean gui_timeout_cb(gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return G_SOURCE_REMOVE;
  }
  app->limit_timer_id = 0;
  g_print("Time limit reached; finishing the player.\n");
  request_window_close(app);
  return G_SOURCE_REMOVE;
}

static void on_video_area_realize(GtkWidget* widget, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !widget) {
    return;
  }
  GdkWindow* window = gtk_widget_get_window(widget);
  if (!window || !GDK_IS_X11_WINDOW(window)) {
    set_status(app, "Embedded playback requires the GTK X11 backend (GDK_BACKEND=x11)");
    return;
  }
  app->x11_window_handle = static_cast<guintptr>(GDK_WINDOW_XID(window));
  apply_video_overlay(app);
}

static void on_video_area_size_allocate(GtkWidget* /*widget*/, GdkRectangle* allocation, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !allocation || !app->gst.video_sink || app->x11_window_handle == 0 ||
      !GST_IS_VIDEO_OVERLAY(app->gst.video_sink)) {
    return;
  }
  GstState state = GST_STATE_NULL;
  gst_element_get_state(app->gst.video_sink, &state, nullptr, 0);
  if (state < GST_STATE_PAUSED) {
    return;
  }
  const gint scale = gtk_widget_get_scale_factor(app->ui.video_area);
  gst_video_overlay_set_render_rectangle(
      GST_VIDEO_OVERLAY(app->gst.video_sink), 0, 0, allocation->width * scale, allocation->height * scale);
}

static gboolean on_video_area_draw(GtkWidget* /*widget*/, cairo_t* cairo, gpointer /*user_data*/) {
  cairo_set_source_rgb(cairo, 0.0, 0.0, 0.0);
  cairo_paint(cairo);
  return FALSE;
}

static gboolean on_window_delete(GtkWidget* /*widget*/, GdkEvent* /*event*/, gpointer user_data) {
  request_window_close(static_cast<AppState*>(user_data));
  return TRUE;
}

static void on_window_destroy(GtkWidget* /*widget*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    gtk_main_quit();
    return;
  }
  if (app->ui_timer_id != 0) {
    g_source_remove(app->ui_timer_id);
    app->ui_timer_id = 0;
  }
  if (app->limit_timer_id != 0) {
    g_source_remove(app->limit_timer_id);
    app->limit_timer_id = 0;
  }
  if (app->gui_close_deadline_id != 0) {
    g_source_remove(app->gui_close_deadline_id);
    app->gui_close_deadline_id = 0;
  }
  app->gui_close_pending.store(false, std::memory_order_release);
  destroy_pipeline(app);
  app->ui.window = nullptr;
  gtk_main_quit();
}

static gboolean on_seek_button_press(GtkWidget* /*widget*/, GdkEventButton* /*event*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (app) {
    app->user_dragging_seek = true;
  }
  return FALSE;
}

static gboolean on_seek_button_release(GtkWidget* widget, GdkEventButton* /*event*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !widget) {
    return FALSE;
  }
  const double seconds = gtk_range_get_value(GTK_RANGE(widget));
  app->user_dragging_seek = false;
  seek_to_seconds(app, seconds);
  return FALSE;
}

static void on_seek_value_changed(GtkRange* range, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || app->updating_seek || app->user_dragging_seek) {
    return;
  }
  seek_to_seconds(app, gtk_range_get_value(range));
}

static void on_volume_changed(GtkRange* /*range*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  apply_volume(app);
  update_volume_ui(app);
}

static void change_volume(AppState* app, double delta) {
  if (!app || !app->ui.volume_scale) {
    return;
  }
  GtkRange* range = GTK_RANGE(app->ui.volume_scale);
  gtk_range_set_value(range, std::clamp(gtk_range_get_value(range) + delta, 0.0, 100.0));
}

static void on_mute_toggled(GtkToggleButton* button, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return;
  }
  app->muted = gtk_toggle_button_get_active(button) == TRUE;
  apply_volume(app);
  update_volume_ui(app);
  set_status(app, app->muted ? "Audio muted" : "Audio unmuted");
}

static void toggle_mute(AppState* app) {
  if (!app || !app->ui.mute_btn) {
    return;
  }
  app->muted = !app->muted;
  update_volume_ui(app);
  apply_volume(app);
  set_status(app, app->muted ? "Audio muted" : "Audio unmuted");
}

static void on_play_pause_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return;
  }
  if (app->gui_close_pending.load(std::memory_order_acquire)) {
    set_status(app, "Finishing recording");
    return;
  }
  if (!app->gst.pipeline) {
    if (app->current_index < 0 && !app->play_order.empty()) {
      app->order_position = 0;
      play_index(app, app->play_order.front());
    } else {
      play_index(app, app->current_index);
    }
    return;
  }
  GstState state = GST_STATE_NULL;
  gst_element_get_state(app->gst.pipeline, &state, nullptr, 0);
  gst_element_set_state(app->gst.pipeline, state == GST_STATE_PLAYING ? GST_STATE_PAUSED : GST_STATE_PLAYING);
}

static void on_stop_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->gst.pipeline) {
    return;
  }
  if (!app->record_out.empty()) {
    set_status(app, "Close the player to finish the recording");
    return;
  }
  gst_element_set_state(app->gst.pipeline, GST_STATE_PAUSED);
  seek_to_seconds(app, 0.0);
  update_play_pause_ui(app, false);
  set_status(app, "Stopped");
}

static void on_previous_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (recording_playlist_locked(app)) {
    return;
  }
  double position = 0.0;
  if (query_position_seconds(app, &position) && position > 3.0) {
    seek_to_seconds(app, 0.0);
    return;
  }
  const int index = adjacent_playlist_index(app, -1);
  if (index >= 0) {
    play_index(app, index);
  }
}

static void on_next_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (recording_playlist_locked(app)) {
    return;
  }
  const int index = adjacent_playlist_index(app, 1);
  if (index >= 0) {
    play_index(app, index);
  } else {
    set_status(app, "End of playlist");
  }
}

static void on_back_clicked(GtkButton* /*button*/, gpointer user_data) {
  skip_seconds(static_cast<AppState*>(user_data), -10.0);
}

static void on_forward_clicked(GtkButton* /*button*/, gpointer user_data) {
  skip_seconds(static_cast<AppState*>(user_data), 10.0);
}

static int append_media(AppState* app, const std::vector<std::string>& inputs) {
  if (!app || inputs.empty()) {
    return -1;
  }
  if (!app->record_out.empty() && (app->recording_started || inputs.size() != 1)) {
    const char* message = "Recording accepts one input; playlist additions are disabled";
    g_printerr("%s\n", message);
    set_status(app, message);
    return -1;
  }
  int first_added = -1;
  for (const std::string& input : inputs) {
    std::string error;
    const std::string uri = media_uri_from_input(input, &error);
    if (uri.empty()) {
      g_printerr("Could not open %s: %s\n", input.c_str(), error.c_str());
      set_status(app, error.c_str());
      continue;
    }
    const int index = static_cast<int>(app->playlist.size());
    app->playlist.push_back(PlaylistItem{uri, media_title_from_uri(uri)});
    if (app->ui.playlist_store) {
      GtkTreeIter iter;
      gtk_list_store_append(app->ui.playlist_store, &iter);
      gtk_list_store_set(
          app->ui.playlist_store,
          &iter,
          kPlaylistTitleColumn,
          app->playlist.back().title.c_str(),
          kPlaylistUriColumn,
          uri.c_str(),
          kPlaylistWeightColumn,
          PANGO_WEIGHT_NORMAL,
          -1);
    }
    if (first_added < 0) {
      first_added = index;
    }
  }
  rebuild_play_order(app);
  if (first_added >= 0 && !app->gst.pipeline) {
    play_index(app, first_added);
  }
  return first_added;
}

static void style_dialog_button(GtkWidget* dialog, gint response_id, const char* icon_name);

static void on_open_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.window) {
    return;
  }
  GtkWidget* dialog = gtk_file_chooser_dialog_new(
      "Open Media",
      GTK_WINDOW(app->ui.window),
      GTK_FILE_CHOOSER_ACTION_OPEN,
      "_Cancel",
      GTK_RESPONSE_CANCEL,
      "_Open",
      GTK_RESPONSE_ACCEPT,
      nullptr);
  style_dialog_button(dialog, GTK_RESPONSE_CANCEL, "window-close");
  style_dialog_button(dialog, GTK_RESPONSE_ACCEPT, "document-open");
  gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(dialog), TRUE);
  GtkFileFilter* video_filter = gtk_file_filter_new();
  gtk_file_filter_set_name(video_filter, "Video files");
  for (const char* pattern : {"*.mp4", "*.m4v", "*.mkv", "*.mov", "*.avi", "*.ts", "*.webm"}) {
    gtk_file_filter_add_pattern(video_filter, pattern);
  }
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), video_filter);
  GtkFileFilter* all_filter = gtk_file_filter_new();
  gtk_file_filter_set_name(all_filter, "All files");
  gtk_file_filter_add_pattern(all_filter, "*");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dialog), all_filter);

  if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
    GSList* filenames = gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(dialog));
    std::vector<std::string> inputs;
    for (GSList* item = filenames; item; item = item->next) {
      inputs.emplace_back(static_cast<const char*>(item->data));
      g_free(item->data);
    }
    g_slist_free(filenames);
    append_media(app, inputs);
  }
  gtk_widget_destroy(dialog);
}

static void style_dialog_button(GtkWidget* dialog, gint response_id, const char* icon_name) {
  GtkWidget* button = gtk_dialog_get_widget_for_response(GTK_DIALOG(dialog), response_id);
  if (button && GTK_IS_BUTTON(button)) {
    set_button_icon(button, icon_name);
    gtk_button_set_always_show_image(GTK_BUTTON(button), TRUE);
  }
}

static void on_open_url_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.window) {
    return;
  }
  GtkWidget* dialog = gtk_dialog_new();
  gtk_window_set_title(GTK_WINDOW(dialog), "Open Network Stream");
  gtk_window_set_transient_for(GTK_WINDOW(dialog), GTK_WINDOW(app->ui.window));
  gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
  gtk_dialog_add_button(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL);
  gtk_dialog_add_button(GTK_DIALOG(dialog), "_Open", GTK_RESPONSE_ACCEPT);
  style_dialog_button(dialog, GTK_RESPONSE_CANCEL, "window-close");
  style_dialog_button(dialog, GTK_RESPONSE_ACCEPT, "document-open");
  gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
  gtk_window_set_default_size(GTK_WINDOW(dialog), 560, -1);

  GtkWidget* content = gtk_dialog_get_content_area(GTK_DIALOG(dialog));
  gtk_container_set_border_width(GTK_CONTAINER(content), 12);
  gtk_box_set_spacing(GTK_BOX(content), 8);
  GtkWidget* label = gtk_label_new("File path or network URL:");
  gtk_widget_set_halign(label, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(content), label, FALSE, FALSE, 0);
  GtkWidget* entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "https://, rtsp://, or /path/to/video.mp4");
  gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
  gtk_box_pack_start(GTK_BOX(content), entry, FALSE, FALSE, 0);
  gtk_widget_show_all(content);

  if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
    const gchar* text = gtk_entry_get_text(GTK_ENTRY(entry));
    append_media(app, {text ? text : ""});
  }
  gtk_widget_destroy(dialog);
}

static void on_playlist_row_activated(
    GtkTreeView* view,
    GtkTreePath* path,
    GtkTreeViewColumn* /*column*/,
    gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !path || recording_playlist_locked(app)) {
    return;
  }
  gint* indices = gtk_tree_path_get_indices(path);
  if (indices) {
    play_index(app, indices[0]);
  }
  (void)view;
}

static void on_remove_playlist_item(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.playlist_selection || recording_playlist_locked(app)) {
    return;
  }
  GtkTreeIter iter;
  if (!gtk_tree_selection_get_selected(app->ui.playlist_selection, nullptr, &iter)) {
    return;
  }
  GtkTreePath* path = gtk_tree_model_get_path(GTK_TREE_MODEL(app->ui.playlist_store), &iter);
  gint* indices = gtk_tree_path_get_indices(path);
  const int selected = indices ? indices[0] : -1;
  gtk_tree_path_free(path);
  if (selected < 0 || selected >= static_cast<int>(app->playlist.size())) {
    return;
  }

  const bool removed_current = selected == app->current_index;
  if (selected < app->current_index) {
    --app->current_index;
  }
  app->playlist.erase(app->playlist.begin() + selected);
  gtk_list_store_remove(app->ui.playlist_store, &iter);
  if (removed_current) {
    destroy_pipeline(app);
    app->current_index = -1;
  }
  rebuild_play_order(app);
  if (removed_current) {
    if (!app->playlist.empty()) {
      play_index(app, std::min(selected, static_cast<int>(app->playlist.size()) - 1));
    } else {
      app->current_uri.clear();
      update_window_title(app);
      set_status(app, "Playlist is empty");
    }
  } else {
    update_playlist_view(app);
  }
}

static void on_clear_playlist(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || recording_playlist_locked(app)) {
    return;
  }
  destroy_pipeline(app);
  app->playlist.clear();
  app->play_order.clear();
  app->current_index = -1;
  app->order_position = -1;
  app->current_uri.clear();
  if (app->ui.playlist_store) {
    gtk_list_store_clear(app->ui.playlist_store);
  }
  update_window_title(app);
  set_status(app, "Playlist cleared");
}

static void on_playlist_toggled(GtkToggleButton* button, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.playlist_panel) {
    return;
  }
  app->playlist_visible = gtk_toggle_button_get_active(button) == TRUE;
  if (app->playlist_visible) {
    gtk_widget_show(app->ui.playlist_panel);
  } else {
    gtk_widget_hide(app->ui.playlist_panel);
  }
}

static void on_shuffle_toggled(GtkToggleButton* button, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return;
  }
  if (recording_playlist_locked(app)) {
    gtk_toggle_button_set_active(button, app->shuffle ? TRUE : FALSE);
    return;
  }
  app->shuffle = gtk_toggle_button_get_active(button) == TRUE;
  rebuild_play_order(app);
  set_status(app, app->shuffle ? "Shuffle enabled" : "Shuffle disabled");
}

static void on_repeat_changed(GtkComboBox* combo, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app) {
    return;
  }
  if (recording_playlist_locked(app)) {
    gtk_combo_box_set_active(combo, static_cast<int>(app->repeat_mode));
    return;
  }
  app->repeat_mode = static_cast<RepeatMode>(std::clamp(gtk_combo_box_get_active(combo), 0, 2));
}

static void cycle_repeat_mode(AppState* app) {
  if (!app || !app->ui.repeat_combo || recording_playlist_locked(app)) {
    return;
  }
  const int next = (static_cast<int>(app->repeat_mode) + 1) % 3;
  gtk_combo_box_set_active(GTK_COMBO_BOX(app->ui.repeat_combo), next);
  const char* labels[] = {"Repeat disabled", "Repeating current media", "Repeating playlist"};
  set_status(app, labels[next]);
}

static void on_rate_changed(GtkComboBox* combo, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || app->updating_rate) {
    return;
  }
  const int index = gtk_combo_box_get_active(combo);
  if (index >= 0 && index < static_cast<int>(kPlaybackRates.size())) {
    set_playback_rate(app, kPlaybackRates[index]);
  }
}

static void toggle_fullscreen(AppState* app) {
  if (!app || !app->ui.window) {
    return;
  }
  if (app->fullscreen) {
    gtk_window_unfullscreen(GTK_WINDOW(app->ui.window));
  } else {
    gtk_window_fullscreen(GTK_WINDOW(app->ui.window));
  }
}

static void on_fullscreen_clicked(GtkButton* /*button*/, gpointer user_data) {
  toggle_fullscreen(static_cast<AppState*>(user_data));
}

static gboolean on_window_state_changed(GtkWidget* /*widget*/, GdkEventWindowState* event, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !event) {
    return FALSE;
  }
  app->fullscreen = (event->new_window_state & GDK_WINDOW_STATE_FULLSCREEN) != 0;
  update_fullscreen_ui(app);
  return FALSE;
}

static gboolean on_video_button_press(GtkWidget* widget, GdkEventButton* event, gpointer user_data) {
  if (widget) {
    gtk_widget_grab_focus(widget);
  }
  if (event && event->type == GDK_2BUTTON_PRESS && event->button == 1) {
    toggle_fullscreen(static_cast<AppState*>(user_data));
    return TRUE;
  }
  return FALSE;
}

static std::string pad_caps_description(GstElement* element, const char* pad_name) {
  if (!element) {
    return "Unavailable";
  }
  GstPad* pad = gst_element_get_static_pad(element, pad_name);
  if (!pad) {
    return "Unavailable";
  }
  GstCaps* caps = gst_pad_get_current_caps(pad);
  gst_object_unref(pad);
  if (!caps) {
    return "Negotiating";
  }
  gchar* text = gst_caps_to_string(caps);
  gst_caps_unref(caps);
  std::string result = text ? text : "Unknown";
  g_free(text);
  return result;
}

static void on_media_info_clicked(GtkButton* /*button*/, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !app->ui.window) {
    return;
  }
  std::ostringstream details;
  if (app->current_index < 0) {
    details << "No media is loaded.";
  } else {
    details << "Title: " << app->playlist[app->current_index].title << "\n\n";
    details << "Location: " << app->current_uri << "\n\n";
    details << "Playlist: " << (app->current_index + 1) << " of " << app->playlist.size() << "\n";
    details << "Duration: " << (app->duration_ns == GST_CLOCK_TIME_NONE ? "--:--" : format_time_ns(app->duration_ns))
            << "\n";
    details << "Playback speed: " << app->playback_rate << "x\n\n";
    details << "Video: " << pad_caps_description(app->gst.video_queue, "sink") << "\n\n";
    details << "Audio: " << pad_caps_description(app->gst.audio_queue, "sink");
  }
  GtkWidget* dialog = gtk_message_dialog_new(
      GTK_WINDOW(app->ui.window), GTK_DIALOG_MODAL, GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE, "Media Information");
  gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", details.str().c_str());
  gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CLOSE);
  style_dialog_button(dialog, GTK_RESPONSE_CLOSE, "window-close");
  gtk_window_set_default_size(GTK_WINDOW(dialog), 640, -1);
  gtk_dialog_run(GTK_DIALOG(dialog));
  gtk_widget_destroy(dialog);
}

static gboolean on_key_press(GtkWidget* /*widget*/, GdkEventKey* event, gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !event || (event->state & (GDK_MOD1_MASK | GDK_SUPER_MASK))) {
    return FALSE;
  }
  const bool control = (event->state & GDK_CONTROL_MASK) != 0;
  const bool shift = (event->state & GDK_SHIFT_MASK) != 0;
  const guint key = gdk_keyval_to_lower(event->keyval);
  if (control) {
    switch (key) {
      case GDK_KEY_o:
        on_open_clicked(nullptr, app);
        return TRUE;
      case GDK_KEY_l:
        on_open_url_clicked(nullptr, app);
        return TRUE;
      case GDK_KEY_i:
        on_media_info_clicked(nullptr, app);
        return TRUE;
      case GDK_KEY_q:
        request_window_close(app);
        return TRUE;
      case GDK_KEY_Delete:
        on_clear_playlist(nullptr, app);
        return TRUE;
      default:
        return FALSE;
    }
  }

  if (gtk_widget_is_focus(app->ui.playlist_view) && (key == GDK_KEY_Up || key == GDK_KEY_Down)) {
    // Preserve ordinary row navigation in the playlist. Volume shortcuts apply
    // everywhere else in the window.
    return FALSE;
  }

  switch (key) {
    case GDK_KEY_space:
      on_play_pause_clicked(nullptr, app);
      break;
    case GDK_KEY_Left:
      skip_seconds(app, shift ? -30.0 : -5.0);
      break;
    case GDK_KEY_Right:
      skip_seconds(app, shift ? 30.0 : 5.0);
      break;
    case GDK_KEY_Up:
      change_volume(app, 5.0);
      break;
    case GDK_KEY_Down:
      change_volume(app, -5.0);
      break;
    case GDK_KEY_f:
    case GDK_KEY_F11:
      toggle_fullscreen(app);
      break;
    case GDK_KEY_Escape:
      if (app->fullscreen) {
        toggle_fullscreen(app);
      } else {
        return FALSE;
      }
      break;
    case GDK_KEY_m:
      toggle_mute(app);
      break;
    case GDK_KEY_n:
      on_next_clicked(nullptr, app);
      break;
    case GDK_KEY_p:
      on_previous_clicked(nullptr, app);
      break;
    case GDK_KEY_s:
      on_stop_clicked(nullptr, app);
      break;
    case GDK_KEY_Delete:
      on_remove_playlist_item(nullptr, app);
      break;
    case GDK_KEY_Return:
      return FALSE;
    case GDK_KEY_r:
      cycle_repeat_mode(app);
      break;
    case GDK_KEY_i:
      on_media_info_clicked(nullptr, app);
      break;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
      adjust_playback_rate(app, 1);
      break;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
      adjust_playback_rate(app, -1);
      break;
    default:
      return FALSE;
  }
  return TRUE;
}

static void on_drag_data_received(
    GtkWidget* /*widget*/,
    GdkDragContext* /*context*/,
    gint /*x*/,
    gint /*y*/,
    GtkSelectionData* data,
    guint /*info*/,
    guint /*time*/,
    gpointer user_data) {
  AppState* app = static_cast<AppState*>(user_data);
  if (!app || !data) {
    return;
  }
  gchar** uris = gtk_selection_data_get_uris(data);
  if (!uris) {
    return;
  }
  std::vector<std::string> inputs;
  for (gchar** uri = uris; *uri; ++uri) {
    inputs.emplace_back(*uri);
  }
  g_strfreev(uris);
  append_media(app, inputs);
}

static GtkWidget* make_action_button(
    AppState* app,
    const char* label,
    const char* icon_name,
    const char* tooltip,
    GCallback callback,
    bool toggle = false) {
  GtkWidget* button = toggle ? gtk_toggle_button_new() : gtk_button_new();
  if (label) {
    gtk_button_set_label(GTK_BUTTON(button), label);
  }
  set_button_icon(button, icon_name);
  gtk_button_set_always_show_image(GTK_BUTTON(button), label != nullptr);
  gtk_widget_set_tooltip_text(button, tooltip);
  g_signal_connect(button, toggle ? "toggled" : "clicked", callback, app);
  return button;
}

static void pack_toolbar_button(GtkWidget* toolbar, GtkWidget* button) {
  gtk_box_pack_start(GTK_BOX(toolbar), button, FALSE, FALSE, 0);
}

static void build_ui(AppState* app) {
  app->ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(app->ui.window), "HStream Video Player");
  gtk_window_set_default_size(GTK_WINDOW(app->ui.window), 1280, 720);
  g_signal_connect(app->ui.window, "delete-event", G_CALLBACK(on_window_delete), app);
  g_signal_connect(app->ui.window, "destroy", G_CALLBACK(on_window_destroy), app);
  g_signal_connect(app->ui.window, "key-press-event", G_CALLBACK(on_key_press), app);
  g_signal_connect(app->ui.window, "window-state-event", G_CALLBACK(on_window_state_changed), app);

  const GtkTargetEntry targets[] = {{const_cast<gchar*>("text/uri-list"), 0, 0}};
  gtk_drag_dest_set(app->ui.window, GTK_DEST_DEFAULT_ALL, targets, 1, GDK_ACTION_COPY);
  g_signal_connect(app->ui.window, "drag-data-received", G_CALLBACK(on_drag_data_received), app);

  GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(app->ui.window), root);

  GtkWidget* toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_container_set_border_width(GTK_CONTAINER(toolbar), 5);
  gtk_box_pack_start(GTK_BOX(root), toolbar, FALSE, FALSE, 0);

  app->ui.open_btn =
      make_action_button(app, "Open", "document-open", "Open media files (Ctrl+O)", G_CALLBACK(on_open_clicked));
  pack_toolbar_button(toolbar, app->ui.open_btn);
  pack_toolbar_button(
      toolbar,
      make_action_button(
          app, "URL", "insert-link", "Open a path or network stream (Ctrl+L)", G_CALLBACK(on_open_url_clicked)));
  pack_toolbar_button(
      toolbar,
      make_action_button(app, nullptr, "media-skip-backward", "Previous (P)", G_CALLBACK(on_previous_clicked)));
  app->ui.play_pause_btn =
      make_action_button(app, "Play", "media-playback-start", "Play (Space)", G_CALLBACK(on_play_pause_clicked));
  pack_toolbar_button(toolbar, app->ui.play_pause_btn);
  app->ui.stop_btn = make_action_button(app, "Stop", "media-playback-stop", "Stop (S)", G_CALLBACK(on_stop_clicked));
  pack_toolbar_button(toolbar, app->ui.stop_btn);
  pack_toolbar_button(
      toolbar, make_action_button(app, nullptr, "media-skip-forward", "Next (N)", G_CALLBACK(on_next_clicked)));
  pack_toolbar_button(
      toolbar,
      make_action_button(app, nullptr, "media-seek-backward", "Back 10 seconds (Left)", G_CALLBACK(on_back_clicked)));
  pack_toolbar_button(
      toolbar,
      make_action_button(
          app, nullptr, "media-seek-forward", "Forward 10 seconds (Right)", G_CALLBACK(on_forward_clicked)));
  app->ui.playlist_btn = make_action_button(
      app, "Playlist", "view-list", "Show or hide the playlist", G_CALLBACK(on_playlist_toggled), true);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(app->ui.playlist_btn), TRUE);
  pack_toolbar_button(toolbar, app->ui.playlist_btn);
  app->ui.fullscreen_btn =
      make_action_button(app, nullptr, "view-fullscreen", "Fullscreen (F or F11)", G_CALLBACK(on_fullscreen_clicked));
  pack_toolbar_button(toolbar, app->ui.fullscreen_btn);
  pack_toolbar_button(
      toolbar,
      make_action_button(
          app, nullptr, "dialog-information", "Media information (I)", G_CALLBACK(on_media_info_clicked)));

  GtkWidget* paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_box_pack_start(GTK_BOX(root), paned, TRUE, TRUE, 0);

  app->ui.video_area = gtk_drawing_area_new();
  gtk_widget_set_hexpand(app->ui.video_area, TRUE);
  gtk_widget_set_vexpand(app->ui.video_area, TRUE);
  gtk_widget_set_app_paintable(app->ui.video_area, TRUE);
  gtk_widget_set_can_focus(app->ui.video_area, TRUE);
  gtk_widget_add_events(app->ui.video_area, GDK_BUTTON_PRESS_MASK);
  g_signal_connect(app->ui.video_area, "realize", G_CALLBACK(on_video_area_realize), app);
  g_signal_connect(app->ui.video_area, "size-allocate", G_CALLBACK(on_video_area_size_allocate), app);
  g_signal_connect(app->ui.video_area, "draw", G_CALLBACK(on_video_area_draw), app);
  g_signal_connect(app->ui.video_area, "button-press-event", G_CALLBACK(on_video_button_press), app);
  gtk_paned_pack1(GTK_PANED(paned), app->ui.video_area, TRUE, FALSE);

  app->ui.playlist_panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  gtk_container_set_border_width(GTK_CONTAINER(app->ui.playlist_panel), 5);
  gtk_widget_set_size_request(app->ui.playlist_panel, 250, -1);
  GtkWidget* playlist_scroller = gtk_scrolled_window_new(nullptr, nullptr);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(playlist_scroller), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
  gtk_box_pack_start(GTK_BOX(app->ui.playlist_panel), playlist_scroller, TRUE, TRUE, 0);

  app->ui.playlist_store = gtk_list_store_new(kPlaylistColumnCount, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_INT);
  app->ui.playlist_view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(app->ui.playlist_store));
  g_object_unref(app->ui.playlist_store);
  gtk_tree_view_set_headers_visible(GTK_TREE_VIEW(app->ui.playlist_view), FALSE);
  gtk_tree_view_set_enable_search(GTK_TREE_VIEW(app->ui.playlist_view), FALSE);
  gtk_tree_view_set_tooltip_column(GTK_TREE_VIEW(app->ui.playlist_view), kPlaylistUriColumn);
  GtkCellRenderer* title_renderer = gtk_cell_renderer_text_new();
  g_object_set(title_renderer, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, nullptr);
  GtkTreeViewColumn* title_column = gtk_tree_view_column_new();
  gtk_tree_view_column_pack_start(title_column, title_renderer, TRUE);
  gtk_tree_view_column_add_attribute(title_column, title_renderer, "text", kPlaylistTitleColumn);
  gtk_tree_view_column_add_attribute(title_column, title_renderer, "weight", kPlaylistWeightColumn);
  gtk_tree_view_append_column(GTK_TREE_VIEW(app->ui.playlist_view), title_column);
  app->ui.playlist_selection = gtk_tree_view_get_selection(GTK_TREE_VIEW(app->ui.playlist_view));
  gtk_tree_selection_set_mode(app->ui.playlist_selection, GTK_SELECTION_SINGLE);
  g_signal_connect(app->ui.playlist_view, "row-activated", G_CALLBACK(on_playlist_row_activated), app);
  g_signal_connect(app->ui.playlist_view, "key-press-event", G_CALLBACK(on_key_press), app);
  gtk_container_add(GTK_CONTAINER(playlist_scroller), app->ui.playlist_view);

  GtkWidget* playlist_actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_box_pack_start(GTK_BOX(app->ui.playlist_panel), playlist_actions, FALSE, FALSE, 0);
  pack_toolbar_button(
      playlist_actions,
      make_action_button(
          app, "Remove", "list-remove", "Remove the selected item", G_CALLBACK(on_remove_playlist_item)));
  pack_toolbar_button(
      playlist_actions,
      make_action_button(app, "Clear", "edit-clear", "Clear the playlist", G_CALLBACK(on_clear_playlist)));
  gtk_paned_pack2(GTK_PANED(paned), app->ui.playlist_panel, FALSE, FALSE);
  gtk_paned_set_position(GTK_PANED(paned), 990);

  GtkWidget* seek_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_container_set_border_width(GTK_CONTAINER(seek_controls), 5);
  gtk_box_pack_start(GTK_BOX(root), seek_controls, FALSE, FALSE, 0);
  app->ui.seek_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 1.0, 0.1);
  gtk_scale_set_draw_value(GTK_SCALE(app->ui.seek_scale), FALSE);
  gtk_widget_set_hexpand(app->ui.seek_scale, TRUE);
  gtk_widget_add_events(app->ui.seek_scale, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_SCROLL_MASK);
  g_signal_connect(app->ui.seek_scale, "button-press-event", G_CALLBACK(on_seek_button_press), app);
  g_signal_connect(app->ui.seek_scale, "button-release-event", G_CALLBACK(on_seek_button_release), app);
  g_signal_connect(app->ui.seek_scale, "value-changed", G_CALLBACK(on_seek_value_changed), app);
  hm::video_player::install_value_control_wheel_guard(app->ui.seek_scale);
  gtk_box_pack_start(GTK_BOX(seek_controls), app->ui.seek_scale, TRUE, TRUE, 0);
  app->ui.time_label = gtk_label_new("--:-- / --:--");
  gtk_box_pack_start(GTK_BOX(seek_controls), app->ui.time_label, FALSE, FALSE, 0);

  GtkWidget* playback_controls = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
  gtk_container_set_border_width(GTK_CONTAINER(playback_controls), 5);
  gtk_box_pack_start(GTK_BOX(root), playback_controls, FALSE, FALSE, 0);
  GtkWidget* speed_label = gtk_label_new("Speed");
  gtk_box_pack_start(GTK_BOX(playback_controls), speed_label, FALSE, FALSE, 0);
  app->ui.rate_combo = gtk_combo_box_text_new();
  for (double rate : kPlaybackRates) {
    gchar* text = g_strdup_printf("%gx", rate);
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->ui.rate_combo), text);
    g_free(text);
  }
  gtk_combo_box_set_active(GTK_COMBO_BOX(app->ui.rate_combo), kNormalPlaybackRateIndex);
  g_signal_connect(app->ui.rate_combo, "changed", G_CALLBACK(on_rate_changed), app);
  hm::video_player::install_value_control_wheel_guard(app->ui.rate_combo);
  gtk_box_pack_start(GTK_BOX(playback_controls), app->ui.rate_combo, FALSE, FALSE, 0);

  GtkWidget* repeat_label = gtk_label_new("Repeat");
  gtk_box_pack_start(GTK_BOX(playback_controls), repeat_label, FALSE, FALSE, 0);
  app->ui.repeat_combo = gtk_combo_box_text_new();
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->ui.repeat_combo), "Off");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->ui.repeat_combo), "One");
  gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(app->ui.repeat_combo), "All");
  gtk_combo_box_set_active(GTK_COMBO_BOX(app->ui.repeat_combo), 0);
  g_signal_connect(app->ui.repeat_combo, "changed", G_CALLBACK(on_repeat_changed), app);
  hm::video_player::install_value_control_wheel_guard(app->ui.repeat_combo);
  gtk_box_pack_start(GTK_BOX(playback_controls), app->ui.repeat_combo, FALSE, FALSE, 0);

  app->ui.shuffle_btn = make_action_button(
      app, "Shuffle", "media-playlist-shuffle", "Shuffle playlist order", G_CALLBACK(on_shuffle_toggled), true);
  gtk_box_pack_start(GTK_BOX(playback_controls), app->ui.shuffle_btn, FALSE, FALSE, 0);
  app->ui.mute_btn =
      make_action_button(app, "Mute", "audio-volume-high", "Mute (M)", G_CALLBACK(on_mute_toggled), true);
  gtk_box_pack_end(GTK_BOX(playback_controls), app->ui.mute_btn, FALSE, FALSE, 0);
  app->ui.volume_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, 100.0, 1.0);
  gtk_widget_set_size_request(app->ui.volume_scale, 150, -1);
  gtk_range_set_value(GTK_RANGE(app->ui.volume_scale), 100.0);
  gtk_scale_set_draw_value(GTK_SCALE(app->ui.volume_scale), FALSE);
  g_signal_connect(app->ui.volume_scale, "value-changed", G_CALLBACK(on_volume_changed), app);
  hm::video_player::install_value_control_wheel_guard(app->ui.volume_scale);
  gtk_box_pack_end(GTK_BOX(playback_controls), app->ui.volume_scale, FALSE, FALSE, 0);

  app->ui.status_label = gtk_label_new("Open media to start");
  gtk_widget_set_halign(app->ui.status_label, GTK_ALIGN_START);
  gtk_widget_set_margin_start(app->ui.status_label, 7);
  gtk_widget_set_margin_end(app->ui.status_label, 7);
  gtk_widget_set_margin_bottom(app->ui.status_label, 5);
  gtk_label_set_ellipsize(GTK_LABEL(app->ui.status_label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_pack_start(GTK_BOX(root), app->ui.status_label, FALSE, FALSE, 0);

  gtk_widget_show_all(app->ui.window);
  gtk_widget_grab_focus(app->ui.playlist_view);
  update_volume_ui(app);
}

static void print_usage(const char* program) {
  g_print(
      "Usage: %s [--input <path|uri>]... [--record-out <file.mp4>] [--headless] [--time-limit <sec>] [media...]\n"
      "\n"
      "Playback: multiple inputs form a playlist. --record-out accepts one input.\n"
      "Keyboard: Space play/pause; arrows seek/volume; N/P next/previous; M mute;\n"
      "          F fullscreen; R repeat; +/- speed; I media information.\n"
      "GUI playback uses NVIDIA hardware decode and an embedded X11 video sink.\n"
      "--record-out adds an H.264 MP4 recording branch; ordinary playback does not encode.\n",
      program);
}

static bool parse_time_limit(const std::string& value, int* seconds) {
  if (!seconds || value.empty()) {
    return false;
  }
  char* end = nullptr;
  const long parsed = std::strtol(value.c_str(), &end, 10);
  if (!end || *end != '\0' || parsed < 0 || parsed > 86400) {
    return false;
  }
  *seconds = static_cast<int>(parsed);
  return true;
}

} // namespace

int main(int argc, char** argv) {
  XInitThreads();
  if (g_getenv("DISPLAY") && !g_getenv("GDK_BACKEND")) {
    g_setenv("GDK_BACKEND", "x11", FALSE);
    g_setenv("GST_GL_WINDOW", "x11", FALSE);
  }
  ensure_deepstream_env();
  gst_init(&argc, &argv);

  AppState app;
  std::vector<std::string> inputs;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == "--help" || argument == "-h") {
      print_usage(argv[0]);
      return 0;
    }
    if (argument == "--headless") {
      app.headless = true;
      continue;
    }
    if (argument == "--input" && i + 1 < argc) {
      inputs.emplace_back(argv[++i]);
      continue;
    }
    if (argument.rfind("--input=", 0) == 0) {
      inputs.emplace_back(argument.substr(8));
      continue;
    }
    if (argument == "--record-out" && i + 1 < argc) {
      app.record_out = argv[++i];
      continue;
    }
    if (argument.rfind("--record-out=", 0) == 0) {
      app.record_out = argument.substr(13);
      continue;
    }
    if (argument == "--time-limit" && i + 1 < argc) {
      if (!parse_time_limit(argv[++i], &app.time_limit_sec)) {
        g_printerr("Invalid --time-limit value.\n");
        return 2;
      }
      continue;
    }
    if (argument.rfind("--time-limit=", 0) == 0) {
      if (!parse_time_limit(argument.substr(13), &app.time_limit_sec)) {
        g_printerr("Invalid --time-limit value.\n");
        return 2;
      }
      continue;
    }
    if (!argument.empty() && argument[0] != '-') {
      inputs.emplace_back(argument);
    }
  }

  if (!gst_element_factory_find("nvurisrcbin")) {
    g_printerr("DeepStream nvurisrcbin is unavailable. Check the DeepStream/GStreamer installation.\n");
    return 2;
  }
  const char* display_sink_factory = use_xvideo_display(true) ? "xvimagesink" : "nv3dsink";
  if (!app.headless && !gst_element_factory_find(display_sink_factory)) {
    g_printerr("The required display sink (%s) is unavailable.\n", display_sink_factory);
    return 2;
  }
  if (!app.record_out.empty() && !gst_element_factory_find("nvv4l2h264enc")) {
    g_printerr("Recording requires the NVIDIA H.264 encoder (nvv4l2h264enc).\n");
    return 2;
  }
  if (!app.record_out.empty() && inputs.size() != 1) {
    g_printerr("--record-out requires exactly one input.\n");
    return 2;
  }
  if (app.headless && inputs.empty()) {
    g_printerr("--headless requires --input <path|uri>.\n");
    return 2;
  }

  if (app.headless) {
    app.main_loop = g_main_loop_new(nullptr, FALSE);
    if (append_media(&app, inputs) < 0 || !app.gst.pipeline) {
      destroy_pipeline(&app);
      g_main_loop_unref(app.main_loop);
      return 1;
    }
    if (app.time_limit_sec > 0) {
      app.limit_timer_id = g_timeout_add_seconds(app.time_limit_sec, headless_timeout_cb, &app);
    }
    GMainLoop* loop = app.main_loop;
    g_main_loop_run(loop);
    if (app.limit_timer_id != 0) {
      g_source_remove(app.limit_timer_id);
    }
    destroy_pipeline(&app);
    app.main_loop = nullptr;
    g_main_loop_unref(loop);
    return app.pipeline_error ? 1 : 0;
  }

  if (!gtk_init_check(&argc, &argv)) {
    g_printerr("GTK initialization failed (no display?). Try --headless.\n");
    return 2;
  }
  if (!GDK_IS_X11_DISPLAY(gdk_display_get_default())) {
    g_printerr("Embedded playback requires the GTK X11 backend. Set GDK_BACKEND=x11.\n");
    return 2;
  }

  build_ui(&app);
  app.ui_timer_id = g_timeout_add(200, ui_update_cb, &app);
  if (!inputs.empty()) {
    append_media(&app, inputs);
  }
  if (app.time_limit_sec > 0) {
    app.limit_timer_id = g_timeout_add_seconds(app.time_limit_sec, gui_timeout_cb, &app);
  }
  gtk_main();
  return app.pipeline_error ? 1 : 0;
}
