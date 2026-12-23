/*
 * SPDX-FileCopyrightText: Copyright (c) 2018-2024 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: LicenseRef-NvidiaProprietary
 *
 * NVIDIA CORPORATION, its affiliates and licensors retain all intellectual
 * property and proprietary rights in and to this material, related
 * documentation and any modifications thereto. Any use, reproduction,
 * disclosure or distribution of this material and related documentation
 * without an express license agreement from NVIDIA CORPORATION or
 * its affiliates is strictly prohibited.
 */

#include <glib-2.0/glib-object.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <cuda_runtime_api.h>
#include <gst/audio/audio.h>
#include <gst/pbutils/pbutils.h>
#include <gst/rtp/gstrtcpbuffer.h>
#include <gst/rtsp/gstrtsptransport.h>
#include <nvbufsurface.h>
#include "deepstream_common.h"
#include "deepstream_sources.h"
#include "hstream/src/apps/apps-common/DecoderPadLink.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"
#include "hstream/src/apps/apps-common/UriPlaylistCapturePoolDrain.h"
#include "hstream/src/apps/apps-common/UriPlaylistDiscovery.h"
#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/media/CameraDisplayCaps.h"
#include "hstream/src/libs/stitching/Synchronization.h"

#include "hstream/src/libs/camera/AutoFocus.h"
#include "hstream/src/libs/common/DecodedFrameSequenceMeta.h"
#include "hstream/src/libs/common/pipeline_utils.h"

#include "gst-nvdssr.h"
#include "gst-nvevent.h"
#include "nvdsgstutils.h"

#define SRC_CONFIG_KEY "src_config"
#define SOURCE_RESET_INTERVAL_SEC 60

GST_DEBUG_CATEGORY_EXTERN(NVDS_APP);
GST_DEBUG_CATEGORY_EXTERN(APP_CFG_PARSER_CAT);

GstClockTime hm::uri_playlist_internal::discover_uri_playlist_duration(
    const gchar* uri,
    GstClockTime* video_origin,
    bool* matroska_timestamps) {
  if (matroska_timestamps)
    *matroska_timestamps = false;
  if (video_origin)
    *video_origin = GST_CLOCK_TIME_NONE;
  struct CachedDuration {
    struct stat identity;
    GstClockTime duration;
    GstClockTime video_origin;
    bool matroska_timestamps;
  };
  static std::mutex cache_mutex;
  static std::map<std::string, CachedDuration> cache;
  const auto same_file = [](const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
        a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec &&
        a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
  };
  gchar* filename = g_filename_from_uri(uri, nullptr, nullptr);
  struct stat before{};
  const bool cacheable = filename && stat(filename, &before) == 0 && S_ISREG(before.st_mode);
  if (cacheable) {
    std::lock_guard<std::mutex> lock(cache_mutex);
    const auto found = cache.find(uri);
    if (found != cache.end() && same_file(before, found->second.identity)) {
      g_free(filename);
      if (video_origin)
        *video_origin = found->second.video_origin;
      if (matroska_timestamps)
        *matroska_timestamps = found->second.matroska_timestamps;
      return found->second.duration;
    }
  }
  GstClockTime duration = GST_CLOCK_TIME_NONE, origin = GST_CLOCK_TIME_NONE;
  bool matroska = false;
  // Use the same video-track chapter clock as synchronization and AMD. Audio
  // tails must not change which chapter or camera frame a source start selects.
  bool discover_container = !cacheable;
  if (cacheable) {
    auto video = hm::stitching::CameraRecordingWindowAt({filename}, 0, std::numeric_limits<double>::max());
    if (video.ok() && video->duration_seconds < double(G_MAXINT64) / GST_SECOND) {
      duration = std::llround(video->duration_seconds * GST_SECOND);
      const double first = video->chapters.front().timestamp_origin_seconds;
      if (first >= 0 && first < double(G_MAXINT64) / GST_SECOND)
        origin = std::llround(first * GST_SECOND);
      matroska = video->chapters.front().matroska_timestamps;
    } else
      discover_container = absl::IsNotFound(video.status()); // Audio-only source.
  }
  if (discover_container) {
    // Discoverer may initialize decoders just to obtain the container duration.
    // Do this once per unchanged chapter, rather than again on every seek.
    GError* error = nullptr;
    GstDiscoverer* discoverer = gst_discoverer_new(10 * GST_SECOND, &error);
    GstDiscovererInfo* info = discoverer ? gst_discoverer_discover_uri(discoverer, uri, &error) : nullptr;
    duration = info ? gst_discoverer_info_get_duration(info) : GST_CLOCK_TIME_NONE;
    const GstDiscovererResult result = info ? gst_discoverer_info_get_result(info) : GST_DISCOVERER_ERROR;
    if (info)
      gst_discoverer_info_unref(info);
    if (discoverer)
      g_object_unref(discoverer);
    if (error)
      g_error_free(error);
    if (!discovery_has_usable_duration(result, duration))
      duration = GST_CLOCK_TIME_NONE;
  }
  struct stat after{};
  if (cacheable && GST_CLOCK_TIME_IS_VALID(duration) && stat(filename, &after) == 0 && same_file(before, after)) {
    std::lock_guard<std::mutex> lock(cache_mutex);
    if (cache.size() >= 512)
      cache.clear();
    cache[uri] = {after, duration, origin, matroska};
  }
  g_free(filename);
  if (video_origin)
    *video_origin = origin;
  if (matroska_timestamps)
    *matroska_timestamps = matroska;
  return duration;
}

static gboolean install_mux_eosmonitor_probe = FALSE;
static gint uri_playlist_initial_seek_failure_injected = FALSE;
static gint uri_playlist_decoder_restart_failure_injected = FALSE;

struct UriListPadProbeData {
  NvDsSrcBin* bin;
  guint uri_index;
  GstClockTime base;
  gboolean is_video;
  gboolean transpose;
  GstClockTime initial_offset;
  GstSegment physical_segment;
  GstClockTime video_origin;
  bool matroska_timestamps;
  GstClockTime native_interval;
  GstClockTime first_native_pts;
  guint64 native_frames;
};

struct UriPlaylistMainContextCallback {
  NvDsSrcBin* bin;
  gint generation;
  gint* source_id_slot;
  gboolean (*action)(gpointer);
  const char* action_name;
  guint bin_source_id;
  guint glib_source_id;
};

static gboolean send_uri_audio_eos(NvDsSrcBin* bin, gboolean log_failure);
static gboolean seek_decode(gpointer data);
static gboolean switch_to_next_uri(gpointer data);
static gboolean finish_uri_terminal_audio_drain(gpointer data);
static void cancel_uri_playlist_source(NvDsSrcBin* bin, gboolean barrier_failed);
static GstPadProbeReturn fail_uri_playlist_audio_gate(NvDsSrcBin* bin, const char* reason);
static GstPadProbeReturn fail_uri_playlist_initial_positioning(NvDsSrcBin* bin, const char* reason);
static void release_uri_playlist_initial_seek_blockers(NvDsSrcParentBin* parent);

// A slow camera decoder must never turn into frame loss. Wake periodically only
// to report diagnostics; successful pairing is governed exclusively by the
// protected sequence predicates, permanent playlist exhaustion, or explicit
// cancellation during error/application teardown.
constexpr gint64 kUriPlaylistBarrierDiagnosticIntervalUs = 30 * G_TIME_SPAN_SECOND;

// Slow is not the same as wedged. A peer that is still moving is waited on with
// no wall-clock limit, but a branch that stops moving altogether never recovers:
// a chapter switch whose replacement decodebin cannot finish preroll parks its
// peer in the barrier, and the diagnostic above then re-arms forever while the
// whole pipeline is frozen and nothing reaches the bus. Report that instead of
// waiting out the rest of the run. Zero disables the check.
constexpr gint64 kUriPlaylistBarrierStallBudgetUs = 300 * G_TIME_SPAN_SECOND;

static gint64 uri_playlist_barrier_stall_budget_us() {
  // Deliberately re-read instead of cached: the regression test exercises
  // several budgets in one process, and a diagnostic-rate getenv costs nothing.
  return hm::parse_watchdog_budget_us(
      g_getenv("HM_URI_PLAYLIST_BARRIER_STALL_SECONDS"), kUriPlaylistBarrierStallBudgetUs);
}

static gint64 uri_playlist_barrier_stall_budget_seconds() {
  return uri_playlist_barrier_stall_budget_us() / G_TIME_SPAN_SECOND;
}

// Every barrier stall error below is this one watchdog expiring, so they share
// one explanation. Name the budget, not a camera fault: the watchdog cannot
// tell a wedged branch from decoders that something deliberately parked for
// longer than the budget, and blaming the hardware sends whoever reads the
// error dialog hunting for a fault that is not there. Expands to the argument
// list GST_ELEMENT_ERROR expects; callers append the "waiting for" phrase,
// the budget, and the observed stall.
#define HM_URI_PLAYLIST_STALL_ERROR_FORMAT                                                                 \
  "Timed out waiting for %s: the %" G_GINT64_FORMAT "s no-progress watchdog expired after neither camera " \
  "advanced for %" G_GINT64_FORMAT "s. Set HM_URI_PLAYLIST_BARRIER_STALL_SECONDS to raise this budget, "   \
  "or to 0 to disable the watchdog."

static GMutex* uri_playlist_mutex(NvDsSrcBin* bin);

// Deterministic test-only rendezvous for the scheduler/suspender source-
// ownership race. It is armed for one exact callback slot, so production
// decoder scheduling never waits here.
static GMutex uri_playlist_suspend_race_mutex;
static GCond uri_playlist_suspend_race_cond;
static gint* uri_playlist_suspend_race_slot = nullptr;
static gboolean uri_playlist_suspend_race_published = FALSE;
static gboolean uri_playlist_suspend_race_release = FALSE;

static void release_uri_playlist_main_context_callback(gpointer data) {
  auto* callback = static_cast<UriPlaylistMainContextCallback*>(data);
  if (!callback) {
    return;
  }
  if (callback->source_id_slot && callback->glib_source_id > 0) {
    g_atomic_int_compare_and_exchange(
        callback->source_id_slot, static_cast<gint>(callback->glib_source_id), static_cast<gint>(0));
  }
  delete callback;
}

static gboolean dispatch_uri_playlist_main_context_callback(gpointer data) {
  auto* callback = static_cast<UriPlaylistMainContextCallback*>(data);
  if (!callback || !callback->bin || !callback->action) {
    return G_SOURCE_REMOVE;
  }
  const gboolean current = g_atomic_int_get(&callback->bin->uri_playlist_callbacks_enabled) &&
      g_atomic_int_get(&callback->bin->uri_playlist_callback_generation) == callback->generation;
  if (!current) {
    if (g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_PENDING_PLAYLIST_CALLBACK")) {
      g_print(
          "HSTREAM_URI_PLAYLIST_CALLBACK status=stale action=%s source=%u\n",
          callback->action_name,
          callback->bin_source_id);
    }
    return G_SOURCE_REMOVE;
  }
  return callback->action(callback->bin);
}

static gboolean schedule_uri_playlist_main_context_callback(
    NvDsSrcBin* bin,
    guint delay_ms,
    gboolean (*action)(gpointer),
    const char* action_name,
    gint* source_id_slot) {
  if (!bin || !action || !source_id_slot || !g_atomic_int_get(&bin->uri_playlist_callbacks_enabled)) {
    return FALSE;
  }
  const gint generation = g_atomic_int_get(&bin->uri_playlist_callback_generation);
  if (!g_atomic_int_get(&bin->uri_playlist_callbacks_enabled) ||
      generation != g_atomic_int_get(&bin->uri_playlist_callback_generation) ||
      !g_atomic_int_compare_and_exchange(source_id_slot, 0, -1)) {
    return FALSE;
  }

  auto* callback = new UriPlaylistMainContextCallback{
      .bin = bin,
      .generation = generation,
      .source_id_slot = source_id_slot,
      .action = action,
      .action_name = action_name,
      .bin_source_id = bin->source_id,
      .glib_source_id = 0,
  };
  GSource* source = g_timeout_source_new(std::max(delay_ms, 1U));
  // Do not make the source dispatchable until its ID is published. Decoder
  // threads can schedule this while the main context is active.
  g_source_set_ready_time(source, G_MAXINT64);
  g_source_set_callback(
      source, dispatch_uri_playlist_main_context_callback, callback, release_uri_playlist_main_context_callback);
  const guint source_id = g_source_attach(source, g_main_context_default());
  callback->glib_source_id = source_id;
  if (source_id == 0) {
    g_atomic_int_compare_and_exchange(source_id_slot, -1, 0);
    g_source_unref(source);
    return FALSE;
  }
  g_atomic_int_set(source_id_slot, static_cast<gint>(source_id));
  g_mutex_lock(&uri_playlist_suspend_race_mutex);
  if (uri_playlist_suspend_race_slot == source_id_slot) {
    uri_playlist_suspend_race_published = TRUE;
    g_cond_broadcast(&uri_playlist_suspend_race_cond);
    while (!uri_playlist_suspend_race_release) {
      g_cond_wait(&uri_playlist_suspend_race_cond, &uri_playlist_suspend_race_mutex);
    }
  }
  g_mutex_unlock(&uri_playlist_suspend_race_mutex);
  const gboolean still_current = g_atomic_int_get(&bin->uri_playlist_callbacks_enabled) &&
      generation == g_atomic_int_get(&bin->uri_playlist_callback_generation);
  if (still_current) {
    const gint64 now = g_get_monotonic_time();
    const gint64 delay_us = static_cast<gint64>(std::max(delay_ms, 1U)) * G_TIME_SPAN_MILLISECOND;
    g_source_set_ready_time(source, delay_us > G_MAXINT64 - now ? G_MAXINT64 : now + delay_us);
  } else if (g_atomic_int_compare_and_exchange(source_id_slot, static_cast<gint>(source_id), 0)) {
    // Whichever side clears the published slot owns source destruction. A
    // concurrent suspend may already have claimed it; in that case leave the
    // context attachment intact until the suspending main thread destroys it.
    g_source_destroy(source);
  }
  g_source_unref(source);
  return still_current;
}

static GstClockTime uri_playlist_initial_offset(const NvDsSrcBin* bin, gboolean is_video) {
  if (!bin) {
    return 0;
  }
  return is_video ? bin->uri_playlist_initial_video_offset_ns : bin->uri_playlist_initial_audio_offset_ns;
}

static gboolean uri_playlist_initial_positioning_enabled(const NvDsSrcBin* bin) {
  return bin && bin->parent_bin && bin->parent_bin->uri_playlist_initial_offsets_configured;
}

static GstClockTime add_uri_playlist_timestamp(GstClockTime timestamp, GstClockTime base) {
  if (!GST_CLOCK_TIME_IS_VALID(timestamp) || !GST_CLOCK_TIME_IS_VALID(base) || timestamp > G_MAXUINT64 - base) {
    return GST_CLOCK_TIME_NONE;
  }
  return timestamp + base;
}

static GstClockTime rebase_uri_playlist_timestamp(GstClockTime timestamp, GstClockTime origin) {
  if (!GST_CLOCK_TIME_IS_VALID(timestamp) || !GST_CLOCK_TIME_IS_VALID(origin) || timestamp < origin) {
    return GST_CLOCK_TIME_NONE;
  }
  return timestamp - origin;
}

static GstPadProbeReturn trim_initial_uri_playlist_buffer(
    GstPad* pad,
    GstPadProbeInfo* info,
    UriListPadProbeData* probe_data) {
  if (!info || !probe_data || probe_data->initial_offset == 0) {
    return GST_PAD_PROBE_OK;
  }
  GstBuffer* buffer = GST_BUFFER(info->data);
  if (!buffer || !GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer))) {
    return fail_uri_playlist_initial_positioning(probe_data->bin, "decoded buffer has no valid PTS");
  }
  GstClockTime duration = GST_BUFFER_DURATION(buffer);
  if (probe_data->is_video && (!GST_CLOCK_TIME_IS_VALID(duration) || duration == 0) && probe_data->bin &&
      probe_data->bin->config && probe_data->bin->config->camera_fps_n > 0 &&
      probe_data->bin->config->camera_fps_d > 0) {
    duration = probe_data->native_interval
        ? probe_data->native_interval
        : gst_util_uint64_scale(
              GST_SECOND, probe_data->bin->config->camera_fps_d, probe_data->bin->config->camera_fps_n);
  }
  if (!GST_CLOCK_TIME_IS_VALID(duration) || duration == 0) {
    return fail_uri_playlist_initial_positioning(probe_data->bin, "decoded buffer has no valid duration");
  }
  const GstClockTime logical_start = add_uri_playlist_timestamp(GST_BUFFER_PTS(buffer), probe_data->base);
  if (!GST_CLOCK_TIME_IS_VALID(logical_start) || duration > G_MAXUINT64 - logical_start) {
    return fail_uri_playlist_initial_positioning(probe_data->bin, "decoded buffer timestamp overflowed");
  }
  const GstClockTime logical_end = logical_start + duration;
  bool before_target = logical_end <= probe_data->initial_offset;
  if (probe_data->is_video && probe_data->native_interval) {
    const auto* config = probe_data->bin->config;
    const guint64 rate = guint64(config->camera_fps_n) * config->frame_decimation;
    const guint64 unit = guint64(config->camera_fps_d) * GST_SECOND;
    before_target = gst_util_uint64_scale_round(logical_start, rate, unit) <
        gst_util_uint64_scale_round(probe_data->initial_offset, rate, unit);
  }
  if (before_target) {
    if (probe_data->is_video) {
      GMutex* mutex = uri_playlist_mutex(probe_data->bin);
      g_mutex_lock(mutex);
      probe_data->bin->uri_list_last_pts = GST_BUFFER_PTS(buffer);
      probe_data->bin->uri_list_last_duration = duration;
      ++probe_data->bin->uri_list_initial_positioned_frame_count;
      g_mutex_unlock(mutex);
    }
    return GST_PAD_PROBE_DROP;
  }
  if (probe_data->is_video) {
    // Video offsets are expressed in frame time and preserve whole decoded frames. The first frame whose endpoint is
    // beyond the trim frontier becomes logical sequence zero; no already-committed frame is ever flushed.
    return GST_PAD_PROBE_OK;
  }

  if (logical_start >= probe_data->initial_offset) {
    return GST_PAD_PROBE_OK;
  }
  GstCaps* caps = gst_pad_get_current_caps(pad);
  GstAudioInfo audio_info;
  gst_audio_info_init(&audio_info);
  const gboolean valid_audio_info = caps && gst_audio_info_from_caps(&audio_info, caps);
  if (caps) {
    gst_caps_unref(caps);
  }
  const gint rate = valid_audio_info ? GST_AUDIO_INFO_RATE(&audio_info) : 0;
  const gint bytes_per_frame = valid_audio_info ? GST_AUDIO_INFO_BPF(&audio_info) : 0;
  if (rate <= 0 || bytes_per_frame <= 0) {
    return fail_uri_playlist_initial_positioning(probe_data->bin, "initial audio trim has no valid sample layout");
  }
  const GstClockTime skipped_duration = probe_data->initial_offset - logical_start;
  const guint64 skipped_frames = gst_util_uint64_scale_ceil(skipped_duration, rate, GST_SECOND);
  const GstAudioMeta* audio_meta = gst_buffer_get_audio_meta(buffer);
  const guint64 buffer_frames = audio_meta ? audio_meta->samples : gst_buffer_get_size(buffer) / bytes_per_frame;
  if (skipped_frames >= buffer_frames) {
    return GST_PAD_PROBE_DROP;
  }
  const guint64 retained_frames = buffer_frames - skipped_frames;
  GstBuffer* clipped = gst_audio_buffer_truncate(
      gst_buffer_ref(buffer), bytes_per_frame, static_cast<gsize>(skipped_frames), static_cast<gsize>(retained_frames));
  if (!clipped) {
    return fail_uri_playlist_initial_positioning(probe_data->bin, "could not clip audio at the initial frontier");
  }
  GST_BUFFER_PTS(clipped) = GST_BUFFER_PTS(buffer) + gst_util_uint64_scale(skipped_frames, GST_SECOND, rate);
  // This is decoded raw audio. Its decode and presentation order are identical, and retaining a pre-clip DTS would
  // place the clipped buffer before the requested startup epoch when the common timestamp rebase runs below.
  GST_BUFFER_DTS(clipped) = GST_BUFFER_PTS(clipped);
  GST_BUFFER_DURATION(clipped) = gst_util_uint64_scale(retained_frames, GST_SECOND, rate);
  GST_PAD_PROBE_INFO_DATA(info) = clipped;
  gst_buffer_unref(buffer);
  return GST_PAD_PROBE_OK;
}

static GMutex* uri_playlist_mutex(NvDsSrcBin* bin) {
  return bin && bin->parent_bin ? &bin->parent_bin->uri_playlist_barrier_mutex : &bin->uri_playlist_mutex;
}

static gboolean uri_playlist_terminal_locked(const NvDsSrcBin* bin) {
  return !bin || bin->uri_list_permanently_ended || (bin->parent_bin && bin->parent_bin->uri_playlist_terminal);
}

// A bounded run's last pair is committed: no later pair will be, so the paired frontier is final.
static gboolean uri_playlist_frame_limit_committed_locked(const NvDsSrcParentBin* parent) {
  return parent && parent->uri_playlist_frame_limit != 0 &&
      parent->uri_playlist_next_frame_sequence >= parent->uri_playlist_frame_limit;
}

static void advance_uri_playlist_base_locked(NvDsSrcBin* bin) {
  GstClockTime stop = bin->uri_list_segment_stop;
  if ((stop == GST_CLOCK_TIME_NONE || (bin->config && bin->config->frame_decimation)) &&
      GST_CLOCK_TIME_IS_VALID(bin->uri_list_last_pts)) {
    stop = bin->uri_list_last_pts;
    if (bin->config && bin->config->frame_decimation) {
      const auto rate = guint64(bin->config->camera_fps_n) * bin->config->frame_decimation;
      const auto unit = guint64(bin->config->camera_fps_d) * GST_SECOND;
      stop = gst_util_uint64_scale(gst_util_uint64_scale_round(stop, rate, unit) + 1, unit, rate);
    } else if (GST_CLOCK_TIME_IS_VALID(bin->uri_list_last_duration)) {
      stop += bin->uri_list_last_duration;
    }
  }
  if (stop != GST_CLOCK_TIME_NONE) {
    bin->accumulated_base = bin->prev_accumulated_base + stop;
    bin->prev_accumulated_base = bin->accumulated_base;
  }
}

static GstClockTime uri_playlist_logical_video_end_locked(const NvDsSrcBin* bin) {
  if (!bin) {
    return GST_CLOCK_TIME_NONE;
  }
  GstClockTime local_end = GST_CLOCK_TIME_NONE;
  if (GST_CLOCK_TIME_IS_VALID(bin->uri_list_last_pts)) {
    local_end = bin->uri_list_last_pts;
    if (GST_CLOCK_TIME_IS_VALID(bin->uri_list_last_duration)) {
      local_end += bin->uri_list_last_duration;
    }
  } else if (bin->uri_list_segment_stop != GST_CLOCK_TIME_NONE) {
    local_end = bin->uri_list_segment_stop;
  }
  if (local_end == GST_CLOCK_TIME_NONE) {
    return GST_CLOCK_TIME_NONE;
  }
  const GstClockTime raw_logical_end = add_uri_playlist_timestamp(local_end, bin->prev_accumulated_base);
  return uri_playlist_initial_positioning_enabled(bin)
      ? rebase_uri_playlist_timestamp(raw_logical_end, bin->uri_playlist_video_origin_ns)
      : raw_logical_end;
}

static std::vector<NvDsSrcBin*> uri_playlist_sources(NvDsSrcParentBin* parent) {
  std::vector<NvDsSrcBin*> sources;
  if (!parent) {
    return sources;
  }
  for (guint source_index = 0; source_index < parent->num_bins; ++source_index) {
    NvDsSrcBin* source = &parent->sub_bins[source_index];
    if (source->bin && source->uri_list && source->num_uri_list >= 1) {
      sources.push_back(source);
    }
  }
  return sources;
}

namespace {
GMutex uri_playlist_process_clock_mutex;
gboolean uri_playlist_process_paused = FALSE;
gint64 uri_playlist_process_pause_started_us = 0;
gint64 uri_playlist_process_paused_us = 0;

gint64 uri_playlist_process_time_us() {
  g_mutex_lock(&uri_playlist_process_clock_mutex);
  const gint64 now = uri_playlist_process_paused ? uri_playlist_process_pause_started_us : g_get_monotonic_time();
  const gint64 active_us = now - uri_playlist_process_paused_us;
  g_mutex_unlock(&uri_playlist_process_clock_mutex);
  return active_us;
}

// Call with the barrier mutex held. Measuring native pauses on the process
// clock also excludes an overlapping SIGSTOP without counting it twice.
gint64 uri_playlist_wait_time_locked(const NvDsSrcParentBin* parent) {
  const gint64 now = uri_playlist_waits_suspended(parent) ? parent->uri_playlist_pause_started_us
                                                          : uri_playlist_process_time_us();
  return now - parent->uri_playlist_paused_us;
}
} // namespace

void set_uri_playlist_process_paused(gboolean paused) {
  g_mutex_lock(&uri_playlist_process_clock_mutex);
  if (paused != uri_playlist_process_paused) {
    const gint64 now = g_get_monotonic_time();
    if (paused) {
      uri_playlist_process_pause_started_us = now;
    } else {
      uri_playlist_process_paused_us += now - uri_playlist_process_pause_started_us;
    }
    uri_playlist_process_paused = paused;
  }
  g_mutex_unlock(&uri_playlist_process_clock_mutex);
}

static void set_uri_playlist_waits_suspended_locked(
    NvDsSrcParentBin* parent,
    UriPlaylistWaitSuspendReason reason,
    gboolean suspended) {
  const gboolean was_suspended = uri_playlist_waits_suspended(parent);
  parent->uri_playlist_wait_suspend_mask = suspended
      ? (parent->uri_playlist_wait_suspend_mask | static_cast<guint>(reason))
      : (parent->uri_playlist_wait_suspend_mask & ~static_cast<guint>(reason));
  // Only the first reason stops the clock and only the last one restarts it;
  // overlapping reasons must not double-count or cut each other short.
  const gboolean now_suspended = uri_playlist_waits_suspended(parent);
  if (now_suspended != was_suspended) {
    const gint64 now = uri_playlist_process_time_us();
    if (now_suspended) {
      parent->uri_playlist_pause_started_us = now;
    } else {
      parent->uri_playlist_paused_us += now - parent->uri_playlist_pause_started_us;
    }
    g_cond_broadcast(&parent->uri_playlist_barrier_cond);
  }
}

void set_uri_playlist_waits_paused(NvDsSrcParentBin* parent, gboolean paused) {
  if (!parent || !parent->uri_playlist_barrier_initialized)
    return;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  set_uri_playlist_waits_suspended_locked(parent, URI_PLAYLIST_WAIT_SUSPEND_PIPELINE_PAUSE, paused);
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
}

void update_uri_playlist_calibration_phase(NvDsSrcParentBin* parent, gboolean active) {
  if (!parent || !parent->uri_playlist_barrier_initialized)
    return;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  if (active)
    ++parent->uri_playlist_calibration_depth;
  else if (parent->uri_playlist_calibration_depth > 0 && --parent->uri_playlist_calibration_depth == 0)
    parent->uri_playlist_calibration_finished_us = g_get_monotonic_time();
  set_uri_playlist_waits_suspended_locked(
      parent, URI_PLAYLIST_WAIT_SUSPEND_CALIBRATION, parent->uri_playlist_calibration_depth > 0);
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
}

void update_uri_playlist_operator_selection_phase(NvDsSrcParentBin* parent, gboolean active) {
  if (!parent || !parent->uri_playlist_barrier_initialized)
    return;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  if (active)
    ++parent->uri_playlist_operator_selection_depth;
  else if (parent->uri_playlist_operator_selection_depth > 0)
    --parent->uri_playlist_operator_selection_depth;
  set_uri_playlist_waits_suspended_locked(
      parent, URI_PLAYLIST_WAIT_SUSPEND_OPERATOR_SELECTION, parent->uri_playlist_operator_selection_depth > 0);
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
}

gint64 uri_playlist_calibration_idle_time_us(NvDsSrcParentBin* parent) {
  if (!parent || !parent->uri_playlist_barrier_initialized)
    return G_MAXINT64;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  const gint64 idle_us = parent->uri_playlist_calibration_depth > 0 ? 0
      : parent->uri_playlist_calibration_finished_us > 0
      ? g_get_monotonic_time() - parent->uri_playlist_calibration_finished_us
      : G_MAXINT64;
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  return idle_us;
}

// Fold every field a live URI-playlist branch advances into a single value, so
// a waiter can tell "my peer is slow" from "my peer stopped". Any change counts
// as progress; folding rather than summing keeps two opposite field changes from
// cancelling out. Callers must hold the barrier mutex.
static guint64 uri_playlist_progress_token_locked(NvDsSrcParentBin* parent) {
  guint64 token = 0;
  const auto mix = [&token](guint64 value) { token = (token ^ value) * 1099511628211ull; };
  if (!parent) {
    return token;
  }
  mix(parent->uri_playlist_next_frame_sequence);
  mix(parent->uri_playlist_paired_video_end);
  for (const NvDsSrcBin* source : uri_playlist_sources(parent)) {
    mix(source->uri_list_decoded_frame_count);
    mix(source->uri_list_initial_positioned_frame_count);
    mix(source->uri_list_terminal_dropped_frame_count);
    mix(source->uri_list_frame_ready_sequence);
    mix(source->uri_list_mux_delivered_sequence);
    mix(source->uri_list_last_pts);
    mix(source->uri_switch_count);
    mix(static_cast<guint64>(source->uri_switch_pending != FALSE) |
        (static_cast<guint64>(source->uri_list_video_eos_seen != FALSE) << 1) |
        (static_cast<guint64>(source->uri_audio_has_pad != FALSE) << 2) |
        (static_cast<guint64>(source->uri_audio_eos_seen != FALSE) << 3) |
        (static_cast<guint64>(source->uri_list_pads_complete != FALSE) << 4));
  }
  return token;
}

// Bounds the URI-playlist waits without ever shortening a wait on a peer that is
// still alive. Each poll re-reads the shared progress token: a changed token
// restarts the stall budget, an unchanged one spends it. The periodic
// diagnostic keeps its own cadence so a short budget cannot flood the log.
//
// The poll deadline is absolute and is re-armed only once it has passed. These
// waits retry on every condition signal and every spurious wakeup, so deriving
// the deadline from "now" on each wakeup would let a stuck-but-noisy playlist
// run forever without once evaluating its own progress.
class UriPlaylistWaitMonitor {
 public:
  // Construct with the barrier mutex held.
  explicit UriPlaylistWaitMonitor(NvDsSrcParentBin* parent)
      : parent_(parent),
        token_(uri_playlist_progress_token_locked(parent)),
        started_us_(uri_playlist_wait_time_locked(parent)),
        progressed_us_(started_us_),
        warned_us_(started_us_),
        sampled_us_(started_us_),
        poll_deadline_(g_get_monotonic_time() + poll_interval_us()) {}

