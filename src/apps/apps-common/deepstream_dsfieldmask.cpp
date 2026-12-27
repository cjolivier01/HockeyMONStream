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

#include "hstream/src/apps/apps-common/deepstream_dsfieldmask.h"
#include "deepstream_hm_bin_helpers.h"
#include "deepstream_sinks.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/apps/apps-common/NativePreviewResolution.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/program/RotationControls.h"
#include "src/apps/apps-common/FactoryTable.h"

#include <glib-2.0/glib.h>
#include <gst/gstelement.h>
#include <gstreamer-1.0/gst/gstbin.h>
#include <gstreamer-1.0/gst/gstelementfactory.h>
#include <gstreamer-1.0/gst/gstobject.h>
#include <gstreamer-1.0/gst/gstpad.h>
#include <nvbufsurface.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

bool add_tee_output_ghost_pad(GstElement* bin, GstElement* tee) {
  GstPadTemplate* pad_template = gst_element_class_get_pad_template(GST_ELEMENT_GET_CLASS(tee), "src_%u");
  GstPad* tee_pad = pad_template ? gst_element_request_pad(tee, pad_template, NULL, NULL) : nullptr;
  GstPad* ghost = tee_pad ? gst_ghost_pad_new("src", tee_pad) : nullptr;
  const bool added = ghost && gst_element_add_pad(bin, ghost);
  if (ghost && !added)
    gst_object_unref(ghost);
  if (tee_pad)
    gst_object_unref(tee_pad);
  if (!added)
    g_printerr("Tee output could not be exposed as a ghost pad.\n");
  return added;
}

void setup_rgb_nvvm_caps_filter(GstCaps* caps, GstElement* cap_filter) {
  if (!caps) {
    caps = gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, "RGBA", NULL);
  }

  GstCapsFeatures* feature = gst_caps_features_new(MEMORY_FEATURES, NULL);
  gst_caps_set_features(caps, 0, feature);
  g_object_set(G_OBJECT(cap_filter), "caps", caps, NULL);
  gst_caps_unref(caps);
}

// Whether the stitcher's private settings name an output epoch, split as the element splits them
// (VideoPrepPriv::SetPrivateConfig): at ';', the key up to the first '='.
bool hmstitcher_settings_name_epoch(const std::string& settings) {
  for (size_t begin = 0; begin <= settings.size();) {
    const size_t end = std::min(settings.find(';', begin), settings.size());
    const std::string key = settings.substr(begin, std::min(settings.find('=', begin), end) - begin);
    if (key == "stitched-output-epoch" || key == "stitched_output_epoch")
      return true;
    begin = end + 1;
  }
  return false;
}

// The stitcher's `properties` as the element is given them: all but a rotation, which is the launch's to give.
// False for an output epoch or the private settings whole, which are the application's. A key is taken for the
// property GObject finds for it, so every spelling GObject accepts is the property's.
bool hmstitcher_typed_properties(
    GstElement* stitcher,
    const hm::gst::PluginProperties& configured,
    hm::gst::PluginProperties* given) {
  GObjectClass* const element = G_OBJECT_GET_CLASS(stitcher);
  GParamSpec* const rotation = g_object_class_find_property(element, "post-stitch-rotate-degrees");
  GParamSpec* const epoch = g_object_class_find_property(element, "stitched-output-epoch");
  GParamSpec* const settings = g_object_class_find_property(element, "plugin-private-config");
  if (!rotation || !epoch || !settings) {
    NVGSTDS_ERR_MSG_V("'hmstitcher0' lacks a property its rotation is given by");
    return false;
  }
  for (const hm::gst::PluginProperty& property : configured) {
    GParamSpec* const found =
        property.name.empty() ? nullptr : g_object_class_find_property(element, property.name.c_str());
    if (found && (found == epoch || found == settings)) {
      NVGSTDS_ERR_MSG_V("hmstitcher.properties.%s is the application's to give", property.name.c_str());
      return false;
    }
    if (found && found == rotation) {
      NVGSTDS_WARN_MSG_V(
          "hmstitcher.properties.%s is not applied: the stitcher's rotation is the launch's", property.name.c_str());
      continue;
    }
    given->push_back(property);
  }
  return true;
}
} // namespace

