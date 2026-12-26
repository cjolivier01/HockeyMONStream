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
 * src/apps/common/src/deepstream-yaml/deepstream_gie_yaml.cpp
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#include <cstring>
#include <filesystem> // For std::filesystem (if needed elsewhere)
#include <iostream>
#include <string>
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config_file_parser.h"
#include "hstream/src/apps/apps-common/deepstream_config_yaml.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"

#include <assert.h>

using std::cout;
using std::endl;

// New C++ function that returns an absolute file path.
// Signature: bool getAbsoluteFilePathYaml(const std::string& cfgFilePath,
//                                          const std::string& filePath,
//                                          std::string& absPathStr);

gboolean parse_gie_yaml(
    NvDsGieConfig* config,
    const std::string& group,
    const YAML::Node& yaml_node,
    const std::string& config_dir) {
  gboolean ret = FALSE;

  if (yaml_node["enable"]) {
    gboolean val = yaml_node["enable"].as<gboolean>();
    if (val == FALSE)
      return TRUE;
  }

  config->bbox_border_color_table = g_hash_table_new(NULL, NULL);
  config->bbox_bg_color_table = g_hash_table_new(NULL, NULL);
  config->bbox_border_color = (NvOSD_ColorParams){1, 0, 0, 1};
  std::string border_str = "bbox-border-color";
  std::string bg_str = "bbox-bg-color";

  for (YAML::const_iterator itr = yaml_node.begin(); itr != yaml_node.end(); ++itr) {
    std::string paramKey = itr->first.as<std::string>();

    if (paramKey == "enable") {
      config->enable = itr->second.as<gboolean>();
    } else if (paramKey == "input-tensor-meta") {
      config->input_tensor_meta = itr->second.as<gboolean>();
    } else if (paramKey == "tiled-inference") {
      const auto tile = hm::detection::ReadTileInferenceSettings(itr->second);
      if (!tile.ok() || group != "primary-gie") {
        g_printerr("Invalid primary-gie tiled-inference option: %s\n", tile.status().ToString().c_str());
        goto done;
      }
      config->tiled_inference = tile->has_value();
      if (*tile) {
        config->tile_overlap = (**tile).overlap;
        config->tile_merge_iou = (**tile).merge_iou;
      }
    } else if (paramKey == "operate-on-class-ids") {
      std::string str = itr->second.as<std::string>();
      std::vector<std::string> vec = split_string(str);
      int length = vec.size();
      int* arr = (int*)malloc(length * sizeof(int));
      for (unsigned int i = 0; i < vec.size(); i++) {
        arr[i] = std::stoi(vec[i]);
      }
      config->list_operate_on_class_ids = arr;
      config->num_operate_on_class_ids = length;
    } else if (paramKey == "batch-size") {
      config->batch_size = itr->second.as<guint>();
      config->is_batch_size_set = TRUE;
    } else if (paramKey == "model-engine-file") {
      // Use new function to resolve the absolute path.
      std::string temp = itr->second.as<std::string>();
      std::string absPath;
      if (!getAbsoluteFilePathYaml(config_dir, temp, absPath)) {
        g_printerr("Error: Could not parse model-engine-file in %s.\n", group.c_str());
        goto done;
      }
      config->model_engine_file_path = g_strdup(absPath.c_str());
    } else if (paramKey == "plugin-type") {
      config->plugin_type = (NvDsGiePluginType)itr->second.as<guint>();
    } else if (paramKey == "processing-width") {
      config->processing_width = itr->second.as<guint>();
    } else if (paramKey == "processing-height") {
      config->processing_height = itr->second.as<guint>();
    } else if (paramKey == "audio-transform") {
      std::string temp = itr->second.as<std::string>();
      config->audio_transform = g_strdup(temp.c_str());
    } else if (paramKey == "audio-framesize") {
      config->frame_size = itr->second.as<guint>();
      config->is_frame_size_set = TRUE;
    } else if (paramKey == "audio-hopsize") {
      config->hop_size = itr->second.as<guint>();
      config->is_hop_size_set = TRUE;
    } else if (paramKey == "audio-input-rate") {
      config->input_audio_rate = itr->second.as<guint>();
      config->is_hop_size_set = TRUE;
    } else if (paramKey == "labelfile-path") {
      std::string temp = itr->second.as<std::string>();
      std::string absPath;
      if (!getAbsoluteFilePathYaml(config_dir, temp, absPath)) {
        g_printerr("Error: Could not parse labelfile-path in %s.\n", group.c_str());
        goto done;
      }
      config->label_file_path = g_strdup(absPath.c_str());
    } else if (paramKey == "config-file") {
      std::string temp = itr->second.as<std::string>();
      std::string absPath;
      if (!getAbsoluteFilePathYaml(config_dir, temp, absPath)) {
        g_printerr("Error: Could not parse config-file in %s.\n", group.c_str());
        goto done;
      }
      config->config_file_path = g_strdup(absPath.c_str());
    } else if (paramKey == "interval") {
      config->interval = itr->second.as<guint>();
      config->is_interval_set = TRUE;
    } else if (paramKey == "gie-unique-id") {
      config->unique_id = itr->second.as<guint>();
      config->is_unique_id_set = TRUE;
    } else if (paramKey == "operate-on-gie-id") {
      config->operate_on_gie_id = itr->second.as<gint>();
      config->is_operate_on_gie_id_set = TRUE;
    } else if (paramKey.compare(0, border_str.size(), border_str) == 0) {
      NvOSD_ColorParams* clr_params;
      std::string str = itr->second.as<std::string>();
      std::vector<std::string> vec = split_string(str);
      if (vec.size() != 4) {
        NVGSTDS_ERR_MSG_V(
            "Number of Color params should be exactly 4 "
            "floats {r, g, b, a} between 0 and 1");
        goto done;
      }

      gint64 class_index = -1;
      if (paramKey != border_str) {
        class_index = std::stoi(paramKey.substr(border_str.size()));
      }

      gdouble list[4];
      for (unsigned int i = 0; i < 4; i++) {
        list[i] = std::stod(vec[i]);
      }

      if (class_index == -1) {
        clr_params = &config->bbox_border_color;
      } else {
        clr_params = (NvOSD_ColorParams*)g_malloc(sizeof(NvOSD_ColorParams));
        g_hash_table_insert(config->bbox_border_color_table, class_index + (gchar*)NULL, clr_params);
      }

      clr_params->red = list[0];
      clr_params->green = list[1];
      clr_params->blue = list[2];
      clr_params->alpha = list[3];
    } else if (paramKey.compare(0, bg_str.size(), bg_str) == 0) {
      NvOSD_ColorParams* clr_params;
      std::string str = itr->second.as<std::string>();
      std::vector<std::string> vec = split_string(str);
      if (vec.size() != 4) {
        NVGSTDS_ERR_MSG_V(
            "Number of Color params should be exactly 4 "
            "floats {r, g, b, a} between 0 and 1");
        goto done;
      }

      gint64 class_index = -1;
      if (paramKey != bg_str) {
        class_index = std::stoi(paramKey.substr(bg_str.size()));
      }

      gdouble list[4];
      for (unsigned int i = 0; i < 4; i++) {
        list[i] = std::stod(vec[i]);
      }

      if (class_index == -1) {
        clr_params = &config->bbox_bg_color;
        config->have_bg_color = TRUE;
      } else {
        clr_params = (NvOSD_ColorParams*)g_malloc(sizeof(NvOSD_ColorParams));
        g_hash_table_insert(config->bbox_bg_color_table, class_index + (gchar*)NULL, clr_params);
      }

      clr_params->red = list[0];
      clr_params->green = list[1];
      clr_params->blue = list[2];
      clr_params->alpha = list[3];
    } else if (paramKey == "infer-raw-output-dir") {
      std::string temp = itr->second.as<std::string>();
      std::string absPath;
      if (!getAbsoluteFilePathYaml(config_dir, temp, absPath)) {
        g_printerr("Error: Could not parse infer-raw-output-dir in %s.\n", group.c_str());
        goto done;
      }
      config->raw_output_directory = g_strdup(absPath.c_str());
    } else if (paramKey == "gpu-id") {
      config->gpu_id = itr->second.as<guint>();
      config->is_gpu_id_set = TRUE;
    } else if (paramKey == "nvbuf-memory-type") {
      config->nvbuf_memory_type = itr->second.as<guint>();
    } else {
      cout << "[WARNING] Unknown param found in gie: " << paramKey << endl;
    }
  }

  if (config->enable && config->label_file_path && !parse_labels_file(config)) {
    cout << "Failed while parsing label file " << config->label_file_path << endl;
    goto done;
  }
  if (!config->config_file_path) {
    cout << "Config file not provided for group " << group << endl;
    goto done;
  }

  ret = TRUE;

done:
  if (!ret) {
    cout << __func__ << " failed" << endl;
  }
  return ret;
}
