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

// NVIDIA's side of two functions of the application's sources (ApplicationSources.h): what the
// application's bus handler did about an error one of the sources posted, and what its teardown
// forgot of the sources. Both are lines of deepstream_app.cpp, which had them from the sample
// application, taken over statement for statement: bus_callback()'s walk from the element that
// posted an error to the source it belongs to, the file's line this repository added to it, and
// the restart of a network camera; and destroy_pipeline()'s loop over the depayloaders. The
// other functions of the header are in DeepStreamApplicationSources.cpp, which holds none of the
// sample's text. Only NVIDIA's build compiles this file.
#include "src/apps/apps-common/ApplicationSources.h"

#include "hstream/src/apps/apps-common/deepstream_sources.h"

#include <gst/gst.h>

namespace hm::sources {

// bus_callback()'s lines for an error, between its report of the error and what it does when the
// run fails. `restart` stands where they read the configuration: whether its first source is an
// RTSP camera. The index the walk leaves is the source's when it found one, and the number of
// sources when it looked and found none.
gboolean RecoverFromError(
    NvDsSrcParentBin* sources,
    GstMessage* message,
    const GError* error,
    const gchar* debuginfo,
    gboolean restart) {
  guint i = 0;
  NvDsSrcParentBin* bin = sources;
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

  if ((i != bin->num_bins) && restart) {
    // Error from one of RTSP source.
    NvDsSrcBin* subBin = &bin->sub_bins[i];

    if (!subBin->reconfiguring || g_strrstr(debuginfo, "500 (Internal Server Error)")) {
      subBin->reconfiguring = TRUE;
      g_timeout_add(0, reset_source_pipeline, subBin);
    }
    return TRUE;
  }
  return FALSE;
}

// destroy_pipeline()'s lines after its pipeline's last reference is dropped.
void TearDown(NvDsSrcParentBin* sources) {
  guint i;
  // for pipeline-recreate, reset rtsp source's depay, such as rtph264depay.
  NvDsSrcParentBin* pbin = sources;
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

} // namespace hm::sources