gboolean create_hmstitcher_bin(
    HmStitcherConfig* config,
    HmStitcherBin* bin,
    gboolean lossless_nvstreammux,
    gboolean native_source_conversion) {
  gboolean ret = FALSE;
  gboolean high_bit_depth = FALSE;
  gboolean high_bit_depth_output = FALSE;
  const char* pre_converter = nullptr;
  std::stringstream ppc;
  std::string private_config;
  hm::gst::PluginProperties typed_properties;
  // The stitcher's private properties but for the scoreboard corners, which the element's own property carries.
  static constexpr char kScoreboardUngradedPolygon[] = "scoreboard-ungraded-polygon";
  hm::gst::PluginProperties private_properties;
  std::string ungraded_corners;
  bool has_ungraded_corners = false;

  bin->bin = gst_bin_new("hmstitcher_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hmstitcher_bin'");
    goto done;
  }

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "hmstitcher_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hmstitcher_queue'");
    goto done;
  }

  bin->elem_hmstitcher = gst_element_factory_make("videoprep", "hmstitcher0");
  if (!bin->elem_hmstitcher) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hmstitcher0'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "hmstitcher_caps");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hmstitcher_caps'");
    goto done;
  }

  gst_bin_add_many(GST_BIN(bin->bin), bin->queue, bin->cap_filter, bin->elem_hmstitcher, NULL);

  ppc << "left-frame-offset-ns=" << config->left_frame_offset_ns;
  ppc << ";right-frame-offset-ns=" << config->right_frame_offset_ns;
  ppc << ";configure-only=" << config->configure_only;
  ppc << ";one-pass-mode=" << config->one_pass_mode;
  ppc << ";show=" << config->show;
  ppc << ";force-scoreboard-config=" << config->force_scoreboard_config;
  ppc << ";use-cuda-pano-n=" << config->use_cuda_pano_n;
  ppc << ";calibration-frame-count=" << (config->calibration_frame_count ? config->calibration_frame_count : 4);
  if (config->calibration_sample_span_ns > 0) {
    ppc << ";calibration-sample-span-ns=" << config->calibration_sample_span_ns;
  }
  if (config->stitch_compute_precision[0] != '\0') {
    // The same separators as blend-mode below: a `;` would add a setting of its own, and a `=` would make a pair
    // the element refuses when it starts.
    const std::string precision_value(config->stitch_compute_precision);
    if (precision_value.find_first_of(";=") != std::string::npos) {
      NVGSTDS_ERR_MSG_V("Invalid stitch-compute-precision value: %s", config->stitch_compute_precision);
      goto done;
    }
    ppc << ";stitch-compute-precision=" << precision_value;
  }
  if (config->blend_mode[0] != '\0') {
    // plugin-private-config is ';'-separated and '='-delimited, and the native property path can
    // set this without going through ParseBlendMode, so a value carrying either would inject a
    // second property.
    const std::string blend_mode_value(config->blend_mode);
    if (blend_mode_value.find_first_of(";=") != std::string::npos) {
      NVGSTDS_ERR_MSG_V("Invalid blend-mode value: %s", config->blend_mode);
      goto done;
    }
    ppc << ";blend-mode=" << blend_mode_value;
  }
  if (config->blend_feather_fraction_set) {
    ppc << ";blend-feather-fraction=" << config->blend_feather_fraction;
  }
  if (config->canvas_renderer[0] != '\0') {
    // Same separators as blend-mode above; the stitcher rejects any value that names no renderer.
    const std::string canvas_renderer_value(config->canvas_renderer);
    if (canvas_renderer_value.find_first_of(";=") != std::string::npos) {
      NVGSTDS_ERR_MSG_V("Invalid canvas-renderer value: %s", config->canvas_renderer);
      goto done;
    }
    ppc << ";canvas-renderer=" << canvas_renderer_value;
  }
  // The stitcher starts with the launch's rotation whatever else its group says. When the element starts it
  // applies the private settings in order, and the stitcher keeps the last rotation it is given; then it
  // applies a typed rotation that was set after the private settings, or that they do not name, and a typed
  // output epoch likewise (gst_videoprep_change_state, gst_videoprep_apply_typed_properties). So the launch's
  // rotation is the last key of the private settings, after the application's own and after
  // `private-properties`; the typed rotation is set here, ahead of them, and is not set again; and among
  // `properties` a rotation is not applied and an epoch or the private settings whole are refused. An epoch
  // among the private settings would keep its authorization past the rotation that follows it, and is refused
  // too. The launcher decides which output a saved rink mask is of from this rotation alone
  // (HmStitcherRotation.h).
  g_object_set(
      G_OBJECT(bin->elem_hmstitcher),
      "post-stitch-rotate-degrees",
      static_cast<gdouble>(config->post_stitch_rotate_degrees),
      NULL);
  // The private properties follow the entries above, all but the scoreboard corners the stitcher leaves
  // untoned. The stitcher takes those as belonging to the rotation in force when it is given them, and the
  // launch's rotation is the last private setting. So the corners are no private setting here: the element
  // is given them by its own property below, and when it starts it gives them to the stitcher after every
  // private setting (gst_videoprep_apply_typed_properties).
  for (const auto& property : config->private_properties) {
    if (property.name == kScoreboardUngradedPolygon) {
      // The last one named, as the stitcher would keep the last of its private settings.
      ungraded_corners = property.value;
      has_ungraded_corners = true;
    } else {
      private_properties.push_back(property);
    }
  }
  private_config = hm::gst::serialize_plugin_properties(private_properties, ppc.str());
  if (hmstitcher_settings_name_epoch(private_config)) {
    NVGSTDS_ERR_MSG_V("hmstitcher: a stitched-output epoch is the application's to give, not a private setting");
    goto done;
  }
  private_config +=
      ";post-stitch-rotate-degrees=" + hm::gst::HmStitcherRotationSetting(config->post_stitch_rotate_degrees);
  g_object_set(G_OBJECT(bin->elem_hmstitcher), "plugin-private-config", private_config.c_str(), NULL);
  {
    // The element keeps the settings as a C string, which a NUL among them would end ahead of the launch's
    // rotation. So what it holds is read back: it has to be what was written here, whole.
    gchar* held = nullptr;
    g_object_get(G_OBJECT(bin->elem_hmstitcher), "plugin-private-config", &held, NULL);
    const bool whole = held && private_config == held;
    g_free(held);
    if (!whole) {
      NVGSTDS_ERR_MSG_V("hmstitcher: the element does not hold the private settings it was given");
      goto done;
    }
  }
  if (has_ungraded_corners)
    g_object_set(G_OBJECT(bin->elem_hmstitcher), kScoreboardUngradedPolygon, ungraded_corners.c_str(), NULL);

  g_object_set(G_OBJECT(bin->elem_hmstitcher), "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->elem_hmstitcher), "plugin-type", "hmstitcher", NULL);
  g_object_set(G_OBJECT(bin->elem_hmstitcher), "config-file", config->config_file, NULL);

  if (config->num_output_buffers) {
    g_object_set(G_OBJECT(bin->elem_hmstitcher), "num-output-buffers", config->num_output_buffers, NULL);
  }
  if (config->num_batch_buffers) {
    g_object_set(G_OBJECT(bin->elem_hmstitcher), "num-batch-buffers", config->num_batch_buffers, NULL);
  }

  if (config->output_width) {
    g_object_set(G_OBJECT(bin->elem_hmstitcher), "output-width", config->output_width, NULL);
  }
  if (config->output_height) {
    g_object_set(G_OBJECT(bin->elem_hmstitcher), "output-height", config->output_height, NULL);
  }
  if (!hmstitcher_typed_properties(bin->elem_hmstitcher, config->plugin_properties, &typed_properties) ||
      !hm::gst::apply_plugin_properties(G_OBJECT(bin->elem_hmstitcher), typed_properties)) {
    goto done;
  }

  g_object_get(G_OBJECT(bin->elem_hmstitcher), "high-bit-depth", &high_bit_depth, NULL);
  // P010 reaches the stitcher only through hstreamlosslessmux, which is where
  // nvstreammux_p010_caps.patch adds the format, so the caller tells us which
  // mux its source bin built. USE_NEW_NVSTREAMMUX used to stand in for that
  // and no longer does: it does not select our mux, and DeepStream's own new
  // mux is unpatched, so the variable answered this wrongly in both directions.
  if (high_bit_depth && !lossless_nvstreammux) {
    NVGSTDS_ERR_MSG_V("High-bit-depth stitching requires the lossless stream mux");
    goto done;
  }
  // A batched color converter negotiates one output extent for every camera.
  // Mixed-size recordings arrive already converted on their individual source pads.
  if (native_source_conversion) {
    NVGSTDS_LINK_ELEMENT(bin->queue, bin->cap_filter);
  } else {
    // Jetson's NVIDIA converter omits RGB10A2 from its caps, even though the
    // GPU transform API supports it. Use the native adapter for that conversion
    // and CUDA-device storage: packed 10-bit EGL images cannot be mapped by CUDA.
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
  pre_converter = high_bit_depth ? hm::deepstream::kDsxVideoConvertElement : NVDS_ELEM_VIDEO_CONV;
#else
  pre_converter = NVDS_ELEM_VIDEO_CONV;
#endif
  bin->pre_conv = gst_element_factory_make(pre_converter, "hmstitcher_conv0");
  if (!bin->pre_conv) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hmstitcher_conv0' using %s", pre_converter);
    goto done;
  }

  gst_bin_add(GST_BIN(bin->bin), bin->pre_conv);

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->pre_conv);
  NVGSTDS_LINK_ELEMENT(bin->pre_conv, bin->cap_filter);

  g_object_set(G_OBJECT(bin->pre_conv), "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->pre_conv), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);
  if (config->pre_converter_output_buffers)
    g_object_set(G_OBJECT(bin->pre_conv), "output-buffers", config->pre_converter_output_buffers, NULL);
  if (high_bit_depth) {
    g_object_set(G_OBJECT(bin->pre_conv), "compute-hw", 1, NULL);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
    g_object_set(G_OBJECT(bin->pre_conv), "nvbuf-memory-type", NVBUF_MEM_CUDA_DEVICE, NULL);
#endif
  }
  }
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->elem_hmstitcher);
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");
  high_bit_depth_output = high_bit_depth && config->archive_stitched;
  g_object_set(G_OBJECT(bin->elem_hmstitcher), "high-bit-depth-output", high_bit_depth_output, NULL);
  setup_rgb_nvvm_caps_filter(
      gst_caps_new_simple("video/x-raw", "format", G_TYPE_STRING, high_bit_depth ? "RGB10A2_LE" : "RGBA", NULL),
      bin->cap_filter);

  if (config->ui_preview || config->preview_tap_only || config->archive_stitched) {
    HMGST_ELEMENT_MAKE_BINADD(bin->output_tee, "tee", "hmstitcher_output_tee");
    NVGSTDS_LINK_ELEMENT(bin->elem_hmstitcher, bin->output_tee);
    if (high_bit_depth_output) {
      HMGST_ELEMENT_MAKE_BINADD(bin->program_queue, NVDS_ELEM_QUEUE, "hmstitcher_program_queue");
      HMGST_ELEMENT_MAKE_BINADD(bin->program_converter, NVDS_ELEM_VIDEO_CONV, "hmstitcher_program_converter");
      HMGST_ELEMENT_MAKE_BINADD(bin->program_caps_filter, NVDS_ELEM_CAPS_FILTER, "hmstitcher_program_caps");
      g_object_set(
          G_OBJECT(bin->program_converter),
          "gpu-id",
          config->gpu_id,
          "nvbuf-memory-type",
          config->nvbuf_memory_type,
          NULL);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
      g_object_set(G_OBJECT(bin->program_converter), "copy-hw", 2, NULL);
#endif
      setup_rgb_nvvm_caps_filter(nullptr, bin->program_caps_filter);
      if (!link_to_tee(bin->output_tee, bin->program_queue) ||
          !gst_element_link_many(bin->program_queue, bin->program_converter, bin->program_caps_filter, NULL)) {
        NVGSTDS_ERR_MSG_V("Failed to link the stitched-to-Program 8-bit conversion branch");
        goto done;
      }
      NVGSTDS_BIN_ADD_GHOST_PAD_NAMED(bin->bin, bin->program_caps_filter, "src", "src");
    } else if (!add_tee_output_ghost_pad(bin->bin, bin->output_tee)) {
      goto done;
    }

    if (config->archive_stitched) {
      HMGST_ELEMENT_MAKE_BINADD(bin->stitched_queue, NVDS_ELEM_QUEUE, "hmstitcher_archive_queue");
      if (!link_to_tee(bin->output_tee, bin->stitched_queue)) {
        goto done;
      }
      NVGSTDS_BIN_ADD_GHOST_PAD_NAMED(bin->bin, bin->stitched_queue, "src", "stitched_src");
    }

    if (config->ui_preview && !config->preview_tap_only) {
      if (!hm::gpu_preview::renderer_available() || !hm::gpu_preview::register_elements()) {
        NVGSTDS_ERR_MSG_V("GPU-native stitching preview is unavailable on this platform");
        goto done;
      }
      HMGST_ELEMENT_MAKE_BINADD(
          bin->preview_ingress_isolation, "hmpreviewisolation", "hmstitcher_preview_ingress_isolation");
      HMGST_ELEMENT_MAKE_BINADD(bin->preview_queue, NVDS_ELEM_QUEUE, "hmstitcher_preview_queue");
      HMGST_ELEMENT_MAKE_BINADD(bin->preview_isolation, "hmpreviewisolation", "hmstitcher_preview_isolation");
      HMGST_ELEMENT_MAKE_BINADD(bin->preview_converter, NVDS_ELEM_VIDEO_CONV, "hmstitcher_preview_converter");
      HMGST_ELEMENT_MAKE_BINADD(bin->preview_caps_filter, NVDS_ELEM_CAPS_FILTER, "hmstitcher_preview_caps");
      HMGST_ELEMENT_MAKE_BINADD(bin->preview_sink, "hmgpupreviewsink", "hmstitcher_preview_sink");

      g_object_set(
          G_OBJECT(bin->preview_queue),
          "leaky",
          2,
          "max-size-buffers",
          1,
          "max-size-bytes",
          0,
          "max-size-time",
          static_cast<guint64>(0),
          NULL);
      g_object_set(
          G_OBJECT(bin->preview_converter),
          "gpu-id",
          config->gpu_id,
          "nvbuf-memory-type",
          NVBUF_MEM_CUDA_DEVICE,
          "output-buffers",
          1,
          NULL);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
      g_object_set(G_OBJECT(bin->preview_converter), "compute-hw", 1, NULL);
#endif
      const auto preview_limits = hm::preview::LoadDesktopResolution();
      if (!preview_limits.ok() ||
          !hm::preview::ConfigureNativePreviewResolution(
              bin->preview_converter, bin->preview_caps_filter, *preview_limits, 1)) {
        NVGSTDS_ERR_MSG_V("Could not configure native stitching preview dimensions");
        goto done;
      }
      g_object_set(G_OBJECT(bin->preview_ingress_isolation), "channel", "stitched", "active", FALSE, NULL);
      g_object_set(G_OBJECT(bin->preview_isolation), "channel", "stitched", "active", FALSE, NULL);
      g_object_set(
          G_OBJECT(bin->preview_sink),
          "channel",
          "stitched",
          "gpu-id",
          config->gpu_id,
          "sync",
          FALSE,
          "async",
          FALSE,
          "qos",
          FALSE,
          "enable-last-sample",
          FALSE,
          NULL);
      if (!link_to_tee(bin->output_tee, bin->preview_ingress_isolation) ||
          !gst_element_link_many(
              bin->preview_ingress_isolation,
              bin->preview_queue,
              bin->preview_isolation,
              bin->preview_converter,
              bin->preview_caps_filter,
              bin->preview_sink,
              NULL)) {
        NVGSTDS_ERR_MSG_V("Failed to link hmstitcher UI preview branch");
        goto done;
      }
    }
  } else {
    NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->elem_hmstitcher, "src");
  }

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;

  return true;
}

