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
 * src/apps/sample_apps/deepstream-app/deepstream_app.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include "deepstream_app.h"
#include "PreviewQueueTask.h"
#include "hstream/src/apps/apps-common/HStreamBatchDemux.h"
#include "hstream/src/apps/apps-common/PlayerAnalyticsRouting.h"
#include "hstream/src/apps/apps-common/ProgramTrackColors.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/gst-plugins/gst-telemetry-replay/TelemetryReplayElement.h"
#include "hstream/src/libs/common/DetectionSnapshotMeta.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/ShutdownWatchdog.h"
#include "hstream/src/libs/common/TrackColorMeta.h"
#include "hstream/src/libs/common/pipeline_utils.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <gst/gst.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <gst-nvdscommonconfig.h>
#include <gst-nvdscustommessage.h>
#include <gst/gstelementfactory.h>

#define MAX_DISPLAY_LEN 64
static guint demux_batch_num = 0;

GST_DEBUG_CATEGORY_EXTERN(NVDS_APP);

GQuark _dsmeta_quark;

#define CEIL(a, b) ((a + b - 1) / b)

// Small helpers to reduce repetition and improve readability
static inline void make_output_path(
    char* out,
    size_t out_size,
    const char* dir,
    guint app_index,
    guint stream_id,
    gulong frame_num) {
  g_snprintf(out, out_size - 1, "%s/%02u_%03u_%06lu.txt", dir, app_index, stream_id, frame_num);
}

// Forward declaration for probe function used below
static GstPadProbeReturn gie_processing_done_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data);

static inline gboolean add_osd_if_enabled(NvDsConfig* config, NvDsInstanceBin* instance_bin, GstElement** last_elem) {
  if (!config->osd_config.enable)
    return TRUE;
  if (!create_osd_bin(&config->osd_config, &instance_bin->osd_bin)) {
    return FALSE;
  }
  gst_bin_add(GST_BIN(instance_bin->bin), instance_bin->osd_bin.bin);
  if (!gst_element_link(instance_bin->osd_bin.bin, *last_elem)) {
    return FALSE;
  }
  *last_elem = instance_bin->osd_bin.bin;
  return TRUE;
}

static inline void add_bbox_probe(NvDsConfig* config, NvDsInstanceBin* instance_bin, GstElement* last_elem) {
  GstElement* target_elem = config->osd_config.enable ? instance_bin->osd_bin.nvosd : last_elem;
  GstPad* gstpad = gst_element_get_static_pad(target_elem, "sink");
  if (!gstpad) {
    NVGSTDS_ERR_MSG_V("Could not find 'sink' in '%s'", GST_ELEMENT_NAME(target_elem));
    return;
  }
  instance_bin->all_bbox_buffer_probe_id =
      gst_pad_add_probe(gstpad, GST_PAD_PROBE_TYPE_BUFFER, gie_processing_done_buf_prob, instance_bin, NULL);
  gst_object_unref(gstpad);
}

/**
 * @brief  Add the (nvmsgconv->nvmsgbroker) sink-bin to the
 *         overall DS pipeline (if any configured) and link the same to
 *         common_elements.tee (This tee connects
 *         the common analytics path to Tiler/display-sink and
 *         to configured broker sink if any)
 *         NOTE: This API shall return TRUE if there are no
 *         broker sinks to add to pipeline
 *
 * @param  appCtx [IN]
 * @return TRUE if succussful; FALSE otherwise
 */
static gboolean add_and_link_broker_sink(AppCtx* appCtx);

/**
 * @brief  Checks if there are any [sink] groups
 *         configured for source_id=provided source_id
 *         NOTE: source_id key and this API is valid only when we
 *         disable [tiler] and thus use demuxer for individual
 *         stream out
 * @param  config [IN] The DS Pipeline configuration struct
 * @param  source_id [IN] Source ID for which a specific [sink]
 *         group is searched for
 */
static gboolean is_sink_available_for_source_id(NvDsConfig* config, guint source_id);

static NvDsSensorInfo* s_sensor_info_create(NvDsSensorInfo* sensor_info);
static void s_sensor_info_destroy(NvDsSensorInfo* sensor_info);

// static bool is_file_src(GObject* object) {
//   if (GST_IS_ELEMENT(object)) {
//     GstElement* child = GST_ELEMENT(object);
//     // GstElementFactory* factory = gst_element_get_factory(child);
//     // if (factory && g_strcmp0(gst_element_factory_get_name(factory), "filesrc") == 0) {
//     //   g_print("This is a filesrc element\n");
//     //   return true;
//     // }
//   }
//   return false;
// }

// static void child_added_handler(GstChildProxy* child_proxy, GObject* object, gchar* name, gpointer user_data) {
//   if (is_file_src(object)) {
//     g_print("GstFileSrc added with name: %s\n", name);
//     // Optionally, store a reference to the file source for later use.
//   }
// }

static NvDsSensorInfo* s_sensor_info_create(NvDsSensorInfo* sensor_info) {
  NvDsSensorInfo* sensorInfoToHash = (NvDsSensorInfo*)g_malloc0(sizeof(NvDsSensorInfo));
  *sensorInfoToHash = *sensor_info;
  sensorInfoToHash->sensor_id = (gchar const*)g_strdup(sensor_info->sensor_id);
  sensorInfoToHash->sensor_name = (gchar const*)g_strdup(sensor_info->sensor_name);
  sensorInfoToHash->uri = (gchar const*)g_strdup(sensor_info->uri);
  return sensorInfoToHash;
}

static void s_sensor_info_destroy(NvDsSensorInfo* sensor_info) {
  if (!sensor_info)
    return;
  if (sensor_info->sensor_id) {
    g_free((void*)sensor_info->sensor_id);
  }
  if (sensor_info->sensor_name) {
    g_free((void*)sensor_info->sensor_name);
  }

  g_free(sensor_info);
}

static void s_sensor_info_callback_stream_added(AppCtx* appCtx, NvDsSensorInfo* sensorInfo) {
  NvDsSensorInfo* sensorInfoToHash = s_sensor_info_create(sensorInfo);
  /** save the sensor info into the hash map */
  g_hash_table_insert(appCtx->sensorInfoHash, sensorInfo->source_id + (char*)NULL, sensorInfoToHash);
}

NvDsSensorInfo* get_sensor_info(AppCtx* appCtx, guint source_id) {
  NvDsSensorInfo* sensorInfo = (NvDsSensorInfo*)g_hash_table_lookup(appCtx->sensorInfoHash, source_id + (gchar*)NULL);
  return sensorInfo;
}

static void s_sensor_info_callback_stream_removed(AppCtx* appCtx, NvDsSensorInfo* sensorInfo) {
  NvDsSensorInfo* sensorInfoFromHash = get_sensor_info(appCtx, sensorInfo->source_id);
  /** remove the sensor info from the hash map */
  if (sensorInfoFromHash) {
    g_hash_table_remove(appCtx->sensorInfoHash, sensorInfo->source_id + (gchar*)NULL);
    s_sensor_info_destroy(sensorInfoFromHash);
  }
}

/*Note: Below callbacks/functions defined for FPS logging,
 *  when nvmultiurisrcbin is being used*/
static NvDsFPSSensorInfo* s_fps_sensor_info_create(NvDsFPSSensorInfo* sensor_info);
NvDsFPSSensorInfo* get_fps_sensor_info(AppCtx* appCtx, guint source_id);
static void s_fps_sensor_info_destroy(NvDsFPSSensorInfo* sensor_info);

static NvDsFPSSensorInfo* s_fps_sensor_info_create(NvDsFPSSensorInfo* sensor_info) {
  NvDsFPSSensorInfo* fpssensorInfoToHash = (NvDsFPSSensorInfo*)g_malloc0(sizeof(NvDsFPSSensorInfo));
  *fpssensorInfoToHash = *sensor_info;
  fpssensorInfoToHash->uri = (gchar const*)g_strdup(sensor_info->uri);
  fpssensorInfoToHash->source_id = sensor_info->source_id;
  fpssensorInfoToHash->sensor_id = (gchar const*)g_strdup(sensor_info->sensor_id);
  fpssensorInfoToHash->sensor_name = (gchar const*)g_strdup(sensor_info->sensor_name);
  return fpssensorInfoToHash;
}

static void s_fps_sensor_info_destroy(NvDsFPSSensorInfo* sensor_info) {
  if (!sensor_info)
    return;
  if (sensor_info->sensor_id) {
    g_free((void*)sensor_info->sensor_id);
  }
  if (sensor_info->sensor_name) {
    g_free((void*)sensor_info->sensor_name);
  }
  if (sensor_info->uri) {
    g_free((void*)sensor_info->uri);
  }

  g_free(sensor_info);
}

static void s_fps_sensor_info_callback_stream_added(AppCtx* appCtx, NvDsFPSSensorInfo* sensorInfo) {
  NvDsFPSSensorInfo* fpssensorInfoToHash = s_fps_sensor_info_create(sensorInfo);
  /** save the sensor info into the hash map */
  g_hash_table_insert(appCtx->perf_struct.FPSInfoHash, GUINT_TO_POINTER(sensorInfo->source_id), fpssensorInfoToHash);
}

NvDsFPSSensorInfo* get_fps_sensor_info(AppCtx* appCtx, guint source_id) {
  NvDsFPSSensorInfo* sensorInfo =
      (NvDsFPSSensorInfo*)g_hash_table_lookup(appCtx->perf_struct.FPSInfoHash, GUINT_TO_POINTER(source_id));
  return sensorInfo;
}

static void s_fps_sensor_info_callback_stream_removed(AppCtx* appCtx, NvDsFPSSensorInfo* sensorInfo) {
  NvDsFPSSensorInfo* fpsensorInfoFromHash = get_fps_sensor_info(appCtx, sensorInfo->source_id);
  /** remove the sensor info from the hash map */
  if (fpsensorInfoFromHash) {
    g_hash_table_remove(appCtx->perf_struct.FPSInfoHash, GUINT_TO_POINTER(sensorInfo->source_id));
    s_fps_sensor_info_destroy(fpsensorInfoFromHash);
  }
}

static gboolean message_source_is_ui_preview(GstMessage* message) {
  GstObject* current =
      message && GST_MESSAGE_SRC(message) ? GST_OBJECT(gst_object_ref(GST_MESSAGE_SRC(message))) : NULL;
  while (current) {
    const gchar* name = GST_OBJECT_NAME(current);
    const gboolean preview = name && (g_strrstr(name, "gpu_preview") || g_strrstr(name, "hmstitcher_preview"));
    GstObject* parent = gst_object_get_parent(current);
    gst_object_unref(current);
    if (preview) {
      if (parent)
        gst_object_unref(parent);
      return TRUE;
    }
    current = parent;
  }
  return FALSE;
}

static void mark_playtracker_telemetry_outcome(AppCtx* appCtx, const char* event_name) {
  GstElement* playtracker = appCtx ? appCtx->pipeline.dsplaytracker_bin.elem_dsplaytracker : nullptr;
  if (!playtracker || !event_name) {
    return;
  }
  gst_element_send_event(
      playtracker, gst_event_new_custom(GST_EVENT_CUSTOM_DOWNSTREAM_OOB, gst_structure_new_empty(event_name)));
}

static void mark_playtracker_telemetry_failed(AppCtx* appCtx) {
  mark_playtracker_telemetry_outcome(appCtx, "hstream-playtracker-telemetry-failed");
}

static void mark_playtracker_telemetry_eos(AppCtx* appCtx) {
  mark_playtracker_telemetry_outcome(appCtx, "hstream-playtracker-telemetry-eos");
}

static gboolean finalize_playtracker_telemetry(AppCtx* appCtx) {
  GstElement* playtracker = appCtx ? appCtx->pipeline.dsplaytracker_bin.elem_dsplaytracker : nullptr;
  if (!playtracker) {
    return TRUE;
  }
  GObjectClass* object_class = G_OBJECT_GET_CLASS(playtracker);
  if (!g_object_class_find_property(object_class, "finalize-telemetry") ||
      !g_object_class_find_property(object_class, "last-property-set-ok")) {
    g_printerr("Playtracker does not expose the telemetry finalization contract\n");
    return FALSE;
  }
  g_object_set(G_OBJECT(playtracker), "finalize-telemetry", TRUE, nullptr);
  gboolean finalized = FALSE;
  g_object_get(G_OBJECT(playtracker), "last-property-set-ok", &finalized, nullptr);
  if (!finalized) {
    g_printerr("Playtracker rejected telemetry finalization after pipeline shutdown\n");
  }
  return finalized;
}

static gboolean pipeline_requires_eos_finalization(const AppCtx* appCtx) {
  if (!appCtx) {
    return TRUE;
  }
  if (appCtx->capture_playtracker_detections) {
    return TRUE;
  }
  for (guint i = 0; i < appCtx->config.num_sink_sub_bins; ++i) {
    const NvDsSinkSubBinConfig& sink = appCtx->config.sink_bin_sub_bin_config[i];
    if (!sink.enable) {
      continue;
    }
    switch (sink.type) {
      case NV_DS_SINK_ENCODE_FILE:
      case NV_DS_SINK_ENCODE_STITCHED_FILE:
      case NV_DS_SINK_ENCODE_PROGRAM_4K_FILE:
      case NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE:
        return TRUE;
      default:
        break;
    }
  }
  return FALSE;
}

// Error messages can be posted while createMainLoop() is synchronously waiting
// for PAUSED/preroll, before the GLib main loop dispatches bus_callback(). Wake
// an exact-frame peer immediately in the posting thread, but leave the message
// on the bus so the normal callback still reports and classifies the failure.
GstBusSyncReply pipeline_bus_sync_handler(GstBus* /*bus*/, GstMessage* message, gpointer data) {
  hm::preview::ConfigureDesktopTask(message);
  auto* app_ctx = static_cast<AppCtx*>(data);
  if (app_ctx && GST_MESSAGE_TYPE(message) == GST_MESSAGE_ELEMENT) {
    if (app_ctx->sync_element_message_cb && app_ctx->sync_element_message_cb(app_ctx, message)) {
      gst_message_unref(message);
      return GST_BUS_DROP;
    }
    const GstStructure* structure = gst_message_get_structure(message);
    gboolean active = FALSE;
    if (structure && gst_structure_has_name(structure, "hstream-scoreboard-selected")) {
      std::lock_guard<std::mutex> lock(app_ctx->scoreboard_selection_mu);
      app_ctx->pending_scoreboard_selection = std::shared_ptr<GstMessage>(gst_message_ref(message), gst_message_unref);
    }
    if (structure && gst_structure_has_name(structure, "hstream-stitching-calibration-phase") &&
        gst_structure_get_boolean(structure, "active", &active)) {
      // Preroll can run calibration before the main loop dispatches the bus.
      // Publish ownership now so all wait clocks see it before work starts.
      update_uri_playlist_calibration_phase(&app_ctx->pipeline.multi_src_bin, active);
    } else if (structure && gst_structure_has_name(structure, "hstream-operator-selection-phase") &&
               gst_structure_get_boolean(structure, "active", &active)) {
      // The first Program frame may wait for scoreboard corners after PLAYING,
      // when neither preroll nor calibration owns the source stall clock.
      update_uri_playlist_operator_selection_phase(&app_ctx->pipeline.multi_src_bin, active);
    }
  }
  if (app_ctx && app_ctx->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled &&
      GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR && !message_source_is_ui_preview(message)) {
    cancel_uri_playlist_frame_barrier(&app_ctx->pipeline.multi_src_bin);
  }
  return GST_BUS_PASS;
}

/**
 * callback function to receive messages from components
 * in the pipeline.
 */
