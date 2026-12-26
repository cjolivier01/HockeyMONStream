/*
 * SPDX-FileCopyrightText: Copyright (c) 2022-2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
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
 * src/apps/common/src/deepstream-yaml/deepstream_dsexample_yaml.cpp
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include <cstring>
#include <iostream>
#include <string>
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"

using std::cout;
using std::endl;

gboolean parse_dsexample_yaml(NvDsDsExampleConfig* config, const YAML::Node& yaml_node) {
  gboolean ret = FALSE;
  for (YAML::const_iterator itr = yaml_node.begin(); itr != yaml_node.end(); ++itr) {
    std::string paramKey = itr->first.as<std::string>();
    if (paramKey == "enable") {
      config->enable = itr->second.as<gboolean>();
    } else if (paramKey == "full-frame") {
      config->full_frame = itr->second.as<gboolean>();
    } else if (paramKey == "processing-width") {
      config->processing_width = itr->second.as<gint>();
    } else if (paramKey == "processing-height") {
      config->processing_height = itr->second.as<gint>();
    } else if (paramKey == "batch-size") {
      config->batch_size = itr->second.as<gint>();
    } else if (paramKey == "blur-objects") {
      config->blur_objects = itr->second.as<gboolean>();
    } else if (paramKey == "unique-id") {
      config->unique_id = itr->second.as<guint>();
    } else if (paramKey == "detection-mask") {
      std::string fn = itr->second.as<std::string>();
      strncpy(
          config->detection_mask_file,
          fn.c_str(),
          std::min(sizeof(config->detection_mask_file) / sizeof(config->detection_mask_file[0]) - 1, fn.size()));
    } else if (paramKey == "gpu-id") {
      config->gpu_id = itr->second.as<guint>();
    } else if (paramKey == "nvbuf-memory-type") {
      config->nvbuf_memory_type = itr->second.as<guint>();
    } else {
      cout << "[WARNING] Unknown param found in dsexample: " << paramKey << endl;
    }
  }

  ret = TRUE;

  if (!ret) {
    cout << __func__ << " failed" << endl;
  }
  return ret;
}
