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
 * src/apps/common/includes/deepstream_sinks.h
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

#ifndef __NVGSTDS_SINKS_H__
#define __NVGSTDS_SINKS_H__

#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
#define IS_TEGRA
#endif

#include <gst/gst.h>

#include "deepstream_config.h"
#include "hstream/src/libs/common/CompressedQueues.h"
#include "hstream/src/libs/program/ArchiveInterpolation.h"

#include <memory>
#include <optional>
#include <string>
#include <utility>

typedef enum {
  NV_DS_SINK_FAKE = 1,
#ifndef IS_TEGRA
  NV_DS_SINK_RENDER_EGL,
#else
  NV_DS_SINK_RENDER_3D,
#endif
  NV_DS_SINK_ENCODE_FILE,
  NV_DS_SINK_UDPSINK,
  NV_DS_SINK_RENDER_DRM,
  NV_DS_SINK_MSG_CONV_BROKER,
  NV_DS_SINK_WEBRTC,
  NV_DS_SINK_ENCODE_STITCHED_FILE,
  NV_DS_SINK_ENCODE_PROGRAM_4K_FILE,
  NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE,
} NvDsSinkType;

typedef enum { NV_DS_CONTAINER_MP4 = 1, NV_DS_CONTAINER_MKV } NvDsContainerType;

typedef enum { NV_DS_ENCODER_H264 = 1, NV_DS_ENCODER_H265, NV_DS_ENCODER_MPEG4 } NvDsEncoderType;

typedef enum { NV_DS_ENCODER_TYPE_HW, NV_DS_ENCODER_TYPE_SW } NvDsEncHwSwType;

typedef enum {
  NV_DS_ENCODER_OUTPUT_IO_MODE_MMAP = 2,
  NV_DS_ENCODER_OUTPUT_IO_MODE_DMABUF_IMPORT = 5,
} NvDsEncOutputIOMode;

typedef struct {
  NvDsSinkType type;
  NvDsContainerType container;
  NvDsEncoderType codec;
  NvDsEncHwSwType enc_type;
  guint compute_hw;
  /** Optional NvBufSurfTransform_Inter value for the sink-local converter. */
  gint interpolation_method;
  gboolean interpolation_method_set;
  gint bitrate;
  /** Optional reduced source-bitrate/source-pixel-count ratio used by encode-file sinks. */
  guint64 bitrate_per_pixel_numerator;
  guint64 bitrate_per_pixel_denominator;
  guint profile;
  gint sync;
  gchar* output_file_path;
  guint gpu_id;
  guint width;
  guint height;
  /** Output ceiling for the mobile Program copy, which fits inside it preserving the
   * Program aspect. Unlike the 4K copy, whose UHD bound is a format contract, this
   * one is configured, so zero is an error rather than "no limit". */
  guint max_output_width;
  guint max_output_height;
  guint rtsp_port;
  guint udp_port;
  guint webrtc_port;
  guint watch_rate_numerator, watch_rate_denominator, watch_pending_frames, watch_max_age_ms;
  gchar* webrtc_stun_server;
  // Runtime-only borrowed target, supplied before graph/audio construction.
  // When present this replaces the static WEBRTC video branch entirely.
  GstElement* preview_bin{nullptr};
  GstElement* preview_endpoint{nullptr};
  guint64 udp_buffer_size;
  guint iframeinterval;
  /** Whether iframeinterval was resolved rather than left at the parser default.
   * The mobile Program copy configures its interval in seconds and cannot tell a
   * resolved 30 from the default 30, so it requires this instead. */
  gboolean iframeinterval_set;
  guint copy_meta;
  NvDsEncOutputIOMode output_io_mode;
  gint sw_preset;
  hm::gst::ArchiveQueue archive_queue{};
} NvDsSinkEncoderConfig;

typedef struct {
  NvDsSinkType type;
  gint width;
  gint height;
  gint sync;
  gboolean qos;
  gboolean qos_value_specified;
  guint gpu_id;
  guint nvbuf_memory_type;
  guint offset_x;
  guint offset_y;
  guint color_range;
  guint conn_id;
  guint plane_id;
  gboolean set_mode;
} NvDsSinkRenderConfig;

