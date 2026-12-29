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
 * src/apps/common/includes/deepstream_dsexample.h
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#ifndef _NVGSTDS_DSFIELDMASK_H_
#define _NVGSTDS_DSFIELDMASK_H_

#include <glib-2.0/glib.h>
#include <gst/gst.h>

#include <stdlib.h>

#include <vector>

#include "deepstream_config.h"
#include "deepstream_sinks.h"
#include "deepstream_sources.h"
#include "gst_plugin_properties.h"

/**
 *  ______  _       _     _ __  __             _
 * |  ____|(_)     | |   | |  \/  |           | |
 * | |__    _  ___ | | __| | \  / | __ _  ___ | | __
 * |  __|  | |/ _ \| |/ _` | |\/| |/ _` |/ __|| |/ /
 * | |     | |  __/| | (_| | |  | | (_| |\__ \|   <
 * |_|     |_|\___||_|\__,_|_|  |_|\__,_||___/|_|\_\
 *
 */
struct NvDsDsFieldMaskConfig {
  // Create a bin for the element only if enabled
  gboolean enable;
  gboolean require_existing_mask{FALSE};
  // Struct members to store config / properties for the element
  guint unique_id;
  guint gpu_id;
  gchar detection_mask_file[PATH_MAX * 4];
  hm::gst::PluginProperties plugin_properties;
  // For nvvidconv
  guint nvbuf_memory_type;
};

// Struct to store references to the bin and elements
struct NvDsDsFieldMaskBin {
  GstElement* bin{nullptr};
  GstElement* queue{nullptr};
  GstElement* pre_conv{nullptr};
  GstElement* cap_filter{nullptr};
  GstElement* elem_dsfieldmask{nullptr};
};

// Function to create the bin and set properties. The bin has a pad `sink` and a pad `src`. The
// backend the application is built for defines it: NVIDIA's is deepstream_dsfieldmask_bin.cpp.
gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin);

constexpr size_t kMyMaxPath = PATH_MAX * 4;

/**
 *  _____  _          _______              _
 * |  __ \| |        |__   __|            | |
 * | |__) | | __ _ _   _| |_ __  __ _  ___| | __ ___  _ __
 * |  ___/| |/ _` | | | | | '__|/ _` |/ __| |/ // _ \| '__|
 * | |    | | (_| | |_| | | |  | (_| | (__|   <|  __/| |
 * |_|    |_|\__,_|\__, |_|_|   \__,_|\___|_|\_\\___||_|
 *                  __/ |
 *                 |___/
 */
struct NvDsDsPlayTrackerConfig {
  gboolean color_players{false};
  // Create a bin for the element only if enabled
  gboolean enable;
  // Struct members to store config / properties for the element
  guint unique_id;
  guint gpu_id;
  // A diagnostic drawing switch. The configurator maps the canonical `plot` switches onto it as 0 or
  // 1, and a game or a launch that writes the element's own key may write one of YAML's words for a
  // boolean. A `bool` is read both ways. A `gboolean` is read as a number: the word was refused with
  // an error and the switch stayed off.
  bool draw;
  gboolean show;
  gfloat fixed_edge_rotation_angle;
  gboolean fixed_edge_rotation_angle_set;
  gfloat fixed_edge_rotation_angle_left;
  gboolean fixed_edge_rotation_angle_left_set;
  gfloat fixed_edge_rotation_angle_right;
  gboolean fixed_edge_rotation_angle_right_set;
  gfloat dynamic_acceleration_scaling;
  gchar config_file[kMyMaxPath];
  hm::gst::PluginProperties plugin_properties;
  hm::gst::PluginProperties private_properties;
};

// Struct to store references to the bin and elements
struct NvDsDsPlayTrackerBin {
  GstElement* bin{nullptr};
  GstElement* queue{nullptr};
  GstElement* pre_conv{nullptr};
  GstElement* cap_filter{nullptr};
  GstElement* elem_dsplaytracker{nullptr};
};

// Function to create the bin and set properties
gboolean create_dsplaytracker_bin(NvDsDsPlayTrackerConfig* config, NvDsDsPlayTrackerBin* bin);

