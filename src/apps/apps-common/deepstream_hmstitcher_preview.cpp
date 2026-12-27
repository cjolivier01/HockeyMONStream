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

// NVIDIA's side of the stitcher's own preview sink, which deepstream_dsfieldmask.h declares: the two
// preview gates, a queue, the converter, its caps and the GPU preview sink, behind the stitcher's output
// tee. The statements came from create_hmstitcher_bin in deepstream_dsfieldmask.cpp, where they stood
// behind the same condition, and the two comments above are that file's and stand for them here.
// docs/gpu-backend-one-application-plan.md, unit 17.

#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "deepstream_hm_bin_helpers.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/NativePreviewResolution.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"

#include <gst/gst.h>
#include <nvbufsurface.h>

namespace from_deepstream_dsfieldmask {

// The statements as they stood in create_hmstitcher_bin, in a function of that name: the messages
// print the function they are in.
static gboolean create_hmstitcher_bin(HmStitcherConfig* config, HmStitcherBin* bin) {
  gboolean ret = FALSE;
  {
    if (!hm::gpu_preview::renderer_available() || !hm::gpu_preview::register_elements()) {
      NVGSTDS_ERR_MSG_V("GPU-native stitching preview is unavailable on this platform");
      goto done;
    }
    HMGST_ELEMENT_MAKE_BINADD(
        bin->preview_ingress_isolation, "hmpreviewisolation", "hmstitcher_preview_ingress_isolation");
    HMGST_ELEMENT_MAKE_BINADD(bin->preview_queue, NVDS_ELEM_QUEUE, "hmstitcher_preview_queue");
    HMGST_ELEMENT_MAKE_BINADD(bin->preview_isolation, "hmpreviewisolation", "hmstitcher_preview_isolation");
    HMGST_ELEMENT_MAKE_BINADD(bin->preview_converter, NVDS_ELEM_VIDEO_CONV, "hmstitcher_preview_converter");
    HMGST_ELEMENT_MAKE_BINADD(bin->preview_caps_filter, NVDS_ELEM_CAPS_FILTER, "hmstitcher_preview_caps");
    HMGST_ELEMENT_MAKE_BINADD(bin->preview_sink, "hmgpupreviewsink", "hmstitcher_preview_sink");

    g_object_set(
        G_OBJECT(bin->preview_queue),
        "leaky",
        2,
        "max-size-buffers",
        1,
        "max-size-bytes",
        0,
        "max-size-time",
        static_cast<guint64>(0),
        NULL);
    g_object_set(
        G_OBJECT(bin->preview_converter),
        "gpu-id",
        config->gpu_id,
        "nvbuf-memory-type",
        NVBUF_MEM_CUDA_DEVICE,
        "output-buffers",
        1,
        NULL);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
    g_object_set(G_OBJECT(bin->preview_converter), "compute-hw", 1, NULL);
#endif
    const auto preview_limits = hm::preview::LoadDesktopResolution();
    if (!preview_limits.ok() ||
        !hm::preview::ConfigureNativePreviewResolution(
            bin->preview_converter, bin->preview_caps_filter, *preview_limits, 1)) {
      NVGSTDS_ERR_MSG_V("Could not configure native stitching preview dimensions");
      goto done;
    }
    g_object_set(G_OBJECT(bin->preview_ingress_isolation), "channel", "stitched", "active", FALSE, NULL);
    g_object_set(G_OBJECT(bin->preview_isolation), "channel", "stitched", "active", FALSE, NULL);
    g_object_set(
        G_OBJECT(bin->preview_sink),
        "channel",
        "stitched",
        "gpu-id",
        config->gpu_id,
        "sync",
        FALSE,
        "async",
        FALSE,
        "qos",
        FALSE,
        "enable-last-sample",
        FALSE,
        NULL);
    if (!link_to_tee(bin->output_tee, bin->preview_ingress_isolation) ||
        !gst_element_link_many(
            bin->preview_ingress_isolation,
            bin->preview_queue,
            bin->preview_isolation,
            bin->preview_converter,
            bin->preview_caps_filter,
            bin->preview_sink,
            NULL)) {
      NVGSTDS_ERR_MSG_V("Failed to link hmstitcher UI preview branch");
      goto done;
    }
  }

  ret = TRUE;

done:
  return ret;
}

} // namespace from_deepstream_dsfieldmask

gboolean create_hmstitcher_preview_sink(HmStitcherConfig* config, HmStitcherBin* bin) {
  return from_deepstream_dsfieldmask::create_hmstitcher_bin(config, bin);
}