static gboolean bus_callback(GstBus* bus, GstMessage* message, gpointer data) {
  AppCtx* appCtx = (AppCtx*)data;
  const gboolean isolated_preview_error =
      GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR && message_source_is_ui_preview(message);
  GST_CAT_DEBUG(
      NVDS_APP,
      "Received message on bus: source %s, msg_type %s",
      GST_MESSAGE_SRC_NAME(message),
      GST_MESSAGE_TYPE_NAME(message));
  // Preview branches are observational and their errors are isolated below.
  // Do not let an isolated error cancel an unrelated in-flight seek.
  if (appCtx && appCtx->bus_message_cb && !isolated_preview_error) {
    appCtx->bus_message_cb(appCtx, message);
  }
  switch (GST_MESSAGE_TYPE(message)) {
    case GST_MESSAGE_INFO: {
      GError* error = NULL;
      gchar* debuginfo = NULL;
      gst_message_parse_info(message, &error, &debuginfo);
      g_printerr("INFO from %s: %s\n", GST_OBJECT_NAME(message->src), error->message);
      if (debuginfo) {
        g_printerr("Debug info: %s\n", debuginfo);
      }
      g_error_free(error);
      g_free(debuginfo);
      break;
    }
    case GST_MESSAGE_WARNING: {
      GError* error = NULL;
      gchar* debuginfo = NULL;
      gst_message_parse_warning(message, &error, &debuginfo);
      g_printerr("WARNING from %s: %s\n", GST_OBJECT_NAME(message->src), error->message);
      if (debuginfo) {
        g_printerr("Debug info: %s\n", debuginfo);
      }
      g_error_free(error);
      g_free(debuginfo);
      break;
    }
    case GST_MESSAGE_ERROR: {
      GError* error = NULL;
      gchar* debuginfo = NULL;
      const gchar* attempts_error = "Reconnection attempts exceeded for all sources or EOS received.";
      guint i = 0;
      gst_message_parse_error(message, &error, &debuginfo);

      // GPU previews are observational branches behind hmpreviewisolation.
      // Converter/X11 errors must disable that preview without tearing down
      // decoding, stitching, audio, or encoded outputs.
      if (isolated_preview_error) {
        g_printerr(
            "HSTREAM_PREVIEW status=isolated-error source=%s message=%s\n",
            GST_OBJECT_NAME(message->src),
            error && error->message ? error->message : "unknown preview error");
        g_clear_error(&error);
        g_free(debuginfo);
        return TRUE;
      }

      // A URI decoder can fail while its peer is waiting at the exact-frame barrier. Wake every waiter before the
      // application begins error teardown; otherwise setting the pipeline to NULL can wait forever on that streaming
      // task. The original error remains the reason the run fails.
      if (appCtx->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled) {
        cancel_uri_playlist_frame_barrier(&appCtx->pipeline.multi_src_bin);
      }

      if (strstr(error->message, attempts_error)) {
        g_print(
            "Reconnection attempt  exceeded or EOS received for all sources."
            " Exiting.\n");
        if (mark_terminal_source_error_failure(appCtx)) {
          mark_playtracker_telemetry_failed(appCtx);
          if (appCtx->fatal_pipeline_error_cb) {
            appCtx->fatal_pipeline_error_cb(appCtx);
          }
        }
        g_error_free(error);
        g_free(debuginfo);
        appCtx->quit = TRUE;
        return TRUE;
      }

      g_printerr("ERROR from %s: %s\n", GST_OBJECT_NAME(message->src), error->message);
      if (debuginfo) {
        g_printerr("Debug info: %s\n", debuginfo);
      }

      NvDsSrcParentBin* bin = &appCtx->pipeline.multi_src_bin;
      GstElement* msg_src_elem = (GstElement*)GST_MESSAGE_SRC(message);
      gboolean bin_found = FALSE;
      /* Find the source bin which generated the error. */
      while (msg_src_elem && !bin_found) {
        for (i = 0; i < bin->num_bins && !bin_found; i++) {
          if (bin->sub_bins[i].src_elem == msg_src_elem || bin->sub_bins[i].bin == msg_src_elem) {
            bin_found = TRUE;
            break;
          }
        }
        msg_src_elem = GST_ELEMENT_PARENT(msg_src_elem);
      }

      // GstFileSrc reports the OS read error but omits its location from the
      // bus message. Read it from the element that posted the error, so a
      // playlist boundary cannot make us report the next chapter instead.
      if (bin_found) {
        GstElement* error_element = GST_ELEMENT(GST_MESSAGE_SRC(message));
        GstElementFactory* factory = gst_element_get_factory(error_element);
        if (factory && g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)), "filesrc") == 0) {
          gchar* location = nullptr;
          g_object_get(error_element, "location", &location, nullptr);
          g_printerr(
              "Source file error: source=%u path=%s gst-domain=%s gst-code=%d\n",
              i,
              location ? location : "(unknown)",
              g_quark_to_string(error->domain),
              error->code);
          g_free(location);
        }
      }

      if ((i != bin->num_bins) && (appCtx->config.multi_source_config[0].type == NV_DS_SOURCE_RTSP)) {
        // Error from one of RTSP source.
        NvDsSrcBin* subBin = &bin->sub_bins[i];

        if (!subBin->reconfiguring || g_strrstr(debuginfo, "500 (Internal Server Error)")) {
          subBin->reconfiguring = TRUE;
          g_timeout_add(0, reset_source_pipeline, subBin);
        }
        g_error_free(error);
        g_free(debuginfo);
        return TRUE;
      }

      if (appCtx->config.multi_source_config[0].type == NV_DS_SOURCE_CAMERA_V4L2) {
        if (g_strrstr(debuginfo, "reason not-negotiated (-4)")) {
          NVGSTDS_INFO_MSG_V(
              "incorrect camera parameters provided, please provide supported resolution and frame rate\n");
        }

        if (g_strrstr(debuginfo, "Buffer pool activation failed")) {
          NVGSTDS_INFO_MSG_V("usb bandwidth might be saturated\n");
        }
      }

      mark_playtracker_telemetry_failed(appCtx);
      g_error_free(error);
      g_free(debuginfo);
      appCtx->return_value = -1;
      appCtx->quit = TRUE;
      if (appCtx->fatal_pipeline_error_cb) {
        appCtx->fatal_pipeline_error_cb(appCtx);
      }
      break;
    }
    case GST_MESSAGE_LATENCY:
      if (!gst_bin_recalculate_latency(GST_BIN(appCtx->pipeline.pipeline)))
        NVGSTDS_WARN_MSG_V("Could not recalculate pipeline presentation latency");
      break;
    case GST_MESSAGE_STATE_CHANGED: {
      GstState oldstate, newstate;
      gst_message_parse_state_changed(message, &oldstate, &newstate, NULL);
      if (appCtx && GST_ELEMENT(GST_MESSAGE_SRC(message)) == appCtx->pipeline.pipeline) {
        appCtx->observed_pipeline_state = newstate;
        switch (newstate) {
          case GST_STATE_PLAYING:
            NVGSTDS_INFO_MSG_V("Pipeline running\n");
            GST_DEBUG_BIN_TO_DOT_FILE_WITH_TS(
                GST_BIN(appCtx->pipeline.pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "ds-app-playing");
            break;
          case GST_STATE_PAUSED:
            if (oldstate == GST_STATE_PLAYING) {
              NVGSTDS_INFO_MSG_V("Pipeline paused\n");
            }
            break;
          case GST_STATE_READY:
            GST_DEBUG_BIN_TO_DOT_FILE_WITH_TS(
                GST_BIN(appCtx->pipeline.pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "ds-app-ready");
            if (oldstate == GST_STATE_NULL) {
              NVGSTDS_INFO_MSG_V("Pipeline ready\n");
            } else {
              NVGSTDS_INFO_MSG_V("Pipeline stopped\n");
            }
            break;
          case GST_STATE_NULL:
            g_mutex_lock(&appCtx->app_lock);
            g_cond_broadcast(&appCtx->app_cond);
            g_mutex_unlock(&appCtx->app_lock);
            break;
          default:
            break;
        }
      }
      break;
    }
    case GST_MESSAGE_EOS: {
      appCtx->eos_received = TRUE;
      if (appCtx->defer_eos_cb && appCtx->defer_eos_cb(appCtx)) {
        NVGSTDS_INFO_MSG_V("Received EOS while awaiting calibration restart ...\n");
        return TRUE;
      }
      mark_playtracker_telemetry_eos(appCtx);
      /*
       * In normal scenario, this would use g_main_loop_quit() to exit the
       * loop and release the resources. Since this application might be
       * running multiple pipelines through configuration files, it should wait
       * till all pipelines are done.
       */
      if (appCtx->config.use_nvmultiurisrcbin) {
        gboolean app_quit = TRUE;
        for (int i = 0; i < MAX_SOURCE_BINS; i++) {
          if (appCtx->config.multi_source_config[i].type == NV_DS_SOURCE_RTSP) {
            if (appCtx->config.multi_source_config[i].rtsp_reconnect_attempt_exceeded != TRUE) {
              app_quit = FALSE;
            } else {
              app_quit = TRUE;
            }
          }
        }
        if (app_quit) {
          appCtx->quit = TRUE;
          NVGSTDS_INFO_MSG_V("Received EOS. Exiting ...\n");
          return FALSE;
        } else {
          NVGSTDS_INFO_MSG_V("Received EOS ...\n");
        }
      } else {
        NVGSTDS_INFO_MSG_V("Received EOS. Exiting ...\n");
        appCtx->quit = TRUE;
        return FALSE;
      }
      break;
    }
    case GST_MESSAGE_ELEMENT: {
      if (appCtx->element_message_cb && appCtx->element_message_cb(appCtx, message)) {
        break;
      }
      if (hm::gst_message_is_force_pipeline_eos(message)) {
        bool app_quit = false;
        if (hm::gst_message_parse_force_pipeline_eos(message, &app_quit)) {
          if (app_quit) {
            appCtx->quit = TRUE;
          }
        }
        break;
      }
      if (gst_nvmessage_is_stream_add(message)) {
        g_mutex_lock(&(appCtx->perf_struct).struct_lock);

        appCtx->config.num_source_sub_bins++;
        NvDsSensorInfo sensorInfo = {0};
        gst_nvmessage_parse_stream_add(message, &sensorInfo);
        g_print(
            "new stream added [%d:%s:%s]\n\n\n\n", sensorInfo.source_id, sensorInfo.sensor_id, sensorInfo.sensor_name);
        /** Callback */
        s_sensor_info_callback_stream_added(appCtx, &sensorInfo);
        gboolean is_rtsp = g_str_has_prefix(sensorInfo.uri, "rtsp://");
        gboolean is_ipc = g_str_has_prefix(sensorInfo.uri, "ipc://");
        appCtx->config.multi_source_config[sensorInfo.source_id].uri = g_strdup(sensorInfo.uri);
        if (is_rtsp) {
          appCtx->config.multi_source_config[sensorInfo.source_id].type = NV_DS_SOURCE_RTSP;
        } else if (is_ipc) {
          appCtx->config.multi_source_config[sensorInfo.source_id].type = NV_DS_SOURCE_IPC;
        } else {
          appCtx->config.multi_source_config[sensorInfo.source_id].type = NV_DS_SOURCE_URI;
        }
        GST_DEBUG_BIN_TO_DOT_FILE_WITH_TS(GST_BIN(appCtx->pipeline.pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "ds-app-added");
        NvDsFPSSensorInfo fpssensorInfo = {0};
        gst_nvmessage_parse_fps_stream_add(message, &fpssensorInfo);
        s_fps_sensor_info_callback_stream_added(appCtx, &fpssensorInfo);

        g_mutex_unlock(&(appCtx->perf_struct).struct_lock);
        break;
      }
      if (gst_nvmessage_is_stream_remove(message)) {
        g_mutex_lock(&(appCtx->perf_struct).struct_lock);
        appCtx->config.num_source_sub_bins--;
        NvDsSensorInfo sensorInfo = {0};
        gst_nvmessage_parse_stream_remove(message, &sensorInfo);
        g_print("new stream removed [%d:%s]\n\n\n\n", sensorInfo.source_id, sensorInfo.sensor_id);
        GST_DEBUG_BIN_TO_DOT_FILE_WITH_TS(
            GST_BIN(appCtx->pipeline.pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "ds-app-removed");
        /** Callback */
        s_sensor_info_callback_stream_removed(appCtx, &sensorInfo);
        NvDsFPSSensorInfo fpssensorInfo = {0};
        gst_nvmessage_parse_fps_stream_remove(message, &fpssensorInfo);
        s_fps_sensor_info_callback_stream_removed(appCtx, &fpssensorInfo);
        g_mutex_unlock(&(appCtx->perf_struct).struct_lock);
        break;
      }
      if (gst_nvmessage_is_reconnect_attempt_exceeded(message)) {
        NvDsRtspAttemptsInfo rtsp_info = {0};
        gboolean rec_attempt_exceeded_for_all = TRUE;
        if (gst_nvmessage_parse_reconnect_attempt_exceeded(message, &rtsp_info)) {
          if (rtsp_info.attempt_exceeded) {
            appCtx->config.multi_source_config[rtsp_info.source_id].rtsp_reconnect_attempt_exceeded =
                rtsp_info.attempt_exceeded;
            NVGSTDS_INFO_MSG_V("rtsp reconnect attempt exceeded for source_id : %d\n", rtsp_info.source_id);
          }

          if (appCtx->eos_received) {
            for (int i = 0; i < MAX_SOURCE_BINS; i++) {
              if (appCtx->config.multi_source_config[i].type == NV_DS_SOURCE_RTSP) {
                if (appCtx->config.multi_source_config[i].rtsp_reconnect_attempt_exceeded != TRUE) {
                  rec_attempt_exceeded_for_all = FALSE;
                }
              }
            }

            if (rec_attempt_exceeded_for_all) {
              NVGSTDS_INFO_MSG_V("Exiting ...\n");
              appCtx->quit = TRUE;
              return FALSE;
            }
          }
        }
        break;
      }
      // Unhandled GST_MESSAGE_ELEMENT
      break;
    }
    default:
      break;
  }
  return TRUE;
}

gboolean attach_pipeline_bus_watch(AppCtx* appCtx) {
  if (!appCtx || !appCtx->pipeline.pipeline) {
    return FALSE;
  }
  if (appCtx->pipeline.bus_id != 0) {
    return TRUE;
  }
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(appCtx->pipeline.pipeline));
  appCtx->pipeline.bus_id = gst_bus_add_watch(bus, bus_callback, appCtx);
  gst_object_unref(bus);
  return appCtx->pipeline.bus_id != 0;
}

void detach_pipeline_bus_watch(AppCtx* appCtx) {
  if (!appCtx || !appCtx->pipeline.pipeline || appCtx->pipeline.bus_id == 0) {
    return;
  }
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(appCtx->pipeline.pipeline));
  gst_bus_remove_watch(bus);
  gst_object_unref(bus);
  appCtx->pipeline.bus_id = 0;
}

gboolean dispatch_pending_pipeline_bus_messages(AppCtx* appCtx) {
  if (!appCtx || !appCtx->pipeline.pipeline) {
    return TRUE;
  }
  GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(appCtx->pipeline.pipeline));
  GstMessage* message = nullptr;
  gboolean keep_running = TRUE;
  while ((message = gst_bus_pop(bus)) != nullptr) {
    keep_running = bus_callback(bus, message, appCtx);
    gst_message_unref(message);
    if (!keep_running && appCtx->quit) {
      break;
    }
  }
  gst_object_unref(bus);
  return keep_running && appCtx->return_value == 0 && !appCtx->quit;
}

/**
 * Function to dump bounding box data in kitti format. For this to work,
 * property "gie-kitti-output-dir" must be set in configuration file.
 * Data of different sources and frames is dumped in separate file.
 */