/**
 * __      __ _     _             _____
 * \ \    / /(_)   | |           |  __ \
 *  \ \  / /  _  __| | ___   ___ | |__) |_ __  ___  _ __
 *   \ \/ /  | |/ _` |/ _ \ / _ \|  ___/| '__|/ _ \| '_ \
 *    \  /   | | (_| |  __/| (_) | |    | |  |  __/| |_) |
 *     \/    |_|\__,_|\___| \___/|_|    |_|   \___|| .__/
 *                                                 | |
 *                                                 |_|
 */
struct NvDsHmVideoPrepConfig {
  // This config was found and parsed (so create this bin)
  gboolean enable;
  guint unique_id;
  guint gpu_id;
  gboolean show;
  bool has_queue;
  bool has_videoconvert;
  bool has_videorate;
  guint fps_n;
  guint fps_d;
  guint num_output_buffers;
  guint dewarper_dump_frames;
  guint source_id;
  guint num_surfaces_per_frame;
  guint num_batch_buffers;
  guint output_width;
  guint output_height;
  gchar config_file[kMyMaxPath];
  gchar plugin_type[kMyMaxPath];
  gchar plugin_private_config[1024 * 1024];
  hm::gst::PluginProperties plugin_properties;
  hm::gst::PluginProperties private_properties;

  // For nvvidconv
  guint nvbuf_memory_type;
};

struct NvDsHmVideoPrepBin {
  GstElement* bin;
  GstElement* queue;
  GstElement* src_queue;
  GstElement* videorate;
  GstElement* conv_queue;
  GstElement* nvvidconv;
  GstElement* cap_filter;
  GstElement* playcropper_caps_filter;
  GstElement* playcropper;
};

struct HmPlayCropperConfig : public NvDsHmVideoPrepConfig {
  // Authoritative compute-gated drawing, assigned during graph construction.
  guint player_analytics_layers{0};
  gfloat player_joint_confidence{0.3F};
  // Four (x,y) coordinates
  gboolean no_crop;
  gboolean show_scoreboard;
  gchar scoreboard_projected_width[32];
  gchar scoreboard_projected_height[32];
  gchar scoreboard_position[32];
  gfloat scoreboard_scale;
  // Diagnostic drawing switches, read as the play tracker's `draw` is: 0, 1 or one of YAML's words
  // for a boolean. The desktop's Program player boxes checkbox saves and passes
  // `plot-player-tracking: true`.
  bool plot_play_tracking;
  bool plot_player_tracking;
  gboolean transform_object_meta;
  gfloat fixed_edge_rotation_angle;
  gboolean fixed_edge_rotation_angle_set;
  gfloat fixed_edge_rotation_angle_left;
  gboolean fixed_edge_rotation_angle_left_set;
  gfloat fixed_edge_rotation_angle_right;
  gboolean fixed_edge_rotation_angle_right_set;
  int scoreboard_perspective_polygon[8];
  guint runtime_output_max_width;
  guint runtime_output_max_height;
};

gboolean create_hmplaycropper_bin(HmPlayCropperConfig* config, NvDsHmVideoPrepBin* bin);

/**
 *   _____ _   _  _        _
 *  / ____| | (_)| |      | |
 * | (___ | |_ _ | |_  ___| |__   ___  _ __
 *  \___ \| __| || __|/ __| '_ \ / _ \| '__|
 *  ____) | |_| || |_| (__| | | |  __/| |
 * |_____/ \__|_| \__|\___|_| |_|\___||_|
 *
 */
