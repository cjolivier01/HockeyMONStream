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
 * src/apps/sample_apps/deepstream-app/deepstream_app_main.c
 * at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
 * The changes are under HockeyMONStream's own licence, which LICENSING.md states.
 */

// NVIDIA's side of the application's preview and windows, which ApplicationPreview.h declares: the
// desktop's channels as branches of GPU preview gates and sinks at the taps of DeepStream's bins, the
// older renderer for camera windows, the sinks a capture reads, and the X11 windows the application
// makes for its render sinks with the thread that takes their events.
//
// Every statement of the eight functions below came from PipelineApp.cpp, where it was the application
// object's own and named that object's members. Here those members are references of the same names,
// handed over once in PreviewApplication, so the statements read as they did. One expression of the
// builder stayed behind as a function this side is handed, low_gpu_memory_profile: it reads the
// configuration, and read here it would compile that library's templates a second time. The windows and
// their event thread hold statements of the sample application's main, and the two comments above are
// PipelineApp.cpp's and stand for them here. The display, the event thread and the lock the two share
// are this object's: they were members of the application object and nothing else used them.
// docs/gpu-backend-one-application-plan.md, unit 17.
//
// Two statements of the event thread have changed since: its keys P and R ask the application's pause and
// resume by a key, which this side is handed, where they paused and resumed each pipeline themselves. The
// application notes an operator's pause there for its timed run's no-progress watchdog.

#include "ApplicationPreview.h"

#include "PreviewProtocol.h"
#include "PreviewQueueTask.h"
#include "configurator.h"
#include "deepstream_app.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/NativePreviewResolution.h"
#include "hstream/src/apps/apps-common/PlayerAnalyticsRouting.h"
#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/common/PreviewResolution.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/draw_display/RinkMiniMapOptions.h"
#include "hstream/src/libs/program/PreviewOverlayRuntime.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"

#include "absl/synchronization/mutex.h"

#include <gst/gst.h>
#include <gst/video/videooverlay.h>
#include <nvbufsurface.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <exception>
#include <string>

/* clang-format off */
// X11 after everything else: it defines Status, None, True and False as macros.
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#undef Status
/* clang-format on */

// Macro definitions.
#define APP_TITLE "DeepStream"
#define DEFAULT_X_WINDOW_WIDTH 1920
#define DEFAULT_X_WINDOW_HEIGHT 1080

namespace {

class DeepStreamPreview final : public hm::application::Preview {
 public:
  explicit DeepStreamPreview(const hm::application::PreviewApplication& application);
  ~DeepStreamPreview() override;

  absl::Status Build(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts,
      bool sources_only,
      bool restarting_after_calibration) override;
  GstElement* CaptureProgramSink(const std::vector<std::shared_ptr<HmApp>>& contexts, bool& release_sink) override;
  GstElement* CaptureSourceSink(const std::vector<std::shared_ptr<HmApp>>& contexts, guint64 source_index) override;
  size_t GiveRenderSinksWindow(const std::vector<std::shared_ptr<HmApp>>& app_contexts, guint64 window_id) override;
  absl::Status OpenWindows(const std::vector<std::shared_ptr<HmApp>>& app_contexts) override;
  void MakeWindows(
      const std::vector<std::shared_ptr<HmApp>>& app_contexts,
      guint i,
      std::map<int, guintptr>& windows,
      const std::shared_ptr<std::set<guintptr>>& owned_windows) override;
  void EndWindows(long stage, const std::shared_ptr<std::set<guintptr>>& owned_windows) override;

 private:
  // The name the application's class had for a channel's record.
  using UiPreviewChannel = hm::application::PreviewChannel;

  // The statements of the application's createMainLoop that open the display, in a function of that
  // name: their message prints the function it is in.
  absl::Status createMainLoop(const std::vector<std::shared_ptr<HmApp>>& app_contexts);
  static int get_source_id_from_coordinates(float x_rel, float y_rel, AppCtx* app_ctx);
  static gpointer nvds_x_event_thread_static(gpointer data);
  gpointer nvds_x_event_thread();

  // The application's own, by reference, each under the name the application object has for it.
  const std::map<std::string, guint64>& ui_preview_window_ids_;
  const std::vector<guint64>& source_render_window_ids_;
  const gint64& render_window_id_;
  hm::preview::RouteOwner& preview_routes_;
  std::map<std::string, UiPreviewChannel>& ui_preview_channels_;
  const hm::pipeline_internal::PreviewOverlayRuntimeState& preview_overlay_state_;
  gchar**& game_id_;
  const bool& rink_map_preview_requested_;
  bool& rink_map_preview_active_;
  volatile sig_atomic_t& cintr_;
  const std::optional<guint>& player_drawing_layers_;
  std::function<bool(const hm::pipeline_internal::PreviewOverlaySelection&, bool)> apply_preview_overlay_state;
  std::function<bool()> update_preview_overlay_producers;
  std::map<long, std::map<int, guintptr>>& stage_windows_;
  std::map<long, std::vector<std::shared_ptr<HmApp>>>& stage_app_contexts_;
  long& current_stage_;
  gboolean& quit_;
  GMainLoop*& main_loop_;
  const std::unique_ptr<hm::pipeline::PlayerFrameScan>& player_frame_scan_;
  volatile sig_atomic_t& player_scan_interrupted_;
  std::atomic<bool>& pipeline_recreation_active_;
  std::mutex& pipeline_access_mu_;
  std::atomic<bool>& runtime_seek_blocks_pause_;
  bool (*low_gpu_memory_profile)(const YAML::Node& config);
  bool (*manages_its_own_window)(GstElement* sink);
  void (*report_last_render_sample)(GstElement* sink);
  absl::Status (*select_video_converter_for_element_creation)(const NvDsConfig& config, const char* context);
  std::function<void()> pause_by_key;
  std::function<void()> resume_by_key;