/**
 *  ______  _       _     _ __  __             _
 * |  ____|(_)     | |   | |  \/  |           | |
 * | |__    _  ___ | | __| | \  / | __ _  ___ | | __
 * |  __|  | |/ _ \| |/ _` | |\/| |/ _` |/ __|| |/ /
 * | |     | |  __/| | (_| | |  | | (_| |\__ \|   <
 * |_|     |_|\___||_|\__,_|_|  |_|\__,_||___/|_|\_\
 *
 */

// Create bin, add queue and the element, link all elements and ghost pads,
// Set the element properties from the parsed config
gboolean create_dsfieldmask_bin(const NvDsDsFieldMaskConfig* config, NvDsDsFieldMaskBin* bin) {
  gboolean ret = FALSE;
  bin->bin = gst_bin_new("dsfieldmask_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_bin'");
    goto done;
  }

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "dsfieldmask_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_queue'");
    goto done;
  }

  bin->elem_dsfieldmask = gst_element_factory_make(hm::factories::FieldMask(), "dsfieldmask0");
  if (!bin->elem_dsfieldmask) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask0'");
    goto done;
  }

  bin->pre_conv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "dsfieldmask_conv0");
  if (!bin->pre_conv) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_conv0'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "dsfieldmask_caps");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsfieldmask_caps'");
    goto done;
  }

  gst_bin_add_many(GST_BIN(bin->bin), bin->queue, bin->pre_conv, bin->cap_filter, bin->elem_dsfieldmask, NULL);

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->pre_conv);
  NVGSTDS_LINK_ELEMENT(bin->pre_conv, bin->cap_filter);
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->elem_dsfieldmask);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->elem_dsfieldmask, "src");
  // assert(false);
  // assert(strlen(config->detection_mask_file) > 0);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "unique-id", config->unique_id, "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "detection-mask", config->detection_mask_file, NULL);
  g_object_set(G_OBJECT(bin->elem_dsfieldmask), "require-existing-mask", config->require_existing_mask, NULL);
  if (!hm::gst::apply_plugin_properties(G_OBJECT(bin->elem_dsfieldmask), config->plugin_properties)) {
    goto done;
  }
  g_object_set(G_OBJECT(bin->pre_conv), "gpu-id", config->gpu_id, NULL);

  g_object_set(G_OBJECT(bin->pre_conv), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;
}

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

