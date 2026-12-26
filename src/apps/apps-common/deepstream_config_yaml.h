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
 * src/apps/common/includes/deepstream_config_yaml.h
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#ifndef _NVGSTDS_STREAMMUX_YAML_H_
#define _NVGSTDS_STREAMMUX_YAML_H_

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wreturn-type"
#include <yaml-cpp/yaml.h>
#pragma GCC diagnostic pop

#include <gst/gst.h>

#include "deepstream_c2d_msg.h"
#include "deepstream_dewarper.h"
#include "deepstream_dsanalytics.h"
#include "deepstream_dsexample.h"
#include "deepstream_dsfieldmask.h"
#include "deepstream_gie.h"
#include "deepstream_image_save.h"
#include "deepstream_osd.h"
#include "deepstream_preprocess.h"
#include "deepstream_segvisual.h"
#include "deepstream_sinks.h"
#include "deepstream_sources.h"
#include "deepstream_streammux.h"
#include "deepstream_tiled_display.h"
#include "deepstream_tracker.h"

#include "src/libs/common/filesystem.h"

#define _MAX_STR_LENGTH 1024

std::vector<std::string> split_string(std::string input);

gboolean get_absolute_file_path_yaml(const gchar* cfg_file_path, const gchar* file_path, char* abs_path_str);

bool getAbsoluteFilePathYaml(const std::string& cfgFilePath, const std::string& filePath, std::string& absPathStr);

gboolean parse_streammux_yaml(NvDsStreammuxConfig* config, const YAML::Node& configyml, const gchar* cfg_file_path);

gboolean parse_tiled_display_yaml(NvDsTiledDisplayConfig* config, const YAML::Node& yaml_node);

gboolean parse_osd_yaml(NvDsOSDConfig* config, const YAML::Node& yaml_node);

gboolean parse_segvisual_yaml(NvDsSegVisualConfig* config, const gchar* cfg_file_path);

gboolean parse_image_save_yaml(NvDsImageSave* config, const gchar* cfg_file_path);

gboolean parse_msgconsumer_yaml(NvDsMsgConsumerConfig* config, std::string group, const gchar* cfg_file_path);

gboolean parse_msgconv_yaml(NvDsSinkMsgConvBrokerConfig* config, std::string group, const gchar* cfg_file_path);

gboolean parse_sink_yaml(
    NvDsSinkSubBinConfig* config,
    std::string group_str,
    const YAML::Node& configyml,
    const std::string& config_dir);

gboolean parse_source_yaml(NvDsSourceConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

gboolean parse_tracker_yaml(NvDsTrackerConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

gboolean parse_gie_yaml(NvDsGieConfig* config, const std::string& group, const YAML::Node& yaml_node, const std::string& config_dir);

gboolean parse_hmplaycropper_yaml(NvDsHmVideoPrepConfig* config, const YAML::Node& yaml_node);

gboolean parse_preprocess_yaml(NvDsPreProcessConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

gboolean parse_dewarper_yaml(NvDsDewarperConfig* config, const YAML::Node& yaml_node, const std::string& config_dir);

gboolean parse_dsexample_yaml(NvDsDsExampleConfig* config, const YAML::Node& yaml_node);

gboolean parse_dsanalytics_yaml(NvDsDsAnalyticsConfig* config, const gchar* cfg_file_path);

#endif /* _NVGSTDS_DSEXAMPLE_H_ */
