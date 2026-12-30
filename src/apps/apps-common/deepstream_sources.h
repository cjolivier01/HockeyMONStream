/*
 * SPDX-FileCopyrightText: Copyright (c) 2018-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Changed by HockeyMONStream from the file NVIDIA published as
 * src/apps/common/includes/deepstream_sources.h
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#pragma once

#include <gst/gst.h>
#include <sys/time.h>

#include "deepstream_config.h"
#include "deepstream_dewarper.h"
#include "hstream/src/libs/common/CompressedQueues.h"

#include <optional>
#include <string>

typedef enum {
  NV_DS_SOURCE_CAMERA_V4L2 = 1,
  NV_DS_SOURCE_URI,
  NV_DS_SOURCE_URI_MULTIPLE,
  NV_DS_SOURCE_RTSP,
  NV_DS_SOURCE_CAMERA_CSI,
  NV_DS_SOURCE_AUDIO_WAV,
  NV_DS_SOURCE_AUDIO_URI,
  NV_DS_SOURCE_ALSA_SRC,
  NV_DS_SOURCE_IPC,
} NvDsSourceType;

typedef struct NvDsSourceConfig {
  NvDsSourceType type;
  gboolean enable;
  gboolean loop;
  /** When set, the source will play each URI in sequence, switching on EOS.
   * Format: semicolon-separated URI list (e.g. "file:///a.mp4;file:///b.mp4").
   * Prefer configuring via YAML `uri-list:` (sequence), which is normalized into this string. */
  gchar* uri_list;
  /** If true, wrap to the first entry after the last URI completes (no pipeline EOS). */
  gboolean uri_list_loop;
  gboolean live_source;
  gboolean intra_decode_enable;
  gboolean low_latency_mode;
  guint smart_record;
  gint camera_width;
  gint camera_height;
  gint stitch_input_width;
  gint stitch_input_height;
  guint stitch_converter_buffers;
  guint64 frame_clock_tick_ns;
  gint frame_decimation; // Derived native frames per delivered frame of a mixed-rate playlist.
  gint camera_fps_n;
  gint camera_fps_d;
  gint camera_csi_sensor_id;
  gint camera_i2c_bus;
  gint camera_wbmode;
  gint camera_num_buffers;
  gfloat camera_saturation;
  gfloat camera_exposure_compensation;
  gint flip_method;
  gint camera_input_flip;
  gchar* exposure_time_range;
  gchar* gain_range;
  gboolean camera_auto_focus;
  gint camera_v4l2_dev_node;
  gchar* config_file;
  gchar* uri;
  gchar* start_rec_dir_path;
  gchar* start_rec_file_prefix;
  gint latency;
  guint smart_rec_cache_size;
  guint smart_rec_container;
  guint smart_rec_def_duration;
  guint smart_rec_duration;
  guint smart_rec_start_time;
  guint smart_rec_interval;
  guint num_sources;
  guint gpu_id;
  guint camera_id;
  guint source_id;
  guint select_rtp_protocol;
  guint num_decode_surfaces;
  guint num_extra_surfaces;
  guint nvbuf_memory_type;
  guint cuda_memory_type;
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  /* copy-hw as VIC applicable only for Jetson */
  guint nvvideoconvert_copy_hw;
#endif
  NvDsDewarperConfig dewarper_config;
  guint drop_frame_interval;
  gboolean extract_sei_type5_data;
  gint rtsp_reconnect_interval_sec;
  guint rtsp_reconnect_attempts;
  gboolean rtsp_reconnect_attempt_exceeded;
  guint udp_buffer_size;
  /** Desired input audio rate to nvinferaudio from PGIE config;
   * This config shall be copied over from NvDsGieConfig
   * at create_multi_source_bin()*/
  guint input_audio_rate;
  /** ALSA device, as defined in an asound configuration file */
  gchar* alsa_device;
  /** Video format to be applied at nvvideoconvert source pad. */
  gchar* video_format;
  gchar* media_type;
  hm::gst::ReadAhead read_ahead{};
} NvDsSourceConfig;

typedef struct NvDsSrcParentBin NvDsSrcParentBin;

