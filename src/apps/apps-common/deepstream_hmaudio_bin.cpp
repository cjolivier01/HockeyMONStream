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

// NVIDIA's audio branches: the builder of an instance's audio bin and what the application asks of the
// bin once it is made (deepstream_dsfieldmask.h). The builder and its helpers stood in
// deepstream_dsfieldmask.cpp, whose notice this file carries; they read NVIDIA's source bin and sink
// bin, which is why they are NVIDIA's side.

#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "deepstream_hm_bin_helpers.h"
#include "deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/common/pipeline_utils.h" // For gst_element_request_pad_simple on jetson

#include <glib-2.0/glib.h>
#include <gst/audio/gstaudiobasesink.h>
#include <gst/gstelement.h>
#include <gstreamer-1.0/gst/gstbin.h>
#include <gstreamer-1.0/gst/gstelementfactory.h>
#include <gstreamer-1.0/gst/gstobject.h>
#include <gstreamer-1.0/gst/gstpad.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

struct HmAudioSinkTarget {
  const NvDsSinkSubBinConfig* config{nullptr};
  NvDsSinkBinSubBin* sub_bin{nullptr};
};

bool link_elements(GstElement* elem1, GstElement* elem2) {
  if (!gst_element_link(elem1, elem2)) {
    GstCaps* src_caps = nullptr;
    GstCaps* sink_caps = nullptr;
    gchar* src_caps_str = nullptr;
    gchar* sink_caps_str = nullptr;
    if ((elem1)->srcpads) {
      src_caps = gst_pad_query_caps((GstPad*)(elem1)->srcpads->data, NULL);
      src_caps_str = gst_caps_to_string(src_caps);
    }
    if ((elem2)->sinkpads) {
      sink_caps = gst_pad_query_caps((GstPad*)(elem2)->sinkpads->data, NULL);
      sink_caps_str = gst_caps_to_string(sink_caps);
    }
    NVGSTDS_ERR_MSG_V(
        "Failed to link '%s' (%s) and '%s' (%s)",
        GST_ELEMENT_NAME(elem1),
        src_caps_str ? src_caps_str : "none",
        GST_ELEMENT_NAME(elem2),
        sink_caps_str ? sink_caps_str : "none");
    if (src_caps) {
      gst_caps_unref(src_caps);
    }
    if (sink_caps) {
      gst_caps_unref(sink_caps);
    }
    if (src_caps_str) {
      g_free(src_caps_str);
    }
    if (sink_caps_str) {
      g_free(sink_caps_str);
    }
    return false;
  }
  return true;
}

[[maybe_unused]] NvDsSinkBinSubBin* find_sink_sub_bin(
    int sink_id,
    const NvDsSinkSubBinConfig* sink_config,
    NvDsSinkBin* sink_bins) {
  for (size_t i = 0; i < MAX_SINK_BINS; ++i) {
    const NvDsSinkSubBinConfig& config = sink_config[i];
    if (config.sink_id == (long)sink_id) {
      return &sink_bins->sub_bins[i];
    }
  }
  return nullptr;
}

[[maybe_unused]] std::map<NvDsSinkType, std::vector<std::pair<const NvDsSinkSubBinConfig*, NvDsSinkBinSubBin*>>>
find_enabled_sink_sub_bins(const NvDsSinkSubBinConfig* sink_config, NvDsSinkBin* sink_bins) {
  std::map<NvDsSinkType, std::vector<std::pair<const NvDsSinkSubBinConfig*, NvDsSinkBinSubBin*>>> results;
  for (size_t i = 0; i < MAX_SINK_BINS; ++i) {
    const NvDsSinkSubBinConfig& config = sink_config[i];
    if (config.enable) {
      NvDsSinkBinSubBin* sink_sub_bin = &sink_bins->sub_bins[i];
      results[config.type].emplace_back(std::make_pair(&config, sink_sub_bin));
    }
  }
  return results;
}

bool link_audio_pad_to_muxer(GstElement* postParse, GstElement* muxer, const char* audio_pad_name = "audio_%u") {
  gboolean ret = false;
  GstPad* muxer_audio_pad{nullptr};
  gchar* src_pad_name = nullptr;
  gchar* dest_pad_name = nullptr;
  std::string ghost_pad_name;
  static std::atomic<int> audio_in_counter = 0;

  GstPad* postParse_src = gst_element_get_static_pad(postParse, "src");
  if (!postParse_src) {
    g_printerr("Could not get postParse src pad.\n");
    goto done;
  }
  src_pad_name = gst_pad_get_name(postParse_src);

  muxer_audio_pad = gst_element_request_pad_simple(muxer, audio_pad_name);
  if (!muxer_audio_pad) {
    g_printerr("Could not get request pad from muxer for audio.\n");
    goto done;
  }
  dest_pad_name = gst_pad_get_name(muxer_audio_pad);

  ghost_pad_name = std::string("audio_in_") + std::to_string(audio_in_counter++);

  ret = hm::connectElementsWithGhostPads(postParse, src_pad_name, muxer, dest_pad_name, ghost_pad_name);

done:
  if (postParse_src) {
    gst_object_unref(postParse_src);
  }
  if (muxer_audio_pad) {
    gst_object_unref(muxer_audio_pad);
  }
  if (src_pad_name) {
    g_free(src_pad_name);
  }
  if (dest_pad_name) {
    g_free(dest_pad_name);
  }
  return ret;
}