  gint64 wake_deadline() const {
    return poll_deadline_;
  }

  // TRUE once the poll deadline has passed, whatever woke the waiter. Re-arms
  // for the next interval, so the caller evaluates progress exactly once per
  // interval however many times it was signalled meanwhile.
  gboolean poll_due() {
    const gint64 now = g_get_monotonic_time();
    if (now < poll_deadline_) {
      return FALSE;
    }
    poll_deadline_ = now + poll_interval_us();
    return TRUE;
  }

  // Call with the barrier mutex held. TRUE once nothing anywhere in the
  // playlist has moved for the whole budget.
  gboolean stalled_locked() {
    const gint64 now = uri_playlist_wait_time_locked(parent_);
    sampled_us_ = now;
    const guint64 token = uri_playlist_progress_token_locked(parent_);
    if (token != token_) {
      token_ = token;
      progressed_us_ = now;
      return FALSE;
    }
    const gint64 budget_us = uri_playlist_barrier_stall_budget_us();
    return budget_us > 0 && now - progressed_us_ >= budget_us;
  }

  gboolean should_warn() {
    const gint64 now = sampled_us_;
    if (now - warned_us_ < kUriPlaylistBarrierDiagnosticIntervalUs) {
      return FALSE;
    }
    warned_us_ = now;
    return TRUE;
  }

  gint64 waited_seconds() const {
    return (sampled_us_ - started_us_) / G_TIME_SPAN_SECOND;
  }
  gint64 stalled_seconds() const {
    return (sampled_us_ - progressed_us_) / G_TIME_SPAN_SECOND;
  }

 private:
  static gint64 poll_interval_us() {
    const gint64 budget_us = uri_playlist_barrier_stall_budget_us();
    return budget_us > 0 ? std::min(kUriPlaylistBarrierDiagnosticIntervalUs, budget_us)
                         : kUriPlaylistBarrierDiagnosticIntervalUs;
  }

  NvDsSrcParentBin* parent_;
  guint64 token_;
  gint64 started_us_;
  gint64 progressed_us_;
  gint64 warned_us_;
  gint64 sampled_us_;
  gint64 poll_deadline_;
};

// Call with the barrier mutex held. Ends the playlist for every waiter; the
// caller reports the error once it has dropped the mutex.
static void fail_uri_playlist_stall_locked(NvDsSrcParentBin* parent) {
  parent->uri_playlist_barrier_failed = TRUE;
  parent->uri_playlist_delivery_aborted = TRUE;
  parent->uri_playlist_terminal = TRUE;
  for (NvDsSrcBin* source : uri_playlist_sources(parent)) {
    source->uri_list_permanently_ended = TRUE;
    source->uri_switch_pending = FALSE;
  }
  g_cond_broadcast(&parent->uri_playlist_barrier_cond);
}

static GstPadProbeReturn fail_uri_playlist_audio_gate(NvDsSrcBin* bin, const char* reason) {
  cancel_uri_playlist_source(bin, TRUE);
  GST_ELEMENT_ERROR(
      bin->src_elem,
      STREAM,
      FAILED,
      ("Could not preserve lossless source audio alignment"),
      ("source=%u: %s", bin->source_id, reason));
  return GST_PAD_PROBE_DROP;
}

static GstPadProbeReturn fail_uri_playlist_initial_positioning(NvDsSrcBin* bin, const char* reason) {
  cancel_uri_playlist_source(bin, TRUE);
  GST_ELEMENT_ERROR(
      bin->src_elem,
      STREAM,
      FAILED,
      ("Could not position the lossless URI playlist"),
      ("source=%u: %s", bin->source_id, reason));
  return GST_PAD_PROBE_DROP;
}

static GstPadProbeReturn gate_uri_playlist_audio_buffer(
    GstPad* pad,
    GstPadProbeInfo* info,
    UriListPadProbeData* probe_data) {
  NvDsSrcBin* bin = probe_data ? probe_data->bin : nullptr;
  NvDsSrcParentBin* parent = bin ? bin->parent_bin : nullptr;
  if (!bin || !parent || !parent->uri_playlist_exact_pairing_enabled || bin->uri_audio_link_count == 0) {
    return GST_PAD_PROBE_OK;
  }

  GstBuffer* buffer = GST_BUFFER(info->data);
  if (!buffer || !GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer))) {
    return fail_uri_playlist_audio_gate(bin, "audio buffer has no valid PTS");
  }
  GstCaps* caps = gst_pad_get_current_caps(pad);
  GstAudioInfo audio_info;
  gst_audio_info_init(&audio_info);
  const gboolean valid_audio_info = caps && gst_audio_info_from_caps(&audio_info, caps);
  if (caps) {
    gst_caps_unref(caps);
  }
  const guint bytes_per_frame = valid_audio_info ? GST_AUDIO_INFO_BPF(&audio_info) : 0;
  const guint rate = valid_audio_info ? GST_AUDIO_INFO_RATE(&audio_info) : 0;
  if (bytes_per_frame == 0 || rate == 0) {
    return fail_uri_playlist_audio_gate(bin, "audio caps have no valid sample layout");
  }

  const gsize buffer_size = gst_buffer_get_size(buffer);
  const GstAudioMeta* audio_meta = gst_buffer_get_audio_meta(buffer);
  const guint64 buffer_frames = audio_meta ? audio_meta->samples : buffer_size / bytes_per_frame;
  GstClockTime duration = GST_BUFFER_DURATION(buffer);
  if (!GST_CLOCK_TIME_IS_VALID(duration)) {
    duration = gst_util_uint64_scale(buffer_frames, GST_SECOND, rate);
  }
  if (!GST_CLOCK_TIME_IS_VALID(duration)) {
    return fail_uri_playlist_audio_gate(bin, "audio buffer has no valid duration");
  }
  const GstClockTime raw_logical_start = add_uri_playlist_timestamp(GST_BUFFER_PTS(buffer), probe_data->base);
  const GstClockTime logical_start = uri_playlist_initial_positioning_enabled(bin)
      ? rebase_uri_playlist_timestamp(raw_logical_start, bin->uri_playlist_audio_origin_ns)
      : raw_logical_start;
  if (!GST_CLOCK_TIME_IS_VALID(logical_start) || duration > G_MAXUINT64 - logical_start) {
    return fail_uri_playlist_audio_gate(bin, "audio timestamp overflowed");
  }
  const GstClockTime logical_end = logical_start + duration;

  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  // A bounded run's frontier stops at its last pair. Audio past it does not wait for a pair that will not come:
  // it is clipped there, like decoder padding past a chapter's video.
  const auto awaiting_paired_video = [bin, parent, logical_end]() {
    return !uri_playlist_terminal_locked(bin) &&
        (!GST_CLOCK_TIME_IS_VALID(parent->uri_playlist_paired_video_end) ||
         logical_end > parent->uri_playlist_paired_video_end) &&
        !bin->uri_list_video_eos_seen && !uri_playlist_frame_limit_committed_locked(parent);
  };
  // Most audio buffers are already behind the paired frontier and never wait. Building the
  // monitor eagerly would fold the progress token and scan the environment for every one of
  // them, under the mutex that serializes both decoder threads and the mux probe.
  std::optional<UriPlaylistWaitMonitor> monitor;
  gboolean audio_stalled = FALSE;
  while (awaiting_paired_video()) {
    if (!monitor) {
      monitor.emplace(parent);
    }
    g_cond_wait_until(&parent->uri_playlist_barrier_cond, mutex, monitor->wake_deadline());
    if (!awaiting_paired_video() || !monitor->poll_due()) {
      continue;
    }
    if (monitor->stalled_locked()) {
      audio_stalled = TRUE;
      fail_uri_playlist_stall_locked(parent);
      break;
    }
    if (monitor->should_warn()) {
      GST_ELEMENT_WARNING(
          bin->src_elem,
          STREAM,
          FAILED,
          ("Still waiting for the paired camera video; no audio will be discarded"),
          ("source=%u logical_end=%" G_GUINT64_FORMAT " paired_video_end=%" G_GUINT64_FORMAT
           " waited_seconds=%" G_GINT64_FORMAT,
           bin->source_id,
           logical_end,
           parent->uri_playlist_paired_video_end,
           monitor->waited_seconds()));
    }
  }
  if (audio_stalled) {
    const gint64 stalled_seconds = monitor->stalled_seconds();
    const gint64 waited_seconds = monitor->waited_seconds();
    g_mutex_unlock(mutex);
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        (HM_URI_PLAYLIST_STALL_ERROR_FORMAT,
         "the paired camera video, so source audio can be aligned",
         uri_playlist_barrier_stall_budget_seconds(),
         stalled_seconds),
        ("source=%u logical_end=%" G_GUINT64_FORMAT " waited_seconds=%" G_GINT64_FORMAT
         " stalled_seconds=%" G_GINT64_FORMAT " stall_budget_seconds=%" G_GINT64_FORMAT,
         bin->source_id,
         logical_end,
         waited_seconds,
         stalled_seconds,
         uri_playlist_barrier_stall_budget_seconds()));
    return GST_PAD_PROBE_DROP;
  }
  const gboolean terminal = uri_playlist_terminal_locked(bin);
  const gboolean drain_terminal_audio = terminal && bin->uri_terminal_audio_drain_pending;
  GstClockTime audio_limit = GST_CLOCK_TIME_NONE;
  if (drain_terminal_audio) {
    audio_limit = bin->uri_terminal_audio_cutoff;
  } else if (
      !terminal &&
      (!GST_CLOCK_TIME_IS_VALID(parent->uri_playlist_paired_video_end) ||
       logical_end > parent->uri_playlist_paired_video_end)) {
    // Video EOS for this chapter proves its current logical endpoint. Clip only decoder padding beyond the fully
    // paired frontier; a nonterminal next chapter will continue from that same logical timestamp.
    audio_limit =
        GST_CLOCK_TIME_IS_VALID(parent->uri_playlist_paired_video_end) ? parent->uri_playlist_paired_video_end : 0;
  }
  if (!terminal || drain_terminal_audio) {
    // Where the audio that leaves this gate ends: this buffer's end, or the frontier it is clipped or dropped at.
    // A bounded run reads it to know that its audio has reached the last pair's end.
    const GstClockTime released = audio_limit == GST_CLOCK_TIME_NONE ? logical_end : std::min(logical_end, audio_limit);
    if (!GST_CLOCK_TIME_IS_VALID(bin->uri_audio_gate_end) || released > bin->uri_audio_gate_end) {
      bin->uri_audio_gate_end = released;
    }
  }
  g_mutex_unlock(mutex);

  if (terminal && !drain_terminal_audio) {
    return GST_PAD_PROBE_DROP;
  }
  if (audio_limit == GST_CLOCK_TIME_NONE || logical_end <= audio_limit) {
    return GST_PAD_PROBE_OK;
  }
  if (logical_start >= audio_limit) {
    return GST_PAD_PROBE_DROP;
  }

  const GstClockTime allowed_duration = audio_limit - logical_start;
  const guint64 allowed_frames = gst_util_uint64_scale(allowed_duration, rate, GST_SECOND);
  const guint64 retained_frames = std::min(allowed_frames, buffer_frames);
  if (retained_frames == 0) {
    return GST_PAD_PROBE_DROP;
  }
  // GstAudioMeta is authoritative for non-interleaved decoder output. The audio helper updates plane offsets/sample
  // counts for planar buffers and creates a bounded region for interleaved buffers, avoiding stale metadata or an
  // invalid in-place resize. Give it a temporary reference so failure leaves the probe's original buffer valid.
  GstBuffer* clipped = gst_audio_buffer_truncate(gst_buffer_ref(buffer), bytes_per_frame, 0, retained_frames);
  if (!clipped) {
    return fail_uri_playlist_audio_gate(bin, "could not clip audio at the paired-video frontier");
  }
  GST_BUFFER_DURATION(clipped) = gst_util_uint64_scale(retained_frames, GST_SECOND, rate);
  gst_buffer_unref(buffer);
  GST_PAD_PROBE_INFO_DATA(info) = clipped;
  return GST_PAD_PROBE_OK;
}

static void cancel_uri_playlist_source(NvDsSrcBin* bin, gboolean barrier_failed) {
  if (!bin || !bin->uri_list || bin->num_uri_list < 1) {
    return;
  }
  NvDsSrcParentBin* parent = bin->parent_bin;
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  if (parent) {
    parent->uri_playlist_terminal = TRUE;
    parent->uri_playlist_barrier_failed = parent->uri_playlist_barrier_failed || barrier_failed;
    parent->uri_playlist_delivery_aborted = TRUE;
    for (NvDsSrcBin* source : uri_playlist_sources(parent)) {
      source->uri_list_permanently_ended = TRUE;
      source->uri_switch_pending = FALSE;
    }
    g_cond_broadcast(&parent->uri_playlist_barrier_cond);
  } else {
    bin->uri_list_permanently_ended = TRUE;
    bin->uri_switch_pending = FALSE;
  }
  g_mutex_unlock(mutex);
}

void cancel_uri_playlist_frame_barrier(NvDsSrcParentBin* parent) {
  if (!parent) {
    return;
  }
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  parent->uri_playlist_terminal = TRUE;
  parent->uri_playlist_delivery_aborted = TRUE;
  for (NvDsSrcBin* source : uri_playlist_sources(parent)) {
    source->uri_list_permanently_ended = TRUE;
    source->uri_switch_pending = FALSE;
  }
  g_cond_broadcast(&parent->uri_playlist_barrier_cond);
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  release_uri_playlist_initial_seek_blockers(parent);
}

// An inspector or a queued bus message may retain the old source hierarchy
// after NULL. Its positioning decoder and the chapter drain's pool references
// must not keep both cameras' capture surfaces alive until the next seek.
static void release_stopped_uri_playlist_decoder(NvDsSrcBin* source) {
  g_mutex_lock(&source->uri_decode_pad_selection_mutex);
  g_object_set_data(G_OBJECT(source->src_elem), "hstream-uri-playlist-video-decoder", nullptr);
  g_mutex_unlock(&source->uri_decode_pad_selection_mutex);
  if (auto* drain = static_cast<hm::UriPlaylistCapturePoolDrain*>(
          g_object_get_data(G_OBJECT(source->bin), "hstream-uri-capture-pool-drain"))) {
    drain->Release();
  }
}

void release_stopped_uri_playlist_decoders(NvDsSrcParentBin* parent) {
  for (guint i = 0; i < parent->num_bins; ++i) {
    auto& source = parent->sub_bins[i];
    if (source.bin && source.src_elem && source.uri_decode_pad_selection_mutex_initialized)
      release_stopped_uri_playlist_decoder(&source);
  }
}

void suspend_uri_playlist_main_context_callbacks(NvDsSrcParentBin* parent) {
  if (!parent) {
    return;
  }
  GMainContext* context = g_main_context_default();
  for (guint source_index = 0; source_index < parent->num_bins; ++source_index) {
    NvDsSrcBin* source = &parent->sub_bins[source_index];
    // Disable scheduling first, then advance the fence. A decoder thread that
    // was already between those reads either declines to attach or publishes
    // an old-generation source that can only self-discard.
    // Async runtime seek performs this on the main context before its worker
    // starts. destroy_pipeline calls it again centrally; the exchange makes
    // that worker-side call a no-op while preserving coverage for synchronous
    // recreation and final teardown.
    if (!g_atomic_int_compare_and_exchange(&source->uri_playlist_callbacks_enabled, TRUE, FALSE)) {
      continue;
    }
    g_atomic_int_inc(&source->uri_playlist_callback_generation);
    struct CallbackSlot {
      gint* source_id;
      const char* action;
    } slots[] = {
        {&source->uri_loop_seek_source_id, "loop-seek"},
        {&source->uri_switch_source_id, "switch"},
        {&source->uri_terminal_audio_drain_source_id, "terminal-audio-drain"},
    };
    for (const CallbackSlot& slot : slots) {
      const gint source_id = g_atomic_int_get(slot.source_id);
      if (source_id <= 0 || !g_atomic_int_compare_and_exchange(slot.source_id, source_id, 0)) {
        continue;
      }
      // Claim the slot before borrowing the context-owned source. The
      // scheduling thread checks the same claim before destroying its local
      // source, so its final unref cannot invalidate this pointer.
      GSource* pending = g_main_context_find_source_by_id(context, static_cast<guint>(source_id));
      if (pending) {
        g_source_destroy(pending);
        if (g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_PENDING_PLAYLIST_CALLBACK")) {
          g_print("HSTREAM_URI_PLAYLIST_CALLBACK status=cancelled action=%s source=%u\n", slot.action, source_index);
        }
      }
    }
  }
}

gboolean defer_uri_playlist_main_context_callbacks(NvDsSrcParentBin* parent) {
  if (!parent) {
    return FALSE;
  }
  // Runtime reconstruction calls this immediately after create_pipeline,
  // while every element is still NULL. Preflight all slots before changing
  // any source so a violated lifecycle invariant cannot leave a partial fence.
  for (guint source_index = 0; source_index < parent->num_bins; ++source_index) {
    const NvDsSrcBin* source = &parent->sub_bins[source_index];
    if (g_atomic_int_get(&source->uri_loop_seek_source_id) != 0 ||
        g_atomic_int_get(&source->uri_switch_source_id) != 0 ||
        g_atomic_int_get(&source->uri_terminal_audio_drain_source_id) != 0) {
      return FALSE;
    }
  }
  for (guint source_index = 0; source_index < parent->num_bins; ++source_index) {
    NvDsSrcBin* source = &parent->sub_bins[source_index];
    if (g_atomic_int_compare_and_exchange(&source->uri_playlist_callbacks_enabled, TRUE, FALSE)) {
      g_atomic_int_inc(&source->uri_playlist_callback_generation);
    }
  }
  return TRUE;
}

void resume_uri_playlist_main_context_callbacks(NvDsSrcParentBin* parent) {
  if (!parent) {
    return;
  }
  for (guint source_index = 0; source_index < parent->num_bins; ++source_index) {
    g_atomic_int_set(&parent->sub_bins[source_index].uri_playlist_callbacks_enabled, TRUE);
  }
}

gboolean queue_uri_playlist_switch_callback_for_test(NvDsSrcParentBin* parent, guint source_id, guint delay_ms) {
  if (!parent || source_id >= parent->num_bins) {
    return FALSE;
  }
  NvDsSrcBin* source = &parent->sub_bins[source_id];
  if (!source->uri_list || source->num_uri_list < 2) {
    return FALSE;
  }
  GMutex* mutex = uri_playlist_mutex(source);
  g_mutex_lock(mutex);
  source->uri_switch_pending = TRUE;
  g_mutex_unlock(mutex);
  const gboolean queued = schedule_uri_playlist_main_context_callback(
      source, delay_ms, switch_to_next_uri, "switch", &source->uri_switch_source_id);
  if (!queued) {
    g_mutex_lock(mutex);
    source->uri_switch_pending = FALSE;
    g_mutex_unlock(mutex);
    return FALSE;
  }
  g_print("HSTREAM_URI_PLAYLIST_CALLBACK status=queued action=switch source=%u\n", source_id);
  return TRUE;
}

gboolean exercise_uri_playlist_schedule_suspend_race_for_test(
    NvDsSrcParentBin* parent,
    guint source_id,
    guint delay_ms) {
  if (!parent || source_id >= parent->num_bins) {
    return FALSE;
  }
  NvDsSrcBin* source = &parent->sub_bins[source_id];
  struct ScheduleRequest {
    NvDsSrcParentBin* parent;
    guint source_id;
    guint delay_ms;
    gboolean queued;
  } request{parent, source_id, delay_ms, FALSE};

  g_mutex_lock(&uri_playlist_suspend_race_mutex);
  uri_playlist_suspend_race_slot = &source->uri_switch_source_id;
  uri_playlist_suspend_race_published = FALSE;
  uri_playlist_suspend_race_release = FALSE;
  g_mutex_unlock(&uri_playlist_suspend_race_mutex);

  GThread* scheduler = g_thread_new(
      "uri-playlist-suspend-race",
      [](gpointer data) -> gpointer {
        auto* request = static_cast<ScheduleRequest*>(data);
        request->queued =
            queue_uri_playlist_switch_callback_for_test(request->parent, request->source_id, request->delay_ms);
        return nullptr;
      },
      &request);
  if (!scheduler) {
    g_mutex_lock(&uri_playlist_suspend_race_mutex);
    uri_playlist_suspend_race_slot = nullptr;
    g_mutex_unlock(&uri_playlist_suspend_race_mutex);
    return FALSE;
  }

  g_mutex_lock(&uri_playlist_suspend_race_mutex);
  const gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
  while (!uri_playlist_suspend_race_published &&
         g_cond_wait_until(&uri_playlist_suspend_race_cond, &uri_playlist_suspend_race_mutex, deadline)) {
  }
  const gboolean published = uri_playlist_suspend_race_published;
  g_mutex_unlock(&uri_playlist_suspend_race_mutex);

  if (published) {
    suspend_uri_playlist_main_context_callbacks(parent);
  }
  g_mutex_lock(&uri_playlist_suspend_race_mutex);
  uri_playlist_suspend_race_release = TRUE;
  g_cond_broadcast(&uri_playlist_suspend_race_cond);
  g_mutex_unlock(&uri_playlist_suspend_race_mutex);
  g_thread_join(scheduler);

  g_mutex_lock(&uri_playlist_suspend_race_mutex);
  uri_playlist_suspend_race_slot = nullptr;
  uri_playlist_suspend_race_published = FALSE;
  uri_playlist_suspend_race_release = FALSE;
  g_mutex_unlock(&uri_playlist_suspend_race_mutex);
  return published && !request.queued && g_atomic_int_get(&source->uri_switch_source_id) == 0;
}

static gboolean configure_lossless_uri_playlist_mux(NvDsSrcParentBin* parent) {
  if (!parent || !parent->streammux || uri_playlist_sources(parent).size() != 2) {
    return TRUE;
  }
  // -1 is the legacy mux's spelling of an infinite wait; the replacement takes
  // a positive microsecond value and rejects this one.
  if (!is_hstream_lossless_nvstreammux(parent->streammux) &&
      g_strcmp0(g_getenv("USE_NEW_NVSTREAMMUX"), "yes") != 0) {
    g_object_set(G_OBJECT(parent->streammux), "batched-push-timeout", -1, NULL);
  }
  return TRUE;
}

static gboolean send_uri_video_eos(NvDsSrcBin* bin) {
  if (!bin || !bin->tee) {
    return FALSE;
  }
  gboolean sent = FALSE;
  GstIterator* iterator = gst_element_iterate_src_pads(bin->tee);
  GValue item = G_VALUE_INIT;
  gboolean done = FALSE;
  while (!done) {
    switch (gst_iterator_next(iterator, &item)) {
      case GST_ITERATOR_OK: {
        GstPad* src_pad = GST_PAD(g_value_get_object(&item));
        if (src_pad && gst_pad_is_linked(src_pad)) {
          sent = gst_pad_push_event(src_pad, gst_event_new_eos()) || sent;
        }
        g_value_reset(&item);
        break;
      }
      case GST_ITERATOR_RESYNC:
        gst_iterator_resync(iterator);
        break;
      case GST_ITERATOR_ERROR:
      case GST_ITERATOR_DONE:
        done = TRUE;
        break;
    }
  }
  if (G_VALUE_TYPE(&item) != 0) {
    g_value_unset(&item);
  }
  gst_iterator_free(iterator);
  return sent;
}

void stop_uri_playlist_sources_gracefully(NvDsSrcParentBin* parent) {
  if (!parent) {
    return;
  }

  std::vector<NvDsSrcBin*> sources;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  sources = uri_playlist_sources(parent);
  parent->uri_playlist_terminal = TRUE;
  parent->uri_playlist_delivery_aborted = TRUE;
  for (NvDsSrcBin* source : sources) {
    source->uri_list_permanently_ended = TRUE;
    source->uri_switch_pending = FALSE;
    source->uri_terminal_audio_drain_pending = FALSE;
  }
  g_cond_broadcast(&parent->uri_playlist_barrier_cond);
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  release_uri_playlist_initial_seek_blockers(parent);

  // Decoder EOS is deliberately hidden at physical URI boundaries. Once an
  // application stop cancels exact pairing, those decoder events can no
  // longer run the normal terminal coordinator, so close the logical branches
  // explicitly after every barrier waiter has been released. Retire the URI
  // decoders first so they cannot report a downstream-flow error after the
  // synthetic EOS has already closed their logical branches.
  for (NvDsSrcBin* source : sources) {
    if (source->src_elem) {
      // Parent PLAYING -> PAUSED -> NULL teardown must not raise this already
      // retired reader back to PAUSED and allocate another decoder pool.
      gst_element_set_locked_state(source->src_elem, TRUE);
      if (gst_element_set_state(source->src_elem, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE) {
        release_stopped_uri_playlist_decoder(source);
      }
    }
  }
  for (NvDsSrcBin* source : sources) {
    send_uri_audio_eos(source, FALSE);
    send_uri_video_eos(source);
  }
}

static GstPadProbeReturn uri_playlist_mux_sink_buffer_probe(
    GstPad* /*pad*/,
    GstPadProbeInfo* info,
    gpointer user_data) {
  if ((info->type & GST_PAD_PROBE_TYPE_BUFFER) == 0) {
    return GST_PAD_PROBE_OK;
  }
  auto* bin = static_cast<NvDsSrcBin*>(user_data);
  NvDsSrcParentBin* parent = bin ? bin->parent_bin : nullptr;
  if (!bin || !parent || !parent->uri_playlist_exact_pairing_enabled) {
    return GST_PAD_PROBE_OK;
  }
  const std::optional<hm::DecodedFrameSequence> sequence = hm::decoded_frame_sequence(GST_BUFFER(info->data));

  gboolean valid_delivery = FALSE;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  const guint64 expected_sequence =
      bin->uri_list_mux_delivered_sequence == G_MAXUINT64 ? 0 : bin->uri_list_mux_delivered_sequence + 1;
  if (sequence.has_value() && sequence->source_id == bin->source_id && sequence->sequence == expected_sequence &&
      sequence->sequence < parent->uri_playlist_next_frame_sequence) {
    bin->uri_list_mux_delivered_sequence = sequence->sequence;
    valid_delivery = TRUE;
    g_cond_broadcast(&parent->uri_playlist_barrier_cond);
  }
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);

  if (!valid_delivery) {
    cancel_uri_playlist_source(bin, TRUE);
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        ("Committed camera frame did not reach nvstreammux in exact sequence"),
        ("source=%u expected=%" G_GUINT64_FORMAT " actual=%" G_GUINT64_FORMAT,
         bin->source_id,
         expected_sequence,
         sequence.has_value() ? sequence->sequence : G_MAXUINT64));
    return GST_PAD_PROBE_DROP;
  }
  return GST_PAD_PROBE_OK;
}

enum class UriPlaylistDeliveryWaitResult {
  kDelivered,
  kCancelled,
};

static UriPlaylistDeliveryWaitResult wait_for_committed_uri_playlist_delivery(
    NvDsSrcBin* bin,
    guint64 committed_sequence) {
  NvDsSrcParentBin* parent = bin ? bin->parent_bin : nullptr;
  if (!parent) {
    return UriPlaylistDeliveryWaitResult::kDelivered;
  }

  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  const std::vector<NvDsSrcBin*> sources = uri_playlist_sources(parent);
  const auto all_delivered = [&sources, committed_sequence]() {
    if (committed_sequence == G_MAXUINT64) {
      return true;
    }
    return sources.size() == 2 && std::all_of(sources.begin(), sources.end(), [committed_sequence](NvDsSrcBin* source) {
             return source->uri_list_mux_delivered_sequence != G_MAXUINT64 &&
                 source->uri_list_mux_delivered_sequence >= committed_sequence;
           });
  };
  UriPlaylistWaitMonitor monitor(parent);
  gboolean stalled = FALSE;
  while (!all_delivered() && !parent->uri_playlist_delivery_aborted) {
    g_cond_wait_until(&parent->uri_playlist_barrier_cond, &parent->uri_playlist_barrier_mutex, monitor.wake_deadline());
    if (all_delivered() || parent->uri_playlist_delivery_aborted || !monitor.poll_due()) {
      continue;
    }
    if (monitor.stalled_locked()) {
      stalled = TRUE;
      fail_uri_playlist_stall_locked(parent);
      break;
    }
    if (monitor.should_warn()) {
      GST_ELEMENT_WARNING(
          bin->src_elem,
          STREAM,
          FAILED,
          ("Still waiting for a committed camera pair to reach nvstreammux; no frames will be discarded"),
          ("source=%u committed_sequence=%" G_GUINT64_FORMAT " waited_seconds=%" G_GINT64_FORMAT,
           bin->source_id,
           committed_sequence,
           monitor.waited_seconds()));
    }
  }
  const gboolean delivered = all_delivered();
  const gboolean cancelled = parent->uri_playlist_delivery_aborted;
  const gint64 stalled_seconds = monitor.stalled_seconds();
  const gint64 waited_seconds = monitor.waited_seconds();
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  if (stalled) {
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        (HM_URI_PLAYLIST_STALL_ERROR_FORMAT,
         "a committed camera pair to reach the stream muxer",
         uri_playlist_barrier_stall_budget_seconds(),
         stalled_seconds),
        ("source=%u committed_sequence=%" G_GUINT64_FORMAT " waited_seconds=%" G_GINT64_FORMAT
         " stalled_seconds=%" G_GINT64_FORMAT " stall_budget_seconds=%" G_GINT64_FORMAT,
         bin->source_id,
         committed_sequence,
         waited_seconds,
         stalled_seconds,
         uri_playlist_barrier_stall_budget_seconds()));
  }
  if (cancelled) {
    return UriPlaylistDeliveryWaitResult::kCancelled;
  }
  return delivered ? UriPlaylistDeliveryWaitResult::kDelivered : UriPlaylistDeliveryWaitResult::kCancelled;
}