  // The windows' own: the display, the thread that takes their events and the lock the two share.
  Display* display_ ABSL_GUARDED_BY(disp_lock_){nullptr};
  GThread* x_event_thread_{nullptr};
  absl::Mutex disp_lock_;
  // The event thread is started without an argument and finds the one preview of the process here, as
  // it found the one application.
  static DeepStreamPreview* instance_;
};

DeepStreamPreview* DeepStreamPreview::instance_ = nullptr;

DeepStreamPreview::DeepStreamPreview(const hm::application::PreviewApplication& application)
    : ui_preview_window_ids_(application.ui_preview_window_ids),
      source_render_window_ids_(application.source_render_window_ids),
      render_window_id_(application.render_window_id),
      preview_routes_(application.preview_routes),
      ui_preview_channels_(application.ui_preview_channels),
      preview_overlay_state_(application.preview_overlay_state),
      game_id_(application.game_id),
      rink_map_preview_requested_(application.rink_map_preview_requested),
      rink_map_preview_active_(application.rink_map_preview_active),
      cintr_(application.cintr),
      player_drawing_layers_(application.player_drawing_layers),
      apply_preview_overlay_state(application.apply_preview_overlay_state),
      update_preview_overlay_producers(application.update_preview_overlay_producers),
      stage_windows_(application.stage_windows),
      stage_app_contexts_(application.stage_app_contexts),
      current_stage_(application.current_stage),
      quit_(application.quit),
      main_loop_(application.main_loop),
      player_frame_scan_(application.player_frame_scan),
      player_scan_interrupted_(application.player_scan_interrupted),
      pipeline_recreation_active_(application.pipeline_recreation_active),
      pipeline_access_mu_(application.pipeline_access_mu),
      runtime_seek_blocks_pause_(application.runtime_seek_blocks_pause),
      low_gpu_memory_profile(application.low_gpu_memory_profile),
      manages_its_own_window(application.manages_its_own_window),
      report_last_render_sample(application.report_last_render_sample),
      select_video_converter_for_element_creation(application.select_video_converter_for_element_creation),
      pause_by_key(application.pause_by_key),
      resume_by_key(application.resume_by_key) {
  instance_ = this;
}

DeepStreamPreview::~DeepStreamPreview() {
  if (instance_ == this)
    instance_ = nullptr;
}

absl::Status DeepStreamPreview::Build(
    const std::vector<std::shared_ptr<HmApp>>& app_contexts,
    bool sources_only,
    bool restarting_after_calibration) {
  if (!ui_preview_window_ids_.empty()) {
    if (!sources_only) {
      preview_routes_.forget_routes();
      ui_preview_channels_.clear();
    }
    if (app_contexts.size() != 1) {
      return absl::InvalidArgumentError("GPU-native UI previews require exactly one active pipeline context");
    }
    HM_RETURN_IF_ERROR(
        select_video_converter_for_element_creation(app_contexts.front()->config, "GPU-native previews"));
    hm::preview::PreviewReferenceGeometry reference;
    HM_ASSIGN_OR_RETURN(
        reference, hm::preview::ReadPreviewReferenceGeometry(app_contexts.front()->configurator().config()));
    hm::preview::DesktopResolution preview_resolution;
    HM_ASSIGN_OR_RETURN(
        preview_resolution,
        hm::preview::ReadDesktopResolution(
            app_contexts.front()->configurator().config(),
            low_gpu_memory_profile(app_contexts.front()->configurator().config())));
    const gboolean realtime = render_playback_realtime();
    const hm::pipeline_internal::PreviewOverlaySelection overlay_selection = preview_overlay_state_.selection();
    const std::string game_id = game_id_ && *game_id_ ? *game_id_ : "";
    const std::string rink_mask_file =
        (hm::Configurator::get_game_dir(game_id) / "_hockeymon/rink_mask_0.png").string();

    std::shared_ptr<const hm::stitching::PlaybackRinkMap> rink_map;
    if (!sources_only) {
      rink_map_preview_active_ = false;
      if (rink_map_preview_requested_) {
        const char* run = g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP_RUN");
        auto prepared = hm::stitching::LoadPlaybackRinkMap(
            hm::Configurator::get_game_dir(game_id), [this] { return g_atomic_int_get(&cintr_) != 0; });
        if (prepared.ok()) {
          rink_map = std::move(*prepared);
          rink_map_preview_active_ = true;
          g_print("HSTREAM_RINK_MAP status=ready teams=unknown run=%s\n", run ? run : "0");
        } else {
          g_printerr(
              "HSTREAM_RINK_MAP status=unavailable run=%s message=%s\n",
              run ? run : "0",
              prepared.status().ToString().c_str());
        }
      }
    }

    auto configure_overlays = [&](GstElement* sink, const hm::player_analytics::Config& analytics) {
      g_object_set(G_OBJECT(sink), "rink-mask-file", rink_mask_file.c_str(), nullptr);
      // A rebuilt graph keeps the operator's live selection rather than
      // reverting to the choice the run launched with.
      hm::gpu_preview::configure_player_analytics(
          sink,
          player_drawing_layers_ ? *player_drawing_layers_ : analytics.drawing_layers(),
          analytics.pose.confidence_threshold);
      const char* size = g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE");
      const char* position = g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION");
      hm::gpu_preview::configure_rink_mini_map(
          sink,
          rink_map,
          hm::draw_display::RinkMiniMapPreferences(size ? size : "", position ? position : "", analytics.home_is_dark));
    };

    struct PreviewProbeState {
      GstElement* sink{nullptr};
      bool realtime{false};
      bool calibration_sample{false};
      GstClockTime last_pts{GST_CLOCK_TIME_NONE};
      std::chrono::steady_clock::time_point last_emission;
      bool have_last_emission{false};
    };
    auto preview_probe = +[](GstPad*, GstPadProbeInfo* info, gpointer user_data) noexcept -> GstPadProbeReturn {
      try {
        auto* state = static_cast<PreviewProbeState*>(user_data);
        if (!state || !info)
          return GST_PAD_PROBE_DROP;
        if ((GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) != 0) {
          GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
          if (event && GST_EVENT_TYPE(event) == GST_EVENT_CAPS) {
            GstCaps* caps = nullptr;
            gst_event_parse_caps(event, &caps);
            const GstStructure* structure = caps && gst_caps_get_size(caps) ? gst_caps_get_structure(caps, 0) : nullptr;
            gint width = 0;
            gint height = 0;
            if (structure && gst_structure_get_int(structure, "width", &width) &&
                gst_structure_get_int(structure, "height", &height) && width > 0 && height > 0) {
              hm::gpu_preview::set_source_geometry(state->sink, width, height);
            }
          }
        }
        if (state->calibration_sample && (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) != 0)
          return GST_PAD_PROBE_DROP;
        if (!state->realtime && (GST_PAD_PROBE_INFO_TYPE(info) & GST_PAD_PROBE_TYPE_BUFFER) != 0) {
          const auto now = std::chrono::steady_clock::now();
          constexpr auto kMinimumWallPeriod = std::chrono::nanoseconds(GST_SECOND / 30);
          if (state->have_last_emission && now - state->last_emission < kMinimumWallPeriod)
            return GST_PAD_PROBE_DROP;
          GstBuffer* buffer = GST_PAD_PROBE_INFO_BUFFER(info);
          const GstClockTime pts = buffer ? GST_BUFFER_PTS(buffer) : GST_CLOCK_TIME_NONE;
          constexpr GstClockTime kMinimumPreviewPeriod = GST_SECOND / 30;
          if (GST_CLOCK_TIME_IS_VALID(pts) && GST_CLOCK_TIME_IS_VALID(state->last_pts) && pts >= state->last_pts &&
              pts - state->last_pts < kMinimumPreviewPeriod) {
            return GST_PAD_PROBE_DROP;
          }
          if (GST_CLOCK_TIME_IS_VALID(pts))
            state->last_pts = pts;
          state->last_emission = now;
          state->have_last_emission = true;
        }
        return GST_PAD_PROBE_OK;
      } catch (const std::exception& error) {
        g_printerr("HSTREAM_PREVIEW_CALLBACK_EXCEPTION callback=rate-limit-probe message=%s\n", error.what());
      } catch (...) {
        g_printerr("HSTREAM_PREVIEW_CALLBACK_EXCEPTION callback=rate-limit-probe message=unknown exception\n");
      }
      return GST_PAD_PROBE_DROP;
    };

    auto configure_path = [&](GstElement* queue,
                              GstElement* ingress_isolation,
                              GstElement* isolation,
                              GstElement* converter,
                              GstElement* caps_filter,
                              GstElement* sink,
                              const std::string& channel,
                              guint64 window_id,
                              guint gpu_id) -> bool {
      if (!queue || !ingress_isolation || !isolation || !converter || !caps_filter || !sink)
        return false;
      hm::preview::MarkDesktopQueue(queue);
      hm::gpu_preview::set_overlay_reference_geometry(sink, reference.program_width, reference.program_height);
      const auto paced = hm::gst::PacedPlayback::Find(app_contexts.front()->pipeline.pipeline);
      const guint pool_frames = paced ? paced->settings().preview_frames : 1;
      // Every channel's queue holds the pacer's count, one where the run has no pacer: scaled pictures,
      // or for a camera, whose queue stands before scaling, decoded camera frames. A camera's branch
      // holds its decoder back, so its queue sets how far ahead of the picture being drawn the cameras
      // are paired. The source lets audio out only up to the newest pair, and a picture gets its time
      // once the audio through its end is in. With AAC packets of 1,024 samples at 48 kHz, for 21.8 %
      // of the pictures of a 59.94 recording that packet reaches past the next picture and needs the
      // pair two ahead. Behind a queue of one that pair formed when the picture before was drawn, and the
      // picture followed it by the device's lead, not a frame time: 0.94 of the rate at a lead of 20.8 ms.
      g_object_set(
          G_OBJECT(queue),
          "leaky",
          realtime ? 0 : 2,
          "max-size-buffers",
          pool_frames,
          "max-size-bytes",
          0,
          "max-size-time",
          static_cast<guint64>(0),
          nullptr);
      const bool initially_active = channel == preview_routes_.selected_channel();
      g_object_set(
          G_OBJECT(ingress_isolation),
          "channel",
          channel.c_str(),
          "generation",
          static_cast<guint64>(preview_routes_.operation_generation()),
          "active",
          initially_active ? TRUE : FALSE,
          nullptr);
      g_object_set(
          G_OBJECT(isolation),
          "channel",
          channel.c_str(),
          "generation",
          static_cast<guint64>(preview_routes_.operation_generation()),
          "active",
          initially_active ? TRUE : FALSE,
          nullptr);
      hm::gpu_preview::set_isolation_failure_peer(isolation, ingress_isolation);
      g_object_set(
          G_OBJECT(converter),
          "gpu-id",
          gpu_id,
          "compute-hw",
          1,
          "nvbuf-memory-type",
          NVBUF_MEM_CUDA_DEVICE,
          "output-buffers",
          pool_frames,
          nullptr);
      if (!hm::preview::ConfigureNativePreviewResolution(converter, caps_filter, preview_resolution, pool_frames))
        return false;
      g_object_set(
          G_OBJECT(sink),
          "window-id",
          window_id,
          "gpu-id",
          gpu_id,
          "channel",
          channel.c_str(),
          "generation",
          static_cast<guint64>(preview_routes_.operation_generation()),
          "sync",
          realtime,
          "max-lateness",
          gint64{-1},
          "async",
          FALSE,
          "qos",
          FALSE,
          "enable-last-sample",
          FALSE,
          nullptr);
      if (paced && !paced->AttachVideoSink(sink, pool_frames))
        return false;
      // Unrestricted processing bounds preview work to 30 fps. Paced playback
      // retains every frame and uses its timestamp, including 50/60 fps video.
      GstPad* probe_pad = gst_element_get_static_pad(ingress_isolation, "src");
      if (!probe_pad)
        return false;
      // The retiring graph's reference sample must not claim the playback
      // window. A zero-time unrestricted solve can continue on the same graph.
      const bool calibration_sample = channel == "stitched" && restarting_after_calibration;
      auto* probe_state =
          new PreviewProbeState{GST_ELEMENT(gst_object_ref(sink)), realtime != FALSE, calibration_sample};
      gst_pad_add_probe(
          probe_pad,
          static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM),
          preview_probe,
          probe_state,
          +[](gpointer data) noexcept {
            auto* state = static_cast<PreviewProbeState*>(data);
            if (state && state->sink)
              gst_object_unref(state->sink);
            delete state;
          });
      gst_object_unref(probe_pad);
      return true;
    };
    auto register_path =
        [&](GstElement* ingress_isolation, GstElement* isolation, GstElement* sink, const std::string& channel) {
          if (!preview_routes_.register_route(
                  channel,
                  {
                      [ingress_isolation](bool active, std::uint64_t generation) {
                        hm::gpu_preview::set_isolation_active(ingress_isolation, active, generation);
                      },
                      [isolation](bool active, std::uint64_t generation) {
                        hm::gpu_preview::set_isolation_active(isolation, active, generation);
                      },
                      [ingress_isolation, isolation] {
                        return hm::gpu_preview::isolation_active(ingress_isolation) &&
                            hm::gpu_preview::isolation_active(isolation);
                      },
                      [sink](std::uint64_t generation) { hm::gpu_preview::set_renderer_generation(sink, generation); },
                      [ingress_isolation, isolation, sink](std::uint64_t generation) {
                        hm::gpu_preview::set_renderer_generation(sink, generation);
                        hm::gpu_preview::set_isolation_generation(ingress_isolation, generation);
                        hm::gpu_preview::set_isolation_generation(isolation, generation);
                        return hm::gpu_preview::isolation_active(ingress_isolation) &&
                            hm::gpu_preview::isolation_active(isolation);
                      },
                      [sink](std::uint64_t generation) { return hm::gpu_preview::quiesce(sink, generation); },
                  }))
            return false;
          ui_preview_channels_[channel] = UiPreviewChannel{ingress_isolation, isolation, sink};
          return true;
        };

    const auto& app_context = app_contexts.front();
    NvDsSinkBin& output = app_context->pipeline.instance_bins[0].sink_bin;
    const auto program_target = ui_preview_window_ids_.find("program");
    if (!sources_only && program_target != ui_preview_window_ids_.end()) {
      GstElement* queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "program_gpu_preview_queue");
      GstElement* ingress = gst_element_factory_make("hmpreviewisolation", "program_gpu_preview_ingress_isolation");
      GstElement* drain = gst_element_factory_make("hmpreviewisolation", "program_gpu_preview_isolation");
      GstElement* converter = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "program_gpu_preview_converter");
      GstElement* caps = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "program_gpu_preview_caps");
      GstElement* sink = gst_element_factory_make("hmgpupreviewsink", "program_gpu_preview_sink");
      std::string error;
      auto attachment = hm::preview::RouteAttachment::Create(
          {hm::preview::RouteTap::Kind::kExistingTee, output.bin, output.tee},
          {ingress, converter, caps, queue, drain, sink},
          nullptr,
          &error);
      if (!attachment ||
          !configure_path(
              queue,
              ingress,
              drain,
              converter,
              caps,
              sink,
              "program",
              program_target->second,
              app_context->config.hmsticher_config.gpu_id) ||
          !attachment->Commit([&] { return register_path(ingress, drain, sink, "program"); }))
        return absl::InternalError("Could not attach the GPU-native Program preview: " + error);
      configure_overlays(sink, app_context->config.player_analytics_config.analytics);
    }

    const auto stitched_target = ui_preview_window_ids_.find("stitched");
    HmStitcherBin& stitcher = app_context->pipeline.hmstitcher_bin;
    GstElement* tracked_preview_source = hm::gst::SelectTrackedPreviewSource(
        app_context->pipeline.dsplaytracker_bin.bin,
        app_context->pipeline.common_elements.player_analytics,
        app_context->pipeline.common_elements.tracker_bin.bin);
    if (!sources_only && stitched_target != ui_preview_window_ids_.end()) {
      const bool tracked = tracked_preview_source != nullptr;
      const std::string prefix = tracked ? "stitched_gpu_preview_" : "hmstitcher_preview_";
      GstElement* queue = gst_element_factory_make(NVDS_ELEM_QUEUE, (prefix + "queue").c_str());
      GstElement* ingress = gst_element_factory_make("hmpreviewisolation", (prefix + "ingress_isolation").c_str());
      GstElement* drain = gst_element_factory_make("hmpreviewisolation", (prefix + "isolation").c_str());
      GstElement* converter = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, (prefix + "converter").c_str());
      GstElement* caps = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, (prefix + "caps").c_str());
      GstElement* sink = gst_element_factory_make("hmgpupreviewsink", (prefix + "sink").c_str());
      hm::preview::RouteTap tap{hm::preview::RouteTap::Kind::kExistingTee, stitcher.bin, stitcher.output_tee};
      if (tracked)
        tap = {
            hm::preview::RouteTap::Kind::kAfterElement,
            app_context->pipeline.pipeline,
            tracked_preview_source,
            nullptr,
            nullptr,
            "stitched_tracking_gpu_preview_tee"};
      std::string error;
      auto attachment =
          hm::preview::RouteAttachment::Create(tap, {ingress, converter, caps, queue, drain, sink}, nullptr, &error);
      if (!attachment ||
          !configure_path(
              queue,
              ingress,
              drain,
              converter,
              caps,
              sink,
              "stitched",
              stitched_target->second,
              app_context->config.hmsticher_config.gpu_id) ||
          !attachment->Commit([&] { return register_path(ingress, drain, sink, "stitched"); }))
        return absl::InternalError("Could not attach the GPU-native Stitched preview: " + error);
      if (!tracked) {
        stitcher.preview_queue = queue;
        stitcher.preview_ingress_isolation = ingress;
        stitcher.preview_isolation = drain;
        stitcher.preview_converter = converter;
        stitcher.preview_caps_filter = caps;
        stitcher.preview_sink = sink;
      }
      configure_overlays(sink, app_context->config.player_analytics_config.analytics);
    }

    NvDsSrcParentBin& sources = app_context->pipeline.multi_src_bin;
    for (guint source_index = 0; source_index < sources.num_bins; ++source_index) {
      const std::string channel = "source" + std::to_string(source_index);
      const auto target = ui_preview_window_ids_.find(channel);
      if (target == ui_preview_window_ids_.end())
        continue;
      NvDsSrcBin& source = sources.sub_bins[source_index];
      GstElement* ingress =
          gst_element_factory_make("hmpreviewisolation", (channel + "_gpu_preview_ingress_isolation").c_str());
      GstElement* drain = gst_element_factory_make("hmpreviewisolation", (channel + "_gpu_preview_isolation").c_str());
      GstElement* converter =
          gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, (channel + "_gpu_preview_converter").c_str());
      GstElement* caps = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, (channel + "_gpu_preview_caps").c_str());
      GstElement* sink = gst_element_factory_make("hmgpupreviewsink", (channel + "_gpu_preview_sink").c_str());
      std::string error;
      auto attachment = hm::preview::RouteAttachment::Create(
          {hm::preview::RouteTap::Kind::kReplaceDrain, source.bin, source.tee, source.fakesink_queue, source.fakesink},
          {ingress, source.fakesink_queue, drain, converter, caps, sink},
          nullptr,
          &error);
      const NvDsSourceConfig& source_config = app_context->config.multi_source_config[source_index];
      if (!attachment ||
          !configure_path(
              source.fakesink_queue,
              ingress,
              drain,
              converter,
              caps,
              sink,
              channel,
              target->second,
              source_config.gpu_id) ||
          !attachment->Commit([&] { return register_path(ingress, drain, sink, channel); }))
        return absl::InternalError("Could not attach the GPU-native preview for " + channel + ": " + error);
      source.fakesink = sink;
    }

    for (const auto& [channel, window_id] : ui_preview_window_ids_) {
      if (channel.rfind("source", 0) == 0 && !ui_preview_channels_.count(channel)) {
        emit_preview_protocol(
            "HSTREAM_PREVIEW channel=%s status=unavailable generation=%" G_GUINT64_FORMAT
            " message=no active camera source for XID %" G_GUINT64_FORMAT "\n",
            channel.c_str(),
            preview_routes_.operation_generation(),
            window_id);
      }
    }
    preview_routes_.reconcile_selection();
    const bool has_overlay_sink =
        std::any_of(ui_preview_channels_.begin(), ui_preview_channels_.end(), [](const auto& channel) {
          return hm::pipeline_internal::preview_overlay_channel_supports_diagnostics(channel.first);
        });
    if (has_overlay_sink && !apply_preview_overlay_state(overlay_selection, true))
      return absl::InternalError("Could not apply the initial GPU preview overlay state");
    if (!has_overlay_sink)
      update_preview_overlay_producers();
    emit_preview_protocol(
        "HSTREAM_PREVIEW_MEMORY per-route-budget-bytes=%" G_GUINT64_FORMAT " routes=%zu\n",
        static_cast<guint64>(preview_resolution.max_gpu_bytes),
        ui_preview_channels_.size());
    return absl::OkStatus();
  }

  if (source_render_window_ids_.empty()) {
    return absl::OkStatus();
  }
  // Legacy, explicitly requested CLI compatibility path. hstream-ui never
  // selects this system-memory renderer; its steady-state previews use the
  // GPU-native branches above. Keep this isolated for older diagnostic tools.
  if (app_contexts.size() != 1) {
    return absl::InvalidArgumentError("--source-render-window-ids requires exactly one active pipeline context");
  }

  const auto& app_context = app_contexts.front();
  hm::preview::PreviewReferenceGeometry reference;
  HM_ASSIGN_OR_RETURN(reference, hm::preview::ReadPreviewReferenceGeometry(app_context->configurator().config()));
  const gint kProgramPreviewWidth = reference.program_width;
  const gint kProgramPreviewHeight = reference.program_height;
  HM_RETURN_IF_ERROR(select_video_converter_for_element_creation(app_context->config, "source previews"));
  NvDsSinkBin& output = app_context->pipeline.instance_bins[0].sink_bin;
  GstElement* program_queue = gst_element_factory_make(NVDS_ELEM_QUEUE, "program_preview_queue");
  GstElement* program_converter = gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, "program_preview_converter");
  GstElement* program_caps_filter = gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "program_preview_caps");
  GstElement* program_system_converter = gst_element_factory_make("videoconvert", "program_preview_system_converter");
  GstElement* program_system_caps_filter =
      gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, "program_preview_system_caps");
  GstElement* program_sink = gst_element_factory_make(NVDS_ELEM_SINK_FAKESINK, "program_preview_sink");
  if (!output.bin || !output.tee || !program_queue || !program_converter || !program_caps_filter ||
      !program_system_converter || !program_system_caps_filter || !program_sink) {
    for (GstElement* element : {
             program_queue,
             program_converter,
             program_caps_filter,
             program_system_converter,
             program_system_caps_filter,
             program_sink,
         }) {
      if (element)
        gst_object_unref(element);
    }
    return absl::InternalError("Could not create retained Program preview branch");
  }
  g_object_set(
      G_OBJECT(program_queue),
      "leaky",
      2,
      "max-size-buffers",
      1,
      "max-size-bytes",
      0,
      "max-size-time",
      static_cast<guint64>(0),
      nullptr);
  g_object_set(
      G_OBJECT(program_converter),
      "gpu-id",
      app_context->config.hmsticher_config.gpu_id,
      "nvbuf-memory-type",
      1,
      nullptr);
  GstCaps* program_caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "NV12",
      "width",
      G_TYPE_INT,
      kProgramPreviewWidth,
      "height",
      G_TYPE_INT,
      kProgramPreviewHeight,
      nullptr);
  g_object_set(G_OBJECT(program_caps_filter), "caps", program_caps, nullptr);
  gst_caps_unref(program_caps);
  GstCaps* program_system_caps = gst_caps_new_simple(
      "video/x-raw",
      "format",
      G_TYPE_STRING,
      "BGRx",
      "width",
      G_TYPE_INT,
      kProgramPreviewWidth,
      "height",
      G_TYPE_INT,
      kProgramPreviewHeight,
      nullptr);
  g_object_set(G_OBJECT(program_system_caps_filter), "caps", program_system_caps, nullptr);
  gst_caps_unref(program_system_caps);
  g_object_set(G_OBJECT(program_sink), "sync", FALSE, "async", FALSE, "enable-last-sample", TRUE, nullptr);
  gst_bin_add_many(
      GST_BIN(output.bin),
      program_queue,
      program_converter,
      program_caps_filter,
      program_system_converter,
      program_system_caps_filter,
      program_sink,
      nullptr);
  if (!link_element_to_tee_src_pad(output.tee, program_queue) ||
      !gst_element_link_many(
          program_queue,
          program_converter,
          program_caps_filter,
          program_system_converter,
          program_system_caps_filter,
          program_sink,
          nullptr)) {
    return absl::InternalError("Could not link retained Program preview branch");
  }

  const gint kCameraPreviewWidth = reference.source_width;
  const gint kCameraPreviewHeight = reference.source_height;
  for (const auto& app_context : app_contexts) {
    NvDsSrcParentBin& sources = app_context->pipeline.multi_src_bin;
    const guint preview_count = std::min<guint>(sources.num_bins, static_cast<guint>(source_render_window_ids_.size()));
    for (guint source_index = 0; source_index < preview_count; ++source_index) {
      NvDsSrcBin& source = sources.sub_bins[source_index];
      if (!source.bin || !source.fakesink_queue || !source.fakesink) {
        return absl::FailedPreconditionError(
            TO_STRING("Source " << source_index << " does not expose a preview tee branch"));
      }

      gst_element_unlink(source.fakesink_queue, source.fakesink);
      if (!gst_bin_remove(GST_BIN(source.bin), source.fakesink)) {
        return absl::InternalError(TO_STRING("Could not replace source " << source_index << " fake sink"));
      }
      source.fakesink = nullptr;

      const std::string suffix = std::to_string(source_index);
      GstElement* converter =
          gst_element_factory_make(NVDS_ELEM_VIDEO_CONV, ("source_preview_converter_" + suffix).c_str());
      GstElement* caps_filter =
          gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, ("source_preview_caps_" + suffix).c_str());
      GstElement* system_converter =
          gst_element_factory_make("videoconvert", ("source_preview_system_converter_" + suffix).c_str());
      GstElement* system_caps_filter =
          gst_element_factory_make(NVDS_ELEM_CAPS_FILTER, ("source_preview_system_caps_" + suffix).c_str());
      GstElement* sink = gst_element_factory_make("ximagesink", ("source_preview_sink_" + suffix).c_str());
      if (!converter || !caps_filter || !system_converter || !system_caps_filter || !sink ||
          !GST_IS_VIDEO_OVERLAY(sink)) {
        if (converter)
          gst_object_unref(converter);
        if (caps_filter)
          gst_object_unref(caps_filter);
        if (system_converter)
          gst_object_unref(system_converter);
        if (system_caps_filter)
          gst_object_unref(system_caps_filter);
        if (sink)
          gst_object_unref(sink);
        return absl::InternalError(TO_STRING("Could not create embedded preview for source " << source_index));
      }

      const NvDsSourceConfig& source_config = app_context->config.multi_source_config[source_index];
      g_object_set(G_OBJECT(converter), "gpu-id", source_config.gpu_id, "nvbuf-memory-type", 1, nullptr);
#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)
      // Match the established URI source converter workaround on Jetson.
      g_object_set(G_OBJECT(converter), "copy-hw", 2, nullptr);
#endif

      GstCaps* caps = gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "NV12",
          "width",
          G_TYPE_INT,
          kCameraPreviewWidth,
          "height",
          G_TYPE_INT,
          kCameraPreviewHeight,
          nullptr);
      g_object_set(G_OBJECT(caps_filter), "caps", caps, nullptr);
      gst_caps_unref(caps);
      GstCaps* system_caps = gst_caps_new_simple(
          "video/x-raw",
          "format",
          G_TYPE_STRING,
          "BGRx",
          "width",
          G_TYPE_INT,
          kCameraPreviewWidth,
          "height",
          G_TYPE_INT,
          kCameraPreviewHeight,
          nullptr);
      g_object_set(G_OBJECT(system_caps_filter), "caps", system_caps, nullptr);
      gst_caps_unref(system_caps);
      g_object_set(
          G_OBJECT(source.fakesink_queue),
          "leaky",
          2,
          "max-size-buffers",
          1,
          "max-size-bytes",
          0,
          "max-size-time",
          static_cast<guint64>(0),
          nullptr);
      g_object_set(G_OBJECT(sink), "sync", FALSE, "async", FALSE, "enable-last-sample", TRUE, nullptr);

      gst_bin_add_many(
          GST_BIN(source.bin), converter, caps_filter, system_converter, system_caps_filter, sink, nullptr);
      if (!gst_element_link_many(
              source.fakesink_queue, converter, caps_filter, system_converter, system_caps_filter, sink, nullptr)) {
        return absl::InternalError(TO_STRING("Could not link embedded preview for source " << source_index));
      }
      gst_video_overlay_set_window_handle(
          GST_VIDEO_OVERLAY(sink), static_cast<guintptr>(source_render_window_ids_[source_index]));
      source.fakesink = sink;
      g_print(
          "Using external source %u render window id: %" G_GUINT64_FORMAT "\n",
          source_index,
          source_render_window_ids_[source_index]);
    }
  }
  return absl::OkStatus();
}