static void write_kitti_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  gchar bbox_file[1024] = {0};
  FILE* bbox_params_dump_file = NULL;

  if (!appCtx->config.bbox_dir_path)
    return;

  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;
    guint stream_id = frame_meta->pad_index;
    make_output_path(
        bbox_file,
        sizeof(bbox_file),
        appCtx->config.bbox_dir_path,
        appCtx->index,
        stream_id,
        (gulong)frame_meta->frame_num);
    bbox_params_dump_file = fopen(bbox_file, "w");
    if (!bbox_params_dump_file)
      continue;

    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
      NvDsObjectMeta* obj = (NvDsObjectMeta*)l_obj->data;
      float left = obj->rect_params.left;
      float top = obj->rect_params.top;
      float right = left + obj->rect_params.width;
      float bottom = top + obj->rect_params.height;
      // Here confidence stores detection confidence, since dump gie output
      // is before tracker plugin
      float confidence = obj->confidence;
      fprintf(
          bbox_params_dump_file,
          "%s 0.0 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f\n",
          obj->obj_label,
          left,
          top,
          right,
          bottom,
          confidence);
    }
    fclose(bbox_params_dump_file);
  }
}

/**
 * Function to dump past frame objs in kitti format.
 */
static void write_kitti_past_track_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  if (!appCtx->config.kitti_track_dir_path)
    return;

  // dump past frame tracked objects appending current frame objects
  gchar bbox_file[1024] = {0};
  FILE* bbox_params_dump_file = NULL;

  NvDsTargetMiscDataBatch* pPastFrameObjBatch = NULL;
  NvDsUserMetaList* bmeta_list = NULL;
  NvDsUserMeta* user_meta = NULL;
  for (bmeta_list = batch_meta->batch_user_meta_list; bmeta_list != NULL; bmeta_list = bmeta_list->next) {
    user_meta = (NvDsUserMeta*)bmeta_list->data;
    if (user_meta && user_meta->base_meta.meta_type == NVDS_TRACKER_PAST_FRAME_META) {
      pPastFrameObjBatch = (NvDsTargetMiscDataBatch*)(user_meta->user_meta_data);
      for (uint si = 0; si < pPastFrameObjBatch->numFilled; si++) {
        NvDsTargetMiscDataStream* objStream = (pPastFrameObjBatch->list) + si;
        guint stream_id = (guint)(objStream->streamID);
        for (uint li = 0; li < objStream->numFilled; li++) {
          NvDsTargetMiscDataObject* objList = (objStream->list) + li;
          for (uint oi = 0; oi < objList->numObj; oi++) {
            NvDsTargetMiscDataFrame* obj = (objList->list) + oi;
            g_snprintf(
                bbox_file,
                sizeof(bbox_file) - 1,
                "%s/%02u_%03u_%06lu.txt",
                appCtx->config.kitti_track_dir_path,
                appCtx->index,
                stream_id,
                (gulong)obj->frameNum);

            float left = obj->tBbox.left;
            float right = left + obj->tBbox.width;
            float top = obj->tBbox.top;
            float bottom = top + obj->tBbox.height;
            // Past frame object confidence given by tracker
            float confidence = obj->confidence;
            bbox_params_dump_file = fopen(bbox_file, "a");
            if (!bbox_params_dump_file) {
              continue;
            }
            fprintf(
                bbox_params_dump_file,
                "%s %lu 0.0 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f\n",
                objList->objLabel,
                objList->uniqueId,
                left,
                top,
                right,
                bottom,
                confidence);
            fclose(bbox_params_dump_file);
          }
        }
      }
    }
  }
}

/**
 * Function to dump bounding box data in kitti format with tracking ID added.
 * For this to work, property "kitti-track-output-dir" must be set in
 * configuration file. Data of different sources and frames is dumped in
 * separate file.
 */
static void write_kitti_track_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  gchar bbox_file[1024] = {0};
  FILE* bbox_params_dump_file = NULL;

  if (!appCtx->config.kitti_track_dir_path)
    return;

  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;
    guint stream_id = frame_meta->pad_index;
    make_output_path(
        bbox_file,
        sizeof(bbox_file),
        appCtx->config.kitti_track_dir_path,
        appCtx->index,
        stream_id,
        (gulong)frame_meta->frame_num);
    bbox_params_dump_file = fopen(bbox_file, "w");
    if (!bbox_params_dump_file)
      continue;

    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
      NvDsObjectMeta* obj = (NvDsObjectMeta*)l_obj->data;
      float left = obj->tracker_bbox_info.org_bbox_coords.left;
      float top = obj->tracker_bbox_info.org_bbox_coords.top;
      float right = left + obj->tracker_bbox_info.org_bbox_coords.width;
      float bottom = top + obj->tracker_bbox_info.org_bbox_coords.height;
      // Here confidence stores tracker confidence value for tracker output
      float confidence = obj->tracker_confidence;
      guint64 id = obj->object_id;
      bool write_proj_info = false;
      float visibility = -1.0, x_img_foot = -1.0, y_img_foot = -1.0;
      // Attach projected object info if stored in user meta
      for (NvDsUserMetaList* l_obj_user = obj->obj_user_meta_list; l_obj_user != NULL; l_obj_user = l_obj_user->next) {
        NvDsUserMeta* user_meta = (NvDsUserMeta*)l_obj_user->data;
        if (user_meta && user_meta->base_meta.meta_type == NVDS_OBJ_VISIBILITY && user_meta->user_meta_data) {
          write_proj_info = true;
          visibility = *((float*)(user_meta->user_meta_data));
        } else if (
            user_meta && user_meta->base_meta.meta_type == NVDS_OBJ_IMAGE_FOOT_LOCATION && user_meta->user_meta_data) {
          write_proj_info = true;
          x_img_foot = ((float*)(user_meta->user_meta_data))[0];
          y_img_foot = ((float*)(user_meta->user_meta_data))[1];
        }
      }

      if (write_proj_info) {
        fprintf(
            bbox_params_dump_file,
            "%s %lu 0.0 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f %f %f %f\n",
            obj->obj_label,
            id,
            left,
            top,
            right,
            bottom,
            confidence,
            visibility,
            x_img_foot,
            y_img_foot);
      } else {
        fprintf(
            bbox_params_dump_file,
            "%s %lu 0.0 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f\n",
            obj->obj_label,
            id,
            left,
            top,
            right,
            bottom,
            confidence);
      }
    }
    fclose(bbox_params_dump_file);
  }
}

/**
 * Function to dump object ReID embeddings to files when the tracker outputs
 * ReID embeddings into user meta. For this to work, property
 * "reid-track-output-dir" must be set in configuration file. Data of different
 * sources and frames is dumped in separate file.
 */
static void write_reid_track_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  if (!appCtx->config.reid_track_dir_path)
    return;

  gchar reid_file[1024] = {0};
  FILE* reid_params_dump_file = NULL;

  /** Save the reid embedding for each frame. */
  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;

    /** Create dump file name. */
    guint stream_id = frame_meta->pad_index;
    make_output_path(
        reid_file,
        sizeof(reid_file),
        appCtx->config.reid_track_dir_path,
        appCtx->index,
        stream_id,
        (gulong)frame_meta->frame_num);
    reid_params_dump_file = fopen(reid_file, "w");
    if (!reid_params_dump_file)
      continue;

    /** Save the reid embedding for each object. */
    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
      NvDsObjectMeta* obj = (NvDsObjectMeta*)l_obj->data;
      guint64 id = obj->object_id;

      for (NvDsUserMetaList* l_obj_user = obj->obj_user_meta_list; l_obj_user != NULL; l_obj_user = l_obj_user->next) {
        /** Find the object's reid embedding index in user meta. */
        NvDsUserMeta* user_meta = (NvDsUserMeta*)l_obj_user->data;
        if (user_meta && user_meta->base_meta.meta_type == NVDS_TRACKER_OBJ_REID_META && user_meta->user_meta_data) {
          NvDsObjReid* pReidObj = (NvDsObjReid*)(user_meta->user_meta_data);
          if (pReidObj != NULL && pReidObj->ptr_host != NULL && pReidObj->featureSize > 0) {
            fprintf(reid_params_dump_file, "%lu", id);
            for (guint ele_i = 0; ele_i < pReidObj->featureSize; ele_i++) {
              fprintf(reid_params_dump_file, " %f", pReidObj->ptr_host[ele_i]);
            }
            fprintf(reid_params_dump_file, "\n");
          }
        }
      }
    }
    fclose(reid_params_dump_file);
  }
}

/**
 * Function to dump terminated object information to files when the tracker
 * outputs terminated track info into user meta. For this to work, property
 * "terminated_track_output_path" must be set in configuration file. Data of
 * different sources and frames is dumped in separate file.
 */
static void write_terminated_track_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  if (!appCtx->config.terminated_track_output_path)
    return;

  gchar term_file[1024] = {0};
  FILE* term_params_dump_file = NULL;
  /** Find batch terminted tensor in batch user meta. */
  GList* pTerminatedTrackList = NULL; // list of pointers to NvDsTargetMiscDataBatch
  NvDsTargetMiscDataBatch* pTerminatedTrackBatch = NULL;
  for (NvDsUserMetaList* l_batch_user = batch_meta->batch_user_meta_list; l_batch_user != NULL;
       l_batch_user = l_batch_user->next) {
    NvDsUserMeta* user_meta = (NvDsUserMeta*)l_batch_user->data;
    if (user_meta && user_meta->base_meta.meta_type == NVDS_TRACKER_TERMINATED_LIST_META) {
      pTerminatedTrackBatch = (NvDsTargetMiscDataBatch*)(user_meta->user_meta_data);
      pTerminatedTrackList = g_list_append(pTerminatedTrackList, pTerminatedTrackBatch);
    }
  }

  if (!pTerminatedTrackList)
    return;

  /** Save the Terminated data for each frame. */
  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;

    for (GList* l = pTerminatedTrackList; l != NULL; l = l->next) {
      pTerminatedTrackBatch = (NvDsTargetMiscDataBatch*)(l->data);

      for (uint si = 0; si < pTerminatedTrackBatch->numFilled; si++) {
        NvDsTargetMiscDataStream* objStream = (pTerminatedTrackBatch->list) + si;
        guint stream_id = (guint)(objStream->streamID);

        if (frame_meta->pad_index != stream_id)
          continue;

        make_output_path(
            term_file,
            sizeof(term_file),
            appCtx->config.terminated_track_output_path,
            appCtx->index,
            stream_id,
            (gulong)frame_meta->frame_num);

        term_params_dump_file = fopen(term_file, "w");

        if (!term_params_dump_file)
          continue;

        for (uint li = 0; li < objStream->numFilled; li++) {
          NvDsTargetMiscDataObject* objList = (objStream->list) + li;
          fprintf(term_params_dump_file, "Target: %ld,%d,%hu\n", objList->uniqueId, objList->classId, stream_id);

          for (uint oi = 0; oi < objList->numObj; oi++) {
            NvDsTargetMiscDataFrame* obj = (objList->list) + oi;

            float left = obj->tBbox.left;
            float right = left + obj->tBbox.width;
            float top = obj->tBbox.top;
            float bottom = top + obj->tBbox.height;

            fprintf(
                term_params_dump_file,
                "%u %lu %u 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f %d %f\n",
                obj->frameNum,
                objList->uniqueId,
                objList->classId,
                left,
                top,
                right,
                bottom,
                obj->confidence,
                obj->trackerState,
                obj->visibility);
          }
        }
        fprintf(term_params_dump_file, "\n");

        fclose(term_params_dump_file);
      }
    }
  }
  g_list_free(pTerminatedTrackList);
}

/**
 * Function to dump terminated object information to files when the tracker
 * outputs terminated track info into user meta. For this to work, property
 * "terminated_track_output_path" must be set in configuration file. Data of
 * different sources and frames is dumped in separate file.
 */
static void write_shadow_track_output(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  if (!appCtx->config.shadow_track_output_path)
    return;

  gchar term_file[1024] = {0};
  FILE* shadow_dump_file = NULL;
  /** Find shadow tracked tensor in batch user meta. */
  GList* pShadowTrackList = NULL; // list of pointers to NvDsTargetMiscDataBatch
  NvDsTargetMiscDataBatch* pShadowTrackBatch = NULL;
  for (NvDsUserMetaList* l_batch_user = batch_meta->batch_user_meta_list; l_batch_user != NULL;
       l_batch_user = l_batch_user->next) {
    NvDsUserMeta* user_meta = (NvDsUserMeta*)l_batch_user->data;
    if (user_meta && user_meta->base_meta.meta_type == NVDS_TRACKER_SHADOW_LIST_META) {
      // std::cout << "Found Shadow Data" << std::endl;
      pShadowTrackBatch = (NvDsTargetMiscDataBatch*)(user_meta->user_meta_data);
      pShadowTrackList = g_list_append(pShadowTrackList, pShadowTrackBatch);
    }
  }

  if (!pShadowTrackList)
    return;

  /** Save the Terminated data for each frame. */
  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;

    for (GList* l = pShadowTrackList; l != NULL; l = l->next) {
      pShadowTrackBatch = (NvDsTargetMiscDataBatch*)(l->data);
      for (uint si = 0; si < pShadowTrackBatch->numFilled; si++) {
        NvDsTargetMiscDataStream* objStream = (pShadowTrackBatch->list) + si;
        guint stream_id = (guint)(objStream->streamID);

        if (frame_meta->pad_index != stream_id)
          continue;

        g_snprintf(
            term_file,
            sizeof(term_file) - 1,
            "%s/%02u_%03u_%06lu.txt",
            appCtx->config.shadow_track_output_path,
            appCtx->index,
            stream_id,
            (gulong)frame_meta->frame_num);

        shadow_dump_file = fopen(term_file, "w");

        if (!shadow_dump_file)
          continue;

        for (uint li = 0; li < objStream->numFilled; li++) {
          NvDsTargetMiscDataObject* objList = (objStream->list) + li;

          if (objList->numObj > 0) {
            NvDsTargetMiscDataFrame* obj = (objList->list); // get first element only

            float left = obj->tBbox.left;
            float right = left + obj->tBbox.width;
            float top = obj->tBbox.top;
            float bottom = top + obj->tBbox.height;

            fprintf(
                shadow_dump_file,
                "%u %lu %u 0 0.0 %f %f %f %f 0.0 0.0 0.0 0.0 0.0 0.0 0.0 %f %d %f\n",
                obj->frameNum,
                objList->uniqueId,
                objList->classId,
                left,
                top,
                right,
                bottom,
                obj->confidence,
                obj->trackerState,
                obj->visibility);
          }
        }

        fclose(shadow_dump_file);
      }
    }
  }
  g_list_free(pShadowTrackList);
}

static gint component_id_compare_func(gconstpointer a, gconstpointer b) {
  NvDsClassifierMeta* cmetaa = (NvDsClassifierMeta*)a;
  NvDsClassifierMeta* cmetab = (NvDsClassifierMeta*)b;

  if (cmetaa->unique_component_id < cmetab->unique_component_id)
    return -1;
  if (cmetaa->unique_component_id > cmetab->unique_component_id)
    return 1;
  return 0;
}

/**
 * Function to process the attached metadata. This is just for demonstration
 * and can be removed if not required.
 * Here it demonstrates to use bounding boxes of different color and size for
 * different type / class of objects.
 * It also demonstrates how to join the different labels(PGIE + SGIEs)
 * of an object to form a single string.
 */