static void mark_uri_playlist_terminal(NvDsSrcBin* bin) {
  if (!bin) {
    return;
  }
  NvDsSrcParentBin* parent = bin->parent_bin;
  if (parent && !parent->uri_playlist_exact_pairing_enabled) {
    // Only the stereo rendezvous owns a shared shortest-camera frontier.
    // Independent playlists must drain their own final frames before EOS;
    // ending one of N inputs must not retire the other decoders.
    g_mutex_lock(&parent->uri_playlist_barrier_mutex);
    const gboolean already_terminal = uri_playlist_terminal_locked(bin);
    bin->uri_list_permanently_ended = TRUE;
    bin->uri_switch_pending = FALSE;
    bin->uri_terminal_audio_cutoff = uri_playlist_logical_video_end_locked(bin);
    bin->uri_terminal_audio_drain_pending = FALSE;
    g_cond_broadcast(&parent->uri_playlist_barrier_cond);
    g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
    if (!already_terminal) {
      send_uri_audio_eos(bin, FALSE);
      send_uri_video_eos(bin);
    }
    return;
  }
  std::vector<NvDsSrcBin*> sources = uri_playlist_sources(parent);
  if (!parent) {
    sources.push_back(bin);
  }
  std::vector<gboolean> drain_peer_audio(sources.size(), FALSE);
  guint64 final_committed_sequence = G_MAXUINT64;

  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  const gboolean already_terminal = parent ? parent->uri_playlist_terminal : bin->uri_list_permanently_ended;
  const GstClockTime local_video_end = uri_playlist_logical_video_end_locked(bin);
  const GstClockTime audio_cutoff = parent && parent->uri_playlist_exact_pairing_enabled
      ? (GST_CLOCK_TIME_IS_VALID(parent->uri_playlist_paired_video_end) ? parent->uri_playlist_paired_video_end : 0)
      : local_video_end;
  if (!already_terminal) {
    if (parent) {
      parent->uri_playlist_terminal = TRUE;
      if (parent->uri_playlist_next_frame_sequence > 0) {
        final_committed_sequence = parent->uri_playlist_next_frame_sequence - 1;
      }
    }
    for (size_t source_index = 0; source_index < sources.size(); ++source_index) {
      NvDsSrcBin* source = sources[source_index];
      source->uri_list_permanently_ended = TRUE;
      source->uri_switch_pending = FALSE;
      source->uri_terminal_audio_cutoff = audio_cutoff;
      source->uri_terminal_audio_drain_pending = source != bin && source->uri_audio_link_count > 0 &&
          ((!source->uri_list_pads_complete && !source->uri_audio_has_pad) ||
           (source->uri_audio_has_pad && !source->uri_audio_eos_seen));
      drain_peer_audio[source_index] = source->uri_terminal_audio_drain_pending;
    }
    if (parent) {
      g_cond_broadcast(&parent->uri_playlist_barrier_cond);
    }
  }
  g_mutex_unlock(mutex);
  if (already_terminal) {
    return;
  }

  // A pair is committed at the decode barrier, but a peer thread may still be between that barrier and its mux sink.
  // Do not deactivate the peer decoder or inject EOS until every committed buffer is owned by nvstreammux; otherwise
  // terminal teardown could flush one half of the final exact pair.
  if (wait_for_committed_uri_playlist_delivery(bin, final_committed_sequence) !=
      UriPlaylistDeliveryWaitResult::kDelivered) {
    return;
  }

  // The ending camera has drained both streams before reaching this point. Peers end here because no later exact
  // camera pair can exist. A linked peer audio branch is the one exception: keep its decoder alive until serialized
  // audio EOS proves that all audio through the last retained video interval has cleared downstream backpressure.
  // Audio after the cutoff belongs only to unpairable peer video and is dropped by the pad probe below.
  for (size_t source_index = 0; source_index < sources.size(); ++source_index) {
    NvDsSrcBin* source = sources[source_index];
    if (source != bin && !drain_peer_audio[source_index] && source->src_elem) {
      // Keep parent teardown from restarting an already retired decoder.
      gst_element_set_locked_state(source->src_elem, TRUE);
      gst_element_set_state(source->src_elem, GST_STATE_NULL);
    }
  }

  // Send serialized EOS on every branch except a peer still draining audio. That peer emits its synthetic EOS from
  // the main loop after raw chapter EOS, so setting its decoder to NULL cannot join its own streaming task.
  for (size_t source_index = 0; source_index < sources.size(); ++source_index) {
    NvDsSrcBin* source = sources[source_index];
    if (!drain_peer_audio[source_index]) {
      send_uri_audio_eos(source, FALSE);
      send_uri_video_eos(source);
    }
  }
}

static gboolean finish_uri_terminal_audio_drain(gpointer data) {
  auto* bin = static_cast<NvDsSrcBin*>(data);
  if (!bin) {
    return G_SOURCE_REMOVE;
  }
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  const gboolean terminal = uri_playlist_terminal_locked(bin);
  const gboolean drain_complete = bin->uri_terminal_audio_drain_pending &&
      (bin->uri_audio_eos_seen || (bin->uri_list_pads_complete && !bin->uri_audio_has_pad));
  const guint64 final_committed_sequence = bin->parent_bin && bin->parent_bin->uri_playlist_next_frame_sequence > 0
      ? bin->parent_bin->uri_playlist_next_frame_sequence - 1
      : G_MAXUINT64;
  if (terminal && drain_complete) {
    bin->uri_terminal_audio_drain_pending = FALSE;
  }
  g_mutex_unlock(mutex);
  if (!terminal || !drain_complete) {
    return G_SOURCE_REMOVE;
  }

  // Audio EOS can reach this idle callback while the peer's final video buffer is still travelling from the exact
  // decode barrier to nvstreammux. Retiring the decoder in that window would flush one half of a committed pair.
  if (wait_for_committed_uri_playlist_delivery(bin, final_committed_sequence) !=
      UriPlaylistDeliveryWaitResult::kDelivered) {
    return G_SOURCE_REMOVE;
  }

  if (bin->src_elem) {
    gst_element_set_locked_state(bin->src_elem, TRUE);
    gst_element_set_state(bin->src_elem, GST_STATE_NULL);
  }
  send_uri_audio_eos(bin, FALSE);
  send_uri_video_eos(bin);
  return G_SOURCE_REMOVE;
}

gboolean wait_at_uri_playlist_frame_barrier(NvDsSrcBin* bin, guint64 sequence, GstClockTime logical_video_end) {
  NvDsSrcParentBin* parent = bin ? bin->parent_bin : nullptr;
  if (!parent) {
    if (!bin) {
      return FALSE;
    }
    g_mutex_lock(&bin->uri_playlist_mutex);
    const gboolean released = !bin->uri_list_permanently_ended;
    g_mutex_unlock(&bin->uri_playlist_mutex);
    return released;
  }

  gboolean report_failure = FALSE;
  gboolean report_stall = FALSE;
  gint64 stall_waited_seconds = 0;
  gint64 stalled_seconds = 0;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  if (uri_playlist_terminal_locked(bin)) {
    g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
    return FALSE;
  }
  if (!parent->uri_playlist_exact_pairing_enabled) {
    g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
    return TRUE;
  }
  if (parent->uri_playlist_frame_limit != 0 && sequence >= parent->uri_playlist_frame_limit) {
    // The run's last pair is committed. Park this camera until the application retires the readers: a later
    // pair would be one more frame in every output, and the audio gate follows the paired frontier.
    while (!uri_playlist_terminal_locked(bin)) {
      g_cond_wait_until(
          &parent->uri_playlist_barrier_cond,
          &parent->uri_playlist_barrier_mutex,
          g_get_monotonic_time() + 100 * G_TIME_SPAN_MILLISECOND);
    }
    g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
    return FALSE;
  }
  bin->uri_list_frame_ready_sequence = sequence;
  bin->uri_list_released_video_end = logical_video_end;
  const std::vector<NvDsSrcBin*> sources = uri_playlist_sources(parent);
  if (sources.size() != 2 || !GST_CLOCK_TIME_IS_VALID(logical_video_end) ||
      sequence != parent->uri_playlist_next_frame_sequence) {
    parent->uri_playlist_barrier_failed = TRUE;
    parent->uri_playlist_delivery_aborted = TRUE;
    parent->uri_playlist_terminal = TRUE;
    for (NvDsSrcBin* source : sources) {
      source->uri_list_permanently_ended = TRUE;
      source->uri_switch_pending = FALSE;
    }
    g_cond_broadcast(&parent->uri_playlist_barrier_cond);
    report_failure = TRUE;
  }
  if (!report_failure) {
    const bool all_sources_ready = std::all_of(sources.begin(), sources.end(), [sequence](const NvDsSrcBin* source) {
      return source->uri_list_frame_ready_sequence == sequence;
    });
    if (all_sources_ready) {
      const gboolean valid_pair_ends = std::all_of(sources.begin(), sources.end(), [](const NvDsSrcBin* source) {
        return GST_CLOCK_TIME_IS_VALID(source->uri_list_released_video_end);
      });
      const GstClockTime paired_end = valid_pair_ends
          ? std::min(sources[0]->uri_list_released_video_end, sources[1]->uri_list_released_video_end)
          : GST_CLOCK_TIME_NONE;
      const gboolean non_regressing_frontier = GST_CLOCK_TIME_IS_VALID(paired_end) &&
          (!GST_CLOCK_TIME_IS_VALID(parent->uri_playlist_paired_video_end) ||
           paired_end >= parent->uri_playlist_paired_video_end);
      if (parent->uri_playlist_next_frame_sequence == sequence && non_regressing_frontier) {
        // Publish sequence N's fully paired video endpoint before releasing either N buffer. Terminal EOS therefore
        // cannot snapshot an N-1 audio cutoff after N has already become a stitchable output pair.
        parent->uri_playlist_paired_video_end = paired_end;
        ++parent->uri_playlist_next_frame_sequence;
      } else {
        parent->uri_playlist_barrier_failed = TRUE;
        parent->uri_playlist_delivery_aborted = TRUE;
        parent->uri_playlist_terminal = TRUE;
        for (NvDsSrcBin* source : sources) {
          source->uri_list_permanently_ended = TRUE;
          source->uri_switch_pending = FALSE;
        }
        report_failure = TRUE;
      }
      g_cond_broadcast(&parent->uri_playlist_barrier_cond);
    } else {
      UriPlaylistWaitMonitor monitor(parent);
      while (!parent->uri_playlist_terminal && parent->uri_playlist_next_frame_sequence <= sequence) {
        g_cond_wait_until(
            &parent->uri_playlist_barrier_cond, &parent->uri_playlist_barrier_mutex, monitor.wake_deadline());
        if (parent->uri_playlist_terminal || parent->uri_playlist_next_frame_sequence > sequence ||
            !monitor.poll_due()) {
          continue;
        }
        if (monitor.stalled_locked()) {
          fail_uri_playlist_stall_locked(parent);
          report_stall = TRUE;
          stall_waited_seconds = monitor.waited_seconds();
          stalled_seconds = monitor.stalled_seconds();
          break;
        }
        if (monitor.should_warn()) {
          GST_ELEMENT_WARNING(
              bin->src_elem,
              STREAM,
              FAILED,
              ("Still waiting for the matching camera frame; no frames will be discarded"),
              ("source=%u sequence=%" G_GUINT64_FORMAT " peer0_ready=%" G_GUINT64_FORMAT
               " peer1_ready=%" G_GUINT64_FORMAT " waited_seconds=%" G_GINT64_FORMAT,
               bin->source_id,
               sequence,
               sources[0]->uri_list_frame_ready_sequence,
               sources[1]->uri_list_frame_ready_sequence,
               monitor.waited_seconds()));
        }
      }
    }
  }
  // Once sequence N advances the shared counter, both N buffers are an irrevocably committed pair. A terminal
  // transition while one waiter is reacquiring this mutex may stop N+1, but must never revoke one half of N.
  const gboolean released = parent->uri_playlist_next_frame_sequence > sequence;
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  if (report_failure) {
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        ("Lossless camera frame barrier failed"),
        ("source=%u sequence=%" G_GUINT64_FORMAT " expected=%" G_GUINT64_FORMAT
         " participants=%zu peer0_ready=%" G_GUINT64_FORMAT " peer1_ready=%" G_GUINT64_FORMAT,
         bin->source_id,
         sequence,
         parent->uri_playlist_next_frame_sequence,
         sources.size(),
         sources.size() > 0 ? sources[0]->uri_list_frame_ready_sequence : G_MAXUINT64,
         sources.size() > 1 ? sources[1]->uri_list_frame_ready_sequence : G_MAXUINT64));
  }
  if (report_stall) {
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        (HM_URI_PLAYLIST_STALL_ERROR_FORMAT,
         "the matching camera frame, so the lossless pair can be completed",
         uri_playlist_barrier_stall_budget_seconds(),
         stalled_seconds),
        ("source=%u sequence=%" G_GUINT64_FORMAT " peer0_ready=%" G_GUINT64_FORMAT " peer1_ready=%" G_GUINT64_FORMAT
         " waited_seconds=%" G_GINT64_FORMAT " stalled_seconds=%" G_GINT64_FORMAT
         " stall_budget_seconds=%" G_GINT64_FORMAT,
         bin->source_id,
         sequence,
         sources[0]->uri_list_frame_ready_sequence,
         sources[1]->uri_list_frame_ready_sequence,
         stall_waited_seconds,
         stalled_seconds,
         uri_playlist_barrier_stall_budget_seconds()));
  }
  return released;
}

static void maybe_complete_uri_playlist_boundary(NvDsSrcBin* bin, guint uri_index) {
  if (!bin) {
    return;
  }
  gboolean schedule_switch = FALSE;
  gboolean end_playlist = FALSE;
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  const gboolean terminal = bin->parent_bin ? bin->parent_bin->uri_playlist_terminal : bin->uri_list_permanently_ended;
  const gboolean boundary_complete = bin->uri_list_video_eos_seen && bin->uri_list_pads_complete &&
      (!bin->uri_audio_has_pad || bin->uri_audio_eos_seen);
  if (!terminal && uri_index == bin->uri_list_index && boundary_complete && !bin->uri_list_boundary_handled) {
    bin->uri_list_boundary_handled = TRUE;
    const gboolean has_next = bin->uri_list_index + 1 < bin->num_uri_list;
    const gboolean will_loop = bin->config && bin->config->uri_list_loop;
    if (has_next || will_loop) {
      advance_uri_playlist_base_locked(bin);
      bin->uri_switch_pending = TRUE;
      schedule_switch = TRUE;
    } else {
      end_playlist = TRUE;
    }
  }
  g_mutex_unlock(mutex);
  if (schedule_switch) {
    schedule_uri_playlist_main_context_callback(bin, 10, switch_to_next_uri, "switch", &bin->uri_switch_source_id);
  } else if (end_playlist) {
    mark_uri_playlist_terminal(bin);
  }
}

namespace hm {

namespace {
std::string normalize_type_string(std::string s) {
  auto is_space = [](unsigned char c) { return std::isspace(c); };
  s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), is_space));
  s.erase(std::find_if_not(s.rbegin(), s.rend(), is_space).base(), s.end());
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::toupper(c); });
  std::replace(s.begin(), s.end(), '-', '_');
  return s;
}
} // namespace

// Converts enum value to string
std::string to_string(const NvDsSourceType& type) {
  switch (type) {
    case NV_DS_SOURCE_CAMERA_V4L2:
      return "V4L2";
    case NV_DS_SOURCE_URI:
      return "URI";
    case NV_DS_SOURCE_URI_MULTIPLE:
      return "URI-MULTIPLE";
    case NV_DS_SOURCE_RTSP:
      return "RTSP";
    case NV_DS_SOURCE_CAMERA_CSI:
      return "CSI";
    case NV_DS_SOURCE_AUDIO_WAV:
      return "AUDIO-WAV";
    case NV_DS_SOURCE_AUDIO_URI:
      return "AUDIO-URI";
    case NV_DS_SOURCE_ALSA_SRC:
      return "ALSA";
    case NV_DS_SOURCE_IPC:
      return "IPC";
    default:
      return "INVALID";
  }
}

// Converts string to enum value and returns std::optional
std::optional<NvDsSourceType> source_type_from_string(const std::string& str) {
  const std::string s = normalize_type_string(str);
  if (s == "V4L2")
    return NV_DS_SOURCE_CAMERA_V4L2;
  if (s == "URI")
    return NV_DS_SOURCE_URI;
  if (s == "URI_MULTIPLE")
    return NV_DS_SOURCE_URI_MULTIPLE;
  if (s == "RTSP")
    return NV_DS_SOURCE_RTSP;
  if (s == "RTMP")
    return NV_DS_SOURCE_RTSP;
  if (s == "CSI")
    return NV_DS_SOURCE_CAMERA_CSI;
  if (s == "AUDIO_WAV")
    return NV_DS_SOURCE_AUDIO_WAV;
  if (s == "AUDIO_URI")
    return NV_DS_SOURCE_AUDIO_URI;
  if (s == "ALSA")
    return NV_DS_SOURCE_ALSA_SRC;
  if (s == "IPC")
    return NV_DS_SOURCE_IPC;

  // Return an empty optional if no match was found.
  return std::nullopt;
}
} // namespace hm

#if 1
/* Functions below print the Capabilities in a human-friendly format */
[[maybe_unused]] static gboolean print_field(GQuark field, const GValue* value, gpointer pfx) {
  gchar* str = gst_value_serialize(value);

  g_print("%s  %15s: %s\n", (gchar*)pfx, g_quark_to_string(field), str);
  g_free(str);
  return TRUE;
}

// static void print_caps(const GstCaps* caps, const gchar* pfx) {
//   guint i;

//   g_return_if_fail(caps != NULL);

//   if (gst_caps_is_any(caps)) {
//     g_print("%sANY\n", pfx);
//     return;
//   }
//   if (gst_caps_is_empty(caps)) {
//     g_print("%sEMPTY\n", pfx);
//     return;
//   }

//   for (i = 0; i < gst_caps_get_size(caps); i++) {
//     GstStructure* structure = gst_caps_get_structure(caps, i);

//     g_print("%s%s\n", pfx, gst_structure_get_name(structure));
//     gst_structure_foreach(structure, print_field, (gpointer)pfx);
//   }
// }
#endif

/**
 * Prints the current negotiated caps of a pad on a GstElement
 *
 * @param element The GstElement whose pad caps to print
 * @param padName The name of the pad (e.g., "src", "sink")
 * @return true if caps were successfully printed, false otherwise
 */
bool print_pad_caps(GstElement* element, const char* padName) {
  if (!element) {
    std::cerr << "Element is NULL" << std::endl;
    return false;
  }

  // Get the pad
  GstPad* pad = gst_element_get_static_pad(element, padName);
  if (!pad) {
    std::cerr << "Failed to get " << padName << " pad from element " << GST_ELEMENT_NAME(element) << std::endl;
    return false;
  }

  // Get the current caps
  GstCaps* caps = gst_pad_get_current_caps(pad);
  if (!caps) {
    std::cout << "No caps currently negotiated on " << padName << " pad of " << GST_ELEMENT_NAME(element) << std::endl;
    gst_object_unref(pad);
    return false;
  }

  // Convert caps to string and print
  gchar* capsStr = gst_caps_to_string(caps);
  std::cout << "Caps on " << GST_ELEMENT_NAME(element) << ":" << padName << " = " << capsStr << std::endl;

  // Also print in a more detailed format
  std::cout << "Detailed caps:" << std::endl;
  for (guint i = 0; i < gst_caps_get_size(caps); i++) {
    GstStructure* structure = gst_caps_get_structure(caps, i);
    gchar* structStr = gst_structure_to_string(structure);
    std::cout << "  Structure " << i << ": " << structStr << std::endl;
    g_free(structStr);
  }

  // Free resources
  g_free(capsStr);
  gst_caps_unref(caps);
  gst_object_unref(pad);

  return true;
}

void print_pads(GstElement* element) {
  GstIterator* iter;
  GstPad* pad;
  GValue item = G_VALUE_INIT;
  GEnumValue* pad_direction;

  if (!element) {
    return;
  }

  g_print("Pads for element: %s\n", GST_ELEMENT_NAME(element));

  iter = gst_element_iterate_pads(element);
  while (gst_iterator_next(iter, &item) == GST_ITERATOR_OK) {
    pad = GST_PAD(g_value_get_object(&item));
    pad_direction =
        g_enum_get_value((GEnumClass*)g_type_class_peek(GST_TYPE_PAD_DIRECTION), gst_pad_get_direction(pad));

    g_print("  Pad: %s (%s)\n", GST_PAD_NAME(pad), pad_direction->value_nick);
    g_value_unset(&item);
  }
  gst_iterator_free(iter);
}

static gboolean set_camera_csi_params(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  g_object_set(G_OBJECT(bin->src_elem), "sensor-id", config->camera_csi_sensor_id, NULL);
  if (config->camera_wbmode) {
    g_object_set(G_OBJECT(bin->src_elem), "wbmode", config->camera_wbmode, NULL);
  }
  if (config->exposure_time_range) {
    g_object_set(G_OBJECT(bin->src_elem), "exposuretimerange", config->exposure_time_range, NULL);
  }
  if (config->gain_range) {
    g_object_set(G_OBJECT(bin->src_elem), "gainrange", config->gain_range, NULL);
  }
  if (config->camera_saturation != 0.0) {
    g_object_set(G_OBJECT(bin->src_elem), "saturation", config->camera_saturation, NULL);
  }
  if (config->camera_exposure_compensation != 0.0) {
    g_object_set(G_OBJECT(bin->src_elem), "exposurecompensation", config->camera_exposure_compensation, NULL);
  }
  if (config->camera_num_buffers) {
    g_object_set(G_OBJECT(bin->src_elem), "num-buffers", config->camera_num_buffers, NULL);
  }
  g_object_set(G_OBJECT(bin->src_elem), "ee-mode", 2, NULL);
  GST_CAT_DEBUG(NVDS_APP, "Setting csi camera params successful");
  return TRUE;
}

static gboolean set_camera_v4l2_params(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  gchar device[64];

  g_snprintf(device, sizeof(device), "/dev/video%d", config->camera_v4l2_dev_node);
  g_object_set(G_OBJECT(bin->src_elem), "device", device, NULL);

  GST_CAT_DEBUG(NVDS_APP, "Setting v4l2 camera params successful");

  return TRUE;
}

static void set_videoconvert_params(const NvDsSourceConfig* config, NvDsSrcBin* bin) {
  if (!bin->nvvidconv) {
    return;
  }
  if (config->flip_method) {
    g_object_set(G_OBJECT(bin->nvvidconv), "flip-method", config->flip_method, NULL);
  }
}

static gboolean create_camera_source_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  GstCaps *caps = NULL, *caps1 = NULL, *convertCaps = NULL;
  gboolean ret = FALSE;

  bool is_jpeg = false;

  switch (config->type) {
    case NV_DS_SOURCE_CAMERA_CSI:
      bin->src_elem = gst_element_factory_make(NVDS_ELEM_SRC_CAMERA_CSI, "csi_src_elem");
      break;
    case NV_DS_SOURCE_CAMERA_V4L2:
      bin->src_elem = gst_element_factory_make(NVDS_ELEM_SRC_CAMERA_V4L2, "v4l2_src_elem");
      bin->cap_filter1 = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter1");
      if (!bin->cap_filter1) {
        NVGSTDS_ERR_MSG_V("Could not create 'src_cap_filter1'");
        goto done;
      }
      is_jpeg = config->media_type && !strncmp(config->media_type, "image/jpeg", 10);
      if (is_jpeg) {
        caps1 = gst_caps_new_simple(
            // config->media_type ? config->media_type : "video/x-raw",
            "video/x-raw",
            //"parsed",
            // G_TYPE_BOOLEAN,
            // TRUE,
            "width",
            G_TYPE_INT,
            config->camera_width,
            "height",
            G_TYPE_INT,
            config->camera_height,
            "framerate",
            GST_TYPE_FRACTION,
            config->camera_fps_n,
            config->camera_fps_d,
            NULL);
      } else {
        caps1 = gst_caps_new_simple(
            "video/x-raw",
            "width",
            G_TYPE_INT,
            config->camera_width,
            "height",
            G_TYPE_INT,
            config->camera_height,
            "framerate",
            GST_TYPE_FRACTION,
            config->camera_fps_n,
            config->camera_fps_d,
            NULL);
      }
      break;
    default:
      NVGSTDS_ERR_MSG_V("Unsupported source type");
      goto done;
  }

  if (!bin->src_elem) {
    NVGSTDS_ERR_MSG_V("Could not create 'src_elem'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Could not create 'src_cap_filter'");
    goto done;
  }

  if (config->video_format) {
    caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        config->video_format,
        "width",
        G_TYPE_INT,
        config->camera_width,
        "height",
        G_TYPE_INT,
        config->camera_height,
        "framerate",
        GST_TYPE_FRACTION,
        config->camera_fps_n,
        config->camera_fps_d,
        NULL);
  } else {
    caps = gst_caps_new_simple(
        // config->media_type ? config->media_type : "video/x-raw",
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        "NV12",
        "width",
        G_TYPE_INT,
        config->camera_width,
        "height",
        G_TYPE_INT,
        config->camera_height,
        "framerate",
        GST_TYPE_FRACTION,
        config->camera_fps_n,
        config->camera_fps_d,
        NULL);
  }

  if (is_jpeg) {
    bin->src_decoder = gst_element_factory_make("jpegdec", "src_jpegdec");
    if (!bin->src_decoder) {
      NVGSTDS_ERR_MSG_V("Failed to create 'src_jpegdec'");
      goto done;
    }
    gst_bin_add(GST_BIN(bin->bin), bin->src_decoder);
  } else if (config->media_type && strstr(config->media_type, "h264")) {
    // assert(!bin->src_parser);
    bin->src_parser = gst_element_factory_make("h264parse", "cam_h264parse");
    if (!bin->src_parser) {
      NVGSTDS_ERR_MSG_V("Failed to create 'cam_h264parse'");
      goto done;
    }
    gst_bin_add(GST_BIN(bin->bin), bin->src_parser);
    bin->src_decoder = gst_element_factory_make("avdec_h264", "cam_h264_decoder");
    if (!bin->src_decoder) {
      NVGSTDS_ERR_MSG_V("Failed to create 'cam_decodebin'");
      goto done;
    }
    gst_bin_add(GST_BIN(bin->bin), bin->src_decoder);
    // NVGSTDS_LINK_ELEMENT(bin->parser, bin->src_decoder);
  }

  if (config->type == NV_DS_SOURCE_CAMERA_CSI) {
    GstCapsFeatures* feature = NULL;
    feature = gst_caps_features_new("memory:NVMM", NULL);
    gst_caps_set_features(caps, 0, feature);
  }

  // if (caps1) {
  //   print_caps(caps1, "caps1");
  // }
  // print_caps(caps, "caps");

  struct cudaDeviceProp prop;
  cudaGetDeviceProperties(&prop, config->gpu_id);

  if (config->type == NV_DS_SOURCE_CAMERA_V4L2) {
    GstElement* nvvidconv2;
    GstCapsFeatures* feature = NULL;
    // Check based on igpu/dgpu instead of x86/aarch64
    GstElement* nvvidconv1 = NULL;
    if (!prop.integrated) {
      nvvidconv1 = gst_element_factory_make("videoconvert", "nvvidconv1");
      if (!nvvidconv1) {
        NVGSTDS_ERR_MSG_V("Failed to create 'nvvidconv1'");
        goto done;
      }
    }

    feature = gst_caps_features_new("memory:NVMM", NULL);
    gst_caps_set_features(caps, 0, feature);
    g_object_set(G_OBJECT(bin->cap_filter), "caps", caps, NULL);

    g_object_set(G_OBJECT(bin->cap_filter1), "caps", caps1, NULL);

    nvvidconv2 = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "nvvidconv2");
    if (!nvvidconv2) {
      NVGSTDS_ERR_MSG_V("Failed to create 'nvvidconv2'");
      goto done;
    }

    g_object_set(G_OBJECT(nvvidconv2), "gpu-id", config->gpu_id, "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

    if (!prop.integrated) {
      gst_bin_add_many(
          GST_BIN(bin->bin), bin->src_elem, bin->cap_filter1, nvvidconv1, nvvidconv2, bin->cap_filter, NULL);
    } else {
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
      /* For Jetson, with copy-hw=1 and memory-type=nvbuf-mem-surface-array,
         cudaMemcopy fail is observed. This is a WAR till root cause is fixed */
      if (config->type == NV_DS_SOURCE_CAMERA_V4L2) {
        g_object_set(G_OBJECT(nvvidconv2), "copy-hw", 2, NULL);
      } else {
        if (config->nvvideoconvert_copy_hw) {
          g_object_set(G_OBJECT(nvvidconv2), "copy-hw", config->nvvideoconvert_copy_hw, NULL);
        }
      }
#endif
      gst_bin_add_many(GST_BIN(bin->bin), bin->src_elem, bin->cap_filter1, nvvidconv2, bin->cap_filter, NULL);
    }

    if (bin->src_decoder) {
      // print_pads(bin->src_elem);
      // print_pads(bin->src_decoder);
      if (bin->src_parser) {
        NVGSTDS_LINK_ELEMENT(bin->src_elem, bin->src_parser);
        NVGSTDS_LINK_ELEMENT(bin->src_parser, bin->src_decoder);
      } else {
        NVGSTDS_LINK_ELEMENT(bin->src_elem, bin->src_decoder);
      }
      NVGSTDS_LINK_ELEMENT(bin->src_decoder, bin->cap_filter1);
    } else {
      NVGSTDS_LINK_ELEMENT(bin->src_elem, bin->cap_filter1);
    }

    if (!prop.integrated) {
      NVGSTDS_LINK_ELEMENT(bin->cap_filter1, nvvidconv1);

      NVGSTDS_LINK_ELEMENT(nvvidconv1, nvvidconv2);
    } else {
      NVGSTDS_LINK_ELEMENT(bin->cap_filter1, nvvidconv2);
    }

    NVGSTDS_LINK_ELEMENT(nvvidconv2, bin->cap_filter);

    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter, "src");

  } else {
    bin->nvvidconv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "nvvidconv");

    g_object_set(G_OBJECT(bin->cap_filter), "caps", caps, NULL);

    gst_bin_add_many(GST_BIN(bin->bin), bin->src_elem, bin->nvvidconv, bin->cap_filter, NULL);

    NVGSTDS_LINK_ELEMENT(bin->src_elem, bin->nvvidconv);
    NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->cap_filter);

    // NVGSTDS_LINK_ELEMENT(bin->src_elem, bin->cap_filter);

    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter, "src");
  }

  switch (config->type) {
    case NV_DS_SOURCE_CAMERA_CSI:
      if (!set_camera_csi_params(config, bin)) {
        NVGSTDS_ERR_MSG_V("Could not set CSI camera properties");
        goto done;
      }
      break;
    case NV_DS_SOURCE_CAMERA_V4L2:
      if (!set_camera_v4l2_params(config, bin)) {
        NVGSTDS_ERR_MSG_V("Could not set V4L2 camera properties");
        goto done;
      }
      break;
    default:
      NVGSTDS_ERR_MSG_V("Unsupported source type");
      goto done;
  }

  hm::save_dot_file(bin->bin, GstDebugGraphDetails::GST_DEBUG_GRAPH_SHOW_ALL, "camera_bin");

  ret = TRUE;

  GST_CAT_DEBUG(NVDS_APP, "Created camera source bin successfully");

done:
  if (caps)
    gst_caps_unref(caps);

  if (convertCaps)
    gst_caps_unref(convertCaps);

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

static GstPad* uri_video_input_pad(const NvDsSrcBin* bin) {
  GstElement* input = bin->camera_input_flip ? bin->camera_input_flip : bin->tee;
  return input ? gst_element_get_static_pad(input, "sink") : nullptr;
}