GstElement* DeepStreamPreview::CaptureProgramSink(
    const std::vector<std::shared_ptr<HmApp>>& contexts,
    bool& release_sink) {
  GstElement* sink = nullptr;
  for (const auto& app_context : contexts) {
    if (!app_context)
      continue;
    NvDsSinkBin& output = app_context->pipeline.instance_bins[0].sink_bin;
    if (output.bin) {
      sink = gst_bin_get_by_name(GST_BIN(output.bin), "program_preview_sink");
      release_sink = sink != nullptr;
    }
    if (sink)
      break;
    for (guint sink_index = 0; sink_index < app_context->config.num_sink_sub_bins; ++sink_index) {
      GstElement* candidate = app_context->pipeline.instance_bins[0].sink_bin.sub_bins[sink_index].sink;
      if (GST_IS_VIDEO_OVERLAY(candidate) && !manages_its_own_window(candidate)) {
        sink = candidate;
        break;
      }
    }
    if (sink)
      break;
  }
  return sink;
}

GstElement* DeepStreamPreview::CaptureSourceSink(
    const std::vector<std::shared_ptr<HmApp>>& contexts,
    guint64 source_index) {
  GstElement* sink = nullptr;
  for (const auto& app_context : contexts) {
    if (!app_context || source_index >= app_context->pipeline.multi_src_bin.num_bins)
      continue;
    sink = app_context->pipeline.multi_src_bin.sub_bins[source_index].fakesink;
    if (sink)
      break;
  }
  return sink;
}

