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
 * src/apps/common/src/deepstream_primary_gie_bin.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include <assert.h>
#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>
#include <linux/limits.h> /* For PATH_MAX */
#include <stdio.h>
#include <string.h>
#include "deepstream_common.h"
#include "deepstream_primary_gie.h"
#include "hstream/src/apps/apps-common/TiledInference.h"

#if NVDS_VERSION_MAJOR > 6 || (NVDS_VERSION_MAJOR == 6 && NVDS_VERSION_MINOR >= 2)
#define HAS_INT64
#endif

static void write_infer_output_to_file(
    GstBuffer* buf,
    NvDsInferNetworkInfo* network_info,
    NvDsInferLayerInfo* layers_info,
    guint num_layers,
    guint batch_size,
    gpointer user_data) {
  NvDsGieConfig* config = (NvDsGieConfig*)user_data;
  guint i;

  /* "gst_buffer_get_nvstream_meta()" can be called on the GstBuffer to get more
   * information about the buffer.*/

  for (i = 0; i < num_layers; i++) {
    NvDsInferLayerInfo* info = &layers_info[i];
    guint element_size = 0;
    guint j;
    FILE* file;
    gchar file_name[PATH_MAX];
    gchar layer_name[128];

    switch (info->dataType) {
      case FLOAT:
        element_size = 4;
        break;
      case HALF:
        element_size = 2;
        break;
      case INT32:
        element_size = 4;
        break;
      case INT8:
        element_size = 1;
        break;
#ifdef HAS_INT64
      case INT64:
        element_size = 8;
        break;
#endif
    }

    g_strlcpy(layer_name, info->layerName, 128);
    for (j = 0; layer_name[j] != '\0'; j++) {
      layer_name[j] = (layer_name[j] == '/') ? '_' : layer_name[j];
    }

    g_snprintf(
        file_name,
        PATH_MAX,
        "%s/%s_batch%010lu_batchsize%02d.bin",
        config->raw_output_directory,
        layer_name,
        config->file_write_frame_num,
        batch_size);
    file_name[PATH_MAX - 1] = '\0';

    file = fopen(file_name, "w");
    if (!file) {
      g_printerr("Could not open file '%s' for writing:%s\n", file_name, strerror(errno));
      continue;
    }
    fwrite(info->buffer, element_size, info->inferDims.numElements * batch_size, file);
    fclose(file);
  }
  config->file_write_frame_num++;
}

#define GST_CAPS_FEATURE_MEMORY_NVMM "memory:NVMM"

gboolean create_primary_gie_bin(NvDsGieConfig* config, NvDsPrimaryGieBin* bin) {
  gboolean ret = FALSE;
  gst_nvinfer_raw_output_generated_callback out_callback = write_infer_output_to_file;

  bin->bin = gst_bin_new("primary_gie_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'primary_gie_bin'");
    goto done;
  }

  bin->nvvidconv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "primary_gie_conv");
  if (!bin->nvvidconv) {
    NVGSTDS_ERR_MSG_V("Failed to create 'primary_gie_conv'");
    goto done;
  }

  // BEGIN CAPS FILTER
  if (config->processing_width && config->processing_height) {
    // get_caps(bin->nvvidconv);

    bin->capsfilter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "primary_gie_capsfilter");
    if (!bin->capsfilter) {
      NVGSTDS_ERR_MSG_V("Failed to create 'primary_gie_capsfilter'");
      goto done;
    }
    auto caps = gst_caps_new_simple(
        "video/x-raw",
        "format",
        G_TYPE_STRING,
        //"{ I420, NV12, P010_10LE, BGRx, RGBA, Y444, GRAY8, GRAY16_LE, GBR, RGB, BGR, BGR10A2_LE, RGB10A2_LE, UYVP,
        // UYVY }",
        "NV12",
        "width",
        G_TYPE_INT,
        config->processing_width,
        "height",
        G_TYPE_INT,
        config->processing_height,
        "framerate",
        GST_TYPE_FRACTION_RANGE,
        0,
        1, // Min fraction (0/1)
        2147483647,
        1,
        NULL);

