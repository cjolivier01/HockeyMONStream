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
 * src/apps/common/src/deepstream_dsexample.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

// NVIDIA's mask bin: the builder of the bin that prunes detections by the rink mask
// (deepstream_dsfieldmask.h). It stood in deepstream_dsfieldmask.cpp, whose notice this file carries. It
// makes NVIDIA's mask element, which the factory table names, and gives it its four settings by name,
// which is why it is NVIDIA's side: another backend's mask element is configured another way.

#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <gst/gst.h>

/**
 *  ______  _       _     _ __  __             _
 * |  ____|(_)     | |   | |  \/  |           | |
 * | |__    _  ___ | | __| | \  / | __ _  ___ | | __
 * |  __|  | |/ _ \| |/ _` | |\/| |/ _` |/ __|| |/ /
 * | |     | |  __/| | (_| | |  | | (_| |\__ \|   <
 * |_|     |_|\___||_|\__,_|_|  |_|\__,_||___/|_|\_\
 *
 */

// Create bin, add queue and the element, link all elements and ghost pads,
// Set the element properties from the parsed config
gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin) {
  gboolean ret = FALSE;
  bin->bin = gst_bin_new("dsfieldmask_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_bin'");
    goto done;
  }

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "dsfieldmask_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_queue'");
    goto done;
  }

  bin->elem_dsfieldmask = gst_element_factory_make(hm::factories::FieldMask(), "dsfieldmask0");
  if (!bin->elem_dsfieldmask) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask0'");
    goto done;
  }

  bin->pre_conv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "dsfieldmask_conv0");
  if (!bin->pre_conv) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_conv0'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "dsfieldmask_caps");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_caps'");
    goto done;
  }

  gst_bin_add_many(GST_BIN(bin->bin), bin->queue, bin->pre_conv, bin->cap_filter, bin->elem_dsfieldmask, NULL);

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->pre_conv);
  NVGSTDS_LINK_ELEMENT(bin->pre_conv, bin->cap_filter);
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->elem_dsfieldmask);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->elem_dsfieldmask, "src");
  // assert(false);
  // assert(strlen(config->detection_mask_file) > 0);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "unique-id", config->unique_id, "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "detection-mask", config->detection_mask_file, NULL);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "require-existing-mask", config->require_existing_mask, NULL);
  if (!hm::gst::apply_plugin_properties(G_OBJECT(bin->elem_dsfieldmask), config->plugin_properties)) {
    goto done;
  }
  g_object_set(G_OBJECT(bin->pre_conv), "gpu-id", config->gpu_id, NULL);

  g_object_set(G_OBJECT(bin->pre_conv), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;
}