size_t DeepStreamPreview::GiveRenderSinksWindow(
    const std::vector<std::shared_ptr<HmApp>>& app_contexts,
    guint64 window_id) {
  size_t updated_sinks = 0;
  for (const auto& app_context : app_contexts) {
    if (!app_context)
      continue;
    for (guint sink_index = 0; sink_index < app_context->config.num_sink_sub_bins; ++sink_index) {
      GstElement* sink = app_context->pipeline.instance_bins[0].sink_bin.sub_bins[sink_index].sink;
      if (!GST_IS_VIDEO_OVERLAY(sink) || manages_its_own_window(sink))
        continue;
      gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(sink), static_cast<guintptr>(window_id));
      gst_video_overlay_expose(GST_VIDEO_OVERLAY(sink));
      report_last_render_sample(sink);
      ++updated_sinks;
    }
  }
  return updated_sinks;
}

absl::Status DeepStreamPreview::createMainLoop(const std::vector<std::shared_ptr<HmApp>>& app_contexts) {
  bool has_video_overlay_sink = false;
  for (const auto& app_ctx : app_contexts) {
    for (guint j = 0; j < app_ctx->config.num_sink_sub_bins; j++) {
      GstElement* sink = app_ctx->pipeline.instance_bins[0].sink_bin.sub_bins[j].sink;
      if (GST_IS_VIDEO_OVERLAY(sink) && !manages_its_own_window(sink)) {
        has_video_overlay_sink = true;
        break;
      }
    }
    if (has_video_overlay_sink) {
      break;
    }
  }

  if (has_video_overlay_sink) {
    display_ = XOpenDisplay(nullptr);
    if (!display_) {
      NVGSTDS_ERR_MSG_V("Could not open X Display");
      return absl::InternalError("Could not open X Display");
    }
  }
  return absl::OkStatus();
}