bool is_rtmp_server_sink(const NvDsSinkSubBinConfig* sink_config) {
  const char* output_file_path = sink_config ? sink_config->encoder_config.output_file_path : nullptr;
  return output_file_path && !strncmp(output_file_path, "rtmp:/", 6);
}

// The muxed archive sinks: audio reaches them through a non-leaky queue and a
// file muxer, unlike the network and preview sinks that may drop to keep up.
bool is_archive_file_sink(NvDsSinkType type) {
  switch (type) {
    case NV_DS_SINK_ENCODE_FILE:
    case NV_DS_SINK_ENCODE_STITCHED_FILE:
    case NV_DS_SINK_ENCODE_PROGRAM_4K_FILE:
    case NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE:
      return true;
    default:
      return false;
  }
}

bool is_render_audio_sink(const NvDsSinkSubBinConfig* sink_config) {
#ifndef IS_TEGRA
  return sink_config->type == NvDsSinkType::NV_DS_SINK_RENDER_EGL;
#else
  return sink_config->type == NvDsSinkType::NV_DS_SINK_RENDER_3D;
#endif
}

bool hmaudio_supports_sink(const NvDsSinkSubBinConfig* sink_config) {
  if (!sink_config) {
    return false;
  }
  switch (sink_config->type) {
    case NV_DS_SINK_ENCODE_FILE:
    case NV_DS_SINK_ENCODE_PROGRAM_4K_FILE:
    case NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE:
    case NV_DS_SINK_ENCODE_STITCHED_FILE:
    case NV_DS_SINK_UDPSINK:
    case NV_DS_SINK_WEBRTC:
    case NV_DS_SINK_FAKE:
      return true;
    default:
      return is_render_audio_sink(sink_config);
  }
}

bool hmaudio_sink_requires_raw_audio(const NvDsSinkSubBinConfig* sink_config) {
  if (!sink_config) {
    return false;
  }
  if (is_render_audio_sink(sink_config)) {
    return true;
  }
  switch (sink_config->type) {
    case NV_DS_SINK_WEBRTC:
      // Batch viewing decodes external AAC only on its private preview branch.
      return !(g_getenv("HSTREAM_BATCH_PREVIEW_DIR") || g_strcmp0(g_getenv("HSTREAM_PROGRAM_WATCH"), "1") == 0);
    case NV_DS_SINK_UDPSINK:
      return true;
    default:
      return false;
  }
}

bool sink_sub_bin_is_created(const NvDsSinkBinSubBin* sub_bin) {
  return sub_bin && (sub_bin->bin || sub_bin->mux || sub_bin->sink || sub_bin->rtppay_or_flvmux);
}

std::set<gint> configured_multi_sink_ids(const NvDsHmAudioConfig* config) {
  std::set<gint> sink_ids;
  if (config->dest != DEST_MULTI_SINK) {
    return sink_ids;
  }
  for (size_t i = 0; i < MAX_SINK_BINS; ++i) {
    if (config->multi_sink_ids[i] >= 0) {
      sink_ids.insert(config->multi_sink_ids[i]);
    }
  }
  return sink_ids;
}

std::vector<HmAudioSinkTarget> collect_hmaudio_sink_targets(
    const NvDsHmAudioConfig* config,
    const NvDsSinkSubBinConfig* sink_config_array,
    NvDsSinkBin* sink_bin) {
  std::vector<HmAudioSinkTarget> targets;
  const std::set<gint> multi_sink_ids = configured_multi_sink_ids(config);

  if (config->dest != DEST_SINK && config->dest != DEST_MULTI_SINK) {
    return targets;
  }
  if (config->dest == DEST_MULTI_SINK && multi_sink_ids.empty()) {
    return targets;
  }

  for (size_t i = 0; i < MAX_SINK_BINS; ++i) {
    const NvDsSinkSubBinConfig* sink_config = &sink_config_array[i];
    NvDsSinkBinSubBin* sub_bin = &sink_bin->sub_bins[i];
    if (!sink_config->enable || sink_config->link_to_demux || !hmaudio_supports_sink(sink_config)) {
      continue;
    }
    if (!sink_sub_bin_is_created(sub_bin)) {
      continue;
    }

    if (!multi_sink_ids.empty()) {
      if (!multi_sink_ids.count(sink_config->sink_id)) {
        continue;
      }
    } else if (config->sink_id >= 0 && static_cast<guint>(config->sink_id) != sink_config->sink_id) {
      continue;
    }

    targets.push_back({sink_config, sub_bin});
  }
  return targets;
}

