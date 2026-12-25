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
 * src/apps/common/src/deepstream-yaml/deepstream_tracker_yaml.cpp
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"

using std::cout;
using std::endl;

gboolean parse_tracker_yaml(NvDsTrackerConfig* config, const YAML::Node& yaml_node, const std::string& config_dir) {
  gboolean ret = FALSE;
  config->display_tracking_id = TRUE;
  config->tracking_id_reset_mode = 0;
  config->input_tensor_meta = FALSE;
  config->input_tensor_gie_id = 0;
  config->compute_hw = 0;
  config->user_meta_pool_size = 32;
  config->sub_batches = NULL;
  config->sub_batch_err_recovery_trial_cnt = 0;
  config->reid_enable = FALSE;
  config->reid_config_file = nullptr;

  for (YAML::const_iterator itr = yaml_node.begin(); itr != yaml_node.end(); ++itr) {
    std::string paramKey = itr->first.as<std::string>();
    if (paramKey == "enable") {
      config->enable = itr->second.as<gboolean>();
    } else if (paramKey == "tracker-width") {
      config->width = itr->second.as<gint>();
    } else if (paramKey == "tracker-height") {
      config->height = itr->second.as<gint>();
    } else if (paramKey == "gpu-id") {
      config->gpu_id = itr->second.as<guint>();
    } else if (paramKey == "tracker-surface-type") {
      config->tracking_surf_type = itr->second.as<guint>();
    } else if (paramKey == "ll-config-file") {
      std::string llConfigString = itr->second.as<std::string>();
      std::stringstream ss(llConfigString);
      std::string temp;
      std::stringstream ssFinal;
      char* str = (char*)malloc(sizeof(char) * 1024);
      char* str_out = (char*)malloc(sizeof(char) * 1024);
      while (std::getline(ss, temp, ';')) {
        std::strncpy(str, temp.c_str(), 1023);
        if (!get_absolute_file_path_yaml(config_dir.c_str(), str, str_out)) {
          g_printerr("Error: Could not parse ll-config-file in tracker.\n");
          g_free(str);
          g_free(str_out);
          goto done;
        }
        ssFinal << str_out << ";";
      }
      config->ll_config_file = g_strdup(ssFinal.str().c_str());
      g_free(str);
      g_free(str_out);
    } else if (paramKey == "ll-lib-file") {
      std::string temp = itr->second.as<std::string>();
      char* str = (char*)malloc(sizeof(char) * 1024);
      std::strncpy(str, temp.c_str(), 1023);
      config->ll_lib_file = (char*)malloc(sizeof(char) * 1024);
      if (!get_absolute_file_path_yaml(config_dir.c_str(), str, config->ll_lib_file)) {
        g_printerr("Error: Could not parse ll-lib-file in tracker.\n");
        g_free(str);
        goto done;
      }
      g_free(str);
    } else if (paramKey == "tracking-surface-type") {
      // Diff b/w this and tracking_surf_type
      config->tracking_surface_type = itr->second.as<guint>();
    } else if (paramKey == "display-tracking-id") {
      config->display_tracking_id = itr->second.as<gboolean>();
    } else if (paramKey == "tracking-id-reset-mode") {
      config->tracking_id_reset_mode = itr->second.as<guint>();
    } else if (paramKey == "input-tensor-meta") {
      config->input_tensor_meta = itr->second.as<gboolean>();
    } else if (paramKey == "tensor-meta-gie-id") {
      config->input_tensor_gie_id = itr->second.as<guint>();
    } else if (paramKey == "compute-hw") {
      config->compute_hw = itr->second.as<guint>();
    } else if (paramKey == "user-meta-pool-size") {
      config->user_meta_pool_size = itr->second.as<guint>();
    } else if (paramKey == "sub-batches") {
      std::string temp = itr->second.as<std::string>();
      config->sub_batches = g_strdup(temp.c_str());
    } else if (paramKey == "sub-batch-err-recovery-trial-cnt") {
      config->sub_batch_err_recovery_trial_cnt = itr->second.as<gint>();
    } else if (paramKey == "reid-enable") {
      try {
        config->reid_enable = itr->second.as<bool>();
      } catch (const YAML::BadConversion&) {
        const int value = itr->second.as<int>();
        if (value != 0 && value != 1) {
          g_printerr("Error: tracker reid-enable must be true/false or 0/1.\n");
          goto done;
        }
        config->reid_enable = value;
      }
    } else if (paramKey == "reid-model") {
      // The startup model cache resolves this selection to reid-config-file.
      // It is not a property of the native nvtracker element.
    } else if (paramKey == "reid-config-file") {
      // Resolve lexically only. Disabled trackers/ReID must not inspect paths.
      std::filesystem::path path(itr->second.as<std::string>());
      if (!path.empty() && path.is_relative())
        path = std::filesystem::path(config_dir) / path;
      config->reid_config_file = g_strdup(path.lexically_normal().string().c_str());
    } else {
      cout << "Unknown key " << paramKey << " for tracker" << endl;
    }
  }

  ret = TRUE;
done:
  if (!ret) {
    cout << __func__ << " failed" << endl;
  }
  return ret;
}