absl::Status DeepStreamPreview::OpenWindows(const std::vector<std::shared_ptr<HmApp>>& app_contexts) {
  return createMainLoop(app_contexts);
}

void DeepStreamPreview::MakeWindows(
    const std::vector<std::shared_ptr<HmApp>>& app_contexts,
    guint i,
    std::map<int, guintptr>& windows,
    const std::shared_ptr<std::set<guintptr>>& owned_windows) {
  for (guint j = 0; j < app_contexts[i]->config.num_sink_sub_bins; j++) {
    GstElement* sink = app_contexts[i]->pipeline.instance_bins[0].sink_bin.sub_bins[j].sink;
    if (!GST_IS_VIDEO_OVERLAY(sink) || manages_its_own_window(sink))
      continue;

    guint width = 0, height = 0;
    XSizeHints hints = {0};
    if (app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.width)
      width = app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.width;
    else
      width = app_contexts[i]->config.tiled_display_config.width;
    if (app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.height)
      height = app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.height;
    else
      height = app_contexts[i]->config.tiled_display_config.height;
    width = (width) ? width : DEFAULT_X_WINDOW_WIDTH;
    height = (height) ? height : DEFAULT_X_WINDOW_HEIGHT;

    hints.flags = PPosition | PSize;
    hints.x = app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.offset_x;
    hints.y = app_contexts[i]->config.sink_bin_sub_bin_config[j].render_config.offset_y;
    hints.width = width;
    hints.height = height;

    assert(!windows.count(i));
    const bool use_external_window = render_window_id_ > 0 && i == 0;
    if (use_external_window) {
      windows[i] = static_cast<Window>(render_window_id_);
      g_print("Using external render window id: %" G_GINT64_FORMAT "\n", render_window_id_);
    } else {
      windows[i] = XCreateSimpleWindow(
          display_,
          RootWindow(display_, DefaultScreen(display_)),
          hints.x,
          hints.y,
          width,
          height,
          2,
          0x00000000,
          0x00000000);
      owned_windows->insert(windows[i]);

      XSetNormalHints(display_, windows[i], &hints);

      gchar* title = (app_contexts.size() > 1) ? g_strdup_printf(APP_TITLE "-%d", i) : g_strdup(APP_TITLE);
      XTextProperty xproperty;
      if (XStringListToTextProperty((char**)&title, 1, &xproperty) != 0) {
        XSetWMName(display_, windows[i], &xproperty);
        XFree(xproperty.value);
      }

      XSetWindowAttributes attr = {0};
      if ((app_contexts[i]->config.tiled_display_config.enable &&
           app_contexts[i]->config.tiled_display_config.rows * app_contexts[i]->config.tiled_display_config.columns ==
               1) ||
          (app_contexts[i]->config.tiled_display_config.enable == 0))
        attr.event_mask = KeyPress;
      else if (app_contexts[i]->config.tiled_display_config.enable)
        attr.event_mask = ButtonPress | KeyRelease;
      XChangeWindowAttributes(display_, windows[i], CWEventMask, &attr);

      Atom wmDeleteMessage = XInternAtom(display_, "WM_DELETE_WINDOW", False);
      if (wmDeleteMessage != None)
        XSetWMProtocols(display_, windows[i], &wmDeleteMessage, 1);

      XMapRaised(display_, windows[i]);
      XSync(display_, 1);
    }
    gst_video_overlay_set_window_handle(GST_VIDEO_OVERLAY(sink), (gulong)windows[i]);
    gst_video_overlay_expose(GST_VIDEO_OVERLAY(sink));

    if (!use_external_window && !x_event_thread_)
      x_event_thread_ = g_thread_new("nvds-window-event-thread", nvds_x_event_thread_static, nullptr);
  }
}