bool hmaudio_targets_require_raw_audio(const std::vector<HmAudioSinkTarget>& targets) {
  return std::any_of(targets.begin(), targets.end(), [](const HmAudioSinkTarget& target) {
    return hmaudio_sink_requires_raw_audio(target.config);
  });
}

std::string branch_element_name(const char* prefix, const NvDsSinkSubBinConfig* sink_config, const char* suffix) {
  std::stringstream ss;
  ss << "hmaudio_" << prefix << "_sink" << sink_config->sink_id << "_" << suffix;
  return ss.str();
}

bool make_audio_bin_element(
    NvDsHmAudioBin* bin,
    GstElement** element,
    const char* factory_name,
    const std::string& element_name,
    GstElement* parent = nullptr) {
  *element = gst_element_factory_make(factory_name, element_name.c_str());
  if (!*element) {
    g_printerr("Failed to create '%s' of type '%s'\n", element_name.c_str(), factory_name);
    return false;
  }
  if (!gst_bin_add(GST_BIN(parent ? parent : bin->bin), *element)) {
    // The bin consumed the floating reference, including on a name collision.
    *element = nullptr;
    return false;
  }
  return true;
}

bool create_audio_branch_queue(NvDsHmAudioBin* bin, const NvDsSinkSubBinConfig* sink_config, GstElement** queue) {
  if (!make_audio_bin_element(bin, queue, NVDS_ELEM_QUEUE, branch_element_name("branch", sink_config, "queue"))) {
    return false;
  }
  if (sink_config->type == NV_DS_SINK_WEBRTC && sink_config->encoder_config.watch_max_age_ms &&
      (g_getenv("HSTREAM_BATCH_PREVIEW_DIR") || g_strcmp0(g_getenv("HSTREAM_PROGRAM_WATCH"), "1") == 0)) {
    // File audio may lead video by one source window plus one playout window.
    const guint64 age = sink_config->encoder_config.watch_max_age_ms * GST_MSECOND;
    g_object_set(*queue, "leaky", 2, "max-size-buffers", 0u, "max-size-time", 2 * age, nullptr);
  } else if (!is_archive_file_sink(sink_config->type)) {
    g_object_set(G_OBJECT(*queue), "leaky", 2, "max-size-buffers", 30, "max-size-time", 0, "max-size-bytes", 0, NULL);
  }
  return link_to_tee(bin->tee, *queue);
}

bool link_audio_elements(std::initializer_list<GstElement*> elements) {
  if (elements.size() < 2) {
    return true;
  }
  auto it = elements.begin();
  GstElement* previous = *it;
  ++it;
  for (; it != elements.end(); ++it) {
    if (!link_elements(previous, *it)) {
      return false;
    }
    previous = *it;
  }
  return true;
}

bool create_file_audio_branch(NvDsHmAudioBin* bin, const HmAudioSinkTarget& target, bool input_encoded_aac) {
  if (!target.sub_bin->mux) {
    g_printerr("HMAudio could not find file muxer for sink id %u\n", target.config->sink_id);
    return false;
  }

  GstElement* queue{nullptr};
  GstElement* encoder{nullptr};
  GstElement* parser{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue)) {
    return false;
  }
  if (input_encoded_aac) {
    if (!make_audio_bin_element(bin, &parser, "aacparse", branch_element_name("file", target.config, "aacparse"))) {
      return false;
    }
    if (!link_audio_elements({queue, parser})) {
      return false;
    }
  } else {
    if (!make_audio_bin_element(bin, &encoder, "voaacenc", branch_element_name("file", target.config, "encoder")) ||
        !make_audio_bin_element(bin, &parser, "aacparse", branch_element_name("file", target.config, "aacparse"))) {
      return false;
    }
    if (!link_audio_elements({queue, encoder, parser})) {
      return false;
    }
  }
  return link_audio_pad_to_muxer(parser, target.sub_bin->mux);
}

bool create_rtmp_audio_branch(NvDsHmAudioBin* bin, const HmAudioSinkTarget& target) {
  if (!target.sub_bin->rtppay_or_flvmux) {
    g_printerr("HMAudio could not find RTMP muxer for sink id %u\n", target.config->sink_id);
    return false;
  }

  GstElement* queue{nullptr};
  GstElement* encoder{nullptr};
  GstElement* parser{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue) ||
      !make_audio_bin_element(bin, &encoder, "voaacenc", branch_element_name("rtmp", target.config, "encoder")) ||
      !make_audio_bin_element(bin, &parser, "aacparse", branch_element_name("rtmp", target.config, "aacparse"))) {
    return false;
  }
  if (!link_audio_elements({queue, encoder, parser})) {
    return false;
  }
  return link_audio_pad_to_muxer(parser, target.sub_bin->rtppay_or_flvmux, /*audio_pad_name=*/"audio");
}

