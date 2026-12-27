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

// NVIDIA's side of what the application asks of an instance's sinks (deepstream_sinks.h): the
// record that deepstream_sink_bin.cpp's builders fill, each member read as the application's own
// files read it before they asked here, and the search create_pipeline made for its latency
// probe, taken out of deepstream_app.cpp. And the render sink a launch with a window takes, which
// PipelineApp.cpp chose itself. Only the NVIDIA application compiles this file.

#include "hstream/src/apps/apps-common/deepstream_sinks.h"

#include <cstdlib>

GstElement* sink_bin_element(const NvDsSinkBin* bin) {
  return bin->bin;
}

gboolean sink_bin_takes_stitched_canvas(const NvDsSinkBin* bin) {
  return bin->stitched_queue != NULL;
}

GstElement* sink_bin_tee(const NvDsSinkBin* bin) {
  return bin->tee;
}

GstElement* sink_bin_branch_sink(const NvDsSinkBin* bin, guint branch) {
  return bin->sub_bins[branch].sink;
}

GstElement* sink_bin_branch_queue(const NvDsSinkBin* bin, guint branch) {
  return bin->sub_bins[branch].queue;
}

// The search create_pipeline made for its latency probe: the first branch with
// a sink, at the sink's own pad or, where the sink has none of that name, at
// the pad of the branch's bin. A branch with neither is passed over.
GstPad* sink_bin_first_input_pad(const NvDsSinkBin* bin) {
  for (int k = 0; k < MAX_SINK_BINS; k++) {
    if (bin->sub_bins[k].sink) {
      GstElement* probe_element = bin->sub_bins[k].sink;
      GstPad* probe_pad = gst_element_get_static_pad(probe_element, "sink");
      if (!probe_pad && bin->sub_bins[k].bin) {
        probe_element = bin->sub_bins[k].bin;
        probe_pad = gst_element_get_static_pad(probe_element, "sink");
      }
      if (!probe_pad) {
        continue;
      }
      return probe_pad;
    }
  }
  return NULL;
}

// The sink a window is given: the render sink is chosen by HM_RENDER_SINK, which the sink bin reads when it
// builds one, and a window needs the sink that is shown in it. The choice is made here for a launch with a
// window, and a choice the launch's environment made otherwise is said to be set aside. Off the Jetson only:
// there the render sink is another.
void prefer_render_sink_for_window(gint64 window_id) {
#ifndef IS_TEGRA
  if (window_id > 0) {
    const char* configured_sink = std::getenv("HM_RENDER_SINK");
    if (configured_sink != nullptr && *configured_sink != '\0' &&
        g_ascii_strcasecmp(configured_sink, "ximagesink") != 0 && g_ascii_strcasecmp(configured_sink, "ximage") != 0) {
      g_printerr(
          "Ignoring HM_RENDER_SINK=%s because --render-window-id requires the stable ximagesink X11 embedding "
          "path\n",
          configured_sink);
    }
    ::setenv("HM_RENDER_SINK", "ximagesink", 1);
  }
#else
  (void)window_id;
#endif
}