static void process_meta(AppCtx* appCtx, NvDsBatchMeta* batch_meta) {
  // For single source always display text either with demuxer or with tiler
  if (!appCtx->config.tiled_display_config.enable || appCtx->config.num_source_sub_bins == 1) {
    appCtx->show_bbox_text = 1;
  }

  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != NULL; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = (NvDsFrameMeta*)l_frame->data;
    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != NULL; l_obj = l_obj->next) {
      NvDsObjectMeta* obj = (NvDsObjectMeta*)l_obj->data;
      gint class_index = obj->class_id;
      NvDsGieConfig* gie_config = NULL;
      gchar* str_ins_pos = NULL;

      if (obj->unique_component_id == (gint)appCtx->config.primary_gie_config.unique_id) {
        gie_config = &appCtx->config.primary_gie_config;
      } else {
        for (gint i = 0; i < (gint)appCtx->config.num_secondary_gie_sub_bins; i++) {
          gie_config = &appCtx->config.secondary_gie_sub_bin_config[i];
          if (obj->unique_component_id == (gint)gie_config->unique_id) {
            break;
          }
          gie_config = NULL;
        }
      }
      g_free(obj->text_params.display_text);
      obj->text_params.display_text = NULL;

      if (gie_config != NULL) {
        if (gie_config->bbox_border_color_table &&
            g_hash_table_contains(gie_config->bbox_border_color_table, class_index + (gchar*)NULL)) {
          obj->rect_params.border_color = *(
              (NvOSD_ColorParams*)g_hash_table_lookup(gie_config->bbox_border_color_table, class_index + (gchar*)NULL));
        } else {
          obj->rect_params.border_color = gie_config->bbox_border_color;
        }
        obj->rect_params.border_width = appCtx->config.osd_config.border_width;

        if (gie_config->bbox_bg_color_table &&
            g_hash_table_contains(gie_config->bbox_bg_color_table, class_index + (gchar*)NULL)) {
          obj->rect_params.has_bg_color = 1;
          obj->rect_params.bg_color =
              *((NvOSD_ColorParams*)g_hash_table_lookup(gie_config->bbox_bg_color_table, class_index + (gchar*)NULL));
        } else {
          obj->rect_params.has_bg_color = 0;
        }
      }

      if (!appCtx->show_bbox_text)
        continue;

      obj->text_params.x_offset = obj->rect_params.left;
      obj->text_params.y_offset = obj->rect_params.top - 30;
      obj->text_params.font_params.font_color = appCtx->config.osd_config.text_color;
      obj->text_params.font_params.font_size = appCtx->config.osd_config.text_size;
      obj->text_params.font_params.font_name = appCtx->config.osd_config.font;
      if (appCtx->config.osd_config.text_has_bg) {
        obj->text_params.set_bg_clr = 1;
        obj->text_params.text_bg_clr = appCtx->config.osd_config.text_bg_color;
      }

      obj->text_params.display_text = (char*)g_malloc(128);
      obj->text_params.display_text[0] = '\0';
      str_ins_pos = obj->text_params.display_text;

      if (obj->obj_label[0] != '\0')
        sprintf(str_ins_pos, "%s", obj->obj_label);
      str_ins_pos += strlen(str_ins_pos);

      if (obj->object_id != UNTRACKED_OBJECT_ID) {
        /** object_id is a 64-bit sequential value;
         * but considering the display aesthetic,
         * trimming to lower 32-bits */
        if (appCtx->config.tracker_config.display_tracking_id) {
          guint64 const LOW_32_MASK = 0x00000000FFFFFFFF;
          sprintf(str_ins_pos, " %lu", (obj->object_id & LOW_32_MASK));
          str_ins_pos += strlen(str_ins_pos);
        }
      }

      obj->classifier_meta_list = g_list_sort(obj->classifier_meta_list, component_id_compare_func);
      for (NvDsMetaList* l_class = obj->classifier_meta_list; l_class != NULL; l_class = l_class->next) {
        NvDsClassifierMeta* cmeta = (NvDsClassifierMeta*)l_class->data;
        for (NvDsMetaList* l_label = cmeta->label_info_list; l_label != NULL; l_label = l_label->next) {
          NvDsLabelInfo* label = (NvDsLabelInfo*)l_label->data;
          if (label->pResult_label) {
            sprintf(str_ins_pos, " %s", label->pResult_label);
          } else if (label->result_label[0] != '\0') {
            sprintf(str_ins_pos, " %s", label->result_label);
          }
          str_ins_pos += strlen(str_ins_pos);
        }
      }
    }
  }
}

/**
 * Function which processes the inferred buffer and its metadata.
 * It also gives opportunity to attach application specific
 * metadata (e.g. clock, analytics output etc.).
 */
static void process_buffer(GstBuffer* buf, AppCtx* appCtx, guint index) {
  NvDsBatchMeta* batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    NVGSTDS_WARN_MSG_V("Batch meta not found for buffer %p", buf);
    return;
  }
  process_meta(appCtx, batch_meta);
  // NvDsInstanceData *data = &appCtx->instance_data[index];
  // guint i;

  //  data->frame_num++;

  /* Opportunity to modify the processed metadata or do analytics based on
   * type of object e.g. maintaining count of particular type of car.
   */
  if (appCtx->all_bbox_generated_cb) {
    appCtx->all_bbox_generated_cb(appCtx, buf, batch_meta, index);
  }
  // data->bbox_list_size = 0;

  /*
   * callback to attach application specific additional metadata.
   */
  if (appCtx->overlay_graphics_cb) {
    appCtx->overlay_graphics_cb(appCtx, buf, batch_meta, index);
  }
}

/**
 * Buffer probe function to get the results of primary infer.
 * Here it demonstrates the use by dumping bounding box coordinates in
 * kitti format.
 */
static GstPadProbeReturn gie_primary_processing_done_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  GstBuffer* buf = (GstBuffer*)info->data;
  AppCtx* appCtx = (AppCtx*)u_data;
  NvDsBatchMeta* batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    NVGSTDS_WARN_MSG_V("Batch meta not found for buffer %p", buf);
    return GST_PAD_PROBE_OK;
  }

  if (appCtx->capture_playtracker_detections) {
    if (!hm::detection_snapshot::add_meta(batch_meta, appCtx->config.primary_gie_config.unique_id)) {
      g_printerr("Playtracker telemetry could not snapshot primary detections; failing the run to avoid data loss\n");
      GstElement* element = GST_ELEMENT(gst_pad_get_parent(pad));
      if (element) {
        GST_ELEMENT_ERROR(
            element, STREAM, FAILED, ("Could not snapshot primary detections for lossless telemetry export"), (NULL));
        gst_object_unref(element);
      }
    }
  }

  write_kitti_output(appCtx, batch_meta);

  return GST_PAD_PROBE_OK;
}

// Telemetry-only configurations can intentionally omit primary inference. Add
// an explicit empty snapshot immediately before playtracker so downstream code
// can distinguish that case from lost post-inference metadata.
static GstPadProbeReturn no_primary_detection_snapshot_buf_prob(
    GstPad* pad,
    GstPadProbeInfo* info,
    gpointer /*u_data*/) {
  GstBuffer* buf = (GstBuffer*)info->data;
  NvDsBatchMeta* batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    NVGSTDS_WARN_MSG_V("Batch meta not found for buffer %p", buf);
    return GST_PAD_PROBE_OK;
  }
  if (!hm::detection_snapshot::add_empty_meta(batch_meta)) {
    g_printerr("Playtracker telemetry could not record empty detector output; failing the run to avoid data loss\n");
    GstElement* element = GST_ELEMENT(gst_pad_get_parent(pad));
    if (element) {
      GST_ELEMENT_ERROR(
          element, STREAM, FAILED, ("Could not record empty detector output for lossless telemetry export"), (NULL));
      gst_object_unref(element);
    }
  }
  return GST_PAD_PROBE_OK;
}

/**
 * Probe function to get results after all inferences(Primary + Secondary)
 * are done. This will be just before OSD or sink (in case OSD is disabled).
 */
static GstPadProbeReturn gie_processing_done_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  GstBuffer* buf = (GstBuffer*)info->data;
  NvDsInstanceBin* bin = (NvDsInstanceBin*)u_data;
  guint index = bin->index;
  AppCtx* appCtx = bin->appCtx;

  // Regression injection models a preview/tee retaining an output reference.
  // It changes only the refcount; observation never maps or copies video data.
  static const bool force_shared_output = [] {
    const bool enabled = g_getenv("HM_TEST_PROCESSED_OUTPUT_SHARED_BUFFER") != nullptr;
    if (enabled)
      g_print("HSTREAM_TEST_PROCESSED_OUTPUT shared-buffer=enabled\n");
    return enabled;
  }();
  GstBuffer* shared_for_test = force_shared_output ? gst_buffer_ref(buf) : nullptr;

  if (appCtx->processed_output_cb) {
    appCtx->processed_output_cb(appCtx, buf, gst_buffer_get_nvds_batch_meta(buf));
  }
  appCtx->completed_output_pictures.fetch_add(1, std::memory_order_release);
  if (gst_buffer_is_writable(buf))
    process_buffer(buf, appCtx, index);
  gst_clear_buffer(&shared_for_test);
  return GST_PAD_PROBE_OK;
}

/**
 * Buffer probe function after tracker.
 */
static GstPadProbeReturn analytics_done_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  NvDsInstanceBin* bin = (NvDsInstanceBin*)u_data;
  guint index = bin->index;
  AppCtx* appCtx = bin->appCtx;
  GstBuffer* buf = (GstBuffer*)info->data;
  NvDsBatchMeta* batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) {
    NVGSTDS_WARN_MSG_V("Batch meta not found for buffer %p", buf);
    return GST_PAD_PROBE_OK;
  }

  /*
   * Output KITTI labels with tracking ID if configured to do so.
   */
  write_kitti_track_output(appCtx, batch_meta);
  write_kitti_past_track_output(appCtx, batch_meta);
  write_reid_track_output(appCtx, batch_meta);
  write_terminated_track_output(appCtx, batch_meta);
  write_shadow_track_output(appCtx, batch_meta);

  if (appCtx->bbox_generated_post_analytics_cb) {
    appCtx->bbox_generated_post_analytics_cb(appCtx, buf, batch_meta, index);
  }
  return GST_PAD_PROBE_OK;
}

static inline void print_latencies(AppCtx* appCtx, GstBuffer* buf) {
  NvDsFrameLatencyInfo* latency_info = NULL;
  g_mutex_lock(&appCtx->latency_lock);
  latency_info = appCtx->latency_info;
  guint num_sources_in_batch = nvds_measure_buffer_latency(buf, latency_info);
  for (guint i = 0; i < num_sources_in_batch; i++) {
    g_print(
        "Source id = %d Frame_num = %d Frame latency = %lf (ms) \n",
        latency_info[i].source_id,
        latency_info[i].frame_num,
        latency_info[i].latency);
  }
  g_mutex_unlock(&appCtx->latency_lock);
}