typedef struct {
  GstElement* bin;
  GstElement* src_elem;
  GstElement* src_parser;
  GstElement* src_decoder;
  GstElement* cap_filter;
  GstElement* cap_filter1;
  GstElement* depay;
  GstElement* parser;
  GstElement* enc_que;
  GstElement* dec_que;
  GstElement* decodebin;
  GstElement* enc_filter;
  GstElement* encbin_que;
  GstElement* tee;
  GstElement* camera_input_flip;
  GstElement* tee_rtsp_pre_decode;
  GstElement* tee_rtsp_post_decode;
  GstElement* fakesink_queue;
  GstElement* fakesink;
  GstElement* nvvidconv;
  GstElement* audio_converter;
  GstElement* audio_resample;

  gboolean do_record;
  guint64 pre_event_rec;
  GMutex bin_lock;
  gboolean bin_lock_initialized;
  guint bin_id;
  gint rtsp_reconnect_interval_sec;
  gint rtsp_reconnect_attempts;
  gint num_rtsp_reconnects;
  gboolean have_eos;
  struct timeval last_buffer_time;
  struct timeval last_reconnect_time;
  gulong src_buffer_probe;
  gulong rtspsrc_monitor_probe;
  gpointer bbox_meta;
  GstBuffer* inbuf;
  gchar* location;
  gchar* file;
  gchar* direction;
  gint latency;
  guint udp_buffer_size;
  gboolean got_key_frame;
  gboolean eos_done;
  gboolean reset_done;
  gboolean live_source;
  gboolean reconfiguring;
  gboolean async_state_watch_running;
  NvDsDewarperBin dewarper_bin;
  gulong probe_id;
  guint64 accumulated_base;
  guint64 prev_accumulated_base;
  guint source_id;
  NvDsSourceConfig* config;
  NvDsSrcParentBin* parent_bin;
  gpointer recordCtx;
  GstElement* uri_audio_tee;
  gulong uri_audio_probe;
  guint uri_audio_link_count;
  gboolean uri_audio_has_pad;
  gboolean uri_audio_eos_seen;
  /** Keep a selected peer audio branch alive after camera exhaustion until its current chapter has drained. */
  gboolean uri_terminal_audio_drain_pending;
  /** Logical video end at permanent camera exhaustion; later peer audio belongs to unpairable video and is dropped. */
  guint64 uri_terminal_audio_cutoff;
  /** Logical end of the audio that has left the paired-video gate, or of the frontier it was clipped at. */
  guint64 uri_audio_gate_end;
  gboolean uri_list_video_eos_seen;
  gboolean uri_list_pads_complete;
  gboolean uri_list_boundary_handled;
  /** Guards URI playlist lifecycle fields when this source is not owned by a multi-source parent. */
  GMutex uri_playlist_mutex;
  gboolean uri_playlist_mutex_initialized;
  /** Serializes decodebin video/audio pad selection before either logical tee accepts a peer. */
  GMutex uri_decode_pad_selection_mutex;
  gboolean uri_decode_pad_selection_mutex_initialized;
  /** Optional playlist state (for file sources). */
  gchar** uri_list;
  guint num_uri_list;
  guint uri_list_index;
  /** First physical chapter selected during pre-preroll positioning. */
  guint uri_playlist_initial_uri_index;
  /** Exact duration of complete physical chapters skipped before decoding begins. */
  guint64 uri_playlist_initial_skipped_base_ns;
  /** Chapter-local keyframe seek applied before decoded-pad trimming begins. */
  guint64 uri_playlist_initial_seek_ns;
  /** Temporary decoded-pad blockers that follow the pads currently feeding the logical video/audio branches. */
  GstPad* uri_playlist_initial_seek_video_pad;
  gulong uri_playlist_initial_seek_video_probe;
  GstPad* uri_playlist_initial_seek_audio_pad;
  gulong uri_playlist_initial_seek_audio_probe;
  guint uri_switch_count;
  gboolean uri_switch_pending;
  /** The old chapter reader is NULL; wait for capture-pool destruction before replacing it. */
  gboolean uri_list_reader_retired;
  gint64 uri_list_retire_started_us;
  /**
   * Main-context work scheduled by decoder streaming threads must not outlive
   * the GstPipeline generation that scheduled it. These fields are accessed
   * with GLib atomic operations, not the playlist mutex: runtime seek
   * recreation deliberately clears that mutex after invalidating callbacks.
   */
  gint uri_playlist_callbacks_enabled;
  gint uri_playlist_callback_generation;
  gint uri_loop_seek_source_id;
  gint uri_switch_source_id;
  gint uri_terminal_audio_drain_source_id;
  /** Video frames admitted after initial positioning across every URI. Never resets at chapter boundaries. */
  guint64 uri_list_decimation_drops;
  guint64 uri_list_decoded_frame_count;
  /** Logical end timestamp of the latest decoded video buffer released by the exact-pair barrier. */
  guint64 uri_list_released_video_end;
  /** Latest committed sequence that reached this source's nvstreammux sink pad. G_MAXUINT64 means none. */
  guint64 uri_list_mux_delivered_sequence;
  /** Frames decoded only after a peer camera permanently ended; they are stopped before nvstreammux. */
  guint64 uri_list_terminal_dropped_frame_count;
  /** Frames consumed solely to reach the configured initial synchronization frontier, before sequence zero. */
  guint64 uri_list_initial_positioned_frame_count;
  /** Decode-time sequence currently waiting for the peer camera before either buffer can reach nvstreammux. */
  guint64 uri_list_frame_ready_sequence;
  gboolean uri_list_permanently_ended;
  /** Initial decoded-video trim, applied before sequence metadata and exact-pair admission begin. */
  guint64 uri_playlist_initial_video_offset_ns;
  /** Initial selected-audio trim, at its camera's effective source start so audio begins with pair zero. */
  guint64 uri_playlist_initial_audio_offset_ns;
  /** Raw logical PTS of the first retained video frame; retained video timestamps are rebased from this epoch. */
  guint64 uri_playlist_video_origin_ns;
  /** Raw logical PTS requested for selected audio; retained audio timestamps are rebased from this epoch. */
  guint64 uri_playlist_audio_origin_ns;
  /** URI playlist timestamp continuity state (nanoseconds). */
  guint64 uri_list_segment_stop;
  guint64 uri_list_last_pts;
  guint64 uri_list_last_duration;
} NvDsSrcBin;

