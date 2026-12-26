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

#include "OutputRinkMap.h"
#include "PreviewQueueTask.h"
#include "hstream/src/apps/apps-common/NativePreviewResolution.h"
#include "hstream/src/apps/hstream-cli/benchmark/DecodeBenchmark.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/common/PacedPlayback.h"
#include "hstream/src/libs/common/PacedPlaybackConfig.h"
#include "hstream/src/libs/common/ProcessDiagnostics.h"
#include "hstream/src/libs/common/RuntimeConsole.h"
#include "hstream/src/libs/common/StepTiming.h"
#include "hstream/src/libs/detection/TileInferenceConfig.h"
#include "hstream/src/libs/media/ClipFrames.h"
#include "hstream/src/libs/program/ToneControlCommand.h"
#include "hstream/src/libs/program/ToneControls.h"
#include "hstream/src/libs/publication/Publication.h"
#include "hstream/src/libs/scoreboard/CameraClock.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"
#include "hstream/src/libs/scoreboard/PausedLayoutFrame.h"
#include "hstream/src/libs/stitching/CalibrationReferenceFrames.h"
#include "hstream/src/libs/stitching/RinkMaskFrameTime.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "hstream/src/libs/tracking/CameraSeekState.h"
#include "hstream/src/libs/tracking/LookAheadCamera.h"
/* clang-format off */
#include "src/libs/common/Status.h"
/* clang-format on */

#include "DeepStreamPlayerFrameScan.h"
#include "DetectionBenchmark.h"
#include "InputPoll.h"
#include "PipelineApp.h"
#include "PipelineAssetOptions.h"
#include "PipelineRuntimeEnvironment.h"
#include "PipelineRuntimePaths.h"
#include "PlayerModelCache.h"
#include "PreviewOverlayRuntime.h"
#include "RuntimePropertyAllowlist.h"
#include "RuntimePropertyValueParser.h"
#include "StitchFrameTimePlan.h"
#include "StitchingCalibrationMode.h"
#include "configurator.h"
#include "hstream/src/apps/apps-common/DetectorPreprocessingCheck.h"
#include "hstream/src/apps/apps-common/PipelineStartupError.h"
#include "hstream/src/apps/apps-common/PlayerAnalyticsRouting.h"
#include "hstream/src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.h"
#include "hstream/src/libs/program/PreviewOverlayConfig.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveOutputEpoch.h"
#include "hstream/src/libs/stitching/PlaybackRinkMap.h"

#include <gstreamer-1.0/gst/gstelement.h>
#include "hstream/src/apps/apps-common/deepstream_config.h"
#include "hstream/src/apps/apps-common/deepstream_sources.h"
#include "hstream/src/libs/wireless/StreamControl.h"

#include <cuda_runtime_api.h>
#include <dlfcn.h>
#include <gst-nvevent.h>
#include <gst/audio/gstaudiobasesink.h>
#include <gst/gstbin.h>
#include <gst/video/video.h>
#include <gst/video/videooverlay.h>
#include <json-glib/json-glib.h>
#include <nvbufsurface.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <signal.h>
#include <string.h>
#include <sys/stat.h>
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#include <termios.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <utility>
#include <vector>

#include "TelemetryConfiguration.h"
#include "TensorRtModelCache.h"
#include "hstream/src/apps/apps-common/AsyncInferenceSeekRecovery.h"
#include "hstream/src/apps/apps-common/HmGpuPreview.h"
#include "hstream/src/apps/apps-common/PreviewRouteGraph.h"
#include "hstream/src/apps/apps-common/deepstream_app_version.h"
#include "hstream/src/apps/apps-common/deepstream_common.h"
#include "hstream/src/apps/apps-common/deepstream_sinks.h"
#include "hstream/src/libs/assets/AssetManager.h"
#include "hstream/src/libs/camera/AutoFocus.h"
#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ManagedObject.h"
#include "hstream/src/libs/common/PreviewOverlayMeta.h"
#include "hstream/src/libs/common/Status.h"
#include "hstream/src/libs/common/TempFile.h"
#include "hstream/src/libs/common/TrackColorMeta.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/pipeline_controller/GstPropertyService.h"
#include "hstream/src/libs/playtracker_replay/ReplaySession.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/stitching/CalibrationCompletion.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/ConfigureStitching.h"
#include "hstream/src/libs/stitching/ControlPointMatcher.h"

#include "absl/cleanup/cleanup.h"
#include "absl/strings/str_split.h"
#include "absl/strings/string_view.h"
#include "nvds_version.h"

#include "hstream/src/libs/stitching/CalibrationFailureProtocol.h"

namespace fs = std::filesystem;

//------------------------------------------------------------------------------
// Debug category definition.
GST_DEBUG_CATEGORY(NVDS_APP);

namespace {

volatile sig_atomic_t player_model_preparation_interrupted = 0;

void interrupt_player_model_preparation(int) {
  player_model_preparation_interrupted = 1;
}

// Preparation runs before the normal playback signal handlers are installed.
// Let Stop/Ctrl-C cancel downloads and reap the native builder before returning.
class PlayerModelPreparationSignals {
 public:
  PlayerModelPreparationSignals() {
    player_model_preparation_interrupted = 0;
    struct sigaction action{};
    action.sa_handler = interrupt_player_model_preparation;
    sigemptyset(&action.sa_mask);
    interrupt_installed_ = ::sigaction(SIGINT, &action, &interrupt_) == 0;
    terminate_installed_ = ::sigaction(SIGTERM, &action, &terminate_) == 0;
  }
  ~PlayerModelPreparationSignals() {
    if (interrupt_installed_)
      ::sigaction(SIGINT, &interrupt_, nullptr);
    if (terminate_installed_)
      ::sigaction(SIGTERM, &terminate_, nullptr);
  }

 private:
  struct sigaction interrupt_{}, terminate_{};
  bool interrupt_installed_{false}, terminate_installed_{false};
};

absl::StatusOr<hm::stitching::ControlPointMatcher> selected_stitching_matcher(const YAML::Node& config) {
  // This decides which matcher asset is provisioned, so it must agree with the
  // matcher calibration actually runs. configs/baseline.yaml owns the default;
  // substituting one here would download a graph the run never loads.
  return hm::stitching::resolve_control_point_matcher(config);
}

void emit_preview_protocol(const char* message) {
  g_print("%s", message);
  std::fflush(stdout);
}

template <typename... Args>
void emit_preview_protocol(const char* format, Args... args) {
  g_print(format, args...);
  std::fflush(stdout);
}

fs::path resolve_asset_config_path(const std::string& raw, const fs::path& base) {
  fs::path path;
  const char* home = std::getenv("HOME");
  if (home != nullptr && *home != '\0' && (raw == "$HOME" || raw == "${HOME}" || raw == "~")) {
    path = home;
  } else if (home != nullptr && *home != '\0' && raw.rfind("$HOME/", 0) == 0) {
    path = fs::path(home) / raw.substr(6);
  } else if (home != nullptr && *home != '\0' && raw.rfind("${HOME}/", 0) == 0) {
    path = fs::path(home) / raw.substr(8);
  } else if (home != nullptr && *home != '\0' && raw.rfind("~/", 0) == 0) {
    path = fs::path(home) / raw.substr(2);
  } else {
    path = raw;
  }
  if (!path.is_absolute())
    path = base / path;
  return path.lexically_normal();
}

bool yaml_config_path(const fs::path& path) {
  std::string extension = path.extension().string();
  std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return extension == ".yaml" || extension == ".yml";
}

bool config_section_enabled(const YAML::Node& section) {
  if (!section || !section.IsMap())
    return true;
  const YAML::Node enabled = section["enable"];
  if (!enabled || !enabled.IsScalar())
    return true;
  try {
    return enabled.as<int>() != 0;
  } catch (...) {
    try {
      return enabled.as<bool>();
    } catch (...) {
      return true;
    }
  }
}

absl::Status ensure_effective_inference_assets(const YAML::Node& pipeline, const fs::path& config_directory) {
  if (!pipeline || !pipeline.IsMap())
    return absl::OkStatus();
  std::vector<fs::path> inference_configs;
  std::set<fs::path> seen;
  for (const auto& entry : pipeline) {
    if (!entry.first.IsScalar() || !entry.second.IsMap())
      continue;
    const std::string name = entry.first.as<std::string>();
    if (name.rfind("primary-gie", 0) != 0 && name.rfind("secondary-gie", 0) != 0)
      continue;
    const YAML::Node section = entry.second;
    if (!config_section_enabled(section) || !section["config-file"] || !section["config-file"].IsScalar())
      continue;
    const fs::path config_path = resolve_asset_config_path(section["config-file"].as<std::string>(), config_directory);
    if (!yaml_config_path(config_path) || !seen.insert(config_path).second)
      continue;
    inference_configs.push_back(config_path);
  }
  if (inference_configs.empty())
    return absl::OkStatus();
  return hm::assets::AssetManager::EnsureRequired(inference_configs);
}

// What the detection benchmark was asked to measure: the selected inference
// file, the precision it requests and whether two-tile inference is on.
absl::StatusOr<std::string> selected_benchmark_detector(const YAML::Node& section, const fs::path& config_directory) {
  if (!section || !section.IsMap() || !section["config-file"] || !section["config-file"].IsScalar())
    return absl::InvalidArgumentError("The detection benchmark requires pipeline.primary-gie.config-file");
  const fs::path selected = resolve_asset_config_path(section["config-file"].as<std::string>(), config_directory);
  const auto tiling = hm::detection::ReadTileInferenceSettings(section["tiled-inference"]);
  if (!tiling.ok())
    return tiling.status();
  try {
    const std::string precision =
        hm::pipeline_internal::requested_detector_precision(YAML::LoadFile(selected.string()));
    if (precision.empty())
      return absl::InvalidArgumentError("Cannot tell the detector precision of " + selected.string());
    return "config=" + selected.filename().string() + " precision=" + precision +
        " tiled=" + (tiling->has_value() ? "1" : "0");
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError("Cannot read " + selected.string() + ": " + error.what());
  }
}

// The engine the prepared launch gives nvinfer for that detector.
absl::StatusOr<std::string> prepared_benchmark_engine(const YAML::Node& section, const fs::path& config_directory) {
  try {
    const fs::path runtime = resolve_asset_config_path(section["config-file"].as<std::string>(), config_directory);
    const std::string engine =
        hm::pipeline_internal::prepared_detector_engine(section, YAML::LoadFile(runtime.string()));
    if (engine.empty())
      return absl::FailedPreconditionError("The prepared detector names no engine: " + runtime.string());
    return engine;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot read the prepared detector configuration: ") + error.what());
  }
}

struct StitchFrameRewindRequest {
  long stage;
  uint64_t main_loop_generation;
};

hm::pipeline_internal::PreviewOverlaySelection preview_overlay_selection_from_environment() {
  hm::pipeline_internal::PreviewOverlaySelection selection;
  const char* configured = g_getenv("HSTREAM_UI_PREVIEW_OVERLAYS");
  if (!configured)
    return selection;
  for (absl::string_view value : absl::StrSplit(configured, ',')) {
    if (value == "players")
      selection.players = true;
    else if (value == "play")
      selection.play = true;
    else if (value == "rink")
      selection.rink = true;
  }
  return selection;
}

const char* effective_video_converter_element_name(const NvDsConfig& config) {
  return config.video_converter[0] ? config.video_converter : hm::deepstream::default_video_converter_element_name();
}

absl::Status select_video_converter_for_element_creation(const NvDsConfig& config, const char* context) {
  const char* element_name = effective_video_converter_element_name(config);
  if (!hm::deepstream::set_video_converter_element_name(element_name)) {
    return absl::InvalidArgumentError(
        std::string("Invalid application.video-converter value while configuring ") + context);
  }
  if (!hm::deepstream::video_converter_element_factory_available(element_name)) {
    return absl::NotFoundError(
        std::string("Configured video converter element '") + element_name + "' is not registered while configuring " +
        context);
  }
  return absl::OkStatus();
}

constexpr unsigned kPreviewOverlayPlayers = 1U << 0;
constexpr unsigned kPreviewOverlayPlay = 1U << 1;
constexpr unsigned kPreviewOverlayTransformRequired = 1U << 2;

unsigned preview_overlay_producer_flags(
    const hm::pipeline_internal::PreviewOverlaySelection& selection,
    const std::string& active_channel) {
  const bool tracked_preview = active_channel == "program" || active_channel == "stitched";
  if (!tracked_preview)
    return 0;
  unsigned flags = selection.players ? kPreviewOverlayPlayers : 0;
  flags |= selection.play ? kPreviewOverlayPlay : 0;
  if (active_channel == "program" && selection.any())
    flags |= kPreviewOverlayTransformRequired;
  return flags;
}

guint stitch_frame_completion_timeout_ms() {
  constexpr guint kDefaultTimeoutMs = 300'000;
  const char* configured = g_getenv("HM_TEST_STITCH_FRAME_COMPLETION_TIMEOUT_MS");
  if (!configured || !*configured) {
    return kDefaultTimeoutMs;
  }
  gchar* end = nullptr;
  const guint64 parsed = g_ascii_strtoull(configured, &end, 10);
  if (!end || *end != '\0' || parsed == 0 || parsed > G_MAXUINT) {
    g_printerr(
        "Ignoring invalid HM_TEST_STITCH_FRAME_COMPLETION_TIMEOUT_MS=%s; using %u ms\n", configured, kDefaultTimeoutMs);
    return kDefaultTimeoutMs;
  }
  return static_cast<guint>(parsed);
}

guint stitch_frame_restart_timeout_ms() {
  constexpr guint kDefaultTimeoutMs = 30'000;
  const char* configured = g_getenv("HM_TEST_STITCH_FRAME_RESTART_TIMEOUT_MS");
  if (!configured || !*configured) {
    return kDefaultTimeoutMs;
  }
  gchar* end = nullptr;
  const guint64 parsed = g_ascii_strtoull(configured, &end, 10);
  if (!end || *end != '\0' || parsed == 0 || parsed > G_MAXUINT) {
    g_printerr(
        "Ignoring invalid HM_TEST_STITCH_FRAME_RESTART_TIMEOUT_MS=%s; using %u ms\n", configured, kDefaultTimeoutMs);
    return kDefaultTimeoutMs;
  }
  return static_cast<guint>(parsed);
}

guint runtime_seek_transition_timeout_ms() {
  constexpr guint kDefaultTimeoutMs = 10'000;
  const char* configured = g_getenv("HM_TEST_RUNTIME_SEEK_TRANSITION_TIMEOUT_MS");
  if (!configured || !*configured) {
    configured = g_getenv("HM_TEST_RUNTIME_SEEK_TIMEOUT_MS");
  }
  if (!configured || !*configured) {
    return kDefaultTimeoutMs;
  }
  gchar* end = nullptr;
  const guint64 parsed = g_ascii_strtoull(configured, &end, 10);
  return end && *end == '\0' && parsed > 0 && parsed <= G_MAXUINT ? static_cast<guint>(parsed) : kDefaultTimeoutMs;
}

guint runtime_seek_fallback_timeout_ms(guint64 fallback_ns) {
  constexpr guint64 kMaximumTimeoutMs = 300'000;
  const guint64 fallback_ms = fallback_ns / GST_MSECOND + (fallback_ns % GST_MSECOND != 0 ? 1 : 0);
  // A rejected keyframe seek must decode from the selected chapter start. Give
  // that rare path up to twice its media duration (0.5x realtime), while
  // retaining both the normal lower bound and an explicit five-minute cap.
  const guint64 decoded_trim_budget_ms = fallback_ms > kMaximumTimeoutMs / 2 ? kMaximumTimeoutMs : fallback_ms * 2;
  return static_cast<guint>(
      std::max<guint64>(runtime_seek_transition_timeout_ms(), std::min(decoded_trim_budget_ms, kMaximumTimeoutMs)));
}

guint runtime_seek_recreation_timeout_ms() {
  constexpr guint kDefaultTimeoutMs = 30'000;
  const char* configured = g_getenv("HM_TEST_RUNTIME_SEEK_TIMEOUT_MS");
  if (!configured || !*configured) {
    return kDefaultTimeoutMs;
  }
  gchar* end = nullptr;
  const guint64 parsed = g_ascii_strtoull(configured, &end, 10);
  return end && *end == '\0' && parsed > 0 && parsed <= G_MAXUINT ? static_cast<guint>(parsed) : kDefaultTimeoutMs;
}

guint test_delay_ms(const char* variable) {
  const char* configured = g_getenv(variable);
  if (!configured || !*configured) {
    return 0;
  }
  gchar* end = nullptr;
  const guint64 parsed = g_ascii_strtoull(configured, &end, 10);
  return end && *end == '\0' && parsed <= G_MAXUINT ? static_cast<guint>(parsed) : 0;
}

bool materialize_secure_runtime_file(
    const std::string& contents,
    std::string* output_path,
    std::string* failure_reason) {
  GError* error = nullptr;
  gchar* path = nullptr;
  const gint fd = g_file_open_tmp("hstream-runtime-tuning-XXXXXX.yaml", &path, &error);
  if (fd < 0 || !path) {
    if (failure_reason) {
      *failure_reason = error ? error->message : "could not create temporary file";
    }
    if (error) {
      g_error_free(error);
    }
    if (fd >= 0) {
      ::close(fd);
    }
    g_free(path);
    return false;
  }
  std::string owned_path(path);
  g_free(path);
  bool ok = ::fchmod(fd, S_IRUSR | S_IWUSR) == 0;
  size_t written = 0;
  while (ok && written < contents.size()) {
    const ssize_t result = ::write(fd, contents.data() + written, contents.size() - written);
    if (result > 0) {
      written += static_cast<size_t>(result);
    } else if (result < 0 && errno == EINTR) {
      continue;
    } else {
      ok = false;
    }
  }
  int saved_errno = ok ? 0 : errno;
  if (::close(fd) != 0) {
    if (ok) {
      saved_errno = errno;
    }
    ok = false;
  }
  if (!ok || written != contents.size()) {
    if (failure_reason) {
      *failure_reason = saved_errno != 0 ? std::strerror(saved_errno) : "incomplete temporary-file write";
    }
    ::unlink(owned_path.c_str());
    return false;
  }
  *output_path = std::move(owned_path);
  return true;
}

absl::StatusOr<uint64_t> parse_time_option(const char* option, const char* value) {
  try {
    return hm::hhmmss_to_nanoseconds(value ? value : "");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("Invalid ") + option + " value '" + (value ? value : "") + "': " + error.what());
  }
}

// The same time read to the nearest nanosecond: what a run's length is taken from.
absl::StatusOr<uint64_t> parse_nearest_time_option(const char* option, const char* value) {
  try {
    return hm::hhmmss_to_nearest_nanoseconds(value ? value : "");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("Invalid ") + option + " value '" + (value ? value : "") + "': " + error.what());
  }
}

absl::StatusOr<int64_t> parse_stitch_frame_time_option(const char* option, const char* value) {
  try {
    return hm::stitch_frame_time_to_nanoseconds(value ? value : "");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("Invalid ") + option + " value '" + (value ? value : "") + "': " + error.what());
  }
}

std::string normalized_stitch_frame_time_config_value(int64_t nanoseconds) {
  const uint64_t total_milliseconds = std::abs(nanoseconds) / GST_MSECOND;
  const uint64_t hours = total_milliseconds / (60 * 60 * 1000);
  const uint64_t minutes = total_milliseconds / (60 * 1000) % 60;
  const uint64_t seconds = total_milliseconds / 1000 % 60;
  const uint64_t milliseconds = total_milliseconds % 1000;
  std::ostringstream value;
  if (nanoseconds < 0)
    value << '-';
  value << std::setfill('0') << std::setw(2) << hours << ':' << std::setw(2) << minutes << ':' << std::setw(2)
        << seconds;
  if (milliseconds != 0) {
    value << '.' << std::setw(3) << milliseconds;
  }
  return value.str();
}

absl::StatusOr<int64_t> configured_stitch_frame_time(const YAML::Node& config) {
  const auto value = hm::get_node(config, "stitching.stitch_frame_time");
  if (!value.has_value()) {
    return 0;
  }
  if (!value->IsScalar()) {
    return absl::InvalidArgumentError("stitching.stitch_frame_time must be a scalar HH:MM:SS or HH:MM:SS.mmm value");
  }
  try {
    return hm::stitch_frame_time_to_nanoseconds(value->as<std::string>());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(TO_STRING("Invalid stitching.stitch_frame_time: " << error.what()));
  }
}

absl::StatusOr<std::optional<double>> active_stitch_output_rotation(const YAML::Node& config) {
  try {
    const auto stitcher = hm::get_node(config, "pipeline.hmstitcher");
    if (!stitcher.has_value() || !stitcher->IsMap() ||
        !hm::get_node_value(config, "pipeline.hmstitcher.enable", false)) {
      return std::nullopt;
    }
    const auto rotation = hm::configurator_internal::effective_stitch_output_rotation(config);
    if (!rotation.ok()) {
      return rotation.status();
    }
    return *rotation;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(TO_STRING("Invalid active hmstitcher rotation: " << error.what()));
  }
}

// What each startup stage took: one HSTREAM_TIMING scope=startup record per
// stage, printed when the next one begins, whether or not the desktop launched
// the process. A stage that announces progress under its own name keeps its
// clock. The last stage, frames, ends at the first batch that leaves the sources
// and is reported as first-batch; a pass that never gets one reports nothing
// for it.
class StartupStages {
 public:
  // main() opens the first stage with the time the process took to reach it.
  // That time is the process record. It is printed with the stage's own
  // record, just ahead of it, when the next stage begins. The options have
  // parsed by then, so a launch that ends in them (--help, --version, a
  // refused option) prints its own text and neither record.
  void BeginAfterProcess(const char* stage, std::chrono::steady_clock::duration process) {
    {
      std::lock_guard<std::mutex> lock(mu_);
      process_ = process;
    }
    Begin(stage);
  }
  void Begin(const char* stage) {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mu_);
    if (stage_ == stage)
      return;
    if (!stage_.empty() && stage_ != kFrames) {
      if (process_)
        hm::ReportStepTiming("startup", "process", *process_);
      process_.reset();
      hm::ReportStepTiming("startup", stage_, now - began_);
    }
    stage_ = stage;
    began_ = now;
  }
  void FirstBatch() {
    const auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mu_);
    if (stage_ != kFrames)
      return;
    hm::ReportStepTiming("startup", "first-batch", now - began_);
    stage_.clear();
  }
  static constexpr const char* kFrames = "frames";

 private:
  std::mutex mu_;
  std::string stage_;
  std::chrono::steady_clock::time_point began_;
  std::optional<std::chrono::steady_clock::duration> process_;
};

StartupStages& startup_stages() {
  static StartupStages stages;
  return stages;
}

// Streaming thread. Removes itself: only the first batch after PLAYING counts.
GstPadProbeReturn report_first_batch(GstPad*, GstPadProbeInfo*, gpointer) {
  startup_stages().FirstBatch();
  return GST_PAD_PROBE_REMOVE;
}

void emit_ui_startup(const char* stage, const char* message) {
  hm::diagnostics::Breadcrumb("startup", stage ? stage : "unknown");
  startup_stages().Begin(stage ? stage : "unknown");
  if (!g_getenv("HSTREAM_UI_PARENT_PID")) {
    return;
  }
  g_print("HSTREAM_STARTUP stage=%s message=%s\n", stage, message);
  std::fflush(stdout);
}

void emit_pipeline_inspector_session(long stage, uint64_t topology_generation) {
  g_print(
      "HSTREAM_PIPELINE_INSPECTOR {\"version\":1,\"kind\":\"session\",\"requestId\":0,\"status\":\"ok\","
      "\"stage\":%ld,\"generation\":%" G_GUINT64_FORMAT ",\"toneControlsVersion\":1}\n",
      stage,
      topology_generation);
  std::fflush(stdout);
}

std::vector<std::string> normalize_cli_args(int argc, char* argv[]) {
  std::vector<std::string> args;
  args.reserve(argc);
  for (int i = 0; i < argc; ++i) {
    std::string arg = argv[i] ? argv[i] : "";
    if (arg.rfind("-t=", 0) == 0) {
      arg = "--time-limit=" + arg.substr(3);
    }
    args.push_back(std::move(arg));
  }
  return args;
}

std::vector<char*> make_mutable_argv(std::vector<std::string>& args) {
  std::vector<char*> mutable_argv;
  mutable_argv.reserve(args.size());
  for (std::string& arg : args) {
    mutable_argv.push_back(arg.data());
  }
  return mutable_argv;
}

std::string host_arch_name() {
#if defined(__x86_64__)
  return "x86_64";
#elif defined(__aarch64__)
  return "aarch64";
#else
  return "unknown";
#endif
}

std::string bazel_solib_directory_name() {
#if defined(__x86_64__)
  return "_solib_k8";
#elif defined(__aarch64__)
  return "_solib_aarch64";
#else
  return {};
#endif
}

std::string runtime_host_key() {
  gchar* digest = g_compute_checksum_for_string(G_CHECKSUM_SHA256, g_get_host_name(), -1);
  const std::string key(digest, 16);
  g_free(digest);
  return key;
}

std::string runtime_launch_key() {
  return "launch-" + runtime_host_key() + "-" + std::to_string(static_cast<unsigned long>(::getpid()));
}

bool manages_its_own_window(GstElement* sink) {
  if (sink == nullptr) {
    return false;
  }
  GstElementFactory* factory = gst_element_get_factory(sink);
  return factory != nullptr &&
      g_strcmp0(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory)), NVDS_ELEM_SINK_3D) == 0;
}

bool pipeline_waiting_for_user_input(AppCtx* context) {
  gboolean waiting = FALSE;
  if (context) {
    if (GstElement* cropper = context->pipeline.common_elements.hmplaycropper_bin.playcropper)
      g_object_get(G_OBJECT(cropper), "waiting-for-user-input", &waiting, nullptr);
  }
  return waiting;
}

absl::Status configure_paced_local_playback(HmApp& app) {
  if (!render_playback_realtime() || hm::gst::PacedPlayback::Find(app.pipeline.pipeline))
    return absl::OkStatus();
  std::vector<GstElement*> audio_sinks, audio_transports;
  const bool private_web = std::any_of(
      app.config.sink_bin_sub_bin_config,
      app.config.sink_bin_sub_bin_config + app.config.num_sink_sub_bins,
      [](const NvDsSinkSubBinConfig& sink) {
        return sink.enable && sink.type == NV_DS_SINK_WEBRTC && sink.encoder_config.preview_endpoint;
      });
  NvDsSinkBin* video_output = nullptr;
  for (auto& instance : app.pipeline.instance_bins) {
    if (!instance.hmaudio_bin.bin)
      continue;
    auto* iterator = gst_bin_iterate_recurse(GST_BIN(instance.hmaudio_bin.bin));
    GValue item = G_VALUE_INIT;
    while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
      auto* element = GST_ELEMENT(g_value_get_object(&item));
      if (GST_IS_AUDIO_BASE_SINK(element)) {
        audio_sinks.push_back(GST_ELEMENT(gst_object_ref(element)));
        video_output = &instance.sink_bin;
      }
      auto* factory = gst_element_get_factory(element);
      if (private_web && factory &&
          std::string(gst_plugin_feature_get_name(GST_PLUGIN_FEATURE(factory))) == "opusenc") {
        audio_transports.push_back(GST_ELEMENT(gst_object_ref(element)));
        video_output = &instance.sink_bin;
      }
      g_value_reset(&item);
    }
    g_value_unset(&item);
    gst_iterator_free(iterator);
  }
  const auto release_audio = absl::MakeCleanup([&] {
    for (auto* sink : audio_sinks)
      gst_object_unref(sink);
    for (auto* encoder : audio_transports)
      gst_object_unref(encoder);
  });
  if (audio_sinks.empty() && audio_transports.empty())
    return absl::OkStatus();
  if (audio_sinks.size() > 1 || audio_transports.size() > 1 || !video_output || !video_output->tee)
    return absl::FailedPreconditionError("Paced playback requires one source-correlated monitor and browser track");
  hm::gst::PacedPlaybackSettings settings;
  HM_ASSIGN_OR_RETURN(settings, hm::gst::ReadPacedPlaybackSettings(app.configurator().config()));
  auto* ingress = gst_element_get_static_pad(video_output->tee, "sink");
  auto owner = hm::gst::PacedPlayback::Create(app.pipeline.pipeline, ingress, settings);
  if (ingress)
    gst_object_unref(ingress);
  if (!owner || (!audio_sinks.empty() && !owner->AttachAudioSink(audio_sinks.front())) ||
      (!audio_transports.empty() && !owner->AttachAudioTransport(audio_transports.front())))
    return absl::InternalError("Could not attach shared paced audio/video presentation");
  if (!audio_transports.empty()) {
    auto* clock_sink = gst_bin_get_by_name(GST_BIN(video_output->bin), "playback_clock");
    const bool attached = clock_sink && owner->AttachVideoSink(clock_sink, settings.preview_frames);
    if (clock_sink)
      gst_object_unref(clock_sink);
    if (!attached)
      return absl::InternalError("Could not attach the shared browser playback clock");
  }
  for (auto& branch : video_output->sub_bins) {
    if (!branch.sink || !GST_IS_BASE_SINK(branch.sink))
      continue;
    gboolean synchronized = FALSE;
    g_object_get(branch.sink, "sync", &synchronized, nullptr);
    if (!synchronized)
      continue;
    if (branch.queue)
      g_object_set(
          branch.queue,
          "leaky",
          0,
          "max-size-buffers",
          settings.preview_frames,
          "max-size-bytes",
          0U,
          "max-size-time",
          guint64{0},
          nullptr);
    if (!owner->AttachVideoSink(branch.sink, settings.preview_frames))
      return absl::InternalError("Could not attach the paced Program video clock");
  }
  return absl::OkStatus();
}

absl::Status pause_pipeline_for_model_initialization(
    AppCtx* app_ctx,
    const volatile sig_atomic_t* interrupt_requested) {
  GstElement* pipeline = app_ctx ? app_ctx->pipeline.pipeline : nullptr;
  if (!pipeline) {
    return absl::InvalidArgumentError("Missing pipeline while initializing models");
  }
  const guint test_timeout_ms = test_delay_ms("HM_TEST_MODEL_INITIALIZATION_TIMEOUT_MS");
  if (test_timeout_ms > 0) {
    // The headless lifecycle test needs real preroll: ordinary fake sinks have
    // async disabled and would otherwise skip the initialization wait entirely.
    for (guint i = 0; i < app_ctx->config.num_sink_sub_bins; ++i) {
      GstElement* sink = app_ctx->pipeline.instance_bins[0].sink_bin.sub_bins[i].sink;
      if (sink && app_ctx->config.sink_bin_sub_bin_config[i].type == NV_DS_SINK_FAKE)
        g_object_set(G_OBJECT(sink), "async", TRUE, nullptr);
    }
  }
  set_uri_playlist_waits_paused(&app_ctx->pipeline.multi_src_bin, TRUE);
  if (gst_element_set_state(pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
    set_uri_playlist_waits_paused(&app_ctx->pipeline.multi_src_bin, FALSE);
    return hm::gst::PipelineStartupFailure(pipeline, "Failed to set pipeline to PAUSED");
  }
  constexpr auto kModelInitializationTimeout = std::chrono::minutes(15);
  constexpr auto kCancellationTimeout = std::chrono::seconds(5);
  constexpr GstClockTime kPollInterval = 100 * GST_MSECOND;
  // get_state reports a failed preroll before the error that failed it is on the bus.
  constexpr GstClockTime kFailureErrorWait = GST_SECOND;
  const auto initialization_budget = test_timeout_ms
      ? std::chrono::milliseconds(test_timeout_ms)
      : std::chrono::duration_cast<std::chrono::milliseconds>(kModelInitializationTimeout);
  auto initialization_deadline = std::chrono::steady_clock::now() + initialization_budget;
  std::optional<std::chrono::steady_clock::time_point> initialization_wait_suspended_at;
  std::optional<std::chrono::steady_clock::time_point> cancellation_deadline;
  while (true) {
    const GstStateChangeReturn result = gst_element_get_state(pipeline, nullptr, nullptr, kPollInterval);
    const bool interrupted = interrupt_requested && *interrupt_requested;
    if (interrupted && !cancellation_deadline.has_value()) {
      g_printerr("Interrupt received during pipeline preroll; cancelling pending work\n");
      if (GstElement* cropper = app_ctx->pipeline.common_elements.hmplaycropper_bin.playcropper)
        g_object_set(G_OBJECT(cropper), "cancel-pending-work", TRUE, nullptr);
      if (GstElement* stitcher = app_ctx->pipeline.hmstitcher_bin.elem_hmstitcher) {
        g_object_set(G_OBJECT(stitcher), "cancel-pending-work", TRUE, nullptr);
      }
      cancellation_deadline = std::chrono::steady_clock::now() + kCancellationTimeout;
    }
    if (interrupted && result != GST_STATE_CHANGE_ASYNC) {
      return absl::CancelledError("Pipeline initialization interrupted");
    }
    if (result == GST_STATE_CHANGE_FAILURE) {
      return hm::gst::PipelineStartupFailure(pipeline, "Pipeline failed while initializing models", kFailureErrorWait);
    }
    // Initial seek blockers can hold preroll until both decoded camera pads
    // exist. The bus watch is not dispatched until playPipelines() starts the
    // main loop, so service readiness here as well as from the bus handler.
    if (!interrupted && app_ctx->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured) {
      (void)seek_uri_playlist_initial_positions(&app_ctx->pipeline.multi_src_bin);
    }
    if (result != GST_STATE_CHANGE_ASYNC) {
      return absl::OkStatus();
    }
    const auto now = std::chrono::steady_clock::now();
    if (cancellation_deadline.has_value() && now >= *cancellation_deadline) {
      g_printerr("Calibration did not acknowledge cancellation within five seconds; terminating the worker process\n");
      std::fflush(stderr);
      std::_Exit(128 + SIGINT);
    }
    if (pipeline_waiting_for_user_input(app_ctx) ||
        uri_playlist_calibration_idle_time_us(&app_ctx->pipeline.multi_src_bin) == 0) {
      if (!initialization_wait_suspended_at)
        initialization_wait_suspended_at = now;
    } else if (initialization_wait_suspended_at) {
      initialization_deadline += now - *initialization_wait_suspended_at;
      initialization_wait_suspended_at.reset();
    }
    if (!initialization_wait_suspended_at && now >= initialization_deadline) {
      return absl::DeadlineExceededError("Timed out waiting for pipeline model initialization");
    }
  }
}

void prepend_env_path(const char* name, const fs::path& dir) {
  if (dir.empty() || !fs::is_directory(dir)) {
    return;
  }
  const std::string dir_str = dir.string();
  const char* existing_env = std::getenv(name);
  if (!existing_env || std::string(existing_env).empty()) {
    setenv(name, dir_str.c_str(), 1);
    return;
  }
  const std::string existing(existing_env);
  for (const auto& part : absl::StrSplit(existing, ':')) {
    if (part == dir_str) {
      return;
    }
  }
  const std::string updated = dir_str + ":" + existing;
  setenv(name, updated.c_str(), 1);
}

std::optional<fs::path> running_executable_path(const char* argv0) {
  std::error_code ec;
  fs::path exe = fs::read_symlink("/proc/self/exe", ec);
  if (ec && argv0 && std::string(argv0).find('/') != std::string::npos) {
    exe = fs::canonical(argv0, ec);
  }
  if (ec || exe.empty())
    return std::nullopt;
  return exe;
}

absl::StatusOr<fs::path> select_runtime_cache_root(const fs::path& root) {
  std::vector<fs::path> candidates;
  auto add_environment_candidate = [&candidates](const char* name, const fs::path& suffix = {}) {
    if (const char* value = std::getenv(name); value && *value)
      candidates.push_back(fs::path(value) / suffix);
  };
  add_environment_candidate("HSTREAM_RUNTIME_CACHE_DIR");
  add_environment_candidate("TEST_TMPDIR", "hstream-runtime-cache");
  add_environment_candidate("HOME", ".hstream");
  candidates.push_back(root / ".cache");

  std::error_code ec;
  for (const fs::path& candidate : candidates) {
    if (candidate.empty())
      continue;
    fs::create_directories(candidate, ec);
    if (ec) {
      ec.clear();
      continue;
    }
    const fs::path probe = candidate / (".write-probe-" + runtime_launch_key());
    fs::remove(probe, ec);
    ec.clear();
    if (!fs::create_directory(probe, ec) || ec) {
      ec.clear();
      continue;
    }
    fs::remove(probe, ec);
    if (!ec)
      return candidate;
    ec.clear();
  }

  const fs::path temp = fs::temp_directory_path(ec);
  if (!ec) {
    std::string pattern = (temp / "hstream-runtime-XXXXXX").string();
    std::vector<char> mutable_pattern(pattern.begin(), pattern.end());
    mutable_pattern.push_back('\0');
    if (char* directory = ::mkdtemp(mutable_pattern.data()))
      return fs::path(directory);
  }
  return absl::PermissionDeniedError("Could not find a writable hstream runtime cache directory");
}

void stage_bazel_gst_plugins(const fs::path& cache_root, const fs::path& bazel_bin) {
  const fs::path bazel_plugin_root = bazel_bin / "src/gst-plugins";
  if (!fs::is_directory(bazel_plugin_root)) {
    return;
  }

  std::error_code ec;
  const std::string output_configuration =
      bazel_bin.parent_path().filename().empty() ? "unknown-output" : bazel_bin.parent_path().filename().string();
  const fs::path runtime_plugin_dir =
      cache_root / "gst-plugin-path" / host_arch_name() / output_configuration / runtime_launch_key();
  fs::create_directories(runtime_plugin_dir, ec);
  if (ec) {
    return;
  }
  for (const fs::directory_entry& entry : fs::directory_iterator(runtime_plugin_dir, ec)) {
    if (!ec && entry.path().extension() == ".so" && fs::is_symlink(entry.symlink_status())) {
      fs::remove(entry.path(), ec);
    }
  }

  for (auto it = fs::recursive_directory_iterator(bazel_plugin_root, ec);
       !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    const fs::directory_entry& entry = *it;
    const std::string name = entry.path().filename().string();
    // Reject subtrees before entering them. Filtering their files afterwards
    // still walks thousands of runfiles on every UI/CLI launch.
    if (name == "testutils" || name == "_objs" || name == "_virtual_includes" ||
        entry.path().extension() == ".runfiles") {
      it.disable_recursion_pending();
      continue;
    }
    if (ec || !entry.is_regular_file()) {
      continue;
    }
    const fs::path path = entry.path();
    const std::string path_str = path.string();
    const std::string filename = path.filename().string();
    if (path_str.find("/testutils/") != std::string::npos || path_str.find(".runfiles/") != std::string::npos) {
      continue;
    }
    if (path.extension() == ".so") {
      prepend_env_path("LD_LIBRARY_PATH", path.parent_path());
    }
    if ((filename.rfind("libnvdsgst_", 0) == 0 || filename.rfind("libgst", 0) == 0) && path.extension() == ".so") {
      std::error_code link_ec;
      const fs::path canonical = fs::canonical(path, link_ec);
      if (link_ec) {
        continue;
      }
      const fs::path link_path = runtime_plugin_dir / path.filename();
      fs::remove(link_path, link_ec);
      fs::create_symlink(canonical, link_path, link_ec);
    }
  }
  prepend_env_path("GST_PLUGIN_PATH", runtime_plugin_dir);
}

absl::Status validate_bazel_runtime_artifacts(const hm::pipeline_internal::RuntimePaths& runtime) {
  if (!runtime.bazel_output)
    return absl::OkStatus();
  const std::vector<fs::path> required = {
      "src/gst-plugins/gst-dsxvideoconvert/libgstdsxvideoconvert.so",
      "src/gst-plugins/gst-fieldmask/libnvdsgst_dsfieldmask.so",
      "src/gst-plugins/gst-player-analytics/libgsthmplayeranalytics.so",
      "src/gst-plugins/gst-playtracker/libgstplaytracker.so",
      "src/gst-plugins/gst-videoprep/libnvdsgst_videoprep.so",
      "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so",
  };
  for (const fs::path& relative_path : required) {
    const fs::path artifact = runtime.bazel_bin / relative_path;
    std::error_code ec;
    if (!fs::is_regular_file(artifact, ec) || ec)
      return absl::NotFoundError(TO_STRING("Matching Bazel runtime artifact is missing: " << artifact));
  }
  return absl::OkStatus();
}

absl::Status stage_bazel_runtime_libraries(
    const hm::pipeline_internal::RuntimePaths& runtime,
    const fs::path& cache_root) {
  const fs::path& bazel_bin = runtime.bazel_bin;
  if (!fs::is_directory(bazel_bin))
    return absl::OkStatus();
  std::error_code ec;
  fs::path onnxruntime;
  const fs::path solib = bazel_bin / bazel_solib_directory_name();
  if (!fs::is_directory(solib, ec)) {
    if (runtime.bazel_output)
      return absl::NotFoundError(TO_STRING("Matching Bazel shared-library tree is missing: " << solib));
    return absl::OkStatus();
  }
  for (const fs::directory_entry& entry : fs::recursive_directory_iterator(solib, ec)) {
    if (ec)
      return absl::InternalError(TO_STRING("Could not inspect Bazel runtime libraries: " << ec.message()));
    if (entry.path().filename() == "libonnxruntime.so.1" && entry.is_regular_file(ec) && !ec) {
      onnxruntime = fs::canonical(entry.path(), ec);
      break;
    }
  }
  if (ec)
    return absl::InternalError(TO_STRING("Could not inspect Bazel runtime libraries: " << ec.message()));
  if (runtime.bazel_output && onnxruntime.empty())
    return absl::NotFoundError(TO_STRING("Matching Bazel ONNX Runtime library is missing below " << bazel_bin));
  const fs::path yolo = bazel_bin / "src/libs/nvdsinfer_custom_impl_Yolo/libnvdsinfer_custom_impl_Yolo.so";
  if (onnxruntime.empty() && !fs::is_regular_file(yolo, ec))
    return absl::OkStatus();

  const fs::path runtime_dir =
      cache_root / "runtime-lib-path" / host_arch_name() / runtime.output_configuration / runtime_launch_key();
  fs::create_directories(runtime_dir, ec);
  if (ec)
    return absl::InternalError(
        TO_STRING("Could not create runtime-library cache " << runtime_dir << ": " << ec.message()));
  auto stage_library = [&runtime_dir](const fs::path& source, const fs::path& name) -> absl::Status {
    if (source.empty())
      return absl::OkStatus();
    std::error_code link_ec;
    const fs::path canonical = fs::canonical(source, link_ec);
    if (link_ec)
      return absl::InternalError(
          TO_STRING("Could not resolve runtime library " << source << ": " << link_ec.message()));
    const fs::path link = runtime_dir / name;
    fs::remove(link, link_ec);
    link_ec.clear();
    fs::create_symlink(canonical, link, link_ec);
    if (link_ec) {
      std::error_code existing_ec;
      const fs::path existing = fs::canonical(link, existing_ec);
      if (!existing_ec && existing == canonical)
        return absl::OkStatus();
      return absl::InternalError(TO_STRING("Could not stage runtime library " << link << ": " << link_ec.message()));
    }
    return absl::OkStatus();
  };
  auto status = stage_library(onnxruntime, "libonnxruntime.so.1");
  if (!status.ok())
    return status;
  // ORT resolves dlopen-only providers beside the path used to load its core,
  // including this per-launch SONAME link. LD_LIBRARY_PATH alone cannot supply
  // a provider when ORT constructs an absolute path under runtime_dir.
  if (!onnxruntime.empty()) {
    for (const char* provider : {"libonnxruntime_providers_shared.so", "libonnxruntime_providers_cuda.so"}) {
      status = stage_library(onnxruntime.parent_path() / provider, provider);
      if (!status.ok())
        return status;
    }
  }
  if (fs::is_regular_file(yolo, ec) && !ec) {
    status = stage_library(yolo, "libnvdsinfer_custom_impl_Yolo.so");
    if (!status.ok())
      return status;
  }
  prepend_env_path("LD_LIBRARY_PATH", runtime_dir);
  return absl::OkStatus();
}

absl::Status configure_pipeline_runtime_environment(const char* argv0) {
  if (!hm::pipeline_internal::configure_streammux_runtime_environment())
    return absl::InternalError("Could not select DeepStream's replacement nvstreammux implementation");

  std::error_code error;
  const fs::path working_directory = fs::current_path(error);
  const fs::path executable = running_executable_path(argv0).value_or(argv0 ? fs::path(argv0) : fs::path());
  const hm::pipeline_internal::RuntimePaths runtime =
      hm::pipeline_internal::select_runtime_paths(executable, error ? fs::path() : working_directory);
  const fs::path& root = runtime.root;
  const fs::path& bazel_bin = runtime.bazel_bin;
  auto runtime_status = validate_bazel_runtime_artifacts(runtime);
  if (!runtime_status.ok())
    return runtime_status;
  auto cache_root = select_runtime_cache_root(root);
  if (!cache_root.ok())
    return cache_root.status();
  // Preserve an atomically created fallback across the one-time re-exec and
  // keep any UI-selected private cache root coherent in the child process.
  setenv("HSTREAM_RUNTIME_CACHE_DIR", cache_root->c_str(), 1);
  const fs::path packaged_native_models = root / "pretrained/native-calibration";
  if (!std::getenv("HM_PACKAGED_NATIVE_MODEL_DIR") && fs::is_directory(packaged_native_models)) {
    setenv("HM_PACKAGED_NATIVE_MODEL_DIR", packaged_native_models.c_str(), 1);
  }
  std::error_code ec;
  fs::path registry_dir = hm::pipeline_internal::select_registry_directory(*cache_root);
  fs::create_directories(registry_dir, ec);
  if (ec) {
    if (const char* home = std::getenv("HOME"); home && *home) {
      registry_dir = fs::path(home) / ".hstream/gstreamer-1.0";
      ec.clear();
      fs::create_directories(registry_dir, ec);
    }
  }
  if (!ec) {
    const std::string registry = (registry_dir /
                                  ("registry.hstream.native-onnx-v1." + host_arch_name() + "." + runtime_host_key() +
                                   "." + runtime.output_configuration + ".bin"))
                                     .string();
    setenv("GST_REGISTRY", registry.c_str(), 1);
  }

  prepend_env_path("GST_PLUGIN_PATH", root / "lib/gst-plugins");
  prepend_env_path("GST_PLUGIN_PATH", "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  prepend_env_path("LD_LIBRARY_PATH", root / "lib");
  prepend_env_path("LD_LIBRARY_PATH", root / "lib/gst-plugins");
  prepend_env_path("LD_LIBRARY_PATH", "/opt/nvidia/deepstream/deepstream/lib");
  prepend_env_path("LD_LIBRARY_PATH", "/opt/nvidia/deepstream/deepstream/lib/gst-plugins");
  stage_bazel_gst_plugins(*cache_root, bazel_bin);
  runtime_status = stage_bazel_runtime_libraries(runtime, *cache_root);
  if (!runtime_status.ok())
    return runtime_status;
  const fs::path staged_custom_library_dir =
      *cache_root / "runtime-lib-path" / host_arch_name() / runtime.output_configuration / runtime_launch_key();
  const fs::path staged_yolo = staged_custom_library_dir / "libnvdsinfer_custom_impl_Yolo.so";
  const fs::path installed_yolo = root / "lib/libnvdsinfer_custom_impl_Yolo.so";
  if (fs::is_regular_file(staged_yolo, ec) && !ec) {
    setenv("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", staged_custom_library_dir.c_str(), 1);
  } else {
    ec.clear();
    if (fs::is_regular_file(installed_yolo, ec) && !ec)
      setenv("HSTREAM_NVINFER_CUSTOM_LIBRARY_DIR", installed_yolo.parent_path().c_str(), 1);
  }
  return absl::OkStatus();
}

std::string format_duration_ns(uint64_t ns) {
  if (ns == GST_CLOCK_TIME_NONE) {
    return "--:--:--";
  }
  uint64_t total_seconds = ns / GST_SECOND;
  const uint64_t hours = total_seconds / 3600;
  total_seconds %= 3600;
  const uint64_t minutes = total_seconds / 60;
  const uint64_t seconds = total_seconds % 60;

  std::ostringstream out;
  out << std::setfill('0') << std::setw(2) << hours << ":" << std::setw(2) << minutes << ":" << std::setw(2) << seconds;
  return out.str();
}

std::string format_progress_bar(double fraction, size_t width = 24) {
  if (!std::isfinite(fraction)) {
    fraction = 0.0;
  }
  fraction = std::clamp(fraction, 0.0, 1.0);
  const size_t filled = static_cast<size_t>(std::round(fraction * static_cast<double>(width)));
  std::string bar;
  bar.reserve(width + 2);
  bar.push_back('[');
  for (size_t i = 0; i < width; ++i) {
    bar.push_back(i < filled ? '=' : '-');
  }
  bar.push_back(']');
  return bar;
}

std::string format_fixed(double value, int precision = 2) {
  if (!std::isfinite(value)) {
    return "--";
  }
  std::ostringstream out;
  out << std::fixed << std::setprecision(precision) << value;
  return out.str();
}

std::vector<std::string> split_uri_list(const gchar* uri_list) {
  std::vector<std::string> uris;
  if (!uri_list || !*uri_list) {
    return uris;
  }
  for (absl::string_view item : absl::StrSplit(uri_list, ';', absl::SkipEmpty())) {
    std::string uri(item);
    uri.erase(uri.begin(), std::find_if(uri.begin(), uri.end(), [](unsigned char c) { return !std::isspace(c); }));
    uri.erase(
        std::find_if(uri.rbegin(), uri.rend(), [](unsigned char c) { return !std::isspace(c); }).base(), uri.end());
    if (!uri.empty()) {
      uris.emplace_back(std::move(uri));
    }
  }
  return uris;
}

bool parse_finite_double(const char* value, double& parsed) {
  if (!value || !*value) {
    return false;
  }
  errno = 0;
  char* end = nullptr;
  parsed = std::strtod(value, &end);
  if (value == end || errno == ERANGE || !std::isfinite(parsed)) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  return end && *end == '\0';
}

std::optional<std::string> file_uri_to_path(const char* uri) {
  if (!uri || !*uri || !g_str_has_prefix(uri, "file://")) {
    return std::nullopt;
  }
  GError* error = nullptr;
  gchar* filename = g_filename_from_uri(uri, nullptr, &error);
  if (error) {
    g_error_free(error);
  }
  if (!filename) {
    return std::nullopt;
  }
  std::string path(filename);
  g_free(filename);
  return path;
}

uint64_t duration_for_file_uri_ns(const char* uri) {
  std::optional<std::string> path = file_uri_to_path(uri);
  if (!path) {
    return GST_CLOCK_TIME_NONE;
  }
  hm::Videoinfo info = hm::getVideoInfo(*path);
  if (info.fps <= 0.0 || info.frame_count == 0) {
    return GST_CLOCK_TIME_NONE;
  }
  const double seconds = static_cast<double>(info.frame_count) / info.fps;
  if (!std::isfinite(seconds) || seconds <= 0.0) {
    return GST_CLOCK_TIME_NONE;
  }
  return static_cast<uint64_t>(seconds * static_cast<double>(GST_SECOND));
}

uint64_t duration_for_source_ns(const NvDsSourceConfig& source_config) {
  std::vector<std::string> uris = split_uri_list(source_config.uri_list);
  if (uris.empty() && source_config.uri && *source_config.uri) {
    uris.emplace_back(source_config.uri);
  }
  if (uris.empty()) {
    return GST_CLOCK_TIME_NONE;
  }

  uint64_t total_ns = 0;
  for (const std::string& uri : uris) {
    uint64_t duration_ns = duration_for_file_uri_ns(uri.c_str());
    if (duration_ns == GST_CLOCK_TIME_NONE) {
      return GST_CLOCK_TIME_NONE;
    }
    total_ns += duration_ns;
  }
  return total_ns;
}

uint64_t frame_duration_for_source_ns(const NvDsSourceConfig& source_config) {
  std::vector<std::string> uris = split_uri_list(source_config.uri_list);
  if (uris.empty() && source_config.uri && *source_config.uri) {
    uris.emplace_back(source_config.uri);
  }
  uint64_t longest_frame_ns = GST_CLOCK_TIME_NONE;
  for (const std::string& uri : uris) {
    const std::optional<std::string> path = file_uri_to_path(uri.c_str());
    if (!path) {
      continue;
    }
    const hm::Videoinfo info = hm::getVideoInfo(*path);
    if (!std::isfinite(info.fps) || info.fps <= 0.0) {
      continue;
    }
    const uint64_t frame_ns = static_cast<uint64_t>(static_cast<double>(GST_SECOND) / info.fps);
    if (frame_ns == 0) {
      continue;
    }
    longest_frame_ns = longest_frame_ns == GST_CLOCK_TIME_NONE ? frame_ns : std::max(longest_frame_ns, frame_ns);
  }
  return longest_frame_ns;
}

uint64_t hmstitcher_source_offset_ns(const HmStitcherConfig& stitcher_config, guint source_index) {
  if (source_index == 0) {
    return stitcher_config.left_frame_offset_ns;
  }
  if (source_index == 1) {
    return stitcher_config.right_frame_offset_ns;
  }
  return 0;
}

uint64_t subtract_duration_ns(uint64_t duration_ns, uint64_t offset_ns) {
  if (duration_ns == GST_CLOCK_TIME_NONE) {
    return GST_CLOCK_TIME_NONE;
  }
  return duration_ns > offset_ns ? duration_ns - offset_ns : 0;
}

} // namespace

//------------------------------------------------------------------------------
// CleanupStack implementation.
void CleanupStack::push(std::function<void()> cleanup) {
  cleanups_.push_back(std::move(cleanup));
}

CleanupStack::~CleanupStack() {
  // Invoke cleanup callbacks in reverse order.
  for (auto it = cleanups_.rbegin(); it != cleanups_.rend(); ++it) {
    (*it)();
  }
}

//------------------------------------------------------------------------------
// PipelineApplication static member definition.
PipelineApplication* PipelineApplication::instance_ = nullptr;

//------------------------------------------------------------------------------
// PipelineApplication constructor.
PipelineApplication::PipelineApplication()
    : cintr_(FALSE),
      main_loop_(nullptr),
      cfg_files_(nullptr),
      input_uris_(nullptr),
      game_id_(nullptr),
      print_version_(FALSE),
      show_(FALSE),
      show_bbox_text_(FALSE),
      print_dependencies_version_(FALSE),
      quit_(FALSE),
      dump_pipeline_dot_(FALSE),
      force_reconfigure_(FALSE),
      return_value_(0),
      num_input_uris_(0),
      display_(nullptr),
      x_event_thread_(nullptr),
      rrow_(0),
      rcol_(0),
      rcfg_(0),
      rrowsel_(FALSE),
      selecting_(FALSE) {
  rink_map_preview_requested_ = g_strcmp0(g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP"), "1") == 0;
  memset(fps_, 0, sizeof(fps_));
  memset(fps_avg_, 0, sizeof(fps_avg_));
  g_mutex_init(&fps_lock_);
  instance_ = this;
  // const char* plugin_path = getenv("GST_PLUGIN_PATH");
  // if (plugin_path) {
  //   std::cout << "GST_PLUGIN_PATH=\"" << plugin_path << "\"\n" << std::flush;
  // }
}

//------------------------------------------------------------------------------
// PipelineApplication destructor.
PipelineApplication::~PipelineApplication() {
  // exit() still runs after this object is gone, and a Stop can arrive then.
  // From here SIGINT finds no application, and a handler that is already in
  // handle_intr on another thread has left it before any member goes.
  interrupt_route_.Close();
  if (web_rotation_) {
    const auto status = web_rotation_->Shutdown();
    if (!status.ok())
      g_printerr("Live rotation retirement failed: %s\n", status.ToString().c_str());
  }
  g_free(settings_overlay_);
}

//------------------------------------------------------------------------------
// Callback and helper functions implementation.
// (The following implementations are largely as provided in the original source.)
//------------------------------------------------------------------------------

absl::Status PipelineApplication::initializeInstances(CleanupStack& cleanup_stack) {
  if (game_id_ && *game_id_) {
    const auto game = hm::Configurator::get_game_dir(*game_id_);
    auto admission = hm::game_operation::Mutation(game);
    if (!admission.ok())
      return admission.status();
    auto current = (*admission)->Read();
    if (!current.ok())
      return current.status();
    if (current->has_value()) {
      HM_RETURN_IF_ERROR((*admission)->Authorize(hm::game_operation::Authorization(game)));
    } else {
      hm::baseline_config::BaselineConfig baseline;
      HM_ASSIGN_OR_RETURN(baseline, hm::baseline_config::load());
      const auto cleanup_grace = baseline.values["workflow"]["shutdown_timeout_seconds"].as<int64_t>() * 1000;
      const auto cleanup_poll = baseline.values["workflow"]["poll_interval_ms"].as<int64_t>();
      std::string token;
      HM_ASSIGN_OR_RETURN(token, hm::game_operation::NewToken());
      auto owner = hm::game_operation::LocalOwner(int8_sample_output_ ? "int8" : "pipeline", token, token);
      HM_RETURN_IF_ERROR((*admission)->Claim(owner));
      hm::game_operation::RegisterAuthorization(game, token);
      ::setenv("HSTREAM_GAME_OPERATION_GAME", game.c_str(), 1);
      ::setenv("HSTREAM_GAME_OPERATION_TOKEN", token.c_str(), 1);
      // Registered before any pipeline work. CleanupStack runs this last,
      // after decoder, GPU and helper shutdown; a killed process leaves the
      // durable claim in recovery instead of relying on local PID guesses.
      cleanup_stack.push([game, token, cleanup_grace, cleanup_poll] {
        const auto retired = hm::game_operation::RetireIsolatedChildren(cleanup_grace, cleanup_poll);
        const auto released = retired.ok() ? hm::game_operation::ReleaseLocal(game, token, true) : retired;
        if (!released.ok())
          g_printerr("Game admission cleanup: %s\n", released.ToString().c_str());
        hm::game_operation::ForgetAuthorization(game, token);
        ::unsetenv("HSTREAM_GAME_OPERATION_GAME");
        ::unsetenv("HSTREAM_GAME_OPERATION_TOKEN");
      });
    }
  }
  // Section 1: Create and initialize each HmApp instance.
  int i = -1;
  while (cfg_files_[++i]) {
    // TODO: override_gpu_id_ could be a list/vector of them to use with each config file
    // or pipeline-options can set each one...
    auto app_ctx = std::make_unique<HmApp>(game_id_ ? *game_id_ : "", cfg_files_[i], override_gpu_id_);
    // app_ctx = std::make_unique<HmApp>(game_id_ ? *game_id_ : "");
    app_ctx->person_class_id = -1;
    app_ctx->car_class_id = -1;
    app_ctx->index = i;
    app_ctx->active_source_index = -1;
    app_ctx->element_message_cb = handle_element_message_static;
    app_ctx->sync_element_message_cb = keep_scoreboard_reading_static;
    app_ctx->bus_message_cb = handle_bus_message_static;
    app_ctx->defer_eos_cb = should_defer_eos_static;
    app_ctx->fatal_pipeline_error_cb = handle_fatal_pipeline_error_static;
    if (show_bbox_text_)
      app_ctx->show_bbox_text = TRUE;
    if (input_uris_ && input_uris_[i]) {
      app_ctx->config.multi_source_config[0].uri = g_strdup_printf("%s", input_uris_[i]);
      g_free(input_uris_[i]);
    }
    HM_RETURN_IF_ERROR(
        clean_stitching_artifacts_ || clean_stitching_from_control_points_ ? app_ctx->load_clean_config()
                                                                           : app_ctx->load_config());
    long stage = 0;
    if (g_str_has_suffix(app_ctx->app_config_file().c_str(), ".yml") ||
        g_str_has_suffix(app_ctx->app_config_file().c_str(), ".yaml")) {
      YAML::Node app_config;
      HM_ASSIGN_OR_RETURN(app_config, get_app_config(app_ctx->app_config_file().c_str()));
      // Support both the legacy top-level `stage` key and DeepStream-style `application.stage`.
      stage = hm::get_node_value(app_config, "application.stage", stage);
      stage = hm::get_node_value(app_config, "stage", stage);
    }
    stage_app_contexts_[stage].emplace_back(std::move(app_ctx));
  }
  if (!stage_app_contexts_.empty()) {
    current_stage_ = stage_app_contexts_.begin()->first;
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::configureInstances(
    size_t stage_index,
    std::vector<std::shared_ptr<HmApp>>& app_contexts) {
  auto emit_failure_record = [](const absl::StatusOr<std::string>& record, const char* prefix) {
    std::cout.flush();
    std::cerr.flush();
    // A malformed marker invalidates optional diagnosis instead of allowing an
    // older context to explain a later configuration generation.
    if (record.ok())
      g_print("%s\n", record->c_str());
    else
      g_print("%sinvalid\n", prefix);
    std::fflush(stdout);
  };
  if (!failure_binding_.empty()) {
    emit_failure_record(
        hm::stitching::failure::ScopeRecord(
            failure_binding_, failure_invocation_, ++failure_generation_, current_stage_, app_contexts.size()),
        hm::stitching::failure::kScopePrefix);
  }
  std::vector<std::shared_ptr<HmApp>> valid_app_contexts;
  std::vector<double> stage_stitch_output_rotations;
  std::optional<std::string> stage_video_converter;
  bool stage_playback_start_resolved = false;
  const bool clean_only_requested = clean_stitching_artifacts_ || clean_stitching_from_control_points_;
  for (size_t i = 0; i < app_contexts.size(); ++i) {
    auto& app_ctx = app_contexts[i];
    // Clean-only is a single global action. Once an eligible context has
    // completed it, later contexts must not load subconfigs, apply overrides,
    // or validate settings that cannot affect the already-finished cleanup.
    if (clean_only_requested && clean_only_action_completed_) {
      continue;
    }
    const bool yaml_config = g_str_has_suffix(app_ctx->app_config_file().c_str(), ".yml") ||
        g_str_has_suffix(app_ctx->app_config_file().c_str(), ".yaml");
    if (!yaml_config && settings_overlay_ && *settings_overlay_)
      return absl::InvalidArgumentError("Runtime settings overlays require a YAML application config");
    // Clean-only eligibility depends on the layered YAML configuration. Legacy
    // DeepStream text configs cannot own the game-private stitching artifacts,
    // so do not parse or prepare them during an offline cleanup run.
    if (clean_only_requested && !yaml_config) {
      continue;
    }
    if (yaml_config) {
      const char* run_owner = g_getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
      const bool follow_forced_owner = force_reconfigure_ && !clean_stitching_expected_invalidation_id_ && run_owner &&
          *run_owner && !clean_only_requested;
      // Later contexts may have been loaded before this launch reserved a new capture.
      const bool follow_new_owner = !published_calibration_owner_.empty() && !clean_only_requested &&
          hm::get_node_value(
              app_ctx->configurator().config(), "hstream_ui.stitching_calibration.invalidation_id", std::string()) !=
              published_calibration_owner_;
      std::string expected_owner = follow_forced_owner ? run_owner
          : !published_calibration_owner_.empty()       ? published_calibration_owner_
          : clean_stitching_expected_invalidation_id_   ? clean_stitching_expected_invalidation_id_
                                                       : "";
      if (follow_forced_owner || follow_new_owner)
        HM_RETURN_IF_ERROR(app_ctx->load_config());
      if (!app_ctx->underlay_config("pipeline", app_ctx->app_config_file())) {
        NVGSTDS_ERR_MSG_V("Failed to merge in config file '%s'", app_ctx->app_config_file().c_str());
        app_ctx->return_value = -1;
        return absl::InternalError("Failed to merge in config file");
      }

      if (settings_overlay_ && *settings_overlay_)
        HM_RETURN_IF_ERROR(app_ctx->configurator().apply_settings_overlay(settings_overlay_));

      auto apply_pipeline_options = [&]() -> absl::Status {
        if (pipeline_options_.empty()) {
          return absl::OkStatus();
        }
        std::map<std::string, std::string> layer;
        for (const std::map<std::string, std::string>& options : pipeline_options_) {
          for (const auto& kv_item : options) {
            // The separate solve consumes the same capture clock as one-pass.
            // Program output overrides still belong to the playback stage.
            if (current_stage_ < 0 && kv_item.first != "runtime.gpu_memory_profile" &&
                kv_item.first != "runtime.gpu-memory-profile" && kv_item.first != "stitching.canvas_renderer" &&
                kv_item.first != "pipeline.hmstitcher.canvas-renderer" &&
                kv_item.first != "stitching.stitch_frame_time" && kv_item.first != "playback.start_seconds" &&
                !(clean_only_requested && hm::config::IsStitchingCleanupOption(kv_item.first))) {
              continue;
            }
            layer[kv_item.first] = kv_item.second;
          }
        }
        return app_ctx->configurator().apply_config_options(layer);
      };

      if (clean_only_requested) {
        // Decide whether this context can own cleanup before expanding source
        // or sink subconfigs. Missing or malformed runtime-only sidecars in an
        // incomplete context must not prevent a later eligible context from
        // deleting stitching artifacts. Apply CLI options first because they
        // may intentionally change complete-configuration eligibility.
        HM_RETURN_IF_ERROR(apply_pipeline_options());
        bool preliminary_complete_configuration_enabled = false;
        try {
          preliminary_complete_configuration_enabled = hm::get_node_value(
              app_ctx->configurator().config(), "pipeline.application.complete-configuration", false);
        } catch (const std::exception& error) {
          return absl::InvalidArgumentError(TO_STRING("Invalid complete-configuration setting: " << error.what()));
        }
        if (!preliminary_complete_configuration_enabled) {
          continue;
        }
      }

      // Run enable-source-types in case we have any subconfigs that have 'type' set
      if (!enabled_source_types_.empty()) {
        if (stage_index) {
          if (enabled_source_types_.size() != 1 && stage_index >= enabled_source_types_.size()) {
            return absl::InvalidArgumentError(TO_STRING(
                "Number of 'enabled source types' must be zero, one, or at least as "
                << "many as the number of stages, or else it's not clear what to apply to this stage " << stage_index));
          }
        }

        app_ctx->configurator().enable_sections(
            "source",
            "type",
            enabled_source_types_.size() == 1 ? enabled_source_types_.at(0) : enabled_source_types_.at(stage_index),
            /*disable_others=*/true,
            "source-id");
      }

      if (!enabled_sink_types_.empty()) {
        if (stage_index) {
          if (enabled_sink_types_.size() != 1 && stage_index >= enabled_sink_types_.size()) {
            return absl::InvalidArgumentError(TO_STRING(
                "Number of 'enabled sink types' must be zero, one, or at least as "
                << "many as the number of stages, or else it's not clear what to apply to this stage " << stage_index));
          }
        }

        app_ctx->configurator().enable_sections(
            "sink",
            "type",
            enabled_sink_types_.size() == 1 ? enabled_sink_types_.at(0) : enabled_sink_types_.at(stage_index),
            /*disable_others=*/true,
            "sink-id");
      }

      HM_RETURN_IF_ERROR(app_ctx->configurator().load_sub_configs(
          "pipeline", {"source", "sink"}, fs::path(app_ctx->app_config_file()).parent_path().string()));

      // Run enable-source-types again
      // if (!enabled_source_types_.empty()) {
      //   app_ctx->configurator().enable_source_types(enabled_source_types_, true);
      // }

      // Finally, command-line config overrides (pipeline or otherwise)
      // Historically we avoided applying pipeline options to stage -1 (stitch
      // config), but stage >= 0 and single-stage runs must receive them. A
      // clean-only eligible context reapplies them here so CLI source/sink
      // values still win over loaded subconfigs.
      HM_RETURN_IF_ERROR(apply_pipeline_options());
      if (!playback_defaults_resolved_ && !stage_playback_start_resolved) {
        const auto playback = app_ctx->configurator().config()["playback"];
        try {
          const double seconds = playback["start_seconds"].as<double>();
          if (!std::isfinite(seconds) || seconds < 0 ||
              static_cast<long double>(seconds) * GST_SECOND > std::numeric_limits<int64_t>::max())
            return absl::InvalidArgumentError("playback.start_seconds must fit nonnegative nanoseconds");
          if (!explicit_start_time_) {
            start_time_ns_ = static_cast<uint64_t>(static_cast<long double>(seconds) * GST_SECOND);
            start_time_nearest_ns_ = hm::seconds_to_nearest_nanoseconds(seconds);
          }
          stage_playback_start_resolved = true;
          if (current_stage_ >= 0) {
            const bool paced_default = playback["realtime"].as<bool>();
            ui_preview_realtime_ = ui_preview_realtime_ ||
                (!encode_job_ && !headless_render_video_ && !benchmark_detection_ && paced_default);
            if (clip_end_time_ns_ > 0) {
              // The limit has to cover the clip's length, which is taken from the two times read to the
              // nearest nanosecond.
              const auto watchdog = hm::ClipEndWatchdogSeconds(
                  start_time_nearest_ns_,
                  clip_end_time_nearest_ns_,
                  time_limit_seconds_ > 0 ? static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND : 0);
              if (!watchdog.ok())
                return watchdog.status();
              if (time_limit_seconds_ <= 0)
                time_limit_seconds_ = *watchdog;
            }
            playback_defaults_resolved_ = true;
          }
        } catch (const YAML::Exception& error) {
          return absl::InvalidArgumentError(std::string("Invalid playback settings: ") + error.what());
        }
      }

      app_ctx->configurator().set_encode_job(encode_job_);

      if (current_stage_ < 0) {
        hm::pipeline_internal::suppress_player_analytics(app_ctx->configurator().config()["pipeline"]);
        hm::pipeline_internal::suppress_rink_framing(app_ctx->configurator().config()["pipeline"]);
      }

      if (benchmark_detection_) {
        hm::pipeline_internal::configure_detection_benchmark_pipeline(app_ctx->configurator().config()["pipeline"]);
        g_print("HSTREAM_PIPELINE_MODE mode=detection-benchmark downstream-video-stages=disabled\n");
      } else if (stitching_calibration_only_ && current_stage_ >= 0) {
        hm::pipeline_internal::configure_stitching_calibration_pipeline(
            app_ctx->configurator().config()["pipeline"], stitching_calibration_with_ice_mask_);
        g_print(
            "HSTREAM_PIPELINE_MODE mode=stitching-calibration-only "
            "downstream-video-stages=disabled\n");
      }

      if (stitching_player_scan_output_) {
        hm::pipeline_internal::configure_stitching_player_scan_pipeline(app_ctx->configurator().config()["pipeline"]);
      }
      if (stitching_materialize_selected_frames_)
        hm::pipeline_internal::configure_selected_frame_materialization_pipeline(
            app_ctx->configurator().config()["pipeline"]);
      if (int8_sample_output_)
        hm::pipeline_internal::configure_int8_sampling_pipeline(app_ctx->configurator().config()["pipeline"]);

      bool complete_configuration_enabled = false;
      try {
        complete_configuration_enabled =
            hm::get_node_value(app_ctx->configurator().config(), "pipeline.application.complete-configuration", false);
      } catch (const std::exception& error) {
        return absl::InvalidArgumentError(TO_STRING("Invalid complete-configuration setting: " << error.what()));
      }
      // Rotation is a runtime stitcher setting. An incomplete configuration
      // cannot own a clean-only action, so do not reject cleanup based on a
      // malformed rotation in a context that will be skipped globally.
      if (clean_only_requested && !complete_configuration_enabled) {
        continue;
      }
      std::optional<double> active_stitcher_before_configuration;
      if (clean_only_requested) {
        // Offline cleanup owns stitching artifacts by the presence of the
        // structural hmstitcher section when that section is either active for
        // runtime stitching or explicitly represents a calibration/configure
        // run. It must not validate unrelated runtime settings such as tracker
        // sidecars or camera rotation.
        const bool clean_eligible = complete_configuration_enabled &&
            hm::configurator_internal::hmstitcher_owns_stitching_cleanup(app_ctx->configurator().config());
        clean_only_eligible_context_seen_ = clean_only_eligible_context_seen_ || clean_eligible;
        if (!clean_eligible || clean_only_action_completed_) {
          continue;
        }
        HM_RETURN_IF_ERROR(app_ctx->configurator().validate_clean_generation(expected_owner, stitch_frame_time_set_));
      } else {
        // Canonical baseline/user/game/CLI settings must be translated before
        // active-stage inspection (notably stitching.enabled and rotation).
        HM_RETURN_IF_ERROR(app_ctx->configurator().apply_supported_baseline_mappings());
        HM_ASSIGN_OR_RETURN(
            active_stitcher_before_configuration, active_stitch_output_rotation(app_ctx->configurator().config()));
      }
      if (stitch_frame_time_set_ && (clean_only_requested || active_stitcher_before_configuration.has_value())) {
        bool stitch_frame_time_changed = false;
        HM_ASSIGN_OR_RETURN(
            stitch_frame_time_changed,
            clean_only_requested ? app_ctx->configurator().reconcile_clean_stitch_frame_time(
                                       stitch_frame_time_override_config_value_, expected_owner)
                                 : app_ctx->configurator().reconcile_stitch_frame_time_override(
                                       stitch_frame_time_override_config_value_, expected_owner));
        if (stitch_frame_time_changed) {
          if (!expected_owner.empty()) {
            // Reconciliation checked this guard under the game lock. A deliberate
            // edit of a completed capture issues a successor for the new solve.
            expected_owner = hm::get_node_value(
                app_ctx->configurator().config(), "hstream_ui.stitching_calibration.invalidation_id", std::string());
            if (!g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", expected_owner.c_str(), TRUE))
              return absl::InternalError("Unable to publish the edited calibration owner");
          }
          g_print("Changed stitch-frame time; stitching calibration is pending from the input stage\n");
        }
      }

      // A dedicated reference edit can start a new generation with its own capture clock.
      if (clean_only_requested)
        HM_RETURN_IF_ERROR(app_ctx->configurator().validate_clean_playback_start(explicit_start_time_, start_time_ns_));

      // Now auto-configure stuff as needed, i.e. dependent pipelines or stitching (if needed)
      absl::Status configuration_status = app_ctx->complete_configuration(
          force_reconfigure_ && !follow_forced_owner && !rink_mask_alignment_prepared_,
          clean_stitching_artifacts_,
          clean_stitching_from_control_points_,
          expected_owner,
          show_ || show_render_scale_ == 0.0,
          show_render_scale_,
          stitching_calibration_only_ || int8_sample_output_,
          stitching_player_scan_output_ || stitching_materialize_selected_frames_ ? std::nullopt
                                                                                  : std::optional{start_time_ns_});
      if (configuration_status.code() == absl::StatusCode::kCancelled) {
        if (!clean_stitching_artifacts_ && !clean_stitching_from_control_points_) {
          return configuration_status;
        }
        std::cerr << configuration_status << std::endl;
        clean_only_action_completed_ = true;
        continue;
      }
      if (!configuration_status.ok()) {
        return configuration_status;
      }
      if (clean_only_requested) {
        return absl::FailedPreconditionError("Eligible stitching configuration did not complete clean-only setup");
      }
      if (stitching_player_scan_output_ && app_ctx->configurator().stitching_calibration_required())
        return absl::FailedPreconditionError("Player frame scanning requires a completed baseline calibration");
      // Completion maps canonical team.enabled back into the native block.
      // Reapply the stage policy after the last mapping, before any model
      // preparation or parsing can inspect the temporary calibration graph.
      if (current_stage_ < 0 || stitching_calibration_only_)
        hm::pipeline_internal::suppress_player_analytics(app_ctx->configurator().config()["pipeline"]);
      if (stitching_player_scan_output_)
        hm::pipeline_internal::configure_stitching_player_scan_pipeline(app_ctx->configurator().config()["pipeline"]);
      if (benchmark_detection_) {
        // The detector runs on the stitched panorama; a launch without the stitcher has no such frame.
        if (!hm::pipeline_internal::stage_enabled(app_ctx->configurator().config()["pipeline"]["hmstitcher"]))
          return absl::FailedPreconditionError("The detection benchmark measures stitched frames");
        if (app_ctx->configurator().stitching_calibration_required())
          return absl::FailedPreconditionError("Complete stitching calibration before the detection benchmark");
        hm::pipeline_internal::configure_detection_benchmark_pipeline(app_ctx->configurator().config()["pipeline"]);
      }
      if (stitching_materialize_selected_frames_)
        hm::pipeline_internal::configure_selected_frame_materialization_pipeline(
            app_ctx->configurator().config()["pipeline"]);
      if (int8_sample_output_) {
        if (app_ctx->configurator().stitching_calibration_required())
          return absl::FailedPreconditionError("Complete stitching calibration before preparing INT8 samples");
        hm::pipeline_internal::configure_int8_sampling_pipeline(app_ctx->configurator().config()["pipeline"]);
      }
      if (rink_mask_prepared_ && !app_ctx->configurator().rink_mask_required())
        HM_RETURN_IF_ERROR(app_ctx->configurator().accept_prepared_rink_mask());
      if (!failure_binding_.empty() && app_contexts.size() == 1) {
        const auto context = app_ctx->configurator().calibration_failure_context(stitching_calibration_only_);
        emit_failure_record(
            context.ok() ? hm::stitching::failure::ContextRecord(
                               failure_binding_, failure_invocation_, failure_generation_, *context)
                         : absl::StatusOr<std::string>(context.status()),
            hm::stitching::failure::kContextPrefix);
      }
      // Matcher graphs are optional and large. Provision them only after
      // configuration inspection proves that this launch will regenerate
      // control points. Honor explicit local overrides before fetching an
      // authorized declared asset. DeDoDe must be locally exported/provided
      // because its embedded LightGlue checkpoint has no redistribution grant;
      // AKAZE has no external model.
      if (!stitching_materialize_selected_frames_ && app_ctx->configurator().stitching_matcher_model_required()) {
        hm::stitching::ControlPointMatcher matcher;
        HM_ASSIGN_OR_RETURN(matcher, selected_stitching_matcher(app_ctx->configurator().config()));
        hm::onnx::ExecutionProvider provider;
        HM_ASSIGN_OR_RETURN(
            provider, hm::stitching::read_control_point_execution_provider(app_ctx->configurator().config()));
        std::vector<hm::onnx::ExecutionProvider> providers{provider};
        if (provider == hm::onnx::ExecutionProvider::kCuda)
          providers.push_back(hm::onnx::ExecutionProvider::kCpu);
        for (const auto model_provider : providers) {
          std::string matcher_asset;
          HM_ASSIGN_OR_RETURN(matcher_asset, hm::stitching::feature_matcher_asset_to_ensure(matcher, model_provider));
          if (matcher_asset.empty())
            continue;
          std::vector<fs::path> asset_configs;
          for (size_t index = 0, count = g_strv_length(cfg_files_); index < count; ++index)
            asset_configs.emplace_back(cfg_files_[index]);
          fs::path runtime_target;
          HM_ASSIGN_OR_RETURN(
              runtime_target, hm::stitching::feature_matcher_model_target_path(matcher, model_provider));
          hm::assets::AssetSpec verified_asset;
          HM_ASSIGN_OR_RETURN(
              verified_asset,
              hm::assets::AssetManager::EnsureNamedAtPath(asset_configs, matcher_asset, runtime_target));
          HM_RETURN_IF_ERROR(
              hm::stitching::bind_feature_matcher_model_path(matcher, verified_asset.target, model_provider));
        }
      }
      std::optional<double> stitch_output_rotation;
      HM_ASSIGN_OR_RETURN(stitch_output_rotation, active_stitch_output_rotation(app_ctx->configurator().config()));
      if (stitch_output_rotation.has_value()) {
        stage_stitch_output_rotations.push_back(*stitch_output_rotation);
        if (!hm::pipeline_internal::stitch_output_rotations_are_consistent(stage_stitch_output_rotations)) {
          return absl::InvalidArgumentError(
              "All active hmstitcher instances in a stage must use the same post-stitch rotation");
        }
      }
      const std::string& active_invalidation_id = app_ctx->configurator().active_stitching_invalidation_id();
      if (!active_invalidation_id.empty()) {
        const char* runtime_invalidation_id = g_getenv("HSTREAM_CALIBRATION_INVALIDATION_ID");
        if (runtime_invalidation_id && *runtime_invalidation_id && runtime_invalidation_id != active_invalidation_id) {
          return absl::InvalidArgumentError(
              "All pipeline instances must use the same stitching calibration invalidation ID");
        }
        if (!g_setenv("HSTREAM_CALIBRATION_INVALIDATION_ID", active_invalidation_id.c_str(), /*overwrite=*/TRUE)) {
          return absl::InternalError("Unable to publish the saved stitching invalidation ID to runtime plugins");
        }
        published_calibration_owner_ = active_invalidation_id;
      }
      constexpr const char* kCalibrationRunGenerationPath =
          "pipeline.hmstitcher.private-properties.calibration-run-generation";
      // This capability is app-issued and applies only to the first plugin
      // instance created for a classified calibration run. Override any value
      // supplied by YAML before issuing the current run's generation.
      HM_RETURN_IF_ERROR(app_ctx->configurator().apply_config_item(kCalibrationRunGenerationPath, ""));
      if (app_ctx->configurator().stitching_calibration_required()) {
        HM_RETURN_IF_ERROR(app_ctx->configurator().apply_config_item(
            kCalibrationRunGenerationPath, std::to_string(main_loop_generation_ + 1)));
      }
      YAML::Node config = app_ctx->configurator().config();
      std::string mask_time;
      HM_ASSIGN_OR_RETURN(mask_time, hm::stitching::read_rink_mask_frame_time(config));
      if (mask_time != "auto" && app_ctx->configurator().rink_mask_required() &&
          app_ctx->configurator().stitching_calibration_required()) {
        if (app_contexts.size() != 1)
          return absl::InvalidArgumentError("Timed rink-mask preparation requires one pipeline context");
        rink_mask_preparation_ = app_ctx->configurator().stitching_calibration_start_stage() == "rink-mask"
            ? RinkMaskPreparation::kMask
            : RinkMaskPreparation::kAlignment;
        hm::pipeline_internal::configure_rink_mask_preparation_pipeline(
            config["pipeline"], rink_mask_preparation_ == RinkMaskPreparation::kMask);
        config["pipeline"]["hmstitcher"]["private-properties"]["rink-mask-frame-time"] = mask_time;
      }
      if (!stitch_frame_time_set_) {
        int64_t configured_stitch_frame_time_ns = 0;
        HM_ASSIGN_OR_RETURN(configured_stitch_frame_time_ns, configured_stitch_frame_time(config));
        if (stitch_frame_time_loaded_from_config_ && stitch_frame_time_ns_ != configured_stitch_frame_time_ns) {
          return absl::InvalidArgumentError(
              "All pipeline instances must use the same stitching.stitch_frame_time value");
        }
        stitch_frame_time_ns_ = configured_stitch_frame_time_ns;
        stitch_frame_time_loaded_from_config_ = true;
      }
      // std::cout << config["pipeline"] << "\n";
      if (!config["pipeline"].IsDefined()) {
        NVGSTDS_ERR_MSG_V("Config file '%s' did not produce a pipeline section", app_ctx->app_config_file().c_str());
        app_ctx->return_value = -1;
        return absl::InternalError("Failed to parse config file");
      }
      hm::recording::ReplaySelection replay_selection;
      HM_ASSIGN_OR_RETURN(replay_selection, hm::recording::ReadReplaySelection(config));
      if (require_telemetry_replay_ && replay_selection.mode == hm::recording::ReplayMode::kOff)
        return absl::InvalidArgumentError("Historical telemetry was required but no reuse mode was selected");
      if (replay_selection.mode != hm::recording::ReplayMode::kOff && !stitching_calibration_only_ &&
          !stitching_player_scan_output_ && !stitching_materialize_selected_frames_ && !int8_sample_output_) {
        if (app_ctx->configurator().stitching_calibration_required() || app_ctx->configurator().rink_mask_required())
          return absl::FailedPreconditionError(
              "Historical telemetry requires completed, unchanged stitching calibration");
        std::optional<uint64_t> end;
        if (time_limit_seconds_ > 0)
          end = start_time_ns_ + uint64_t(time_limit_seconds_) * GST_SECOND;
        if (clip_end_time_ns_ && (!end || clip_end_time_ns_ < *end))
          end = clip_end_time_ns_;
        if (app_contexts.size() != 1 || !game_id_ || !*game_id_)
          return absl::InvalidArgumentError("Historical telemetry requires one game pipeline");
        const std::string game = *game_id_;
        HM_ASSIGN_OR_RETURN(
            app_ctx->telemetry_replay,
            hm::recording::TelemetryReplay::Open(
                {replay_selection, hm::Configurator::get_game_dir(game), game, config, start_time_ns_, end}));
        config["pipeline"]["primary-gie"]["enable"] = 0;
        config["pipeline"]["primary-gie"]["interval"] = app_ctx->telemetry_replay->detector_interval();
        if (replay_selection.mode == hm::recording::ReplayMode::kTracks)
          config["pipeline"]["tracker"]["enable"] = 0;
        g_print(
            "HSTREAM_TELEMETRY_REPLAY mode=%s run=%s\n",
            replay_selection.mode == hm::recording::ReplayMode::kTracks ? "tracks" : "detections",
            app_ctx->telemetry_replay->run_id().c_str());
      }
      // The look-ahead camera is planned over the recording this run replays, before a frame is read. It takes
      // the follower's place, so it does not run with rink framing, which adjusts the follower.
      bool look_ahead = false;
      HM_ASSIGN_OR_RETURN(
          look_ahead,
          hm::tracking::ResolveLookAheadLaunch(
              config,
              !stitching_calibration_only_ && !stitching_player_scan_output_ &&
                  !stitching_materialize_selected_frames_ && !int8_sample_output_,
              app_ctx->telemetry_replay && replay_selection.mode == hm::recording::ReplayMode::kTracks));
      // The play tracker takes the property under either spelling; only a launch that planned sets it. A play
      // tracker section that is no map is the configurator's to refuse.
      if (auto tracker = config["pipeline"]["ds-playtracker"]; tracker.IsMap()) {
        if (auto properties = tracker["private-properties"]; properties.IsMap()) {
          properties.remove("look-ahead-camera");
          properties.remove("look_ahead_camera");
        }
      }
      if (look_ahead) {
        hm::tracking::LookAheadSettings look_ahead_settings{};
        HM_ASSIGN_OR_RETURN(look_ahead_settings, hm::tracking::ResolveLookAheadSettings(config));
        // Reading a game's camera rows takes seconds from local disk and most of a minute over NFS. The desktop
        // shows this under the stage that follows, model preparation; no start-up stage of its own is timed.
        if (g_getenv("HSTREAM_UI_PARENT_PID")) {
          g_print("HSTREAM_STARTUP stage=models message=Planning the camera over the recording\n");
          std::fflush(stdout);
        }
        const auto planning = std::chrono::steady_clock::now();
        HM_RETURN_IF_ERROR(app_ctx->telemetry_replay->PlanCamera(look_ahead_settings));
        config["pipeline"]["ds-playtracker"]["private-properties"]["look-ahead-camera"] = 1;
        g_print(
            "HSTREAM_LOOK_AHEAD_CAMERA status=planned run=%s ms=%lld\n",
            app_ctx->telemetry_replay->run_id().c_str(),
            static_cast<long long>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - planning)
                    .count()));
      }
      HM_RETURN_IF_ERROR(
          ensure_effective_inference_assets(config["pipeline"], fs::path(app_ctx->app_config_file()).parent_path()));
      // The benchmark's runner compares this record with the case it asked for.
      // Engine preparation rewrites the selection, so read what was selected first.
      std::string benchmark_detector;
      if (benchmark_detection_) {
        HM_ASSIGN_OR_RETURN(
            benchmark_detector,
            selected_benchmark_detector(
                config["pipeline"]["primary-gie"], fs::path(app_ctx->app_config_file()).parent_path()));
      }
      {
        PlayerModelPreparationSignals preparation_signals;
        emit_ui_startup("models", "Preparing TensorRT models and engine caches");
        hm::pipeline::TensorRtModelCacheOptions detector_options;
        detector_options.cancelled = [this] { return cintr_ || player_model_preparation_interrupted; };
        detector_options.progress = [](const std::string& message) { g_print("%s\n", message.c_str()); };
        HM_RETURN_IF_ERROR(hm::pipeline::PrepareTensorRtModelCache(
            config["pipeline"], fs::path(app_ctx->app_config_file()).parent_path(),
            hm::inference::TensorRtGpuName, detector_options));
        hm::pipeline::PlayerModelCacheOptions options;
        options.recorded_tracks =
            app_ctx->telemetry_replay && app_ctx->telemetry_replay->mode() == hm::recording::ReplayMode::kTracks;
        options.cancelled = [this] { return cintr_ || player_model_preparation_interrupted; };
        options.progress = [](const std::string& message) {
          if (g_getenv("HSTREAM_UI_PARENT_PID"))
            emit_ui_startup("models", message.c_str());
          else
            g_print("Player models: %s\n", message.c_str());
        };
        HM_RETURN_IF_ERROR(
            hm::pipeline::PreparePlayerModelCache(
                config["pipeline"], fs::path(app_ctx->app_config_file()).parent_path(), options));
      }
      if (benchmark_detection_) {
        std::string engine;
        HM_ASSIGN_OR_RETURN(
            engine,
            prepared_benchmark_engine(
                config["pipeline"]["primary-gie"], fs::path(app_ctx->app_config_file()).parent_path()));
        g_print(
            "HSTREAM_DETECTION_BENCHMARK backend=nvidia source=uri-playlists %s sink=fake engine=%s\n",
            benchmark_detector.c_str(),
            engine.c_str());
      }
      if (!parse_config_yaml(
              config["pipeline"], &app_ctx->config, fs::path(app_ctx->app_config_file()).parent_path())) {
        NVGSTDS_ERR_MSG_V("Failed to parse config file '%s'", app_ctx->app_config_file().c_str());
        app_ctx->return_value = -1;
        return absl::InternalError("Failed to parse config file");
      }
    } else if (g_str_has_suffix(app_ctx->app_config_file().c_str(), ".txt")) {
      if (!parse_config_file(&app_ctx->config, app_ctx->app_config_file().c_str())) {
        NVGSTDS_ERR_MSG_V("Failed to parse config file '%s'", app_ctx->app_config_file().c_str());
        app_ctx->return_value = -1;
        return absl::InternalError("Failed to parse config file");
      }
    }
    // Configurator reserves files before temporary calibration graphs suppress
    // their encoders. Only the final effective graph owns publishable outputs;
    // its unused preparation reservations remain ordinary run scratch.
    try {
      for (guint index = 0; index < app_ctx->config.num_sink_sub_bins; ++index) {
        const auto& sink = app_ctx->config.sink_bin_sub_bin_config[index];
        if (!sink.enable ||
            (sink.type != NV_DS_SINK_ENCODE_FILE && sink.type != NV_DS_SINK_ENCODE_STITCHED_FILE &&
             sink.type != NV_DS_SINK_ENCODE_PROGRAM_4K_FILE &&
             sink.type != NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE) ||
            hm::publication::EnvironmentManifest().empty())
          continue;
        if (!sink.encoder_config.output_file_path || !*sink.encoder_config.output_file_path)
          return absl::InvalidArgumentError("Managed encoder has no output path");
        hm::publication::RegisterOutput(
            sink.encoder_config.output_file_path,
            sink.type == NV_DS_SINK_ENCODE_PROGRAM_4K_FILE          ? "program-4k"
                : sink.type == NV_DS_SINK_ENCODE_PROGRAM_MOBILE_FILE ? "program-mobile"
                : sink.type == NV_DS_SINK_ENCODE_STITCHED_FILE       ? "stitched"
                                                                     : "program",
            sink.encoder_config.codec == NV_DS_ENCODER_H265);
      }
    } catch (const std::exception& error) {
      return absl::InternalError(error.what());
    }
    // One recorder for the run: a calibration's restart and a seek build the graph again and keep it.
    if (!app_ctx->configurator().scoreboard_timeline_directory().empty() && !scoreboard_timeline_) {
      scoreboard_timeline_ =
          std::make_unique<hm::scoreboard::TimelineRecorder>(app_ctx->configurator().scoreboard_timeline_bytes());
      scoreboard_timeline_directory_ = app_ctx->configurator().scoreboard_timeline_directory();
      scoreboard_timeline_game_id_ = app_ctx->configurator().game_id();
    }
    const bool launched_by_ui = std::getenv("HSTREAM_UI_PARENT_PID") != nullptr;
    if (hm::playback_progress_sampling_enabled(app_ctx->config.enable_perf_measurement, launched_by_ui)) {
      app_ctx->config.enable_perf_measurement = TRUE;
      app_ctx->config.perf_measurement_interval_sec = std::max(1U, app_ctx->config.perf_measurement_interval_sec);
      if (launched_by_ui) {
        app_ctx->config.perf_measurement_interval_sec = std::min(5U, app_ctx->config.perf_measurement_interval_sec);
      }
    }
    if (!ui_preview_window_ids_.empty()) {
      // Tracked Stitched previews branch after the tracker. Only calibration
      // graphs need the stitcher's own preview branch and its GPU resources.
      app_ctx->config.hmsticher_config.ui_preview = ui_preview_window_ids_.count("stitched") &&
          !app_ctx->config.dsplaytracker_config.enable && !app_ctx->config.tracker_config.enable;
      app_ctx->config.hmsticher_config.preview_tap_only = app_ctx->config.hmsticher_config.ui_preview;
    }
    if (!web_preview_run_id_.empty())
      app_ctx->config.hmsticher_config.preview_tap_only =
          !app_ctx->config.dsplaytracker_config.enable && !app_ctx->config.tracker_config.enable;
    const std::string video_converter = effective_video_converter_element_name(app_ctx->config);
    if (!stage_video_converter.has_value()) {
      stage_video_converter = video_converter;
    } else if (*stage_video_converter != video_converter) {
      return absl::InvalidArgumentError(
          "All active pipeline instances in a stage must use the same application.video-converter value");
    }
    auto& tracker_properties = app_ctx->config.dsplaytracker_config.private_properties;
    const bool record_database =
        app_ctx->config.dsplaytracker_config.enable &&
        std::any_of(tracker_properties.begin(), tracker_properties.end(), [](const hm::gst::PluginProperty& property) {
          std::string name = property.name;
          std::replace(name.begin(), name.end(), '_', '-');
          return (name == "telemetry-db-dir" || name == "telemetry-csv-dir") && !property.value.empty();
        });
    if (record_database) {
      YAML::Node archive = app_ctx->configurator().recording_configuration();
      archive["launch"]["stage-index"] = stage_index;
      archive["launch"]["gpu-override"] = override_gpu_id_;
      archive["launch"]["ui-preview"] = app_ctx->config.hmsticher_config.ui_preview != 0;
      archive["launch"]["start-time-ns"] = start_time_ns_;
      if (game_id_ && *game_id_) {
        const auto source_files =
            hm::recording::SnapshotReplaySources(archive["resolved"], hm::Configurator::get_game_dir(*game_id_));
        if (source_files.ok())
          archive["source-files"] = *source_files;
      }
      if (app_ctx->telemetry_replay) {
        archive["launch"]["detector-origin-time-ns"] = app_ctx->telemetry_replay->detector_origin_ns();
        archive["observation-detector"] = app_ctx->telemetry_replay->detector_configuration();
        archive["observation-labels"] = app_ctx->telemetry_replay->labels();
      }
      YAML::Node reference_inputs;
      reference_inputs["resolved"] = YAML::Clone(archive["resolved"]);
      reference_inputs["app"]["config-file"] = fs::absolute(app_ctx->app_config_file()).string();
      YAML::Node files;
      HM_ASSIGN_OR_RETURN(
          files,
          SnapshotTelemetryConfigFiles(
              reference_inputs, {fs::path(app_ctx->app_config_file()).parent_path(), fs::current_path()}));
      archive["referenced-files"] = files;
      auto snapshot_file = std::make_shared<hm::utils::TempFile>();
      fs::permissions(snapshot_file->getPath(), fs::perms::owner_read | fs::perms::owner_write);
      std::ofstream output(snapshot_file->getPath(), std::ios::binary);
      output << YAML::Dump(archive) << '\n';
      output.close();
      if (!output)
        return absl::InternalError("Cannot create the telemetry run configuration snapshot");
      tracker_properties.erase(
          std::remove_if(
              tracker_properties.begin(),
              tracker_properties.end(),
              [](const hm::gst::PluginProperty& property) {
                return property.name == "telemetry-run-config-file" || property.name == "telemetry_run_config_file";
              }),
          tracker_properties.end());
      tracker_properties.push_back({"telemetry-run-config-file", snapshot_file->getPath().string()});
      app_ctx->telemetry_configuration_file = std::move(snapshot_file);
    }
    valid_app_contexts.emplace_back(std::move(app_ctx));
  }
  app_contexts = std::move(valid_app_contexts);
  if (progress_ui_ && progress_ui_->started()) {
    progress_ui_->setGraphSnapshot(build_progress_graph_snapshot(app_contexts));
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::createPipelines(
    std::vector<std::shared_ptr<HmApp>>& app_contexts,
    CleanupStack& cleanup_stack) {
  if (!web_preview_run_id_.empty() && rink_mask_preparation_ == RinkMaskPreparation::kNone) {
    if (app_contexts.size() != 1)
      return absl::InvalidArgumentError("Selectable browser preview requires one native pipeline context");
    HM_RETURN_IF_ERROR(prepare_web_preview(*app_contexts.front()));
    // Also covers partial create_pipeline failures before createMainLoop has
    // installed its ordinary graph cleanup. The target must outlive its graph.
    cleanup_stack.push([this, app = app_contexts.front()] {
      if (web_preview_) {
        web_preview_->Stop();
        if (app->pipeline.pipeline)
          destroy_pipeline(app.get());
        web_preview_.reset();
      }
    });
  }
  if (!preview_overlay_initialized_ && !app_contexts.empty()) {
    auto initial = hm::pipeline_internal::ReadPreviewOverlaySelection(app_contexts.front()->configurator().config());
    if (!initial.ok())
      return initial.status();
    if (g_getenv("HSTREAM_UI_PREVIEW_OVERLAYS"))
      *initial = preview_overlay_selection_from_environment();
    preview_overlay_state_ = hm::pipeline_internal::PreviewOverlayRuntimeState(*initial);
    preview_overlay_initialized_ = true;
  }
  // Resolve an end-relative reference on the same trimmed video chapter clock
  // as offline sample extraction. The live first pair/preview must show that
  // reference too; extra calibration pairs are extracted independently.
  if (stitching_player_scan_reference_ && !player_scan_session_) {
    HM_ASSIGN_OR_RETURN(
        player_scan_session_,
        hm::pipeline::PlanPlayerFrameScanSession(
            hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
            stitching_player_scan_reference_,
            stitching_player_scan_playback_start_,
            static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND));
    start_time_ns_ = start_time_nearest_ns_ = player_scan_session_->window.anchor_ns;
  }
  resolved_stitch_frame_positions_.clear();
  if (stitch_frame_time_ns_ < 0) {
    for (const auto& app : app_contexts) {
      if (!app->configurator().uses_calibration_position())
        continue;
      if (app->config.num_source_sub_bins != 2)
        return absl::FailedPreconditionError("End-relative calibration requires two recorded cameras");
      double duration = std::numeric_limits<double>::max(), interval = 0;
      for (guint index = 0; index < 2; ++index) {
        const auto& source = app->config.multi_source_config[index];
        std::vector<std::string> files;
        for (const auto& uri : split_uri_list(source.uri_list)) {
          const auto file = file_uri_to_path(uri.c_str());
          if (!file)
            return absl::FailedPreconditionError("End-relative calibration requires local recorded chapters");
          files.push_back(*file);
        }
        hm::stitching::CameraRecordingWindow recording;
        HM_ASSIGN_OR_RETURN(
            recording,
            hm::stitching::CameraRecordingWindowAt(
                files,
                double(hmstitcher_source_offset_ns(app->config.hmsticher_config, index)) / GST_SECOND,
                std::numeric_limits<double>::max()));
        duration = std::min(duration, recording.duration_seconds);
        interval = std::max(interval, 1.0 / recording.fps);
      }
      const double reference = duration + double(stitch_frame_time_ns_) / GST_SECOND;
      if (reference < 0 || reference >= duration || duration < interval)
        return absl::OutOfRangeError("First calibration frame is outside the synchronized recording");
      resolved_stitch_frame_positions_[app.get()] = std::llround(std::min(reference, duration - interval) * GST_SECOND);
    }
  }
  for (const auto& app : app_contexts) {
    auto& properties = app->config.hmsticher_config.private_properties;
    properties.erase(
        std::remove_if(
            properties.begin(),
            properties.end(),
            [](const auto& property) { return property.name == "calibration-playback-start-ns"; }),
        properties.end());
    properties.push_back({"calibration-playback-start-ns", std::to_string(start_time_ns_)});
  }
  // Section 2: Create pipelines for each instance.
  for (const auto& app : app_contexts) {
    if (!app->telemetry_replay)
      continue;
    if (app->config.num_source_sub_bins != 2)
      return absl::FailedPreconditionError("Historical telemetry requires two recorded camera sources");
    uint64_t end = GST_CLOCK_TIME_NONE;
    for (guint index = 0; index < 2; ++index) {
      const auto& source = app->config.multi_source_config[index];
      const auto duration = duration_for_source_ns(source);
      if (!source.enable || duration == GST_CLOCK_TIME_NONE)
        return absl::FailedPreconditionError("Cannot establish the recording end for historical telemetry");
      end = std::min(
          end, subtract_duration_ns(duration, hmstitcher_source_offset_ns(app->config.hmsticher_config, index)));
    }
    HM_RETURN_IF_ERROR(app->telemetry_replay->LimitEnd(end));
  }
  if (rink_mask_preparation_ == RinkMaskPreparation::kMask) {
    const auto& app = app_contexts.front();
    uint64_t duration = GST_CLOCK_TIME_NONE;
    if (app->config.num_source_sub_bins != 2)
      return absl::FailedPreconditionError("Timed rink masks require exactly two recorded camera sources");
    for (guint index = 0; index < 2; ++index) {
      const auto& source = app->config.multi_source_config[index];
      if (!source.enable || source.type != NV_DS_SOURCE_URI_MULTIPLE)
        return absl::FailedPreconditionError("Timed rink masks require two URI-MULTIPLE recorded camera sources");
      const uint64_t source_duration = duration_for_source_ns(source);
      if (source_duration == GST_CLOCK_TIME_NONE)
        return absl::FailedPreconditionError("Cannot determine the recording end for rink mask preparation");
      duration = std::min(
          duration,
          subtract_duration_ns(source_duration, hmstitcher_source_offset_ns(app->config.hmsticher_config, index)));
    }
    std::string selection;
    HM_ASSIGN_OR_RETURN(selection, hm::stitching::read_rink_mask_frame_time(app->configurator().config()));
    std::optional<int64_t> offset;
    HM_ASSIGN_OR_RETURN(offset, hm::stitching::ParseRinkMaskFrameTime(selection));
    if (!offset)
      return absl::AbortedError("Rink mask frame selection changed during preparation");
    HM_ASSIGN_OR_RETURN(rink_mask_position_ns_, hm::stitching::ResolveRinkMaskFrameTime(*offset, duration));
    app->config.hmsticher_config.private_properties.push_back(
        {"rink-mask-frame-position-ns", std::to_string(rink_mask_position_ns_)});
    g_print(
        "HSTREAM_CALIBRATION stage=rink-mask status=started message=Preparing mask at recording time %.3f seconds (%s)\n",
        double(rink_mask_position_ns_) / GST_SECOND,
        selection.c_str());
  }
  // Use the same restart plan as the completion handler. Unrestricted
  // single-context calibration at time zero keeps its graph and must still
  // offer scoreboard selection on that graph's first Program frame.
  std::vector<hm::pipeline_internal::StitchFrameRewindState> rewind_states;
  for (const auto& context : app_contexts) {
    rewind_states.push_back({
        context && context->configurator().stitching_calibration_required(),
        context && stitch_frame_rewound_contexts_.count(context.get()) != 0,
        context && stitch_frame_rewind_pending_contexts_.count(context.get()) != 0,
    });
  }
  const auto restart_candidates = hm::pipeline_internal::stitch_frame_rewind_candidates(
      start_time_ns_, stitch_frame_time_ns_, rewind_states, ui_preview_realtime_);
  for (guint i = 0; i < app_contexts.size(); i++) {
    hm::diagnostics::Breadcrumb("pipeline", "create instance=" + std::to_string(i));
    set_render_playback_realtime(
        ui_preview_realtime_, app_contexts[i]->configurator().stitching_calibration_required());
    if (!create_pipeline(
            app_contexts[i].get(),
            nullptr,
            all_bbox_generated,
            perf_cb_static,
            overlay_graphics_static,
            observe_processed_output_static)) {
      NVGSTDS_ERR_MSG_V("Failed to create pipeline");
      return absl::InternalError("Failed to create pipeline");
    }
    HM_RETURN_IF_ERROR(
        hm::ConfigureOutputRinkMap(
            *app_contexts[i],
            hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
            rink_mask_preparation_ != RinkMaskPreparation::kNone));
    // Defer corners only for graphs that will be replaced after calibration.
    if (std::find(restart_candidates.begin(), restart_candidates.end(), i) != restart_candidates.end()) {
      if (GstElement* cropper = app_contexts[i]->pipeline.common_elements.hmplaycropper_bin.playcropper) {
        // The algorithm is constructed at NULL -> READY; retain this request
        // in its startup properties instead of sending it to a missing worker.
        gchar* properties = nullptr;
        g_object_get(G_OBJECT(cropper), "plugin-private-config", &properties, nullptr);
        const std::string deferred = std::string(properties ? properties : "") + ";cancel-pending-work=1";
        g_free(properties);
        g_object_set(G_OBJECT(cropper), "plugin-private-config", deferred.c_str(), nullptr);
      }
    }
    if (int8_sample_output_) {
      if (app_contexts.size() != 1)
        return absl::InvalidArgumentError("INT8 sampling requires exactly one pipeline");
      HM_ASSIGN_OR_RETURN(
          int8_frame_sampler_,
          hm::pipeline::Int8FrameSampler::Create(
              app_contexts[i].get(),
              hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
              int8_sample_output_,
              playback_horizon_ns(app_contexts[i].get()),
              int8_sample_count_,
              int8_sample_width_,
              int8_sample_height_));
      cleanup_stack.push([this] { int8_frame_sampler_.reset(); });
    }
    if (stitching_player_scan_output_) {
      if (app_contexts.size() != 1 || !app_contexts[i]->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled)
        return absl::InvalidArgumentError(
            "Player scanning requires one pipeline with exactly two URI-MULTIPLE cameras");
      hm::stitching::PlayerFrameSelectionSettings settings;
      settings.duration_ns = static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND;
      settings.interval_ns = static_cast<uint64_t>(stitching_player_scan_interval_ms_) * GST_MSECOND;
      settings.frame_count = static_cast<size_t>(stitching_player_scan_frame_count_);
      HM_ASSIGN_OR_RETURN(
          player_frame_scan_,
          hm::pipeline::PlayerFrameScan::Create(
              hm::pipeline::DeepStreamPlayerFrameScanGraph(app_contexts[i].get()),
              hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
              settings,
              start_time_ns_,
              player_scan_session_));
      HM_RETURN_IF_ERROR(player_frame_scan_->Attach());
      // Registered before the playback cleanup, so pads are detached only after
      // streaming has stopped, and before the owning pipeline can be destroyed.
      cleanup_stack.push([this] { player_frame_scan_.reset(); });
    }
    auto& stitcher_private_properties = app_contexts[i]->config.hmsticher_config.private_properties;
    stitcher_private_properties.erase(
        std::remove_if(
            stitcher_private_properties.begin(),
            stitcher_private_properties.end(),
            [](const hm::gst::PluginProperty& property) { return property.name == "calibration-run-generation"; }),
        stitcher_private_properties.end());
    const uint64_t initial_position_ns = initial_pipeline_position_ns(app_contexts[i].get());
    if (app_contexts[i]->configurator().uses_calibration_position() && initial_position_ns != 0 &&
        !app_contexts[i]->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled) {
      return absl::FailedPreconditionError(
          "A nonzero calibration start requires exactly two URI-MULTIPLE camera sources so calibration can be "
          "positioned before preroll");
    }
    HM_RETURN_IF_ERROR(
        app_contexts[i]->configurator().prepare_initial_pipeline_position(
            app_contexts[i]->pipeline, app_contexts[i]->config, initial_position_ns));
    bound_playback_frames(app_contexts[i].get());
    if (app_contexts[i]->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured &&
        !arm_uri_playlist_initial_seeks(&app_contexts[i]->pipeline.multi_src_bin)) {
      return absl::InternalError("Failed to arm initial URI-playlist chapter seeks before preroll");
    }
    if (dump_pipeline_dot_) {
      std::string s = "pipeline";
      if (i) {
        s += '_';
        s += std::to_string(i);
      }
      hm::save_dot_file(app_contexts[i]->pipeline.pipeline, GST_DEBUG_GRAPH_SHOW_ALL, "pipeline_created" + s);
    }
  }
  if (rink_mask_preparation_ == RinkMaskPreparation::kNone) {
    for (const auto& context : app_contexts)
      HM_RETURN_IF_ERROR(configure_paced_local_playback(*context));
    HM_RETURN_IF_ERROR(configure_preview_overlay_producers(app_contexts));
    HM_RETURN_IF_ERROR(configure_source_preview_sinks(app_contexts, /*sources_only=*/false, !restart_candidates.empty()));
  }
  if (web_preview_)
    HM_RETURN_IF_ERROR(
        web_preview_->Attach([this] { return apply_preview_overlay_state(preview_overlay_state_.selection(), true); }));
  return auto_focus_cameras(app_contexts);
}

absl::Status PipelineApplication::prepare_web_preview(HmApp& app) {
  if (!stitching_calibration_only_ && current_stage_ == 0) {
    if (!web_camera_defaults_) {
      hm::baseline_config::BaselineConfig baseline;
      HM_ASSIGN_OR_RETURN(baseline, hm::baseline_config::load());
      hm::tracking::CameraControlValues defaults;
      HM_ASSIGN_OR_RETURN(defaults, hm::tracking::ReadPlaytrackerControlValues(baseline.values));
      web_camera_defaults_ = std::move(defaults);
    }
    const auto& config = app.configurator().config();
    const auto section = config["pipeline"]["ds-playtracker"];
    // Timed mask preparation has no Program tracker. Seed its controls when
    // the final graph enables it, retaining live values across later rebuilds.
    if (!web_camera_controls_ && section.IsMap() && section["enable"].IsScalar() && config_section_enabled(section)) {
      if (!section["config-file"].IsScalar())
        return absl::InvalidArgumentError("Live camera controls require the resolved native tracker config");
      try {
        web_camera_base_ = YAML::LoadFile(section["config-file"].as<std::string>());
      } catch (const YAML::Exception& error) {
        return absl::InvalidArgumentError(std::string("Cannot read native tracker configuration: ") + error.what());
      }
      hm::tracking::CameraControlValues values;
      HM_ASSIGN_OR_RETURN(values, hm::tracking::ReadPlaytrackerControlValues(config, &web_camera_base_));
      web_camera_controls_ = std::move(values);
    }
  }
  HM_ASSIGN_OR_RETURN(
      web_preview_,
      hm::preview::WebPreviewSession::Prepare(
          app,
          app.configurator().config(),
          {web_preview_run_id_, static_cast<int>(current_stage_), inspector_topology_generation_ + 1},
          retained_web_preview_selection_,
          hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : "").string()));
  hm::preview::WebPreviewRinkMapOptions rink_options;
  HM_ASSIGN_OR_RETURN(
      rink_options,
      hm::preview::ReadWebPreviewRinkMapOptions(
          app.configurator().config(),
          g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP"),
          g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP_SIZE"),
          g_getenv("HSTREAM_UI_PREVIEW_RINK_MAP_POSITION")));
  rink_map_preview_active_ = false;
  const auto backend = hm::get_node(app.configurator().config(), "stitching.mapping_backend");
  if (rink_options.enabled && !stitching_calibration_only_ && current_stage_ == 0) {
    const auto prepared = backend && backend->as<std::string>() == "nona"
        ? hm::stitching::LoadPlaybackRinkMap(
              hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
              [this] { return g_atomic_int_get(&cintr_) != 0; })
        : absl::StatusOr<std::shared_ptr<const hm::stitching::PlaybackRinkMap>>(
              absl::FailedPreconditionError("The rink mini-map requires the Hugin (nona) mapping backend."));
    rink_map_preview_active_ = prepared.ok();
    if (!prepared.ok())
      hm::diagnostics::Log("preview-rink-map", prepared.status().ToString());
    web_preview_->ConfigureRinkMiniMap(
        prepared.ok() ? *prepared : nullptr,
        hm::draw_display::RinkMiniMapPreferences(
            rink_options.size, rink_options.position, app.config.player_analytics_config.analytics.home_is_dark),
        hm::preview::WebPreviewRinkMapFailureReason(prepared.status().code()));
  }
  return absl::OkStatus();
}

std::string PipelineApplication::web_rotation_block_reason(
    const hm::preview::RouteOwner::Session& session,
    bool mutation) const {
  if (quit_ || cintr_)
    return "stopping";
  if (!web_preview_ || !web_preview_->available() || !(session == web_preview_->identity()) ||
      session.stage != current_stage_ || session.topology != inspector_topology_generation_)
    return "stale-session";
  if (pipeline_recreation_active_.load(std::memory_order_acquire))
    return "reconstructing";
  if (!mutation)
    return {};
  if (runtime_seek_pending_ || web_seek_pending_)
    return "seeking";
  if (process_pause_active_)
    return "preview-paused";
  if (stitch_frame_calibration_active_.load(std::memory_order_acquire))
    return "calibration-pending";
  return web_preview_->MutationBlockReason();
}

absl::Status PipelineApplication::initialize_web_rotation_controls() {
  if (web_rotation_)
    return absl::OkStatus();
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end() || stage->second.size() != 1)
    return absl::OkStatus();
  const auto& app = stage->second.front();
  auto* stitcher = app->pipeline.hmstitcher_bin.elem_hmstitcher;
  if (!stitcher)
    return absl::OkStatus();
  const auto& resolved = app->configurator().config();
  std::optional<std::pair<double, double>> fixed_edge_readback;
  if (auto* cropper = app->pipeline.common_elements.hmplaycropper_bin.playcropper) {
    gdouble left = 0, right = 0;
    g_object_get(cropper, "fixed-edge-rotation-angle-left", &left, "fixed-edge-rotation-angle-right", &right, nullptr);
    fixed_edge_readback = std::make_pair(left, right);
  }
  hm::program::RotationControlValues controls;
  HM_ASSIGN_OR_RETURN(controls, hm::program::ReadRotationControls(resolved, fixed_edge_readback));
  gdouble degrees = 0;
  g_object_get(stitcher, "post-stitch-rotate-degrees", &degrees, nullptr);
  if (!std::isfinite(degrees) || degrees < INT_MIN + 90.0 || degrees > INT_MAX - 90.0)
    return absl::InvalidArgumentError("Invalid native Stitch rotation readback");
  controls["Stitch_Rotate_Degrees"] = std::lround(90 - degrees);
  hm::stitching::StitchProjectionFraming framing;
  HM_ASSIGN_OR_RETURN(framing, hm::stitching::read_stitch_projection_framing(resolved));
  const auto backend = hm::get_node(resolved, "stitching.mapping_backend");
  if (!backend || !backend->IsScalar())
    return absl::InvalidArgumentError("Missing resolved mapping backend");
  const bool suppressed =
      stitching_calibration_only_ || (backend->as<std::string>() == "nona" && framing.has_leveling_rotation());
  if (suppressed) {
    controls["Left_Fixed_Edge_Rotation_Angle_x10"] = 0;
    controls["Right_Fixed_Edge_Rotation_Angle_x10"] = 0;
  }
  web_rotation_ = std::make_unique<hm::preview::WebRotationTransaction>(
      hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : "").string(),
      std::move(controls),
      suppressed,
      hm::preview::WebRotationTransaction::Hooks{
          [this](const auto& session, bool mutation) { return web_rotation_block_reason(session, mutation); },
          [this](const auto& values, const auto& changed, const auto& authorization) {
            return apply_web_rotation_controls(values, changed, authorization);
          },
          [this]() { return web_preview_ ? web_preview_->operation() : 0; },
          [](const auto& reply) {
            g_print("HSTREAM_WEB_ROTATION_CONTROLS %s\n", reply.c_str());
            std::fflush(stdout);
          },
          [this]() {
            return_value_ = -1;
            quit_ = TRUE;
            if (main_loop_)
              g_main_loop_quit(main_loop_);
          }});
  return absl::OkStatus();
}

absl::StatusOr<uint64_t> PipelineApplication::apply_web_rotation_controls(
    const hm::program::RotationControlValues& controls,
    const std::set<std::string>& changed,
    const std::optional<hm::preview::WebRotationTransaction::Authorization>& authorization) {
  const auto& contexts = stage_app_contexts_.at(current_stage_);
  if (contexts.size() != 1 || !web_preview_)
    return absl::FailedPreconditionError("Rotation graph is unavailable");
  auto* stitcher = contexts.front()->pipeline.hmstitcher_bin.elem_hmstitcher;
  if (!stitcher)
    return absl::FailedPreconditionError("Stitcher is unavailable");
  gchar* text = nullptr;
  g_object_get(stitcher, "stitched-output-epoch", &text, nullptr);
  const auto parsed = hm::stitching::parse_live_output_epoch(text ? text : "");
  g_free(text);
  if (!parsed.ok())
    return parsed.status();
  auto epoch = *parsed;
  std::vector<std::tuple<std::string, std::string, std::string>> assignments;
  const auto fixed = hm::program::FixedEdgeRotationCommands(controls, changed, web_rotation_->suppressed());
  if (!fixed.ok())
    return fixed.status();
  for (const auto& command : *fixed)
    assignments.emplace_back(command.element, command.property, command.value);
  if (changed.count("Stitch_Rotate_Degrees")) {
    epoch.post_stitch_rotate_degrees = 90 - controls.at("Stitch_Rotate_Degrees");
    epoch.authorization_id = authorization ? authorization->value.authorization_id : std::string();
    if (authorization)
      epoch.scoreboard_property_value = authorization->value.scoreboard_property_value;
    assignments.emplace_back("hmstitcher0", "stitched-output-epoch", hm::stitching::serialize_live_output_epoch(epoch));
  }
  std::string reason;
  if (!assignments.empty() && !set_element_properties_runtime(assignments, &reason, false))
    return absl::AbortedError("Rotation property transaction failed: " + reason);
  hm::preview::RotationFrameFence fence{epoch.authorization_id, std::nullopt};
  if (!fixed->empty()) {
    const auto* cropper = contexts.front()->pipeline.common_elements.hmplaycropper_bin.playcropper;
    gdouble left = 0, right = 0;
    g_object_get(
        const_cast<GstElement*>(cropper),
        "fixed-edge-rotation-angle-left",
        &left,
        "fixed-edge-rotation-angle-right",
        &right,
        nullptr);
    const float expected_left = static_cast<float>(controls.at("Left_Fixed_Edge_Rotation_Angle_x10") / 10.0);
    const float expected_right = static_cast<float>(controls.at("Right_Fixed_Edge_Rotation_Angle_x10") / 10.0);
    if (static_cast<float>(left) != expected_left || static_cast<float>(right) != expected_right)
      return absl::AbortedError("Rotation crop readback did not match the applied values");
    fence.angles = std::make_pair(expected_left, expected_right);
  }
  return web_preview_->RearmRotation(std::move(fence));
}

void PipelineApplication::publish_web_preview_capability() {
  if (!web_preview_ || web_preview_->identity().stage != current_stage_ ||
      web_preview_->identity().topology != inspector_topology_generation_)
    return;
  const auto rotation_status = initialize_web_rotation_controls();
  if (!rotation_status.ok()) {
    g_printerr("Could not initialize live Rotation: %s\n", rotation_status.ToString().c_str());
    return_value_ = -1;
    quit_ = TRUE;
    if (main_loop_)
      g_main_loop_quit(main_loop_);
    return;
  }
  // Completed calibration playback uses the same file/preview seek path.
  // Active solves are still rejected by seek_runtime_impl before any mutation.
  const bool seek = current_stage_ == 0 && runtime_seek_is_local_render_only();
  g_print("HSTREAM_PREVIEW_PRESENTATION %s\n", web_preview_->Capability(preview_overlay_state_, seek).c_str());
  if (web_rotation_) {
    const hm::preview::WebRotationControlsRequest request{web_preview_->identity(), "0", {}, true};
    g_print(
        "HSTREAM_WEB_ROTATION_CONTROLS %s\n",
        hm::preview::WebRotationControlsReply(
            request, "state", "", web_rotation_->controls(), web_preview_->operation(), web_rotation_->suppressed())
            .c_str());
  }
  if (!stitching_calibration_only_ && current_stage_ == 0) {
    web_preview_->SetPlayerDrawingLayers(current_player_drawing_layers());
    const hm::preview::WebPlayerDrawingRequest drawing{web_preview_->identity(), "0", 0, true};
    g_print(
        "HSTREAM_WEB_PLAYER_DRAWING %s\n",
        hm::preview::WebPlayerDrawingReply(drawing, "state", "", current_player_drawing_layers()).c_str());
    if (web_camera_controls_) {
      const hm::preview::WebCameraControlsRequest camera{web_preview_->identity(), "0", {}, false, true};
      g_print(
          "HSTREAM_WEB_CAMERA_CONTROLS %s\n",
          hm::preview::WebCameraControlsReply(camera, "state", "", web_camera_controls_).c_str());
    }
    const hm::preview::WebScoreboardRequest scoreboard{web_preview_->identity(), "0", "query", ""};
    g_print(
        "HSTREAM_WEB_SCOREBOARD %s\n",
        hm::preview::WebScoreboardReply(scoreboard, "state", "", current_scoreboard_position()).c_str());
  }
  std::fflush(stdout);
}

absl::Status PipelineApplication::configure_preview_overlay_producers(
    const std::vector<std::shared_ptr<HmApp>>& app_contexts) {
  preview_overlay_producers_.clear();
  preview_overlay_probe_flags_.store(0, std::memory_order_release);
  const bool diagnostics =
      web_preview_ || ui_preview_window_ids_.count("program") || ui_preview_window_ids_.count("stitched");
  if (!diagnostics)
    return absl::OkStatus();
  for (const auto& app : app_contexts) {
    auto* producer = app->pipeline.dsplaytracker_bin.elem_dsplaytracker;
    if (producer) {
      preview_overlay_producers_.push_back(producer);
      continue;
    }
    auto* source = hm::gst::SelectTrackedPreviewSource(
        app->pipeline.dsplaytracker_bin.bin,
        app->pipeline.common_elements.player_analytics,
        app->pipeline.common_elements.tracker_bin.bin);
    if (!source)
      source = app->pipeline.hmstitcher_bin.elem_hmstitcher;
    const char* pad = "src";
    if (!source) {
      source = app->pipeline.common_elements.hmplaycropper_bin.playcropper;
      pad = "sink";
    }
    if (!hm::preview_overlay::ConfigureTrackColorProducer(source, false, &preview_overlay_probe_flags_, pad))
      return absl::InternalError("Could not install the shared post-tracker preview overlay producer");
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::configure_source_preview_sinks(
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
            app_contexts.front()->configurator().config()["runtime"]["resolved_gpu_memory_profile"].as<std::string>() ==
                "low"));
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
      // Source drains retain their existing one-frame input queue before
      // scaling; the other preview queues retain only scaled output frames.
      g_object_set(
          G_OBJECT(queue),
          "leaky",
          realtime ? 0 : 2,
          "max-size-buffers",
          channel.rfind("source", 0) == 0 ? 1U : pool_frames,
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

/*
struct CameraConnection {
  int sensor_id{0};
  int i2c_bus{0};
  int width{0};
  int height{0};
  int fps_n{0};
  int fps_d{0};
};
*/
absl::Status PipelineApplication::auto_focus_cameras(const std::vector<std::shared_ptr<HmApp>>& app_contexts) const {
  std::vector<hm::camera::CameraConnection> cameras;
  std::set<int> sensors, bus;
  for (const auto& app : app_contexts) {
    for (size_t i = 0; i < app->config.num_source_sub_bins; ++i) {
      const NvDsSourceConfig src_config = app->config.multi_source_config[i];
      if (!src_config.enable) {
        assert(false);
        continue;
      }
      if (src_config.type != NV_DS_SOURCE_CAMERA_CSI) {
        continue;
      }
      // Assert no duplicates
      assert(sensors.emplace(src_config.camera_csi_sensor_id).second);
      assert(bus.emplace(src_config.camera_i2c_bus).second);
      cameras.emplace_back(
          hm::camera::CameraConnection{
              .sensor_id = src_config.camera_csi_sensor_id,
              .i2c_bus = src_config.camera_i2c_bus,
              .width = src_config.camera_width,
              .height = src_config.camera_height,
              .fps_n = src_config.camera_fps_n,
              .fps_d = src_config.camera_fps_d,
          });
    }
  }
  if (cameras.empty()) {
    return absl::OkStatus();
  }
  return hm::camera::auto_focus_cameras(cameras, /*verbose=*/false, /*force=*/force_reconfigure_);
}

absl::Status PipelineApplication::createMainLoop(
    std::vector<std::shared_ptr<HmApp>>& app_contexts,
    std::map<int, Window>& windows,
    CleanupStack& cleanup_stack) {
  // Section 3: Create main loop and initialize display/windows.
  main_loop_ = g_main_loop_new(nullptr, FALSE);
  cleanup_stack.push([this] {
    if (main_loop_) {
      g_main_loop_unref(main_loop_);
      main_loop_ = nullptr;
    }
  });

  const uint64_t main_loop_generation = ++main_loop_generation_;
  if (rink_mask_prepared_ && rink_mask_preparation_ == RinkMaskPreparation::kNone)
    rink_mask_playback_restart_generation_ = main_loop_generation;
  cleanup_stack.push([this, main_loop_generation] {
    if (rink_mask_playback_restart_generation_ == main_loop_generation)
      rink_mask_playback_restart_generation_ = 0;
  });
  cleanup_stack.push([this, main_loop_generation] { cancel_stitch_frame_rewind(main_loop_generation); });

  std::vector<AppCtx*> stage_calibration_contexts;
  for (const auto& context : app_contexts) {
    if (context && context->configurator().stitching_calibration_required()) {
      one_pass_calibration_contexts_.insert(context.get());
      stage_calibration_contexts.push_back(context.get());
    }
  }
  cleanup_stack.push([this, stage_calibration_contexts] {
    for (AppCtx* context : stage_calibration_contexts) {
      one_pass_calibration_contexts_.erase(context);
    }
  });

  _intr_setup();
  const bool calibration_active = std::any_of(app_contexts.begin(), app_contexts.end(), [this](const auto& context) {
    return context && context->configurator().stitching_calibration_required() &&
        stitch_frame_rewound_contexts_.count(context.get()) == 0;
  });
  bool configure_only_active = false;
  try {
    configure_only_active = std::any_of(app_contexts.begin(), app_contexts.end(), [](const auto& context) {
      return context && hm::get_node_value(context->configurator().config(), "pipeline.hmstitcher.enable", false) &&
          hm::get_node_value(context->configurator().config(), "pipeline.hmstitcher.configure-only", false);
    });
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError("Invalid configure-only stitching setting: " + std::string(error.what()));
  }
  stitch_frame_calibration_active_.store(calibration_active, std::memory_order_release);
  stitching_configure_only_active_.store(configure_only_active, std::memory_order_release);
  cleanup_stack.push([this] { stitching_configure_only_active_.store(false, std::memory_order_release); });
  reset_playback_timing_state(current_stage_);
  const guint interrupt_timer = g_timeout_add(400, check_for_interrupt_static, nullptr);
  cleanup_stack.push([interrupt_timer] {
    if (GSource* source = g_main_context_find_source_by_id(nullptr, interrupt_timer))
      g_source_destroy(source);
  });

  auto owned_windows = std::make_shared<std::set<Window>>();
  cleanup_stack.push([this, contexts = app_contexts, stage = current_stage_, owned_windows] {
    begin_pipeline_recreation();
    if (web_preview_)
      web_preview_->Stop();
    preview_routes_.forget_routes();
    ui_preview_channels_.clear();
    for (const auto& context : contexts) {
      if (!context) {
        continue;
      }
      if (context->return_value == -1) {
        return_value_ = -1;
      }
      process_clock_paused_.erase(
          std::remove_if(
              process_clock_paused_.begin(),
              process_clock_paused_.end(),
              [&](const auto& paused) { return paused.lock() == context; }),
          process_clock_paused_.end());
      hm::diagnostics::Breadcrumb("pipeline", "destroy");
      destroy_pipeline(context.get());
    }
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
    end_pipeline_recreation();
  });
  // This cleanup is pushed after pipeline destruction so it runs first. A
  // pending recreation worker owns the reused AppCtx, so it must finish before
  // the ordinary stage cleanup destroys that pipeline a final time.
  cleanup_stack.push([this, contexts = app_contexts] {
    runtime_seek_shutdown_requested_ = true;
    if (runtime_seek_recreation_thread_.joinable()) {
      runtime_seek_recreation_thread_.join();
    }
    dispatch_runtime_seek_recreation_completion();
    runtime_seek_recreation_active_.store(false, std::memory_order_release);
    if (!runtime_seek_pending_) {
      return;
    }
    const bool pending_context_is_stopping = std::any_of(contexts.begin(), contexts.end(), [this](const auto& context) {
      return context && context.get() == runtime_seek_pending_->app_ctx;
    });
    if (pending_context_is_stopping) {
      finish_runtime_seek("failed", "pipeline-stopped");
    }
  });

  // Check the effective nvinfer settings after graph cleanup has been armed
  // and before any graph can preroll its first source buffer.
  for (const auto& app : app_contexts) {
    auto* detector = app->pipeline.common_elements.primary_gie_bin.primary_gie;
    if (!detector || app->config.primary_gie_config.plugin_type != NV_DS_GIE_PLUGIN_INFER)
      continue;
    guint gpu_id{};
    gboolean tensor_input{};
    g_object_get(detector, "gpu-id", &gpu_id, "input-tensor-meta", &tensor_input, nullptr);
    if (!tensor_input && !checked_detector_gpus_.count(gpu_id)) {
      HM_RETURN_IF_ERROR(hm::pipeline::CheckDetectorPreprocessing(gpu_id));
      checked_detector_gpus_.insert(gpu_id);
    }
  }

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

  for (guint i = 0; i < app_contexts.size(); i++) {
#if defined(__aarch64__)
    auto pause_status = pause_pipeline_for_model_initialization(app_contexts[i].get(), &cintr_);
    if (!pause_status.ok()) {
      if (absl::IsCancelled(pause_status)) {
        quit_ = TRUE;
        return absl::OkStatus();
      }
      NVGSTDS_ERR_MSG_V("Failed to set pipeline to PAUSED");
      return pause_status;
    }
#endif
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
#if !defined(__aarch64__)
    int current_device = -1;
    cudaGetDevice(&current_device);
    struct cudaDeviceProp prop;
    cudaGetDeviceProperties(&prop, current_device);
    if (!prop.integrated && !g_getenv("HM_TEST_CONCURRENT_STITCHING_CALIBRATION")) {
      auto pause_status = pause_pipeline_for_model_initialization(app_contexts[i].get(), &cintr_);
      if (!pause_status.ok()) {
        if (absl::IsCancelled(pause_status)) {
          quit_ = TRUE;
          return absl::OkStatus();
        }
        NVGSTDS_ERR_MSG_V("Failed to set pipeline to PAUSED");
        return pause_status;
      }
    }
#endif
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::stopPipeline(std::shared_ptr<HmApp> app_context) const {
  if (!app_context) {
    return absl::OkStatus();
  }
  GstElement* pipeline = app_context->pipeline.pipeline;
  if (!pipeline) {
    return absl::OkStatus();
  }
  if (web_preview_)
    web_preview_->Stop();
  if (one_pass_calibration_contexts_.count(app_context.get()) != 0) {
    // A one-pass generation has no complete downstream stream to finalize
    // until calibration posts its completion message. On interruption, discard
    // that generation directly; waiting for EOS behind a synchronous feature
    // or rink-mask calculation can only time out and there is no valid archive
    // to preserve yet.
    GstElement* stitcher = app_context->pipeline.hmstitcher_bin.elem_hmstitcher;
    if (stitcher) {
      g_object_set(G_OBJECT(stitcher), "cancel-pending-work", TRUE, nullptr);
    }
    app_context->eos_received = TRUE;
    if (!stop_pipeline_gracefully(app_context.get(), 5 * GST_SECOND)) {
      return absl::InternalError("Interrupted calibration pipeline could not be stopped");
    }
    return absl::OkStatus();
  }
  if (!stop_pipeline_gracefully(app_context.get(), 5 * GST_SECOND)) {
    return absl::DeadlineExceededError(
        "Pipeline did not finalize EOS before stopping; encoded output may be incomplete");
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::playPipelines(
    std::vector<std::shared_ptr<HmApp>>& app_contexts,
    CleanupStack& cleanup_stack) {
  absl::Status status;
  for (guint i = 0; i < app_contexts.size(); i++) {
    const uint64_t initial_position_ns = initial_pipeline_position_ns(app_contexts[i].get());
    status = app_contexts[i]->configurator().post_config_pipeline(
        app_contexts[i]->pipeline, app_contexts[i]->config, initial_position_ns);
    if (!status.ok()) {
      hm::diagnostics::Log("pipeline-error", status.ToString());
      std::cerr << status << std::endl;
      g_print("\npipeline post-configuration failed.\n");
      return absl::InternalError("pipeline post-configuration failed");
    }
    // The stage begins before the state change: a batch that beats the
    // announcement below still ends it.
    startup_stages().Begin(StartupStages::kFrames);
    if (GstElement* mux = app_contexts[i]->pipeline.multi_src_bin.streammux) {
      if (GstPad* batches = gst_element_get_static_pad(mux, "src")) {
        gst_pad_add_probe(
            batches,
            static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST),
            report_first_batch,
            nullptr,
            nullptr);
        gst_object_unref(batches);
      }
    }
    if (gst_element_set_state(app_contexts[i]->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
      g_print("\ncan't set pipeline to playing state.\n");
      return absl::InternalError("can't set pipeline to playing state");
    }
    set_uri_playlist_waits_paused(&app_contexts[i]->pipeline.multi_src_bin, FALSE);
    emit_ui_startup("frames", "Pipeline is running; waiting for the first processed frame");
    cleanup_stack.push([this, app_ctx = app_contexts[i]]() {
      auto status = stopPipeline(std::move(app_ctx));
      if (!status.ok()) {
        hm::diagnostics::Log("pipeline-error", status.ToString());
        std::cerr << status << std::endl;
      }
    });
    if (dump_pipeline_dot_) {
      hm::save_dot_file(app_contexts[i]->pipeline.pipeline, GST_DEBUG_GRAPH_SHOW_ALL, "pipeline_running");
    }
    if (app_contexts[i]->config.pipeline_recreate_sec) {
      AppCtx* app_ctx = app_contexts[i].get();
      app_ctx->pipeline_recreate_source_id =
          g_timeout_add_seconds(app_ctx->config.pipeline_recreate_sec, recreate_pipeline_thread_func_static, app_ctx);
      if (app_ctx->pipeline_recreate_source_id == 0) {
        return absl::InternalError("could not schedule periodic pipeline recreation");
      }
      // This source belongs to the stage's default main context. Remove it
      // before stopPipeline or AppCtx destruction so a later stage's loop can
      // never dispatch a callback with the previous stage's raw pointer.
      cleanup_stack.push([this, context = app_contexts[i]] {
        const guint source_id = context->pipeline_recreate_source_id;
        context->pipeline_recreate_source_id = 0;
        if (source_id == 0) {
          return;
        }
        GMainContext* main_context = main_loop_ ? g_main_loop_get_context(main_loop_) : g_main_context_default();
        if (GSource* source = g_main_context_find_source_by_id(main_context, source_id)) {
          g_source_destroy(source);
          if (g_getenv("HM_TEST_VERIFY_PIPELINE_RECREATE_SOURCE_CLEANUP")) {
            g_print("HSTREAM_PIPELINE_RECREATE_TIMER status=cancelled source_id=%u\n", source_id);
          }
        }
      });
    }
  }

  publish_inspector_topology();
  print_runtime_commands();
  changemode(1);
  const guint event_timer = g_timeout_add(40, event_thread_func_static, nullptr);
  cleanup_stack.push([event_timer] {
    if (GSource* source = g_main_context_find_source_by_id(nullptr, event_timer))
      g_source_destroy(source);
  });
  if (g_getenv("HM_TEST_INJECT_STITCHING_CALIBRATION_ERROR") || g_getenv("HM_TEST_INJECT_STITCHING_CALIBRATION_EOS")) {
    g_idle_add(inject_stitching_calibration_error_static, nullptr);
  }
  if (!ui_preview_channels_.empty()) {
    // Re-arm the initial channel directly after PLAYING. Startup must not race
    // an external command against installation of the GLib stdin poll.
    const std::string channel = hm::pipeline_internal::preview_channel_for_pipeline_start(
        preview_routes_.selected_channel(), initial_ui_preview_channel_, preview_routes_.explicitly_disabled());
    const guint64 generation = preview_routes_.operation_generation() + 1;
    emit_preview_protocol(
        "HSTREAM_PREVIEW_RUNTIME status=ready channel=%s generation=%" G_GUINT64_FORMAT "\n",
        channel.c_str(),
        generation);
    set_preview_active_runtime(channel, generation);
  }
  hm::diagnostics::Breadcrumb("pipeline", "enter main loop");
  g_main_loop_run(main_loop_);
  hm::diagnostics::Breadcrumb("pipeline", "leave main loop");
  // Reported if another pass follows, when its configuration begins: the
  // graceful stop below, the destruction of this graph and the reload.
  startup_stages().Begin("teardown");
  if (clip_length_ns()) {
    const bool natural_source_eos = std::all_of(
        app_contexts.begin(), app_contexts.end(), [](const auto& context) { return context && context->eos_received; });
    // A bounded source that delivered its last pair reached the boundary, whether the stop or the end of a
    // recording that is exactly as long came first.
    const char* reason = clip_end_boundary_reached_.load(std::memory_order_acquire) || bounded_playback_delivered()
        ? "end-boundary"
        : natural_source_eos ? "source-eos"
                             : "interrupted";
    g_print("HSTREAM_CLIP_RESULT reason=%s\n", reason);
    std::fflush(stdout);
  }
  if (player_frame_scan_) {
    // Inspect natural EOS before graceful shutdown synthesizes EOS for a user
    // stop. Only the inferred boundary frame can complete a timed scan.
    player_scan_natural_eos_ = std::all_of(
        app_contexts.begin(), app_contexts.end(), [](const auto& context) { return context->eos_received; });
    player_scan_clean_completion_ = hm::pipeline::PlayerFrameScanCompletedCleanly(
        player_frame_scan_->progress(),
        player_scan_interrupted_,
        std::all_of(
            app_contexts.begin(), app_contexts.end(), [](const auto& context) { return context->eos_received; }));
  }
  changemode(0);

  // No path may stop or inspect the reused AppCtx while the reconstruction
  // worker owns it. Most stop requests stay in the loop until publication;
  // this is the final backstop for an unexpected loop quit from another
  // source or a future stop condition.
  if (runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
    runtime_seek_shutdown_requested_ = true;
    if (runtime_seek_pending_) {
      finish_runtime_seek("failed", "pipeline-stopped");
    }
    if (runtime_seek_recreation_thread_.joinable()) {
      runtime_seek_recreation_thread_.join();
    }
    dispatch_runtime_seek_recreation_completion();
  }
  if (runtime_seek_pending_) {
    finish_runtime_seek("failed", "pipeline-stopped");
  }
  // Quiesce every streaming/X reader before final EOS/state teardown. Keep
  // the fence raised through stage cleanup, which releases the last element
  // references before clearing it.
  begin_pipeline_recreation();

  // Finalize muxers before reporting success or allowing cleanup to set the
  // pipeline to NULL. In particular, a UI Stop/SIGINT must leave a playable
  // archive rather than a truncated container that merely came from exit 0.
  for (const std::shared_ptr<HmApp>& app_context : app_contexts) {
    const absl::Status stop_status = stopPipeline(app_context);
    if (!stop_status.ok()) {
      std::cerr << stop_status << std::endl;
      return_value_ = -1;
    }
  }

  // Bus errors are recorded on their individual AppCtx instances. Cleanup used
  // to copy those values into return_value_, but cleanup runs only after this
  // method returns, so a failed pipeline was announced as successful and the
  // process exited zero. Aggregate the results while every context is still
  // alive and before deciding the run status.
  for (const std::shared_ptr<HmApp>& app_context : app_contexts) {
    if (app_context && app_context->return_value != 0) {
      return_value_ = -1;
    }
  }

  if (return_value_ != 0)
    status = absl::InternalError("App run failed");
  else
    g_print("App run successful\n");

  return status;
}

absl::Status PipelineApplication::waitForPipelinesStopped(std::vector<std::shared_ptr<HmApp>>& app_contexts) const {
  for (auto app_ctx : app_contexts) {
    if (!app_ctx) {
      continue;
    }
    if (!app_ctx->pipeline.pipeline) {
      continue;
    }
    hm::waitForPipelineStop(app_ctx->pipeline.pipeline);
  }
  return absl::OkStatus();
}

template <typename E_TYPE>
absl::StatusOr<std::vector<std::set<E_TYPE>>> parse_types(
    const std::string type_name,
    char** enable_args,
    const std::function<std::optional<E_TYPE>(const std::string&)>& type_from_string_fn) {
  if (!enable_args || !*enable_args) {
    return std::vector<std::set<E_TYPE>>{};
  }
  auto trim_ascii = [](std::string s) {
    auto is_space = [](unsigned char c) { return std::isspace(c); };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), is_space));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), is_space).base(), s.end());
    return s;
  };
  std::vector<std::set<E_TYPE>> stage_enabled_types;
  for (size_t i = 0, n = g_strv_length(enable_args); i < n; ++i) {
    // Individual items can split by a comma
    std::vector<std::string> p_each = absl::StrSplit(enable_args[i], ',');
    stage_enabled_types.emplace_back();
    for (const std::string& stype : p_each) {
      const std::string token = trim_ascii(stype);
      if (token.empty()) {
        continue;
      }
      if (std::all_of(token.begin(), token.end(), [](unsigned char c) { return std::isdigit(c); })) {
        E_TYPE type = static_cast<E_TYPE>(std::stoi(token.c_str()));
        if (!type) {
          return absl::InvalidArgumentError(TO_STRING("Invalid " << type_name << " type " << token));
        }
        stage_enabled_types.rbegin()->emplace(type);
      } else {
        auto type_enum = type_from_string_fn(token);
        if (!type_enum) {
          return absl::InvalidArgumentError(TO_STRING("Invalid " << type_name << " type " << token));
        }
        stage_enabled_types.rbegin()->emplace(*type_enum);
      }
    }
  }
  return stage_enabled_types;
}

//------------------------------------------------------------------------------
// Main run function.
//------------------------------------------------------------------------------
absl::Status PipelineApplication::run(int argc, char* argv[]) {
  const char* failure_binding = g_getenv(hm::stitching::failure::kBindingEnvironment);
  failure_binding_ = failure_binding && hm::stitching::failure::HexIdentity(failure_binding, 64) ? failure_binding : "";
  failure_generation_ = 0;
  gchar* invocation = g_uuid_string_random();
  failure_invocation_ = invocation;
  g_free(invocation);
  failure_invocation_.erase(
      std::remove(failure_invocation_.begin(), failure_invocation_.end(), '-'), failure_invocation_.end());
  // Library callers get the same fail-closed launch-only validation as main.
  try {
    (void)hm::preview::ProcessCapturePlan();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(error.what());
  }
  absl::Status status = absl::OkStatus();
  GError* error = nullptr;
  char* output_label{nullptr};
  char* start_time{nullptr};
  char* clip_end_time{nullptr};
  char* stitch_frame_time{nullptr};
  std::vector<std::string> normalized_args = normalize_cli_args(argc, argv);
  std::vector<char*> normalized_argv = make_mutable_argv(normalized_args);
  int normalized_argc = static_cast<int>(normalized_argv.size());

  CleanupStack global_cleanup_stack;
  char** pipline_options{nullptr};
  global_cleanup_stack.push([&output_label] { g_free(output_label); });
  GOptionEntry entries[] = {
      {"require-telemetry-replay",
       0,
       0,
       G_OPTION_ARG_NONE,
       &require_telemetry_replay_,
       "Require historical observation replacement support",
       nullptr},
      {"output-label", 0, 0, G_OPTION_ARG_STRING, &output_label, "Optional output artifact label", "LABEL"},
      {"label", 0, 0, G_OPTION_ARG_STRING, &output_label, "Alias for --output-label", "LABEL"},
      {"version", 'v', 0, G_OPTION_ARG_NONE, &print_version_, "Print DeepStreamSDK version", nullptr},
      {"show", 0, 0, G_OPTION_ARG_NONE, &show_, "Enable render sink output", nullptr},
      {"encode-job",
       0,
       0,
       G_OPTION_ARG_NONE,
       &encode_job_,
       "Require headless MP4 file output; Program jobs default to DriveGPT capture",
       nullptr},
      {"show-stitching",
       0,
       0,
       G_OPTION_ARG_DOUBLE,
       &show_stitching_scale_,
       "Show hmstitcher display output (`0` disables, `N` scales render window)",
       "RATIO"},
      {"show-playtracker",
       0,
       0,
       G_OPTION_ARG_DOUBLE,
       &show_playtracker_scale_,
       "Show ds-playtracker display output (`0` disables, `N` scales render window)",
       "RATIO"},
      {"show-scaled",
       0,
       0,
       G_OPTION_ARG_DOUBLE,
       &show_scaled_scale_,
       "Scale final render window for --show (`0` disables, `N` is scale ratio)",
       "RATIO"},
      {"render-window-id",
       0,
       0,
       G_OPTION_ARG_INT64,
       &render_window_id_,
       "Native X11 window id to use for the render sink instead of creating a DeepStream window",
       "XID"},
      {"headless-render-video",
       0,
       0,
       G_OPTION_ARG_NONE,
       &headless_render_video_,
       "Replace render-type video output with an unsynchronized fakesink while retaining render audio routing",
       nullptr},
      {"render-realtime",
       0,
       0,
       G_OPTION_ARG_NONE,
       &ui_preview_realtime_,
       "Play local video and audio at normal speed without dropping late video frames (also paces processing)",
       nullptr},
      {"ui-preview-realtime",
       0,
       G_OPTION_FLAG_HIDDEN,
       G_OPTION_ARG_NONE,
       &ui_preview_realtime_,
       "Alias for --render-realtime",
       nullptr},
      {"stitching-calibration-only",
       0,
       0,
       G_OPTION_ARG_NONE,
       &stitching_calibration_only_,
       "Build a stitching-only graph without Program detection, tracking, field-mask, crop, or overlay stages",
       nullptr},
      {"benchmark-detection",
       0,
       0,
       G_OPTION_ARG_NONE,
       &benchmark_detection_,
       "Measure the detector on stitched frames: the stitching-only graph plus primary inference into a fake sink",
       nullptr},
      {"stitching-calibration-with-ice-mask",
       0,
       0,
       G_OPTION_ARG_NONE,
       &stitching_calibration_with_ice_mask_,
       "Prepare the baseline rink mask during stitching-only calibration",
       nullptr},
      {"stitching-materialize-selected-frames",
       0,
       0,
       G_OPTION_ARG_NONE,
       &stitching_materialize_selected_frames_,
       "Capture and verify a frozen selected-frame bundle without solving calibration",
       nullptr},
      {"stitching-player-scan-output",
       0,
       0,
       G_OPTION_ARG_FILENAME,
       &stitching_player_scan_output_,
       "Analyze rink-filtered people and write a frame-selection report",
       "PATH"},
      {"stitching-player-scan-reference",
       0,
       0,
       G_OPTION_ARG_STRING,
       &stitching_player_scan_reference_,
       "Signed calibration reference for a bounded player scan that wraps at EOS",
       "TIME"},
      {"stitching-player-scan-playback-start",
       0,
       0,
       G_OPTION_ARG_STRING,
       &stitching_player_scan_playback_start_,
       "Frozen Playback start to resume at after the player scan reaches EOS",
       "TIME"},
      {"int8-sample-output",
       0,
       0,
       G_OPTION_ARG_FILENAME,
       &int8_sample_output_,
       "Capture bounded stitched INT8 calibration images across the recording",
       "DIRECTORY"},
      {"int8-sample-count", 0, 0, G_OPTION_ARG_INT, &int8_sample_count_, "Number of INT8 samples (16..256)", "COUNT"},
      {"int8-sample-width",
       0,
       0,
       G_OPTION_ARG_INT,
       &int8_sample_width_,
       "Detector input width for bounded sampling",
       "PIXELS"},
      {"int8-sample-height",
       0,
       0,
       G_OPTION_ARG_INT,
       &int8_sample_height_,
       "Detector input height for bounded sampling",
       "PIXELS"},
      {"stitching-player-scan-interval-ms",
       0,
       0,
       G_OPTION_ARG_INT,
       &stitching_player_scan_interval_ms_,
       "Player scan sample cadence in milliseconds",
       "MS"},
      {"stitching-player-scan-frame-count",
       0,
       0,
       G_OPTION_ARG_INT,
       &stitching_player_scan_frame_count_,
       "Number of reference pairs to select, including the anchor",
       "COUNT"},
      {"ui-preview-windows",
       0,
       0,
       G_OPTION_ARG_CALLBACK,
       (gpointer) + [](const gchar*, const gchar* value, gpointer data, GError** error) -> gboolean {
         auto* app = static_cast<PipelineApplication*>(data);
         std::map<std::string, guint64> parsed;
         std::set<guint64> window_ids;
         for (absl::string_view part : absl::StrSplit(value ? value : "", ',')) {
           const size_t separator = part.find(':');
           if (separator == absl::string_view::npos) {
             g_set_error(
                 error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --ui-preview-windows entry: %s", value);
             return FALSE;
           }
           std::string channel(part.substr(0, separator));
           std::string id_text(part.substr(separator + 1));
           channel.erase(
               std::remove_if(channel.begin(), channel.end(), [](unsigned char c) { return std::isspace(c); }),
               channel.end());
           id_text.erase(
               std::remove_if(id_text.begin(), id_text.end(), [](unsigned char c) { return std::isspace(c); }),
               id_text.end());
           const bool valid_channel = channel == "program" || channel == "stitched" ||
               (channel.rfind("source", 0) == 0 && channel.size() > 6 &&
                std::all_of(channel.begin() + 6, channel.end(), [](unsigned char c) { return std::isdigit(c); }));
           if (!valid_channel || id_text.empty() ||
               !std::all_of(id_text.begin(), id_text.end(), [](unsigned char c) { return std::isdigit(c); })) {
             g_set_error(
                 error,
                 G_OPTION_ERROR,
                 G_OPTION_ERROR_BAD_VALUE,
                 "Invalid --ui-preview-windows entry: %s",
                 std::string(part).c_str());
             return FALSE;
           }
           errno = 0;
           gchar* end = nullptr;
           const guint64 window_id = g_ascii_strtoull(id_text.c_str(), &end, 10);
           if (errno == ERANGE || window_id == 0 || !end || *end != '\0' || parsed.count(channel) ||
               window_ids.count(window_id)) {
             g_set_error(
                 error,
                 G_OPTION_ERROR,
                 G_OPTION_ERROR_BAD_VALUE,
                 "Duplicate, zero, or invalid UI preview target: %s",
                 std::string(part).c_str());
             return FALSE;
           }
           parsed.emplace(channel, window_id);
           window_ids.insert(window_id);
         }
         if (parsed.empty()) {
           g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "--ui-preview-windows cannot be empty");
           return FALSE;
         }
         app->ui_preview_window_ids_ = std::move(parsed);
         return TRUE;
       },
       "GPU-native UI preview targets as logical-channel:XID pairs",
       "program:XID,stitched:XID,source0:XID,..."},
      {"web-preview-run-id",
       0,
       0,
       G_OPTION_ARG_CALLBACK,
       (gpointer) + [](const gchar*, const gchar* value, gpointer data, GError** error) -> gboolean {
         const std::string run = value ? value : "";
         if (!hm::preview::ValidWebPreviewRun(run)) {
           g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "--web-preview-run-id requires a UUID");
           return FALSE;
         }
         static_cast<PipelineApplication*>(data)->web_preview_run_id_ = run;
         return TRUE;
       },
       "Enable private selectable WebRTC preview for this supervisor-owned run",
       "UUID"},
      {"ui-preview-active",
       0,
       0,
       G_OPTION_ARG_CALLBACK,
       (gpointer) + [](const gchar*, const gchar* value, gpointer data, GError** error) -> gboolean {
         auto* app = static_cast<PipelineApplication*>(data);
         const std::string channel = value ? value : "";
         const bool valid = channel == "none" || channel == "program" || channel == "stitched" ||
             (channel.rfind("source", 0) == 0 && channel.size() > 6 &&
              std::all_of(channel.begin() + 6, channel.end(), [](unsigned char c) { return std::isdigit(c); }));
         if (!valid) {
           g_set_error(
               error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --ui-preview-active channel: %s", value);
           return FALSE;
         }
         app->initial_ui_preview_channel_ = channel;
         return TRUE;
       },
       "Initially active GPU-native UI preview channel",
       "CHANNEL"},
      {"source-render-window-ids",
       0,
       0,
       G_OPTION_ARG_CALLBACK,
       (gpointer) + [](const gchar*, const gchar* value, gpointer data, GError** error) -> gboolean {
         auto* app = static_cast<PipelineApplication*>(data);
         std::vector<guint64> parsed;
         for (absl::string_view part : absl::StrSplit(value ? value : "", ',')) {
           std::string token(part);
           token.erase(
               std::remove_if(token.begin(), token.end(), [](unsigned char c) { return std::isspace(c); }),
               token.end());
           if (token.empty()) {
             g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Empty XID in --source-render-window-ids");
             return FALSE;
           }
           if (!std::all_of(token.begin(), token.end(), [](unsigned char c) { return std::isdigit(c); })) {
             g_set_error(
                 error,
                 G_OPTION_ERROR,
                 G_OPTION_ERROR_BAD_VALUE,
                 "Invalid XID in --source-render-window-ids: %s",
                 token.c_str());
             return FALSE;
           }
           errno = 0;
           gchar* end = nullptr;
           const guint64 window_id = g_ascii_strtoull(token.c_str(), &end, 10);
           if (errno == ERANGE || window_id == 0 || !end || *end != '\0') {
             g_set_error(
                 error,
                 G_OPTION_ERROR,
                 G_OPTION_ERROR_BAD_VALUE,
                 "Invalid XID in --source-render-window-ids: %s",
                 token.c_str());
             return FALSE;
           }
           parsed.push_back(window_id);
         }
         app->source_render_window_ids_ = std::move(parsed);
         return TRUE;
       },
       "Comma-separated native X11 window ids for source camera previews",
       "XID,..."},
      {"stitch-rotate-degrees",
       0,
       0,
       G_OPTION_ARG_CALLBACK,
       (gpointer) + [](const gchar*, const gchar* value, gpointer data, GError** error) -> gboolean {
         auto* app = static_cast<PipelineApplication*>(data);
         double degrees = 0.0;
         if (!parse_finite_double(value, degrees)) {
           g_set_error(
               error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "Invalid --stitch-rotate-degrees value: %s", value);
           return FALSE;
         }
         app->stitch_rotate_degrees_ = degrees;
         app->stitch_rotate_degrees_set_ = TRUE;
         return TRUE;
       },
       "Rotate stitched panorama about its center after stitching",
       "DEGREES"},
      {"tiledtext", 0, 0, G_OPTION_ARG_NONE, &show_bbox_text_, "Display Bounding box labels in tiled mode", nullptr},
      {"dump-pipeline-dot",
       'd',
       0,
       G_OPTION_ARG_NONE,
       &dump_pipeline_dot_,
       "Dump graphviz dot file of pipeline",
       nullptr},
      {"version-all",
       0,
       0,
       G_OPTION_ARG_NONE,
       &print_dependencies_version_,
       "Print DeepStreamSDK and dependencies version",
       nullptr},
      {"gpu-id", 'x', 0, G_OPTION_ARG_INT, &override_gpu_id_, "Set the GPU id to use", nullptr},
      {"time-limit",
       't',
       0,
       G_OPTION_ARG_INT,
       &time_limit_seconds_,
       "Stop after processing this many seconds of video",
       "N"},
      {"clip-end-time",
       0,
       0,
       G_OPTION_ARG_STRING,
       &clip_end_time,
       "Stop a bounded run after output reaches this source time (HH:MM:SS[.mmm])",
       "TIME"},
      {"progress-ui",
       0,
       0,
       G_OPTION_ARG_NONE,
       &progress_ui_enabled_,
       "Enable HM-style full-screen terminal progress UI with status table, progress bar, log window, and graph",
       nullptr},
      {"progress-bar-lines",
       0,
       0,
       G_OPTION_ARG_INT,
       &progress_ui_lines_,
       "Number of log lines to show in --progress-ui",
       "N"},
      {"progress-ui-lines", 0, 0, G_OPTION_ARG_INT, &progress_ui_lines_, "Alias for --progress-bar-lines", "N"},
      {"progress-ui-refresh-ms",
       0,
       0,
       G_OPTION_ARG_INT,
       &progress_ui_refresh_ms_,
       "Minimum terminal refresh interval for --progress-ui",
       "MS"},
      {"progress-ui-start-threshold",
       0,
       0,
       G_OPTION_ARG_INT,
       &progress_ui_start_threshold_,
       "Perf updates to wait before drawing --progress-ui",
       "N"},
      {"progress-ui-graph",
       0,
       0,
       G_OPTION_ARG_NONE,
       &progress_ui_graph_,
       "Show the pipeline graph panel in --progress-ui",
       nullptr},
      {"progress-ui-no-graph",
       0,
       0,
       G_OPTION_ARG_NONE,
       &progress_ui_no_graph_,
       "Hide the pipeline graph panel in --progress-ui",
       nullptr},
      {"progress-ui-no-capture",
       0,
       0,
       G_OPTION_ARG_NONE,
       &progress_ui_no_capture_,
       "Do not capture terminal output into the --progress-ui log window",
       nullptr},
      {"options", 'p', 0, G_OPTION_ARG_FILENAME_ARRAY, &pipline_options, "Set arbitrary option(s)", nullptr},
      {"cfg-file", 'c', 0, G_OPTION_ARG_FILENAME_ARRAY, &cfg_files_, "Set the config file", "FILE"},
      {"settings-overlay",
       0,
       0,
       G_OPTION_ARG_FILENAME,
       &settings_overlay_,
       "Apply a bounded root YAML settings overlay for this run",
       "FILE"},
      {"enable-sources", 'e', 0, G_OPTION_ARG_FILENAME_ARRAY, &enable_sources_, "Enable Sources", nullptr},
      {"enable-sinks",
       'k',
       0,
       G_OPTION_ARG_FILENAME_ARRAY,
       &enable_sinks_,
       "Enable sinks: FAKE=discard, RENDER=display, ENCODE_FILE=write Program video, ENCODE_PROGRAM_4K_FILE=write 4K upload copy, "
       "ENCODE_PROGRAM_MOBILE_FILE=write an H.264 copy sized by video_out.program_mobile, "
       "ENCODE_STITCHED_FILE=write the pre-Program stitched canvas, RTSP/UDPSINK/RTMP=server sink "
       "(RTSP unless output-file starts with rtmp://; aliases enable the same sink type), WEBRTC=browser preview, "
       "RENDER_DRM=DRM display, MSG_CONV_BROKER=message broker",
       "SINK[,SINK...]"},
      {"game-id", 'g', 0, G_OPTION_ARG_FILENAME_ARRAY, &game_id_, "Game ID", nullptr},
      {"force-reconfigure", 'f', 0, G_OPTION_ARG_NONE, &force_reconfigure_, "Force reconfigure", nullptr},
      {"clean", 0, 0, G_OPTION_ARG_NONE, &clean_stitching_artifacts_, "Clean stitching artifacts and exit", nullptr},
      {"clean-from-control-points",
       0,
       0,
       G_OPTION_ARG_NONE,
       &clean_stitching_from_control_points_,
       "Clean control-point-dependent stitching artifacts and exit",
       nullptr},
      {"clean-expected-invalidation-id",
       0,
       0,
       G_OPTION_ARG_STRING,
       &clean_stitching_expected_invalidation_id_,
       "Apply stitching changes only if this invalidation is still current",
       "ID"},
      {"start-time", 's', 0, G_OPTION_ARG_STRING, &start_time, "Start time", nullptr},
      {"stitch-frame-time",
       0,
       0,
       G_OPTION_ARG_STRING,
       &stitch_frame_time,
       "Use the frame at this timestamp for one-pass stitching calibration",
       "[-]HH:MM:SS[.mmm]"},
      {"input-uri",
       'i',
       0,
       G_OPTION_ARG_FILENAME_ARRAY,
       &input_uris_,
       "Set the input uri (file://stream or rtsp://stream)",
       nullptr},
      {nullptr}};

  GOptionContext* ctx = g_option_context_new("Nvidia DeepStream Demo");
  auto cleanup_ctx = absl::MakeCleanup([ctx] {
    if (ctx) {
      g_option_context_free(ctx);
    }
  });
  GOptionGroup* group = g_option_group_new("abc", nullptr, nullptr, this, nullptr);
  g_option_group_add_entries(group, entries);
  g_option_context_set_main_group(ctx, group);
  g_option_context_add_group(ctx, gst_init_get_option_group());

  GST_DEBUG_CATEGORY_INIT(NVDS_APP, "NVDS_APP", 0, nullptr);

  char** normalized_argv_data = normalized_argv.data();
  if (!g_option_context_parse(ctx, &normalized_argc, &normalized_argv_data, &error)) {
    NVGSTDS_ERR_MSG_V("%s", error->message);
    return absl::InternalError(error->message);
  }

  if (benchmark_detection_) {
    if (stitching_calibration_only_ || stitching_calibration_with_ice_mask_ || stitching_materialize_selected_frames_ ||
        stitching_player_scan_output_ || int8_sample_output_ || force_reconfigure_ || clean_stitching_artifacts_ ||
        clean_stitching_from_control_points_ || clean_stitching_expected_invalidation_id_ || stitch_frame_time ||
        !ui_preview_window_ids_.empty() || !web_preview_run_id_.empty() || !source_render_window_ids_.empty() ||
        render_window_id_ || headless_render_video_ || encode_job_ || show_ || show_scaled_scale_ > 0 ||
        show_stitching_scale_ > 0 || show_playtracker_scale_ > 0 || ui_preview_realtime_ || time_limit_seconds_ <= 0)
      return absl::InvalidArgumentError(
          "The detection benchmark needs a time limit and cannot run calibration, cleanup, scans, previews, pacing "
          "or publication");
    // Everything Program adds after the detector is off, as in a stitching-only run.
    stitching_calibration_only_ = TRUE;
  }
  if (stitching_materialize_selected_frames_) {
    if (stitching_calibration_with_ice_mask_ || stitching_player_scan_output_ || int8_sample_output_ ||
        force_reconfigure_ || clean_stitching_artifacts_ || clean_stitching_from_control_points_ ||
        !ui_preview_window_ids_.empty() || encode_job_ || show_ || show_render_scale_ >= 0)
      return absl::InvalidArgumentError(
          "Frame materialization cannot run previews, publication, scans, masks or cleanup");
    if (!clean_stitching_expected_invalidation_id_ || !*clean_stitching_expected_invalidation_id_)
      return absl::InvalidArgumentError("Frame materialization requires --clean-expected-invalidation-id");
    stitching_calibration_only_ = TRUE;
  }

  if (int8_sample_output_) {
    global_cleanup_stack.push([this] {
      g_free(int8_sample_output_);
      int8_sample_output_ = nullptr;
    });
    if (!*int8_sample_output_ || stitching_calibration_only_ || stitching_player_scan_output_ || force_reconfigure_ ||
        clean_stitching_artifacts_ || clean_stitching_from_control_points_ || stitch_frame_time ||
        time_limit_seconds_ > 0 || start_time || !ui_preview_window_ids_.empty())
      return absl::InvalidArgumentError(
          "INT8 sampling requires completed stitching and the full recording without preview or time limits");
  }
  if (stitching_calibration_with_ice_mask_ && !stitching_calibration_only_)
    return absl::InvalidArgumentError("--stitching-calibration-with-ice-mask requires --stitching-calibration-only");
  if (stitching_player_scan_reference_ || stitching_player_scan_playback_start_) {
    global_cleanup_stack.push([this] {
      g_free(stitching_player_scan_reference_);
      g_free(stitching_player_scan_playback_start_);
      stitching_player_scan_reference_ = stitching_player_scan_playback_start_ = nullptr;
    });
    if (!stitching_player_scan_output_ || !stitching_player_scan_reference_ || !stitching_player_scan_playback_start_)
      return absl::InvalidArgumentError("A wrapped player scan requires reference, Playback start and report path");
    try {
      (void)hm::stitch_frame_time_to_nanoseconds(stitching_player_scan_reference_);
      if (hm::stitch_frame_time_to_nanoseconds(stitching_player_scan_playback_start_) < 0)
        return absl::InvalidArgumentError("Player scan Playback start must be nonnegative");
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError(error.what());
    }
  }
  if (stitching_player_scan_output_) {
    global_cleanup_stack.push([this] {
      g_free(stitching_player_scan_output_);
      stitching_player_scan_output_ = nullptr;
    });
    if (!*stitching_player_scan_output_ || stitching_calibration_only_ || force_reconfigure_ ||
        clean_stitching_artifacts_ || clean_stitching_from_control_points_ ||
        clean_stitching_expected_invalidation_id_ || stitch_frame_time || !ui_preview_window_ids_.empty() ||
        !hm::pipeline::PlayerFrameScanArgumentsInRange(
            time_limit_seconds_, stitching_player_scan_interval_ms_, stitching_player_scan_frame_count_))
      return absl::InvalidArgumentError(
          "Invalid player scan arguments: use a completed baseline, 2..16 frames and -t=1..300");
    for (const char* key :
         {"HSTREAM_CALIBRATION_PENDING", "HSTREAM_CALIBRATION_START_STAGE", "HSTREAM_CALIBRATION_INVALIDATION_ID"})
      g_unsetenv(key);
  }

  if (!web_preview_run_id_.empty() &&
      (!ui_preview_window_ids_.empty() || !source_render_window_ids_.empty() || render_window_id_ ||
       int8_sample_output_ || stitching_player_scan_output_))
    return absl::InvalidArgumentError("Selectable WebRTC preview cannot share Qt targets or offline sampling");
  if (!ui_preview_window_ids_.empty()) {
    if (!hm::gpu_preview::renderer_available() || !hm::gpu_preview::register_elements()) {
      return absl::FailedPreconditionError(
          "GPU-native embedded preview is unavailable on this platform; no CPU preview fallback was enabled");
    }
    if (initial_ui_preview_channel_ != "none" && !ui_preview_window_ids_.count(initial_ui_preview_channel_)) {
      return absl::InvalidArgumentError("--ui-preview-active must name a channel present in --ui-preview-windows");
    }
    preview_routes_.initialize_selection(initial_ui_preview_channel_, 1);
  }
  if (ui_preview_realtime_ && headless_render_video_)
    return absl::InvalidArgumentError("--render-realtime cannot be combined with --headless-render-video");
  if (headless_render_video_ || !ui_preview_window_ids_.empty())
    set_local_render_video(LocalRenderVideo::kEmbedded);
  else
    set_local_render_video(
        stitching_calibration_only_ ? LocalRenderVideo::kCalibrationWindow : LocalRenderVideo::kConfigured);

  constexpr const char* kCalibrationInvalidationEnvironment = "HSTREAM_CALIBRATION_INVALIDATION_ID";
  if (clean_stitching_expected_invalidation_id_ != nullptr) {
    if (*clean_stitching_expected_invalidation_id_ == '\0') {
      return absl::InvalidArgumentError("--clean-expected-invalidation-id requires a non-empty ID");
    }
    const char* runtime_invalidation_id = g_getenv(kCalibrationInvalidationEnvironment);
    if (runtime_invalidation_id != nullptr && *runtime_invalidation_id != '\0' &&
        g_strcmp0(runtime_invalidation_id, clean_stitching_expected_invalidation_id_) != 0) {
      return absl::InvalidArgumentError(
          "--clean-expected-invalidation-id conflicts with HSTREAM_CALIBRATION_INVALIDATION_ID");
    }
    if (!g_setenv(kCalibrationInvalidationEnvironment, clean_stitching_expected_invalidation_id_, /*overwrite=*/TRUE)) {
      return absl::InternalError("Unable to publish the stitching invalidation ID to runtime plugins");
    }
  } else {
    // The parsed CLI value is the single source of truth. Do not let an
    // inherited runtime-only token fence plugins differently from Configurator.
    g_unsetenv(kCalibrationInvalidationEnvironment);
  }

#ifndef IS_TEGRA
  if (render_window_id_ > 0) {
    const char* configured_sink = std::getenv("HM_RENDER_SINK");
    if (configured_sink != nullptr && *configured_sink != '\0' &&
        g_ascii_strcasecmp(configured_sink, "ximagesink") != 0 && g_ascii_strcasecmp(configured_sink, "ximage") != 0) {
      g_printerr(
          "Ignoring HM_RENDER_SINK=%s because --render-window-id requires the stable ximagesink X11 embedding "
          "path\n",
          configured_sink);
    }
    ::setenv("HM_RENDER_SINK", "ximagesink", 1);
  }
#endif

  if (print_version_) {
    g_print(
        "deepstream-app version %d.%d.%d\n", NVDS_APP_VERSION_MAJOR, NVDS_APP_VERSION_MINOR, NVDS_APP_VERSION_MICRO);
    nvds_version_print();
    return status;
  }

  if (print_dependencies_version_) {
    g_print(
        "deepstream-app version %d.%d.%d\n", NVDS_APP_VERSION_MAJOR, NVDS_APP_VERSION_MINOR, NVDS_APP_VERSION_MICRO);
    nvds_version_print();
    nvds_dependencies_version_print();
    return status;
  }

  if (start_time) {
    explicit_start_time_ = true;
    const auto parsed_start_time = parse_time_option("--start-time", start_time);
    const auto nearest_start_time = parse_nearest_time_option("--start-time", start_time);
    g_free(start_time);
    if (!parsed_start_time.ok() || !nearest_start_time.ok()) {
      if (stitch_frame_time)
        g_free(stitch_frame_time);
      return parsed_start_time.ok() ? nearest_start_time.status() : parsed_start_time.status();
    }
    start_time_ns_ = *parsed_start_time;
    start_time_nearest_ns_ = *nearest_start_time;
  }
  if (clip_end_time) {
    const auto parsed_clip_end_time = parse_time_option("--clip-end-time", clip_end_time);
    const auto nearest_clip_end_time = parse_nearest_time_option("--clip-end-time", clip_end_time);
    g_free(clip_end_time);
    if (!parsed_clip_end_time.ok() || !nearest_clip_end_time.ok()) {
      return parsed_clip_end_time.ok() ? nearest_clip_end_time.status() : parsed_clip_end_time.status();
    }
    if (*parsed_clip_end_time == 0) {
      return absl::InvalidArgumentError("--clip-end-time must be positive");
    }
    clip_end_time_ns_ = *parsed_clip_end_time;
    clip_end_time_nearest_ns_ = *nearest_clip_end_time;
  }
  if (stitch_frame_time) {
    const auto parsed_stitch_frame_time = parse_stitch_frame_time_option("--stitch-frame-time", stitch_frame_time);
    g_free(stitch_frame_time);
    if (!parsed_stitch_frame_time.ok()) {
      return parsed_stitch_frame_time.status();
    }
    stitch_frame_time_ns_ = *parsed_stitch_frame_time;
    stitch_frame_time_override_config_value_ = normalized_stitch_frame_time_config_value(stitch_frame_time_ns_);
    stitch_frame_time_set_ = true;
  }

  if (progress_ui_enabled_) {
    hm::TerminalProgressOptions progress_options;
    progress_options.log_lines = progress_ui_lines_;
    progress_options.refresh_ms = progress_ui_refresh_ms_;
    progress_options.start_threshold = progress_ui_start_threshold_;
    progress_options.show_graph = progress_ui_graph_ && !progress_ui_no_graph_;
    progress_options.capture_output = !progress_ui_no_capture_;
    progress_ui_ = std::make_unique<hm::TerminalProgressUi>(progress_options);
    if (progress_ui_->start()) {
      hm::TerminalProgressSnapshot initial_snapshot;
      initial_snapshot.title = game_id_ && *game_id_ ? *game_id_ : "hstream";
      initial_snapshot.stats.push_back({"Status", "starting"});
      initial_snapshot.stats.push_back({"Stage", "configuration"});
      initial_snapshot.completed_text = "00:00:00";
      initial_snapshot.total_text = "--:--:--";
      progress_ui_->update(std::move(initial_snapshot));
      global_cleanup_stack.push([this] { progress_ui_.reset(); });
    } else {
      progress_ui_.reset();
      g_printerr("--progress-ui requested, but stderr is not an interactive terminal; using regular output\n");
    }
  }

  if (input_uris_) {
    num_input_uris_ = g_strv_length(input_uris_);
  }
  if (!cfg_files_ || g_strv_length(cfg_files_) == 0) {
    cfg_files_ = g_new0(gchar*, 2);
    const auto runtime = hm::pipeline_internal::select_runtime_paths(
        running_executable_path(nullptr).value_or(fs::path()), fs::current_path());
    const fs::path default_config = runtime.root / default_config_file_name_;
    cfg_files_[0] = g_strdup(default_config.c_str());
    global_cleanup_stack.push([this] {
      g_strfreev(cfg_files_);
      cfg_files_ = nullptr;
    });
  }
  if (encode_job_) {
    for (size_t i = 0; cfg_files_[i]; ++i) {
      if (!g_str_has_suffix(cfg_files_[i], ".yaml") && !g_str_has_suffix(cfg_files_[i], ".yml"))
        return absl::InvalidArgumentError("Encoding jobs require YAML pipeline configs (.yaml or .yml)");
    }
  }

  if (pipline_options) {
    pipeline_options_.clear();
    for (size_t i = 0, n = g_strv_length(pipline_options); i < n; ++i) {
      pipeline_options_.emplace_back();
      // Individual items can split by a comma
      std::vector<std::string> p_each = absl::StrSplit(pipline_options[i], ',');
      for (const std::string& opt : p_each) {
        std::vector<std::string> kv = absl::StrSplit(opt, '=');
        if (kv.size() != 2) {
          return absl::InvalidArgumentError(
              TO_STRING("Pipeline options should use key/value pairs, but got: \"" << opt << "\""));
        }
        pipeline_options_[i].emplace(kv.at(0), kv.at(1));
      }
    }
  }
  if (output_label) {
    try {
      pipeline_options_.push_back({{"output.label", hm::output_label::Normalize(output_label)}});
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError(error.what());
    }
  }
  std::map<std::string, std::string> show_options;
  if (show_stitching_scale_ >= 0) {
    show_options.emplace("pipeline.hmstitcher.show", show_stitching_scale_ == 0.0 ? "0" : "1");
  }
  if (show_playtracker_scale_ >= 0) {
    show_options.emplace("pipeline.ds-playtracker.show", show_playtracker_scale_ == 0.0 ? "0" : "1");
  }
  if (!show_options.empty()) {
    pipeline_options_.push_back(std::move(show_options));
  }
  if (stitch_rotate_degrees_set_) {
    const std::string degrees = std::to_string(stitch_rotate_degrees_);
    pipeline_options_.push_back({
        {"stitching.post_stitch_rotate_degrees", degrees},
        {"pipeline.hmstitcher.post-stitch-rotate-degrees", degrees},
    });
  }

  // Cleaning only removes generated game artifacts and must remain usable
  // offline, even when declared models are not installed.
  if (!clean_stitching_artifacts_ && !clean_stitching_from_control_points_ && !stitching_materialize_selected_frames_) {
    emit_ui_startup("assets", "Checking pretrained assets");
    std::vector<fs::path> asset_configs;
    for (size_t index = 0, count = g_strv_length(cfg_files_); index < count; ++index)
      asset_configs.emplace_back(cfg_files_[index]);
    HM_RETURN_IF_ERROR(hm::assets::AssetManager::EnsureRequired(asset_configs, [this](YAML::Node config) {
      hm::pipeline_internal::apply_pipeline_options_for_asset_discovery(config, pipeline_options_);
      if (benchmark_detection_) {
        hm::pipeline_internal::configure_detection_benchmark_pipeline(
            hm::pipeline_internal::pipeline_asset_root(config));
      } else if (stitching_calibration_only_) {
        // Prune Program child configs before discovery. The rink model declared
        // directly by the hockey config remains required for camera orientation;
        // matcher graphs are marked on-demand and fetched after layered matcher
        // selection has been resolved.
        hm::pipeline_internal::configure_stitching_calibration_pipeline(
            hm::pipeline_internal::pipeline_asset_root(config), stitching_calibration_with_ice_mask_);
      } else if (stitching_player_scan_output_) {
        hm::pipeline_internal::configure_stitching_player_scan_pipeline(
            hm::pipeline_internal::pipeline_asset_root(config));
      }
      // Game/user detector overrides are resolved later by Configurator. Do
      // not fetch a structural default detector that the saved choice replaces;
      // ensure_effective_inference_assets acquires the selected assets before
      // cache preparation, after all configuration layers have been applied.
      hm::pipeline_internal::defer_inference_asset_discovery(config);
      if (int8_sample_output_)
        hm::pipeline_internal::configure_int8_sampling_pipeline(hm::pipeline_internal::pipeline_asset_root(config));
    }));
  }

  gdouble render_scale = -1.0;
  const bool show_stitching_set = show_stitching_scale_ >= 0;
  const bool show_playtracker_set = show_playtracker_scale_ >= 0;
  if (show_scaled_scale_ >= 0) {
    render_scale = show_scaled_scale_;
  } else if (show_stitching_scale_ > 0) {
    render_scale = show_stitching_scale_;
  } else if (show_playtracker_scale_ > 0) {
    render_scale = show_playtracker_scale_;
  } else if (show_stitching_set && show_playtracker_set) {
    // Both plugin-specific selectors were explicitly provided but did not enable any output.
    render_scale = 0.0;
  }
  show_render_scale_ = render_scale;
  show_ = show_ || show_scaled_scale_ > 0 || show_stitching_scale_ > 0 || show_playtracker_scale_ > 0;
  if (show_scaled_scale_ == 0.0) {
    show_ = FALSE;
  }

  HM_ASSIGN_OR_RETURN(
      enabled_source_types_, parse_types<NvDsSourceType>("source", enable_sources_, hm::source_type_from_string));

  HM_ASSIGN_OR_RETURN(enabled_sink_types_, parse_types<NvDsSinkType>("sink", enable_sinks_, hm::sink_type_from_string));

  emit_ui_startup("configuration", "Loading game configuration and saved Left/Right video assignments");
  HM_RETURN_IF_ERROR(initializeInstances(global_cleanup_stack));

  if (int8_sample_output_ && (stage_app_contexts_.size() != 1 || stage_app_contexts_.begin()->first < 0))
    return absl::InvalidArgumentError("INT8 sampling requires one ordinary stage");
  if (benchmark_detection_ &&
      (stage_app_contexts_.size() != 1 || stage_app_contexts_.begin()->first < 0 ||
       stage_app_contexts_.begin()->second.size() != 1))
    return absl::InvalidArgumentError("The detection benchmark requires exactly one ordinary stage and pipeline");
  if (stitching_player_scan_output_ &&
      (stage_app_contexts_.size() != 1 || stage_app_contexts_.begin()->first < 0 ||
       stage_app_contexts_.begin()->second.size() != 1))
    return absl::InvalidArgumentError("Player scanning requires exactly one non-calibration stage/context");
  size_t stage_count = 0;
  for (const auto& stage_item : stage_app_contexts_) {
    current_stage_ = stage_item.first;
    auto& app_contexts = stage_app_contexts_.at(current_stage_);
    rink_mask_alignment_prepared_ = false;
    rink_mask_prepared_ = false;
    for (size_t preparation_pass = 0;; ++preparation_pass) {
      rink_mask_preparation_ = RinkMaskPreparation::kNone;
      rink_mask_preparation_complete_ = false;
      bool scan_wrap = false;
      {
        auto cache_lock_cleanup = absl::MakeCleanup([] { hm::pipeline::ReleaseTensorRtModelCacheLocks(); });
        emit_ui_startup("stitching", "Discovering source chapters and validating saved stitching artifacts");
#ifdef HSTREAM_CONFIGURATOR_GUARD
        // Run the normal configuration, including its private game writes and failure
        // records, then return its exact YAML before any graph or decoder is created.
        const auto observed_contexts = app_contexts;
        const auto status = configureInstances(stage_count, app_contexts);
        const char* capture = std::getenv("HSTREAM_CONFIGURATOR_GUARD_OUTPUT");
        if (!capture || !*capture)
          return absl::InvalidArgumentError("Missing configurator guard output directory");
        const fs::path directory(capture);
        auto write = [&](const std::string& name, const std::string& value) {
          std::ofstream output(directory / name, std::ios::binary);
          output << value << '\n';
          output.close();
          return output.good();
        };
        const std::string stage = "stage-" + std::to_string(current_stage_);
        for (size_t index = 0; index < observed_contexts.size(); ++index) {
          if (!write(stage + "-" + std::to_string(index) + ".yaml",
                     YAML::Dump(observed_contexts[index]->configurator().config())))
            return absl::InternalError("Writing configurator guard YAML failed");
        }
        if (!write(stage + ".status", status.ToString()))
          return absl::InternalError("Writing configurator guard status failed");
        HM_RETURN_IF_ERROR(status);
        break;
#else
        HM_RETURN_IF_ERROR(configureInstances(stage_count, app_contexts));
#endif
        if (!app_contexts.empty()) {
          CleanupStack stage_cleanup_stack;
          emit_ui_startup("pipeline", "Creating the GPU pipeline and loading plugins");
          HM_RETURN_IF_ERROR(createPipelines(app_contexts, stage_cleanup_stack));
          emit_ui_startup("video", "Opening video sources and preparing output branches");
          HM_RETURN_IF_ERROR(createMainLoop(app_contexts, stage_windows_[current_stage_], stage_cleanup_stack));
          if (quit_) {
            return absl::OkStatus();
          }
          hm::pipeline::ReleaseTensorRtModelCacheLocks();
          // editor_thread_ = hm::edit_pipeline(GST_OBJECT(app_contexts[0]->pipeline.pipeline));
          emit_ui_startup("decoding", "Starting decoders and waiting for the first frame");
          HM_RETURN_IF_ERROR(playPipelines(app_contexts, stage_cleanup_stack));
          if (int8_frame_sampler_) {
            if (player_scan_interrupted_)
              return absl::CancelledError("INT8 sampling cancelled");
            HM_RETURN_IF_ERROR(int8_frame_sampler_->Finish());
          }
          if (player_frame_scan_) {
            if (!player_scan_clean_completion_ || player_scan_interrupted_)
              return absl::CancelledError("Player frame scan cancelled before completion");
            scan_wrap = player_scan_session_ && !player_scan_session_->second_pass &&
                player_scan_session_->window.second_duration_ns && player_scan_natural_eos_ && !cintr_;
            HM_RETURN_IF_ERROR(player_frame_scan_->Finish(stitching_player_scan_output_, scan_wrap));
          }
        }
        HM_RETURN_IF_ERROR(waitForPipelinesStopped(app_contexts));
      }
      if (scan_wrap) {
        if (cintr_ || player_scan_interrupted_)
          return absl::CancelledError("Player scan cancelled at the recording boundary");
        player_scan_session_->second_pass = true;
        start_time_ns_ = start_time_nearest_ns_ = player_scan_session_->window.playback_start_ns;
        quit_ = FALSE;
        g_print("HSTREAM_PLAYER_SCAN status=wrapping playback_start_ns=%" G_GUINT64_FORMAT "\n", start_time_ns_);
      } else {
        if (rink_mask_preparation_ == RinkMaskPreparation::kNone)
          break;
        if (!rink_mask_preparation_complete_ || cintr_ || quit_)
          return absl::CancelledError("Rink mask preparation stopped before completion");
        if (preparation_pass >= 2)
          return absl::AbortedError("Rink mask preparation did not produce a reusable mask");
        rink_mask_alignment_prepared_ = true;
        if (rink_mask_preparation_ == RinkMaskPreparation::kMask) {
          rink_mask_prepared_ = true;
          g_print(
              "HSTREAM_CALIBRATION stage=calibration status=complete message=Stitching and ice mask preparation are complete\n");
          if (current_stage_ < 0)
            break;
        }
      }
      HM_RETURN_IF_ERROR(replace_stage_contexts(app_contexts));
      runtime_seek_shutdown_requested_ = false;
    }
    if (stage_count) {
      std::this_thread::sleep_for(std::chrono::seconds(5));
    }
    ++stage_count;
  }
  if ((clean_stitching_artifacts_ || clean_stitching_from_control_points_) && !clean_only_action_completed_) {
    return absl::FailedPreconditionError(
        clean_only_eligible_context_seen_ ? "Stitching clean-only action did not complete"
                                          : "No active hmstitcher configuration is eligible for cleaning");
  }
  if (stitching_materialize_selected_frames_ && (!stitching_frames_materialized_ || cintr_))
    return absl::FailedPreconditionError("Selected-frame materialization stopped without a verified complete bundle");
  return absl::OkStatus();
}

absl::Status PipelineApplication::replace_stage_contexts(std::vector<std::shared_ptr<HmApp>>& app_contexts) {
  for (auto& previous : app_contexts) {
    auto next = std::make_shared<HmApp>(game_id_ ? *game_id_ : "", previous->app_config_file(), override_gpu_id_);
    next->person_class_id = -1;
    next->car_class_id = -1;
    next->index = previous->index;
    next->active_source_index = -1;
    next->element_message_cb = handle_element_message_static;
    next->sync_element_message_cb = keep_scoreboard_reading_static;
    next->bus_message_cb = handle_bus_message_static;
    next->defer_eos_cb = should_defer_eos_static;
    next->fatal_pipeline_error_cb = handle_fatal_pipeline_error_static;
    next->show_bbox_text = previous->show_bbox_text;
    // The previous pipeline has stopped and its cleanup stack has run.
    // Release its archive locks before the replacement config claims the
    // same output paths. The stage loop must not hold another shared copy.
    previous = std::move(next);
    const absl::Status reload_status = previous->load_config();
    if (!reload_status.ok())
      return absl::Status(
          reload_status.code(), "Reloading configuration after rink preparation: " + reload_status.ToString());
  }
  return absl::OkStatus();
}

//------------------------------------------------------------------------------
// Other static and member function implementations.
//
// (Implementations for functions such as all_bbox_generated, perf_cb, event handling,
// changemode, overlay_graphics, pipeline recreation, etc. are taken from the original source.)
//------------------------------------------------------------------------------

void PipelineApplication::all_bbox_generated(AppCtx* app_ctx, GstBuffer* buf, NvDsBatchMeta* batch_meta, guint index) {
  PipelineApplication* application = instance_;
  if (!application || application->pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  std::lock_guard<std::mutex> pipeline_lock(application->pipeline_access_mu_);
  if (application->pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  guint num_male = 0;
  guint num_female = 0;
  guint num_objects[128];
  memset(num_objects, 0, sizeof(num_objects));

  for (NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != nullptr; l_frame = l_frame->next) {
    NvDsFrameMeta* frame_meta = reinterpret_cast<NvDsFrameMeta*>(l_frame->data);
    for (NvDsMetaList* l_obj = frame_meta->obj_meta_list; l_obj != nullptr; l_obj = l_obj->next) {
      NvDsObjectMeta* obj = reinterpret_cast<NvDsObjectMeta*>(l_obj->data);
      if (obj->unique_component_id == static_cast<gint>(app_ctx->config.primary_gie_config.unique_id)) {
        if (obj->class_id >= 0 && obj->class_id < 128)
          num_objects[obj->class_id]++;
        if (app_ctx->person_class_id > -1 && obj->class_id == app_ctx->person_class_id) {
          if (strstr(obj->text_params.display_text, "Man")) {
            str_replace(obj->text_params.display_text, "Man", "");
            str_replace(obj->text_params.display_text, "Person", "Man");
            num_male++;
            (void)num_male;
          } else if (strstr(obj->text_params.display_text, "Woman")) {
            str_replace(obj->text_params.display_text, "Woman", "");
            str_replace(obj->text_params.display_text, "Person", "Woman");
            num_female++;
            (void)num_female;
          }
        }
      }
    }
  }
}

void PipelineApplication::_intr_handler(void* application, int signum) {
  static_cast<PipelineApplication*>(application)->handle_intr(signum);
}

void PipelineApplication::handle_intr(int signum) {
  NVGSTDS_ERR_MSG_V("User Interrupted..\n");
  if (progress_ui_) {
    progress_ui_->restoreTerminalForInterrupt();
  }
  // The process guard repeats cooperative cancellation until descendants
  // retire. Keep handling SIGINT while GPU teardown drains; its deadline owns
  // escalation rather than a repeated interrupt killing cleanup mid-flight.
  player_scan_interrupted_ = TRUE;
  cintr_ = TRUE;
}

void PipelineApplication::_intr_setup() {
  interrupt_route_.Open();
}

void PipelineApplication::perf_cb_static(gpointer context, NvDsAppPerfStruct* str) {
  if (instance_)
    instance_->perf_cb(context, str);
}

void PipelineApplication::reset_playback_timing_state(long stage) {
  g_mutex_lock(&fps_lock_);
  for (auto& [index, state] : progress_states_) {
    (void)index;
    state.initialized = false;
    state.total_video_ns = GST_CLOCK_TIME_NONE;
    state.rate_estimator.reset();
  }
  ui_progress_by_stage_.erase(stage);
  g_mutex_unlock(&fps_lock_);
  std::lock_guard<std::mutex> lock(playback_timing_mu_);
  observed_playback_by_instance_.clear();
  timed_run_last_progress_ns_ = GST_CLOCK_TIME_NONE;
  timed_run_stop_requested_.store(false, std::memory_order_release);
  // Scans and the detection benchmark may spend longer than the watchdog
  // interval building their detector. Arm their no-progress watchdog only
  // after the first validated observation.
  timed_run_last_progress_wall_ = time_limit_seconds_ > 0 && !player_frame_scan_ && !benchmark_detection_ &&
          hm::pipeline_internal::stitch_frame_should_account_playback(
                                      stitching_calibration_blocks_playback_accounting())
      ? std::chrono::steady_clock::now()
      : std::chrono::steady_clock::time_point{};
}

bool PipelineApplication::stitching_calibration_blocks_playback_accounting() const {
  return stitch_frame_calibration_active_.load(std::memory_order_acquire) ||
      stitching_configure_only_active_.load(std::memory_order_acquire);
}

void PipelineApplication::record_timed_run_progress(uint64_t processed_ns) {
  if (time_limit_seconds_ <= 0 || processed_ns == GST_CLOCK_TIME_NONE ||
      !hm::pipeline_internal::stitch_frame_should_account_playback(
          stitching_calibration_blocks_playback_accounting())) {
    return;
  }
  std::lock_guard<std::mutex> lock(playback_timing_mu_);
  if (timed_run_last_progress_ns_ == GST_CLOCK_TIME_NONE || processed_ns > timed_run_last_progress_ns_) {
    timed_run_last_progress_ns_ = processed_ns;
    timed_run_last_progress_wall_ = std::chrono::steady_clock::now();
  }
}

void PipelineApplication::request_timed_run_stop() {
  timed_run_stop_requested_.store(true, std::memory_order_release);
  GMainContext* context = main_loop_ ? g_main_loop_get_context(main_loop_) : g_main_context_default();
  g_main_context_wakeup(context);
}

// Which frames a bounded run holds: docs/gpu-backend-parity-design.md. The cameras release the run's pairs and
// nothing after them, so every archive, the telemetry and the audio end with the same pair, however many pairs
// the graph has in flight when the last one is read. This holds for a graph that plays the run from its first
// pair. One that still calibrates or prepares its mask plays pairs the run does not count, a player scan, a
// sampler and a frame materialization end by themselves, and cameras that are not exactly paired, or whose
// pairs no stitcher makes one picture of, share no count with the outputs: those keep the completed-output
// observer's stop, which lets the pairs in flight follow the one that reached the limit.
void PipelineApplication::bound_playback_frames(HmApp* app) {
  if (!app || time_limit_seconds_ <= 0 || rink_mask_preparation_ != RinkMaskPreparation::kNone ||
      stitching_player_scan_output_ || int8_sample_output_ || stitching_materialize_selected_frames_)
    return;
  NvDsSrcParentBin& sources = app->pipeline.multi_src_bin;
  const hm::Configurator& configurator = app->configurator();
  // A graph that replaces a calibration's has been rewound. A mask the start owed was made by the graph it
  // replaces, which does not complete without it: the flag only says what the start owed.
  const bool rewound = stitch_frame_rewound_contexts_.count(app) != 0;
  const bool calibrates = configurator.uses_calibration_position() && !rewound;
  const NvDsSourceConfig* clock = sources.sub_bins[0].config;
  if (!sources.uri_playlist_exact_pairing_enabled || !app->pipeline.hmstitcher_bin.elem_hmstitcher || calibrates ||
      (!rewound && configurator.rink_mask_required()) || !clock)
    return;
  const uint64_t clip_ns = clip_length_ns();
  const uint64_t length_ns = clip_ns ? clip_ns : static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND;
  const auto frames = hm::media::ClipFrameCount(length_ns, clock->camera_fps_n, clock->camera_fps_d);
  if (frames && *frames && set_uri_playlist_frame_limit(&sources, *frames))
    g_print("Bounded run: the cameras deliver %" G_GUINT64_FORMAT " pairs\n", *frames);
}

// The cameras have delivered a bounded run's pairs, and every one of them has reached the outputs. The second
// half matters: retiring the readers sends each camera's end through the graph, the video stages hand that event
// on while a picture is still queued in their workers, and the batch demux refuses a picture that arrives after
// it. With nothing left between the cameras and the outputs there is no picture for the event to pass.
bool PipelineApplication::bounded_playback_delivered() {
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end())
    return false;
  bool delivered = false;
  for (const auto& context : stage->second) {
    if (!context)
      continue;
    guint64 frames = 0;
    switch (uri_playlist_frame_limit_state(&context->pipeline.multi_src_bin, &frames)) {
      case URI_PLAYLIST_FRAMES_UNBOUNDED:
        break;
      case URI_PLAYLIST_FRAMES_PENDING:
        return false;
      case URI_PLAYLIST_FRAMES_DELIVERED:
        if (context->completed_output_pictures.load(std::memory_order_acquire) < frames)
          return false;
        delivered = true;
        break;
    }
  }
  return delivered;
}

uint64_t PipelineApplication::playback_horizon_ns(AppCtx* app_ctx) const {
  if (!app_ctx || !app_ctx->pipeline.pipeline) {
    return GST_CLOCK_TIME_NONE;
  }
  std::vector<uint64_t> source_durations;
  source_durations.reserve(app_ctx->config.num_source_sub_bins);
  guint enabled_uri_sources = 0;
  const bool stitched_output = app_ctx->config.hmsticher_config.enable;
  const bool exact_paired_sources = app_ctx->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled;
  for (guint i = 0; i < app_ctx->config.num_source_sub_bins; ++i) {
    const NvDsSourceConfig& source_config = app_ctx->config.multi_source_config[i];
    if (!source_config.enable ||
        (source_config.type != NV_DS_SOURCE_URI && source_config.type != NV_DS_SOURCE_URI_MULTIPLE)) {
      continue;
    }
    enabled_uri_sources++;
    uint64_t source_duration_ns = duration_for_source_ns(source_config);
    if (source_duration_ns != GST_CLOCK_TIME_NONE) {
      if (stitched_output) {
        source_duration_ns =
            subtract_duration_ns(source_duration_ns, hmstitcher_source_offset_ns(app_ctx->config.hmsticher_config, i));
      }
      source_durations.emplace_back(source_duration_ns);
    }
  }

  uint64_t horizon_ns = GST_CLOCK_TIME_NONE;
  const bool complete_source_durations = enabled_uri_sources > 0 && source_durations.size() == enabled_uri_sources;
  const bool require_complete_source_durations = stitched_output || exact_paired_sources;
  const bool use_shortest_source = stitched_output || exact_paired_sources;
  if (!source_durations.empty() && (!require_complete_source_durations || complete_source_durations)) {
    horizon_ns = use_shortest_source && source_durations.size() > 1
        ? *std::min_element(source_durations.begin(), source_durations.end())
        : *std::max_element(source_durations.begin(), source_durations.end());
  } else if (!require_complete_source_durations) {
    gint64 queried_duration = 0;
    if (gst_element_query_duration(app_ctx->pipeline.pipeline, GST_FORMAT_TIME, &queried_duration) &&
        queried_duration > 0) {
      horizon_ns = static_cast<uint64_t>(queried_duration);
    }
  }
  if (horizon_ns != GST_CLOCK_TIME_NONE && start_time_ns_ > 0) {
    horizon_ns = horizon_ns > start_time_ns_ ? horizon_ns - start_time_ns_ : 0;
  }
  if (time_limit_seconds_ > 0) {
    const uint64_t limit_ns = static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND;
    horizon_ns = horizon_ns == GST_CLOCK_TIME_NONE ? limit_ns : std::min(horizon_ns, limit_ns);
  }
  if (clip_end_time_ns_ > start_time_ns_) {
    const uint64_t clip_duration_ns = clip_end_time_ns_ - start_time_ns_;
    horizon_ns = horizon_ns == GST_CLOCK_TIME_NONE ? clip_duration_ns : std::min(horizon_ns, clip_duration_ns);
  }
  return horizon_ns;
}

uint64_t PipelineApplication::observed_playback_position_ns(guint index) {
  std::lock_guard<std::mutex> lock(playback_timing_mu_);
  const auto observed = observed_playback_by_instance_.find(index);
  return observed == observed_playback_by_instance_.end()
      ? GST_CLOCK_TIME_NONE
      : observed->second.processed_ns(runtime_playback_offset_ns_.load(std::memory_order_acquire));
}

hm::PlaybackProgressMetrics PipelineApplication::collect_progress_metrics(AppCtx* app_ctx) {
  hm::PlaybackProgressMetrics metrics;
  if (!app_ctx || !app_ctx->pipeline.pipeline ||
      !hm::pipeline_internal::stitch_frame_should_account_playback(
          stitching_calibration_blocks_playback_accounting())) {
    return metrics;
  }

  ProgressState& state = progress_states_[app_ctx->index];
  if (!state.initialized) {
    state.total_video_ns = playback_horizon_ns(app_ctx);
    state.initialized = true;
  }

  gint64 queried_position = 0;
  uint64_t processed_ns = GST_CLOCK_TIME_NONE;
  if (player_frame_scan_) {
    // During cold detector startup an upstream position query can expose the
    // absolute source seek (e.g. 09:42), before even one inferred frame exists.
    // The observer's relative timeline is the sole scan progress authority.
    processed_ns = player_frame_scan_->progress().elapsed_ns.value_or(GST_CLOCK_TIME_NONE);
  } else if (time_limit_seconds_ > 0 || app_ctx->pipeline.multi_src_bin.has_uri_playlist) {
    // A position query can report an audio sink's clock or an upstream chapter
    // offset even before the first picture. Use completed output for playlists.
    processed_ns = observed_playback_position_ns(app_ctx->index);
  } else if (
      gst_element_query_position(app_ctx->pipeline.pipeline, GST_FORMAT_TIME, &queried_position) &&
      queried_position >= 0) {
    processed_ns = static_cast<uint64_t>(queried_position);
    if (start_time_ns_ > 0 && processed_ns >= start_time_ns_) {
      processed_ns -= start_time_ns_;
    }
  }

  if (processed_ns == GST_CLOCK_TIME_NONE) {
    return metrics;
  }
  // Only completed output (observe_processed_output or the scan observer) advances
  // the timed-run watchdog and requests completion. Position queries are UI
  // telemetry and must never consume the time limit during startup.
  if (state.total_video_ns != GST_CLOCK_TIME_NONE) {
    processed_ns = std::min(processed_ns, state.total_video_ns);
  }

  const auto now = std::chrono::steady_clock::now();
  uint64_t remaining_video_ns = GST_CLOCK_TIME_NONE;
  double fraction = 0.0;
  if (state.total_video_ns != GST_CLOCK_TIME_NONE) {
    remaining_video_ns = state.total_video_ns > processed_ns ? state.total_video_ns - processed_ns : 0;
    if (state.total_video_ns > 0) {
      fraction = static_cast<double>(processed_ns) / static_cast<double>(state.total_video_ns);
    }
  }
  const auto rate = state.rate_estimator.sample(
      processed_ns,
      remaining_video_ns,
      now,
      std::chrono::seconds(std::max(1U, app_ctx->config.perf_measurement_interval_sec)));

  metrics.valid = true;
  metrics.processed_ns = processed_ns;
  metrics.total_ns = state.total_video_ns;
  metrics.remaining_ns = remaining_video_ns;
  metrics.eta_ns = rate.eta_ns;
  metrics.speed_x = rate.speed_x;
  metrics.fraction = fraction;
  return metrics;
}

std::string PipelineApplication::format_progress_status(const hm::PlaybackProgressMetrics& metrics) const {
  if (!metrics.valid) {
    return "";
  }
  std::ostringstream out;
  out << " | Video " << format_duration_ns(metrics.processed_ns) << "/" << format_duration_ns(metrics.total_ns)
      << " | Left " << format_duration_ns(metrics.remaining_ns) << " | ETA " << format_duration_ns(metrics.eta_ns);
  if (metrics.speed_x > 0.0) {
    out << " | " << std::fixed << std::setprecision(2) << metrics.speed_x << "x";
  } else {
    out << " | warming up";
  }
  if (metrics.total_ns != GST_CLOCK_TIME_NONE) {
    out << " | " << format_progress_bar(metrics.fraction) << " " << std::fixed << std::setprecision(1)
        << (std::clamp(metrics.fraction, 0.0, 1.0) * 100.0) << "%";
  }
  return out.str();
}

hm::TerminalProgressSnapshot PipelineApplication::make_terminal_progress_snapshot(
    AppCtx* app_ctx,
    NvDsAppPerfStruct* str,
    const hm::PlaybackProgressMetrics& metrics) const {
  hm::TerminalProgressSnapshot snapshot;
  snapshot.title = game_id_ && *game_id_ ? *game_id_ : "hstream";
  if (current_stage_ != 0) {
    snapshot.title += " stage ";
    snapshot.title += std::to_string(current_stage_);
  }

  const guint numf = str ? str->num_instances : 0;
  for (guint i = 0; i < numf; ++i) {
    std::string label = (str->aggregate_output_fps && numf == 1) ? "Output FPS" : ("FPS " + std::to_string(i));
    snapshot.stats.push_back({std::move(label), format_fixed(fps_[i]) + " (" + format_fixed(fps_avg_[i]) + ")"});
  }
  snapshot.stats.push_back({"Dataset length", format_duration_ns(metrics.total_ns)});
  snapshot.stats.push_back({"Processed", format_duration_ns(metrics.processed_ns)});
  snapshot.stats.push_back({"Remaining", format_duration_ns(metrics.remaining_ns)});
  snapshot.stats.push_back({"ETA", format_duration_ns(metrics.eta_ns)});
  snapshot.stats.push_back({"Speed", metrics.speed_x > 0.0 ? format_fixed(metrics.speed_x) + "x" : "warming up"});
  snapshot.stats.push_back({"Stage", std::to_string(current_stage_)});
  if (app_ctx) {
    snapshot.stats.push_back({"Sources", std::to_string(app_ctx->config.num_source_sub_bins)});
    snapshot.stats.push_back({"Sinks", std::to_string(app_ctx->config.num_sink_sub_bins)});
    if (app_ctx->config.hmsticher_config.enable) {
      snapshot.stats.push_back({"Stitching", "ENABLED"});
    }
    guint audio_bins = 0;
    for (guint i = 0; i < MAX_SOURCE_BINS; ++i) {
      if (app_ctx->config.hmaudio_config[i].enable) {
        ++audio_bins;
      }
    }
    if (audio_bins > 0) {
      snapshot.stats.push_back({"Audio", std::to_string(audio_bins) + " bin" + (audio_bins == 1 ? "" : "s")});
    }
  }

  snapshot.completed_text = format_duration_ns(metrics.processed_ns);
  snapshot.total_text = format_duration_ns(metrics.total_ns);
  if (metrics.processed_ns != GST_CLOCK_TIME_NONE) {
    snapshot.completed = metrics.processed_ns / GST_SECOND;
  }
  if (metrics.total_ns != GST_CLOCK_TIME_NONE) {
    snapshot.total = std::max<uint64_t>(1, metrics.total_ns / GST_SECOND);
  }
  snapshot.complete = metrics.total_ns != GST_CLOCK_TIME_NONE && metrics.processed_ns >= metrics.total_ns;
  return snapshot;
}

hm::TerminalProgressGraphSnapshot PipelineApplication::build_progress_graph_snapshot(
    const std::vector<std::shared_ptr<HmApp>>& app_contexts) const {
  hm::TerminalProgressGraphSnapshot graph;
  std::set<std::string> node_names;
  auto add_node = [&graph, &node_names](std::string name, int degree, bool active = true) -> std::string {
    if (node_names.emplace(name).second) {
      graph.nodes.push_back({name, degree, active, std::nullopt});
      graph.order.push_back(name);
      graph.max_degree = std::max(graph.max_degree, degree);
    }
    return name;
  };
  auto add_edge = [&graph](const std::string& from, const std::string& to) {
    if (!from.empty() && !to.empty()) {
      graph.edges.push_back({from, to});
    }
  };

  const bool multi_app = app_contexts.size() > 1;
  for (const auto& app_ctx : app_contexts) {
    if (!app_ctx) {
      continue;
    }
    const std::string prefix = multi_app ? ("app" + std::to_string(app_ctx->index) + "/") : "";
    std::vector<std::string> source_nodes;
    for (guint i = 0; i < app_ctx->config.num_source_sub_bins; ++i) {
      const NvDsSourceConfig& source_config = app_ctx->config.multi_source_config[i];
      if (!source_config.enable) {
        continue;
      }
      source_nodes.push_back(add_node(prefix + "source" + std::to_string(i), 0));
    }

    std::string last_video = add_node(prefix + "streammux", 1);
    for (const std::string& source_node : source_nodes) {
      add_edge(source_node, last_video);
    }

    int degree = 2;
    auto add_video_stage = [&](bool enabled, const std::string& name) {
      if (!enabled) {
        return;
      }
      const std::string node = add_node(prefix + name, degree++);
      add_edge(last_video, node);
      last_video = node;
    };
    add_video_stage(app_ctx->config.hmplaycropper_config.enable, "hmplaycropper");
    add_video_stage(app_ctx->config.dsfieldmask_config.enable, "ds-fieldmask");
    add_video_stage(app_ctx->config.primary_gie_config.enable, "primary-gie");
    add_video_stage(app_ctx->config.tracker_config.enable, "tracker");
    add_video_stage(app_ctx->config.player_analytics_config.analytics.enabled(), "player-analytics");
    add_video_stage(app_ctx->config.dsplaytracker_config.enable, "ds-playtracker");
    add_video_stage(app_ctx->config.hmsticher_config.enable, "hmstitcher");

    std::vector<std::pair<gint, std::string>> sink_nodes;
    const int sink_degree = degree;
    for (guint i = 0; i < app_ctx->config.num_sink_sub_bins; ++i) {
      const NvDsSinkSubBinConfig& sink_config = app_ctx->config.sink_bin_sub_bin_config[i];
      if (!sink_config.enable) {
        continue;
      }
      const std::string sink_name = add_node(
          prefix + "sink" + std::to_string(sink_config.sink_id) + ":" + hm::to_string(sink_config.type), sink_degree);
      sink_nodes.push_back({sink_config.sink_id, sink_name});
      add_edge(last_video, sink_name);
    }

    for (guint i = 0; i < MAX_SOURCE_BINS; ++i) {
      const NvDsHmAudioConfig& audio_config = app_ctx->config.hmaudio_config[i];
      if (!audio_config.enable) {
        continue;
      }
      const std::string audio_node = add_node(prefix + "hmaudio" + std::to_string(i), std::max(0, degree - 1));

      auto add_audio_sink_edge = [&](gint sink_id) {
        for (const auto& sink_item : sink_nodes) {
          if (sink_item.first == sink_id) {
            add_edge(audio_node, sink_item.second);
            return;
          }
        }
      };
      if (audio_config.dest == DEST_SINK) {
        add_audio_sink_edge(audio_config.sink_id);
      } else if (audio_config.dest == DEST_MULTI_SINK) {
        for (guint sink_index = 0; sink_index < MAX_SINK_BINS; ++sink_index) {
          if (audio_config.multi_sink_ids[sink_index] >= 0) {
            add_audio_sink_edge(audio_config.multi_sink_ids[sink_index]);
          }
        }
      } else {
        for (const auto& sink_item : sink_nodes) {
          add_edge(audio_node, sink_item.second);
        }
      }
    }
  }

  if (graph.nodes.empty()) {
    add_node("pipeline", 0, false);
  }
  graph.concurrency_current =
      static_cast<int>(std::count_if(graph.nodes.begin(), graph.nodes.end(), [](const auto& n) { return n.active; }));
  graph.concurrency_max = static_cast<int>(graph.nodes.size());
  graph.threaded = true;
  return graph;
}

void PipelineApplication::perf_cb(gpointer context, NvDsAppPerfStruct* str) {
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  static guint header_print_cnt = 0;
  guint i;
  AppCtx* app_ctx = reinterpret_cast<AppCtx*>(context);
  guint numf = str->num_instances;

  g_mutex_lock(&fps_lock_);
  for (i = 0; i < numf; i++) {
    fps_[i] = str->fps[i];
    fps_avg_[i] = str->fps_avg[i];
  }

  hm::PlaybackProgressMetrics progress_metrics = collect_progress_metrics(app_ctx);
  if (numf > 0) {
    double current_fps_sum = 0.0;
    double average_fps_sum = 0.0;
    guint valid_fps_samples = 0;
    for (guint fps_index = 0; fps_index < numf; ++fps_index) {
      if (!std::isfinite(fps_[fps_index]) || !std::isfinite(fps_avg_[fps_index])) {
        continue;
      }
      current_fps_sum += std::max(0.0, fps_[fps_index]);
      average_fps_sum += std::max(0.0, fps_avg_[fps_index]);
      ++valid_fps_samples;
    }
    if (valid_fps_samples > 0) {
      progress_metrics.output_fps = current_fps_sum / valid_fps_samples;
      progress_metrics.output_fps_average = average_fps_sum / valid_fps_samples;
    }
  }
  hm::PlaybackProgressMetrics aggregate_progress;
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  const size_t active_instances = active_stage == stage_app_contexts_.end() ? 0 : active_stage->second.size();
  auto& stage_progress = ui_progress_by_stage_[current_stage_];
  stage_progress[app_ctx->index] = progress_metrics;
  std::vector<hm::PlaybackProgressMetrics> instance_progress;
  instance_progress.reserve(active_instances);
  if (active_stage != stage_app_contexts_.end()) {
    for (const auto& active_context : active_stage->second) {
      const auto found = stage_progress.find(active_context->index);
      if (found != stage_progress.end()) {
        instance_progress.push_back(found->second);
      }
    }
  }
  const bool have_aggregate = instance_progress.size() == active_instances &&
      hm::aggregate_playback_progress(instance_progress, &aggregate_progress);
  if ((std::getenv("HSTREAM_UI_PARENT_PID") || web_preview_) && have_aggregate) {
    auto append_time = [](std::ostringstream& output, uint64_t value) {
      if (value == GST_CLOCK_TIME_NONE) {
        output << "unknown";
      } else {
        output << value;
      }
    };
    std::ostringstream ui_progress;
    ui_progress << "HSTREAM_PROGRESS processed_ns=";
    append_time(ui_progress, aggregate_progress.processed_ns);
    ui_progress << " total_ns=";
    append_time(ui_progress, aggregate_progress.total_ns);
    ui_progress << " remaining_ns=";
    append_time(ui_progress, aggregate_progress.remaining_ns);
    ui_progress << " eta_ns=";
    append_time(ui_progress, aggregate_progress.eta_ns);
    ui_progress << " speed_x=" << std::fixed << std::setprecision(6) << aggregate_progress.speed_x
                << " fps=" << aggregate_progress.output_fps << " fps_avg=" << aggregate_progress.output_fps_average
                << " fraction=" << aggregate_progress.fraction << " stage=" << current_stage_
                << " instance=aggregate instances=" << active_instances
                << " generation=" << playback_progress_generation_ << " topology=" << inspector_topology_generation_;
    g_print("%s\n", ui_progress.str().c_str());
  }
  if (progress_ui_ && progress_ui_->started()) {
    progress_ui_->update(make_terminal_progress_snapshot(app_ctx, str, progress_metrics));
    if (progress_metrics.valid) {
      g_mutex_unlock(&fps_lock_);
      return;
    }
  }

  if (header_print_cnt % 20 == 0) {
    g_print("\n**PERF:  ");
    for (i = 0; i < numf; i++) {
      if (str->aggregate_output_fps && numf == 1) {
        g_print("Output FPS (Avg)\t");
      } else {
        g_print("FPS %d (Avg)\t", i);
      }
    }
    g_print("Progress\tRemaining\tETA\tSpeed\t");
    g_print("\n");
    header_print_cnt = 0;
  }
  header_print_cnt++;
  if (stage_app_contexts_.at(current_stage_).size() > 1)
    g_print("PERF(%d): ", app_ctx->index);
  else
    g_print("**PERF:  ");
  for (i = 0; i < numf; i++) {
    g_print("%.2f (%.2f)\t", fps_[i], fps_avg_[i]);
  }
  const std::string progress_status = format_progress_status(progress_metrics);
  if (!progress_status.empty()) {
    g_print("%s", progress_status.c_str());
  }
  g_print("\n");
  g_mutex_unlock(&fps_lock_);
}

gboolean PipelineApplication::check_for_interrupt_static(gpointer data) {
  if (instance_)
    return instance_->check_for_interrupt();
  return TRUE;
}

gboolean PipelineApplication::check_for_interrupt() {
  if (quit_)
    return FALSE;
  if (hm::game_operation::CancellationRequested()) {
    player_scan_interrupted_ = TRUE;
    cintr_ = TRUE;
  }
  if (cintr_) {
    cintr_ = FALSE;
    if (runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
      runtime_seek_shutdown_requested_ = true;
      if (runtime_seek_pending_) {
        finish_runtime_seek("failed", "pipeline-stopped");
      }
      // AppCtx is still owned by the worker. Its completion callback will
      // leave the pipeline in a destructible state before quitting the loop.
      return TRUE;
    }
    if (runtime_seek_pending_) {
      finish_runtime_seek("failed", "pipeline-stopped");
    }
    if (const auto active_stage = stage_app_contexts_.find(current_stage_); active_stage != stage_app_contexts_.end()) {
      for (const auto& context : active_stage->second) {
        if (!context || one_pass_calibration_contexts_.count(context.get()) == 0) {
          continue;
        }
        if (GstElement* stitcher = context->pipeline.hmstitcher_bin.elem_hmstitcher) {
          g_object_set(G_OBJECT(stitcher), "cancel-pending-work", TRUE, nullptr);
        }
      }
    }
    quit_ = TRUE;
    if (main_loop_)
      g_main_loop_quit(main_loop_);
    return FALSE;
  }
  if (runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
    return TRUE;
  }
  if (time_limit_seconds_ > 0) {
    const auto stage = stage_app_contexts_.find(current_stage_);
    if (stage != stage_app_contexts_.end() &&
        std::any_of(stage->second.begin(), stage->second.end(), [](const auto& context) {
          return pipeline_waiting_for_user_input(context.get());
        })) {
      // Unrestricted sinks can enter PLAYING before the operator releases the
      // first Program frame. Preserve the no-progress budget across that wait.
      std::lock_guard<std::mutex> lock(playback_timing_mu_);
      if (timed_run_last_progress_wall_ != std::chrono::steady_clock::time_point{})
        timed_run_last_progress_wall_ = std::chrono::steady_clock::now();
      return TRUE;
    }
  }
  std::chrono::steady_clock::time_point last_progress_wall;
  {
    std::lock_guard<std::mutex> lock(playback_timing_mu_);
    last_progress_wall = timed_run_last_progress_wall_;
  }
  if (time_limit_seconds_ > 0 &&
      hm::pipeline_internal::stitch_frame_should_account_playback(stitching_calibration_blocks_playback_accounting()) &&
      last_progress_wall != std::chrono::steady_clock::time_point{}) {
    constexpr int kTimedRunNoProgressTimeoutSeconds = 60;
    const auto stalled_seconds =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - last_progress_wall).count();
    if (stalled_seconds >= kTimedRunNoProgressTimeoutSeconds) {
      g_printerr(
          "Timed run saw no video-time progress for %d wall-clock seconds; stopping\n",
          kTimedRunNoProgressTimeoutSeconds);
      if (runtime_seek_pending_) {
        finish_runtime_seek("failed", "pipeline-stopped");
      }
      quit_ = TRUE;
      if (main_loop_) {
        g_main_loop_quit(main_loop_);
      }
      return FALSE;
    }
  }
  return TRUE;
}

void PipelineApplication::changemode(int dir) {
  static struct termios oldt, newt;
  if (dir == 1) {
    tcgetattr(STDIN_FILENO, &oldt);
    newt = oldt;
    newt.c_lflag &= ~(ICANON);
    tcsetattr(STDIN_FILENO, TCSANOW, &newt);
  } else {
    tcsetattr(STDIN_FILENO, TCSANOW, &oldt);
  }
}

void PipelineApplication::print_runtime_commands() const {
  g_print(
      "\nRuntime commands:\n"
      "\th: Print this help\n"
      "\tq: Quit\n\n"
      "\tp: Pause\n"
      "\tr: Resume\n"
      "\t@set-preview-active <program|stitched|sourceN|none> <generation>: Activate one GPU-native UI preview\n"
      "\t@set-preview-overlays <generation> <players:0|1> <play:0|1> <rink:0|1>: Select GPU preview "
      "diagnostic layers\n"
      "\t@set-render-window <xid>: Move the embedded program render sink to another X11 window\n"
      "\t@capture-preview-frame <program|main|stitched|sourceN> <image-path>: Save one diagnostic UI preview "
      "frame\n"
      "\t@set-render-audio-muted <0|1>: Mute or restore only the local render-audio branch\n"
      "\t@seek <position-ns> <generation>: Seek local-render-only playback relative to the configured run start\n"
      "\t@seek-relative <delta-ns> <generation>: Jump from the pipeline's current playback position\n"
      "\t@reset-progress-rate <generation>: Reset playback speed and ETA sampling after a process pause\n"
      "\t@process-pause <generation>: Suspend stall accounting and acknowledge before desktop SIGSTOP\n"
      "\t@process-resume <generation>: Restore stall accounting after desktop SIGCONT\n"
      "\t@inspect-pipeline <request-id> <stage> <topology-generation>: Return bound live pipeline topology\n"
      "\t@inspect-properties <request-id> <stage> <generation> <app-index> <base64-element-path>: Return "
      "selected-node properties\n"
      "\t@inspect-set-property <request-id> <stage> <generation> <app-index> <base64-path> <base64-property> "
      "<base64-value>: "
      "Set a backend-approved live property\n"
      "\t@set-player-drawing <generation> <layers>: Select player-analytics drawing layers live\n"
      "\t@set-property <element> <property=value>: Set an allowlisted runtime GStreamer property\n"
      "\t@set-properties <element property=value;...>: Atomically set allowlisted runtime properties\n\n");
  if (!stage_app_contexts_.empty() && !stage_app_contexts_.at(current_stage_).empty() &&
      stage_app_contexts_.at(current_stage_)[0] &&
      stage_app_contexts_.at(current_stage_)[0]->config.tiled_display_config.enable) {
    g_print(
        "NOTE: To expand a source in the 2D tiled display and view object details,\n"
        "      left-click on the source.\n"
        "      To go back to the tiled display, right-click anywhere on the window.\n\n");
  }
}

bool PipelineApplication::read_stdin_char(char* out) const {
  // This runs on the main loop's timer. A Stop that is handled during the poll
  // must find the loop still turning: check_for_interrupt acts on it from there.
  return hm::TakeReadyByte(STDIN_FILENO, out);
}

bool PipelineApplication::read_runtime_command_line(std::string* line) {
  char c = 0;
  while (read_stdin_char(&c)) {
    if (c == '\n' || c == '\r') {
      if (line) {
        *line = runtime_command_buffer_;
      }
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return true;
    }
    if (runtime_command_buffer_.size() >= 4096) {
      g_printerr("runtime command failed: command too long\n");
      runtime_command_buffer_.clear();
      runtime_command_active_ = false;
      return false;
    }
    runtime_command_buffer_.push_back(c);
  }
  return false;
}

namespace {
std::string trim_ascii(std::string value) {
  const auto first = value.find_first_not_of(" \t");
  if (first == std::string::npos) {
    return "";
  }
  const auto last = value.find_last_not_of(" \t");
  return value.substr(first, last - first + 1);
}

bool parse_runtime_set_property(
    const std::string& line,
    std::string* element_name,
    std::string* property_name,
    std::string* value) {
  constexpr absl::string_view kCommand = "set-property";
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  std::string rest = trim_ascii(trimmed.substr(kCommand.size()));
  const size_t element_end = rest.find_first_of(" \t");
  if (element_end == std::string::npos) {
    return false;
  }
  *element_name = rest.substr(0, element_end);
  rest = trim_ascii(rest.substr(element_end + 1));
  const size_t equals = rest.find('=');
  if (equals == std::string::npos || equals == 0) {
    return false;
  }
  *property_name = trim_ascii(rest.substr(0, equals));
  *value = trim_ascii(rest.substr(equals + 1));
  return !element_name->empty() && !property_name->empty();
}

bool parse_runtime_set_properties(
    const std::string& line,
    std::vector<std::tuple<std::string, std::string, std::string>>* assignments) {
  constexpr absl::string_view kCommand = "set-properties";
  const std::string trimmed = trim_ascii(line);
  if (!assignments || trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  assignments->clear();
  for (absl::string_view item_view : absl::StrSplit(trim_ascii(trimmed.substr(kCommand.size())), ';')) {
    const std::string item(item_view);
    std::string element_name;
    std::string property_name;
    std::string value;
    if (!parse_runtime_set_property("set-property " + item, &element_name, &property_name, &value)) {
      assignments->clear();
      return false;
    }
    assignments->emplace_back(std::move(element_name), std::move(property_name), std::move(value));
  }
  return !assignments->empty();
}

enum class InspectorCommandKind { kGraph, kProperties, kSetProperty };

struct InspectorCommand {
  InspectorCommandKind kind{InspectorCommandKind::kGraph};
  guint64 request_id{0};
  long stage{0};
  guint64 generation{0};
  size_t app_index{0};
  std::string element_path;
  std::string property_name;
  std::string value;
};

bool parse_int64_strict(const std::string& value, gint64* out);
bool parse_uint64_strict(const std::string& value, guint64* out);

bool decode_inspector_token(const std::string& token, std::string* value) {
  constexpr size_t kMaximumDecodedBytes = 16 * 1024;
  if (!value || token.empty() || token.size() % 4 != 0) {
    return false;
  }
  bool saw_padding = false;
  for (size_t index = 0; index < token.size(); ++index) {
    const unsigned char c = static_cast<unsigned char>(token[index]);
    if (c == '=') {
      saw_padding = true;
      if (index + 2 < token.size()) {
        return false;
      }
      continue;
    }
    if (saw_padding || (!std::isalnum(c) && c != '+' && c != '/')) {
      return false;
    }
  }
  gsize decoded_size = 0;
  guchar* decoded = g_base64_decode(token.c_str(), &decoded_size);
  if (!decoded || decoded_size == 0 || decoded_size > kMaximumDecodedBytes ||
      std::find(decoded, decoded + decoded_size, '\0') != decoded + decoded_size ||
      !g_utf8_validate(reinterpret_cast<const gchar*>(decoded), decoded_size, nullptr)) {
    g_free(decoded);
    return false;
  }
  gchar* canonical = g_base64_encode(decoded, decoded_size);
  const bool canonical_encoding = canonical && token == canonical;
  if (canonical_encoding) {
    value->assign(reinterpret_cast<const char*>(decoded), decoded_size);
  }
  g_free(canonical);
  g_free(decoded);
  return canonical_encoding;
}

bool parse_inspector_command(const std::string& line, InspectorCommand* command) {
  if (!command) {
    return false;
  }
  std::istringstream input(trim_ascii(line));
  std::string verb;
  std::string request_id;
  std::string stage;
  std::string generation;
  std::string app_index;
  std::string path;
  std::string property;
  std::string value;
  std::string extra;
  input >> verb >> request_id >> stage >> generation;
  gint64 parsed_stage = 0;
  if (!parse_uint64_strict(request_id, &command->request_id) || command->request_id == 0 ||
      command->request_id > G_MAXINT64 || !parse_int64_strict(stage, &parsed_stage) ||
      parsed_stage < std::numeric_limits<long>::min() || parsed_stage > std::numeric_limits<long>::max() ||
      !parse_uint64_strict(generation, &command->generation) || command->generation == 0 ||
      command->generation > G_MAXINT64) {
    return false;
  }
  command->stage = static_cast<long>(parsed_stage);
  if (verb == "inspect-pipeline") {
    command->kind = InspectorCommandKind::kGraph;
    return !(input >> extra);
  }
  input >> app_index >> path;
  guint64 parsed_app_index = 0;
  if (!parse_uint64_strict(app_index, &parsed_app_index) || parsed_app_index > std::numeric_limits<size_t>::max() ||
      !decode_inspector_token(path, &command->element_path)) {
    return false;
  }
  command->app_index = static_cast<size_t>(parsed_app_index);
  if (verb == "inspect-properties") {
    command->kind = InspectorCommandKind::kProperties;
    return !(input >> extra);
  }
  if (verb != "inspect-set-property") {
    return false;
  }
  input >> property >> value;
  command->kind = InspectorCommandKind::kSetProperty;
  return decode_inspector_token(property, &command->property_name) && decode_inspector_token(value, &command->value) &&
      !(input >> extra);
}

bool parse_double_strict(const std::string& value, gdouble* out) {
  if (!out || value.empty()) {
    return false;
  }
  char* end = nullptr;
  errno = 0;
  const gdouble parsed = g_ascii_strtod(value.c_str(), &end);
  if (value.c_str() == end || errno == ERANGE || !std::isfinite(parsed)) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  if (!end || *end != '\0') {
    return false;
  }
  *out = parsed;
  return true;
}

bool parse_int64_strict(const std::string& value, gint64* out) {
  if (!out || value.empty()) {
    return false;
  }
  char* end = nullptr;
  errno = 0;
  const gint64 parsed = g_ascii_strtoll(value.c_str(), &end, 10);
  if (value.c_str() == end || errno == ERANGE) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  if (!end || *end != '\0') {
    return false;
  }
  *out = parsed;
  return true;
}

bool parse_uint64_strict(const std::string& value, guint64* out) {
  if (!out || value.empty() || value[0] == '-') {
    return false;
  }
  char* end = nullptr;
  errno = 0;
  const guint64 parsed = g_ascii_strtoull(value.c_str(), &end, 10);
  if (value.c_str() == end || errno == ERANGE) {
    return false;
  }
  while (end && *end && std::isspace(static_cast<unsigned char>(*end))) {
    ++end;
  }
  if (!end || *end != '\0') {
    return false;
  }
  *out = parsed;
  return true;
}

bool parse_runtime_set_render_window(const std::string& line, guint64* window_id) {
  constexpr absl::string_view kCommand = "set-render-window";
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 ||
      (trimmed.size() > kCommand.size() && !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()])))) {
    return false;
  }
  return parse_uint64_strict(trim_ascii(trimmed.substr(kCommand.size())), window_id) && *window_id > 0;
}

bool parse_runtime_set_preview_active(const std::string& line, std::string* channel, guint64* generation) {
  constexpr absl::string_view kCommand = "set-preview-active";
  if (!channel || !generation)
    return false;
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 || trimmed.size() <= kCommand.size() ||
      !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()]))) {
    return false;
  }
  const std::string arguments = trim_ascii(trimmed.substr(kCommand.size()));
  const size_t separator = arguments.find_first_of(" \t");
  if (separator == std::string::npos)
    return false;
  *channel = arguments.substr(0, separator);
  const std::string generation_text = trim_ascii(arguments.substr(separator));
  return !channel->empty() && parse_uint64_strict(generation_text, generation) && *generation > 0;
}

bool parse_runtime_capture_preview_frame(const std::string& line, std::string* channel, std::string* path) {
  constexpr absl::string_view kCommand = "capture-preview-frame";
  if (!channel || !path) {
    return false;
  }
  const std::string trimmed = trim_ascii(line);
  if (trimmed.rfind(std::string(kCommand), 0) != 0 || trimmed.size() <= kCommand.size() ||
      !std::isspace(static_cast<unsigned char>(trimmed[kCommand.size()]))) {
    return false;
  }
  const std::string arguments = trim_ascii(trimmed.substr(kCommand.size()));
  const size_t separator = arguments.find_first_of(" \t");
  if (separator == std::string::npos) {
    return false;
  }
  *channel = arguments.substr(0, separator);
  *path = trim_ascii(arguments.substr(separator));
  return !channel->empty() && !path->empty();
}

enum class PreviewFrameSaveStatus {
  kSaved,
  kUnavailable,
  kFailed,
};

struct PreviewFrameSaveResult {
  PreviewFrameSaveStatus status{PreviewFrameSaveStatus::kFailed};
  int width{0};
  int height{0};
  std::string message;
  std::optional<hm::gpu_preview::CapturedFrameIdentity> identity;
};

PreviewFrameSaveResult save_preview_frame(GstElement* sink, const fs::path& output_path) {
  // Explicit one-shot diagnostic command only. This intentionally maps one
  // retained sample to host memory and is never used by hstream-ui or any
  // steady-state preview path.
  if (!sink || !g_object_class_find_property(G_OBJECT_GET_CLASS(sink), "last-sample")) {
    return {PreviewFrameSaveStatus::kUnavailable};
  }
  GstSample* sample = nullptr;
  g_object_get(G_OBJECT(sink), "last-sample", &sample, nullptr);
  if (!sample) {
    return {PreviewFrameSaveStatus::kUnavailable};
  }
  auto release_sample = absl::MakeCleanup([sample] { gst_sample_unref(sample); });
  GstCaps* caps = gst_sample_get_caps(sample);
  GstBuffer* buffer = gst_sample_get_buffer(sample);
  GstVideoInfo info;
  if (!caps || !buffer || !gst_video_info_from_caps(&info, caps)) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, "invalid sample"};
  }
  GstVideoFrame frame;
  if (!gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ)) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, "sample map failed"};
  }
  auto unmap_frame = absl::MakeCleanup([&frame] { gst_video_frame_unmap(&frame); });
  const int width = GST_VIDEO_INFO_WIDTH(&info);
  const int height = GST_VIDEO_INFO_HEIGHT(&info);
  const int row_stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
  guint8* pixels = static_cast<guint8*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
  if (!pixels || width <= 0 || height <= 0 || row_stride <= 0) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, "invalid frame layout"};
  }

  cv::Mat bgr;
  switch (GST_VIDEO_INFO_FORMAT(&info)) {
    case GST_VIDEO_FORMAT_BGRx:
    case GST_VIDEO_FORMAT_BGRA: {
      const cv::Mat source(height, width, CV_8UC4, pixels, static_cast<size_t>(row_stride));
      cv::cvtColor(source, bgr, cv::COLOR_BGRA2BGR);
      break;
    }
    case GST_VIDEO_FORMAT_RGBx:
    case GST_VIDEO_FORMAT_RGBA: {
      const cv::Mat source(height, width, CV_8UC4, pixels, static_cast<size_t>(row_stride));
      cv::cvtColor(source, bgr, cv::COLOR_RGBA2BGR);
      break;
    }
    case GST_VIDEO_FORMAT_BGR: {
      const cv::Mat source(height, width, CV_8UC3, pixels, static_cast<size_t>(row_stride));
      bgr = source.clone();
      break;
    }
    case GST_VIDEO_FORMAT_RGB: {
      const cv::Mat source(height, width, CV_8UC3, pixels, static_cast<size_t>(row_stride));
      cv::cvtColor(source, bgr, cv::COLOR_RGB2BGR);
      break;
    }
    default:
      return {PreviewFrameSaveStatus::kFailed, 0, 0, "unsupported frame format"};
  }

  constexpr int kMaximumPreviewWidth = 1600;
  constexpr int kMaximumPreviewHeight = 900;
  const double scale = std::min(
      1.0,
      std::min(static_cast<double>(kMaximumPreviewWidth) / width, static_cast<double>(kMaximumPreviewHeight) / height));
  cv::Mat preview = bgr;
  if (scale < 1.0) {
    cv::resize(
        bgr,
        preview,
        cv::Size(
            std::max(1, static_cast<int>(std::round(width * scale))),
            std::max(1, static_cast<int>(std::round(height * scale)))),
        0.0,
        0.0,
        cv::INTER_AREA);
  }
  try {
    if (!output_path.is_absolute() || !output_path.has_parent_path() || !fs::is_directory(output_path.parent_path())) {
      return {PreviewFrameSaveStatus::kFailed, 0, 0, "output directory is unavailable"};
    }
    const std::vector<int> jpeg_options = {cv::IMWRITE_JPEG_QUALITY, 82};
    if (!cv::imwrite(output_path.string(), preview, jpeg_options)) {
      return {PreviewFrameSaveStatus::kFailed, 0, 0, "JPEG write failed"};
    }
  } catch (const std::exception& exception) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, exception.what()};
  }
  return {PreviewFrameSaveStatus::kSaved, preview.cols, preview.rows};
}

PreviewFrameSaveResult save_gpu_preview_frame(GstElement* sink, const fs::path& output_path) {
  // Explicit one-shot E2E/diagnostic readback only. The steady-state renderer
  // continues to use CUDA/OpenGL interop without mapping pixel planes to CPU.
  std::vector<std::uint8_t> rgba;
  unsigned width = 0;
  unsigned height = 0;
  std::string capture_error;
  std::optional<hm::gpu_preview::CapturedFrameIdentity> identity;
  if (!hm::gpu_preview::capture_presented_frame(sink, &rgba, &width, &height, &capture_error, &identity)) {
    return {PreviewFrameSaveStatus::kUnavailable, 0, 0, capture_error};
  }
  if (width == 0 || height == 0 || rgba.size() != static_cast<size_t>(width) * height * 4U) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, "invalid GPU diagnostic frame"};
  }
  try {
    if (!output_path.is_absolute() || !output_path.has_parent_path() || !fs::is_directory(output_path.parent_path())) {
      return {PreviewFrameSaveStatus::kFailed, 0, 0, "output directory is unavailable"};
    }
    const cv::Mat source(static_cast<int>(height), static_cast<int>(width), CV_8UC4, rgba.data());
    cv::Mat bgr;
    cv::cvtColor(source, bgr, cv::COLOR_RGBA2BGR);
    if (!cv::imwrite(output_path.string(), bgr)) {
      return {PreviewFrameSaveStatus::kFailed, 0, 0, "diagnostic image write failed"};
    }
  } catch (const std::exception& exception) {
    return {PreviewFrameSaveStatus::kFailed, 0, 0, exception.what()};
  }
  return {PreviewFrameSaveStatus::kSaved, static_cast<int>(width), static_cast<int>(height), {}, identity};
}

void report_last_render_sample(GstElement* sink) {
  GstSample* sample = nullptr;
  g_object_get(G_OBJECT(sink), "last-sample", &sample, nullptr);
  if (!sample) {
    g_print("runtime render sample unavailable\n");
    return;
  }
  auto release_sample = absl::MakeCleanup([sample] { gst_sample_unref(sample); });
  GstCaps* caps = gst_sample_get_caps(sample);
  GstBuffer* buffer = gst_sample_get_buffer(sample);
  GstVideoInfo info;
  if (!caps || !buffer || !gst_video_info_from_caps(&info, caps)) {
    g_print("runtime render sample invalid\n");
    return;
  }
  GstVideoFrame frame;
  if (!gst_video_frame_map(&frame, &info, buffer, GST_MAP_READ)) {
    g_print("runtime render sample map failed\n");
    return;
  }
  auto unmap_frame = absl::MakeCleanup([&frame] { gst_video_frame_unmap(&frame); });
  const guint pixel_stride = GST_VIDEO_INFO_COMP_PSTRIDE(&info, 0);
  const guint8* pixels = static_cast<const guint8*>(GST_VIDEO_FRAME_PLANE_DATA(&frame, 0));
  const gint row_stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
  double luminance_sum = 0.0;
  size_t sample_count = 0;
  guint8 minimum_luminance = 255;
  guint8 maximum_luminance = 0;
  if (pixels && pixel_stride >= 3) {
    for (gint y = 0; y < GST_VIDEO_INFO_HEIGHT(&info); y += 16) {
      const guint8* row = pixels + static_cast<ptrdiff_t>(y) * row_stride;
      for (gint x = 0; x < GST_VIDEO_INFO_WIDTH(&info); x += 16) {
        const guint8* pixel = row + static_cast<size_t>(x) * pixel_stride;
        const guint8 luminance = static_cast<guint8>((pixel[0] + pixel[1] + pixel[2]) / 3);
        luminance_sum += luminance;
        minimum_luminance = std::min(minimum_luminance, luminance);
        maximum_luminance = std::max(maximum_luminance, luminance);
        ++sample_count;
      }
    }
  }
  g_print(
      "runtime render sample format=%s width=%u height=%u mean=%.2f range=%u\n",
      gst_video_format_to_string(GST_VIDEO_INFO_FORMAT(&info)),
      GST_VIDEO_INFO_WIDTH(&info),
      GST_VIDEO_INFO_HEIGHT(&info),
      sample_count ? luminance_sum / sample_count : 0.0,
      sample_count ? static_cast<guint>(maximum_luminance - minimum_luminance) : 0);
}

bool set_gvalue_from_string(GValue* gvalue, GParamSpec* pspec, const std::string& value) {
  if (!gvalue || !pspec) {
    return false;
  }
  const GType value_type = G_PARAM_SPEC_VALUE_TYPE(pspec);
  g_value_init(gvalue, value_type);
  if (value_type == G_TYPE_STRING) {
    g_value_set_string(gvalue, value.c_str());
    return true;
  }
  if (value_type == G_TYPE_BOOLEAN) {
    bool parsed = false;
    if (!hm::pipeline::parse_runtime_boolean_property_value(pspec->name, value, &parsed)) {
      return false;
    }
    g_value_set_boolean(gvalue, parsed);
    return true;
  }
  if (value_type == G_TYPE_DOUBLE) {
    gdouble parsed = 0.0;
    if (!parse_double_strict(value, &parsed)) {
      return false;
    }
    g_value_set_double(gvalue, parsed);
    return true;
  }
  if (value_type == G_TYPE_FLOAT) {
    gdouble parsed = 0.0;
    if (!parse_double_strict(value, &parsed)) {
      return false;
    }
    g_value_set_float(gvalue, static_cast<gfloat>(parsed));
    return true;
  }
  if (value_type == G_TYPE_INT) {
    gint64 parsed = 0;
    if (!parse_int64_strict(value, &parsed) || parsed < G_MININT || parsed > G_MAXINT) {
      return false;
    }
    g_value_set_int(gvalue, static_cast<gint>(parsed));
    return true;
  }
  if (value_type == G_TYPE_UINT) {
    guint64 parsed = 0;
    if (!parse_uint64_strict(value, &parsed) || parsed > G_MAXUINT) {
      return false;
    }
    g_value_set_uint(gvalue, static_cast<guint>(parsed));
    return true;
  }
  if (value_type == G_TYPE_INT64) {
    gint64 parsed = 0;
    if (!parse_int64_strict(value, &parsed)) {
      return false;
    }
    g_value_set_int64(gvalue, parsed);
    return true;
  }
  if (value_type == G_TYPE_UINT64) {
    guint64 parsed = 0;
    if (!parse_uint64_strict(value, &parsed)) {
      return false;
    }
    g_value_set_uint64(gvalue, parsed);
    return true;
  }
  return false;
}

const char* inspector_control_kind(hm::pipeline::RuntimeControlKind kind) {
  switch (kind) {
    case hm::pipeline::RuntimeControlKind::Toggle:
      return "toggle";
    case hm::pipeline::RuntimeControlKind::Integer:
      return "integer";
    case hm::pipeline::RuntimeControlKind::Float:
      return "float";
    case hm::pipeline::RuntimeControlKind::Enum:
      return "enum";
    case hm::pipeline::RuntimeControlKind::Text:
      return "text";
  }
  return "text";
}

const char* inspector_apply_mode(hm::pipeline::RuntimeControlApplyMode mode) {
  switch (mode) {
    case hm::pipeline::RuntimeControlApplyMode::Live:
      return "playing";
    case hm::pipeline::RuntimeControlApplyMode::Paused:
      return "paused";
    case hm::pipeline::RuntimeControlApplyMode::Ready:
      return "ready";
    case hm::pipeline::RuntimeControlApplyMode::Restart:
      return "restart";
  }
  return "restart";
}

bool inspector_property_editable(const hm::pipeline::GstPropertyInfo& property) {
  // The inspector intentionally exposes a much narrower write surface than
  // GObject's G_PARAM_WRITABLE bit. Only readable scalar properties whose
  // plugin explicitly advertises GST_PARAM_MUTABLE_PLAYING can be edited.
  // Strings, flags, secrets, construct-time and restart-required properties
  // remain observational even if their setters technically exist.
  return property.readable && property.live_writable && !property.secret && !property.unsafe && !property.flags &&
      property.control_kind != hm::pipeline::RuntimeControlKind::Text;
}

std::string bounded_inspector_value(const std::string& value) {
  constexpr size_t kMaximumCharacters = 8192;
  if (value.size() <= kMaximumCharacters) {
    return value;
  }
  return value.substr(0, kMaximumCharacters) + "... [truncated]";
}

void json_add_string_member(JsonBuilder* builder, const char* name, const std::string& value) {
  json_builder_set_member_name(builder, name);
  json_builder_add_string_value(builder, value.c_str());
}

void json_add_bool_member(JsonBuilder* builder, const char* name, bool value) {
  json_builder_set_member_name(builder, name);
  json_builder_add_boolean_value(builder, value);
}

void json_add_int_member(JsonBuilder* builder, const char* name, gint64 value) {
  json_builder_set_member_name(builder, name);
  json_builder_add_int_value(builder, value);
}

void emit_runtime_json_response(JsonBuilder* builder, const char* prefix) {
  JsonGenerator* generator = json_generator_new();
  JsonNode* root = json_builder_get_root(builder);
  json_generator_set_root(generator, root);
  json_generator_set_pretty(generator, FALSE);
  gchar* document = json_generator_to_data(generator, nullptr);
  g_print("%s %s\n", prefix, document ? document : "{}");
  std::fflush(stdout);
  g_free(document);
  json_node_free(root);
  g_object_unref(generator);
}

JsonBuilder* begin_inspector_response(const char* kind, guint64 request_id, const char* status) {
  JsonBuilder* builder = json_builder_new();
  json_builder_begin_object(builder);
  json_add_int_member(builder, "version", 1);
  json_add_string_member(builder, "kind", kind);
  json_add_int_member(builder, "requestId", static_cast<gint64>(request_id));
  json_add_string_member(builder, "status", status);
  return builder;
}

void finish_inspector_response(JsonBuilder* builder) {
  json_builder_end_object(builder);
  emit_runtime_json_response(builder, "HSTREAM_PIPELINE_INSPECTOR");
  g_object_unref(builder);
}

void emit_inspector_error(
    const char* kind,
    guint64 request_id,
    const std::string& message,
    std::optional<long> stage = std::nullopt,
    std::optional<guint64> generation = std::nullopt) {
  JsonBuilder* builder = begin_inspector_response(kind, request_id, "error");
  if (stage.has_value() && generation.has_value()) {
    json_add_int_member(builder, "stage", *stage);
    json_add_int_member(builder, "generation", static_cast<gint64>(*generation));
  }
  json_add_string_member(builder, "message", bounded_inspector_value(message));
  finish_inspector_response(builder);
}
} // namespace

bool PipelineApplication::set_render_audio_muted_runtime(bool muted) {
  size_t updated = 0;
  auto& app_contexts = stage_app_contexts_.at(current_stage_);
  for (const auto& app : app_contexts) {
    if (!app || !app->pipeline.pipeline) {
      continue;
    }
    for (size_t instance_id = 0; instance_id < MAX_SOURCE_BINS; ++instance_id) {
      GstElement* hmaudio_bin = app->pipeline.instance_bins[instance_id].hmaudio_bin.bin;
      if (!hmaudio_bin) {
        continue;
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
    }
  }
  if (updated == 0) {
    g_printerr("runtime command failed: no local render-audio branch is active\n");
    return false;
  }
  g_print("HSTREAM_RENDER_AUDIO muted=%d branches=%zu\n", muted ? 1 : 0, updated);
  return true;
}

bool PipelineApplication::inspect_pipeline_graph_runtime(
    uint64_t request_id,
    long expected_stage,
    uint64_t expected_generation) {
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    emit_inspector_error(
        "graph",
        request_id,
        "Pipeline reconstruction is in progress; refresh when it completes",
        expected_stage,
        expected_generation);
    return false;
  }
  std::vector<hm::pipeline::GstPipelineGraphInfo> graphs;
  std::string snapshot_error;
  {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
      snapshot_error = "Pipeline reconstruction is in progress; refresh when it completes";
    } else if (current_stage_ != expected_stage || inspector_topology_generation_ != expected_generation) {
      snapshot_error = "Stale pipeline inspector stage/generation; wait for the current session and refresh";
    } else {
      const auto stage = stage_app_contexts_.find(expected_stage);
      if (stage == stage_app_contexts_.end()) {
        snapshot_error = "No active pipeline stage is available";
      } else {
        graphs.resize(stage->second.size());
        for (size_t app_index = 0; app_index < stage->second.size(); ++app_index) {
          const auto& app = stage->second[app_index];
          if (app && app->pipeline.pipeline) {
            graphs[app_index] = hm::pipeline::inspectPipelineGraph(app->pipeline.pipeline);
          }
        }
      }
    }
  }
  if (!snapshot_error.empty()) {
    emit_inspector_error("graph", request_id, snapshot_error, expected_stage, expected_generation);
    return false;
  }

  JsonBuilder* builder = begin_inspector_response("graph", request_id, "ok");
  json_add_int_member(builder, "stage", expected_stage);
  json_add_int_member(builder, "generation", static_cast<gint64>(expected_generation));
  json_builder_set_member_name(builder, "nodes");
  json_builder_begin_array(builder);
  for (size_t app_index = 0; app_index < graphs.size(); ++app_index) {
    for (const hm::pipeline::GstElementInfo& element : graphs[app_index].elements) {
      const std::string node_id = std::to_string(app_index) + ":" + element.path;
      json_builder_begin_object(builder);
      json_add_string_member(builder, "id", node_id);
      json_add_int_member(builder, "appIndex", static_cast<gint64>(app_index));
      json_add_string_member(builder, "path", element.path);
      json_add_string_member(
          builder,
          "parentId",
          element.parent_path.empty() ? "" : std::to_string(app_index) + ":" + element.parent_path);
      json_add_string_member(builder, "name", element.name);
      json_add_string_member(builder, "factory", element.factory_name);
      json_add_string_member(builder, "type", element.type_name);
      json_add_string_member(builder, "state", element.state_name);
      json_add_bool_member(builder, "bin", element.bin);
      json_builder_end_object(builder);
    }
  }
  json_builder_end_array(builder);
  json_builder_set_member_name(builder, "edges");
  json_builder_begin_array(builder);
  for (size_t app_index = 0; app_index < graphs.size(); ++app_index) {
    for (const hm::pipeline::GstConnectionInfo& edge : graphs[app_index].connections) {
      json_builder_begin_object(builder);
      json_add_string_member(builder, "source", std::to_string(app_index) + ":" + edge.source_path);
      json_add_string_member(builder, "sourcePad", edge.source_pad);
      json_add_string_member(builder, "sink", std::to_string(app_index) + ":" + edge.sink_path);
      json_add_string_member(builder, "sinkPad", edge.sink_pad);
      json_builder_end_object(builder);
    }
  }
  json_builder_end_array(builder);
  finish_inspector_response(builder);
  return true;
}

bool PipelineApplication::inspect_element_properties_runtime(
    uint64_t request_id,
    long expected_stage,
    uint64_t expected_generation,
    size_t app_index,
    const std::string& element_path) {
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    emit_inspector_error(
        "properties", request_id, "Pipeline reconstruction is in progress", expected_stage, expected_generation);
    return false;
  }
  std::optional<std::vector<hm::pipeline::GstPropertyInfo>> properties;
  std::string snapshot_error;
  {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
      snapshot_error = "Pipeline reconstruction is in progress";
    } else if (current_stage_ != expected_stage || inspector_topology_generation_ != expected_generation) {
      snapshot_error = "Stale pipeline inspector stage/generation; refresh the graph";
    } else {
      const auto stage = stage_app_contexts_.find(expected_stage);
      if (stage == stage_app_contexts_.end() || app_index >= stage->second.size() || !stage->second[app_index] ||
          !stage->second[app_index]->pipeline.pipeline) {
        snapshot_error = "The selected pipeline instance is unavailable";
      } else {
        GstElement* element =
            hm::pipeline::findElementByPath(stage->second[app_index]->pipeline.pipeline, element_path);
        if (!element) {
          snapshot_error = "The selected element no longer exists; refresh the graph";
        } else {
          auto listed = hm::pipeline::listElementProperties(element);
          gst_object_unref(element);
          if (listed.ok()) {
            properties = std::move(*listed);
          } else {
            snapshot_error = listed.status().ToString();
          }
        }
      }
    }
  }
  if (!properties.has_value()) {
    emit_inspector_error("properties", request_id, snapshot_error, expected_stage, expected_generation);
    return false;
  }

  JsonBuilder* builder = begin_inspector_response("properties", request_id, "ok");
  json_add_int_member(builder, "stage", expected_stage);
  json_add_int_member(builder, "generation", static_cast<gint64>(expected_generation));
  json_add_int_member(builder, "appIndex", static_cast<gint64>(app_index));
  json_add_string_member(builder, "path", element_path);
  json_add_string_member(builder, "nodeId", std::to_string(app_index) + ":" + element_path);
  json_builder_set_member_name(builder, "properties");
  json_builder_begin_array(builder);
  for (const hm::pipeline::GstPropertyInfo& property : *properties) {
    const bool editable = inspector_property_editable(property);
    json_builder_begin_object(builder);
    json_add_string_member(builder, "name", property.name);
    json_add_string_member(builder, "label", property.nick);
    json_add_string_member(builder, "description", property.blurb);
    json_add_string_member(builder, "type", property.type_name);
    json_add_string_member(builder, "kind", inspector_control_kind(property.control_kind));
    json_add_string_member(builder, "applyMode", inspector_apply_mode(property.apply_mode));
    json_add_string_member(builder, "value", bounded_inspector_value(property.serialized_value));
    json_add_string_member(builder, "default", bounded_inspector_value(property.default_value));
    json_add_string_member(builder, "minimum", property.minimum_value);
    json_add_string_member(builder, "maximum", property.maximum_value);
    json_add_bool_member(builder, "readable", property.readable);
    json_add_bool_member(builder, "writable", property.writable);
    json_add_bool_member(builder, "editable", editable);
    json_add_bool_member(builder, "secret", property.secret);
    json_add_string_member(
        builder,
        "editReason",
        editable ? "Live edit"
                 : (property.secret
                        ? "Sensitive value is read-only"
                        : (!property.writable ? "Read-only property"
                                              : (!property.live_writable ? "Requires a safer pipeline state or restart"
                                                                         : "Unsupported live editor type"))));
    json_builder_set_member_name(builder, "choices");
    json_builder_begin_array(builder);
    for (const hm::pipeline::GstEnumValueInfo& choice : property.enum_values) {
      json_builder_begin_object(builder);
      json_add_string_member(builder, "name", choice.name);
      json_add_string_member(builder, "nick", choice.nick);
      json_add_int_member(builder, "value", choice.value);
      json_builder_end_object(builder);
    }
    json_builder_end_array(builder);
    json_builder_end_object(builder);
  }
  json_builder_end_array(builder);
  finish_inspector_response(builder);
  return true;
}

bool PipelineApplication::set_inspected_element_property_runtime(
    uint64_t request_id,
    long expected_stage,
    uint64_t expected_generation,
    size_t app_index,
    const std::string& element_path,
    const std::string& property_name,
    const std::string& value) {
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    emit_inspector_error(
        "set-result", request_id, "Pipeline reconstruction is in progress", expected_stage, expected_generation);
    return false;
  }
  std::string mutation_error;
  {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
      mutation_error = "Pipeline reconstruction is in progress";
    } else if (current_stage_ != expected_stage || inspector_topology_generation_ != expected_generation) {
      mutation_error = "Stale pipeline inspector stage/generation; refresh the graph";
    } else if (web_rotation_ && web_rotation_->pending()) {
      mutation_error = "rotation-pending";
    } else {
      const auto stage = stage_app_contexts_.find(expected_stage);
      if (stage == stage_app_contexts_.end() || app_index >= stage->second.size() || !stage->second[app_index] ||
          !stage->second[app_index]->pipeline.pipeline) {
        mutation_error = "The selected pipeline instance is unavailable";
      } else {
        GstElement* element =
            hm::pipeline::findElementByPath(stage->second[app_index]->pipeline.pipeline, element_path);
        if (!element) {
          mutation_error = "The selected element no longer exists; refresh the graph";
        } else {
          auto properties = hm::pipeline::listElementProperties(element);
          if (!properties.ok()) {
            mutation_error = properties.status().ToString();
          } else {
            const auto property = std::find_if(properties->begin(), properties->end(), [&](const auto& candidate) {
              return candidate.name == property_name;
            });
            if (property == properties->end() || !inspector_property_editable(*property)) {
              mutation_error = "This property is not approved for live editing";
            } else {
              const absl::Status status = hm::pipeline::setElementPropertyFromString(element, property_name, value);
              if (!status.ok()) {
                mutation_error = status.ToString();
              }
            }
          }
          gst_object_unref(element);
        }
      }
    }
  }
  if (!mutation_error.empty()) {
    emit_inspector_error("set-result", request_id, mutation_error, expected_stage, expected_generation);
    return false;
  }
  JsonBuilder* builder = begin_inspector_response("set-result", request_id, "ok");
  json_add_int_member(builder, "stage", expected_stage);
  json_add_int_member(builder, "generation", static_cast<gint64>(expected_generation));
  json_add_int_member(builder, "appIndex", static_cast<gint64>(app_index));
  json_add_string_member(builder, "path", element_path);
  json_add_string_member(builder, "nodeId", std::to_string(app_index) + ":" + element_path);
  json_add_string_member(builder, "property", property_name);
  finish_inspector_response(builder);
  return true;
}

bool PipelineApplication::set_tone_controls_runtime(const std::string& line) {
  hm::diagnostics::Breadcrumb("runtime-command", "set-tone-controls");
  hm::program::ToneControlCommand command;
  const auto parsed = hm::program::ParseToneControlCommand(line, &command);
  std::string reason;
  std::string message;
  std::string tone_element;
  bool applied = false;
  bool resolved_high_bit_depth = false;
  std::vector<hm::program::ToneControlValue> readback;
  {
    // The same fence as inspector mutations: a reconstruction waits for an
    // admitted transaction, and a request waiting on this lock rechecks the
    // current topology before looking up any element or changing a property.
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    if (command.request_id && command.request_id <= last_tone_request_id_) {
      reason = "stale-request";
      message = "Tone request IDs must increase for this process; duplicate IDs are not reapplied";
    } else {
      if (command.request_id)
        last_tone_request_id_ = command.request_id;
      if (!parsed.ok()) {
        reason = "invalid-command";
        message = parsed.message();
      } else if (int8_sample_output_) {
        reason = "capture-active";
        message = "Tone mutations are unavailable during INT8 sample capture";
      } else if (
          pipeline_recreation_active_.load(std::memory_order_acquire) ||
          runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
        reason = "reconstructing";
        message = "Pipeline reconstruction is in progress";
      } else if (!command.query && web_rotation_ && web_rotation_->pending()) {
        reason = "rotation-pending";
        message = "Live Rotation is still being finalized";
      } else if (runtime_seek_pending_) {
        reason = "seeking";
        message = "Playback seek or frame recovery is in progress";
      } else if (current_stage_ != command.stage || inspector_topology_generation_ != command.generation) {
        reason = "stale-session";
        message = "Tone request stage/topology generation is no longer current";
      } else {
        const auto stage = stage_app_contexts_.find(current_stage_);
        if (stage == stage_app_contexts_.end() || stage->second.size() != 1 || !stage->second.front() ||
            !stage->second.front()->pipeline.pipeline) {
          reason = "unsupported-topology";
          message = "Typed tone controls require exactly one active pipeline";
        } else {
          GstElement* pipeline = stage->second.front()->pipeline.pipeline;
          GstElement* stitcher = gst_bin_get_by_name(GST_BIN(pipeline), "hmstitcher0");
          gboolean high_bit_depth = FALSE;
          if (stitcher) {
            GParamSpec* precision = g_object_class_find_property(G_OBJECT_GET_CLASS(stitcher), "high-bit-depth");
            if (!precision || G_PARAM_SPEC_VALUE_TYPE(precision) != G_TYPE_BOOLEAN ||
                !(precision->flags & G_PARAM_READABLE)) {
              reason = "precision-unavailable";
              message = "Active stitcher does not expose its resolved precision";
            } else {
              g_object_get(stitcher, "high-bit-depth", &high_bit_depth, nullptr);
            }
            gst_object_unref(stitcher);
          }
          if (reason.empty() && (current_stage_ < 0 || stitching_calibration_only_) && !high_bit_depth) {
            reason = "ineligible-calibration";
            message = "Live calibration tone controls require high-bit-depth stitching";
          }
          resolved_high_bit_depth = high_bit_depth;
          if (reason.empty() && command.query) {
            tone_element = high_bit_depth ? "hmstitcher0" : "playcropper0";
            GstElement* owner = gst_bin_get_by_name(GST_BIN(pipeline), tone_element.c_str());
            if (!owner) {
              reason = "tone-unavailable";
              message = "Active pipeline does not contain its tone owner";
            } else {
              for (const auto& spec : hm::program::kToneControls) {
                GParamSpec* property = g_object_class_find_property(G_OBJECT_GET_CLASS(owner), spec.property);
                if (!property || !(property->flags & G_PARAM_READABLE) || !(property->flags & G_PARAM_WRITABLE)) {
                  reason = "tone-unavailable";
                  message = std::string("Active tone property is unavailable: ") + spec.id;
                  break;
                }
                GValue value = G_VALUE_INIT;
                g_value_init(&value, G_PARAM_SPEC_VALUE_TYPE(property));
                g_object_get_property(G_OBJECT(owner), spec.property, &value);
                double native_value = std::numeric_limits<double>::quiet_NaN();
                if (G_VALUE_HOLDS_DOUBLE(&value))
                  native_value = g_value_get_double(&value);
                else if (G_VALUE_HOLDS_FLOAT(&value))
                  native_value = g_value_get_float(&value);
                else if (G_VALUE_HOLDS_BOOLEAN(&value))
                  native_value = g_value_get_boolean(&value) ? 1 : 0;
                else if (G_VALUE_HOLDS_INT(&value))
                  native_value = g_value_get_int(&value);
                else if (G_VALUE_HOLDS_UINT(&value))
                  native_value = g_value_get_uint(&value);
                g_value_unset(&value);
                const double units = native_value * spec.divisor;
                const double integral = std::round(units);
                // Plugins may expose a double backed by float storage. Allow
                // its roundoff only; fractional slider steps stay unavailable.
                const double tolerance = 8 * std::numeric_limits<float>::epsilon() * std::max(1.0, std::abs(units));
                if (!std::isfinite(units) || integral < spec.minimum || integral > spec.maximum ||
                    std::abs(units - integral) > tolerance) {
                  reason = "unrepresentable-value";
                  message = std::string("Active tone value cannot be represented by the shared slider: ") + spec.id;
                  break;
                }
                readback.push_back({spec.id, static_cast<int>(integral)});
              }
              gst_object_unref(owner);
            }
            applied = reason.empty();
          } else if (reason.empty()) {
            std::vector<std::tuple<std::string, std::string, std::string>> assignments;
            for (const auto& spec : hm::program::kToneControls) {
              const auto control =
                  std::find_if(command.controls.begin(), command.controls.end(), [&](const auto& item) {
                    return item.id == spec.id;
                  });
              if (control == command.controls.end())
                continue;
              const auto property = hm::program::BuildTonePropertyCommand(control->id, control->value, high_bit_depth);
              if (!property.ok()) {
                reason = "invalid-command";
                message = property.status().message();
                break;
              }
              tone_element = property->element;
              assignments.emplace_back(property->element, property->property, property->value);
            }
            if (reason.empty()) {
              // Reuse the Qt batch's prepare/validate/rollback and committed
              // override replay. Only the correlated reply acknowledges this
              // request; legacy per-property success lines are suppressed.
              applied = set_element_properties_runtime(assignments, &message, false);
              if (!applied)
                reason = "apply-rejected";
            }
          }
        }
      }
    }
  }
  JsonBuilder* reply = begin_inspector_response(
      command.query ? "descriptor" : "set-result", command.request_id, applied ? "ok" : "error");
  json_add_int_member(reply, "stage", command.stage);
  json_add_int_member(reply, "generation", static_cast<gint64>(command.generation));
  if (!applied) {
    json_add_string_member(reply, "reason", reason);
    json_add_string_member(reply, "message", message);
  } else {
    json_add_string_member(reply, "element", tone_element);
    json_add_bool_member(reply, "highBitDepth", resolved_high_bit_depth);
    json_builder_set_member_name(reply, "controls");
    json_builder_begin_array(reply);
    for (const auto& control : command.query ? readback : command.controls) {
      json_builder_begin_object(reply);
      json_add_string_member(reply, "id", control.id);
      json_add_int_member(reply, "value", control.value);
      if (command.query) {
        const auto* spec = hm::program::FindToneControl(control.id);
        json_add_string_member(reply, "label", spec->label);
        json_add_int_member(reply, "minimum", spec->minimum);
        json_add_int_member(reply, "maximum", spec->maximum);
        json_add_int_member(reply, "step", 1);
        json_add_int_member(reply, "divisor", spec->divisor);
      }
      json_builder_end_object(reply);
    }
    json_builder_end_array(reply);
  }
  json_builder_end_object(reply);
  emit_runtime_json_response(reply, "HSTREAM_TONE_CONTROLS");
  g_object_unref(reply);
  return applied;
}

bool PipelineApplication::set_element_property_runtime(
    const std::string& element_name,
    const std::string& property_name,
    const std::string& value) {
  if (element_name.empty() || property_name.empty()) {
    g_printerr("runtime command failed: missing element or property\n");
    return false;
  }
  // The list is of what a command may name. A replay restores what this application recorded,
  // which is a command the list admitted when it was given, or a setting of the application's
  // own that no command may name: the scoreboard corners it hands to the stitcher.
  if (!replaying_runtime_properties_ && !hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {
    g_printerr(
        "runtime command failed: property is not live-mutable here: %s.%s\n",
        element_name.c_str(),
        property_name.c_str());
    return false;
  }
  PreparedRuntimeProperty prepared;
  if (!prepare_runtime_property(element_name, property_name, value, &prepared)) {
    return false;
  }
  auto prepared_cleanup = absl::MakeCleanup([&prepared]() {
    if (prepared.owned_file_path.has_value()) {
      ::unlink(prepared.owned_file_path->c_str());
    }
  });
  auto& app_ctx = stage_app_contexts_.at(current_stage_);
  for (const auto& app : app_ctx) {
    if (!app || !app->pipeline.pipeline) {
      continue;
    }
    GstElement* element = gst_bin_get_by_name(GST_BIN(app->pipeline.pipeline), element_name.c_str());
    if (!element) {
      continue;
    }
    GParamSpec* pspec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), property_name.c_str());
    if (!pspec) {
      gst_object_unref(element);
      g_printerr(
          "runtime command failed: element %s has no property %s\n", element_name.c_str(), property_name.c_str());
      return false;
    }
    GValue gvalue = G_VALUE_INIT;
    if (!set_gvalue_from_string(&gvalue, pspec, prepared.applied_value)) {
      if (G_IS_VALUE(&gvalue)) {
        g_value_unset(&gvalue);
      }
      gst_object_unref(element);
      g_printerr(
          "runtime command failed: unsupported property type for %s.%s\n", element_name.c_str(), property_name.c_str());
      return false;
    }
    if (g_param_value_validate(pspec, &gvalue)) {
      g_value_unset(&gvalue);
      gst_object_unref(element);
      g_printerr(
          "runtime command failed: value out of range for %s.%s=%s\n",
          element_name.c_str(),
          property_name.c_str(),
          prepared.original_value.c_str());
      return false;
    }
    const guint apply_delay_ms = test_delay_ms("HM_TEST_RUNTIME_PROPERTY_APPLY_DELAY_MS");
    if (!replaying_runtime_properties_ && apply_delay_ms > 0 && prepared.owned_file_path.has_value()) {
      g_print(
          "HSTREAM_RUNTIME_PROPERTY status=captured element=%s property=%s original=%s\n",
          element_name.c_str(),
          property_name.c_str(),
          prepared.original_value.c_str());
      std::fflush(stdout);
      g_usleep(static_cast<gulong>(apply_delay_ms) * 1000);
    }
    g_object_set_property(G_OBJECT(element), property_name.c_str(), &gvalue);
    g_value_unset(&gvalue);
    GParamSpec* status_pspec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), "last-property-set-ok");
    if (status_pspec && G_PARAM_SPEC_VALUE_TYPE(status_pspec) == G_TYPE_BOOLEAN) {
      gboolean accepted = TRUE;
      g_object_get(G_OBJECT(element), "last-property-set-ok", &accepted, nullptr);
      if (!accepted) {
        gst_object_unref(element);
        g_printerr(
            "runtime command failed: plugin rejected %s.%s=%s\n",
            element_name.c_str(),
            property_name.c_str(),
            prepared.original_value.c_str());
        return false;
      }
    }
    // A command that moved the cropper's scoreboard corners: the stitcher leaves the same corners
    // untoned. A replay gives each element what was recorded for it.
    const bool cropper_corners = !replaying_runtime_properties_ && property_name == "scoreboard-perspective-polygon" &&
        element == app->pipeline.common_elements.hmplaycropper_bin.playcropper;
    // An output epoch the stitcher was given: the corners recorded for a rebuild follow the ones it carries.
    const bool stitcher_epoch = !replaying_runtime_properties_ && property_name == "stitched-output-epoch" &&
        element == app->pipeline.hmstitcher_bin.elem_hmstitcher;
    gst_object_unref(element);
    if (!replaying_runtime_properties_) {
      commit_runtime_property(element_name, property_name, prepared);
    }
    if (cropper_corners)
      give_stitcher_scoreboard_corners(app.get(), prepared.original_value);
    if (stitcher_epoch)
      record_epoch_scoreboard_corners(app.get(), prepared.original_value);
    g_print(
        "runtime property %s %s=%s\n", element_name.c_str(), property_name.c_str(), prepared.original_value.c_str());
    return true;
  }
  g_printerr("runtime command failed: element not found: %s\n", element_name.c_str());
  return false;
}

bool PipelineApplication::set_element_properties_runtime(
    const std::vector<std::tuple<std::string, std::string, std::string>>& assignments,
    std::string* failure_reason,
    bool emit_legacy_ack) {
  if (failure_reason)
    failure_reason->clear();
  const auto fail = [failure_reason](const std::string& reason) {
    if (failure_reason)
      *failure_reason = reason;
    return false;
  };
  struct PendingAssignment {
    GstElement* element{nullptr};
    // The graph the element is in.
    AppCtx* app{nullptr};
    std::string element_name;
    std::string property_name;
    PreparedRuntimeProperty prepared;
    GParamSpec* pspec{nullptr};
    GValue requested = G_VALUE_INIT;
    GValue previous = G_VALUE_INIT;
  };
  std::vector<PendingAssignment> pending;
  auto cleanup = absl::MakeCleanup([&]() {
    for (PendingAssignment& assignment : pending) {
      if (G_IS_VALUE(&assignment.requested)) {
        g_value_unset(&assignment.requested);
      }
      if (G_IS_VALUE(&assignment.previous)) {
        g_value_unset(&assignment.previous);
      }
      if (assignment.element) {
        gst_object_unref(assignment.element);
      }
      if (assignment.prepared.owned_file_path.has_value()) {
        ::unlink(assignment.prepared.owned_file_path->c_str());
      }
    }
  });
  auto& app_ctx = stage_app_contexts_.at(current_stage_);
  for (const auto& [element_name, property_name, value] : assignments) {
    if (!hm::pipeline::is_allowlisted_runtime_property(element_name, property_name)) {
      g_printerr(
          "runtime command failed: property is not live-mutable here: %s.%s\n",
          element_name.c_str(),
          property_name.c_str());
      return fail("property-not-live: " + element_name + "." + property_name);
    }
    GstElement* element = nullptr;
    AppCtx* owner = nullptr;
    for (const auto& app : app_ctx) {
      if (app && app->pipeline.pipeline &&
          (element = gst_bin_get_by_name(GST_BIN(app->pipeline.pipeline), element_name.c_str()))) {
        owner = app.get();
        break;
      }
    }
    if (!element) {
      g_printerr("runtime command failed: element not found: %s\n", element_name.c_str());
      return fail("missing-element: " + element_name);
    }
    PendingAssignment assignment;
    assignment.element = element;
    assignment.app = owner;
    assignment.element_name = element_name;
    assignment.property_name = property_name;
    if (!prepare_runtime_property(element_name, property_name, value, &assignment.prepared)) {
      assignment.prepared.original_value = value;
      pending.push_back(std::move(assignment));
      return fail("property-preparation-failed: " + element_name + "." + property_name);
    }
    assignment.pspec = g_object_class_find_property(G_OBJECT_GET_CLASS(element), property_name.c_str());
    if (!assignment.pspec ||
        !set_gvalue_from_string(&assignment.requested, assignment.pspec, assignment.prepared.applied_value) ||
        g_param_value_validate(assignment.pspec, &assignment.requested)) {
      pending.push_back(std::move(assignment));
      g_printerr(
          "runtime command failed: invalid value for %s.%s=%s\n",
          element_name.c_str(),
          property_name.c_str(),
          value.c_str());
      return fail("invalid-property-value: " + element_name + "." + property_name);
    }
    if (assignments.size() > 1 && (assignment.pspec->flags & G_PARAM_READABLE) == 0) {
      pending.push_back(std::move(assignment));
      g_printerr(
          "runtime command failed: property has no rollback snapshot: %s.%s\n",
          element_name.c_str(),
          property_name.c_str());
      return fail("property-not-readable: " + element_name + "." + property_name);
    }
    g_value_init(&assignment.previous, G_PARAM_SPEC_VALUE_TYPE(assignment.pspec));
    if ((assignment.pspec->flags & G_PARAM_READABLE) != 0) {
      g_object_get_property(G_OBJECT(element), property_name.c_str(), &assignment.previous);
    }
    pending.push_back(std::move(assignment));
  }
  const guint apply_delay_ms = test_delay_ms("HM_TEST_RUNTIME_PROPERTY_APPLY_DELAY_MS");
  if (!replaying_runtime_properties_ && apply_delay_ms > 0) {
    bool captured_file = false;
    for (const PendingAssignment& assignment : pending) {
      if (!assignment.prepared.owned_file_path.has_value()) {
        continue;
      }
      captured_file = true;
      g_print(
          "HSTREAM_RUNTIME_PROPERTY status=captured element=%s property=%s original=%s\n",
          assignment.element_name.c_str(),
          assignment.property_name.c_str(),
          assignment.prepared.original_value.c_str());
    }
    if (captured_file) {
      std::fflush(stdout);
      g_usleep(static_cast<gulong>(apply_delay_ms) * 1000);
    }
  }
  size_t applied = 0;
  for (; applied < pending.size(); ++applied) {
    PendingAssignment& assignment = pending[applied];
    g_object_set_property(G_OBJECT(assignment.element), assignment.property_name.c_str(), &assignment.requested);
    GParamSpec* status = g_object_class_find_property(G_OBJECT_GET_CLASS(assignment.element), "last-property-set-ok");
    gboolean accepted = TRUE;
    if (status && G_PARAM_SPEC_VALUE_TYPE(status) == G_TYPE_BOOLEAN) {
      g_object_get(G_OBJECT(assignment.element), "last-property-set-ok", &accepted, nullptr);
    }
    if (!accepted) {
      break;
    }
  }
  if (applied != pending.size()) {
    const size_t failed_index = applied;
    while (applied > 0) {
      --applied;
      PendingAssignment& assignment = pending[applied];
      g_object_set_property(G_OBJECT(assignment.element), assignment.property_name.c_str(), &assignment.previous);
    }
    const PendingAssignment& failed = pending[failed_index];
    g_printerr(
        "runtime command failed: plugin rejected %s.%s=%s\n",
        failed.element_name.c_str(),
        failed.property_name.c_str(),
        failed.prepared.original_value.c_str());
    return fail("property-rejected: " + failed.element_name + "." + failed.property_name);
  }
  for (const PendingAssignment& assignment : pending) {
    if (!replaying_runtime_properties_) {
      commit_runtime_property(assignment.element_name, assignment.property_name, assignment.prepared);
      // As for a single command: the stitcher follows corners a command gave the cropper.
      if (assignment.property_name == "scoreboard-perspective-polygon" &&
          assignment.element == assignment.app->pipeline.common_elements.hmplaycropper_bin.playcropper)
        give_stitcher_scoreboard_corners(assignment.app, assignment.prepared.original_value);
      // And the corners recorded for a rebuild follow the ones an output epoch carries.
      if (assignment.property_name == "stitched-output-epoch" &&
          assignment.element == assignment.app->pipeline.hmstitcher_bin.elem_hmstitcher)
        record_epoch_scoreboard_corners(assignment.app, assignment.prepared.original_value);
    }
    if (emit_legacy_ack)
      g_print(
          "runtime property %s %s=%s\n",
          assignment.element_name.c_str(),
          assignment.property_name.c_str(),
          assignment.prepared.original_value.c_str());
  }
  return true;
}

bool PipelineApplication::prepare_runtime_property(
    const std::string& element_name,
    const std::string& property_name,
    const std::string& value,
    PreparedRuntimeProperty* prepared) {
  if (!prepared) {
    return false;
  }
  prepared->original_value = value;
  prepared->applied_value = value;
  if (property_name == "runtime-tuning-config-file") {
    gchar* contents = nullptr;
    gsize size = 0;
    GError* error = nullptr;
    if (!g_file_get_contents(value.c_str(), &contents, &size, &error)) {
      g_printerr(
          "runtime command failed: could not snapshot %s for recreation: %s\n",
          value.c_str(),
          error ? error->message : "unknown error");
      if (error) {
        g_error_free(error);
      }
      return false;
    }
    prepared->replay_file_contents.emplace(contents, size);
    g_free(contents);

    const auto tuning_status = DsPlayTrackerLoadRuntimeTuningContents(*prepared->replay_file_contents);
    if (!tuning_status.ok()) {
      g_printerr(
          "runtime command failed: invalid runtime tuning for %s.%s: %s\n",
          element_name.c_str(),
          property_name.c_str(),
          tuning_status.status().ToString().c_str());
      return false;
    }

    // Sparse tuning deltas with the same target set and fields supersede one
    // another. This keeps rapid slider motion bounded without discarding
    // independent earlier adjustments that must be replayed in order.
    try {
      const YAML::Node document = YAML::Load(*prepared->replay_file_contents);
      const YAML::Node play_tracker = document["play-tracker"];
      const YAML::Node tuning = play_tracker["hstream-runtime-tuning"];
      std::vector<std::string> keys;
      if (tuning && tuning.IsMap()) {
        for (const auto& entry : tuning) {
          keys.push_back(entry.first.as<std::string>());
        }
      }
      std::sort(keys.begin(), keys.end());
      std::ostringstream group;
      group << (play_tracker["hstream-apply-to-fast-box"] ? play_tracker["hstream-apply-to-fast-box"].as<bool>()
                                                          : false)
            << ':'
            << (play_tracker["hstream-apply-to-follower-box"] ? play_tracker["hstream-apply-to-follower-box"].as<bool>()
                                                              : true);
      for (const std::string& key : keys) {
        group << ':' << key;
      }
      prepared->replay_group = group.str();
    } catch (const std::exception& error) {
      g_printerr("runtime command failed: could not index runtime tuning for recreation: %s\n", error.what());
      return false;
    }
    std::string failure_reason;
    std::string owned_path;
    if (!materialize_secure_runtime_file(*prepared->replay_file_contents, &owned_path, &failure_reason)) {
      g_printerr(
          "runtime command failed: could not materialize owned tuning for %s.%s: %s\n",
          element_name.c_str(),
          property_name.c_str(),
          failure_reason.c_str());
      return false;
    }
    prepared->owned_file_path = owned_path;
    prepared->applied_value = std::move(owned_path);
  }
  return true;
}

void PipelineApplication::commit_runtime_property(
    const std::string& element_name,
    const std::string& property_name,
    const PreparedRuntimeProperty& prepared) {
  // Selection is an operator action, not a setting to repeat after a seek/restart.
  if (property_name == "scoreboard-reselect")
    return;
  // A scripted per-element drawing write is newer than whatever the desktop
  // last selected, so stop restoring that selection over the top of it.
  if (property_name == "player-drawing-layers")
    player_drawing_layers_.reset();
  runtime_property_overrides_.erase(
      std::remove_if(
          runtime_property_overrides_.begin(),
          runtime_property_overrides_.end(),
          [&](const RuntimePropertyOverride& assignment) {
            if (assignment.element_name != element_name || assignment.property_name != property_name) {
              return false;
            }
            return !prepared.replay_group.has_value() || assignment.replay_group == prepared.replay_group;
          }),
      runtime_property_overrides_.end());
  runtime_property_overrides_.push_back(
      {element_name, property_name, prepared.original_value, prepared.replay_file_contents, prepared.replay_group});
}

bool PipelineApplication::reapply_runtime_properties() {
  replaying_runtime_properties_ = true;
  auto replay_cleanup = absl::MakeCleanup([this]() { replaying_runtime_properties_ = false; });
  // A stitcher takes scoreboard corners for the rotation it has when it is given them, and a rebuilt one starts
  // at the launch's. It is given its output epoch first, whatever was recorded first: an epoch that was sent
  // again, as the desktop sends a turned output's own angle, is recorded behind the corners chosen on that
  // output, and given in that order the corners would be taken for the launch's output and the board toned.
  std::vector<const RuntimePropertyOverride*> replay;
  replay.reserve(runtime_property_overrides_.size());
  for (const bool epoch : {true, false}) {
    for (const RuntimePropertyOverride& assignment : runtime_property_overrides_) {
      if ((assignment.property_name == "stitched-output-epoch") == epoch)
        replay.push_back(&assignment);
    }
  }
  for (const RuntimePropertyOverride* const recorded : replay) {
    const RuntimePropertyOverride& assignment = *recorded;
    std::string replay_value = assignment.value;
    std::optional<std::string> replay_path;
    if (assignment.replay_file_contents.has_value()) {
      GError* error = nullptr;
      gchar* path = nullptr;
      const gint fd = g_file_open_tmp("hstream-runtime-tuning-XXXXXX.yaml", &path, &error);
      if (fd < 0 || !path) {
        g_printerr(
            "runtime command failed: could not create replay file for %s.%s: %s\n",
            assignment.element_name.c_str(),
            assignment.property_name.c_str(),
            error ? error->message : "unknown error");
        if (error) {
          g_error_free(error);
        }
        if (fd >= 0) {
          ::close(fd);
        }
        g_free(path);
        return false;
      }
      replay_path = path;
      g_free(path);
      size_t written = 0;
      while (written < assignment.replay_file_contents->size()) {
        const ssize_t result = ::write(
            fd, assignment.replay_file_contents->data() + written, assignment.replay_file_contents->size() - written);
        if (result > 0) {
          written += static_cast<size_t>(result);
          continue;
        }
        if (result < 0 && errno == EINTR) {
          continue;
        }
        break;
      }
      const int close_result = ::close(fd);
      if (written != assignment.replay_file_contents->size() || close_result != 0) {
        g_printerr(
            "runtime command failed: could not materialize replay file for %s.%s: %s\n",
            assignment.element_name.c_str(),
            assignment.property_name.c_str(),
            std::strerror(errno));
        ::unlink(replay_path->c_str());
        return false;
      }
      replay_value = *replay_path;
    }
    const bool applied = set_element_property_runtime(assignment.element_name, assignment.property_name, replay_value);
    if (replay_path.has_value()) {
      ::unlink(replay_path->c_str());
    }
    if (!applied) {
      g_printerr(
          "runtime command failed: could not restore %s.%s after pipeline recreation\n",
          assignment.element_name.c_str(),
          assignment.property_name.c_str());
      return false;
    }
  }
  return true;
}

std::optional<std::string> PipelineApplication::current_scoreboard_position() const {
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end() || stage->second.size() != 1 || !stage->second.front() ||
      !stage->second.front()->pipeline.pipeline)
    return std::nullopt;
  GstElement* cropper = gst_bin_get_by_name(GST_BIN(stage->second.front()->pipeline.pipeline), "playcropper0");
  if (!cropper)
    return std::nullopt;
  auto cleanup = absl::MakeCleanup([&] { gst_object_unref(cropper); });
  const auto* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(cropper), "scoreboard-position");
  if (!spec || G_PARAM_SPEC_VALUE_TYPE(spec) != G_TYPE_STRING)
    return std::nullopt;
  gchar* value = nullptr;
  g_object_get(cropper, "scoreboard-position", &value, nullptr);
  const std::string position = value ? value : "";
  g_free(value);
  if (position != "upper-left" && position != "upper-center" && position != "upper-right")
    return std::nullopt;
  return position;
}

bool PipelineApplication::handle_runtime_command_line(const std::string& line) {
  const std::string trimmed_line = trim_ascii(line);
  // Full browser seeks replace the preview on a worker. Readers must enter
  // through the same short fence as inspector queries before borrowing it.
  // Never wait for reconstruction: Stop must remain responsive.
  const bool typed_preview = trimmed_line.rfind("preview-", 0) == 0 ||
      trimmed_line.rfind("web-player-drawing", 0) == 0 || trimmed_line.rfind("web-scoreboard", 0) == 0 ||
      trimmed_line.rfind("web-camera-controls", 0) == 0 || trimmed_line.rfind("web-rotation-controls", 0) == 0;
  std::unique_lock<std::mutex> preview_lock(pipeline_access_mu_, std::defer_lock);
  bool preview_reconstructing = false;
  if (typed_preview) {
    preview_reconstructing = pipeline_recreation_active_.load(std::memory_order_acquire);
    if (!preview_reconstructing) {
      preview_lock.lock();
      preview_reconstructing = pipeline_recreation_active_.load(std::memory_order_acquire);
    }
  }
  const bool overlay_query =
      trimmed_line == "preview-overlays-query" || trimmed_line.rfind("preview-overlays-query ", 0) == 0;
  if (overlay_query || trimmed_line == "preview-overlays" || trimmed_line.rfind("preview-overlays ", 0) == 0) {
    const auto request =
        hm::preview::ParseWebPreviewOverlays(trim_ascii(trimmed_line.substr(overlay_query ? 22 : 16)), overlay_query);
    if (!request.ok()) {
      g_printerr("runtime preview overlays rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    const auto reply = hm::preview::ApplyWebPreviewOverlays(
        *request,
        !preview_reconstructing && web_preview_ && web_preview_->available() ? web_preview_->identity()
                                                                             : hm::preview::RouteOwner::Session{},
        preview_overlay_state_,
        preview_reconstructing                                            ? "reconstructing"
            : !overlay_query && web_rotation_ && web_rotation_->pending() ? "rotation-pending"
            : web_preview_                                                ? web_preview_->MutationBlockReason()
                                                                          : "preview-unavailable",
        [this, &request](const auto& selection) {
          return web_preview_ && apply_preview_overlay_state(selection, true, request->command.generation);
        });
    g_print("HSTREAM_PREVIEW_OVERLAY_STATE %s\n", reply.c_str());
    std::fflush(stdout);
    if (overlay_query && !preview_reconstructing && web_preview_)
      web_preview_->RefreshOverlayStatus(request->session);
    return true;
  }
  if (trimmed_line == "preview-route" || trimmed_line.rfind("preview-route ", 0) == 0) {
    const auto request = hm::preview::ParseWebPreviewRoute(trim_ascii(trimmed_line.substr(13)));
    if (!request.ok()) {
      g_printerr("runtime preview route rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    const auto reply = preview_reconstructing
        ? hm::preview::WebPreviewRouteReply(*request, {hm::preview::RouteOwner::Status::kFailed, "reconstructing"})
        : web_preview_
        ? web_preview_->Command(*request)
        : hm::preview::WebPreviewRouteReply(
              *request, {hm::preview::RouteOwner::Status::kUnconfigured, "selectable-preview-unavailable"});
    g_print("HSTREAM_PREVIEW_ROUTE %s\n", reply.c_str());
    std::fflush(stdout);
    return true;
  }
  if (trimmed_line.rfind("web-rotation-controls ", 0) == 0 ||
      trimmed_line.rfind("web-rotation-controls-query ", 0) == 0) {
    const bool query = trimmed_line.rfind("web-rotation-controls-query ", 0) == 0;
    const auto request = hm::preview::ParseWebRotationControls(
        trim_ascii(trimmed_line.substr(query ? 28 : 22)),
        web_rotation_ ? web_rotation_->ranges() : hm::program::RotationControlValues{},
        query);
    if (!request.ok()) {
      g_printerr("runtime rotation controls rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    if (preview_reconstructing || !web_rotation_) {
      g_print(
          "HSTREAM_WEB_ROTATION_CONTROLS %s\n",
          hm::preview::WebRotationControlsReply(
              *request,
              "failed",
              preview_reconstructing ? "reconstructing" : "rotation-unavailable",
              std::nullopt,
              std::nullopt,
              web_rotation_ && web_rotation_->suppressed())
              .c_str());
      std::fflush(stdout);
      return false;
    }
    return web_rotation_->Handle(*request);
  }
  if (trimmed_line.rfind("web-camera-controls ", 0) == 0 || trimmed_line.rfind("web-camera-controls-query ", 0) == 0) {
    const bool query = trimmed_line.rfind("web-camera-controls-query ", 0) == 0;
    const auto request = hm::preview::ParseWebCameraControls(
        trim_ascii(trimmed_line.substr(query ? 26 : 20)),
        web_camera_defaults_.value_or(hm::tracking::CameraControlValues{}),
        query);
    if (!request.ok()) {
      g_printerr("runtime camera controls rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    std::string status = "failed", reason;
    if (preview_reconstructing) {
      reason = "reconstructing";
    } else if (
        !web_preview_ || !(request->session == web_preview_->identity()) || request->session.stage != current_stage_ ||
        request->session.topology != inspector_topology_generation_) {
      reason = "stale-session";
    } else if (stitching_calibration_only_ || current_stage_ != 0 || !web_camera_controls_) {
      reason = "program-unavailable";
    } else if (query) {
      status = "state";
    } else if (web_rotation_ && web_rotation_->pending()) {
      reason = "rotation-pending";
    } else if (runtime_seek_pending_) {
      reason = "seeking";
    } else if (!(reason = web_preview_->MutationBlockReason()).empty()) {
    } else {
      auto values = *web_camera_controls_;
      std::set<std::string> changed;
      for (const auto& [id, value] : request->controls) {
        values[id] = value;
        changed.insert(id);
      }
      const auto document = hm::tracking::BuildPlaytrackerRuntimeControls(
          web_camera_base_, values, *web_camera_defaults_, changed, request->force_all_targets);
      if (!document.ok()) {
        reason = "invalid-runtime-tuning";
      } else {
        std::string path;
        if (materialize_secure_runtime_file(YAML::Dump(*document) + "\n", &path, &reason)) {
          auto remove = absl::MakeCleanup([&path] { ::unlink(path.c_str()); });
          if (set_element_properties_runtime(
                  {{"dsplaytracker0", "runtime-tuning-config-file", path}}, &reason, false)) {
            web_camera_controls_ = std::move(values);
            status = "applied";
          }
        }
      }
    }
    g_print(
        "HSTREAM_WEB_CAMERA_CONTROLS %s\n",
        hm::preview::WebCameraControlsReply(
            *request, status, reason, preview_reconstructing ? std::nullopt : web_camera_controls_)
            .c_str());
    std::fflush(stdout);
    return reason.empty();
  }
  if (trimmed_line.rfind("web-scoreboard ", 0) == 0) {
    const auto request = hm::preview::ParseWebScoreboard(trim_ascii(trimmed_line.substr(15)));
    if (!request.ok()) {
      g_printerr("runtime scoreboard rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    std::string status = "failed", reason;
    if (preview_reconstructing) {
      reason = "reconstructing";
    } else if (
        !web_preview_ || !(request->session == web_preview_->identity()) || request->session.stage != current_stage_ ||
        request->session.topology != inspector_topology_generation_) {
      reason = "stale-session";
    } else if (stitching_calibration_only_ || current_stage_ != 0 || !current_scoreboard_position()) {
      reason = "program-unavailable";
    } else if (request->action == "query") {
      status = "state";
    } else if (web_rotation_ && web_rotation_->pending()) {
      reason = "rotation-pending";
    } else if (runtime_seek_pending_) {
      reason = "seeking";
    } else if (!(reason = web_preview_->MutationBlockReason()).empty()) {
    } else if (!set_element_property_runtime(
                   "playcropper0",
                   request->action == "position" ? "scoreboard-position" : "scoreboard-reselect",
                   request->action == "position" ? request->position : "1")) {
      reason = "native-property-rejected";
    } else {
      status = "applied";
    }
    g_print(
        "HSTREAM_WEB_SCOREBOARD %s\n",
        hm::preview::WebScoreboardReply(
            *request, status, reason, preview_reconstructing ? std::nullopt : current_scoreboard_position())
            .c_str());
    std::fflush(stdout);
    return reason.empty();
  }
  if (trimmed_line.rfind("web-player-drawing ", 0) == 0 || trimmed_line.rfind("web-player-drawing-query ", 0) == 0) {
    const bool query = trimmed_line.rfind("web-player-drawing-query ", 0) == 0;
    const auto request = hm::preview::ParseWebPlayerDrawing(trim_ascii(trimmed_line.substr(query ? 25 : 19)), query);
    if (!request.ok()) {
      g_printerr("runtime player drawing rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    std::string status = "failed", reason;
    if (preview_reconstructing) {
      reason = "reconstructing";
    } else if (
        !web_preview_ || !(request->session == web_preview_->identity()) || request->session.stage != current_stage_ ||
        request->session.topology != inspector_topology_generation_) {
      reason = "stale-session";
    } else if (stitching_calibration_only_ || current_stage_ != 0) {
      reason = "program-unavailable";
    } else if (query) {
      status = "state";
    } else if (web_rotation_ && web_rotation_->pending()) {
      reason = "rotation-pending";
    } else if (runtime_seek_pending_ || pipeline_recreation_active_.load(std::memory_order_acquire)) {
      reason = "seeking";
    } else if (!(reason = web_preview_->MutationBlockReason()).empty()) {
    } else if (!apply_player_drawing_layers(request->layers)) {
      reason = "no-drawing-targets";
    } else {
      player_drawing_layers_ = request->layers;
      status = "applied";
    }
    g_print(
        "HSTREAM_WEB_PLAYER_DRAWING %s\n",
        hm::preview::WebPlayerDrawingReply(
            *request,
            status,
            reason,
            preview_reconstructing ? player_drawing_layers_.value_or(0) : current_player_drawing_layers())
            .c_str());
    std::fflush(stdout);
    return reason.empty();
  }
  if (trimmed_line == "preview-seek" || trimmed_line.rfind("preview-seek ", 0) == 0) {
    const auto request = hm::preview::ParseWebPreviewSeek(trim_ascii(trimmed_line.substr(12)));
    if (!request.ok()) {
      g_printerr("runtime preview seek rejected: %s\n", request.status().ToString().c_str());
      return false;
    }
    const auto reply = [&](const char* status, const char* reason) {
      g_print(
          "HSTREAM_PREVIEW_SEEK %s\n",
          hm::preview::WebPreviewSeekReply(*request, status, reason, request->session.topology).c_str());
      std::fflush(stdout);
    };
    if (preview_reconstructing) {
      reply("failed", "reconstructing");
      return false;
    }
    if (!web_preview_ || !(request->session == web_preview_->identity()) || request->session.stage != current_stage_ ||
        request->session.topology != inspector_topology_generation_) {
      reply("failed", "stale-session");
      return false;
    }
    if (web_rotation_ && web_rotation_->pending()) {
      reply("failed", "rotation-pending");
      return false;
    }
    if (web_seek_pending_ || runtime_seek_pending_ || runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
      reply("failed", "seek-in-progress");
      return false;
    }
    // Seek admission takes this mutex itself while establishing the worker fence.
    preview_lock.unlock();
    web_seek_pending_ = *request;
    const bool admitted = request->delta_ns ? seek_runtime_relative(*request->delta_ns, request->request_id)
                                            : seek_runtime(request->position_ns, request->request_id);
    if (!admitted) {
      if (web_seek_pending_) {
        web_seek_pending_.reset();
        reply("failed", "native-seek-rejected");
      }
      return false;
    }
    reply("accepted", "");
    return true;
  }
  if (trimmed_line == "set-tone-controls" || trimmed_line.rfind("set-tone-controls ", 0) == 0 ||
      trimmed_line.rfind("set-tone-controls\t", 0) == 0 || trimmed_line == "query-tone-controls" ||
      trimmed_line.rfind("query-tone-controls ", 0) == 0 || trimmed_line.rfind("query-tone-controls\t", 0) == 0)
    return set_tone_controls_runtime(trimmed_line);
  if (int8_sample_output_) {
    g_printerr("Runtime mutations are unavailable during INT8 sample capture\n");
    return false;
  }
  constexpr absl::string_view kResetProgressCommand = "reset-progress-rate";
  constexpr absl::string_view kSeekRelativeCommand = "seek-relative";
  constexpr absl::string_view kSeekCommand = "seek";
  hm::diagnostics::Breadcrumb("runtime-command", trimmed_line.substr(0, trimmed_line.find_first_of(" \t")));
  if (trimmed_line.rfind("scoreboard-presented ", 0) == 0) {
    std::istringstream input(trimmed_line);
    std::string command, token;
    input >> command;
    std::array<guint64, 4> ids{};
    for (auto& id : ids)
      if (!(input >> token) || !parse_uint64_strict(token, &id) || !id)
        return false;
    if (input >> token)
      return false;
    const bool ready = publish_paused_layout_frame(ids[0], ReceiverRequest{ids[1], ids[2], ids[3]});
    hm::WriteRuntimeRecord(TO_STRING(
                               "HSTREAM_SCOREBOARD_PRESENTED status="
                               << (ready ? "ready" : "failed") << " generation=" << ids[0] << " peer=" << ids[1]
                               << " operation=" << ids[2] << " sequence=" << ids[3])
                               .c_str());
    return ready;
  }
  const bool prepare_process_pause = trimmed_line.rfind("process-pause ", 0) == 0;
  const bool resume_process_pause = trimmed_line.rfind("process-resume ", 0) == 0;
  if (prepare_process_pause || resume_process_pause) {
    guint64 generation = 0;
    if (!parse_uint64_strict(trim_ascii(trimmed_line.substr(trimmed_line.find(' ') + 1)), &generation) ||
        generation == 0) {
      g_printerr("runtime command failed: process pause/resume requires a positive generation\n");
      return false;
    }
    if (prepare_process_pause &&
        (runtime_seek_pending_ || pipeline_recreation_active_.load(std::memory_order_acquire))) {
      g_printerr("runtime process pause failed: seek still pending\n");
      return false;
    }
    if (prepare_process_pause && generation > process_pause_generation_) {
      // Freeze the shared GStreamer clock and the audio device before the UI
      // stops process threads. Otherwise the physical playback cursor advances
      // during SIGSTOP and queued PCM is irrecoverably late after SIGCONT.
      std::vector<std::weak_ptr<HmApp>> paused;
      const auto stage = stage_app_contexts_.find(current_stage_);
      if (stage != stage_app_contexts_.end()) {
        for (const auto& context : stage->second) {
          const auto owner = hm::gst::PacedPlayback::Find(context->pipeline.pipeline);
          if (!owner && !hm::scoreboard::PausedLayoutFrame::Requested())
            continue;
          GstState state = GST_STATE_NULL;
          gst_element_get_state(context->pipeline.pipeline, &state, nullptr, 0);
          if (state != GST_STATE_PLAYING)
            continue;
          if (!pause_pipeline(context.get())) {
            resume_pipeline(context.get());
            for (const auto& previous : paused) {
              if (const auto retained = previous.lock()) {
                resume_pipeline(retained.get());
              }
            }
            g_printerr("runtime process pause failed: paced pipeline did not quiesce\n");
            return false;
          }
          paused.push_back(context);
        }
      }
      process_clock_paused_.insert(process_clock_paused_.end(), paused.begin(), paused.end());
      process_pause_generation_ = generation;
      process_pause_active_ = true;
      hm::scoreboard::CameraClock::SetPaused(true);
      set_uri_playlist_process_paused(TRUE);
      if (hm::scoreboard::PausedLayoutFrame::Requested())
        publish_paused_layout_frame(generation);
      // The UI may stop all threads as soon as it reads this acknowledgment.
      g_print("HSTREAM_PROCESS_PAUSE status=prepared generation=%" G_GUINT64_FORMAT "\n", generation);
      std::fflush(stdout);
      return true;
    }
    if (resume_process_pause && generation == process_pause_generation_) {
      if (hm::scoreboard::PausedLayoutFrame::Requested()) {
        std::lock_guard lock(pipeline_access_mu_);
        if (!pipeline_recreation_active_.load(std::memory_order_acquire))
          for (const auto& route : ui_preview_channels_)
            hm::gpu_preview::hold_presented_frame(route.second.sink, {});
      }
      for (const auto& paused : process_clock_paused_) {
        const auto context = paused.lock();
        if (!context || !context->pipeline.pipeline)
          continue;
        if (!resume_pipeline(context.get())) {
          g_printerr("runtime process resume failed: paced pipeline did not restart\n");
          return false;
        }
      }
      process_clock_paused_.clear();
      process_pause_active_ = false;
      hm::scoreboard::CameraClock::SetPaused(false);
      set_uri_playlist_process_paused(FALSE);
      g_print("HSTREAM_PROCESS_PAUSE status=resumed generation=%" G_GUINT64_FORMAT "\n", generation);
      std::fflush(stdout);
      return true;
    }
    g_printerr("runtime command ignored: stale process pause/resume generation=%" G_GUINT64_FORMAT "\n", generation);
    return false;
  }
  constexpr absl::string_view kRenderAudioMutedCommand = "set-render-audio-muted";
  if (hm::pipeline_internal::is_preview_overlay_command(trimmed_line)) {
    if (web_preview_) {
      g_printerr("Selectable browser sessions require the fenced preview-overlays command\n");
      return false;
    }
    hm::pipeline_internal::PreviewOverlayCommand command;
    if (!hm::pipeline_internal::parse_preview_overlay_command(trimmed_line, &command)) {
      emit_preview_protocol(
          "HSTREAM_PREVIEW_OVERLAYS status=failed generation=0 players=0 play=0 rink=0 "
          "reason=malformed-command\n");
      return false;
    }
    return set_preview_overlays_runtime(command);
  }
  constexpr absl::string_view kPlayerDrawingCommand = "set-player-drawing";
  if (trimmed_line.rfind(std::string(kPlayerDrawingCommand), 0) == 0) {
    guint64 generation = 0;
    guint layers = 0;
    if (std::sscanf(
            trimmed_line.c_str() + kPlayerDrawingCommand.size(), "%" G_GUINT64_FORMAT " %u", &generation, &layers) !=
            2 ||
        generation == 0) {
      g_print("HSTREAM_PLAYER_DRAWING status=failed generation=0 layers=0 reason=malformed-command\n");
      std::fflush(stdout);
      return false;
    }
    return set_player_drawing_runtime(generation, layers);
  }
  if (trimmed_line.rfind("inspect-", 0) == 0) {
    InspectorCommand command;
    if (!parse_inspector_command(trimmed_line, &command)) {
      emit_inspector_error("command", 0, "Malformed pipeline inspector command");
      return false;
    }
    switch (command.kind) {
      case InspectorCommandKind::kGraph:
        return inspect_pipeline_graph_runtime(command.request_id, command.stage, command.generation);
      case InspectorCommandKind::kProperties:
        return inspect_element_properties_runtime(
            command.request_id, command.stage, command.generation, command.app_index, command.element_path);
      case InspectorCommandKind::kSetProperty:
        return set_inspected_element_property_runtime(
            command.request_id,
            command.stage,
            command.generation,
            command.app_index,
            command.element_path,
            command.property_name,
            command.value);
    }
  }
  if (trimmed_line.rfind(std::string(kSeekRelativeCommand), 0) == 0 &&
      trimmed_line.size() > kSeekRelativeCommand.size() &&
      std::isspace(static_cast<unsigned char>(trimmed_line[kSeekRelativeCommand.size()]))) {
    const std::string arguments = trim_ascii(trimmed_line.substr(kSeekRelativeCommand.size()));
    const size_t separator = arguments.find_first_of(" \t");
    gint64 delta_ns = 0;
    guint64 generation = 0;
    if (separator == std::string::npos || !parse_int64_strict(trim_ascii(arguments.substr(0, separator)), &delta_ns) ||
        delta_ns == 0 || !parse_uint64_strict(trim_ascii(arguments.substr(separator)), &generation) ||
        generation == 0) {
      g_printerr("runtime command failed: seek-relative requires nonzero delta-ns and a positive generation\n");
      return false;
    }
    return seek_runtime_relative(delta_ns, generation);
  }
  if (trimmed_line.rfind(std::string(kSeekCommand), 0) == 0 && trimmed_line.size() > kSeekCommand.size() &&
      std::isspace(static_cast<unsigned char>(trimmed_line[kSeekCommand.size()]))) {
    const std::string arguments = trim_ascii(trimmed_line.substr(kSeekCommand.size()));
    const size_t separator = arguments.find_first_of(" \t");
    guint64 target_ns = 0;
    guint64 generation = 0;
    if (separator == std::string::npos ||
        !parse_uint64_strict(trim_ascii(arguments.substr(0, separator)), &target_ns) ||
        !parse_uint64_strict(trim_ascii(arguments.substr(separator)), &generation) || generation == 0) {
      g_printerr("runtime command failed: seek requires position-ns and a positive generation\n");
      return false;
    }
    return seek_runtime(target_ns, generation);
  }
  if (trimmed_line.rfind(std::string(kRenderAudioMutedCommand), 0) == 0 &&
      trimmed_line.size() > kRenderAudioMutedCommand.size() &&
      std::isspace(static_cast<unsigned char>(trimmed_line[kRenderAudioMutedCommand.size()]))) {
    const std::string value = trim_ascii(trimmed_line.substr(kRenderAudioMutedCommand.size()));
    if (value != "0" && value != "1") {
      g_printerr("runtime command failed: set-render-audio-muted requires 0 or 1\n");
      return false;
    }
    return set_render_audio_muted_runtime(value == "1");
  }
  if (trimmed_line.rfind(std::string(kResetProgressCommand), 0) == 0 &&
      trimmed_line.size() > kResetProgressCommand.size() &&
      std::isspace(static_cast<unsigned char>(trimmed_line[kResetProgressCommand.size()]))) {
    guint64 generation = 0;
    if (!parse_uint64_strict(trim_ascii(trimmed_line.substr(kResetProgressCommand.size())), &generation) ||
        generation == 0) {
      g_printerr("runtime command failed: reset-progress-rate requires a positive generation\n");
      return false;
    }
    reset_playback_progress_rates(generation);
    return true;
  }
  std::string active_preview_channel;
  guint64 preview_generation = 0;
  if (parse_runtime_set_preview_active(line, &active_preview_channel, &preview_generation)) {
    return set_preview_active_runtime(active_preview_channel, preview_generation);
  }
  guint64 window_id = 0;
  if (parse_runtime_set_render_window(line, &window_id)) {
    return set_render_window_runtime(window_id);
  }
  std::string preview_channel;
  std::string preview_path;
  if (parse_runtime_capture_preview_frame(line, &preview_channel, &preview_path)) {
    return capture_preview_frame_runtime(preview_channel, preview_path);
  }
  std::vector<std::tuple<std::string, std::string, std::string>> assignments;
  if (parse_runtime_set_properties(line, &assignments)) {
    if (web_rotation_ && web_rotation_->pending()) {
      g_printerr("runtime command failed: rotation-pending\n");
      return false;
    }
    return set_element_properties_runtime(assignments);
  }
  std::string element_name;
  std::string property_name;
  std::string value;
  if (!parse_runtime_set_property(line, &element_name, &property_name, &value)) {
    g_printerr(
        "runtime command failed: expected: set-preview-active <program|stitched|sourceN|none> <generation>, "
        "set-preview-overlays <generation> <players:0|1> <play:0|1> <rink:0|1>, "
        "set-render-window <xid>, set-render-audio-muted <0|1>, capture-preview-frame <main|stitched|sourceN> "
        "<jpg-path>, seek <position-ns> <generation>, seek-relative <delta-ns> <generation>, set-properties "
        "<element property=value;...>, reset-progress-rate <generation>, inspect-pipeline <request-id>, "
        "inspect-properties <request-id> <app-index> <base64-path>, inspect-set-property <request-id> "
        "<app-index> <base64-path> <base64-property> <base64-value>, or set-property <element> <property=value>\n");
    return false;
  }
  if (web_rotation_ && web_rotation_->pending()) {
    g_printerr("runtime command failed: rotation-pending\n");
    return false;
  }
  return set_element_property_runtime(element_name, property_name, value);
}

bool PipelineApplication::runtime_seek_is_local_render_only() const {
  const bool private_browser = web_preview_ && !web_preview_run_id_.empty();
  auto is_render_type = [private_browser](NvDsSinkType type) {
    if (private_browser)
      return type == NV_DS_SINK_WEBRTC;
#if defined(IS_TEGRA)
    return type == NV_DS_SINK_RENDER_3D || type == NV_DS_SINK_RENDER_DRM;
#else
    return type == NV_DS_SINK_RENDER_EGL || type == NV_DS_SINK_RENDER_DRM;
#endif
  };
  if (enabled_sink_types_.empty()) {
    return false;
  }
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end() || stage->second.empty()) {
    return false;
  }
  if (private_browser && stage->second.size() != 1)
    return false;
  const size_t stage_index = static_cast<size_t>(std::distance(stage_app_contexts_.cbegin(), stage));
  if (enabled_sink_types_.size() != 1 && stage_index >= enabled_sink_types_.size()) {
    return false;
  }
  const auto& requested_types =
      enabled_sink_types_.size() == 1 ? enabled_sink_types_.front() : enabled_sink_types_.at(stage_index);
  const bool requested_render =
      !requested_types.empty() && std::all_of(requested_types.begin(), requested_types.end(), is_render_type);
  if (!requested_render) {
    return false;
  }
  bool active_render = false;
  for (const auto& app_context : stage->second) {
    if (!app_context) {
      continue;
    }
    if (app_context->telemetry_replay)
      return false;
    if (private_browser) {
      bool file_source = false;
      for (guint index = 0; index < app_context->config.num_source_sub_bins; ++index) {
        const auto& source = app_context->config.multi_source_config[index];
        if (!source.enable)
          continue;
        if (source.type != NV_DS_SOURCE_URI && source.type != NV_DS_SOURCE_URI_MULTIPLE)
          return false;
        file_source = true;
      }
      if (!file_source)
        return false;
    }
    if (private_browser && app_context->config.dsplaytracker_config.enable) {
      for (const auto& property : app_context->config.dsplaytracker_config.private_properties) {
        auto name = property.name;
        std::replace(name.begin(), name.end(), '_', '-');
        if ((name == "telemetry-csv-dir" || name == "telemetry-db-dir") && !property.value.empty())
          return false;
      }
    }
    for (guint index = 0; index < app_context->config.num_sink_sub_bins; ++index) {
      const NvDsSinkSubBinConfig& sink = app_context->config.sink_bin_sub_bin_config[index];
      if (!sink.enable) {
        continue;
      }
      if (!is_render_type(sink.type)) {
        return false;
      }
      active_render = true;
    }
  }
  return active_render;
}

bool PipelineApplication::seek_runtime(uint64_t target_ns, uint64_t generation) {
  return seek_runtime_impl(target_ns, std::nullopt, generation);
}

bool PipelineApplication::seek_runtime_relative(gint64 delta_ns, uint64_t generation) {
  return seek_runtime_impl(0, delta_ns, generation);
}

bool PipelineApplication::seek_runtime_impl(
    uint64_t target_ns,
    std::optional<gint64> relative_delta_ns,
    uint64_t generation) {
  auto reject = [generation](const char* status, const char* reason) {
    g_print("HSTREAM_SEEK status=%s generation=%" G_GUINT64_FORMAT " reason=%s\n", status, generation, reason);
    std::fflush(stdout);
    return false;
  };
  if (!runtime_seek_is_local_render_only()) {
    return reject("rejected", "nonlocal-output-active");
  }
  if (runtime_seek_pending_ || runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
    return reject("rejected", "seek-in-progress");
  }
  if (stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
    return reject("rejected", "stitching-calibration-active");
  }
  if (!ui_preview_window_ids_.empty() && preview_routes_.selected_channel().empty()) {
    return reject("rejected", "local-render-disabled");
  }
  if (web_preview_ && web_preview_->selection() == "none")
    return reject("rejected", "local-render-disabled");
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end() || stage->second.empty()) {
    return reject("failed", "pipeline-unavailable");
  }
  if (stage->second.size() != 1 || !stage->second.front()) {
    return reject("rejected", "multiple-pipelines-unsupported");
  }

  AppCtx* app_context = stage->second.front().get();
  std::string configured_telemetry_csv_dir;
  for (const hm::gst::PluginProperty& property : app_context->config.dsplaytracker_config.private_properties) {
    std::string normalized_name = property.name;
    std::replace(normalized_name.begin(), normalized_name.end(), '_', '-');
    if (normalized_name == "telemetry-csv-dir" || normalized_name == "telemetry-db-dir") {
      configured_telemetry_csv_dir = property.value;
    }
  }
  const bool telemetry_capture_active =
      app_context->config.dsplaytracker_config.enable && !configured_telemetry_csv_dir.empty();
  if (telemetry_capture_active) {
    // Lossless captures must not skip source frames or splice playback epochs.
    // Reject before mutating sources or the telemetry owner's camera state.
    return reject("rejected", "telemetry-capture-active");
  }
  GstElement* pipeline = app_context->pipeline.pipeline;
  if (!pipeline) {
    return reject("failed", "pipeline-unavailable");
  }
  GstState current_state = GST_STATE_NULL;
  GstState pending_state = GST_STATE_VOID_PENDING;
  const GstStateChangeReturn state_result = gst_element_get_state(pipeline, &current_state, &pending_state, 0);
  if (state_result == GST_STATE_CHANGE_FAILURE || current_state != GST_STATE_PLAYING) {
    return reject("rejected", "pipeline-not-playing");
  }
  guint enabled_file_sources = 0;
  for (guint source_index = 0; source_index < app_context->config.num_source_sub_bins; ++source_index) {
    const NvDsSourceConfig& source = app_context->config.multi_source_config[source_index];
    if (!source.enable) {
      continue;
    }
    if (source.type != NV_DS_SOURCE_URI && source.type != NV_DS_SOURCE_URI_MULTIPLE) {
      return reject("rejected", "source-not-seekable");
    }
    ++enabled_file_sources;
  }
  if (enabled_file_sources == 0) {
    return reject("rejected", "source-not-seekable");
  }

  uint64_t clamped_target_ns = target_ns;
  if (relative_delta_ns.has_value()) {
    uint64_t relative_position;
    if (app_context->pipeline.multi_src_bin.has_uri_playlist) {
      relative_position = observed_playback_position_ns(app_context->index);
      if (relative_position == GST_CLOCK_TIME_NONE)
        return reject("failed", "position-unavailable");
    } else {
      gint64 pipeline_position_ns = -1;
      if (!gst_element_query_position(pipeline, GST_FORMAT_TIME, &pipeline_position_ns) || pipeline_position_ns < 0)
        return reject("failed", "position-unavailable");
      const auto queried_position = static_cast<uint64_t>(pipeline_position_ns);
      relative_position = queried_position > start_time_ns_ ? queried_position - start_time_ns_ : 0;
    }
    const gint64 delta_ns = *relative_delta_ns;
    if (delta_ns > 0) {
      const uint64_t forward_ns = static_cast<uint64_t>(delta_ns);
      clamped_target_ns = forward_ns > G_MAXUINT64 - relative_position ? G_MAXUINT64 : relative_position + forward_ns;
    } else {
      const uint64_t backward_ns =
          delta_ns == G_MININT64 ? static_cast<uint64_t>(G_MAXINT64) + 1 : static_cast<uint64_t>(-delta_ns);
      clamped_target_ns = backward_ns >= relative_position ? 0 : relative_position - backward_ns;
    }
  }
  if (time_limit_seconds_ > 0) {
    clamped_target_ns = std::min(clamped_target_ns, static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND);
  }
  const uint64_t playback_horizon = playback_horizon_ns(app_context);
  if (playback_horizon == GST_CLOCK_TIME_NONE || playback_horizon == 0) {
    return reject("rejected", "duration-unavailable");
  }
  // Media durations are exclusive endpoints. The initial playlist planners
  // correctly reject a target at permanent EOS, while the UI slider can
  // naturally emit its maximum. Leave at least one second (or two frames for
  // very low frame-rate media) for the exact-pair barrier and downstream frame
  // acknowledgement before decoder EOS arrives.
  uint64_t endpoint_margin_ns = GST_SECOND;
  for (guint source_index = 0; source_index < app_context->config.num_source_sub_bins; ++source_index) {
    const NvDsSourceConfig& source = app_context->config.multi_source_config[source_index];
    if (!source.enable) {
      continue;
    }
    const uint64_t frame_duration_ns = source.camera_fps_n > 0 && source.camera_fps_d > 0
        ? gst_util_uint64_scale(GST_SECOND, source.camera_fps_d, source.camera_fps_n)
        : frame_duration_for_source_ns(source);
    if (frame_duration_ns == GST_CLOCK_TIME_NONE || frame_duration_ns == 0) {
      continue;
    }
    endpoint_margin_ns =
        std::max(endpoint_margin_ns, frame_duration_ns > G_MAXUINT64 / 2 ? G_MAXUINT64 : frame_duration_ns * 2);
  }
  const uint64_t last_seekable_position_ns =
      playback_horizon > endpoint_margin_ns ? playback_horizon - endpoint_margin_ns : 0;
  clamped_target_ns = std::min(clamped_target_ns, last_seekable_position_ns);
  if (clamped_target_ns > static_cast<uint64_t>(G_MAXINT64) - start_time_ns_) {
    return reject("failed", "position-overflow");
  }
  if (!app_context->pipeline.multi_src_bin.uri_playlist_exact_pairing_enabled) {
    for (guint audio_index = 0; audio_index < MAX_SOURCE_BINS; ++audio_index) {
      const NvDsHmAudioConfig& audio = app_context->config.hmaudio_config[audio_index];
      if (audio.enable && audio.src == SRC_FILE) {
        return reject("rejected", "standalone-audio-seek-unsupported");
      }
    }
    // Promote ordinary file URIs to one-entry logical playlists for the
    // replacement generation. Their decoded-pad trim can then position before
    // preroll without issuing the NVIDIA decoder flushing seek that can wedge
    // while PAUSED.
    for (guint source_index = 0; source_index < app_context->config.num_source_sub_bins; ++source_index) {
      NvDsSourceConfig& source = app_context->config.multi_source_config[source_index];
      if (!source.enable || (source.uri_list && *source.uri_list)) {
        continue;
      }
      if (!source.uri || !*source.uri) {
        return reject("failed", "source-uri-unavailable");
      }
      source.uri_list = g_strdup(source.uri);
    }
  }
  // Reopen sources at the selected epoch using the startup chapter/keyframe
  // planner. Retain the GPU processing graph; only legacy preview topologies
  // and standalone audio need the full reconstruction fallback.
  runtime_seek_blocks_pause_.store(true, std::memory_order_release);
  runtime_seek_pending_ = RuntimeSeekPending{
      .app_ctx = app_context,
      .generation = generation,
      .target_ns = clamped_target_ns,
      .phase = RuntimeSeekPhase::kRecreating,
      .deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(runtime_seek_recreation_timeout_ms()),
  };
  runtime_seek_recreation_timed_out_ = false;
  runtime_seek_shutdown_requested_ = false;
  runtime_seek_recovery_frame_generation_.store(0, std::memory_order_release);
  if (g_getenv("HM_TEST_URI_PLAYLIST_SCHEDULE_SUSPEND_RACE")) {
    if (!exercise_uri_playlist_schedule_suspend_race_for_test(&app_context->pipeline.multi_src_bin, 0, 5000)) {
      g_printerr("URI-playlist schedule/suspend ownership regression failed\n");
      finish_runtime_seek("failed", "playlist-callback-fence-failed");
      return false;
    }
    g_print("HSTREAM_URI_PLAYLIST_CALLBACK status=race-fenced action=switch source=0\n");
  } else if (
      g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_PENDING_PLAYLIST_CALLBACK") &&
      !queue_uri_playlist_switch_callback_for_test(&app_context->pipeline.multi_src_bin, 0, 5000)) {
    g_printerr("Could not queue the requested URI-playlist boundary callback for lifecycle testing\n");
  }
  // Decoder streaming threads schedule physical-boundary work on this main
  // context. Invalidate and remove that generation before the worker can
  // clear mutexes or replace GstElements in the reused AppCtx.
  std::thread test_pipeline_reader;
  std::atomic<bool> test_pipeline_reader_entered{false};
  const guint test_reader_delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_READER_DELAY_MS");
  if (test_reader_delay_ms > 0) {
    test_pipeline_reader = std::thread([this, app_context, test_reader_delay_ms, &test_pipeline_reader_entered] {
      if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
        return;
      }
      std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
      if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
        return;
      }
      test_pipeline_reader_entered.store(true, std::memory_order_release);
      g_print("HSTREAM_PIPELINE_READER status=entered\n");
      GstState state = GST_STATE_NULL;
      GstState pending = GST_STATE_VOID_PENDING;
      if (app_context->pipeline.pipeline) {
        gst_element_get_state(app_context->pipeline.pipeline, &state, &pending, 0);
      }
      g_usleep(static_cast<gulong>(test_reader_delay_ms) * 1000);
      g_print("HSTREAM_PIPELINE_READER status=released\n");
    });
    while (!test_pipeline_reader_entered.load(std::memory_order_acquire)) {
      std::this_thread::yield();
    }
  }
  runtime_seek_recreation_active_.store(true, std::memory_order_release);
  begin_pipeline_recreation();
  if (test_pipeline_reader.joinable()) {
    test_pipeline_reader.join();
  }
  // A streaming callback may have reached the timed-run limit while this
  // main-context command waited to quiesce it. The already-earned stop wins;
  // do not let a new seek reset and erase that request.
  if (quit_ || timed_run_stop_requested_.load(std::memory_order_acquire)) {
    end_pipeline_recreation();
    runtime_seek_recreation_active_.store(false, std::memory_order_release);
    finish_runtime_seek("failed", "pipeline-stopping");
    return false;
  }
  suspend_uri_playlist_main_context_callbacks(&app_context->pipeline.multi_src_bin);
  if (app_context->config.enable_perf_measurement) {
    // perf_cb queries app_context->pipeline from an independent GLib timeout;
    // remove it on the main context before the worker owns that storage.
    pause_perf_measurement(&app_context->perf_struct);
  }
  app_context->defer_bus_watch = TRUE;
  detach_pipeline_bus_watch(app_context);
  // Soup owns main-context sources internally. Closing its connection/server
  // from the reconstruction worker can race their dispatch and corrupt source
  // reference counts. Retire them here, along with preview status callbacks,
  // before handing the graph to that worker.
  try {
    if (web_preview_) {
      bool source_linked_audio = true;
      for (const auto& audio : app_context->config.hmaudio_config)
        source_linked_audio = source_linked_audio && (!audio.enable || audio.src == SRC_SOURCE_BIN);
      if (source_render_window_ids_.empty() && !app_context->config.use_nvmultiurisrcbin && source_linked_audio) {
        const auto status = web_preview_->BeginSourceSeek();
        if (!status.ok())
          throw std::runtime_error(status.ToString());
      } else {
        web_preview_->RetireCallbacks();
      }
    }
    if (g_getenv("HM_TEST_RUNTIME_SEEK_WORKER_UNAVAILABLE")) {
      throw std::runtime_error("injected runtime seek worker construction failure");
    }
    runtime_seek_recreation_thread_ = std::thread(
        &PipelineApplication::runtime_seek_recreation_worker, this, app_context, clamped_target_ns, generation);
  } catch (const std::exception& error) {
    app_context->defer_bus_watch = FALSE;
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    // Callback cancellation may have consumed a pending physical-boundary
    // transition, so the original generation cannot be advertised as healthy.
    // Seeking is local-render-only: discard it directly and stop with an
    // explicit failure instead of risking a later playlist wedge.
    app_context->eos_received = TRUE;
    cancel_uri_playlist_frame_barrier(&app_context->pipeline.multi_src_bin);
    const bool stopped = !app_context->pipeline.pipeline ||
        gst_element_set_state(app_context->pipeline.pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE;
    end_pipeline_recreation();
    runtime_seek_recreation_active_.store(false, std::memory_order_release);
    if (!stopped) {
      g_printerr("Runtime seek worker failure left a local-render pipeline that could not be stopped\n");
    }
    if (runtime_seek_pending_) {
      finish_runtime_seek("failed", "pipeline-recreate-worker-unavailable");
    }
    app_context->return_value = -1;
    app_context->quit = TRUE;
    quit_ = TRUE;
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
    g_printerr("runtime seek could not start its recreation worker: %s\n", error.what());
    return false;
  }
  return true;
}

void PipelineApplication::advance_runtime_seek() {
  // The worker only publishes its result into protected storage. Polling it
  // from this recurring main-context callback guarantees that AppCtx
  // publication and thread joining can never run inline on the worker.
  dispatch_runtime_seek_recreation_completion();
  if (!runtime_seek_pending_) {
    return;
  }
  RuntimeSeekPending& pending = *runtime_seek_pending_;
  AppCtx* app_context = pending.app_ctx;
  GstElement* pipeline = pending.pipeline;
  if (pending.phase == RuntimeSeekPhase::kRecreating) {
    if (std::chrono::steady_clock::now() >= pending.deadline) {
      runtime_seek_recreation_timed_out_ = true;
      finish_runtime_seek("failed", "pipeline-recreate-timeout");
    }
    return;
  }
  if (!app_context || !pipeline || app_context->pipeline.pipeline != pipeline) {
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    finish_runtime_seek("failed", "pipeline-replaced");
    return;
  }
  if (app_context->return_value != 0 || app_context->quit || app_context->eos_received) {
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    finish_runtime_seek("failed", app_context->eos_received ? "end-of-stream" : "pipeline-stopped");
    return;
  }
  // Source readiness can be announced while the retained graph is changing
  // state. Recheck the blocked pads after publication as well as listening for
  // the one-shot bus notification, so an early notification cannot stall seek.
  position_initial_sources_if_ready(app_context);
  if (try_complete_runtime_seek())
    return;
  if (std::chrono::steady_clock::now() >= pending.deadline) {
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    finish_runtime_seek(
        "failed", pending.first_frame_pts_ns == GST_CLOCK_TIME_NONE ? "first-frame-timeout" : "playing-timeout");
    app_context->return_value = -1;
    app_context->quit = TRUE;
    quit_ = TRUE;
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
  }
}

// The first output can precede or follow the end of preroll. Complete on
// whichever bus message comes last, before an unpaced pipeline can reach EOS.
// The recurring main-context check also covers asynchronous state changes.
bool PipelineApplication::try_complete_runtime_seek() {
  const auto& pending = *runtime_seek_pending_;
  AppCtx* app_context = pending.app_ctx;
  if (pending.first_frame_pts_ns == GST_CLOCK_TIME_NONE || app_context->return_value != 0 || app_context->quit ||
      app_context->eos_received || !pending.pipeline || pending.pipeline != app_context->pipeline.pipeline)
    return false;
  GstState current = GST_STATE_NULL;
  GstState next = GST_STATE_VOID_PENDING;
  const auto state = gst_element_get_state(pending.pipeline, &current, &next, 0);
  if (state == GST_STATE_CHANGE_FAILURE || current != GST_STATE_PLAYING || next != GST_STATE_VOID_PENDING)
    return false;
  const uint64_t pts_ns = pending.first_frame_pts_ns;
  uint64_t achieved_position_ns = pending.target_ns;
  if (app_context->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured) {
    achieved_position_ns = pts_ns > G_MAXUINT64 - pending.target_ns ? G_MAXUINT64 : pending.target_ns + pts_ns;
  } else if (app_context->pipeline.multi_src_bin.has_uri_playlist && pending.target_ns == 0) {
    // Untrimmed chapters can have a nonzero media origin. The position is
    // still zero, while the source PTS in the reply stays on the media clock.
    achieved_position_ns = 0;
  } else if (pts_ns >= start_time_ns_) {
    achieved_position_ns = pts_ns - start_time_ns_;
  }
  const uint64_t horizon_ns = playback_horizon_ns(app_context);
  if (horizon_ns != GST_CLOCK_TIME_NONE) {
    achieved_position_ns = std::min(achieved_position_ns, horizon_ns);
  }
  resume_perf_measurement(&app_context->perf_struct);
  finish_runtime_seek("ok", nullptr, achieved_position_ns, pts_ns);
  return true;
}

void PipelineApplication::finish_runtime_seek(
    const char* status,
    const char* reason,
    uint64_t achieved_position_ns,
    uint64_t source_pts_ns) {
  if (!runtime_seek_pending_) {
    return;
  }
  runtime_seek_frame_generation_.store(0, std::memory_order_release);
  const RuntimeSeekPending completed = std::move(*runtime_seek_pending_);
  runtime_seek_pending_.reset();
  runtime_seek_blocks_pause_.store(false, std::memory_order_release);
  const bool succeeded = std::string(status) == "ok";
  if (succeeded && completed.app_ctx && completed.pipeline == completed.app_ctx->pipeline.pipeline) {
    // The output observer stays fenced through preroll and initial source
    // positioning; only the published replacement can acknowledge this seek.
    if (GstElement* tracker = completed.app_ctx->pipeline.dsplaytracker_bin.elem_dsplaytracker)
      g_object_set_data(G_OBJECT(tracker), hm::tracking::kCameraSeekState, nullptr);
  }
  g_print(
      "HSTREAM_SEEK_TIMING generation=%" G_GUINT64_FORMAT " elapsed_ms=%lld source_pts_ns=%" G_GUINT64_FORMAT "\n",
      completed.generation,
      static_cast<long long>(
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - completed.started)
              .count()),
      source_pts_ns);
  if (reason) {
    g_print(
        "HSTREAM_SEEK status=%s generation=%" G_GUINT64_FORMAT " reason=%s\n", status, completed.generation, reason);
  } else {
    g_print(
        "HSTREAM_SEEK status=%s generation=%" G_GUINT64_FORMAT " position_ns=%" G_GUINT64_FORMAT "\n",
        status,
        completed.generation,
        achieved_position_ns == GST_CLOCK_TIME_NONE ? completed.target_ns : achieved_position_ns);
  }
  if (web_seek_pending_ && web_seek_pending_->request_id == completed.generation) {
    const auto reply = hm::preview::WebPreviewSeekReply(
        *web_seek_pending_,
        succeeded ? "completed" : "failed",
        reason ? reason : "",
        inspector_topology_generation_,
        succeeded ? std::optional<uint64_t>(
                        achieved_position_ns == GST_CLOCK_TIME_NONE ? completed.target_ns : achieved_position_ns)
                  : std::nullopt,
        succeeded && source_pts_ns != GST_CLOCK_TIME_NONE ? std::optional<uint64_t>(source_pts_ns) : std::nullopt);
    g_print("HSTREAM_PREVIEW_SEEK %s\n", reply.c_str());
    web_seek_pending_.reset();
  }
  std::fflush(stdout);
  if (completed.pipeline) {
    gst_object_unref(completed.pipeline);
  }
}

void PipelineApplication::reset_playback_progress_rates(uint64_t generation) {
  g_mutex_lock(&fps_lock_);
  const bool stale = generation < playback_progress_generation_;
  if (generation > playback_progress_generation_) {
    playback_progress_generation_ = generation;
    for (auto& [index, state] : progress_states_) {
      (void)index;
      state.rate_estimator.reset();
    }
    ui_progress_by_stage_.erase(current_stage_);
  }
  const size_t active_instances = stage_app_contexts_.at(current_stage_).size();
  const uint64_t active_generation = playback_progress_generation_;
  g_mutex_unlock(&fps_lock_);
  if (stale) {
    g_print(
        "HSTREAM_PROGRESS status=stale-reset generation=%" G_GUINT64_FORMAT " active_generation=%" G_GUINT64_FORMAT
        " stage=%ld instance=aggregate instances=%zu\n",
        generation,
        active_generation,
        current_stage_,
        active_instances);
    return;
  }
  g_print(
      "HSTREAM_PROGRESS status=reset generation=%" G_GUINT64_FORMAT " stage=%ld instance=aggregate instances=%zu\n",
      generation,
      current_stage_,
      active_instances);
}

bool PipelineApplication::apply_preview_overlay_state(
    const hm::pipeline_internal::PreviewOverlaySelection& selection,
    bool apply_sinks,
    std::optional<uint64_t> generation) {
  struct SinkState {
    GstElement* sink{nullptr};
    gboolean players{FALSE};
    gboolean play{FALSE};
    gboolean rink{FALSE};
  };
  struct ProducerState {
    GstElement* producer{nullptr};
    guint flags{0};
  };

  std::vector<SinkState> sinks;
  std::set<GstElement*> seen_sinks;
  if (apply_sinks) {
    if (ui_preview_channels_.empty() && !web_preview_)
      return false;
    for (const auto& [channel, preview] : ui_preview_channels_) {
      if (!hm::pipeline_internal::preview_overlay_channel_supports_diagnostics(channel))
        continue;
      if (!preview.sink || !seen_sinks.insert(preview.sink).second)
        continue;
      for (const char* property : {"show-player-tracking", "show-play-tracking", "show-rink-mask"}) {
        GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(preview.sink), property);
        if (!spec || G_PARAM_SPEC_VALUE_TYPE(spec) != G_TYPE_BOOLEAN || (spec->flags & G_PARAM_READABLE) == 0 ||
            (spec->flags & G_PARAM_WRITABLE) == 0) {
          return false;
        }
      }
      SinkState state;
      state.sink = preview.sink;
      g_object_get(
          G_OBJECT(state.sink),
          "show-player-tracking",
          &state.players,
          "show-play-tracking",
          &state.play,
          "show-rink-mask",
          &state.rink,
          nullptr);
      sinks.push_back(state);
    }
    if (sinks.empty() && !web_preview_)
      return false;
  }

  std::vector<ProducerState> producers;
  std::set<GstElement*> seen_producers;
  for (GstElement* producer : preview_overlay_producers_) {
    if (!producer || !seen_producers.insert(producer).second)
      continue;
    GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(producer), "preview-overlay-flags");
    if (!spec || G_PARAM_SPEC_VALUE_TYPE(spec) != G_TYPE_UINT || (spec->flags & G_PARAM_READABLE) == 0 ||
        (spec->flags & G_PARAM_WRITABLE) == 0) {
      return false;
    }
    ProducerState state;
    state.producer = producer;
    g_object_get(G_OBJECT(producer), "preview-overlay-flags", &state.flags, nullptr);
    producers.push_back(state);
  }

  auto producer_selection = selection;
  producer_selection.players = producer_selection.players || rink_map_preview_active_;
  bool output_map_active = false;
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  if (active_stage != stage_app_contexts_.end())
    for (const auto& context : active_stage->second)
      output_map_active |= context && context->pipeline.pipeline &&
          g_object_get_data(G_OBJECT(context->pipeline.pipeline), "hstream-output-rink-map") != nullptr;
  const guint output_flags = output_map_active ? 1U : 0U;
  const guint producer_flags =
      preview_overlay_producer_flags(
          producer_selection, web_preview_ ? web_preview_->selection() : preview_routes_.selected_channel()) |
      output_flags;
  bool applied = true;
  for (const SinkState& state : sinks) {
    g_object_set(
        G_OBJECT(state.sink),
        "show-player-tracking",
        selection.players ? TRUE : FALSE,
        "show-play-tracking",
        selection.play ? TRUE : FALSE,
        "show-rink-mask",
        selection.rink ? TRUE : FALSE,
        nullptr);
    gboolean players = FALSE;
    gboolean play = FALSE;
    gboolean rink = FALSE;
    g_object_get(
        G_OBJECT(state.sink),
        "show-player-tracking",
        &players,
        "show-play-tracking",
        &play,
        "show-rink-mask",
        &rink,
        nullptr);
    applied = applied && players == (selection.players ? TRUE : FALSE) && play == (selection.play ? TRUE : FALSE) &&
        rink == (selection.rink ? TRUE : FALSE);
    if (!applied)
      break;
  }
  if (applied) {
    for (const ProducerState& state : producers) {
      g_object_set(G_OBJECT(state.producer), "preview-overlay-flags", producer_flags, nullptr);
      guint observed = 0;
      g_object_get(G_OBJECT(state.producer), "preview-overlay-flags", &observed, nullptr);
      applied = observed == producer_flags;
      if (applied) {
        GParamSpec* result_spec =
            g_object_class_find_property(G_OBJECT_GET_CLASS(state.producer), "last-property-set-ok");
        if (result_spec && G_PARAM_SPEC_VALUE_TYPE(result_spec) == G_TYPE_BOOLEAN) {
          gboolean property_set_ok = FALSE;
          g_object_get(G_OBJECT(state.producer), "last-property-set-ok", &property_set_ok, nullptr);
          applied = property_set_ok;
        }
      }
      if (!applied)
        break;
    }
  }
  if (!applied) {
    for (const ProducerState& state : producers)
      g_object_set(G_OBJECT(state.producer), "preview-overlay-flags", state.flags, nullptr);
    for (const SinkState& state : sinks) {
      g_object_set(
          G_OBJECT(state.sink),
          "show-player-tracking",
          state.players,
          "show-play-tracking",
          state.play,
          "show-rink-mask",
          state.rink,
          nullptr);
    }
    return false;
  }
  preview_overlay_probe_flags_.store(producer_flags, std::memory_order_release);
  if (apply_sinks && web_preview_)
    web_preview_->SetOverlays(selection, generation.value_or(preview_overlay_state_.generation()));
  return true;
}

bool PipelineApplication::update_preview_overlay_producers() {
  if (apply_preview_overlay_state(preview_overlay_state_.selection(), false))
    return true;
  preview_overlay_probe_flags_.store(0, std::memory_order_release);
  for (GstElement* producer : preview_overlay_producers_) {
    if (producer)
      g_object_set(G_OBJECT(producer), "preview-overlay-flags", 0U, nullptr);
  }
  g_printerr("Could not reconcile GPU preview overlay producer state; preview snapshots are disabled\n");
  return false;
}

bool PipelineApplication::set_preview_overlays_runtime(const hm::pipeline_internal::PreviewOverlayCommand& command) {
  const auto& selection = command.selection;
  auto emit = [&](const char* status, const char* reason = nullptr) {
    emit_preview_protocol(
        "HSTREAM_PREVIEW_OVERLAYS status=%s generation=%" G_GUINT64_FORMAT " players=%u play=%u rink=%u%s%s\n",
        status,
        static_cast<guint64>(command.generation),
        selection.players ? 1U : 0U,
        selection.play ? 1U : 0U,
        selection.rink ? 1U : 0U,
        reason ? " reason=" : "",
        reason ? reason : "");
  };
  if (!preview_overlay_state_.is_fresh(command)) {
    emit("failed", "stale-generation");
    return true;
  }
  const bool has_overlay_sink =
      std::any_of(ui_preview_channels_.begin(), ui_preview_channels_.end(), [](const auto& channel) {
        return hm::pipeline_internal::preview_overlay_channel_supports_diagnostics(channel.first);
      });
  if (!has_overlay_sink) {
    emit("failed", "preview-unavailable");
    return true;
  }
  if (!apply_preview_overlay_state(selection, true)) {
    emit("failed", "apply-failed");
    return true;
  }
  preview_overlay_state_.commit(command);
  emit("applied");
  return true;
}

guint PipelineApplication::current_player_drawing_layers() const {
  if (player_drawing_layers_)
    return *player_drawing_layers_;
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end() || stage->second.empty() || !stage->second.front())
    return 0;
  const auto& config = stage->second.front()->config;
  const auto& drawing = config.player_analytics_config.analytics.drawing;
  return (config.hmplaycropper_config.plot_player_tracking ? hm::player_analytics::kDrawPlayerBoxes : 0U) |
      (drawing.pose ? hm::player_analytics::kDrawPose : 0U) |
      (drawing.jersey ? hm::player_analytics::kDrawJerseys : 0U) |
      (drawing.action ? hm::player_analytics::kDrawActions : 0U) |
      (drawing.team ? hm::player_analytics::kDrawTeams : 0U);
}

bool PipelineApplication::apply_player_drawing_layers(guint layers) {
  bool applied = false;
  for (const auto& app : stage_app_contexts_.at(current_stage_)) {
    if (!app || !app->pipeline.pipeline)
      continue;
    for (const char* name : {"playcropper0", "playcropper"}) {
      GstElement* element = gst_bin_get_by_name(GST_BIN(app->pipeline.pipeline), name);
      if (!element)
        continue;
      g_object_set(G_OBJECT(element), "player-drawing-layers", layers, nullptr);
      gst_object_unref(element);
      applied = true;
      break;
    }
  }
  std::set<GstElement*> seen;
  for (const auto& [channel, preview] : ui_preview_channels_) {
    (void)channel;
    if (!preview.sink || !seen.insert(preview.sink).second)
      continue;
    g_object_set(G_OBJECT(preview.sink), "player-drawing-layers", layers, nullptr);
    applied = true;
  }
  if (web_preview_) {
    web_preview_->SetPlayerDrawingLayers(layers);
    applied = true;
  }
  return applied;
}

bool PipelineApplication::set_player_drawing_runtime(guint64 generation, guint layers) {
  const guint selection = layers &
      (hm::player_analytics::kDrawPlayerBoxes | hm::player_analytics::kDrawPose | hm::player_analytics::kDrawJerseys |
       hm::player_analytics::kDrawActions | hm::player_analytics::kDrawTeams);
  auto emit = [&](const char* status, const char* reason = nullptr) {
    g_print(
        "HSTREAM_PLAYER_DRAWING status=%s generation=%" G_GUINT64_FORMAT " layers=%u%s%s\n",
        status,
        generation,
        selection,
        reason ? " reason=" : "",
        reason ? reason : "");
    std::fflush(stdout);
  };
  if (generation <= player_drawing_generation_) {
    emit("failed", "stale-generation");
    return true;
  }
  if (!apply_player_drawing_layers(selection)) {
    emit("failed", "no-drawing-targets");
    return true;
  }
  player_drawing_layers_ = selection;
  player_drawing_generation_ = generation;
  emit("applied");
  return true;
}

bool PipelineApplication::set_preview_active_runtime(const std::string& channel, guint64 generation) {
  const auto result =
      preview_routes_.select_current(channel, generation, [this] { update_preview_overlay_producers(); });
  using Status = hm::preview::RouteOwner::Status;
  const char* status = "failed";
  switch (result.status) {
    case Status::kUnconfigured:
      preview_overlay_probe_flags_.store(0, std::memory_order_release);
      g_printerr("runtime preview activation failed: GPU-native UI previews are not configured\n");
      return false;
    case Status::kActivated:
      status = "activated";
      break;
    case Status::kDeactivated:
      status = "deactivated";
      break;
    case Status::kUnavailable:
      status = "unavailable";
      break;
    case Status::kStale:
      status = "stale";
      break;
    default:
      break;
  }
  emit_preview_protocol(
      "HSTREAM_PREVIEW channel=%s status=%s generation=%" G_GUINT64_FORMAT " message=%s\n",
      channel.c_str(),
      status,
      generation,
      result.reason.c_str());
  return true;
}

bool PipelineApplication::capture_preview_frame_runtime(const std::string& channel, const std::string& path) {
  GstElement* sink = nullptr;
  bool release_sink = false;
  auto stage = stage_app_contexts_.find(current_stage_);
  if (stage == stage_app_contexts_.end()) {
    g_print("runtime preview frame unavailable channel=%s path=%s\n", channel.c_str(), path.c_str());
    return true;
  }

  const std::string gpu_channel = channel == "main" ? "program" : channel;
  const auto gpu_preview = ui_preview_channels_.find(gpu_channel);
  const bool gpu_native_capture = gpu_preview != ui_preview_channels_.end();
  if (gpu_native_capture) {
    sink = gpu_preview->second.sink;
  } else if (channel == "main") {
    for (const auto& app_context : stage->second) {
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
  } else if (channel == "stitched") {
    for (const auto& app_context : stage->second) {
      if (app_context && app_context->pipeline.hmstitcher_bin.preview_sink) {
        sink = app_context->pipeline.hmstitcher_bin.preview_sink;
        break;
      }
    }
  } else if (channel.rfind("source", 0) == 0) {
    guint64 source_index = 0;
    if (parse_uint64_strict(channel.substr(6), &source_index)) {
      for (const auto& app_context : stage->second) {
        if (!app_context || source_index >= app_context->pipeline.multi_src_bin.num_bins)
          continue;
        sink = app_context->pipeline.multi_src_bin.sub_bins[source_index].fakesink;
        if (sink)
          break;
      }
    }
  }

  if (!sink) {
    g_print("runtime preview frame unavailable channel=%s path=%s\n", channel.c_str(), path.c_str());
    return true;
  }
  auto release_retained_sink = absl::MakeCleanup([&]() {
    if (release_sink)
      gst_object_unref(sink);
  });
  const PreviewFrameSaveResult result =
      gpu_native_capture ? save_gpu_preview_frame(sink, fs::path(path)) : save_preview_frame(sink, fs::path(path));
  if (result.status == PreviewFrameSaveStatus::kUnavailable) {
    g_print(
        "runtime preview frame unavailable channel=%s path=%s message=%s\n",
        channel.c_str(),
        path.c_str(),
        result.message.empty() ? "no retained frame" : result.message.c_str());
    return true;
  }
  if (result.status == PreviewFrameSaveStatus::kFailed) {
    g_print(
        "runtime preview frame failed channel=%s path=%s message=%s\n",
        channel.c_str(),
        path.c_str(),
        result.message.c_str());
    return true;
  }
  g_print(
      "runtime preview frame channel=%s path=%s width=%d height=%d\n",
      channel.c_str(),
      path.c_str(),
      result.width,
      result.height);
  if (result.identity)
    g_print(
        "runtime preview frame identity channel=%s path=%s generation=%" G_GUINT64_FORMAT
        " pipeline-pts-ns=%" G_GUINT64_FORMAT "\n",
        channel.c_str(),
        path.c_str(),
        static_cast<guint64>(result.identity->generation),
        static_cast<guint64>(result.identity->pipeline_pts));
  if (result.identity && result.identity->metadata) {
    hm::preview::CaptureContext capture;
    capture.interface = "qt";
    capture.run = "native-pid:" + std::to_string(getpid());
    capture.channel = channel;
    capture.renderer_generation = result.identity->generation;
    capture.source_pts = result.identity->pipeline_pts;
    capture.path = path;
    // This receipt is emitted only by the explicit one-shot capture command.
    // Physical sources/crop were latched under the same render lock as its PNG.
    g_print("HSTREAM_PREVIEW_CAPTURE %s\n", hm::preview::CaptureReceipt(capture, *result.identity->metadata).c_str());
  }
  return true;
}

bool PipelineApplication::set_render_window_runtime(guint64 window_id) {
  if (window_id == 0) {
    g_printerr("runtime render window failed: XID must be positive\n");
    return false;
  }
  size_t updated_sinks = 0;
  auto& app_contexts = stage_app_contexts_.at(current_stage_);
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
  if (updated_sinks == 0) {
    g_printerr("runtime render window failed: no embedded render sink is active\n");
    return false;
  }
  render_window_id_ = static_cast<gint64>(window_id);
  auto windows = stage_windows_.find(current_stage_);
  if (windows != stage_windows_.end()) {
    for (const auto& app_context : app_contexts) {
      if (app_context && windows->second.count(app_context->index)) {
        windows->second[app_context->index] = static_cast<Window>(window_id);
      }
    }
  }
  g_print("runtime render window id=%" G_GUINT64_FORMAT " sinks=%zu\n", window_id, updated_sinks);
  return true;
}

gboolean PipelineApplication::event_thread_func_static(gpointer arg) {
  if (instance_)
    return instance_->event_thread_func();
  return TRUE;
}

uint64_t PipelineApplication::initial_pipeline_position_ns(const HmApp* app_ctx) const {
  if (rink_mask_preparation_ == RinkMaskPreparation::kMask)
    return rink_mask_position_ns_;
  const auto resolved = resolved_stitch_frame_positions_.find(app_ctx);
  const uint64_t configured_position = hm::pipeline_internal::stitch_frame_initial_position(
      start_time_ns_,
      stitch_frame_time_ns_,
      app_ctx && app_ctx->configurator().uses_calibration_position(),
      app_ctx && stitch_frame_rewound_contexts_.count(app_ctx) != 0,
      resolved == resolved_stitch_frame_positions_.end() ? std::nullopt : std::optional<uint64_t>(resolved->second));
  const uint64_t runtime_offset_ns = runtime_playback_offset_ns_.load(std::memory_order_acquire);
  return runtime_offset_ns > G_MAXUINT64 - configured_position ? G_MAXUINT64 : configured_position + runtime_offset_ns;
}

gboolean PipelineApplication::handle_element_message_static(AppCtx* app_ctx, GstMessage* message) {
  return instance_ ? instance_->handle_element_message(app_ctx, message) : FALSE;
}

void PipelineApplication::handle_bus_message_static(AppCtx* app_ctx, GstMessage* message) {
  if (instance_) {
    instance_->handle_bus_message(app_ctx, message);
  }
}

void PipelineApplication::position_initial_sources_if_ready(AppCtx* app_ctx) {
  auto& sources = app_ctx->pipeline.multi_src_bin;
  if (!sources.uri_playlist_barrier_initialized)
    return;
  g_mutex_lock(&sources.uri_playlist_barrier_mutex);
  const bool pending = sources.uri_playlist_initial_seek_pending;
  g_mutex_unlock(&sources.uri_playlist_barrier_mutex);
  if (!pending || !seek_uri_playlist_initial_positions(&sources))
    return;
  const guint64 fallback_ns = uri_playlist_initial_seek_fallback_ns(&sources);
  if (runtime_seek_pending_ && runtime_seek_pending_->app_ctx == app_ctx &&
      runtime_seek_pending_->phase == RuntimeSeekPhase::kWaitingForFrame) {
    const guint fallback_timeout_ms =
        fallback_ns > 0 ? runtime_seek_fallback_timeout_ms(fallback_ns) : runtime_seek_transition_timeout_ms();
    // Decoder positioning is synchronous. Start the first-output allowance
    // after it completes, so a frame already queued by the decoder can reach
    // the main context before the timeout is evaluated.
    runtime_seek_pending_->deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(fallback_timeout_ms);
    if (fallback_ns == 0)
      return;
    g_print(
        "HSTREAM_SEEK_FALLBACK status=active generation=%" G_GUINT64_FORMAT " decoded_trim_ns=%" G_GUINT64_FORMAT
        " timeout_ms=%u\n",
        runtime_seek_pending_->generation,
        fallback_ns,
        fallback_timeout_ms);
    std::fflush(stdout);
  }
}

void PipelineApplication::handle_bus_message(AppCtx* app_ctx, GstMessage* message) {
  if (app_ctx && message && GST_MESSAGE_TYPE(message) == GST_MESSAGE_APPLICATION) {
    const GstStructure* structure = gst_message_get_structure(message);
    if (app_ctx->telemetry_replay && structure &&
        gst_structure_has_name(structure, "hstream-telemetry-range-complete")) {
      request_timed_run_stop();
      return;
    }
    if (structure && gst_structure_has_name(structure, "hstream-uri-playlist-initial-seek-ready")) {
      position_initial_sources_if_ready(app_ctx);
      return;
    }
    guint64 recovery_generation = 0;
    if (structure && gst_structure_has_name(structure, "hstream-runtime-seek-recovery-frame") &&
        gst_structure_get_uint64(structure, "generation", &recovery_generation) && recovery_generation != 0) {
      GstState current_state = GST_STATE_NULL;
      GstState pending_state = GST_STATE_VOID_PENDING;
      const GstStateChangeReturn state_result =
          gst_element_get_state(app_ctx->pipeline.pipeline, &current_state, &pending_state, 0);
      if (state_result == GST_STATE_CHANGE_FAILURE || current_state != GST_STATE_PLAYING ||
          app_ctx->observed_pipeline_state != GST_STATE_PLAYING) {
        uint64_t expected = 0;
        (void)runtime_seek_recovery_frame_generation_.compare_exchange_strong(
            expected, recovery_generation, std::memory_order_acq_rel, std::memory_order_acquire);
        return;
      }
      if (!runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
        if (GstElement* tracker = app_ctx->pipeline.dsplaytracker_bin.elem_dsplaytracker) {
          const auto* handoff = static_cast<const hm::tracking::CameraSeekState*>(
              g_object_get_data(G_OBJECT(tracker), hm::tracking::kCameraSeekState));
          if (handoff && handoff->seek_generation == recovery_generation)
            g_object_set_data(G_OBJECT(tracker), hm::tracking::kCameraSeekState, nullptr);
        }
      }
      g_print("HSTREAM_SEEK_RECOVERY status=ready generation=%" G_GUINT64_FORMAT "\n", recovery_generation);
      std::fflush(stdout);
      return;
    }
  }
  if (!runtime_seek_pending_ || !message || runtime_seek_pending_->app_ctx != app_ctx) {
    return;
  }
  if (runtime_seek_pending_->phase == RuntimeSeekPhase::kRecreating) {
    return;
  }
  if (!app_ctx || runtime_seek_pending_->pipeline != app_ctx->pipeline.pipeline) {
    finish_runtime_seek("failed", "pipeline-replaced");
    return;
  }
  if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_APPLICATION) {
    const GstStructure* structure = gst_message_get_structure(message);
    guint64 generation = 0;
    guint64 pts_ns = GST_CLOCK_TIME_NONE;
    if (structure && gst_structure_has_name(structure, "hstream-runtime-seek-frame") &&
        gst_structure_get_uint64(structure, "generation", &generation) &&
        gst_structure_get_uint64(structure, "pts-ns", &pts_ns) && generation == runtime_seek_pending_->generation) {
      // The first output can reach the bus while the sinks are still prerolling.
      // Keep this exact timestamp for the reply, even if later frames arrive.
      if (runtime_seek_pending_->first_frame_pts_ns == GST_CLOCK_TIME_NONE)
        runtime_seek_pending_->first_frame_pts_ns = pts_ns;
      try_complete_runtime_seek();
    }
    return;
  }
  switch (GST_MESSAGE_TYPE(message)) {
    case GST_MESSAGE_STATE_CHANGED:
      if (GST_MESSAGE_SRC(message) == GST_OBJECT(runtime_seek_pending_->pipeline))
        try_complete_runtime_seek();
      break;
    case GST_MESSAGE_ERROR:
      runtime_seek_frame_generation_.store(0, std::memory_order_release);
      finish_runtime_seek("failed", "pipeline-error");
      break;
    case GST_MESSAGE_EOS:
      runtime_seek_frame_generation_.store(0, std::memory_order_release);
      finish_runtime_seek("failed", "end-of-stream");
      break;
    default:
      break;
  }
}

void PipelineApplication::handle_fatal_pipeline_error_static(AppCtx* app_ctx) {
  if (instance_) {
    instance_->handle_fatal_pipeline_error(app_ctx);
  }
}

void PipelineApplication::handle_fatal_pipeline_error(AppCtx* app_ctx) {
  if (!app_ctx || !stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
    return;
  }
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  if (active_stage == stage_app_contexts_.end() ||
      std::none_of(active_stage->second.begin(), active_stage->second.end(), [app_ctx](const auto& context) {
        return context.get() == app_ctx;
      })) {
    return;
  }
  if (!stitch_frame_calibration_active_.exchange(false, std::memory_order_acq_rel)) {
    return;
  }
  const bool restart_active = stitch_frame_rewind_cancellation_requested_ || stitch_frame_restart_awaiting_playing_ ||
      stitch_frame_rewound_contexts_.count(app_ctx) != 0;
  if (stitch_frame_rewind_source_id_ != 0) {
    g_source_remove(stitch_frame_rewind_source_id_);
    stitch_frame_rewind_source_id_ = 0;
  }
  cancel_stitch_frame_completion_timeout();
  stitch_frame_rewind_pending_contexts_.clear();
  stitch_frame_rewind_cancellation_requested_ = false;
  stitch_frame_restart_awaiting_playing_ = false;
  stitch_frame_rewind_deadline_ = {};
  for (const auto& context : active_stage->second) {
    if (!context) {
      continue;
    }
    context->return_value = -1;
    context->quit = TRUE;
  }
  g_print(
      "HSTREAM_CALIBRATION stage=%s status=failed message=Pipeline failed during stitching calibration\n",
      restart_active ? "playback-restart" : "calibration");
  std::fflush(stdout);
  quit_ = TRUE;
  if (main_loop_) {
    g_main_loop_quit(main_loop_);
  }
}

gboolean PipelineApplication::should_defer_eos_static(AppCtx* app_ctx) {
  return instance_ ? instance_->should_defer_eos(app_ctx) : FALSE;
}

gboolean PipelineApplication::should_defer_eos(AppCtx* app_ctx) {
  if (!app_ctx || app_ctx->return_value != 0 || !stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
    return FALSE;
  }
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  if (active_stage == stage_app_contexts_.end()) {
    return FALSE;
  }
  const auto context =
      std::find_if(active_stage->second.begin(), active_stage->second.end(), [app_ctx](const auto& candidate) {
        return candidate.get() == app_ctx;
      });
  if (context == active_stage->second.end()) {
    return FALSE;
  }
  const bool unfinished_calibration =
      (*context)->configurator().stitching_calibration_required() && stitch_frame_rewound_contexts_.count(app_ctx) == 0;
  if (!unfinished_calibration) {
    return FALSE;
  }
  if (stitch_frame_rewind_pending_contexts_.count(app_ctx) != 0 && stitch_frame_rewound_contexts_.count(app_ctx) == 0) {
    return TRUE;
  }
  if (stitch_frame_completion_timeout_source_id_ == 0) {
    auto* request = new StitchFrameRewindRequest{
        .stage = current_stage_,
        .main_loop_generation = main_loop_generation_,
    };
    stitch_frame_completion_timeout_source_id_ = g_timeout_add_full(
        G_PRIORITY_DEFAULT,
        stitch_frame_completion_timeout_ms(),
        stitch_frame_completion_timeout_static,
        request,
        [](gpointer data) { delete static_cast<StitchFrameRewindRequest*>(data); });
    if (stitch_frame_completion_timeout_source_id_ == 0) {
      delete request;
      g_printerr("Failed to schedule stitching calibration completion timeout\n");
      app_ctx->return_value = -1;
      app_ctx->quit = TRUE;
      quit_ = TRUE;
      return FALSE;
    }
  }
  return TRUE;
}

gboolean PipelineApplication::stitch_frame_completion_timeout_static(gpointer arg) {
  const auto* request = static_cast<const StitchFrameRewindRequest*>(arg);
  return instance_ && request
      ? instance_->stitch_frame_completion_timeout(request->stage, request->main_loop_generation)
      : G_SOURCE_REMOVE;
}

gboolean PipelineApplication::stitch_frame_completion_timeout(long stage, uint64_t main_loop_generation) {
  if (!hm::pipeline_internal::stitch_frame_rewind_request_is_current(
          stage, main_loop_generation, current_stage_, main_loop_generation_, main_loop_ != nullptr) ||
      !stitch_frame_calibration_active_.load(std::memory_order_acquire) ||
      !stitch_frame_rewind_pending_contexts_.empty()) {
    stitch_frame_completion_timeout_source_id_ = 0;
    return G_SOURCE_REMOVE;
  }
  const auto active_stage = stage_app_contexts_.find(stage);
  if (active_stage == stage_app_contexts_.end()) {
    stitch_frame_completion_timeout_source_id_ = 0;
    return G_SOURCE_REMOVE;
  }
  // EOS can arrive from another branch while a calibration worker is still
  // computing or awaiting operator input. Only bound missing completion once
  // that work has finished; the calibration itself has no deadline. Measure
  // its end synchronously so an overdue timer cannot race a queued phase-end
  // or completion message on the main loop.
  for (const auto& context : active_stage->second) {
    if (context &&
        uri_playlist_calibration_idle_time_us(&context->pipeline.multi_src_bin) <
            1000LL * stitch_frame_completion_timeout_ms())
      return G_SOURCE_CONTINUE;
  }
  stitch_frame_completion_timeout_source_id_ = 0;
  g_printerr("Timed out waiting for stitching calibration completion after EOS\n");
  for (const auto& context : active_stage->second) {
    if (context && context->configurator().stitching_calibration_required() &&
        stitch_frame_rewound_contexts_.count(context.get()) == 0) {
      context->return_value = -1;
      context->quit = TRUE;
    }
  }
  stitch_frame_calibration_active_.store(false, std::memory_order_release);
  quit_ = TRUE;
  if (main_loop_) {
    g_main_loop_quit(main_loop_);
  }
  return G_SOURCE_REMOVE;
}

void PipelineApplication::cancel_stitch_frame_completion_timeout() {
  if (stitch_frame_completion_timeout_source_id_ != 0) {
    g_source_remove(stitch_frame_completion_timeout_source_id_);
    stitch_frame_completion_timeout_source_id_ = 0;
  }
}

void PipelineApplication::remember_scoreboard_selection(
    AppCtx* app_ctx,
    GstObject* source,
    const std::string& epoch_text) {
  if (!app_ctx)
    return;
  std::shared_ptr<GstMessage> message;
  {
    std::lock_guard<std::mutex> lock(app_ctx->scoreboard_selection_mu);
    message = std::move(app_ctx->pending_scoreboard_selection);
  }
  if (!message)
    return;
  const auto* structure = gst_message_get_structure(message.get());
  const auto stage = stage_app_contexts_.find(current_stage_);
  if (!app_ctx || stage == stage_app_contexts_.end() ||
      std::none_of(
          stage->second.begin(), stage->second.end(), [app_ctx](const auto& item) { return item.get() == app_ctx; }) ||
      GST_MESSAGE_SRC(message.get()) != source)
    return;
  const char* polygon = gst_structure_get_string(structure, "polygon");
  const char* generation = gst_structure_get_string(structure, "output-generation");
  const char* authorization = gst_structure_get_string(structure, "authorization-id");
  auto* app = static_cast<HmApp*>(app_ctx);
  const auto config_path =
      hm::get_node_value(app->configurator().config(), "pipeline.hmstitcher.config-file", std::string());
  if (!polygon || !generation || !*generation || !authorization || config_path.empty() ||
      !hm::stitching::validate_stitched_output_generation(
           config_path, generation, app->configurator().active_stitching_invalidation_id())
           .ok())
    return;
  const auto saved =
      hm::stitching::load_game_config_file(std::filesystem::path(config_path) / "_hockeymon/config.yaml");
  if (!saved.ok() || !saved->has_value() ||
      hm::get_node_value(**saved, "rink.stitched_output_generation", std::string()) != generation)
    return;
  const auto current_epoch = hm::stitching::parse_live_output_epoch(epoch_text);
  if (!current_epoch.ok() || current_epoch->authorization_id != authorization)
    return;
  // The worker already applied this selection. Record only replay state:
  // reapplying its property here would clear its frame-epoch cache and let
  // the unchanged producer epoch restore the preceding polygon next frame.
  const std::string element_name = GST_OBJECT_NAME(GST_MESSAGE_SRC(message.get()));
  PreparedRuntimeProperty prepared;
  if (!prepare_runtime_property(element_name, "scoreboard-perspective-polygon", polygon, &prepared))
    return;
  commit_runtime_property(element_name, "scoreboard-perspective-polygon", prepared);
  for (auto& assignment : runtime_property_overrides_) {
    if (assignment.property_name != "stitched-output-epoch")
      continue;
    auto epoch = hm::stitching::parse_live_output_epoch(assignment.value);
    if (epoch.ok() && epoch->authorization_id == authorization) {
      epoch->scoreboard_property_value = polygon;
      assignment.value = hm::stitching::serialize_live_output_epoch(*epoch);
    }
  }
  // The cropper reads the board at these corners from now on, whether the application asked for
  // the selection or the cropper opened it by itself in a run that started without corners. A
  // stitcher that tones the panorama is given them, as a launch gives it corners that were saved
  // before the run. The checks above are on the frame the corners were selected on: its stitched
  // output is the saved one, and its authorization is still the stitcher's.
  if (give_stitcher_scoreboard_corners(app_ctx, polygon)) {
    // The stitcher leaves the corners its epoch carries untoned before the ones it is given. An
    // epoch a live rotation gave carries its own, none for a turned output, so corners chosen on
    // that output would be read from a toned board until a rebuild replayed the epoch rewritten
    // above. The running stitcher is given that epoch now. It leaves the corners untoned from its
    // next frame, its frames name them, and the cropper takes them once more at the first such
    // frame. The rotation and the authorization are the ones the stitcher has, so it makes no mask.
    if (const auto chosen = hm::stitching::live_output_epoch_with_chosen_scoreboard(*current_epoch, polygon)) {
      GstElement* const stitcher = app_ctx->pipeline.hmstitcher_bin.elem_hmstitcher;
      const std::string value = hm::stitching::serialize_live_output_epoch(*chosen);
      g_object_set(G_OBJECT(stitcher), "stitched-output-epoch", value.c_str(), nullptr);
      gboolean accepted = FALSE;
      g_object_get(G_OBJECT(stitcher), "last-property-set-ok", &accepted, nullptr);
      if (accepted)
        g_print("hmstitcher: scoreboard corners given as its output epoch's own: %s\n", polygon);
      else
        g_printerr("The stitcher refused its output epoch with the selected scoreboard corners: %s\n", value.c_str());
    }
  }
  g_print("HSTREAM_SCOREBOARD_SELECTION status=committed generation=%s\n", generation);
}

void PipelineApplication::record_epoch_scoreboard_corners(AppCtx* app_ctx, const std::string& epoch_text) {
  const auto epoch = hm::stitching::parse_live_output_epoch(epoch_text);
  if (!epoch.ok() || epoch->scoreboard_property_value.empty())
    return;
  // The epoch's own corners are the cropper's and the stitcher's from its first frame, in place of the ones they
  // had: none for an output the run has turned to, the completed output's for a turn back to it. The corners
  // recorded before it are of the output the run leaves. They would outlive the epoch in the record, which keeps
  // the newest epoch only, and a graph rebuilt after the turned output's own angle was sent again, an epoch
  // without corners, would be given them for an output they were not chosen on.
  const std::string& corners = epoch->scoreboard_property_value;
  const auto record = [&](const std::string& element, const char* property) {
    PreparedRuntimeProperty prepared;
    if (prepare_runtime_property(element, property, corners, &prepared))
      commit_runtime_property(element, property, prepared);
  };
  // A graph that only stitches has no cropper, and a replay fails on an element it does not find.
  if (GstElement* const cropper = app_ctx->pipeline.common_elements.hmplaycropper_bin.playcropper)
    record(GST_OBJECT_NAME(cropper), "scoreboard-perspective-polygon");
  if (static_cast<HmApp*>(app_ctx)->configurator().stitcher_leaves_scoreboard_untoned())
    record("hmstitcher0", "scoreboard-ungraded-polygon");
}

bool PipelineApplication::give_stitcher_scoreboard_corners(AppCtx* app_ctx, const std::string& corners) {
  static constexpr char kElement[] = "hmstitcher0";
  static constexpr char kProperty[] = "scoreboard-ungraded-polygon";
  // The configurator decides which stitchers leave the board untoned, for the launch and for this.
  if (!static_cast<HmApp*>(app_ctx)->configurator().stitcher_leaves_scoreboard_untoned())
    return false;
  // A running stitcher takes the corners now, for the frames it stitches from here on. One that
  // was torn down for a rebuild has no element left, and its successor takes them from the record.
  GstElement* const stitcher = app_ctx->pipeline.hmstitcher_bin.elem_hmstitcher;
  if (stitcher) {
    const GParamSpec* spec = g_object_class_find_property(G_OBJECT_GET_CLASS(stitcher), kProperty);
    if (!spec || G_PARAM_SPEC_VALUE_TYPE(spec) != G_TYPE_STRING) {
      g_printerr("The stitcher takes no scoreboard corners while it runs\n");
      return false;
    }
    g_object_set(G_OBJECT(stitcher), kProperty, corners.c_str(), nullptr);
    gboolean accepted = FALSE;
    g_object_get(G_OBJECT(stitcher), "last-property-set-ok", &accepted, nullptr);
    if (!accepted) {
      g_printerr("The stitcher refused the selected scoreboard corners: %s\n", corners.c_str());
      return false;
    }
  }
  // Recorded as the cropper's own polygon is, so that the stitcher a seek rebuilds is given them.
  PreparedRuntimeProperty prepared;
  if (!prepare_runtime_property(kElement, kProperty, corners, &prepared))
    return false;
  commit_runtime_property(kElement, kProperty, prepared);
  g_print("hmstitcher: scoreboard corners to leave untoned: %s\n", corners.c_str());
  return stitcher != nullptr;
}

absl::Status PipelineApplication::write_scoreboard_timeline() {
  if (!scoreboard_timeline_ || !scoreboard_timeline_->readings())
    return absl::OkStatus();
  const hm::scoreboard::TimelineHeader header{scoreboard_timeline_game_id_, publication_start_ms()};
  std::error_code error;
  std::filesystem::create_directories(scoreboard_timeline_directory_, error);
  // A managed run's directory is its own, and publication numbers the file. A direct run writes beside its
  // other working output, under the first number that is free.
  const bool managed = !hm::publication::EnvironmentManifest().empty();
  std::filesystem::path path;
  absl::StatusOr<size_t> written = absl::ResourceExhaustedError(
      "No free name for the scoreboard timeline in " + scoreboard_timeline_directory_.string());
  for (int number = 1; number <= 9999; ++number) {
    path = scoreboard_timeline_directory_ /
        (managed ? scoreboard_timeline_game_id_ + "_scoreboard.jsonl"
                 : scoreboard_timeline_game_id_ + "_scoreboard-" + std::to_string(number) + ".jsonl");
    if (!managed && std::filesystem::exists(path, error))
      continue;
    written = scoreboard_timeline_->Write(path.string(), header);
    break;
  }
  if (!written.ok())
    return written.status();
  if (const auto dropped = scoreboard_timeline_->dropped())
    g_printerr(
        "Scoreboard timeline: %zu readings past rink.scoreboard.readings.record_max_bytes were not kept\n", dropped);
  g_print("Scoreboard timeline: %zu readings in %s\n", *written, path.c_str());
  try {
    hm::publication::RegisterOutput(path, "scoreboard");
  } catch (const std::exception& failure) {
    return absl::InternalError(failure.what());
  }
  return absl::OkStatus();
}

absl::Status PipelineApplication::finish_scoreboard_timeline(const absl::Status& run) {
  if (run.ok() && !was_interrupted())
    return write_scoreboard_timeline();
  return run;
}

gboolean PipelineApplication::keep_scoreboard_reading_static(AppCtx* /*app_ctx*/, GstMessage* message) {
  const GstStructure* structure = message ? gst_message_get_structure(message) : nullptr;
  if (!structure || !gst_structure_has_name(structure, "hstream-scoreboard-reading"))
    return FALSE;
  const gchar* reading = gst_structure_get_string(structure, "reading");
  PipelineApplication* app = instance_;
  if (app && app->scoreboard_timeline_ && reading) {
    const auto kept = app->scoreboard_timeline_->Append(reading);
    if (!kept.ok() && !app->scoreboard_timeline_refused_.exchange(true))
      g_printerr("Scoreboard timeline: %s\n", kept.ToString().c_str());
  }
  return TRUE;
}

gboolean PipelineApplication::handle_element_message(AppCtx* app_ctx, GstMessage* message) {
  const GstStructure* structure = message ? gst_message_get_structure(message) : nullptr;
  if (structure && gst_structure_has_name(structure, "hstream-operator-selection-phase")) {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    const auto active_stage = stage_app_contexts_.find(current_stage_);
    gboolean active = FALSE;
    if (web_preview_ && app_ctx && active_stage != stage_app_contexts_.end() &&
        std::any_of(
            active_stage->second.begin(),
            active_stage->second.end(),
            [app_ctx](const auto& context) { return context.get() == app_ctx; }) &&
        GST_MESSAGE_SRC(message) == GST_OBJECT(app_ctx->pipeline.common_elements.hmplaycropper_bin.playcropper) &&
        gst_structure_get_boolean(structure, "active", &active)) {
      g_print(
          "HSTREAM_WEB_SCOREBOARD_SELECTION %s\n",
          hm::preview::WebScoreboardSelectionPhase(web_preview_->identity(), active).c_str());
      std::fflush(stdout);
    }
    return TRUE;
  }
  if (structure && gst_structure_has_name(structure, "hstream-scoreboard-selected")) {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    if (!app_ctx)
      return TRUE;
    gchar* epoch = nullptr;
    if (auto* stitcher = app_ctx->pipeline.hmstitcher_bin.elem_hmstitcher)
      g_object_get(stitcher, "stitched-output-epoch", &epoch, nullptr);
    remember_scoreboard_selection(
        app_ctx, GST_OBJECT(app_ctx->pipeline.common_elements.hmplaycropper_bin.playcropper), epoch ? epoch : "");
    g_free(epoch);
    return TRUE;
  }
  if (structure && gst_structure_has_name(structure, "hstream-stitching-frames-materialized")) {
    const auto active = stage_app_contexts_.find(current_stage_);
    if (!stitching_materialize_selected_frames_ || !app_ctx || active == stage_app_contexts_.end() ||
        std::none_of(
            active->second.begin(),
            active->second.end(),
            [app_ctx](const auto& context) { return context.get() == app_ctx; }) ||
        GST_MESSAGE_SRC(message) != GST_OBJECT(app_ctx->pipeline.hmstitcher_bin.elem_hmstitcher))
      return TRUE;
    const char* fingerprint = gst_structure_get_string(structure, "selection-fingerprint");
    const char* invalidation = gst_structure_get_string(structure, "invalidation-id");
    if (fingerprint && *fingerprint && invalidation &&
        (*std::find_if(
             active->second.begin(),
             active->second.end(),
             [app_ctx](const auto& context) { return context.get() == app_ctx; }))
                ->configurator()
                .active_stitching_invalidation_id() == invalidation) {
      stitching_frames_materialized_ = true;
      g_print("HSTREAM_MATERIALIZATION status=complete selection=%s\n", fingerprint);
    }
    return TRUE;
  }
  if (!structure || !gst_structure_has_name(structure, "hstream-stitching-calibration-complete")) {
    return FALSE;
  }
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  if (!app_ctx || active_stage == stage_app_contexts_.end()) {
    return TRUE;
  }
  const auto completion_context =
      std::find_if(active_stage->second.begin(), active_stage->second.end(), [app_ctx](const auto& context) {
        return context.get() == app_ctx;
      });
  if (completion_context == active_stage->second.end()) {
    return TRUE;
  }
  const char* output_generation = gst_structure_get_string(structure, "output-generation");
  const char* calibration_scope = gst_structure_get_string(structure, "calibration-scope");
  std::string stitcher_config_path;
  try {
    stitcher_config_path = hm::get_node_value(
        (*completion_context)->configurator().config(), "pipeline.hmstitcher.config-file", std::string());
  } catch (const std::exception& error) {
    g_printerr("Ignoring malformed stitching completion message config: %s\n", error.what());
    return TRUE;
  }
  const std::string& active_invalidation_id = (*completion_context)->configurator().active_stitching_invalidation_id();
  const std::string expected_scope = output_generation && *output_generation
      ? hm::stitching::calibration_completion_scope(
            output_generation, active_invalidation_id, std::to_string(main_loop_generation_))
      : std::string();
  absl::Status generation_status = absl::InvalidArgumentError("Missing stitched output generation or config path");
  if (output_generation && *output_generation && !stitcher_config_path.empty()) {
    // The mask is checked against the generation the first call just resolved
    // from the artifacts, not against a second reading of them. A mask saved
    // under a legacy generation label still gets that reading, which migrates it.
    std::string hugin_generation;
    hm::ScopedStepTimer completion_timer("calibration", "completion");
    generation_status = hm::stitching::validate_stitched_output_generation(
        stitcher_config_path, output_generation, active_invalidation_id, &hugin_generation);
    if (generation_status.ok() && rink_mask_preparation_ != RinkMaskPreparation::kAlignment &&
        (!stitching_calibration_only_ || stitching_calibration_with_ice_mask_) &&
        !hm::stitching::is_field_mask_configured_for_validated_generation(
            stitcher_config_path, output_generation, hugin_generation, active_invalidation_id)) {
      generation_status = absl::FailedPreconditionError("Rink mask does not match the current stitched output");
    }
  }
  const bool scope_matches = calibration_scope && expected_scope == calibration_scope;
  if (!generation_status.ok() || !scope_matches) {
    g_printerr(
        "Ignoring stale stitching completion message for a non-current output generation: %s; "
        "calibration scope %s\n",
        generation_status.ToString().c_str(),
        scope_matches ? "matches" : "does not match the active run");
    return TRUE;
  }
  cancel_stitch_frame_completion_timeout();
  stitch_frame_restart_began_ = stitch_frame_restart_step_began_ = std::chrono::steady_clock::now();
  if (rink_mask_preparation_ != RinkMaskPreparation::kNone) {
    rink_mask_preparation_complete_ = true;
    if (main_loop_)
      g_main_loop_quit(main_loop_);
    return TRUE;
  }
  // The stitch artifact generation and completion latch are shared across all
  // contexts in this stage. Only one stitcher posts the completion message.
  // Keep every calibration context classified as such until its old worker is
  // cancelled and its replacement pipeline is running.
  std::vector<hm::pipeline_internal::StitchFrameRewindState> states;
  states.reserve(active_stage->second.size());
  for (const auto& context : active_stage->second) {
    states.push_back({
        context && context->configurator().stitching_calibration_required(),
        context && stitch_frame_rewound_contexts_.count(context.get()) != 0,
        context && stitch_frame_rewind_pending_contexts_.count(context.get()) != 0,
    });
  }
  for (const size_t index : hm::pipeline_internal::stitch_frame_rewind_candidates(
           start_time_ns_, stitch_frame_time_ns_, states, ui_preview_realtime_)) {
    AppCtx* context = active_stage->second[index].get();
    stitch_frame_rewind_pending_contexts_.insert(context);
  }
  if (!stitch_frame_rewind_pending_contexts_.empty() && stitch_frame_rewind_source_id_ == 0) {
    auto* request = new StitchFrameRewindRequest{
        .stage = current_stage_,
        .main_loop_generation = main_loop_generation_,
    };
    stitch_frame_rewind_source_id_ = g_timeout_add_full(
        G_PRIORITY_DEFAULT, 10, rewind_after_stitching_calibration_static, request, [](gpointer data) {
          delete static_cast<StitchFrameRewindRequest*>(data);
        });
    if (stitch_frame_rewind_source_id_ == 0) {
      delete request;
      stitch_frame_rewind_pending_contexts_.clear();
      g_printerr("Failed to schedule playback restart after stitching calibration\n");
      for (const auto& context : active_stage->second) {
        if (context && context->configurator().stitching_calibration_required()) {
          context->return_value = -1;
          context->quit = TRUE;
        }
      }
      stitch_frame_calibration_active_.store(false, std::memory_order_release);
      quit_ = TRUE;
      if (main_loop_) {
        g_main_loop_quit(main_loop_);
      }
      return TRUE;
    }
  } else if (
      stitch_frame_rewind_pending_contexts_.empty() &&
      stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
    // With unrestricted playback and both times at zero, a single context needs
    // no recreation, but calibration must not consume playback progress or time limits.
    // Publish a fresh baseline before enabling those callbacks.
    reset_playback_timing_state(current_stage_);
    {
      std::lock_guard<std::mutex> lock(playback_timing_mu_);
      timed_run_last_progress_wall_ =
          time_limit_seconds_ > 0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    }
    for (const auto& context : active_stage->second) {
      if (context) {
        one_pass_calibration_contexts_.erase(context.get());
        if (context->configurator().stitching_calibration_required() && context->eos_received &&
            context->return_value == 0) {
          context->quit = TRUE;
        }
      }
    }
    stitch_frame_calibration_active_.store(false, std::memory_order_release);
    hm::ReportStepTiming(
        "calibration", "restart", std::chrono::steady_clock::now() - stitch_frame_restart_began_, "kept");
    g_print("HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted\n");
    std::fflush(stdout);
    if (std::all_of(active_stage->second.begin(), active_stage->second.end(), [](const auto& context) {
          return !context || context->quit;
        })) {
      quit_ = TRUE;
      if (main_loop_) {
        g_main_loop_quit(main_loop_);
      }
    }
  }
  return TRUE;
}

gboolean PipelineApplication::rewind_after_stitching_calibration_static(gpointer arg) {
  const auto* request = static_cast<const StitchFrameRewindRequest*>(arg);
  if (instance_ && request) {
    return instance_->rewind_after_stitching_calibration(request->stage, request->main_loop_generation);
  }
  return G_SOURCE_REMOVE;
}

void PipelineApplication::cancel_stitch_frame_rewind(uint64_t main_loop_generation) {
  if (main_loop_generation != main_loop_generation_) {
    return;
  }
  if (stitch_frame_rewind_source_id_ != 0) {
    g_source_remove(stitch_frame_rewind_source_id_);
    stitch_frame_rewind_source_id_ = 0;
  }
  if (stitch_frame_rewind_cancellation_requested_) {
    const auto stage = stage_app_contexts_.find(current_stage_);
    if (stage != stage_app_contexts_.end()) {
      for (const auto& context : stage->second) {
        if (context) {
          if (const auto paced = hm::gst::PacedPlayback::Find(context->pipeline.pipeline))
            paced->Cancel();
        }
      }
    }
  }
  cancel_stitch_frame_completion_timeout();
  stitch_frame_rewind_pending_contexts_.clear();
  stitch_frame_rewind_cancellation_requested_ = false;
  stitch_frame_restart_awaiting_playing_ = false;
  stitch_frame_rewind_deadline_ = {};
  stitch_frame_calibration_active_.store(false, std::memory_order_release);
}

gboolean PipelineApplication::rewind_after_stitching_calibration(long stage, uint64_t main_loop_generation) {
  if (!hm::pipeline_internal::stitch_frame_rewind_request_is_current(
          stage, main_loop_generation, current_stage_, main_loop_generation_, main_loop_ != nullptr)) {
    stitch_frame_rewind_source_id_ = 0;
    stitch_frame_rewind_pending_contexts_.clear();
    stitch_frame_rewind_cancellation_requested_ = false;
    stitch_frame_restart_awaiting_playing_ = false;
    stitch_frame_rewind_deadline_ = {};
    return FALSE;
  }
  const auto active_stage = stage_app_contexts_.find(stage);
  if (active_stage == stage_app_contexts_.end()) {
    stitch_frame_rewind_source_id_ = 0;
    stitch_frame_rewind_pending_contexts_.clear();
    stitch_frame_rewind_cancellation_requested_ = false;
    stitch_frame_restart_awaiting_playing_ = false;
    stitch_frame_rewind_deadline_ = {};
    return FALSE;
  }
  std::vector<AppCtx*> rewind_contexts;
  for (const auto& context : active_stage->second) {
    if (context && stitch_frame_rewind_pending_contexts_.count(context.get()) != 0) {
      rewind_contexts.push_back(context.get());
    }
  }
  if (rewind_contexts.empty() || quit_) {
    if (stitch_frame_rewind_cancellation_requested_) {
      for (const auto& context : active_stage->second) {
        if (context) {
          if (const auto paced = hm::gst::PacedPlayback::Find(context->pipeline.pipeline))
            paced->Cancel();
        }
      }
    }
    stitch_frame_rewind_source_id_ = 0;
    stitch_frame_rewind_pending_contexts_.clear();
    stitch_frame_rewind_cancellation_requested_ = false;
    stitch_frame_restart_awaiting_playing_ = false;
    stitch_frame_rewind_deadline_ = {};
    return FALSE;
  }

  std::vector<AppCtx*> stage_contexts;
  for (const auto& context : active_stage->second) {
    if (context && context->pipeline.pipeline) {
      stage_contexts.push_back(context.get());
    }
  }
  const auto clean_terminal_context = [](const AppCtx* context) {
    return context && context->eos_received && context->quit && context->return_value == 0;
  };
  auto fail_restart = [&](const char* diagnostic, const char* message) -> gboolean {
    g_printerr("%s\n", diagnostic);
    for (AppCtx* context : stage_contexts) {
      if (const auto paced = hm::gst::PacedPlayback::Find(context->pipeline.pipeline))
        paced->Cancel();
      context->return_value = -1;
      context->quit = TRUE;
    }
    stitch_frame_rewind_source_id_ = 0;
    stitch_frame_rewind_pending_contexts_.clear();
    stitch_frame_rewind_cancellation_requested_ = false;
    stitch_frame_restart_awaiting_playing_ = false;
    stitch_frame_rewind_deadline_ = {};
    if (stitch_frame_calibration_active_.exchange(false, std::memory_order_acq_rel)) {
      g_print("HSTREAM_CALIBRATION stage=playback-restart status=failed message=%s\n", message);
      std::fflush(stdout);
    }
    quit_ = TRUE;
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
    return G_SOURCE_REMOVE;
  };

  // A shared completion can arrive while another same-stage stitcher is still
  // inside synchronous feature, Hugin, or rink-mask work, or while an ordinary
  // peer is still entering PLAYING. Cancel calibration work cooperatively, then
  // move every same-stage pipeline through the same bounded asynchronous pause
  // so no legacy blocking state wait can pin the GLib main loop.
  if (!stitch_frame_rewind_cancellation_requested_) {
    g_print(
        "hmstitcher: calibration frame complete; restarting playback at %" GST_TIME_FORMAT "\n",
        GST_TIME_ARGS(start_time_ns_));
    for (AppCtx* context : stage_contexts) {
      if (clean_terminal_context(context)) {
        continue;
      }
      if (std::find(rewind_contexts.begin(), rewind_contexts.end(), context) != rewind_contexts.end()) {
        cancel_uri_playlist_frame_barrier(&context->pipeline.multi_src_bin);
        if (GstElement* stitcher = context->pipeline.hmstitcher_bin.elem_hmstitcher) {
          g_object_set(G_OBJECT(stitcher), "cancel-pending-work", TRUE, nullptr);
        }
        context->eos_received = TRUE;
      }
      context->observed_pipeline_state = GST_STATE_VOID_PENDING;
      pause_perf_measurement(&context->perf_struct);
    }
    stitch_frame_rewind_cancellation_requested_ = true;
    stitch_frame_rewind_deadline_ =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(stitch_frame_restart_timeout_ms());
  }

  if (!stitch_frame_restart_awaiting_playing_) {
    bool all_quiesced = true;
    for (AppCtx* context : stage_contexts) {
      if (!clean_terminal_context(context) &&
          hm::gst::RequestPacedPipelinePause(context->pipeline.pipeline) == GST_STATE_CHANGE_FAILURE) {
        return fail_restart(
            "Failed to quiesce same-stage pipelines before stitch-frame restart",
            "Could not pause playback for restart");
      }
      const gboolean bus_running = dispatch_pending_pipeline_bus_messages(context);
      if (!bus_running && !clean_terminal_context(context)) {
        return fail_restart(
            "A same-stage pipeline failed while quiescing for stitch-frame restart",
            "A pipeline failed while preparing playback restart");
      }
      if (clean_terminal_context(context)) {
        continue;
      }
      GstState current = GST_STATE_VOID_PENDING;
      GstState pending = GST_STATE_VOID_PENDING;
      const GstStateChangeReturn state =
          gst_element_get_state(context->pipeline.pipeline, &current, &pending, /*timeout=*/0);
      if (state == GST_STATE_CHANGE_FAILURE) {
        return fail_restart(
            "A same-stage pipeline failed while quiescing for stitch-frame restart",
            "A pipeline failed while preparing playback restart");
      }
      if (state == GST_STATE_CHANGE_ASYNC || current != GST_STATE_PAUSED ||
          (pending != GST_STATE_VOID_PENDING && pending != GST_STATE_PAUSED)) {
        all_quiesced = false;
      }
    }
    if (!all_quiesced) {
      if (std::chrono::steady_clock::now() < stitch_frame_rewind_deadline_) {
        return G_SOURCE_CONTINUE;
      }
      return fail_restart(
          "Timed out quiescing same-stage pipelines before stitch-frame restart",
          "Timed out pausing playback for restart");
    }

    // A bus error may arrive after the state poll that first observed PAUSED.
    // Drain every peer once more at the last safe boundary before destroying
    // any old calibration generation.
    for (AppCtx* context : stage_contexts) {
      const gboolean bus_running = dispatch_pending_pipeline_bus_messages(context);
      if (!bus_running && !clean_terminal_context(context)) {
        return fail_restart(
            "A same-stage pipeline failed at the stitch-frame restart boundary",
            "A pipeline failed before playback could restart");
      }
    }

    for (AppCtx* context : rewind_contexts) {
      stitch_frame_rewound_contexts_.insert(context);
    }
    reset_playback_timing_state(stage);
    hm::ReportStepTiming(
        "calibration", "restart-pause", std::chrono::steady_clock::now() - stitch_frame_restart_step_began_);

    for (AppCtx* context : rewind_contexts) {
      if (context->return_value != 0 || !recreate_pipeline_thread_func(context)) {
        return fail_restart(
            "Failed to recreate a calibration pipeline for normal playback",
            "Could not recreate playback after calibration");
      }
      context->quit = FALSE;
      one_pass_calibration_contexts_.erase(context);
    }
    for (AppCtx* context : stage_contexts) {
      if (std::find(rewind_contexts.begin(), rewind_contexts.end(), context) != rewind_contexts.end()) {
        continue;
      }
      if (clean_terminal_context(context)) {
        continue;
      }
      context->observed_pipeline_state = GST_STATE_VOID_PENDING;
      if (hm::gst::RequestPacedPipelineResume(context->pipeline.pipeline) == GST_STATE_CHANGE_FAILURE) {
        return fail_restart(
            "Failed to resume a same-stage peer after stitch-frame calibration",
            "Could not resume playback after calibration");
      }
    }
    stitch_frame_restart_awaiting_playing_ = true;
    stitch_frame_restart_step_began_ = std::chrono::steady_clock::now();
    stitch_frame_rewind_deadline_ =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(stitch_frame_restart_timeout_ms());
    return G_SOURCE_CONTINUE;
  }

  bool all_playing = true;
  for (AppCtx* context : stage_contexts) {
    const gboolean bus_running = dispatch_pending_pipeline_bus_messages(context);
    if (!bus_running && !clean_terminal_context(context)) {
      return fail_restart(
          "A replacement pipeline failed while entering PLAYING", "Playback failed while restarting after calibration");
    }
    if (clean_terminal_context(context)) {
      continue;
    }
    GstState current = GST_STATE_VOID_PENDING;
    GstState pending = GST_STATE_VOID_PENDING;
    const GstStateChangeReturn state =
        gst_element_get_state(context->pipeline.pipeline, &current, &pending, /*timeout=*/0);
    if (state == GST_STATE_CHANGE_FAILURE) {
      return fail_restart(
          "A replacement pipeline failed while entering PLAYING", "Playback failed while restarting after calibration");
    }
    if (state == GST_STATE_CHANGE_ASYNC || current != GST_STATE_PLAYING ||
        (pending != GST_STATE_VOID_PENDING && pending != GST_STATE_PLAYING) ||
        context->observed_pipeline_state != GST_STATE_PLAYING) {
      all_playing = false;
    }
  }
  if (!all_playing) {
    // A paced render sink needs its first Program frame to finish preroll.
    // The operator can take longer than the startup budget to select corners;
    // give the graph its ordinary bounded grace after that selection ends.
    if (std::any_of(stage_contexts.begin(), stage_contexts.end(), pipeline_waiting_for_user_input)) {
      stitch_frame_rewind_deadline_ =
          std::chrono::steady_clock::now() + std::chrono::milliseconds(stitch_frame_restart_timeout_ms());
      return G_SOURCE_CONTINUE;
    }
    if (std::chrono::steady_clock::now() < stitch_frame_rewind_deadline_) {
      return G_SOURCE_CONTINUE;
    }
    return fail_restart(
        "Timed out waiting for replacement pipelines to enter PLAYING",
        "Timed out restarting playback after calibration");
  }
  for (AppCtx* context : stage_contexts) {
    const gboolean bus_running = dispatch_pending_pipeline_bus_messages(context);
    if (!bus_running && !clean_terminal_context(context)) {
      return fail_restart(
          "A replacement pipeline failed immediately after entering PLAYING",
          "Playback failed while restarting after calibration");
    }
    if (!clean_terminal_context(context)) {
      resume_perf_measurement(&context->perf_struct);
    }
  }

  // The calibration pipelines were paused before the shared timing fields
  // were reset, and all callbacks continue to ignore those fields while this
  // flag is true. Publish the new baseline before allowing normal accounting.
  reset_playback_timing_state(stage);
  {
    std::lock_guard<std::mutex> lock(playback_timing_mu_);
    timed_run_last_progress_ns_ = GST_CLOCK_TIME_NONE;
    timed_run_last_progress_wall_ =
        time_limit_seconds_ > 0 ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
  }
  stitch_frame_rewind_source_id_ = 0;
  stitch_frame_rewind_pending_contexts_.clear();
  stitch_frame_rewind_cancellation_requested_ = false;
  stitch_frame_restart_awaiting_playing_ = false;
  stitch_frame_rewind_deadline_ = {};
  stitch_frame_calibration_active_.store(false, std::memory_order_release);
  {
    const auto now = std::chrono::steady_clock::now();
    hm::ReportStepTiming("calibration", "restart-preroll", now - stitch_frame_restart_step_began_);
    hm::ReportStepTiming("calibration", "restart", now - stitch_frame_restart_began_, "rebuild");
  }
  g_print("hmstitcher: playback restarted after stitch-frame calibration\n");
  g_print("HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted\n");
  std::fflush(stdout);
  return G_SOURCE_REMOVE;
}

gboolean PipelineApplication::event_thread_func() {
  guint i;
  gboolean ret = TRUE;
  if (int8_frame_sampler_ && int8_frame_sampler_->complete())
    request_timed_run_stop();

  advance_runtime_seek();
  // The recreation worker exclusively owns the reused AppCtx and its old/new
  // GstPipeline generations. Keep dispatching the GLib loop (including the
  // seek deadline), but do not inspect that mutable state or consume another
  // runtime command until the completed transaction is published here.
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return TRUE;
  }
  if (web_rotation_) {
    std::lock_guard<std::mutex> lock(pipeline_access_mu_);
    web_rotation_->Poll();
    if (quit_)
      return FALSE;
  }
  // Timed mask preparation recreates the entire stage rather than using the
  // stitch-frame rewind callback. Preserve the same UI completion protocol,
  // but only after the replacement generation has actually reached PLAYING.
  if (rink_mask_playback_restart_generation_ != 0 && rink_mask_playback_restart_generation_ == main_loop_generation_) {
    const auto stage = stage_app_contexts_.find(current_stage_);
    if (stage != stage_app_contexts_.end() && !stage->second.empty() &&
        std::all_of(stage->second.begin(), stage->second.end(), [](const auto& context) {
          return context && context->pipeline.pipeline && context->return_value == 0 &&
              context->observed_pipeline_state == GST_STATE_PLAYING;
        })) {
      rink_mask_playback_restart_generation_ = 0;
      g_print(
          "HSTREAM_CALIBRATION stage=playback-restart status=complete message=Playback restarted after ice mask preparation\n");
      std::fflush(stdout);
    }
  }
  if (player_frame_scan_) {
    const auto progress = player_frame_scan_->progress();
    if (progress.elapsed_ns)
      record_timed_run_progress(*progress.elapsed_ns);
    if (progress.boundary_observed)
      request_timed_run_stop();
  }
  if (!stitch_frame_calibration_active_.load(std::memory_order_acquire) && bounded_playback_delivered())
    request_timed_run_stop();
  if (timed_run_stop_requested_.exchange(false, std::memory_order_acq_rel)) {
    if (stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
      reset_playback_timing_state(current_stage_);
      return TRUE;
    }
    if (runtime_seek_pending_) {
      finish_runtime_seek("failed", "pipeline-stopped");
    }
    quit_ = TRUE;
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
    return FALSE;
  }

  auto& app_ctx = stage_app_contexts_.at(current_stage_);
  for (i = 0; i < app_ctx.size(); i++) {
    if (app_ctx[i] && !app_ctx[i]->quit)
      break;
  }
  if (i == app_ctx.size()) {
    // Replacement EOS is terminal playback, not calibration EOS. Give the
    // already-scheduled restart callback one turn to consume that terminal
    // state and publish completion before the stage loop exits normally.
    const bool replacement_eos_awaiting_finalization =
        stitch_frame_restart_awaiting_playing_ && stitch_frame_calibration_active_.load(std::memory_order_acquire) &&
        std::any_of(app_ctx.begin(), app_ctx.end(), [this](const auto& context) {
          return context && stitch_frame_rewound_contexts_.count(context.get()) != 0 && context->eos_received &&
              context->return_value == 0;
        });
    if (replacement_eos_awaiting_finalization) {
      return TRUE;
    }
    quit_ = TRUE;
    if (main_loop_)
      g_main_loop_quit(main_loop_);
    return FALSE;
  }
  char c = 0;
  if (runtime_command_active_) {
    std::string line;
    if (read_runtime_command_line(&line)) {
      handle_runtime_command_line(line);
    }
    return TRUE;
  }
  if (!read_stdin_char(&c))
    return TRUE;
  g_print("\n");

  if (config_selection_active_) {
    config_selection_active_ = false;
    if (c >= '0' && c <= '9') {
      rcfg_ = c - '0';
      if (rcfg_ < app_ctx.size()) {
        g_print("--selecting config  %d--\n", rcfg_);
      } else {
        g_print("--selected config file %d out of bound, reenter\n", rcfg_);
        rcfg_ = 0;
      }
    } else {
      g_print("--config selection cancelled--\n");
    }
    return TRUE;
  }

  gint source_id = -1;
  GstElement* tiler = (app_ctx[rcfg_]) ? app_ctx[rcfg_]->pipeline.tiled_display_bin.tiler : nullptr;
  if (app_ctx[rcfg_] && app_ctx[rcfg_]->config.tiled_display_config.enable && tiler) {
    g_object_get(G_OBJECT(tiler), "show-source", &source_id, nullptr);
    if (selecting_) {
      if (!rrowsel_) {
        if (c >= '0' && c <= '9') {
          rrow_ = c - '0';
          if (rrow_ < app_ctx[rcfg_]->config.tiled_display_config.rows) {
            g_print("--selecting source  row %d--\n", rrow_);
            rrowsel_ = TRUE;
          } else {
            g_print("--selected source  row %d out of bound, reenter\n", rrow_);
          }
        }
      } else {
        if (c >= '0' && c <= '9') {
          unsigned int tile_num_columns = app_ctx[rcfg_]->config.tiled_display_config.columns;
          rcol_ = c - '0';
          if (rcol_ < tile_num_columns) {
            selecting_ = FALSE;
            rrowsel_ = FALSE;
            source_id = tile_num_columns * rrow_ + rcol_;
            g_print("--selecting source  col %d sou=%d--\n", rcol_, source_id);
            if (source_id >= (gint)app_ctx[rcfg_]->config.num_source_sub_bins)
              source_id = -1;
            else {
              app_ctx[rcfg_]->show_bbox_text = TRUE;
              app_ctx[rcfg_]->active_source_index = source_id;
              g_object_set(G_OBJECT(tiler), "show-source", source_id, nullptr);
            }
          } else {
            g_print("--selected source  col %d out of bound, reenter\n", rcol_);
          }
        }
      }
    }
  }
  switch (c) {
    case '@':
      runtime_command_active_ = true;
      runtime_command_buffer_.clear();
      {
        std::string line;
        if (read_runtime_command_line(&line)) {
          handle_runtime_command_line(line);
        }
      }
      break;
    case 'h':
      print_runtime_commands();
      break;
    case 'p':
      if (runtime_seek_blocks_pause_.load(std::memory_order_acquire))
        break;
      for (i = 0; i < app_ctx.size(); i++)
        if (app_ctx[i])
          pause_pipeline(app_ctx[i].get());
      break;
    case 'r':
      for (i = 0; i < app_ctx.size(); i++)
        if (app_ctx[i])
          resume_pipeline(app_ctx[i].get());
      break;
    case 'q':
      // Stop finalizes ordinary playback archives. A timed player scan still
      // requires its natural boundary and must retain cancellation semantics.
      if (player_frame_scan_)
        player_scan_interrupted_ = TRUE;
      quit_ = TRUE;
      if (main_loop_)
        g_main_loop_quit(main_loop_);
      ret = FALSE;
      break;
    case 'c':
      if (app_ctx[rcfg_] && app_ctx[rcfg_]->config.tiled_display_config.enable && selecting_ == FALSE &&
          source_id == -1) {
        g_print("--selecting config file --\n");
        config_selection_active_ = true;
      }
      break;
    case 'z':
      if (app_ctx[rcfg_] && app_ctx[rcfg_]->config.tiled_display_config.enable && source_id == -1 &&
          selecting_ == FALSE) {
        g_print("--selecting source --\n");
        selecting_ = TRUE;
      } else {
        if (!show_bbox_text_ && app_ctx[rcfg_])
          app_ctx[rcfg_]->show_bbox_text = FALSE;
        if (tiler)
          g_object_set(G_OBJECT(tiler), "show-source", -1, nullptr);
        if (app_ctx[rcfg_])
          app_ctx[rcfg_]->active_source_index = -1;
        selecting_ = FALSE;
        rcfg_ = 0;
        g_print("--tiled mode --\n");
      }
      break;
    default:
      break;
  }
  return ret;
}

int PipelineApplication::get_source_id_from_coordinates(float x_rel, float y_rel, AppCtx* app_ctx) {
  int tile_num_rows = app_ctx->config.tiled_display_config.rows;
  int tile_num_columns = app_ctx->config.tiled_display_config.columns;
  int source_id = static_cast<int>(x_rel * tile_num_columns);
  source_id += (static_cast<int>(y_rel * tile_num_rows)) * tile_num_columns;
  if (source_id >= (gint)app_ctx->config.num_source_sub_bins)
    source_id = -1;
  return source_id;
}

gpointer PipelineApplication::nvds_x_event_thread_static(gpointer data) {
  if (instance_)
    return instance_->nvds_x_event_thread();
  return nullptr;
}

gpointer PipelineApplication::nvds_x_event_thread() {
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
          guint i;
          p = XKeysymToKeycode(display_, XK_P);
          r = XKeysymToKeycode(display_, XK_R);
          q = XKeysymToKeycode(display_, XK_Q);
          if (e.xkey.keycode == p) {
            if (runtime_seek_blocks_pause_.load(std::memory_order_acquire))
              break;
            for (i = 0; i < app_ctx.size(); i++)
              if (app_ctx[i])
                pause_pipeline(app_ctx[i].get());
            break;
          }
          if (e.xkey.keycode == r) {
            for (i = 0; i < app_ctx.size(); i++)
              if (app_ctx[i])
                resume_pipeline(app_ctx[i].get());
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

void PipelineApplication::observe_processed_output_static(
    AppCtx* app_ctx,
    const GstBuffer* buf,
    const NvDsBatchMeta* batch_meta) {
  if (instance_)
    instance_->observe_processed_output(app_ctx, buf, batch_meta);
}

void PipelineApplication::observe_processed_output(
    AppCtx* app_ctx,
    const GstBuffer* buf,
    const NvDsBatchMeta* batch_meta) {
  if (!app_ctx || pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return;
  }
  uint64_t seek_generation = runtime_seek_frame_generation_.load(std::memory_order_acquire);
  const GstClockTime seek_frame_pts = buf ? GST_BUFFER_PTS(buf) : GST_CLOCK_TIME_NONE;
  if (!g_getenv("HM_TEST_RUNTIME_SEEK_SUPPRESS_FIRST_FRAME_ACK") && seek_generation != 0 &&
      GST_CLOCK_TIME_IS_VALID(seek_frame_pts) &&
      runtime_seek_frame_generation_.compare_exchange_strong(
          seek_generation, 0, std::memory_order_acq_rel, std::memory_order_acquire)) {
    GstStructure* structure = gst_structure_new(
        "hstream-runtime-seek-frame",
        "generation",
        G_TYPE_UINT64,
        seek_generation,
        "pts-ns",
        G_TYPE_UINT64,
        static_cast<guint64>(seek_frame_pts),
        nullptr);
    GstElement* pipeline = app_ctx ? app_ctx->pipeline.pipeline : nullptr;
    if (pipeline) {
      gst_element_post_message(pipeline, gst_message_new_application(GST_OBJECT(pipeline), structure));
    } else {
      gst_structure_free(structure);
    }
  }
  uint64_t recovery_generation = runtime_seek_recovery_frame_generation_.load(std::memory_order_acquire);
  if (recovery_generation != 0 && GST_CLOCK_TIME_IS_VALID(seek_frame_pts) &&
      runtime_seek_recovery_frame_generation_.compare_exchange_strong(
          recovery_generation, 0, std::memory_order_acq_rel, std::memory_order_acquire)) {
    GstStructure* structure = gst_structure_new(
        "hstream-runtime-seek-recovery-frame",
        "generation",
        G_TYPE_UINT64,
        recovery_generation,
        "pts-ns",
        G_TYPE_UINT64,
        static_cast<guint64>(seek_frame_pts),
        nullptr);
    GstElement* pipeline = app_ctx ? app_ctx->pipeline.pipeline : nullptr;
    if (pipeline) {
      gst_element_post_message(pipeline, gst_message_new_application(GST_OBJECT(pipeline), structure));
    } else {
      gst_structure_free(structure);
    }
  }
  if ((time_limit_seconds_ > 0 || app_ctx->pipeline.multi_src_bin.has_uri_playlist) &&
      batch_meta && !player_frame_scan_ &&
      hm::pipeline_internal::stitch_frame_should_account_playback(stitching_calibration_blocks_playback_accounting())) {
    uint64_t processed_ns = GST_CLOCK_TIME_NONE;
    {
      std::lock_guard<std::mutex> lock(playback_timing_mu_);
      auto& observed = observed_playback_by_instance_[app_ctx->index];
      if (buf) {
        observed.observe_pts(GST_BUFFER_PTS(buf));
      }
      for (const NvDsMetaList* l_frame = batch_meta->frame_meta_list; l_frame != nullptr; l_frame = l_frame->next) {
        const NvDsFrameMeta* frame_meta = reinterpret_cast<const NvDsFrameMeta*>(l_frame->data);
        if (!frame_meta || frame_meta->source_id >= MAX_SOURCE_BINS) {
          continue;
        }
        const int source_id = static_cast<int>(frame_meta->source_id);
        const int fps_n = app_ctx->config.multi_source_config[source_id].camera_fps_n;
        const int fps_d = app_ctx->config.multi_source_config[source_id].camera_fps_d;
        if (fps_n <= 0 || fps_d <= 0 || frame_meta->frame_num < 0) {
          continue;
        }
        observed.observe_frame(source_id, static_cast<uint64_t>(frame_meta->frame_num), fps_n, fps_d);
      }
      processed_ns = observed.processed_ns(runtime_playback_offset_ns_.load(std::memory_order_acquire));
    }
    if (time_limit_seconds_ <= 0)
      return;
    const uint64_t clip_ns = clip_length_ns();
    const uint64_t limit_ns = clip_ns ? clip_ns : static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND;
    record_timed_run_progress(processed_ns);
    if (processed_ns != GST_CLOCK_TIME_NONE && processed_ns >= limit_ns) {
      if (clip_ns) {
        clip_end_boundary_reached_.store(true, std::memory_order_release);
      }
      request_timed_run_stop();
    }
  }
}

gboolean PipelineApplication::overlay_graphics_static(
    AppCtx* app_ctx,
    GstBuffer* buf,
    NvDsBatchMeta* batch_meta,
    guint index) {
  return instance_ ? instance_->overlay_graphics(app_ctx, buf, batch_meta, index) : TRUE;
}

gboolean PipelineApplication::overlay_graphics(
    AppCtx* app_ctx,
    GstBuffer* buf,
    NvDsBatchMeta* batch_meta,
    guint index) {
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return TRUE;
  }
  std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
  if (pipeline_recreation_active_.load(std::memory_order_acquire)) {
    return TRUE;
  }
  int src_index = app_ctx->active_source_index;
  if (src_index == -1)
    return TRUE;
  NvDsFrameLatencyInfo* latency_info = nullptr;
  NvDsDisplayMeta* display_meta = nvds_acquire_display_meta_from_pool(batch_meta);

  display_meta->num_labels = 1;
  display_meta->text_params[0].display_text =
      g_strdup_printf("Source: %s", app_ctx->config.multi_source_config[src_index].uri);
  display_meta->text_params[0].y_offset = 20;
  display_meta->text_params[0].x_offset = 20;
  display_meta->text_params[0].font_params.font_color = (NvOSD_ColorParams){0, 1, 0, 1};
  display_meta->text_params[0].font_params.font_size = app_ctx->config.osd_config.text_size * 1.5;
  display_meta->text_params[0].font_params.font_name = (char*)"Serif";
  display_meta->text_params[0].set_bg_clr = 1;
  display_meta->text_params[0].text_bg_clr = (NvOSD_ColorParams){0, 0, 0, 1.0};

  if (nvds_enable_latency_measurement) {
    g_mutex_lock(&app_ctx->latency_lock);
    latency_info = &app_ctx->latency_info[index];
    display_meta->num_labels++;
    display_meta->text_params[1].display_text = g_strdup_printf("Latency: %lf", latency_info->latency);
    g_mutex_unlock(&app_ctx->latency_lock);
    display_meta->text_params[1].y_offset =
        (display_meta->text_params[0].y_offset * 2) + display_meta->text_params[0].font_params.font_size;
    display_meta->text_params[1].x_offset = 20;
    display_meta->text_params[1].font_params.font_color = (NvOSD_ColorParams){0, 1, 0, 1};
    display_meta->text_params[1].font_params.font_size = app_ctx->config.osd_config.text_size * 1.5;
    display_meta->text_params[1].font_params.font_name = (char*)"Arial";
    display_meta->text_params[1].set_bg_clr = 1;
    display_meta->text_params[1].text_bg_clr = (NvOSD_ColorParams){0, 0, 0, 1.0};
  }
  nvds_add_display_meta_to_frame(nvds_get_nth_frame_meta(batch_meta->frame_meta_list, 0), display_meta);
  return TRUE;
}

gboolean PipelineApplication::recreate_pipeline_thread_func_static(gpointer arg) {
  auto* app_ctx = static_cast<AppCtx*>(arg);
  const gboolean keep = instance_ && app_ctx ? instance_->recreate_pipeline_thread_func(app_ctx) : FALSE;
  if (!keep && app_ctx) {
    app_ctx->pipeline_recreate_source_id = 0;
    if (instance_) {
      g_printerr("HSTREAM_PIPELINE_RECREATE status=failed reason=periodic-reconstruction\n");
      std::fflush(stderr);
      app_ctx->return_value = -1;
      app_ctx->quit = TRUE;
      instance_->quit_ = TRUE;
      if (instance_->main_loop_)
        g_main_loop_quit(instance_->main_loop_);
    }
  }
  return keep;
}

gboolean PipelineApplication::inject_stitching_calibration_error_static(gpointer /*arg*/) {
  return instance_ ? instance_->inject_stitching_calibration_error() : G_SOURCE_REMOVE;
}

gboolean PipelineApplication::inject_stitching_calibration_error() {
  if (!stitch_frame_calibration_active_.load(std::memory_order_acquire)) {
    return G_SOURCE_REMOVE;
  }
  const auto active_stage = stage_app_contexts_.find(current_stage_);
  if (active_stage == stage_app_contexts_.end()) {
    return G_SOURCE_REMOVE;
  }
  for (const auto& context : active_stage->second) {
    if (!context || one_pass_calibration_contexts_.count(context.get()) == 0 || !context->pipeline.pipeline) {
      continue;
    }
    if (g_getenv("HM_TEST_INJECT_STITCHING_CALIBRATION_EOS")) {
      g_print("hmstitcher: posting calibration EOS before completion for lifecycle test\n");
      gst_element_post_message(context->pipeline.pipeline, gst_message_new_eos(GST_OBJECT(context->pipeline.pipeline)));
      return G_SOURCE_REMOVE;
    }
    g_print("hmstitcher: injecting calibration pipeline error for lifecycle test\n");
    GError* error = g_error_new_literal(
        g_quark_from_static_string("hstream-stitch-frame-lifecycle-test"), 1, "injected calibration pipeline failure");
    GstMessage* message = gst_message_new_error(
        GST_OBJECT(context->pipeline.pipeline), error, "injected calibration pipeline failure with same-stage peer");
    g_error_free(error);
    gst_element_post_message(context->pipeline.pipeline, message);
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_REMOVE;
}

gboolean PipelineApplication::recreate_pipeline_thread_func(gpointer arg) {
  AppCtx* app_ctx_ptr = reinterpret_cast<AppCtx*>(arg);
  const bool calibration_context = one_pass_calibration_contexts_.count(app_ctx_ptr) != 0;
  const bool calibration_restart = calibration_context && stitch_frame_rewound_contexts_.count(app_ctx_ptr) != 0;
  if (stitch_frame_restart_awaiting_playing_) {
    g_print("Deferring periodic pipeline recreation until stitch-frame playback restart completes\n");
    return TRUE;
  }
  if (calibration_context && !calibration_restart) {
    g_print("Deferring periodic pipeline recreation until stitching calibration completes\n");
    return TRUE;
  }
  if (runtime_seek_pending_ || runtime_seek_recreation_active_.load(std::memory_order_acquire)) {
    g_print("Deferring periodic pipeline recreation until the active playback seek completes\n");
    return TRUE;
  }
  begin_pipeline_recreation();
  bool topology_changed = false;
  gboolean recreated = FALSE;
  try {
    recreated = recreate_pipeline_impl(app_ctx_ptr, calibration_restart, false, 0, 0, &topology_changed);
  } catch (const std::exception& error) {
    g_printerr("Periodic pipeline reconstruction threw an exception: %s\n", error.what());
  } catch (...) {
    g_printerr("Periodic pipeline reconstruction threw an unknown exception\n");
  }
  end_pipeline_recreation(topology_changed);
  return recreated;
}

std::shared_ptr<hm::scoreboard::PausedLayoutFrame> PipelineApplication::current_layout_frame(long stage) const {
  const auto contexts = stage_app_contexts_.find(stage);
  if (contexts != stage_app_contexts_.end()) {
    for (const auto& context : contexts->second) {
      auto owner =
          hm::scoreboard::PausedLayoutFrame::From(context->pipeline.common_elements.hmplaycropper_bin.playcropper);
      if (!owner)
        owner = hm::scoreboard::PausedLayoutFrame::From(context->pipeline.hmstitcher_bin.elem_hmstitcher);
      if (owner)
        return owner;
    }
  }
  return {};
}

bool PipelineApplication::publish_paused_layout_frame(uint64_t generation, std::optional<ReceiverRequest> request) {
  using Capture = hm::scoreboard::PausedLayoutFrame;
  if (!Capture::Requested() || !process_pause_active_ || generation != process_pause_generation_)
    return false;
  std::shared_ptr<Capture> owner;
  std::optional<GstClockTime> presented;
  std::optional<Capture::ReceiverFrame> receiver;
  {
    std::lock_guard lock(pipeline_access_mu_);
    if (!pipeline_recreation_active_.load(std::memory_order_acquire)) {
      owner = current_layout_frame(current_stage_);
      if (web_preview_) {
        const auto frame =
            web_preview_->PausedProgramFrame(request ? std::optional(request->sequence) : std::nullopt);
        if (frame) {
          presented = frame->pair_pts;
          receiver = Capture::ReceiverFrame{frame->channel, frame->peer, frame->operation, frame->sequence};
        }
      } else if (!request && !ui_preview_window_ids_.empty()) {
        const auto& channel = preview_routes_.selected_channel();
        if (channel == "program" || channel == "stitched") {
          const auto route = ui_preview_channels_.find(channel);
          presented = route == ui_preview_channels_.end()
              ? GST_CLOCK_TIME_NONE
              : hm::gpu_preview::hold_presented_frame(route->second.sink, preview_routes_.operation_generation());
        }
      }
    }
  }
  if (request &&
      (!receiver || receiver->peer != request->peer || receiver->operation != request->operation ||
       receiver->sequence != request->sequence))
    return false;
  return Capture::Publish(
      owner,
      generation,
      presented,
      receiver,
      request ? Capture::Artifact::kReceiverRequest : Capture::Artifact::kInitial);
}

void PipelineApplication::announce_inspector_session_locked() {
  emit_pipeline_inspector_session(current_stage_, ++inspector_topology_generation_);
  if (hm::scoreboard::PausedLayoutFrame::Requested())
    hm::scoreboard::PausedLayoutFrame::Announce(current_layout_frame(current_stage_));
}

void PipelineApplication::publish_inspector_topology() {
  {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    announce_inspector_session_locked();
  }
  publish_web_preview_capability();
}

void PipelineApplication::begin_pipeline_recreation() {
  // Readers perform the inverse double-check while holding this mutex. Taking
  // it before publishing the fence waits out readers already inside; readers
  // that raced the first check then observe true and leave without touching
  // AppCtx. Do not hold the mutex through a GStreamer state transition because
  // state teardown waits for streaming callbacks to return.
  std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
  pipeline_recreation_active_.store(true, std::memory_order_release);
}

void PipelineApplication::end_pipeline_recreation(bool topology_changed) {
  {
    std::lock_guard<std::mutex> pipeline_lock(pipeline_access_mu_);
    pipeline_recreation_active_.store(false, std::memory_order_release);
    if (topology_changed)
      announce_inspector_session_locked();
  }
  if (topology_changed)
    publish_web_preview_capability();
}

gboolean PipelineApplication::recreate_pipeline_impl(
    AppCtx* app_ctx_ptr,
    bool calibration_restart,
    bool runtime_seek_restart,
    uint64_t runtime_seek_target_ns,
    uint64_t runtime_seek_generation,
    bool* topology_changed) {
  guint i;
  gboolean ret = TRUE;
  if (topology_changed) {
    *topology_changed = false;
  }
  if (runtime_seek_restart) {
    const guint delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS");
    if (delay_ms > 0) {
      g_usleep(static_cast<gulong>(delay_ms) * 1000);
    }
  }
  process_clock_paused_.erase(
      std::remove_if(
          process_clock_paused_.begin(),
          process_clock_paused_.end(),
          [app_ctx_ptr](const auto& paused) {
            const auto context = paused.lock();
            return !context || context.get() == app_ctx_ptr;
          }),
      process_clock_paused_.end());
  g_print("Destroy pipeline\n");
  std::optional<hm::ScopedStepTimer> restart_timer;
  if (calibration_restart)
    restart_timer.emplace("calibration", "restart-destroy");
  if (web_preview_) {
    retained_web_preview_selection_ = web_preview_->selection();
    web_preview_->Stop();
  }
  preview_routes_.forget_routes();
  ui_preview_channels_.clear();
  preview_overlay_producers_.clear();
  preview_overlay_probe_flags_.store(0, std::memory_order_release);
  // Keep this exact generation alive through NULL so a telemetry writer that
  // initialized during preroll can be identified after its final close.
  const bool retire_calibration_telemetry = calibration_restart && !hm::publication::EnvironmentManifest().empty();
  GstElement* retired_tracker = (retire_calibration_telemetry || runtime_seek_restart)
      ? app_ctx_ptr->pipeline.dsplaytracker_bin.elem_dsplaytracker
      : nullptr;
  std::string retained_camera_checkpoint;
  bool retained_camera_has_tracks = false;
  bool calibration_stopped = true;
  if (retired_tracker) {
    gst_object_ref(retired_tracker);
    if (runtime_seek_restart) {
      g_object_set_data(G_OBJECT(retired_tracker), hm::tracking::kCaptureCameraSeekState, GINT_TO_POINTER(1));
    } else {
      app_ctx_ptr->eos_received = TRUE;
      calibration_stopped = stop_pipeline_gracefully(app_ctx_ptr, 5 * GST_SECOND);
    }
  }
  // Hold the retiring identities until its worker stops. Its synchronous bus
  // receipt captures even a selection completed while teardown is draining.
  GstElement* retiring_cropper = app_ctx_ptr->pipeline.common_elements.hmplaycropper_bin.playcropper;
  if (retiring_cropper)
    gst_object_ref(retiring_cropper);
  gchar* retiring_epoch = nullptr;
  if (auto* stitcher = app_ctx_ptr->pipeline.hmstitcher_bin.elem_hmstitcher)
    g_object_get(stitcher, "stitched-output-epoch", &retiring_epoch, nullptr);
  if (calibration_restart || runtime_seek_restart) {
    destroy_pipeline_for_recreate(app_ctx_ptr);
  } else {
    destroy_pipeline(app_ctx_ptr);
  }
  web_preview_.reset();
  remember_scoreboard_selection(app_ctx_ptr, GST_OBJECT(retiring_cropper), retiring_epoch ? retiring_epoch : "");
  g_free(retiring_epoch);
  if (retiring_cropper)
    gst_object_unref(retiring_cropper);
  if (retired_tracker) {
    if (runtime_seek_restart) {
      const auto* handoff = static_cast<const hm::tracking::CameraSeekState*>(
          g_object_get_data(G_OBJECT(retired_tracker), hm::tracking::kCameraSeekState));
      if (!handoff || !handoff->status.ok()) {
        g_printerr(
            "Cannot retain seek camera state: %s\n",
            handoff ? handoff->status.ToString().c_str() : "tracker did not complete shutdown handoff");
        gst_object_unref(retired_tracker);
        return FALSE;
      }
      retained_camera_checkpoint = handoff->checkpoint;
      retained_camera_has_tracks = handoff->has_received_tracks;
    }
    gchar* telemetry_path = nullptr;
    if (retire_calibration_telemetry &&
        g_object_class_find_property(G_OBJECT_GET_CLASS(retired_tracker), "telemetry-output-path"))
      g_object_get(retired_tracker, "telemetry-output-path", &telemetry_path, nullptr);
    const std::string path = telemetry_path ? telemetry_path : "";
    g_free(telemetry_path);
    gst_object_unref(retired_tracker);
    if (!calibration_stopped)
      return FALSE;
    try {
      if (!path.empty())
        hm::publication::RetireOutput(path);
    } catch (const std::exception& error) {
      g_printerr("Cannot retire calibration telemetry: %s\n", error.what());
      return FALSE;
    }
  }
  {
    std::lock_guard<std::mutex> lock(playback_timing_mu_);
    observed_playback_by_instance_.erase(app_ctx_ptr->index);
  }
  if (topology_changed) {
    *topology_changed = true;
  }
  if (g_getenv("HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY")) {
    g_print("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=after-destroy\n");
    return FALSE;
  }
  if (runtime_seek_restart) {
    runtime_playback_offset_ns_.store(runtime_seek_target_ns, std::memory_order_release);
  }
  g_print("Recreate pipeline\n");
  if (calibration_restart) {
    restart_timer.reset();
    restart_timer.emplace("calibration", "restart-create");
  }
  if (!web_preview_run_id_.empty()) {
    const auto preview_status = prepare_web_preview(*static_cast<HmApp*>(app_ctx_ptr));
    if (!preview_status.ok()) {
      g_printerr("Cannot prepare replacement web preview: %s\n", preview_status.ToString().c_str());
      return FALSE;
    }
  }
  set_render_playback_realtime(
      ui_preview_realtime_,
      static_cast<HmApp*>(app_ctx_ptr)->configurator().stitching_calibration_required() &&
          stitch_frame_rewound_contexts_.count(app_ctx_ptr) == 0);
  if (!create_pipeline(
          app_ctx_ptr,
          nullptr,
          all_bbox_generated,
          perf_cb_static,
          overlay_graphics_static,
          observe_processed_output_static)) {
    NVGSTDS_ERR_MSG_V("Failed to create pipeline");
    return FALSE;
  }
  const auto rink_status = hm::ConfigureOutputRinkMap(
      *static_cast<HmApp*>(app_ctx_ptr),
      hm::Configurator::get_game_dir(game_id_ && *game_id_ ? *game_id_ : ""),
      rink_mask_preparation_ != RinkMaskPreparation::kNone);
  if (!rink_status.ok()) {
    g_printerr("Cannot configure output rink map: %s\n", rink_status.ToString().c_str());
    return FALSE;
  }
  if (runtime_seek_restart && !defer_uri_playlist_main_context_callbacks(&app_ctx_ptr->pipeline.multi_src_bin)) {
    NVGSTDS_ERR_MSG_V("Failed to defer replacement URI-playlist callbacks before preroll");
    return FALSE;
  }
  if (runtime_seek_restart && g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK")) {
    const gboolean queued = queue_uri_playlist_switch_callback_for_test(&app_ctx_ptr->pipeline.multi_src_bin, 0, 1);
    g_print(
        "HSTREAM_URI_PLAYLIST_CALLBACK status=%s action=replacement-switch source=0\n",
        queued ? "unsafe-queued" : "replacement-fenced");
    if (queued) {
      return FALSE;
    }
  }
  if (runtime_seek_restart && app_ctx_ptr->config.enable_perf_measurement) {
    // create_pipeline starts its timer by default. Keep the replacement timer
    // removed until the main context publishes the rebuilt AppCtx.
    pause_perf_measurement(&app_ctx_ptr->perf_struct);
    const guint post_create_delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_POST_CREATE_DELAY_MS");
    if (post_create_delay_ms > 0) {
      g_usleep(static_cast<gulong>(post_create_delay_ms) * 1000);
    }
  }
  auto* hm_app = static_cast<HmApp*>(app_ctx_ptr);
  const uint64_t initial_position_ns = initial_pipeline_position_ns(hm_app);
  const absl::Status position_status =
      hm_app->configurator().prepare_initial_pipeline_position(hm_app->pipeline, hm_app->config, initial_position_ns);
  if (!position_status.ok()) {
    NVGSTDS_ERR_MSG_V("Failed to restore initial pipeline position: %s", position_status.ToString().c_str());
    return FALSE;
  }
  // The graph that replaces a calibration's plays the run from its first pair. One a seek rebuilt stands
  // somewhere inside the run, and keeps the observer's stop.
  if (calibration_restart && !runtime_seek_restart)
    bound_playback_frames(hm_app);
  if ((app_ctx_ptr->pipeline.multi_src_bin.uri_playlist_initial_offsets_configured || runtime_seek_restart) &&
      !arm_uri_playlist_initial_seeks(&app_ctx_ptr->pipeline.multi_src_bin, runtime_seek_restart)) {
    NVGSTDS_ERR_MSG_V("Failed to arm replacement URI-playlist chapter seeks before preroll");
    return FALSE;
  }
  const auto paced_status = configure_paced_local_playback(*hm_app);
  if (!paced_status.ok()) {
    g_printerr("Cannot rebuild paced local presentation: %s\n", paced_status.ToString().c_str());
    return FALSE;
  }
  if (web_preview_ || !ui_preview_window_ids_.empty()) {
    const auto configured = configure_preview_overlay_producers(stage_app_contexts_.at(current_stage_));
    if (!configured.ok()) {
      g_printerr("Cannot rebuild preview overlay producers: %s\n", configured.ToString().c_str());
      return FALSE;
    }
  }
  if (!ui_preview_window_ids_.empty()) {
    const auto stage = stage_app_contexts_.find(current_stage_);
    if (stage == stage_app_contexts_.end()) {
      NVGSTDS_ERR_MSG_V("Could not find the current stage while rebuilding GPU preview branches");
      return FALSE;
    }
    const absl::Status preview_status = configure_source_preview_sinks(stage->second);
    if (!preview_status.ok()) {
      NVGSTDS_ERR_MSG_V("Failed to rebuild GPU preview branches: %s", preview_status.ToString().c_str());
      return FALSE;
    }
  }
  if (web_preview_) {
    const auto preview_status =
        web_preview_->Attach([this] { return apply_preview_overlay_state(preview_overlay_state_.selection(), true); });
    if (!preview_status.ok()) {
      g_printerr("Cannot attach replacement web preview: %s\n", preview_status.ToString().c_str());
      return FALSE;
    }
  }
  if (runtime_seek_restart && !retained_camera_checkpoint.empty()) {
    // The replacement tracker is lazy. Select a compatible recording against
    // the retained camera metadata now, then validate again against the actual
    // replacement geometry before its first frame can step or be presented.
    GstElement* replacement_tracker = hm_app->pipeline.dsplaytracker_bin.elem_dsplaytracker;
    if (!replacement_tracker) {
      g_printerr("Cannot restore seek camera state: replacement tracker is unavailable\n");
      return FALSE;
    }
    const auto current = hm::play_tracker::deserialize_snapshot(retained_camera_checkpoint);
    seed_runtime_playtracker(hm_app, initial_position_ns, [&](const std::string& recorded) {
      auto prepared = hm::tracking::PrepareCameraSeekState(recorded, current);
      if (!prepared.ok())
        return false;
      retained_camera_checkpoint = hm::play_tracker::serialize_snapshot(*prepared);
      retained_camera_has_tracks = true;
      return true;
    });
    auto handoff = std::make_unique<hm::tracking::CameraSeekState>();
    handoff->checkpoint = std::move(retained_camera_checkpoint);
    handoff->has_received_tracks = retained_camera_has_tracks;
    handoff->seek_generation = runtime_seek_generation;
    g_object_set_data_full(
        G_OBJECT(replacement_tracker), hm::tracking::kCameraSeekState, handoff.release(), [](gpointer value) {
          delete static_cast<hm::tracking::CameraSeekState*>(value);
        });
  }
  if (gst_element_set_state(app_ctx_ptr->pipeline.pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE) {
    NVGSTDS_ERR_MSG_V("Failed to set pipeline to PAUSED");
    return FALSE;
  }
  const absl::Status post_config_status =
      hm_app->configurator().post_config_pipeline(hm_app->pipeline, hm_app->config, initial_position_ns);
  if (!post_config_status.ok()) {
    NVGSTDS_ERR_MSG_V("Failed to restore post-configuration position: %s", post_config_status.ToString().c_str());
    return FALSE;
  }
  if (!reapply_runtime_properties()) {
    NVGSTDS_ERR_MSG_V("Failed to restore live runtime properties");
    return FALSE;
  }
  // After the per-element replay, so the newest whole-graph drawing selection
  // wins, and through the same resolver the command uses: a rebuilt graph may
  // not have every preview sink, which the replay above cannot tolerate.
  if (player_drawing_layers_)
    apply_player_drawing_layers(*player_drawing_layers_);
  for (i = 0; i < app_ctx_ptr->config.num_sink_sub_bins; i++) {
    GstElement* sink = app_ctx_ptr->pipeline.instance_bins[0].sink_bin.sub_bins[i].sink;
    if (!GST_IS_VIDEO_OVERLAY(sink) || manages_its_own_window(sink))
      continue;
    gst_video_overlay_set_window_handle(
        GST_VIDEO_OVERLAY(sink), (gulong)stage_windows_.at(current_stage_)[app_ctx_ptr->index]);
    gst_video_overlay_expose(GST_VIDEO_OVERLAY(sink));
  }
  if (calibration_restart && g_getenv("HM_TEST_SUPPRESS_STITCH_FRAME_RESTART_PLAYING")) {
    g_print("hmstitcher: suppressing replacement PLAYING transition for lifecycle test\n");
    return ret;
  }
  if (runtime_seek_restart) {
    // Publish the replacement and its seek acknowledgement state on the main
    // context before allowing the first post-preroll frame to run.
    return ret;
  }
  if (gst_element_set_state(app_ctx_ptr->pipeline.pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    g_print("\ncan't set pipeline to playing state.\n");
    return FALSE;
  }
  if (calibration_restart && g_getenv("HM_TEST_STITCH_FRAME_REPLACEMENT_EOS")) {
    g_print("hmstitcher: posting replacement EOS before restart finalization for lifecycle test\n");
    gst_element_post_message(
        app_ctx_ptr->pipeline.pipeline, gst_message_new_eos(GST_OBJECT(app_ctx_ptr->pipeline.pipeline)));
  }
  return ret;
}

void PipelineApplication::seed_runtime_playtracker(
    HmApp* app,
    uint64_t absolute_position_ns,
    const std::function<bool(const std::string&)>& apply_checkpoint) {
  GstElement* tracker = app->pipeline.dsplaytracker_bin.elem_dsplaytracker;
  if (!tracker || !game_id_ || !*game_id_)
    return;
  const auto started = std::chrono::steady_clock::now();
  const std::string game = *game_id_;
  try {
    std::vector<std::pair<uint64_t, fs::path>> candidates;
    for (const auto& entry : fs::directory_iterator(hm::Configurator::get_game_dir(game))) {
      if (!entry.is_regular_file())
        continue;
      const auto generation = hm::recording::TelemetryDatabaseGeneration(entry.path().filename().string());
      if (generation)
        candidates.emplace_back(*generation, entry.path());
    }
    std::sort(candidates.rbegin(), candidates.rend());
    for (const auto& [generation, path] : candidates) {
      try {
        hm::recording::Database db(path.string());
        db.Validate();
        hm::recording::Statement run(
            db.get(), "SELECT run_id FROM runs WHERE completed=1 AND game_id=? ORDER BY started_utc DESC LIMIT 1");
        run.Bind(1, game);
        if (!run.Next())
          continue;
        const std::string run_id = run.Text(0);
        hm::recording::Statement config(
            db.get(),
            "SELECT artifact_contents FROM config_events WHERE run_id=? AND kind='run-configuration' "
            "AND length(artifact_contents)<=16777216 ORDER BY event_id LIMIT 1");
        config.Bind(1, run_id);
        if (!config.Next())
          throw std::runtime_error("recording has no source timeline provenance");
        const YAML::Node recorded = YAML::Load(config.Text(0));
        const YAML::Node resolved = recorded["resolved"];
        const YAML::Node current = app->configurator().config();
        const std::string revision = resolved["rink"]["stitched_output_generation"].as<std::string>("");
        if (revision.empty() || revision != current["rink"]["stitched_output_generation"].as<std::string>("") ||
            YAML::Dump(resolved["game"]["videos"]) != YAML::Dump(current["game"]["videos"]) ||
            resolved["pipeline"]["hmstitcher"]["left-frame-offset-ns"].as<uint64_t>() !=
                app->config.hmsticher_config.left_frame_offset_ns ||
            resolved["pipeline"]["hmstitcher"]["right-frame-offset-ns"].as<uint64_t>() !=
                app->config.hmsticher_config.right_frame_offset_ns)
          throw std::runtime_error("recording cameras, synchronization or stitching geometry differ");
        uint64_t origin = 0;
        bool legacy_origin = false;
        if (recorded["launch"]["start-time-ns"]) {
          origin = recorded["launch"]["start-time-ns"].as<uint64_t>();
        } else {
          // Older UI captures retained their launch job and playback start,
          // but not the CLI's explicit timeline origin. Accept the best guess
          // only when both archived values agree. Never borrow today's start.
          const YAML::Node ui = recorded["game-at-launch"]["hstream_ui"];
          const std::string value = ui["playback_start_time"].as<std::string>("");
          const auto parsed = parse_time_option("recorded-start-time", value.c_str());
          bool matches = false;
          for (const auto& arg : ui["job"]["arguments"]) {
            matches = matches || arg.as<std::string>() == "--start-time=" + value;
          }
          if (!parsed.ok() || !matches)
            throw std::runtime_error("recording has no unambiguous playback origin");
          origin = *parsed;
          legacy_origin = true;
        }
        if (absolute_position_ns < origin)
          throw std::runtime_error("seek precedes recording");
        hm::playtracker_replay::PrepareOptions options;
        options.manifest_path = path.string();
        options.run_id = run_id;
        options.start_seconds = double(absolute_position_ns - origin) / GST_SECOND;
        options.duration_seconds = 0.1;
        const auto replay = hm::playtracker_replay::ReplaySession::Prepare(options);
        if (!replay.ok())
          throw std::runtime_error(replay.status().ToString());
        const std::string checkpoint = (*replay)->starting_checkpoint();
        bool applied = false;
        if (apply_checkpoint) {
          applied = apply_checkpoint(checkpoint);
        } else {
          GstEvent* event = gst_event_new_custom(
              GST_EVENT_CUSTOM_DOWNSTREAM,
              gst_structure_new("hstream-playtracker-seed", "checkpoint", G_TYPE_STRING, checkpoint.c_str(), nullptr));
          applied = gst_element_send_event(tracker, event);
        }
        if (!applied)
          throw std::runtime_error("play tracker rejected incompatible recorded state");
        g_print(
            "HSTREAM_SEEK_TRACKER source=recording database=%s origin=%s elapsed_ms=%lld\n",
            path.c_str(),
            legacy_origin ? "archived-ui-best-guess" : "recorded",
            static_cast<long long>(
                std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started)
                    .count()));
        return;
      } catch (const std::exception& error) {
        g_print("HSTREAM_SEEK_TRACKER skipped=%s reason=%s\n", path.c_str(), error.what());
      }
    }
  } catch (const std::exception& error) {
    g_print("HSTREAM_SEEK_TRACKER reason=%s\n", error.what());
  }
  g_print("HSTREAM_SEEK_TRACKER source=last-position\n");
}

// Replace only the file readers, decoders and exact-pair mux. Downstream
// elements remain PAUSED, retaining the stitch maps, TensorRT engine, pools and
// camera policy. This uses the same chapter/keyframe positioning as startup.
gboolean PipelineApplication::seek_runtime_sources(AppCtx* app_ctx, uint64_t target_ns) {
  auto* app = static_cast<HmApp*>(app_ctx);
  auto& sources = app->pipeline.multi_src_bin;
  struct Link {
    std::string name;
    GstPad* peer;
    int audio_source{-1};
  };
  std::vector<Link> links;
  auto cleanup = absl::MakeCleanup([&] {
    for (const auto& link : links)
      gst_object_unref(link.peer);
  });
  GstIterator* iterator = gst_element_iterate_src_pads(sources.bin);
  GValue item = G_VALUE_INIT;
  while (gst_iterator_next(iterator, &item) == GST_ITERATOR_OK) {
    auto* pad = GST_PAD(g_value_get_object(&item));
    // These exact bridges belong to the browser target, not the retained
    // processing/audio graph. Retire them after stopping the old sources.
    if (web_preview_ && web_preview_->OwnsSourceBridge(pad)) {
      g_value_reset(&item);
      continue;
    }
    GstPad* peer = gst_pad_get_peer(pad);
    if (peer) {
      int audio_source = -1;
      GstPad* target = GST_PAD(gst_object_ref(pad));
      while (GST_IS_GHOST_PAD(target)) {
        GstPad* next = gst_ghost_pad_get_target(GST_GHOST_PAD(target));
        gst_object_unref(target);
        target = next;
        if (!target)
          break;
      }
      if (target) {
        for (guint i = 0; i < sources.num_bins; ++i) {
          if (GST_OBJECT_PARENT(target) == GST_OBJECT(sources.sub_bins[i].uri_audio_tee))
            audio_source = static_cast<int>(i);
        }
        gst_object_unref(target);
      }
      links.push_back({GST_PAD_NAME(pad), peer, audio_source});
    }
    g_value_reset(&item);
  }
  g_value_unset(&item);
  gst_iterator_free(iterator);
  if (links.empty())
    return FALSE;
  for (const auto& link : links) {
    if (link.name != "src" && link.audio_source < 0)
      return FALSE;
  }

  const auto started = std::chrono::steady_clock::now();
  const guint delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS");
  if (delay_ms > 0)
    g_usleep(static_cast<gulong>(delay_ms) * 1000);
  g_print("HSTREAM_SEEK_PHASE phase=sources-stop\n");
  if (auto paced = hm::gst::PacedPlayback::Find(app->pipeline.pipeline))
    paced->Cancel();
  // Flush downstream before joining decoders: queued GPU work and sink clock
  // waits must release the old surfaces before the source pool can retire.
  for (const auto& link : links)
    gst_pad_send_event(link.peer, gst_event_new_flush_start());
  cancel_uri_playlist_frame_barrier(&sources);
  if (!stop_sources_for_seek(app))
    return FALSE;
  if (web_preview_) {
    const auto status = web_preview_->DetachSeekSources();
    if (!status.ok()) {
      g_printerr("Browser source retirement failed: %s\n", status.ToString().c_str());
      return FALSE;
    }
  }
  // A flushed ALSA ring buffer can retain its old hardware sample cursor while
  // the new stream starts at zero. Its clock then stays stopped until enough
  // audio arrives to refill that old cursor, while exact-pair audio gating is
  // waiting for video paced by the same clock. Reset only the lightweight
  // audio branches to READY so their ring buffers start a fresh sample epoch.
  for (auto& instance : app->pipeline.instance_bins) {
    if (instance.hmaudio_bin.bin &&
        (gst_element_set_state(instance.hmaudio_bin.bin, GST_STATE_READY) == GST_STATE_CHANGE_FAILURE ||
         !gst_element_sync_state_with_parent(instance.hmaudio_bin.bin)))
      return FALSE;
  }
  for (const auto& link : links) {
    GstPad* pad = gst_element_get_static_pad(sources.bin, link.name.c_str());
    if (pad) {
      gst_pad_unlink(pad, link.peer);
      gst_object_unref(pad);
    }
  }
  for (auto it = ui_preview_channels_.begin(); it != ui_preview_channels_.end();) {
    if (it->first.rfind("source", 0) == 0) {
      preview_routes_.forget_route(it->first);
      it = ui_preview_channels_.erase(it);
    } else
      ++it;
  }
  if (!gst_bin_remove(GST_BIN(app->pipeline.pipeline), sources.bin))
    return FALSE;
  release_uri_playlist_generation_state(&sources);
  sources = {};
  // The bus watch is detached while the worker owns the graph. A retiring
  // source can reach EOS before it stops; its queued messages must not stop
  // the replacement epoch. Full reconstruction discarded this bus implicitly.
  GstBus* bus = gst_element_get_bus(app->pipeline.pipeline);
  gst_bus_set_flushing(bus, TRUE);
  gst_bus_set_flushing(bus, FALSE);
  gst_object_unref(bus);
  if (g_getenv("HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY")) {
    g_print("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=after-destroy\n");
    return FALSE;
  }
  runtime_playback_offset_ns_.store(target_ns, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(playback_timing_mu_);
    observed_playback_by_instance_.erase(app->index);
  }
  g_print("HSTREAM_SEEK_PHASE phase=sources-create\n");
  if (!create_multi_source_bin(app->config.num_source_sub_bins, app->config.multi_source_config, &sources) ||
      !gst_bin_add(GST_BIN(app->pipeline.pipeline), sources.bin))
    return FALSE;
  if (g_getenv("HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE")) {
    g_print("HSTREAM_PIPELINE_RECREATE status=injected-failure phase=during-create\n");
    return FALSE;
  }
  if (app->config.streammux_config.is_parsed &&
      !set_streammux_properties(&app->config.streammux_config, sources.streammux))
    return FALSE;
  if (!defer_uri_playlist_main_context_callbacks(&sources))
    return FALSE;
  if (g_getenv("HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK")) {
    const gboolean queued = queue_uri_playlist_switch_callback_for_test(&sources, 0, 1);
    g_print(
        "HSTREAM_URI_PLAYLIST_CALLBACK status=%s action=replacement-switch source=0\n",
        queued ? "unsafe-queued" : "replacement-fenced");
    if (queued)
      return FALSE;
  }
  const guint post_create_delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_POST_CREATE_DELAY_MS");
  if (post_create_delay_ms > 0)
    g_usleep(static_cast<gulong>(post_create_delay_ms) * 1000);
  for (const auto& link : links) {
    if (link.audio_source >= 0) {
      auto& source = sources.sub_bins[link.audio_source];
      GstPad* tee_pad = gst_element_request_pad_simple(source.uri_audio_tee, "src_%u");
      if (!tee_pad)
        return FALSE;
      const std::string name = "uri_audio_src_" + std::to_string(source.uri_audio_link_count++);
      GstPad* sub_pad = gst_ghost_pad_new(name.c_str(), tee_pad);
      gst_object_unref(tee_pad);
      if (!sub_pad || !gst_element_add_pad(source.bin, sub_pad))
        return FALSE;
      GstPad* outer_pad = gst_ghost_pad_new(link.name.c_str(), sub_pad);
      if (!outer_pad || !gst_element_add_pad(sources.bin, outer_pad))
        return FALSE;
    }
    GstPad* pad = gst_element_get_static_pad(sources.bin, link.name.c_str());
    const bool linked = pad && gst_pad_link(pad, link.peer) == GST_PAD_LINK_OK;
    if (pad)
      gst_object_unref(pad);
    if (!linked) {
      g_printerr("Source seek could not restore link %s\n", link.name.c_str());
      return FALSE;
    }
    GstEvent* flush = gst_event_new_flush_stop(TRUE);
    gst_structure_set(
        gst_event_writable_structure(flush), "hstream-preserve-playtracker", G_TYPE_BOOLEAN, TRUE, nullptr);
    if (!gst_pad_send_event(link.peer, flush)) {
      g_printerr("Source seek flush was rejected by link %s\n", link.name.c_str());
      return FALSE;
    }
  }
  // FLUSH_START rejects non-flush events on the retained cropper. Install
  // the replacement scoreboard clock after all links have received FLUSH_STOP,
  // while the replacement sources are still NULL and cannot emit a frame.
  const auto positioned = app->configurator().prepare_initial_pipeline_position(
      app->pipeline, app->config, initial_pipeline_position_ns(app));
  if (!positioned.ok()) {
    g_printerr("Source seek positioning failed: %s\n", positioned.ToString().c_str());
    return FALSE;
  }
  if (!arm_uri_playlist_initial_seeks(&sources, /*hold_for_publication=*/true)) {
    g_printerr("Could not arm the replacement playlist chapter seeks\n");
    return FALSE;
  }
  if (app->config.primary_gie_config.enable && app->config.primary_gie_config.plugin_type == NV_DS_GIE_PLUGIN_INFER &&
      !hm::ArmAsyncInferenceSeekRecovery(app->pipeline.common_elements.primary_gie_bin.primary_gie))
    return FALSE;
  // FLUSH_STOP does not discard NvDCF's native object histories. Explicitly
  // retire the old streams before the replacement mux starts publishing frames;
  // this works independently of the optional tracking-id-reset-mode setting.
  if (GstElement* tracker = app->pipeline.common_elements.tracker_bin.tracker) {
    for (guint i = 0; i < sources.num_bins; ++i) {
      if (!gst_element_send_event(tracker, gst_nvevent_new_pad_deleted(i)) ||
          !gst_element_send_event(tracker, gst_nvevent_new_pad_added(i)))
        return FALSE;
    }
  }
  seed_runtime_playtracker(app, initial_pipeline_position_ns(app));
  const auto preview_status = configure_source_preview_sinks(stage_app_contexts_.at(current_stage_), true);
  if (!preview_status.ok()) {
    g_printerr("Source preview seek failed: %s\n", preview_status.ToString().c_str());
    return FALSE;
  }
  if (web_preview_) {
    const auto status = web_preview_->AttachSeekSources(
        {web_preview_run_id_, static_cast<int>(current_stage_), inspector_topology_generation_ + 1});
    if (!status.ok()) {
      g_printerr("Browser source attachment failed: %s\n", status.ToString().c_str());
      return FALSE;
    }
  }
  // The replacement source PTS starts at zero. Resume the retained audio and
  // display sinks against that new clock origin as well.
  gst_element_set_start_time(app->pipeline.pipeline, 0);
  if (!gst_element_sync_state_with_parent(sources.bin))
    return FALSE;
  g_print(
      "HSTREAM_SEEK_PHASE phase=sources-ready elapsed_ms=%lld\n",
      static_cast<long long>(
          std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started).count()));
  return TRUE;
}

void PipelineApplication::runtime_seek_recreation_worker(AppCtx* app_ctx, uint64_t target_ns, uint64_t generation) {
  if (g_getenv("HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS")) {
    g_print("HSTREAM_SEEK_RECREATION status=started generation=%" G_GUINT64_FORMAT "\n", generation);
    std::fflush(stdout);
  }
  gboolean success = FALSE;
  bool topology_changed = false;
  try {
    bool source_linked_audio = true;
    for (const auto& audio : app_ctx->config.hmaudio_config)
      source_linked_audio = source_linked_audio && (!audio.enable || audio.src == SRC_SOURCE_BIN);
    if ((web_preview_run_id_.empty() || (web_preview_ && web_preview_->source_seek_pending())) &&
        source_render_window_ids_.empty() && !app_ctx->config.use_nvmultiurisrcbin &&
        source_linked_audio) {
      topology_changed = true;
      success = seek_runtime_sources(app_ctx, target_ns);
    } else {
      success = recreate_pipeline_impl(app_ctx, false, true, target_ns, generation, &topology_changed);
    }
  } catch (const std::exception& error) {
    g_printerr("Runtime seek reconstruction threw an exception: %s\n", error.what());
  } catch (...) {
    g_printerr("Runtime seek reconstruction threw an unknown exception\n");
  }
  if (success && target_ns == 0) {
    const guint delay_ms = test_delay_ms("HM_TEST_RUNTIME_SEEK_REWIND_PUBLICATION_DELAY_MS");
    if (delay_ms > 0)
      g_usleep(static_cast<gulong>(delay_ms) * 1000);
  }
  RuntimeSeekRecreationResult result{
      .application = this,
      .app_ctx = app_ctx,
      .generation = generation,
      .success = success,
      .topology_changed = topology_changed,
  };
  {
    std::lock_guard<std::mutex> lock(runtime_seek_recreation_result_mu_);
    runtime_seek_recreation_result_ = std::move(result);
  }
  GMainContext* context = main_loop_ ? g_main_loop_get_context(main_loop_) : g_main_context_default();
  g_main_context_wakeup(context);
}

bool PipelineApplication::dispatch_runtime_seek_recreation_completion() {
  std::optional<RuntimeSeekRecreationResult> result;
  {
    std::lock_guard<std::mutex> lock(runtime_seek_recreation_result_mu_);
    if (!runtime_seek_recreation_result_) {
      return false;
    }
    result = std::move(runtime_seek_recreation_result_);
    runtime_seek_recreation_result_.reset();
  }
  complete_runtime_seek_recreation(std::move(*result));
  return true;
}

gboolean PipelineApplication::complete_runtime_seek_recreation(RuntimeSeekRecreationResult result) {
  if (runtime_seek_recreation_thread_.joinable()) {
    runtime_seek_recreation_thread_.join();
  }
  result.app_ctx->defer_bus_watch = FALSE;

  // Signaling owns main-context sources. The worker only reattaches stopped
  // graph routes; renew its observer here before the new topology is exposed.
  if (result.success && !runtime_seek_shutdown_requested_ && web_preview_) {
    const auto status = web_preview_->ResumeSourceSeek();
    if (!status.ok()) {
      g_printerr("Browser seek signaling failed: %s\n", status.ToString().c_str());
      result.success = false;
    }
  }

  const bool recreation_timed_out = runtime_seek_recreation_timed_out_;
  const bool shutdown_requested = runtime_seek_shutdown_requested_;
  runtime_seek_recreation_timed_out_ = false;
  runtime_seek_shutdown_requested_ = false;
  if (shutdown_requested) {
    // Runtime seeking is restricted to local rendering, so this replacement
    // has no muxed or network output to finalize. Discard it directly instead
    // of asking a PAUSED pipeline to deliver EOS and waiting five seconds.
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    runtime_seek_recovery_frame_generation_.store(0, std::memory_order_release);
    suspend_uri_playlist_main_context_callbacks(&result.app_ctx->pipeline.multi_src_bin);
    cancel_uri_playlist_frame_barrier(&result.app_ctx->pipeline.multi_src_bin);
    result.app_ctx->eos_received = TRUE;
    const bool stopped = !result.app_ctx->pipeline.pipeline ||
        gst_element_set_state(result.app_ctx->pipeline.pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE;
    if (runtime_seek_pending_ && runtime_seek_pending_->app_ctx == result.app_ctx &&
        runtime_seek_pending_->generation == result.generation) {
      finish_runtime_seek("failed", "pipeline-stopped");
    }
    if (!stopped) {
      result.app_ctx->return_value = -1;
      g_printerr("Interrupted local-render replacement could not be stopped\n");
    }
    result.app_ctx->quit = TRUE;
    quit_ = TRUE;
    end_pipeline_recreation(result.topology_changed);
    runtime_seek_recreation_active_.store(false, std::memory_order_release);
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
    return G_SOURCE_REMOVE;
  }

  if (!result.success || !attach_pipeline_bus_watch(result.app_ctx)) {
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    runtime_seek_recovery_frame_generation_.store(0, std::memory_order_release);
    cancel_uri_playlist_frame_barrier(&result.app_ctx->pipeline.multi_src_bin);
    if (runtime_seek_pending_ && runtime_seek_pending_->app_ctx == result.app_ctx &&
        runtime_seek_pending_->generation == result.generation) {
      finish_runtime_seek("failed", result.success ? "pipeline-bus-unavailable" : "pipeline-recreate-failed");
    }
    result.app_ctx->return_value = -1;
    result.app_ctx->quit = TRUE;
    quit_ = TRUE;
    end_pipeline_recreation(result.topology_changed);
    runtime_seek_recreation_active_.store(false, std::memory_order_release);
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
    return G_SOURCE_REMOVE;
  }

  // Every successful replacement begins a new media epoch, even if the public
  // request already timed out while the worker was reconstructing it.
  reset_playback_timing_state(current_stage_);
  if (runtime_seek_pending_ && runtime_seek_pending_->app_ctx == result.app_ctx &&
      runtime_seek_pending_->generation == result.generation) {
    RuntimeSeekPending& pending = *runtime_seek_pending_;
    pending.pipeline = GST_ELEMENT(gst_object_ref(result.app_ctx->pipeline.pipeline));
    pending.phase = RuntimeSeekPhase::kWaitingForFrame;
    pending.deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(runtime_seek_transition_timeout_ms());
    runtime_seek_frame_generation_.store(pending.generation, std::memory_order_release);
    g_print("HSTREAM_SEEK_RECREATION status=published generation=%" G_GUINT64_FORMAT "\n", pending.generation);
    std::fflush(stdout);
  } else {
    // A reconstruction deadline or user stop may have completed the public
    // transaction while the worker was still returning the AppCtx to a valid
    // generation. Do not let a late frame acknowledge that closed request.
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
  }

  // The worker created and prerolled this generation with callback scheduling
  // disabled. Publication above establishes the main-context ownership and
  // acknowledgement state that playlist actions are allowed to observe.
  resume_uri_playlist_main_context_callbacks(&result.app_ctx->pipeline.multi_src_bin);
  if (recreation_timed_out) {
    // The public request already failed, but the UI must remain fenced until
    // actual replacement media reaches the application after PLAYING.
    runtime_seek_recovery_frame_generation_.store(result.generation, std::memory_order_release);
  }
  const GstStateChangeReturn play_result = gst_element_set_state(result.app_ctx->pipeline.pipeline, GST_STATE_PLAYING);
  if (play_result == GST_STATE_CHANGE_FAILURE) {
    runtime_seek_frame_generation_.store(0, std::memory_order_release);
    runtime_seek_recovery_frame_generation_.store(0, std::memory_order_release);
    if (runtime_seek_pending_) {
      finish_runtime_seek("failed", "pipeline-play-failed");
    }
    cancel_uri_playlist_frame_barrier(&result.app_ctx->pipeline.multi_src_bin);
    result.app_ctx->return_value = -1;
    result.app_ctx->quit = TRUE;
    quit_ = TRUE;
    if (main_loop_) {
      g_main_loop_quit(main_loop_);
    }
  } else {
    if (result.app_ctx->config.enable_perf_measurement) {
      resume_perf_measurement(&result.app_ctx->perf_struct);
    }
  }
  end_pipeline_recreation(result.topology_changed);
  runtime_seek_recreation_active_.store(false, std::memory_order_release);
  return G_SOURCE_REMOVE;
}

//------------------------------------------------------------------------------
// Main function.
//------------------------------------------------------------------------------
#ifndef HSTREAM_PIPELINE_APPLICATION_LIBRARY
int main(int argc, char* argv[]) {
  if (argc == 2 && std::string(argv[1]) == "--benchmark-backend") {
    std::cout << "nvidia\n";
    return 0;
  }
  if (argc == 2 && std::string(argv[1]) == "--program-batch-capabilities") {
    std::cout << "program-headless-v1" << std::endl;
    return 0;
  }
  const auto child_proof = hm::game_operation::EnableIsolatedChildProof();
  if (!child_proof.ok()) {
    g_printerr("hstream-cli cannot establish descendant cleanup proof: %s\n", child_proof.ToString().c_str());
    return 78;
  }
#if defined(__linux__)
  if (const char* expected_parent_text = std::getenv("HSTREAM_UI_PARENT_PID")) {
    guint64 expected_parent = 0;
    if (!parse_uint64_strict(expected_parent_text, &expected_parent) || expected_parent == 0 ||
        expected_parent > static_cast<guint64>(G_MAXINT) || prctl(PR_SET_PDEATHSIG, SIGTERM) != 0 ||
        getppid() != static_cast<pid_t>(expected_parent)) {
      g_printerr("hstream-cli refused a stale or invalid HSTREAM_UI_PARENT_PID\n");
      return 78;
    }
  }
#endif
  const std::string runtime_pid = std::to_string(static_cast<unsigned long>(::getpid()));
  const char* prepared_pid = std::getenv("HSTREAM_RUNTIME_ENV_PID");
  const auto runtime_status = prepared_pid && runtime_pid == prepared_pid
      ? absl::OkStatus()
      : configure_pipeline_runtime_environment(argc > 0 ? argv[0] : nullptr);
  if (!runtime_status.ok()) {
    g_printerr("hstream-cli runtime setup failed: %s\n", runtime_status.ToString().c_str());
    return 78;
  }
  if (!std::getenv("HSTREAM_RUNTIME_ENV_READY")) {
    setenv("HSTREAM_RUNTIME_ENV_PID", runtime_pid.c_str(), 1);
    setenv("HSTREAM_RUNTIME_ENV_READY", "1", 1);
    if (argc > 0 && argv[0]) {
      if (std::strchr(argv[0], '/')) {
        execv(argv[0], argv);
      } else {
        execvp(argv[0], argv);
      }
      std::perror("hstream-cli re-exec failed");
    }
  }
  // Reject malformed explicit evidence plans before diagnostics, GPU discovery
  // or any pipeline/runtime initialization. An omitted plan remains inert.
  try {
    (void)hm::preview::ProcessCapturePlan();
  } catch (const std::exception& error) {
    g_printerr("hstream-cli invalid preview capture plan: %s\n", error.what());
    return 78;
  }
  hm::diagnostics::Initialize("hstream-cli", argc ? argv[0] : nullptr);
  g_set_print_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stdout", message ? message : "");
    hm::WriteRuntimeConsole(message);
  });
  g_set_printerr_handler(+[](const gchar* message) {
    hm::diagnostics::Log("stderr", message ? message : "");
    if (message) {
      std::fputs(message, stderr);
      std::fflush(stderr);
    }
  });
  g_log_set_default_handler(
      +[](const gchar* domain, GLogLevelFlags level, const gchar* message, gpointer data) {
        const char* category = (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL))
            ? "glib-error"
            : ((level & G_LOG_LEVEL_WARNING) ? "glib-warning" : (domain ? domain : "glib"));
        hm::diagnostics::Log(category, message ? message : "");
        if (level & (G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL | G_LOG_FLAG_FATAL))
          hm::diagnostics::Breadcrumb(category, message ? message : "");
        g_log_default_handler(domain, level, message, data);
      },
      nullptr);
  if (!hm::diagnostics::Directory().empty())
    g_printerr("HStream diagnostics: %s\n", hm::diagnostics::Directory().c_str());
  const auto finish = [](int code) {
    hm::diagnostics::Finish(code);
    return code;
  };
  if (argc >= 2 && std::string(argv[1]) == "--benchmark-decode") {
    const int code = hm::benchmark::Decode(argc, argv);
    hm::diagnostics::Finish(code);
    return code;
  }
  // Must precede GStreamer sinks or any other Xlib user in this process.
  if (argc == 2 && std::string(argv[1]) == "--tensorrt-runtime-info") {
    // Resolve through DeepStream's dependency handle, not the system's
    // unversioned libnvinfer.so (which may select a different installed major).
    void* library = dlopen("libnvds_infer.so", RTLD_NOW | RTLD_LOCAL);
    auto version = library ? reinterpret_cast<int (*)()>(dlsym(library, "getInferLibVersion")) : nullptr;
    cudaDeviceProp device{};
    if (!version || cudaGetDeviceProperties(&device, 0) != cudaSuccess) {
      std::cerr << "Cannot inspect DeepStream TensorRT runtime and GPU 0\n";
      if (library)
        dlclose(library);
      return finish(1);
    }
    Dl_info location{};
    if (dladdr(reinterpret_cast<void*>(version), &location) && location.dli_fname)
      std::cerr << "DeepStream TensorRT library: " << location.dli_fname << '\n';
    std::cout << "HSTREAM_TENSORRT_RUNTIME version=" << version() << " gpu_uuid=";
    const char* hex = "0123456789abcdef";
    for (unsigned char byte : device.uuid.bytes)
      std::cout << hex[byte >> 4] << hex[byte & 15];
    std::cout << " gpu_name=" << hm::inference::SanitizeGpuName(device.name) << '\n';
    dlclose(library);
    return finish(0);
  }
  if (argc == 3 && std::string(argv[1]) == "--resolve-engine-path") {
    auto gpu = hm::inference::TensorRtGpuName(0);
    if (!gpu.ok()) {
      std::cerr << gpu.status() << '\n';
      return finish(gpu.status().raw_code());
    }
    std::cout << hm::inference::ResolveGpuEnginePath(argv[2], *gpu) << '\n';
    return finish(0);
  }
  if (argc == 3 && std::string(argv[1]) == "--int8-sample-verify") {
    const auto status = hm::pipeline::Int8FrameSampler::Verify(argv[2]);
    if (!status.ok())
      std::cerr << status << '\n';
    return finish(status.ok() ? 0 : status.raw_code());
  }
  hm::diagnostics::Breadcrumb("pipeline", "initializing runtime");
  // exec, dynamic linking and the re-exec above, measured here and printed
  // with the record of the stage this opens. The short modes that return
  // before this print what their callers parse, and report nothing.
  startup_stages().BeginAfterProcess("runtime-init", hm::TimeSinceProcessStart());
  hm::gpu_preview::initialize_process();
  PipelineApplication app;
  absl::Status status = app.run(argc, argv);
  disable_perf_measurement();
  status = app.finish_scoreboard_timeline(status);
  try {
    hm::publication::CompletePipeline(status.ok() && !app.was_interrupted(), app.publication_start_ms());
  } catch (const std::exception& error) {
    status = absl::InternalError(error.what());
  }
  if (!status.ok()) {
    hm::diagnostics::Log("pipeline-error", status.ToString());
    std::cerr << status << std::endl;
    return finish(status.raw_code());
  }
  return finish(0);
}
#endif