static GstPadProbeReturn uri_list_video_pad_event_probe(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  (void)pad;
  auto* probe_data = static_cast<UriListPadProbeData*>(u_data);
  NvDsSrcBin* bin = probe_data ? probe_data->bin : nullptr;
  if (!bin) {
    return GST_PAD_PROBE_OK;
  }

  if ((info->type & GST_PAD_PROBE_TYPE_BUFFER) != 0) {
    if (probe_data->is_video) {
      if (auto* drain = static_cast<hm::UriPlaylistCapturePoolDrain*>(
              g_object_get_data(G_OBJECT(bin->bin), "hstream-uri-capture-pool-drain"))) {
        drain->Observe(GST_BUFFER(info->data));
      }
    }
    if (bin->config && bin->config->frame_decimation > 0) {
      // MP4 edit lists can shift decoded PTS by several frames, for example
      // to accommodate B-frame decode order. Work in physical chapter stream
      // time before trimming, recording provenance, or advancing the playlist.
      auto* buffer = GST_BUFFER(info->data);
      if (probe_data->physical_segment.format != GST_FORMAT_TIME || !GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buffer)))
        return fail_uri_playlist_initial_positioning(bin, "mixed-rate buffer has no physical chapter clock");
      // Matroska buffers already carry track PTS. Its segment may start
      // at an earlier AAC packet or at the video keyframe after a seek.
      guint64 pts = GST_BUFFER_PTS(buffer);
      const int sign = probe_data->matroska_timestamps
          ? 1
          : gst_segment_to_stream_time_full(
                &probe_data->physical_segment, GST_FORMAT_TIME, GST_BUFFER_PTS(buffer), &pts);
      if (sign < 0)
        return GST_PAD_PROBE_DROP;
      if (!sign)
        return fail_uri_playlist_initial_positioning(bin, "could not resolve mixed-rate chapter timestamp");
      buffer = gst_buffer_make_writable(buffer);
      if (!buffer)
        return fail_uri_playlist_initial_positioning(bin, "could not rebase mixed-rate chapter buffer");
      GST_PAD_PROBE_INFO_DATA(info) = buffer;
      GST_BUFFER_PTS(buffer) = pts;
      // An edit list may place the first video frame after movie time zero.
      // Keep physical movie PTS for frame receipts. Trims, audio and chapter
      // accumulation use time relative to this chapter's first video frame.
      const auto origin = probe_data->video_origin;
      if (!GST_CLOCK_TIME_IS_VALID(origin))
        return fail_uri_playlist_initial_positioning(bin, "missing or unsupported mixed-rate video track origin");
      if (pts < origin && !probe_data->is_video) {
        auto trim = *probe_data;
        trim.base = 0;
        trim.initial_offset = origin;
        const auto result = trim_initial_uri_playlist_buffer(pad, info, &trim);
        if (result != GST_PAD_PROBE_OK)
          return result;
        buffer = GST_BUFFER(info->data);
        pts = GST_BUFFER_PTS(buffer);
      }
      if (pts < origin && origin - pts > 1)
        return GST_PAD_PROBE_DROP;
      GST_BUFFER_PTS(buffer) = pts > origin ? pts - origin : 0;
      GST_BUFFER_DTS(buffer) = probe_data->is_video ? GST_CLOCK_TIME_NONE : GST_BUFFER_PTS(buffer);
    }
    const GstPadProbeReturn initial_trim_result = trim_initial_uri_playlist_buffer(pad, info, probe_data);
    if (initial_trim_result != GST_PAD_PROBE_OK) {
      return initial_trim_result;
    }
    if (probe_data->is_video && probe_data->native_interval) {
      // Container headers and decoder caps alone cannot prove constant cadence.
      // Check every native picture, including pictures that decimation discards.
      const auto* config = bin->config;
      const guint64 rate = guint64(config->camera_fps_n) * config->frame_decimation;
      const guint64 unit = guint64(config->camera_fps_d) * GST_SECOND;
      const auto pts = GST_BUFFER_PTS(GST_BUFFER(info->data));
      if (!probe_data->native_frames)
        probe_data->first_native_pts = pts;
      const auto expected = add_uri_playlist_timestamp(
          probe_data->first_native_pts, gst_util_uint64_scale(probe_data->native_frames, unit, rate));
      // Two timestamps expressed on a millisecond Matroska clock can differ
      // by one tick from their rational separation. Bound that allowance for fast tracks.
      const auto tolerance = std::min<GstClockTime>(config->frame_clock_tick_ns, probe_data->native_interval / 8) + 1;
      const auto duration = GST_BUFFER_DURATION(GST_BUFFER(info->data));
      const auto interval = probe_data->native_interval;
      if ((GST_CLOCK_TIME_IS_VALID(duration) &&
           (duration > interval ? duration - interval : interval - duration) > tolerance) ||
          !GST_CLOCK_TIME_IS_VALID(pts) || !GST_CLOCK_TIME_IS_VALID(expected) ||
          (pts > expected ? pts - expected : expected - pts) > tolerance) {
        GST_WARNING_OBJECT(
            bin->src_elem,
            "Chapter %u frame %" G_GUINT64_FORMAT " has pts %" G_GUINT64_FORMAT " expected %" G_GUINT64_FORMAT
            " duration %" G_GUINT64_FORMAT " interval %" G_GUINT64_FORMAT,
            probe_data->uri_index,
            probe_data->native_frames,
            pts,
            expected,
            duration,
            interval);
        return fail_uri_playlist_initial_positioning(bin, "mixed-rate camera deviates from its native frame clock");
      }
      ++probe_data->native_frames;
    }
    if (!probe_data->is_video) {
      const GstPadProbeReturn audio_gate_result = gate_uri_playlist_audio_buffer(pad, info, probe_data);
      if (audio_gate_result != GST_PAD_PROBE_OK) {
        return audio_gate_result;
      }
    }
    GstBuffer* buf = GST_BUFFER(info->data);
    if (uri_playlist_initial_positioning_enabled(bin) && buf && !gst_buffer_is_writable(buf)) {
      buf = gst_buffer_make_writable(buf);
      if (!buf) {
        return fail_uri_playlist_initial_positioning(bin, "could not make a retained buffer writable");
      }
      GST_PAD_PROBE_INFO_DATA(info) = buf;
    }
    const GstClockTime raw_buffer_pts = buf ? GST_BUFFER_PTS(buf) : GST_CLOCK_TIME_NONE;
    const GstClockTime raw_buffer_dts = buf ? GST_BUFFER_DTS(buf) : GST_CLOCK_TIME_NONE;
    GMutex* mutex = uri_playlist_mutex(bin);
    g_mutex_lock(mutex);
    const gboolean terminal = uri_playlist_terminal_locked(bin);
    const gboolean drain_terminal_audio = !probe_data->is_video && terminal && bin->uri_terminal_audio_drain_pending;
    const gboolean is_current_uri = probe_data->uri_index == bin->uri_list_index;
    const guint64 decoded_sequence = bin->uri_list_decoded_frame_count;
    const int step = bin->config ? bin->config->frame_decimation : 0;
    const auto native_duration = buf && GST_CLOCK_TIME_IS_VALID(GST_BUFFER_DURATION(buf)) && GST_BUFFER_DURATION(buf)
        ? GST_BUFFER_DURATION(buf)
        : probe_data->native_interval;
    if (probe_data->is_video && is_current_uri && !terminal && step > 1 &&
        (decoded_sequence + bin->uri_list_decimation_drops) % step != 0) {
      ++bin->uri_list_decimation_drops;
      bin->uri_list_last_pts = raw_buffer_pts;
      bin->uri_list_last_duration = native_duration;
      g_mutex_unlock(mutex);
      return GST_PAD_PROBE_DROP;
    }
    g_mutex_unlock(mutex);
    if (!probe_data->is_video && terminal && !drain_terminal_audio) {
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->is_video && !is_current_uri) {
      // A pad from a decoder that has already been retired must never leak a late frame into the next chapter.
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->is_video) {
      if (!gst_buffer_is_writable(buf)) {
        buf = gst_buffer_make_writable(buf);
        if (buf) {
          GST_PAD_PROBE_INFO_DATA(info) = buf;
        }
      }
      if (buf && probe_data->uri_index > bin->uri_playlist_initial_uri_index) {
        // The demuxer marks the first buffer of each physical file DISCONT/RESYNC. For a logical camera playlist that
        // is not a discontinuity, and nvstreammux may flush the frame it already has from the peer camera when it sees
        // the flag. Timestamp rebasing plus the exact-sequence barrier provide the real continuity contract.
        GST_BUFFER_FLAG_UNSET(buf, GST_BUFFER_FLAG_DISCONT);
        GST_BUFFER_FLAG_UNSET(buf, GST_BUFFER_FLAG_RESYNC);
        GST_BUFFER_FLAG_UNSET(buf, GST_BUFFER_FLAG_HEADER);
      }
      const GstClockTime raw_logical_pts = add_uri_playlist_timestamp(raw_buffer_pts, probe_data->base);
      if (uri_playlist_initial_positioning_enabled(bin)) {
        g_mutex_lock(mutex);
        if (!GST_CLOCK_TIME_IS_VALID(bin->uri_playlist_video_origin_ns) && GST_CLOCK_TIME_IS_VALID(raw_logical_pts)) {
          bin->uri_playlist_video_origin_ns = raw_logical_pts;
        }
        const GstClockTime video_origin = bin->uri_playlist_video_origin_ns;
        g_mutex_unlock(mutex);
        if (!GST_CLOCK_TIME_IS_VALID(raw_logical_pts) || !GST_CLOCK_TIME_IS_VALID(video_origin)) {
          return fail_uri_playlist_initial_positioning(bin, "first retained video frame has no valid timestamp");
        }
        GST_BUFFER_PTS(buf) = rebase_uri_playlist_timestamp(raw_logical_pts, video_origin);
        // This is decoded raw video. Encoded DTS may precede the first retained PTS because of frame reordering, so
        // rebasing it to the presentation epoch would underflow or flatten multiple decode timestamps to zero.
        GST_BUFFER_DTS(buf) = GST_CLOCK_TIME_NONE;
      } else {
        if (probe_data->base != 0 && GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buf))) {
          GST_BUFFER_PTS(buf) += probe_data->base;
        }
        if (probe_data->base != 0 && GST_CLOCK_TIME_IS_VALID(GST_BUFFER_DTS(buf))) {
          GST_BUFFER_DTS(buf) += probe_data->base;
        }
      }
      if (step) {
        const auto unit = guint64(bin->config->camera_fps_d) * GST_SECOND;
        GST_BUFFER_PTS(buf) = gst_util_uint64_scale(decoded_sequence, unit, bin->config->camera_fps_n);
      }
      if (!buf ||
          !hm::add_decoded_frame_sequence_meta(
              buf,
              bin->source_id,
              decoded_sequence,
              g_quark_from_string(bin->uri_list[probe_data->uri_index]),
              add_uri_playlist_timestamp(raw_buffer_pts, probe_data->video_origin))) {
        cancel_uri_playlist_source(bin, TRUE);
        GST_ELEMENT_ERROR(
            bin->src_elem,
            STREAM,
            FAILED,
            ("Could not attach the lossless decoded-frame sequence"),
            ("source=%u sequence=%" G_GUINT64_FORMAT, bin->source_id, decoded_sequence));
        return GST_PAD_PROBE_DROP;
      }
      GstClockTime video_duration = GST_BUFFER_DURATION(buf);
      if ((step > 1 || !GST_CLOCK_TIME_IS_VALID(video_duration) || video_duration == 0) && bin->config &&
          bin->config->camera_fps_n > 0 && bin->config->camera_fps_d > 0) {
        video_duration = gst_util_uint64_scale(GST_SECOND, bin->config->camera_fps_d, bin->config->camera_fps_n);
      }
      if (GST_CLOCK_TIME_IS_VALID(video_duration)) {
        // Persist the same normalized duration used by the atomic frontier. Chapter-base accumulation reads the
        // buffer duration later and must not shorten the next chapter by one frame after a zero-duration tail.
        GST_BUFFER_DURATION(buf) = video_duration;
      }
      const GstClockTime logical_video_end =
          GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buf)) && GST_CLOCK_TIME_IS_VALID(video_duration)
          ? GST_BUFFER_PTS(buf) + video_duration
          : GST_CLOCK_TIME_NONE;
      if (!wait_at_uri_playlist_frame_barrier(bin, decoded_sequence, logical_video_end)) {
        g_mutex_lock(mutex);
        ++bin->uri_list_decoded_frame_count;
        if (uri_playlist_terminal_locked(bin)) {
          ++bin->uri_list_terminal_dropped_frame_count;
        }
        g_mutex_unlock(mutex);
        return GST_PAD_PROBE_DROP;
      }
    }
    if (probe_data->is_video) {
      g_mutex_lock(mutex);
      if (GST_CLOCK_TIME_IS_VALID(raw_buffer_pts)) {
        // Keep raw chapter-local timestamps for the next chapter's accumulated base. Output timestamps may have
        // already been rebased to the startup epoch above.
        bin->uri_list_last_pts = raw_buffer_pts;
        bin->uri_list_last_duration = step > 1 ? native_duration : GST_BUFFER_DURATION(buf);
      }
      ++bin->uri_list_decoded_frame_count;
      g_mutex_unlock(mutex);
    }
    if (!probe_data->is_video && uri_playlist_initial_positioning_enabled(bin)) {
      const GstClockTime pts = rebase_uri_playlist_timestamp(
          add_uri_playlist_timestamp(raw_buffer_pts, probe_data->base), bin->uri_playlist_audio_origin_ns);
      if (!GST_CLOCK_TIME_IS_VALID(pts)) {
        return fail_uri_playlist_initial_positioning(bin, "retained audio buffer has no valid timestamp");
      }
      GST_BUFFER_PTS(buf) = pts;
      if (GST_CLOCK_TIME_IS_VALID(raw_buffer_dts)) {
        GST_BUFFER_DTS(buf) = rebase_uri_playlist_timestamp(
            add_uri_playlist_timestamp(raw_buffer_dts, probe_data->base), bin->uri_playlist_audio_origin_ns);
        if (!GST_CLOCK_TIME_IS_VALID(GST_BUFFER_DTS(buf))) {
          return fail_uri_playlist_initial_positioning(bin, "retained audio DTS precedes the selected epoch");
        }
      }
    } else if (!probe_data->is_video) {
      if (probe_data->base != 0 && GST_CLOCK_TIME_IS_VALID(GST_BUFFER_PTS(buf))) {
        GST_BUFFER_PTS(buf) += probe_data->base;
      }
      if (probe_data->base != 0 && GST_CLOCK_TIME_IS_VALID(GST_BUFFER_DTS(buf))) {
        GST_BUFFER_DTS(buf) += probe_data->base;
      }
    }
  }
  if ((info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) != 0) {
    GstEvent* event = GST_EVENT(info->data);
    if (probe_data->is_video && bin->config && bin->config->stitch_input_width && GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
      GstCaps* caps = nullptr;
      gst_event_parse_caps(event, &caps);
      gint width = 0, height = 0;
      const auto* format = gst_caps_get_structure(caps, 0);
      if (!gst_structure_get_int(format, "width", &width) || !gst_structure_get_int(format, "height", &height) ||
          (probe_data->transpose ? height : width) != bin->config->stitch_input_width ||
          (probe_data->transpose ? width : height) != bin->config->stitch_input_height)
        return fail_uri_playlist_initial_positioning(bin, "decoded camera dimensions differ from the recording header");
    }
    if (probe_data->is_video && bin->config && bin->config->frame_decimation > 0 &&
        GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
      GstCaps* caps = nullptr;
      gst_event_parse_caps(event, &caps);
      gint n = 0, d = 0, delivered_n = 0, delivered_d = 0;
      const auto& config = *bin->config;
      if (!caps || !gst_structure_get_fraction(gst_caps_get_structure(caps, 0), "framerate", &n, &d) || n <= 0 ||
          d <= 0 || !gst_util_fraction_multiply(n, d, 1, config.frame_decimation, &delivered_n, &delivered_d) ||
          int64_t(delivered_n) * config.camera_fps_d != int64_t(config.camera_fps_n) * delivered_d) {
        cancel_uri_playlist_source(bin, TRUE);
        GST_ELEMENT_ERROR(
            bin->src_elem,
            STREAM,
            FORMAT,
            ("Decoded camera rate differs from the prepared stereo rate"),
            ("source=%u native=%d/%d", bin->source_id, n, d));
        return GST_PAD_PROBE_DROP;
      }
      probe_data->native_interval = gst_util_uint64_scale(GST_SECOND, d, n);
      GstCaps* delivered = gst_caps_copy(caps);
      gst_caps_set_simple(delivered, "framerate", GST_TYPE_FRACTION, delivered_n, delivered_d, nullptr);
      GstEvent* updated = gst_event_new_caps(delivered);
      gst_caps_unref(delivered);
      gst_event_set_seqnum(updated, gst_event_get_seqnum(event));
      gst_event_unref(event);
      GST_PAD_PROBE_INFO_DATA(info) = event = updated;
    }
    const bool mixed = bin->config && bin->config->frame_decimation > 0;
    if (mixed && GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      const GstSegment* segment = nullptr;
      gst_event_parse_segment(event, &segment);
      if (!segment || segment->format != GST_FORMAT_TIME)
        return fail_uri_playlist_initial_positioning(bin, "mixed-rate chapter segment is not time-based");
      gst_segment_copy_into(segment, &probe_data->physical_segment);
    }
    if ((mixed || uri_playlist_initial_positioning_enabled(bin)) &&
        probe_data->uri_index == bin->uri_playlist_initial_uri_index && GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      const GstSegment* segment = nullptr;
      gst_event_parse_segment(event, &segment);
      if (!segment || segment->format != GST_FORMAT_TIME) {
        return fail_uri_playlist_initial_positioning(bin, "initial segment is not time-based");
      }
      if (probe_data->is_video) {
        GstClockTime raw_stop = segment->stop;
        if (!GST_CLOCK_TIME_IS_VALID(raw_stop)) {
          raw_stop = segment->duration;
        }
        if (GST_CLOCK_TIME_IS_VALID(raw_stop)) {
          GMutex* mutex = uri_playlist_mutex(bin);
          g_mutex_lock(mutex);
          if (probe_data->uri_index == bin->uri_list_index) {
            bin->uri_list_segment_stop = raw_stop;
          }
          g_mutex_unlock(mutex);
        }
      }
      GstSegment adjusted;
      gst_segment_copy_into(segment, &adjusted);
      adjusted.base = 0;
      adjusted.offset = 0;
      adjusted.start = 0;
      adjusted.stop = GST_CLOCK_TIME_NONE;
      adjusted.duration = GST_CLOCK_TIME_NONE;
      adjusted.time = 0;
      adjusted.position = 0;
      GstEvent* adjusted_event = gst_event_new_segment(&adjusted);
      gst_event_set_seqnum(adjusted_event, gst_event_get_seqnum(event));
      gst_event_unref(event);
      GST_PAD_PROBE_INFO_DATA(info) = adjusted_event;
      return GST_PAD_PROBE_OK;
    }
    if (probe_data->uri_index > bin->uri_playlist_initial_uri_index &&
        GST_EVENT_TYPE(event) == GST_EVENT_STREAM_START) {
      // Every URI is a chapter of one logical camera stream. Exposing an intermediate STREAM_START makes
      // nvstreammux reset that source and flush a partial batch even though no camera actually ended.
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->uri_index > bin->uri_playlist_initial_uri_index && GST_EVENT_TYPE(event) == GST_EVENT_TAG) {
      // Per-file container tags are not a logical camera boundary. Some nvstreammux releases finalize the current
      // aggregate while forwarding sticky metadata, so retain only the first chapter's tag set.
      return GST_PAD_PROBE_DROP;
    }
    if (GST_EVENT_TYPE(event) == GST_EVENT_STREAM_GROUP_DONE) {
      // This closes a decodebin stream group, not the logical camera. nvstreammux must see only the synthetic terminal
      // EOS after one camera's entire playlist is permanently exhausted.
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->is_video && GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
      GstCaps* raw = nullptr;
      gst_event_parse_caps(event, &raw);
      // Keep a reference in display coordinates across decoder replacements.
      // A portrait-coded chapter may display on the same grid as a landscape one.
      GstCaps* displayed = hm::media::CameraDisplayCaps(raw, probe_data->transpose);
      if (probe_data->uri_index == bin->uri_playlist_initial_uri_index) {
        g_object_set_data_full(
            G_OBJECT(bin->tee),
            "hstream-camera-display-caps",
            displayed,
            reinterpret_cast<GDestroyNotify>(gst_caps_unref));
      } else {
        auto* previous = static_cast<GstCaps*>(g_object_get_data(G_OBJECT(bin->tee), "hstream-camera-display-caps"));
        const bool compatible = previous && gst_caps_is_equal(previous, displayed);
        gst_caps_unref(displayed);
        if (!compatible) {
          cancel_uri_playlist_source(bin, TRUE);
          GST_ELEMENT_ERROR(
              bin->src_elem,
              STREAM,
              FORMAT,
              ("Camera chapter video format changed"),
              ("source=%u uri_index=%u", bin->source_id, probe_data->uri_index));
          return GST_PAD_PROBE_DROP;
        }
        GstPad* input = uri_video_input_pad(bin);
        GstCaps* accepted = input ? gst_pad_get_current_caps(input) : nullptr;
        const bool needs_new_input_caps = bin->camera_input_flip && accepted && !gst_caps_is_equal(accepted, raw);
        if (accepted)
          gst_caps_unref(accepted);
        if (input)
          gst_object_unref(input);
        // Equal CAPS remain sticky. A changed coded grid must reach the GPU
        // converter so it renegotiates its input before the first new frame.
        return needs_new_input_caps ? GST_PAD_PROBE_OK : GST_PAD_PROBE_DROP;
      }
    }
    if (probe_data->is_video && probe_data->uri_index > bin->uri_playlist_initial_uri_index &&
        GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      const GstSegment* segment = nullptr;
      gst_event_parse_segment(event, &segment);
      if (segment) {
        GstClockTime stop = segment->stop;
        if (stop == GST_CLOCK_TIME_NONE) {
          stop = segment->duration;
        }
        if (stop != GST_CLOCK_TIME_NONE) {
          GMutex* mutex = uri_playlist_mutex(bin);
          g_mutex_lock(mutex);
          if (probe_data->uri_index == bin->uri_list_index) {
            bin->uri_list_segment_stop = stop;
          }
          g_mutex_unlock(mutex);
        }
      }
      // Buffer PTS/DTS are rebased below, so a new SEGMENT would be a false logical reset. nvstreammux can flush its
      // current camera pair on this event even when its timeout is effectively infinite.
      return GST_PAD_PROBE_DROP;
    }
    if (!probe_data->is_video && (mixed || uri_playlist_initial_positioning_enabled(bin)) &&
        probe_data->uri_index > bin->uri_playlist_initial_uri_index && GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      // Startup positioning already published an open, zero-based logical
      // segment. Audio buffers in every chapter are rebased to that same epoch.
      // A new physical segment uses the untrimmed chapter base and would make
      // downstream audio elements clip or wait on otherwise continuous audio.
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->uri_index > bin->uri_playlist_initial_uri_index &&
        (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START || GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP)) {
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->is_video && GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
      GMutex* mutex = uri_playlist_mutex(bin);
      g_mutex_lock(mutex);
      const gboolean is_current_uri = probe_data->uri_index == bin->uri_list_index;
      if (is_current_uri) {
        bin->uri_list_video_eos_seen = TRUE;
        if (bin->parent_bin) {
          g_cond_broadcast(&bin->parent_bin->uri_playlist_barrier_cond);
        }
      }
      g_mutex_unlock(mutex);
      if (is_current_uri) {
        // EOS has passed through the decoder, so every delayed frame from this chapter reached the frame barrier.
        // Do not expose either intermediate or final decoder EOS: final EOS is synthesized only after this URI's
        // video and audio have both drained, and then coordinated across both cameras.
        maybe_complete_uri_playlist_boundary(bin, probe_data->uri_index);
      }
      return GST_PAD_PROBE_DROP;
    }
    if (probe_data->is_video &&
        (GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_START || GST_EVENT_TYPE(event) == GST_EVENT_FLUSH_STOP)) {
      GMutex* mutex = uri_playlist_mutex(bin);
      g_mutex_lock(mutex);
      const gboolean switch_pending = bin->uri_switch_pending;
      g_mutex_unlock(mutex);
      if (switch_pending) {
        return GST_PAD_PROBE_DROP;
      }
    }
    if (GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT && probe_data->base != 0) {
      const GstSegment* segment = nullptr;
      gst_event_parse_segment(event, &segment);
      if (segment && segment->format == GST_FORMAT_TIME) {
        if (probe_data->is_video) {
          GstClockTime stop = segment->stop;
          if (stop == GST_CLOCK_TIME_NONE) {
            stop = segment->duration;
          }
          if (stop != GST_CLOCK_TIME_NONE) {
            GMutex* mutex = uri_playlist_mutex(bin);
            g_mutex_lock(mutex);
            if (probe_data->uri_index == bin->uri_list_index) {
              bin->uri_list_segment_stop = stop;
            }
            g_mutex_unlock(mutex);
          }
        }
        GstSegment adjusted;
        gst_segment_copy_into(segment, &adjusted);
        if (GST_CLOCK_TIME_IS_VALID(adjusted.base))
          adjusted.base += probe_data->base;
        if (GST_CLOCK_TIME_IS_VALID(adjusted.start))
          adjusted.start += probe_data->base;
        if (GST_CLOCK_TIME_IS_VALID(adjusted.stop))
          adjusted.stop += probe_data->base;
        if (GST_CLOCK_TIME_IS_VALID(adjusted.time))
          adjusted.time += probe_data->base;
        if (GST_CLOCK_TIME_IS_VALID(adjusted.position))
          adjusted.position += probe_data->base;
        GstEvent* adjusted_event = gst_event_new_segment(&adjusted);
        gst_event_set_seqnum(adjusted_event, gst_event_get_seqnum(event));
        gst_event_unref(event);
        GST_PAD_PROBE_INFO_DATA(info) = adjusted_event;
      }
      return GST_PAD_PROBE_OK;
    }
    if (probe_data->is_video && GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      const GstSegment* segment = nullptr;
      gst_event_parse_segment(event, &segment);
      if (segment) {
        GstClockTime stop = segment->stop;
        if (stop == GST_CLOCK_TIME_NONE) {
          stop = segment->duration;
        }
        if (stop != GST_CLOCK_TIME_NONE) {
          GMutex* mutex = uri_playlist_mutex(bin);
          g_mutex_lock(mutex);
          if (probe_data->uri_index == bin->uri_list_index) {
            bin->uri_list_segment_stop = stop;
          }
          g_mutex_unlock(mutex);
        }
      }
    }
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn uri_list_audio_pad_event_probe(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  GstPadProbeReturn ret = uri_list_video_pad_event_probe(pad, info, u_data);
  auto* probe_data = static_cast<UriListPadProbeData*>(u_data);
  NvDsSrcBin* bin = probe_data ? probe_data->bin : nullptr;
  if (!bin) {
    return ret;
  }

  if ((info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) != 0) {
    GstEvent* event = GST_EVENT(info->data);

    if (GST_EVENT_TYPE(event) != GST_EVENT_EOS) {
      return ret;
    }
    GMutex* mutex = uri_playlist_mutex(bin);
    g_mutex_lock(mutex);
    const gboolean is_current_uri = probe_data->uri_index == bin->uri_list_index;
    const gboolean terminal_drain_pending = uri_playlist_terminal_locked(bin) && bin->uri_terminal_audio_drain_pending;
    if (is_current_uri) {
      bin->uri_audio_eos_seen = TRUE;
    }
    g_mutex_unlock(mutex);
    if (is_current_uri) {
      if (terminal_drain_pending) {
        schedule_uri_playlist_main_context_callback(
            bin, 1, finish_uri_terminal_audio_drain, "terminal-audio-drain", &bin->uri_terminal_audio_drain_source_id);
      } else {
        maybe_complete_uri_playlist_boundary(bin, probe_data->uri_index);
      }
    }
    // Raw chapter EOS must never close the shared audio branch. A serialized EOS is emitted after the full current
    // URI (or a peer camera's permanent end) has been coordinated.
    return GST_PAD_PROBE_DROP;
  }
  return ret;
}

static GstPadProbeReturn block_uri_playlist_initial_seek_buffer(
    GstPad* /*pad*/,
    GstPadProbeInfo* /*info*/,
    gpointer /*user_data*/) {
  // A blocking probe remains installed until gst_pad_remove_probe(). Flushing seeks discard a blocked pre-seek
  // buffer and leave the probe ready to preserve the first post-seek buffer; a branch that needs no physical seek
  // simply retains its first buffer until every peer seek has been submitted.
  return GST_PAD_PROBE_OK;
}

enum class UriDecodePadLinkStatus { kLinked, kSecondary, kBlockerFailed, kLinkFailed };

struct UriDecodePadLinkResult {
  UriDecodePadLinkStatus status{UriDecodePadLinkStatus::kLinkFailed};
  gboolean initial_seek_blocked{FALSE};
};

static GstElement* hardware_decoder_for_decode_pad(GstPad* exposed_pad) {
  GstPad* current = exposed_pad ? GST_PAD(gst_object_ref(exposed_pad)) : nullptr;
  while (current) {
    GstElement* parent = gst_pad_get_parent_element(current);
    GstElementFactory* factory = parent ? gst_element_get_factory(parent) : nullptr;
    const gchar* factory_name = factory ? gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)) : nullptr;
    if (factory_name && g_strcmp0(factory_name, "nvv4l2decoder") == 0) {
      gst_object_unref(current);
      return parent;
    }
    if (parent) {
      gst_object_unref(parent);
    }
    GstPad* target = GST_IS_GHOST_PAD(current) ? gst_ghost_pad_get_target(GST_GHOST_PAD(current)) : nullptr;
    gst_object_unref(current);
    current = target;
  }
  return nullptr;
}

