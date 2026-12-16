#include "hstream/src/libs/program/AmdStitchedPlayback.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>

#include "hstream/src/libs/common/StatusMacros.h"
#include "hstream/src/libs/program/PreviewOverlayConfig.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"

namespace hm::program {
namespace {
// The NVIDIA calibration graph disables the Program cropper. --show-scaled
// therefore scales the streammux box and fits the stitched aspect into it.
absl::StatusOr<std::pair<unsigned, unsigned>> ScaledWindow(
    const gpu::VaStereoVideo& reader,
    unsigned width,
    unsigned height,
    double scale) {
  const auto& left = reader.video_info(0);
  const auto& right = reader.video_info(1);
  const auto& box =
      uint64_t(left.displayWidth()) * left.displayHeight() >= uint64_t(right.displayWidth()) * right.displayHeight()
      ? left
      : right;
  const unsigned box_width = box.displayWidth(), box_height = box.displayHeight();
  if (!std::isfinite(scale) || scale <= 0 || !box_width || !box_height ||
      scale * std::max(box_width, box_height) > std::numeric_limits<int>::max())
    return absl::InvalidArgumentError("Invalid --show-scaled render dimensions");
  const auto even = [](double dimension) -> uint64_t {
    return static_cast<uint64_t>(std::max(2LL, std::llround(dimension))) & ~uint64_t{1};
  };
  const unsigned w = even(scale * box_width), h = even(scale * box_height);
  if (width == box_width && height == box_height)
    return std::make_pair(w, h);
  const auto fit_height = even(double(w) * height / width);
  if (fit_height <= h)
    return std::make_pair(w, static_cast<unsigned>(fit_height));
  return std::make_pair(static_cast<unsigned>(even(double(h) * width / height)), h);
}
} // namespace

absl::StatusOr<StreamingProgramResult> RunAmdStitchedPlayback(const AmdStitchedPlaybackRequest& r) {
  try {
    const auto& launch = r.launch;
    const auto& cfg = launch.configuration.values;
    const bool render = r.render && (!r.scale || *r.scale != 0);
    if ((!r.windows.empty() && !r.windows.count("stitched")) || (r.scale && (!std::isfinite(*r.scale) || *r.scale < 0)))
      return absl::InvalidArgumentError("Invalid stitched playback window or scale");

    ProgramOutputConfig output;
    HM_ASSIGN_OR_RETURN(output, ResolveProgramOutputConfig(launch.configuration));
    std::optional<StreamingPreview> preview;
    std::vector<StreamingOutput> outputs;
    if (render) {
      auto size = stitching::stitching_canvas_size(launch.game.string(), r.calibration.max_output_width);
      if (!size.ok())
        return size.status();
      const auto& amd = launch.amd;
      auto limits = hm::preview::ReadDesktopResolution(cfg, r.low_memory);
      if (!limits.ok())
        return limits.status();
      auto preview_size = r.windows.empty() && r.scale
          ? ScaledWindow(r.reader, size->width, size->height, *r.scale)
          : hm::preview::NativePreviewSize(*limits, size->width, size->height, amd.output_pool_frames);
      if (!preview_size.ok())
        return preview_size.status();
      g_print("HSTREAM_AMD_STITCHED_PREVIEW width=%u height=%u\n", preview_size->first, preview_size->second);
      const auto muted = g_getenv("HSTREAM_RENDER_AUDIO_MUTED");
      preview = StreamingPreview{
          r.gl_context ? 0 : (r.windows.empty() ? r.window : r.windows.at("stitched")),
          r.gl_context,
          r.realtime || output.realtime,
          muted && g_str_equal(muted, "1"),
          {},
          r.active,
          {}};
      preview->resolution = *limits;
      const auto reference = hm::preview::ReadPreviewReferenceGeometry(cfg);
      if (!reference.ok())
        return reference.status();
      preview->overlay_reference = std::make_pair(reference->program_width, reference->program_height);
      outputs.push_back(
          {"RENDER", VaProgramSinkKind::kPreview, int(preview_size->first), int(preview_size->second), 0, 0, -1, {}});
      for (const auto& [channel, window] : r.windows)
        preview->channels.insert(channel);
      for (int camera = 0; camera < 2; ++camera) {
        const auto name = "source" + std::to_string(camera);
        const auto window = r.windows.find(name);
        if (window == r.windows.end())
          continue;
        const auto& info = r.reader.video_info(camera);
        auto fit =
            hm::preview::NativePreviewSize(*limits, info.displayWidth(), info.displayHeight(), amd.output_pool_frames);
        if (!fit.ok())
          return fit.status();
        preview->camera_windows[camera] = r.gl_context ? 0 : window->second;
        outputs.push_back(
            {name, VaProgramSinkKind::kPreview, int(fit->first), int(fit->second), 0, 0, -1, {}, false, camera});
      }
    } else {
      outputs.push_back({"FAKE", VaProgramSinkKind::kDiscard, 0, 0, 0, 0, -1, {}});
    }
    std::array<double, 2> trims;
    for (size_t camera = 0; camera < 2; ++camera) {
      const auto& info = r.reader.video_info(camera);
      trims[camera] = launch.frame_offsets[camera] * info.fps_d / info.fps_n;
    }
    std::optional<ProgramAudioConfig> audio;
    GstClockTime audio_offset = 0;
    if (render) {
      HM_ASSIGN_OR_RETURN(audio, ResolveProgramAudioConfig(launch.configuration, trims));
      if (audio) {
        const long double ns = static_cast<long double>(launch.frame_offsets[audio->camera]) * GST_SECOND *
            r.reader.video_info(audio->camera).fps_d / r.reader.video_info(audio->camera).fps_n;
        if (!(ns >= 0 && ns < INT64_MAX / 2))
          return absl::InvalidArgumentError("Invalid audio camera synchronization");
        audio_offset = std::llround(ns);
      }
    }
    pipeline_internal::PreviewOverlaySelection layers;
    if (render) {
      HM_ASSIGN_OR_RETURN(layers, pipeline_internal::ReadPreviewOverlaySelection(cfg));
      if (const char* value = g_getenv("HSTREAM_UI_PREVIEW_OVERLAYS")) {
        layers = {};
        std::istringstream names(value);
        for (std::string name; std::getline(names, name, ',');) {
          if (name == "rink")
            layers.rink = true;
          else if (name == "players")
            layers.players = true;
          else if (name == "play")
            layers.play = true;
          else if (!name.empty())
            return absl::InvalidArgumentError("Unknown desktop preview overlay " + name);
        }
      }
    }
    pipeline_internal::PreviewOverlayRuntimeState overlays(layers);
    StreamingProgramRequest request{
        launch,
        output,
        outputs,
        r.calibration,
        r.reader,
        audio ? &*audio : nullptr,
        audio_offset,
        r.start,
        r.limit,
        r.clip_end,
        r.abort,
        r.drain,
        r.stop,
        r.poll_owner};
    request.progress = r.progress;
    request.reset_rates = r.reset_rates;
    request.preview = preview ? &*preview : nullptr;
    request.overlays = &overlays;
    request.runtime_property = r.runtime_property;
    request.stitching_only = true;
    return RunStreamingProgram(request);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("AMD stitched playback: ") + error.what());
  }
}
} // namespace hm::program
