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
 * src/apps/common/src/deepstream-yaml/deepstream_dewarper_yaml.cpp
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

gboolean parse_dewarper_yaml(NvDsDewarperConfig* config, const YAML::Node& yaml_node, const std::string& config_dir) {
  gboolean ret = FALSE;

  for (YAML::const_iterator itr = yaml_node.begin(); itr != yaml_node.end(); ++itr) {
    std::string paramKey = itr->first.as<std::string>();
    if (paramKey == "enable") {
      config->enable = itr->second.as<gboolean>();
    } else if (paramKey == "gpu-id") {
      config->gpu_id = itr->second.as<guint>();
    } else if (paramKey == "source-id") {
      config->source_id = itr->second.as<guint>();
    } else if (paramKey == "num-output-buffers") {
      config->num_out_buffers = itr->second.as<guint>();
    } else if (paramKey == "num-batch-buffers") {
      config->num_batch_buffers = itr->second.as<guint>();
    } else if (paramKey == "config-file") {
      std::string temp = itr->second.as<std::string>();
      char* str = (char*)malloc(sizeof(char) * 1024);
      std::strncpy(str, temp.c_str(), 1023);
      config->config_file = (char*)malloc(sizeof(char) * 1024);
      if (!get_absolute_file_path_yaml(config_dir.c_str(), str, config->config_file)) {
        g_printerr("Error: Could not parse config-file in dewarper.\n");
        g_free(str);
        goto done;
      }
      g_free(str);
    } else if (paramKey == "nvbuf-memory-type") {
      config->nvbuf_memory_type = itr->second.as<guint>();
    } else if (paramKey == "num-surfaces-per-frame") {
      config->num_surfaces_per_frame = itr->second.as<guint>();
    } else {
      cout << "[WARNING] Unknown param found in dewarper: " << paramKey << endl;
    }
  }

  ret = TRUE;
done:
  if (!ret) {
    cout << __func__ << " failed" << endl;
  }
  return ret;
}