static UriDecodePadLinkResult link_uri_decode_pad(
    NvDsSrcBin* bin, GstPad* pad, GstPad* sinkpad, gboolean is_video, bool native_nvmm_decoder = false) {
  NvDsSrcParentBin* parent = bin ? bin->parent_bin : nullptr;
  if (!bin || !pad || !sinkpad) {
    return {};
  }
  GstPad* retired_pad = nullptr;
  gulong retired_probe_id = 0;
  GstPad* candidate_blocked_pad = nullptr;
  gulong candidate_probe_id = 0;
  UriDecodePadLinkResult result;
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  if (gst_pad_is_linked(sinkpad)) {
    result.status = UriDecodePadLinkStatus::kSecondary;
  } else {
    const gboolean initial_seek_pending = parent && parent->uri_playlist_initial_seek_pending;
    if (initial_seek_pending) {
      candidate_probe_id = gst_pad_add_probe(
          pad,
          static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BLOCK | GST_PAD_PROBE_TYPE_BUFFER),
          block_uri_playlist_initial_seek_buffer,
          nullptr,
          nullptr);
      if (candidate_probe_id == 0) {
        result.status = UriDecodePadLinkStatus::kBlockerFailed;
      } else {
        candidate_blocked_pad = GST_PAD(gst_object_ref(pad));
      }
    }
    if (result.status != UriDecodePadLinkStatus::kBlockerFailed) {
      const GstPadLinkReturn link_result = hm::gst::LinkDecodedPad(pad, sinkpad, native_nvmm_decoder);
      if (link_result == GST_PAD_LINK_OK) {
        result.status = UriDecodePadLinkStatus::kLinked;
      } else {
        GstCaps* decoded_caps = gst_pad_query_caps(pad, nullptr);
        GstCaps* downstream_caps = gst_pad_query_caps(sinkpad, nullptr);
        gchar* decoded_text = decoded_caps ? gst_caps_to_string(decoded_caps) : nullptr;
        gchar* downstream_text = downstream_caps ? gst_caps_to_string(downstream_caps) : nullptr;
        g_printerr(
            "Decoded %s pad link failed for source %u: %s; decoded=%s; downstream=%s\n",
            is_video ? "video" : "audio", bin->source_id, gst_pad_link_get_name(link_result),
            decoded_text ? decoded_text : "missing", downstream_text ? downstream_text : "missing");
        g_free(decoded_text);
        g_free(downstream_text);
        if (decoded_caps)
          gst_caps_unref(decoded_caps);
        if (downstream_caps)
          gst_caps_unref(downstream_caps);
        result.status = link_result == GST_PAD_LINK_WAS_LINKED ? UriDecodePadLinkStatus::kSecondary
                                                               : UriDecodePadLinkStatus::kLinkFailed;
      }
    }
  }
  if (result.status == UriDecodePadLinkStatus::kLinked) {
    if (!is_video && bin->uri_list && bin->num_uri_list >= 1) {
      // The audio event probe cannot observe a linked branch until this state
      // is committed because it takes the same playlist mutex.
      bin->uri_audio_has_pad = TRUE;
    }
    if (candidate_blocked_pad && candidate_probe_id != 0) {
      GstPad*& blocked_pad =
          is_video ? bin->uri_playlist_initial_seek_video_pad : bin->uri_playlist_initial_seek_audio_pad;
      gulong& probe_id =
          is_video ? bin->uri_playlist_initial_seek_video_probe : bin->uri_playlist_initial_seek_audio_probe;
      retired_pad = blocked_pad;
      retired_probe_id = probe_id;
      blocked_pad = candidate_blocked_pad;
      probe_id = candidate_probe_id;
      candidate_blocked_pad = nullptr;
      candidate_probe_id = 0;
      result.initial_seek_blocked = TRUE;
    }
  }
  g_mutex_unlock(mutex);
  if (candidate_blocked_pad && candidate_probe_id != 0) {
    gst_pad_remove_probe(candidate_blocked_pad, candidate_probe_id);
    gst_object_unref(candidate_blocked_pad);
  }
  // The replacement blocker becomes visible under the playlist mutex only
  // after its pad is the committed tee peer, so readiness cannot observe the
  // retired blocker during the link handoff.
  if (retired_pad && retired_probe_id != 0) {
    gst_pad_remove_probe(retired_pad, retired_probe_id);
    gst_object_unref(retired_pad);
    if (g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_REPORT_RELINK")) {
      g_print(
          "HSTREAM_URI_PLAYLIST_INITIAL_SEEK status=blocker-relinked source=%u media=%s\n",
          bin->source_id,
          is_video ? "video" : "audio");
    }
  }
  return result;
}

static void cb_newpad(GstElement* decodebin, GstPad* pad, gpointer data) {
  GstCaps* caps = gst_pad_query_caps(pad, NULL);
  if (!caps || gst_caps_get_size(caps) == 0) {
    if (caps) {
      gst_caps_unref(caps);
    }
    return;
  }
  const GstStructure* str = gst_caps_get_structure(caps, 0);
  const gchar* name = str ? gst_structure_get_name(str) : nullptr;
  if (!name) {
    gst_caps_unref(caps);
    return;
  }

  if (!strncmp(name, "video", 5)) {
    NvDsSrcBin* bin = (NvDsSrcBin*)data;
    g_mutex_lock(&bin->uri_decode_pad_selection_mutex);
    GstPad* sinkpad = uri_video_input_pad(bin);
    if (!sinkpad) {
      g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
      gst_caps_unref(caps);
      return;
    }
    if (gst_pad_is_linked(sinkpad)) {
      // A container may expose multiple raw video tracks. The logical camera
      // owns exactly one; a real decoded-pad replacement arrives only after
      // the previous pad has been removed and this tee sink is unlinked.
      if (g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_REPORT_RELINK")) {
        g_print("HSTREAM_URI_PLAYLIST_INITIAL_SEEK status=secondary-ignored source=%u media=video\n", bin->source_id);
      }
      gst_object_unref(sinkpad);
      g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
      gst_caps_unref(caps);
      return;
    }
    gulong event_probe_id = 0;
    if (bin->uri_list && bin->num_uri_list >= 1) {
      auto* probe_data = g_new0(UriListPadProbeData, 1);
      probe_data->bin = bin;
      GMutex* mutex = uri_playlist_mutex(bin);
      g_mutex_lock(mutex);
      probe_data->uri_index = bin->uri_list_index;
      probe_data->base = bin->prev_accumulated_base;
      probe_data->initial_offset = uri_playlist_initial_offset(bin, TRUE);
      g_mutex_unlock(mutex);
      if (bin->camera_input_flip) {
        const auto* methods = static_cast<const std::vector<int>*>(
            g_object_get_data(G_OBJECT(bin->camera_input_flip), "hstream-camera-transforms"));
        const int method = (*methods)[probe_data->uri_index];
        probe_data->transpose = method % 2;
        g_object_set(bin->camera_input_flip, "flip-method", method, nullptr);
      }
      if (bin->config && bin->config->frame_decimation > 0)
        hm::uri_playlist_internal::discover_uri_playlist_duration(
            bin->uri_list[probe_data->uri_index], &probe_data->video_origin, &probe_data->matroska_timestamps);
      probe_data->is_video = TRUE;
      event_probe_id = gst_pad_add_probe(
          pad,
          (GstPadProbeType)(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER),
          uri_list_video_pad_event_probe,
          probe_data,
          reinterpret_cast<GDestroyNotify>(g_free));
    }
    // Retain the selected pad's decoder before link_uri_decode_pad() publishes
    // its initial-seek blocker. A ready message from another camera can run on
    // the main context as soon as that blocker is visible.
    GstElement* decoder = bin->src_elem ? hardware_decoder_for_decode_pad(pad) : nullptr;
    if (bin->src_elem) {
      if (decoder) {
        g_object_set_data_full(
            G_OBJECT(bin->src_elem),
            "hstream-uri-playlist-video-decoder",
            gst_object_ref(decoder),
            reinterpret_cast<GDestroyNotify>(gst_object_unref));
      } else {
        g_object_set_data(G_OBJECT(bin->src_elem), "hstream-uri-playlist-video-decoder", nullptr);
      }
    }
    const UriDecodePadLinkResult link_result = link_uri_decode_pad(bin, pad, sinkpad, TRUE, decoder != nullptr);
    if (link_result.status != UriDecodePadLinkStatus::kLinked && event_probe_id != 0) {
      gst_pad_remove_probe(pad, event_probe_id);
    }
    if (link_result.status != UriDecodePadLinkStatus::kLinked && bin->src_elem) {
      g_object_set_data(G_OBJECT(bin->src_elem), "hstream-uri-playlist-video-decoder", nullptr);
    }
    if (decoder) {
      gst_object_unref(decoder);
    }
    gst_object_unref(sinkpad);
    g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
    if (link_result.status == UriDecodePadLinkStatus::kSecondary) {
      if (g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_REPORT_RELINK")) {
        g_print("HSTREAM_URI_PLAYLIST_INITIAL_SEEK status=secondary-ignored source=%u media=video\n", bin->source_id);
      }
      gst_caps_unref(caps);
      return;
    }
    if (link_result.status != UriDecodePadLinkStatus::kLinked) {
      NVGSTDS_ERR_MSG_V("Failed to link decodebin to pipeline");
      cancel_uri_playlist_source(bin, TRUE);
      release_uri_playlist_initial_seek_blockers(bin->parent_bin);
      GST_ELEMENT_ERROR(
          bin->src_elem,
          STREAM,
          FAILED,
          (link_result.status == UriDecodePadLinkStatus::kBlockerFailed ? "Failed to guard replacement decoded video"
                                                                        : "Failed to link decoded video"),
          ("source=%u", bin->source_id));
    } else {
      NvDsSourceConfig* config = (NvDsSourceConfig*)g_object_get_data(G_OBJECT(bin->cap_filter), SRC_CONFIG_KEY);

      gst_structure_get_int(str, "width", &config->camera_width);
      gst_structure_get_int(str, "height", &config->camera_height);
      if (!config->frame_decimation)
        gst_structure_get_fraction(str, "framerate", &config->camera_fps_n, &config->camera_fps_d);

      GST_CAT_DEBUG(NVDS_APP, "Decodebin linked to pipeline");
    }
    if (link_result.status == UriDecodePadLinkStatus::kLinked && link_result.initial_seek_blocked &&
        !g_getenv("HM_TEST_URI_PLAYLIST_SUPPRESS_INITIAL_SEEK_READY")) {
      gst_element_post_message(
          bin->src_elem,
          gst_message_new_application(
              GST_OBJECT(bin->src_elem), gst_structure_new_empty("hstream-uri-playlist-initial-seek-ready")));
    }
  } else if (g_str_has_prefix(name, "audio/x-raw")) {
    NvDsSrcBin* bin = (NvDsSrcBin*)data;

    if (bin->uri_audio_tee) {
      g_mutex_lock(&bin->uri_decode_pad_selection_mutex);
      GstPad* sinkpad = gst_element_get_static_pad(bin->uri_audio_tee, "sink");
      if (!sinkpad) {
        g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
        gst_caps_unref(caps);
        return;
      }
      if (gst_pad_is_linked(sinkpad)) {
        if (g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_REPORT_RELINK")) {
          g_print("HSTREAM_URI_PLAYLIST_INITIAL_SEEK status=secondary-ignored source=%u media=audio\n", bin->source_id);
        }
        gst_object_unref(sinkpad);
        g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
        gst_caps_unref(caps);
        return;
      }
      gulong event_probe_id = 0;
      if (bin->uri_list && bin->num_uri_list >= 1) {
        auto* probe_data = g_new0(UriListPadProbeData, 1);
        probe_data->bin = bin;
        GMutex* mutex = uri_playlist_mutex(bin);
        g_mutex_lock(mutex);
        probe_data->uri_index = bin->uri_list_index;
        probe_data->base = bin->prev_accumulated_base;
        probe_data->initial_offset = uri_playlist_initial_offset(bin, FALSE);
        g_mutex_unlock(mutex);
        if (bin->config && bin->config->frame_decimation > 0)
          hm::uri_playlist_internal::discover_uri_playlist_duration(
              bin->uri_list[probe_data->uri_index], &probe_data->video_origin, &probe_data->matroska_timestamps);
        probe_data->is_video = FALSE;
        event_probe_id = gst_pad_add_probe(
            pad,
            (GstPadProbeType)(GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER),
            uri_list_audio_pad_event_probe,
            probe_data,
            reinterpret_cast<GDestroyNotify>(g_free));
      }
      const UriDecodePadLinkResult link_result = link_uri_decode_pad(bin, pad, sinkpad, FALSE);
      if (link_result.status != UriDecodePadLinkStatus::kLinked && event_probe_id != 0) {
        gst_pad_remove_probe(pad, event_probe_id);
      }
      gst_object_unref(sinkpad);
      g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
      if (link_result.status == UriDecodePadLinkStatus::kSecondary) {
        if (g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_REPORT_RELINK")) {
          g_print("HSTREAM_URI_PLAYLIST_INITIAL_SEEK status=secondary-ignored source=%u media=audio\n", bin->source_id);
        }
        gst_caps_unref(caps);
        return;
      }
      if (link_result.status != UriDecodePadLinkStatus::kLinked) {
        NVGSTDS_ERR_MSG_V("Failed to link URI decodebin audio pad to audio tee");
        cancel_uri_playlist_source(bin, TRUE);
        release_uri_playlist_initial_seek_blockers(bin->parent_bin);
        GST_ELEMENT_ERROR(
            bin->src_elem,
            STREAM,
            FAILED,
            (link_result.status == UriDecodePadLinkStatus::kBlockerFailed ? "Failed to guard replacement decoded audio"
                                                                          : "Failed to link decoded audio"),
            ("source=%u", bin->source_id));
      }
      gst_caps_unref(caps);
      return;
    }

    /** skip linking if we did not prepare for audio */
    if (!bin->audio_converter) {
      gst_caps_unref(caps);
      return;
    }

    GstPad* sinkpad = gst_element_get_static_pad(bin->audio_converter, "sink");

    if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK)
      NVGSTDS_ERR_MSG_V("Failed to link decodebin to pipeline");
    gst_object_unref(sinkpad);
  }
  gst_caps_unref(caps);
}

static void cb_newpad_audio(GstElement* decodebin, GstPad* pad, gpointer data) {
  GstCaps* caps = gst_pad_query_caps(pad, NULL);
  if (!caps || gst_caps_get_size(caps) == 0) {
    if (caps) {
      gst_caps_unref(caps);
    }
    return;
  }
  const GstStructure* str = gst_caps_get_structure(caps, 0);
  const gchar* name = str ? gst_structure_get_name(str) : nullptr;
  if (!name) {
    gst_caps_unref(caps);
    return;
  }

  if (g_str_has_prefix(name, "audio/x-raw")) {
    NvDsSrcBin* bin = (NvDsSrcBin*)data;

    GstPad* sinkpad = gst_element_get_static_pad(bin->audio_converter, "sink");

    if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK)
      NVGSTDS_ERR_MSG_V("Failed to link decodebin to pipeline");
    gst_object_unref(sinkpad);
  } else if (!strncmp(name, "video", 5)) {
    /** connect video to fakesink and ignore the same */
    NvDsSrcBin* bin = (NvDsSrcBin*)data;
    bin->fakesink = gst_element_factory_make("fakesink", "src_fakesink");
    if (!bin->fakesink) {
      NVGSTDS_ERR_MSG_V("Could not create 'src_fakesink' for video path");
      gst_caps_unref(caps);
      return;
    }

    g_object_set(G_OBJECT(bin->fakesink), "sync", FALSE, "async", FALSE, NULL);
    gst_bin_add_many(GST_BIN(bin->bin), bin->fakesink, NULL);

    GstPad* sinkpad = gst_element_get_static_pad(bin->fakesink, "sink");

    if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK)
      NVGSTDS_ERR_MSG_V("Failed to link decodebin to pipeline");
    gst_object_unref(sinkpad);
  }
  gst_caps_unref(caps);
}

static void cb_sourcesetup(GstElement* object, GstElement* arg0, gpointer data) {
  NvDsSrcBin* bin = (NvDsSrcBin*)data;
  if (g_object_class_find_property(G_OBJECT_GET_CLASS(arg0), "latency")) {
    g_object_set(G_OBJECT(arg0), "latency", bin->latency, NULL);
  }
  if (bin->udp_buffer_size && g_object_class_find_property(G_OBJECT_GET_CLASS(arg0), "udp-buffer-size")) {
    g_object_set(G_OBJECT(arg0), "udp-buffer-size", bin->udp_buffer_size, NULL);
  }
}

/*
 * Function to seek the source stream to start.
 * It is required to play the stream in loop.
 */
static gboolean seek_decode(gpointer data) {
  NvDsSrcBin* bin = (NvDsSrcBin*)data;
  gboolean ret = TRUE;

  gst_element_set_state(bin->bin, GST_STATE_PAUSED);

  ret = gst_element_seek(
      bin->bin,
      1.0,
      GST_FORMAT_TIME,
      (GstSeekFlags)(GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_FLUSH),
      GST_SEEK_TYPE_SET,
      0,
      GST_SEEK_TYPE_NONE,
      GST_CLOCK_TIME_NONE);

  if (!ret)
    GST_WARNING("Error in seeking pipeline");

  gst_element_set_state(bin->bin, GST_STATE_PLAYING);

  return FALSE;
}

static std::vector<std::string> split_semicolon_list(const gchar* input) {
  std::vector<std::string> out;
  if (!input || !*input) {
    return out;
  }
  std::string s(input);
  size_t start = 0;
  while (true) {
    size_t pos = s.find(';', start);
    std::string token = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
    // Trim spaces.
    while (!token.empty() && (token.front() == ' ' || token.front() == '\t'))
      token.erase(token.begin());
    while (!token.empty() && (token.back() == ' ' || token.back() == '\t'))
      token.pop_back();
    if (!token.empty()) {
      out.emplace_back(std::move(token));
    }
    if (pos == std::string::npos) {
      break;
    }
    start = pos + 1;
  }
  return out;
}

static void init_uri_playlist(NvDsSrcBin* bin, NvDsSourceConfig* config) {
  if (!bin || !config) {
    return;
  }
  if (bin->uri_playlist_mutex_initialized) {
    g_mutex_clear(&bin->uri_playlist_mutex);
  }
  g_mutex_init(&bin->uri_playlist_mutex);
  bin->uri_playlist_mutex_initialized = TRUE;
  if (bin->uri_decode_pad_selection_mutex_initialized) {
    g_mutex_clear(&bin->uri_decode_pad_selection_mutex);
  }
  g_mutex_init(&bin->uri_decode_pad_selection_mutex);
  bin->uri_decode_pad_selection_mutex_initialized = TRUE;
  // This runs only after the preceding generation has reached NULL. Publishing
  // enabled here lets the newly created decoder own callbacks without ever
  // resetting the generation fence or its atomically managed source IDs.
  g_atomic_int_set(&bin->uri_playlist_callbacks_enabled, TRUE);
  if (bin->uri_list) {
    for (guint i = 0; i < bin->num_uri_list; ++i) {
      g_free(bin->uri_list[i]);
    }
    g_free(bin->uri_list);
    bin->uri_list = nullptr;
    bin->num_uri_list = 0;
  }
  std::vector<std::string> uris = split_semicolon_list(config->uri_list);
  if (uris.empty() && config->type == NV_DS_SOURCE_URI_MULTIPLE && config->uri && *config->uri) {
    // A one-file camera is still a participant in the exact two-camera barrier. Production configuration historically
    // omitted uri-list for this case, which made a 3-vs-1 game silently exclude the shorter camera from pairing.
    uris.emplace_back(config->uri);
  }
  if (uris.empty()) {
    return;
  }
  bin->num_uri_list = static_cast<guint>(uris.size());
  bin->uri_list = (gchar**)g_malloc0(sizeof(gchar*) * bin->num_uri_list);
  for (guint i = 0; i < bin->num_uri_list; ++i) {
    bin->uri_list[i] = g_strdup(uris[i].c_str());
  }
  bin->uri_list_index = 0;
  bin->uri_playlist_initial_uri_index = 0;
  bin->uri_playlist_initial_skipped_base_ns = 0;
  bin->uri_playlist_initial_seek_ns = 0;
  bin->uri_playlist_initial_seek_video_pad = nullptr;
  bin->uri_playlist_initial_seek_video_probe = 0;
  bin->uri_playlist_initial_seek_audio_pad = nullptr;
  bin->uri_playlist_initial_seek_audio_probe = 0;
  bin->uri_switch_count = 0;
  bin->uri_switch_pending = FALSE;
  bin->uri_list_reader_retired = FALSE;
  bin->uri_list_retire_started_us = 0;
  bin->uri_list_decimation_drops = 0;
  bin->uri_list_decoded_frame_count = 0;
  bin->uri_list_released_video_end = GST_CLOCK_TIME_NONE;
  bin->uri_list_mux_delivered_sequence = G_MAXUINT64;
  bin->uri_list_terminal_dropped_frame_count = 0;
  bin->uri_list_initial_positioned_frame_count = 0;
  bin->uri_list_frame_ready_sequence = G_MAXUINT64;
  bin->uri_list_permanently_ended = FALSE;
  bin->uri_playlist_initial_video_offset_ns = 0;
  bin->uri_playlist_initial_audio_offset_ns = 0;
  bin->uri_playlist_video_origin_ns = GST_CLOCK_TIME_NONE;
  bin->uri_playlist_audio_origin_ns = GST_CLOCK_TIME_NONE;
  bin->accumulated_base = 0;
  bin->prev_accumulated_base = 0;
  bin->uri_list_segment_stop = GST_CLOCK_TIME_NONE;
  bin->uri_list_last_pts = GST_CLOCK_TIME_NONE;
  bin->uri_list_last_duration = GST_CLOCK_TIME_NONE;
  bin->uri_audio_has_pad = FALSE;
  bin->uri_audio_eos_seen = FALSE;
  bin->uri_terminal_audio_drain_pending = FALSE;
  bin->uri_terminal_audio_cutoff = GST_CLOCK_TIME_NONE;
  bin->uri_audio_gate_end = GST_CLOCK_TIME_NONE;
  bin->uri_list_video_eos_seen = FALSE;
  bin->uri_list_pads_complete = FALSE;
  bin->uri_list_boundary_handled = FALSE;
  // Keep config->uri in sync with the current entry to match file/live detection elsewhere.
  g_free(config->uri);
  config->uri = g_strdup(bin->uri_list[0]);
}

static gboolean switch_to_next_uri(gpointer data) {
  NvDsSrcBin* bin = (NvDsSrcBin*)data;
  if (!bin || !bin->config || !bin->src_elem || !bin->bin || !bin->uri_list || bin->num_uri_list < 2) {
    return FALSE;
  }
  // Runtime pause preparation and this callback run on the same main context.
  // Do not start a synchronous watchdog between its ACK and SIGSTOP/SIGCONT;
  // resume restores the process clock before this callback can retire anything.
  g_mutex_lock(&uri_playlist_process_clock_mutex);
  const gboolean process_paused = uri_playlist_process_paused;
  g_mutex_unlock(&uri_playlist_process_clock_mutex);
  if (process_paused) {
    return TRUE;
  }
  NvDsSourceConfig* config = bin->config;
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  if (!bin->uri_switch_pending || uri_playlist_terminal_locked(bin)) {
    bin->uri_switch_pending = FALSE;
    g_mutex_unlock(mutex);
    return FALSE;
  }
  guint next_index = bin->uri_list_index + 1;
  if (next_index >= bin->num_uri_list) {
    if (config->uri_list_loop) {
      next_index = 0;
    } else {
      // No next URI to switch to.
      bin->uri_switch_pending = FALSE;
      g_mutex_unlock(mutex);
      return FALSE;
    }
  }
  const gboolean retired = bin->uri_list_reader_retired;
  g_mutex_unlock(mutex);

  if (!retired) {
    // Parent pause/seek transitions must not reopen the old URI while its
    // downstream borrowers drain. This also keeps Observe serialized with Drain.
    gst_element_set_locked_state(bin->src_elem, TRUE);
    hm::ShutdownWatchdog watchdog(
        "Camera chapter reader retirement",
        hm::parse_watchdog_budget_us(g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), 30 * G_TIME_SPAN_SECOND));
    if (gst_element_set_state(bin->src_elem, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE) {
      cancel_uri_playlist_source(bin, TRUE);
      GST_ELEMENT_ERROR(
          bin->src_elem,
          STREAM,
          FAILED,
          ("Could not stop the current camera chapter"),
          ("source=%u next_uri=%u", bin->source_id, next_index));
      return FALSE;
    }
    // Initial positioning retains the selected decoder. Release that owner as
    // well; its capture pool may otherwise never become exclusively ours.
    g_mutex_lock(&bin->uri_decode_pad_selection_mutex);
    g_object_set_data(G_OBJECT(bin->src_elem), "hstream-uri-playlist-video-decoder", nullptr);
    g_mutex_unlock(&bin->uri_decode_pad_selection_mutex);
    g_mutex_lock(mutex);
    bin->uri_list_reader_retired = TRUE;
    bin->uri_list_retire_started_us =
        bin->parent_bin ? uri_playlist_wait_time_locked(bin->parent_bin) : uri_playlist_process_time_us();
    g_mutex_unlock(mutex);
  }

  auto* drain = static_cast<hm::UriPlaylistCapturePoolDrain*>(
      g_object_get_data(G_OBJECT(bin->bin), "hstream-uri-capture-pool-drain"));
  if (drain &&
      !drain->Drain(hm::parse_watchdog_budget_us(g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), 30 * G_TIME_SPAN_SECOND))) {
    g_mutex_lock(mutex);
    const gint64 now =
        bin->parent_bin ? uri_playlist_wait_time_locked(bin->parent_bin) : uri_playlist_process_time_us();
    const gint64 waited_us = now - bin->uri_list_retire_started_us;
    const gint64 budget_us = uri_playlist_barrier_stall_budget_us();
    g_mutex_unlock(mutex);
    if (budget_us > 0 && waited_us >= budget_us) {
      cancel_uri_playlist_source(bin, TRUE);
      GST_ELEMENT_ERROR(
          bin->src_elem,
          STREAM,
          FAILED,
          ("The previous camera chapter did not release its decoder buffers"),
          ("source=%u waited_seconds=%" G_GINT64_FORMAT, bin->source_id, waited_us / G_TIME_SPAN_SECOND));
      return FALSE;
    }
    // Retry the same generation-fenced callback. Keep the old chapter identity
    // until its queued frames return; neither EOS nor a flush may drop them.
    return TRUE;
  }
  g_mutex_lock(mutex);
  const gint64 drained_at =
      bin->parent_bin ? uri_playlist_wait_time_locked(bin->parent_bin) : uri_playlist_process_time_us();
  const gint64 drain_ms = (drained_at - bin->uri_list_retire_started_us) / G_TIME_SPAN_MILLISECOND;
  g_mutex_unlock(mutex);
  g_print(
      "HSTREAM_URI_PLAYLIST_HANDOFF source=%u next_uri=%u drain_ms=%" G_GINT64_FORMAT "\n",
      bin->source_id,
      next_index,
      drain_ms);

  // Reset all state before the decoder can expose a pad for the new URI. The frame sequence deliberately does not
  // reset: URI files are chapters in one logical camera stream.
  g_mutex_lock(mutex);
  if (uri_playlist_terminal_locked(bin)) {
    bin->uri_switch_pending = FALSE;
    g_mutex_unlock(mutex);
    return FALSE;
  }
  bin->src_buffer_probe = 0;
  bin->uri_list_reader_retired = FALSE;
  bin->uri_list_index = next_index;
  ++bin->uri_switch_count;
  bin->uri_list_segment_stop = GST_CLOCK_TIME_NONE;
  bin->uri_list_last_pts = GST_CLOCK_TIME_NONE;
  bin->uri_list_last_duration = GST_CLOCK_TIME_NONE;
  bin->uri_audio_has_pad = FALSE;
  bin->uri_audio_eos_seen = FALSE;
  bin->uri_list_video_eos_seen = FALSE;
  bin->uri_list_pads_complete = FALSE;
  bin->uri_list_boundary_handled = FALSE;
  bin->uri_switch_pending = FALSE;
  g_free(config->uri);
  config->uri = g_strdup(bin->uri_list[bin->uri_list_index]);
  const std::string next_uri(config->uri);
  g_mutex_unlock(mutex);

  g_object_set(G_OBJECT(bin->src_elem), "uri", next_uri.c_str(), NULL);

  // Restart only the URI decode element. Keeping the source bin and downstream muxer running avoids exposing a
  // chapter stream reset to nvstreammux.
  gst_element_set_locked_state(bin->src_elem, FALSE);
  if (!gst_element_sync_state_with_parent(bin->src_elem)) {
    GST_ERROR_OBJECT(bin->src_elem, "Couldn't sync URI source element with parent after uri switch");
    cancel_uri_playlist_source(bin, TRUE);
    GST_ELEMENT_ERROR(
        bin->src_elem,
        STREAM,
        FAILED,
        ("Could not start the next camera chapter"),
        ("source=%u uri=%s", bin->source_id, next_uri.c_str()));
    return FALSE;
  }

  // Cancellation can race the state transition without holding the playlist mutex across GStreamer callbacks. If it
  // won that race, immediately retire the decoder instead of allowing the new chapter to produce a frame.
  g_mutex_lock(mutex);
  const gboolean cancelled_during_restart = uri_playlist_terminal_locked(bin);
  g_mutex_unlock(mutex);
  if (cancelled_during_restart) {
    hm::ShutdownWatchdog watchdog(
        "Cancelled camera chapter reader retirement",
        hm::parse_watchdog_budget_us(g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), 30 * G_TIME_SPAN_SECOND));
    gst_element_set_locked_state(bin->src_elem, TRUE);
    gst_element_set_state(bin->src_elem, GST_STATE_NULL);
  }
  return FALSE;
}

static gboolean send_uri_audio_eos(NvDsSrcBin* bin, gboolean log_failure) {
  if (!bin || !bin->uri_audio_tee || bin->uri_audio_link_count == 0) {
    return FALSE;
  }

  gboolean sent = FALSE;
  GstIterator* it = gst_element_iterate_src_pads(bin->uri_audio_tee);
  GValue item = G_VALUE_INIT;
  gboolean done = FALSE;
  while (!done) {
    switch (gst_iterator_next(it, &item)) {
      case GST_ITERATOR_OK: {
        GstPad* srcpad = GST_PAD(g_value_get_object(&item));
        if (srcpad && gst_pad_is_linked(srcpad)) {
          sent = gst_pad_push_event(srcpad, gst_event_new_eos()) || sent;
        }
        g_value_reset(&item);
        break;
      }
      case GST_ITERATOR_RESYNC:
        gst_iterator_resync(it);
        break;
      case GST_ITERATOR_ERROR:
      case GST_ITERATOR_DONE:
        done = TRUE;
        break;
    }
  }
  if (G_VALUE_TYPE(&item) != 0) {
    g_value_unset(&item);
  }
  gst_iterator_free(it);

  if (!sent && log_failure) {
    GST_DEBUG_OBJECT(bin->uri_audio_tee, "No URI audio tee src pad accepted synthetic final EOS");
  }
  return sent;
}

static void cb_no_more_pads(GstElement* decodebin, gpointer data) {
  (void)decodebin;
  NvDsSrcBin* bin = (NvDsSrcBin*)data;
  if (!bin || !bin->uri_list || bin->num_uri_list < 1) {
    return;
  }
  GMutex* mutex = uri_playlist_mutex(bin);
  g_mutex_lock(mutex);
  const guint uri_index = bin->uri_list_index;
  bin->uri_list_pads_complete = TRUE;
  const gboolean terminal_drain_without_audio =
      uri_playlist_terminal_locked(bin) && bin->uri_terminal_audio_drain_pending && !bin->uri_audio_has_pad;
  g_mutex_unlock(mutex);
  // If video EOS raced ahead of no-more-pads, this is what proves that the URI truly has no audio pad.
  if (terminal_drain_without_audio) {
    schedule_uri_playlist_main_context_callback(
        bin, 1, finish_uri_terminal_audio_drain, "terminal-audio-drain", &bin->uri_terminal_audio_drain_source_id);
  } else {
    maybe_complete_uri_playlist_boundary(bin, uri_index);
  }
}

/**
 * Probe function to drop certain events to support custom
 * logic of looping of each source stream.
 */