bool create_rtsp_audio_branch(NvDsHmAudioBin* bin, const HmAudioSinkTarget& target) {
  if (!target.sub_bin->rtppay_or_flvmux) {
    g_printerr("HMAudio could not find RTSP video payloader for sink id %u\n", target.config->sink_id);
    return false;
  }

  GstElement* queue{nullptr};
  GstElement* audioconvert{nullptr};
  GstElement* audioresample{nullptr};
  GstElement* capsfilter{nullptr};
  GstElement* payloader{nullptr};
  GstElement* udpsink{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue) ||
      !make_audio_bin_element(
          bin, &audioconvert, NVDS_ELEM_AUDIO_CONV, branch_element_name("rtsp", target.config, "audioconvert")) ||
      !make_audio_bin_element(
          bin, &audioresample, "audioresample", branch_element_name("rtsp", target.config, "resample")) ||
      !make_audio_bin_element(bin, &capsfilter, "capsfilter", branch_element_name("rtsp", target.config, "caps")) ||
      !make_audio_bin_element(bin, &payloader, "rtpL16pay", branch_element_name("rtsp", target.config, "l16pay")) ||
      !make_audio_bin_element(bin, &udpsink, "udpsink", branch_element_name("rtsp", target.config, "udpsink"))) {
    return false;
  }

  GstCaps* rtsp_audio_caps = gst_caps_new_simple(
      "audio/x-raw",
      "format",
      G_TYPE_STRING,
      "S16BE",
      "layout",
      G_TYPE_STRING,
      "interleaved",
      "rate",
      G_TYPE_INT,
      hm::kRtspAudioRate,
      "channels",
      G_TYPE_INT,
      hm::kRtspAudioChannels,
      NULL);
  if (!rtsp_audio_caps) {
    g_printerr("Failed to create RTSP audio caps\n");
    return false;
  }
  g_object_set(G_OBJECT(capsfilter), "caps", rtsp_audio_caps, NULL);
  gst_caps_unref(rtsp_audio_caps);

  g_object_set(G_OBJECT(payloader), "pt", hm::kRtspAudioPayloadType, NULL);
  g_object_set(
      G_OBJECT(udpsink),
      "host",
      "127.0.0.1",
      "port",
      target.config->encoder_config.udp_port + hm::kRtspAudioUdpPortOffset,
      "async",
      FALSE,
      "sync",
      target.config->sync,
      NULL);

  return link_audio_elements({queue, audioconvert, audioresample, capsfilter, payloader, udpsink});
}

bool create_webrtc_audio_branch(NvDsHmAudioBin* bin, const HmAudioSinkTarget& target, bool encoded_aac) {
  constexpr guint kWebRtcAudioPayloadType = 97;
  if (!target.sub_bin->sink) {
    g_printerr("HMAudio could not find WebRTC sink for sink id %u\n", target.config->sink_id);
    return false;
  }

  GstElement* queue{nullptr};
  GstElement* audioconvert{nullptr};
  GstElement* audioresample{nullptr};
  GstElement* raw_capsfilter{nullptr};
  auto* playout = target.sub_bin->watch_playout;
  GstElement* opusenc{nullptr};
  GstElement* rtppay{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue) ||
      !make_audio_bin_element(
          bin, &audioconvert, NVDS_ELEM_AUDIO_CONV, branch_element_name("webrtc", target.config, "audioconvert")) ||
      !make_audio_bin_element(
          bin, &audioresample, "audioresample", branch_element_name("webrtc", target.config, "resample")) ||
      !make_audio_bin_element(
          bin, &raw_capsfilter, "capsfilter", branch_element_name("webrtc", target.config, "rawcaps")) ||
      !make_audio_bin_element(bin, &opusenc, "opusenc", branch_element_name("webrtc", target.config, "opusenc")) ||
      !make_audio_bin_element(
          bin,
          &rtppay,
          "rtpopuspay",
          branch_element_name("webrtc", target.config, "rtpopuspay"),
          playout ? target.sub_bin->bin : bin->bin)) {
    return false;
  }
  if (render_playback_realtime() && target.config->encoder_config.preview_endpoint) {
    // The private paced mapper preserves every source sample. Its bounded
    // backpressure must reach the producer without this earlier tee queue
    // discarding PCM while video or the browser transport is delayed.
    g_object_set(G_OBJECT(queue), "leaky", 0, NULL);
  }

  GstCaps* raw_caps = gst_caps_new_simple(
      "audio/x-raw",
      "format",
      G_TYPE_STRING,
      "S16LE",
      "layout",
      G_TYPE_STRING,
      "interleaved",
      "rate",
      G_TYPE_INT,
      48000,
      "channels",
      G_TYPE_INT,
      2,
      NULL);
  if (!raw_caps) {
    g_printerr("Failed to create WebRTC raw audio caps\n");
    return false;
  }
  g_object_set(G_OBJECT(raw_capsfilter), "caps", raw_caps, NULL);
  gst_caps_unref(raw_caps);

  g_object_set(G_OBJECT(opusenc), "bitrate", 128000, NULL);
  g_object_set(G_OBJECT(rtppay), "pt", kWebRtcAudioPayloadType, NULL);

  GstElement* input = queue;
  if (encoded_aac) {
    GstElement *parser = nullptr, *decoder = nullptr;
    if (!make_audio_bin_element(bin, &parser, "aacparse", branch_element_name("webrtc", target.config, "aacparse")) ||
        !make_audio_bin_element(bin, &decoder, "avdec_aac", branch_element_name("webrtc", target.config, "aacdec")) ||
        !link_audio_elements({queue, parser, decoder}))
      return false;
    input = decoder;
  }
  if (!link_audio_elements({input, audioconvert, audioresample, raw_capsfilter, opusenc}))
    return false;
  if (playout) {
    // Derive RTP time from the mapped PTS even across skipped source intervals.
    g_object_set(rtppay, "perfect-rtptime", FALSE, nullptr);
    if (!gst_element_link_pads(opusenc, "src", playout, "audio_sink") ||
        !gst_element_link_pads(playout, "audio_src", rtppay, "sink"))
      return false;
  } else if (!gst_element_link(opusenc, rtppay)) {
    return false;
  }

  GstCaps* rtp_caps = gst_caps_new_simple(
      "application/x-rtp",
      "media",
      G_TYPE_STRING,
      "audio",
      "encoding-name",
      G_TYPE_STRING,
      "OPUS",
      "payload",
      G_TYPE_INT,
      kWebRtcAudioPayloadType,
      "clock-rate",
      G_TYPE_INT,
      48000,
      NULL);
  if (!rtp_caps) {
    g_printerr("Failed to create WebRTC RTP audio caps\n");
    return false;
  }
  const gboolean linked = link_webrtc_rtp_src_to_sink(target.sub_bin->sink, rtppay, rtp_caps, "audio");
  gst_caps_unref(rtp_caps);
  return linked;
}

