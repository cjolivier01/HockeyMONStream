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

// NVIDIA's side of the sample features' seam, which SampleFeatureHooks.h declares: the optional
// features of the sample application that this product does not use, taken out of
// deepstream_app.cpp so that it names nothing of them, and registered with it as hooks when the
// program starts. Only the NVIDIA application compiles this file.
//
// The SDK's custom messages are read here: a stream that nvmultiurisrcbin's REST interface added
// or removed, with the records the performance display keeps of each, and an RTSP source whose
// reconnects were given up. nvmultiurisrcbin, once the source bin has made it, is given the
// configuration's values here. The converter of messages (nvmsgconv) is put behind the last
// common element, and the broker's sink is linked to the analytics tee. Cloud-to-device messages
// are started when a pipeline is made and stopped when it is destroyed. Smart record's contexts
// are destroyed with the pipeline.
//
// A function below that took statements out of a function of deepstream_app.cpp and prints
// through the sample's message macros keeps that function's name, inside from_deepstream_app:
// the macros print __func__, and a message keeps its words that way.

#include "SampleFeatureHooks.h"

#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"

#include <gst/gst.h>

#include <gst-nvdscommonconfig.h>
#include <gst-nvdscustommessage.h>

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

static NvDsSensorInfo* s_sensor_info_create(NvDsSensorInfo* sensor_info);
static void s_sensor_info_destroy(NvDsSensorInfo* sensor_info);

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

namespace {
namespace from_deepstream_app {

// The custom messages, which were the end of bus_callback()'s case for an element's message.
// FALSE ends the bus watch.
gboolean bus_callback(AppCtx* appCtx, GstMessage* message) {
  switch (GST_MESSAGE_TYPE(message)) {
    case GST_MESSAGE_ELEMENT: {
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

// The converter of messages, which create_common_elements() added behind its last element.
gboolean create_common_elements(NvDsConfig* config, NvDsPipeline* pipeline, GstElement** src_elem) {
  gboolean ret = FALSE;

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

  ret = TRUE;
done:
  return ret;
}

// The cloud-to-device messages, which create_pipeline() started last.
gboolean create_pipeline(AppCtx* appCtx) {
  gboolean ret = FALSE;
  NvDsConfig* config = &appCtx->config;
  guint i;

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

  ret = TRUE;
done:
  return ret;
}

} // namespace from_deepstream_app

// What reset_pipeline_generation_state() did with the cloud-to-device contexts.
void reset_generation(AppCtx* appCtx) {
  for (NvDsC2DContext*& context : appCtx->c2d_ctx) {
    context = nullptr;
  }
}

// The values create_pipeline() gave nvmultiurisrcbin once the source bin had made it.
void configure_multi_uri_source(NvDsConfig* config, NvDsPipeline* pipeline) {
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
}

// destroy_pipeline()'s call. Besides the record contexts, the source bin's function sets the
// bin's count of sources to zero.
void destroy_smart_record(AppCtx* appCtx) {
  destroy_smart_record_bin(&appCtx->pipeline.multi_src_bin);
}

// What destroy_pipeline() did with the cloud-to-device messages.
void stop_cloud_messages(AppCtx* appCtx) {
  guint i;

  for (i = 0; i < MAX_MESSAGE_CONSUMERS; i++) {
    if (appCtx->c2d_ctx[i]) {
      stop_cloud_to_device_messaging(appCtx->c2d_ctx[i]);
      appCtx->c2d_ctx[i] = nullptr;
    }
  }
}

const hm::application::SampleFeatureHooks kHooks = {
    reset_generation,
    configure_multi_uri_source,
    from_deepstream_app::create_common_elements,
    add_and_link_broker_sink,
    from_deepstream_app::create_pipeline,
    destroy_smart_record,
    stop_cloud_messages,
    from_deepstream_app::bus_callback,
};

// Registered while the program's static objects are made, which is before main() and before any
// pipeline: nothing of the application has to ask for it.
const struct Registration {
  Registration() {
    hm::application::RegisterSampleFeatureHooks(&kHooks);
  }
} kRegistration;

} // namespace