typedef struct {
  gboolean enable;
  /** MsgConv settings */
  gchar* config_file_path;
  guint conv_payload_type;
  gchar* conv_msg2p_lib;
  guint conv_comp_id;
  gchar* debug_payload_dir;
  gboolean multiple_payloads;
  gboolean conv_msg2p_new_api;
  guint conv_frame_interval;
  gboolean conv_dummy_payload;
  /** Broker settings */
  gchar* proto_lib;
  gchar* conn_str;
  gchar* topic;
  gchar* broker_config_file_path;
  guint broker_comp_id;
  gboolean disable_msgconv;
  gint sync;
  gboolean new_api;
  guint broker_sleep_time;
} NvDsSinkMsgConvBrokerConfig;

typedef struct {
  gboolean enable;
  guint source_id;
  guint sink_id;
  gboolean link_to_demux;
  NvDsSinkType type;
  gint sync;
  NvDsSinkEncoderConfig encoder_config;
  NvDsSinkRenderConfig render_config;
  NvDsSinkMsgConvBrokerConfig msg_conv_broker_config;
} NvDsSinkSubBinConfig;

typedef struct {
  GstElement* bin;
  GstElement* queue;
  GstElement* transform;
  GstElement* cap_filter;
  GstElement* batch_demux;
  GstElement* enc_caps_filter;
  GstElement* encoder;
  GstElement* codecparse;
  GstElement* mux;
  GstElement* sink;
  GstElement* rtppay_or_flvmux;
  GstElement* watch_playout; // Owned by the WebRTC sub-bin for a paced batch monitor.
  gulong sink_buffer_probe;
} NvDsSinkBinSubBin;

typedef struct {
  GstElement* bin;
  GstElement* queue;
  GstElement* tee;
  GstElement* stitched_queue;
  GstElement* stitched_tee;

  gint num_bins;
  NvDsSinkBinSubBin sub_bins[MAX_SINK_BINS];
} NvDsSinkBin;

/**
 * Initialize @ref NvDsSinkBin. It creates and adds sink and
 * other elements needed for processing to the bin.
 * It also sets properties mentioned in the configuration file under
 * group @ref CONFIG_GROUP_SINK
 *
 * @param[in] num_sub_bins number of sink elements.
 * @param[in] config_array array of pointers of type @ref NvDsSinkSubBinConfig
 *            parsed from configuration file.
 * @param[in] bin pointer to @ref NvDsSinkBin to be filled.
 * @param[in] index id of source element.
 *
 * @return true if bin created successfully.
 */
gboolean create_sink_bin(guint num_sub_bins, NvDsSinkSubBinConfig* config_array, NvDsSinkBin* bin, guint index);

gboolean create_fakesink_bin(const NvDsSinkRenderConfig* config, NvDsSinkBinSubBin* bin);

void destroy_sink_bin(void);
// Call on the signaling context before pipeline EOS/state teardown.
void prepare_webrtc_sinks_for_stop(GstElement* pipeline);
gboolean create_demux_sink_bin(guint num_sub_bins, NvDsSinkSubBinConfig* config_array, NvDsSinkBin* bin, guint index);