struct HmStitcherConfig : public NvDsHmVideoPrepConfig {
  guint pre_converter_output_buffers; // Zero preserves the converter default.
  gboolean configure_only;
  gboolean one_pass_mode;
  gulong left_frame_offset_ns;
  gulong right_frame_offset_ns;
  gboolean show;
  gboolean force_scoreboard_config;
  gfloat post_stitch_rotate_degrees;
  // stitching.use_cuda_pano_n as the configurator resolved it: hm-cupano's N-camera stitcher
  // for the two cameras in place of its two-camera one.
  gboolean use_cuda_pano_n;
  gboolean ui_preview;
  // Runtime-only: expose the existing output tee for a shared preview consumer
  // factory, without preallocating the legacy standalone Qt renderer.
  gboolean preview_tap_only;
  guint calibration_frame_count;
  gulong calibration_sample_span_ns;
  gchar stitch_compute_precision[32];
  gchar blend_mode[32];
  // stitching.canvas_renderer as the configurator resolved it; empty leaves the solve to the
  // game's own configuration and the baseline.
  gchar canvas_renderer[16];
  gfloat blend_feather_fraction;
  // The struct is zero-initialized, so 0 cannot double as "unset": it is a legal width meaning a
  // hard seam. This records whether the key was actually present.
  gboolean blend_feather_fraction_set;
  // Runtime-only routing decision. This is derived from enabled sink types,
  // not parsed as a user-facing stitcher option.
  gboolean archive_stitched;
  // Set together only when the graph repeats one converted camera pair.
  gint repeat_fps_n{0}, repeat_fps_d{0};
};

// Struct to store references to the bin and elements
struct HmStitcherBin {
  GstElement* bin{nullptr};
  GstElement* queue{nullptr};
  GstElement* pre_conv{nullptr};
  GstElement* cap_filter{nullptr};
  GstElement* elem_hmstitcher{nullptr};
  GstElement* output_tee{nullptr};
  GstElement* program_queue{nullptr};
  GstElement* program_converter{nullptr};
  GstElement* program_caps_filter{nullptr};
  GstElement* stitched_queue{nullptr};
  GstElement* preview_queue{nullptr};
  GstElement* preview_ingress_isolation{nullptr};
  GstElement* preview_isolation{nullptr};
  GstElement* preview_converter{nullptr};
  GstElement* preview_caps_filter{nullptr};
  GstElement* preview_sink{nullptr};
};

/**
 * @param lossless_nvstreammux whether the source bin built hstreamlosslessmux, which
 *        is the only mux that passes 10-bit buffers to this stitcher.
 */
gboolean create_hmstitcher_bin(
    HmStitcherConfig* config,
    HmStitcherBin* bin,
    gboolean lossless_nvstreammux,
    gboolean native_source_conversion);

/**
 * The stitcher's own preview sink, for a launch whose stitcher shows its output itself
 * (`ui_preview` without `preview_tap_only`): a branch from `bin->output_tee` to a sink that
 * draws into the desktop's window, added to `bin->bin` and recorded in the bin's six
 * `preview_` members. create_hmstitcher_bin asks for it once the output tee stands. The backend
 * the application is built for defines it: NVIDIA's is deepstream_hmstitcher_preview.cpp.
 * FALSE where the branch could not be made, after a message that says why.
 */
gboolean create_hmstitcher_preview_sink(HmStitcherConfig* config, HmStitcherBin* bin);

/* clang-format off */
/**
 *  _    _           _____                             __  __       _         __  __
 * | |  | |         |_   _|                           |  \/  |     | |       |  \/  |
 * | |__| |_ __ ___   | |  _ __ ___   __ _  __ _  ___ | \  / | ___ | |_  __ _| \  / | ___  _ __  __ _  ___  _ __
 * |  __  | '_ ` _ \  | | | '_ ` _ \ / _` |/ _` |/ _ \| |\/| |/ _ \| __|/ _` | |\/| |/ _ \| '__|/ _` |/ _ \| '__|
 * | |  | | | | | | |_| |_| | | | | | (_| | (_| |  __/| |  | |  __/| |_| (_| | |  | |  __/| |  | (_| |  __/| |
 * |_|  |_|_| |_| |_|_____|_| |_| |_|\__,_|\__, |\___||_|  |_|\___| \__|\__,_|_|  |_|\___||_|   \__, |\___||_|
 *                                          __/ |                                                __/ |
 *                                         |___/                                                |___/
 */
/* clang-format on */
struct NvDsHmImageMetaMergerConfig {
  // This config was found and parsed (so create this bin)
  gboolean enable;
  guint unique_id;
  guint gpu_id;
  // For nvvidconv
  guint nvbuf_memory_type;
};

struct NvDsHmImageMetaMergerBin {
  GstElement* bin;
  // GstElement* queue;
  GstElement* meta_identity_in;
  GstElement* image_identity_in;
};