struct NvDsSrcParentBin {
  GstElement* bin;
  GstElement* pre_mux_tee;
  GstElement* streammux;
  GstElement* nvmultiurisrcbin;
  GThread* reset_thread;
  GstElement* sub_pre_mux_tee[MAX_SOURCE_BINS];
  NvDsSrcBin sub_bins[MAX_SOURCE_BINS];
  guint num_bins;
  guint num_fr_on;
  gboolean live_source;
  /** Coordinates exact decoded-frame pairs across multi-camera URI playlist switches. */
  GMutex uri_playlist_barrier_mutex;
  GCond uri_playlist_barrier_cond;
  gboolean uri_playlist_barrier_initialized;
  guint64 uri_playlist_next_frame_sequence;
  guint64 uri_playlist_paired_video_end;
  /**
   * How many exact pairs this run delivers; zero means no bound. The barrier commits no pair at or past it and
   * parks each camera there, so neither a later pair nor audio past the last pair's end leaves the source.
   */
  guint64 uri_playlist_frame_limit;
  /** At least one enabled URI source uses the logical chapter timeline, including at position zero. */
  gboolean has_uri_playlist;
  gboolean uri_playlist_exact_pairing_enabled;
  /**
   * Whether this source bin built hstreamlosslessmux rather than DeepStream's
   * nvstreammux. Only our copy carries nvstreammux_p010_caps.patch, so this is
   * also the answer to whether the mux can pass 10-bit buffers downstream.
   */
  gboolean lossless_nvstreammux;
  gboolean uri_playlist_terminal;
  gboolean uri_playlist_barrier_failed;
  /** Cancels waits for committed frames to reach nvstreammux during failure/application teardown. */
  gboolean uri_playlist_delivery_aborted;
  /**
   * Reasons currently excluding deliberately parked time from the no-progress budget, as a set of
   * UriPlaylistWaitSuspendReason bits. Nonzero means the clock is stopped; it runs again only at zero. Guarded by the
   * barrier mutex. This is the whole suspension state on purpose — a separate "is paused" flag alongside it would be
   * one more field to remember to reset, and the two silently disagreeing turns the watchdog off for a whole run.
   */
  guint uri_playlist_wait_suspend_mask;
  /** Nested calibration owners, updated synchronously when their element messages are posted. */
  guint uri_playlist_calibration_depth;
  /** Nested operator selections, independent of calibration and native pause ownership. */
  guint uri_playlist_operator_selection_depth;
  gint64 uri_playlist_calibration_finished_us;
  gint64 uri_playlist_pause_started_us;
  gint64 uri_playlist_paused_us;
  gboolean uri_playlist_initial_offsets_configured;
  /** Block decoded buffers until every selected chapter has received its initial keyframe seek. */
  gboolean uri_playlist_initial_seek_pending;
  /** Largest chapter-local distance that must be decoded because accelerated seeking was rejected. */
  guint64 uri_playlist_initial_seek_fallback_ns;
  gulong nvstreammux_eosmonitor_probe;
};

/** Publish process pause before acknowledging a desktop SIGSTOP; clear only after SIGCONT's resume command. */
void set_uri_playlist_process_paused(gboolean paused);