static GstPadProbeReturn restart_stream_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  GstEvent* event = GST_EVENT(info->data);
  NvDsSrcBin* bin = (NvDsSrcBin*)u_data;

  if ((info->type & GST_PAD_PROBE_TYPE_BUFFER)) {
    GST_BUFFER_PTS(GST_BUFFER(info->data)) += bin->prev_accumulated_base;
  }
  if ((info->type & GST_PAD_PROBE_TYPE_EVENT_BOTH)) {
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
      schedule_uri_playlist_main_context_callback(bin, 1, seek_decode, "loop-seek", &bin->uri_loop_seek_source_id);
    }

    if (GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      GstSegment* segment = NULL;

      gst_event_parse_segment(event, (const GstSegment**)&segment);
      segment->base = bin->accumulated_base;
      bin->prev_accumulated_base = bin->accumulated_base;
      bin->accumulated_base += segment->stop;
    }
    switch (GST_EVENT_TYPE(event)) {
      case GST_EVENT_EOS:
        /* QOS events from downstream sink elements cause decoder to drop
         * frames after looping the file since the timestamps reset to 0.
         * We should drop the QOS events since we have custom logic for
         * looping individual sources. */
      case GST_EVENT_QOS:
      case GST_EVENT_SEGMENT:
      case GST_EVENT_FLUSH_START:
      case GST_EVENT_FLUSH_STOP:
        return GST_PAD_PROBE_DROP;
      default:
        break;
    }
  }
  return GST_PAD_PROBE_OK;
}

/**
 * Probe function to implement URI playlist switching for file sources.
 *
 * Installed on the decoder sink pad so we can:
 * - drop QOS events coming from downstream sinks (prevents frame drops after timestamp discontinuities)
 * - drop EOS/SEGMENT/FLUSH events while we reconfigure to the next URI
 * - advance the accumulated base used by per-URI decoded pad timestamp probes.
 */
static GstPadProbeReturn uri_list_stream_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  GstEvent* event = GST_EVENT(info->data);
  NvDsSrcBin* bin = (NvDsSrcBin*)u_data;
  if (!bin) {
    return GST_PAD_PROBE_OK;
  }

  if ((info->type & GST_PAD_PROBE_TYPE_BUFFER)) {
    GstBuffer* buf = GST_BUFFER(info->data);
    GstClockTime pts = GST_BUFFER_PTS(buf);
    if (GST_CLOCK_TIME_IS_VALID(pts)) {
      GMutex* mutex = uri_playlist_mutex(bin);
      g_mutex_lock(mutex);
      bin->uri_list_last_pts = pts;
      g_mutex_unlock(mutex);
    }
  }

  if ((info->type & GST_PAD_PROBE_TYPE_EVENT_BOTH)) {
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
      // Let EOS reach the decoder so it drains every delayed frame. The decoded-video pad probe suppresses only
      // intermediate chapter EOS and schedules the switch; final EOS continues to nvstreammux normally.
      return GST_PAD_PROBE_OK;
    }

    if (GST_EVENT_TYPE(event) == GST_EVENT_SEGMENT) {
      const GstSegment* segment = NULL;
      gst_event_parse_segment(event, &segment);
      if (segment) {
        // Cache the segment stop/duration as a hint for how far to advance the PTS base on EOS.
        // (SEEK also emits SEGMENT events, so we must not advance bases here.)
        guint64 seg_stop = segment->stop;
        if (seg_stop == GST_CLOCK_TIME_NONE) {
          seg_stop = segment->duration;
        }
        if (seg_stop != GST_CLOCK_TIME_NONE) {
          GMutex* mutex = uri_playlist_mutex(bin);
          g_mutex_lock(mutex);
          bin->uri_list_segment_stop = seg_stop;
          g_mutex_unlock(mutex);
        }
      }
    }

    switch (GST_EVENT_TYPE(event)) {
      case GST_EVENT_QOS:
        return GST_PAD_PROBE_DROP;
      case GST_EVENT_FLUSH_START:
      case GST_EVENT_FLUSH_STOP:
        // Allow flush events for normal pipeline seeks. During a URI switch we will reset the source bin anyway.
        {
          GMutex* mutex = uri_playlist_mutex(bin);
          g_mutex_lock(mutex);
          const gboolean switch_pending = bin->uri_switch_pending;
          g_mutex_unlock(mutex);
          return switch_pending ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
        }
      default:
        break;
    }
  }

  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn uri_list_audio_event_probe(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  (void)pad;
  NvDsSrcBin* bin = (NvDsSrcBin*)u_data;
  if (!bin || (info->type & GST_PAD_PROBE_TYPE_EVENT_BOTH) == 0) {
    return GST_PAD_PROBE_OK;
  }

  GstEvent* event = GST_EVENT(info->data);
  if (GST_EVENT_TYPE(event) == GST_EVENT_EOS) {
    const bool is_playlist = (bin->uri_list && bin->num_uri_list >= 1);
    if (is_playlist) {
      // Decoded-pad probes coordinate all real URI EOS. Synthetic terminal EOS is pushed directly on tee src pads
      // and therefore bypasses this tee sink-pad safety net.
      return GST_PAD_PROBE_DROP;
    }
  }
  return GST_PAD_PROBE_OK;
}

static void decodebin_child_added(GstChildProxy* child_proxy, GObject* object, gchar* name, gpointer user_data) {
  NvDsSrcBin* bin = (NvDsSrcBin*)user_data;
  NvDsSourceConfig* config = bin->config;
  struct cudaDeviceProp prop = {0};
  cudaGetDeviceProperties(&prop, config->gpu_id);
  if (cudaGetDeviceProperties(&prop, config->gpu_id) != cudaSuccess) {
    NVGSTDS_ERR_MSG_V("Failed to get properties for GPU %d", config->gpu_id);
  }
  if (g_strrstr(name, "decodebin") == name) {
    g_signal_connect(G_OBJECT(object), "child-added", G_CALLBACK(decodebin_child_added), user_data);
  }
  if ((g_strrstr(name, "h264parse") == name) || (g_strrstr(name, "h265parse") == name)) {
    g_object_set(object, "config-interval", -1, NULL);
  }
  if (g_strrstr(name, "fakesink") == name) {
    g_object_set(object, "enable-last-sample", FALSE, NULL);
  }
  if (g_strrstr(name, "nvcuvid") == name) {
    g_object_set(object, "gpu-id", config->gpu_id, NULL);

    g_object_set(G_OBJECT(object), "cuda-memory-type", config->cuda_memory_type, NULL);

    g_object_set(object, "source-id", config->camera_id, NULL);
    g_object_set(object, "num-decode-surfaces", config->num_decode_surfaces, NULL);
    if (config->intra_decode_enable)
      g_object_set(object, "Intra-decode", config->intra_decode_enable, NULL);
  }
  if (g_strstr_len(name, -1, "omx") == name) {
    if (config->intra_decode_enable)
      g_object_set(object, "skip-frames", 2, NULL);
    g_object_set(object, "disable-dvfs", TRUE, NULL);
  }
  if (g_strstr_len(name, -1, "nvv4l2decoder") == name) {
    if (config->low_latency_mode)
      g_object_set(object, "low-latency-mode", TRUE, NULL);
    if (config->intra_decode_enable)
      g_object_set(object, "skip-frames", 2, NULL);
#ifdef __aarch64__
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(object), "enable-max-performance")) {
      g_object_set(object, "enable-max-performance", TRUE, NULL);
    }
#endif

    if (g_object_class_find_property(G_OBJECT_GET_CLASS(object), "gpu-id")) {
      g_object_set(object, "gpu-id", config->gpu_id, NULL);
    }
    if (g_object_class_find_property(G_OBJECT_GET_CLASS(object), "cuda_memory_type")) {
      g_object_set(G_OBJECT(object), "cuda_memory_type", config->cuda_memory_type, NULL);
    }
    g_object_set(object, "drop-frame-interval", config->drop_frame_interval, NULL);
    /* extract-sei-type5-data is a valid parameter for nvv4l2decoder
       on x86 and ARM_SBSA */
    if (!prop.integrated) {
      g_object_set(object, "extract-sei-type5-data", config->extract_sei_type5_data, NULL);
    }
    g_object_set(object, "num-extra-surfaces", config->num_extra_surfaces, NULL);

    /* Seek only if file is the source. */
    if (config->loop && g_strstr_len(config->uri, -1, "file:/") == config->uri) {
      NVGSTDS_ELEM_ADD_PROBE(
          bin->src_buffer_probe,
          GST_ELEMENT(object),
          "sink",
          restart_stream_buf_prob,
          (GstPadProbeType)(GST_PAD_PROBE_TYPE_EVENT_BOTH | GST_PAD_PROBE_TYPE_EVENT_FLUSH | GST_PAD_PROBE_TYPE_BUFFER),
          bin);
    }
  }

  // Playlist switching: install on any video decoder (not just nvv4l2decoder).
  if (!config->loop && bin->uri_list && bin->num_uri_list >= 1 && config->uri &&
      g_strstr_len(config->uri, -1, "file:/") == config->uri && !bin->src_buffer_probe) {
    GstElementFactory* factory = GST_ELEMENT_GET_CLASS(GST_ELEMENT(object))->elementfactory;
    const gchar* klass = factory ? gst_element_factory_get_klass(factory) : nullptr;
    const bool is_video_decoder = (klass && g_strrstr(klass, "Decoder") && g_strrstr(klass, "Video"));
    if (is_video_decoder) {
      NVGSTDS_ELEM_ADD_PROBE(
          bin->src_buffer_probe,
          GST_ELEMENT(object),
          "sink",
          uri_list_stream_buf_prob,
          (GstPadProbeType)(GST_PAD_PROBE_TYPE_EVENT_BOTH | GST_PAD_PROBE_TYPE_EVENT_FLUSH | GST_PAD_PROBE_TYPE_BUFFER),
          bin);
    }
  }
done:
  return;
}

gboolean link_uri_source_audio_src(NvDsSrcBin* bin, GstElement* sinkelem) {
  if (!bin || !bin->uri_audio_tee || !bin->bin || !sinkelem) {
    return FALSE;
  }

  GstPadTemplate* padtemplate =
      (GstPadTemplate*)gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(bin->uri_audio_tee), "src_%u");
  GstPad* tee_src_pad = gst_element_request_pad(bin->uri_audio_tee, padtemplate, NULL, NULL);
  if (!tee_src_pad) {
    NVGSTDS_ERR_MSG_V("Failed to get src pad from URI source audio tee");
    return FALSE;
  }

  const guint link_id = bin->uri_audio_link_count++;
  gchar ghost_name[64];
  g_snprintf(ghost_name, sizeof(ghost_name), "uri_audio_src_%u", link_id);
  GstPad* ghost_pad = gst_ghost_pad_new(ghost_name, tee_src_pad);
  gst_object_unref(tee_src_pad);
  if (!ghost_pad) {
    NVGSTDS_ERR_MSG_V("Failed to create URI source audio ghost pad");
    return FALSE;
  }
  if (!gst_element_add_pad(bin->bin, ghost_pad)) {
    NVGSTDS_ERR_MSG_V("Failed to add URI source audio ghost pad");
    gst_object_unref(ghost_pad);
    return FALSE;
  }

  gchar lift_name[96];
  g_snprintf(lift_name, sizeof(lift_name), "hmaudio_uri_%s_%u", GST_ELEMENT_NAME(bin->bin), link_id);
  return hm::connectElementsWithGhostPads(bin->bin, ghost_name, sinkelem, "sink", lift_name);
}

static void cb_newpad2(GstElement* decodebin, GstPad* pad, gpointer data) {
  GstCaps* caps = gst_pad_query_caps(pad, NULL);
  const GstStructure* str = gst_caps_get_structure(caps, 0);
  const gchar* name = gst_structure_get_name(str);

  if (!strncmp(name, "video", 5)) {
    NvDsSrcBin* bin = (NvDsSrcBin*)data;
    GstPad* sinkpad = gst_element_get_static_pad(bin->cap_filter, "sink");
    if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK) {
      NVGSTDS_ERR_MSG_V("Failed to link decodebin to pipeline");
    } else {
      NvDsSourceConfig* config = (NvDsSourceConfig*)g_object_get_data(G_OBJECT(bin->cap_filter), SRC_CONFIG_KEY);

      gst_structure_get_int(str, "width", &config->camera_width);
      gst_structure_get_int(str, "height", &config->camera_height);
      if (!config->frame_decimation)
        gst_structure_get_fraction(str, "framerate", &config->camera_fps_n, &config->camera_fps_d);

      GST_CAT_DEBUG(NVDS_APP, "Decodebin linked to pipeline");
    }
    gst_object_unref(sinkpad);
  }
  gst_caps_unref(caps);
}

static void cb_newpad3(GstElement* decodebin, GstPad* pad, gpointer data) {
  GstCaps* caps = gst_pad_query_caps(pad, NULL);
  const GstStructure* str = gst_caps_get_structure(caps, 0);
  const gchar* name = gst_structure_get_name(str);

  if (g_strrstr(name, "x-rtp")) {
    NvDsSrcBin* bin = (NvDsSrcBin*)data;
    GstPad* sinkpad = gst_element_get_static_pad(bin->depay, "sink");
    if (gst_pad_link(pad, sinkpad) != GST_PAD_LINK_OK) {
      NVGSTDS_ERR_MSG_V("Failed to link depay loader to rtsp src");
    }
    gst_object_unref(sinkpad);
  }
  gst_caps_unref(caps);
}

/* Returning FALSE from this callback will make rtspsrc ignore the stream.
 * Ignore audio and add the proper depay element based on codec. */
static gboolean cb_rtspsrc_select_stream(GstElement* rtspsrc, guint num, GstCaps* caps, gpointer user_data) {
  GstStructure* str = gst_caps_get_structure(caps, 0);
  const gchar* media = gst_structure_get_string(str, "media");
  const gchar* encoding_name = gst_structure_get_string(str, "encoding-name");
  gchar elem_name[50];
  NvDsSrcBin* bin = (NvDsSrcBin*)user_data;
  gboolean ret = FALSE;

  gboolean is_video = (!g_strcmp0(media, "video"));

  if (!is_video)
    return FALSE;

  /* Create and add depay element only if it is not created yet. */
  if (!bin->depay) {
    g_snprintf(elem_name, sizeof(elem_name), "depay_elem%d", bin->bin_id);

    /* Add the proper depay element based on codec. */
    if (!g_strcmp0(encoding_name, "H264")) {
      bin->depay = gst_element_factory_make("rtph264depay", elem_name);
      g_snprintf(elem_name, sizeof(elem_name), "h264parse_elem%d", bin->bin_id);
      bin->parser = gst_element_factory_make("h264parse", elem_name);
    } else if (!g_strcmp0(encoding_name, "H265")) {
      bin->depay = gst_element_factory_make("rtph265depay", elem_name);
      g_snprintf(elem_name, sizeof(elem_name), "h265parse_elem%d", bin->bin_id);
      bin->parser = gst_element_factory_make("h265parse", elem_name);
    } else {
      NVGSTDS_WARN_MSG_V("%s not supported", encoding_name);
      return FALSE;
    }

    if (!bin->depay) {
      NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
      return FALSE;
    }

    gst_bin_add_many(GST_BIN(bin->bin), bin->depay, bin->parser, NULL);

    NVGSTDS_LINK_ELEMENT(bin->depay, bin->parser);
    NVGSTDS_LINK_ELEMENT(bin->parser, bin->tee_rtsp_pre_decode);

    if (!gst_element_sync_state_with_parent(bin->depay)) {
      NVGSTDS_ERR_MSG_V("'%s' failed to sync state with parent", elem_name);
      return FALSE;
    }
    gst_element_sync_state_with_parent(bin->parser);
  }

  ret = TRUE;
done:
  return ret;
}

void destroy_smart_record_bin(gpointer data) {
  unsigned int i = 0;
  NvDsSrcBin* src_bin;
  NvDsSrcParentBin* pbin = (NvDsSrcParentBin*)data;

  g_return_if_fail(pbin);

  for (i = 0; i < pbin->num_bins; i++) {
    src_bin = &pbin->sub_bins[i];
    if (src_bin && src_bin->recordCtx)
      NvDsSRDestroy((NvDsSRContext*)src_bin->recordCtx);
  }
  pbin->num_bins = 0;
}

static gpointer smart_record_callback(NvDsSRRecordingInfo* info, gpointer userData) {
  static GMutex mutex;
  FILE* logfile = NULL;
  g_return_val_if_fail(info, NULL);

  g_mutex_lock(&mutex);
  logfile = fopen("smart_record.log", "a");
  if (logfile) {
    fprintf(
        logfile,
        "%d:%d:%d:%ldms:%s:%s\n",
        info->sessionId,
        info->width,
        info->height,
        info->duration,
        info->dirpath,
        info->filename);
    fclose(logfile);
  } else {
    g_print("Error in opeing smart record log file\n");
  }
  g_mutex_unlock(&mutex);

  return NULL;
}

/**
 * Function called at regular interval to start and stop video recording.
 * This is dummy implementation to show the usages of smart record APIs.
 * startTime and Duration can be adjusted as per usecase.
 */
static gboolean smart_record_event_generator(gpointer data) {
  NvDsSRSessionId sessId = 0;
  NvDsSrcBin* src_bin = (NvDsSrcBin*)data;
  guint startTime = 7;
  guint duration = 8;

  if (src_bin->config->smart_rec_duration >= 0)
    duration = src_bin->config->smart_rec_duration;

  if (src_bin->config->smart_rec_start_time >= 0)
    startTime = src_bin->config->smart_rec_start_time;

  if (src_bin->recordCtx && !src_bin->reconfiguring) {
    NvDsSRContext* ctx = (NvDsSRContext*)src_bin->recordCtx;
    if (ctx->recordOn) {
      NvDsSRStop(ctx, 0);
    } else {
      NvDsSRStart(ctx, &sessId, startTime, duration, NULL);
    }
  }
  return TRUE;
}

static void check_rtsp_reconnection_attempts(NvDsSrcBin* src_bin) {
  gboolean remove_probe = TRUE;
  guint i = 0;
  for (i = 0; i < src_bin->parent_bin->num_bins; i++) {
    if (src_bin->parent_bin->sub_bins[i].config->type != NV_DS_SOURCE_RTSP)
      continue;
    if (src_bin->parent_bin->sub_bins[i].have_eos &&
        (src_bin->parent_bin->sub_bins[i].rtsp_reconnect_interval_sec == 0 ||
         src_bin->parent_bin->sub_bins[i].rtsp_reconnect_attempts == 0)) {
      remove_probe = FALSE;
      break;
    }
    if (src_bin->parent_bin->sub_bins[i].num_rtsp_reconnects <=
        src_bin->parent_bin->sub_bins[i].rtsp_reconnect_attempts) {
      if (src_bin->parent_bin->sub_bins[i].rtsp_reconnect_interval_sec || !src_bin->parent_bin->sub_bins[i].have_eos) {
        remove_probe = FALSE;
        break;
      }
    }
  }

  if (remove_probe) {
    GstElement* pipeline = GST_ELEMENT_PARENT(GST_ELEMENT_PARENT(src_bin->bin));
    NVGSTDS_ELEM_REMOVE_PROBE(src_bin->parent_bin->nvstreammux_eosmonitor_probe, src_bin->parent_bin->streammux, "src");
    GST_ELEMENT_ERROR(
        pipeline,
        STREAM,
        FAILED,
        ("Reconnection attempts exceeded for all sources or EOS received."
         " Stopping pipeline"),
        (NULL));
  }
}

/**
 * Function called at regular interval to check if NV_DS_SOURCE_RTSP type
 * source in the pipeline is down / disconnected. This function try to
 * reconnect the source by resetting that source pipeline.
 */
static gboolean watch_source_status(gpointer data) {
  NvDsSrcBin* src_bin = (NvDsSrcBin*)data;
  struct timeval current_time;
  gettimeofday(&current_time, NULL);
  static struct timeval last_reset_time_global = {0, 0};
  gdouble time_diff_msec_since_last_reset = 1000.0 * (current_time.tv_sec - last_reset_time_global.tv_sec) +
      (current_time.tv_usec - last_reset_time_global.tv_usec) / 1000.0;

  if (src_bin->reconfiguring) {
    guint time_since_last_reconnect_sec = current_time.tv_sec - src_bin->last_reconnect_time.tv_sec;
    if (time_since_last_reconnect_sec >= SOURCE_RESET_INTERVAL_SEC) {
      if (time_diff_msec_since_last_reset > 3000) {
        if (src_bin->rtsp_reconnect_attempts == -1 ||
            ++src_bin->num_rtsp_reconnects <= src_bin->rtsp_reconnect_attempts) {
          last_reset_time_global = current_time;
          // source is still not up, reconfigure it again.
          reset_source_pipeline(src_bin);
        } else {
          GST_ELEMENT_WARNING(
              src_bin->bin,
              STREAM,
              FAILED,
              ("Number of RTSP reconnect attempts exceeded, stopping source: %d", src_bin->source_id),
              (NULL));

          check_rtsp_reconnection_attempts(src_bin);

          GstElement* send_event_element = NULL;
          if (src_bin->dewarper_bin.bin != NULL) {
            send_event_element = src_bin->dewarper_bin.bin;
          } else {
            send_event_element = src_bin->cap_filter1;
          }
          gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_start());
          gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_stop(TRUE));
          if (!gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_eos())) {
            GST_ERROR_OBJECT(send_event_element, "Interrupted, Reconnection event not sent");
          }
          if (gst_element_set_state(src_bin->bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE) {
            GST_ERROR_OBJECT(src_bin->bin, "Can't set source bin to NULL");
          }

          return FALSE;
        }
      }
    }
  } else {
    gint time_since_last_buf_sec = 0;
    g_mutex_lock(&src_bin->bin_lock);
    if (src_bin->last_buffer_time.tv_sec != 0) {
      time_since_last_buf_sec = current_time.tv_sec - src_bin->last_buffer_time.tv_sec;
    }
    g_mutex_unlock(&src_bin->bin_lock);

    // Reset source bin if no buffers are received in the last
    // `rtsp_reconnect_interval_sec` seconds.
    if (src_bin->rtsp_reconnect_interval_sec > 0 && time_since_last_buf_sec >= src_bin->rtsp_reconnect_interval_sec) {
      if (time_diff_msec_since_last_reset > 3000) {
        if (src_bin->rtsp_reconnect_attempts == -1 ||
            ++src_bin->num_rtsp_reconnects <= src_bin->rtsp_reconnect_attempts) {
          last_reset_time_global = current_time;

          NVGSTDS_WARN_MSG_V(
              "No data from source %d since last %u sec. Trying reconnection",
              src_bin->bin_id,
              time_since_last_buf_sec);
          reset_source_pipeline(src_bin);
        } else {
          GST_ELEMENT_WARNING(
              src_bin->bin,
              STREAM,
              FAILED,
              ("Number of RTSP reconnect attempts exceeded, stopping source: %d", src_bin->source_id),
              (NULL));

          check_rtsp_reconnection_attempts(src_bin);

          GstElement* send_event_element = NULL;
          if (src_bin->dewarper_bin.bin != NULL) {
            send_event_element = src_bin->dewarper_bin.bin;
          } else {
            send_event_element = src_bin->cap_filter1;
          }
          gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_start());
          gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_stop(TRUE));
          if (!gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_eos())) {
            GST_ERROR_OBJECT(send_event_element, "Interrupted, Reconnection event not sent");
          }
          if (gst_element_set_state(src_bin->bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE) {
            GST_ERROR_OBJECT(src_bin->bin, "Can't set source bin to NULL");
          }

          return FALSE;
        }
      }
    }
  }
  return TRUE;
}

/**
 * Function called at regular interval when source bin is
 * changing state async. This function watches the state of
 * the source bin and sets it to PLAYING if the state of source
 * bin stops at PAUSED when changing state ASYNC.
 */
static gboolean watch_source_async_state_change(gpointer data) {
  NvDsSrcBin* src_bin = (NvDsSrcBin*)data;
  GstState state = GST_STATE_NULL, pending = GST_STATE_NULL;
  GstStateChangeReturn ret;

  ret = gst_element_get_state(src_bin->bin, &state, &pending, 0);

  GST_CAT_DEBUG(
      NVDS_APP,
      "Bin %d %p: state:%s pending:%s ret:%s",
      src_bin->bin_id,
      src_bin,
      gst_element_state_get_name(state),
      gst_element_state_get_name(pending),
      gst_element_state_change_return_get_name(ret));

  // Bin is still changing state ASYNC. Wait for some more time.
  if (ret == GST_STATE_CHANGE_ASYNC)
    return TRUE;

  // Bin state change failed / failed to get state
  if (ret == GST_STATE_CHANGE_FAILURE) {
    src_bin->async_state_watch_running = FALSE;
    return FALSE;
  }
  // Bin successfully changed state to PLAYING. Stop watching state
  if (state == GST_STATE_PLAYING) {
    src_bin->reconfiguring = FALSE;
    src_bin->async_state_watch_running = FALSE;
    src_bin->num_rtsp_reconnects = 0;
    return FALSE;
  }
  // Bin has stopped ASYNC state change but has not gone into
  // PLAYING. Expliclity set state to PLAYING and keep watching
  // state
  gst_element_set_state(src_bin->bin, GST_STATE_PLAYING);

  return TRUE;
}

/**
 * Probe function to monitor data output from rtspsrc.
 */
static GstPadProbeReturn rtspsrc_monitor_probe_func(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  NvDsSrcBin* bin = (NvDsSrcBin*)u_data;
  if (info->type & GST_PAD_PROBE_TYPE_BUFFER) {
    g_mutex_lock(&bin->bin_lock);
    gettimeofday(&bin->last_buffer_time, NULL);
    bin->have_eos = FALSE;
    g_mutex_unlock(&bin->bin_lock);
  }
  if (info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
    if (GST_EVENT_TYPE(info->data) == GST_EVENT_EOS) {
      bin->have_eos = TRUE;
      check_rtsp_reconnection_attempts(bin);
    }
  }
  return GST_PAD_PROBE_OK;
}

/**
 * Probe function to drop EOS events from nvstreammux when RTSP sources
 * are being used so that app does not quit from EOS in case of RTSP
 * connection errors and tries to reconnect.
 */
static GstPadProbeReturn nvstreammux_eosmonitor_probe_func(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  if (info->type & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
    GstEvent* event = (GstEvent*)info->data;
    if (GST_EVENT_TYPE(event) == GST_EVENT_EOS)
      return GST_PAD_PROBE_DROP;
  }
  return GST_PAD_PROBE_OK;
}

static gboolean create_rtsp_src_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  NvDsSRContext* ctx = NULL;
  gboolean ret = FALSE;
  gchar elem_name[50];
  bin->config = config;
  GstCaps* caps = NULL;
  GstCapsFeatures* feature = NULL;

  bin->latency = config->latency;
  bin->udp_buffer_size = config->udp_buffer_size;
  bin->rtsp_reconnect_interval_sec = config->rtsp_reconnect_interval_sec;
  bin->rtsp_reconnect_attempts = config->rtsp_reconnect_attempts;
  bin->num_rtsp_reconnects = 0;

  g_snprintf(elem_name, sizeof(elem_name), "src_elem%d", bin->bin_id);
  bin->src_elem = gst_element_factory_make("rtspsrc", elem_name);
  if (!bin->src_elem) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  g_signal_connect(G_OBJECT(bin->src_elem), "select-stream", G_CALLBACK(cb_rtspsrc_select_stream), bin);

  if (config->udp_buffer_size) {
    g_object_set(G_OBJECT(bin->src_elem), "udp-buffer-size", config->udp_buffer_size, NULL);
  }

  g_object_set(G_OBJECT(bin->src_elem), "location", config->uri, NULL);
  g_object_set(G_OBJECT(bin->src_elem), "latency", config->latency, NULL);
  g_object_set(G_OBJECT(bin->src_elem), "drop-on-latency", TRUE, NULL);
  configure_source_for_ntp_sync(bin->src_elem);

  // 0x4 for TCP and 0x7 for All (UDP/UDP-MCAST/TCP)
  if ((config->select_rtp_protocol == GST_RTSP_LOWER_TRANS_TCP) ||
      (config->select_rtp_protocol ==
       (GST_RTSP_LOWER_TRANS_UDP | GST_RTSP_LOWER_TRANS_UDP_MCAST | GST_RTSP_LOWER_TRANS_TCP))) {
    g_object_set(G_OBJECT(bin->src_elem), "protocols", config->select_rtp_protocol, NULL);
    GST_DEBUG_OBJECT(
        bin->src_elem, "RTP Protocol=0x%x (0x4=TCP and 0x7=UDP,TCP,UDPMCAST)----\n", config->select_rtp_protocol);
  }
  g_signal_connect(G_OBJECT(bin->src_elem), "pad-added", G_CALLBACK(cb_newpad3), bin);

  g_snprintf(elem_name, sizeof(elem_name), "tee_rtsp_elem%d", bin->bin_id);
  bin->tee_rtsp_pre_decode = gst_element_factory_make("tee", elem_name);
  if (!bin->tee_rtsp_pre_decode) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  g_snprintf(elem_name, sizeof(elem_name), "tee_rtsp_post_decode_elem%d", bin->bin_id);
  bin->tee_rtsp_post_decode = gst_element_factory_make("tee", elem_name);
  if (!bin->tee_rtsp_post_decode) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  if (config->smart_record) {
    NvDsSRInitParams params = {0};
    params.containerType = (NvDsSRContainerType)config->smart_rec_container;
    if (config->start_rec_file_prefix)
      params.fileNamePrefix = g_strdup_printf("%s_%d", config->start_rec_file_prefix, config->camera_id);
    params.dirpath = config->start_rec_dir_path;
    params.cacheSize = config->smart_rec_cache_size;
    params.defaultDuration = config->smart_rec_def_duration;
    params.callback = smart_record_callback;
    if (NvDsSRCreate(&ctx, &params) != NVDSSR_STATUS_OK) {
      NVGSTDS_ERR_MSG_V("Failed to create smart record bin");
      g_free(params.fileNamePrefix);
      goto done;
    }
    g_free(params.fileNamePrefix);
    gst_bin_add(GST_BIN(bin->bin), ctx->recordbin);
    bin->recordCtx = (gpointer)ctx;
  }

  g_snprintf(elem_name, sizeof(elem_name), "dec_que%d", bin->bin_id);
  bin->dec_que = gst_element_factory_make("queue", elem_name);
  if (!bin->dec_que) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  if (bin->rtsp_reconnect_interval_sec > 0) {
    NVGSTDS_ELEM_ADD_PROBE(
        bin->rtspsrc_monitor_probe, bin->dec_que, "sink", rtspsrc_monitor_probe_func, GST_PAD_PROBE_TYPE_BUFFER, bin);
    install_mux_eosmonitor_probe = TRUE;
  } else {
    NVGSTDS_ELEM_ADD_PROBE(
        bin->rtspsrc_monitor_probe,
        bin->dec_que,
        "sink",
        rtspsrc_monitor_probe_func,
        GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        bin);
  }

  g_snprintf(elem_name, sizeof(elem_name), "decodebin_elem%d", bin->bin_id);
  bin->decodebin = gst_element_factory_make("decodebin", elem_name);
  if (!bin->decodebin) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  g_signal_connect(G_OBJECT(bin->decodebin), "pad-added", G_CALLBACK(cb_newpad2), bin);
  g_signal_connect(G_OBJECT(bin->decodebin), "child-added", G_CALLBACK(decodebin_child_added), bin);

  g_snprintf(elem_name, sizeof(elem_name), "src_que%d", bin->bin_id);
  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_QUEUE, elem_name);
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
    goto done;
  }

  g_mutex_init(&bin->bin_lock);
  bin->bin_lock_initialized = TRUE;
  if (config->dewarper_config.enable) {
    if (!create_dewarper_bin(&config->dewarper_config, &bin->dewarper_bin)) {
      g_print("Failed to create dewarper bin \n");
      goto done;
    }
    gst_bin_add_many(
        GST_BIN(bin->bin),
        bin->src_elem,
        bin->tee_rtsp_pre_decode,
        bin->dec_que,
        bin->decodebin,
        bin->cap_filter,
        bin->tee_rtsp_post_decode,
        bin->dewarper_bin.bin,
        NULL);
  } else {
    g_snprintf(elem_name, sizeof(elem_name), "nvvidconv_elem%d", bin->bin_id);
    bin->nvvidconv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, elem_name);
    if (!bin->nvvidconv) {
      NVGSTDS_ERR_MSG_V("Could not create element 'nvvidconv_elem'");
      goto done;
    }
    g_object_set(
        G_OBJECT(bin->nvvidconv), "gpu-id", config->gpu_id, "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
    /* For Jetson, with copy-hw=1 and memory-type=nvbuf-mem-surface-array,
       cudaMemcopy fail is observed. This is a WAR till root cause is fixed */
    g_object_set(G_OBJECT(bin->nvvidconv), "copy-hw", 2, NULL);
#endif

    if (config->video_format) {
      caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, config->video_format, NULL);
    } else {
      caps = gst_caps_new_empty_simple("video/x-raw");
    }
    feature = gst_caps_features_new("memory:NVMM", NULL);
    gst_caps_set_features(caps, 0, feature);

    bin->cap_filter1 = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter_nvvidconv");
    if (!bin->cap_filter1) {
      NVGSTDS_ERR_MSG_V("Could not create 'queue'");
      goto done;
    }

    g_object_set(G_OBJECT(bin->cap_filter1), "caps", caps, NULL);
    gst_caps_unref(caps);
    gst_bin_add_many(
        GST_BIN(bin->bin),
        bin->src_elem,
        bin->tee_rtsp_pre_decode,
        bin->dec_que,
        bin->decodebin,
        bin->cap_filter,
        bin->tee_rtsp_post_decode,
        bin->nvvidconv,
        bin->cap_filter1,
        NULL);
  }

  link_element_to_tee_src_pad(bin->tee_rtsp_pre_decode, bin->dec_que);
  NVGSTDS_LINK_ELEMENT(bin->dec_que, bin->decodebin);

  if (ctx)
    link_element_to_tee_src_pad(bin->tee_rtsp_pre_decode, ctx->recordbin);

  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->tee_rtsp_post_decode);
  if (config->dewarper_config.enable) {
    link_element_to_tee_src_pad(bin->tee_rtsp_post_decode, bin->dewarper_bin.bin);
    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->dewarper_bin.bin, "src");
  } else {
    link_element_to_tee_src_pad(bin->tee_rtsp_post_decode, bin->nvvidconv);
    NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->cap_filter1);
    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter1, "src");
  }

  ret = TRUE;

  g_timeout_add(1000, watch_source_status, bin);

  // Enable local start / stop events in addition to the one
  // received from the server.
  if (config->smart_record == 2) {
    if (bin->config->smart_rec_interval)
      g_timeout_add(bin->config->smart_rec_interval * 1000, smart_record_event_generator, bin);
    else
      g_timeout_add(10000, smart_record_event_generator, bin);
  }

  GST_CAT_DEBUG(NVDS_APP, "Decode bin created. Waiting for a new pad from decodebin to link");