void set_rtsp_udp_port_num(guint rtsp_port_num, guint udp_port_num);
void set_rtsp_audio_sink_ids(const gint* sink_ids, guint num_sink_ids);
// Embedded previews replace the local video sink while retaining its audio route.
// Both embedded previews and external calibration windows use the launch's playback clock.
enum class LocalRenderVideo { kConfigured, kEmbedded, kCalibrationWindow };
void set_local_render_video(LocalRenderVideo mode);
// The launch was given a window for its render sink (`--render-window-id`): take the sink that can be
// shown in one. Asked once, before any pipeline is made, with the id as the launch gave it; an id that
// is not above 0 is no window and changes nothing.
void prefer_render_sink_for_window(gint64 window_id);
// Next-run local playback policy. Does not change encoder sinks or media timestamps.
// Construction policy: calibration must reach PLAYING without output preroll
// so it can collect multiple frames and advance URI chapters. Its replacement
// graph enables paced playback after calibration completes.
void set_render_playback_realtime(gboolean enabled, gboolean preparing_calibration = FALSE);
gboolean render_playback_realtime();
// Whether a run may seek while a sink of this type is enabled: the application asks it of each
// sink a launch requested and of each sink its configuration enables, and admits a seek only
// where every one may. `private_browser` says that the run's pictures go to a browser's private
// preview session, whose one sink is then the kind asked about.
gboolean sink_type_admits_seek(NvDsSinkType type, gboolean private_browser);
gboolean start_webrtc_signaling_for_sink(GstElement* webrtc, const NvDsSinkEncoderConfig* config);
namespace hm::preview {
struct WebPreviewSignaling;
}
// Selectable-target adapter. Its caller stops signaling before destroying it.
gboolean start_webrtc_signaling_for_preview(
    GstElement* endpoint,
    const NvDsSinkEncoderConfig* config,
    std::shared_ptr<hm::preview::WebPreviewSignaling> preview);
// A text for the client connected to the endpoint's signaling server, sent on that server's context.
// FALSE when no server serves the endpoint; a server without a client drops it.
gboolean send_webrtc_signaling_text(GstElement* endpoint, const std::string& text);
gboolean link_webrtc_rtp_src_to_sink(
    GstElement* webrtc,
    GstElement* rtp_src_element,
    GstCaps* rtp_caps,
    const char* track_name);

bool link_video_pad_to_muxer(GstElement* postParse, GstElement* muxer);
// bool link_audio_pad_to_muxer(
//     GstElement* postParse,
//     GstElement* muxer,
//     GstElement* muxer_bin_parent_bin,
//     GstElement* muxer_bin);

// What the application asks of an instance's sinks once create_sink_bin or
// create_demux_sink_bin has made them. Each takes the bin as a handle and reads
// nothing of it itself. A bin that was never made is zeros, and each answers
// for it as for a bin with no branch.

// The element that stands for the sinks in the graph: an instance adds it,
// links to it and probes it at its pad `sink`. NULL for a bin never made.
GstElement* sink_bin_element(const NvDsSinkBin* bin);
// Whether the sinks take the stitched canvas beside Program, on that element's
// pad `stitched_sink`.
gboolean sink_bin_takes_stitched_canvas(const NvDsSinkBin* bin);
// The element that hands every picture to the branches. Pacing takes its pad
// `sink` for the place where a picture enters the sinks. NULL for a bin never
// made.
GstElement* sink_bin_tee(const NvDsSinkBin* bin);
// The sink element of the branch made for the configuration's sink `branch`,
// which is below MAX_SINK_BINS. NULL where that sink is not enabled for this
// bin or its branch ends in no element of its own.
GstElement* sink_bin_branch_sink(const NvDsSinkBin* bin, guint branch);
// The queue that holds that branch's pictures ahead of its sink. NULL where
// the branch was not made.
GstElement* sink_bin_branch_queue(const NvDsSinkBin* bin, guint branch);
// The pad at which the first branch that has one takes its buffers, with a
// reference the caller releases: a latency probe goes there. NULL where no
// branch has a sink with such a pad.
GstPad* sink_bin_first_input_pad(const NvDsSinkBin* bin);

namespace hm {
constexpr guint kRtspAudioUdpPortOffset = 1;
constexpr guint kRtspAudioPayloadType = 97;
constexpr guint kRtspAudioRate = 48000;
constexpr guint kRtspAudioChannels = 2;

std::optional<NvDsSinkType> sink_type_from_string(const std::string& str);
std::string to_string(const NvDsSinkType& type);

} // namespace hm

namespace hm::deepstream_sink_internal {

std::pair<guint, guint> fit_render_size_to_aspect(
    guint box_width,
    guint box_height,
    guint input_width,
    guint input_height);

} // namespace hm::deepstream_sink_internal

#endif