gboolean create_dsplaytracker_bin(NvDsDsPlayTrackerConfig* config, NvDsDsPlayTrackerBin* bin) {
  gboolean ret = FALSE;
  std::stringstream ppc;
  std::string private_config;
  bin->bin = gst_bin_new("dsplaytracker_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsplaytracker_bin'");
    goto done;
  }

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "dsplaytracker_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsplaytracker_queue'");
    goto done;
  }

  bin->elem_dsplaytracker = gst_element_factory_make(NVDS_ELEM_DSPLAYTRACKER_ELEMENT, "dsplaytracker0");
  if (!bin->elem_dsplaytracker) {
    NVGSTDS_ERR_MSG_V("Failed to create 'dsplaytracker0'");
    goto done;
  }

  gst_bin_add_many(GST_BIN(bin->bin), bin->queue, bin->elem_dsplaytracker, NULL);

  NVGSTDS_LINK_ELEMENT(bin->queue, bin->elem_dsplaytracker);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->elem_dsplaytracker, "src");
  assert(strlen(config->config_file) > 0);
  g_object_set(G_OBJECT(bin->elem_dsplaytracker), "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->elem_dsplaytracker), "config-file", config->config_file, NULL);
  g_object_set(G_OBJECT(bin->elem_dsplaytracker), "plugin-type", "vpplaytracker", NULL);
  // g_object_set(G_OBJECT(bin->elem_dsplaytracker), "draw", config->draw, NULL);

  ppc << "draw=" << config->draw;
  ppc << ";color-players=" << config->color_players;
  ppc << ";show=" << config->show;
  if (config->fixed_edge_rotation_angle_set) {
    ppc << ";fixed-edge-rotation-angle="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle);
  }
  if (config->fixed_edge_rotation_angle_left_set) {
    ppc << ";fixed-edge-rotation-angle-left="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle_left);
  }
  if (config->fixed_edge_rotation_angle_right_set) {
    ppc << ";fixed-edge-rotation-angle-right="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle_right);
  }
  ppc << ";dynamic-acceleration-scaling=" << config->dynamic_acceleration_scaling;
  if (config->fixed_edge_rotation_angle_set) {
    g_object_set(
        G_OBJECT(bin->elem_dsplaytracker),
        "fixed-edge-rotation-angle",
        static_cast<gdouble>(config->fixed_edge_rotation_angle),
        NULL);
  }
  if (config->fixed_edge_rotation_angle_left_set) {
    g_object_set(
        G_OBJECT(bin->elem_dsplaytracker),
        "fixed-edge-rotation-angle-left",
        static_cast<gdouble>(config->fixed_edge_rotation_angle_left),
        NULL);
  }
  if (config->fixed_edge_rotation_angle_right_set) {
    g_object_set(
        G_OBJECT(bin->elem_dsplaytracker),
        "fixed-edge-rotation-angle-right",
        static_cast<gdouble>(config->fixed_edge_rotation_angle_right),
        NULL);
  }
  g_object_set(
      G_OBJECT(bin->elem_dsplaytracker),
      "dynamic-acceleration-scaling",
      static_cast<gdouble>(config->dynamic_acceleration_scaling),
      NULL);
  private_config = hm::gst::serialize_plugin_properties(config->private_properties, ppc.str());
  // Preserve the original property application order: typed plugin properties
  // can intentionally override keys in plugin-private-config. Add the internal
  // color demand to each private string before its original setter runs.
  private_config += config->color_players ? ";color-players=1" : ";color-players=0";
  g_object_set(G_OBJECT(bin->elem_dsplaytracker), "plugin-private-config", private_config.c_str(), NULL);
  {
    hm::gst::PluginProperties properties = config->plugin_properties;
    for (auto& property : properties) {
      std::string name = property.name;
      std::replace(name.begin(), name.end(), '_', '-');
      if (name == "plugin-private-config")
        property.value += config->color_players ? ";color-players=1" : ";color-players=0";
    }
    if (!hm::gst::apply_plugin_properties(G_OBJECT(bin->elem_dsplaytracker), properties))
      goto done;
  }

  ret = TRUE;
