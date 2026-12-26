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
 * src/apps/common/src/deepstream_streammux.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include "deepstream_streammux.h"
#include <string.h>
#include "deepstream_common.h"
#include "hstream/src/apps/apps-common/HStreamLosslessMux.h"

// Create bin, add queue and the element, link all elements and ghost pads,
// Set the element properties from the parsed config
gboolean set_streammux_properties(NvDsStreammuxConfig* config, GstElement* element) {
  gboolean ret = FALSE;
  const gchar* new_mux_str = g_getenv("USE_NEW_NVSTREAMMUX");
  // The properties below exist only on the legacy mux. hstreamlosslessmux is
  // built from the replacement regardless of the variable, so ask the element
  // rather than the environment before writing them to it.
  gboolean use_new_mux = is_hstream_lossless_nvstreammux(element) || !g_strcmp0(new_mux_str, "yes");

  if (!use_new_mux) {
    g_object_set(G_OBJECT(element), "gpu-id", config->gpu_id, NULL);

    g_object_set(G_OBJECT(element), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

    g_object_set(G_OBJECT(element), "live-source", config->live_source, NULL);

    g_object_set(G_OBJECT(element), "batched-push-timeout", config->batched_push_timeout, NULL);

    g_object_set(G_OBJECT(element), "compute-hw", config->compute_hw, NULL);

    if (config->buffer_pool_size >= 4) {
      g_object_set(G_OBJECT(element), "buffer-pool-size", config->buffer_pool_size, NULL);
    }

    g_object_set(G_OBJECT(element), "enable-padding", config->enable_padding, NULL);

    if (config->pipeline_width && config->pipeline_height) {
      g_object_set(G_OBJECT(element), "width", config->pipeline_width, NULL);
      g_object_set(G_OBJECT(element), "height", config->pipeline_height, NULL);
    }
    if (!config->use_nvmultiurisrcbin) {
      g_object_set(G_OBJECT(element), "async-process", config->async_process, NULL);
    }
  }

  if (config->batch_size && !config->use_nvmultiurisrcbin) {
    g_object_set(G_OBJECT(element), "batch-size", config->batch_size, NULL);
  }

  g_object_set(G_OBJECT(element), "attach-sys-ts", config->attach_sys_ts_as_ntp, NULL);

  if (config->config_file_path) {
    g_object_set(G_OBJECT(element), "config-file-path", GET_FILE_PATH(config->config_file_path), NULL);
  }

  g_object_set(G_OBJECT(element), "frame-duration", config->frame_duration, NULL);

  g_object_set(G_OBJECT(element), "frame-num-reset-on-stream-reset", config->frame_num_reset_on_stream_reset, NULL);

  g_object_set(G_OBJECT(element), "sync-inputs", config->sync_inputs, NULL);

  g_object_set(G_OBJECT(element), "max-latency", config->max_latency, NULL);
  g_object_set(G_OBJECT(element), "frame-num-reset-on-eos", config->frame_num_reset_on_eos, NULL);
  g_object_set(G_OBJECT(element), "drop-pipeline-eos", config->no_pipeline_eos, NULL);

  if (config->extract_sei_type5_data) {
    g_object_set(G_OBJECT(element), "extract-sei-type5-data", config->extract_sei_type5_data, NULL);
  }
  if (config->num_surface_per_frame > 1) {
    g_object_set(G_OBJECT(element), "num-surfaces-per-frame", config->num_surface_per_frame, NULL);
  }

  ret = TRUE;

  return ret;
}