bool create_render_audio_branch(
    NvDsHmAudioBin* bin,
    const HmAudioSinkTarget& target,
    const NvDsHmAudioConfig* hmaudio_config) {
  GstElement* queue{nullptr};
  GstElement* audioconvert{nullptr};
  GstElement* audioresample{nullptr};
  GstElement* volume{nullptr};
  GstElement* audiosink{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue) ||
      !make_audio_bin_element(
          bin, &audioconvert, NVDS_ELEM_AUDIO_CONV, branch_element_name("render", target.config, "audioconvert")) ||
      !make_audio_bin_element(
          bin, &audioresample, "audioresample", branch_element_name("render", target.config, "resample")) ||
      !make_audio_bin_element(bin, &volume, "volume", branch_element_name("render", target.config, "volume")) ||
      !make_audio_bin_element(bin, &audiosink, "alsasink", branch_element_name("render", target.config, "alsasink"))) {
    return false;
  }
  const gboolean initially_muted = g_strcmp0(g_getenv("HSTREAM_RENDER_AUDIO_MUTED"), "1") == 0;
  g_object_set(G_OBJECT(volume), "mute", initially_muted, NULL);
  // Normally the local monitor is an observational, downstream-leaky branch. The processing and
  // archive paths may intentionally run faster than real time, so a clock-synchronized ALSA sink can lag behind the
  // logical media timeline. At a URI chapter boundary, the new decoder's serialized allocation query would then sit
  // behind the future-dated monitor buffer and indirectly starve every video buffer pool until wall time caught up.
  // Let ALSA pace its own writes without a GStreamer presentation-clock wait; the independent archive branch retains
  // every audio sample and its original timestamps.
  const gboolean realtime = render_playback_realtime();
  if (realtime) {
    // Apply backpressure only in explicitly paced playback. Archive audio
    // retains its own lossless queue and unchanged sample timestamps.
    g_object_set(G_OBJECT(queue), "leaky", 0, NULL);
  }
  // During calibration, video can be clocked while the audio monitor is unpaced.
  // Its device clock stays at zero until enough PCM arrives, and PCM admission
  // waits for paired video. PacedPlayback explicitly selects the device clock
  // for normal-speed playback and checks the buffering on both branches.
  g_object_set(
      G_OBJECT(audiosink), "provide-clock", FALSE, "sync", realtime, "async", FALSE, "max-lateness", gint64{-1},
      "qos", FALSE, NULL);
  if (*hmaudio_config->alsa_dest_device) {
    g_object_set(G_OBJECT(audiosink), "device", hmaudio_config->alsa_dest_device, NULL);
  }
  return link_audio_elements({queue, audioconvert, audioresample, volume, audiosink});
}

bool create_fake_audio_branch(NvDsHmAudioBin* bin, const HmAudioSinkTarget& target) {
  GstElement* queue{nullptr};
  GstElement* fakesink{nullptr};
  if (!create_audio_branch_queue(bin, target.config, &queue) ||
      !make_audio_bin_element(bin, &fakesink, "fakesink", branch_element_name("fake", target.config, "sink"))) {
    return false;
  }
  g_object_set(G_OBJECT(fakesink), "sync", FALSE, "async", FALSE, NULL);
  return link_audio_elements({queue, fakesink});
}