void DeepStreamPreview::EndWindows(long stage, const std::shared_ptr<std::set<guintptr>>& owned_windows) {
  const auto stage_windows = stage_windows_.find(stage);
  if (stage_windows != stage_windows_.end()) {
    for (auto& [index, window] : stage_windows->second) {
      (void)index;
      if (window && owned_windows->count(window)) {
        absl::MutexLock lk(&disp_lock_);
        if (display_) {
          XFlush(display_);
          XDestroyWindow(display_, window);
        }
      }
      window = 0;
    }
  }
  if (x_event_thread_ && x_event_thread_->joinable) {
    g_thread_join(x_event_thread_);
    x_event_thread_ = nullptr;
  }
  absl::MutexLock lk(&disp_lock_);
  if (display_) {
    XCloseDisplay(display_);
    display_ = nullptr;
  }
}

int DeepStreamPreview::get_source_id_from_coordinates(float x_rel, float y_rel, AppCtx* app_ctx) {
  int tile_num_rows = app_ctx->config.tiled_display_config.rows;
  int tile_num_columns = app_ctx->config.tiled_display_config.columns;
  int source_id = static_cast<int>(x_rel * tile_num_columns);
  source_id += (static_cast<int>(y_rel * tile_num_rows)) * tile_num_columns;
  if (source_id >= (gint)app_ctx->config.num_source_sub_bins)
    source_id = -1;
  return source_id;
}