done:

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

static gboolean create_audiodecode_src_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  gboolean ret = FALSE;
  guint const MAX_CAPS_LEN = 256;
  gchar caps_audio_resampler[MAX_CAPS_LEN];
  GstCaps* caps = NULL;
  bin->config = config;

  config->live_source = FALSE;

  if (config->type == NV_DS_SOURCE_AUDIO_WAV) {
    bin->src_elem = gst_element_factory_make(NVDS_ELEM_SRC_MULTIFILE, "src_elem");
    if (!bin->src_elem) {
      NVGSTDS_ERR_MSG_V("Could not create element 'src_elem'");
      goto done;
    }

    g_object_set(G_OBJECT(bin->src_elem), "location", config->uri, NULL);
    g_object_set(G_OBJECT(bin->src_elem), "loop", config->loop, NULL);

    bin->decodebin = gst_element_factory_make(NVDS_ELEM_WAVPARSE, "decodebin_elem");
    if (!bin->decodebin) {
      NVGSTDS_ERR_MSG_V("Could not create element 'decodebin_elem'");
      goto done;
    }
    g_object_set(G_OBJECT(bin->decodebin), "ignore-length", config->loop, NULL);
  } else if (config->type == NV_DS_SOURCE_ALSA_SRC) {
    bin->src_elem = gst_element_factory_make(NVDS_ELEM_SRC_ALSA, "src_elem");
    if (!bin->src_elem) {
      NVGSTDS_ERR_MSG_V("Could not create element 'src_elem'");
      goto done;
    }
    if (config->alsa_device) {
      g_object_set(G_OBJECT(bin->src_elem), "device", config->alsa_device, NULL);
    }
  } else {
    NVGSTDS_ERR_MSG_V("Source Type (%d) not supported\n", config->type);
    goto done;
  }

  bin->audio_converter = gst_element_factory_make("audioconvert", "audio-convert");
  if (!bin->audio_converter) {
    NVGSTDS_ERR_MSG_V("Could not create 'audioconvert'");
    goto done;
  }

  bin->audio_resample = gst_element_factory_make("audioresample", "audio-resample");
  if (!bin->audio_resample) {
    NVGSTDS_ERR_MSG_V("Could not create 'audioresample'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter_audioresample");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Could not create src_cap_filter_audioresample");
    goto done;
  }

  if (snprintf(caps_audio_resampler, MAX_CAPS_LEN, "audio/x-raw, rate=%d", config->input_audio_rate) <= 0) {
    NVGSTDS_ERR_MSG_V("Could not create caps to force rate=%d", config->input_audio_rate);
    goto done;
  }
  caps = gst_caps_from_string(caps_audio_resampler);
  g_object_set(G_OBJECT(bin->cap_filter), "caps", caps, NULL);
  gst_caps_unref(caps);

  if (config->type == NV_DS_SOURCE_AUDIO_WAV) {
    gst_bin_add_many(
        GST_BIN(bin->bin),
        bin->src_elem,
        bin->decodebin,
        bin->audio_converter,
        bin->audio_resample,
        bin->cap_filter,
        NULL);

    gst_element_link_many(
        bin->src_elem, bin->decodebin, bin->audio_converter, bin->audio_resample, bin->cap_filter, NULL);
  } else if (config->type == NV_DS_SOURCE_ALSA_SRC) {
    gst_bin_add_many(
        GST_BIN(bin->bin), bin->src_elem, bin->audio_converter, bin->audio_resample, bin->cap_filter, NULL);

    gst_element_link_many(bin->src_elem, bin->audio_converter, bin->audio_resample, bin->cap_filter, NULL);
  }

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter, "src");

  ret = TRUE;

  GST_CAT_DEBUG(NVDS_APP, "Decode bin created. Waiting for a new pad from decodebin to link");

done:

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

static gboolean create_uridecode_src_bin_audio(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  gboolean ret = FALSE;
  guint const MAX_CAPS_LEN = 256;
  gchar caps_audio_resampler[MAX_CAPS_LEN];
  GstCaps* caps = NULL;
  bin->config = config;

  bin->src_elem = gst_element_factory_make(NVDS_ELEM_SRC_URI, "src_elem");
  if (!bin->src_elem) {
    NVGSTDS_ERR_MSG_V("Could not create element 'src_elem'");
    goto done;
  }
  bin->latency = config->latency;
  bin->udp_buffer_size = config->udp_buffer_size;

  if (g_strrstr(config->uri, "file:/")) {
    config->live_source = FALSE;
  }
  if (g_strrstr(config->uri, "rtsp://") == config->uri) {
    configure_source_for_ntp_sync(bin->src_elem);
  }

  g_object_set(G_OBJECT(bin->src_elem), "uri", config->uri, NULL);
  g_signal_connect(G_OBJECT(bin->src_elem), "pad-added", G_CALLBACK(cb_newpad_audio), bin);

  bin->audio_converter = gst_element_factory_make(NVDS_ELEM_AUDIO_CONV, "audioconv_elem");
  if (!bin->audio_converter) {
    NVGSTDS_ERR_MSG_V("Could not create element audio_converter");
    goto done;
  }

  bin->audio_resample = gst_element_factory_make(NVDS_ELEM_AUDIO_RESAMPLER, "audioresampler_elem");
  if (!bin->audio_resample) {
    NVGSTDS_ERR_MSG_V("Could not create element audio_resample");
    goto done;
  }

  if (config->input_audio_rate) {
    bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter_audioresample");
    if (!bin->cap_filter) {
      NVGSTDS_ERR_MSG_V("Could not create src_cap_filter_audioresample");
      goto done;
    }

    if (snprintf(caps_audio_resampler, MAX_CAPS_LEN, "audio/x-raw, rate=%d", config->input_audio_rate) <= 0) {
      NVGSTDS_ERR_MSG_V("Could not create caps to force rate=%d", config->input_audio_rate);
      goto done;
    }
    caps = gst_caps_from_string(caps_audio_resampler);
    g_object_set(G_OBJECT(bin->cap_filter), "caps", caps, NULL);
    gst_caps_unref(caps);
    gst_bin_add(GST_BIN(bin->bin), bin->cap_filter);
  }
  gst_bin_add_many(GST_BIN(bin->bin), bin->src_elem, bin->audio_converter, bin->audio_resample, NULL);

  NVGSTDS_LINK_ELEMENT(bin->audio_converter, bin->audio_resample);

  if (bin->cap_filter) {
    NVGSTDS_LINK_ELEMENT(bin->audio_resample, bin->cap_filter);
    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter, "src");
  } else {
    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->audio_resample, "src");
  }

  ret = TRUE;

  GST_CAT_DEBUG(NVDS_APP, "Decode bin created. Waiting for a new pad from decodebin to link");

done:

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

static absl::StatusOr<std::vector<int>> camera_chapter_transforms(
    const NvDsSrcBin& bin,
    const NvDsSourceConfig& config) {
  // Native method order is shared with nvvideoconvert's flip-method property.
  constexpr hm::media::DisplayTransform corrections[] = {
      {},
      {true, {false, true}},
      {false, {true, true}},
      {true, {true, false}},
      {false, {true, false}},
      {true, {true, true}},
      {false, {false, true}},
      {true, {}}};
  if (config.camera_input_flip < 0 || config.camera_input_flip >= int(std::size(corrections)))
    return absl::InvalidArgumentError("Invalid camera input flip method");
  const auto after = corrections[config.camera_input_flip];
  std::vector<int> methods;
  for (guint i = 0; i < std::max(1U, bin.num_uri_list); ++i) {
    const char* uri = bin.num_uri_list ? bin.uri_list[i] : config.uri;
    hm::media::DisplayTransform display;
    if (uri && g_str_has_prefix(uri, "file:")) {
      std::unique_ptr<gchar, decltype(&g_free)> filename(g_filename_from_uri(uri, nullptr, nullptr), g_free);
      if (filename && g_file_test(filename.get(), G_FILE_TEST_IS_REGULAR)) {
        auto metadata = hm::stitching::ReadCameraDisplayTransform(filename.get());
        if (!metadata.ok())
          return metadata.status();
        display = *metadata;
      }
    }
    methods.push_back(display.followedBy(after).nvFlipMethod());
  }
  return methods;
}

GstElement* make_uri_decode_element(NvDsSrcBin* bin) {
  auto* element = gst_element_factory_make(NVDS_ELEM_SRC_URI, "src_elem");
  if (element) {
    g_signal_connect(element, "child-added", G_CALLBACK(decodebin_child_added), bin);
    g_signal_connect(element, "source-setup", G_CALLBACK(cb_sourcesetup), bin);
  }
  return element;
}

static gboolean create_uridecode_src_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  gboolean ret = FALSE;
  GstCaps* caps = NULL;
  GstCapsFeatures* feature = NULL;
  bin->config = config;
  absl::StatusOr<std::vector<int>> chapter_transforms;
  const bool packed10 = config->stitch_input_width && g_strcmp0(config->video_format, "RGB10A2_LE") == 0;
  const char* converter = NVDS_ELEM_VIDEO_CONV;
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  if (packed10)
    converter = hm::deepstream::kDsxVideoConvertElement;
#endif

  bin->src_elem = make_uri_decode_element(bin);
  if (!bin->src_elem) {
    NVGSTDS_ERR_MSG_V("Could not create element 'src_elem'");
    goto done;
  }

  if (config->dewarper_config.enable) {
    if (!create_dewarper_bin(&config->dewarper_config, &bin->dewarper_bin)) {
      g_print("Creating Dewarper bin failed \n");
      goto done;
    }
  }
  bin->latency = config->latency;
  bin->udp_buffer_size = config->udp_buffer_size;

  // Initialize optional playlist support before setting properties on uridecodebin.
  init_uri_playlist(bin, config);
  if (bin->uri_list && bin->num_uri_list > 1) {
    g_object_set_data_full(
        G_OBJECT(bin->bin), "hstream-uri-capture-pool-drain", new hm::UriPlaylistCapturePoolDrain, [](gpointer data) {
          delete static_cast<hm::UriPlaylistCapturePoolDrain*>(data);
        });
  }

  if (g_strrstr(config->uri, "file:/")) {
    config->live_source = FALSE;
  }
  if (g_strrstr(config->uri, "rtsp://") == config->uri) {
    configure_source_for_ntp_sync(bin->src_elem);
  }

  g_object_set(G_OBJECT(bin->src_elem), "uri", config->uri, NULL);
  g_signal_connect(G_OBJECT(bin->src_elem), "pad-added", G_CALLBACK(cb_newpad), bin);
  g_signal_connect(G_OBJECT(bin->src_elem), "no-more-pads", G_CALLBACK(cb_no_more_pads), bin);
  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_QUEUE, "queue");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Could not create 'queue'");
    goto done;
  }

  bin->nvvidconv = gst_element_factory_make(converter, "nvvidconv_elem");
  if (!bin->nvvidconv) {
    NVGSTDS_ERR_MSG_V("Could not create element 'nvvidconv_elem'");
    goto done;
  }

  g_object_set(
      G_OBJECT(bin->nvvidconv), "gpu-id", config->gpu_id, "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  /* For Jetson, with copy-hw=1 and memory-type=nvbuf-mem-surface-array,
     cudaMemcopy fail is observed. This is a WAR till root cause is fixed */
  g_object_set(G_OBJECT(bin->nvvidconv), "copy-hw", 2, NULL);
#endif

  if (config->stitch_converter_buffers)
    g_object_set(G_OBJECT(bin->nvvidconv), "output-buffers", config->stitch_converter_buffers, NULL);
  if (packed10) {
    g_object_set(G_OBJECT(bin->nvvidconv), "compute-hw", 1, NULL);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
    g_object_set(G_OBJECT(bin->nvvidconv), "nvbuf-memory-type", NVBUF_MEM_CUDA_DEVICE, NULL);
#endif
  }
  if (config->video_format) {
    caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, config->video_format, NULL);
  } else {
    caps = gst_caps_new_empty_simple("video/x-raw");
  }
  if (config->stitch_input_width)
    gst_caps_set_simple(
        caps, "width", G_TYPE_INT, config->stitch_input_width, "height", G_TYPE_INT, config->stitch_input_height, NULL);
  feature = gst_caps_features_new("memory:NVMM", NULL);
  gst_caps_set_features(caps, 0, feature);

  bin->cap_filter1 = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "src_cap_filter_nvvidconv");
  if (!bin->cap_filter1) {
    NVGSTDS_ERR_MSG_V("Could not create 'queue'");
    goto done;
  }

  g_object_set(G_OBJECT(bin->cap_filter1), "caps", caps, NULL);
  gst_caps_unref(caps);

  g_object_set_data(G_OBJECT(bin->cap_filter), SRC_CONFIG_KEY, config);

  gst_bin_add_many(GST_BIN(bin->bin), bin->src_elem, bin->cap_filter, bin->nvvidconv, bin->cap_filter1, NULL);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->cap_filter1, "src");

  bin->fakesink = gst_element_factory_make("fakesink", "src_fakesink");
  if (!bin->fakesink) {
    NVGSTDS_ERR_MSG_V("Could not create 'src_fakesink'");
    goto done;
  }

  bin->fakesink_queue = gst_element_factory_make("queue", "fakequeue");
  if (!bin->fakesink_queue) {
    NVGSTDS_ERR_MSG_V("Could not create 'fakequeue'");
    goto done;
  }

  bin->tee = gst_element_factory_make("tee", NULL);
  if (!bin->tee) {
    NVGSTDS_ERR_MSG_V("Could not create 'tee'");
    goto done;
  }
  bin->uri_audio_tee = gst_element_factory_make("tee", "uri_audio_tee");
  if (!bin->uri_audio_tee) {
    NVGSTDS_ERR_MSG_V("Could not create 'uri_audio_tee'");
    goto done;
  }
  g_object_set(G_OBJECT(bin->uri_audio_tee), "allow-not-linked", TRUE, NULL);
  NVGSTDS_ELEM_ADD_PROBE(
      bin->uri_audio_probe,
      bin->uri_audio_tee,
      "sink",
      uri_list_audio_event_probe,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      bin);
  gst_bin_add_many(GST_BIN(bin->bin), bin->fakesink, bin->tee, bin->fakesink_queue, bin->uri_audio_tee, NULL);

  NVGSTDS_LINK_ELEMENT(bin->fakesink_queue, bin->fakesink);

  // Both the source-preview tap and the stitch/dewarp branch consume these pixels.
  bin->camera_input_flip = nullptr;
  chapter_transforms = camera_chapter_transforms(*bin, *config);
  if (!chapter_transforms.ok()) {
    NVGSTDS_ERR_MSG_V(
        "Cannot configure camera display orientation: %s", chapter_transforms.status().ToString().c_str());
    goto done;
  }
  if (std::any_of(chapter_transforms->begin(), chapter_transforms->end(), [](int method) { return method != 0; })) {
    bin->camera_input_flip = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "camera_input_flip");
    if (!bin->camera_input_flip)
      goto done;
    g_object_set(
        bin->camera_input_flip,
        "gpu-id",
        config->gpu_id,
        "flip-method",
        chapter_transforms->front(),
        "disable-passthrough",
        TRUE,
        "nvbuf-memory-type",
        config->nvbuf_memory_type,
        NULL);
    g_object_set_data_full(
        G_OBJECT(bin->camera_input_flip),
        "hstream-camera-transforms",
        new std::vector<int>(std::move(*chapter_transforms)),
        [](gpointer p) { delete static_cast<std::vector<int>*>(p); });
    gst_bin_add(GST_BIN(bin->bin), bin->camera_input_flip);
    NVGSTDS_LINK_ELEMENT(bin->camera_input_flip, bin->tee);
  }
  if (config->dewarper_config.enable) {
    gst_bin_add_many(GST_BIN(bin->bin), bin->dewarper_bin.bin, NULL);
    NVGSTDS_LINK_ELEMENT(bin->tee, bin->dewarper_bin.bin);
    NVGSTDS_LINK_ELEMENT(bin->dewarper_bin.bin, bin->cap_filter);
  } else {
    link_element_to_tee_src_pad(bin->tee, bin->cap_filter);
  }
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->nvvidconv);
  NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->cap_filter1);
  link_element_to_tee_src_pad(bin->tee, bin->fakesink_queue);

  g_object_set(G_OBJECT(bin->fakesink), "sync", FALSE, "async", FALSE, NULL);
  g_object_set(G_OBJECT(bin->fakesink), "enable-last-sample", FALSE, NULL);

  ret = TRUE;

  GST_CAT_DEBUG(NVDS_APP, "Decode bin created. Waiting for a new pad from decodebin to link");

done:

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

gboolean create_audio_source_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  static guint bin_cnt = 0;
  gchar bin_name[64];

  g_snprintf(bin_name, 64, "src_bin_%d", bin_cnt++);
  bin->bin = gst_bin_new(bin_name);
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'src_bin'");
    return FALSE;
  }

  if (!create_audiodecode_src_bin(config, bin)) {
    return FALSE;
  }
  bin->live_source = config->live_source;

  GST_CAT_DEBUG(NVDS_APP, "Source bin created");

  return TRUE;
}

gboolean create_source_bin(NvDsSourceConfig* config, NvDsSrcBin* bin) {
  static guint bin_cnt = 0;
  gchar bin_name[64];
  g_snprintf(bin_name, 64, "src_bin_%d", bin_cnt++);
  bin->bin = gst_bin_new(bin_name);
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'src_bin'");
    return FALSE;
  }

  switch (config->type) {
    case NV_DS_SOURCE_CAMERA_V4L2:
      if (!create_camera_source_bin(config, bin)) {
        return FALSE;
      }
      break;
    case NV_DS_SOURCE_URI:
    case NV_DS_SOURCE_URI_MULTIPLE:
      if (!create_uridecode_src_bin(config, bin)) {
        return FALSE;
      }
      bin->live_source = config->live_source;
      break;
    case NV_DS_SOURCE_RTSP:
      if (!create_rtsp_src_bin(config, bin)) {
        return FALSE;
      }
      break;
    default:
      NVGSTDS_ERR_MSG_V("Source type not yet implemented!\n");
      return FALSE;
  }
  set_videoconvert_params(config, bin);
  GST_CAT_DEBUG(NVDS_APP, "Source bin created");

  return TRUE;
}