bool create_audio_branch_for_target(
    NvDsHmAudioBin* bin,
    const HmAudioSinkTarget& target,
    const NvDsHmAudioConfig* hmaudio_config,
    bool input_encoded_aac) {
  if (input_encoded_aac && hmaudio_sink_requires_raw_audio(target.config)) {
    g_printerr(
        "HMAudio sink id %u requires raw audio, but the shared audio branch is encoded AAC\n", target.config->sink_id);
    return false;
  }

  if (is_archive_file_sink(target.config->type)) {
    return create_file_audio_branch(bin, target, input_encoded_aac);
  }
  if (target.config->type == NV_DS_SINK_UDPSINK) {
    return is_rtmp_server_sink(target.config) ? create_rtmp_audio_branch(bin, target)
                                              : create_rtsp_audio_branch(bin, target);
  }
  if (target.config->type == NV_DS_SINK_WEBRTC) {
    return create_webrtc_audio_branch(bin, target, input_encoded_aac);
  }
  if (target.config->type == NV_DS_SINK_FAKE) {
    return create_fake_audio_branch(bin, target);
  }
  if (is_render_audio_sink(target.config)) {
    return create_render_audio_branch(bin, target, hmaudio_config);
  }

  g_printerr("hmaudio doesn't know how to link to sink of type %d\n", static_cast<int>(target.config->type));
  return false;
}

} // namespace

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
//  GstElement *audiosrc = gst_element_factory_make("alsasrc", "my_audiosource");
bool isAudioPad(GstPad* pad) {
  GstCaps* caps = gst_pad_get_current_caps(pad);
  if (!caps)
    caps = gst_pad_query_caps(pad, NULL);

  if (!caps)
    return false;

  const GstStructure* structure = gst_caps_get_structure(caps, 0);
  const gchar* mediaType = gst_structure_get_name(structure);

  bool result = (g_str_has_prefix(mediaType, "audio/") != 0);

  gst_caps_unref(caps);
  return result;
}

// template <typename DATA_T = GstElement*>
static void on_decode_pad_added(GstElement* element, GstPad* pad, gpointer* data) {
  GstElement* convert = (GstElement*)data;
  const bool is_audio_pad = isAudioPad(pad);
  if (is_audio_pad) {
    {
      hm::GstReferencedObject<GstElement*> pipeline = hm::get_pipeline_element(element);
      hm::save_dot_file(pipeline.get(), GST_DEBUG_GRAPH_SHOW_ALL, "on_audio_decode_pad_added");
    }

    GstPad* sinkpad = gst_element_get_static_pad(convert, "sink");
    GstPadLinkReturn ret;
    if (gst_pad_is_linked(sinkpad)) {
      GstPad* peer = gst_pad_get_peer(sinkpad);
      if (peer) {
        gst_pad_unlink(peer, sinkpad);
        gst_object_unref(peer);
      }
    }
    ret = gst_pad_link(pad, sinkpad);
    if (ret == GST_PAD_LINK_WRONG_HIERARCHY) {
      if (hm::connectElementsWithGhostPads(element, GST_PAD_NAME(pad), convert, "sink", "hmaudio_source_bin")) {
        std::cout << "Linked " << GST_ELEMENT_NAME(element) << "." << GST_PAD_NAME(pad) << " to "
                  << GST_ELEMENT_NAME(convert) << ".sink" << std::endl;
        ret = GST_PAD_LINK_OK;
      } else {
        std::cout << "Failed linked " << GST_ELEMENT_NAME(element) << "." << GST_PAD_NAME(pad) << " to "
                  << GST_ELEMENT_NAME(convert) << ".sink, reason: " << gst_pad_link_get_name(ret) << std::endl;
      }
    }
    if (GST_PAD_LINK_FAILED(ret)) {
      g_printerr("Decoder pad link failed: %d: %s\n", ret, gst_pad_link_get_name(ret));
      assert(false);
    }
    gst_object_unref(sinkpad);
  }
}

static void on_demuxer_pad_added(GstElement* element, GstPad* pad, gpointer data) {
  GstElement* decoder = (GstElement*)data;
  GstCaps* caps = gst_pad_get_current_caps(pad);
  GstStructure* str = gst_caps_get_structure(caps, 0);

  if (g_str_has_prefix(gst_structure_get_name(str), "audio/")) {
    GstPad* sinkpad = gst_element_get_static_pad(decoder, "sink");
    if (GST_PAD_LINK_FAILED(gst_pad_link(pad, sinkpad))) {
      g_printerr("Failed to link demuxer to decoder\n");
    }
    gst_object_unref(sinkpad);
  }

  gst_caps_unref(caps);
}