gpointer DeepStreamPreview::nvds_x_event_thread_static(gpointer data) {
  if (instance_)
    return instance_->nvds_x_event_thread();
  return nullptr;
}

gpointer DeepStreamPreview::nvds_x_event_thread() {
  Atom exitEventLoopAtom = XInternAtom(display_, "HM_EXIT_EVENT_LOOP", False);
  disp_lock_.Lock();
  while (display_ && !quit_) {
    XEvent e;
    guint index;
    memset(&e, 0, sizeof(XEvent));
    while (!quit_ && display_ && XPending(display_)) {
      XNextEvent(display_, &e);
      if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
        continue;
      }
      std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
      if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
        continue;
      }
      auto& app_ctx = stage_app_contexts_.at(current_stage_);
      switch (e.type) {
        case ButtonPress: {
          XWindowAttributes win_attr;
          XButtonEvent ev = e.xbutton;
          gint source_id = -1;
          GstElement* tiler = nullptr;
          memset(&win_attr, 0, sizeof(XWindowAttributes));
          XGetWindowAttributes(display_, ev.window, &win_attr);
          for (index = 0; index < app_ctx.size(); index++)
            if (ev.window == stage_windows_.at(current_stage_)[index])
              break;
          tiler =
              (index < app_ctx.size() && app_ctx[index]) ? app_ctx[index]->pipeline.tiled_display_bin.tiler : nullptr;
          if (ev.button == Button1 && source_id == -1 && (index < app_ctx.size())) {
            if (app_ctx[index])
              source_id = get_source_id_from_coordinates(
                  ev.x * 1.0f / win_attr.width, ev.y * 1.0f / win_attr.height, app_ctx[index].get());
            else
              source_id = -1;
            if (source_id > -1 && tiler) {
              g_object_set(G_OBJECT(tiler), "show-source", source_id, nullptr);
              app_ctx[index]->active_source_index = source_id;
              app_ctx[index]->show_bbox_text = TRUE;
            }
          } else if (ev.button == Button3) {
            if (tiler)
              g_object_set(G_OBJECT(tiler), "show-source", -1, nullptr);
            if (app_ctx[index])
              app_ctx[index]->active_source_index = -1;
          }
        } break;
        case KeyRelease:
        case KeyPress: {
          KeySym p, r, q;
          p = XKeysymToKeycode(display_, XK_P);
          r = XKeysymToKeycode(display_, XK_R);
          q = XKeysymToKeycode(display_, XK_Q);
          // P and R are the application's pause and resume by a key: it pauses and resumes the stage's
          // pipelines and notes the operator's pause, as for the keys of its input.
          if (e.xkey.keycode == p) {
            if (runtime_seek_blocks_pause_.load(std::memory_order_acquire))
              break;
            pause_by_key();
            break;
          }
          if (e.xkey.keycode == r) {
            resume_by_key();
            break;
          }
          if (e.xkey.keycode == q) {
            if (player_frame_scan_)
              player_scan_interrupted_ = TRUE;
            quit_ = TRUE;
            if (main_loop_)
              g_main_loop_quit(main_loop_);
          }
        } break;
        case ClientMessage: {
          if (e.xclient.message_type == exitEventLoopAtom) {
            quit_ = TRUE;
          }
          Atom wm_delete;
          for (index = 0; index < app_ctx.size(); index++)
            if (e.xclient.window == stage_windows_.at(current_stage_)[index])
              break;
          wm_delete = XInternAtom(display_, "WM_DELETE_WINDOW", 1);
          if (wm_delete != None && wm_delete == (Atom)e.xclient.data.l[0]) {
            if (player_frame_scan_)
              player_scan_interrupted_ = TRUE;
            quit_ = TRUE;
            if (main_loop_)
              g_main_loop_quit(main_loop_);
          }
        } break;
      }
    }
    disp_lock_.Unlock();
    g_usleep(G_USEC_PER_SEC / 20);
    disp_lock_.Lock();
  }
  disp_lock_.Unlock();
  return nullptr;
}

} // namespace

std::unique_ptr<hm::application::Preview> hm::application::MakePreview(const PreviewApplication& application) {
  return std::make_unique<DeepStreamPreview>(application);
}