static GstPadProbeReturn latency_measurement_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  AppCtx* appCtx = (AppCtx*)u_data;
  if (nvds_enable_latency_measurement) {
    GstBuffer* buf = (GstBuffer*)info->data;
    guint64 batch_num = GPOINTER_TO_SIZE(g_object_get_data(G_OBJECT(pad), "latency-batch-num"));
    g_print("\n************BATCH-NUM = %lu**************\n", batch_num);
    print_latencies(appCtx, buf);
    g_object_set_data(G_OBJECT(pad), "latency-batch-num", GSIZE_TO_POINTER(batch_num + 1));
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn demux_latency_measurement_buf_prob(GstPad* pad, GstPadProbeInfo* info, gpointer u_data) {
  AppCtx* appCtx = (AppCtx*)u_data;
  if (nvds_enable_latency_measurement) {
    GstBuffer* buf = (GstBuffer*)info->data;
    g_print("\n************DEMUX BATCH-NUM = %d**************\n", demux_batch_num);
    print_latencies(appCtx, buf);
    demux_batch_num++;
  }
  return GST_PAD_PROBE_OK;
}

static gboolean add_and_link_broker_sink(AppCtx* appCtx) {
  NvDsConfig* config = &appCtx->config;
  /** Only first instance_bin broker sink
   * employed as there's only one analytics path for N sources
   * NOTE: There shall be only one [sink] group
   * with type=6 (NV_DS_SINK_MSG_CONV_BROKER)
   * a) Multiple of them does not make sense as we have only
   * one analytics pipe generating the data for broker sink
   * b) If Multiple broker sinks are configured by the user
   * in config file, only the first in the order of
   * appearance will be considered
   * and others shall be ignored
   * c) Ideally it should be documented (or obvious) that:
   * multiple [sink] groups with type=6 (NV_DS_SINK_MSG_CONV_BROKER)
   * is invalid
   */
  NvDsInstanceBin* instance_bin = &appCtx->pipeline.instance_bins[0];
  NvDsPipeline* pipeline = &appCtx->pipeline;

  for (guint i = 0; i < config->num_sink_sub_bins; i++) {
    if (config->sink_bin_sub_bin_config[i].type == NV_DS_SINK_MSG_CONV_BROKER) {
      if (!pipeline->common_elements.tee) {
        NVGSTDS_ERR_MSG_V("%s failed; broker added without analytics; check config file\n", __func__);
        return FALSE;
      }
      /** add the broker sink bin to pipeline */
      if (!gst_bin_add(GST_BIN(pipeline->pipeline), instance_bin->sink_bin.sub_bins[i].bin)) {
        return FALSE;
      }
      /** link the broker sink bin to the common_elements tee
       * (The tee after nvinfer -> tracker (optional) -> sgies (optional) block)
       */
      if (!link_element_to_tee_src_pad(pipeline->common_elements.tee, instance_bin->sink_bin.sub_bins[i].bin)) {
        return FALSE;
      }
    }
  }
  return TRUE;
}

static gboolean create_demux_pipeline(AppCtx* appCtx, guint index) {
  gboolean ret = FALSE;
  NvDsConfig* config = &appCtx->config;
  NvDsInstanceBin* instance_bin = &appCtx->pipeline.demux_instance_bins[index];
  GstElement* last_elem;
  gchar elem_name[32];

  instance_bin->index = index;
  instance_bin->appCtx = appCtx;

  g_snprintf(elem_name, 32, "processing_demux_bin_%d", index);
  instance_bin->bin = gst_bin_new(elem_name);

  if (!create_demux_sink_bin(
          config->num_sink_sub_bins,
          config->sink_bin_sub_bin_config,
          &instance_bin->demux_sink_bin,
          config->sink_bin_sub_bin_config[index].source_id)) {
    goto done;
  }

  gst_bin_add(GST_BIN(instance_bin->bin), instance_bin->demux_sink_bin.bin);
  last_elem = instance_bin->demux_sink_bin.bin;

  if (!add_osd_if_enabled(config, instance_bin, &last_elem))
    goto done;

  NVGSTDS_BIN_ADD_GHOST_PAD(instance_bin->bin, last_elem, "sink");
  add_bbox_probe(config, instance_bin, instance_bin->demux_sink_bin.bin);

  ret = TRUE;
done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

/**
 * Function to add components to pipeline which are dependent on number
 * of streams. These components work on single buffer. If tiling is being
 * used then single instance will be created otherwise < N > such instances
 * will be created for < N > streams
 */
static gboolean create_processing_instance(AppCtx* appCtx, guint index) {
  gboolean ret = FALSE;
  NvDsConfig* config = &appCtx->config;
  NvDsInstanceBin* instance_bin = &appCtx->pipeline.instance_bins[index];
  GstElement* last_elem;
  gchar elem_name[32];

  instance_bin->index = index;
  instance_bin->appCtx = appCtx;

  g_snprintf(elem_name, 32, "processing_bin_%d", index);
  instance_bin->bin = gst_bin_new(elem_name);

  std::set<gint> rtsp_sink_ids;
  for (size_t sink_index = 0; sink_index < config->num_sink_sub_bins; ++sink_index) {
    const NvDsSinkSubBinConfig& sink_config = config->sink_bin_sub_bin_config[sink_index];
    if (!sink_config.enable || sink_config.source_id != index || sink_config.link_to_demux) {
      continue;
    }
    const char* output_file = sink_config.encoder_config.output_file_path;
    const bool is_rtmp = output_file && !strncmp(output_file, "rtmp:/", 6);
    if (sink_config.type == NV_DS_SINK_UDPSINK && !is_rtmp) {
      rtsp_sink_ids.insert(sink_config.sink_id);
    }
  }

  std::set<gint> rtsp_audio_sink_ids;
  for (size_t hmaudio_index = 0; hmaudio_index < sizeof(config->hmaudio_config) / sizeof(config->hmaudio_config[0]);
       ++hmaudio_index) {
    const NvDsHmAudioConfig& hmaudio_config = config->hmaudio_config[hmaudio_index];
    if (!hmaudio_config.enable || (hmaudio_config.dest != DEST_SINK && hmaudio_config.dest != DEST_MULTI_SINK)) {
      continue;
    }
    if (hmaudio_config.dest == DEST_MULTI_SINK) {
      for (size_t sink_index = 0; sink_index < MAX_SINK_BINS; ++sink_index) {
        const gint sink_id = hmaudio_config.multi_sink_ids[sink_index];
        if (sink_id < 0) {
          continue;
        }
        if (rtsp_sink_ids.count(sink_id)) {
          rtsp_audio_sink_ids.insert(sink_id);
        }
      }
      continue;
    }
    if (rtsp_sink_ids.count(hmaudio_config.sink_id)) {
      rtsp_audio_sink_ids.insert(hmaudio_config.sink_id);
    }
    if (hmaudio_config.sink_id == -1 && !rtsp_sink_ids.empty()) {
      rtsp_audio_sink_ids.insert(rtsp_sink_ids.begin(), rtsp_sink_ids.end());
    }
  }
  std::vector<gint> rtsp_audio_sink_id_list(rtsp_audio_sink_ids.begin(), rtsp_audio_sink_ids.end());
  set_rtsp_audio_sink_ids(rtsp_audio_sink_id_list.data(), rtsp_audio_sink_id_list.size());

  if (!create_sink_bin(config->num_sink_sub_bins, config->sink_bin_sub_bin_config, &instance_bin->sink_bin, index)) {
    goto done;
  }

  gst_bin_add(GST_BIN(instance_bin->bin), instance_bin->sink_bin.bin);
  last_elem = instance_bin->sink_bin.bin;

  if (!add_osd_if_enabled(config, instance_bin, &last_elem))
    goto done;

  NVGSTDS_BIN_ADD_GHOST_PAD(instance_bin->bin, last_elem, "sink");
  if (instance_bin->sink_bin.stitched_queue) {
    NVGSTDS_BIN_ADD_GHOST_PAD_NAMED(instance_bin->bin, instance_bin->sink_bin.bin, "stitched_sink", "stitched_sink");
  }
  add_bbox_probe(config, instance_bin, instance_bin->sink_bin.bin);

  // for (size_t hmaudio_index = 0;
  //      hmaudio_index < sizeof(appCtx->config.hmaudio_config) / sizeof(appCtx->config.hmaudio_config[0]);
  //      ++hmaudio_index)
  //   if (appCtx->config.hmaudio_config[hmaudio_index].enable) {
  //     assert(index == 0); // what to do if nto 0?
  //     if (!create_hmaudio_bin(
  //             GST_BIN(instance_bin->bin),
  //             &appCtx->config.hmaudio_config[hmaudio_index],
  //             &instance_bin->hmaudio_bin,
  //             appCtx->pipeline.multi_src_bin.sub_bins,
  //             appCtx->config.sink_bin_sub_bin_config,
  //             &instance_bin->sink_bin)) {
  //       goto done;
  //     }
  //   }

  ret = TRUE;
done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

/**
 * Function to create common elements(Primary infer, tracker, secondary infer)
 * of the pipeline. These components operate on muxed data from all the
 * streams. So they are independent of number of streams in the pipeline.
 */
static gboolean create_common_elements(
    NvDsConfig* config,
    NvDsPipeline* pipeline,
    GstElement** sink_elem,
    GstElement** src_elem,
    bbox_generated_callback bbox_generated_post_analytics_cb) {
  gboolean ret = FALSE;
  const bool has_tracking = config->tracker_config.enable ||
      (pipeline->common_elements.appCtx->telemetry_replay &&
       pipeline->common_elements.appCtx->telemetry_replay->mode() == hm::recording::ReplayMode::kTracks);
  auto program_color_producer = hm::gst::ProgramTrackColorProducer::kNone;
  *sink_elem = *src_elem = NULL;

  if (config->hmimagemetamerger_config.enable) {
    if (!create_hmimagemetamerger_bin(
            &config->hmimagemetamerger_config, &pipeline->common_elements.hmimagemetamerger_bin)) {
      goto done;
    }

    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.hmimagemetamerger_bin.bin);

    if (!*src_elem) {
      *src_elem = pipeline->common_elements.hmimagemetamerger_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.hmimagemetamerger_bin.bin, *sink_elem);
    }
    *sink_elem = pipeline->common_elements.hmimagemetamerger_bin.bin;
  }

  if (config->hmplaycropper_config.enable) {
    config->hmplaycropper_config.player_analytics_layers = config->player_analytics_config.analytics.drawing_layers();
    config->hmplaycropper_config.player_joint_confidence = config->player_analytics_config.analytics.pose.confidence_threshold;
    if (!create_hmplaycropper_bin(&config->hmplaycropper_config, &pipeline->common_elements.hmplaycropper_bin)) {
      g_print("creating hmplaycropper bin failed\n");
      goto done;
    }
    program_color_producer = hm::gst::ResolveProgramTrackColorProducer(
        pipeline->common_elements.hmplaycropper_bin.playcropper, config->dsplaytracker_config.enable, has_tracking);
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.hmplaycropper_bin.bin);

    if (!*src_elem) {
      *src_elem = pipeline->common_elements.hmplaycropper_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.hmplaycropper_bin.bin, *sink_elem);
    }

    *sink_elem = pipeline->common_elements.hmplaycropper_bin.bin;
  }

  if (config->segvisual_config.enable) {
    if (!create_segvisual_bin(&config->segvisual_config, &pipeline->common_elements.segvisual_bin)) {
      goto done;
    }

    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.segvisual_bin.bin);

    if (!*src_elem) {
      *src_elem = pipeline->common_elements.segvisual_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.segvisual_bin.bin, *sink_elem);
    }
    *sink_elem = pipeline->common_elements.segvisual_bin.bin;
  }

  if (config->primary_gie_config.enable) {
    if (config->num_secondary_gie_sub_bins > 0) {
      /** if using nvmultiurisrcbin, override batch-size config for sgie */
      if (config->use_nvmultiurisrcbin) {
        for (guint i = 0; i < config->num_secondary_gie_sub_bins; i++) {
          config->secondary_gie_sub_bin_config[i].batch_size = config->sgie_batch_size;
        }
      }
      if (!create_secondary_gie_bin(
              config->num_secondary_gie_sub_bins,
              config->primary_gie_config.unique_id,
              config->secondary_gie_sub_bin_config,
              &pipeline->common_elements.secondary_gie_bin)) {
        goto done;
      }
      gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.secondary_gie_bin.bin);
      if (!*src_elem) {
        *src_elem = pipeline->common_elements.secondary_gie_bin.bin;
      }
      if (*sink_elem) {
        NVGSTDS_LINK_ELEMENT(pipeline->common_elements.secondary_gie_bin.bin, *sink_elem);
      }
      *sink_elem = pipeline->common_elements.secondary_gie_bin.bin;
    }
  }

  if (config->primary_gie_config.enable) {
    if (config->num_secondary_preprocess_sub_bins > 0) {
      if (!create_secondary_preprocess_bin(
              config->num_secondary_preprocess_sub_bins,
              config->primary_gie_config.unique_id,
              config->secondary_preprocess_sub_bin_config,
              &pipeline->common_elements.secondary_preprocess_bin)) {
        g_print("creating secondary_preprocess bin failed\n");
        goto done;
      }
      gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.secondary_preprocess_bin.bin);

      if (!*src_elem) {
        *src_elem = pipeline->common_elements.secondary_preprocess_bin.bin;
      }
      if (*sink_elem) {
        NVGSTDS_LINK_ELEMENT(pipeline->common_elements.secondary_preprocess_bin.bin, *sink_elem);
      }

      *sink_elem = pipeline->common_elements.secondary_preprocess_bin.bin;
    }
  }

  if (config->dsanalytics_config.enable) {
    if (!create_dsanalytics_bin(&config->dsanalytics_config, &pipeline->common_elements.dsanalytics_bin)) {
      g_print("creating dsanalytics bin failed\n");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.dsanalytics_bin.bin);

    if (!*src_elem) {
      *src_elem = pipeline->common_elements.dsanalytics_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.dsanalytics_bin.bin, *sink_elem);
    }
    *sink_elem = pipeline->common_elements.dsanalytics_bin.bin;
  }

  program_color_producer = hm::gst::AddAnalyticsColorDemand(
      program_color_producer,
      config->player_analytics_config.analytics.drawing_layers(),
      config->dsplaytracker_config.enable,
      has_tracking);

  if (config->dsplaytracker_config.enable) {
    config->dsplaytracker_config.color_players =
        program_color_producer == hm::gst::ProgramTrackColorProducer::kPlayTracker;
    // Create dsexample element bin and set properties
    if (!create_dsplaytracker_bin(&config->dsplaytracker_config, &pipeline->dsplaytracker_bin)) {
      goto done;
    }
    // Add dsplaytracker bin to instance bin
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->dsplaytracker_bin.bin);
    if (!*src_elem) {
      *src_elem = pipeline->dsplaytracker_bin.bin;
    }

    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->dsplaytracker_bin.bin, *sink_elem);
    }

    // Set this bin as the last element
    *sink_elem = pipeline->dsplaytracker_bin.bin;

    if (pipeline->common_elements.appCtx->capture_playtracker_detections && !config->primary_gie_config.enable &&
        !pipeline->common_elements.appCtx->telemetry_replay) {
      NVGSTDS_ELEM_ADD_PROBE(
          pipeline->detection_snapshot_buffer_probe_id,
          pipeline->dsplaytracker_bin.elem_dsplaytracker,
          "sink",
          no_primary_detection_snapshot_buf_prob,
          GST_PAD_PROBE_TYPE_BUFFER,
          pipeline->common_elements.appCtx);
    }
  }

  // Graph construction proceeds downstream-to-upstream. Analytics therefore
  // consumes native tracker metadata before vpplaytracker and Program cropping.
  if (config->player_analytics_config.analytics.enabled()) {
    auto analytics = hm::gst::CreatePlayerAnalytics(config->player_analytics_config, has_tracking);
    if (!analytics.ok()) {
      NVGSTDS_ERR_MSG_V("%s", analytics.status().ToString().c_str());
      goto done;
    }
    pipeline->common_elements.player_analytics = *analytics;
    gst_bin_add(GST_BIN(pipeline->pipeline), *analytics);
    if (!*src_elem)
      *src_elem = *analytics;
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(*analytics, *sink_elem);
    }
    *sink_elem = *analytics;
  }

  if (pipeline->common_elements.appCtx->telemetry_replay &&
      pipeline->common_elements.appCtx->telemetry_replay->mode() == hm::recording::ReplayMode::kTracks) {
    const auto replay = hm::gst::CreateTelemetryReplayElement(
        pipeline->common_elements.appCtx->telemetry_replay,
        hm::gst::TelemetryReplayStage::kTracking,
        pipeline->common_elements.appCtx->telemetry_replay->component_id(),
        "historical-tracks");
    if (!replay.ok()) {
      NVGSTDS_ERR_MSG_V("%s", replay.status().ToString().c_str());
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), *replay);
    if (!*src_elem)
      *src_elem = *replay;
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(*replay, *sink_elem);
    }
    *sink_elem = *replay;
  } else if (config->tracker_config.enable) {
    if (!create_tracking_bin(&config->tracker_config, &pipeline->common_elements.tracker_bin)) {
      g_print("creating tracker bin failed\n");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.tracker_bin.bin);
    if (!*src_elem) {
      *src_elem = pipeline->common_elements.tracker_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.tracker_bin.bin, *sink_elem);
    }
    *sink_elem = pipeline->common_elements.tracker_bin.bin;
  }

  if (program_color_producer == hm::gst::ProgramTrackColorProducer::kNativeTracker &&
      !hm::preview_overlay::ConfigureTrackColorProducer(
          hm::gst::SelectTrackedPreviewSource(
              nullptr, pipeline->common_elements.player_analytics, pipeline->common_elements.tracker_bin.bin),
          true)) {
    NVGSTDS_ERR_MSG_V("Could not create the requested player-color producer");
    goto done;
  }

  if (config->dsexample_config.enable) {
    // Create dsexample element bin and set properties
    if (!create_dsexample_bin(&config->dsexample_config, &pipeline->dsexample_bin)) {
      goto done;
    }
    // Add dsexample bin to instance bin
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->dsexample_bin.bin);
    if (!*src_elem) {
      *src_elem = pipeline->dsexample_bin.bin;
    }

    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->dsexample_bin.bin, *sink_elem);
    }

    // Set this bin as the last element
    *sink_elem = pipeline->dsexample_bin.bin;
  }

  if (config->dsfieldmask_config.enable) {
    // Create dsexample element bin and set properties
    if (!create_dsfieldmask_bin(&config->dsfieldmask_config, &pipeline->dsfieldmask_bin)) {
      goto done;
    }
    // Add dsfieldmask bin to instance bin
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->dsfieldmask_bin.bin);
    if (!*src_elem) {
      *src_elem = pipeline->dsfieldmask_bin.bin;
    }

    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->dsfieldmask_bin.bin, *sink_elem);
    }

    // Set this bin as the last element
    *sink_elem = pipeline->dsfieldmask_bin.bin;
  }

  if (config->primary_gie_config.enable) {
    /** if using nvmultiurisrcbin, override batch-size config for pgie */
    if (config->use_nvmultiurisrcbin) {
      config->primary_gie_config.batch_size = config->max_batch_size;
    }
    if (!create_primary_gie_bin(&config->primary_gie_config, &pipeline->common_elements.primary_gie_bin)) {
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.primary_gie_bin.bin);
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.primary_gie_bin.bin, *sink_elem);
    }
    *sink_elem = pipeline->common_elements.primary_gie_bin.bin;
    if (!*src_elem) {
      *src_elem = pipeline->common_elements.primary_gie_bin.bin;
    }
    NVGSTDS_ELEM_ADD_PROBE(
        pipeline->detection_snapshot_buffer_probe_id,
        pipeline->common_elements.primary_gie_bin.bin,
        "src",
        gie_primary_processing_done_buf_prob,
        GST_PAD_PROBE_TYPE_BUFFER,
        pipeline->common_elements.appCtx);
  }

  if (pipeline->common_elements.appCtx->telemetry_replay) {
    const auto replay = hm::gst::CreateTelemetryReplayElement(
        pipeline->common_elements.appCtx->telemetry_replay,
        hm::gst::TelemetryReplayStage::kDetection,
        pipeline->common_elements.appCtx->telemetry_replay->component_id(),
        "historical-detections");
    if (!replay.ok()) {
      NVGSTDS_ERR_MSG_V("%s", replay.status().ToString().c_str());
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), *replay);
    if (!*src_elem)
      *src_elem = *replay;
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(*replay, *sink_elem);
    }
    *sink_elem = *replay;
  }

  if (config->hmsticher_config.enable) {
    // Create dsexample element bin and set properties
    if (!create_hmstitcher_bin(
            &config->hmsticher_config,
            &pipeline->hmstitcher_bin,
            pipeline->multi_src_bin.lossless_nvstreammux,
            config->num_source_sub_bins == 2 && config->multi_source_config[0].stitch_input_width &&
                config->multi_source_config[1].stitch_input_width)) {
      goto done;
    }
    // Add hmstitcher bin to instance bin
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->hmstitcher_bin.bin);
    if (!*src_elem) {
      *src_elem = pipeline->hmstitcher_bin.bin;
    }

    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->hmstitcher_bin.bin, *sink_elem);
    }

    // Set this bin as the last element
    *sink_elem = pipeline->hmstitcher_bin.bin;
  }
  if (config->preprocess_config.enable) {
    if (!create_preprocess_bin(&config->preprocess_config, &pipeline->common_elements.preprocess_bin)) {
      g_print("creating preprocess bin failed\n");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.preprocess_bin.bin);

    if (!*src_elem) {
      *src_elem = pipeline->common_elements.preprocess_bin.bin;
    }
    if (*sink_elem) {
      NVGSTDS_LINK_ELEMENT(pipeline->common_elements.preprocess_bin.bin, *sink_elem);
    }

    *sink_elem = pipeline->common_elements.preprocess_bin.bin;
  }

  if (*src_elem) {
    NVGSTDS_ELEM_ADD_PROBE(
        pipeline->common_elements.primary_bbox_buffer_probe_id,
        *src_elem,
        "src",
        analytics_done_buf_prob,
        GST_PAD_PROBE_TYPE_BUFFER,
        &pipeline->common_elements);

    /* Add common message converter */
    if (config->msg_conv_config.enable) {
      NvDsSinkMsgConvBrokerConfig* convConfig = &config->msg_conv_config;
      pipeline->common_elements.msg_conv = gst_element_factory_make(NVDS_ELEM_MSG_CONV, "common_msg_conv");
      if (!pipeline->common_elements.msg_conv) {
        NVGSTDS_ERR_MSG_V("Failed to create element 'common_msg_conv'");
        goto done;
      }

      g_object_set(
          G_OBJECT(pipeline->common_elements.msg_conv),
          "config",
          convConfig->config_file_path,
          "msg2p-lib",
          (convConfig->conv_msg2p_lib ? convConfig->conv_msg2p_lib : "null"),
          "payload-type",
          convConfig->conv_payload_type,
          "comp-id",
          convConfig->conv_comp_id,
          "debug-payload-dir",
          convConfig->debug_payload_dir,
          "multiple-payloads",
          convConfig->multiple_payloads,
          "msg2p-newapi",
          convConfig->conv_msg2p_new_api,
          "frame-interval",
          convConfig->conv_frame_interval,
          NULL);

      gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.msg_conv);

      NVGSTDS_LINK_ELEMENT(*src_elem, pipeline->common_elements.msg_conv);
      *src_elem = pipeline->common_elements.msg_conv;
    }
    pipeline->common_elements.tee = gst_element_factory_make(NVDS_ELEM_TEE, "common_analytics_tee");
    if (!pipeline->common_elements.tee) {
      NVGSTDS_ERR_MSG_V("Failed to create element 'common_analytics_tee'");
      goto done;
    }

    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.tee);

    NVGSTDS_LINK_ELEMENT(*src_elem, pipeline->common_elements.tee);
    *src_elem = pipeline->common_elements.tee;
  }

  ret = TRUE;