// Convert the caps to a string and print it
#define GST_CAPS_FEATURE_MEMORY_NVMM "memory:NVMM"
    // "{ NV12, RGBA, I420 }"
    auto feature = gst_caps_features_new(MEMORY_FEATURES, GST_CAPS_FEATURE_MEMORY_NVMM, NULL);
    gst_caps_set_features(caps, 0, feature);
    g_object_set(G_OBJECT(bin->capsfilter), "caps", caps, NULL);

    gchar* caps_str = gst_caps_to_string(caps);
    g_print("Caps: %s\n", caps_str);

    // Clean up
    g_free(caps_str);

    gst_caps_unref(caps);
  } else {
    // Both shpuld be zero
    assert(!config->processing_width && !config->processing_height);
  }
  // END CAPS FILTER

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "primary_gie_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'primary_gie_queue'");
    goto done;
  }

  switch (config->plugin_type) {
    case NV_DS_GIE_PLUGIN_INFER:
      bin->primary_gie = gst_element_factory_make(NVDS_ELEM_PGIE, "primary_gie");
      break;
    case NV_DS_GIE_PLUGIN_INFER_SERVER:
      bin->primary_gie = gst_element_factory_make(NVDS_ELEM_INFER_SERVER, "primary_gie");
      break;
    default:
      NVGSTDS_ERR_MSG_V(
          "Failed to create 'primary_gie' "
          "on unknown plugin_type");
      goto done;
  }

  if (!bin->primary_gie) {
    NVGSTDS_ERR_MSG_V("Failed to create 'primary_gie'");
    goto done;
  }

  g_object_set(
      G_OBJECT(bin->primary_gie), "config-file-path", GET_FILE_PATH(config->config_file_path), "process-mode", 1, NULL);

  g_object_set(G_OBJECT(bin->primary_gie), "input-tensor-meta", config->input_tensor_meta, NULL);

  if (config->is_batch_size_set)
    g_object_set(G_OBJECT(bin->primary_gie), "batch-size", config->batch_size, NULL);

  if (config->is_interval_set)
    g_object_set(G_OBJECT(bin->primary_gie), "interval", config->interval, NULL);

  if (config->is_unique_id_set)
    g_object_set(G_OBJECT(bin->primary_gie), "unique-id", config->unique_id, NULL);

  if (config->is_gpu_id_set && NV_DS_GIE_PLUGIN_INFER_SERVER == config->plugin_type) {
    NVGSTDS_INFO_MSG_V(
        "gpu-id: %u in primary-gie group is ignored, "
        "only accept in nvinferserver's config",
        config->gpu_id);
  }

  if (config->raw_output_directory) {
    g_object_set(
        G_OBJECT(bin->primary_gie),
        "raw-output-generated-callback",
        out_callback,
        "raw-output-generated-userdata",
        config,
        NULL);
  }

  if (NV_DS_GIE_PLUGIN_INFER == config->plugin_type) {
    if (config->is_gpu_id_set)
      g_object_set(G_OBJECT(bin->primary_gie), "gpu-id", config->gpu_id, NULL);

    if (config->model_engine_file_path) {
      g_object_set(
          G_OBJECT(bin->primary_gie), "model-engine-file", GET_FILE_PATH(config->model_engine_file_path), NULL);
    }
  }

  g_object_set(G_OBJECT(bin->nvvidconv), "gpu-id", config->gpu_id, NULL);

  if (config->tiled_inference) {
    if (config->plugin_type != NV_DS_GIE_PLUGIN_INFER || config->input_tensor_meta ||
        config->processing_width || config->processing_height) {
      NVGSTDS_ERR_MSG_V("Tiling requires native nvinfer with the original stitched surface");
      goto done;
    }
    const auto status = hm::pipeline::InstallTiledInference(
        bin->primary_gie, GET_FILE_PATH(config->config_file_path), {config->tile_overlap, config->tile_merge_iou});
    if (!status.ok()) {
      NVGSTDS_ERR_MSG_V("%s", status.ToString().c_str());
      goto done;
    }
  }
  g_object_set(G_OBJECT(bin->nvvidconv), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

  if (bin->capsfilter) {
    gst_bin_add_many(GST_BIN(bin->bin), bin->capsfilter, NULL);
  }
  gst_bin_add_many(GST_BIN(bin->bin), bin->queue, bin->nvvidconv, bin->primary_gie, NULL);

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->nvvidconv);

  if (bin->capsfilter) {
    NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->capsfilter);
    NVGSTDS_LINK_ELEMENT(bin->capsfilter, bin->primary_gie);
  } else {
    NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->primary_gie);
  }

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->primary_gie, "src");

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");

  ret = TRUE;
done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}