gboolean create_hmimagemetamerger_bin(NvDsHmImageMetaMergerConfig* config, NvDsHmImageMetaMergerBin* bin);

/**
 *                     _  _
 *     /\             | |(_)
 *    /  \   _   _  __| | _  ___
 *   / /\ \ | | | |/ _` || |/ _ \
 *  / ____ \| |_| | (_| || | (_) |
 * /_/    \_\\__,_|\__,_||_|\___/
 *
 *
 */
enum EHmAudioSrc {
  SRC_DEFAULT = 0,
  SRC_FILE = 1,
  SRC_SOURCE_BIN = 2,
};

enum EHmAudioDest {
  DEST_INDEPENDENT = 0,
  DEST_SINK = 1, // uses sink-id
  DEST_MULTI_SINK = 2, // uses multi-sink-ids
};

struct NvDsHmAudioConfig {
  gboolean enable;
  guint src;
  guint source_id;
  guint dest;
  gint sink_id;
  // For multiple sink destinations
  gint multi_sink_ids[MAX_SINK_BINS];
  gchar audio_location[kMyMaxPath];
  gchar alsa_src_device[kMyMaxPath];
  gchar alsa_dest_device[kMyMaxPath];
};

struct NvDsHmAudioBin {
  GstElement* bin{nullptr};
  GstElement* audiosrc{nullptr};

  // File only
  GstElement* qtdemux;
  GstElement* demux_queue;
  GstElement* decodebin;

  GstElement* tee;

  // All
  GstElement* audioconvert{nullptr};
  GstElement* audioresample{nullptr};
  GstElement* queue;
  GstElement* audioparse;

  // RTSP/RTMP
  GstElement* encoder;

  GstElement* post_queue;

  // GstElement* postparse_presink_tee;
  GstElement* audiosink{nullptr};

  // If the referenced sink is fakesink, make one similar to the video faksesink
  NvDsSinkBinSubBin fakesink_bin;
};

// struct NvDsAudioVideoMerger {
//   GstElement* premux_queue;
//   GstElement* muxer;
// };

// Makes an instance's audio branches inside `parent_bin`, for the sinks of `sink_bin` that the
// configuration routes sound to. `sources` and `sink_bin` are the source bin's and the sink bin's
// handles: the caller reads neither. TRUE with `bin` left as it was where the configuration asks
// for nothing that can be made.
gboolean create_hmaudio_bin(
    GstBin* parent_bin,
    const NvDsHmAudioConfig* config,
    NvDsHmAudioBin* bin,
    NvDsSrcParentBin* sources,
    const NvDsSinkSubBinConfig* config_array,
    NvDsSinkBin* sink_bin);

// What the application asks of an instance's audio bin once the builder has run. Each takes the
// bin's record as a handle and the caller reads nothing of it. Where the builder put no audio
// bin into the graph the record is as it was, and each answers as for an instance without sound.

// Mutes or unmutes the sound the bin plays on a device. The count of branches that took it: 0
// where it plays none.
guint hmaudio_bin_set_render_muted(NvDsHmAudioBin* bin, gboolean muted);
// What paces playback in the bin: the sinks that play its sound on a device and, where
// `browser_transport` is set, the encoders that feed a browser's audio track, in the order the
// bin holds them. Each is appended with a reference the caller releases. Whether any was found.
gboolean hmaudio_bin_paced_outputs(
    const NvDsHmAudioBin* bin,
    gboolean browser_transport,
    std::vector<GstElement*>* device_sinks,
    std::vector<GstElement*>* transports);
// Gives the audio branches a fresh sample epoch where a seek replaces the sources under them.
// FALSE where they could not follow; TRUE where there is nothing to reset.
gboolean hmaudio_bin_reset_for_seek(NvDsHmAudioBin* bin);
// Puts the bin at the launch's start. FALSE where the seek failed; TRUE where there is nothing
// to seek.
gboolean hmaudio_bin_seek_to_start(NvDsHmAudioBin* bin, guint64 start_time_ns);

#endif /* _NVGSTDS_DSFIELDMASK_H_ */