/**
 * Independent reasons a run deliberately parks its decoders. The no-progress budget exists to catch a branch that
 * wedged, so it must not spend while nothing is supposed to be moving. Reasons are tracked separately because they
 * overlap: a pause/resume cycle issued in the middle of a stitching calibration must not resume a clock the
 * calibration still needs suspended.
 */
typedef enum {
  /** A native PAUSED transition, or an acknowledged desktop SIGSTOP. */
  URI_PLAYLIST_WAIT_SUSPEND_PIPELINE_PAUSE = 1 << 0,
  /** Stitching calibration, which parks the decoders for the whole solve and any review it blocks on. */
  URI_PLAYLIST_WAIT_SUSPEND_CALIBRATION = 1 << 1,
  /** An operator selection, such as scoreboard corners, that blocks downstream output. */
  URI_PLAYLIST_WAIT_SUSPEND_OPERATOR_SELECTION = 1 << 2,
} UriPlaylistWaitSuspendReason;

/** Count nested calibration phases under the barrier mutex and update their suspension reason. */
void update_uri_playlist_calibration_phase(NvDsSrcParentBin* parent, gboolean active);
/** Count nested operator selections under the barrier mutex and update their suspension reason. */
void update_uri_playlist_operator_selection_phase(NvDsSrcParentBin* parent, gboolean active);
/** Time since the last phase ended; zero while active, G_MAXINT64 if none began. Locks the barrier mutex internally. */
gint64 uri_playlist_calibration_idle_time_us(NvDsSrcParentBin* parent);
/** Suspend stall accounting before a native PAUSED transition; resume after PLAYING completes. */
void set_uri_playlist_waits_paused(NvDsSrcParentBin* parent, gboolean paused);
/** True while any reason holds the no-progress clock stopped. Read under the barrier mutex. */
static inline gboolean uri_playlist_waits_suspended(const NvDsSrcParentBin* parent) {
  return parent && parent->uri_playlist_wait_suspend_mask != 0 ? TRUE : FALSE;
}

/**
 * Configure coherent initial source positioning before the pipeline leaves NULL/READY. Unlike a flushing seek after
 * PAUSED preroll, this trim happens at decoded-pad admission, before sequence zero can be committed or audio exposed.
 */
gboolean configure_uri_playlist_initial_offsets(
    NvDsSrcParentBin* bin,
    guint64 left_video_offset_ns,
    guint64 right_video_offset_ns,
    guint audio_source_id,
    guint64 start_time_ns,
    std::string* error = nullptr);

/**
 * Bound an exact-pair URI playlist to its first `frames` pairs, before the pipeline leaves NULL/READY and before
 * any pair is committed. The source then delivers those pairs, with the audio up to the last pair's end, and
 * nothing after them: docs/gpu-backend-parity-design.md, "Which frames a bounded run holds". It does not end the
 * stream: the application retires the readers once uri_playlist_frame_limit_state() says the pairs are delivered.
 */
gboolean set_uri_playlist_frame_limit(NvDsSrcParentBin* bin, guint64 frames);

typedef enum {
  /** No bound was set. */
  URI_PLAYLIST_FRAMES_UNBOUNDED,
  /** Bounded, and the last pair has not reached nvstreammux yet. */
  URI_PLAYLIST_FRAMES_PENDING,
  /** The bound's last pair is committed, both of its frames are owned by nvstreammux and its audio has left. */
  URI_PLAYLIST_FRAMES_DELIVERED,
} UriPlaylistFrameLimitState;
/** The bound's state, and in `frames` the bound itself, which is zero where none was set. */
UriPlaylistFrameLimitState uri_playlist_frame_limit_state(NvDsSrcParentBin* bin, guint64* frames = nullptr);

/** Configure a non-paired URI playlist to begin at a logical timestamp before preroll. */
gboolean configure_uri_playlist_initial_position(NvDsSrcParentBin* bin, guint64 start_time_ns);
/** Gate replacement-pipeline decoded buffers until their chapter-local seeks have completed. */
gboolean arm_uri_playlist_initial_seeks(NvDsSrcParentBin* bin, gboolean hold_for_publication = FALSE);
/** Seek each selected physical chapter near its trim frontier before replacement-pipeline sequence admission. */
gboolean seek_uri_playlist_initial_positions(NvDsSrcParentBin* bin);
/** Return the largest chapter-local decoded-trimming fallback distance for the current initial seek. */
guint64 uri_playlist_initial_seek_fallback_ns(NvDsSrcParentBin* bin);
/** Cancel exact-pair waits and close every logical URI-playlist branch with synthetic EOS. */
void stop_uri_playlist_sources_gracefully(NvDsSrcParentBin* bin);