done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;
}

/**
 *  _____  _              _____
 * |  __ \| |            / ____|
 * | |__) | | __ _ _   _| |     _ __  ___  _ __  _ __   ___  _ __
 * |  ___/| |/ _` | | | | |    | '__|/ _ \| '_ \| '_ \ / _ \| '__|
 * | |    | | (_| | |_| | |____| |  | (_) | |_) | |_) |  __/| |
 * |_|    |_|\__,_|\__, |\_____|_|   \___/| .__/| .__/ \___||_|
 *                  __/ |                 | |   | |
 *                 |___/                  |_|   |_|
 */
gboolean create_hmplaycropper_bin(HmPlayCropperConfig* config, NvDsHmVideoPrepBin* bin) {
  gboolean ret = FALSE;
  std::stringstream ppc;
  std::string private_config;
  constexpr size_t poly_int_count =
      sizeof(config->scoreboard_perspective_polygon) / sizeof(config->scoreboard_perspective_polygon[0]);

  bin->bin = gst_bin_new("playcropper_bin");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_bin'");
    goto done;
  }

  bin->nvvidconv = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "playcropper_conv");

  if (!bin->nvvidconv) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_conv'");
    goto done;
  }

  bin->queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "playcropper_queue");
  if (!bin->queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_queue'");
    goto done;
  }

  bin->src_queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "playcropper_src_queue");
  if (!bin->src_queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_src_queue'");
    goto done;
  }

  if (config->fps_n) {
    assert(config->fps_d);
    bin->videorate = gst_element_factory_make("videorate", "playcropper_videorate");
    if (!bin->videorate) {
      NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_videorate'");
      goto done;
    }
    assert(false);
    // g_object_set(G_OBJECT(bin->videorate), "drop-only", TRUE, NULL);
  }

  bin->conv_queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "playcropper_conv_queue");
  if (!bin->conv_queue) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_conv_queue'");
    goto done;
  }

  bin->cap_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "playcropper_caps");
  if (!bin->cap_filter) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper_caps'");
    goto done;
  }

  setup_rgb_nvvm_caps_filter(nullptr, bin->cap_filter);

  // Keep the runtime command target stable across calibration restarts and seeks.
  bin->playcropper = gst_element_factory_make("playcropper", "playcropper0");
  if (!bin->playcropper) {
    NVGSTDS_ERR_MSG_V("Failed to create 'playcropper'");
    goto done;
  }

  bin->playcropper_caps_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "playcropper_caps_filter");
  if (!bin->playcropper_caps_filter) {
    NVGSTDS_ERR_MSG_V("Could not create 'playcropper_caps_filter'");
    goto done;
  }

  // We expect only RGBA images incoming (any size)
  setup_rgb_nvvm_caps_filter(
      gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "RGBA",
          "width",
          GST_TYPE_INT_RANGE,
          1,
          G_MAXINT,
          "height",
          GST_TYPE_INT_RANGE,
          1,
          G_MAXINT,
          NULL),
      bin->playcropper_caps_filter);

  gst_bin_add_many(
      GST_BIN(bin->bin),
      bin->queue,
      bin->src_queue,
      bin->conv_queue,
      bin->nvvidconv,
      bin->cap_filter,
      bin->playcropper,
      bin->playcropper_caps_filter,
      NULL);

  g_object_set(G_OBJECT(bin->nvvidconv), "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->nvvidconv), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

  g_object_set(G_OBJECT(bin->playcropper), "gpu-id", config->gpu_id, NULL);
  g_object_set(G_OBJECT(bin->playcropper), "config-file", config->config_file, NULL);
  g_object_set(G_OBJECT(bin->playcropper), "plugin-type", config->plugin_type, NULL);

  g_object_set(G_OBJECT(bin->playcropper), "source-id", config->source_id, NULL);
  g_object_set(G_OBJECT(bin->playcropper), "nvbuf-memory-type", config->nvbuf_memory_type, NULL);

  if (config->num_output_buffers) {
    g_object_set(G_OBJECT(bin->playcropper), "num-output-buffers", config->num_output_buffers, NULL);
  }
  if (config->num_batch_buffers) {
    g_object_set(G_OBJECT(bin->playcropper), "num-batch-buffers", config->num_batch_buffers, NULL);
  }
  if (config->output_width) {
    g_object_set(G_OBJECT(bin->playcropper), "output-width", config->output_width, NULL);
  }
  if (config->output_height) {
    g_object_set(G_OBJECT(bin->playcropper), "output-height", config->output_height, NULL);
  }

  ppc << "show=" << config->show;

  if (std::any_of(
          &config->scoreboard_perspective_polygon[0],
          &config->scoreboard_perspective_polygon[poly_int_count],
          [](const auto& i) { return i != 0; }) != 0) {
    ppc << ";scoreboard-perspective-polygon=";
    for (size_t i = 0, n = poly_int_count >> 1; i < n; ++i) {
      const size_t index = i << 1;
      if (i) {
        ppc << ",";
      }
      ppc << std::to_string(config->scoreboard_perspective_polygon[index]) << ","
          << config->scoreboard_perspective_polygon[index + 1];
    }
  }
  ppc << ";show-scoreboard=" << config->show_scoreboard;
  if (config->scoreboard_position[0])
    ppc << ";scoreboard-position=" << config->scoreboard_position;
  if (config->scoreboard_projected_width[0]) {
    ppc << ";scoreboard-projected-width=" << config->scoreboard_projected_width;
  }
  if (config->scoreboard_projected_height[0]) {
    ppc << ";scoreboard-projected-height=" << config->scoreboard_projected_height;
  }
  if (config->scoreboard_scale > 0) {
    ppc << ";scoreboard-scale=" << config->scoreboard_scale;
  }
  ppc << ";plot-play-tracking=" << config->plot_play_tracking;
  ppc << ";plot-player-tracking=" << config->plot_player_tracking;
  ppc << ";transform-object-meta=" << config->transform_object_meta;
  if (config->runtime_output_max_width) {
    ppc << ";runtime-output-max-width=" << config->runtime_output_max_width;
  }
  if (config->runtime_output_max_height) {
    ppc << ";runtime-output-max-height=" << config->runtime_output_max_height;
  }
  if (config->fixed_edge_rotation_angle_set) {
    ppc << ";fixed-edge-rotation-angle="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle);
  }
  if (config->fixed_edge_rotation_angle_left_set) {
    ppc << ";fixed-edge-rotation-angle-left="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle_left);
  }
  if (config->fixed_edge_rotation_angle_right_set) {
    ppc << ";fixed-edge-rotation-angle-right="
        << hm::program::SerializeFixedEdgeRotationAngle(config->fixed_edge_rotation_angle_right);
  }
  ppc << ";no-crop=" << config->no_crop;

  if (config->fixed_edge_rotation_angle_set) {
    g_object_set(
        G_OBJECT(bin->playcropper),
        "fixed-edge-rotation-angle",
        static_cast<gdouble>(config->fixed_edge_rotation_angle),
        NULL);
  }
  if (config->fixed_edge_rotation_angle_left_set) {
    g_object_set(
        G_OBJECT(bin->playcropper),
        "fixed-edge-rotation-angle-left",
        static_cast<gdouble>(config->fixed_edge_rotation_angle_left),
        NULL);
  }
  if (config->fixed_edge_rotation_angle_right_set) {
    g_object_set(
        G_OBJECT(bin->playcropper),
        "fixed-edge-rotation-angle-right",
        static_cast<gdouble>(config->fixed_edge_rotation_angle_right),
        NULL);
  }
  private_config = hm::gst::serialize_plugin_properties(config->private_properties, ppc.str());
  {
    const std::string analytics = ";player-overlay-layers=" + std::to_string(config->player_analytics_layers) +
        ";player-joint-confidence=" + std::to_string(config->player_joint_confidence);
    private_config += analytics;
    g_object_set(G_OBJECT(bin->playcropper), "plugin-private-config", private_config.c_str(), NULL);
    // Augment before the original setters, preserving public-property order.
    hm::gst::PluginProperties properties = config->plugin_properties;
    for (auto& property : properties) {
      std::string name = property.name;
      std::replace(name.begin(), name.end(), '_', '-');
      if (name == "plugin-private-config")
        property.value += analytics;
    }
    if (!hm::gst::apply_plugin_properties(G_OBJECT(bin->playcropper), properties))
      goto done;
  }