done:
  return ret;
}

static gboolean is_sink_available_for_source_id(NvDsConfig* config, guint source_id) {
  for (guint j = 0; j < config->num_sink_sub_bins; j++) {
    if (config->sink_bin_sub_bin_config[j].enable && config->sink_bin_sub_bin_config[j].source_id == source_id &&
        config->sink_bin_sub_bin_config[j].link_to_demux == FALSE) {
      return TRUE;
    }
  }
  return FALSE;
}

void print_pipeline_order(GstElement* pipeline) {
  if (!GST_IS_PIPELINE(pipeline)) {
    g_printerr("The provided element is not a pipeline.\n");
    return;
  }

  GList* children = GST_BIN_CHILDREN(GST_BIN(pipeline));
  g_print("Pipeline elements in order:\n");

  for (GList* iter = children; iter != NULL; iter = iter->next) {
    GstElement* child = GST_ELEMENT(iter->data);
    g_print(" - %s (type: %s)\n", gst_element_get_name(child), G_OBJECT_TYPE_NAME(child));
  }

  g_list_free(children);
}

gboolean create_second_streammux(AppCtx* appCtx) {
  return TRUE;
}

static void reset_pipeline_generation_state(AppCtx* appCtx) {
  release_uri_playlist_generation_state(&appCtx->pipeline.multi_src_bin);
  appCtx->pipeline = {};
  for (NvDsC2DContext*& context : appCtx->c2d_ctx) {
    context = nullptr;
  }
  appCtx->sensorInfoHash = nullptr;
  appCtx->perf_struct.FPSInfoHash = nullptr;
  appCtx->perf_struct.sink_bin_pad = nullptr;
  appCtx->perf_struct.fps_measure_probe_id = 0;
}

/**
 * Main function to create the pipeline.
 */
gboolean create_pipeline(
    AppCtx* appCtx,
    bbox_generated_callback bbox_generated_post_analytics_cb,
    bbox_generated_callback all_bbox_generated_cb,
    perf_callback perf_cb,
    overlay_graphics_callback overlay_graphics_cb,
    processed_output_callback processed_output_cb) {
  if (!appCtx || !appCtx->pipeline_cleanup_complete) {
    NVGSTDS_ERR_MSG_V("Cannot create a pipeline before its previous generation is cleaned up");
    return FALSE;
  }
  reset_pipeline_generation_state(appCtx);
  appCtx->pipeline_cleanup_complete = FALSE;
  ++appCtx->pipeline_create_attempt_count;
  g_mutex_init(&appCtx->latency_lock);
  appCtx->latency_lock_initialized = TRUE;
  gboolean ret = FALSE;
  NvDsPipeline* pipeline = &appCtx->pipeline;
  NvDsConfig* config = &appCtx->config;
  GstBus* bus;
  GstElement* last_elem;
  GstElement* tmp_elem1;
  GstElement* tmp_elem2;
  guint i;
  GstPad* fps_pad = NULL;
  gulong latency_probe_id;

  _dsmeta_quark = g_quark_from_static_string(NVDS_META_STRING);

  if (config->video_converter[0] == '\0') {
    std::strncpy(
        config->video_converter,
        hm::deepstream::default_video_converter_element_name(),
        sizeof(config->video_converter) - 1);
    config->video_converter[sizeof(config->video_converter) - 1] = '\0';
  }
  if (!hm::deepstream::set_video_converter_element_name(config->video_converter)) {
    NVGSTDS_ERR_MSG_V(
        "Invalid video converter element '%s'; expected nvvideoconvert or dsxvideoconvert", config->video_converter);
    goto done;
  }
  if (!hm::deepstream::video_converter_element_factory_available(config->video_converter)) {
    NVGSTDS_ERR_MSG_V("Video converter element '%s' is not registered", config->video_converter);
    goto done;
  }

  // AppCtx is reused by the pipeline-recreate path. EOS only describes the
  // previous GstPipeline generation and must never let a replacement skip its
  // own mux finalization.
  appCtx->eos_received = FALSE;
  appCtx->observed_pipeline_state = GST_STATE_NULL;

  appCtx->all_bbox_generated_cb = all_bbox_generated_cb;
  appCtx->bbox_generated_post_analytics_cb = bbox_generated_post_analytics_cb;
  appCtx->overlay_graphics_cb = overlay_graphics_cb;
  appCtx->processed_output_cb = processed_output_cb;
  appCtx->completed_output_pictures.store(0, std::memory_order_release);
  appCtx->sensorInfoHash = g_hash_table_new(NULL, NULL);
  appCtx->perf_struct.FPSInfoHash = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, NULL);

  if (config->osd_config.num_out_buffers < 8) {
    config->osd_config.num_out_buffers = 8;
  }

  pipeline->pipeline = gst_pipeline_new("pipeline");
  if (!pipeline->pipeline) {
    NVGSTDS_ERR_MSG_V("Failed to create pipeline");
    goto done;
  }

  if (!appCtx->defer_bus_watch && !attach_pipeline_bus_watch(appCtx)) {
    NVGSTDS_ERR_MSG_V("Failed to attach pipeline bus watch");
    goto done;
  }

  if (config->file_loop) {
    /* Let each source bin know it needs to loop. */
    guint i;
    for (i = 0; i < config->num_source_sub_bins; i++)
      config->multi_source_config[i].loop = TRUE;
  }

  for (guint i = 0; i < config->num_sink_sub_bins; i++) {
    NvDsSinkSubBinConfig* sink_config = &config->sink_bin_sub_bin_config[i];
    switch (sink_config->type) {
      case NV_DS_SINK_FAKE:
#ifndef IS_TEGRA
      case NV_DS_SINK_RENDER_EGL:
#else
      case NV_DS_SINK_RENDER_3D:
#endif
      case NV_DS_SINK_RENDER_DRM:
        /* Set the "qos" property of sink, if not explicitly specified in the
           config. */
        if (!sink_config->render_config.qos_value_specified) {
          sink_config->render_config.qos = FALSE;
        }
      default:
        break;
    }
  }
  /*
   * Add muxer and < N > source components to the pipeline based
   * on the settings in configuration file.
   */
  // Only create_multi_source_bin() can raise this. Clear it for every path so
  // an nvmultiurisrcbin pipeline cannot inherit an earlier pipeline's mux.
  pipeline->multi_src_bin.lossless_nvstreammux = FALSE;
  if (config->use_nvmultiurisrcbin) {
    if (config->num_source_sub_bins > 0) {
      if (!create_nvmultiurisrcbin_bin(
              config->num_source_sub_bins, config->multi_source_config, &pipeline->multi_src_bin))
        goto done;
    } else {
      if (!config->source_attr_all_parsed) {
        NVGSTDS_ERR_MSG_V("[source-attr-all] config group not set, needs to be configured");
        goto done;
      }
      if (!create_nvmultiurisrcbin_bin(
              config->num_source_sub_bins, &config->source_attr_all_config, &pipeline->multi_src_bin))
        goto done;
      //[source-list] added with num-source-bins=0; This means source-bin
      // will be created and be waiting for source adds over REST API
      // mark num-source-bins=1 as one source-bin is indeed created
      config->num_source_sub_bins = 1;
    }
    /** set properties for nvmultiurisrcbin */
    if (config->uri_list) {
      gchar* uri_list_comma_sep = g_strjoinv(",", config->uri_list);
      g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "uri-list", uri_list_comma_sep, NULL);
      g_free(uri_list_comma_sep);
    }
    if (config->sensor_id_list) {
      gchar* uri_list_comma_sep = g_strjoinv(",", config->sensor_id_list);
      g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "sensor-id-list", uri_list_comma_sep, NULL);
      g_free(uri_list_comma_sep);
    }
    if (config->sensor_name_list) {
      gchar* uri_list_comma_sep = g_strjoinv(",", config->sensor_name_list);
      g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "sensor-name-list", uri_list_comma_sep, NULL);
      g_free(uri_list_comma_sep);
    }
    g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "batch-size", config->max_batch_size, NULL);
    g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "ip-address", config->http_ip, NULL);
    g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "port", config->http_port, NULL);
    g_object_set(
        pipeline->multi_src_bin.nvmultiurisrcbin, "extract-sei-type5-data-dec", config->extract_sei_type5_data, NULL);
    g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "low-latency-mode", config->low_latency_mode, NULL);
    g_object_set(pipeline->multi_src_bin.nvmultiurisrcbin, "sei-uuid", config->sei_uuid, NULL);
  } else {
    for (guint i = 0; i < config->num_source_sub_bins; ++i)
      if (config->multi_source_config[i].stitch_input_width)
        config->multi_source_config[i].stitch_converter_buffers = config->hmsticher_config.pre_converter_output_buffers;
    if (!create_multi_source_bin(config->num_source_sub_bins, config->multi_source_config, &pipeline->multi_src_bin))
      goto done;
  }
  gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->multi_src_bin.bin);

  if (appCtx->pipeline_create_attempt_count == 2 && g_getenv("HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE")) {
    g_print("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=during-create\n");
    goto done;
  }

  // if (appCtx->config.hmaudio_config.enable) {
  //   if (!create_hmaudio_bin(&appCtx->config.hmaudio_config, &pipeline->hmaudio_bin,
  //   appCtx->config.sink_bin_sub_bin_config, NULL)) {
  //     goto done;
  //   }
  //   gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->hmaudio_bin.bin);
  // }

  if (config->streammux_config.is_parsed) {
    if (config->use_nvmultiurisrcbin) {
      config->streammux_config.use_nvmultiurisrcbin = TRUE;
      /** overriding mux_config.batch_size to max_batch_size */
      config->streammux_config.batch_size = config->max_batch_size;
    }

    if (!set_streammux_properties(&config->streammux_config, pipeline->multi_src_bin.streammux)) {
      NVGSTDS_WARN_MSG_V("Failed to set streammux properties");
    }
  }

  if (appCtx->latency_info == NULL) {
    appCtx->latency_info =
        (NvDsFrameLatencyInfo*)calloc(1, config->streammux_config.batch_size * sizeof(NvDsFrameLatencyInfo));
  }

  //
  // Initial streammux is created, maybe tee off a second streammux
  //
  // if (config->streammux2_config.is_parsed) {
  //   g_print("Second streammux is configured\n");
  //   pipeline->common_elements.second_streammux = gst_element_factory_make(NVDS_ELEM_STREAM_MUX,
  //   "downsample_streammux"); if (!pipeline->common_elements.second_streammux) {
  //     NVGSTDS_ERR_MSG_V("Failed to create element 'downsample_streammux'");
  //     goto done;
  //   }
  //   if (!set_streammux_properties(&config->streammux2_config, pipeline->common_elements.second_streammux)) {
  //     NVGSTDS_WARN_MSG_V("Failed to set streammux properties");
  //   }
  //   if (!gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->common_elements.second_streammux)) {
  //     NVGSTDS_ERR_MSG_V("Failed to add to bin: 'downsample_streammux'");
  //   }
  // }

  /** a tee after the tiler which shall be connected to sink(s) */
  pipeline->tiler_tee = gst_element_factory_make(NVDS_ELEM_TEE, "tiler_tee");
  if (!pipeline->tiler_tee) {
    NVGSTDS_ERR_MSG_V("Failed to create element 'tiler_tee'");
    goto done;
  }
  gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->tiler_tee);

  /** Tiler + Demux in Parallel Use-Case */
  if (config->tiled_display_config.enable == NV_DS_TILED_DISPLAY_ENABLE_WITH_PARALLEL_DEMUX) {
    const bool stitched_program = config->hmsticher_config.enable;
    if (stitched_program && !register_hstream_batch_demux()) {
      NVGSTDS_ERR_MSG_V("Failed to register the stitched Program batch demuxer");
      goto done;
    }
    pipeline->demuxer =
        gst_element_factory_make(stitched_program ? "hstreambatchdemux" : hm::factories::SourceBatchDemux(), "demuxer");
    if (!pipeline->demuxer) {
      NVGSTDS_ERR_MSG_V("Failed to create element 'demuxer'");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->demuxer);

    /** NOTE:
     * demux output is supported for only one source
     * If multiple [sink] groups are configured with
     * link_to_demux=1, only the first [sink]
     * shall be constructed for all occurences of
     * [sink] groups with link_to_demux=1
     */
    {
      gchar pad_name[16];
      GstPad* demux_src_pad;

      i = 0;
      if (!create_demux_pipeline(appCtx, i)) {
        goto done;
      }

      for (i = 0; i < config->num_sink_sub_bins; i++) {
        if (config->sink_bin_sub_bin_config[i].link_to_demux == TRUE) {
          g_snprintf(
              pad_name, 16, stitched_program ? "src_%u" : "src_%02d", config->sink_bin_sub_bin_config[i].source_id);
          break;
        }
      }

      if (i >= config->num_sink_sub_bins) {
        g_print("\n\nError : sink for demux (use link-to-demux-only property) is not provided in the config file\n\n");
        goto done;
      }

      i = 0;

      gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->demux_instance_bins[i].bin);

      demux_src_pad = gst_element_request_pad_simple(pipeline->demuxer, pad_name);
      NVGSTDS_LINK_ELEMENT_FULL(pipeline->demuxer, pad_name, pipeline->demux_instance_bins[i].bin, "sink");
      gst_object_unref(demux_src_pad);

      NVGSTDS_ELEM_ADD_PROBE(
          latency_probe_id,
          appCtx->pipeline.demux_instance_bins[i].demux_sink_bin.bin,
          "sink",
          demux_latency_measurement_buf_prob,
          GST_PAD_PROBE_TYPE_BUFFER,
          appCtx);
      latency_probe_id = latency_probe_id;
    }

    last_elem = pipeline->demuxer;
    link_element_to_tee_src_pad(pipeline->tiler_tee, last_elem);
    last_elem = pipeline->tiler_tee;
  }

  if (config->tiled_display_config.enable) {
    /* Tiler will generate a single composited buffer for all sources. So need
     * to create only one processing instance. */
    if (!create_processing_instance(appCtx, 0)) {
      goto done;
    }
    // create and add tiling component to pipeline.
    if (config->tiled_display_config.columns * config->tiled_display_config.rows < config->num_source_sub_bins) {
      if (config->tiled_display_config.columns == 0) {
        config->tiled_display_config.columns = (guint)(sqrt(config->num_source_sub_bins) + 0.5);
      }
      config->tiled_display_config.rows =
          (guint)ceil(1.0 * config->num_source_sub_bins / config->tiled_display_config.columns);
      NVGSTDS_WARN_MSG_V(
          "Num of Tiles less than number of sources, readjusting to "
          "%u rows, %u columns",
          config->tiled_display_config.rows,
          config->tiled_display_config.columns);
    }

    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->instance_bins[0].bin);
    last_elem = pipeline->instance_bins[0].bin;

    if (!create_tiled_display_bin(&config->tiled_display_config, &pipeline->tiled_display_bin)) {
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->tiled_display_bin.bin);
    NVGSTDS_LINK_ELEMENT(pipeline->tiled_display_bin.bin, last_elem);
    last_elem = pipeline->tiled_display_bin.bin;

    link_element_to_tee_src_pad(pipeline->tiler_tee, pipeline->tiled_display_bin.bin);
    last_elem = pipeline->tiler_tee;

    NVGSTDS_ELEM_ADD_PROBE(
        latency_probe_id,
        pipeline->instance_bins->sink_bin.sub_bins[0].sink,
        "sink",
        latency_measurement_buf_prob,
        GST_PAD_PROBE_TYPE_BUFFER,
        appCtx);
    latency_probe_id = latency_probe_id;
  } else {
    /*
     * Create demuxer only if tiled display is disabled.
     */
    // The SDK demuxer restores each camera's original dimensions when it
    // receives an update-caps event. After stitching, the batch contains a
    // Program frame instead, so its current sink caps describe the frame.
    const bool stitched_program = config->hmsticher_config.enable;
    if (stitched_program && !register_hstream_batch_demux()) {
      NVGSTDS_ERR_MSG_V("Failed to register the stitched Program batch demuxer");
      goto done;
    }
    pipeline->demuxer =
        gst_element_factory_make(stitched_program ? "hstreambatchdemux" : hm::factories::SourceBatchDemux(), "demuxer");
    if (!pipeline->demuxer) {
      NVGSTDS_ERR_MSG_V("Failed to create element 'demuxer'");
      goto done;
    }
    gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->demuxer);

    for (i = 0; i < config->num_source_sub_bins; i++) {
      gchar pad_name[16];
      GstPad* demux_src_pad;

      /* Check if any sink has been configured to render/encode output for
       * source index `i`. The processing instance for that source will be
       * created only if atleast one sink has been configured as such.
       */
      if (!is_sink_available_for_source_id(config, i))
        continue;

      if (!create_processing_instance(appCtx, i)) {
        goto done;
      }
      gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->instance_bins[i].bin);

      // HMAudio after instance bin is added to the pipeline.
      for (size_t hmaudio_index = 0;
           hmaudio_index < sizeof(appCtx->config.hmaudio_config) / sizeof(appCtx->config.hmaudio_config[0]);
           ++hmaudio_index) {
        if (appCtx->config.hmaudio_config[hmaudio_index].enable) {
          // assert(i == 0); // what to do if not 0?
          if (!create_hmaudio_bin(
                  GST_BIN(pipeline->instance_bins[i].bin),
                  &appCtx->config.hmaudio_config[hmaudio_index],
                  &pipeline->instance_bins[i].hmaudio_bin,
                  appCtx->pipeline.multi_src_bin.sub_bins,
                  appCtx->config.sink_bin_sub_bin_config,
                  &pipeline->instance_bins[i].sink_bin)) {
            goto done;
          }
        }
      }

      for (size_t sink_index = 0; sink_index < appCtx->config.num_sink_sub_bins; ++sink_index) {
        const NvDsSinkSubBinConfig& sink_config = appCtx->config.sink_bin_sub_bin_config[sink_index];
        if (!sink_config.enable || sink_config.source_id != i || sink_config.link_to_demux ||
            sink_config.type != NV_DS_SINK_WEBRTC || sink_config.encoder_config.preview_bin) {
          continue;
        }
        GstElement* webrtc = pipeline->instance_bins[i].sink_bin.sub_bins[sink_index].sink;
        if (webrtc && !start_webrtc_signaling_for_sink(webrtc, &sink_config.encoder_config)) {
          goto done;
        }
      }

      g_snprintf(pad_name, 16, stitched_program ? "src_%u" : "src_%02d", i);
      demux_src_pad = gst_element_request_pad_simple(pipeline->demuxer, pad_name);
      NVGSTDS_LINK_ELEMENT_FULL(pipeline->demuxer, pad_name, pipeline->instance_bins[i].bin, "sink");
      gst_object_unref(demux_src_pad);

      for (int k = 0; k < MAX_SINK_BINS; k++) {
        if (pipeline->instance_bins[i].sink_bin.sub_bins[k].sink) {
          GstElement* probe_element = pipeline->instance_bins[i].sink_bin.sub_bins[k].sink;
          GstPad* probe_pad = gst_element_get_static_pad(probe_element, "sink");
          if (!probe_pad && pipeline->instance_bins[i].sink_bin.sub_bins[k].bin) {
            probe_element = pipeline->instance_bins[i].sink_bin.sub_bins[k].bin;
            probe_pad = gst_element_get_static_pad(probe_element, "sink");
          }
          if (!probe_pad) {
            continue;
          }
          latency_probe_id =
              gst_pad_add_probe(probe_pad, GST_PAD_PROBE_TYPE_BUFFER, latency_measurement_buf_prob, appCtx, NULL);
          gst_object_unref(probe_pad);
          break;
        }
      }

      latency_probe_id = latency_probe_id;
    }
    last_elem = pipeline->demuxer;
  }