gboolean create_source_bin(NvDsSourceConfig* config, NvDsSrcBin* bin);
// Creates the normal URI decoder with HStream's decoder configuration callbacks.
// The source state and its config must outlive the element.
GstElement* make_uri_decode_element(NvDsSrcBin* bin);
gboolean create_audio_source_bin(NvDsSourceConfig* config, NvDsSrcBin* bin);
gboolean link_uri_source_audio_src(NvDsSrcBin* bin, GstElement* sinkelem);

/**
 * Initialize @ref NvDsSrcParentBin. It creates and adds source and
 * other elements needed for processing to the bin.
 * It also sets properties mentioned in the configuration file under
 * group @ref CONFIG_GROUP_SOURCE
 *
 * @param[in] num_sub_bins number of source elements.
 * @param[in] configs array of pointers of type @ref NvDsSourceConfig
 *            parsed from configuration file.
 * @param[in] bin pointer to @ref NvDsSrcParentBin to be filled.
 *
 * @return true if bin created successfully.
 */
gboolean create_multi_source_bin(guint num_sub_bins, NvDsSourceConfig* configs, NvDsSrcParentBin* bin);

// After the source hierarchy reaches NULL, drop its extra decoder and
// capture pool references before bringing up another generation.
void release_stopped_uri_playlist_decoders(NvDsSrcParentBin* parent);

/** Release playlist storage after callbacks are suspended and the graph reaches NULL. */
void release_uri_playlist_generation_state(NvDsSrcParentBin* bin);

/** Wake every URI-playlist frame waiter before an error/stop transitions the pipeline to NULL. */
void cancel_uri_playlist_frame_barrier(NvDsSrcParentBin* bin);

/**
 * Fence and remove URI-playlist callbacks owned by the current pipeline
 * generation. Must run on the owning GLib main context before an asynchronous
 * recreation worker is allowed to mutate the reused source-bin storage.
 */
void suspend_uri_playlist_main_context_callbacks(NvDsSrcParentBin* bin);

/**
 * Disable callback scheduling on a freshly created, still-NULL source bin.
 * This is safe on a reconstruction worker only before decoder streaming can
 * begin and fails if any callback source has already been attached.
 */
gboolean defer_uri_playlist_main_context_callbacks(NvDsSrcParentBin* bin);

/** Re-enable callback scheduling after the replacement AppCtx is published on its owning main context. */
void resume_uri_playlist_main_context_callbacks(NvDsSrcParentBin* bin);

/** Queue a delayed physical-boundary switch for the runtime recreation regression test. */
gboolean queue_uri_playlist_switch_callback_for_test(NvDsSrcParentBin* bin, guint source_id, guint delay_ms);

/** Exercise scheduler publication racing callback suspension; test-only. */
gboolean exercise_uri_playlist_schedule_suspend_race_for_test(NvDsSrcParentBin* bin, guint source_id, guint delay_ms);

/**
 * Commit one decoded URI-playlist frame only after the other camera reaches
 * the identical sequence. This wait has no frame-dropping wall-clock timeout;
 * permanent playlist exhaustion or explicit cancellation releases an
 * unpairable waiter with FALSE.
 *
 * Exposed for the lossless synchronization regression test. Production
 * callers enter through the decoded-video pad probe.
 */
gboolean wait_at_uri_playlist_frame_barrier(NvDsSrcBin* bin, guint64 sequence, GstClockTime logical_video_end);

/**
 * Initialize @ref NvDsSrcParentBin. It creates and adds nvmultiurisrcbin
 * needed for processing to the bin.
 * It also sets properties mentioned in the configuration file under
 * group @ref CONFIG_GROUP_SOURCE_LIST, @ref CONFIG_GROUP_SOURCE_ALL
 *
 * @param[in] num_sub_bins number of source elements.
 * @param[in] configs array of pointers of type @ref NvDsSourceConfig
 *            parsed from configuration file.
 * @param[in] bin pointer to @ref NvDsSrcParentBin to be filled.
 *
 * @return true if bin created successfully.
 */
gboolean create_nvmultiurisrcbin_bin(guint num_sub_bins, NvDsSourceConfig* configs, NvDsSrcParentBin* bin);

gboolean reset_source_pipeline(gpointer data);
gboolean set_source_to_playing(gpointer data);
gpointer reset_encodebin(gpointer data);
void destroy_smart_record_bin(gpointer data);

namespace hm {
std::optional<NvDsSourceType> source_type_from_string(const std::string& str);
std::string to_string(const NvDsSourceType& type);

} // namespace hm