/**
 *  _    _                               _  _
 * | |  | |              /\             | |(_)
 * | |__| |_ __ ___     /  \   _   _  __| | _  ___
 * |  __  | '_ ` _ \   / /\ \ | | | |/ _` || |/ _ \
 * | |  | | | | | | | / ____ \| |_| | (_| || | (_) |
 * |_|  |_|_| |_| |_|/_/    \_\\__,_|\__,_||_|\___/
 *
 *
 */
gboolean create_hmaudio_bin(
    GstBin* parent_bin,
    const NvDsHmAudioConfig* config,
    NvDsHmAudioBin* bin,
    NvDsSrcParentBin* sources,
    const NvDsSinkSubBinConfig* sink_config_array,
    NvDsSinkBin* sink_bin) {
  gboolean ret = FALSE;
  NvDsSrcBin* const src_sub_bins = sources->sub_bins;

  NvDsSrcBin* source_bin = nullptr;
  const NvDsSourceConfig* source_config{nullptr};
  if (config->src == SRC_SOURCE_BIN) {
    for (size_t i = 0; i < MAX_SOURCE_BINS; ++i) {
      if (src_sub_bins[i].source_id == config->source_id) {
        source_bin = &src_sub_bins[i];
        source_config = source_bin->config;
        if (!source_config) {
          std::cerr << "Source bin with source-id " << config->source_id
                    << " does not have the config pointer set, so aboring HMAudio" << std::endl;
          return true;
        }
        assert(source_config);
        if (source_config->type != NV_DS_SOURCE_URI && source_config->type != NV_DS_SOURCE_URI_MULTIPLE) {
          std::cerr << "HMAudio source-bin mode only supports URI sources, so disabling audio" << std::endl;
          return true;
        }
        break;
      }
    }
    if (!source_bin) {
      std::cout << "HMAudio references missing or disabled source-id " << config->sink_id << ", so disabling audio"
                << std::endl;
      return true;
    }
  }

  const std::string file_prefix = "file://";
  const bool is_file_prefix = !strncmp(config->audio_location, file_prefix.c_str(), file_prefix.size());
  std::string audio_location = is_file_prefix ? &config->audio_location[file_prefix.size()] : config->audio_location;
  const bool is_src_file = config->src == SRC_FILE || is_file_prefix;

  const std::vector<HmAudioSinkTarget> targets = collect_hmaudio_sink_targets(config, sink_config_array, sink_bin);
  if (targets.empty()) {
    std::cout << "HMAudio found no enabled compatible sink targets for sink-id " << config->sink_id
              << ", so disabling audio" << std::endl;
    return true;
  }
  const bool source_audio_needs_decode = is_src_file && hmaudio_targets_require_raw_audio(targets);
  const bool shared_audio_is_encoded_aac = is_src_file && !source_audio_needs_decode;
  const bool shared_audio_is_raw = !shared_audio_is_encoded_aac;

  bin->bin = gst_bin_new("hmaudio_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hm_image_meta_merger'");
    goto done;
  }

  if (!gst_bin_add(parent_bin, bin->bin)) {
    g_printerr("Could not add to parent bin (hmaudio_bin)");
    goto done;
  }

  if (config->src == SRC_FILE || is_src_file) {
    HMGST_ELEMENT_MAKE_BINADD(bin->audiosrc, "filesrc", "hmaudio_filsrc");
    HMGST_ELEMENT_MAKE_BINADD(bin->qtdemux, "qtdemux", "hmaudio_demuxer");
    if (source_audio_needs_decode) {
      HMGST_ELEMENT_MAKE_BINADD(bin->decodebin, "decodebin", "hmaudio_decoder");
    }
    g_object_set(G_OBJECT(bin->audiosrc), "location", audio_location.c_str(), NULL);
  } else if (config->src == SRC_SOURCE_BIN) {
    // Source-bin audio arrives from the URI source's audio tee or decodebin pad.
  } else {
    HMGST_ELEMENT_MAKE_BINADD(bin->audiosrc, NVDS_ELEM_SRC_ALSA, "hmaudio_alsasrc0");
  }

  if (shared_audio_is_raw) {
    HMGST_ELEMENT_MAKE_BINADD(bin->audioconvert, NVDS_ELEM_AUDIO_CONV, "hmaudio_audioconvert0");
    HMGST_ELEMENT_MAKE_BINADD(bin->audioresample, "audioresample", "hmaudio_audioresample");
  }

  HMGST_ELEMENT_MAKE_BINADD(bin->queue, NVDS_ELEM_QUEUE, "hmaudio_audioout_queue");
  HMGST_ELEMENT_MAKE_BINADD(bin->tee, "tee", "hmaudio_tee");
  g_object_set(G_OBJECT(bin->tee), "allow-not-linked", TRUE, NULL);

  if (config->src == SRC_FILE || is_src_file) {
    // Handle dynamic pad creation from demuxer
    if (bin->decodebin) {
      g_signal_connect(bin->qtdemux, "pad-added", G_CALLBACK(on_demuxer_pad_added), bin->decodebin);
      g_signal_connect(bin->decodebin, "pad-added", G_CALLBACK(on_decode_pad_added), bin->audioconvert);
    } else {
      g_signal_connect(bin->qtdemux, "pad-added", G_CALLBACK(on_demuxer_pad_added), bin->queue);
    }
    NVGSTDS_LINK_ELEMENT(bin->audiosrc, bin->qtdemux);

    if (bin->audioconvert) {
      NVGSTDS_LINK_ELEMENT(bin->audioconvert, bin->audioresample);
      NVGSTDS_LINK_ELEMENT(bin->audioresample, bin->queue);
    }
  } else if (config->src == SRC_SOURCE_BIN) {
    if (bin->audioconvert) {
      assert(source_bin->src_elem);
      if (source_bin->uri_audio_tee) {
        if (!link_uri_source_audio_src(source_bin, bin->audioconvert)) {
          goto done;
        }
      } else {
        g_signal_connect(source_bin->src_elem, "pad-added", G_CALLBACK(on_decode_pad_added), bin->audioconvert);
      }
      NVGSTDS_LINK_ELEMENT(bin->audioconvert, bin->audioresample);
      NVGSTDS_LINK_ELEMENT(bin->audioresample, bin->queue);
    } else {
      assert(!bin->audioresample);
      assert(source_bin->src_elem);
      if (source_bin->uri_audio_tee) {
        if (!link_uri_source_audio_src(source_bin, bin->queue)) {
          goto done;
        }
      } else {
        g_signal_connect(source_bin->src_elem, "pad-added", G_CALLBACK(on_decode_pad_added), bin->queue);
      }
    }
  } else {
    assert(bin->audiosrc);
    assert(bin->audioconvert);
    NVGSTDS_LINK_ELEMENT(bin->audiosrc, bin->audioconvert);
    NVGSTDS_LINK_ELEMENT(bin->audioconvert, bin->audioresample);
    NVGSTDS_LINK_ELEMENT(bin->audioresample, bin->queue);
  }

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->tee);

  for (const HmAudioSinkTarget& target : targets) {
    if (!create_audio_branch_for_target(bin, target, config, shared_audio_is_encoded_aac)) {
      goto done;
    }
  }

  ret = TRUE;