gboolean create_multi_source_bin(guint num_sub_bins, NvDsSourceConfig* configs, NvDsSrcParentBin* bin) {
  gboolean ret = FALSE;
  guint i = 0;
  guint uri_playlist_source_count = 0;
  guint enabled_source_count = 0;
  const gchar* streammux_factory = NVDS_ELEM_STREAM_MUX;

  for (i = 0; i < num_sub_bins; ++i) {
    enabled_source_count += configs[i].enable != FALSE;
    const gboolean has_explicit_playlist = configs[i].uri_list && *configs[i].uri_list;
    if (configs[i].enable && (configs[i].type == NV_DS_SOURCE_URI_MULTIPLE || has_explicit_playlist)) {
      ++uri_playlist_source_count;
    }
  }

  bin->reset_thread = NULL;
  if (bin->uri_playlist_barrier_initialized) {
    g_cond_clear(&bin->uri_playlist_barrier_cond);
    g_mutex_clear(&bin->uri_playlist_barrier_mutex);
  }
  g_mutex_init(&bin->uri_playlist_barrier_mutex);
  g_cond_init(&bin->uri_playlist_barrier_cond);
  bin->uri_playlist_barrier_initialized = TRUE;
  bin->uri_playlist_next_frame_sequence = 0;
  bin->uri_playlist_paired_video_end = GST_CLOCK_TIME_NONE;
  bin->uri_playlist_frame_limit = 0;
  bin->has_uri_playlist = uri_playlist_source_count > 0;
  bin->uri_playlist_exact_pairing_enabled = uri_playlist_source_count == 2;
  bin->uri_playlist_terminal = FALSE;
  bin->uri_playlist_barrier_failed = FALSE;
  bin->uri_playlist_delivery_aborted = FALSE;
  // A run that was torn down mid-suspension never got to release it, and this
  // parent bin is reused across pipeline rebuilds. Starting the new barrier with
  // a reason still held would leave the clock stopped for the whole next run.
  bin->uri_playlist_wait_suspend_mask = 0;
  bin->uri_playlist_calibration_depth = 0;
  bin->uri_playlist_operator_selection_depth = 0;
  bin->uri_playlist_calibration_finished_us = 0;
  bin->uri_playlist_pause_started_us = 0;
  bin->uri_playlist_paused_us = 0;
  bin->uri_playlist_initial_offsets_configured = FALSE;
  bin->uri_playlist_initial_seek_pending = FALSE;
  bin->uri_playlist_initial_seek_fallback_ns = 0;

  bin->bin = gst_bin_new("multi_src_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create element 'multi_src_bin'");
    goto done;
  }

  g_object_set(bin->bin, "message-forward", TRUE, NULL);

  // Recorded inputs retain every frame, including single-source playback.
  // The two-camera decoder rendezvous remains independent of mux selection.
  bin->lossless_nvstreammux = FALSE;
  if (uri_playlist_source_count == 2 ||
      (uri_playlist_source_count > 0 && uri_playlist_source_count == enabled_source_count)) {
    if (!register_hstream_lossless_nvstreammux()) {
      NVGSTDS_ERR_MSG_V("Failed to register the lossless URI-playlist stream mux");
      goto done;
    }
    streammux_factory = "hstreamlosslessmux";
    bin->lossless_nvstreammux = TRUE;
  }
  bin->streammux = gst_element_factory_make(streammux_factory, "src_bin_muxer");
  if (!bin->streammux) {
    std::cout << "Could not create element " << streammux_factory
              << ", are all plugins registered properly, or possible libyaml-cpp.so.7 is not installed?" << std::endl;
    NVGSTDS_ERR_MSG_V("Failed to create element 'src_bin_muxer'");
    goto done;
  }
  gst_bin_add(GST_BIN(bin->bin), bin->streammux);

  for (i = 0; i < num_sub_bins; i++) {
    if (!configs[i].enable) {
      continue;
    }

    gchar elem_name[50];
    g_snprintf(elem_name, sizeof(elem_name), "src_sub_bin%d", i);
    bin->sub_bins[i].bin = gst_bin_new(elem_name);
    if (!bin->sub_bins[i].bin) {
      NVGSTDS_ERR_MSG_V("Failed to create '%s'", elem_name);
      goto done;
    }

    bin->sub_bins[i].bin_id = bin->sub_bins[i].source_id = i;
    configs[i].live_source = TRUE;
    bin->live_source = TRUE;
    bin->sub_bins[i].eos_done = TRUE;
    bin->sub_bins[i].reset_done = TRUE;

    bin->sub_bins[i].parent_bin = bin;

    switch (configs[i].type) {
      case NV_DS_SOURCE_CAMERA_CSI:
      case NV_DS_SOURCE_CAMERA_V4L2:
        if (!create_camera_source_bin(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        break;
      case NV_DS_SOURCE_URI:
      case NV_DS_SOURCE_URI_MULTIPLE:
        if (!create_uridecode_src_bin(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        bin->live_source = configs[i].live_source;
        break;
      case NV_DS_SOURCE_RTSP:
        if (!create_rtsp_src_bin(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        break;
      case NV_DS_SOURCE_AUDIO_WAV:
        if (!create_audio_source_bin(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        break;
      case NV_DS_SOURCE_AUDIO_URI:
        if (!create_uridecode_src_bin_audio(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        bin->live_source = configs->live_source;
        break;
      case NV_DS_SOURCE_ALSA_SRC:
        if (!create_audio_source_bin(&configs[i], &bin->sub_bins[i])) {
          return FALSE;
        }
        break;
      default:
        NVGSTDS_ERR_MSG_V("Source type not yet implemented!\n");
        return FALSE;
    }
    set_videoconvert_params(&configs[i], &bin->sub_bins[i]);
    gst_bin_add(GST_BIN(bin->bin), bin->sub_bins[i].bin);
    // print_pads(bin->streammux);
    // print_pads(bin->sub_bins[i].bin);
    if (!link_element_to_streammux_sink_pad(bin->streammux, bin->sub_bins[i].bin, i)) {
      NVGSTDS_ERR_MSG_V("source %d cannot be linked to mux's sink pad %p\n", i, bin->streammux);
      goto done;
    }
    if (bin->uri_playlist_exact_pairing_enabled && bin->sub_bins[i].uri_list) {
      gchar mux_sink_pad_name[32];
      g_snprintf(mux_sink_pad_name, sizeof(mux_sink_pad_name), "sink_%u", i);
      GstPad* mux_sink_pad = gst_element_get_static_pad(bin->streammux, mux_sink_pad_name);
      const gulong probe_id = mux_sink_pad
          ? gst_pad_add_probe(
                mux_sink_pad, GST_PAD_PROBE_TYPE_BUFFER, uri_playlist_mux_sink_buffer_probe, &bin->sub_bins[i], nullptr)
          : 0;
      if (mux_sink_pad) {
        gst_object_unref(mux_sink_pad);
      }
      if (probe_id == 0) {
        NVGSTDS_ERR_MSG_V("Could not monitor source %d delivery to nvstreammux\n", i);
        goto done;
      }
    }

    bin->num_bins++;
  }
  if (!configure_lossless_uri_playlist_mux(bin)) {
    goto done;
  }
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->streammux, "src");

  if (install_mux_eosmonitor_probe) {
    NVGSTDS_ELEM_ADD_PROBE(
        bin->nvstreammux_eosmonitor_probe,
        bin->streammux,
        "src",
        nvstreammux_eosmonitor_probe_func,
        GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        bin);
  }

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

gboolean configure_uri_playlist_initial_offsets(
    NvDsSrcParentBin* bin,
    guint64 left_video_offset_ns,
    guint64 right_video_offset_ns,
    guint audio_source_id,
    guint64 start_time_ns,
    std::string* error) {
  if (error) {
    *error = "Could not configure initial camera offsets before lossless sequence admission began";
  }
  if (!bin || !bin->uri_playlist_exact_pairing_enabled || bin->num_bins != 2 || audio_source_id >= bin->num_bins) {
    return FALSE;
  }
  GstState state = GST_STATE_VOID_PENDING;
  GstState pending = GST_STATE_VOID_PENDING;
  (void)gst_element_get_state(bin->bin, &state, &pending, 0);
  if (state > GST_STATE_READY || (pending != GST_STATE_VOID_PENDING && pending > GST_STATE_READY)) {
    return FALSE;
  }
  const guint64 video_offsets[2] = {left_video_offset_ns, right_video_offset_ns};
  const auto* clock = bin->sub_bins[0].config;
  const bool mixed_rates =
      clock && clock->frame_decimation > 0 && bin->sub_bins[1].config && bin->sub_bins[1].config->frame_decimation > 0;
  guint64 pair_index = 0;
  if (mixed_rates) {
    if (clock->camera_fps_n <= 0 || clock->camera_fps_d <= 0)
      return FALSE;
    const guint64 unit = guint64(clock->camera_fps_d) * GST_SECOND;
    pair_index = gst_util_uint64_scale_ceil(start_time_ns, clock->camera_fps_n, unit);
    start_time_ns = gst_util_uint64_scale(pair_index, unit, clock->camera_fps_n);
  }
  if (video_offsets[0] > G_MAXUINT64 - start_time_ns || video_offsets[1] > G_MAXUINT64 - start_time_ns) {
    return FALSE;
  }
  struct InitialChapterPlan {
    guint index{0};
    GstClockTime skipped_base{0};
    GstClockTime target{0};
    GstClockTime origin{0};
  } plans[2];
  for (guint source_id = 0; source_id < 2; ++source_id) {
    NvDsSrcBin* source = &bin->sub_bins[source_id];
    GstClockTime target = video_offsets[source_id] + start_time_ns;
    if (mixed_rates) {
      const auto* config = source->config;
      const guint64 rate = guint64(clock->camera_fps_n) * config->frame_decimation;
      const guint64 unit = guint64(clock->camera_fps_d) * GST_SECOND;
      // Native trims are stored as truncated nanoseconds. Recover the frame
      // containing the trim, including an exact boundary truncated by <1 ns.
      if (video_offsets[source_id] == G_MAXUINT64)
        return FALSE;
      const auto begin = gst_util_uint64_scale_ceil(video_offsets[source_id] + 1, rate, unit) - 1;
      if (pair_index > (G_MAXUINT64 - begin) / config->frame_decimation)
        return FALSE;
      target = gst_util_uint64_scale(begin + pair_index * config->frame_decimation, unit, rate);
    }
    plans[source_id].target = target;
    while (plans[source_id].index < source->num_uri_list) {
      bool matroska = false;
      const GstClockTime duration = hm::uri_playlist_internal::discover_uri_playlist_duration(
          source->uri_list[plans[source_id].index], mixed_rates ? &plans[source_id].origin : nullptr, &matroska);
      // Seek at or before the target keyframe. The decoded trim uses the
      // actual track PTS even if an early audio track changes segment zero.
      if (matroska)
        plans[source_id].origin = 0;
      if (!GST_CLOCK_TIME_IS_VALID(duration) || duration > G_MAXUINT64 - plans[source_id].skipped_base) {
        break;
      }
      if (plans[source_id].skipped_base + duration > target) {
        break;
      }
      if (plans[source_id].index + 1 == source->num_uri_list) {
        // Starting at or beyond permanent camera EOS can never create exact pair zero.
        if (error) {
          gchar* message = g_strdup_printf(
              "Requested start %" GST_TIME_FORMAT " with camera %u offset %" GST_TIME_FORMAT
              " reaches or exceeds that recording's duration %" GST_TIME_FORMAT
              ". Set Start within the recording; times use HH:MM:SS.",
              GST_TIME_ARGS(start_time_ns),
              source_id + 1,
              GST_TIME_ARGS(video_offsets[source_id]),
              GST_TIME_ARGS(plans[source_id].skipped_base + duration));
          *error = message;
          g_free(message);
        }
        return FALSE;
      }
      plans[source_id].skipped_base += duration;
      ++plans[source_id].index;
    }
  }
  for (const auto& plan : plans) {
    if (!GST_CLOCK_TIME_IS_VALID(plan.origin) || plan.target - plan.skipped_base > G_MAXINT64 - plan.origin)
      return FALSE;
  }
  gboolean configured = FALSE;
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const gboolean pristine = !bin->uri_playlist_initial_offsets_configured && !bin->uri_playlist_terminal &&
      bin->uri_playlist_next_frame_sequence == 0 && !GST_CLOCK_TIME_IS_VALID(bin->uri_playlist_paired_video_end);
  if (pristine) {
    configured = TRUE;
    for (guint source_id = 0; source_id < 2; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      if (!source->uri_list || source->uri_list_decoded_frame_count != 0 ||
          source->uri_list_initial_positioned_frame_count != 0 ||
          source->uri_list_mux_delivered_sequence != G_MAXUINT64 ||
          source->uri_list_frame_ready_sequence != G_MAXUINT64 ||
          GST_CLOCK_TIME_IS_VALID(source->uri_list_released_video_end) ||
          GST_CLOCK_TIME_IS_VALID(source->uri_playlist_video_origin_ns)) {
        configured = FALSE;
        break;
      }
    }
  }
  if (configured) {
    if (error) {
      error->clear();
    }
    for (guint source_id = 0; source_id < 2; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      source->uri_playlist_initial_video_offset_ns = plans[source_id].target;
      source->uri_playlist_initial_audio_offset_ns =
          source_id == audio_source_id ? video_offsets[source_id] + start_time_ns : 0;
      source->uri_playlist_video_origin_ns = GST_CLOCK_TIME_NONE;
      source->uri_playlist_audio_origin_ns =
          source_id == audio_source_id ? video_offsets[source_id] + start_time_ns : 0;
      source->uri_list_index = plans[source_id].index;
      source->uri_playlist_initial_uri_index = plans[source_id].index;
      source->uri_playlist_initial_skipped_base_ns = plans[source_id].skipped_base;
      source->uri_playlist_initial_seek_ns =
          plans[source_id].target - plans[source_id].skipped_base + plans[source_id].origin;
      source->prev_accumulated_base = plans[source_id].skipped_base;
      source->accumulated_base = plans[source_id].skipped_base;
      g_free(source->config->uri);
      source->config->uri = g_strdup(source->uri_list[plans[source_id].index]);
    }
    bin->uri_playlist_initial_offsets_configured = configured;
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  if (configured) {
    for (guint source_id = 0; source_id < 2; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      g_object_set(G_OBJECT(source->src_elem), "uri", source->config->uri, NULL);
    }
  }
  return configured;
}

gboolean set_uri_playlist_frame_limit(NvDsSrcParentBin* bin, guint64 frames) {
  if (!bin || !bin->uri_playlist_barrier_initialized || !bin->uri_playlist_exact_pairing_enabled || frames == 0) {
    return FALSE;
  }
  if (bin->bin) {
    GstState state = GST_STATE_VOID_PENDING;
    GstState pending = GST_STATE_VOID_PENDING;
    (void)gst_element_get_state(bin->bin, &state, &pending, 0);
    if (state > GST_STATE_READY || (pending != GST_STATE_VOID_PENDING && pending > GST_STATE_READY)) {
      return FALSE;
    }
  }
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  // A bound counts from pair zero, so it is set before the barrier has committed one.
  const gboolean pristine = !bin->uri_playlist_terminal && bin->uri_playlist_next_frame_sequence == 0;
  if (pristine) {
    bin->uri_playlist_frame_limit = frames;
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  return pristine;
}

UriPlaylistFrameLimitState uri_playlist_frame_limit_state(NvDsSrcParentBin* bin, guint64* frames) {
  if (frames) {
    *frames = 0;
  }
  if (!bin || !bin->uri_playlist_barrier_initialized) {
    return URI_PLAYLIST_FRAMES_UNBOUNDED;
  }
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const guint64 limit = bin->uri_playlist_frame_limit;
  if (frames) {
    *frames = limit;
  }
  UriPlaylistFrameLimitState state = URI_PLAYLIST_FRAMES_UNBOUNDED;
  if (limit != 0) {
    // A pair is committed at the barrier while a camera thread may still be between the barrier and its mux
    // sink pad, and the audio up to the pair's end may not have left its gate. Retiring the readers in that
    // window could flush one half of the last pair, or cut the audio short of it.
    const std::vector<NvDsSrcBin*> sources = uri_playlist_sources(bin);
    const GstClockTime frontier = bin->uri_playlist_paired_video_end;
    const bool delivered =
        uri_playlist_frame_limit_committed_locked(bin) && !sources.empty() &&
        std::all_of(sources.begin(), sources.end(), [limit, frontier](const NvDsSrcBin* source) {
          const bool video = source->uri_list_mux_delivered_sequence != G_MAXUINT64 &&
              source->uri_list_mux_delivered_sequence + 1 >= limit;
          const bool audio = source->uri_audio_link_count == 0 || source->uri_audio_eos_seen ||
              (source->uri_list_pads_complete && !source->uri_audio_has_pad) ||
              (GST_CLOCK_TIME_IS_VALID(source->uri_audio_gate_end) && source->uri_audio_gate_end >= frontier);
          return video && audio;
        });
    state = delivered ? URI_PLAYLIST_FRAMES_DELIVERED : URI_PLAYLIST_FRAMES_PENDING;
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  return state;
}

gboolean configure_uri_playlist_initial_position(NvDsSrcParentBin* bin, guint64 start_time_ns) {
  if (!bin || bin->uri_playlist_exact_pairing_enabled || bin->num_bins == 0 || start_time_ns == 0) {
    return FALSE;
  }
  GstState state = GST_STATE_VOID_PENDING;
  GstState pending = GST_STATE_VOID_PENDING;
  (void)gst_element_get_state(bin->bin, &state, &pending, 0);
  if (state > GST_STATE_READY || (pending != GST_STATE_VOID_PENDING && pending > GST_STATE_READY)) {
    return FALSE;
  }

  struct InitialChapterPlan {
    guint index{0};
    GstClockTime skipped_base{0};
  } plans[MAX_SOURCE_BINS];
  for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
    NvDsSrcBin* source = &bin->sub_bins[source_id];
    if (!source->uri_list || source->num_uri_list == 0 || !source->config) {
      return FALSE;
    }
    while (plans[source_id].index < source->num_uri_list) {
      const GstClockTime duration =
          hm::uri_playlist_internal::discover_uri_playlist_duration(source->uri_list[plans[source_id].index]);
      if (!GST_CLOCK_TIME_IS_VALID(duration) || duration > G_MAXUINT64 - plans[source_id].skipped_base) {
        return FALSE;
      }
      if (plans[source_id].skipped_base + duration > start_time_ns) {
        break;
      }
      if (plans[source_id].index + 1 == source->num_uri_list) {
        return FALSE;
      }
      plans[source_id].skipped_base += duration;
      ++plans[source_id].index;
    }
  }

  gboolean configured = FALSE;
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const gboolean pristine = !bin->uri_playlist_initial_offsets_configured && !bin->uri_playlist_terminal &&
      bin->uri_playlist_next_frame_sequence == 0 && !GST_CLOCK_TIME_IS_VALID(bin->uri_playlist_paired_video_end);
  if (pristine) {
    configured = TRUE;
    for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      if (source->uri_list_decoded_frame_count != 0 || source->uri_list_initial_positioned_frame_count != 0 ||
          source->uri_list_mux_delivered_sequence != G_MAXUINT64 ||
          source->uri_list_frame_ready_sequence != G_MAXUINT64 ||
          GST_CLOCK_TIME_IS_VALID(source->uri_list_released_video_end) ||
          GST_CLOCK_TIME_IS_VALID(source->uri_playlist_video_origin_ns)) {
        configured = FALSE;
        break;
      }
    }
  }
  if (configured) {
    for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      source->uri_playlist_initial_video_offset_ns = start_time_ns;
      source->uri_playlist_initial_audio_offset_ns = start_time_ns;
      source->uri_playlist_video_origin_ns = GST_CLOCK_TIME_NONE;
      source->uri_playlist_audio_origin_ns = start_time_ns;
      source->uri_list_index = plans[source_id].index;
      source->uri_playlist_initial_uri_index = plans[source_id].index;
      source->uri_playlist_initial_skipped_base_ns = plans[source_id].skipped_base;
      source->uri_playlist_initial_seek_ns = start_time_ns - plans[source_id].skipped_base;
      source->prev_accumulated_base = plans[source_id].skipped_base;
      source->accumulated_base = plans[source_id].skipped_base;
      g_free(source->config->uri);
      source->config->uri = g_strdup(source->uri_list[plans[source_id].index]);
    }
    bin->uri_playlist_initial_offsets_configured = TRUE;
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);

  if (configured) {
    for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
      NvDsSrcBin* source = &bin->sub_bins[source_id];
      g_object_set(G_OBJECT(source->src_elem), "uri", source->config->uri, NULL);
    }
  }
  return configured;
}

gboolean arm_uri_playlist_initial_seeks(NvDsSrcParentBin* bin, gboolean hold_for_publication) {
  if (!bin || (!hold_for_publication && !bin->uri_playlist_initial_offsets_configured))
    return FALSE;
  if (!bin->uri_playlist_initial_offsets_configured) {
    // A zero-trim rewind only needs the decoded-pad gate. Configuring
    // offsets here would rewrite segments and alter the original A/V origin.
    if (!bin->has_uri_playlist || !bin->num_bins)
      return TRUE;
    for (guint i = 0; i < bin->num_bins; ++i)
      if (!bin->sub_bins[i].uri_list || !bin->sub_bins[i].num_uri_list)
        return TRUE;
  }
  if (!bin->uri_playlist_barrier_initialized)
    return FALSE;
  gboolean can_arm = TRUE;
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const gboolean pristine = !bin->uri_playlist_terminal && bin->uri_playlist_next_frame_sequence == 0 &&
      !GST_CLOCK_TIME_IS_VALID(bin->uri_playlist_paired_video_end);
  if (pristine) {
    for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
      const NvDsSrcBin* source = &bin->sub_bins[source_id];
      if (source->uri_list_decoded_frame_count != 0 || source->uri_list_initial_positioned_frame_count != 0 ||
          source->uri_list_mux_delivered_sequence != G_MAXUINT64 ||
          source->uri_list_frame_ready_sequence != G_MAXUINT64 ||
          GST_CLOCK_TIME_IS_VALID(source->uri_list_released_video_end) ||
          GST_CLOCK_TIME_IS_VALID(source->uri_playlist_video_origin_ns)) {
        can_arm = FALSE;
        break;
      }
    }
  } else {
    can_arm = FALSE;
  }
  if (can_arm) {
    // A rewind or an exact chapter boundary needs no physical seek, but
    // still needs its first decoded buffers held for the new observer.
    bin->uri_playlist_initial_seek_pending = hold_for_publication;
    bin->uri_playlist_initial_seek_fallback_ns = 0;
    for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
      bin->uri_playlist_initial_seek_pending =
          bin->uri_playlist_initial_seek_pending || bin->sub_bins[source_id].uri_playlist_initial_seek_ns > 0;
    }
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  return can_arm;
}

static void release_uri_playlist_initial_seek_blockers(NvDsSrcParentBin* parent) {
  if (!parent || !parent->uri_playlist_barrier_initialized) {
    return;
  }
  struct Blocker {
    GstPad* pad;
    gulong probe_id;
  };
  std::vector<Blocker> blockers;
  g_mutex_lock(&parent->uri_playlist_barrier_mutex);
  parent->uri_playlist_initial_seek_pending = FALSE;
  for (guint source_id = 0; source_id < parent->num_bins; ++source_id) {
    NvDsSrcBin* source = &parent->sub_bins[source_id];
    if (source->uri_playlist_initial_seek_video_pad && source->uri_playlist_initial_seek_video_probe != 0) {
      blockers.push_back({source->uri_playlist_initial_seek_video_pad, source->uri_playlist_initial_seek_video_probe});
    }
    source->uri_playlist_initial_seek_video_pad = nullptr;
    source->uri_playlist_initial_seek_video_probe = 0;
    if (source->uri_playlist_initial_seek_audio_pad && source->uri_playlist_initial_seek_audio_probe != 0) {
      blockers.push_back({source->uri_playlist_initial_seek_audio_pad, source->uri_playlist_initial_seek_audio_probe});
    }
    source->uri_playlist_initial_seek_audio_pad = nullptr;
    source->uri_playlist_initial_seek_audio_probe = 0;
  }
  g_mutex_unlock(&parent->uri_playlist_barrier_mutex);
  for (const Blocker& blocker : blockers) {
    gst_pad_remove_probe(blocker.pad, blocker.probe_id);
    gst_object_unref(blocker.pad);
  }
}

static gboolean fail_uri_playlist_decoder_recovery(
    NvDsSrcParentBin* parent,
    NvDsSrcBin* source,
    guint source_id,
    const char* reason) {
  cancel_uri_playlist_source(source, TRUE);
  release_uri_playlist_initial_seek_blockers(parent);
  GST_ELEMENT_ERROR(
      source->src_elem,
      STREAM,
      FAILED,
      ("Could not rebuild NVIDIA decoder after URI-playlist seek"),
      ("source=%u: %s", source_id, reason));
  return TRUE;
}

gboolean seek_uri_playlist_initial_positions(NvDsSrcParentBin* bin) {
  if (!bin || !bin->uri_playlist_barrier_initialized) {
    return FALSE;
  }
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const gboolean pending = bin->uri_playlist_initial_seek_pending;
  gboolean ready = pending;
  for (guint source_id = 0; source_id < bin->num_bins && ready; ++source_id) {
    const NvDsSrcBin* source = &bin->sub_bins[source_id];
    GstPad* sinkpad = uri_video_input_pad(source);
    GstPad* peer = sinkpad ? gst_pad_get_peer(sinkpad) : nullptr;
    ready = peer && peer == source->uri_playlist_initial_seek_video_pad &&
        source->uri_playlist_initial_seek_video_probe != 0;
    if (peer) {
      gst_object_unref(peer);
    }
    if (sinkpad) {
      gst_object_unref(sinkpad);
    }
  }
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  if (!pending) {
    return bin->uri_playlist_initial_offsets_configured;
  }
  if (!ready) {
    return FALSE;
  }
  for (guint source_id = 0; source_id < bin->num_bins; ++source_id) {
    NvDsSrcBin* source = &bin->sub_bins[source_id];
    if (source->uri_playlist_initial_seek_ns == 0) {
      continue;
    }
    GstElement* hardware_decoder = nullptr;
    if (source->src_elem) {
      g_mutex_lock(&source->uri_decode_pad_selection_mutex);
      hardware_decoder =
          static_cast<GstElement*>(g_object_get_data(G_OBJECT(source->src_elem), "hstream-uri-playlist-video-decoder"));
      if (hardware_decoder) {
        gst_object_ref(hardware_decoder);
      }
      g_mutex_unlock(&source->uri_decode_pad_selection_mutex);
    }
    const gboolean inject_failure = source_id == 0 && g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_FAIL_ONCE") &&
        g_atomic_int_compare_and_exchange(&uri_playlist_initial_seek_failure_injected, FALSE, TRUE);
    const auto seek_selected_video = [&]() {
      // An element seek holds the URI bin's state lock while flush-stop posts
      // reset-time/latency messages to ancestors. An async parent transition
      // can hold its state lock and wait for this URI bin, deadlocking both.
      // Send the same upstream seek through the selected decoded video pad.
      // Refresh the peer for the second seek after decoder restart/relink.
      g_mutex_lock(&bin->uri_playlist_barrier_mutex);
      GstPad* sinkpad = uri_video_input_pad(source);
      GstPad* peer = sinkpad ? gst_pad_get_peer(sinkpad) : nullptr;
      if (peer && peer != source->uri_playlist_initial_seek_video_pad) {
        gst_object_unref(peer);
        peer = nullptr;
      }
      if (sinkpad)
        gst_object_unref(sinkpad);
      g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
      if (!peer)
        return FALSE;
      const gboolean result = gst_pad_send_event(
          peer,
          gst_event_new_seek(
              1.0,
              GST_FORMAT_TIME,
              static_cast<GstSeekFlags>(GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT | GST_SEEK_FLAG_SNAP_BEFORE),
              GST_SEEK_TYPE_SET,
              static_cast<gint64>(source->uri_playlist_initial_seek_ns),
              GST_SEEK_TYPE_NONE,
              GST_CLOCK_TIME_NONE));
      gst_object_unref(peer);
      return result;
    };
    gboolean accelerated = !inject_failure && source->src_elem && seek_selected_video();
    if (accelerated && hardware_decoder) {
      // nvv4l2decoder can retain a partially initialized 8K HEVC output surface after a flushing seek performed once
      // preroll has reached the decoded pad. The first seek positions the demuxer; retire the selected hardware
      // decoder, restart it under its parent, then repeat the seek so the pristine decoder begins at that keyframe.
      const gboolean stopped = gst_element_set_state(hardware_decoder, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE;
      const gboolean inject_restart_failure = g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_DECODER_RESTART_FAIL_ONCE") &&
          g_atomic_int_compare_and_exchange(&uri_playlist_decoder_restart_failure_injected, FALSE, TRUE);
      const gboolean restarted =
          stopped && !inject_restart_failure && gst_element_sync_state_with_parent(hardware_decoder);
      if (!restarted) {
        gst_object_unref(hardware_decoder);
        return fail_uri_playlist_decoder_recovery(bin, source, source_id, "decoder state restart failed");
      }
      const gboolean reseeked = seek_selected_video();
      gst_object_unref(hardware_decoder);
      hardware_decoder = nullptr;
      if (!reseeked) {
        return fail_uri_playlist_decoder_recovery(bin, source, source_id, "post-restart keyframe seek failed");
      }
      g_print("URI-playlist source %u reset NVIDIA decoder after preroll seek\n", source_id);
    }
    if (hardware_decoder) {
      gst_object_unref(hardware_decoder);
    }
    if (!accelerated) {
      g_mutex_lock(&bin->uri_playlist_barrier_mutex);
      bin->uri_playlist_initial_seek_fallback_ns =
          std::max(bin->uri_playlist_initial_seek_fallback_ns, source->uri_playlist_initial_seek_ns);
      g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
      g_printerr(
          "Could not accelerate URI-playlist source %u to chapter-local position %" GST_TIME_FORMAT
          "; falling back to exact decoded trimming\n",
          source_id,
          GST_TIME_ARGS(source->uri_playlist_initial_seek_ns));
      continue;
    }
    g_print(
        "URI-playlist source %u selected chapter %u at local position %" GST_TIME_FORMAT "\n",
        source_id,
        source->uri_playlist_initial_uri_index,
        GST_TIME_ARGS(source->uri_playlist_initial_seek_ns));
    if (const gchar* delay_value = g_getenv("HM_TEST_URI_PLAYLIST_INITIAL_SEEK_INTER_SOURCE_DELAY_MS")) {
      gchar* end = nullptr;
      const guint64 delay_ms = g_ascii_strtoull(delay_value, &end, 10);
      if (end && *end == '\0' && delay_ms > 0 && delay_ms <= 5000) {
        g_usleep(delay_ms * 1000);
      }
    }
  }
  release_uri_playlist_initial_seek_blockers(bin);
  return TRUE;
}

guint64 uri_playlist_initial_seek_fallback_ns(NvDsSrcParentBin* bin) {
  if (!bin || !bin->uri_playlist_barrier_initialized) {
    return 0;
  }
  g_mutex_lock(&bin->uri_playlist_barrier_mutex);
  const guint64 fallback_ns = bin->uri_playlist_initial_seek_fallback_ns;
  g_mutex_unlock(&bin->uri_playlist_barrier_mutex);
  return fallback_ns;
}

static void set_properties_nvuribin(GstElement* element_, NvDsSourceConfig const* config) {
  GstElementFactory* factory = GST_ELEMENT_GET_CLASS(element_)->elementfactory;
  if (!g_strcmp0(GST_OBJECT_NAME(factory), "nvurisrcbin"))
    g_object_set(element_, "uri", config->uri, NULL);
  g_object_set(element_, "num-extra-surfaces", config->num_extra_surfaces, NULL);
  if (config->gpu_id)
    g_object_set(element_, "gpu-id", config->gpu_id, NULL);
  g_object_set(element_, "cuda_memory_type", config->cuda_memory_type, NULL);
  g_object_set(element_, "low-latency-mode", config->low_latency_mode, NULL);
  if (config->drop_frame_interval)
    g_object_set(element_, "drop-frame-interval", config->drop_frame_interval, NULL);
  if (config->extract_sei_type5_data)
    g_object_set(element_, "extract-sei-type5-data", config->extract_sei_type5_data, NULL);
  if (config->select_rtp_protocol)
    g_object_set(element_, "select-rtp-protocol", config->select_rtp_protocol, NULL);
  if (config->loop)
    g_object_set(element_, "file-loop", config->loop, NULL);
  if (config->smart_record)
    g_object_set(element_, "smart-record", config->smart_record, NULL);
  if (config->smart_rec_cache_size)
    g_object_set(element_, "smart-rec-cache", config->smart_rec_cache_size, NULL);
  if (config->smart_rec_container)
    g_object_set(element_, "smart-rec-container", config->smart_rec_container, NULL);
  if (config->smart_rec_def_duration)
    g_object_set(element_, "smart-rec-default-duration", config->smart_rec_def_duration, NULL);
  if (config->rtsp_reconnect_interval_sec) {
    g_object_set(element_, "rtsp-reconnect-interval", config->rtsp_reconnect_interval_sec, NULL);
    g_object_set(element_, "rtsp-reconnect-attempts", config->rtsp_reconnect_attempts, NULL);
  }
  if (config->latency)
    g_object_set(element_, "latency", config->latency, NULL);
  if (config->udp_buffer_size)
    g_object_set(element_, "udp-buffer-size", config->udp_buffer_size, NULL);
}

gboolean create_nvmultiurisrcbin_bin(guint num_sub_bins, NvDsSourceConfig* configs, NvDsSrcParentBin* bin) {
  gboolean ret = FALSE;
  guint i = 0;

  bin->reset_thread = NULL;

  bin->bin = gst_bin_new("multiuri_src_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create element 'multiuri_src_bin'");
    goto done;
  }

  g_object_set(bin->bin, "message-forward", TRUE, NULL);

  bin->nvmultiurisrcbin = bin->streammux = gst_element_factory_make(NVDS_ELEM_NVMULTIURISRCBIN, "src_nvmultiurisrcbin");
  if (!bin->streammux) {
    NVGSTDS_ERR_MSG_V("Failed to create element 'src_nvmultiurisrcbin'");
    goto done;
  }
  gst_bin_add(GST_BIN(bin->bin), bin->streammux);

  /** set properties for the nvurisrcbin if atleast one uri was provided */
  for (i = 0; i < num_sub_bins; i++) {
    if (!configs[i].enable) {
      continue;
    }
    set_properties_nvuribin(bin->nvmultiurisrcbin, &configs[i]);
  }
  if (num_sub_bins == 0) {
    set_properties_nvuribin(bin->nvmultiurisrcbin, configs);
  }

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->streammux, "src");

  if (install_mux_eosmonitor_probe) {
    NVGSTDS_ELEM_ADD_PROBE(
        bin->nvstreammux_eosmonitor_probe,
        bin->streammux,
        "src",
        nvstreammux_eosmonitor_probe_func,
        GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        bin);
  }

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

gboolean reset_source_pipeline(gpointer data) {
  NvDsSrcBin* src_bin = (NvDsSrcBin*)data;
  GstState state = GST_STATE_NULL, pending = GST_STATE_NULL;
  GstStateChangeReturn ret;

  g_mutex_lock(&src_bin->bin_lock);
  gettimeofday(&src_bin->last_buffer_time, NULL);
  gettimeofday(&src_bin->last_reconnect_time, NULL);
  g_mutex_unlock(&src_bin->bin_lock);

  GstElement* send_event_element = NULL;
  if (src_bin->dewarper_bin.bin != NULL) {
    send_event_element = src_bin->dewarper_bin.bin;
  } else {
    send_event_element = src_bin->cap_filter1;
  }
  gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_start());
  gst_element_send_event(GST_ELEMENT(send_event_element), gst_event_new_flush_stop(TRUE));
  if (gst_element_set_state(src_bin->bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE) {
    GST_ERROR_OBJECT(src_bin->bin, "Can't set source bin to NULL");
    return FALSE;
  }
  NVGSTDS_INFO_MSG_V("Resetting source %d", src_bin->bin_id);

  GST_CAT_INFO(NVDS_APP, "Reset source pipeline %s %p\n,", __func__, src_bin);
  if (!gst_element_sync_state_with_parent(src_bin->bin)) {
    GST_ERROR_OBJECT(src_bin->bin, "Couldn't sync state with parent");
  }

  if (src_bin->parser != NULL) {
    if (!gst_element_send_event(GST_ELEMENT(src_bin->parser), gst_nvevent_new_stream_reset(0)))
      GST_ERROR_OBJECT(src_bin->parser, "Interrupted, Reconnection event not sent");
  }

  ret = gst_element_get_state(src_bin->bin, &state, &pending, 0);

  GST_CAT_DEBUG(
      NVDS_APP,
      "Bin %d %p: state:%s pending:%s ret:%s",
      src_bin->bin_id,
      src_bin,
      gst_element_state_get_name(state),
      gst_element_state_get_name(pending),
      gst_element_state_change_return_get_name(ret));

  if (ret == GST_STATE_CHANGE_ASYNC || ret == GST_STATE_CHANGE_NO_PREROLL) {
    if (!src_bin->async_state_watch_running)
      g_timeout_add(20, watch_source_async_state_change, src_bin);
    src_bin->async_state_watch_running = TRUE;
    src_bin->reconfiguring = TRUE;
  } else if (ret == GST_STATE_CHANGE_SUCCESS && state == GST_STATE_PLAYING) {
    src_bin->reconfiguring = FALSE;
  }
  return FALSE;
}

gboolean set_source_to_playing(gpointer data) {
  NvDsSrcBin* subBin = (NvDsSrcBin*)data;
  if (subBin->reconfiguring) {
    gst_element_set_state(subBin->bin, GST_STATE_PLAYING);
    GST_CAT_INFO(NVDS_APP, "Reconfiguring %s  %p\n,", __func__, subBin);

    subBin->reconfiguring = FALSE;
  }
  return FALSE;
}

gpointer reset_encodebin(gpointer data) {
  NvDsSrcBin* src_bin = (NvDsSrcBin*)data;
  g_usleep(10000);
  GST_CAT_INFO(NVDS_APP, "Reset called %s %p\n,", __func__, src_bin);

  GST_CAT_INFO(NVDS_APP, "Reset setting null for sink %s %p\n,", __func__, src_bin);
  src_bin->reset_done = TRUE;

  return NULL;
}

void release_uri_playlist_generation_state(NvDsSrcParentBin* source_bin) {
  if (!source_bin) {
    return;
  }
  for (guint i = 0; i < MAX_SOURCE_BINS; ++i) {
    NvDsSrcBin* source = &source_bin->sub_bins[i];
    if (source->uri_list) {
      for (guint uri_index = 0; uri_index < source->num_uri_list; ++uri_index) {
        g_free(source->uri_list[uri_index]);
      }
      g_free(source->uri_list);
      source->uri_list = nullptr;
      source->num_uri_list = 0;
    }
    if (source->uri_playlist_mutex_initialized) {
      g_mutex_clear(&source->uri_playlist_mutex);
      source->uri_playlist_mutex_initialized = FALSE;
    }
    if (source->uri_decode_pad_selection_mutex_initialized) {
      g_mutex_clear(&source->uri_decode_pad_selection_mutex);
      source->uri_decode_pad_selection_mutex_initialized = FALSE;
    }
    if (source->bin_lock_initialized) {
      g_mutex_clear(&source->bin_lock);
      source->bin_lock_initialized = FALSE;
    }
  }
  if (source_bin->uri_playlist_barrier_initialized) {
    g_cond_clear(&source_bin->uri_playlist_barrier_cond);
    g_mutex_clear(&source_bin->uri_playlist_barrier_mutex);
    source_bin->uri_playlist_barrier_initialized = FALSE;
  }
}