#if 0
  if (appCtx->config.hmaudio_config.enable && appCtx->config.hmaudio_config.dest == DEST_RTSP) {
    for (int k = 0; k < MAX_SINK_BINS; k++) {
      auto& sub_bin = pipeline->instance_bins[i].sink_bin.sub_bins[k];
      if (sub_bin.sink && appCtx->config.sink_bin_sub_bin_config[k].type == NV_DS_SINK_UDPSINK) {
        std::cerr << "Hooking up audio to RTSP sink" << std::endl;
        if (!gst_element_link(appCtx->pipeline.hmaudio_bin.bin, sub_bin.sink)) {
          g_printerr("Could not link hmaudio_bin to UDP sink.\n");
        }
      }
    }
  }
#endif
  if (config->tiled_display_config.enable == NV_DS_TILED_DISPLAY_DISABLE) {
    fps_pad = gst_element_get_static_pad(pipeline->demuxer, "sink");
  } else {
    fps_pad = gst_element_get_static_pad(pipeline->tiled_display_bin.bin, "sink");
  }

  pipeline->common_elements.appCtx = appCtx;
  appCtx->capture_playtracker_detections = false;
  if (config->dsplaytracker_config.enable) {
    std::string telemetry_csv_dir;
    for (const hm::gst::PluginProperty& property : config->dsplaytracker_config.private_properties) {
      if (property.name == "telemetry-csv-dir" || property.name == "telemetry_csv_dir" ||
          property.name == "telemetry-db-dir" || property.name == "telemetry_db_dir")
        telemetry_csv_dir = property.value;
    }
    appCtx->capture_playtracker_detections = !telemetry_csv_dir.empty();
  }
  // Decide where in the pipeline the element should be added and add only if
  // enabled
  // if (config->dsexample_config.enable) {
  //   // Create dsexample element bin and set properties
  //   if (!create_dsexample_bin(
  //           &config->dsexample_config, &pipeline->dsexample_bin)) {
  //     goto done;
  //   }
  //   // Add dsexample bin to instance bin
  //   gst_bin_add(GST_BIN(pipeline->pipeline), pipeline->dsexample_bin.bin);

  //   // Link this bin to the last element in the bin
  //   NVGSTDS_LINK_ELEMENT(pipeline->dsexample_bin.bin, last_elem);

  //   // Set this bin as the last element
  //   last_elem = pipeline->dsexample_bin.bin;
  // }
  config->hmsticher_config.archive_stitched = FALSE;
  for (guint sink_index = 0; sink_index < config->num_sink_sub_bins; ++sink_index) {
    const NvDsSinkSubBinConfig& sink = config->sink_bin_sub_bin_config[sink_index];
    if (!sink.enable || sink.type != NV_DS_SINK_ENCODE_STITCHED_FILE)
      continue;
    if (sink.link_to_demux || sink.source_id != 0) {
      NVGSTDS_ERR_MSG_V("ENCODE_STITCHED_FILE requires source-id=0 and link-to-demux=0");
      goto done;
    }
    config->hmsticher_config.archive_stitched = TRUE;
  }
  if (config->hmsticher_config.archive_stitched && !config->hmsticher_config.enable) {
    NVGSTDS_ERR_MSG_V("ENCODE_STITCHED_FILE requires hmstitcher to be enabled");
    goto done;
  }

  // create and add common components to pipeline.
  if (!create_common_elements(config, pipeline, &tmp_elem1, &tmp_elem2, bbox_generated_post_analytics_cb)) {
    goto done;
  }

  if (config->hmsticher_config.archive_stitched) {
    GstElement* stitched_sink_instance = pipeline->instance_bins[0].bin;
    if (!pipeline->hmstitcher_bin.stitched_queue || !stitched_sink_instance ||
        !gst_element_link_pads(pipeline->hmstitcher_bin.bin, "stitched_src", stitched_sink_instance, "stitched_sink")) {
      NVGSTDS_ERR_MSG_V("Failed to link the raw stitched canvas to ENCODE_STITCHED_FILE");
      goto done;
    }
  }

  if (!add_and_link_broker_sink(appCtx)) {
    goto done;
  }

  if (tmp_elem2) {
    NVGSTDS_LINK_ELEMENT(tmp_elem2, last_elem);
    last_elem = tmp_elem1;
  }

  NVGSTDS_LINK_ELEMENT(pipeline->multi_src_bin.bin, last_elem);

  // enable performance measurement and add call back function to receive
  // performance data.
  if (config->enable_perf_measurement) {
    appCtx->perf_struct.context = appCtx;
    appCtx->perf_struct.aggregate_output_fps = config->hmsticher_config.enable;
    const guint perf_num_instances = appCtx->perf_struct.aggregate_output_fps ? 1 : pipeline->multi_src_bin.num_bins;
    if (config->use_nvmultiurisrcbin) {
      appCtx->perf_struct.stream_name_display = config->stream_name_display;
      appCtx->perf_struct.use_nvmultiurisrcbin = config->use_nvmultiurisrcbin;
      enable_perf_measurement(
          &appCtx->perf_struct,
          fps_pad,
          appCtx->perf_struct.aggregate_output_fps ? 1 : config->max_batch_size,
          config->perf_measurement_interval_sec,
          config->multi_source_config[0].dewarper_config.num_surfaces_per_frame,
          perf_cb,
          !appCtx->defer_bus_watch);
    } else {
      enable_perf_measurement(
          &appCtx->perf_struct,
          fps_pad,
          perf_num_instances,
          config->perf_measurement_interval_sec,
          config->multi_source_config[0].dewarper_config.num_surfaces_per_frame,
          perf_cb,
          !appCtx->defer_bus_watch);
    }
  }

  latency_probe_id = latency_probe_id;

  if (config->num_message_consumers) {
    for (i = 0; i < config->num_message_consumers; i++) {
      appCtx->c2d_ctx[i] =
          start_cloud_to_device_messaging(&config->message_consumer_config[i], NULL, &appCtx->pipeline.multi_src_bin);
      if (appCtx->c2d_ctx[i] == NULL) {
        NVGSTDS_ERR_MSG_V("Failed to create message consumer");
        goto done;
      }
    }
  }

  GST_DEBUG_BIN_TO_DOT_FILE_WITH_TS(GST_BIN(appCtx->pipeline.pipeline), GST_DEBUG_GRAPH_SHOW_ALL, "ds-app-null");

  bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline->pipeline));
  gst_bus_set_sync_handler(bus, pipeline_bus_sync_handler, appCtx, NULL);
  gst_object_unref(bus);

  ret = TRUE;
done:

  // print_pipeline_order(pipeline->pipeline);

  if (fps_pad)
    gst_object_unref(fps_pad);

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

namespace {

// Extra time a GST_STATE_NULL transition gets beyond the caller's own deadline
// before the watchdog calls it wedged.
//
// This has to clear a healthy teardown -- measured around 2.7 s for a 4K
// archive run -- by enough margin that a loaded GPU releasing encoder and
// decoder contexts is never mistaken for a hang, because killing a teardown
// that is merely slow loses output that a hang would not. It also has to stay
// under whatever supervisor is waiting on us, or the watchdog is dead code:
// HStreamWindow SIGKILLs the pipeline after kPipelineTerminateGraceMs and
// run_stitching_calibration_matrix.py SIGKILLs the process group after
// PROCESS_GROUP_INTERRUPT_GRACE_SECONDS. Both are set from this budget; raise
// them together.
constexpr gint64 kShutdownWatchdogGraceUs = 8 * G_USEC_PER_SEC;

// The same guard on the teardown path, which also runs for in-place pipeline
// reconstruction (the periodic recreate timer, the stitch-frame restart, and
// runtime seek) and so can fire on a session that is still recording. Nothing
// external is waiting to kill that process, so this budget only has to beat
// "never" -- buy margin against a false positive rather than racing a killer.
constexpr gint64 kTeardownWatchdogGraceUs = 30 * G_USEC_PER_SEC;

// Zero from the environment disables the watchdog, which is what you want when
// attaching a debugger to a hang.
gint64 watchdog_grace_us(gint64 fallback_us) {
  return hm::parse_watchdog_budget_us(g_getenv("HM_SHUTDOWN_WATCHDOG_SECONDS"), fallback_us);
}

using hm::ShutdownWatchdog;

} // namespace

/**
 * Function to destroy pipeline and release the resources, probes etc.
 */