done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;
}

// What the application asks of the bin (deepstream_dsfieldmask.h). Each is the statements the
// application had where it read the bin itself.

// The local monitor's volume elements, which create_render_audio_branch() names for their sinks.
guint hmaudio_bin_set_render_muted(NvDsHmAudioBin* bin, gboolean muted) {
  guint updated = 0;
  GstElement* hmaudio_bin = bin->bin;
  if (!hmaudio_bin) {
    return updated;
  }
  for (size_t sink_id = 0; sink_id < MAX_SINK_BINS; ++sink_id) {
    const std::string element_name = "hmaudio_render_sink" + std::to_string(sink_id) + "_volume";
    GstElement* volume = gst_bin_get_by_name(GST_BIN(hmaudio_bin), element_name.c_str());
    if (!volume) {
      continue;
    }
    g_object_set(G_OBJECT(volume), "mute", muted ? TRUE : FALSE, nullptr);
    gst_object_unref(volume);
    ++updated;
  }
  return updated;
}

// One walk of the bin: an element that is an audio sink of a device, and an Opus encoder where a
// browser's private session takes the sound.
gboolean hmaudio_bin_paced_outputs(
    const NvDsHmAudioBin* bin,
    gboolean browser_transport,
    std::vector<GstElement*>* device_sinks,
    std::vector<GstElement*>* transports) {
  gboolean found = FALSE;
  if (!bin->bin)
    return found;
  auto* iterator = gst_bin_iterate_recurse(GST_BIN(bin->bin));
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    auto* element = GST_ELEMENT(g_value_get_object(&item));
    if (GST_IS_AUDIO_BASE_SINK(element)) {
      device_sinks->push_back(GST_ELEMENT(gst_object_ref(element)));
      found = TRUE;
    }
    auto* factory = gst_element_get_factory(element);
    if (browser_transport && factory &&
        std::string(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory))) == "opusenc") {
      transports->push_back(GST_ELEMENT(gst_object_ref(element)));
      found = TRUE;
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  return found;
}

// A flushed ALSA ring buffer keeps its old sample cursor: READY and back gives the lightweight
// audio branches a new one.
gboolean hmaudio_bin_reset_for_seek(NvDsHmAudioBin* bin) {
  if (bin->bin &&
      (gst_element_set_state(bin->bin, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE ||
       !gst_element_sync_state_with_parent(bin->bin)))
    return FALSE;
  return TRUE;
}

gboolean hmaudio_bin_seek_to_start(NvDsHmAudioBin* bin, guint64 start_time_ns) {
  return !bin->bin || hm::seek_element(bin->bin, start_time_ns);
}