#if 0
  NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->cap_filter);
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->nvplaytracker);
  NVGSTDS_LINK_ELEMENT(bin->nvplaytracker, bin->playtracker_caps_filter);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->nvvidconv, "sink");
  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->playtracker_caps_filter, "src");
#else
  NVGSTDS_LINK_ELEMENT(bin->queue, bin->nvvidconv);

  NVGSTDS_LINK_ELEMENT(bin->nvvidconv, bin->cap_filter);
  NVGSTDS_LINK_ELEMENT(bin->cap_filter, bin->conv_queue);

  NVGSTDS_LINK_ELEMENT(bin->conv_queue, bin->playcropper);

  NVGSTDS_LINK_ELEMENT(bin->playcropper, bin->playcropper_caps_filter);
  NVGSTDS_LINK_ELEMENT(bin->playcropper_caps_filter, bin->src_queue);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->queue, "sink");

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->src_queue, "src");
#endif
  ret = TRUE;
done:
  // if (caps) {
  //   gst_caps_unref(caps);
  // }

  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }
  return ret;
}

//
// HmImageMetaMerger
//
// OBSOLETE
gboolean create_hmimagemetamerger_bin(NvDsHmImageMetaMergerConfig* config, NvDsHmImageMetaMergerBin* bin) {
  gboolean ret = FALSE;
  // GstPad *bin_src_pad, *ghost_pad, *tee_src_pad;
  bin->bin = gst_bin_new("hm_image_meta_merger");
  if (!bin->bin) {
    NVGSTDS_ERR_MSG_V("Failed to create 'hm_image_meta_merger'");
    goto done;
  }

  g_object_set(bin->bin, "message-forward", TRUE, NULL);

  bin->image_identity_in = gst_element_factory_make("identity", "image_identity_in0");
  bin->meta_identity_in = gst_element_factory_make("identity", "meta_identity_in0");

  gst_bin_add_many(GST_BIN(bin->bin), bin->image_identity_in, bin->meta_identity_in, NULL);

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->meta_identity_in, "sink");

  NVGSTDS_BIN_ADD_GHOST_PAD(bin->bin, bin->meta_identity_in, "src");
  // NVGSTDS_BIN_ADD_GHOST_PAD_NAMED(bin->bin, bin->meta_identity_in, "src", "src_1");

  ret = TRUE;

done:
  if (!ret) {
    NVGSTDS_ERR_MSG_V("%s failed", __func__);
  }

  return ret;
}