gboolean stop_pipeline_gracefully(AppCtx* appCtx, GstClockTime timeout) {
  if (!appCtx || !appCtx->pipeline.pipeline) {
    return TRUE;
  }

  GstElement* pipeline = appCtx->pipeline.pipeline;
  const gint64 wait_started = g_get_monotonic_time();
  const gint64 timeout_us = static_cast<gint64>(timeout / GST_USECOND);
  const gint64 deadline = timeout_us > G_MAXINT64 - wait_started ? G_MAXINT64 : wait_started + timeout_us;
  const auto remaining_timeout = [deadline]() -> GstClockTime {
    const gint64 now = g_get_monotonic_time();
    return now >= deadline ? 0 : static_cast<GstClockTime>(deadline - now) * GST_USECOND;
  };
  // Source retirement and EOS delivery can take the same pad/state locks as
  // the final NULL transition. Guard the whole stop, before either can block,
  // with one deadline shared by all three steps.
  const gint64 grace_us = watchdog_grace_us(kShutdownWatchdogGraceUs);
  const gint64 watchdog_us =
      grace_us <= 0 ? 0 : (timeout_us > G_MAXINT64 - grace_us ? G_MAXINT64 : timeout_us + grace_us);
  ShutdownWatchdog watchdog("Pipeline graceful stop", watchdog_us);
  GstState current = GST_STATE_NULL;
  GstState pending = GST_STATE_VOID_PENDING;
  gst_element_get_state(pipeline, &current, &pending, 0);
  if (current == GST_STATE_NULL && pending == GST_STATE_VOID_PENDING) {
    return finalize_playtracker_telemetry(appCtx);
  }

  // A video worker can be waiting for an interactive scoreboard selection.
  // Release it before source retirement/EOS takes streaming and state locks.
  if (GstElement* cropper = appCtx->pipeline.common_elements.hmplaycropper_bin.playcropper)
    g_object_set(G_OBJECT(cropper), "cancel-pending-work", TRUE, nullptr);
  // Retire network transports before EOS can wait on an absent browser.
  prepare_webrtc_sinks_for_stop(pipeline);
  // A paused sink retains preroll buffers and cannot post EOS. Its borrowed
  // decoder buffers can also block reader retirement before EOS is sent.
  // Release that pause before either operation, under the same stop watchdog.
  // Do not wait for fresh preroll: retiring the sources below supplies EOS.
  // Completed/failed graphs must not restart processing during cleanup.
  if (!appCtx->eos_received && appCtx->return_value == 0 &&
      (current == GST_STATE_PAUSED || pending == GST_STATE_PAUSED)) {
    const auto paced = hm::gst::PacedPlayback::Find(pipeline);
    if (gst_element_set_state(pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE ||
        (paced && !paced->ResumeAudioClock())) {
      g_printerr("Pipeline could not resume to finalize EOS during shutdown\n");
      appCtx->return_value = -1;
    }
  }
  stop_uri_playlist_sources_gracefully(&appCtx->pipeline.multi_src_bin);
  if (appCtx->return_value != 0) {
    mark_playtracker_telemetry_failed(appCtx);
  }
  const gboolean eos_finalization_required = pipeline_requires_eos_finalization(appCtx);
  gboolean finalized = appCtx->eos_received || appCtx->return_value != 0;
  gboolean fatal_error = FALSE;
  if (!finalized) {
    if (gst_element_send_event(pipeline, gst_event_new_eos())) {
      GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(pipeline));
      while (!finalized && !fatal_error) {
        const gint64 now = g_get_monotonic_time();
        if (now >= deadline) {
          break;
        }
        GstMessage* message = gst_bus_timed_pop_filtered(
            bus,
            static_cast<GstClockTime>(deadline - now) * GST_USECOND,
            static_cast<GstMessageType>(GST_MESSAGE_EOS | GST_MESSAGE_ERROR));
        if (!message) {
          break;
        }
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_EOS) {
          appCtx->eos_received = TRUE;
          finalized = TRUE;
          mark_playtracker_telemetry_eos(appCtx);
        } else {
          bus_callback(bus, message, appCtx);
          fatal_error = appCtx->return_value != 0;
        }
        gst_message_unref(message);
      }
      gst_object_unref(bus);
    }
    if (!finalized) {
      if (eos_finalization_required || fatal_error) {
        mark_playtracker_telemetry_failed(appCtx);
        g_printerr(
            "%s; encoded output may be incomplete\n",
            fatal_error ? "Pipeline failed while finalizing EOS" : "Pipeline EOS finalization timed out");
        appCtx->return_value = -1;
      } else {
        g_printerr("Display-only pipeline did not post EOS before shutdown; stopping without output finalization\n");
        finalized = TRUE;
      }
    }
  }

  GstStateChangeReturn stop_result = GST_STATE_CHANGE_FAILURE;
  GstState stopped_current = GST_STATE_VOID_PENDING;
  GstState stopped_pending = GST_STATE_VOID_PENDING;
  {
    stop_result = gst_element_set_state(pipeline, GST_STATE_NULL);
    if (stop_result != GST_STATE_CHANGE_FAILURE) {
      stop_result = gst_element_get_state(
          pipeline,
          &stopped_current,
          &stopped_pending,
          stop_result == GST_STATE_CHANGE_ASYNC ? remaining_timeout() : 0);
    }
  }
  const gboolean stopped = stop_result == GST_STATE_CHANGE_SUCCESS && stopped_current == GST_STATE_NULL &&
      stopped_pending == GST_STATE_VOID_PENDING;
  if (!stopped) {
    mark_playtracker_telemetry_failed(appCtx);
    g_printerr("Pipeline NULL transition did not complete; DriveGPT CSVs will remain unpublished\n");
  }
  const gboolean telemetry_finalized = stopped && finalize_playtracker_telemetry(appCtx);
  if (stopped && !telemetry_finalized) {
    mark_playtracker_telemetry_failed(appCtx);
  }
  return stopped && finalized && telemetry_finalized;
}

void destroy_pipeline(AppCtx* appCtx) {
  if (!appCtx || appCtx->pipeline_cleanup_complete)
    return;

  NvDsConfig* config = &appCtx->config;
  guint i;
  GstBus* bus = NULL;

  if (g_getenv("HM_TEST_PIPELINE_DESTROY_INJECT_PENDING_PLAYLIST_CALLBACK")) {
    queue_uri_playlist_switch_callback_for_test(&appCtx->pipeline.multi_src_bin, 0, 5000);
  }
  // The performance timeout calls back into application code that queries
  // appCtx->pipeline. Remove it before any GstPipeline pointer can be cleared
  // or replaced; recreation installs a fresh timeout after publication.
  pause_perf_measurement(&appCtx->perf_struct);
  // Main-context URI work owns pointers into multi_src_bin. Fence it before
  // final teardown and every in-place recreation so no old-generation source
  // can run after GstElements or playlist mutexes have been replaced. Runtime
  // seek already does this before handing AppCtx to its worker; the operation
  // is deliberately idempotent for that path.
  suspend_uri_playlist_main_context_callbacks(&appCtx->pipeline.multi_src_bin);
  stop_pipeline_gracefully(appCtx, 5 * GST_SECOND);

  g_mutex_lock(&appCtx->app_lock);
  if (appCtx->pipeline.pipeline) {
    // Same unbounded synchronous transition, and this one runs under app_lock,
    // so wedging here also starves the bus callbacks that would report it.
    // destroy_smart_record_bin() is inside the guard because it joins the
    // smart-record threads and can stall on the same teardown.
    ShutdownWatchdog watchdog(
        "Pipeline teardown GST_STATE_NULL transition", watchdog_grace_us(kTeardownWatchdogGraceUs));
    destroy_smart_record_bin(&appCtx->pipeline.multi_src_bin);
    // A change down to NULL is synchronous: every element has stopped when this
    // returns, which is what the teardown below needs. Nothing waits on
    // app_cond for the bus to say so: a pipeline flushes its bus on the way to
    // NULL, so that state change is never delivered.
    gst_element_set_state(appCtx->pipeline.pipeline, GST_STATE_NULL);
  }
  g_mutex_unlock(&appCtx->app_lock);

  destroy_secondary_gie_bin(&appCtx->pipeline.common_elements.secondary_gie_bin);
  destroy_secondary_preprocess_bin(&appCtx->pipeline.common_elements.secondary_preprocess_bin);

  if (appCtx->pipeline.detection_snapshot_buffer_probe_id != 0) {
    if (config->primary_gie_config.enable) {
      NVGSTDS_ELEM_REMOVE_PROBE(
          appCtx->pipeline.detection_snapshot_buffer_probe_id,
          appCtx->pipeline.common_elements.primary_gie_bin.bin,
          "src");
    } else {
      NVGSTDS_ELEM_REMOVE_PROBE(
          appCtx->pipeline.detection_snapshot_buffer_probe_id,
          appCtx->pipeline.dsplaytracker_bin.elem_dsplaytracker,
          "sink");
    }
    appCtx->pipeline.detection_snapshot_buffer_probe_id = 0;
  }

  for (i = 0; i < appCtx->config.num_source_sub_bins; i++) {
    NvDsInstanceBin* bin = &appCtx->pipeline.instance_bins[i];
    if (config->osd_config.enable) {
      NVGSTDS_ELEM_REMOVE_PROBE(bin->all_bbox_buffer_probe_id, bin->osd_bin.nvosd, "sink");
    } else {
      NVGSTDS_ELEM_REMOVE_PROBE(bin->all_bbox_buffer_probe_id, bin->sink_bin.bin, "sink");
    }

    if (config->primary_gie_config.enable) {
      NVGSTDS_ELEM_REMOVE_PROBE(bin->primary_bbox_buffer_probe_id, bin->primary_gie_bin.bin, "src");
    }
  }
  if (appCtx->latency_info != NULL) {
    free(appCtx->latency_info);
    appCtx->latency_info = NULL;
  }
  if (appCtx->sensorInfoHash) {
    g_hash_table_destroy(appCtx->sensorInfoHash);
    appCtx->sensorInfoHash = NULL;
  }
  if (appCtx->perf_struct.FPSInfoHash) {
    g_hash_table_destroy(appCtx->perf_struct.FPSInfoHash);
    appCtx->perf_struct.FPSInfoHash = NULL;
  }

  destroy_sink_bin();
  if (appCtx->latency_lock_initialized) {
    g_mutex_clear(&appCtx->latency_lock);
    appCtx->latency_lock_initialized = FALSE;
  }

  if (appCtx->pipeline.pipeline) {
    bus = gst_pipeline_get_bus(GST_PIPELINE(appCtx->pipeline.pipeline));
    gst_bus_set_sync_handler(bus, NULL, NULL, NULL);
    if (appCtx->pipeline.bus_id != 0) {
      gst_bus_remove_watch(bus);
      appCtx->pipeline.bus_id = 0;
    }
    gst_object_unref(bus);
    {
      // The last reference: dispose walks the bin unlinking pads, so it takes
      // the same pad locks a dead streaming thread may still hold. Guard it
      // too -- a hang here is just as terminal as one in the transition, and
      // far more confusing because the pipeline has already reached NULL.
      ShutdownWatchdog watchdog("Pipeline dispose", watchdog_grace_us(kTeardownWatchdogGraceUs));
      gst_object_unref(appCtx->pipeline.pipeline);
    }
    appCtx->pipeline.pipeline = NULL;
    pause_perf_measurement(&appCtx->perf_struct);

    // for pipeline-recreate, reset rtsp source's depay, such as rtph264depay.
    NvDsSrcParentBin* pbin = &appCtx->pipeline.multi_src_bin;
    if (pbin) {
      NvDsSrcBin* src_bin;
      for (i = 0; i < MAX_SOURCE_BINS; i++) {
        src_bin = &pbin->sub_bins[i];
        if (src_bin && src_bin->config && src_bin->config->type == NV_DS_SOURCE_RTSP) {
          src_bin->depay = NULL;
        }
      }
    }
  }

  for (i = 0; i < MAX_MESSAGE_CONSUMERS; i++) {
    if (appCtx->c2d_ctx[i]) {
      stop_cloud_to_device_messaging(appCtx->c2d_ctx[i]);
      appCtx->c2d_ctx[i] = nullptr;
    }
  }
  reset_pipeline_generation_state(appCtx);
  appCtx->pipeline_cleanup_complete = TRUE;
}

void destroy_pipeline_for_recreate(AppCtx* appCtx) {
  if (!appCtx) {
    return;
  }
  // A replacement generation will open/finalize its own sinks. Treat the old
  // generation as already finalized so destroy_pipeline does not wait for EOS
  // on a pipeline intentionally paused at a calibration boundary.
  appCtx->eos_received = TRUE;
  destroy_pipeline(appCtx);
}

gboolean stop_sources_for_seek(AppCtx* appCtx) {
  ShutdownWatchdog watchdog("Playback seek source teardown", watchdog_grace_us(kTeardownWatchdogGraceUs));
  auto& sources = appCtx->pipeline.multi_src_bin;
  if (gst_element_set_state(appCtx->pipeline.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE ||
      gst_element_set_state(sources.bin, GST_STATE_NULL) == GST_STATE_CHANGE_FAILURE)
    return FALSE;
  release_stopped_uri_playlist_decoders(&sources);
  return TRUE;
}

gboolean pause_pipeline(AppCtx* appCtx) {
  if (!appCtx || !appCtx->pipeline.pipeline) {
    return FALSE;
  }
  GstState cur;
  GstState pending;
  GstStateChangeReturn ret;
  constexpr GstClockTime timeout = 5 * GST_SECOND;

  ret = gst_element_get_state(appCtx->pipeline.pipeline, &cur, &pending, 0);
  if (ret == GST_STATE_CHANGE_FAILURE || ret == GST_STATE_CHANGE_ASYNC) {
    return FALSE;
  }

  if (cur == GST_STATE_PAUSED) {
    set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, TRUE);
    return TRUE;
  } else if (cur == GST_STATE_PLAYING) {
    const auto paced = hm::gst::PacedPlayback::Find(appCtx->pipeline.pipeline);
    if (paced && !paced->PreparePause())
      return FALSE;
    set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, TRUE);
    if (gst_element_set_state(appCtx->pipeline.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
      set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, FALSE);
      if (paced)
        paced->ResumeAudioClock();
      return FALSE;
    }
    ret = gst_element_get_state(appCtx->pipeline.pipeline, &cur, &pending, timeout);
    if (ret == GST_STATE_CHANGE_FAILURE || ret == GST_STATE_CHANGE_ASYNC || cur != GST_STATE_PAUSED ||
        (pending != GST_STATE_VOID_PENDING && pending != GST_STATE_PAUSED)) {
      if (cur != GST_STATE_PAUSED && pending != GST_STATE_PAUSED) {
        set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, FALSE);
        if (paced)
          paced->ResumeAudioClock();
      }
      return FALSE;
    }
    pause_perf_measurement(&appCtx->perf_struct);
    return TRUE;
  } else {
    return FALSE;
  }
}

gboolean resume_pipeline(AppCtx* appCtx) {
  if (!appCtx || !appCtx->pipeline.pipeline) {
    return FALSE;
  }
  GstState cur;
  GstState pending;
  GstStateChangeReturn ret;
  constexpr GstClockTime timeout = 5 * GST_SECOND;

  ret = gst_element_get_state(appCtx->pipeline.pipeline, &cur, &pending, 0);
  if (ret == GST_STATE_CHANGE_FAILURE || ret == GST_STATE_CHANGE_ASYNC) {
    return FALSE;
  }

  if (cur == GST_STATE_PLAYING) {
    const auto paced = hm::gst::PacedPlayback::Find(appCtx->pipeline.pipeline);
    if (paced && !paced->ResumeAudioClock())
      return FALSE;
    set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, FALSE);
    return TRUE;
  } else if (cur == GST_STATE_PAUSED) {
    if (gst_element_set_state(appCtx->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
      return FALSE;
    }
    // Playback has been requested, so a peer blocking asynchronous preroll
    // must once again spend the stall budget even if PLAYING takes time.
    set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, FALSE);
    ret = gst_element_get_state(appCtx->pipeline.pipeline, &cur, &pending, timeout);
    if (ret == GST_STATE_CHANGE_FAILURE || ret == GST_STATE_CHANGE_ASYNC || cur != GST_STATE_PLAYING ||
        (pending != GST_STATE_VOID_PENDING && pending != GST_STATE_PLAYING)) {
      return FALSE;
    }
    const auto paced = hm::gst::PacedPlayback::Find(appCtx->pipeline.pipeline);
    if (paced && !paced->ResumeAudioClock())
      return FALSE;
    resume_perf_measurement(&appCtx->perf_struct);
    set_uri_playlist_waits_paused(&appCtx->pipeline.multi_src_bin, FALSE);
    return TRUE;
  } else {
    return FALSE;
  }
}

bool HmApp::pause() {
  // if (!pipeline.pipeline) {
  //   return false;
  // }
  // GstElement* multiSrcBin = gst_bin_get_by_name(GST_BIN(pipeline.pipeline), "multi_src_bin");
  // if (!multiSrcBin) {
  //   g_printerr("Could not find multi_src_bin element.\n");
  //   gst_object_unref(pipeline.pipeline);
  //   return false;
  // }
  return true;
}
